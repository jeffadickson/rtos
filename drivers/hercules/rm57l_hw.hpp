#pragma once
/** @file
 * @brief TI Hercules LAUNCHXL2-RM57L BSP primitives (SCI1, RTI, DWWD, ESM, EMAC).
 */
#include <stddef.h>
#include <stdint.h>

namespace rm57l {

enum class DwwdWindow : uint32_t {
    p100  = 0x000005u,
    p50   = 0x000050u,
    p25   = 0x000500u,
    p12_5 = 0x005000u,
};

struct EsmStatus {
    uint32_t sr1{};
    uint32_t sr2{};
    uint32_t sr3{};
    uint32_t epsr{};
};

struct EmacInfo {
    uintptr_t emac{};
    uintptr_t ctrl{};
    uintptr_t mdio{};
    uintptr_t cppi_ram{};
};

void console_write_byte(uint8_t b);
void console_write(const char* data, size_t len);
void console_puts(const char* s);
int console_read_char();

uint64_t time_us_64();
uint32_t time_ms_32();
uint32_t reset_reason_raw();
EsmStatus esm_status();
EmacInfo emac_info();

/// Initialize and start the hardware windowed Digital Watchdog (DWWD).
/// Expiration = (preload + 1) * 2^13 / RTICLK (75 MHz). Once enabled, DWWD cannot be stopped.
void dwwd_init(uint16_t preload, DwwdWindow window = DwwdWindow::p50, bool nmi_reaction = false);
void dwwd_pet();
void dwwd_pet_cb(void*);
uint32_t dwwd_status();
uint32_t dwwd_counter();
[[noreturn]] void dwwd_force_reset();

} // namespace rm57l

extern "C" void rm57l_early_init();
