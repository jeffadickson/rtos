#pragma once
#include "rtos.hpp"
#if RTOS_THREAD_POOL
#include "rtos_sync.hpp"
#include "rtos_mutex.hpp"
namespace rtos {
namespace detail {
/// Reserve an entire contiguous pool before boot seal. No partial registry changes.
bool reserve_pool(const void* owner, size_t extent, Thread* threads, unsigned count,
                  void* storage, size_t stride, size_t bytes);
/// Caller holds Critical. Repaint and publish only after the old frame is inactive.
bool recycle(Thread&, Entry, void*, uint8_t, const char*);
bool set_pool_execution_budget(Thread&, uint64_t max_slice_cycles);
Result pool_notify(Thread&, unsigned, uint32_t, NotifyAction, bool&);
}

/// Fixed-capacity boot reservation. Generation zero is never a live handle.
/// Pool lifetime is permanent. Retain caller-owned job data through completion.
template<unsigned Count, size_t Bytes>
class ThreadPool {
    static_assert(Count && Count <= RTOS_MAX_THREADS);
    Thread slots_[Count]{};
    Stack<Bytes> stacks_[Count]{};
    bool reserved_{};
public:
    struct Handle {
        const ThreadPool* owner{};
        uint32_t generation{};
        uint8_t slot{};
    };
    constexpr ThreadPool() = default;
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    /// Register all slots once on the boot CPU before start().
    bool reserve() {
        if (reserved_) return false;
        reserved_ = detail::reserve_pool(this,sizeof(*this),slots_,Count,stacks_,sizeof(stacks_[0]),Bytes);
        if (reserved_) for (auto& slot : free_) slot = true;
        return reserved_;
    }
    /// Uses only explicitly reclaimed slots. Exhaustion preserves the output handle.
    Result spawn(Handle& out, Entry entry, void* arg, uint8_t priority, const char* name = nullptr) {
        detail::Critical lock;
        if (!reserved_ || !detail::calling_thread()) return Result::context;
        if (!entry) return Result::invalid;
        for (unsigned i=0; i<Count; ++i)
            if (free_[i] && slots_[i].generation != UINT32_MAX)
                return launch(i,out,entry,arg,priority,name,lock);
        return Result::full;
    }
    /// Nonblocking join and reclamation. Caller must quiesce external device users.
    Result reclaim(Handle h) {
        detail::Critical lock;
        if (!detail::calling_thread()) return Result::context;
        if (!valid(h)) return Result::invalid;
        if (!inactive(slots_[h.slot])) return Result::busy;
        free_[h.slot] = true;
        return Result::ok;
    }
    /// Atomically replace a terminal incarnation, returning a fresh generation.
    Result restart(Handle& h, Entry entry, void* arg, uint8_t priority, const char* name = nullptr) {
        detail::Critical lock;
        if (!detail::calling_thread()) return Result::context;
        if (!valid(h) || !entry) return Result::invalid;
        if (!inactive(slots_[h.slot])) return Result::busy;
        return launch(h.slot,h,entry,arg,priority,name,lock);
    }
    /// A thread or ISR may signal a live incarnation. Wakeups defer in ISR context.
    Result notify(Handle h, uint32_t value, unsigned index=0, NotifyAction action=NotifyAction::set_bits) {
        detail::Critical lock;
        if (!detail::calling_thread() && !detail::interrupt_context()) return Result::context;
        if (!valid(h)) return Result::invalid;
        bool wake = false;
        const auto result = detail::pool_notify(slots_[h.slot], index, value, action, wake);
        if (wake) lock.changed();
        return result;
    }
    /// Update the live job and propagate any resulting mutex donation change.
    Result set_priority(Handle h, uint8_t priority) {
        detail::Critical lock;
        if (!detail::calling_thread()) return Result::context;
        if (!valid(h)) return Result::invalid;
        auto& t = slots_[h.slot];
        if (t.state == State::finished || t.state == State::quarantined) return Result::invalid;
        t.priority = priority;
#if RTOS_INTEGRITY_CHECK
        detail::integrity_reseal_thread(t);
#endif
        Mutex::priority_changed(t);
        lock.changed();
        return Result::ok;
    }
    /// Configure the per-incarnation continuous execution budget (WCET watchdog).
    Result set_execution_budget(Handle h, uint64_t max_slice_cycles) {
        detail::Critical lock;
        if (!detail::calling_thread()) return Result::context;
        if (!valid(h)) return Result::invalid;
        auto& t = slots_[h.slot];
        if (t.state == State::finished || t.state == State::quarantined) return Result::invalid;
        return detail::set_pool_execution_budget(t, max_slice_cycles) ? Result::ok : Result::invalid;
    }
    /// Snapshot state without leaking a mutable control block reference.
    Result status(Handle h, State& out) const {
        detail::Critical lock;
        if (!valid(h)) return Result::invalid;
        out = slots_[h.slot].state;
        return Result::ok;
    }
private:
    // False initially means unused until reserve() establishes generation zero.
    bool free_[Count]{};
    bool valid(Handle h) const {
        return reserved_ && h.owner == this && h.slot < Count && h.generation &&
               !free_[h.slot] && h.generation == slots_[h.slot].generation;
    }
    static bool inactive(const Thread& t) {
#if RTOS_SMP
        if (t.dispatched) return false;
#endif
        return &t != detail::calling_thread() &&
               (t.state == State::finished || t.state == State::quarantined);
    }
    Result launch(unsigned i, Handle& out, Entry e, void* arg, uint8_t priority,
                  const char* name, detail::Critical& lock) {
        auto& t = slots_[i];
        if (t.generation == UINT32_MAX) return Result::overflow;
        if (!detail::recycle(t,e,arg,priority,name)) return Result::busy;
        free_[i] = false;
        out = {this,t.generation,static_cast<uint8_t>(i)};
        lock.changed();
        return Result::ok;
    }
};
}
#endif
