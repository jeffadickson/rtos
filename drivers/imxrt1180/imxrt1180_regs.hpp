#pragma once
/** @file
 * @brief Verified NXP i.MX RT1180 (Cortex-M33 @ 300 MHz + Cortex-M7 @ 800 MHz)
 *        register map covering LPUART1, GPT1, MU1/MU2, NETC/ENETC, ECAT, and
 *        shared OCRAM2 AMP window.
 *
 * Addresses verified against Zephyr nxp_rt118x*.dtsi and NXP MIMXRT1189_cm33_COMMON.h.
 */
#include <stdint.h>

namespace imxrt1180 {

inline volatile uint32_t& reg32(uintptr_t addr) {
    return *reinterpret_cast<volatile uint32_t*>(addr);
}
inline volatile uint8_t& reg8(uintptr_t addr) {
    return *reinterpret_cast<volatile uint8_t*>(addr);
}

// Arm Cortex-M core peripherals (PPB).
constexpr uintptr_t kScbAircr       = 0xE000ED0Cu;
constexpr uintptr_t kScbVtor        = 0xE000ED08u;
constexpr uintptr_t kScbCcr         = 0xE000ED14u;
constexpr uintptr_t kScbShpr2       = 0xE000ED1Cu;
constexpr uintptr_t kScbShpr3       = 0xE000ED20u;
constexpr uintptr_t kSysTickCsr     = 0xE000E010u;
constexpr uintptr_t kSysTickRvr     = 0xE000E014u;
constexpr uintptr_t kSysTickCvr     = 0xE000E018u;
constexpr uintptr_t kNvicIser0      = 0xE000E100u;
constexpr uintptr_t kNvicIprBase    = 0xE000E400u;

#if defined(__ARM_ARCH_8M_MAIN__)
// Cortex-M33 Secure aliases (0x5xxxxxxx / 0x30500000).
constexpr bool      kIsCm33         = true;
constexpr uint32_t  kCoreClockHz    = 300'000'000u;
constexpr uintptr_t kLpuart1Base    = 0x54380000u;
constexpr uintptr_t kGpt1Base       = 0x546C0000u;
constexpr uintptr_t kMu1LocalBase   = 0x54220000u; // MU1_MUA
constexpr uintptr_t kMu2LocalBase   = 0x52430000u; // MU2_MUA
constexpr uintptr_t kBlkCtrlSAon    = 0x544F0000u;
constexpr uintptr_t kEcatBase       = 0x52A80000u;
constexpr uintptr_t kOcram2AmpBase  = 0x30500000u;
#else
// Cortex-M7 aliases (0x4xxxxxxx / 0x20500000).
constexpr bool      kIsCm33         = false;
constexpr uint32_t  kCoreClockHz    = 800'000'000u;
constexpr uintptr_t kLpuart1Base    = 0x44380000u;
constexpr uintptr_t kGpt1Base       = 0x446C0000u;
constexpr uintptr_t kMu1LocalBase   = 0x44230000u; // MU1_MUB
constexpr uintptr_t kMu2LocalBase   = 0x42440000u; // MU2_MUB
constexpr uintptr_t kBlkCtrlSAon    = 0x444F0000u;
constexpr uintptr_t kEcatBase       = 0x42A80000u;
constexpr uintptr_t kOcram2AmpBase  = 0x20500000u;
#endif

constexpr uintptr_t kOcram2AmpBytes = 64u * 1024u;

// LPUART1 offsets (IRQ 19).
constexpr uintptr_t kLpuartBaud     = kLpuart1Base + 0x10u;
constexpr uintptr_t kLpuartStat     = kLpuart1Base + 0x14u;
constexpr uintptr_t kLpuartCtrl     = kLpuart1Base + 0x18u;
constexpr uintptr_t kLpuartData     = kLpuart1Base + 0x1Cu;
constexpr uint32_t  kLpuartTdre     = (1u << 23);
constexpr uint32_t  kLpuartRdrf     = (1u << 21);
constexpr unsigned  kIrqLpuart1     = 19u;

// GPT1 offsets (IRQ 209, 240 MHz source).
constexpr uintptr_t kGpt1Cr         = kGpt1Base + 0x00u;
constexpr uintptr_t kGpt1Pr         = kGpt1Base + 0x04u;
constexpr uintptr_t kGpt1Cnt        = kGpt1Base + 0x24u;
constexpr uint32_t  kGpt1Hz         = 240'000'000u;
constexpr unsigned  kIrqGpt1        = 209u;

// MU (Messaging Unit v4) key offsets.
constexpr uintptr_t kMuCr           = kMu1LocalBase + 0x10u;
constexpr uintptr_t kMuSr           = kMu1LocalBase + 0x14u;
constexpr uintptr_t kMuTcr          = kMu1LocalBase + 0x120u;
constexpr uintptr_t kMuTsr          = kMu1LocalBase + 0x124u;
constexpr uintptr_t kMuRcr          = kMu1LocalBase + 0x128u;
constexpr uintptr_t kMuRsr          = kMu1LocalBase + 0x12Cu;
constexpr uintptr_t kMuTr0          = kMu1LocalBase + 0x200u;
constexpr uintptr_t kMuRr0          = kMu1LocalBase + 0x280u;

// 5-port 1G TSN NETC switch + ENETC virtual interfaces.
constexpr uintptr_t kEnetcPsi0Base  = 0x60B00000u;
constexpr uintptr_t kEnetcPsi1Base  = 0x60B40000u;
constexpr uintptr_t kNetcPtpClk0    = 0x60B80000u;

} // namespace imxrt1180
