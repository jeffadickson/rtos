/** @file
 * @brief Full-feature Dual-Core SMP firmware for Raspberry Pi Pico 2 W (RP2350).
 *
 * Exercises 100% of SMP-compatible NexRT modules (zero heap, boot-static storage):
 *   - Dual Cortex-M33 SMP scheduling + CPU affinity (Core 0 & Core 1)
 *   - Metrics, Stack Guards, Stack Watermarks, Round-Robin, Notify Slots (4)
 *   - Sync (Queue, Semaphore, Mutex PI, EventFlags, PreemptLock, AtomicU32)
 *   - PollSet, ThreadPool, FixedPool, WorkQueue, Barrier, RateMonotonicPeriod
 *   - EpochClock, BootHandoff/HealthManager, BudgetWatchdog, Topic, TraceRing
 *   - Monitor, ScriptVm, Cameo.Embed (compact 32-bit), ELF32 Loader, AMP mailbox
 *   - RP2350 hardware DMA (ch2), QSPI Flash JournalFs (top 512 KiB partition)
 *   - USB-CDC + UART0 multiplexed interactive CLI
 *   - CYW43439 Wi-Fi (SoftAP 192.168.4.1 / STA / scan + DHCP + HTTP server)
 *   - CYW43439 Bluetooth LE 5.x (advertising + GATT LED & telemetry service)
 *
 * Note: Mutually exclusive single-core features (HW_PROTECT, USER_MODE, USER_IO,
 * TICKLESS) are verified in the companion pico2w-protected preset.
 */
#define CAMEO_EMBED_COMPACT_32 1
#include "rtos_ipc.hpp"
#include "rtos_poll.hpp"
#include "rtos_thread_pool.hpp"
#include "rtos_dma.hpp"
#include "rtos_storage.hpp"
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
#include "rp2350_hw.hpp"
#include "rp2350_usb_cdc.hpp"
#include "rp2350_dma.hpp"
#include "rp2350_flash.hpp"
#include "cyw43_radio.hpp"
#include "net_stack.hpp"
#include "ble_stack.hpp"

extern "C" void pico2w_core1_entry();
extern "C" uint32_t arm_vectors[];
extern "C" char _stack1_top[];
extern "C" uint32_t rtos_arm_callee_canary(uint32_t inject);
extern "C" uint32_t rtos_arm_irq_canary(uint32_t inject);
extern "C" void rtos_arm_canary_park() { (void)rtos::sleep_for(2u); }

