/** @file
 * @brief Raw 16550 UART0 fault dump for TI Sitara AM243x R5F fatal traps.
 */
#include "am243x_regs.hpp"

namespace {
void put_ch(char c) {
    while ((am243x::reg32(am243x::kUart0Lsr) & am243x::kUartLsrThre) == 0u) {}
    am243x::reg32(am243x::kUart0Data) = static_cast<uint8_t>(c);
}
void put_str(const char* s) {
    while (*s) { if (*s == '\n') put_ch('\r'); put_ch(*s++); }
}
} // namespace

extern "C" [[noreturn]] void rtos_r5f_fault() {
    asm volatile("cpsid if" ::: "memory");
    put_str("\nAM243X R5F FAULT\n");
    for (;;) asm volatile("wfi" ::: "memory");
}
