#pragma once
/** @file
 * @brief Verified ESP32-S3 (Xtensa LX7 dual-core) MMIO bases, bitfields, and IRQ IDs.
 *
 * Constants sourced directly from espressif/esp-idf components/soc/esp32s3/.
 */
#include <stdint.h>

namespace esp32s3 {

inline volatile uint32_t& reg32(uintptr_t addr) {
    return *reinterpret_cast<volatile uint32_t*>(addr);
}

// Memory map.
constexpr uintptr_t kIramBase = 0x40374000u;
constexpr uintptr_t kDramBase = 0x3FCB0000u;

// Peripheral register bases.
constexpr uintptr_t kUart0Base          = 0x60000000u;
constexpr uintptr_t kRtcCntlBase        = 0x60008000u;
constexpr uintptr_t kTimg0Base          = 0x6001F000u;
constexpr uintptr_t kTimg1Base          = 0x60020000u;
constexpr uintptr_t kSystimerBase       = 0x60023000u;
constexpr uintptr_t kUsbSerialJtagBase  = 0x60038000u;
constexpr uintptr_t kSystemBase         = 0x600C0000u;
constexpr uintptr_t kIntrCore0Base      = 0x600C2000u;
constexpr uintptr_t kIntrCore1Base      = 0x600C2800u;

// UART0 registers.
constexpr uintptr_t kUart0Fifo          = kUart0Base + 0x00u;
constexpr uintptr_t kUart0Status        = kUart0Base + 0x1Cu;
constexpr uint32_t  kUartRxCntMask      = 0x000003FFu;
constexpr uint32_t  kUartTxCntShift     = 16u;
constexpr uint32_t  kUartTxCntMask      = 0x03FF0000u;

// USB-Serial-JTAG hardware console registers.
constexpr uintptr_t kUsbJtagEp1         = kUsbSerialJtagBase + 0x00u;
constexpr uintptr_t kUsbJtagEp1Conf     = kUsbSerialJtagBase + 0x04u;
constexpr uint32_t  kUsbJtagWrDone      = (1u << 0);
constexpr uint32_t  kUsbJtagInFree      = (1u << 1);
constexpr uint32_t  kUsbJtagOutAvail    = (1u << 2);

// RTC_CNTL watchdog & Core 1 stall registers.
constexpr uintptr_t kRtcOptions0        = kRtcCntlBase + 0x00u;
constexpr uintptr_t kRtcWdtConfig0      = kRtcCntlBase + 0x98u;
constexpr uintptr_t kRtcWdtWprotect     = kRtcCntlBase + 0xB0u;
constexpr uintptr_t kRtcSwdConf         = kRtcCntlBase + 0xB4u;
constexpr uintptr_t kRtcSwdWprotect     = kRtcCntlBase + 0xB8u;
constexpr uintptr_t kRtcSwCpuStall      = kRtcCntlBase + 0xBCu;
constexpr uintptr_t kRtcStore5          = kRtcCntlBase + 0xC4u;
constexpr uint32_t  kWdtWkey            = 0x50D83AA1u;
constexpr uint32_t  kSwdWkey            = 0x8F1D312Au;
constexpr uint32_t  kSwdAutoFeedEn      = (1u << 31);
constexpr uint32_t  kSwdDisable         = (1u << 30);

// Timer Group 0/1 watchdogs.
constexpr uintptr_t kTimg0WdtConfig0    = kTimg0Base + 0x48u;
constexpr uintptr_t kTimg0WdtWprotect   = kTimg0Base + 0x64u;
constexpr uintptr_t kTimg1WdtConfig0    = kTimg1Base + 0x48u;
constexpr uintptr_t kTimg1WdtWprotect   = kTimg1Base + 0x64u;

// SYSTIMER (16 MHz 52-bit monotonic counter, TARGET0 = Core 0 tick, TARGET1 = Core 1 tick).
constexpr uint32_t  kSystimerHz         = 16'000'000u;
constexpr uintptr_t kSystimerConf       = kSystimerBase + 0x00u;
constexpr uint32_t  kSystimerClkEn      = (1u << 31);
constexpr uint32_t  kSystimerUnit0Work  = (1u << 30);
constexpr uint32_t  kSystimerTgt0Work   = (1u << 24);
constexpr uint32_t  kSystimerTgt1Work   = (1u << 23);
constexpr uintptr_t kSystimerUnit0Op    = kSystimerBase + 0x04u;
constexpr uint32_t  kSystimerUnit0Upd   = (1u << 30);
constexpr uint32_t  kSystimerUnit0Valid = (1u << 29);
constexpr uintptr_t kSystimerTgt0Hi     = kSystimerBase + 0x1Cu;
constexpr uintptr_t kSystimerTgt0Lo     = kSystimerBase + 0x20u;
constexpr uintptr_t kSystimerTgt1Hi     = kSystimerBase + 0x24u;
constexpr uintptr_t kSystimerTgt1Lo     = kSystimerBase + 0x28u;
constexpr uintptr_t kSystimerTgt0Conf   = kSystimerBase + 0x34u;
constexpr uintptr_t kSystimerTgt1Conf   = kSystimerBase + 0x38u;
constexpr uintptr_t kSystimerUnit0ValHi = kSystimerBase + 0x40u;
constexpr uintptr_t kSystimerUnit0ValLo = kSystimerBase + 0x44u;
constexpr uintptr_t kSystimerComp0Load  = kSystimerBase + 0x50u;
constexpr uintptr_t kSystimerComp1Load  = kSystimerBase + 0x54u;
constexpr uintptr_t kSystimerIntEna     = kSystimerBase + 0x64u;
constexpr uintptr_t kSystimerIntRaw     = kSystimerBase + 0x68u;
constexpr uintptr_t kSystimerIntClr     = kSystimerBase + 0x6Cu;

// SYSTEM Core 1 control & cross-CPU software interrupt registers.
constexpr uintptr_t kSysCore1Ctrl0      = kSystemBase + 0x00u;
constexpr uint32_t  kCore1Runstall      = (1u << 0);
constexpr uint32_t  kCore1ClkGateEn     = (1u << 1);
constexpr uint32_t  kCore1Resetting     = (1u << 2);
constexpr uintptr_t kSysCore1Ctrl1      = kSystemBase + 0x04u;
constexpr uintptr_t kSysFromCpu0        = kSystemBase + 0x30u;
constexpr uintptr_t kSysFromCpu1        = kSystemBase + 0x34u;

// Interrupt Matrix offsets relative to INTERRUPT_CORE0_BASE / INTERRUPT_CORE1_BASE.
constexpr uintptr_t kIntrUart0MapOff    = 0x06Cu;
constexpr uintptr_t kIntrSystimer0Off   = 0x0E4u;
constexpr uintptr_t kIntrSystimer1Off   = 0x0E8u;
constexpr uintptr_t kIntrFromCpu0Off    = 0x13Cu;
constexpr uintptr_t kIntrFromCpu1Off    = 0x140u;

// Xtensa LX7 Level-1 external interrupt lines assigned by NexRT.
constexpr unsigned kIrqLineTick         = 0u; // Level 1 external
constexpr unsigned kIrqLineIpi          = 1u; // Level 1 external
constexpr unsigned kIrqLineUart0        = 2u; // Level 1 external

// ROM helper address verified from esp32s3.rom.ld.
constexpr uintptr_t kRomSetAppCpuBootAddr = 0x40000720u;

} // namespace esp32s3
