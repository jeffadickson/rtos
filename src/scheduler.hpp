#pragma once
#include "rtos.hpp"
#if RTOS_SYNC
namespace rtos::detail { void expire_wait(Thread&,Tick); }
#endif
namespace rtos::detail {
// Compare half-open storage ranges without forming a potentially overflowing end.
inline bool ranges_overlap(uintptr_t a, size_t a_bytes, uintptr_t b, size_t b_bytes) {
    return a_bytes && b_bytes && (a <= b ? b-a < a_bytes : a-b < b_bytes);
}
// Bounded O(thread count) scheduling; no allocation and no intrusive user lists.
struct Scheduler {
    static constexpr unsigned capacity = RTOS_MAX_THREADS;
#if RTOS_MT62
    // Mirror for snapshots, software preemption decisions and the oracle.
    inline static Thread* holder{};
    inline static uint32_t donors{};
    inline static Thread* residents[capacity]{};
#endif
#if RTOS_MT63
    // Keep the uncommon donor scan out of the ordinary ready-set walk.
    [[gnu::noinline]]
    static uint8_t inherited(const Thread& t) {
        auto highest=t.priority;
        for (auto mask=donors;mask;mask&=mask-1) {
            const auto value=residents[__builtin_ctz(mask)]->priority;
            if (value>highest) highest=value;
        }
        return highest;
    }
#endif
    static uint8_t priority(const Thread& t) {
#if RTOS_MT63
        if (holder==&t) [[unlikely]] return inherited(t);
#elif RTOS_MT62
        // Preserve the inline MT6.2 reference for cycle comparisons.
        if (holder==&t) {
            auto highest=t.priority;
            for (auto mask=donors;mask;mask&=mask-1) {
                const auto value=residents[__builtin_ctz(mask)]->priority;
                if (value>highest) highest=value;
            }
            return highest;
        }
#endif
#if RTOS_SYNC
        return t.effective_priority;
#else
        return t.priority;
#endif
    }
    Thread* threads[capacity]{};
    uint8_t order[capacity]{};
    unsigned count{};
    Tick now{};
    bool contains(const Thread& t) const {
        for (unsigned i=0; i<count; ++i) if (threads[i] == &t) return true;
        return false;
    }
    int index_of(const Thread& t) const {
        for (unsigned i=0; i<count; ++i) if (threads[i] == &t) return static_cast<int>(i);
        return -1;
    }
    bool overlaps(uintptr_t begin, size_t bytes) const {
        for (unsigned i=0; i<count; ++i) {
            const auto& t = *threads[i];
            if (ranges_overlap(begin,bytes,t.stack_begin,t.stack_bytes)) return true;
        }
        return false;
    }
    bool overlaps_control(uintptr_t begin, size_t bytes) const {
        for (unsigned i=0; i<count; ++i) {
#if RTOS_THREAD_POOL
            if (threads[i]->pool && ranges_overlap(begin,bytes,
                    reinterpret_cast<uintptr_t>(threads[i]->pool),threads[i]->pool_extent)) return true;
#endif
            const auto control = reinterpret_cast<uintptr_t>(threads[i]);
            if (ranges_overlap(begin,bytes,control,sizeof(Thread))) return true;
        }
        return false;
    }
    bool conflicts(uintptr_t begin, size_t bytes) const {
        return overlaps(begin,bytes) || overlaps_control(begin,bytes);
    }
    bool add(Thread& t) {
        if (count == capacity) return false;
        for (unsigned i=0; i<count; ++i) if (threads[i] == &t) return false;
        order[count] = static_cast<uint8_t>(count);
        threads[count++] = &t;
        return true;
    }
    void move_to_back(uint8_t slot) {
        if constexpr (capacity <= 1) {
            (void)slot;
            return;
        } else {
            const unsigned limit = count < capacity ? count : capacity;
            if (limit <= 1) return;
            unsigned pos = 0;
            while (pos < limit && order[pos] != slot) ++pos;
            if (pos >= limit) return;
            for (unsigned i = pos; i + 1 < limit; ++i) order[i] = order[i + 1];
            order[limit - 1] = slot;
        }
    }
    void advance(Tick elapsed) {
        now += elapsed;
        for (unsigned i=0; i<count; ++i) {
            auto& t = *threads[i];
#if RTOS_SYNC
            expire_wait(t,now);
            if (t.state == State::blocked && t.waiting_notify && Tick(now - t.wake) < 0x80000000u) {
                t.waiting_notify = false;
                t.wait.result = detail::WaitResult::timeout;
                t.state = State::ready;
            }
#endif
            if (t.state == State::sleeping && Tick(now - t.wake) < 0x80000000u)
                t.state = State::ready;
        }
    }
    /// Minimum remaining ticks until the next sleeping/blocked deadline (0 if any thread is ready, due, or none exist).
    Tick next_wake_delay() const {
        bool any = false;
        Tick soonest = 0;
        for (unsigned i = 0; i < count; ++i) {
            const auto& t = *threads[i];
            if (t.state == State::ready) return 0;
            if (t.state == State::sleeping || t.state == State::blocked) {
                const Tick remaining = static_cast<Tick>(t.wake - now);
                if (remaining >= 0x80000000u || remaining == 0) return 0;
                if (!any || remaining < soonest) {
                    any = true;
                    soonest = remaining;
                }
            }
        }
        return soonest;
    }
    static bool available(const Thread& t, [[maybe_unused]] unsigned cpu) {
#if RTOS_SMP
        if (t.dispatched || !(t.affinity & (1u << cpu))) return false;
#endif
        return t.state == State::ready;
    }
#if RTOS_SMP
    // Called under the gate after saving the local frame. Leave the winner
    // available for the idle peer only when it is the peer's sole choice.
    // Preserve the existing tie order and never move a reserved context.
    Thread* balance_idle(Thread* winner, unsigned cpu) const {
        if (!winner || !available(*winner,cpu ^ 1u)) return winner;
#if RTOS_SYNC
        if (winner->preempt_depth) return winner;
#endif
        Thread* replacement = nullptr;
        for (unsigned i=0; i<count; ++i) {
            auto* t = threads[order[i]];
            if (t == winner) continue;
            if (available(*t,cpu ^ 1u)) return winner;
            if (available(*t,cpu) && (!replacement || priority(*t)>priority(*replacement)))
                replacement = t;
        }
        return replacement ? replacement : winner;
    }
#endif
#if RTOS_STARVATION_TICKS
    // One alert per continuous ready interval. Both CPUs use the same
    // logical clock, so duplicate traps cannot double-charge a waiter.
    template<class Report>
    void observe_waits(const Thread* selected, Report report) {
        for (unsigned i=0; i<count; ++i) {
            auto& t = *threads[i];
            if (&t == selected || t.state != State::ready
#if RTOS_SMP
                || t.dispatched
#endif
            ) {
                t.tracking_wait = t.wait_reported = false;
            } else if (!t.tracking_wait) {
                t.tracking_wait = true;
                t.ready_since = now;
            } else if (!t.wait_reported && Tick(now-t.ready_since) >= RTOS_STARVATION_TICKS) {
                t.wait_reported = true;
                report(i);
            }
        }
    }
#endif
    Thread* pick(Thread* previous = nullptr, bool rotate = true, unsigned cpu = 0) {
#if RTOS_MT63
        // A nonrotating selection never changes order. Visit each registered
        // task once. Ties retain the incumbent if eligible, otherwise the
        // oldest ready peer. An idle or unregistered pointer gets no vote.
        if (!rotate) {
            Thread* winner=nullptr;
            uint8_t highest=0;
            for (unsigned i=0;i<count;++i) {
                auto* candidate=threads[order[i]];
                if (!available(*candidate,cpu)) continue;
                const auto value=priority(*candidate);
                if (!winner || value>highest || (value==highest && candidate==previous)) {
                    winner=candidate;
                    highest=value;
                }
            }
            return winner;
        }
#else
        if (!rotate && previous && available(*previous, cpu) && contains(*previous)) {
            bool higher = false;
            for (unsigned i=0; i<count; ++i) {
                if (available(*threads[i], cpu) && priority(*threads[i]) > priority(*previous)) {
                    higher = true;
                    break;
                }
            }
            if (!higher) return previous;
        }
#endif
        if (rotate && previous) {
            const int prev_slot = index_of(*previous);
            if (prev_slot >= 0) move_to_back(static_cast<uint8_t>(prev_slot));
        }
        Thread* best = nullptr;
        uint8_t best_slot = 0;
        for (unsigned i=0; i<count; ++i) {
            const uint8_t slot = order[i];
            auto* t = threads[slot];
            if (available(*t, cpu) && (!best || priority(*t) > priority(*best))) {
                best = t;
                best_slot = slot;
            }
        }
        if (rotate && !previous && best) move_to_back(best_slot);
        return best;
    }
};
// No loop proportional to missed ticks. Hardware time is monotonic modulo 2^64.
inline uint64_t elapsed_ticks(uint64_t now, uint64_t deadline, uint32_t period) {
    return now < deadline ? 0 : (now-deadline)/period+1;
}
}
