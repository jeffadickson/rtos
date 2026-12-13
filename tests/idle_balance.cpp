// NXR-SIM-IDLE-002/003. Exercise the kernel's real ready set without a port.
#include "scheduler.hpp"
#include <cassert>
#include <random>

using namespace rtos;
using detail::Scheduler;

// The mobile winner is uniquely highest. Independently enumerate assignments
// for the remaining slots, including blocked and already reserved contexts.
static void placements() {
    std::mt19937 rng(0xa11d1eu);
    for (unsigned trial=0;trial<16384;++trial) {
        Scheduler s{};
        Thread t[5]{};
        const unsigned cpu=rng()%2;
        auto& winner=t[0];
        winner.state=State::ready;
        winner.effective_priority=9;
        winner.affinity=rng()%2 ? 3 : 1u<<cpu;
        winner.preempt_depth=rng()%5==0;
        assert(s.add(winner));
        bool alternative=false;
        Thread* pinned=nullptr;
        for (unsigned i=1;i<5;++i) {
            auto& a=t[i];
            a.state=rng()%4 ? State::ready : State::blocked;
            a.affinity=1+rng()%3;
            a.dispatched=rng()%5==0;
            a.effective_priority=rng()%8;
            assert(s.add(a));
            if (a.state!=State::ready || a.dispatched) continue;
            if (a.affinity!=(1u<<cpu)) alternative=true;
            else if (!pinned || a.effective_priority>pinned->effective_priority) pinned=&a;
        }
        const bool move=winner.affinity==3 && !winner.preempt_depth && pinned && !alternative;
        assert(s.balance_idle(nullptr,cpu)==nullptr);
        assert(s.balance_idle(&winner,cpu)==(move ? pinned : &winner));
        winner.dispatched=true;
        assert(s.balance_idle(&winner,cpu)==&winner);
    }
}

// Simultaneous observations from two CPUs share logical time. Crossing wrap
// must produce exactly one event until dispatch or withdrawal resets the wait.
static void waits() {
    Scheduler s{};
    Thread running{},waiting{};
    running.state=waiting.state=State::ready;
    running.dispatched=true;
    assert(s.add(running) && s.add(waiting));
    unsigned alerts=0;
    auto sample=[&](const Thread* selected=nullptr) {
        s.observe_waits(selected,[&](unsigned slot) { assert(slot==1); ++alerts; });
    };
    s.now=UINT32_MAX-7;
    sample();
    s.now+=RTOS_STARVATION_TICKS-1;
    sample(); sample();
    assert(alerts==0);
    ++s.now;
    sample(); sample();
    assert(alerts==1);
    sample(&waiting);
    sample();
    s.now+=RTOS_STARVATION_TICKS+1;
    sample();
    assert(alerts==2);
    waiting.state=State::blocked;
    sample();
    waiting.state=State::ready;
    sample();
    s.now+=RTOS_STARVATION_TICKS;
    sample();
    assert(alerts==3);
}

int main() {
    placements();
    waits();
}
