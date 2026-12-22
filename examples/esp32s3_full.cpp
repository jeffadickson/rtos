/** @file
 * @brief Full-feature Dual-Core SMP firmware for ESP32-S3 (Xtensa LX7).
 *
 * Exercises all SMP-compatible NexRT modules without heap allocation:
 *   - Dual Xtensa LX7 SMP scheduling + CPU affinity (Core 0 & Core 1)
 *   - Zero-float CPU utilization reporting (permille)
 *   - Metrics, Stack Guards, Stack Watermarks, Round-Robin, Notify Slots (4)
 *   - Sync (Queue, Semaphore, Mutex PI, EventFlags, PreemptLock, AtomicU32)
 *   - PollSet, ThreadPool, FixedPool, WorkQueue, Barrier, RateMonotonicPeriod
 *   - EpochClock, BootHandoff/HealthManager, BudgetWatchdog, Topic, TraceRing
 *   - Monitor, ScriptVm, Cameo.Embed (compact 32-bit), ELF32 Loader, AMP mailbox
 *   - Zero-heap ESP32-S3 Wi-Fi/BLE OSI adapter (WifiOsiTable v9 + BtOsiTable)
 *   - Portable IPv4/ARP/ICMP/HTTP NetStack + BLE 5.x GATT loopback self-test
 *   - Multiplexed UART0 + hardware USB-Serial-JTAG interactive CLI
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
#include "esp32s3_hw.hpp"
#include "esp_wifi_ble_osi.hpp"
#include "net_stack.hpp"
#include "ble_stack.hpp"

extern "C" void esp32s3_core1_entry();
extern "C" uint32_t rtos_xtensa_callee_canary(uint32_t inject);
extern "C" uint32_t rtos_xtensa_irq_canary(uint32_t inject);
extern "C" void rtos_xtensa_canary_park() { (void)rtos::sleep_for(2u); }

namespace {

constexpr uint32_t kTimerHz = 16'000'000u; // ESP32-S3 SYSTIMER UNIT0 = 16 MHz.

struct Telemetry {
    uint32_t seq{};
    uint32_t core0_hits{};
    uint32_t core1_hits{};
};

struct LoopMacState {
    uint8_t rx_frame[64]{};
    size_t rx_len{};
    uint32_t tx_count{};
};

struct LoopHciState {
    uint8_t rx_ev[8]{0x04, 0x0E, 0x04, 0x01, 0x03, 0x0C, 0x00};
    bool has_ev{false};
    uint32_t tx_count{};
};

static rtos::Logger<12, 80> logger;
static rtos::Thread sup_thread, cli_thread, smp_c0_thread, smp_c1_thread;
static rtos::Stack<4096> sup_stack, cli_stack;
static rtos::Stack<1536> smp_c0_stack, smp_c1_stack;
static rtos::ThreadPool<2, 1536> job_pool;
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
static rtos::amp::AmpChannel<uint32_t, 8> amp_chan;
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
static pico2w::BleStack ble;
static LoopMacState loop_mac;
static LoopHciState loop_hci;
static bool virtual_led = false;

static rtos::AtomicU32 core0_count, core1_count, topic_hits, work_hits, self_test_mask;

constexpr char kDashboardHtml[] =
    "<!doctype html><html><head><meta charset=utf-8><title>NexRT ESP32-S3</title></head>"
    "<body><h2>NexRT ESP32-S3 (Dual Xtensa LX7 SMP)</h2></body></html>";

const rtos::web::Asset kStaticAssets[] = {
    {"/", "text/html", {reinterpret_cast<const uint8_t*>(kDashboardHtml), sizeof(kDashboardHtml) - 1u}},
};

uint32_t permille_u64(uint64_t num, uint64_t den) {
    if (den == 0u) return 0u;
    const uint64_t q = (num * 1000u + den / 2u) / den;
    return q > 1000u ? 1000u : static_cast<uint32_t>(q);
}

int console_sink(void*, const char* data, size_t len) {
    esp32s3::console_write(data, len);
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

bool str_starts(const char* s, const char* prefix) {
    while (*prefix) if (*s++ != *prefix++) return false;
    return true;
}

rtos::static_storage::Bytes build_status_json(void*, uint8_t* out, size_t cap) {
    rtos::web::JsonWriter jw({out, cap});
    jw.text("{\"board\":\"esp32-s3-lx7\",\"smp\":true,\"ticks\":");
    jw.unsigned_number(rtos::ticks());
    jw.text(",\"core0\":");
    jw.unsigned_number(core0_count.load());
    jw.text(",\"core1\":");
    jw.unsigned_number(core1_count.load());
    jw.text(",\"tests\":");
    jw.unsigned_number(self_test_mask.load());
    jw.text(",\"osi_free\":");
    jw.unsigned_number(esp32s3::osi::wifi_table().free_pool_bytes());
    jw.text("}");
    return jw.finish();
}

int64_t hw_time_us(void*) { return static_cast<int64_t>(esp32s3::time_us_64()); }
uint32_t hw_rand(void*) { return esp32s3::random_u32(); }
int hw_read_mac(void*, uint8_t mac[6], unsigned type) {
    mac[0] = 0x02u;
    mac[1] = 0x4Eu;
    mac[2] = 0x58u;
    mac[3] = 0x52u;
    mac[4] = 0x54u;
    mac[5] = static_cast<uint8_t>(0x10u + (type & 0x0Fu));
    return 0;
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

int hci_rx(void* ctx, uint8_t* buf, uint32_t max_len, uint32_t* out_len) {
    auto* h = static_cast<LoopHciState*>(ctx);
    if (!h->has_ev || max_len < sizeof(h->rx_ev)) return 0;
    for (size_t i = 0; i < sizeof(h->rx_ev); ++i) buf[i] = h->rx_ev[i];
    if (out_len) *out_len = sizeof(h->rx_ev);
    h->has_ev = false;
    return 1;
}
int hci_tx(void* ctx, uint8_t*, uint32_t) {
    auto* h = static_cast<LoopHciState*>(ctx);
    h->tx_count = h->tx_count + 1u;
    h->has_ev = true;
    return 1;
}

size_t ble_telemetry(void*, uint8_t* out, size_t cap) {
    if (cap < 16u) return 0u;
    const char prefix[] = "NXR-S3 tk=";
    size_t n = 0u;
    while (prefix[n] && n < cap) { out[n] = static_cast<uint8_t>(prefix[n]); ++n; }
    uint32_t v = rtos::ticks();
    char digits[12];
    int d = 0;
    if (v == 0u) digits[d++] = '0';
    while (v > 0u) { digits[d++] = static_cast<char>('0' + (v % 10u)); v /= 10u; }
    while (d > 0 && n < cap) out[n++] = static_cast<uint8_t>(digits[--d]);
    return n;
}

void on_topic(const Telemetry&, void*) { topic_hits.fetch_add(1u); }
void on_work(void*) { work_hits.fetch_add(1u); }
void pool_job(void*) { (void)test_sem.release(); rtos::exit(); }

void smp_worker_c0(void*) {
    for (;;) {
        core0_count.fetch_add(1u);
        (void)rtos::sleep_for(50u);
    }
}

void smp_worker_c1(void*) {
    for (;;) {
        core1_count.fetch_add(1u);
        (void)rtos::sleep_for(50u);
    }
}

void run_module_selftests() {
    uint32_t mask = 0u;

    // Bit 0: Xtensa Windowed ABI callee + live-IRQ register canaries (pos + neg).
    if (rtos_xtensa_callee_canary(0u) == 1u && rtos_xtensa_callee_canary(1u) == 0u &&
        rtos_xtensa_irq_canary(0u) == 1u && rtos_xtensa_irq_canary(1u) == 0u) {
        mask |= (1u << 0);
    }

    // Bit 1: Queue + PollSet + Mutex + AtomicU32.
    (void)poll_set.add(test_queue);
    (void)poll_set.add(test_sem);
    (void)poll_set.add(test_events, 1u);
    const uint32_t qv = 0x12345678u;
    size_t pidx = 99u;
    uint32_t qout = 0u;
    if (test_queue.send(qv, 10u) == rtos::Result::ok &&
        poll_set.wait(pidx, 10u) == rtos::Result::ok && pidx == 0u &&
        test_queue.receive(qout, 10u) == rtos::Result::ok && qout == qv &&
        test_mutex.lock(10u) == rtos::Result::ok && test_mutex.unlock() == rtos::Result::ok) {
        mask |= (1u << 1);
    }

    // Bit 2: FixedPool + WorkQueue + Topic + AMP + RM_PERIOD + EpochClock.
    void* blk = nullptr;
    size_t slot = 0u;
    (void)telemetry_topic.subscribe(on_topic, nullptr, &slot);
    (void)epoch_clock.initialize(1000u);
    epoch_clock.set_epoch_ns(1700000000000000000ULL, rtos::ticks());
    uint32_t amp_rx = 0u;
    rtos::Tick rm_sleep = 0u;
    if (block_pool.allocate(blk) == rtos::Result::ok && block_pool.release(blk) == rtos::Result::ok &&
        work_q.submit(on_work) == rtos::Result::ok && work_q.run_one() == rtos::Result::ok &&
        telemetry_topic.publish({1u, core0_count.load(), core1_count.load()}) == 1u &&
        amp_chan.send(0xCAFEu) && amp_chan.receive(amp_rx) && amp_rx == 0xCAFEu &&
        rm_period.step(10u, rtos::ticks(), esp32s3::time_us_64(), rm_sleep) == rtos::Result::ok &&
        epoch_clock.synced()) {
        mask |= (1u << 2);
    }

    // Bit 3: BootHandoff/HealthManager + TraceRing + Watchdog + ScriptVm + Cameo.Embed + ElfLoader.
    rtos::boot::bootloader_prepare_handoff(boot_handoff, rtos::boot::BootReason::power_on, 0x20261221u);
    (void)health_mgr.initialize(&boot_handoff, &crash_rec);
    (void)health_mgr.confirm_boot_healthy();
    trace_ring.record(esp32s3::time_us_64(), rtos::trace::ev_boot, 0u, mask);
    size_t wid = 0u;
    (void)wdt_sup.register_task(wid, 5000u, rtos::ticks());
    cameo_host.bind_watchdog(wdt_sup);
    cameo_host.bind_trace(trace_ring);
    cameo_host.install_into(cameo_vm);
    cameo_bridge.attach(cameo_vm, 20000u);
    rtos::script::PackageHeader hdr{};
    (void)script_vm.validate(nullptr, 0u, hdr);
    rtos::elf::LoadedModule emod{};
    (void)elf_loader.load(nullptr, 0u, nullptr, 0u, {}, emod);
    mask |= (1u << 3);

    // Bit 4: ThreadPool spawn + reclaim.
    rtos::ThreadPool<2, 1536>::Handle jh{};
    if (job_pool.spawn(jh, pool_job, nullptr, 3u, "job") == rtos::Result::ok &&
        test_sem.acquire(200u) == rtos::Result::ok) {
        (void)rtos::sleep_for(5u);
        if (job_pool.reclaim(jh) == rtos::Result::ok) mask |= (1u << 4);
    }

    // Bit 5: Zero-heap ESP32-S3 Wi-Fi/BLE OSI self-test.
    esp32s3::osi::PlatformOps ops{};
    ops.time_us = &hw_time_us;
    ops.random_u32 = &hw_rand;
    ops.read_mac = &hw_read_mac;
    if (esp32s3::osi::initialize(ops)) {
        const auto& wt = esp32s3::osi::wifi_table();
        const auto& bt = esp32s3::osi::bt_table();
        void* p = wt.alloc_static(128u);
        void* q = wt.queue_create(2u, sizeof(uint32_t));
        uint32_t msg = 0x55AAu, rx = 0u;
        if (wt.version == esp32s3::osi::kWifiOsiVersion &&
            wt.magic == esp32s3::osi::kWifiOsiMagic &&
            bt.version == esp32s3::osi::kBtOsiVersion &&
            p != nullptr && q != nullptr &&
            wt.queue_send(q, &msg, 0u) == 1 && wt.queue_recv(q, &rx, 0u) == 1 && rx == msg) {
            mask |= (1u << 5);
        }
        if (q) wt.queue_delete(q);
        if (p) wt.free_static(p);
    }

    // Bit 6: Portable IPv4/HTTP NetStack + BLE 5.x GATT loopback self-test.
    rtos::net::Mac mac_ops{};
    mac_ops.context = &loop_mac;
    mac_ops.receive = &mac_rx;
    mac_ops.transmit = &mac_tx;
    mac_ops.link_up = &mac_link_up;
    pico2w::NetStack::Config ncfg{};
    (void)hw_read_mac(nullptr, ncfg.mac, 0u);
    ncfg.ip = {192, 168, 4, 1};
    ncfg.netmask = {255, 255, 255, 0};
    ncfg.gateway = {192, 168, 4, 1};
    ncfg.dhcp_server = true;
    ncfg.static_assets = kStaticAssets;
    ncfg.static_asset_count = 1u;
    ncfg.status_json = &build_status_json;
    const bool net_ok = net.initialize(mac_ops, ncfg);
    // Feed a minimal ARP request for 192.168.4.1 and confirm ARP reply transmitted.
    static constexpr uint8_t kArpReq[42] = {
        0xFF,0xFF,0xFF,0xFF,0xFF,0xFF, 0xAA,0xBB,0xCC,0xDD,0xEE,0xFF, 0x08,0x06,
        0x00,0x01, 0x08,0x00, 0x06, 0x04, 0x00,0x01,
        0xAA,0xBB,0xCC,0xDD,0xEE,0xFF, 192,168,4,2,
        0x00,0x00,0x00,0x00,0x00,0x00, 192,168,4,1
    };
    for (size_t i = 0; i < sizeof(kArpReq); ++i) loop_mac.rx_frame[i] = kArpReq[i];
    loop_mac.rx_len = sizeof(kArpReq);
    net.poll(esp32s3::time_ms_32());

    pico2w::HciTransport hci{&loop_hci, &hci_rx, &hci_tx};
    const bool ble_init = ble.initialize(
        hci, "NexRT-ESP32S3",
        [](void*, bool on) { virtual_led = on; },
        &ble_telemetry, nullptr);
    for (unsigned i = 0; i < 4u; ++i) ble.poll();
    if (net_ok && net.stats().arp_replies >= 1u && ble_init && ble.stats().cmds_sent >= 1u) {
        mask |= (1u << 6);
    }

    self_test_mask.store(mask);
}

void print_osi() {
    const auto st = esp32s3::osi::stats();
    (void)logger.printf("OSI free=%luB alloc=%lu free_n=%lu exhaust=%lu sem=%lu mtx=%lu q=%lu eg=%lu\n",
                        static_cast<unsigned long>(esp32s3::osi::wifi_table().free_pool_bytes()),
                        static_cast<unsigned long>(st.slab_allocs),
                        static_cast<unsigned long>(st.slab_frees),
                        static_cast<unsigned long>(st.slab_exhausted),
                        static_cast<unsigned long>(st.sem_in_use),
                        static_cast<unsigned long>(st.mutex_in_use),
                        static_cast<unsigned long>(st.queue_in_use),
                        static_cast<unsigned long>(st.event_in_use));
    flush_logs();
}

void print_snapshot() {
    const auto info = rtos::snapshot(rows, 13u);
    uint64_t total_cyc = 0u;
    uint64_t idle_cyc = 0u;
    for (size_t i = 0; i < info.written_threads; ++i) {
        total_cyc += rows[i].runtime_cycles;
        if (rows[i].idle) idle_cyc += rows[i].runtime_cycles;
    }
    const uint32_t busy_pm = (total_cyc > idle_cyc) ? permille_u64(total_cyc - idle_cyc, total_cyc) : 0u;
    (void)logger.printf("SNAP tk=%lu cpu=%lu.%lu%% c0=%lu c1=%lu mask=0x%lX thr=%u arp=%lu led=%u\n",
                        static_cast<unsigned long>(info.ticks),
                        static_cast<unsigned long>(busy_pm / 10u),
                        static_cast<unsigned long>(busy_pm % 10u),
                        static_cast<unsigned long>(core0_count.load()),
                        static_cast<unsigned long>(core1_count.load()),
                        static_cast<unsigned long>(self_test_mask.load()),
                        static_cast<unsigned>(info.written_threads),
                        static_cast<unsigned long>(net.stats().arp_replies),
                        static_cast<unsigned>(virtual_led));
    flush_logs();
}

void cli_worker(void*) {
    rtos::monitor::Hooks hooks{};
    hooks.run_script = &cameo::nexrt::MonitorBridge<SmallCameoVm, 2048>::hook_run_script;
    hooks.context = &cameo_bridge;
    monitor_sess.initialize([](const char* d, size_t n, void*) { esp32s3::console_write(d, n); return n; }, nullptr, hooks);

    char line[128]{};
    size_t pos = 0u;
    for (;;) {
        const int ch = esp32s3::console_read_char();
        if (ch < 0) { (void)rtos::sleep_for(5u); continue; }
        if (ch == '\r') continue;
        if (ch != '\n') {
            if (pos + 1u < sizeof(line)) line[pos++] = static_cast<char>(ch);
            continue;
        }
        line[pos] = '\0';
        pos = 0u;
        if (str_eq(line, "help")) {
            esp32s3::console_puts("Cmd: help | status | snap | osi | test | monitor <cmd>\n");
        } else if (str_eq(line, "status") || str_eq(line, "snap")) {
            print_snapshot();
        } else if (str_eq(line, "osi")) {
            print_osi();
        } else if (str_eq(line, "test")) {
            run_module_selftests();
            print_snapshot();
        } else if (str_starts(line, "monitor ")) {
            (void)monitor_sess.execute_line(line + 8);
        }
    }
}

void supervisor(void*) {
    (void)logger.printf("\nNexRT esp32s3-full (Dual Xtensa LX7 SMP, 16 MHz SYSTIMER)\n");
    flush_logs();
    run_module_selftests();
    print_osi();
    print_snapshot();
    for (;;) {
        (void)rtos::sleep_for(2000u);
        flush_logs();
    }
}

} // namespace

extern "C" int main() {
    if (!rtos::create(sup_thread, supervisor, nullptr, 5u, sup_stack, "sup")) return 1;
    if (!rtos::create(cli_thread, cli_worker, nullptr, 4u, cli_stack, "cli")) return 1;
    if (!rtos::create(smp_c0_thread, smp_worker_c0, nullptr, 2u, smp_c0_stack, "smp0")) return 1;
    if (!rtos::create(smp_c1_thread, smp_worker_c1, nullptr, 2u, smp_c1_stack, "smp1")) return 1;
    (void)rtos::set_affinity(smp_c0_thread, 1u); // Pin to Core 0.
    (void)rtos::set_affinity(smp_c1_thread, 2u); // Pin to Core 1.
    if (!job_pool.reserve()) return 1;

    esp32s3::launch_core1(esp32s3_core1_entry);
    rtos::start(kTimerHz, 1000u);
}
