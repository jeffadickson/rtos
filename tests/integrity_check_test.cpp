/** @file
 * @brief Host white-box verification for RTOS_INTEGRITY_CHECK:
 *   1. Clean normal execution (create, start, dispatch, ISR, priority/threshold,
 *      Mutex, FixedPool, Queue, BudgetWatchdog) produces zero false positives.
 *   2. Corrupted Thread::entry -> FaultKind::pointer_corrupt + ev_integrity_fault.
 *   3. Corrupted Thread::priority -> FaultKind::control_block_corrupt.
 *   4. Corrupted Thread::preemption_threshold -> FaultKind::control_block_corrupt.
 *   5. Corrupted Thread::context (out-of-bounds) -> FaultKind::control_block_corrupt.
 *   6. Corrupted local().irq[line].handler -> FaultKind::pointer_corrupt (never called).
 *   7. Corrupted local().hooks.event -> FaultKind::pointer_corrupt (never called).
 *   8. Corrupted local().hooks.fatal_report -> skipped safely, halts cleanly.
 *   9. Corrupted Registry thread slot -> FaultKind::control_block_corrupt.
 *  10. Corrupted Mutex (metadata + on_change), FixedPool, and Queue metadata -> faults.
 */
#include "kernel.cpp"
#include "rtos_pool.hpp"
#include "rtos_queue.hpp"
#include "rtos_timers.hpp"
#include "rtos_workqueue.hpp"
#include <cassert>

namespace {

static rtos::Thread g_a, g_b;
static rtos::Stack<1024> g_sa, g_sb;
static rtos::Mutex g_mtx;
static rtos::Semaphore g_sem{0u, 2u};
static rtos::EventFlags g_evf{};
static rtos::FixedPool<16, 4> g_pool;
static rtos::Queue<uint32_t, 4> g_queue;
static rtos::WorkQueue<4> g_wq;
static rtos::TimerTable<4> g_timers;
static uint32_t g_aux_hits = 0u;

static uint32_t g_integrity_events = 0u;
static uint32_t g_last_event_arg = 0u;
static uint32_t g_fatal_reports = 0u;
static rtos::FaultReport g_last_report{};
static uint32_t g_irq_hits = 0u;
static uint32_t g_bad_fn_hits = 0u;
static uint32_t g_bad_fatal_hits = 0u;

void task_noop(void*) {}
void bad_entry(void*) { ++g_bad_fn_hits; }
void bad_irq(void*) { ++g_bad_fn_hits; }
void bad_event(uint64_t, uint16_t, unsigned, uint32_t) { ++g_bad_fn_hits; }
void bad_fatal_report(const rtos::FaultReport&) { ++g_bad_fatal_hits; }

void on_event(uint64_t, uint16_t id, unsigned, uint32_t arg) {
    if (id == rtos::trace::ev_integrity_fault) {
        ++g_integrity_events;
        g_last_event_arg = arg;
    }
}

void on_fatal_report(const rtos::FaultReport& r) {
    ++g_fatal_reports;
    g_last_report = r;
}

void on_irq(void*) { ++g_irq_hits; }

template <typename Fn>
bool expect_halt(Fn&& fn, rtos::FaultKind expected, bool expect_report = true) {
    const uint32_t prev_reports = g_fatal_reports;
    const uint32_t prev_events = g_integrity_events;
    bool halted = false;
    try {
        fn();
    } catch (rtos::port::Halt&) {
        halted = true;
    }
    if (!halted) return false;
    if (expect_report) {
        if (g_fatal_reports != prev_reports + 1u) return false;
        if (g_last_report.kind != expected) return false;
        if (g_integrity_events != prev_events + 1u) return false;
        if ((g_last_event_arg >> 24) != static_cast<uint32_t>(expected)) return false;
    }
    return true;
}

} // namespace

