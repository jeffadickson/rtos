/** @file
 * @brief TI Hercules LAUNCHXL2-RM57L bare-metal SCI1, RTI, DWWD, and ESM driver.
 */
#include "rm57l_hw.hpp"
#include "rm57l_regs.hpp"

namespace rm57l {

namespace {
uint32_t g_reset_reason = 0u;
uint32_t g_last_frc0 = 0u;
uint64_t g_frc_hi = 0u;
} // namespace

void console_write_byte(uint8_t b) {
    while ((reg32(kSciFlr) & kSciFlrTxRdy) == 0u) {}
    reg32(kSciTd) = b;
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
    if ((reg32(kSciFlr) & kSciFlrRxRdy) != 0u) {
        return static_cast<int>(reg32(kSciRd) & 0xFFu);
    }
    return -1;
}

uint64_t time_us_64() {
    const uint32_t now = reg32(kRtiFrc0);
    if (now < g_last_frc0) g_frc_hi += (1ULL << 32);
    g_last_frc0 = now;
    return g_frc_hi | uint64_t(now); // RTI FRC0 runs at 1 MHz (CPUC0 = 74).
}

uint32_t time_ms_32() {
    return static_cast<uint32_t>(time_us_64() / 1000u);
}

uint32_t reset_reason_raw() { return g_reset_reason; }

EsmStatus esm_status() {
    return {reg32(kEsmSr1), reg32(kEsmSr2), reg32(kEsmSr3), reg32(kEsmEpsr)};
}

EmacInfo emac_info() {
    return {kEmacBase, kEmacCtrlBase, kMdioBase, kEmacCppiRamBase};
}

void dwwd_init(uint16_t preload, DwwdWindow window, bool nmi_reaction) {
    reg32(kRtiWdStatus) = 0x3Fu; // W1C stale violation flags.
    reg32(kRtiWwdRxnCtrl) = nmi_reaction ? kWwdRxnNmi : kWwdRxnReset;
    reg32(kRtiWwdSizeCtrl) = static_cast<uint32_t>(window);
    reg32(kRtiDwdPrld) = static_cast<uint32_t>(preload & 0x0FFFu);
    reg32(kRtiDwdCtrl) = kDwdEnableKey;
}

void dwwd_pet() {
    reg32(kRtiWdKey) = kDwdKeySeq0;
    reg32(kRtiWdKey) = kDwdKeySeq1;
}

void dwwd_pet_cb(void*) { dwwd_pet(); }
uint32_t dwwd_status() { return reg32(kRtiWdStatus); }
uint32_t dwwd_counter() { return reg32(kRtiDwdCntr); }

[[noreturn]] void dwwd_force_reset() {
    reg32(kRtiWdKey) = kDwdKeySeq0;
    reg32(kRtiWdKey) = kDwdKeyBadForce;
    for (;;) asm volatile("wfi" ::: "memory");
}

} // namespace rm57l

extern "C" void rm57l_early_init() {
    using namespace rm57l;
    // Capture and clear reset status flags before starting peripherals.
    g_reset_reason = reg32(kSysEsr);
    reg32(kSysEsr) = g_reset_reason;

    // Start RTI Counter Block 0 at 1 MHz (RTICLK 75 MHz / (74 + 1)).
    reg32(kRtiGctrl) = 0u;
    reg32(kRtiCompCtrl) = 0u; // COMP0 tracks FRC0.
    reg32(kRtiUc0) = 0u;
    reg32(kRtiFrc0) = 0u;
    reg32(kRtiCpuc0) = (kRtiClkHz / kRtiFrcHz) - 1u;
    reg32(kRtiGctrl) = kRtiGctrlCnt0En;

    // Initialize SCI1 (XDS110 USB-Serial) at ~115200 8N1 (75 MHz / (16 * 41) = 114,329 baud).
    reg32(kSciGcr0) = 0u;
    reg32(kSciGcr0) = kSciGcr0Reset;
    reg32(kSciGcr1) = kSciGcr1Timing | kSciGcr1Clock | kSciGcr1Cont | kSciGcr1RxEna | kSciGcr1TxEna;
    reg32(kSciFormat) = 7u; // 8 data bits
    reg32(kSciBrs) = (kVclkHz / (16u * 115200u)) - 1u; // 40 (rounding to 41 gives -0.76%)
    reg32(kSciPio0) = kSciPioRx | kSciPioTx;
    reg32(kSciGcr1) |= kSciGcr1SwRst; // Release software reset
}
