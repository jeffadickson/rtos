#pragma once
/** @file
 * @brief Verified TI Hercules RM57L843 (LAUNCHXL2-RM57L, dual-core lockstep
 *        Cortex-R5F, little-endian) register map from Apache NuttX rm57 and
 *        TI HALCoGen/Zephyr RTI definitions.
 */
#include <stdint.h>

namespace rm57l {

inline volatile uint32_t& reg32(uintptr_t addr) {
    return *reinterpret_cast<volatile uint32_t*>(addr);
}

// Memory map.
constexpr uintptr_t kFlashBase       = 0x00000000u; // 4 MiB ECC Flash
constexpr uintptr_t kRamBase         = 0x08000000u; // 512 KiB ECC L2RAM
constexpr uintptr_t kRetainedBase    = 0x0807F000u; // Top 4 KiB reserved for BootHandoff/CrashRecord

// LAUNCHXL2-RM57L clock tree (16 MHz crystal, 300 MHz PLL1, HCLK=150 MHz, VCLK1=RTICLK=75 MHz).
constexpr uint32_t  kCpuHz           = 300'000'000u;
constexpr uint32_t  kHclkHz          = 150'000'000u;
constexpr uint32_t  kVclkHz          = 75'000'000u;
constexpr uint32_t  kRtiClkHz        = 75'000'000u;
constexpr uint32_t  kRtiFrcHz        = 1'000'000u; // CPUC0 = 74 => 75 MHz / 75 = 1 MHz

// System Control Module 1 (SYS1).
constexpr uintptr_t kSys1Base        = 0xFFFFFF00u;
constexpr uintptr_t kSysMinitGcr     = kSys1Base + 0x5Cu;
constexpr uintptr_t kSysMsinEna      = kSys1Base + 0x60u;
constexpr uintptr_t kSysMstcGstat    = kSys1Base + 0x68u;
constexpr uintptr_t kSysEcr          = kSys1Base + 0xE0u;
constexpr uintptr_t kSysEsr          = kSys1Base + 0xE4u;
constexpr uint32_t  kMinitEnable     = 0x0Au;
constexpr uint32_t  kMinitDisable    = 0x05u;
constexpr uint32_t  kMsinEnaL2Ram    = (1u << 0);
constexpr uint32_t  kMstcMiniDone    = (1u << 8);
constexpr uint32_t  kSysEsrExtRst    = (1u << 3);
constexpr uint32_t  kSysEsrSwRst     = (1u << 4);
constexpr uint32_t  kSysEsrCpuRst    = (1u << 5);
constexpr uint32_t  kSysEsrDbgRst    = (1u << 11);
constexpr uint32_t  kSysEsrWdRst     = (1u << 13);

// Real-Time Interrupt (RTI1) + Windowed Digital Watchdog (DWWD).
constexpr uintptr_t kRtiBase         = 0xFFFFFC00u;
constexpr uintptr_t kRtiGctrl        = kRtiBase + 0x00u;
constexpr uintptr_t kRtiCompCtrl     = kRtiBase + 0x0Cu;
constexpr uintptr_t kRtiFrc0         = kRtiBase + 0x10u;
constexpr uintptr_t kRtiUc0          = kRtiBase + 0x14u;
constexpr uintptr_t kRtiCpuc0        = kRtiBase + 0x18u;
constexpr uintptr_t kRtiComp0        = kRtiBase + 0x50u;
constexpr uintptr_t kRtiUdcp0        = kRtiBase + 0x54u;
constexpr uintptr_t kRtiSetIntEna    = kRtiBase + 0x80u;
constexpr uintptr_t kRtiClearIntEna  = kRtiBase + 0x84u;
constexpr uintptr_t kRtiIntFlag      = kRtiBase + 0x88u;
constexpr uintptr_t kRtiDwdCtrl      = kRtiBase + 0x90u;
constexpr uintptr_t kRtiDwdPrld      = kRtiBase + 0x94u;
constexpr uintptr_t kRtiWdStatus     = kRtiBase + 0x98u;
constexpr uintptr_t kRtiWdKey        = kRtiBase + 0x9Cu;
constexpr uintptr_t kRtiDwdCntr      = kRtiBase + 0xA0u;
constexpr uintptr_t kRtiWwdRxnCtrl   = kRtiBase + 0xA4u;
constexpr uintptr_t kRtiWwdSizeCtrl  = kRtiBase + 0xA8u;

constexpr uint32_t  kRtiGctrlCnt0En  = (1u << 0);
constexpr uint32_t  kRtiIntCmp0      = (1u << 0);
constexpr uint32_t  kDwdEnableKey    = 0xA98559DAu;
constexpr uint32_t  kDwdKeySeq0      = 0xE51Au;
constexpr uint32_t  kDwdKeySeq1      = 0xA35Cu;
constexpr uint32_t  kDwdKeyBadForce  = 0x0000u;
constexpr uint32_t  kWwdRxnReset     = 0x05u;
constexpr uint32_t  kWwdRxnNmi       = 0x0Au;
constexpr uint32_t  kWwdSize100P     = 0x000005u;
constexpr uint32_t  kWwdSize50P      = 0x000050u;
constexpr uint32_t  kWwdSize25P      = 0x000500u;
constexpr uint32_t  kWwdSize12_5P    = 0x005000u;
constexpr uint32_t  kWwdSize6_25P    = 0x050000u;
constexpr uint32_t  kWwdSize3_125P   = 0x500000u;

// Vectored Interrupt Manager (VIM).
constexpr uintptr_t kVimBase         = 0xFFFFFD00u;
constexpr uintptr_t kVimIrqIndex     = kVimBase + 0x100u;
constexpr uintptr_t kVimReqMaskSet0  = kVimBase + 0x130u;
constexpr uintptr_t kVimReqMaskClr0  = kVimBase + 0x140u;
constexpr uintptr_t kVimIrqVecReg    = kVimBase + 0x170u;
inline constexpr uintptr_t vim_req_mask_set(unsigned ch) { return kVimReqMaskSet0 + ((ch >> 5) << 2); }
inline constexpr uintptr_t vim_req_mask_clr(unsigned ch) { return kVimReqMaskClr0 + ((ch >> 5) << 2); }

constexpr unsigned  kVimRtiCmp0      = 2u;
constexpr unsigned  kVimSci1High     = 13u;
constexpr unsigned  kVimEsmLow       = 20u;
constexpr unsigned  kVimEmacTx       = 77u;
constexpr unsigned  kVimEmacRx       = 79u;

// SCI1 / LIN1 UART (routed to LAUNCHXL2-RM57L XDS110 USB-Serial).
constexpr uintptr_t kSci1Base        = 0xFFF7E400u;
constexpr uintptr_t kSciGcr0         = kSci1Base + 0x00u;
constexpr uintptr_t kSciGcr1         = kSci1Base + 0x04u;
constexpr uintptr_t kSciFlr          = kSci1Base + 0x1Cu;
constexpr uintptr_t kSciFormat       = kSci1Base + 0x28u;
constexpr uintptr_t kSciBrs          = kSci1Base + 0x2Cu;
constexpr uintptr_t kSciRd           = kSci1Base + 0x34u;
constexpr uintptr_t kSciTd           = kSci1Base + 0x38u;
constexpr uintptr_t kSciPio0         = kSci1Base + 0x3Cu;
constexpr uint32_t  kSciGcr0Reset    = (1u << 0);
constexpr uint32_t  kSciGcr1Timing   = (1u << 1);
constexpr uint32_t  kSciGcr1Clock    = (1u << 5);
constexpr uint32_t  kSciGcr1SwRst    = (1u << 7);
constexpr uint32_t  kSciGcr1Cont     = (1u << 17);
constexpr uint32_t  kSciGcr1RxEna    = (1u << 24);
constexpr uint32_t  kSciGcr1TxEna    = (1u << 25);
constexpr uint32_t  kSciFlrTxRdy     = (1u << 8);
constexpr uint32_t  kSciFlrRxRdy     = (1u << 9);
constexpr uint32_t  kSciPioRx        = (1u << 1);
constexpr uint32_t  kSciPioTx        = (1u << 2);

// Error Signaling Module (ESM).
constexpr uintptr_t kEsmBase         = 0xFFFFF500u;
constexpr uintptr_t kEsmSr1          = kEsmBase + 0x18u;
constexpr uintptr_t kEsmSr2          = kEsmBase + 0x1Cu;
constexpr uintptr_t kEsmSr3          = kEsmBase + 0x20u;
constexpr uintptr_t kEsmEpsr         = kEsmBase + 0x24u;
constexpr uintptr_t kEsmEkr          = kEsmBase + 0x38u;

// EMAC / MDIO / CPPI RAM + GIO windows.
constexpr uintptr_t kEmacBase        = 0xFCF78000u;
constexpr uintptr_t kEmacCtrlBase    = 0xFCF78800u;
constexpr uintptr_t kMdioBase        = 0xFCF78900u;
constexpr uintptr_t kEmacCppiRamBase = 0xFC520000u;
constexpr uintptr_t kGioBase         = 0xFFF7BC00u;

} // namespace rm57l
