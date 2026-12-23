#pragma once
/** @file rtos_pool.hpp
 * @brief RTEMS Partition / Zephyr k_mem_slab style deterministic O(1) fixed-size
 *        static block pool (RTOS_POOL, zero heap, zero fragmentation).
 *
 * Formally proved in formal/PoolProof.dfy for slot conservation, double-free
 * rejection, and zero aliasing.
 */
#include <stddef.h>
#include <stdint.h>
#include "rtos_sync.hpp"
#if RTOS_INTEGRITY_CHECK
#include "rtos_integrity.hpp"
#endif

namespace rtos {

struct PoolStats {
    size_t block_bytes{};
    size_t capacity{};
    size_t allocated{};
    size_t free_blocks{};
    size_t high_water{};
    uint32_t alloc_failures{};
    uint32_t invalid_frees{};
};

template<size_t BlockBytes, size_t Count>
class FixedPool {
    static_assert(BlockBytes >= sizeof(uintptr_t) && BlockBytes <= size_t{65536},
                  RTOS_DIAGNOSTIC(cpp26::format_range_error("FixedPool::BlockBytes", BlockBytes, sizeof(uintptr_t), size_t{65536})));
    static_assert(Count >= size_t{1} && Count <= size_t{1024},
                  RTOS_DIAGNOSTIC(cpp26::format_range_error("FixedPool::Count", Count, size_t{1}, size_t{1024})));
    static constexpr size_t kCanaryBytes = RTOS_INTEGRITY_CHECK ? size_t{8} : size_t{0};
    static constexpr size_t kStride = (BlockBytes + kCanaryBytes + size_t{7}) & ~size_t{7};

    alignas(8) uint8_t storage_[Count * kStride]{};
    bool in_use_[Count]{};
    uint16_t free_stack_[Count]{};
    size_t free_count_{Count};
    size_t high_water_{};
    uint32_t alloc_failures_{};
    uint32_t invalid_frees_{};
    bool initialized_{};
    detail::WaitQueue waiters_;
#if RTOS_INTEGRITY_CHECK
    uint32_t integrity_tag_{};

    uint32_t block_canary(size_t idx, uint32_t word_idx) const {
        uint32_t h = integrity::g_cookie;
        h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(this));
        h = integrity::mix32(h, static_cast<uint32_t>(idx));
        return integrity::finish(integrity::mix32(h, word_idx ^ 0xB10CC45Eu));
    }
    void write_block_canary(size_t idx) {
        auto* tail = reinterpret_cast<uint32_t*>(&storage_[idx * kStride + kStride - size_t{8}]);
        tail[0] = block_canary(idx, 0u);
        tail[1] = block_canary(idx, 1u);
    }
    void verify_block_canary(size_t idx) const {
        const auto* tail = reinterpret_cast<const uint32_t*>(&storage_[idx * kStride + kStride - size_t{8}]);
        if (tail[0] != block_canary(idx, 0u) || tail[1] != block_canary(idx, 1u)) {
            detail::integrity_fault(FaultKind::control_block_corrupt, nullptr);
        }
    }
    uint32_t compute_integrity_tag() const {
        uint32_t h = integrity::g_cookie;
        h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(this));
        h = integrity::mix_ptr(h, static_cast<uintptr_t>(free_count_));
        h = integrity::mix_ptr(h, static_cast<uintptr_t>(high_water_));
        h = integrity::mix32(h, initialized_ ? 1u : 0u);
        if (initialized_) {
            for (size_t i = 0; i < Count; ++i) {
                h = integrity::mix32(h, in_use_[i] ? 1u : 0u);
            }
            for (size_t i = 0; i < free_count_ && i < Count; ++i) {
                h = integrity::mix32(h, free_stack_[i]);
            }
        }
        return integrity::finish(h);
    }
    void seal_integrity() { integrity_tag_ = compute_integrity_tag(); }
    void verify_or_seal_integrity() {
        if (free_count_ > Count || high_water_ > Count) {
            detail::integrity_fault(FaultKind::control_block_corrupt, nullptr);
        }
        if (integrity_tag_ == 0u) {
            seal_integrity();
            return;
        }
        if (compute_integrity_tag() != integrity_tag_) {
            detail::integrity_fault(FaultKind::control_block_corrupt, nullptr);
        }
    }
