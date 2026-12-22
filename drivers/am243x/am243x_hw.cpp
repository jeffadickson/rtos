/** @file
 * @brief TI Sitara AM243x (LP-AM243) bare-metal 16550 UART0 and GTC0 driver.
 *
 * Core 1 (R5FSS0_CORE1) in split mode is released by SBL/TISCI and enters
 * _start directly using MPIDR affinity bit 0 to choose _stack1_top and call
 * rtos_start_secondary_c().
 */
#include "am243x_hw.hpp"
#include "am243x_regs.hpp"
#include "rtos.hpp"

namespace am243x {

namespace {

uint64_t read_gtc0() {
    uint32_t hi1 = 0u, lo = 0u, hi2 = 0u;
    do {
        hi1 = reg32(kGtcCntCvHi);
        lo  = reg32(kGtcCntCvLo);
        hi2 = reg32(kGtcCntCvHi);
    } while (hi1 != hi2);
    return (uint64_t(hi1) << 32) | uint64_t(lo);
}

} // namespace

void console_write_byte(uint8_t b) {
    while ((reg32(kUart0Lsr) & kUartLsrThre) == 0u) {}
    reg32(kUart0Data) = b;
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
    if ((reg32(kUart0Lsr) & kUartLsrDr) != 0u) {
        return static_cast<int>(reg32(kUart0Data) & 0xFFu);
    }
    return -1;
}

uint64_t time_us_64() {
    return read_gtc0() / (kGtcHz / 1'000'000u);
}

uint32_t time_ms_32() {
    return static_cast<uint32_t>(time_us_64() / 1000u);
}

SubsystemInfo subsystem_info() {
    return {kCpsw0NussBase, kPruIcssg0Base, kM4fIramBase, kM4fDramBase};
}

} // namespace am243x

extern "C" void am243x_early_init() {
    // Enable GTC0 free-running 200 MHz global timebase counter.
    am243x::reg32(am243x::kGtcCntCr) = 1u;
}

extern "C" void rtos_start_secondary_c() {
#if RTOS_SMP
    rtos::start_secondary();
#else
    for (;;) asm volatile("wfi" ::: "memory");
#endif
}
