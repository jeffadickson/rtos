/** @file
 * @brief Bare-metal RP2350 early init (150 MHz sys, 48 MHz USB, 1 MHz ticks, UART0),
 *        GPIO helpers, TRNG, Core 1 launch, BOOTSEL reboot, and freestanding C helpers.
 */
#include "rp2350_hw.hpp"
#include "rp2350_regs.hpp"
#include "rp2350_usb_cdc.hpp"
#include "rtos.hpp"

namespace pico2w {

namespace {

void unreset_wait(uint32_t mask) {
    rp2350::reg_clr(rp2350::kResetsReset, mask);
    while ((rp2350::reg32(rp2350::kResetsDone) & mask) != mask) {}
}

void init_pll(uintptr_t base, uint32_t reset_bit, uint32_t fbdiv, uint32_t pd1, uint32_t pd2) {
    rp2350::reg_set(rp2350::kResetsReset, reset_bit);
    unreset_wait(reset_bit);
    rp2350::reg32(base + rp2350::kPllCsOff) = 1u; // REFDIV = 1 (12 MHz ref).
    rp2350::reg32(base + rp2350::kPllFbdivOff) = fbdiv;
    rp2350::reg_clr(base + rp2350::kPllPwrOff, rp2350::kPllPwrPd | rp2350::kPllPwrVcoPd);
    while ((rp2350::reg32(base + rp2350::kPllCsOff) & rp2350::kPllCsLock) == 0u) {}
    rp2350::reg32(base + rp2350::kPllPrimOff) = (pd1 << 16) | (pd2 << 12);
    rp2350::reg_clr(base + rp2350::kPllPwrOff, rp2350::kPllPwrPostdivPd);
}

void init_uart0() {
    unreset_wait(rp2350::kResetUart0);
    // 150 MHz / (16 * 115200) = 81.3802 -> IBRD=81, FBRD=round(0.3802*64)=24 (115207 bps).
    rp2350::reg32(rp2350::kUart0Cr) = 0u;
    rp2350::reg32(rp2350::kUart0Ibrd) = 81u;
    rp2350::reg32(rp2350::kUart0Fbrd) = 24u;
    rp2350::reg32(rp2350::kUart0LcrH) = (3u << 5) | (1u << 4); // 8N1 + FEN.
    rp2350::reg32(rp2350::kUart0Cr) = (1u << 9) | (1u << 8) | (1u << 0); // RXE | TXE | UARTEN.
    gpio_set_pad(kPinUart0Tx, false, false, false, false, false, false, 1u);
    gpio_set_func(kPinUart0Tx, rp2350::kFuncUart);
    gpio_set_pad(kPinUart0Rx, true, false, true, false, true, false, 1u);
    gpio_set_func(kPinUart0Rx, rp2350::kFuncUart);
}

} // namespace

extern "C" void rp2350_early_init() {
    // 1) Start 12 MHz XOSC (RP2350 Pico 2 W crystal).
    rp2350::reg32(rp2350::kXoscStartup) = 47u;
    rp2350::reg32(rp2350::kXoscCtrl) = rp2350::kXoscEnableValue;
    while ((rp2350::reg32(rp2350::kXoscStatus) & rp2350::kXoscStatusStable) == 0u) {}

    // 2) Switch CLK_REF -> XOSC (12 MHz), temporarily switch CLK_SYS -> CLK_REF.
    rp2350::reg32(rp2350::kClkSysCtrl) = 0u;
    while (rp2350::reg32(rp2350::kClkSysSel) != 1u) {}
    rp2350::reg32(rp2350::kClkRefDiv) = 1u << 16;
    rp2350::reg32(rp2350::kClkRefCtrl) = 2u; // XOSC.
    while (rp2350::reg32(rp2350::kClkRefSel) != 4u) {}

    // 3) Bring up PLL_SYS (150 MHz: 12 * 125 / 5 / 2) and PLL_USB (48 MHz: 12 * 100 / 5 / 5).
    init_pll(rp2350::kPllSysBase, rp2350::kResetPllSys, 125u, 5u, 2u);
    init_pll(rp2350::kPllUsbBase, rp2350::kResetPllUsb, 100u, 5u, 5u);

    // 4) Switch CLK_SYS -> PLL_SYS (150 MHz), CLK_PERI -> CLK_SYS, CLK_USB -> PLL_USB (48 MHz).
    rp2350::reg32(rp2350::kClkSysDiv) = 1u << 16;
    rp2350::reg32(rp2350::kClkSysCtrl) = 0u; // AUXSRC = PLL_SYS.
    rp2350::reg32(rp2350::kClkSysCtrl) = 1u; // SRC = AUX.
    while (rp2350::reg32(rp2350::kClkSysSel) != 2u) {}

    rp2350::reg32(rp2350::kClkPeriCtrl) = (1u << 11); // ENABLE, AUXSRC = CLK_SYS.
    rp2350::reg32(rp2350::kClkUsbDiv) = 1u << 16;
    rp2350::reg32(rp2350::kClkUsbCtrl) = (1u << 11); // ENABLE, AUXSRC = PLL_USB.

    // 5) Start 1 MHz TICKS generators (12 MHz / 12) for TIMER0/1, PROC0/1, and WATCHDOG.
    rp2350::reg32(rp2350::kTicksProc0Cycles) = 12u;
    rp2350::reg32(rp2350::kTicksProc0Ctrl) = 1u;
    rp2350::reg32(rp2350::kTicksProc1Cycles) = 12u;
    rp2350::reg32(rp2350::kTicksProc1Ctrl) = 1u;
    rp2350::reg32(rp2350::kTicksTimer0Cycles) = 12u;
    rp2350::reg32(rp2350::kTicksTimer0Ctrl) = 1u;
    rp2350::reg32(rp2350::kTicksTimer1Cycles) = 12u;
    rp2350::reg32(rp2350::kTicksTimer1Ctrl) = 1u;
    rp2350::reg32(rp2350::kTicksWdCycles) = 12u;
    rp2350::reg32(rp2350::kTicksWdCtrl) = 1u;

    // 6) Release resets on core peripherals used by NexRT.
    unreset_wait(rp2350::kResetIoBank0 | rp2350::kResetPadsBank0 |
                 rp2350::kResetTimer0 | rp2350::kResetDma |
                 rp2350::kResetPio0 | rp2350::kResetTrng);

    // 7) Bring up UART0 console on GPIO0/1.
    init_uart0();
}

void gpio_set_func(uint32_t pin, uint32_t func) {
    // RP2350 requires clearing PADS_BANK0.ISO (bit 8) before a pin functions.
    rp2350::reg_clr(rp2350::kGpioPad(pin), rp2350::kPadIso);
    rp2350::reg32(rp2350::kGpioCtrl(pin)) = func & 0x1Fu;
}

void gpio_set_pad(uint32_t pin, bool ie, bool od, bool pue, bool pde, bool schmitt, bool slew_fast, uint32_t drive) {
    uint32_t v = ((drive & 3u) << 4);
    if (ie) v |= rp2350::kPadIe;
    if (od) v |= rp2350::kPadOd;
    if (pue) v |= rp2350::kPadPue;
    if (pde) v |= rp2350::kPadPde;
    if (schmitt) v |= rp2350::kPadSchmitt;
    if (slew_fast) v |= rp2350::kPadSlewFast;
    // ISO bit 8 intentionally cleared.
    rp2350::reg32(rp2350::kGpioPad(pin)) = v;
}

void gpio_init_sio(uint32_t pin, bool output, bool initial_high) {
    gpio_set_pad(pin, true, false, false, false, true, false, 1u);
    gpio_set_func(pin, rp2350::kFuncSio);
    if (initial_high) {
        rp2350::reg32(rp2350::kSioGpioOutSet) = 1u << pin;
    } else {
        rp2350::reg32(rp2350::kSioGpioOutClr) = 1u << pin;
    }
    gpio_set_dir(pin, output);
}

void gpio_set_dir(uint32_t pin, bool output) {
    if (output) rp2350::reg32(rp2350::kSioGpioOeSet) = 1u << pin;
    else rp2350::reg32(rp2350::kSioGpioOeClr) = 1u << pin;
}

void gpio_put(uint32_t pin, bool high) {
    if (high) rp2350::reg32(rp2350::kSioGpioOutSet) = 1u << pin;
    else rp2350::reg32(rp2350::kSioGpioOutClr) = 1u << pin;
}

bool gpio_get(uint32_t pin) {
    return (rp2350::reg32(rp2350::kSioGpioIn) & (1u << pin)) != 0u;
}

uint64_t time_us_64() {
    uint32_t hi, lo, hi2;
    do {
        hi = rp2350::reg32(rp2350::kTimer0RawH);
        lo = rp2350::reg32(rp2350::kTimer0RawL);
        hi2 = rp2350::reg32(rp2350::kTimer0RawH);
    } while (hi != hi2);
    return (uint64_t(hi) << 32) | uint64_t(lo);
}

uint32_t time_ms_32() { return static_cast<uint32_t>(time_us_64() / 1000u); }

void delay_us(uint32_t us) {
    const uint64_t start = time_us_64();
    while ((time_us_64() - start) < us) {}
}

void delay_ms(uint32_t ms) { delay_us(ms * 1000u); }

void uart0_write_byte(uint8_t b) {
    while ((rp2350::reg32(rp2350::kUart0Fr) & rp2350::kUartFrTxff) != 0u) {}
    rp2350::reg32(rp2350::kUart0Dr) = b;
}

void uart0_write(const char* data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        if (data[i] == '\n') uart0_write_byte('\r');
        uart0_write_byte(static_cast<uint8_t>(data[i]));
    }
}