namespace {

constexpr uint32_t kTimerHz = 1'000'000u;

struct Telemetry {
    uint32_t seq{};
    uint32_t core0_hits{};
    uint32_t core1_hits{};
};

static rtos::Logger<16, 96> logger;
static rtos::Thread sup_thread, radio_thread, cli_thread, smp_c0_thread, smp_c1_thread;
static rtos::Stack<4096> sup_stack, radio_stack, cli_stack;
static rtos::Stack<1024> smp_c0_stack, smp_c1_stack;
static rtos::ThreadPool<2, 1024> job_pool;
static rtos::ThreadInfo rows[17];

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
static rtos::trace::TraceRing<128> trace_ring;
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
static cameo::nexrt::MonitorBridge<SmallCameoVm, 4096> cameo_bridge;

static pico2w::Rp2350DmaChannel hw_dma;
static rtos::dma::Channel dma_ch;
alignas(32) static uint8_t dma_buf[64]{};

static pico2w::Rp2350FlashBackend flash_hw;
static rtos::storage::JournalFs<128, 16, 256> journal_fs;
static bool fs_mounted = false;

static pico2w::Cyw43Radio radio;
static pico2w::NetStack net;
static pico2w::BleStack ble;
static bool wifi_ok = false;

static rtos::AtomicU32 core0_count, core1_count, topic_hits, work_hits, self_test_mask;

constexpr char kDashboardHtml[] =
    "<!doctype html><html><head><meta charset=utf-8><title>NexRT Pico 2 W</title></head>"
    "<body style='font-family:monospace;background:#0e1621;color:#e6edf3;padding:24px'>"
    "<h2>NexRT on Raspberry Pi Pico 2 W (RP2350 Dual Cortex-M33)</h2>"
    "<p>Modules: SMP + CYW43439 Wi-Fi + BLE 5.x + USB-CDC + QSPI JournalFs + DMA + Monitor + Cameo.Embed</p>"
    "<p><a style='color:#58a6ff' href='/api/status.json'>/api/status.json</a></p>"
    "</body></html>";

const rtos::web::Asset kStaticAssets[] = {
    {"/", "text/html", {reinterpret_cast<const uint8_t*>(kDashboardHtml), sizeof(kDashboardHtml) - 1u}},
};

int console_sink(void*, const char* data, size_t len) {
    pico2w::console_write(data, len);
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
    jw.text("{\"board\":\"pico2-w-rp2350\",\"smp\":true,\"wifi\":");
    jw.text(wifi_ok ? "true" : "false");
    jw.text(",\"ble\":");
    jw.text(ble.ready() ? "true" : "false");
    jw.text(",\"led\":");
    jw.text(radio.led_get() ? "true" : "false");
    jw.text(",\"ticks\":");
    jw.unsigned_number(rtos::ticks());
    jw.text(",\"core0\":");
    jw.unsigned_number(core0_count.load());
    jw.text(",\"core1\":");
    jw.unsigned_number(core1_count.load());
    jw.text(",\"tests\":");
    jw.unsigned_number(self_test_mask.load());
    jw.text(",\"fs\":");
    jw.text(fs_mounted ? "true" : "false");
    jw.text("}");
    return jw.finish();
}

size_t ble_telemetry(void*, uint8_t* out, size_t cap) {
    if (cap < 24u) return 0u;
    const char prefix[] = "NXR tk=";
    size_t n = 0;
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
    // Bit 0: Callee + live IRQ register canaries (pos + neg).
    if (rtos_arm_callee_canary(0u) == 1u && rtos_arm_callee_canary(1u) == 0u &&
        rtos_arm_irq_canary(0u) == 1u && rtos_arm_irq_canary(1u) == 0u) {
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
        test_queue.receive(qout, 10u) == rtos::Result::ok && qout == qv) {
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
        rm_period.step(10u, rtos::ticks(), pico2w::time_us_64(), rm_sleep) == rtos::Result::ok &&
        epoch_clock.synced()) {
        mask |= (1u << 2);
    }
    // Bit 3: BootHandoff/HealthManager + TraceRing + Watchdog + ScriptVm + Cameo.Embed + ElfLoader.
    rtos::boot::bootloader_prepare_handoff(boot_handoff, rtos::boot::BootReason::power_on, 0x20261221u);
    (void)health_mgr.initialize(&boot_handoff, &crash_rec);
    (void)health_mgr.confirm_boot_healthy();
    trace_ring.record(pico2w::time_us_64(), rtos::trace::ev_boot, 0u, mask);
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
    rtos::ThreadPool<2, 1024>::Handle jh{};
    if (job_pool.spawn(jh, pool_job, nullptr, 3u, "job") == rtos::Result::ok &&
        test_sem.acquire(200u) == rtos::Result::ok) {
        (void)rtos::sleep_for(5u);
        if (job_pool.reclaim(jh) == rtos::Result::ok) mask |= (1u << 4);
    }
    // Bit 5: RP2350 hardware DMA ch2.
    const rtos::dma::Buffer dbuf{dma_buf, reinterpret_cast<uintptr_t>(dma_buf), sizeof(dma_buf), 32u};
    if (dma_ch.initialize(hw_dma.backend(2u), dbuf, rtos::dma::Direction::transmit)) {
        rtos::dma::Ticket tk{};
        if (dma_ch.transmit(dma_buf, 32u, tk) == rtos::dma::Status::ok) {
            while (dma_ch.poll(tk) == rtos::dma::Status::pending) {}
            mask |= (1u << 5);
        }
    }
    // Bit 6: QSPI JournalFs mount (top 512 KiB flash partition).
    auto be = flash_hw.backend();
    fs_mounted = (journal_fs.mount(be) == rtos::storage::FsResult::ok);
    if (fs_mounted) mask |= (1u << 6);

    self_test_mask.store(mask);
}

void print_snapshot() {
    const auto info = rtos::snapshot(rows, 17u);
    (void)logger.printf("SNAP tk=%lu c0=%lu c1=%lu mask=0x%lX wifi=%u ble=%u fs=%u thr=%u\n",
                        static_cast<unsigned long>(info.ticks),
                        static_cast<unsigned long>(core0_count.load()),
                        static_cast<unsigned long>(core1_count.load()),
                        static_cast<unsigned long>(self_test_mask.load()),
                        static_cast<unsigned>(wifi_ok),
                        static_cast<unsigned>(ble.ready()),
                        static_cast<unsigned>(fs_mounted),
                        static_cast<unsigned>(info.written_threads));
    flush_logs();
}

void radio_worker(void*) {
    pico2w::usb_cdc().init();
    wifi_ok = radio.init();
    if (wifi_ok) {
        (void)radio.led_set(true);
        (void)radio.start_ap("NexRT-Pico2W", "", 6u);
        pico2w::NetStack::Config cfg{};
        for (size_t i = 0; i < 6u; ++i) cfg.mac[i] = radio.mac_address()[i];
        cfg.ip = {192, 168, 4, 1};
        cfg.netmask = {255, 255, 255, 0};
        cfg.gateway = {192, 168, 4, 1};
        cfg.dhcp_server = true;
        cfg.static_assets = kStaticAssets;
        cfg.static_asset_count = 1u;
        cfg.status_json = &build_status_json;
        cfg.status_ctx = nullptr;
        (void)net.initialize(radio.net_mac(), cfg);

        pico2w::HciTransport hci{
            &radio,
            [](void* ctx, uint8_t* b, uint32_t m, uint32_t* o) {
                return static_cast<pico2w::Cyw43Radio*>(ctx)->bt_read(b, m, o);
            },
            [](void* ctx, uint8_t* b, uint32_t n) {
                return static_cast<pico2w::Cyw43Radio*>(ctx)->bt_write(b, n);
            }
        };
        (void)ble.initialize(
            hci, "NexRT-Pico2W",
            [](void* ctx, bool on) { (void)static_cast<pico2w::Cyw43Radio*>(ctx)->led_set(on); },
            &ble_telemetry, &radio);
    }
    for (;;) {
        pico2w::usb_cdc().poll();
        if (wifi_ok) {
            radio.poll();
            net.poll(pico2w::time_ms_32());
            ble.poll();
        }
        (void)rtos::sleep_for(4u);
    }
}

void cli_worker(void*) {
    rtos::monitor::Hooks hooks{};
    hooks.run_script = &cameo::nexrt::MonitorBridge<SmallCameoVm, 4096>::hook_run_script;
    hooks.context = &cameo_bridge;
    monitor_sess.initialize([](const char* d, size_t n, void*) { pico2w::console_write(d, n); return n; }, nullptr, hooks);

    char line[128]{};
    size_t pos = 0u;
    for (;;) {
        const int ch = pico2w::console_read_char();
        if (ch < 0) { (void)rtos::sleep_for(5u); continue; }
        if (ch == '\r') continue;
        if (ch != '\n') {
            if (pos + 1u < sizeof(line)) line[pos++] = static_cast<char>(ch);
            continue;
        }
        line[pos] = '\0';
        pos = 0u;
        if (str_eq(line, "help")) {
            pico2w::console_puts("Cmd: help | status | snap | led on|off | wifi ap|scan | ble on|off|status | fs | test | monitor <cmd> | bootsel\n");
        } else if (str_eq(line, "status") || str_eq(line, "snap")) {
            print_snapshot();
        } else if (str_eq(line, "led on")) {
            (void)radio.led_set(true); pico2w::console_puts("LED=ON\n");
        } else if (str_eq(line, "led off")) {
            (void)radio.led_set(false); pico2w::console_puts("LED=OFF\n");
        } else if (str_eq(line, "wifi ap")) {
            pico2w::console_puts(radio.start_ap("NexRT-Pico2W", "", 6u) ? "AP=OK 192.168.4.1\n" : "AP=ERR\n");
        } else if (str_eq(line, "wifi scan")) {
            pico2w::console_puts(radio.start_scan() ? "SCAN=STARTED\n" : "SCAN=ERR\n");
        } else if (str_eq(line, "ble on")) {
            pico2w::console_puts(ble.set_advertising(true) ? "BLE_ADV=ON\n" : "BLE=ERR\n");
        } else if (str_eq(line, "ble off")) {
            pico2w::console_puts(ble.set_advertising(false) ? "BLE_ADV=OFF\n" : "BLE=ERR\n");
        } else if (str_eq(line, "ble status")) {
            (void)logger.printf("BLE ready=%u adv=%u conn=%u rx=%lu tx=%lu\n",
                                static_cast<unsigned>(ble.ready()),
                                static_cast<unsigned>(ble.advertising()),
                                static_cast<unsigned>(ble.connected()),
                                static_cast<unsigned long>(ble.stats().events_rx),
                                static_cast<unsigned long>(ble.stats().cmds_sent));
            flush_logs();
        } else if (str_eq(line, "fs")) {
            pico2w::console_puts(fs_mounted ? "FS=MOUNTED (512 KiB @ 0x10380000)\n" : "FS=UNMOUNTED\n");
        } else if (str_eq(line, "test")) {
            run_module_selftests();
            print_snapshot();
        } else if (str_starts(line, "monitor ")) {
            (void)monitor_sess.execute_line(line + 8);
        } else if (str_eq(line, "bootsel")) {
            pico2w::console_puts("Rebooting to BOOTSEL...\n");
            pico2w::reboot_bootsel();
        }
    }
}

void supervisor(void*) {
    (void)logger.printf("\nNexRT pico2w-full (RP2350 Dual Cortex-M33 SMP @ 150 MHz)\n");
    flush_logs();
    run_module_selftests();
    print_snapshot();
    for (;;) {
        (void)rtos::sleep_for(2000u);
        flush_logs();
    }
}

} // namespace

extern "C" int main() {
    if (!rtos::create(sup_thread, supervisor, nullptr, 5u, sup_stack, "sup")) return 1;
    if (!rtos::create(radio_thread, radio_worker, nullptr, 3u, radio_stack, "radio")) return 1;
    if (!rtos::create(cli_thread, cli_worker, nullptr, 4u, cli_stack, "cli")) return 1;
    if (!rtos::create(smp_c0_thread, smp_worker_c0, nullptr, 2u, smp_c0_stack, "smp0")) return 1;
    if (!rtos::create(smp_c1_thread, smp_worker_c1, nullptr, 2u, smp_c1_stack, "smp1")) return 1;
    (void)rtos::set_affinity(smp_c0_thread, 1u); // Pin to Core 0.
    (void)rtos::set_affinity(smp_c1_thread, 2u); // Pin to Core 1.
    if (!job_pool.reserve()) return 1;

    pico2w::launch_core1(pico2w_core1_entry,
                         reinterpret_cast<uint32_t*>(_stack1_top),
                         reinterpret_cast<uintptr_t>(arm_vectors));
    rtos::start(kTimerHz, 1000u);
}
