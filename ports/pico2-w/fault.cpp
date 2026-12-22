/** @file
 * @brief Raw polled UART0 fault reporter for Raspberry Pi Pico 2 W (RP2350).
 * Works before BSS initialization or with XIP disabled; never uses heap or printf.
 */
#include "rp2350_regs.hpp"

namespace {
void putc_raw(char c) {
    while ((rp2350::reg32(rp2350::kUart0Fr) & rp2350::kUartFrTxff) != 0u) {}
    rp2350::reg32(rp2350::kUart0Dr) = static_cast<uint32_t>(static_cast<unsigned char>(c));
}
void puts_raw(const char* s) {
    while (*s) {
        if (*s == '\n') putc_raw('\r');
        putc_raw(*s++);
    }
}
void put_hex(uint32_t v) {
    constexpr char hex[] = "0123456789ABCDEF";
    puts_raw("0x");
    for (int shift = 28; shift >= 0; shift -= 4) putc_raw(hex[(v >> shift) & 0xFu]);
}
} // namespace

extern "C" [[noreturn]] __attribute__((weak, section(".time_critical.fault"))) void rtos_arm_fault() {
    asm volatile("cpsid i\ndsb\nisb" ::: "memory");
    uint32_t ipsr = 0;
    asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    puts_raw("\n[NEXRT FAULT] cpu=");
    putc_raw(static_cast<char>('0' + (rp2350::reg32(rp2350::kSioCpuid) & 1u)));
    puts_raw(" IPSR=");  put_hex(ipsr);
    puts_raw(" CFSR=");  put_hex(rp2350::reg32(rp2350::kScbCfsr));
    puts_raw(" HFSR=");  put_hex(rp2350::reg32(rp2350::kScbHfsr));
    puts_raw(" MMFAR="); put_hex(rp2350::reg32(rp2350::kScbMmfar));
    puts_raw(" BFAR=");  put_hex(rp2350::reg32(rp2350::kScbBfar));
    puts_raw("\n");
    for (;;) asm volatile("wfi" ::: "memory");
}
