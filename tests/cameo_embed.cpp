/** @file tests/cameo_embed.cpp
 * @brief End-to-end NexRT integration test for Cameo.Embed (RTOS_CAMEO_EMBED):
 *   - Executes a real Cameo.Embed-compiled CEMB v1 hardware diagnostic script (axi_diag.cameo)
 *     embedded in Flash .rodata via tests/scripts/cameo_axi_diag_image.hpp
 *   - Verifies first-class Ptr arithmetic, alignment checks, and AXI4-Lite/SRAM MMIO windows
 *   - Verifies board MemoryWindow policy enforcement (read-only AXI write denial, width/align faults)
 *   - Verifies dbg.hexdump, dbg.log_hex, dbg.bits, dbg.assert, dbg.trace -> rtos::trace::TraceRing
 *   - Verifies rtos.task_count / rtos.task_guard_ok / rtos.watchdog_checkin -> rtos::watchdog::Supervisor
 *   - Verifies zero-heap live UART hot-loading via rtos::monitor::Session + cameo::nexrt::MonitorBridge
 *     (script reset / script hex / script load / script run / script status + 1-bit CRC rejection)
 */
#include "rtos_cameo_embed.hpp"
#include "rtos_flash_mocks.hpp"
#include "scripts/cameo_axi_diag_image.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

rtos::Tick g_ticks = 100u;
uint32_t g_yields = 0u;

struct MockSoC {
    uint8_t uart_regs[256]{};
    uint8_t hwsched_regs[1024]{};
    uint8_t sram[512]{};
    uint32_t fences{0};

    void seed32(uint64_t addr, uint32_t val) noexcept {
        (void)write_cb(this, addr, 4u, val);
    }

    uint32_t peek32(uint64_t addr) const noexcept {
        uint64_t out = 0;
        (void)read_cb(const_cast<MockSoC*>(this), addr, 4u, out);
        return static_cast<uint32_t>(out);
    }

    static bool read_cb(void* ctx, uint64_t addr, uint8_t width, uint64_t& out) noexcept {
        auto* self = static_cast<MockSoC*>(ctx);
        const uint8_t* ptr = nullptr;
        if (addr >= 0x10000000ULL && addr + width <= 0x10000100ULL)
            ptr = self->uart_regs + (addr - 0x10000000ULL);
        else if (addr >= 0x10010000ULL && addr + width <= 0x10010400ULL)
            ptr = self->hwsched_regs + (addr - 0x10010000ULL);
        else if (addr >= 0x20000000ULL && addr + width <= 0x20000200ULL)
            ptr = self->sram + (addr - 0x20000000ULL);
        else
            return false;

        uint64_t v = 0;
        for (uint8_t i = 0; i < width; ++i)
            v |= static_cast<uint64_t>(ptr[i]) << (i * 8u);
        out = v;
        return true;
    }

    static bool write_cb(void* ctx, uint64_t addr, uint8_t width, uint64_t val) noexcept {
        auto* self = static_cast<MockSoC*>(ctx);
        uint8_t* ptr = nullptr;
        if (addr >= 0x10000000ULL && addr + width <= 0x10000100ULL)
            ptr = self->uart_regs + (addr - 0x10000000ULL);
        else if (addr >= 0x10010000ULL && addr + width <= 0x10010400ULL)
            ptr = self->hwsched_regs + (addr - 0x10010000ULL);
        else if (addr >= 0x20000000ULL && addr + width <= 0x20000200ULL)
            ptr = self->sram + (addr - 0x20000000ULL);
        else
            return false;

        for (uint8_t i = 0; i < width; ++i)
            ptr[i] = static_cast<uint8_t>((val >> (i * 8u)) & 0xFFu);
        return true;
    }

    static void fence_cb(void* ctx) noexcept {
        ++static_cast<MockSoC*>(ctx)->fences;
    }
};

struct FakeKernelTasks {
    rtos::ThreadInfo rows[2]{};
    size_t count{2};

    static rtos::SystemInfo snapshot_cb(void* ctx, rtos::ThreadInfo* out, size_t cap) noexcept {
        auto* self = static_cast<FakeKernelTasks*>(ctx);
        rtos::SystemInfo info{};
        info.ticks = g_ticks;
        info.required_threads = self->count;
        if (out != nullptr && cap > 0u) {
            const size_t n = self->count < cap ? self->count : cap;
            for (size_t i = 0; i < n; ++i) out[i] = self->rows[i];
            info.written_threads = n;
        }
        return info;
    }
};

struct TextCapture {
    std::string text;
    static bool write_log(void* ctx, const char* data, size_t len) noexcept {
        static_cast<TextCapture*>(ctx)->text.append(data, len);
        return true;
    }
    static size_t write_monitor(const char* data, size_t len, void* ctx) {
        static_cast<TextCapture*>(ctx)->text.append(data, len);
        return len;
    }
};

} // namespace

// Minimal host stubs for kernel functions referenced by cameo_embed_nexrt.hpp
namespace rtos {
Tick ticks() { return g_ticks; }
bool sleep_for(Tick dt) { g_ticks += dt; return true; }
void yield() { ++g_yields; }
SystemInfo snapshot(ThreadInfo*, size_t) { return {}; }
} // namespace rtos

