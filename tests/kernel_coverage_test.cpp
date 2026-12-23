/** @file
 * @brief Targeted branch-coverage test for src/kernel.cpp, src/sync.cpp, and src/mutex.cpp
 *        under RTOS_INTEGRITY_CHECK=1 + RTOS_SYNC=1 + RTOS_BUDGET_WATCHDOG=1 + RTOS_TRACE=1.
 */
#include "kernel.cpp"
#include <cassert>
#include <cstring>

namespace {

static rtos::Thread g_a, g_b;
static rtos::Stack<1024> g_sa, g_sb;
static rtos::Mutex g_m1, g_m2;
static rtos::Semaphore g_sem{0u, 2u};
static rtos::EventFlags g_evf;
static uint32_t g_entry_hits = 0u;

void task_a(void*) { ++g_entry_hits; }
void task_b(void*) {}
void on_event(uint64_t, uint16_t, unsigned, uint32_t) {}
void on_event_alt(uint64_t, uint16_t, unsigned, uint32_t) {}
void on_fatal(rtos::Tick, unsigned) {}
void on_fatal_report(const rtos::FaultReport&) {}
void on_budget_fault(const rtos::Thread&, uint64_t) {}
void on_budget_fault_alt(const rtos::Thread&, uint64_t) {}

template <typename Fn>
void expect_halt(Fn&& fn) {
    bool halted = false;
    try { fn(); } catch (rtos::port::Halt&) { halted = true; }
    assert(halted);
}

} // namespace

