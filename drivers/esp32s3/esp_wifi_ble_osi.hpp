#pragma once
/** @file
 * @brief Zero-heap NexRT OSI adapter for Espressif ESP32-S3 Wi-Fi and Bluetooth
 *        controller binary blobs (wifi_osi_funcs_t v9 + bt_osi_funcs_t).
 *
 * Host-testable without ESP32-S3 hardware: all timers, radio packet slabs,
 * mutexes, semaphores, queues, and event flags come strictly from boot-static
 * NexRT pools. No malloc/free or dynamic C++ constructors are used.
 */
#include "rtos_ipc.hpp"
#include <stddef.h>
#include <stdint.h>

namespace esp32s3::osi {

constexpr int32_t  kWifiOsiVersion = 0x00000009;
constexpr uint32_t kWifiOsiMagic   = 0xDEADBEAFu;
constexpr uint32_t kBtOsiVersion   = 0x00010002u;
constexpr uint32_t kTimeBlocking   = 0xFFFFFFFFu;

/// Platform hooks supplied by the board (or mock implementation in host tests).
struct PlatformOps {
    void* context{};
    int64_t (*time_us)(void* ctx){};
    uint32_t (*random_u32)(void* ctx){};
    int (*read_mac)(void* ctx, uint8_t mac[6], unsigned type){};
    void (*log_line)(void* ctx, const char* tag, const char* msg){};
};

/// ABI-matched subset/layout of Espressif wifi_osi_funcs_t (version 9).
struct WifiOsiTable {
    int32_t  version;
    bool     (*env_is_chip)(void);
    void*    (*semphr_create)(uint32_t max, uint32_t init);
    void     (*semphr_delete)(void* sem);
    int32_t  (*semphr_take)(void* sem, uint32_t block_ticks);
    int32_t  (*semphr_give)(void* sem);
    void*    (*mutex_create)(void);
    void     (*mutex_delete)(void* mtx);
    int32_t  (*mutex_lock)(void* mtx);
    int32_t  (*mutex_unlock)(void* mtx);
    void*    (*queue_create)(uint32_t len, uint32_t item_size);
    void     (*queue_delete)(void* q);
    int32_t  (*queue_send)(void* q, void* item, uint32_t block_ticks);
    int32_t  (*queue_recv)(void* q, void* item, uint32_t block_ticks);
    uint32_t (*queue_msg_waiting)(void* q);
    void*    (*event_group_create)(void);
    void     (*event_group_delete)(void* eg);
    uint32_t (*event_group_set_bits)(void* eg, uint32_t bits);
    uint32_t (*event_group_clear_bits)(void* eg, uint32_t bits);
    uint32_t (*event_group_wait_bits)(void* eg, uint32_t mask, int clear_on_exit,
                                      int wait_all, uint32_t block_ticks);
    void*    (*alloc_static)(size_t bytes);
    void     (*free_static)(void* ptr);
    uint32_t (*free_pool_bytes)(void);
    uint32_t (*rand_u32)(void);
    int      (*read_mac)(uint8_t* mac, unsigned type);
    int64_t  (*time_us)(void);
    uint32_t magic;
};

/// Minimal zero-heap BT controller OSI table aligned with ESP-IDF bt_osi_funcs_t concepts.
struct BtOsiTable {
    uint32_t version;
    void*    (*semphr_create)(uint32_t max, uint32_t init);
    void     (*semphr_delete)(void* sem);
    int32_t  (*semphr_take)(void* sem, uint32_t block_ticks);
    int32_t  (*semphr_give)(void* sem);
    void*    (*mutex_create)(void);
    void     (*mutex_delete)(void* mtx);
    int32_t  (*mutex_lock)(void* mtx);
    int32_t  (*mutex_unlock)(void* mtx);
    void*    (*alloc_static)(size_t bytes);
    void     (*free_static)(void* ptr);
    int64_t  (*time_us)(void);
    uint32_t (*rand_u32)(void);
};

struct Stats {
    uint32_t slab_allocs{};
    uint32_t slab_frees{};
    uint32_t slab_exhausted{};
    uint32_t sem_in_use{};
    uint32_t mutex_in_use{};
    uint32_t queue_in_use{};
    uint32_t event_in_use{};
};

/// Initialize the static OSI registries and bind platform callbacks.
bool initialize(const PlatformOps& ops);
/// Access the populated Wi-Fi OSI function table (v9, magic 0xDEADBEAF).
const WifiOsiTable& wifi_table();
/// Access the populated Bluetooth controller OSI function table.
const BtOsiTable& bt_table();
/// Return live pool usage and exhaustion counters.
Stats stats();

} // namespace esp32s3::osi
