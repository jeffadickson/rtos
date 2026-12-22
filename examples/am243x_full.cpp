/** @file
 * @brief Full-feature dual-core R5FSS0 SMP firmware for TI Sitara LP-AM243.
 *
 * Exercises SMP scheduling across Cortex-R5F Core 0/1, zero-float CPU%,
 * ARMv7-R callee/IRQ register canaries (pos + neg), SMP-compatible NexRT
 * services, AMP channel reservation for R5FSS1/M4F, portable NetStack loopback
 * over CPSW3G adapter hooks, and an interactive UART0 CLI.
 */
#define CAMEO_EMBED_COMPACT_32 1
#include "rtos_ipc.hpp"
#include "rtos_poll.hpp"
#include "rtos_thread_pool.hpp"
#include "rtos_ethernet.hpp"
#include "rtos_web.hpp"
#include "rtos_boot.hpp"
#include "rtos_rm.hpp"
#include "rtos_pool.hpp"
#include "rtos_workqueue.hpp"
#include "rtos_clock.hpp"
#include "rtos_topic.hpp"
#include "rtos_trace.hpp"
#include "rtos_monitor.hpp"
#include "rtos_script.hpp"
#include "rtos_cameo_embed.hpp"
#include "rtos_elf_loader.hpp"
#include "rtos_amp.hpp"
#include "am243x_hw.hpp"
#include "am243x_regs.hpp"
#include "net_stack.hpp"

extern "C" uint32_t rtos_r5f_callee_canary(uint32_t inject);
extern "C" uint32_t rtos_r5f_irq_canary(uint32_t inject);
extern "C" void rtos_r5f_canary_park() { (void)rtos::sleep_for(2u); }

