/** @file
 * @brief Raw UART0 + USB-Serial-JTAG fatal trap dump for ESP32-P4 RV32.
 */
#include "esp32p4_regs.hpp"

namespace {

void put_ch(char c) {
    while (((esp32p4::reg32(esp32p4::kUart0Status) & esp32p4::kUartTxCntMask) >> esp32p4::kUartTxCntShift) >= 120u) {}
    esp32p4::reg32(esp32p4::kUart0Fifo) = static_cast<uint8_t>(c);
    if ((esp32p4::reg32(esp32p4::kUsbJtagEp1Conf) & esp32p4::kUsbJtagInFree) != 0u) {
        esp32p4::reg32(esp32p4::kUsbJtagEp1) = static_cast<uint8_t>(c);
    }
}

void put_str(const char* s) {
    while (*s) {
        if (*s == '\n') put_ch('\r');
        put_ch(*s++);
    }
    if ((esp32p4::reg32(esp32p4::kUsbJtagEp1Conf) & esp32p4::kUsbJtagInFree) != 0u) {
        esp32p4::reg32(esp32p4::kUsbJtagEp1Conf) = esp32p4::kUsbJtagWrDone;
    }
}

void put_hex(uint32_t v) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    put_str("0x");
    for (int i = 28; i >= 0; i -= 4) put_ch(kHex[(v >> i) & 0xFu]);
}

} // namespace

extern "C" [[noreturn]] void rtos_p4_fault(uint32_t cause, uint32_t epc) {
    asm volatile("csrci mstatus, 8" ::: "memory");
    put_str("\nESP32-P4 RV32 FAULT mcause=");
    put_hex(cause);
    put_str(" mepc=");
    put_hex(epc);
    put_str("\n");
    for (;;) asm volatile("wfi" ::: "memory");
}
