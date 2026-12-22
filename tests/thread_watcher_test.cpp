/** @file
 * @brief Host white-box verification for hardened thread-watcher invariants:
 *   1. Involuntary preemption preserves slice_cycles (no reset loophole).
 *   2. Voluntary yield/sleep/block resets slice_cycles.
 *   3. Peripheral ISR execution cycles are excluded from the interrupted thread.
 *   4. ThreadPool per-handle execution budget quarantine + restart generation bump.
 *   5. Ready-queue starvation event emission (RTOS_STARVATION_TICKS).
 *   6. watchdog::Supervisor pause/resume/unregister, windowed check-in,
 *      hardware pet window, bounded auto-restart, trace + HealthManager hooks.
 *   7. Rich KernelHooks::fatal_report on stack-guard corruption.
 */
#include "kernel.cpp"
#include "rtos_boot.hpp"
#include "rtos_watchdog.hpp"
#include <cassert>

namespace {

static uint32_t g_trace_wdt_hits = 0u;
static uint32_t g_trace_wdt_last_arg = 0u;
static uint32_t g_trace_starve_hits = 0u;
static uint32_t g_trace_starve_slot = UINT32_MAX;
static uint32_t g_budget_faults = 0u;
static uint64_t g_budget_last_used = 0u;
static const rtos::Thread* g_budget_last_thread = nullptr;
static uint32_t g_fatal_legacy_hits = 0u;
static uint32_t g_fatal_report_hits = 0u;
static rtos::FaultReport g_last_report{};

static rtos::Thread g_hi, g_coop, g_hog, g_starved;
static rtos::Stack<1024> g_hi_stk, g_coop_stk, g_hog_stk, g_starved_stk;
static rtos::Mutex g_hog_mtx;

void on_trace(uint64_t, uint16_t id, unsigned, uint32_t arg) {
    if (id == rtos::trace::ev_watchdog_fault) {
        ++g_trace_wdt_hits;
        g_trace_wdt_last_arg = arg;
    } else if (id == rtos::trace::ev_starvation) {
        ++g_trace_starve_hits;
        g_trace_starve_slot = arg;
    }
}

void on_fatal(rtos::Tick, unsigned) { ++g_fatal_legacy_hits; }
void on_fatal_report(const rtos::FaultReport& r) {
    ++g_fatal_report_hits;
    g_last_report = r;
}

void on_budget_fault(const rtos::Thread& t, uint64_t used) {
    ++g_budget_faults;
    g_budget_last_thread = &t;
    g_budget_last_used = used;
}

void test_supervisor_extensions() {
    using namespace rtos;
    struct Ctx {
        uint32_t pets{};
        uint32_t traces{};
        uint16_t last_ev{};
        uint32_t last_arg{};
        uint32_t recoveries{};
        uint8_t last_attempt{};
        bool allow_recovery{true};
        boot::HealthManager* hm{};
    } ctx{};

    boot::BootHandoff handoff{};
    watchdog::CrashRecord crash{};
    boot::HealthManager hm;
    boot::bootloader_prepare_handoff(handoff, boot::BootReason::watchdog, 0x12345678u, 3u);
    assert(hm.initialize(&handoff, &crash));
    ctx.hm = &hm;

    watchdog::Supervisor<4> sup;
    assert(sup.initialize([](void* p) { ++static_cast<Ctx*>(p)->pets; }, &ctx, &crash));
    sup.set_trace_hook([](void* p, uint16_t ev, uint32_t arg) {
        auto* c = static_cast<Ctx*>(p);
        ++c->traces; c->last_ev = ev; c->last_arg = arg;
    }, &ctx);
    sup.set_recovery_hook([](void* p, size_t, const Thread*, uint8_t attempt) {
        auto* c = static_cast<Ctx*>(p);
        ++c->recoveries; c->last_attempt = attempt;
        return c->allow_recovery;
    }, &ctx);
    sup.set_fatal_hook([](void* p, uint32_t code, uint32_t task_id, Tick now, Tick last_ck) {
        auto* c = static_cast<Ctx*>(p);
        c->hm->record_fatal(code, 0u, task_id, now, last_ck);
    }, &ctx);

    // Hardware pet window: suppress pets closer than 10 ticks.
    assert(sup.set_pet_window(10u, 100u));
    assert(sup.evaluate(105u) && ctx.pets == 0u);
    assert(sup.evaluate(110u) && ctx.pets == 1u);
    assert(sup.evaluate(115u) && ctx.pets == 1u);
    assert(sup.evaluate(120u) && ctx.pets == 2u);
    assert(sup.set_pet_window(0u, 120u));

    // Register with invalid window (min >= max) must fail.
    size_t bad = 0u;
    assert(!sup.register_task(bad, 20u, 120u, 20u));

    size_t id_win = 0u, id_aux = 0u;
    Thread dummy{};
    dummy.name = "ctrl";
    assert(sup.register_task(id_win, 50u, 120u, 10u, &dummy, nullptr, 2u));
    assert(sup.register_task(id_aux, 30u, 120u));
    assert(sup.task_name(id_win) == dummy.name);
    assert(sup.task_thread(id_win) == &dummy);
    assert(sup.active_mask() == 0x3u);

    // Pause / resume / unregister.
    assert(sup.pause_task(id_aux));
    assert(sup.paused_mask() == (1u << id_aux));
    assert(sup.evaluate(165u)); // aux skipped even though 165 - 120 > 30
    assert(sup.resume_task(id_aux, 165u));
    assert(sup.paused_mask() == 0u);
    assert(sup.unregister_task(id_aux));
    assert(!sup.unregister_task(id_aux));
    assert(sup.active_mask() == (1u << id_win));

    // Check-in inside valid [10, 50] window succeeds (re-anchor at 135).
    assert(sup.checkin(id_win, 135u));
    assert(sup.evaluate(150u));

    // Early check-in (140 - 135 = 5 < 10) violates window -> triggers recovery #1 (code 3).
    assert(!sup.checkin(id_win, 140u));
    assert(sup.evaluate(141u));
    assert(ctx.recoveries == 1u && ctx.last_attempt == 1u && !sup.tripped());
    assert(sup.restart_count(id_win) == 1u);

    // First timeout (200 - 141 = 59 > 50) -> triggers recovery #2 (max_restarts reached).
    assert(sup.evaluate(200u));
    assert(ctx.recoveries == 2u && ctx.last_attempt == 2u && !sup.tripped());

    // Third violation (260 - 200 = 60 > 50) -> escalates, withholds pet, seals CrashRecord, logs trace + HealthManager.
    const uint32_t pets_before = ctx.pets;
    assert(!sup.evaluate(260u));
    assert(ctx.pets == pets_before);
    assert(sup.tripped() && sup.stalled_task() == id_win && sup.fault_code() == 1u);
    assert(crash.valid() && crash.fault_code == 1u && crash.stalled_task_id == id_win);
    assert(ctx.traces == 1u && ctx.last_ev == trace::ev_watchdog_fault);
    assert((ctx.last_arg >> 16) == 1u && (ctx.last_arg & 0xFFFFu) == id_win);
    assert(handoff.valid() && handoff.last_fault_code == 1u);

    assert(sup.reset_trip(300u));
    assert(!sup.tripped() && sup.restart_count(id_win) == 0u);
    assert(sup.evaluate(310u) && ctx.pets == pets_before + 1u);
}

void test_kernel_watcher() {
    using namespace rtos;
    static ThreadPool<1, 1024> pool;
    assert(pool.reserve());

    auto noop = +[](void*) {};
    assert(create(g_hi, noop, nullptr, 5u, g_hi_stk, "hi"));
    assert(create(g_coop, noop, nullptr, 3u, g_coop_stk, "coop"));
    assert(create(g_hog, noop, nullptr, 2u, g_hog_stk, "hog"));
    assert(create(g_starved, noop, nullptr, 1u, g_starved_stk, "starved"));

    assert(register_hooks({on_trace, on_fatal, on_fatal_report}));
    assert(register_budget_fault_hook(on_budget_fault));

    // IRQ line 7 advances clock by 500 cycles inside ISR; must NOT be charged to interrupted thread.
    assert(register_external_irq(7u, [](void*) {
        port::clock += 500u;
    }, nullptr));

    try { start(1000u, 100u); } catch (port::Switch&) {} // period = 10 cycles/tick
    port::defer_switch = true;

    assert(set_execution_budget(g_hog, 50u));
    assert(set_execution_budget(g_coop, 50u));

    // Initial dispatch selects g_hi (prio 5).
    auto* f = rtos_trap(nullptr, 11u);
    assert(f == g_hi.context);

    // Park g_hi for 20 ticks -> dispatches g_coop (prio 3).
    port::clock += 5u;
    assert(sleep_for(20u));
    f = rtos_trap(g_hi.context, 11u);
    assert(f == g_coop.context);

    // Cooperative task: 40 cycles then voluntary yield x10 (400 total cycles) -> NEVER quarantined.
    for (int i = 0; i < 10; ++i) {
        port::clock += 40u;
        yield();
        f = rtos_trap(g_coop.context, 11u);
        assert(f == g_coop.context);
        assert(g_coop.state == State::ready && g_coop.slice_cycles == 0u);
    }

    // Sleep g_coop for 80 ticks (past starvation check & g_hog quarantine) -> dispatches g_hog (prio 2).
    assert(sleep_for(80u));
    f = rtos_trap(g_coop.context, 11u);
    assert(f == g_hog.context);

    // g_hog acquires mutex before running into trouble.
    assert(g_hog_mtx.lock() == Result::ok);

    // g_hog runs 20 cycles, then gets hit by a 500-cycle ISR (line 7, cause = 23).
    port::clock += 20u;
    f = rtos_trap(g_hog.context, 23u);
    assert(f == g_hog.context);
    assert(g_hog.state == State::ready && g_budget_faults == 0u);
    assert(g_hog.slice_cycles == 20u); // ISR's 500 cycles excluded!

    // g_hog runs 10 more cycles (total 30), then gets preempted involuntarily by g_hi waking at tick 20.
    port::clock += 10u;
    registry().now = 19u;
    g_hi.wake = 20u;
    local().deadline = port::clock;
    f = rtos_trap(g_hog.context, 15u);
    assert(f == g_hi.context);
    assert(g_hog.state == State::ready);
    assert(g_hog.slice_cycles == 30u); // Preserved across involuntary preemption!

    // Starvation check: while g_hi stays running for >= 16 ticks, g_starved triggers ev_starvation.
    const Tick t_start = registry().now;
    for (Tick i = 0; i < 20u; ++i) {
        port::clock = local().deadline;
        f = rtos_trap(g_hi.context, 15u);
        assert(f == g_hi.context);
    }
    assert(registry().now >= t_start + 20u);
    assert(g_trace_starve_hits >= 1u);
    assert(static_cast<int>(g_trace_starve_slot) == registry().index_of(g_hog) ||
           static_cast<int>(g_trace_starve_slot) == registry().index_of(g_starved));

    // Park g_hi -> g_hog resumes with slice_cycles == 30.
    assert(sleep_for(50u));
    f = rtos_trap(g_hi.context, 11u);
    assert(f == g_hog.context);

    // g_hog runs 25 more cycles (30 + 25 = 55 > 50) -> quarantined, mutex abandoned, hook + trace fire!
    port::clock += 25u;
    local().deadline = port::clock;
    f = rtos_trap(g_hog.context, 15u);
    assert(g_hog.state == State::quarantined);
    assert(g_budget_faults == 1u && g_budget_last_thread == &g_hog && g_budget_last_used == 55u);
    assert(g_trace_wdt_hits >= 1u);
    assert((g_trace_wdt_last_arg >> 24) == static_cast<uint32_t>(FaultKind::budget_overrun));
    assert(static_cast<int>(g_trace_wdt_last_arg & 0x00FFFFFFu) == registry().index_of(g_hog));
    assert(g_hog_mtx.snapshot().owner_dead);

    // g_starved now runs (prio 1). Spawn a ThreadPool job at prio 4 and verify set_execution_budget().
    assert(f == g_starved.context);
    decltype(pool)::Handle jh{};
    assert(pool.spawn(jh, noop, nullptr, 4u, "pjob") == Result::ok);
    assert(pool.set_execution_budget(jh, 40u) == Result::ok);
    f = rtos_trap(g_starved.context, 11u);
    auto* jt = local().current;
    assert(jt && jt->pool == &pool);
    port::clock += 45u;
    local().deadline = port::clock;
    f = rtos_trap(jt->context, 15u);
    assert(jt->state == State::quarantined && g_budget_faults == 2u);
    const uint32_t prev_gen = jh.generation;
    assert(pool.restart(jh, noop, nullptr, 4u, "pjob2") == Result::ok);
    assert(jh.generation == prev_gen + 1u);

    // Corrupt stack guard of current thread and confirm FaultReport details.
    auto* cur = local().current;
    const int expected_slot = registry().index_of(*cur);
    reinterpret_cast<uint32_t*>(cur->stack_begin)[0] ^= 0x1u;
    bool halted = false;
    try {
        (void)rtos_trap(cur->context, 15u);
    } catch (port::Halt&) {
        halted = true;
    }
    assert(halted);
    assert(g_fatal_legacy_hits == 1u && g_fatal_report_hits == 1u);
    assert(g_last_report.kind == FaultKind::stack_guard);
    assert(static_cast<int>(g_last_report.thread_slot) == expected_slot);
    assert(g_last_report.thread_name == cur->name);
}

} // namespace

int main() {
    test_supervisor_extensions();
    test_kernel_watcher();
    return 0;
}