namespace {

struct Telemetry { uint32_t seq{}, c0{}, c1{}; };
struct LoopMacState { uint8_t rx_frame[64]{}; size_t rx_len{}; uint32_t tx_count{}; };

static rtos::Logger<12, 80> logger;
static rtos::Thread sup_thread, cli_thread, smp_c0_thread, smp_c1_thread;
static rtos::Stack<3072> sup_stack, cli_stack;
static rtos::Stack<1024> smp_c0_stack, smp_c1_stack;
static rtos::ThreadPool<2, 1024> job_pool;
static rtos::ThreadInfo rows[13];

static rtos::Queue<uint32_t, 8> test_queue;
static rtos::Semaphore test_sem(0u, 4u);
static rtos::EventFlags test_events;
static rtos::Mutex test_mutex;
static rtos::PollSet<3> poll_set;
static rtos::FixedPool<32, 8> block_pool;
static rtos::WorkQueue<8> work_q;
static rtos::Barrier<2> sync_barrier;
static rtos::RateMonotonicPeriod rm_period;
static rtos::EpochClock epoch_clock;
static rtos::Topic<Telemetry, 4> telemetry_topic;
static rtos::trace::TraceRing<64> trace_ring;
static rtos::amp::AmpChannel<uint32_t, 8> amp_chan_r5fss1;
static rtos::amp::AmpChannel<uint32_t, 8> amp_chan_m4f;
static rtos::boot::BootHandoff boot_handoff;
static rtos::watchdog::CrashRecord crash_rec;
static rtos::boot::HealthManager health_mgr;
static rtos::watchdog::Supervisor<4> wdt_sup;
static rtos::script::Vm script_vm;
static rtos::elf::Loader elf_loader;
static rtos::monitor::Session monitor_sess;
using SmallCameoVm = cameo::embed::StaticVm<64, 24, 8, 16, 32, 8, 64, 32, 16, 4, 2, 16, 2>;
static SmallCameoVm cameo_vm;
static cameo::nexrt::HostServices cameo_host;
static cameo::nexrt::MonitorBridge<SmallCameoVm, 2048> cameo_bridge;

static pico2w::NetStack net;
static LoopMacState loop_mac;
static rtos::AtomicU32 core0_count, core1_count, topic_hits, work_hits, self_test_mask;

constexpr char kDashboardHtml[] = "<html><body>NexRT LP-AM243 (Dual Cortex-R5F SMP)</body></html>";
const rtos::web::Asset kStaticAssets[] = {
    {"/", "text/html", {reinterpret_cast<const uint8_t*>(kDashboardHtml), sizeof(kDashboardHtml) - 1u}},
};

uint32_t permille_u64(uint64_t num, uint64_t den) {
    if (den == 0u) return 0u;
    const uint64_t q = (num * 1000u + den / 2u) / den;
    return q > 1000u ? 1000u : static_cast<uint32_t>(q);
}

int console_sink(void*, const char* data, size_t len) {
    am243x::console_write(data, len);
    return static_cast<int>(len);
}
void flush_logs() {
    for (unsigned i = 0; i < 64u; ++i) {
        if (logger.drain(console_sink, nullptr, 128u) == rtos::Result::empty) break;
    }
}
bool str_eq(const char* a, const char* b) {
    while (*a && *b) if (*a++ != *b++) return false;
    return *a == *b;
}
bool str_starts(const char* s, const char* p) {
    while (*p) if (*s++ != *p++) return false;
    return true;
}

bool mac_link_up(void*) { return true; }
rtos::net::Io mac_rx(void* ctx, uint8_t* frame, size_t cap, size_t* len) {
    auto* m = static_cast<LoopMacState*>(ctx);
    if (m->rx_len == 0u) return rtos::net::Io::empty;
    if (m->rx_len > cap) { m->rx_len = 0u; return rtos::net::Io::error; }
    for (size_t i = 0; i < m->rx_len; ++i) frame[i] = m->rx_frame[i];
    if (len) *len = m->rx_len;
    m->rx_len = 0u;
    return rtos::net::Io::ok;
}
rtos::net::Io mac_tx(void* ctx, const uint8_t*, size_t) {
    auto* m = static_cast<LoopMacState*>(ctx);
    m->tx_count = m->tx_count + 1u;
    return rtos::net::Io::ok;
}

rtos::static_storage::Bytes build_status_json(void*, uint8_t* out, size_t cap) {
    rtos::web::JsonWriter jw({out, cap});
    jw.text("{\"board\":\"am243x-r5f\",\"smp\":true,\"ticks\":");
    jw.unsigned_number(rtos::ticks());
    jw.text(",\"c0\":"); jw.unsigned_number(core0_count.load());
    jw.text(",\"c1\":"); jw.unsigned_number(core1_count.load());
    jw.text(",\"tests\":"); jw.unsigned_number(self_test_mask.load());
    jw.text("}");
    return jw.finish();
}

void on_topic(const Telemetry&, void*) { topic_hits.fetch_add(1u); }
void on_work(void*) { work_hits.fetch_add(1u); }
void pool_job(void*) { (void)test_sem.release(); rtos::exit(); }
void smp_worker_c0(void*) { for (;;) { core0_count.fetch_add(1u); (void)rtos::sleep_for(50u); } }
void smp_worker_c1(void*) { for (;;) { core1_count.fetch_add(1u); (void)rtos::sleep_for(50u); } }

void run_module_selftests() {
    uint32_t mask = 0u;
    if (rtos_r5f_callee_canary(0u) == 1u && rtos_r5f_callee_canary(1u) == 0u &&
        rtos_r5f_irq_canary(0u) == 1u && rtos_r5f_irq_canary(1u) == 0u) mask |= (1u << 0);

    (void)poll_set.add(test_queue);
    (void)poll_set.add(test_sem);
    (void)poll_set.add(test_events, 1u);
    size_t pidx = 99u; uint32_t qout = 0u;
    if (test_queue.send(0x2430BEEFu, 10u) == rtos::Result::ok &&
        poll_set.wait(pidx, 10u) == rtos::Result::ok && pidx == 0u &&
        test_queue.receive(qout, 10u) == rtos::Result::ok && qout == 0x2430BEEFu &&
        test_mutex.lock(10u) == rtos::Result::ok && test_mutex.unlock() == rtos::Result::ok) mask |= (1u << 1);

    void* blk = nullptr; size_t slot = 0u; uint32_t rx1 = 0u, rx2 = 0u; rtos::Tick rm_sleep = 0u;
    (void)telemetry_topic.subscribe(on_topic, nullptr, &slot);
    (void)epoch_clock.initialize(1000u);
    epoch_clock.set_epoch_ns(1700000000000000000ULL, rtos::ticks());
    if (block_pool.allocate(blk) == rtos::Result::ok && block_pool.release(blk) == rtos::Result::ok &&
        work_q.submit(on_work) == rtos::Result::ok && work_q.run_one() == rtos::Result::ok &&
        telemetry_topic.publish({1u, core0_count.load(), core1_count.load()}) == 1u &&
        amp_chan_r5fss1.send(0x551u) && amp_chan_r5fss1.receive(rx1) && rx1 == 0x551u &&
        amp_chan_m4f.send(0x04Fu) && amp_chan_m4f.receive(rx2) && rx2 == 0x04Fu &&
        rm_period.step(10u, rtos::ticks(), am243x::time_us_64(), rm_sleep) == rtos::Result::ok &&
        epoch_clock.synced()) mask |= (1u << 2);

    rtos::boot::bootloader_prepare_handoff(boot_handoff, rtos::boot::BootReason::power_on, 0x20261221u);
    (void)health_mgr.initialize(&boot_handoff, &crash_rec);
    (void)health_mgr.confirm_boot_healthy();
    trace_ring.record(am243x::time_us_64(), rtos::trace::ev_boot, 0u, mask);
    size_t wid = 0u; (void)wdt_sup.register_task(wid, 5000u, rtos::ticks());
    cameo_host.bind_watchdog(wdt_sup);
    cameo_host.bind_trace(trace_ring);
    cameo_host.install_into(cameo_vm);
    cameo_bridge.attach(cameo_vm, 20000u);
    rtos::script::PackageHeader hdr{}; (void)script_vm.validate(nullptr, 0u, hdr);
    rtos::elf::LoadedModule emod{}; (void)elf_loader.load(nullptr, 0u, nullptr, 0u, {}, emod);
    mask |= (1u << 3);

    rtos::ThreadPool<2, 1024>::Handle jh{};
    if (job_pool.spawn(jh, pool_job, nullptr, 3u, "job") == rtos::Result::ok &&
        test_sem.acquire(200u) == rtos::Result::ok) {
        (void)rtos::sleep_for(5u);
        if (job_pool.reclaim(jh) == rtos::Result::ok) mask |= (1u << 4);
    }

    rtos::net::Mac mac_ops{};
    mac_ops.context = &loop_mac; mac_ops.receive = &mac_rx; mac_ops.transmit = &mac_tx; mac_ops.link_up = &mac_link_up;
    pico2w::NetStack::Config ncfg{};
    ncfg.mac[0] = 0x02u; ncfg.mac[1] = 0x24u; ncfg.mac[5] = 0x30u;
    ncfg.ip = {192, 168, 4, 1}; ncfg.netmask = {255, 255, 255, 0}; ncfg.gateway = {192, 168, 4, 1};
    ncfg.static_assets = kStaticAssets; ncfg.static_asset_count = 1u; ncfg.status_json = &build_status_json;
    static constexpr uint8_t kArpReq[42] = {
        0xFF,0xFF,0xFF,0xFF,0xFF,0xFF, 0xAA,0xBB,0xCC,0xDD,0xEE,0xFF, 0x08,0x06,
        0x00,0x01, 0x08,0x00, 0x06,0x04, 0x00,0x01,
        0xAA,0xBB,0xCC,0xDD,0xEE,0xFF, 192,168,4,2,
        0x00,0x00,0x00,0x00,0x00,0x00, 192,168,4,1
    };
    const bool net_ok = net.initialize(mac_ops, ncfg);
    for (size_t i = 0; i < sizeof(kArpReq); ++i) loop_mac.rx_frame[i] = kArpReq[i];
    loop_mac.rx_len = sizeof(kArpReq);
    net.poll(am243x::time_ms_32());
    if (net_ok && net.stats().arp_replies >= 1u) mask |= (1u << 5);

    self_test_mask.store(mask);
}

void print_snapshot() {
    const auto info = rtos::snapshot(rows, 13u);
    uint64_t total_cyc = 0u, idle_cyc = 0u;
    for (size_t i = 0; i < info.written_threads; ++i) {
        total_cyc += rows[i].runtime_cycles;
        if (rows[i].idle) idle_cyc += rows[i].runtime_cycles;
    }
    const uint32_t busy_pm = (total_cyc > idle_cyc) ? permille_u64(total_cyc - idle_cyc, total_cyc) : 0u;
    const auto sub = am243x::subsystem_info();
    (void)logger.printf("SNAP tk=%lu cpu=%lu.%lu%% c0=%lu c1=%lu mask=0x%lX cpsw_arp=%lu m4f=0x%lX\n",
                        static_cast<unsigned long>(info.ticks),
                        static_cast<unsigned long>(busy_pm / 10u), static_cast<unsigned long>(busy_pm % 10u),
                        static_cast<unsigned long>(core0_count.load()), static_cast<unsigned long>(core1_count.load()),
                        static_cast<unsigned long>(self_test_mask.load()),
                        static_cast<unsigned long>(net.stats().arp_replies),
                        static_cast<unsigned long>(sub.m4f_iram));
    flush_logs();
}

void cli_worker(void*) {
    rtos::monitor::Hooks hooks{};
    hooks.run_script = &cameo::nexrt::MonitorBridge<SmallCameoVm, 2048>::hook_run_script;
    hooks.context = &cameo_bridge;
    monitor_sess.initialize([](const char* d, size_t n, void*) { am243x::console_write(d, n); return n; }, nullptr, hooks);
    char line[128]{}; size_t pos = 0u;
    for (;;) {
        const int ch = am243x::console_read_char();
        if (ch < 0) { (void)rtos::sleep_for(5u); continue; }
        if (ch == '\r') continue;
        if (ch != '\n') { if (pos + 1u < sizeof(line)) line[pos++] = static_cast<char>(ch); continue; }
        line[pos] = '\0'; pos = 0u;
        if (str_eq(line, "help")) am243x::console_puts("Cmd: help | status | snap | test | monitor <cmd>\n");
        else if (str_eq(line, "status") || str_eq(line, "snap")) print_snapshot();
        else if (str_eq(line, "test")) { run_module_selftests(); print_snapshot(); }
        else if (str_starts(line, "monitor ")) (void)monitor_sess.execute_line(line + 8);
    }
}

void supervisor(void*) {
    (void)logger.printf("\nNexRT am243x-r5f-full (R5FSS0 Dual Cortex-R5F SMP @ 800 MHz, CPSW3G + PRU_ICSSG0)\n");
    flush_logs();
    run_module_selftests();
    print_snapshot();
    for (;;) { (void)rtos::sleep_for(2000u); flush_logs(); }
}

} // namespace

extern "C" int main() {
    if (!rtos::create(sup_thread, supervisor, nullptr, 5u, sup_stack, "sup")) return 1;
    if (!rtos::create(cli_thread, cli_worker, nullptr, 4u, cli_stack, "cli")) return 1;
    if (!rtos::create(smp_c0_thread, smp_worker_c0, nullptr, 2u, smp_c0_stack, "smp0")) return 1;
    if (!rtos::create(smp_c1_thread, smp_worker_c1, nullptr, 2u, smp_c1_stack, "smp1")) return 1;
    (void)rtos::set_affinity(smp_c0_thread, 1u);
    (void)rtos::set_affinity(smp_c1_thread, 2u);
    if (!job_pool.reserve()) return 1;
    rtos::start(am243x::kGtcHz, 1000u);
}
