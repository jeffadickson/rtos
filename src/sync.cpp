#include "rtos_sync.hpp"
#if RTOS_INTEGRITY_CHECK
#include "rtos_integrity.hpp"
#endif

namespace rtos::detail {
#if RTOS_POLL
constinit WaitQueue poll_waiters;
void publish_ready(const void* object, uint32_t bits, Critical& lock) {
    for (auto* t = poll_waiters.first(); t;) {
        auto* next = t->wait.next;
        auto& request = *static_cast<PollRequest*>(t->wait.data);
        for (size_t i=0; i<request.count; ++i) {
            const auto& source = request.sources[i];
            if (source.object != object || !(source.mask & bits)) continue;
            request.selected = i;
            poll_waiters.complete(*t,Result::ok);
            lock.changed();
            break;
        }
        t = next;
    }
}
#endif

#if RTOS_INTEGRITY_CHECK
static void verify_queue_links(const WaitQueue* owner, const Thread* first, const Thread* last, size_t count) {
    if ((count == 0u) != (first == nullptr && last == nullptr)) {
        integrity_fault(FaultKind::control_block_corrupt, nullptr);
    }
    size_t walked = 0u;
    const Thread* prev = nullptr;
    for (auto* t = first; t; t = t->wait.next) {
        ++walked;
        if (walked > count || walked > RTOS_MAX_THREADS || t->wait.queue != owner) {
            integrity_fault(FaultKind::control_block_corrupt, t);
        }
        prev = t;
    }
    if (walked != count || prev != last) {
        integrity_fault(FaultKind::control_block_corrupt, nullptr);
    }
}

uint32_t WaitQueue::compute_integrity_tag() const {
    uint32_t h = integrity::g_cookie;
    h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(this));
    h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(first_));
    h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(last_));
    h = integrity::mix_ptr(h, static_cast<uintptr_t>(count_));
    h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(observer));
    h = integrity::mix_ptr(h, mangled_on_change_);
    return integrity::finish(h);
}

void WaitQueue::seal_integrity() const {
    mangled_on_change_ = integrity::mangle_fn(on_change);
    integrity_tag_ = compute_integrity_tag();
}

void WaitQueue::verify_or_seal_integrity() const {
    if (integrity_tag_ == 0u) {
        verify_queue_links(this, first_, last_, count_);
        seal_integrity();
        return;
    }
    if (!integrity::verify_fn(on_change, mangled_on_change_)) {
        integrity_fault(FaultKind::pointer_corrupt, first_);
    }
    if (compute_integrity_tag() != integrity_tag_) {
        integrity_fault(FaultKind::control_block_corrupt, first_);
    }
    verify_queue_links(this, first_, last_, count_);
}
#endif

Thread* WaitQueue::best() const {
#if RTOS_INTEGRITY_CHECK
    verify_or_seal_integrity();
#endif
    // Enrollment order is stable; strict '>' preserves FIFO among equal priorities.
    Thread* chosen = nullptr;
    for (auto* t = first_; t; t = t->wait.next) {
        if (!chosen || t->effective_priority > chosen->effective_priority) {
            chosen = t;
        }
    }
    return chosen;
}

Result WaitQueue::wait(Tick timeout, void* data, uint32_t mask, uint8_t flags) {
#if RTOS_INTEGRITY_CHECK
    verify_or_seal_integrity();
#endif
    // Caller holds Critical across enrollment and ECALL: no wakeup can be lost
    // between testing availability, publishing this node and becoming blocked.
    auto* t = calling_thread();
    if (!t || t->state != State::ready || t->wait.queue) return Result::context;
#if !RTOS_HW_SCHED
    if (t->preempt_depth) return Result::context;
#endif
    if (timeout == 0 || timeout > MaxWait) return Result::invalid;
    t->wait.queue = this;
    t->wait.next = nullptr;
    t->wait.data = data;
    t->wait.mask = mask;
    t->wait.flags = flags;
    t->wait.observed = 0;
    t->wait.result = Result::busy;
    t->wake = synchronization_now() + timeout;
    t->state = State::blocked;
#if RTOS_BUDGET_WATCHDOG
    t->slice_cycles = 0;
#endif
    if (last_) {
        last_->wait.next = t;
    } else {
        first_ = t;
    }
    last_ = t;
    ++count_;
#if RTOS_INTEGRITY_CHECK
    seal_integrity();
    if (!integrity::verify_fn(on_change, mangled_on_change_)) {
        integrity_fault(FaultKind::pointer_corrupt, t);
    }
#endif
    if (on_change) on_change(observer);
#if RTOS_HW_SCHED
    hw_sync_thread(*t);
#endif
    park_thread();
    return t->wait.result;
}

