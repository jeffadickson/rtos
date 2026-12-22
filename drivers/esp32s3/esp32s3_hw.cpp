/** @file
 * @brief Bare-metal ESP32-S3 early init, multiplexed UART0 + USB-Serial-JTAG
 *        console, SYSTIMER clock helpers, and Core 1 (APP_CPU) bring-up.
 */
#include "esp32s3_hw.hpp"
#include "esp32s3_regs.hpp"
#include "rtos.hpp"

namespace esp32s3 {

namespace {

void disable_watchdogs() {
    // Disable RTC watchdog.
    reg32(kRtcWdtWprotect) = kWdtWkey;
    reg32(kRtcWdtConfig0) = 0u;
    reg32(kRtcWdtWprotect) = 0u;

    // Disable / auto-feed Super Watchdog (SWD).
    reg32(kRtcSwdWprotect) = kSwdWkey;
    reg32(kRtcSwdConf) |= kSwdDisable | kSwdAutoFeedEn;
    reg32(kRtcSwdWprotect) = 0u;

    // Disable Timer Group 0 & 1 watchdogs.
    reg32(kTimg0WdtWprotect) = kWdtWkey;
    reg32(kTimg0WdtConfig0) = 0u;
    reg32(kTimg0WdtWprotect) = 0u;

    reg32(kTimg1WdtWprotect) = kWdtWkey;
    reg32(kTimg1WdtConfig0) = 0u;
    reg32(kTimg1WdtWprotect) = 0u;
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

uint32_t g_lfsr = 0x5A3C9E17u;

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
        const char ch = data[i];
        if (ch == '\n') console_write_byte('\r');
        console_write_byte(static_cast<uint8_t>(ch));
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
    // SYSTIMER ticks at exactly 16 MHz (>> 4 converts to microseconds cleanly).
    return systimer_ticks() >> 4u;
}

uint32_t time_ms_32() {
    return static_cast<uint32_t>(time_us_64() / 1000u);
}

void delay_us(uint32_t us) {
    const uint64_t start = systimer_ticks();
    const uint64_t span = uint64_t(us) << 4u;
    while ((systimer_ticks() - start) < span) {}
}

uint32_t random_u32() {
    g_lfsr ^= static_cast<uint32_t>(systimer_ticks());
    g_lfsr = g_lfsr * 1664525u + 1013904223u;
    return g_lfsr;
}

void launch_core1(void (*entry)()) {
    using SetBootAddrFn = void (*)(uint32_t);
    auto set_boot_addr = reinterpret_cast<SetBootAddrFn>(kRomSetAppCpuBootAddr);

    // Publish boot address before pulsing reset and releasing Core 1 stall.
    set_boot_addr(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(entry)));
    asm volatile("memw" ::: "memory");

    reg32(kSysCore1Ctrl0) |= kCore1ClkGateEn;
    reg32(kSysCore1Ctrl0) |= kCore1Resetting;
    reg32(kSysCore1Ctrl0) &= ~kCore1Resetting;
    reg32(kSysCore1Ctrl0) &= ~kCore1Runstall;
    reg32(kRtcSwCpuStall) &= ~0x003C0000u;
    reg32(kRtcOptions0) &= ~0x00000003u;
    asm volatile("memw" ::: "memory");
}

} // namespace esp32s3

extern "C" void esp32s3_early_init() {
    esp32s3::disable_watchdogs();
    esp32s3::reg32(esp32s3::kSystimerConf) |=
        esp32s3::kSystimerClkEn | esp32s3::kSystimerUnit0Work |
        esp32s3::kSystimerTgt0Work | esp32s3::kSystimerTgt1Work;
}

extern "C" void rtos_start_secondary_c() {
#if RTOS_SMP
    rtos::start_secondary();
#else
    for (;;) asm volatile("waiti 3" ::: "memory");
#endif
}
