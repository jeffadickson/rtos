/** @file
 * @brief Raw LPUART1 fault dump for NXP i.MX RT1180 Cortex-M33 fatal traps.
 */
#include "imxrt1180_regs.hpp"

namespace {
void put_ch(char c) {
    while ((imxrt1180::reg32(imxrt1180::kLpuartStat) & imxrt1180::kLpuartTdre) == 0u) {}
    imxrt1180::reg32(imxrt1180::kLpuartData) = static_cast<uint8_t>(c);
}
void put_str(const char* s) {
    while (*s) { if (*s == '\n') put_ch('\r'); put_ch(*s++); }
}
} // namespace

extern "C" [[noreturn]] void rtos_arm_fault() {
    asm volatile("cpsid i" ::: "memory");
    put_str("\nIMXRT1180 CM33 FAULT\n");
    for (;;) asm volatile("wfi" ::: "memory");
}