void WaitQueue::complete(Thread& t, Result result) {
#if RTOS_INTEGRITY_CHECK
    verify_or_seal_integrity();
#endif
    // Remove every enrollment/payload link before waking. Queue senders may point
    // into a suspended stack; no later timeout or handoff may reuse that pointer.
    if (t.wait.queue != this) return;
    Thread* previous = nullptr;
    auto* p = first_;
    while (p && p != &t) {
        previous = p;
        p = p->wait.next;
    }
    if (!p) return;
    if (previous) {
        previous->wait.next = t.wait.next;
    } else {
        first_ = t.wait.next;
    }
    if (last_ == &t) last_ = previous;
    t.waiting_mutex = nullptr;
    --count_;
    t.wait.queue = nullptr;
    t.wait.next = nullptr;
    t.wait.data = nullptr;
    t.wait.result = result;
    t.state = State::ready;
#if RTOS_INTEGRITY_CHECK
    seal_integrity();
    integrity_reseal_thread(t);
    if (!integrity::verify_fn(on_change, mangled_on_change_)) {
        integrity_fault(FaultKind::pointer_corrupt, &t);
    }
#endif
    if (on_change) on_change(observer);
#if RTOS_HW_SCHED
    hw_sync_thread(t);
#endif
}

void expire_wait(Thread& t, Tick now) {
    // Half-range comparisons are valid because every accepted delay is <= MaxWait.
    if (t.state == State::blocked && t.wait.queue && Tick(now - t.wake) < 0x80000000u) {
        t.wait.queue->complete(t, Result::timeout);
    }
}

void abandon_wait(Thread& t) {
    if (t.wait.queue) t.wait.queue->complete(t, Result::owner_dead);
}
} // namespace rtos::detail

