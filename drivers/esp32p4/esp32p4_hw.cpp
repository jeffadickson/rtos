/** @file
 * @brief Bare-metal ESP32-P4 early init, multiplexed UART0 + USB-Serial-JTAG
 *        console, 16 MHz SYSTIMER helpers, and HP Core 1 bring-up.
 */
#include "esp32p4_hw.hpp"
#include "esp32p4_regs.hpp"
#include "rtos.hpp"

namespace esp32p4 {

namespace {

void disable_watchdogs() {
    // Disable LP watchdog.
    reg32(kLpWdtWprotect) = kWdtWkey;
    reg32(kLpWdtConfig0) = 0u;
    reg32(kLpWdtWprotect) = 0u;

    // Disable / auto-feed Super Watchdog (SWD).
    reg32(kLpWdtSwdWprotect) = kSwdWkey;
    reg32(kLpWdtSwdConfig) |= kSwdDisable | kSwdAutoFeedEn;
    reg32(kLpWdtSwdWprotect) = 0u;

    // Disable Timer Group 0 & 1 watchdogs.
    reg32(kTimg0Base + kTimgWdtWprotectOff) = kWdtWkey;
    reg32(kTimg0Base + kTimgWdtConfig0Off) = 0u;
    reg32(kTimg0Base + kTimgWdtWprotectOff) = 0u;

    reg32(kTimg1Base + kTimgWdtWprotectOff) = kWdtWkey;
    reg32(kTimg1Base + kTimgWdtConfig0Off) = 0u;
    reg32(kTimg1Base + kTimgWdtWprotectOff) = 0u;
}

uint64_t systimer_ticks() {
    reg32(kSystimerUnit0Op) = kSystimerUnit0Upd;
    for (unsigned i = 0; i < 64u; ++i) {
        if ((reg32(kSystimerUnit0Op) & kSystimerUnit0Valid) != 0u) break;
    }
    const uint32_t hi = reg32(kSystimerUnit0ValHi) & 0x000FFFFFu;
    const uint32_t lo = reg32(kSystimerUnit0ValLo);
    return (uint64_t(hi) << 32) | uint64_t(lo);
}

uint32_t g_lfsr = 0x9E3779B9u;

} // namespace

void console_write_byte(uint8_t b) {
    while (((reg32(kUart0Status) & kUartTxCntMask) >> kUartTxCntShift) >= 120u) {}
    reg32(kUart0Fifo) = b;
    if ((reg32(kUsbJtagEp1Conf) & kUsbJtagInFree) != 0u) {
        reg32(kUsbJtagEp1) = b;
    }
}

void console_write(const char* data, size_t len) {
    if (!data || len == 0u) return;
    for (size_t i = 0; i < len; ++i) {
        if (data[i] == '\n') console_write_byte('\r');
        console_write_byte(static_cast<uint8_t>(data[i]));
    }
    if ((reg32(kUsbJtagEp1Conf) & kUsbJtagInFree) != 0u) {
        reg32(kUsbJtagEp1Conf) = kUsbJtagWrDone;
    }
}

void console_puts(const char* s) {
    if (!s) return;
    size_t n = 0u;
    while (s[n]) ++n;
    console_write(s, n);
}

int console_read_char() {
    if ((reg32(kUsbJtagEp1Conf) & kUsbJtagOutAvail) != 0u) {
        return static_cast<int>(reg32(kUsbJtagEp1) & 0xFFu);
    }
    if ((reg32(kUart0Status) & kUartRxCntMask) != 0u) {
        return static_cast<int>(reg32(kUart0Fifo) & 0xFFu);
    }
    return -1;
}

uint64_t time_us_64() {
    return systimer_ticks() >> 4u;
}

uint32_t time_ms_32() {
    return static_cast<uint32_t>(time_us_64() / 1000u);
}

uint32_t random_u32() {
    g_lfsr ^= static_cast<uint32_t>(systimer_ticks());
    g_lfsr = g_lfsr * 1664525u + 1013904223u;
    return g_lfsr;
}

void launch_core1(void (*entry)()) {
    using SetBootAddrFn = void (*)(uint32_t);
    auto set_boot_addr = reinterpret_cast<SetBootAddrFn>(kRomSetAppCpuBootAddr);

    // Publish HP Core 1 entry address before enabling clock and releasing reset.
    set_boot_addr(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(entry)));
    asm volatile("fence rw, rw" ::: "memory");

    reg32(kHpSocClkCtrl0) |= kCore1CpuClkEn;
    reg32(kHpRstEn0) |= kRstEnCore1Global;
    reg32(kHpRstEn0) &= ~kRstEnCore1Global;
    asm volatile("fence rw, rw" ::: "memory");
}

} // namespace esp32p4

extern "C" void esp32p4_early_init() {
    esp32p4::disable_watchdogs();
    esp32p4::reg32(esp32p4::kSystimerConf) |=
        esp32p4::kSystimerClkEn | esp32p4::kSystimerUnit0Work |
        esp32p4::kSystimerTgt0Work | esp32p4::kSystimerTgt1Work;
}

extern "C" void rtos_start_secondary_c() {
#if RTOS_SMP
    rtos::start_secondary();
#else
    for (;;) asm volatile("wfi" ::: "memory");
#endif
}
