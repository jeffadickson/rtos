#pragma once
/** @file
 * @brief Verified TI Sitara AM243x (LP-AM243, 2x dual Cortex-R5F @ 800 MHz + M4F)
 *        register map from TexasInstruments/mcupsdk-core am64x_am243x headers.
 */
#include <stdint.h>

namespace am243x {

inline volatile uint32_t& reg32(uintptr_t addr) {
    return *reinterpret_cast<volatile uint32_t*>(addr);
}

// Memory map.
constexpr uintptr_t kAtcmBase       = 0x00000000u; // 64 KiB
constexpr uintptr_t kBtcmBase       = 0x41010000u; // 64 KiB
constexpr uintptr_t kMsramBase      = 0x70000000u; // 2 MiB (8 x 256 KiB)

// TI VIM (Vectored Interrupt Manager) for R5FSS0.
constexpr uintptr_t kVimBase        = 0x2FFF0000u;
constexpr uintptr_t kVimIrqVec      = kVimBase + 0x18u;
constexpr uintptr_t kVimActIrq      = kVimBase + 0x20u;
constexpr uintptr_t kVimIrqPriMask  = kVimBase + 0x28u;
inline constexpr uintptr_t vim_int_en(unsigned n)  { return kVimBase + 0x408u + ((n >> 5) & 0xFu) * 0x20u; }
inline constexpr uintptr_t vim_int_dis(unsigned n) { return kVimBase + 0x40Cu + ((n >> 5) & 0xFu) * 0x20u; }
inline constexpr uintptr_t vim_int_pri(unsigned n) { return kVimBase + 0x1000u + n * 4u; }
inline constexpr uintptr_t vim_int_vec(unsigned n) { return kVimBase + 0x2000u + n * 4u; }

// DMTIMER0 / DMTIMER1 (Core 0 / Core 1 tick timers, IRQs 152 / 153).
constexpr uintptr_t kTimer0Base     = 0x02400000u;
constexpr uintptr_t kTimer1Base     = 0x02410000u;
constexpr uintptr_t kTimerIrqEoi    = 0x20u;
constexpr uintptr_t kTimerIrqSts    = 0x28u;
constexpr uintptr_t kTimerIrqIntEna = 0x2Cu;
constexpr uintptr_t kTimerTclr      = 0x38u;
constexpr uintptr_t kTimerTcrr      = 0x3Cu;
constexpr uintptr_t kTimerTldr      = 0x40u;
constexpr uint32_t  kTimerOvfBit    = (1u << 1);
constexpr unsigned  kIrqTimer0      = 152u;
constexpr unsigned  kIrqTimer1      = 153u;

// GTC0 Global Timebase Counter (200 MHz monotonic 64-bit).
constexpr uintptr_t kGtc0Cfg1Base   = 0x00A90000u;
constexpr uintptr_t kGtcCntCr       = kGtc0Cfg1Base + 0x00u;
constexpr uintptr_t kGtcCntCvLo     = kGtc0Cfg1Base + 0x08u;
constexpr uintptr_t kGtcCntCvHi     = kGtc0Cfg1Base + 0x0Cu;
constexpr uint32_t  kGtcHz          = 200'000'000u;

// Main UART0 (16550-compatible, IRQ 210).
constexpr uintptr_t kUart0Base      = 0x02800000u;
constexpr uintptr_t kUart0Data      = kUart0Base + 0x00u;
constexpr uintptr_t kUart0Lsr       = kUart0Base + 0x14u;
constexpr uint32_t  kUartLsrDr      = (1u << 0);
constexpr uint32_t  kUartLsrThre    = (1u << 5);
constexpr unsigned  kIrqUart0       = 210u;

// MAILBOX0 clusters (stride 0x10000, IRQs 96..100).
constexpr uintptr_t kMailbox0Base   = 0x29000000u;
constexpr uintptr_t kMboxMsgOff     = 0x40u;
constexpr uintptr_t kMboxFifoStsOff = 0x80u;
constexpr uintptr_t kMboxIrqRawOff  = 0x108u;
constexpr uintptr_t kMboxIrqClrOff  = 0x10Cu;
constexpr unsigned  kIrqMailbox0    = 96u;
constexpr unsigned  kIrqMailbox1    = 97u;

// Dual-port GbE CPSW3G + PRU_ICSSG0 industrial Ethernet windows.
constexpr uintptr_t kCpsw0NussBase  = 0x08000000u;
constexpr uintptr_t kPruIcssg0Base  = 0x30000000u;

// Companion subsystem SRAM windows (for AMP handoff discovery).
constexpr uintptr_t kM4fIramBase    = 0x05000000u;
constexpr uintptr_t kM4fDramBase    = 0x05040000u;

} // namespace am243x
