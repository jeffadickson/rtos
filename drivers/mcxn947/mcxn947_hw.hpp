#pragma once
/** @file
 * @brief NXP FRDM-MCXN947 BSP primitives (LPUART4, OSTIMER0, Core 1 launch).
 */
#include <stddef.h>
#include <stdint.h>

namespace mcxn947 {

void console_write_byte(uint8_t b);
void console_write(const char* data, size_t len);
void console_puts(const char* s);
int console_read_char();

uint64_t time_us_64();
uint32_t time_ms_32();
void launch_core1();

} // namespace mcxn947

extern "C" void mcxn947_early_init();
extern "C" void rtos_start_secondary_c();
