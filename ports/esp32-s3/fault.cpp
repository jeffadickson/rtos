/** @file
 * @brief Raw crash dump over UART0 and USB-Serial-JTAG for ESP32-S3 fatal traps.
 */
#include "esp32s3_regs.hpp"
#include <stdint.h>

namespace {

void raw_put(char c) {
    while (((esp32s3::reg32(esp32s3::kUart0Status) & esp32s3::kUartTxCntMask) >> esp32s3::kUartTxCntShift) >= 120u) {}
    esp32s3::reg32(esp32s3::kUart0Fifo) = static_cast<uint8_t>(c);
    if ((esp32s3::reg32(esp32s3::kUsbJtagEp1Conf) & esp32s3::kUsbJtagInFree) != 0u) {
        esp32s3::reg32(esp32s3::kUsbJtagEp1) = static_cast<uint8_t>(c);
    }
}

void raw_puts(const char* s) {
    while (*s) {
        if (*s == '\n') raw_put('\r');
        raw_put(*s++);
    }
    esp32s3::reg32(esp32s3::kUsbJtagEp1Conf) = esp32s3::kUsbJtagWrDone;
}

void raw_hex(uint32_t v) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    raw_puts("0x");
    for (int shift = 28; shift >= 0; shift -= 4) {
        raw_put(kHex[(v >> shift) & 0xFu]);
    }
}

} // namespace

extern "C" [[noreturn]] void rtos_xtensa_fault(uint32_t exccause, uint32_t epc1, uint32_t excvaddr) {
    asm volatile("rsil a2, 7" ::: "a2", "memory");
    raw_puts("\nXTENSA FAULT cause=");
    raw_hex(exccause);
    raw_puts(" epc1=");
    raw_hex(epc1);
    raw_puts(" excvaddr=");
    raw_hex(excvaddr);
    raw_puts("\n");
    for (;;) asm volatile("waiti 7" ::: "memory");
}
