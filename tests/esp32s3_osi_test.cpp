/** @file
 * @brief Host unit test for the zero-heap ESP32-S3 Wi-Fi/BLE OSI adapter.
 *
 * Verifies ABI metadata (wifi v9 / 0xDEADBEAF, bt version), static slab
 * allocation/zeroing/freeing/exhaustion across 64 B / 256 B / 1600 B pools,
 * static semaphore/mutex/queue/event-group bridges, and platform callback hooks.
 */
#include "sync_model.hpp"
#include "esp_wifi_ble_osi.hpp"
#include <assert.h>
#include <stdint.h>
#include <string.h>

namespace {

struct MockCtx {
    int64_t now_us{123456};
    uint32_t rng{0xA5A55A5Au};
    uint8_t mac[6]{0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02};
    unsigned last_mac_type{99u};
};

int64_t mock_time(void* ctx) { return static_cast<MockCtx*>(ctx)->now_us; }
uint32_t mock_rand(void* ctx) { return static_cast<MockCtx*>(ctx)->rng++; }
int mock_mac(void* ctx, uint8_t mac[6], unsigned type) {
    auto* c = static_cast<MockCtx*>(ctx);
    c->last_mac_type = type;
    memcpy(mac, c->mac, 6u);
    return 0;
}

} // namespace

int main() {
    rtos::Thread host_thread;
    model::use(host_thread);
    model::scheduler.add(host_thread);

    MockCtx mock{};
    esp32s3::osi::PlatformOps ops{};
    ops.context = &mock;
    ops.time_us = &mock_time;
    ops.random_u32 = &mock_rand;
    ops.read_mac = &mock_mac;

    assert(esp32s3::osi::initialize(ops));

    const auto& wt = esp32s3::osi::wifi_table();
    const auto& bt = esp32s3::osi::bt_table();
    assert(wt.version == esp32s3::osi::kWifiOsiVersion);
    assert(wt.magic == esp32s3::osi::kWifiOsiMagic);
    assert(wt.env_is_chip());
    assert(bt.version == esp32s3::osi::kBtOsiVersion);

    // Platform hooks.
    assert(wt.time_us() == 123456);
    assert(bt.time_us() == 123456);
    assert(wt.rand_u32() == 0xA5A55A5Au);
    assert(bt.rand_u32() == 0xA5A55A5Bu);
    uint8_t mac[6]{};
    assert(wt.read_mac(mac, 1u) == 0);
    assert(mock.last_mac_type == 1u);
    assert(memcmp(mac, mock.mac, 6u) == 0);

    // Static slab pools: 64B x 16, 256B x 8, 1600B x 8 = 15872 B total.
    const uint32_t total_free = wt.free_pool_bytes();
    assert(total_free == (16u * 64u) + (8u * 256u) + (8u * 1600u));

    // Allocate all 64B slots plus spillover into 256B, check zeroing and exhaustion.
    void* small[16]{};
    for (size_t i = 0; i < 16u; ++i) {
        small[i] = wt.alloc_static(32u);
        assert(small[i] != nullptr);
        memset(small[i], 0xCC, 32u);
    }
    void* spill = wt.alloc_static(32u);
    assert(spill != nullptr);
    for (size_t i = 0; i < 32u; ++i) assert(static_cast<uint8_t*>(spill)[i] == 0u);
    // Free and reallocate verifies zero-on-alloc.
    wt.free_static(small[0]);
    void* reused = wt.alloc_static(32u);
    assert(reused == small[0]);
    for (size_t i = 0; i < 32u; ++i) assert(static_cast<uint8_t*>(reused)[i] == 0u);
    wt.free_static(spill);
    for (auto* p : small) wt.free_static(p);

    // Exhaust 1600B pool (8 slots) and verify oversized request fails cleanly.
    void* big[8]{};
    for (size_t i = 0; i < 8u; ++i) {
        big[i] = bt.alloc_static(1500u);
        assert(big[i] != nullptr);
    }
    assert(wt.alloc_static(1500u) == nullptr);
    assert(wt.alloc_static(2000u) == nullptr);
    assert(wt.alloc_static(0u) == nullptr);
    for (auto* p : big) bt.free_static(p);
    assert(wt.free_pool_bytes() == total_free);

    auto st = esp32s3::osi::stats();
    assert(st.slab_exhausted == 2u);
    assert(st.slab_allocs == st.slab_frees);

    // Semaphore bridge (binary + bounded max).
    void* sem = wt.semphr_create(2u, 1u);
    assert(sem != nullptr);
    assert(wt.semphr_take(sem, 0u) == 1);
    assert(wt.semphr_take(sem, 0u) == 0);
    assert(wt.semphr_give(sem) == 1);
    assert(wt.semphr_give(sem) == 1);
    assert(wt.semphr_give(sem) == 0); // capped at max=2
    wt.semphr_delete(sem);

    // Mutex bridge.
    void* mtx = bt.mutex_create();
    assert(mtx != nullptr);
    assert(bt.mutex_lock(mtx) == 1);
    assert(bt.mutex_unlock(mtx) == 1);
    bt.mutex_delete(mtx);

    // Queue bridge (copied FIFO items).
    void* q = wt.queue_create(4u, sizeof(uint32_t));
    assert(q != nullptr);
    assert(wt.queue_msg_waiting(q) == 0u);
    for (uint32_t i = 10u; i < 14u; ++i) assert(wt.queue_send(q, &i, 0u) == 1);
    uint32_t overflow = 99u;
    assert(wt.queue_send(q, &overflow, 0u) == 0);
    assert(wt.queue_msg_waiting(q) == 4u);
    for (uint32_t i = 10u; i < 14u; ++i) {
        uint32_t out = 0u;
        assert(wt.queue_recv(q, &out, 0u) == 1);
        assert(out == i);
    }
    wt.queue_delete(q);

    // Event group bridge.
    void* eg = wt.event_group_create();
    assert(eg != nullptr);
    assert(wt.event_group_set_bits(eg, 0x05u) == 0x05u);
    assert(wt.event_group_wait_bits(eg, 0x01u, 1, 0, 0u) == 0x01u);
    assert(wt.event_group_clear_bits(eg, 0x04u) == 0x00u);
    wt.event_group_delete(eg);

    st = esp32s3::osi::stats();
    assert(st.sem_in_use == 0u);
    assert(st.mutex_in_use == 0u);
    assert(st.queue_in_use == 0u);
    assert(st.event_in_use == 0u);
    return 0;
}
