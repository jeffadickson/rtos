#pragma once
#include "rtos/detail/service_lock.hpp"
/** @file rtos_timers.hpp
 * @brief Static fixed-capacity one-shot and periodic software timers (zero heap).
 *
 * Caller explicitly drives tick(now) from a dedicated timer/coordinator thread —
 * no hidden kernel worker thread and no dynamic allocation.
 */
#include "rtos.hpp"
#if RTOS_INTEGRITY_CHECK
#include "rtos_integrity.hpp"
#include "rtos/detail/wait_queue.hpp"
#endif
#include <stddef.h>
#include <stdint.h>

namespace rtos {

using TimerCallback = void (*)(void*);

template<size_t MaxTimers>
class TimerTable {
    static_assert(MaxTimers >= size_t{1} && MaxTimers <= size_t{64},
                  RTOS_DIAGNOSTIC(cpp26::format_range_error("TimerTable::MaxTimers", MaxTimers, size_t{1}, size_t{64})));
    struct Slot {
        TimerCallback callback{};
        void* context{};
        Tick period{};
        Tick deadline{};
        bool periodic{};
        bool active{};
        bool allocated{};
#if RTOS_INTEGRITY_CHECK
        mutable uintptr_t mangled_callback{};
#endif
    };
    Slot slots_[MaxTimers]{};
#if RTOS_INTEGRITY_CHECK
    mutable uint32_t integrity_tag_{};
    uint32_t compute_integrity_tag() const {
        uint32_t h = integrity::g_cookie;
        h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(this));
        for (size_t i = 0; i < MaxTimers; ++i) {
            const auto& s = slots_[i];
            h = integrity::mix_ptr(h, s.mangled_callback);
            h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(s.context));
            h = integrity::mix32(h, s.period);
            h = integrity::mix32(h, s.deadline);
            h = integrity::mix32(h, (s.periodic ? 4u : 0u) | (s.active ? 2u : 0u) | (s.allocated ? 1u : 0u));
        }
        return integrity::finish(h);
    }
    void seal_integrity() const {
        if (!integrity::g_reseeded) {
            integrity_tag_ = 0u;
            return;
        }
        integrity_tag_ = compute_integrity_tag();
    }
    void verify_or_seal_integrity() const {
        if (!integrity::g_reseeded) return;
        if (integrity_tag_ == 0u) {
            for (size_t i = 0; i < MaxTimers; ++i) {
                if (slots_[i].allocated) {
                    slots_[i].mangled_callback = integrity::mangle_fn(slots_[i].callback);
                }
            }
            integrity_tag_ = compute_integrity_tag();
            return;
        }
        if (compute_integrity_tag() != integrity_tag_) {
            detail::integrity_fault(FaultKind::control_block_corrupt, nullptr);
        }
    }
#endif

public:
    constexpr TimerTable() = default;
    TimerTable(const TimerTable&) RTOS_DELETE("TimerTable owns active kernel timer slots");
    TimerTable& operator=(const TimerTable&) RTOS_DELETE("TimerTable owns active kernel timer slots");

    /** @brief Reserve a permanent timer handle in 0..MaxTimers-1. */
    bool create(size_t& handle, TimerCallback callback, void* context, Tick period, bool periodic) {
        ::rtos::detail::ServiceLock lock;
#if RTOS_INTEGRITY_CHECK
        verify_or_seal_integrity();
#endif
        if (!callback || period == 0 || period > 0x7fffffffu) return false;
        for (size_t i = 0; i < MaxTimers; ++i) {
            if (!slots_[i].allocated) {
                slots_[i] = {callback, context, period, 0, periodic, false, true
#if RTOS_INTEGRITY_CHECK
                             , integrity::g_reseeded ? integrity::mangle_fn(callback) : 0u
#endif
                            };
#if RTOS_INTEGRITY_CHECK
                seal_integrity();
#endif
                handle = i;
                return true;
            }
        }
        return false;
    }

    bool start(size_t handle, Tick now) {
        ::rtos::detail::ServiceLock lock;
#if RTOS_INTEGRITY_CHECK
        verify_or_seal_integrity();
#endif
        if (handle >= MaxTimers || !slots_[handle].allocated) return false;
        slots_[handle].deadline = now + slots_[handle].period;
        slots_[handle].active = true;
#if RTOS_INTEGRITY_CHECK
        seal_integrity();
#endif
        return true;
    }

    bool stop(size_t handle) {
        ::rtos::detail::ServiceLock lock;
#if RTOS_INTEGRITY_CHECK
        verify_or_seal_integrity();
#endif
        if (handle >= MaxTimers || !slots_[handle].allocated) return false;
        slots_[handle].active = false;
#if RTOS_INTEGRITY_CHECK
        seal_integrity();
#endif
        return true;
    }

    bool active(size_t handle) const {
        ::rtos::detail::ServiceLock lock;
#if RTOS_INTEGRITY_CHECK
        verify_or_seal_integrity();
#endif
        return handle < MaxTimers && slots_[handle].allocated && slots_[handle].active;
    }

    /** @brief Fire all due timers at logical tick `now`; returns count fired. */
    size_t tick(Tick now) {
        size_t fired = 0;
        for (size_t i = 0; i < MaxTimers; ++i) {
            TimerCallback callback;
            void* context;
#if RTOS_INTEGRITY_CHECK
            uintptr_t mangled = 0u;
#endif
            {
                detail::ServiceLock lock;
#if RTOS_INTEGRITY_CHECK
                verify_or_seal_integrity();
#endif
                auto& s = slots_[i];
                const Tick late = now - s.deadline;
                if (!s.active || late >= 0x80000000u) continue;
                // Coalesce missed firings without losing the original phase.
                if (s.periodic) s.deadline += (late / s.period + 1u) * s.period;
                else s.active = false;
                callback = s.callback;
                context = s.context;
#if RTOS_INTEGRITY_CHECK
                mangled = s.mangled_callback;
                seal_integrity();
#endif
            }
#if RTOS_INTEGRITY_CHECK
            if (integrity::g_reseeded && !integrity::verify_fn(callback, mangled)) {
                detail::integrity_fault(FaultKind::pointer_corrupt, nullptr);
            }
#endif
            callback(context);
            ++fired;
        }
        return fired;
    }

    /** @brief Minimum ticks until any active timer expires (0 if none or already due). */
    Tick next_delay(Tick now) const {
        bool any = false;
        Tick soonest = 0;
        for (size_t i = 0; i < MaxTimers; ++i) {
            if (!slots_[i].active) continue;
            const Tick rem = static_cast<Tick>(slots_[i].deadline - now);
            if (rem == 0 || rem >= 0x80000000u) return 0;
            if (!any || rem < soonest) {
                any = true;
                soonest = rem;
            }
        }
        return soonest;
    }
};

} // namespace rtos
