#pragma once
#include "rtos/detail/service_lock.hpp"
/** @file rtos_watchdog.hpp
 * @brief Cooperative hardware watchdog supervisor with CRC-32C persistent crash record.
 *
 * Every registered critical task checks in within its deadline. evaluate(now) pets
 * the hardware watchdog ONLY if every active task is fresh. On the first missed
 * deadline, evaluate() withholds the hardware kick and seals a CRC-32C CrashRecord
 * into caller-supplied retained SRAM so post-reset boot telemetry knows which task
 * stalled and when.
 */
#include "rtos.hpp"
#include <stddef.h>
#include <stdint.h>

namespace rtos::watchdog {

inline constexpr uint32_t kCrashMagic = 0x4E584352u; // "NXCR"

/// Castagnoli CRC-32C (compact bitwise, zero RAM LUT).
inline uint32_t crc32c(const void* data, size_t bytes, uint32_t seed = 0xFFFFFFFFu) {
    uint32_t crc = seed;
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < bytes; ++i) {
        crc ^= p[i];
        for (unsigned bit = 0; bit < 8u; ++bit) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0x82F63B78u) : (crc >> 1);
        }
    }
    return ~crc;
}

/// Retained-RAM crash record surviving warm watchdog resets.
struct CrashRecord {
    uint32_t magic{};
    uint32_t fault_code{};     // 1=timeout, 2=kernel/stack fault, 3=window violation, 4=budget overrun
    uint32_t stalled_task_id{};
    Tick fault_tick{};
    Tick last_checkin_tick{};
    uint32_t crc32{};

    void seal() {
        magic = kCrashMagic;
        crc32 = crc32c(this, sizeof(CrashRecord) - sizeof(uint32_t));
    }

    bool valid() const {
        return magic == kCrashMagic &&
               crc32 == crc32c(this, sizeof(CrashRecord) - sizeof(uint32_t));
    }

    void clear() {
        magic = 0;
        fault_code = 0;
        stalled_task_id = 0;
        fault_tick = 0;
        last_checkin_tick = 0;
        crc32 = 0;
    }
};

using PetCallback = void (*)(void*);
using TraceCallback = void (*)(void* ctx, uint16_t event_id, uint32_t arg);
using RecoveryCallback = bool (*)(void* ctx, size_t task_id, const Thread* thread, uint8_t attempt);
using FatalCallback = void (*)(void* ctx, uint32_t fault_code, uint32_t stalled_task, Tick now, Tick last_checkin);

template<size_t MaxTasks>
class Supervisor {
    static_assert(MaxTasks >= size_t{1} && MaxTasks <= size_t{32},
                  RTOS_DIAGNOSTIC(cpp26::format_range_error("Supervisor::MaxTasks", MaxTasks, size_t{1}, size_t{32})));
    struct Entry {
        Tick max_interval{};
        Tick min_interval{};
        Tick last_checkin{};
        const Thread* thread{};
        const char* name{};
        uint8_t max_restarts{};
        uint8_t restart_count{};
        bool active{};
        bool paused{};
        bool window_violated{};
    };
    Entry tasks_[MaxTasks]{};
    PetCallback pet_{};
    void* pet_context_{};
    CrashRecord* retained_{};
    Tick min_pet_interval_{};
    Tick last_pet_{};
    bool has_petted_{};
    bool tripped_{};
    size_t stalled_id_{};
    uint32_t fault_code_{};
    TraceCallback trace_cb_{};
    void* trace_ctx_{};
    RecoveryCallback recovery_cb_{};
    void* recovery_ctx_{};
    FatalCallback fatal_cb_{};
    void* fatal_ctx_{};

public:
    constexpr Supervisor() = default;
    Supervisor(const Supervisor&) RTOS_DELETE("Supervisor owns hardware watchdog bindings");
    Supervisor& operator=(const Supervisor&) RTOS_DELETE("Supervisor owns hardware watchdog bindings");

