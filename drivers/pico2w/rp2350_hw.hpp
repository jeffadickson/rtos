#pragma once
/** @file
 * @brief Bare-metal RP2350 clock, GPIO, UART0, TRNG, Core 1 launch, and BOOTSEL helpers.
 */
#include <stddef.h>
#include <stdint.h>

namespace pico2w {

constexpr uint32_t kSysClkHz = 150'000'000u;
constexpr uint32_t kPinUart0Tx = 0u;
constexpr uint32_t kPinUart0Rx = 1u;

/// Configure XOSC (12 MHz), PLL_SYS (150 MHz), PLL_USB (48 MHz), 1 MHz TICKS, resets, and UART0 (115200 8N1).
extern "C" void rp2350_early_init();

void gpio_set_func(uint32_t pin, uint32_t func);
void gpio_set_pad(uint32_t pin, bool ie, bool od, bool pue, bool pde, bool schmitt, bool slew_fast, uint32_t drive);
void gpio_init_sio(uint32_t pin, bool output, bool initial_high = false);
void gpio_set_dir(uint32_t pin, bool output);
void gpio_put(uint32_t pin, bool high);
bool gpio_get(uint32_t pin);

uint64_t time_us_64();
uint32_t time_ms_32();
void delay_us(uint32_t us);
void delay_ms(uint32_t ms);

/// Raw polled UART0 I/O (115200 8N1 on GPIO0/GPIO1).
void uart0_write_byte(uint8_t b);
void uart0_write(const char* data, size_t len);
void uart0_puts(const char* s);
int  uart0_read_byte();

/// Multiplexed UART0 + USB-CDC console output and input.
void console_write(const char* data, size_t len);
void console_puts(const char* s);
int  console_read_char();

/// Hardware TRNG 32-bit random word (bounded poll with LFSR fallback if TRNG busy).
uint32_t trng_random_u32();

/// Launch Core 1 via RP2350 PSM reset + SIO mailbox handshake [0, 0, 1, vtor, sp, entry].
void launch_core1(void (*entry)(), uint32_t* stack_top, uintptr_t vtor);

/// Reboot into RP2350 USB BOOTSEL mass-storage mode via BootROM ROM_FUNC_REBOOT.
[[noreturn]] void reboot_bootsel();

} // namespace pico2w
