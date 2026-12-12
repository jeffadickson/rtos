#pragma once

namespace rtos::detail {
/// FIFO gate for exactly two non-recursive callers with interrupts masked.
/// Only the other CPU can be waiting. The high bit and the serving ticket
/// share one modification order so unlock cannot miss a newly parked peer.
template<class Bell>
class DualGate {
    static constexpr unsigned parked = 1u << 31;
    static constexpr unsigned mask = parked - 1;
    unsigned next{}, serving{};
public:
    /// A nonzero origin lets tests cross ticket wrap without billions of calls.
    constexpr explicit DualGate(unsigned origin=0) : next(origin), serving(origin & mask) {}
    DualGate(const DualGate&) = delete;

    void enter() {
        // Link consecutive reservations. Even after wrap an idle CPU cannot
        // read an ancient serving value equal to its newly assigned ticket.
        const unsigned mine = __atomic_fetch_add(&next, 1u, __ATOMIC_ACQ_REL) & mask;
        unsigned owner;
        // Give a running peer a short opportunity to finish before paying
        // for interrupt-controller writes. Progress never relies on polling.
        for (unsigned probe=0; probe<32; ++probe) {
            owner = __atomic_load_n(&serving, __ATOMIC_ACQUIRE);
            if ((owner & mask) == mine) return;
        }
        // If release won the race, the failed CAS acquires its publication.
        // There can be no third ticket holder between owner and mine.
        if (!__atomic_compare_exchange_n(&serving, &owner, owner | parked, false,
                                          __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE)) return;
        auto saved = Bell::prepare();
        // The old owner may already have requeued and set the high bit
        // for its own wait before this CPU even observes the handoff.
        while ((__atomic_load_n(&serving, __ATOMIC_ACQUIRE) & mask) != mine) Bell::wait();
        Bell::finish(saved);
    }

    void leave() {
        unsigned owner = __atomic_load_n(&serving, __ATOMIC_RELAXED) & mask;
        const unsigned following = (owner + 1) & mask;
        if (__atomic_compare_exchange_n(&serving, &owner, following, false,
                                        __ATOMIC_RELEASE, __ATOMIC_RELAXED)) return;
        // Only a parked waiter can defeat the strong CAS. Assert a level
        // before publication. It stays pending across the check-to-WFI gap
        // and the new owner clears it only after acquiring the ticket.
        Bell::signal();
        __atomic_store_n(&serving, following, __ATOMIC_RELEASE);
    }
};
} // namespace rtos::detail