    bool initialize(PetCallback pet_hw_wdt, void* context, CrashRecord* retained_record) {
        ::rtos::detail::ServiceLock lock;
        if (!pet_hw_wdt || !retained_record) return false;
        pet_ = pet_hw_wdt;
        pet_context_ = context;
        retained_ = retained_record;
        min_pet_interval_ = 0u;
        last_pet_ = 0u;
        has_petted_ = false;
        tripped_ = false;
        stalled_id_ = 0u;
        fault_code_ = 0u;
        return true;
    }

    /// Enforce a minimum interval between consecutive hardware watchdog pets (for windowed WDTs such as DWWD).
    bool set_pet_window(Tick min_pet_interval, Tick now) {
        ::rtos::detail::ServiceLock lock;
        if (min_pet_interval > 0x7fffffffu) return false;
        min_pet_interval_ = min_pet_interval;
        last_pet_ = now;
        has_petted_ = true;
        return true;
    }

    void set_trace_hook(TraceCallback cb, void* ctx) {
        ::rtos::detail::ServiceLock lock;
        trace_cb_ = cb;
        trace_ctx_ = ctx;
    }

    void set_recovery_hook(RecoveryCallback cb, void* ctx) {
        ::rtos::detail::ServiceLock lock;
        recovery_cb_ = cb;
        recovery_ctx_ = ctx;
    }

    void set_fatal_hook(FatalCallback cb, void* ctx) {
        ::rtos::detail::ServiceLock lock;
        fatal_cb_ = cb;
        fatal_ctx_ = ctx;
    }

    bool register_task(size_t& task_id, Tick max_interval, Tick now) {
        return register_task(task_id, max_interval, now, 0u, nullptr, nullptr, 0u);
    }

    /// Register a task with optional windowed minimum interval, Thread binding, diagnostic name, and restart cap.
    bool register_task(size_t& task_id, Tick max_interval, Tick now, Tick min_interval,
                       const Thread* thread = nullptr, const char* name = nullptr,
                       uint8_t max_restarts = 0u) {
        ::rtos::detail::ServiceLock lock;
        if (max_interval == 0u || max_interval > 0x7fffffffu || min_interval >= max_interval) return false;
        for (size_t i = 0; i < MaxTasks; ++i) {
            if (!tasks_[i].active) {
#if RTOS_THREAD_NAMES
                const char* resolved_name = name ? name : (thread ? thread->name : nullptr);
#else
                const char* resolved_name = name;
#endif
                tasks_[i] = {max_interval, min_interval, now, thread, resolved_name,
                             max_restarts, 0u, true, false, false};
                task_id = i;
                return true;
            }
        }
        return false;
    }

    bool unregister_task(size_t task_id) {
        ::rtos::detail::ServiceLock lock;
        if (task_id >= MaxTasks || !tasks_[task_id].active) return false;
        tasks_[task_id] = {};
        return true;
    }

    bool pause_task(size_t task_id) {
        ::rtos::detail::ServiceLock lock;
        if (task_id >= MaxTasks || !tasks_[task_id].active) return false;
        tasks_[task_id].paused = true;
        tasks_[task_id].window_violated = false;
        return true;
    }

    bool resume_task(size_t task_id, Tick now) {
        ::rtos::detail::ServiceLock lock;
        if (task_id >= MaxTasks || !tasks_[task_id].active) return false;
        tasks_[task_id].paused = false;
        tasks_[task_id].window_violated = false;
        tasks_[task_id].last_checkin = now;
        return true;
    }

    bool checkin(size_t task_id, Tick now) {
        ::rtos::detail::ServiceLock lock;
        if (task_id >= MaxTasks || !tasks_[task_id].active) return false;
        auto& e = tasks_[task_id];
        if (e.paused) {
            e.paused = false;
            e.window_violated = false;
            e.last_checkin = now;
            return true;
        }
        const Tick elapsed = static_cast<Tick>(now - e.last_checkin);
        if (elapsed < 0x80000000u) {
            if (e.min_interval > 0u && elapsed < e.min_interval) {
                e.window_violated = true;
                return false;
            }
            e.last_checkin = now;
            e.window_violated = false;
        }
        return true;
    }

