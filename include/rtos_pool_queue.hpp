#pragma once
#include "rtos_sync.hpp"
namespace rtos {
/// Fixed typed slabs with nonblocking ownership transfer. All operations
/// are valid in thread and ISR context. A returned pointer is borrowed until
/// the next successful send or release. Application code must stop using it
/// before transferring ownership, including quiescing device writers.
template<class T, size_t N>
class PoolQueue {
    static_assert(N && N <= UINT16_MAX && __is_trivially_copyable(T) && __is_trivially_constructible(T));
    enum class Phase : uint8_t { free, producer, queued, consumer };
    struct Slot { T value{}; uint32_t epoch{}; Phase phase{}; };
    Slot slots_[N]{};
    uint16_t available_[N]{}, ring_[N]{};
    size_t free_{N}, head_{}, count_{};
    static bool context() {
        return detail::calling_thread() || (detail::interrupt_context() && detail::synchronization_running());
    }
public:
    struct Lease {
        const PoolQueue* owner{};
        uint32_t epoch{};
        uint16_t slot{};
    };
    constexpr PoolQueue() {
        for (size_t i=0; i<N; ++i) available_[i] = static_cast<uint16_t>(N-i-1);
    }
    PoolQueue(const PoolQueue&) = delete;
    PoolQueue& operator=(const PoolQueue&) = delete;

    /// Reserve one slab. Initialize the full payload before publication.
    Result acquire(Lease& out) {
        detail::Critical lock;
        if (!context()) return Result::context;
        if (!free_) return Result::full;
        const auto id = available_[--free_];
        auto& slot = slots_[id];
        slot.phase = Phase::producer;
        out = {this,++slot.epoch,id};
        return Result::ok;
    }
    /// Reject stale, queued, malformed and foreign leases.
    T* data(Lease h) {
        detail::Critical lock;
        return context() && valid(h) ? &slots_[h.slot].value : nullptr;
    }
    /// Every acquired slab has a reserved ring position. No payload copy.
    Result send(Lease h) {
        detail::Critical lock;
        if (!context()) return Result::context;
        if (!valid(h) || slots_[h.slot].phase != Phase::producer) return Result::invalid;
        slots_[h.slot].phase = Phase::queued;
        ring_[(head_+count_)%N] = h.slot;
        ++count_;
        return Result::ok;
    }
    /// Deliver the oldest index and invalidate all copies of its producer lease.
    Result receive(Lease& out) {
        detail::Critical lock;
        if (!context()) return Result::context;
        if (!count_) return Result::empty;
        const auto id = ring_[head_];
        head_ = (head_+1)%N;
        --count_;
        auto& slot = slots_[id];
        slot.phase = Phase::consumer;
        out = {this,++slot.epoch,id};
        return Result::ok;
    }
    /// Drop an unsent reservation or finish consumption. Retire before ABA wrap.
    Result release(Lease h) {
        detail::Critical lock;
        if (!context()) return Result::context;
        if (!valid(h)) return Result::invalid;
        auto& slot = slots_[h.slot];
        slot.phase = Phase::free;
        if (slot.epoch <= UINT32_MAX-2) available_[free_++] = h.slot;
        return Result::ok;
    }
private:
    bool valid(Lease h) const {
        if (h.owner != this || h.slot >= N) return false;
        const auto& slot = slots_[h.slot];
        return slot.epoch == h.epoch && (slot.phase == Phase::producer || slot.phase == Phase::consumer);
    }
};
}
