#pragma once
/** @file
 * @brief Verified NXP MCXN947 (dual Cortex-M33 @ 150 MHz) register map.
 *
 * Addresses verified against Zephyr nxp_mcxn947.dtsi / nxp_mcxnx4x_common.dtsi
 * and NXP hal_nxp PERI_SYSCON.h.
 */
#include <stdint.h>

namespace mcxn947 {

inline volatile uint32_t& reg32(uintptr_t addr) {
    return *reinterpret_cast<volatile uint32_t*>(addr);
}
inline volatile uint8_t& reg8(uintptr_t addr) {
    return *reinterpret_cast<volatile uint8_t*>(addr);
}

// Arm Cortex-M33 core peripherals (PPB).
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

// MCXN947 peripheral bases (non-secure alias 0x40000000).
constexpr uintptr_t kSysconBase     = 0x40000000u;
constexpr uintptr_t kSysconCpuCtrl  = kSysconBase + 0x800u;
constexpr uintptr_t kSysconCpBoot   = kSysconBase + 0x804u;
constexpr uintptr_t kSysconCpuStat  = kSysconBase + 0x80Cu;
constexpr uint32_t  kCpu1ClkEn      = (1u << 3);
constexpr uint32_t  kCpu1RstEn      = (1u << 5);

constexpr uintptr_t kCtimer0Base    = 0x4000C000u;

// OSTIMER0: 42-bit Gray-coded monotonic event timer (IRQ 57).
constexpr uintptr_t kOstimer0Base   = 0x40049000u;
constexpr uintptr_t kOstimerEvLo    = kOstimer0Base + 0x00u;
constexpr uintptr_t kOstimerEvHi    = kOstimer0Base + 0x04u;
constexpr unsigned  kIrqOstimer0    = 57u;

// MAILBOX inter-core doorbell (IRQ 54).
constexpr uintptr_t kMailboxBase    = 0x400B2000u;
constexpr uintptr_t kMboxIrq0       = kMailboxBase + 0x00u;
constexpr uintptr_t kMboxIrq0Set    = kMailboxBase + 0x04u;
constexpr uintptr_t kMboxIrq0Clr    = kMailboxBase + 0x08u;
constexpr uintptr_t kMboxIrq1       = kMailboxBase + 0x10u;
constexpr uintptr_t kMboxIrq1Set    = kMailboxBase + 0x14u;
constexpr uintptr_t kMboxIrq1Clr    = kMailboxBase + 0x18u;
constexpr uintptr_t kMboxMutex      = kMailboxBase + 0xF8u;
constexpr unsigned  kIrqMailbox     = 54u;

// LP_FLEXCOMM4 / LPUART4 debug console on FRDM-MCXN947 (MCU-Link VCOM).
constexpr uintptr_t kLpuart4Base    = 0x400B4000u;
constexpr uintptr_t kLpuartBaud     = kLpuart4Base + 0x10u;
constexpr uintptr_t kLpuartStat     = kLpuart4Base + 0x14u;
constexpr uintptr_t kLpuartCtrl     = kLpuart4Base + 0x18u;
constexpr uintptr_t kLpuartData     = kLpuart4Base + 0x1Cu;
constexpr uint32_t  kLpuartTdre     = (1u << 23);
constexpr uint32_t  kLpuartRdrf     = (1u << 21);

// 10/100 Ethernet MAC with QoS (Synopsys DWMAC).
constexpr uintptr_t kEnetQosBase    = 0x40100000u;

constexpr uint32_t  kCoreClockHz    = 150'000'000u;
constexpr uint32_t  kOstimerHz      = 1'000'000u;

inline uint64_t gray_to_bin64(uint64_t g) {
    g ^= (g >> 32);
    g ^= (g >> 16);
    g ^= (g >> 8);
    g ^= (g >> 4);
    g ^= (g >> 2);
    g ^= (g >> 1);
    return g;
}

} // namespace mcxn947
