/** @file
 * @brief Zero-heap static implementation of the ESP32-S3 Wi-Fi/BLE OSI adapter.
 */
#include "esp_wifi_ble_osi.hpp"

namespace esp32s3::osi {

namespace {

template<size_t BlockBytes, size_t Count>
struct StaticSlab {
    static_assert(BlockBytes >= 4u && Count > 0u && Count <= 32u);
    alignas(8) uint8_t storage[Count][BlockBytes]{};
    uint32_t used_mask{};

    bool owns(const void* p) const {
        const auto addr = reinterpret_cast<uintptr_t>(p);
        const auto base = reinterpret_cast<uintptr_t>(storage);
        return addr >= base && addr < base + sizeof(storage);
    }

    void* alloc() {
        for (size_t i = 0; i < Count; ++i) {
            const uint32_t bit = uint32_t{1} << i;
            if ((used_mask & bit) == 0u) {
                used_mask |= bit;
                for (size_t k = 0; k < BlockBytes; ++k) storage[i][k] = 0u;
                return storage[i];
            }
        }
        return nullptr;
    }

    bool release(const void* p) {
        if (!owns(p)) return false;
        const size_t idx = (reinterpret_cast<uintptr_t>(p) - reinterpret_cast<uintptr_t>(storage)) / BlockBytes;
        if (idx >= Count) return false;
        used_mask &= ~(uint32_t{1} << idx);
        return true;
    }

