// White-box fixture for the interrupt ordering that is difficult to force in QEMU.
#include "kernel.cpp"
#include <cassert>

int main() {
    using namespace rtos;
    static Thread t;
    static Stack<1024> stack;
    static unsigned events, fatal, observed;
    assert(!create(t, nullptr, nullptr, 1, stack));
    assert(create(t, [](void*){}, nullptr, 1, stack));
    assert(register_hooks({[](uint64_t, uint16_t id, unsigned, uint32_t){events |= 1u << id;},
                           [](Tick, unsigned){++fatal;}}));
    assert(register_external_irq(7, [](void*) {
        observed = ticks();
        assert(t.state == State::ready && t.wait.result == Result::timeout);
        assert(notify_from_isr(t, 42) == Result::ok);
    }, nullptr));
    try { start(1000, 100); } catch (port::Switch&) {}
    assert(port::enabled == 128 && port::compare == 10);
    assert(!register_hooks({}) && !register_external_irq(1, [](void*){}, nullptr));
    assert(rtos_trap(nullptr,11) == t.context);
    assert(!abort_wait(t));
    assert(set_execution_budget(t, 0));
    try { sleep_for(2); } catch (port::Switch&) {}
    auto* idle_frame = rtos_trap(t.context,11);
    assert(t.state == State::sleeping && idle_frame != t.context);
    try { abort_wait(t); } catch (port::Switch&) {}
    assert(t.state == State::ready && t.wait.result == Result::cancelled);
    assert(rtos_trap(idle_frame,11) == t.context);

    uint32_t value{};
    try { wait_notification(value, 12); } catch (port::Switch&) {}
    assert(rtos_trap(t.context,11) == idle_frame);
    const unsigned before = port::arms;
    try { idle(nullptr); } catch (port::Idle&) {}
    assert(port::arms == before + 1 && port::compare == 100);
    // Delivery delayed beyond the original timeout. Notification must be fresh.
    port::clock = 125;
    assert(rtos_trap(idle_frame,23) == t.context);
    assert(observed == 12 && port::compare == 130);
    assert(wait_notification(value) == Result::ok && value == 42);
    assert(events & (1u << trace::ev_dispatch));
    assert(events & (1u << trace::ev_irq_enter));
    assert(events & (1u << trace::ev_irq_exit));
    port::clock = 130;
    assert(rtos_trap(t.context,15) == t.context && ticks() == 13);
    ThreadInfo rows[2]{};
    assert(snapshot(rows,2).written_threads == 2 && rows[0].current);
    StackUsage usage{};
    assert(stack_usage(t, usage, 128) && usage.inspected_bytes == 128);
    stack.words[3] ^= 1;
    try { rtos_trap(t.context,15); } catch (port::Halt&) {}
    assert(fatal == 1);
}
