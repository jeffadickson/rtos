#pragma once
/** @file
 * @brief Exact RP2350 MMIO base addresses, register offsets, bitmasks, and IRQ IDs.
 *
 * Verified directly against raspberrypi/pico-sdk src/rp2350/hardware_regs/
 * (BSD-3-Clause) and the RP2350 Datasheet.
 */
#include <stdint.h>

namespace rp2350 {

inline volatile uint32_t& reg32(uintptr_t addr) {
    return *reinterpret_cast<volatile uint32_t*>(addr);
}
inline volatile uint8_t& reg8(uintptr_t addr) {
    return *reinterpret_cast<volatile uint8_t*>(addr);
}

// Atomic register alias offsets (datasheet §2.1.2).
constexpr uintptr_t kAliasXor = 0x1000u;
constexpr uintptr_t kAliasSet = 0x2000u;
constexpr uintptr_t kAliasClr = 0x3000u;

inline void reg_set(uintptr_t addr, uint32_t bits) { reg32(addr + kAliasSet) = bits; }
inline void reg_clr(uintptr_t addr, uint32_t bits) { reg32(addr + kAliasClr) = bits; }
inline void reg_xor(uintptr_t addr, uint32_t bits) { reg32(addr + kAliasXor) = bits; }

// Memory regions.
constexpr uintptr_t kXipBase      = 0x10000000u;
constexpr uintptr_t kSramBase     = 0x20000000u;
constexpr uintptr_t kSramEnd      = 0x20082000u; // 520 KiB

// APB/AHB peripheral bases (RP2350 addressmap.h).
constexpr uintptr_t kClocksBase   = 0x40010000u;
constexpr uintptr_t kPsmBase      = 0x40018000u;
constexpr uintptr_t kResetsBase   = 0x40020000u;
constexpr uintptr_t kIoBank0Base  = 0x40028000u;
constexpr uintptr_t kIoQspiBase   = 0x40030000u;
constexpr uintptr_t kPadsBank0Base= 0x40038000u;
constexpr uintptr_t kPadsQspiBase = 0x40040000u;
constexpr uintptr_t kXoscBase     = 0x40048000u;
constexpr uintptr_t kPllSysBase   = 0x40050000u;
constexpr uintptr_t kPllUsbBase   = 0x40058000u;
constexpr uintptr_t kUart0Base    = 0x40070000u;
constexpr uintptr_t kTimer0Base   = 0x400B0000u;
constexpr uintptr_t kTimer1Base   = 0x400B8000u;
constexpr uintptr_t kXipCtrlBase  = 0x400C8000u;
constexpr uintptr_t kXipQmiBase   = 0x400D0000u;
constexpr uintptr_t kWatchdogBase = 0x400D8000u;
constexpr uintptr_t kBootramBase  = 0x400E0000u;
constexpr uintptr_t kTrngBase     = 0x400F0000u;
constexpr uintptr_t kTicksBase    = 0x40108000u;
constexpr uintptr_t kDmaBase      = 0x50000000u;
constexpr uintptr_t kUsbDpramBase = 0x50100000u;
constexpr uintptr_t kUsbRegsBase  = 0x50110000u;
constexpr uintptr_t kPio0Base     = 0x50200000u;
constexpr uintptr_t kSioBase      = 0xD0000000u;
constexpr uintptr_t kPpbBase      = 0xE0000000u;

// RESETS offsets and bits (resets.h).
constexpr uintptr_t kResetsReset     = kResetsBase + 0x00u;
constexpr uintptr_t kResetsDone      = kResetsBase + 0x08u;
constexpr uint32_t  kResetDma        = 1u << 2;
constexpr uint32_t  kResetIoBank0    = 1u << 6;
constexpr uint32_t  kResetPadsBank0  = 1u << 9;
constexpr uint32_t  kResetPio0       = 1u << 11;
constexpr uint32_t  kResetPllSys     = 1u << 14;
constexpr uint32_t  kResetPllUsb     = 1u << 15;
constexpr uint32_t  kResetTimer0     = 1u << 23;
constexpr uint32_t  kResetTrng       = 1u << 25;
constexpr uint32_t  kResetUart0      = 1u << 26;
constexpr uint32_t  kResetUsbCtrl    = 1u << 28;

// PSM offsets and bits (psm.h).
constexpr uintptr_t kPsmFrceOff      = kPsmBase + 0x04u;
constexpr uint32_t  kPsmProc1        = 1u << 24;

// XOSC offsets (xosc.h).
constexpr uintptr_t kXoscCtrl        = kXoscBase + 0x00u;
constexpr uintptr_t kXoscStatus      = kXoscBase + 0x04u;
constexpr uintptr_t kXoscStartup     = kXoscBase + 0x0Cu;
constexpr uint32_t  kXoscEnableValue = 0xFABAA0u; // ENABLE=0xFAB | FREQ_RANGE=1_15MHZ (0xAA0)
constexpr uint32_t  kXoscStatusStable= 1u << 31;

// PLL offsets (pll.h).
constexpr uintptr_t kPllCsOff        = 0x00u;
constexpr uintptr_t kPllPwrOff       = 0x04u;
constexpr uintptr_t kPllFbdivOff     = 0x08u;
constexpr uintptr_t kPllPrimOff      = 0x0Cu;
constexpr uint32_t  kPllCsLock       = 1u << 31;
constexpr uint32_t  kPllPwrPd        = 1u << 0;
constexpr uint32_t  kPllPwrPostdivPd = 1u << 3;
constexpr uint32_t  kPllPwrVcoPd     = 1u << 5;

// CLOCKS offsets (clocks.h).
constexpr uintptr_t kClkRefCtrl      = kClocksBase + 0x30u;
constexpr uintptr_t kClkRefDiv       = kClocksBase + 0x34u;
constexpr uintptr_t kClkRefSel       = kClocksBase + 0x38u;
constexpr uintptr_t kClkSysCtrl      = kClocksBase + 0x3Cu;
constexpr uintptr_t kClkSysDiv       = kClocksBase + 0x40u;
constexpr uintptr_t kClkSysSel       = kClocksBase + 0x44u;
constexpr uintptr_t kClkPeriCtrl     = kClocksBase + 0x48u;
constexpr uintptr_t kClkUsbCtrl      = kClocksBase + 0x60u;
constexpr uintptr_t kClkUsbDiv       = kClocksBase + 0x64u;

// TICKS offsets (ticks.h): 1 MHz generators driven by 12 MHz CLK_REF.
constexpr uintptr_t kTicksProc0Ctrl    = kTicksBase + 0x00u;
constexpr uintptr_t kTicksProc0Cycles  = kTicksBase + 0x04u;
constexpr uintptr_t kTicksProc1Ctrl    = kTicksBase + 0x0Cu;
constexpr uintptr_t kTicksProc1Cycles  = kTicksBase + 0x10u;
constexpr uintptr_t kTicksTimer0Ctrl   = kTicksBase + 0x18u;
constexpr uintptr_t kTicksTimer0Cycles = kTicksBase + 0x1Cu;
constexpr uintptr_t kTicksTimer1Ctrl   = kTicksBase + 0x24u;
constexpr uintptr_t kTicksTimer1Cycles = kTicksBase + 0x28u;
constexpr uintptr_t kTicksWdCtrl       = kTicksBase + 0x2Cu;
constexpr uintptr_t kTicksWdCycles     = kTicksBase + 0x30u;

// IO_BANK0 & PADS_BANK0 (RP2350 adds ISO at bit 8!).
constexpr uintptr_t kGpioCtrl(unsigned pin) { return kIoBank0Base + 0x04u + pin * 8u; }
constexpr uintptr_t kGpioPad(unsigned pin)  { return kPadsBank0Base + 0x04u + pin * 4u; }
constexpr uint32_t  kPadIso          = 1u << 8;
constexpr uint32_t  kPadOd           = 1u << 7;
constexpr uint32_t  kPadIe           = 1u << 6;
constexpr uint32_t  kPadDriveMask    = 3u << 4;
constexpr uint32_t  kPadDrive12mA    = 3u << 4;
constexpr uint32_t  kPadPue          = 1u << 3;
constexpr uint32_t  kPadPde          = 1u << 2;
constexpr uint32_t  kPadSchmitt      = 1u << 1;
constexpr uint32_t  kPadSlewFast     = 1u << 0;

constexpr uint32_t  kFuncUart        = 2u;
constexpr uint32_t  kFuncSio         = 5u;
constexpr uint32_t  kFuncPio0        = 6u;
constexpr uint32_t  kFuncNull        = 0x1Fu;

// SIO offsets (sio.h).
constexpr uintptr_t kSioCpuid        = kSioBase + 0x000u;
constexpr uintptr_t kSioGpioIn       = kSioBase + 0x004u;
constexpr uintptr_t kSioGpioOut      = kSioBase + 0x010u;
constexpr uintptr_t kSioGpioOutSet   = kSioBase + 0x018u;
constexpr uintptr_t kSioGpioOutClr   = kSioBase + 0x020u;
constexpr uintptr_t kSioGpioOe       = kSioBase + 0x030u;
constexpr uintptr_t kSioGpioOeSet    = kSioBase + 0x038u;
constexpr uintptr_t kSioGpioOeClr    = kSioBase + 0x040u;
constexpr uintptr_t kSioFifoSt       = kSioBase + 0x050u;
constexpr uintptr_t kSioFifoWr       = kSioBase + 0x054u;
constexpr uintptr_t kSioFifoRd       = kSioBase + 0x058u;
constexpr uintptr_t kSioSpinlock(unsigned n) { return kSioBase + 0x100u + n * 4u; }
constexpr uintptr_t kSioDoorbellOutSet = kSioBase + 0x180u;
constexpr uintptr_t kSioDoorbellOutClr = kSioBase + 0x184u;
constexpr uintptr_t kSioDoorbellInSet  = kSioBase + 0x188u;
constexpr uintptr_t kSioDoorbellInClr  = kSioBase + 0x18Cu;
constexpr uint32_t  kSioFifoRdy      = 1u << 1;
constexpr uint32_t  kSioFifoVld      = 1u << 0;

// TIMER0 offsets (timer.h, 1 MHz monotonic).
constexpr uintptr_t kTimer0Alarm0    = kTimer0Base + 0x10u;
constexpr uintptr_t kTimer0Alarm1    = kTimer0Base + 0x14u;
constexpr uintptr_t kTimer0Armed     = kTimer0Base + 0x20u;
constexpr uintptr_t kTimer0RawH      = kTimer0Base + 0x24u;
constexpr uintptr_t kTimer0RawL      = kTimer0Base + 0x28u;
constexpr uintptr_t kTimer0Intr      = kTimer0Base + 0x38u;
constexpr uintptr_t kTimer0Inte      = kTimer0Base + 0x3Cu;

// UART0 PL011 offsets (uart.h).
constexpr uintptr_t kUart0Dr         = kUart0Base + 0x00u;
constexpr uintptr_t kUart0Fr         = kUart0Base + 0x18u;
constexpr uintptr_t kUart0Ibrd       = kUart0Base + 0x24u;
constexpr uintptr_t kUart0Fbrd       = kUart0Base + 0x28u;
constexpr uintptr_t kUart0LcrH       = kUart0Base + 0x2Cu;
constexpr uintptr_t kUart0Cr         = kUart0Base + 0x30u;
constexpr uint32_t  kUartFrRxfe      = 1u << 4;
constexpr uint32_t  kUartFrTxff      = 1u << 5;
constexpr uint32_t  kUartFrBusy      = 1u << 3;

// PIO0 offsets (pio.h).
constexpr uintptr_t kPio0Ctrl        = kPio0Base + 0x00u;
constexpr uintptr_t kPio0Fstat       = kPio0Base + 0x04u;
constexpr uintptr_t kPio0Fdebug      = kPio0Base + 0x08u;
constexpr uintptr_t kPio0Txf(unsigned sm) { return kPio0Base + 0x10u + sm * 4u; }
constexpr uintptr_t kPio0Rxf(unsigned sm) { return kPio0Base + 0x20u + sm * 4u; }
constexpr uintptr_t kPio0InputSyncBypass = kPio0Base + 0x38u;
constexpr uintptr_t kPio0InstrMem(unsigned i) { return kPio0Base + 0x48u + i * 4u; }
constexpr uintptr_t kPio0SmBase(unsigned sm)  { return kPio0Base + 0xC8u + sm * 0x18u; }
constexpr uintptr_t kPioSmClkdivOff    = 0x00u;
constexpr uintptr_t kPioSmExecCtrlOff  = 0x04u;
constexpr uintptr_t kPioSmShiftCtrlOff = 0x08u;
constexpr uintptr_t kPioSmInstrOff     = 0x10u;
constexpr uintptr_t kPioSmPinCtrlOff   = 0x14u;

// DMA offsets (dma.h).
constexpr uintptr_t kDmaChBase(unsigned ch) { return kDmaBase + ch * 0x40u; }
constexpr uintptr_t kDmaReadAddrOff    = 0x00u;
constexpr uintptr_t kDmaWriteAddrOff   = 0x04u;
constexpr uintptr_t kDmaTransCountOff  = 0x08u;
constexpr uintptr_t kDmaCtrlTrigOff    = 0x0Cu;
constexpr uintptr_t kDmaAbort          = kDmaBase + 0x464u;
constexpr uint32_t  kDmaCtrlEn         = 1u << 0;
constexpr uint32_t  kDmaCtrlDataSize32 = 2u << 2;
constexpr uint32_t  kDmaCtrlDataSize8  = 0u << 2;
constexpr uint32_t  kDmaCtrlIncrRead   = 1u << 4;
constexpr uint32_t  kDmaCtrlIncrWrite  = 1u << 5;
constexpr uint32_t  kDmaCtrlTreqShift  = 17u;
constexpr uint32_t  kDmaCtrlTreqUnpaced= 0x3Fu;
constexpr uint32_t  kDmaCtrlBswap      = 1u << 24;
constexpr uint32_t  kDmaCtrlBusy       = 1u << 26;

// USB controller offsets (usb.h).
constexpr uintptr_t kUsbMainCtrl       = kUsbRegsBase + 0x40u;
constexpr uintptr_t kUsbSieCtrl        = kUsbRegsBase + 0x4Cu;
constexpr uintptr_t kUsbSieStatus      = kUsbRegsBase + 0x50u;
constexpr uintptr_t kUsbIntEpCtrl      = kUsbRegsBase + 0x54u;
constexpr uintptr_t kUsbBuffStatus     = kUsbRegsBase + 0x58u;
constexpr uintptr_t kUsbEpStallArm     = kUsbRegsBase + 0x68u;
constexpr uintptr_t kUsbMuxing         = kUsbRegsBase + 0x74u;
constexpr uintptr_t kUsbPwr            = kUsbRegsBase + 0x78u;
constexpr uintptr_t kUsbIntr           = kUsbRegsBase + 0x8Cu;
constexpr uintptr_t kUsbInte           = kUsbRegsBase + 0x90u;
constexpr uintptr_t kUsbInts           = kUsbRegsBase + 0x98u;
constexpr uintptr_t kUsbAddrEndp       = kUsbRegsBase + 0x00u;

// XIP_QMI CS1 & TRNG.
constexpr uintptr_t kQmiM1Timing       = kXipQmiBase + 0x20u;
constexpr uintptr_t kQmiM1Rfmt         = kXipQmiBase + 0x24u;
constexpr uintptr_t kQmiM1Rcmd         = kXipQmiBase + 0x28u;
constexpr uintptr_t kQmiM1Wfmt         = kXipQmiBase + 0x2Cu;
constexpr uintptr_t kQmiM1Wcmd         = kXipQmiBase + 0x30u;
constexpr uintptr_t kTrngRngImr        = kTrngBase + 0x100u;
constexpr uintptr_t kTrngRngIsr        = kTrngBase + 0x104u;
constexpr uintptr_t kTrngRndSourceEn   = kTrngBase + 0x12Cu;
constexpr uintptr_t kTrngSampleCnt1    = kTrngBase + 0x130u;
constexpr uintptr_t kTrngEhrData0      = kTrngBase + 0x114u;
constexpr uintptr_t kTrngSwReset       = kTrngBase + 0x140u;

// RP2350 NVIC IRQ numbers (intctrl.h).
constexpr unsigned kIrqTimer0_0 = 0u;
constexpr unsigned kIrqTimer0_1 = 1u;
constexpr unsigned kIrqDma0     = 10u;
constexpr unsigned kIrqUsbCtrl  = 14u;
constexpr unsigned kIrqPio0_0   = 15u;
constexpr unsigned kIrqIoBank0  = 21u;
constexpr unsigned kIrqSioFifo  = 25u;
constexpr unsigned kIrqSioBell  = 26u;
constexpr unsigned kIrqUart0    = 33u;
constexpr unsigned kNvicLines   = 52u;

// Cortex-M33 PPB registers.
constexpr uintptr_t kNvicIser0   = kPpbBase + 0xE100u;
constexpr uintptr_t kNvicIser1   = kPpbBase + 0xE104u;
constexpr uintptr_t kNvicIcer0   = kPpbBase + 0xE180u;
constexpr uintptr_t kNvicIprBase = kPpbBase + 0xE400u;
constexpr uintptr_t kScbVtor     = kPpbBase + 0xED08u;
constexpr uintptr_t kScbAircr    = kPpbBase + 0xED0Cu;
constexpr uintptr_t kScbCcr      = kPpbBase + 0xED14u;
constexpr uintptr_t kScbShpr2    = kPpbBase + 0xED1Cu;
constexpr uintptr_t kScbShpr3    = kPpbBase + 0xED20u;
constexpr uintptr_t kScbShcsr    = kPpbBase + 0xED24u;
constexpr uintptr_t kScbCfsr     = kPpbBase + 0xED28u;
constexpr uintptr_t kScbHfsr     = kPpbBase + 0xED2Cu;
constexpr uintptr_t kScbMmfar    = kPpbBase + 0xED34u;
constexpr uintptr_t kScbBfar     = kPpbBase + 0xED38u;

// PMSAv8 MPU registers (ARMv8-M Mainline).
constexpr uintptr_t kMpuType     = kPpbBase + 0xED90u;
constexpr uintptr_t kMpuCtrl     = kPpbBase + 0xED94u;
constexpr uintptr_t kMpuRnr      = kPpbBase + 0xED98u;
constexpr uintptr_t kMpuRbar     = kPpbBase + 0xED9Cu;
constexpr uintptr_t kMpuRlar     = kPpbBase + 0xEDA0u;
constexpr uintptr_t kMpuMair0    = kPpbBase + 0xEDC0u;
constexpr uintptr_t kMpuMair1    = kPpbBase + 0xEDC4u;

// RP2350 BootROM lookup constants (bootrom_constants.h).
constexpr uint32_t kBootromTableLookupOffset = 0x16u;
constexpr uint32_t kRtFlagFuncArmSec         = 0x0004u;
constexpr uint32_t kRomCodeConnectFlash      = uint32_t('I') | (uint32_t('F') << 8);
constexpr uint32_t kRomCodeFlashExitXip      = uint32_t('E') | (uint32_t('X') << 8);
constexpr uint32_t kRomCodeFlashErase        = uint32_t('R') | (uint32_t('E') << 8);
constexpr uint32_t kRomCodeFlashProgram      = uint32_t('R') | (uint32_t('P') << 8);
constexpr uint32_t kRomCodeFlashFlush        = uint32_t('F') | (uint32_t('C') << 8);
constexpr uint32_t kRomCodeFlashEnterCmdXip  = uint32_t('C') | (uint32_t('X') << 8);
constexpr uint32_t kRomCodeReboot            = uint32_t('R') | (uint32_t('B') << 8);

} // namespace rp2350