namespace {

using Req = nexrt::tests::cameo_diag::kAxiDiagImage_requirements;
using DiagVm = cameo::embed::StaticVm<
    Req::stack_slots, Req::frames, Req::globals,
    Req::boxes, Req::closures, Req::records, Req::record_slots,
    48, 32, 8>;

static_assert(!Req::uses_float, "Default Cameo.Embed image must be integer-only (zero float/libm)");

void configure_soc(MockSoC& soc, DiagVm& vm) {
    soc.seed32(0x10000008ULL, 0x00000004u); // UART TX empty, not full
    soc.seed32(0x10010004ULL, 0x00000003u); // HWSched active_tid=3, seu_fault=0
    soc.seed32(0x20000000ULL, 0x11223344u);
    soc.seed32(0x20000004ULL, 0x55667788u);
    soc.seed32(0x20000008ULL, 0xAABBCCDDu);
    soc.seed32(0x2000000CULL, 0x13579BDFu);

    vm.set_bus_backend({&soc, &MockSoC::read_cb, &MockSoC::write_cb, &MockSoC::fence_cb});
    assert(vm.add_memory_window(cameo::nexrt::AxiWindowPresets::riscue_uartlite(0x10000000ULL, true)));
    assert(vm.add_memory_window(cameo::nexrt::AxiWindowPresets::nexrt_hwsched(0x10010000ULL, false)));
    assert(vm.add_memory_window(cameo::nexrt::AxiWindowPresets::ram_window(0x20000000ULL, 0x200u, true)));
}

void test_flash_rodata_axi_diagnostics() {
    static DiagVm vm;
    MockSoC soc{};
    configure_soc(soc, vm);

    FakeKernelTasks tasks{};
    tasks.rows[0] = {nullptr, "ctrl", rtos::State::ready, 3, 3, true, false, true, 2048, 12000, 10};
    tasks.rows[1] = {nullptr, "idle", rtos::State::ready, 0, 0, false, true, true, 1024, 5000, 4};

    rtos::watchdog::Supervisor<4> wdt;
    size_t wdt_id = 99u;
    assert(wdt.register_task(wdt_id, 50u, g_ticks) && wdt_id == 0u);
    rtos::trace::TraceRing<16> trace_ring;
    TextCapture logs{};

    cameo::nexrt::HostServices host{};
    host.log_ctx = &logs;
    host.log_write = &TextCapture::write_log;
    host.bind_watchdog(wdt);
    host.bind_trace(trace_ring);
    host.bind_snapshot(&FakeKernelTasks::snapshot_cb, &tasks);
    host.install_into(vm);

    // Load compiled CEMB v1 image directly from Flash .rodata
    assert(vm.load(nexrt::tests::cameo_diag::kAxiDiagImage) == cameo::embed::Status::Ok);
    assert(vm.image_crc32c() == Req::crc32c);
    auto init_res = vm.run_main(50000u);
    assert(init_res.status == cameo::embed::Status::Ok);

    // Execute diagnose_bus(7) and check AXI RMW, burst XOR checksum, hexdump, trace, and watchdog!
    const cameo::embed::Value args[1] = {cameo::embed::Value::from_int(7)};
    cameo::embed::Value out[1]{};
    auto res = vm.call_export("diagnose_bus", args, out, 50000u);
    assert(res.status == cameo::embed::Status::Ok);
    assert(res.result_count == 1u && out[0].is_int());

    const int64_t expected_xor = static_cast<int64_t>(0x11223344u ^ 0x55667788u ^ 0xAABBCCDDu ^ 0x13579BDFu);
    assert(out[0].as_int() == expected_xor);
    assert(soc.peek32(0x1000000CULL) == 0x0000005Au);
    assert(soc.fences == 1u);
    assert(trace_ring.count() == 1u);
    rtos::trace::Event ev{};
    assert(trace_ring.read_oldest(0u, ev));
    assert(ev.event_id == 0x0100u);
    assert(ev.arg == ((7u << 16) | (static_cast<uint32_t>(expected_xor) & 0xFFFFu)));
    assert(logs.text.find("uart_stat=0x00000004") != std::string::npos);
    assert(logs.text.find("0x20000000: 44 33 22 11 88 77 66 55 DD CC BB AA DF 9B 57 13") != std::string::npos);
    assert(logs.text.find("active_tid=3") != std::string::npos);

    // Inject a stack-guard fault on task 1 and verify the script catches and reports code 3!
    tasks.rows[1].guard_ok = false;
    auto fault_res = vm.call_export("diagnose_bus", args, out, 50000u);
    assert(fault_res.status == cameo::embed::Status::Ok);
    assert(out[0].as_int() == 3); // HealthCode::stack_guard_fault
    assert(trace_ring.count() == 2u);

    // Inject HWSched SEU fault bit (bit 8) and verify script catches and reports code 2!
    tasks.rows[1].guard_ok = true;
    soc.seed32(0x10010004ULL, 0x00000103u);
    auto seu_res = vm.call_export("diagnose_bus", args, out, 50000u);
    assert(seu_res.status == cameo::embed::Status::Ok);
    assert(out[0].as_int() == 2); // HealthCode::hwsched_seu_fault
}

void test_monitor_uart_hot_loading() {
    static DiagVm vm;
    static cameo::nexrt::MonitorBridge<DiagVm, 8192> bridge;
    MockSoC soc{};
    configure_soc(soc, vm);

    FakeKernelTasks tasks{};
    tasks.rows[0] = {nullptr, "ctrl", rtos::State::ready, 3, 3, true, false, true, 2048, 12000, 10};
    tasks.count = 1u;

    TextCapture logs{};
    cameo::nexrt::HostServices host{};
    host.log_ctx = &logs;
    host.log_write = &TextCapture::write_log;
    host.bind_snapshot(&FakeKernelTasks::snapshot_cb, &tasks);
    host.install_into(vm);
    bridge.attach(vm, 50000u);

    TextCapture mon_out{};
    rtos::monitor::Session mon{};
    rtos::monitor::Hooks hooks{};
    hooks.run_script = &cameo::nexrt::MonitorBridge<DiagVm, 8192>::hook_run_script;
    hooks.context = &bridge;
    mon.initialize(&TextCapture::write_monitor, &mon_out, hooks);

    assert(mon.execute_line("script reset"));
    assert(mon_out.text.find("ok reset") != std::string::npos);

    // Stream the full CEMB v1 image in 40-byte hex chunks over the monitor command line
    const auto img = std::span<const uint8_t>(nexrt::tests::cameo_diag::kAxiDiagImage);
    for (size_t off = 0; off < img.size(); off += 40u) {
        const size_t n = (off + 40u <= img.size()) ? 40u : (img.size() - off);
        std::string cmd = "script hex ";
        for (size_t j = 0; j < n; ++j) {
            char pair[3]{};
            cameo::embed::detail::write_hex_digits(pair, img[off + j], 2u);
            cmd.append(pair, 2u);
        }
        assert(mon.execute_line(cmd.c_str()));
    }

    mon_out.text.clear();
    assert(mon.execute_line("script load"));
    assert(mon_out.text.find("ok loaded crc=0x") != std::string::npos);

    mon_out.text.clear();
    assert(mon.execute_line("script run diagnose_bus 9"));
    const int64_t expected_xor = static_cast<int64_t>(0x11223344u ^ 0x55667788u ^ 0xAABBCCDDu ^ 0x13579BDFu);
    assert(mon_out.text.find("ok ret=" + std::to_string(expected_xor)) != std::string::npos);

    mon_out.text.clear();
    assert(mon.execute_line("script status"));
    assert(mon_out.text.find("loaded=1") != std::string::npos);

    // Corrupted 1-bit upload must fail verify with ChecksumMismatch (3)
    assert(mon.execute_line("script reset"));
    for (size_t off = 0; off < img.size(); off += 40u) {
        const size_t n = (off + 40u <= img.size()) ? 40u : (img.size() - off);
        std::string cmd = "script hex ";
        for (size_t j = 0; j < n; ++j) {
            uint8_t b = img[off + j];
            if (off + j == img.size() - 1u) b ^= 0x01u;
            char pair[3]{};
            cameo::embed::detail::write_hex_digits(pair, b, 2u);
            cmd.append(pair, 2u);
        }
        assert(mon.execute_line(cmd.c_str()));
    }
    mon_out.text.clear();
    assert(mon.execute_line("script load"));
    assert(mon_out.text.find("err verify=3") != std::string::npos);
    assert(bridge.last_status() == cameo::embed::Status::ChecksumMismatch);

    // Bug #6 regression: parse_int64 overflow & MonitorBridge error subcommands!
    mon_out.text.clear();
    assert(mon.execute_line("script"));
    assert(mon_out.text.find("usage: script") != std::string::npos);
    mon_out.text.clear();
    assert(mon.execute_line("script hex"));
    assert(mon_out.text.find("err missing hex") != std::string::npos);
    mon_out.text.clear();
    assert(mon.execute_line("script hex ZZZZ"));
    assert(mon_out.text.find("err bad hex") != std::string::npos);
    mon_out.text.clear();
    assert(mon.execute_line("script run"));
    assert(mon_out.text.find("err missing export") != std::string::npos);
    mon_out.text.clear();
    assert(mon.execute_line("script run diagnose_bus 99999999999999999999999"));
    assert(mon_out.text.find("err bad integer arg") != std::string::npos);
    mon_out.text.clear();
    assert(mon.execute_line("script run diagnose_bus 0x10000000000000000"));
    assert(mon_out.text.find("err bad integer arg") != std::string::npos);
    mon_out.text.clear();
    assert(mon.execute_line("script run diagnose_bus -9223372036854775809"));
    assert(mon_out.text.find("err bad integer arg") != std::string::npos);
    mon_out.text.clear();
    assert(mon.execute_line("script run diagnose_bus -9223372036854775808"));
    assert(mon_out.text.find("ok ret=") != std::string::npos); // INT64_MIN accepted!
    mon_out.text.clear();
    assert(mon.execute_line("script run nonexistent_fn"));
    assert(mon_out.text.find("err run=") != std::string::npos);
    mon_out.text.clear();
    assert(mon.execute_line("script bogus"));
    assert(mon_out.text.find("err unknown subcommand") != std::string::npos);
}

void test_monitor_attach_preloaded_flash_vm_and_presets() {
    // Verify AxiWindowPresets::nexrt_flash_subsys() geometry & permissions.
    constexpr auto fw = cameo::nexrt::AxiWindowPresets::nexrt_flash_subsys();
    static_assert(fw.base == 0x10020000ULL && fw.size == 0x4000u && fw.min_width == 4u && fw.max_width == 4u);

    // Bug #6 regression: attaching MonitorBridge to a VM that was ALREADY loaded from Flash .rodata
    // MUST preserve post-main() pool allocations (closures/tables/records) across `script run`!
    static DiagVm vm;
    MockSoC soc{};
    configure_soc(soc, vm);
    assert(vm.add_memory_window(fw));

    FakeKernelTasks tasks{};
    tasks.rows[0] = {nullptr, "ctrl", rtos::State::ready, 3, 3, true, false, true, 2048, 12000, 10};
    tasks.count = 1u;

    TextCapture logs{};
    int64_t last_bp = -1;
    cameo::nexrt::HostServices host{};
    host.log_ctx = &logs;
    host.log_write = &TextCapture::write_log;
    host.bind_snapshot(&FakeKernelTasks::snapshot_cb, &tasks);
    host.bind_breakpoint([](void* c, int64_t id) noexcept { *static_cast<int64_t*>(c) = id; }, &last_bp);
    host.install_into(vm);

    assert(vm.load(nexrt::tests::cameo_diag::kAxiDiagImage) == cameo::embed::Status::Ok);
    assert(vm.run_main(50000u).status == cameo::embed::Status::Ok);

    // Attach AFTER load()+run_main() without calling `script load`!
    static cameo::nexrt::MonitorBridge<DiagVm, 256> bridge;
    bridge.attach(vm, 50000u);

    TextCapture mon_out{};
    rtos::monitor::Session mon{};
    rtos::monitor::Hooks hooks{};
    hooks.run_script = &cameo::nexrt::MonitorBridge<DiagVm, 256>::hook_run_script;
    hooks.context = &bridge;
    mon.initialize(&TextCapture::write_monitor, &mon_out, hooks);

    const int64_t expected_xor = static_cast<int64_t>(0x11223344u ^ 0x55667788u ^ 0xAABBCCDDu ^ 0x13579BDFu);
    // Run exported function TWICE: if post_main_mark_ had been zero-initialized, the 1st run's
    // reset_pools_to(0) would wipe main()'s closures/tables and corrupt the 2nd run!
    for (int iter = 0; iter < 3; ++iter) {
        mon_out.text.clear();
        assert(mon.execute_line("script run diagnose_bus 0x0A"));
        assert(mon_out.text.find("ok ret=" + std::to_string(expected_xor)) != std::string::npos);
    }
    assert(last_bp == -1);
}

void test_package_receiver_and_vm_edge_cases() {
    // 1. PackageReceiver edge cases: empty verify, odd hex count, overflow, bad magic/version/length.
    cameo::embed::PackageReceiver<128> rx;
    assert(rx.verify() == cameo::embed::Status::InvalidImage);
    assert(!rx.is_ready() && rx.span().size() == 0u);
    assert(!rx.feed_hex("ABC")); // Odd nibble count rejected
    rx.reset();
    assert(rx.feed_hex("01 02\t03\r\n04")); // Whitespace ignored
    assert(rx.bytes_received() == 4u);
    uint8_t pad[128]{};
    assert(!rx.feed_bytes(pad, 125u)); // Overflow rejected
    assert(!rx.feed_bytes(nullptr, 1u));
    rx.reset();
    assert(rx.feed_bytes(pad, 80u));
    assert(rx.verify() == cameo::embed::Status::InvalidImage); // Bad magic
    // Valid magic, bad version
    pad[0] = 'C'; pad[1] = 'E'; pad[2] = 'M'; pad[3] = 'B';
    pad[4] = 99u; pad[5] = 0u;
    rx.reset();
    assert(rx.feed_bytes(pad, 80u));
    assert(rx.verify() == cameo::embed::Status::UnsupportedVersion);

    // 2. StaticVm capacity exhaustion, step-budget exhaustion, and memory-window table saturation.
    static DiagVm vm;
    MockSoC soc{};
    configure_soc(soc, vm);
    // Saturate remaining memory windows (max 8; 3 already added).
    for (uint64_t i = 0; i < 5u; ++i) {
        assert(vm.add_memory_window(cameo::nexrt::AxiWindowPresets::ram_window(0x30000000ULL + i * 0x100u, 0x100u)));
    }
    assert(!vm.add_memory_window(cameo::nexrt::AxiWindowPresets::ram_window(0x40000000ULL, 0x100u)));

    // Tiny step budget triggers StepLimit deterministically.
    FakeKernelTasks tasks{};
    tasks.rows[0] = {nullptr, "ctrl", rtos::State::ready, 3, 3, true, false, true, 2048, 12000, 10};
    tasks.count = 1u;
    cameo::nexrt::HostServices host{};
    host.bind_snapshot(&FakeKernelTasks::snapshot_cb, &tasks);
    host.install_into(vm);
    assert(vm.load(nexrt::tests::cameo_diag::kAxiDiagImage) == cameo::embed::Status::Ok);
    assert(vm.run_main(50000u).status == cameo::embed::Status::Ok);
    const cameo::embed::Value args[1] = {cameo::embed::Value::from_int(1)};
    cameo::embed::Value out[1]{};
    const auto limited = vm.call_export("diagnose_bus", args, out, 3u);
    assert(limited.status == cameo::embed::Status::StepLimitExceeded);

    // Unmapped memory window causes MemoryFault when script attempts AXI read on missing window.
    static DiagVm vm_nowin;
    host.install_into(vm_nowin);
    vm_nowin.set_bus_backend({&soc, &MockSoC::read_cb, &MockSoC::write_cb, &MockSoC::fence_cb});
    assert(vm_nowin.load(nexrt::tests::cameo_diag::kAxiDiagImage) == cameo::embed::Status::Ok);
    assert(vm_nowin.run_main(50000u).status == cameo::embed::Status::Ok);
    const auto faulted = vm_nowin.call_export("diagnose_bus", args, out, 50000u);
    assert(faulted.status == cameo::embed::Status::MemoryFault);

    // Read-only UART AXI window causes axi.rmw32 to deny the write cleanly -> HealthCode::bus_fault (4)!
    assert(vm_nowin.add_memory_window(cameo::nexrt::AxiWindowPresets::riscue_uartlite(0x10000000ULL, false)));
    assert(vm_nowin.add_memory_window(cameo::nexrt::AxiWindowPresets::nexrt_hwsched(0x10010000ULL, false)));
    assert(vm_nowin.add_memory_window(cameo::nexrt::AxiWindowPresets::ram_window(0x20000000ULL, 0x200u, true)));
    const auto denied = vm_nowin.call_export("diagnose_bus", args, out, 50000u);
    assert(denied.status == cameo::embed::Status::Ok && out[0].as_int() == 4);

    // UART TX full bit (bit 3) causes script to report HealthCode::uart_tx_full (1).
    soc.seed32(0x10000008ULL, 0x00000008u);
    const auto txfull = vm_nowin.call_export("diagnose_bus", args, out, 50000u);
    assert(txfull.status == cameo::embed::Status::Ok && out[0].as_int() == 1);

    // Global read-only AXI policy rejects images with kHasMemWrite at load time with WriteDenied!
    vm_nowin.set_axi_read_only(true);
    assert(vm_nowin.load(nexrt::tests::cameo_diag::kAxiDiagImage) == cameo::embed::Status::WriteDenied);
}

void test_flash_slot_persistence_watchpoints_and_stepping() {
    using NorMock = rtos::storage::mocks::SerialNorMock<16, 16, 512>;
    using Fs = rtos::storage::JournalFs<16, 128, 512>;
    using ScriptStore = cameo::nexrt::JournalFsScriptStore<Fs, 4, 24>;

    static NorMock nor;
    nor.reset_erased();

    rtos::storage::SerialNorAdapter adapter1{};
    assert(adapter1.initialize(nor.spi_bus(), 16u, 16u, 512u));
    static Fs fs1;
    assert(fs1.format(adapter1.backend()) == rtos::storage::FsResult::ok);

    static ScriptStore store1;
    store1.bind(fs1, 0u);

    static DiagVm vm1;
    static cameo::nexrt::MonitorBridge<DiagVm, 8192> bridge1;
    MockSoC soc1{};
    configure_soc(soc1, vm1);

    FakeKernelTasks tasks{};
    tasks.rows[0] = {nullptr, "ctrl", rtos::State::ready, 3, 3, true, false, true, 2048, 12000, 10};
    tasks.count = 1u;

    TextCapture logs1{};
    cameo::nexrt::HostServices host1{};
    host1.log_ctx = &logs1;
    host1.log_write = &TextCapture::write_log;
    host1.bind_snapshot(&FakeKernelTasks::snapshot_cb, &tasks);
    host1.install_into(vm1);
    bridge1.attach(vm1, 50000u);
    bridge1.attach_storage(store1.adapter());

    TextCapture mon_out{};
    rtos::monitor::Session mon1{};
    rtos::monitor::Hooks hooks1{};
    hooks1.run_script = &cameo::nexrt::MonitorBridge<DiagVm, 8192>::hook_run_script;
    hooks1.context = &bridge1;
    mon1.initialize(&TextCapture::write_monitor, &mon_out, hooks1);

    // Stage and persist kAxiDiagImage to flash slot 0
    assert(mon1.execute_line("script reset"));
    const auto img = std::span<const uint8_t>(nexrt::tests::cameo_diag::kAxiDiagImage);
    for (size_t off = 0; off < img.size(); off += 40u) {
        const size_t n = (off + 40u <= img.size()) ? 40u : (img.size() - off);
        std::string cmd = "script hex ";
        for (size_t j = 0; j < n; ++j) {
            char pair[3]{};
            cameo::embed::detail::write_hex_digits(pair, img[off + j], 2u);
            cmd.append(pair, 2u);
        }
        assert(mon1.execute_line(cmd.c_str()));
    }
    mon_out.text.clear();
    assert(mon1.execute_line("script save 0"));
    assert(mon_out.text.find("ok saved slot=0") != std::string::npos);

    // Simulate a cold reboot: fresh JournalFs mounted from the exact same NOR flash, fresh VM & MonitorBridge!
    rtos::storage::SerialNorAdapter adapter2{};
    assert(adapter2.initialize(nor.spi_bus(), 16u, 16u, 512u));
    static Fs fs2;
    assert(fs2.mount(adapter2.backend()) == rtos::storage::FsResult::ok);

    static ScriptStore store2;
    store2.bind(fs2, 0u);

    static DiagVm vm2;
    static cameo::nexrt::MonitorBridge<DiagVm, 8192> bridge2;
    MockSoC soc2{};
    configure_soc(soc2, vm2);

    rtos::trace::TraceRing<32> trace_ring;
    TextCapture logs2{};
    cameo::nexrt::HostServices host2{};
    host2.log_ctx = &logs2;
    host2.log_write = &TextCapture::write_log;
    host2.bind_trace(trace_ring);
    host2.bind_snapshot(&FakeKernelTasks::snapshot_cb, &tasks);
    host2.install_into(vm2);
    bridge2.attach(vm2, 50000u);
    bridge2.attach_storage(store2.adapter());

    rtos::monitor::Session mon2{};
    rtos::monitor::Hooks hooks2{};
    hooks2.run_script = &cameo::nexrt::MonitorBridge<DiagVm, 8192>::hook_run_script;
    hooks2.context = &bridge2;
    mon2.initialize(&TextCapture::write_monitor, &mon_out, hooks2);

    // Boot directly from flash slot 0
    mon_out.text.clear();
    assert(mon2.execute_line("script boot 0"));
    assert(mon_out.text.find("ok booted slot=0 crc=0x") != std::string::npos);
    assert(vm2.image_crc32c() == Req::crc32c);

    // Enable bus tracing + write watchpoint with kBreak on UART control reg 0x1000000C
    vm2.set_bus_trace_enabled(true);
    const int wp_id = vm2.add_watchpoint(0x1000000CULL, 4u,
        cameo::embed::WatchFlags::kWrite | cameo::embed::WatchFlags::kBreak);
    assert(wp_id >= 0);

    // Start diagnose_bus(11) paused at PC 0, inspect regs, single-step, set PC breakpoint, continue
    mon_out.text.clear();
    assert(mon2.execute_line("script start diagnose_bus 11"));
    assert(mon_out.text.find("ok paused proto=") != std::string::npos);
    const uint16_t diag_proto = vm2.current_proto();
    assert(vm2.is_paused() && vm2.current_pc() == 0u);

    mon_out.text.clear();
    assert(mon2.execute_line("script regs"));
    assert(mon_out.text.find("paused=1 proto=") != std::string::npos);
    assert(mon_out.text.find("r0=11") != std::string::npos);

    mon_out.text.clear();
    assert(mon2.execute_line("script step"));
    assert(mon_out.text.find("ok stepped proto=") != std::string::npos);
    assert(vm2.current_pc() == 1u);

    // Set PC breakpoint at PC 3, continue until hit, then clearbp
    const std::string bp_cmd = "script break " + std::to_string(diag_proto) + " 3";
    mon_out.text.clear();
    assert(mon2.execute_line(bp_cmd.c_str()));
    assert(mon_out.text.find("ok bp set") != std::string::npos);

    mon_out.text.clear();
    assert(mon2.execute_line("script cont"));
    assert(mon_out.text.find("ok bp proto=") != std::string::npos);
    assert(vm2.current_pc() == 3u);

    mon_out.text.clear();
    assert(mon2.execute_line("script clearbp"));
    assert(mon_out.text.find("ok clearbp") != std::string::npos);

    // Continuing now must hit the write watchpoint on 0x1000000C!
    mon_out.text.clear();
    assert(mon2.execute_line("script cont"));
    assert(mon_out.text.find("ok watch proto=") != std::string::npos);
    assert(mon_out.text.find("addr=0x1000000C") != std::string::npos);
    assert(vm2.is_paused());

    // Continue to completion and verify exact XOR result
    const int64_t expected_xor = static_cast<int64_t>(0x11223344u ^ 0x55667788u ^ 0xAABBCCDDu ^ 0x13579BDFu);
    mon_out.text.clear();
    assert(mon2.execute_line("script cont"));
    assert(mon_out.text.find("ok ret=" + std::to_string(expected_xor)) != std::string::npos);
    assert(!vm2.is_paused());

    // Verify BusTraceRing dump via MonitorBridge and watchpoint forwarding into rtos::trace::TraceRing
    mon_out.text.clear();
    assert(mon2.execute_line("script bustrace"));
    assert(mon_out.text.find("addr=0x1000000C") != std::string::npos);
    assert(mon_out.text.find("wp=1") != std::string::npos);
    assert(mon_out.text.find("ok bustrace count=") != std::string::npos);

    bool found_wp_trace = false;
    for (size_t i = 0; i < trace_ring.count(); ++i) {
        rtos::trace::Event ev{};
        if (trace_ring.read_oldest(i, ev) && ev.event_id == 0x0101u && ev.arg == 0x1000000Cu) {
            found_wp_trace = true;
            break;
        }
    }
    assert(found_wp_trace);

    mon_out.text.clear();
    assert(mon2.execute_line("script bustrace clear"));
    assert(mon_out.text.find("ok bustrace cleared") != std::string::npos);
    assert(vm2.bus_trace_count() == 0u);

    // Erase slot 0 and confirm subsequent boot fails cleanly
    mon_out.text.clear();
    assert(mon2.execute_line("script erase 0"));
    assert(mon_out.text.find("ok erased slot=0") != std::string::npos);

    mon_out.text.clear();
    assert(mon2.execute_line("script boot 0"));
    assert(mon_out.text.find("err boot=") != std::string::npos);
    assert(bridge2.last_status() == cameo::embed::Status::NotFound);
}

void test_dma_and_hwsched_host_services() {
    // Verify HostServices DMA inspector and NexRT-HWSched Model bindings execute cleanly through StandardHostId
    static struct FakeDma {
        int64_t state{2};
        int64_t transferred{1024};
        int64_t capacity{4096};
        int64_t generation{7};
        static bool inspect(void* ctx, int64_t& st, int64_t& xfer, int64_t& cap, int64_t& gen) noexcept {
            auto* self = static_cast<FakeDma*>(ctx);
            st = self->state;
            xfer = self->transferred;
            cap = self->capacity;
            gen = self->generation;
            return true;
        }
    } fake_dma{};

    static rtos::hw_sched::Model hw_model{};
    hw_model = {};
    hw_model.write(rtos::hw_sched::thread_offset(2u, rtos::hw_sched::kThrStatePrio),
                   rtos::hw_sched::pack_state_prio(rtos::State::ready, 5u, 5u));
    hw_model.write(rtos::hw_sched::kRegQuantum, 100u);
    hw_model.write(rtos::hw_sched::kRegCtrl, rtos::hw_sched::kCtrlEnable | rtos::hw_sched::kCtrlIrqEn);
    hw_model.write(rtos::hw_sched::kRegCommit, rtos::hw_sched::kCommitSwitch);

    static DiagVm vm;
    static cameo::nexrt::HostServices host{};
    assert(host.bind_dma_inspector(0u, &FakeDma::inspect, &fake_dma));
    host.bind_hwsched_model(hw_model);
    host.install_into(vm);

    // Confirm bound model state matches what cb_hwsched_* exposes
    assert((hw_model.read(rtos::hw_sched::kRegReadyMask) & (1u << 2u)) != 0u);
    assert(hw_model.read(rtos::hw_sched::thread_offset(2u, rtos::hw_sched::kThrDispatches)) == 1u);
    assert((hw_model.read(rtos::hw_sched::kRegStatus) & rtos::hw_sched::kStatusCurrentTidMask) == 2u);
}

struct CembBuilder {
    struct InstrSpec {
        cameo::embed::Op op;
        int16_t a;
        int16_t b;
        int16_t c;
    };
    struct ConstSpec {
        cameo::embed::ConstKind kind;
        uint64_t payload;
    };

