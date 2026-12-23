#pragma once
#include "rtos_sync.hpp"
#if RTOS_INTEGRITY_CHECK
#include "rtos_integrity.hpp"
#endif
namespace rtos {
struct QueueInfo { size_t depth{}, capacity{}, high_water{}, send_waiters{}, receive_waiters{}; uint32_t full{}, empty{}, timeouts{}; };
namespace detail { inline constexpr void increment(uint32_t& value) noexcept { cpp26::sat_inc(value); } }
/** @brief Boot-static FIFO of copied trivial values, never owning a pointee.
 * Capacity is the queued-value count; priority/FIFO selects blocked producers
 * and consumers. Copies happen under single-hart IRQ serialization and are
 * bounded by RTOS_IPC_MAX_MESSAGE_BYTES. Full/empty observations and completed
 * timeouts are separate saturating diagnostics, not an inferred packet-loss count.
 */
template<class T, size_t Capacity> class Queue {
    static_assert(Capacity > size_t{0},
                  RTOS_DIAGNOSTIC(cpp26::format_range_error("Queue::Capacity", Capacity, size_t{1}, SIZE_MAX)));
    static_assert(__is_trivially_copyable(T) && __is_trivially_constructible(T),
                  "Messages must be trivial value types");
    static_assert(sizeof(T) <= RTOS_IPC_MAX_MESSAGE_BYTES,
                  RTOS_DIAGNOSTIC(cpp26::format_size_limit_error("Queue message", sizeof(T), RTOS_IPC_MAX_MESSAGE_BYTES)));
    T slots_[Capacity]{};
    size_t head_{}, used_{}, high_water_{};
    uint32_t full_{}, empty_{}, timeouts_{};
    detail::WaitQueue senders_, receivers_;
#if RTOS_INTEGRITY_CHECK
    uint32_t integrity_tag_{};
    uint32_t compute_integrity_tag() const {
        uint32_t h = integrity::g_cookie;
        h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(this));
        h = integrity::mix_ptr(h, static_cast<uintptr_t>(head_));
        h = integrity::mix_ptr(h, static_cast<uintptr_t>(used_));
        h = integrity::mix_ptr(h, static_cast<uintptr_t>(high_water_));
        return integrity::finish(h);
    }
    void seal_integrity() { integrity_tag_ = compute_integrity_tag(); }
    void verify_or_seal_integrity() {
        if (head_ >= Capacity || used_ > Capacity || high_water_ > Capacity) {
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
    Result send_locked(const T& value, detail::Critical& lock) {
        if (auto* t = receivers_.best()) {
            // A blocked receiver's stack remains alive. Copy before making it ready.
            *static_cast<T*>(t->wait.data) = value;
            receivers_.complete(*t, Result::ok);
            lock.changed();
            return Result::ok;
        }
        if (used_ == Capacity) { cpp26::sat_inc(full_); return Result::full; }
        slots_[(head_ + used_) % Capacity] = value;
        ++used_;
#if RTOS_POLL
        detail::publish_ready(this,1,lock);
#endif
        if (used_ > high_water_) high_water_ = used_;
#if RTOS_INTEGRITY_CHECK
        seal_integrity();
#endif
        return Result::ok;
    }
    Result receive_locked(T& output, detail::Critical& lock) {
        if (!used_) { cpp26::sat_inc(empty_); return Result::empty; }
        output = slots_[head_];
        head_ = (head_ + size_t{1}) % Capacity;
        --used_;
        if (auto* t = senders_.best()) {
            // Refill the newly freed slot before waking its staged-value owner.
            slots_[(head_ + used_) % Capacity] = *static_cast<const T*>(t->wait.data);
            ++used_;
            senders_.complete(*t, Result::ok);
            lock.changed();
        }
#if RTOS_INTEGRITY_CHECK
        seal_integrity();
#endif
        return Result::ok;
    }
public:
    constexpr Queue() = default;
    Queue(const Queue&) RTOS_DELETE("Queue owns boot-static wait queues and cannot be copied");
    Queue& operator=(const Queue&) RTOS_DELETE("Queue owns boot-static wait queues and cannot be assigned");
    /// Copy a value or wait for space; timeout covers admission, not later processing.
    Result send(const T& value, Tick timeout = NoWait) {
        detail::Critical lock;
#if RTOS_INTEGRITY_CHECK
        verify_or_seal_integrity();
#endif
        if (!detail::calling_thread()) return Result::context;
        if (timeout > MaxWait) return Result::invalid;
        auto result = send_locked(value, lock);
        if (result != Result::full || !timeout) return result;
        T staged = value; // The sleeping sender owns this bounded copy on its boot-provided stack.
        result = senders_.wait(timeout, &staged);
        if (result == Result::timeout) cpp26::sat_inc(timeouts_);
        return result;
    }
    /// Receive one value; empty, timeout and invalid/context failures leave output unchanged.
    Result receive(T& output, Tick timeout = NoWait) {
        detail::Critical lock;
#if RTOS_INTEGRITY_CHECK
        verify_or_seal_integrity();
#endif
        if (!detail::calling_thread()) return Result::context;
        if (timeout > MaxWait) return Result::invalid;
        auto result = receive_locked(output, lock);
        if (result != Result::empty || !timeout) return result;
        result = receivers_.wait(timeout, &output);
        if (result == Result::timeout) cpp26::sat_inc(timeouts_);
        return result;
    }
    /// C++26 monadic receive returning Expected<T, Result>.
    [[nodiscard]] cpp26::Expected<T, Result> receive_expected(Tick timeout = NoWait) {
        T out{};
        const Result r = receive(out, timeout);
        if (r != Result::ok) return cpp26::unexpected(r);
        return out;
    }
    /// ISR-only bounded copy; never wait and report full explicitly.
    Result try_send_from_isr(const T& value) {
        detail::Critical lock;
#if RTOS_INTEGRITY_CHECK
        verify_or_seal_integrity();
#endif
        if (!detail::interrupt_context() || !detail::synchronization_running()) return Result::context;
        return send_locked(value, lock);
    }
    /// ISR-only receive; empty preserves output. The current BSP must supply dispatch.
    Result try_receive_from_isr(T& output) {
        detail::Critical lock;
#if RTOS_INTEGRITY_CHECK
        verify_or_seal_integrity();
#endif
        if (!detail::interrupt_context() || !detail::synchronization_running()) return Result::context;
        return receive_locked(output, lock);
    }
    /// C++26 monadic ISR-only receive returning Expected<T, Result>.
    [[nodiscard]] cpp26::Expected<T, Result> try_receive_expected_from_isr() {
        T out{};
        const Result r = try_receive_from_isr(out);
        if (r != Result::ok) return cpp26::unexpected(r);
        return out;
    }
    QueueInfo snapshot() const {
        detail::Critical _;
        return {used_, Capacity, high_water_, senders_.size(), receivers_.size(), full_, empty_, timeouts_};
    }
};
} // namespace rtos
