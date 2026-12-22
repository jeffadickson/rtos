#pragma once
/**
 * @file rtos_filex.hpp
 * @brief Zero-heap FileX FAT12/16/32 RAM-disk and NexRT FlashBackend adapter.
 */
#include <stddef.h>
#include <stdint.h>
#include "fx_api.h"
#include "fx_fault_tolerant.h"
#if RTOS_SYNC
#include "rtos_mutex.hpp"
#endif

namespace rtos::fs {

struct RamDisk {
    uint8_t* storage{};
    size_t sector_bytes{512u};
    size_t total_sectors{};
    bool read_only{};
};

extern "C" VOID fx_nexrt_ram_driver(FX_MEDIA* media_ptr);

/** @brief Optional mutex-serialized standalone FileX volume handle (zero heap). */
class FileXVolume {
    FX_MEDIA media_{};
    bool open_{};
#if RTOS_SYNC
    Mutex lock_{};
#endif
public:
    constexpr FileXVolume() = default;
    FileXVolume(const FileXVolume&) = delete;
    FileXVolume& operator=(const FileXVolume&) = delete;

    FX_MEDIA& raw() { return media_; }
    bool is_open() const { return open_; }

    UINT format(RamDisk& disk, const char* name, void* scratch, size_t scratch_bytes,
                UINT sectors_per_cluster = 1u, UINT root_entries = 64u) {
        if (!disk.storage || !scratch || scratch_bytes < disk.sector_bytes) return FX_BUFFER_ERROR;
        return fx_media_format(&media_, &fx_nexrt_ram_driver, &disk,
                               static_cast<UCHAR*>(scratch), static_cast<ULONG>(scratch_bytes),
                               const_cast<CHAR*>(name ? name : "NEXRT"),
                               1u, root_entries, 0u,
                               static_cast<ULONG>(disk.total_sectors),
                               static_cast<ULONG>(disk.sector_bytes),
                               sectors_per_cluster, 1u, 1u);
    }

    UINT open(RamDisk& disk, const char* name, void* scratch, size_t scratch_bytes) {
        if (!disk.storage || !scratch || scratch_bytes < disk.sector_bytes) return FX_BUFFER_ERROR;
        UINT st = fx_media_open(&media_, const_cast<CHAR*>(name ? name : "NEXRT"),
                                &fx_nexrt_ram_driver, &disk,
                                scratch, static_cast<ULONG>(scratch_bytes));
        open_ = (st == FX_SUCCESS);
        return st;
    }

    UINT enable_fault_tolerant(void* log_buf, size_t log_bytes) {
        if (!open_ || !log_buf || log_bytes == 0u) return FX_MEDIA_NOT_OPEN;
        return fx_fault_tolerant_enable(&media_, log_buf, static_cast<ULONG>(log_bytes));
    }

    UINT flush() { return open_ ? fx_media_flush(&media_) : FX_MEDIA_NOT_OPEN; }

    UINT close() {
        if (!open_) return FX_SUCCESS;
        UINT st = fx_media_close(&media_);
        open_ = false;
        return st;
    }
};

} // namespace rtos::fs
