// NXR-SIM-SMP-003. Replace only the interrupt controller and WFI with
// level-triggered host events. Test the actual two-CPU gate implementation.
#include "dual_gate.hpp"
#include <atomic>
#include <cassert>
#include <random>
#include <thread>

namespace {
thread_local unsigned cpu;
std::atomic<bool> level[2]{};
std::atomic<unsigned> registered{}, signals{}, cleared{};
bool force_requeue;
bool force_early_wake;
bool late_delivery, real_ipi;
std::atomic<bool> sender_paused{}, receiver_checked{};

struct Bell {
    static unsigned prepare() {
        const auto seq=++registered;
        registered.notify_all();
        // Hold the first waiter until its previous owner has requeued.
        // That CPU must already have set the parked bit on the new ticket.
        if (force_requeue && seq==1) registered.wait(1);
        return cpu;
    }
    static void wait() {
        if (force_requeue && cpu==1) assert(false && "owned ticket mistaken for peer wait");
        if (late_delivery && !receiver_checked) {
            sender_paused.wait(false);
            return;
        }
        level[cpu].wait(false);
    }
    static bool pending() {
        const bool asserted=level[cpu].load();
        if (late_delivery && !asserted) {
            receiver_checked=true;
            receiver_checked.notify_one();
        }
        return asserted;
    }
    static bool needs_signal() { return !level[cpu^1u].load(); }
    static void signal() {
        if (late_delivery) {
            sender_paused=true;
            sender_paused.notify_one();
            receiver_checked.wait(false);
        }
        assert(!level[cpu^1u].exchange(true));
        level[cpu^1u].notify_one();
        ++signals;
        // Model an immediate host context switch at the interrupt write.
        // The receiver must be able to finish without the sender running.
        if (force_early_wake) level[cpu^1u].wait(true);
    }
    static void finish(unsigned saved) {
        assert(saved==cpu);
        if (real_ipi) {
            assert(level[cpu]);
            return; // Only the real reschedule handler may clear this level.
        }
        assert(level[cpu].exchange(false));
        level[cpu].notify_one();
        ++cleared;
    }
};
using Gate=rtos::detail::DualGate<Bell>;

// The controller can accept an SGI before the scheduler acquires the gate.
// The first selection covers all updates up to that point. A later update
// must generate another notification even if the first EOI is outstanding.
void reschedule_requests() {
    rtos::detail::RescheduleLatch dest[2]{};
    assert(dest[1].request());
    assert(!dest[1].request()); // first handler waiting for the gate
    assert(dest[0].request());
    dest[1].acknowledge();      // under the gate, before selection
    assert(dest[0].pending() && !dest[1].pending());
    assert(dest[1].request());  // after unlock, before interrupt return
    assert(!dest[1].request());
    dest[1].acknowledge();
    dest[0].acknowledge();

    // Independent oracle: the last selection must cover every ready-set
    // change preceding it. Include bursts and acknowledgements with no work.
    unsigned ready[2]{}, selected[2]{};
    std::mt19937 random(0x51a1u);
    for(unsigned i=0;i<50000;++i) {
        const unsigned id=random()&1u;
        if(random()%4) {
            const bool notify=dest[id].request();
            assert(notify==(ready[id]==selected[id]));
            ++ready[id];
        } else {
            dest[id].acknowledge();
            selected[id]=ready[id];
        }
        for(unsigned j=0;j<2;++j)
            assert(dest[j].pending()==(ready[j]!=selected[j]));
    }
}
}

int main() {
    reschedule_requests();
    // register_hooks can contend with the running peer before the second
    // CPU has an interrupt interface. No interrupt may be used in this phase.
    Gate boot;
    boot.enable_wait(0);
    boot.enable_wait(0); // Duplicate publication cannot stand in for CPU 1.
    std::atomic<bool> started{};
    unsigned startup_count=0;
    auto startup=[&](unsigned id) {
        cpu=id;
        if (id) started=true;
        for (unsigned i=0;i<1000;++i) {
            boot.enter();
            ++startup_count;
            std::this_thread::yield();
            boot.leave();
        }
    };
    boot.enter();
    std::thread secondary(startup,1);
    while (!started) std::this_thread::yield();
    boot.leave();
    startup(0);
    secondary.join();
    assert(startup_count==2000 && !registered && !signals);

    // Race across both 31-bit serving wrap and full reservation wrap.
    Gate gate(0xffffffffu);
    gate.enable_wait(1);
    gate.enable_wait(0);
    unsigned value=0;
    force_requeue=true;
    gate.enter();
    std::thread peer([&] {
        cpu=1;
        gate.enter();
        assert(value==1);
        value=2;
        gate.leave();
    });
    registered.wait(0);
    value=1;
    gate.leave();
    gate.enter();
    assert(value==2);
    gate.leave();
    peer.join();
    assert(signals==2 && cleared==2);
    force_requeue=false;

    force_early_wake=true;
    gate.enter();
    std::thread receiver([&] {
        cpu=1;
        gate.enter();
        gate.leave();
    });
    registered.wait(2);
    gate.leave();
    receiver.join();
    force_early_wake=false;

    // Force delivery after ownership is visible. Inject spurious returns
    // from wait until the owner has published and paused before delivery.
    late_delivery=true;
    gate.enter();
    std::thread late([&] {
        cpu=1;
        gate.enter();
        gate.leave();
    });
    registered.wait(3);
    gate.leave();
    late.join();
    assert(receiver_checked && signals==4 && cleared==4);
    late_delivery=false;

    // Simulate a coalesced MSIP. The sender must not write a late duplicate.
    real_ipi=true;
    gate.enter();
    level[1]=true;
    std::thread scheduled([&] {
        cpu=1;
        gate.enter();
        assert(level[cpu].exchange(false));
        gate.leave();
    });
    registered.wait(4);
    gate.leave();
    scheduled.join();
    assert(signals==4 && cleared==4);
    real_ipi=false;

    // Perturb execution on both sides of the protected read/modify/write.
    // The seed reproduces yield choices, not the host thread schedule.
    auto exercise=[&](unsigned id) {
        cpu=id;
        std::mt19937 random(0x53a000u+id);
        for (unsigned i=0; i<50000; ++i) {
            if (random()%7==0) std::this_thread::yield();
            gate.enter();
            unsigned before=value;
            if (random()%13==0) std::this_thread::yield();
            value=before+1;
            gate.leave();
        }
    };
    std::thread other(exercise,1);
    exercise(0);
    other.join();
    assert(value==100002 && registered==signals+1 && signals==cleared);
    assert(!level[0] && !level[1]);
}