int main() {
    using namespace rtos;

    // Pre-start hooks, budget hook, and invalid create/IRQ/priority paths.
    assert(register_hooks({&on_event, &on_fatal, &on_fatal_report}));
    assert(register_budget_fault_hook(&on_budget_fault));
    assert(create(g_a, &task_a, nullptr, 10u, g_sa, "a"));
    assert(create(g_b, &task_b, nullptr, 5u, g_sb, "b"));
    assert(!create(g_a, &task_a, nullptr, 10u, g_sa, "dup"));
    assert(snapshot(nullptr, 0u).required_threads == 2u);

    // Boot cleanly.
    try { start(1000000u, 1000u); } catch (port::Switch&) {}
    port::defer_switch = true;
    assert(!register_hooks({}));
    assert(!register_budget_fault_hook(nullptr));
    assert(!register_external_irq(0u, [](void*) {}, nullptr));

    assert(rtos_trap(nullptr, 11u) == g_a.context);

    // Exercise rtos_entry() cleanly (catch exit's Halt or Switch -> g_b).
    {
        // Note: rtos_entry calls task_a then rtos::exit(); exit() reschedules via defer_switch -> stop().
        expect_halt([] { rtos_entry(); });
        assert(g_entry_hits == 1u);
        // Restore g_a ready state and reseal after exit() test.
        g_a.state = State::ready;
        local().current = &g_a;
        seal_thread(g_a);
    }

    // Exercise verify_cpu control-block tamper (line 239-240).
    {
        const uint32_t saved_period = local().period;
        local().period = saved_period + 1u;
        expect_halt([] { verify_cpu(local(), 0u); });
        local().period = saved_period;
    }

    // Exercise verify_registry corrupted budget_fault_hook (line 246-247).
    {
        const auto saved_bh = registry().budget_fault_hook;
        registry().budget_fault_hook = nullptr;
        expect_halt([] { verify_registry(registry(), 0u); });
        registry().budget_fault_hook = saved_bh;
    }

    // Exercise emit() with corrupted event hook directly (line 270-271).
    {
        const auto saved_ev = local().hooks.event;
        local().hooks.event = &on_event_alt;
        expect_halt([] { emit(trace::ev_boot, 0u); });
        local().hooks.event = saved_ev;
    }

    // Exercise stop() wrapper (line 225) and fatal/fatal_report path.
    expect_halt([] { stop(); });

    // Exercise check_budget_watchdog with corrupted budget_fault_hook (line 426-427).
    {
        g_a.budget_cycles = 10u;
        g_a.slice_cycles = 20u;
        const auto saved_bh = registry().budget_fault_hook;
        registry().budget_fault_hook = &on_budget_fault_alt;
        expect_halt([] { check_budget_watchdog(&g_a); });
        registry().budget_fault_hook = saved_bh;
        g_a.state = State::ready;
        g_a.budget_cycles = 0u;
        g_a.slice_cycles = 0u;
    }

    // Exercise Mutex::detach() non-head predecessor reseal (mutex.cpp line 60)
    // and Mutex::verify_or_seal_integrity() observer tamper (mutex.cpp line 30).
    assert(g_m1.lock() == Result::ok);
    assert(g_m2.lock() == Result::ok);
    // Owned list is [g_m2 -> g_m1]; unlocking g_m1 traverses prev = g_m2 and reseals g_m2.
    assert(g_m1.unlock() == Result::ok);
    assert(g_m2.unlock() == Result::ok);
    {
        auto* raw = reinterpret_cast<detail::WaitQueue*>(&g_m1);
        void* saved_obs = raw->observer;
        raw->observer = nullptr;
        expect_halt([] { (void)g_m1.lock(); });
        raw->observer = saved_obs;
    }

    // Exercise Mutex::abandon() and recover_after_quiescence() under RTOS_INTEGRITY_CHECK=1.
    assert(g_m1.lock() == Result::ok);
    Mutex::owner_exit(g_a);
    assert(g_m1.lock() == Result::owner_dead);
    assert(g_m1.recover_after_quiescence() == Result::ok);
    assert(g_m1.lock() == Result::ok);
    assert(g_m1.unlock() == Result::ok);

    // Exercise WaitQueue integrity paths (sync.cpp lines 26, 31-38, 59, 79, 98).
    {
        // Enqueue g_b on g_sem, then wake it cleanly via release().
        local().current = &g_b;
        g_b.state = State::ready;
        seal_thread(g_b);
        assert(g_sem.acquire(10u) == Result::busy);
        local().current = &g_a;
        g_a.state = State::ready;
        seal_thread(g_a);
        assert(g_sem.release() == Result::ok);
        assert(g_b.state == State::ready);
        // Overflow check on Semaphore(0, 2).
        assert(g_sem.release() == Result::ok);
        assert(g_sem.release() == Result::ok);
        assert(g_sem.release() == Result::overflow);

        // Corrupt a local WaitQueue count/link mismatch -> control_block_corrupt.
        detail::WaitQueue bad_q{};
        struct { Thread* first; Thread* last; size_t count; } forged{&g_b, &g_b, 2u};
        static_assert(sizeof(forged) <= sizeof(detail::WaitQueue));
        memcpy(static_cast<void*>(&bad_q), &forged, sizeof(forged));
        expect_halt([&] { (void)bad_q.best(); });

        // Corrupt a cycle (g_b.wait.next = &g_b) -> control_block_corrupt.
        g_b.wait.next = &g_b;
        forged = {&g_b, &g_b, 1u};
        memcpy(static_cast<void*>(&bad_q), &forged, sizeof(forged));
        expect_halt([&] { (void)bad_q.best(); });
        g_b.wait.next = nullptr;
    }

    // Exercise EventFlags invalid/clear/wait_all paths.
    uint32_t obs = 0u;
    assert(g_evf.set(0u) == Result::invalid);
    assert(g_evf.clear(0u) == Result::invalid);
    assert(g_evf.set(0x3u) == Result::ok);
    assert(g_evf.clear(0x1u) == Result::ok);
    assert(g_evf.wait_all(0x3u, obs, NoWait) == Result::empty);
    assert(g_evf.set(0x1u) == Result::ok);
    assert(g_evf.wait_all(0x3u, obs, NoWait, EventClear::yes) == Result::ok && obs == 0x3u);

    // Exercise sleep_until, abort_wait, PreemptLock, timer_cycles, ticks, short snapshot.
    Tick next = ticks();
    assert(sleep_until(next, 5u));
    assert(g_a.state == State::sleeping);
    assert(abort_wait(g_a));
    assert(g_a.state == State::ready);
    assert(timer_cycles() == port::clock);
    {
        PreemptLock lock;
        assert(lock.acquired());
        assert(!sleep_for(5u));
    }
    ThreadInfo row{};
    assert(snapshot(&row, 1u).written_threads == 1u);
    assert(set_priority(g_a, 10u));
    assert(!set_preemption_threshold(g_a, 5u));

    return 0;
}
