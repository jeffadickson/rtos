#pragma once
/** @file
 * @brief TI Sitara AM243x (LP-AM243, R5FSS0 dual Cortex-R5F) BSP primitives.
 */
#include <stddef.h>
#include <stdint.h>

namespace am243x {

struct SubsystemInfo {
    uintptr_t cpsw0_nuss{};
    uintptr_t pru_icssg0{};
    uintptr_t m4f_iram{};
    uintptr_t m4f_dram{};
};

void console_write_byte(uint8_t b);
void console_write(const char* data, size_t len);
void console_puts(const char* s);
int console_read_char();

uint64_t time_us_64();
uint32_t time_ms_32();
SubsystemInfo subsystem_info();

} // namespace am243x

extern "C" void am243x_early_init();
extern "C" void rtos_start_secondary_c();