    uint32_t free_bytes() const {
        uint32_t free_slots = 0u;
        for (size_t i = 0; i < Count; ++i) {
            if ((used_mask & (uint32_t{1} << i)) == 0u) ++free_slots;
        }
        return free_slots * static_cast<uint32_t>(BlockBytes);
    }
};

constexpr size_t kMaxSems    = 8u;
constexpr size_t kMaxMutexes = 8u;
constexpr size_t kMaxQueues  = 4u;
constexpr size_t kMaxEvents  = 4u;
constexpr size_t kMaxQBytes  = 512u;

struct SemSlot {
    bool used{};
    // Re-initialized via placement-free static reset using count/wait tracking when available.
    rtos::Semaphore sem{0u, 16u};
    uint32_t max_count{1u};
    uint32_t count{0u};
};

struct MutexSlot {
    bool used{};
    rtos::Mutex* mutex{};
};

struct QueueSlot {
    bool used{};
    uint32_t cap{};
    uint32_t item_size{};
    uint32_t head{};
    uint32_t tail{};
    uint32_t count{};
    uint8_t buf[kMaxQBytes]{};
};

struct EventSlot {
    bool used{};
    rtos::EventFlags flags{};
};

static PlatformOps g_ops{};
static Stats g_stats{};
static StaticSlab<64u, 16u>   g_slab64{};
static StaticSlab<256u, 8u>   g_slab256{};
static StaticSlab<1600u, 8u>  g_slab1600{};
static SemSlot   g_sems[kMaxSems]{};
constinit static rtos::Mutex g_mtx0{}, g_mtx1{}, g_mtx2{}, g_mtx3{};
constinit static rtos::Mutex g_mtx4{}, g_mtx5{}, g_mtx6{}, g_mtx7{};
constinit static MutexSlot g_mutexes[kMaxMutexes] = {
    {false, &g_mtx0}, {false, &g_mtx1}, {false, &g_mtx2}, {false, &g_mtx3},
    {false, &g_mtx4}, {false, &g_mtx5}, {false, &g_mtx6}, {false, &g_mtx7},
};
static QueueSlot g_queues[kMaxQueues]{};
static EventSlot g_events[kMaxEvents]{};

bool osi_env_is_chip() { return true; }

void* osi_alloc(size_t bytes) {
    void* p = nullptr;
    if (bytes == 0u) return nullptr;
    if (bytes <= 64u) p = g_slab64.alloc();
    if (!p && bytes <= 256u) p = g_slab256.alloc();
    if (!p && bytes <= 1600u) p = g_slab1600.alloc();
    if (p) {
        g_stats.slab_allocs = g_stats.slab_allocs + 1u;
    } else {
        g_stats.slab_exhausted = g_stats.slab_exhausted + 1u;
    }
    return p;
}

void osi_free(void* p) {
    if (!p) return;
    if (g_slab64.release(p) || g_slab256.release(p) || g_slab1600.release(p)) {
        g_stats.slab_frees = g_stats.slab_frees + 1u;
    }
}

uint32_t osi_free_bytes() {
    return g_slab64.free_bytes() + g_slab256.free_bytes() + g_slab1600.free_bytes();
}

void* osi_sem_create(uint32_t max, uint32_t init) {
    if (max == 0u || max > 16u || init > max) return nullptr;
    for (auto& s : g_sems) {
        if (!s.used) {
            s.used = true;
            s.max_count = max;
            s.count = init;
            // Drain any stale tokens before seeding initial count.
            while (s.sem.acquire(rtos::NoWait) == rtos::Result::ok) {}
            for (uint32_t i = 0; i < init; ++i) (void)s.sem.release();
            g_stats.sem_in_use = g_stats.sem_in_use + 1u;
            return &s;
        }
    }
    return nullptr;
}

void osi_sem_delete(void* h) {
    auto* s = static_cast<SemSlot*>(h);
    if (!s || !s->used) return;
    s->used = false;
    if (g_stats.sem_in_use > 0u) g_stats.sem_in_use = g_stats.sem_in_use - 1u;
}

int32_t osi_sem_take(void* h, uint32_t block_ticks) {
    auto* s = static_cast<SemSlot*>(h);
    if (!s || !s->used) return 0;
    const rtos::Tick t = (block_ticks == kTimeBlocking) ? rtos::MaxWait : block_ticks;
    if (s->sem.acquire(t) == rtos::Result::ok) {
        if (s->count > 0u) s->count = s->count - 1u;
        return 1;
    }
    return 0;
}

int32_t osi_sem_give(void* h) {
    auto* s = static_cast<SemSlot*>(h);
    if (!s || !s->used) return 0;
    if (s->count >= s->max_count) return 0;
    if (s->sem.release() == rtos::Result::ok) {
        s->count = s->count + 1u;
        return 1;
    }
    return 0;
}

void* osi_mutex_create() {
    for (auto& m : g_mutexes) {
        if (!m.used) {
            m.used = true;
            g_stats.mutex_in_use = g_stats.mutex_in_use + 1u;
            return &m;
        }
    }
    return nullptr;
}

void osi_mutex_delete(void* h) {
    auto* m = static_cast<MutexSlot*>(h);
    if (!m || !m->used) return;
    m->used = false;
    if (g_stats.mutex_in_use > 0u) g_stats.mutex_in_use = g_stats.mutex_in_use - 1u;
}

int32_t osi_mutex_lock(void* h) {
    auto* m = static_cast<MutexSlot*>(h);
    if (!m || !m->used || !m->mutex) return 0;
    return (m->mutex->lock(rtos::MaxWait) == rtos::Result::ok) ? 1 : 0;
}

int32_t osi_mutex_unlock(void* h) {
    auto* m = static_cast<MutexSlot*>(h);
    if (!m || !m->used || !m->mutex) return 0;
    return (m->mutex->unlock() == rtos::Result::ok) ? 1 : 0;
}

void* osi_queue_create(uint32_t len, uint32_t item_size) {
    if (len == 0u || item_size == 0u || uint64_t(len) * item_size > kMaxQBytes) return nullptr;
    for (auto& q : g_queues) {
        if (!q.used) {
            q.used = true;
            q.cap = len;
            q.item_size = item_size;
            q.head = 0u;
            q.tail = 0u;
            q.count = 0u;
            g_stats.queue_in_use = g_stats.queue_in_use + 1u;
            return &q;
        }
    }
    return nullptr;
}

void osi_queue_delete(void* h) {
    auto* q = static_cast<QueueSlot*>(h);
    if (!q || !q->used) return;
    q->used = false;
    if (g_stats.queue_in_use > 0u) g_stats.queue_in_use = g_stats.queue_in_use - 1u;
}

int32_t osi_queue_send(void* h, void* item, uint32_t) {
    auto* q = static_cast<QueueSlot*>(h);
    if (!q || !q->used || !item || q->count >= q->cap) return 0;
    const auto* src = static_cast<const uint8_t*>(item);
    const uint32_t off = q->head * q->item_size;
    for (uint32_t i = 0; i < q->item_size; ++i) q->buf[off + i] = src[i];
    q->head = (q->head + 1u) % q->cap;
    q->count = q->count + 1u;
    return 1;
}

int32_t osi_queue_recv(void* h, void* item, uint32_t) {
    auto* q = static_cast<QueueSlot*>(h);
    if (!q || !q->used || !item || q->count == 0u) return 0;
    auto* dst = static_cast<uint8_t*>(item);
    const uint32_t off = q->tail * q->item_size;
    for (uint32_t i = 0; i < q->item_size; ++i) dst[i] = q->buf[off + i];
    q->tail = (q->tail + 1u) % q->cap;
    q->count = q->count - 1u;
    return 1;
}

uint32_t osi_queue_waiting(void* h) {
    auto* q = static_cast<QueueSlot*>(h);
    return (q && q->used) ? q->count : 0u;
}

void* osi_event_create() {
    for (auto& e : g_events) {
        if (!e.used) {
            e.used = true;
            (void)e.flags.clear(0xFFFFFFFFu);
            g_stats.event_in_use = g_stats.event_in_use + 1u;
            return &e;
        }
    }
    return nullptr;
}

void osi_event_delete(void* h) {
    auto* e = static_cast<EventSlot*>(h);
    if (!e || !e->used) return;
    e->used = false;
    if (g_stats.event_in_use > 0u) g_stats.event_in_use = g_stats.event_in_use - 1u;
}

uint32_t osi_event_set(void* h, uint32_t bits) {
    auto* e = static_cast<EventSlot*>(h);
    if (!e || !e->used || bits == 0u) return 0u;
    (void)e->flags.set(bits);
    return e->flags.snapshot().bits;
}

uint32_t osi_event_clear(void* h, uint32_t bits) {
    auto* e = static_cast<EventSlot*>(h);
    if (!e || !e->used || bits == 0u) return 0u;
    (void)e->flags.clear(bits);
    return e->flags.snapshot().bits;
}

uint32_t osi_event_wait(void* h, uint32_t mask, int clear_on_exit, int wait_all, uint32_t block_ticks) {
    auto* e = static_cast<EventSlot*>(h);
    if (!e || !e->used || mask == 0u) return 0u;
    uint32_t obs = 0u;
    const rtos::Tick t = (block_ticks == kTimeBlocking) ? rtos::MaxWait : block_ticks;
    const auto res = e->flags.wait(mask, obs, t, wait_all != 0, clear_on_exit != 0);
    return (res == rtos::Result::ok) ? obs : e->flags.snapshot().bits;
}

uint32_t osi_rand() {
    return g_ops.random_u32 ? g_ops.random_u32(g_ops.context) : 0x12345678u;
}

int osi_read_mac(uint8_t* mac, unsigned type) {
    if (!mac || !g_ops.read_mac) return -1;
    return g_ops.read_mac(g_ops.context, mac, type);
}

int64_t osi_time_us() {
    return g_ops.time_us ? g_ops.time_us(g_ops.context) : 0;
}

const WifiOsiTable kWifiTable = {
    kWifiOsiVersion,
    &osi_env_is_chip,
    &osi_sem_create,
    &osi_sem_delete,
    &osi_sem_take,
    &osi_sem_give,
    &osi_mutex_create,
    &osi_mutex_delete,
    &osi_mutex_lock,
    &osi_mutex_unlock,
    &osi_queue_create,
    &osi_queue_delete,
    &osi_queue_send,
    &osi_queue_recv,
    &osi_queue_waiting,
    &osi_event_create,
    &osi_event_delete,
    &osi_event_set,
    &osi_event_clear,
    &osi_event_wait,
    &osi_alloc,
    &osi_free,
    &osi_free_bytes,
    &osi_rand,
    &osi_read_mac,
    &osi_time_us,
    kWifiOsiMagic,
};

const BtOsiTable kBtTable = {
    kBtOsiVersion,
    &osi_sem_create,
    &osi_sem_delete,
    &osi_sem_take,
    &osi_sem_give,
    &osi_mutex_create,
    &osi_mutex_delete,
    &osi_mutex_lock,
    &osi_mutex_unlock,
    &osi_alloc,
    &osi_free,
    &osi_time_us,
    &osi_rand,
};

} // namespace

bool initialize(const PlatformOps& ops) {
    g_ops = ops;
    g_stats = {};
    g_slab64.used_mask = 0u;
    g_slab256.used_mask = 0u;
    g_slab1600.used_mask = 0u;
    for (auto& s : g_sems) s.used = false;
    for (auto& m : g_mutexes) m.used = false;
    for (auto& q : g_queues) q.used = false;
    for (auto& e : g_events) e.used = false;
    return true;
}

const WifiOsiTable& wifi_table() { return kWifiTable; }
const BtOsiTable& bt_table() { return kBtTable; }
Stats stats() { return g_stats; }

} // namespace esp32s3::osi