void uart0_puts(const char* s) {
    while (*s) {
        if (*s == '\n') uart0_write_byte('\r');
        uart0_write_byte(static_cast<uint8_t>(*s++));
    }
}

int uart0_read_byte() {
    if ((rp2350::reg32(rp2350::kUart0Fr) & rp2350::kUartFrRxfe) != 0u) return -1;
    return static_cast<int>(rp2350::reg32(rp2350::kUart0Dr) & 0xFFu);
}

void console_write(const char* data, size_t len) {
    uart0_write(data, len);
#if RTOS_PICO2W_WIFI_BLE
    usb_cdc().write(reinterpret_cast<const uint8_t*>(data), len);
#endif
}

void console_puts(const char* s) {
    size_t n = 0;
    while (s[n]) ++n;
    console_write(s, n);
}

int console_read_char() {
    const int u = uart0_read_byte();
    if (u >= 0) return u;
#if RTOS_PICO2W_WIFI_BLE
    return usb_cdc().read_byte();
#else
    return -1;
#endif
}

uint32_t trng_random_u32() {
    static uint32_t lfsr = 0xA511E9B3u;
    static bool init = false;
    if (!init) {
        rp2350::reg32(rp2350::kTrngSwReset) = 1u;
        rp2350::reg32(rp2350::kTrngRngImr) = 0u;
        rp2350::reg32(rp2350::kTrngSampleCnt1) = 200u;
        rp2350::reg32(rp2350::kTrngRndSourceEn) = 1u;
        init = true;
    }
    for (unsigned i = 0; i < 4000u; ++i) {
        if ((rp2350::reg32(rp2350::kTrngRngIsr) & 1u) != 0u) {
            return rp2350::reg32(rp2350::kTrngEhrData0);
        }
    }
    lfsr ^= static_cast<uint32_t>(time_us_64());
    lfsr = lfsr * 1664525u + 1013904223u;
    return lfsr;
}