namespace rtos {
#if RTOS_INTEGRITY_CHECK
uint32_t Semaphore::compute_integrity_tag() const {
    uint32_t h = integrity::g_cookie;
    h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(this));
    h = integrity::mix32(h, count_);
    h = integrity::mix32(h, maximum_);
    h = integrity::mix32(h, valid_ ? 1u : 0u);
    return integrity::finish(h);
}
void Semaphore::seal_integrity() const { integrity_tag_ = compute_integrity_tag(); }
void Semaphore::verify_or_seal_integrity() const {
    if (valid_ && count_ > maximum_) {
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

uint32_t EventFlags::compute_integrity_tag() const {
    uint32_t h = integrity::g_cookie;
    h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(this));
    h = integrity::mix32(h, bits_);
    return integrity::finish(h);
}
void EventFlags::seal_integrity() const { integrity_tag_ = compute_integrity_tag(); }
void EventFlags::verify_or_seal_integrity() const {
    if (integrity_tag_ == 0u) {
        seal_integrity();
        return;
    }
    if (compute_integrity_tag() != integrity_tag_) {
        detail::integrity_fault(FaultKind::control_block_corrupt, nullptr);
    }
}
#endif

Result Semaphore::acquire(Tick timeout) {
    detail::Critical lock;
#if RTOS_INTEGRITY_CHECK
    verify_or_seal_integrity();
#endif
    if (!detail::calling_thread()) return Result::context;
    if (!valid_ || timeout > MaxWait) return Result::invalid;
    if (count_) {
        --count_;
#if RTOS_INTEGRITY_CHECK
        seal_integrity();
#endif
        return Result::ok;
    }
    return timeout ? waiters_.wait(timeout) : Result::empty;
}

Result Semaphore::release_locked(detail::Critical& lock) {
#if RTOS_INTEGRITY_CHECK
    verify_or_seal_integrity();
#endif
    if (!valid_) return Result::invalid;
    if (auto* t = waiters_.best()) {
        waiters_.complete(*t, Result::ok);
        lock.changed();
        return Result::ok;
    }
    if (count_ == maximum_) return Result::overflow;
    ++count_;
#if RTOS_INTEGRITY_CHECK
    seal_integrity();
#endif
#if RTOS_POLL
    detail::publish_ready(this,1,lock);
#endif
    return Result::ok;
}

Result Semaphore::release() {
    detail::Critical lock;
    if (!detail::calling_thread()) return Result::context;
    return release_locked(lock);
}

Result Semaphore::release_from_isr() {
    detail::Critical lock;
    if (!detail::interrupt_context() || !detail::synchronization_running()) return Result::context;
    return release_locked(lock);
}

SemaphoreInfo Semaphore::snapshot() const {
    detail::Critical lock;
#if RTOS_INTEGRITY_CHECK
    verify_or_seal_integrity();
#endif
    return {count_, maximum_, waiters_.size()};
}

Result EventFlags::wait(uint32_t mask, uint32_t& observed, Tick timeout, bool all, bool clear_on_success) {
    detail::Critical lock;
#if RTOS_INTEGRITY_CHECK
    verify_or_seal_integrity();
#endif
    if (!detail::calling_thread()) return Result::context;
    if (!mask || timeout > MaxWait) return Result::invalid;
    const uint32_t found = bits_ & mask;
    if (all ? found == mask : found != 0) {
        observed = found;
        if (clear_on_success) {
            bits_ &= ~found;
#if RTOS_INTEGRITY_CHECK
            seal_integrity();
#endif
        }
        return Result::ok;
    }
    if (!timeout) return Result::empty;
    auto* t = detail::calling_thread();
    const uint8_t flags = static_cast<uint8_t>((all ? detail::wait_all_bits : 0) |
                                               (clear_on_success ? detail::consume_bits : 0));
    const auto result = waiters_.wait(timeout, nullptr, mask, flags);
    if (result == Result::ok) observed = t->wait.observed;
    return result;
}

Result EventFlags::set_locked(uint32_t bits, detail::Critical& lock) {
#if RTOS_INTEGRITY_CHECK
    verify_or_seal_integrity();
#endif
    if (!bits) return Result::invalid;
    // Non-consumers must see the original set even if an earlier consumer clears it.
    bits_ |= bits;
    const auto broadcast = bits_;
    // Select only eligible waiters, by effective priority then enrollment order.
    for (;;) {
        Thread* chosen = nullptr;
        for (auto* t = waiters_.first(); t; t = t->wait.next) {
            const uint32_t source = (t->wait.flags & detail::consume_bits) ? bits_ : broadcast;
            const uint32_t found = source & t->wait.mask;
            const bool eligible = (t->wait.flags & detail::wait_all_bits) ? found == t->wait.mask : found != 0;
            if (eligible && (!chosen || t->effective_priority > chosen->effective_priority)) {
                chosen = t;
            }
        }
        if (!chosen) break;
        const uint32_t source = (chosen->wait.flags & detail::consume_bits) ? bits_ : broadcast;
        const uint32_t found = source & chosen->wait.mask;
        chosen->wait.observed = found;
        if (chosen->wait.flags & detail::consume_bits) bits_ &= ~found;
        waiters_.complete(*chosen, Result::ok);
        lock.changed();
    }
#if RTOS_INTEGRITY_CHECK
    seal_integrity();
#endif
#if RTOS_POLL
    if (bits_) detail::publish_ready(this,bits_,lock);
#endif
    return Result::ok;
}

Result EventFlags::set(uint32_t bits) {
    detail::Critical lock;
    if (!detail::calling_thread()) return Result::context;
    return set_locked(bits, lock);
}

Result EventFlags::set_from_isr(uint32_t bits) {
    detail::Critical lock;
    if (!detail::interrupt_context() || !detail::synchronization_running()) return Result::context;
    return set_locked(bits, lock);
}

Result EventFlags::clear(uint32_t bits) {
    detail::Critical lock;
#if RTOS_INTEGRITY_CHECK
    verify_or_seal_integrity();
#endif
    if (!detail::calling_thread()) return Result::context;
    if (!bits) return Result::invalid;
    bits_ &= ~bits;
#if RTOS_INTEGRITY_CHECK
    seal_integrity();
#endif
    return Result::ok;
}

EventInfo EventFlags::snapshot() const {
    detail::Critical lock;
#if RTOS_INTEGRITY_CHECK
    verify_or_seal_integrity();
#endif
    return {bits_, waiters_.size()};
}
} // namespace rtos
