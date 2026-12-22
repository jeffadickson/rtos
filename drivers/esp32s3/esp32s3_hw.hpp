#pragma once
/** @file
 * @brief ESP32-S3 board support primitives (watchdogs, UART0 + USB-Serial-JTAG,
 *        SYSTIMER helpers, and Core 1 launch).
 */
#include <stddef.h>
#include <stdint.h>

namespace esp32s3 {

/// Write a single byte to UART0 and the hardware USB-Serial-JTAG TX FIFO.
void console_write_byte(uint8_t b);
/// Write a buffer to both UART0 and USB-Serial-JTAG (LF expanded to CRLF).
void console_write(const char* data, size_t len);
/// Write a NUL-terminated string to both UART0 and USB-Serial-JTAG.
void console_puts(const char* s);
/// Non-blocking read from USB-Serial-JTAG or UART0 RX FIFO (-1 if empty).
int console_read_char();

/// Read monotonic 64-bit microsecond timestamp derived from 16 MHz SYSTIMER UNIT0.
uint64_t time_us_64();
/// Read wrapping 32-bit millisecond timestamp derived from SYSTIMER UNIT0.
uint32_t time_ms_32();
/// Busy-wait for at least @p us microseconds using SYSTIMER UNIT0.
void delay_us(uint32_t us);
/// Pseudo-random 32-bit word seeded from SYSTIMER jitter (no ROM RNG blob needed).
uint32_t random_u32();

/// Release Core 1 (APP_CPU) from stall/reset at @p entry.
void launch_core1(void (*entry)());

} // namespace esp32s3

extern "C" void esp32s3_early_init();
extern "C" void rtos_start_secondary_c();