void launch_core1(void (*entry)(), uint32_t* stack_top, uintptr_t vtor) {
    // Hard-reset Core 1 via PSM.FRCE_OFF.PROC1.
    rp2350::reg_set(rp2350::kPsmFrceOff, rp2350::kPsmProc1);
    while ((rp2350::reg32(rp2350::kPsmFrceOff) & rp2350::kPsmProc1) == 0u) {}
    rp2350::reg_clr(rp2350::kPsmFrceOff, rp2350::kPsmProc1);

    auto fifo_drain = []() {
        while ((rp2350::reg32(rp2350::kSioFifoSt) & rp2350::kSioFifoVld) != 0u) {
            const uint32_t discard = rp2350::reg32(rp2350::kSioFifoRd);
            (void)discard;
        }
    };
    auto fifo_push = [](uint32_t val) {
        while ((rp2350::reg32(rp2350::kSioFifoSt) & rp2350::kSioFifoRdy) == 0u) {}
        rp2350::reg32(rp2350::kSioFifoWr) = val;
        asm volatile("sev" ::: "memory");
    };
    auto fifo_pop = []() -> uint32_t {
        while ((rp2350::reg32(rp2350::kSioFifoSt) & rp2350::kSioFifoVld) == 0u) {
            asm volatile("wfe" ::: "memory");
        }
        return rp2350::reg32(rp2350::kSioFifoRd);
    };

    // Wait for BootROM Core 1 ready zero word.
    (void)fifo_pop();

    const uint32_t seq[6] = {
        0u, 0u, 1u,
        static_cast<uint32_t>(vtor),
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(stack_top)),
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(entry) | 1u),
    };
    unsigned idx = 0u;
    while (idx < 6u) {
        const uint32_t cmd = seq[idx];
        if (cmd == 0u) {
            fifo_drain();
            asm volatile("sev" ::: "memory");
        }
        fifo_push(cmd);
        const uint32_t resp = fifo_pop();
        idx = (resp == cmd) ? (idx + 1u) : 0u;
    }
}

