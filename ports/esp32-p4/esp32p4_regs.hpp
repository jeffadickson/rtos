#pragma once
/** @file
 * @brief Verified Espressif ESP32-P4 (hw_ver3) register map from esp-idf.
 *
 * Dual HP RV32IMAC cores @ 400 MHz, 768 KiB HP L2MEM, 32 MiB PSRAM window,
 * CLIC interrupt controller, 16 MHz SYSTIMER, UART0, USB-Serial-JTAG, and
 * companion ESP32-C6 Wi-Fi 6 / BLE 5.4 radio over SDIO/SPI.
 */
#include <stdint.h>

namespace esp32p4 {

inline volatile uint32_t& reg32(uintptr_t addr) {
    return *reinterpret_cast<volatile uint32_t*>(addr);
}
inline volatile uint8_t& reg8(uintptr_t addr) {
    return *reinterpret_cast<volatile uint8_t*>(addr);
}

// Chip metadata and ROM helper (esp32p4.rom.ld).
constexpr uint16_t  kChipId               = 0x0012u;
constexpr uintptr_t kRomSetAppCpuBootAddr = 0x4FC000A8u;

// Memory map.
constexpr uintptr_t kPsramBase            = 0x48000000u; // 32 MiB window
constexpr uintptr_t kHpL2MemBase          = 0x4FF00000u; // 768 KiB total
constexpr uintptr_t kImageLoadBase        = 0x4FF20000u; // 560 KiB after L2 cache

// Core-local interrupt controller (CLIC).
constexpr uintptr_t kClicBase             = 0x20800000u;
constexpr uintptr_t kClicCtrlBase         = 0x20801000u;
constexpr uintptr_t kClicCoreStride       = 0x00010000u;
constexpr unsigned  kClicExtOffset        = 16u;
inline constexpr uintptr_t clic_int_ie(unsigned cpu, unsigned id) {
    return kClicCtrlBase + cpu * kClicCoreStride + 1u + id * 4u;
}
inline constexpr uintptr_t clic_int_attr(unsigned cpu, unsigned id) {
    return kClicCtrlBase + cpu * kClicCoreStride + 2u + id * 4u;
}
inline constexpr uintptr_t clic_int_ctl(unsigned cpu, unsigned id) {
    return kClicCtrlBase + cpu * kClicCoreStride + 3u + id * 4u;
}

// Assigned CLIC external lines (matrix slots 1..3 => mcause IDs 17..19).
constexpr unsigned  kMatrixTimerLine      = 1u;
constexpr unsigned  kMatrixIpiLine        = 2u;
constexpr unsigned  kMatrixUart0Line      = 3u;
constexpr unsigned  kClicTimerId          = kClicExtOffset + kMatrixTimerLine; // 17
constexpr unsigned  kClicIpiId            = kClicExtOffset + kMatrixIpiLine;   // 18
constexpr unsigned  kClicUart0Id          = kClicExtOffset + kMatrixUart0Line; // 19

// HPPERIPH1 peripherals (base 0x500C0000).
constexpr uintptr_t kHpPeriph1Base        = 0x500C0000u;
constexpr uintptr_t kTimg0Base            = kHpPeriph1Base + 0x02000u;
constexpr uintptr_t kTimg1Base            = kHpPeriph1Base + 0x03000u;
constexpr uintptr_t kTimgWdtConfig0Off    = 0x48u;
constexpr uintptr_t kTimgWdtWprotectOff   = 0x64u;
constexpr uint32_t  kWdtWkey              = 0x50D83AA1u;

// UART0 (16 MHz APB/UART FIFO).
constexpr uintptr_t kUart0Base            = kHpPeriph1Base + 0x0A000u;
constexpr uintptr_t kUart0Fifo            = kUart0Base + 0x00u;
constexpr uintptr_t kUart0Status          = kUart0Base + 0x1Cu;
constexpr uint32_t  kUartRxCntMask        = 0x000000FFu;
constexpr uint32_t  kUartTxCntMask        = 0x00FF0000u;
constexpr unsigned  kUartTxCntShift       = 16u;

// USB-Serial-JTAG.
constexpr uintptr_t kUsbJtagBase          = kHpPeriph1Base + 0x12000u;
constexpr uintptr_t kUsbJtagEp1           = kUsbJtagBase + 0x00u;
constexpr uintptr_t kUsbJtagEp1Conf       = kUsbJtagBase + 0x04u;
constexpr uint32_t  kUsbJtagWrDone        = (1u << 0);
constexpr uint32_t  kUsbJtagInFree        = (1u << 1);
constexpr uint32_t  kUsbJtagOutAvail      = (1u << 2);

// Interrupt matrix (Core 0 / Core 1).
constexpr uintptr_t kIntrCore0Base        = kHpPeriph1Base + 0x16000u;
constexpr uintptr_t kIntrCore1Base        = kIntrCore0Base + 0x800u;
constexpr uintptr_t kIntrMapUart0Off      = 0x07Cu;
constexpr uintptr_t kIntrMapSystimer0Off  = 0x0D4u;
constexpr uintptr_t kIntrMapSystimer1Off  = 0x0D8u;
constexpr uintptr_t kIntrMapFromCpu0Off   = 0x13Cu;
constexpr uintptr_t kIntrMapFromCpu1Off   = 0x140u;

// SYSTIMER (16 MHz 52-bit counter, UNIT0 + TARGET0/TARGET1).
constexpr uintptr_t kSystimerBase         = kHpPeriph1Base + 0x22000u;
constexpr uintptr_t kSystimerConf         = kSystimerBase + 0x00u;
constexpr uintptr_t kSystimerUnit0Op      = kSystimerBase + 0x04u;
constexpr uintptr_t kSystimerTarget0Hi    = kSystimerBase + 0x1Cu;
constexpr uintptr_t kSystimerTarget0Lo    = kSystimerBase + 0x20u;
constexpr uintptr_t kSystimerTarget1Hi    = kSystimerBase + 0x24u;
constexpr uintptr_t kSystimerTarget1Lo    = kSystimerBase + 0x28u;
constexpr uintptr_t kSystimerTarget0Conf  = kSystimerBase + 0x34u;
constexpr uintptr_t kSystimerTarget1Conf  = kSystimerBase + 0x38u;
constexpr uintptr_t kSystimerUnit0ValHi   = kSystimerBase + 0x40u;
constexpr uintptr_t kSystimerUnit0ValLo   = kSystimerBase + 0x44u;
constexpr uintptr_t kSystimerComp0Load    = kSystimerBase + 0x50u;
constexpr uintptr_t kSystimerComp1Load    = kSystimerBase + 0x54u;
constexpr uintptr_t kSystimerIntEna       = kSystimerBase + 0x64u;
constexpr uintptr_t kSystimerIntClr       = kSystimerBase + 0x6Cu;
constexpr uintptr_t kSystimerIntSt        = kSystimerBase + 0x70u;

constexpr uint32_t  kSystimerHz           = 16'000'000u;
constexpr uint32_t  kSystimerClkEn        = (1u << 31);
constexpr uint32_t  kSystimerUnit0Work    = (1u << 30);
constexpr uint32_t  kSystimerTgt0Work     = (1u << 24);
constexpr uint32_t  kSystimerTgt1Work     = (1u << 23);
constexpr uint32_t  kSystimerUnit0Upd     = (1u << 30);
constexpr uint32_t  kSystimerUnit0Valid   = (1u << 29);

// HP_SYS software IPIs and HP_SYS_CLKRST Core 1 control.
constexpr uintptr_t kHpSysBase            = kHpPeriph1Base + 0x25000u;
constexpr uintptr_t kHpSysFromCpu0        = kHpSysBase + 0x10u;
constexpr uintptr_t kHpSysFromCpu1        = kHpSysBase + 0x14u;

constexpr uintptr_t kHpSysClkRstBase      = kHpPeriph1Base + 0x26000u;
constexpr uintptr_t kHpSocClkCtrl0        = kHpSysClkRstBase + 0x14u;
constexpr uintptr_t kHpRstEn0             = kHpSysClkRstBase + 0xC0u;
constexpr uint32_t  kCore1CpuClkEn        = (1u << 4);
constexpr uint32_t  kRstEnCore1Global     = (1u << 8);

// LPAON LP_WDT & SWD (base 0x50110000).
constexpr uintptr_t kLpWdtBase            = 0x50116000u;
constexpr uintptr_t kLpWdtConfig0         = kLpWdtBase + 0x00u;
constexpr uintptr_t kLpWdtWprotect        = kLpWdtBase + 0x18u;
constexpr uintptr_t kLpWdtSwdConfig       = kLpWdtBase + 0x1Cu;
constexpr uintptr_t kLpWdtSwdWprotect     = kLpWdtBase + 0x20u;
constexpr uint32_t  kSwdWkey              = 0x50D83AA1u;
constexpr uint32_t  kSwdDisable           = (1u << 30);
constexpr uint32_t  kSwdAutoFeedEn        = (1u << 31);

} // namespace esp32p4
