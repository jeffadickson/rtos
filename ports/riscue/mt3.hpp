#pragma once
// RISCue MT3 experimental single-hart dispatch. The normal scheduler owns
// readiness, waits and priority donation. Only bank zero writes these CSRs.
#include "scheduler.hpp"

namespace rtos::port {
/// Index by the immutable registry slot. The corresponding bank is slot+1.
/// Priority zero is legal, so an explicit valid bit distinguishes first use.
inline constinit uint16_t published_priorities[RTOS_MAX_THREADS]{};

/// Last complete eligible set. Only the fixed, synchronization-free
/// profile reuses it, and only on an explicit yield from a ready task.
inline constinit uint32_t mt3_ready{};

/// Freeze one hardware choice and validate its bank before indexing the registry.
inline Thread* mt3_select(detail::Scheduler& tasks, uint32_t ready, bool rotate) {
    // MT4 wires the retained ready set directly to the MT3 comparator.
    const uint32_t command=(RTOS_MT4 ? 0u : ready) | (rotate ? 0x80000000u : 0u);
    uint32_t bank;
    asm volatile("csrw 0x7c8,%1\ncsrr %0,0x7c9" : "=r"(bank) : "r"(command) : "memory");
    if (!ready && bank==RTOS_MT2_BANKS) return nullptr;
    if (!bank || bank>tasks.count || !(ready & (uint32_t{1}<<(bank-1)))) halt();
    return tasks.threads[bank-1];
}

/// Snapshot the eligible set after handling timers and IPC. Update changed
/// effective priorities first. A single retired dispatch command freezes the
/// result until ordinary mret. Fast interrupts preserve that transaction.
inline Thread* mt3_dispatch(detail::Scheduler& tasks, Thread* current, bool rotate) {
    bool locked=false;
#if RTOS_SYNC
    locked=current && current->preempt_depth && current->state==State::ready;
#endif
    uint32_t ready=0;
    for (unsigned i=0;i<tasks.count;++i) {
        auto& t=*tasks.threads[i];
        if (t.state!=State::ready || (locked && &t!=current)) continue;
        ready|=uint32_t{1}<<i;
        const uint32_t priority=detail::Scheduler::priority(t);
        if (published_priorities[i]!=(priority+1)) {
            const uint32_t descriptor=(priority<<5)|i;
            asm volatile("csrw 0x7c7,%0" :: "r"(descriptor) : "memory");
            published_priorities[i]=static_cast<uint16_t>(priority+1);
        }
    }
#if !RTOS_SYNC && !RTOS_TICKLESS && !RTOS_BUDGET_WATCHDOG
    mt3_ready=ready;
#endif
    return mt3_select(tasks,ready,rotate && !locked);
}
} // namespace rtos::port
