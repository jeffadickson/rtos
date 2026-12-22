/** @file
 * @brief NXP i.MX RT1180 shared LPUART1, GPT1, MU1 doorbell, and NETC/ECAT helpers.
 */
#include "imxrt1180_hw.hpp"
#include "imxrt1180_regs.hpp"

namespace imxrt1180 {

namespace {
uint32_t g_last_gpt_lo{};
uint64_t g_gpt_high{};
} // namespace

void console_write_byte(uint8_t b) {
    while ((reg32(kLpuartStat) & kLpuartTdre) == 0u) {}
    reg32(kLpuartData) = b;
}

void console_write(const char* data, size_t len) {
    if (!data) return;
    for (size_t i = 0; i < len; ++i) {
        if (data[i] == '\n') console_write_byte('\r');
        console_write_byte(static_cast<uint8_t>(data[i]));
    }
}

void console_puts(const char* s) {
    if (!s) return;
    size_t n = 0u;
    while (s[n]) ++n;
    console_write(s, n);
}

int console_read_char() {
    if ((reg32(kLpuartStat) & kLpuartRdrf) != 0u) {
        return static_cast<int>(reg32(kLpuartData) & 0xFFu);
    }
    return -1;
}

uint64_t time_us_64() {
    const uint32_t now = reg32(kGpt1Cnt);
    if (now < g_last_gpt_lo) g_gpt_high += (1ULL << 32);
    g_last_gpt_lo = now;
    return (g_gpt_high | now) / (kGpt1Hz / 1'000'000u);
}

uint32_t time_ms_32() {
    return static_cast<uint32_t>(time_us_64() / 1000u);
}

void mu_ring_peer(uint32_t token) {
    if ((reg32(kMuTsr) & 1u) != 0u) {
        reg32(kMuTr0) = token;
    }
}

bool mu_poll_peer(uint32_t& out_token) {
    if ((reg32(kMuRsr) & 1u) != 0u) {
        out_token = reg32(kMuRr0);
        return true;
    }
    return false;
}

IndustrialNetInfo industrial_net_info() {
    return {kEnetcPsi0Base, kEnetcPsi1Base, kNetcPtpClk0, kEcatBase, kOcram2AmpBase};
}

} // namespace imxrt1180

extern "C" void imxrt1180_early_init() {
    // Free-running GPT1 + LPUART1 TX/RX enable.
    imxrt1180::reg32(imxrt1180::kGpt1Cr) |= (1u << 9) | (1u << 0); // FRR | EN
    imxrt1180::reg32(imxrt1180::kLpuartCtrl) |= (1u << 19) | (1u << 18);
}
