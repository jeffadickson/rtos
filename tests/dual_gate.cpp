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
        level[cpu].wait(false);
    }
    static void signal() {
        assert(!level[cpu^1u].exchange(true));
        level[cpu^1u].notify_one();
        ++signals;
    }
    static void finish(unsigned saved) {
        assert(saved==cpu);
        assert(level[cpu].exchange(false));
        ++cleared;
    }
};
using Gate=rtos::detail::DualGate<Bell>;
}

int main() {
    // Race across both 31-bit serving wrap and full reservation wrap.
    Gate gate(0xffffffffu);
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
    assert(value==100002 && registered==signals && signals==cleared);
    assert(!level[0] && !level[1]);
}