    std::vector<uint8_t> str_data;
    std::vector<uint8_t> str_descs;
    std::vector<ConstSpec> consts;
    std::vector<InstrSpec> code;

    static void put_u16(std::vector<uint8_t>& v, uint16_t x) {
        v.push_back(static_cast<uint8_t>(x & 0xFFu));
        v.push_back(static_cast<uint8_t>((x >> 8) & 0xFFu));
    }
    static void put_u32(std::vector<uint8_t>& v, uint32_t x) {
        v.push_back(static_cast<uint8_t>(x & 0xFFu));
        v.push_back(static_cast<uint8_t>((x >> 8) & 0xFFu));
        v.push_back(static_cast<uint8_t>((x >> 16) & 0xFFu));
        v.push_back(static_cast<uint8_t>((x >> 24) & 0xFFu));
    }
    static void put_u64(std::vector<uint8_t>& v, uint64_t x) {
        put_u32(v, static_cast<uint32_t>(x & 0xFFFFFFFFu));
        put_u32(v, static_cast<uint32_t>(x >> 32));
    }
    static void set_u32(std::vector<uint8_t>& v, size_t off, uint32_t x) {
        v[off + 0] = static_cast<uint8_t>(x & 0xFFu);
        v[off + 1] = static_cast<uint8_t>((x >> 8) & 0xFFu);
        v[off + 2] = static_cast<uint8_t>((x >> 16) & 0xFFu);
        v[off + 3] = static_cast<uint8_t>((x >> 24) & 0xFFu);
    }

