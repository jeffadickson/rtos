#pragma once
/** @file
 * @brief RP2350 QSPI Flash backend for rtos::storage::JournalFs (top 512 KiB partition).
 *
 * Uses RAM-resident (.time_critical) BootROM calls with optional SMP Core 1 lockout
 * over SIO_IRQ_FIFO so XIP instruction fetches never race with erase/program.
 */
#include "rtos_storage.hpp"

namespace pico2w {

class Rp2350FlashBackend {
public:
    static constexpr uint32_t kPartitionOffset = 0x00380000u; // 3.5 MiB into 4 MiB flash
    static constexpr uint32_t kPartitionBytes  = 0x00080000u; // 512 KiB
    static constexpr uint32_t kBlockBytes      = 4096u;       // 4 KiB sector erase
    static constexpr uint32_t kPageBytes       = 256u;        // 256 B program page
    static constexpr uint32_t kPagesPerBlock   = kBlockBytes / kPageBytes; // 16
    static constexpr uint32_t kBlockCount      = kPartitionBytes / kBlockBytes; // 128

    constexpr Rp2350FlashBackend() = default;
    rtos::storage::FlashBackend backend();

private:
    static rtos::storage::IoStatus read_page(void* ctx, uint32_t block, uint32_t page,
                                             uint8_t* data, size_t data_len,
                                             uint8_t* spare, size_t spare_len);
    static rtos::storage::IoStatus program_page(void* ctx, uint32_t block, uint32_t page,
                                                const uint8_t* data, size_t data_len,
                                                const uint8_t* spare, size_t spare_len);
    static rtos::storage::IoStatus erase_block(void* ctx, uint32_t block);
    static bool is_factory_bad(void*, uint32_t) { return false; }
};

/// Called from RAM-resident SIO_IRQ_FIFO handler when Core 0 requests QSPI lockout.
extern "C" void rp2350_flash_lockout_isr();

} // namespace pico2w
