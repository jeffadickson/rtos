/**
 * @file fx_nexrt_ram_driver.cpp
 * @brief Zero-heap FileX I/O block driver backed by caller-owned rtos::fs::RamDisk memory.
 */
#include "rtos_filex.hpp"
#include <string.h>

extern "C" {
CHAR _fx_version_id[] = "FileX-NexRT 6.5 (Standalone Zero-Heap)";
}

extern "C" VOID fx_nexrt_ram_driver(FX_MEDIA* media_ptr) {
    if (!media_ptr || !media_ptr->fx_media_driver_info) {
        if (media_ptr) media_ptr->fx_media_driver_status = FX_IO_ERROR;
        return;
    }
    auto* disk = static_cast<rtos::fs::RamDisk*>(media_ptr->fx_media_driver_info);
    switch (media_ptr->fx_media_driver_request) {
        case FX_DRIVER_READ: {
            const ULONG lba = media_ptr->fx_media_driver_logical_sector + media_ptr->fx_media_driver_physical_sector;
            const ULONG cnt = media_ptr->fx_media_driver_sectors;
            if (lba + cnt > disk->total_sectors) {
                media_ptr->fx_media_driver_status = FX_IO_ERROR;
                return;
            }
            memcpy(media_ptr->fx_media_driver_buffer,
                   disk->storage + static_cast<size_t>(lba) * disk->sector_bytes,
                   static_cast<size_t>(cnt) * disk->sector_bytes);
            media_ptr->fx_media_driver_status = FX_SUCCESS;
            break;
        }
        case FX_DRIVER_WRITE: {
            if (disk->read_only) {
                media_ptr->fx_media_driver_status = FX_WRITE_PROTECT;
                return;
            }
            const ULONG lba = media_ptr->fx_media_driver_logical_sector + media_ptr->fx_media_driver_physical_sector;
            const ULONG cnt = media_ptr->fx_media_driver_sectors;
            if (lba + cnt > disk->total_sectors) {
                media_ptr->fx_media_driver_status = FX_IO_ERROR;
                return;
            }
            memcpy(disk->storage + static_cast<size_t>(lba) * disk->sector_bytes,
                   media_ptr->fx_media_driver_buffer,
                   static_cast<size_t>(cnt) * disk->sector_bytes);
            media_ptr->fx_media_driver_status = FX_SUCCESS;
            break;
        }
        case FX_DRIVER_INIT:
        case FX_DRIVER_UNINIT:
        case FX_DRIVER_FLUSH:
        case FX_DRIVER_ABORT:
        case FX_DRIVER_RELEASE_SECTORS:
            media_ptr->fx_media_driver_status = FX_SUCCESS;
            break;
        case FX_DRIVER_BOOT_READ:
            if (disk->total_sectors == 0u) {
                media_ptr->fx_media_driver_status = FX_IO_ERROR;
                return;
            }
            memcpy(media_ptr->fx_media_driver_buffer, disk->storage, disk->sector_bytes);
            media_ptr->fx_media_driver_status = FX_SUCCESS;
            break;
        case FX_DRIVER_BOOT_WRITE:
            if (disk->read_only || disk->total_sectors == 0u) {
                media_ptr->fx_media_driver_status = FX_IO_ERROR;
                return;
            }
            memcpy(disk->storage, media_ptr->fx_media_driver_buffer, disk->sector_bytes);
            media_ptr->fx_media_driver_status = FX_SUCCESS;
            break;
        default:
            media_ptr->fx_media_driver_status = FX_IO_ERROR;
            break;
    }
}