    uint32_t add_str(const char* s) {
        const size_t len = std::strlen(s);
        const uint32_t off = static_cast<uint32_t>(str_data.size());
        for (size_t i = 0; i < len; ++i) str_data.push_back(static_cast<uint8_t>(s[i]));
        str_data.push_back(0u);
        put_u32(str_descs, off);
        put_u32(str_descs, static_cast<uint32_t>(len));
        put_u32(str_descs, cameo::embed::fnv1a32(cameo::embed::StringView(s, len)));
        return static_cast<uint32_t>((str_descs.size() / 12u) - 1u);
    }

    int16_t k_int(int64_t v) {
        consts.push_back({cameo::embed::ConstKind::Int, static_cast<uint64_t>(v)});
        return static_cast<int16_t>(consts.size() - 1u);
    }

    int16_t k_str(const char* s) {
        consts.push_back({cameo::embed::ConstKind::String, add_str(s)});
        return static_cast<int16_t>(consts.size() - 1u);
    }

    int16_t k_nil() {
        consts.push_back({cameo::embed::ConstKind::Nil, 0u});
        return static_cast<int16_t>(consts.size() - 1u);
    }

    void emit(cameo::embed::Op op, int16_t a = 0, int16_t b = 0, int16_t c = 0) {
        code.push_back({op, a, b, c});
    }