    /** @brief Pets HW watchdog iff every active, unpaused task checked in within its window.
     * On timeout or window violation, attempts bounded recovery (if configured) before
     * withholding the hardware pet, sealing CrashRecord, emitting trace/fatal hooks, and returning false.
     */
    bool evaluate(Tick now) {
        ::rtos::detail::ServiceLock lock;
        if (!pet_ || !retained_ || tripped_) return false;
        for (size_t i = 0; i < MaxTasks; ++i) {
            auto& e = tasks_[i];
            if (!e.active || e.paused) continue;
            const Tick elapsed = static_cast<Tick>(now - e.last_checkin);
            const bool timed_out = (elapsed < 0x80000000u && elapsed > e.max_interval);
            if (!timed_out && !e.window_violated) continue;
            const uint32_t code = timed_out ? 1u : 3u;
            if (recovery_cb_ && e.restart_count < e.max_restarts) {
                ++e.restart_count;
                if (recovery_cb_(recovery_ctx_, i, e.thread, e.restart_count)) {
                    e.last_checkin = now;
                    e.window_violated = false;
                    continue;
                }
            }
            tripped_ = true;
            stalled_id_ = i;
            fault_code_ = code;
            retained_->fault_code = code;
            retained_->stalled_task_id = static_cast<uint32_t>(i);
            retained_->fault_tick = now;
            retained_->last_checkin_tick = e.last_checkin;
            retained_->seal();
            if (trace_cb_) trace_cb_(trace_ctx_, 0x0007u, (code << 16) | static_cast<uint32_t>(i));
            if (fatal_cb_) fatal_cb_(fatal_ctx_, code, static_cast<uint32_t>(i), now, e.last_checkin);
            return false;
        }
        if (min_pet_interval_ > 0u && has_petted_) {
            if (static_cast<Tick>(now - last_pet_) < min_pet_interval_) return true;
        }
        pet_(pet_context_);
        last_pet_ = now;
        has_petted_ = true;
        return true;
    }

    bool reset_trip(Tick now) {
        ::rtos::detail::ServiceLock lock;
        tripped_ = false;
        stalled_id_ = 0u;
        fault_code_ = 0u;
        for (size_t i = 0; i < MaxTasks; ++i) {
            if (tasks_[i].active) {
                tasks_[i].last_checkin = now;
                tasks_[i].window_violated = false;
                tasks_[i].restart_count = 0u;
            }
        }
        return true;
    }

    bool tripped() const {
        ::rtos::detail::ServiceLock lock;
        return tripped_;
    }
    size_t stalled_task() const {
        ::rtos::detail::ServiceLock lock;
        return stalled_id_;
    }
    uint32_t fault_code() const {
        ::rtos::detail::ServiceLock lock;
        return fault_code_;
    }
    uint32_t active_mask() const {
        ::rtos::detail::ServiceLock lock;
        uint32_t m = 0u;
        for (size_t i = 0; i < MaxTasks; ++i) if (tasks_[i].active) m |= (1u << i);
        return m;
    }
    uint32_t paused_mask() const {
        ::rtos::detail::ServiceLock lock;
        uint32_t m = 0u;
        for (size_t i = 0; i < MaxTasks; ++i) if (tasks_[i].active && tasks_[i].paused) m |= (1u << i);
        return m;
    }
    uint8_t restart_count(size_t task_id) const {
        ::rtos::detail::ServiceLock lock;
        return (task_id < MaxTasks && tasks_[task_id].active) ? tasks_[task_id].restart_count : 0u;
    }
    const char* task_name(size_t task_id) const {
        ::rtos::detail::ServiceLock lock;
        return (task_id < MaxTasks && tasks_[task_id].active) ? tasks_[task_id].name : nullptr;
    }
    const Thread* task_thread(size_t task_id) const {
        ::rtos::detail::ServiceLock lock;
        return (task_id < MaxTasks && tasks_[task_id].active) ? tasks_[task_id].thread : nullptr;
    }
};

} // namespace rtos::watchdog