[[noreturn]] void reboot_bootsel() {
    using RomLookup = void* (*)(uint32_t code, uint32_t mask);
    using RomReboot = int (*)(uint32_t flags, uint32_t delay_ms, uint32_t p0, uint32_t p1);
    const volatile uintptr_t table_addr = rp2350::kBootromTableLookupOffset;
    auto lookup = reinterpret_cast<RomLookup>(
        static_cast<uintptr_t>(*reinterpret_cast<const volatile uint16_t*>(table_addr)));
    auto reboot = reinterpret_cast<RomReboot>(lookup(rp2350::kRomCodeReboot, rp2350::kRtFlagFuncArmSec));
    if (reboot) {
        reboot(0x0002u /* REBOOT2_FLAG_REBOOT_TYPE_BOOTSEL */, 10u, 0u, 0u);
    }
    asm volatile("cpsid i" ::: "memory");
    for (;;) asm volatile("wfi" ::: "memory");
}

} // namespace pico2w

extern "C" {

#if RTOS_SMP
[[noreturn]] void rtos_start_secondary_c() {
    rtos::start_secondary();
}
#endif

// CYW43 freestanding HAL timing/pin/panic hooks.
uint32_t cyw43_hal_ticks_us(void) { return static_cast<uint32_t>(pico2w::time_us_64()); }
uint32_t cyw43_hal_ticks_ms(void) { return pico2w::time_ms_32(); }
void cyw43_delay_us(uint32_t us)  { pico2w::delay_us(us); }
void cyw43_delay_ms(uint32_t ms)  { pico2w::delay_ms(ms); }

void cyw43_hal_pin_config(uint32_t pin, uint32_t mode, uint32_t pull, uint32_t) {
    pico2w::gpio_set_pad(pin, true, false, pull == 1u, pull == 2u, true, false, 1u);
    pico2w::gpio_set_func(pin, rp2350::kFuncSio);
    pico2w::gpio_set_dir(pin, mode == 1u);
}
void cyw43_hal_pin_low(uint32_t pin)  { pico2w::gpio_put(pin, false); }
void cyw43_hal_pin_high(uint32_t pin) { pico2w::gpio_put(pin, true); }
int  cyw43_hal_pin_read(uint32_t pin) { return pico2w::gpio_get(pin) ? 1 : 0; }

void cyw43_hal_generate_laa_mac(int idx, uint8_t buf[6]) {
    const uint32_t r0 = pico2w::trng_random_u32();
    const uint32_t r1 = pico2w::trng_random_u32();
    buf[0] = 0x02u; // Locally administered unicast.
    buf[1] = 0x4Eu; // 'N'
    buf[2] = static_cast<uint8_t>((r0 >> 8) & 0xFFu);
    buf[3] = static_cast<uint8_t>((r0 >> 16) & 0xFFu);
    buf[4] = static_cast<uint8_t>((r1 >> 0) & 0xFFu);
    buf[5] = static_cast<uint8_t>(((r1 >> 8) & 0xFEu) | (idx & 1u));
}

__attribute__((noreturn)) void cyw43_nexrt_panic(const char*) {
    asm volatile("cpsid i" ::: "memory");
    for (;;) asm volatile("wfi" ::: "memory");
}

// Minimal freestanding C string helpers (no newlib heap pulled in).
size_t strlen(const char* s) {
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}
int strncmp(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        const unsigned char ca = static_cast<unsigned char>(a[i]);
        const unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca != cb) return static_cast<int>(ca) - static_cast<int>(cb);
        if (ca == 0) return 0;
    }
    return 0;
}
char* strchr(const char* s, int c) {
    const char ch = static_cast<char>(c);
    while (*s) {
        if (*s == ch) return const_cast<char*>(s);
        ++s;
    }
    return ch == '\0' ? const_cast<char*>(s) : nullptr;
}

} // extern "C"