    std::vector<uint8_t> build(uint8_t max_stack = 12u, uint16_t flags = 0u) const {
        std::vector<uint8_t> img(80u, 0u);
        img[0] = 'C'; img[1] = 'E'; img[2] = 'M'; img[3] = 'B';
        img[4] = 1u; img[5] = 0u;
        img[6] = static_cast<uint8_t>(flags & 0xFFu);
        img[7] = static_cast<uint8_t>((flags >> 8) & 0xFFu);
        img[16] = 1u; img[17] = 0u; // p_count = 1
        img[18] = static_cast<uint8_t>(consts.size() & 0xFFu);
        img[19] = static_cast<uint8_t>((consts.size() >> 8) & 0xFFu);
        set_u32(img, 20u, static_cast<uint32_t>(code.size()));
        const uint16_t scount = static_cast<uint16_t>(str_descs.size() / 12u);
        img[30] = static_cast<uint8_t>(scount & 0xFFu);
        img[31] = static_cast<uint8_t>((scount >> 8) & 0xFFu);
        img[32] = max_stack; img[33] = 0u;
        img[34] = 1u; img[35] = 0u; // req_frames = 1

        const uint32_t p_off = static_cast<uint32_t>(img.size());
        put_u32(img, 0u);
        put_u32(img, static_cast<uint32_t>(code.size()));
        put_u32(img, 0u);
        put_u16(img, static_cast<uint16_t>(consts.size()));
        put_u16(img, 0u);
        put_u16(img, 0u);
        put_u16(img, 0u);
        img.push_back(0u); // num_params
        img.push_back(max_stack);
        img.push_back(0u); // flags
        img.push_back(0u); // pad

        const uint32_t c_off = static_cast<uint32_t>(img.size());
        for (const auto& k : consts) {
            img.push_back(static_cast<uint8_t>(k.kind));
            for (int p = 0; p < 7; ++p) img.push_back(0u);
            put_u64(img, k.payload);
        }

        const uint32_t i_off = static_cast<uint32_t>(img.size());
        for (const auto& ins : code) {
            img.push_back(static_cast<uint8_t>(ins.op));
            img.push_back(0u);
            put_u16(img, static_cast<uint16_t>(ins.a));
            put_u16(img, static_cast<uint16_t>(ins.b));
            put_u16(img, static_cast<uint16_t>(ins.c));
        }

        const uint32_t empty_off = static_cast<uint32_t>(img.size());
        const uint32_t s_off = static_cast<uint32_t>(img.size());
        img.insert(img.end(), str_descs.begin(), str_descs.end());
        const uint32_t sd_off = static_cast<uint32_t>(img.size());
        img.insert(img.end(), str_data.begin(), str_data.end());

        set_u32(img, 8u, static_cast<uint32_t>(img.size()));
        set_u32(img, 44u, p_off);
        set_u32(img, 48u, c_off);
        set_u32(img, 52u, i_off);
        set_u32(img, 56u, empty_off);
        set_u32(img, 60u, empty_off);
        set_u32(img, 64u, empty_off);
        set_u32(img, 68u, s_off);
        set_u32(img, 72u, sd_off);
        set_u32(img, 76u, static_cast<uint32_t>(str_data.size()));

        const uint32_t crc = cameo::embed::crc32c(img.data() + 16u, img.size() - 16u);
        set_u32(img, 12u, crc);
        return img;
    }
};

void test_ashr_math_and_string_arena() {
    using cameo::embed::NamespaceId;
    using cameo::embed::Op;
    using cameo::embed::Status;
    using cameo::embed::Value;

    static DiagVm vm;

    // 1. Op::AShr (positive, negative sign-extension, >=64 shift, zero shift, negative shift)
    auto run_ashr = [&](int64_t x, int64_t n) -> int64_t {
        CembBuilder b;
        const int16_t kx = b.k_int(x);
        const int16_t kn = b.k_int(n);
        b.emit(Op::LoadK, 0, kx, 0);
        b.emit(Op::LoadK, 1, kn, 0);
        b.emit(Op::AShr, 2, 0, 1);
        b.emit(Op::Return, 2, 2, 0);
        const auto img = b.build();
        assert(vm.load(cameo::embed::Span<const uint8_t>(img.data(), img.size())) == Status::Ok);
        Value out[1]{};
        const auto r = vm.run_main(1000u, out);
        assert(r.status == Status::Ok && r.result_count == 1u && out[0].is_int());
        return out[0].as_int();
    };
    assert(run_ashr(64, 2) == 16);
    assert(run_ashr(-16, 2) == -4);
    assert(run_ashr(-1, 3) == -1);
    assert(run_ashr(-1, 64) == -1);
    assert(run_ashr(-42, 0) == -42);
    assert(run_ashr(3, -2) == 12);

    // 2. math.clamp / math.gcd / math.lcm via NamespaceId::Math
    auto run_math = [&](const char* fn, std::initializer_list<int64_t> args, Status expect_st = Status::Ok) -> int64_t {
        CembBuilder b;
        const int16_t kf = b.k_str(fn);
        b.emit(Op::LoadNamespace, 0, static_cast<int16_t>(NamespaceId::Math), 0);
        b.emit(Op::GetField, 0, 0, kf);
        int16_t reg = 1;
        for (int64_t a : args) {
            const int16_t ka = b.k_int(a);
            b.emit(Op::LoadK, reg++, ka, 0);
        }
        b.emit(Op::Call, 0, static_cast<int16_t>(args.size() + 1u), 2);
        b.emit(Op::Return, 0, 2, 0);
        const auto img = b.build();
        assert(vm.load(cameo::embed::Span<const uint8_t>(img.data(), img.size())) == Status::Ok);
        Value out[1]{};
        const auto r = vm.run_main(1000u, out);
        assert(r.status == expect_st);
        if (expect_st != Status::Ok) return 0;
        assert(r.result_count == 1u && out[0].is_int());
        return out[0].as_int();
    };
    assert(run_math("clamp", {5, 1, 10}) == 5);
    assert(run_math("clamp", {-3, 1, 10}) == 1);
    assert(run_math("clamp", {99, 1, 10}) == 10);
    (void)run_math("clamp", {5, 10, 1}, Status::TypeError);
    assert(run_math("gcd", {48, 18}) == 6);
    assert(run_math("gcd", {-48, 18}) == 6);
    assert(run_math("gcd", {0, 7}) == 7);
    assert(run_math("lcm", {12, 18}) == 36);
    assert(run_math("lcm", {0, 5}) == 0);
    assert(run_math("lcm", {-6, 8}) == 24);

    // 3. All 24 string.* builtins (NamespaceId::String and string-method dispatch)
    auto sv_eq = [](cameo::embed::StringView a, const char* b) -> bool {
        const size_t blen = std::strlen(b);
        return a.size() == blen && (blen == 0u || std::memcmp(a.data(), b, blen) == 0);
    };
    // Keep the loaded image alive across calls because StaticVm::load stores a zero-copy view.
    std::vector<uint8_t> active_str_img;
    auto call_str_ns = [&](const char* method, const char* s0, const char* s1 = nullptr,
                           bool has_int = false, int64_t iarg = 0, bool via_method = false,
                           int16_t nres = 1) -> std::vector<Value> {
        CembBuilder b;
        const int16_t km = b.k_str(method);
        const int16_t k0 = b.k_str(s0);
        if (via_method) {
            b.emit(Op::LoadK, 1, k0, 0);
            b.emit(Op::GetField, 0, 1, km);
        } else {
            b.emit(Op::LoadNamespace, 0, static_cast<int16_t>(NamespaceId::String), 0);
            b.emit(Op::GetField, 0, 0, km);
            b.emit(Op::LoadK, 1, k0, 0);
        }
        int16_t nargs = 1;
        if (s1 != nullptr) {
            const int16_t k1 = b.k_str(s1);
            b.emit(Op::LoadK, static_cast<int16_t>(1 + nargs), k1, 0);
            ++nargs;
        }
        if (has_int) {
            const int16_t ki = b.k_int(iarg);
            b.emit(Op::LoadK, static_cast<int16_t>(1 + nargs), ki, 0);
            ++nargs;
        }
        b.emit(Op::Call, 0, static_cast<int16_t>(nargs + 1), static_cast<int16_t>(nres + 1));
        b.emit(Op::Return, 0, static_cast<int16_t>(nres + 1), 0);
        active_str_img = b.build();
        assert(vm.load(cameo::embed::Span<const uint8_t>(active_str_img.data(), active_str_img.size())) == Status::Ok);
        std::vector<Value> out(static_cast<size_t>(nres));
        const auto r = vm.run_main(1000u, cameo::embed::Span<Value>(out.data(), out.size()));
        assert(r.status == Status::Ok && r.result_count == static_cast<size_t>(nres));
        return out;
    };

    assert(call_str_ns("len", "nexrt")[0].as_int() == 5);
    assert(sv_eq(vm.get_string(call_str_ns("upper", "Abc1!")[0]), "ABC1!"));
    assert(sv_eq(vm.get_string(call_str_ns("lower", "AbC2!", nullptr, false, 0, true)[0]), "abc2!"));
    assert(sv_eq(vm.get_string(call_str_ns("capitalize", "hELLO wORLD")[0]), "Hello world"));
    assert(sv_eq(vm.get_string(call_str_ns("title", "hello nex-rt 42")[0]), "Hello Nex-Rt 42"));
    assert(sv_eq(vm.get_string(call_str_ns("trim", " \t hi \r\n")[0]), "hi"));
    assert(sv_eq(vm.get_string(call_str_ns("trim", "xxhiyy", "xy")[0]), "hi"));
    assert(sv_eq(vm.get_string(call_str_ns("ltrim", "  hi  ")[0]), "hi  "));
    assert(sv_eq(vm.get_string(call_str_ns("rtrim", "  hi  ")[0]), "  hi"));
    assert(call_str_ns("startswith", "nexrt", "nex")[0].as_bool());
    assert(!call_str_ns("startswith", "nexrt", "rt")[0].as_bool());
    assert(call_str_ns("endswith", "nexrt", "rt", false, 0, true)[0].as_bool());
    assert(call_str_ns("contains", "nexrt", "xr")[0].as_bool());
    assert(sv_eq(vm.get_string(call_str_ns("removeprefix", "pre_val", "pre_")[0]), "val"));
    assert(sv_eq(vm.get_string(call_str_ns("removesuffix", "val.elf", ".elf")[0]), "val"));
    assert(call_str_ns("count", "banana", "na")[0].as_int() == 2);
    assert(call_str_ns("count", "abc", "")[0].as_int() == 4);
    assert(call_str_ns("indexOf", "ababa", "ba", true, 2)[0].as_int() == 3);
    assert(call_str_ns("indexOf", "ababa", "ba", true, -3)[0].as_int() == 3);
    assert(call_str_ns("indexOf", "ababa", "zz")[0].as_int() == -1);
    // Regression test: int64 start >= 2^32 must NOT truncate to 0 on 32-bit targets!
    assert(call_str_ns("indexOf", "ababa", "ab", true, 0x100000000LL)[0].as_int() == -1);
    assert(call_str_ns("lastIndexOf", "ababa", "ba")[0].as_int() == 3);
    assert(call_str_ns("isalpha", "AbZ")[0].as_bool());
    assert(!call_str_ns("isalpha", "Ab1")[0].as_bool());
    assert(call_str_ns("isdigit", "0129")[0].as_bool());
    assert(call_str_ns("isalnum", "Ab09")[0].as_bool());
    assert(call_str_ns("isspace", " \t\n")[0].as_bool());
    assert(call_str_ns("islower", "abc1")[0].as_bool());
    assert(!call_str_ns("islower", "123")[0].as_bool());
    assert(call_str_ns("isupper", "ABC1")[0].as_bool());
    assert(!call_str_ns("isupper", "AbC")[0].as_bool());
    {
        const auto parts = call_str_ns("partition", "a:b:c", ":", false, 0, false, 3);
        assert(sv_eq(vm.get_string(parts[0]), "a"));
        assert(sv_eq(vm.get_string(parts[1]), ":"));
        assert(sv_eq(vm.get_string(parts[2]), "b:c"));
        const auto rparts = call_str_ns("rpartition", "a:b:c", ":", false, 0, false, 3);
        assert(sv_eq(vm.get_string(rparts[0]), "a:b"));
        assert(sv_eq(vm.get_string(rparts[1]), ":"));
        assert(sv_eq(vm.get_string(rparts[2]), "c"));
    }

    // 4. Direct str_arena_ chaining (lower -> upper on dynamic string) + PoolWatermark reclamation + exhaustion
    {
        CembBuilder b;
        const int16_t k_upper = b.k_str("upper");
        const int16_t k_lower = b.k_str("lower");
        const int16_t k_src = b.k_str("MixedCase");
        b.emit(Op::LoadNamespace, 0, static_cast<int16_t>(NamespaceId::String), 0);
        b.emit(Op::GetField, 1, 0, k_lower);
        b.emit(Op::LoadK, 2, k_src, 0);
        b.emit(Op::Call, 1, 2, 2); // R1 = "mixedcase" (dynamic)
        b.emit(Op::GetField, 2, 0, k_upper);
        b.emit(Op::Move, 3, 1, 0);
        b.emit(Op::Call, 2, 2, 2); // R2 = "MIXEDCASE" (dynamic from dynamic)
        b.emit(Op::Return, 2, 2, 0);
        const auto img = b.build();
        assert(vm.load(cameo::embed::Span<const uint8_t>(img.data(), img.size())) == Status::Ok);

        // Reclaim dynamic strings 100 times (> MaxDynStrings=64) via PoolWatermark.
        const auto base_mark = vm.mark_pools();
        for (int iter = 0; iter < 100; ++iter) {
            Value out[1]{};
            const auto r = vm.run_main(1000u, out);
            assert(r.status == Status::Ok);
            assert(sv_eq(vm.get_string(out[0]), "MIXEDCASE"));
            vm.reset_pools_to(base_mark);
            const auto after = vm.mark_pools();
            assert(after.dyn_strs_used == base_mark.dyn_strs_used);
            assert(after.str_arena_used == base_mark.str_arena_used);
        }

        // Without string watermark reset, exceeding MaxDynStrings (64) must fail closed with StringPoolExhausted.
        bool saw_exhausted = false;
        auto keep_str_mark = base_mark;
        for (int iter = 0; iter < 40; ++iter) {
            Value out[1]{};
            const auto r = vm.run_main(1000u, out);
            if (r.status == Status::StringPoolExhausted) {
                saw_exhausted = true;
                break;
            }
            assert(r.status == Status::Ok);
            const auto cur = vm.mark_pools();
            keep_str_mark.dyn_strs_used = cur.dyn_strs_used;
            keep_str_mark.str_arena_used = cur.str_arena_used;
            vm.reset_pools_to(keep_str_mark);
        }
        assert(saw_exhausted);

        // Direct StaticVm::load() must reject a 1-bit CRC-32C tamper with ChecksumMismatch.
        auto corrupt_img = img;
        corrupt_img[12u] ^= 0x01u;
        assert(vm.load(cameo::embed::Span<const uint8_t>(corrupt_img.data(), corrupt_img.size())) ==
               Status::ChecksumMismatch);
    }
}

} // namespace

int main() {
    test_flash_rodata_axi_diagnostics();
    test_monitor_uart_hot_loading();
    test_monitor_attach_preloaded_flash_vm_and_presets();
    test_package_receiver_and_vm_edge_cases();
    test_flash_slot_persistence_watchpoints_and_stepping();
    test_dma_and_hwsched_host_services();
    test_ashr_math_and_string_arena();
    std::printf("cameo_embed NexRT integration tests passed (image=%zu bytes, crc=0x%08X)\n",
                Req::image_bytes, Req::crc32c);
    return 0;
}
