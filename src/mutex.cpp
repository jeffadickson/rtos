#include "rtos_mutex.hpp"
#if RTOS_INTEGRITY_CHECK
#include "rtos_integrity.hpp"
#endif

namespace rtos {
#if RTOS_INTEGRITY_CHECK
uint32_t Mutex::compute_integrity_tag() const {
    uint32_t h = integrity::g_cookie;
    h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(this));
    h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(owner_));
    h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(next_owned_));
    h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(waiters_.observer));
    h = integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(waiters_.on_change));
    h = integrity::mix32(h, (static_cast<uint32_t>(ceiling_) << 16) |
                            (static_cast<uint32_t>(faulted_) << 8) |
                            static_cast<uint32_t>(invalid_policy_));
    return integrity::finish(h);
}

void Mutex::seal_integrity() {
    integrity_tag_ = compute_integrity_tag();
}

void Mutex::verify_or_seal_integrity() {
    if (waiters_.on_change != &Mutex::changed) {
        detail::integrity_fault(FaultKind::pointer_corrupt, owner_);
    }
    if (waiters_.observer != this) {
        detail::integrity_fault(FaultKind::control_block_corrupt, owner_);
    }
    if (integrity_tag_ == 0u) {
        seal_integrity();
        return;
    }
    if (compute_integrity_tag() != integrity_tag_) {
        detail::integrity_fault(FaultKind::control_block_corrupt, owner_);
    }
}
#endif

void Mutex::attach(Thread& t) {
    owner_ = &t;
    next_owned_ = t.owned_mutexes;
    t.owned_mutexes = this;
    ++t.held_mutexes;
#if RTOS_INTEGRITY_CHECK
    seal_integrity();
    detail::integrity_reseal_thread(t);
#endif
}

void Mutex::detach() {
    if (!owner_) return;
#if RTOS_INTEGRITY_CHECK
    Mutex* prev = nullptr;
#endif
    auto** link = &owner_->owned_mutexes;
    while (*link && *link != this) {
#if RTOS_INTEGRITY_CHECK
        prev = *link;
#endif
        link = &(*link)->next_owned_;
    }
    if (*link) {
        *link = next_owned_;
        --owner_->held_mutexes;
#if RTOS_INTEGRITY_CHECK
        if (prev) prev->seal_integrity();
        detail::integrity_reseal_thread(*owner_);
#endif
    }
    owner_ = nullptr;
    next_owned_ = nullptr;
#if RTOS_INTEGRITY_CHECK
    seal_integrity();
#endif
}

void Mutex::priority_changed(Thread& start) {
    // Recompute from base plus ALL owned mutexes, rather than undoing just one
    // donation. Propagate both rises and falls to the next owner in the wait chain.
    auto* t = &start;
    // Cycles are rejected at enrollment. Bound propagation even after corrupted metadata.
    for (unsigned chain = 0; t && chain < RTOS_MAX_THREADS; ++chain) {
        uint8_t effective = t->priority;
        unsigned held = 0;
        for (auto* m = t->owned_mutexes; m && held < RTOS_MAX_HELD_MUTEXES; m = m->next_owned_, ++held) {
            if (m->ceiling_ > effective) effective = m->ceiling_;
            if (auto* waiter = m->waiters_.best()) {
                if (waiter->effective_priority > effective) effective = waiter->effective_priority;
            }
        }
        t->effective_priority = effective;
#if RTOS_HW_SCHED
        detail::hw_sync_thread(*t);
#endif
        t = t->waiting_mutex ? t->waiting_mutex->owner_ : nullptr;
    }
}

void Mutex::changed(void* pointer) {
    auto& mutex = *static_cast<Mutex*>(pointer);
    if (mutex.owner_) priority_changed(*mutex.owner_);
}

Result Mutex::lock(Tick timeout) {
    detail::Critical critical;
#if RTOS_INTEGRITY_CHECK
    verify_or_seal_integrity();
#endif
    auto* self = detail::calling_thread();
    if (!self || self->state != State::ready) return Result::context;
    if (invalid_policy_ || timeout > MaxWait) return Result::invalid;
    if (ceiling_ && self->priority > ceiling_) return Result::invalid;
    if (faulted_) return Result::owner_dead;
    if (owner_ == self) return Result::deadlock;
    if (self->held_mutexes >= RTOS_MAX_HELD_MUTEXES) return Result::overflow;
    if (!owner_) {
        attach(*self);
        priority_changed(*self);
        return Result::ok;
    }
    if (!timeout) return Result::busy;
    // Reject cycles before publishing waiting_mutex; inheritance cannot cure deadlock.
    auto* p = owner_;
    for (unsigned visited = 0; p; ++visited) {
        if (p == self || visited >= RTOS_MAX_THREADS) return Result::deadlock;
        p = p->waiting_mutex ? p->waiting_mutex->owner_ : nullptr;
    }
    self->waiting_mutex = this;
#if RTOS_INTEGRITY_CHECK
    detail::integrity_reseal_thread(*self);
#endif
    const auto result = waiters_.wait(timeout);
    self->waiting_mutex = nullptr;
#if RTOS_INTEGRITY_CHECK
    detail::integrity_reseal_thread(*self);
#endif
    return result;
}

Result Mutex::unlock() {
    detail::Critical critical;
#if RTOS_INTEGRITY_CHECK
    verify_or_seal_integrity();
#endif
    auto* self = detail::calling_thread();
    if (!self || owner_ != self) return Result::context;
    const auto before = self->effective_priority;
    detach();
    if (auto* next = waiters_.best()) {
        attach(*next); // Grant ownership before making the waiter runnable.
        waiters_.complete(*next, Result::ok);
        priority_changed(*next);
        critical.changed();
    }
    priority_changed(*self);
    if (self->effective_priority != before) critical.changed();
    return Result::ok;
}

void Mutex::abandon(Thread& thread) {
    // A dead owner cannot certify protected state or hardware quiescence. Quarantine
    // ownership and wake every waiter with an explicit fault; recovery is caller policy.
#if RTOS_INTEGRITY_CHECK
    verify_or_seal_integrity();
#endif
    if (owner_ != &thread) return;
    detach();
    faulted_ = true;
#if RTOS_INTEGRITY_CHECK
    seal_integrity();
#endif
    while (auto* t = waiters_.best()) {
        waiters_.complete(*t, Result::owner_dead);
    }
}

void Mutex::owner_exit(Thread& thread) {
    detail::abandon_wait(thread);
    while (thread.owned_mutexes) {
        thread.owned_mutexes->abandon(thread);
    }
    priority_changed(thread);
}

Result Mutex::recover_after_quiescence() {
    detail::Critical critical;
#if RTOS_INTEGRITY_CHECK
    verify_or_seal_integrity();
#endif
    if (!detail::calling_thread()) return Result::context;
    if (owner_ || waiters_.size()) return Result::busy;
    faulted_ = false;
#if RTOS_INTEGRITY_CHECK
    seal_integrity();
#endif
    return Result::ok;
}

MutexInfo Mutex::snapshot() const {
    detail::Critical critical;
    MutexInfo info{owner_, waiters_.size(), faulted_};
#if RTOS_THREAD_POOL
    if (owner_) info.owner_generation = owner_->generation;
#endif
    return info;
}
} // namespace rtos
