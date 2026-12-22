/** @file
 * @brief NXP FRDM-MCXN947 bare-metal LPUART4, OSTIMER0, and Core 1 launcher.
 */
#include "mcxn947_hw.hpp"
#include "mcxn947_regs.hpp"
#include "rtos.hpp"

extern "C" uint32_t arm_vectors_core1[];

namespace mcxn947 {

void console_write_byte(uint8_t b) {
    while ((reg32(kLpuartStat) & kLpuartTdre) == 0u) {}
    reg32(kLpuartData) = b;
}

void console_write(const char* data, size_t len) {
    if (!data) return;
    for (size_t i = 0; i < len; ++i) {
        if (data[i] == '\n') console_write_byte('\r');
        console_write_byte(static_cast<uint8_t>(data[i]));
    }
}

void console_puts(const char* s) {
    if (!s) return;
    size_t n = 0u;
    while (s[n]) ++n;
    console_write(s, n);
}

int console_read_char() {
    if ((reg32(kLpuartStat) & kLpuartRdrf) != 0u) {
        return static_cast<int>(reg32(kLpuartData) & 0xFFu);
    }
    return -1;
}

uint64_t time_us_64() {
    uint32_t hi1 = 0u, lo = 0u, hi2 = 0u;
    do {
        hi1 = reg32(kOstimerEvHi);
        lo  = reg32(kOstimerEvLo);
        hi2 = reg32(kOstimerEvHi);
    } while (hi1 != hi2);
    return gray_to_bin64((uint64_t(hi1 & 0x3FFu) << 32) | uint64_t(lo));
}

uint32_t time_ms_32() {
    return static_cast<uint32_t>(time_us_64() / 1000u);
}

void launch_core1() {
    reg32(kSysconCpBoot) = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(arm_vectors_core1));
    asm volatile("dsb" ::: "memory");
    const uint32_t ctrl = reg32(kSysconCpuCtrl);
    reg32(kSysconCpuCtrl) = ctrl | kCpu1RstEn | kCpu1ClkEn;
    reg32(kSysconCpuCtrl) = (ctrl | kCpu1ClkEn) & ~kCpu1RstEn;
    asm volatile("dsb\nisb" ::: "memory");
}

} // namespace mcxn947

extern "C" void mcxn947_early_init() {
    // Enable LPUART4 transmitter/receiver bits assuming board ROM/init clocked LP_FLEXCOMM4.
    mcxn947::reg32(mcxn947::kLpuartCtrl) |= (1u << 19) | (1u << 18);
}

extern "C" void rtos_start_secondary_c() {
#if RTOS_SMP
    rtos::start_secondary();
#else
    for (;;) asm volatile("wfi" ::: "memory");
#endif
}