#endif

    void ensure_init() {
        if (initialized_) return;
        for (size_t i = size_t{0}; i < Count; ++i) {
            in_use_[i] = false;
            free_stack_[i] = static_cast<uint16_t>(Count - size_t{1} - i);
        }
        free_count_ = Count;
        initialized_ = true;
#if RTOS_INTEGRITY_CHECK
        seal_integrity();
#endif
    }

    void* pop_locked() {
        ensure_init();
        if (free_count_ == size_t{0}) {
            cpp26::sat_inc(alloc_failures_);
            return nullptr;
        }
        const uint16_t idx = free_stack_[--free_count_];
        RTOS_ASSUME(idx < Count);
        in_use_[idx] = true;
        const size_t used = Count - free_count_;
        if (used > high_water_) high_water_ = used;
#if RTOS_INTEGRITY_CHECK
        write_block_canary(idx);
        seal_integrity();
#endif
        return &storage_[size_t(idx) * kStride];
    }

    Result release_locked(void* ptr, detail::Critical& lock) {
        ensure_init();
        if (!ptr) {
            cpp26::sat_inc(invalid_frees_);
            return Result::invalid;
        }
        const uintptr_t base = reinterpret_cast<uintptr_t>(storage_);
        const uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
        const uintptr_t limit = base + sizeof(storage_);
        if (addr < base || addr >= limit || ((addr - base) % kStride) != size_t{0}) {
            cpp26::sat_inc(invalid_frees_);
            return Result::invalid;
        }
        const size_t idx = static_cast<size_t>((addr - base) / kStride);
        if (!in_use_[idx] || free_count_ >= Count) {
            cpp26::sat_inc(invalid_frees_);
            return Result::invalid; // Reject double-free fail-closed!
        }
#if RTOS_INTEGRITY_CHECK
        verify_block_canary(idx);
#endif
        if (auto* t = waiters_.best()) {
            // Retain allocation across handoff so an ISR cannot steal the grant.
            *static_cast<void**>(t->wait.data) = ptr;
            waiters_.complete(*t, Result::ok);
            lock.changed();
        } else {
            in_use_[idx] = false;
            free_stack_[free_count_++] = static_cast<uint16_t>(idx);
        }
#if RTOS_INTEGRITY_CHECK
        seal_integrity();
#endif
        return Result::ok;
    }

public:
    constexpr FixedPool() = default;
    FixedPool(const FixedPool&) RTOS_DELETE("FixedPool owns static slab storage and cannot be copied");
    FixedPool& operator=(const FixedPool&) RTOS_DELETE("FixedPool owns static slab storage and cannot be assigned");

    /// Allocate one fixed-size block from thread context; optionally blocks up to timeout ticks.
    Result allocate(void*& out_block, Tick timeout = NoWait) {
        out_block = nullptr;
        detail::Critical _;
#if RTOS_INTEGRITY_CHECK
        verify_or_seal_integrity();
#endif
        if (!detail::calling_thread()) return Result::context;
        if (timeout > MaxWait) return Result::invalid;
        if (!free_count_ && timeout) {
            const Result result = waiters_.wait(timeout, &out_block);
            if (result != Result::ok) cpp26::sat_inc(alloc_failures_);
            return result;
        }
        out_block = pop_locked();
        return out_block ? Result::ok : Result::empty;
    }

    /// C++26 monadic allocation returning a strongly-typed static-extent Span<uint8_t, BlockBytes>.
    [[nodiscard]] cpp26::Expected<cpp26::Span<uint8_t, BlockBytes>, Result>
    allocate_expected(Tick timeout = NoWait) {
        void* raw = nullptr;
        const Result r = allocate(raw, timeout);
        if (r != Result::ok) return cpp26::unexpected(r);
        return cpp26::Span<uint8_t, BlockBytes>(static_cast<uint8_t*>(raw), BlockBytes);
    }

    /// Non-blocking ISR allocation.
    Result try_allocate_from_isr(void*& out_block) {
        out_block = nullptr;
        detail::Critical _;
#if RTOS_INTEGRITY_CHECK
        verify_or_seal_integrity();
#endif
        if (!detail::interrupt_context() || !detail::synchronization_running()) return Result::context;
        if (void* p = pop_locked()) {
            out_block = p;
            return Result::ok;
        }
        return Result::empty;
    }

    /// C++26 monadic ISR allocation returning a strongly-typed static-extent Span<uint8_t, BlockBytes>.
    [[nodiscard]] cpp26::Expected<cpp26::Span<uint8_t, BlockBytes>, Result>
    try_allocate_expected_from_isr() {
        void* raw = nullptr;
        const Result r = try_allocate_from_isr(raw);
        if (r != Result::ok) return cpp26::unexpected(r);
        return cpp26::Span<uint8_t, BlockBytes>(static_cast<uint8_t*>(raw), BlockBytes);
    }

    /// Return a block from thread context; rejects null, misaligned, out-of-range, or double-free!
    Result release(void* ptr) {
        detail::Critical lock;
#if RTOS_INTEGRITY_CHECK
        verify_or_seal_integrity();
#endif
        if (!detail::calling_thread()) return Result::context;
        return release_locked(ptr, lock);
    }

    /// Release a C++26 Span obtained from allocate_expected().
    Result release(cpp26::Span<uint8_t, BlockBytes> block) {
        return release(block.data());
    }

    /// Non-blocking ISR release; wakes waiting thread via deferred reschedule.
    Result release_from_isr(void* ptr) {
        detail::Critical lock;
#if RTOS_INTEGRITY_CHECK
        verify_or_seal_integrity();
#endif
        if (!detail::interrupt_context() || !detail::synchronization_running()) return Result::context;
        return release_locked(ptr, lock);
    }

    PoolStats snapshot() const {
        detail::Critical _;
        const size_t free_n = initialized_ ? free_count_ : Count;
        return {BlockBytes, Count, Count - free_n, free_n, high_water_, alloc_failures_, invalid_frees_};
    }
};

} // namespace rtos
