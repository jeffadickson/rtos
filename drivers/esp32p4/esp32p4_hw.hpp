#pragma once
/** @file
 * @brief Espressif ESP32-P4 BSP primitives (UART0, USB-Serial-JTAG, SYSTIMER, Core 1).
 */
#include <stddef.h>
#include <stdint.h>

namespace esp32p4 {

void console_write_byte(uint8_t b);
void console_write(const char* data, size_t len);
void console_puts(const char* s);
int console_read_char();

uint64_t time_us_64();
uint32_t time_ms_32();
uint32_t random_u32();
void launch_core1(void (*entry)());

} // namespace esp32p4

extern "C" void esp32p4_early_init();
extern "C" void rtos_start_secondary_c();
