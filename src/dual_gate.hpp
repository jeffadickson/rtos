#pragma once

namespace rtos::detail {
/// One scheduler request per destination, accessed only by the gate owner.
/// The ready set holds the work. One selection observes every change made
/// before the handler acquires the gate, even if the IPI is already active.
class RescheduleLatch {
    bool outstanding{};
public:
    /// True only when the caller must assert the controller interrupt.
    bool request() {
        if (outstanding) return false;
        outstanding = true;
        return true;
    }
    /// Clear under the gate before selection, never at interrupt return.
    void acknowledge() { outstanding = false; }
    /// RV32 also uses an asserted scheduler MSIP to wake a parked hart.
    bool pending() const { return outstanding; }
};

/// FIFO gate for exactly two non-recursive callers with interrupts masked.
/// Only the other CPU can be waiting. The high bit and the serving ticket
/// share one modification order so unlock cannot miss a newly parked peer.
template<class Bell>
class DualGate {
    static constexpr unsigned parked = 1u << 31;
    static constexpr unsigned mask = parked - 1;
    unsigned next{}, serving{}, ready{};
public:
    /// A nonzero origin lets tests cross ticket wrap without billions of calls.
    constexpr explicit DualGate(unsigned origin=0) : next(origin), serving(origin & mask) {}
    DualGate(const DualGate&) = delete;

    /// Called once per CPU after local timer and interrupt setup. Boot
    /// callers can take tickets before either CPU can receive a wake.
    void enable_wait(unsigned cpu) {
        __atomic_fetch_or(&ready, 1u << cpu, __ATOMIC_ACQ_REL);
    }

    void enter() {
        // Link consecutive reservations. Even after wrap an idle CPU cannot
        // read an ancient serving value equal to its newly assigned ticket.
        const unsigned mine = __atomic_fetch_add(&next, 1u, __ATOMIC_ACQ_REL) & mask;
        unsigned owner;
        // Give a running peer a short opportunity to finish before paying
        // for interrupt-controller writes.
        for (unsigned probe=0; probe<32; ++probe) {
            owner = __atomic_load_n(&serving, __ATOMIC_ACQUIRE);
            if ((owner & mask) == mine) return;
        }
        // In particular the secondary may still be in register_hooks with
        // its GIC CPU interface disabled. Keep our original place in line.
        if (__atomic_load_n(&ready, __ATOMIC_ACQUIRE) != 3u) {
            while ((__atomic_load_n(&serving, __ATOMIC_ACQUIRE) & mask) != mine) {}
            return;
        }
        // If release won the race, the failed CAS acquires its publication.
        // There can be no third ticket holder between owner and mine.
        if (!__atomic_compare_exchange_n(&serving, &owner, owner | parked, false,
                                          __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE)) return;
        auto saved = Bell::prepare();
        // The old owner may already have requeued and set the high bit
        // for its own wait before this CPU even observes the handoff.
        // Ownership and delivery are separate. Never clear the bell until
        // this handoff's level has actually arrived, even on a fast grant.
        while ((__atomic_load_n(&serving, __ATOMIC_ACQUIRE) & mask) != mine ||
               !Bell::pending()) Bell::wait();
        Bell::finish(saved);
    }

    void leave() {
        unsigned owner = __atomic_load_n(&serving, __ATOMIC_RELAXED) & mask;
        const unsigned following = (owner + 1) & mask;
        if (__atomic_compare_exchange_n(&serving, &owner, following, false,
                                        __ATOMIC_RELEASE, __ATOMIC_RELAXED)) return;
        // Interrupt injection can deschedule us immediately. Publish first.
        // Decide under the gate whether a real IPI already supplies the
        // required level. No protected state may be touched after release.
        const bool ring = Bell::needs_signal();
        __atomic_store_n(&serving, following, __ATOMIC_RELEASE);
        if (ring) Bell::signal();
    }
};
} // namespace rtos::detail
