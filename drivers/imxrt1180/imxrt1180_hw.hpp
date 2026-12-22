#pragma once
/** @file
 * @brief NXP i.MX RT1180 shared BSP primitives (LPUART1, GPT1, MU1 AMP, NETC/ECAT).
 */
#include <stddef.h>
#include <stdint.h>

namespace imxrt1180 {

void console_write_byte(uint8_t b);
void console_write(const char* data, size_t len);
void console_puts(const char* s);
int console_read_char();

uint64_t time_us_64();
uint32_t time_ms_32();

/// Ring the peer core via MU1 TR0 doorbell word.
void mu_ring_peer(uint32_t token);
/// Poll MU1 RR0 for an incoming peer doorbell word.
bool mu_poll_peer(uint32_t& out_token);

/// Non-intrusive NETC/ECAT register window accessibility snapshot.
struct IndustrialNetInfo {
    uintptr_t enetc_psi0_base{};
    uintptr_t enetc_psi1_base{};
    uintptr_t ptp_clk_base{};
    uintptr_t ecat_base{};
    uintptr_t ocram2_amp_base{};
};
IndustrialNetInfo industrial_net_info();

} // namespace imxrt1180

extern "C" void imxrt1180_early_init();
