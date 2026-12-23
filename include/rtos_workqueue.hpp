#pragma once
/** @file rtos_workqueue.hpp
 * @brief Zephyr/FreeRTOS-style static WorkQueue (ISR deferral onto one shared
 *        worker stack) and RTEMS-style startup Barrier (RTOS_WORKQUEUE, zero heap).
 */
#include <stddef.h>
#include <stdint.h>
#include "rtos_sync.hpp"
#if RTOS_INTEGRITY_CHECK
#include "rtos_integrity.hpp"
#endif

namespace rtos {

using WorkHandler = void (*)(void*);

struct WorkItem {
    WorkHandler handler{};
    void* context{};
    Tick ready_tick{};
    bool delayed{};
#if RTOS_INTEGRITY_CHECK
    uintptr_t mangled_handler{};
#endif
};

struct WorkQueueStats {
    size_t pending{};
    size_t capacity{};
    size_t high_water{};
    uint32_t executed{};
    uint32_t drops{};
};

/** @brief Boot-static workqueue with ISR submission and optional delayed execution. */
template<size_t MaxItems>
class WorkQueue {
    static_assert(MaxItems >= size_t{1} && MaxItems <= size_t{128},
                  RTOS_DIAGNOSTIC(cpp26::format_range_error("WorkQueue::MaxItems", MaxItems, size_t{1}, size_t{128})));
    WorkItem items_[MaxItems]{};
    size_t count_{};
    size_t high_water_{};
    uint32_t executed_{};
    uint32_t drops_{};
    detail::WaitQueue workers_;
#if RTOS_INTEGRITY_CHECK
    uint32_t integrity_tag_{};
    uint32_t compute_integrity_tag() const {
        uint32_t h = integrity::g_cookie;
        h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(this));
        h = integrity::mix_ptr(h, static_cast<uintptr_t>(count_));
        for (size_t i = 0; i < count_ && i < MaxItems; ++i) {
            h = integrity::mix_ptr(h, items_[i].mangled_handler);
            h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(items_[i].context));
        }
        return integrity::finish(h);
    }
    void seal_integrity() { integrity_tag_ = compute_integrity_tag(); }
    void verify_or_seal_integrity() {
        if (count_ > MaxItems) {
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

    Result enqueue_locked(WorkItem item, detail::Critical& lock) {
#if RTOS_INTEGRITY_CHECK
        verify_or_seal_integrity();
#endif
        if (!item.handler) return Result::invalid;
        if (count_ < MaxItems) {
#if RTOS_INTEGRITY_CHECK
            item.mangled_handler = integrity::mangle_fn(item.handler);
#endif
            items_[count_++] = item;
            if (count_ > high_water_) high_water_ = count_;
#if RTOS_INTEGRITY_CHECK
            seal_integrity();
#endif
            // Wake one worker to reconsider the earliest deadline.
            if (auto* t = workers_.best()) {
                workers_.complete(*t, Result::ok);
                lock.changed();
            }
            return Result::ok;
        }
        cpp26::sat_inc(drops_);
        return Result::full;
    }

public:
    constexpr WorkQueue() = default;
    WorkQueue(const WorkQueue&) RTOS_DELETE("WorkQueue owns a static WaitQueue and cannot be copied");
    WorkQueue& operator=(const WorkQueue&) RTOS_DELETE("WorkQueue owns a static WaitQueue and cannot be assigned");

    Result submit(WorkHandler handler, void* context = nullptr) {
        detail::Critical lock;
        if (!detail::calling_thread()) return Result::context;
        return enqueue_locked({handler, context, 0u, false
#if RTOS_INTEGRITY_CHECK
                               , 0u
#endif
                              }, lock);
    }

    Result submit_delayed(WorkHandler handler, void* context, Tick delay_ticks) {
        if (delay_ticks > 0x7fffffffu) return Result::invalid;
        detail::Critical lock;
        if (!detail::calling_thread()) return Result::context;
        return enqueue_locked({handler, context, detail::synchronization_now() + delay_ticks, delay_ticks > 0u
#if RTOS_INTEGRITY_CHECK
                               , 0u
#endif
                              }, lock);
    }

    /// Source compatibility: caller timestamps cannot override the locked kernel tick.
    Result submit_delayed(WorkHandler handler, void* context, Tick delay, Tick) {
        return submit_delayed(handler, context, delay);
    }

    /// FreeRTOS xTimerPendFunctionCallFromISR / Zephyr k_work_submit equivalent (non-blocking).
    Result submit_from_isr(WorkHandler handler, void* context = nullptr) {
        detail::Critical lock;
        if (!detail::interrupt_context() || !detail::synchronization_running()) return Result::context;
        return enqueue_locked({handler, context, 0u, false
#if RTOS_INTEGRITY_CHECK
                               , 0u
#endif
                              }, lock);
    }

    /// Select the oldest eligible item. A new submission may shorten the sleep.
    Result poll_one(Tick, Tick timeout = NoWait) { return run_one(timeout); }

    /// Sample the scheduler tick under the same lock used to enroll a waiter.
    Result run_one(Tick timeout = NoWait) {
        WorkItem next{};
        {
            detail::Critical lock;
#if RTOS_INTEGRITY_CHECK
            verify_or_seal_integrity();
#endif
            if (!detail::calling_thread()) return Result::context;
            if (timeout > MaxWait) return Result::invalid;
            const Tick start = detail::synchronization_now();
            for (;;) {
                const Tick now = detail::synchronization_now();
                const Tick elapsed = now - start;
                Tick delay = elapsed < timeout ? timeout - elapsed : 0;
                size_t i = 0;
                for (; i < count_; ++i) {
                    const Tick until = items_[i].ready_tick - now;
                    if (!items_[i].delayed || !until || until > MaxWait) break;
                    if (until < delay) delay = until;
                }
                if (i < count_) {
                    next = items_[i];
                    // Compact to preserve FIFO even under continual resubmission.
                    for (++i; i < count_; ++i) items_[i-1] = items_[i];
                    --count_;
#if RTOS_INTEGRITY_CHECK
                    seal_integrity();
#endif
                    break;
                }
                if (!delay) return timeout ? Result::timeout : Result::empty;
                const Result result = workers_.wait(delay);
                if (result != Result::ok && result != Result::timeout) return result;
            }
        }
#if RTOS_INTEGRITY_CHECK
        if (!integrity::verify_fn(next.handler, next.mangled_handler)) {
            detail::integrity_fault(FaultKind::pointer_corrupt, nullptr);
        }
#endif
        // Execute handler outside the scheduler lock!
        next.handler(next.context);
        {
            detail::Critical lock;
            ++executed_;
        }
        return Result::ok;
    }

    WorkQueueStats snapshot() const {
        detail::Critical lock;
        return {count_, MaxItems, high_water_, executed_, drops_};
    }
};

/** @brief RTEMS-style deterministic multi-task startup Barrier (zero heap).
 * Releases all waiting threads atomically once `Participants` threads arrive.
 */
template<size_t Participants>
class Barrier {
    static_assert(Participants >= size_t{1} && Participants <= size_t{64},
                  RTOS_DIAGNOSTIC(cpp26::format_range_error("Barrier::Participants", Participants, size_t{1}, size_t{64})));
    size_t arrived_{};
    uint32_t generation_{};
    detail::WaitQueue waiters_;

public:
    constexpr Barrier() = default;
    Barrier(const Barrier&) RTOS_DELETE("Barrier owns a static WaitQueue and cannot be copied");
    Barrier& operator=(const Barrier&) RTOS_DELETE("Barrier owns a static WaitQueue and cannot be assigned");

    Result wait(Tick timeout = MaxWait) {
        detail::Critical lock;
        if (!detail::calling_thread()) return Result::context;
        if (timeout > MaxWait) return Result::invalid;
        if (arrived_ + 1u >= Participants) {
            arrived_ = 0u;
            ++generation_;
            while (auto* t = waiters_.best()) {
                waiters_.complete(*t, Result::ok);
                lock.changed();
            }
            return Result::ok;
        }
        ++arrived_;
        const uint32_t my_gen = generation_;
        const Result r = waiters_.wait(timeout);
        if (r != Result::ok && generation_ == my_gen && arrived_ > 0u) {
            --arrived_;
        }
        return r;
    }

    uint32_t generation() const {
        detail::Critical lock;
        return generation_;
    }

    size_t waiting_count() const {
        detail::Critical lock;
        return arrived_;
    }
};

} // namespace rtos
