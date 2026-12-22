#pragma once
/**
 * @file rtos_amp.hpp
 * @brief Zero-heap lock-free SPSC shared-memory AMP mailbox channel (RTOS_AMP).
 *
 * Designed for asymmetric multiprocessing (e.g., ZynqMP Cortex-A53 <-> Cortex-R5F
 * or dual-hart RISCue) using freestanding acquire/release memory ordering
 * (aligned word load/store + RISC-V fence on RV32IM without A ext, __atomic_* elsewhere),
 * cache-line separated indices, and an optional hardware doorbell/IPI callback.
 */

#include <stddef.h>
#include <stdint.h>
#include "rtos_cpp26.hpp"

namespace rtos::amp {

namespace internal {
inline uint32_t load_relaxed(const uint32_t* p) noexcept {
#if defined(__riscv) && !defined(__riscv_atomic)
    return *reinterpret_cast<const volatile uint32_t*>(p);
#else
    return __atomic_load_n(p, __ATOMIC_RELAXED);
#endif
}

inline uint32_t load_acquire(const uint32_t* p) noexcept {
#if defined(__riscv) && !defined(__riscv_atomic)
    const uint32_t v = *reinterpret_cast<const volatile uint32_t*>(p);
    asm volatile("fence r, rw" ::: "memory");
    return v;
#else
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#endif
}

inline void store_relaxed(uint32_t* p, uint32_t v) noexcept {
#if defined(__riscv) && !defined(__riscv_atomic)
    *reinterpret_cast<volatile uint32_t*>(p) = v;
#else
    __atomic_store_n(p, v, __ATOMIC_RELAXED);
#endif
}

inline void store_release(uint32_t* p, uint32_t v) noexcept {
#if defined(__riscv) && !defined(__riscv_atomic)
    asm volatile("fence rw, w" ::: "memory");
    *reinterpret_cast<volatile uint32_t*>(p) = v;
#else
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
#endif
}
} // namespace internal

/// Optional hardware doorbell / inter-processor interrupt callback.
using DoorbellFn = void (*)(void* context);

/// Lock-free single-producer / single-consumer shared-memory ring channel.
template <typename T, size_t Capacity>
struct AmpChannel {
    static_assert(__is_trivially_copyable(T),
                  "AmpChannel message type must be trivially copyable");
    static_assert(Capacity >= size_t{2} && (Capacity & (Capacity - size_t{1})) == size_t{0},
                  "AmpChannel Capacity must be a power of two >= 2");

    static_assert(Capacity <= UINT32_MAX, "Counters must represent a full ring");

    static constexpr uint32_t mask = static_cast<uint32_t>(Capacity - size_t{1});

    alignas(32) uint32_t head{0};    // Owned exclusively by producer
    alignas(32) uint32_t tail{0};    // Owned exclusively by consumer
    uint32_t dropped{0};             // Owned exclusively by producer
    T slots[Capacity]{};

    /// Reset indices (call only while both cores are quiesced during boot/init).
    void reset() {
        internal::store_relaxed(&head, 0u);
        internal::store_relaxed(&tail, 0u);
        internal::store_relaxed(&dropped, 0u);
    }

    /// Producer: enqueue one message; returns false if full and increments dropped counter.
    bool send(const T& msg, DoorbellFn doorbell = nullptr, void* doorbell_ctx = nullptr) {
        const uint32_t h = internal::load_relaxed(&head);
        const uint32_t t = internal::load_acquire(&tail);
        if (static_cast<uint32_t>(h - t) >= static_cast<uint32_t>(Capacity)) {
            const uint32_t d = internal::load_relaxed(&dropped);
            internal::store_relaxed(&dropped, cpp26::add_sat(d, uint32_t{1}));
            return false;
        }
        slots[h & mask] = msg;
        internal::store_release(&head, h + 1u);
        if (doorbell) doorbell(doorbell_ctx);
        return true;
    }

    /// Consumer: dequeue one message; returns false if empty.
    bool receive(T& out) {
        const uint32_t t = internal::load_relaxed(&tail);
        const uint32_t h = internal::load_acquire(&head);
        // A reset mismatch or damaged index must not expose stale data.
        // Modular subtraction still accepts a legitimate counter rollover.
        const uint32_t used = h - t;
        if (!used || used > Capacity) return false;
        out = slots[t & mask];
        internal::store_release(&tail, t + 1u);
        return true;
    }

    /// Read a single endpoint snapshot. An impossible distance blocks
    /// both directions until the owner restores consistent shared state.
    /// This check cannot distinguish reset epochs with plausible distances.
    bool occupancy(uint32_t& used) const {
        const uint32_t h = internal::load_acquire(&head);
        const uint32_t t = internal::load_acquire(&tail);
        if (h - t > Capacity) return false;
        used = h - t;
        return true;
    }

    /// Number of readable messages. A rejected snapshot has none.
    uint32_t available() const {
        uint32_t used;
        return occupancy(used) ? used : 0u;
    }

    /// Number of free message slots remaining for the producer.
    uint32_t free_slots() const {
        uint32_t used;
        return occupancy(used) ? static_cast<uint32_t>(Capacity) - used : 0u;
    }

    bool is_empty() const { return available() == 0; }
    bool is_full() const { return free_slots() == 0; }
    uint32_t dropped_count() const { return internal::load_relaxed(&dropped); }
};

} // namespace rtos::amp
