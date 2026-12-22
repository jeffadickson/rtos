/** @file
 * @brief Full diagnostic/bench firmware for TI Hercules LAUNCHXL2-RM57L.
 *
 * Exercises all UP-compatible NexRT modules with CP15 MPU guards, hardened
 * thread watcher (budget + starvation + FaultReport + bounded auto-restart),
 * ThreadPool::set_execution_budget(), DWWD window hook, NetStack EMAC loopback,
 * Cameo.Embed, Monitor, ScriptVm, ElfLoader, zero-float CPU%, and SCI1 CLI.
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
#include "rtos_watchdog.hpp"
#include "rm57l_hw.hpp"
#include "rm57l_regs.hpp"
#include "net_stack.hpp"

extern "C" uint32_t rtos_r5f_callee_canary(uint32_t inject);
extern "C" uint32_t rtos_r5f_irq_canary(uint32_t inject);
extern "C" void rtos_r5f_canary_park() { (void)rtos::sleep_for(2u); }

namespace {

struct Telemetry { uint32_t seq{}, ticks{}; };
struct LoopMacState { uint8_t rx_frame[64]{}; size_t rx_len{}; uint32_t tx_count{}; };

__attribute__((section(".retained"))) static rtos::boot::BootHandoff g_handoff;
__attribute__((section(".retained"))) static rtos::watchdog::CrashRecord g_crash;

static rtos::Logger<12, 80> logger;
static rtos::Thread sup_thread, cli_thread, worker_thread;
static rtos::Stack<3072> sup_stack, cli_stack;
static rtos::Stack<1024> worker_stack;
static rtos::ThreadPool<2, 1024> job_pool;
static rtos::ThreadInfo rows[8];

static rtos::Queue<uint32_t, 8> test_queue;
static rtos::Semaphore test_sem(0u, 4u);
static rtos::EventFlags test_events;
static rtos::Mutex test_mutex;
static rtos::PollSet<3> poll_set;
static rtos::FixedPool<32, 8> block_pool;
static rtos::WorkQueue<8> work_q;
static rtos::RateMonotonicPeriod rm_period;
static rtos::EpochClock epoch_clock;
static rtos::Topic<Telemetry, 4> telemetry_topic;
static rtos::trace::TraceRing<64> trace_ring;
static rtos::amp::AmpChannel<uint32_t, 8> amp_chan;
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
static size_t g_wdt_worker_id = 0u;
static rtos::AtomicU32 worker_count, topic_hits, work_hits, self_test_mask, wdt_recoveries, budget_faults;

constexpr char kDashboardHtml[] = "<html><body>NexRT Hercules LAUNCHXL2-RM57L (Lockstep R5F)</body></html>";
const rtos::web::Asset kStaticAssets[] = {
    {"/", "text/html", {reinterpret_cast<const uint8_t*>(kDashboardHtml), sizeof(kDashboardHtml) - 1u}},
};

uint32_t permille_u64(uint64_t num, uint64_t den) {
    if (den == 0u) return 0u;
    const uint64_t q = (num * 1000u + den / 2u) / den;
    return q > 1000u ? 1000u : static_cast<uint32_t>(q);
}

int console_sink(void*, const char* data, size_t len) {
    rm57l::console_write(data, len);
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
    jw.text("{\"board\":\"hercules-rm57l\",\"lockstep\":true,\"ticks\":");
    jw.unsigned_number(rtos::ticks());
    jw.text(",\"tests\":"); jw.unsigned_number(self_test_mask.load());
    jw.text("}");
    return jw.finish();
}

void on_trace(uint64_t cycles, uint16_t id, unsigned cpu, uint32_t arg) {
    trace_ring.record(cycles, id, static_cast<uint16_t>(cpu), arg);
}
void on_fatal_report(const rtos::FaultReport& r) {
    health_mgr.record_fatal(static_cast<uint32_t>(r.kind), r.cause, r.thread_slot, r.tick, r.tick);
}
void on_budget_fault(const rtos::Thread&, uint64_t) { budget_faults.fetch_add(1u); }
bool on_wdt_recover(void*, size_t, const rtos::Thread*, uint8_t) {
    wdt_recoveries.fetch_add(1u);
    return true;
}
void on_wdt_fatal(void*, uint32_t code, uint32_t task_id, rtos::Tick now, rtos::Tick last_ck) {
    health_mgr.record_fatal(code, 0u, task_id, now, last_ck);
}

void on_topic(const Telemetry&, void*) { topic_hits.fetch_add(1u); }
void on_work(void*) { work_hits.fetch_add(1u); }
void pool_job(void*) { (void)test_sem.release(); rtos::exit(); }

void worker_loop(void*) {
    for (;;) {
        worker_count.fetch_add(1u);
        (void)wdt_sup.checkin(g_wdt_worker_id, rtos::ticks());
        (void)rtos::sleep_for(100u);
    }
}

void run_module_selftests() {
    uint32_t mask = 0u;
    if (rtos_r5f_callee_canary(0u) == 1u && rtos_r5f_callee_canary(1u) == 0u &&
        rtos_r5f_irq_canary(0u) == 1u && rtos_r5f_irq_canary(1u) == 0u) mask |= (1u << 0);

    (void)poll_set.add(test_queue);
    (void)poll_set.add(test_sem);
    (void)poll_set.add(test_events, 1u);
    size_t pidx = 99u; uint32_t qout = 0u;
    if (test_queue.send(0x571A0001u, 10u) == rtos::Result::ok &&
        poll_set.wait(pidx, 10u) == rtos::Result::ok && pidx == 0u &&
        test_queue.receive(qout, 10u) == rtos::Result::ok && qout == 0x571A0001u &&
        test_mutex.lock(10u) == rtos::Result::ok && test_mutex.unlock() == rtos::Result::ok) mask |= (1u << 1);

    void* blk = nullptr; size_t slot = 0u; uint32_t amp_rx = 0u; rtos::Tick rm_sleep = 0u;
    (void)telemetry_topic.subscribe(on_topic, nullptr, &slot);
    (void)epoch_clock.initialize(1000u);
    epoch_clock.set_epoch_ns(1700000000000000000ULL, rtos::ticks());
    if (block_pool.allocate(blk) == rtos::Result::ok && block_pool.release(blk) == rtos::Result::ok &&
        work_q.submit(on_work) == rtos::Result::ok && work_q.run_one() == rtos::Result::ok &&
        telemetry_topic.publish({1u, rtos::ticks()}) == 1u &&
        amp_chan.send(0x843u) && amp_chan.receive(amp_rx) && amp_rx == 0x843u &&
        rm_period.step(10u, rtos::ticks(), rm57l::time_us_64(), rm_sleep) == rtos::Result::ok &&
        epoch_clock.synced()) mask |= (1u << 2);

    (void)health_mgr.confirm_boot_healthy();
    size_t wid = 0u;
    (void)wdt_sup.register_task(wid, 500u, rtos::ticks(), 20u, &worker_thread, "selftest", 2u);
    (void)wdt_sup.pause_task(wid);
    (void)wdt_sup.resume_task(wid, rtos::ticks());
    (void)wdt_sup.unregister_task(wid);
    cameo_host.bind_watchdog(wdt_sup);
    cameo_host.bind_trace(trace_ring);
    cameo_host.install_into(cameo_vm);
    cameo_bridge.attach(cameo_vm, 20000u);
    rtos::script::PackageHeader hdr{}; (void)script_vm.validate(nullptr, 0u, hdr);
    rtos::elf::LoadedModule emod{}; (void)elf_loader.load(nullptr, 0u, nullptr, 0u, {}, emod);
    mask |= (1u << 3);

    rtos::ThreadPool<2, 1024>::Handle jh{};
    if (job_pool.spawn(jh, pool_job, nullptr, 3u, "job") == rtos::Result::ok &&
        job_pool.set_execution_budget(jh, 50000u) == rtos::Result::ok &&
        test_sem.acquire(200u) == rtos::Result::ok) {
        (void)rtos::sleep_for(5u);
        if (job_pool.reclaim(jh) == rtos::Result::ok) mask |= (1u << 4);
    }

    rtos::net::Mac mac_ops{};
    mac_ops.context = &loop_mac; mac_ops.receive = &mac_rx; mac_ops.transmit = &mac_tx; mac_ops.link_up = &mac_link_up;
    pico2w::NetStack::Config ncfg{};
    ncfg.mac[0] = 0x02u; ncfg.mac[1] = 0x57u; ncfg.mac[5] = 0x43u;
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
    net.poll(rm57l::time_ms_32());
    if (net_ok && net.stats().arp_replies >= 1u) mask |= (1u << 5);

    self_test_mask.store(mask);
}

void print_snapshot() {
    const auto info = rtos::snapshot(rows, 8u);
    uint64_t total_cyc = 0u, idle_cyc = 0u;
    for (size_t i = 0; i < info.written_threads; ++i) {
        total_cyc += rows[i].runtime_cycles;
        if (rows[i].idle) idle_cyc += rows[i].runtime_cycles;
    }
    const uint32_t busy_pm = (total_cyc > idle_cyc) ? permille_u64(total_cyc - idle_cyc, total_cyc) : 0u;
    const auto esm = rm57l::esm_status();
    (void)logger.printf("SNAP tk=%lu cpu=%lu.%lu%% wrk=%lu mask=0x%lX rec=%lu bf=%lu esm=0x%lX arp=%lu\n",
                        static_cast<unsigned long>(info.ticks),
                        static_cast<unsigned long>(busy_pm / 10u), static_cast<unsigned long>(busy_pm % 10u),
                        static_cast<unsigned long>(worker_count.load()),
                        static_cast<unsigned long>(self_test_mask.load()),
                        static_cast<unsigned long>(wdt_recoveries.load()),
                        static_cast<unsigned long>(budget_faults.load()),
                        static_cast<unsigned long>(esm.sr1),
                        static_cast<unsigned long>(net.stats().arp_replies));
    flush_logs();
}

void cli_worker(void*) {
    rtos::monitor::Hooks hooks{};
    hooks.run_script = &cameo::nexrt::MonitorBridge<SmallCameoVm, 2048>::hook_run_script;
    hooks.context = &cameo_bridge;
    monitor_sess.initialize([](const char* d, size_t n, void*) { rm57l::console_write(d, n); return n; }, nullptr, hooks);
    char line[128]{}; size_t pos = 0u;
    for (;;) {
        const int ch = rm57l::console_read_char();
        if (ch < 0) { (void)rtos::sleep_for(5u); continue; }
        if (ch == '\r') continue;
        if (ch != '\n') { if (pos + 1u < sizeof(line)) line[pos++] = static_cast<char>(ch); continue; }
        line[pos] = '\0'; pos = 0u;
        if (str_eq(line, "help")) rm57l::console_puts("Cmd: help | status | snap | test | monitor <cmd>\n");
        else if (str_eq(line, "status") || str_eq(line, "snap")) print_snapshot();
        else if (str_eq(line, "test")) { run_module_selftests(); print_snapshot(); }
        else if (str_starts(line, "monitor ")) (void)monitor_sess.execute_line(line + 8);
    }
}

void supervisor(void*) {
    const rtos::Tick now = rtos::ticks();
    (void)wdt_sup.initialize(&rm57l::dwwd_pet_cb, nullptr, &g_crash);
    wdt_sup.set_recovery_hook(&on_wdt_recover, nullptr);
    wdt_sup.set_fatal_hook(&on_wdt_fatal, nullptr);
    (void)wdt_sup.set_pet_window(250u, now);
    (void)wdt_sup.register_task(g_wdt_worker_id, 300u, now, 50u, &worker_thread, "wrk", 2u);
    rm57l::dwwd_init(0x0FFFu, rm57l::DwwdWindow::p50, false);

    (void)logger.printf("\nNexRT rm57l-full (TI Hercules Lockstep R5F, MPU+DWWD+EMAC)\n");
    flush_logs();
    run_module_selftests();
    print_snapshot();
    for (;;) {
        (void)rtos::sleep_for(50u);
        (void)wdt_sup.evaluate(rtos::ticks());
        flush_logs();
    }
}

} // namespace

extern "C" int main() {
    rtos::boot::bootloader_prepare_handoff(g_handoff, rtos::boot::BootReason::power_on, 0x843F0110u, 3u);
    (void)health_mgr.initialize(&g_handoff, &g_crash);
    (void)rtos::register_hooks({&on_trace, nullptr, &on_fatal_report});
    (void)rtos::register_budget_fault_hook(&on_budget_fault);

    if (!rtos::create(sup_thread, supervisor, nullptr, 5u, sup_stack, "sup")) return 1;
    if (!rtos::create(cli_thread, cli_worker, nullptr, 4u, cli_stack, "cli")) return 1;
    if (!rtos::create(worker_thread, worker_loop, nullptr, 2u, worker_stack, "wrk")) return 1;
    (void)rtos::set_execution_budget(worker_thread, 25000u);
    if (!job_pool.reserve()) return 1;
    rtos::start(rm57l::kRtiFrcHz, 1000u);
}
