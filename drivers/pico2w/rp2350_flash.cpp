/** @file
 * @brief RAM-resident RP2350 QSPI Flash erase/program/read using BootROM functions.
 */
#include "rp2350_flash.hpp"
#include "rp2350_regs.hpp"

namespace pico2w {

namespace {

using RomTableLookupFn      = void* (*)(uint32_t code, uint32_t mask);
using RomConnectFlashFn     = void  (*)();
using RomFlashExitXipFn     = void  (*)();
using RomFlashRangeEraseFn  = void  (*)(uint32_t addr, size_t count, uint32_t block_size, uint8_t block_cmd);
using RomFlashRangeProgFn   = void  (*)(uint32_t addr, const uint8_t* data, size_t count);
using RomFlashFlushCacheFn  = void  (*)();
using RomFlashEnterCmdXipFn = void  (*)();

constexpr uint32_t kLockoutMagic = 0x73A8831Eu;
static volatile uint32_t g_lockout_active = 0u;
static uint32_t g_boot2_copy[64]{};
static bool g_boot2_valid = false;
static uint8_t g_page_stage[Rp2350FlashBackend::kPageBytes]{};

__attribute__((section(".time_critical.flash"), noinline))
void* rom_lookup_arm_sec(uint32_t code) {
    const volatile uintptr_t table_addr = rp2350::kBootromTableLookupOffset;
    auto lookup = reinterpret_cast<RomTableLookupFn>(
        static_cast<uintptr_t>(*reinterpret_cast<const volatile uint16_t*>(table_addr)));
    return lookup(code, rp2350::kRtFlagFuncArmSec);
}

__attribute__((section(".time_critical.flash"), noinline))
void init_boot2_copyout() {
    if (g_boot2_valid) return;
    const auto* src = reinterpret_cast<const volatile uint32_t*>(rp2350::kBootramBase);
    for (unsigned i = 0; i < 64u; ++i) g_boot2_copy[i] = src[i];
    asm volatile("dsb sy\nisb" ::: "memory");
    g_boot2_valid = true;
}

__attribute__((section(".time_critical.flash"), noinline))
void reenter_xip() {
    // Re-enable basic 03h XIP first via BootROM, then restore boot2 QMI config if captured.
    auto enter_cmd = reinterpret_cast<RomFlashEnterCmdXipFn>(rom_lookup_arm_sec(rp2350::kRomCodeFlashEnterCmdXip));
    if (enter_cmd) enter_cmd();
    (void)g_boot2_copy;
}

__attribute__((section(".time_critical.flash"), noinline))
uint32_t save_and_disable_irqs() {
    uint32_t primask = 0u;
    asm volatile("mrs %0, primask\ncpsid i\ndsb\nisb" : "=r"(primask) :: "memory");
    return primask;
}

__attribute__((section(".time_critical.flash"), noinline))
void restore_irqs(uint32_t primask) {
    asm volatile("msr primask, %0\ndsb\nisb" :: "r"(primask) : "memory");
}

#if RTOS_SMP
__attribute__((section(".time_critical.flash"), noinline))
void smp_lockout_enter() {
    g_lockout_active = 1u;
    asm volatile("dsb sy" ::: "memory");
    while ((rp2350::reg32(rp2350::kSioFifoSt) & rp2350::kSioFifoRdy) == 0u) {}
    rp2350::reg32(rp2350::kSioFifoWr) = kLockoutMagic;
    asm volatile("sev" ::: "memory");
    for (unsigned i = 0; i < 2000000u; ++i) {
        if ((rp2350::reg32(rp2350::kSioFifoSt) & rp2350::kSioFifoVld) != 0u) {
            if (rp2350::reg32(rp2350::kSioFifoRd) == kLockoutMagic) return;
        }
    }
}

__attribute__((section(".time_critical.flash"), noinline))
void smp_lockout_exit() {
    g_lockout_active = 0u;
    asm volatile("dsb sy\nsev" ::: "memory");
}
#endif

__attribute__((section(".time_critical.flash"), noinline))
bool flash_erase_sector_ram(uint32_t offset) {
    auto conn  = reinterpret_cast<RomConnectFlashFn>(rom_lookup_arm_sec(rp2350::kRomCodeConnectFlash));
    auto exit  = reinterpret_cast<RomFlashExitXipFn>(rom_lookup_arm_sec(rp2350::kRomCodeFlashExitXip));
    auto erase = reinterpret_cast<RomFlashRangeEraseFn>(rom_lookup_arm_sec(rp2350::kRomCodeFlashErase));
    auto flush = reinterpret_cast<RomFlashFlushCacheFn>(rom_lookup_arm_sec(rp2350::kRomCodeFlashFlush));
    if (!conn || !exit || !erase || !flush) return false;
    init_boot2_copyout();
#if RTOS_SMP
    if ((rp2350::reg32(rp2350::kSioCpuid) & 1u) == 0u) smp_lockout_enter();
#endif
    const uint32_t saved = save_and_disable_irqs();
    const uint32_t m1_timing = rp2350::reg32(rp2350::kQmiM1Timing);
    const uint32_t m1_rcmd   = rp2350::reg32(rp2350::kQmiM1Rcmd);
    const uint32_t m1_rfmt   = rp2350::reg32(rp2350::kQmiM1Rfmt);
    asm volatile("" ::: "memory");
    conn();
    exit();
    erase(offset, Rp2350FlashBackend::kBlockBytes, 65536u, 0xD8u);
    flush();
    reenter_xip();
    rp2350::reg32(rp2350::kQmiM1Timing) = m1_timing;
    rp2350::reg32(rp2350::kQmiM1Rcmd)   = m1_rcmd;
    rp2350::reg32(rp2350::kQmiM1Rfmt)   = m1_rfmt;
    restore_irqs(saved);
#if RTOS_SMP
    if ((rp2350::reg32(rp2350::kSioCpuid) & 1u) == 0u) smp_lockout_exit();
#endif
    return true;
}

__attribute__((section(".time_critical.flash"), noinline))
bool flash_program_page_ram(uint32_t offset, const uint8_t* page_data) {
    auto conn  = reinterpret_cast<RomConnectFlashFn>(rom_lookup_arm_sec(rp2350::kRomCodeConnectFlash));
    auto exit  = reinterpret_cast<RomFlashExitXipFn>(rom_lookup_arm_sec(rp2350::kRomCodeFlashExitXip));
    auto prog  = reinterpret_cast<RomFlashRangeProgFn>(rom_lookup_arm_sec(rp2350::kRomCodeFlashProgram));
    auto flush = reinterpret_cast<RomFlashFlushCacheFn>(rom_lookup_arm_sec(rp2350::kRomCodeFlashFlush));
    if (!conn || !exit || !prog || !flush) return false;
    init_boot2_copyout();
#if RTOS_SMP
    if ((rp2350::reg32(rp2350::kSioCpuid) & 1u) == 0u) smp_lockout_enter();
#endif
    const uint32_t saved = save_and_disable_irqs();
    const uint32_t m1_timing = rp2350::reg32(rp2350::kQmiM1Timing);
    const uint32_t m1_rcmd   = rp2350::reg32(rp2350::kQmiM1Rcmd);
    const uint32_t m1_rfmt   = rp2350::reg32(rp2350::kQmiM1Rfmt);
    asm volatile("" ::: "memory");
    conn();
    exit();
    prog(offset, page_data, Rp2350FlashBackend::kPageBytes);
    flush();
    reenter_xip();
    rp2350::reg32(rp2350::kQmiM1Timing) = m1_timing;
    rp2350::reg32(rp2350::kQmiM1Rcmd)   = m1_rcmd;
    rp2350::reg32(rp2350::kQmiM1Rfmt)   = m1_rfmt;
    restore_irqs(saved);
#if RTOS_SMP
    if ((rp2350::reg32(rp2350::kSioCpuid) & 1u) == 0u) smp_lockout_exit();
#endif
    return true;
}

} // namespace

extern "C" __attribute__((section(".time_critical.flash"), noinline))
void rp2350_flash_lockout_isr() {
#if RTOS_SMP
    while ((rp2350::reg32(rp2350::kSioFifoSt) & rp2350::kSioFifoVld) != 0u) {
        const uint32_t req = rp2350::reg32(rp2350::kSioFifoRd);
        if (req == kLockoutMagic) {
            const uint32_t saved = save_and_disable_irqs();
            while ((rp2350::reg32(rp2350::kSioFifoSt) & rp2350::kSioFifoRdy) == 0u) {}
            rp2350::reg32(rp2350::kSioFifoWr) = kLockoutMagic;
            asm volatile("sev" ::: "memory");
            while (g_lockout_active != 0u) {
                asm volatile("wfe" ::: "memory");
            }
            restore_irqs(saved);
        }
    }
    rp2350::reg32(rp2350::kSioFifoSt) = 0xFFu;
#endif
}

rtos::storage::FlashBackend Rp2350FlashBackend::backend() {
    rtos::storage::Geometry geo{};
    geo.page_bytes = kPageBytes;
    geo.spare_bytes = 0u;
    geo.pages_per_block = kPagesPerBlock;
    geo.block_count = kBlockCount;
    geo.max_erase_cycles = 100000u;
    geo.kind = rtos::storage::FlashKind::serial_nor;
    geo.use_sw_ecc = false;
    return {
        this,
        geo,
        &Rp2350FlashBackend::read_page,
        &Rp2350FlashBackend::program_page,
        &Rp2350FlashBackend::erase_block,
        &Rp2350FlashBackend::is_factory_bad,
    };
}

rtos::storage::IoStatus Rp2350FlashBackend::read_page(void*, uint32_t block, uint32_t page,
                                                      uint8_t* data, size_t data_len,
                                                      uint8_t*, size_t spare_len) {
    if (block >= kBlockCount || page >= kPagesPerBlock || data_len > kPageBytes || spare_len != 0u) {
        return rtos::storage::IoStatus::invalid;
    }
    const uintptr_t addr = rp2350::kXipBase + kPartitionOffset + block * kBlockBytes + page * kPageBytes;
    const auto* src = reinterpret_cast<const uint8_t*>(addr);
    for (size_t i = 0; i < data_len; ++i) data[i] = src[i];
    return rtos::storage::IoStatus::ok;
}

rtos::storage::IoStatus Rp2350FlashBackend::program_page(void*, uint32_t block, uint32_t page,
                                                         const uint8_t* data, size_t data_len,
                                                         const uint8_t*, size_t spare_len) {
    if (block >= kBlockCount || page >= kPagesPerBlock || data_len > kPageBytes || spare_len != 0u) {
        return rtos::storage::IoStatus::invalid;
    }
    // Stage into SRAM so source pointer can safely reside in XIP flash.
    for (size_t i = 0; i < data_len; ++i) g_page_stage[i] = data[i];
    for (size_t i = data_len; i < kPageBytes; ++i) g_page_stage[i] = 0xFFu;
    const uint32_t offset = kPartitionOffset + block * kBlockBytes + page * kPageBytes;
    return flash_program_page_ram(offset, g_page_stage) ? rtos::storage::IoStatus::ok
                                                        : rtos::storage::IoStatus::bus_error;
}

rtos::storage::IoStatus Rp2350FlashBackend::erase_block(void*, uint32_t block) {
    if (block >= kBlockCount) return rtos::storage::IoStatus::invalid;
    const uint32_t offset = kPartitionOffset + block * kBlockBytes;
    return flash_erase_sector_ram(offset) ? rtos::storage::IoStatus::ok
                                          : rtos::storage::IoStatus::bus_error;
}

} // namespace pico2w