int main() {
    using namespace rtos;

    // 1. Clean baseline: hooks, IRQ, threads, priority/threshold, Mutex, Pool, Queue.
    assert(register_hooks({&on_event, nullptr, &on_fatal_report}));
    assert(register_external_irq(2u, &on_irq, nullptr, 1u));
    assert(create(g_a, &task_noop, nullptr, 10u, g_sa, "a"));
    assert(create(g_b, &task_noop, nullptr, 5u, g_sb, "b"));

    port::clock = 0x1234u;
    try { start(1000000u, 1000u); } catch (port::Switch&) {}
    port::defer_switch = true;

    // Initial dispatch chooses g_a.
    uint32_t* f = rtos_trap(nullptr, 11u);
    assert(f == g_a.context);

    // Invoke real IRQ line 2 (NVIC cause = 18).
    f = rtos_trap(g_a.context, 18u);
    assert(g_irq_hits == 1u && f == g_a.context);

    // Priority and preemption threshold updates reseal cleanly.
    assert(set_priority(g_a, 12u));
    assert(set_preemption_threshold(g_a, 14u));
    assert(set_preemption_threshold(g_a, 12u));

    // Normal Mutex, FixedPool, and Queue operations pass integrity verification.
    assert(g_mtx.lock() == Result::ok);
    assert(g_mtx.unlock() == Result::ok);
    void* blk = nullptr;
    assert(g_pool.allocate(blk) == Result::ok && blk != nullptr);
    assert(g_pool.release(blk) == Result::ok);
    assert(g_queue.send(42u) == Result::ok);
    uint32_t out = 0u;
    assert(g_queue.receive(out) == Result::ok && out == 42u);
    assert(g_integrity_events == 0u && g_fatal_reports == 0u);

    // 2. Corrupted Thread::entry -> pointer_corrupt (never executed).
    {
        const auto saved = g_a.entry;
        g_a.entry = &bad_entry;
        assert(expect_halt([] { (void)rtos_trap(g_a.context, 15u); }, FaultKind::pointer_corrupt));
        g_a.entry = saved;
    }

    // 3. Corrupted Thread::priority -> control_block_corrupt.
    {
        const auto saved = g_a.priority;
        g_a.priority = 200u;
        assert(expect_halt([] { (void)rtos_trap(g_a.context, 15u); }, FaultKind::control_block_corrupt));
        g_a.priority = saved;
    }

    // 4. Corrupted Thread::preemption_threshold -> control_block_corrupt.
    {
        const auto saved = g_a.preemption_threshold;
        g_a.preemption_threshold = 250u;
        assert(expect_halt([] { (void)rtos_trap(g_a.context, 15u); }, FaultKind::control_block_corrupt));
        g_a.preemption_threshold = saved;
    }

    // 5. Corrupted Thread::context (out-of-bounds) -> control_block_corrupt.
    {
        auto* saved = g_a.context;
        g_a.context = reinterpret_cast<uint32_t*>(g_a.stack_begin + g_a.stack_bytes + 64u);
        assert(expect_halt([saved] { (void)rtos_trap(saved, 15u); }, FaultKind::control_block_corrupt));
        g_a.context = saved;
    }

    // 6. Corrupted IRQ handler pointer -> pointer_corrupt (never called).
    {
        const auto saved = local().irq[2].handler;
        local().irq[2].handler = &bad_irq;
        assert(expect_halt([] { (void)rtos_trap(g_a.context, 18u); }, FaultKind::pointer_corrupt));
        local().irq[2].handler = saved;
    }

    // 7. Corrupted hooks.event pointer -> pointer_corrupt (never called).
    {
        const auto saved = local().hooks.event;
        local().hooks.event = &bad_event;
        assert(expect_halt([] { (void)rtos_trap(g_a.context, 15u); }, FaultKind::pointer_corrupt, false));
        local().hooks.event = saved;
    }

    // 8. Corrupted hooks.fatal_report pointer -> skipped safely without calling it.
    {
        const auto saved = local().hooks.fatal_report;
        local().hooks.fatal_report = &bad_fatal_report;
        assert(expect_halt([] { stop(FaultKind::kernel_invariant); }, FaultKind::kernel_invariant, false));
        assert(g_bad_fatal_hits == 0u);
        local().hooks.fatal_report = saved;
    }

    // 9. Corrupted Registry thread slot -> control_block_corrupt.
    {
        auto* saved = registry().threads[0];
        registry().threads[0] = &g_b;
        assert(expect_halt([] { (void)rtos_trap(g_a.context, 15u); }, FaultKind::control_block_corrupt));
        registry().threads[0] = saved;
    }

    // 10. Corrupted Mutex, FixedPool, and Queue metadata -> faults.
    {
        auto* raw = reinterpret_cast<uint8_t*>(&g_mtx);
        // Flip the final byte (inside integrity_tag_).
        raw[sizeof(g_mtx) - 1u] ^= 0xFFu;
        assert(expect_halt([] { (void)g_mtx.lock(); }, FaultKind::control_block_corrupt));
        raw[sizeof(g_mtx) - 1u] ^= 0xFFu;

        // Corrupt Mutex callback pointer inside its embedded WaitQueue.
        auto& wq = *reinterpret_cast<detail::WaitQueue*>(raw);
        const auto saved_cb = wq.on_change;
        wq.on_change = nullptr;
        assert(expect_halt([] { (void)g_mtx.lock(); }, FaultKind::pointer_corrupt));
        wq.on_change = saved_cb;

        // Corrupt FixedPool integrity tag (account for trailing padding on LP64).
        auto* praw = reinterpret_cast<uint8_t*>(&g_pool);
        const size_t p_off = sizeof(g_pool) - (sizeof(void*) == 8 ? 8u : 4u);
        praw[p_off] ^= 0xFFu;
        assert(expect_halt([&] { void* p = nullptr; (void)g_pool.allocate(p); }, FaultKind::control_block_corrupt));
        praw[p_off] ^= 0xFFu;

        // Corrupt Queue integrity tag (account for trailing padding on LP64).
        auto* qraw = reinterpret_cast<uint8_t*>(&g_queue);
        const size_t q_off = sizeof(g_queue) - (sizeof(void*) == 8 ? 8u : 4u);
        qraw[q_off] ^= 0xFFu;
        assert(expect_halt([] { (void)g_queue.send(99u); }, FaultKind::control_block_corrupt));
        qraw[q_off] ^= 0xFFu;
    }

    // 11. Saved return address and GPR frame integrity tags on suspended thread g_b.
    {
        local().handling_interrupt = false;
        assert(set_priority(g_a, 1u));
        g_b.context[32] ^= 4u;
        assert(expect_halt([] { (void)rtos_trap(g_a.context, 15u); }, FaultKind::pointer_corrupt));
        g_b.context[32] ^= 4u;
        g_b.context[5] ^= 1u;
        assert(expect_halt([] { (void)rtos_trap(g_a.context, 15u); }, FaultKind::control_block_corrupt));
        g_b.context[5] ^= 1u;
        local().handling_interrupt = false;
        assert(set_priority(g_a, 12u));
    }

    // 12. Keyed per-thread stack guard words (distinct from legacy constant and across threads).
    {
        assert(g_sa.words[0] != 0x51accedeu);
        assert(g_sa.words[0] != g_sb.words[0]);
        const uint32_t prev_reports = g_fatal_reports;
        g_sa.words[0] ^= 1u;
        assert(expect_halt([] { (void)rtos_trap(g_a.context, 15u); }, FaultKind::stack_guard, false));
        assert(g_fatal_reports == prev_reports + 1u && g_last_report.kind == FaultKind::stack_guard);
        g_sa.words[0] ^= 1u;
        local().handling_interrupt = false;
    }

    // 13. Semaphore, EventFlags, and WaitQueue backpointer integrity verification.
    {
        assert(g_sem.release() == Result::ok);
        auto* sraw = reinterpret_cast<uint8_t*>(&g_sem);
        sraw[sizeof(g_sem) - 1u] ^= 0xFFu;
        assert(expect_halt([] { (void)g_sem.release(); }, FaultKind::control_block_corrupt));
        sraw[sizeof(g_sem) - 1u] ^= 0xFFu;
        assert(g_sem.acquire() == Result::ok);

        assert(g_evf.set(0x01u) == Result::ok);
        auto* eraw = reinterpret_cast<uint8_t*>(&g_evf);
        eraw[sizeof(g_evf) - 1u] ^= 0xFFu;
        assert(expect_halt([] { (void)g_evf.set(0x02u); }, FaultKind::control_block_corrupt));
        eraw[sizeof(g_evf) - 1u] ^= 0xFFu;

        // Enroll g_b on g_sem, corrupt wait.queue backpointer, verify release() catches it.
        local().current = &g_b;
        (void)g_sem.acquire(10u);
        auto* real_wq = g_b.wait.queue;
        assert(real_wq != nullptr);
        g_b.wait.queue = nullptr;
        assert(expect_halt([] { (void)g_sem.release(); }, FaultKind::control_block_corrupt));
        g_b.wait.queue = real_wq;
        assert(g_sem.release() == Result::ok);
        local().current = &g_a;
    }

    // 14. Thread::owned_mutexes link tamper while holding g_mtx.
    {
        assert(g_mtx.lock() == Result::ok);
        auto* saved_owned = g_a.owned_mutexes;
        assert(saved_owned == &g_mtx);
        g_a.owned_mutexes = nullptr;
        assert(expect_halt([] { (void)rtos_trap(g_a.context, 15u); }, FaultKind::control_block_corrupt));
        g_a.owned_mutexes = saved_owned;
        local().handling_interrupt = false;
        assert(g_mtx.unlock() == Result::ok);
    }

    // 15. FixedPool in_use_[] metadata tamper and 1-byte inter-block canary overflow.
    {
        auto* praw = reinterpret_cast<uint8_t*>(&g_pool);
        constexpr size_t kInUseOff = 4u * ((16u + 8u + 7u) & ~size_t{7});
        praw[kInUseOff] ^= 1u;
        assert(expect_halt([&] { void* p = nullptr; (void)g_pool.allocate(p); }, FaultKind::control_block_corrupt));
        praw[kInUseOff] ^= 1u;

        void* ovf_blk = nullptr;
        assert(g_pool.allocate(ovf_blk) == Result::ok && ovf_blk != nullptr);
        static_cast<uint8_t*>(ovf_blk)[16] ^= 0xFFu;
        assert(expect_halt([&] { (void)g_pool.release(ovf_blk); }, FaultKind::control_block_corrupt));
        static_cast<uint8_t*>(ovf_blk)[16] ^= 0xFFu;
        assert(g_pool.release(ovf_blk) == Result::ok);
    }

    // 16. WorkQueue handler function-pointer tamper -> pointer_corrupt (never executed).
    {
        assert(g_wq.submit(+[](void*) { ++g_aux_hits; }) == Result::ok);
        auto* items = reinterpret_cast<WorkItem*>(&g_wq);
        items[0].handler = &bad_entry;
        assert(expect_halt([] { (void)g_wq.run_one(); }, FaultKind::pointer_corrupt));
        assert(g_aux_hits == 0u);
    }

    // 17. TimerTable callback function-pointer tamper -> pointer_corrupt (never executed).
    {
        size_t handle = 0u;
        assert(g_timers.create(handle, +[](void*) { ++g_aux_hits; }, nullptr, 1u, false));
        assert(g_timers.start(handle, 0u));
        auto* cb_slot = reinterpret_cast<TimerCallback*>(&g_timers);
        *cb_slot = &bad_entry;
        assert(expect_halt([] { (void)g_timers.tick(5u); }, FaultKind::pointer_corrupt));
        assert(g_aux_hits == 0u);
    }

    assert(g_bad_fn_hits == 0u);
    assert(g_bad_fatal_hits == 0u);
    return 0;
}
