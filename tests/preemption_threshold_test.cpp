/** @file
 * @brief Host white-box verification for ThreadX-style Preemption-Threshold scheduling.
 */
#include "kernel.cpp"
#include <cassert>

namespace {

static rtos::Thread t_peer, t_mid, t_med, t_hi;
static rtos::Stack<1024> s_peer, s_mid, s_med, s_hi;
static uint32_t g_thresh_events = 0u;
static uint32_t g_last_thresh_arg = 0u;

void on_event(uint64_t, uint16_t id, unsigned, uint32_t arg) {
    if (id == rtos::trace::ev_preempt_threshold) {
        ++g_thresh_events;
        g_last_thresh_arg = arg;
    }
}

void dummy(void*) {}

} // namespace

int main() {
    using namespace rtos;
    assert(register_hooks({&on_event, nullptr, nullptr}));
    assert(create(t_mid, dummy, nullptr, 5u, s_mid, "mid"));
    assert(create(t_peer, dummy, nullptr, 5u, s_peer, "peer"));
    assert(create(t_med, dummy, nullptr, 8u, s_med, "med"));
    assert(create(t_hi, dummy, nullptr, 12u, s_hi, "hi"));

    // Boot scheduler cleanly so idle_thread and its stack guard are initialized.
    port::clock = 0u;
    try { start(1000000u, 1000u); } catch (port::Switch&) {}
    port::defer_switch = true;
    registry().now = 0u;
    local().deadline = 1000u;
    t_mid.state = State::ready;
    t_peer.state = State::ready;
    t_med.state = State::sleeping;
    t_med.wake = 5u;
    t_hi.state = State::sleeping;
    t_hi.wake = 10u;
    assert(rtos_trap(nullptr, 11u) == t_mid.context);

    // 1. Default threshold equals base priority.
    assert(preemption_threshold(t_mid) == 5u);
    // Reject threshold lower than base priority.
    assert(!set_preemption_threshold(t_mid, 4u));
    // Reject unregistered thread.
    Thread rogue{};
    assert(!set_preemption_threshold(rogue, 10u));

    // 2. Normal RR rotates t_mid -> t_peer on tick when threshold == priority.
    port::clock = 1000u;
    uint32_t* f = rtos_trap(t_mid.context, 15u);
    assert(f == t_peer.context);
    // Rotate back to t_mid via explicit yield.
    yield();
    f = rtos_trap(t_peer.context, 11u);
    assert(f == t_mid.context);

    // 3. Raise t_mid threshold to 10 via RAII guard (blocks t_peer AND t_med prio 8).
    uint8_t old_t = 0u;
    assert(set_preemption_threshold(10u, &old_t));
    assert(old_t == 5u && preemption_threshold(t_mid) == 10u);
    assert(g_thresh_events >= 1u && (g_last_thresh_arg & 0xFFu) == 10u);

    // Snapshot reports preemption_threshold accurately.
    ThreadInfo rows[5]{};
    const auto info = snapshot(rows, 5u);
    assert(info.written_threads >= 4u);
    bool found_mid = false;
    for (size_t i = 0; i < info.written_threads; ++i) {
        if (rows[i].id == &t_mid) {
            assert(rows[i].priority == 5u && rows[i].preemption_threshold == 10u);
            found_mid = true;
        }
    }
    assert(found_mid);

    // Tick while t_peer is ready: time-slicing is disabled under raised threshold.
    port::clock = 2000u;
    local().deadline = 2000u;
    f = rtos_trap(t_mid.context, 15u);
    assert(f == t_mid.context);

    // Wake t_med (prio 8 <= threshold 10): MUST NOT preempt t_mid!
    registry().now = 4u;
    port::clock = 5000u;
    local().deadline = 5000u;
    f = rtos_trap(t_mid.context, 15u);
    assert(t_med.state == State::ready);
    assert(f == t_mid.context);

    // Wake t_hi (prio 12 > threshold 10): MUST preempt t_mid immediately!
    registry().now = 9u;
    port::clock = 10000u;
    local().deadline = 10000u;
    f = rtos_trap(t_mid.context, 15u);
    assert(t_hi.state == State::ready);
    assert(f == t_hi.context);

    // Park t_hi -> t_med (prio 8) is highest ready, runs; park t_med -> t_mid resumes ahead of t_peer!
    assert(sleep_for(50u));
    f = rtos_trap(t_hi.context, 11u);
    assert(f == t_med.context);
    assert(sleep_for(50u));
    f = rtos_trap(t_med.context, 11u);
    assert(f == t_mid.context);

    // 4. Explicit yield() ignores threshold and lets t_peer run.
    yield();
    f = rtos_trap(t_mid.context, 11u);
    assert(f == t_peer.context);
    yield();
    f = rtos_trap(t_peer.context, 11u);
    assert(f == t_mid.context);

    // 5. set_priority() on default-threshold thread tracks downward; raised threshold stays put.
    try { assert(set_priority(t_peer, 2u)); } catch (port::Switch&) {}
    assert(preemption_threshold(t_peer) == 2u);
    try { assert(set_priority(t_mid, 3u)); } catch (port::Switch&) {}
    assert(preemption_threshold(t_mid) == 10u);
    try { assert(set_priority(t_mid, 14u)); } catch (port::Switch&) {}
    assert(preemption_threshold(t_mid) == 14u);

    // Lowering threshold on t_mid back to 14 (no pending higher) succeeds; guard test on t_med:
    local().current = &t_med;
    t_med.state = State::ready;
    t_med.wake = 0u;
    t_med.priority = 8u;
    t_med.preemption_threshold = 8u;
    {
        PreemptionThresholdGuard guard(15u);
        assert(guard.active() && guard.previous() == 8u);
        assert(preemption_threshold(t_med) == 15u);
    }
    assert(preemption_threshold(t_med) == 8u);

    return 0;
}
