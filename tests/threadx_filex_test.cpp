/** @file
 * @brief Host verification of vendored Eclipse ThreadX FileX (standalone + Fault-Tolerant).
 */
#include "rtos_filex.hpp"
#include <cassert>
#include <cstring>

namespace {
static uint8_t g_disk_mem[256 * 512]{};
static uint8_t g_media_buf[512]{};
static uint8_t g_ft_buf[4096]{};
}

int main() {
    fx_system_initialize();

    rtos::fs::RamDisk disk{};
    disk.storage = g_disk_mem;
    disk.sector_bytes = 512u;
    disk.total_sectors = 256u;

    rtos::fs::FileXVolume vol;
    assert(vol.format(disk, "NEXRT", g_media_buf, sizeof(g_media_buf), 1u, 64u) == FX_SUCCESS);
    assert(vol.open(disk, "NEXRT", g_media_buf, sizeof(g_media_buf)) == FX_SUCCESS);
    assert(vol.enable_fault_tolerant(g_ft_buf, sizeof(g_ft_buf)) == FX_SUCCESS);

    assert(fx_directory_create(&vol.raw(), const_cast<CHAR*>("LOGS")) == FX_SUCCESS);
    assert(fx_file_create(&vol.raw(), const_cast<CHAR*>("LOGS/BOOT.TXT")) == FX_SUCCESS);

    FX_FILE f{};
    assert(fx_file_open(&vol.raw(), &f, const_cast<CHAR*>("LOGS/BOOT.TXT"), FX_OPEN_FOR_WRITE) == FX_SUCCESS);
    const char payload[] = "NexRT + Eclipse FileX fault-tolerant FAT check OK";
    assert(fx_file_write(&f, const_cast<char*>(payload), sizeof(payload) - 1u) == FX_SUCCESS);
    assert(fx_file_close(&f) == FX_SUCCESS);
    assert(vol.flush() == FX_SUCCESS);
    assert(vol.close() == FX_SUCCESS);

    // Reopen and verify exact bytes persisted on disk.
    assert(vol.open(disk, "NEXRT", g_media_buf, sizeof(g_media_buf)) == FX_SUCCESS);
    assert(fx_file_open(&vol.raw(), &f, const_cast<CHAR*>("LOGS/BOOT.TXT"), FX_OPEN_FOR_READ) == FX_SUCCESS);
    char readback[128]{};
    ULONG actual = 0u;
    assert(fx_file_read(&f, readback, sizeof(readback) - 1u, &actual) == FX_SUCCESS);
    assert(actual == sizeof(payload) - 1u);
    assert(std::memcmp(readback, payload, actual) == 0);
    assert(fx_file_close(&f) == FX_SUCCESS);
    assert(vol.close() == FX_SUCCESS);
    return 0;
}
