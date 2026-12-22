/** @file
 * @brief Raw LPUART4 fault dump for NXP FRDM-MCXN947 fatal traps.
 */
#include "mcxn947_regs.hpp"

namespace {
void put_ch(char c) {
    while ((mcxn947::reg32(mcxn947::kLpuartStat) & mcxn947::kLpuartTdre) == 0u) {}
    mcxn947::reg32(mcxn947::kLpuartData) = static_cast<uint8_t>(c);
}
void put_str(const char* s) {
    while (*s) {
        if (*s == '\n') put_ch('\r');
        put_ch(*s++);
    }
}
} // namespace

extern "C" [[noreturn]] void rtos_arm_fault() {
    asm volatile("cpsid i" ::: "memory");
    put_str("\nMCXN947 FAULT\n");
    for (;;) asm volatile("wfi" ::: "memory");
}
