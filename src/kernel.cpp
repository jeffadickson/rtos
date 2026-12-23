#include "scheduler.hpp"
#include "rtos_port.hpp"
#if RTOS_SMP && RTOS_SMP_PARK
#include "dual_gate.hpp"
#endif
#if RTOS_MT3
#include "mt3.hpp"
#endif
#include "rtos/detail/stack_watermark.hpp"
#if RTOS_SYNC
#include "rtos_sync.hpp"
#include "rtos_mutex.hpp"
#endif
#if RTOS_HW_SCHED
#include "rtos_hw_sched.hpp"
#endif

#include "rtos_trace.hpp"
#include "rtos_integrity.hpp"
#include "rtos_user.hpp"
#include "rtos_thread_pool.hpp"
#if defined(__GNUC__) || defined(__clang__)
#define RTOS_NO_STACK_PROTECTOR __attribute__((no_stack_protector))
#else
#define RTOS_NO_STACK_PROTECTOR
#endif
#if RTOS_USER_MODE
extern "C" char _user_start[], _user_end[];
extern "C" __attribute__((section(".user_first"), aligned(4096))) void user_return() { rtos::user::exit(); }
#endif
#if RTOS_BUILD_FIRMWARE && RTOS_STACK_PROTECTOR
extern "C" {
__attribute__((used)) uintptr_t __stack_chk_guard = static_cast<uintptr_t>(0x00A5C35Au);
}
#endif

unsigned rtos::cpu_id() {
#if RTOS_CPU_COUNT > 1
    return port::cpu_id();
#else
    return 0;
#endif
}

namespace {
#ifdef RTOS_NVIC_LINES
constexpr unsigned irq_count = RTOS_NVIC_LINES;
#else
constexpr unsigned irq_count = RTOS_IRQ_LINES;
#endif
struct IrqSlot { rtos::IrqHandler handler; void* context; uint8_t priority; };
struct Cpu {
    rtos::Thread idle_thread;
    rtos::Stack<RTOS_IDLE_STACK_BYTES> idle_stack;
    rtos::Thread* current;
    bool running;
    bool yield_requested;
    IrqSlot irq[irq_count];
#if RTOS_IRQ_LINES > 1 && !RTOS_CLIC_BASE
    rtos::IrqController controller;
#endif
    rtos::KernelHooks hooks;
#if RTOS_SYNC
    bool handling_interrupt;
    bool reschedule_pending;
#endif
    uint32_t period, clock_hz;
    rtos::TimeCycles deadline;
#if RTOS_SMP
    unsigned depth;
    uint32_t tick_rate;
#endif
#if RTOS_TICKLESS
    bool tickless_armed;
#endif
#if RTOS_METRICS || RTOS_BUDGET_WATCHDOG
    rtos::TimeCycles boot_time, last_account;
#endif
#if RTOS_INTEGRITY_CHECK
    uintptr_t mangled_event, mangled_fatal, mangled_fatal_report;
    uintptr_t mangled_irq[irq_count];
    uint32_t integrity_tag;
#endif
};
constinit Cpu cpus[RTOS_CPU_COUNT]{};
Cpu& local() { return cpus[rtos::cpu_id()]; }

struct Registry : rtos::detail::Scheduler {
#if RTOS_BUDGET_WATCHDOG || RTOS_HW_SCHED
    rtos::BudgetFaultHook budget_fault_hook{};
#endif
#if RTOS_INTEGRITY_CHECK
    uintptr_t mangled_budget_hook{};
    uint32_t integrity_tag{};
#endif
};
constinit Registry registries[RTOS_SMP ? 1 : RTOS_CPU_COUNT]{};
Registry& registry() { return registries[RTOS_SMP ? 0 : rtos::cpu_id()]; }

#if RTOS_SMP
uint32_t published_hz;
#if RTOS_HW_PROTECT
unsigned protection_ready;
#endif
uint64_t shared_deadline;
// FIFO ticket order prevents repeated reacquisition from starving a peer.
#if RTOS_SMP_PARK
constinit rtos::detail::DualGate<rtos::port::GateBell> gate;
#else
unsigned next_ticket, serving;
#endif
// IRQs are masked before entry. Nesting belongs to the executing context.
void acquire() {
    if (local().depth++ == 0) {
#if RTOS_SMP_PARK
        gate.enter();
#else
        const unsigned ticket = __atomic_fetch_add(&next_ticket, 1u, __ATOMIC_RELAXED);
        while (__atomic_load_n(&serving, __ATOMIC_ACQUIRE) != ticket) {}
#endif
    }
}
void release() {
#if RTOS_SMP_PARK
    if (--local().depth == 0) gate.leave();
#else
    if (--local().depth == 0) (void)__atomic_fetch_add(&serving, 1u, __ATOMIC_RELEASE);
#endif
}
#else
void acquire() {}
void release() {}
#endif
#if RTOS_HW_SCHED
constexpr rtos::hw_sched::MmioDriver hw_driver(RTOS_HWSCHED_BASE);
#endif
[[maybe_unused]] constexpr uint32_t guard_value = 0x51accede;
using rtos::port::time_now;
void arm() { rtos::port::arm(local().deadline); }

struct Lock {
    rtos::port::InterruptState previous;
    Lock() : previous(rtos::port::mask_interrupts()) { acquire(); }
    ~Lock() { release(); rtos::port::restore_interrupts(previous); }
};

void emit(uint16_t event, uint32_t arg);
#if RTOS_INTEGRITY_CHECK
uint32_t compute_cpu_tag(const Cpu& c) {
    uint32_t h = rtos::integrity::g_cookie;
    h = rtos::integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(&c));
    h = rtos::integrity::mix32(h, c.period);
    h = rtos::integrity::mix32(h, c.clock_hz);
    h = rtos::integrity::mix32(h, c.running ? 1u : 0u);
    h = rtos::integrity::mix_ptr(h, c.mangled_event);
    h = rtos::integrity::mix_ptr(h, c.mangled_fatal);
    h = rtos::integrity::mix_ptr(h, c.mangled_fatal_report);
    for (unsigned i = 0; i < irq_count; ++i) {
        h = rtos::integrity::mix_ptr(h, c.mangled_irq[i]);
    }
    return rtos::integrity::finish(h);
}
void seal_cpu(Cpu& c) {
    c.mangled_event = rtos::integrity::mangle_fn(c.hooks.event);
    c.mangled_fatal = rtos::integrity::mangle_fn(c.hooks.fatal);
    c.mangled_fatal_report = rtos::integrity::mangle_fn(c.hooks.fatal_report);
    for (unsigned i = 0; i < irq_count; ++i) {
        c.mangled_irq[i] = rtos::integrity::mangle_fn(c.irq[i].handler);
    }
    c.integrity_tag = compute_cpu_tag(c);
}
uint32_t compute_registry_tag(const Registry& r) {
    uint32_t h = rtos::integrity::g_cookie;
    h = rtos::integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(&r));
    h = rtos::integrity::mix32(h, static_cast<uint32_t>(r.count));
    for (size_t i = 0; i < r.count && i < r.capacity; ++i) {
        h = rtos::integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(r.threads[i]));
    }
#if RTOS_BUDGET_WATCHDOG || RTOS_HW_SCHED
    h = rtos::integrity::mix_ptr(h, r.mangled_budget_hook);
#endif
    return rtos::integrity::finish(h);
}
void seal_registry(Registry& r) {
#if RTOS_BUDGET_WATCHDOG || RTOS_HW_SCHED
    r.mangled_budget_hook = rtos::integrity::mangle_fn(r.budget_fault_hook);
#endif
    r.integrity_tag = compute_registry_tag(r);
}
void seal_thread(rtos::Thread& t) {
    t.mangled_entry = rtos::integrity::mangle_fn(t.entry);
    t.integrity_tag = rtos::integrity::compute_thread_tag(t);
}
void seal_thread_with_frame(rtos::Thread& t) {
    if (t.context && rtos::integrity::thread_context_in_bounds(t, rtos::port::saved_frame_words())) {
        t.mangled_saved_pc = rtos::integrity::mangle_addr(rtos::port::frame_return_address(t.context));
        t.frame_integrity_tag = rtos::integrity::compute_frame_tag(t, t.context, rtos::port::saved_frame_words());
    } else {
        t.mangled_saved_pc = 0u;
        t.frame_integrity_tag = 0u;
    }
    seal_thread(t);
}
#endif
[[noreturn]] RTOS_NO_STACK_PROTECTOR void stop(rtos::FaultKind kind, uint32_t cause = 0u, const rtos::Thread* culprit = nullptr) {
    rtos::FaultReport report{registry().now, rtos::cpu_id(), kind, UINT32_MAX, cause, nullptr};
    if (culprit) {
        const int idx = registry().index_of(*culprit);
        if (idx >= 0) report.thread_slot = static_cast<uint32_t>(idx);
#if RTOS_THREAD_NAMES
        report.thread_name = culprit->name;
#endif
    }
    const uint16_t ev = (kind == rtos::FaultKind::control_block_corrupt ||
                         kind == rtos::FaultKind::pointer_corrupt)
                            ? static_cast<uint16_t>(rtos::trace::ev_integrity_fault)
                            : static_cast<uint16_t>(rtos::trace::ev_watchdog_fault);
    const uint32_t arg = (static_cast<uint32_t>(kind) << 24) | (report.thread_slot & 0x00FFFFFFu);
#if RTOS_TRACE
    if (local().hooks.event
#if RTOS_INTEGRITY_CHECK
        && rtos::integrity::verify_fn(local().hooks.event, local().mangled_event)
#endif
    ) {
        local().hooks.event(static_cast<uint64_t>(time_now()), ev, rtos::cpu_id(), arg);
    }
#else
    (void)ev;
    (void)arg;
#endif
    if (local().hooks.fatal_report
#if RTOS_INTEGRITY_CHECK
        && rtos::integrity::verify_fn(local().hooks.fatal_report, local().mangled_fatal_report)
#endif
    ) {
        local().hooks.fatal_report(report);
    }
    if (local().hooks.fatal
#if RTOS_INTEGRITY_CHECK
        && rtos::integrity::verify_fn(local().hooks.fatal, local().mangled_fatal)
#endif
    ) {
        local().hooks.fatal(report.tick, report.cpu);
    }
    rtos::port::halt();
}
[[noreturn]] void stop() { stop(rtos::FaultKind::kernel_invariant); }
#if RTOS_INTEGRITY_CHECK
void verify_cpu(const Cpu& c, uint32_t cause) {
    if (c.integrity_tag == 0u) return;
    if (!rtos::integrity::verify_fn(c.hooks.event, c.mangled_event) ||
        !rtos::integrity::verify_fn(c.hooks.fatal, c.mangled_fatal) ||
        !rtos::integrity::verify_fn(c.hooks.fatal_report, c.mangled_fatal_report)) {
        stop(rtos::FaultKind::pointer_corrupt, cause, nullptr);
    }
    for (unsigned i = 0; i < irq_count; ++i) {
        if (!rtos::integrity::verify_fn(c.irq[i].handler, c.mangled_irq[i])) {
            stop(rtos::FaultKind::pointer_corrupt, cause, nullptr);
        }
    }
    if (compute_cpu_tag(c) != c.integrity_tag) {
        stop(rtos::FaultKind::control_block_corrupt, cause, nullptr);
    }
}
void verify_registry(const Registry& r, uint32_t cause) {
    if (r.integrity_tag == 0u) return;
#if RTOS_BUDGET_WATCHDOG || RTOS_HW_SCHED
    if (!rtos::integrity::verify_fn(r.budget_fault_hook, r.mangled_budget_hook)) {
        stop(rtos::FaultKind::pointer_corrupt, cause, nullptr);
    }
#endif
    if (r.count > r.capacity || compute_registry_tag(r) != r.integrity_tag) {
        stop(rtos::FaultKind::control_block_corrupt, cause, nullptr);
    }
}
void verify_thread(const rtos::Thread& t, uint32_t cause) {
    if (t.integrity_tag == 0u) return;
    if (!rtos::integrity::verify_fn(t.entry, t.mangled_entry)) {
        stop(rtos::FaultKind::pointer_corrupt, cause, &t);
    }
    if (!rtos::integrity::thread_state_valid(t.state) ||
        !rtos::integrity::thread_context_in_bounds(t) ||
        rtos::integrity::compute_thread_tag(t) != t.integrity_tag) {
        stop(rtos::FaultKind::control_block_corrupt, cause, &t);
    }
}
void verify_thread_frame(const rtos::Thread& t, uint32_t cause) {
    if (t.frame_integrity_tag == 0u || !t.context) return;
    constexpr size_t words = rtos::port::saved_frame_words();
    if (!rtos::integrity::thread_context_in_bounds(t, words)) {
        stop(rtos::FaultKind::control_block_corrupt, cause, &t);
    }
    if (!rtos::integrity::verify_addr(rtos::port::frame_return_address(t.context), t.mangled_saved_pc)) {
        stop(rtos::FaultKind::pointer_corrupt, cause, &t);
    }
    if (rtos::integrity::compute_frame_tag(t, t.context, words) != t.frame_integrity_tag) {
        stop(rtos::FaultKind::control_block_corrupt, cause, &t);
    }
}
#endif
void emit(uint16_t event, uint32_t arg) {
#if RTOS_TRACE
    if (local().hooks.event) {
#if RTOS_INTEGRITY_CHECK
        if (!rtos::integrity::verify_fn(local().hooks.event, local().mangled_event)) {
            stop(rtos::FaultKind::pointer_corrupt, event, local().current);
        }
#endif
        local().hooks.event(static_cast<uint64_t>(time_now()), event, rtos::cpu_id(), arg);
    }
#else
    (void)event;
    (void)arg;
#endif
}
void idle(void*) {
    for (;;) {
#if RTOS_TICKLESS
        {
            Lock lock;
            const rtos::Tick delay = local().tickless_armed ? 0 : registry().next_wake_delay();
            if (!local().tickless_armed && delay > 1 && local().period > 0) {
                const rtos::TimeCycles max_ticks = rtos::port::max_tickless_cycles() / local().period;
                const rtos::TimeCycles suppress = static_cast<rtos::TimeCycles>(delay) < max_ticks ? static_cast<rtos::TimeCycles>(delay) : max_ticks;
                if (suppress > 1) {
                    const rtos::TimeCycles wake_at = local().deadline + (suppress - 1u) * local().period;
                    rtos::port::arm(wake_at);
                    local().tickless_armed = true;
                }
            }
        }
#endif
#if RTOS_TRACE
        { Lock lock; emit(rtos::trace::ev_idle,0); }
#endif
        rtos::port::idle();
    }
}

// Every synthesized frame enters here; returning application entries finish via exit().
extern "C" [[noreturn]] void rtos_entry() {
    rtos::Thread* self;
    {
        Lock lock;
        self = local().current;
#if RTOS_INTEGRITY_CHECK
        if (!self) stop(rtos::FaultKind::control_block_corrupt);
        verify_thread(*self, 0u);
#endif
    }
    self->entry(self->argument);
    rtos::exit();
}

#if RTOS_STACK_GUARD
uint32_t expected_guard_word(const rtos::Thread& t, unsigned index) {
#if RTOS_INTEGRITY_CHECK
    return rtos::integrity::stack_guard_word(t, index);
#else
    (void)t;
    (void)index;
    return guard_value;
#endif
}
#endif

#if RTOS_STACK_GUARD || RTOS_INTEGRITY_CHECK
void write_stack_guard(rtos::Thread& t) {
#if RTOS_STACK_GUARD
    auto* words = reinterpret_cast<uint32_t*>(t.stack_begin);
    for (unsigned i = 0; i < (RTOS_HW_PROTECT ? 8u : 4u); ++i) {
        words[i] = expected_guard_word(t, i);
    }
#else
    (void)t;
#endif
}
#endif

bool guard_ok(const rtos::Thread& t) {
#if RTOS_STACK_GUARD
    auto* words = reinterpret_cast<const volatile uint32_t*>(t.stack_begin);
    for (unsigned i = 0; i < (RTOS_HW_PROTECT ? 8u : 4u); ++i) {
        if (words[i] != expected_guard_word(t, i)) return false;
    }
    return true;
#else
    (void)t;
    return true;
#endif
}

#if RTOS_HW_SCHED
// Peripheral readiness cannot confer a mutex, message or notification.
void reconcile_ready(rtos::Thread& thread) {
    if (thread.state == rtos::State::sleeping) thread.state = rtos::State::ready;
#if RTOS_SYNC
    if (thread.state == rtos::State::blocked) {
        if (thread.wait.queue) thread.wait.queue->complete(thread, rtos::Result::cancelled);
        thread.waiting_notify = false;
        thread.wait.result = rtos::Result::cancelled;
        thread.state = rtos::State::ready;
    }
#endif
}
void sync_hw_slot(const rtos::Thread& t) {
    if (&t == &local().idle_thread) return;
    hw_driver.configure_thread(t.hw_slot, t.state, t.priority, rtos::detail::Scheduler::priority(t));
}
#endif

void initialize(rtos::Thread& t, rtos::Entry e, void* arg, uint8_t priority,
                void* stack, size_t bytes, const char* name) {
    // No allocation or runtime constructors. context.S owns the exact frame layout.
#if RTOS_STACK_WATERMARK
    // Reused PMP slots keep the same permanently read-only guard.
    const size_t skip = RTOS_HW_PROTECT && local().running ? 8u : 0u;
    rtos::detail::paint_stack(static_cast<uint32_t*>(stack)+skip, bytes / sizeof(uint32_t)-skip);
#endif
    auto* frame = rtos::port::initialize_context(stack, bytes, &rtos_entry);
    t.context = frame;
    t.entry = e;
    t.argument = arg;
    t.priority = priority;
    t.preemption_threshold = priority;
    t.state = rtos::State::ready;
#if RTOS_SYNC
    t.effective_priority = priority;
#endif
#if RTOS_THREAD_NAMES
    t.name = name;
#else
    (void)name;
#endif
    t.stack_begin = reinterpret_cast<uintptr_t>(stack);
    t.stack_bytes = bytes;
#if RTOS_METRICS
    t.runtime_cycles = 0;
    t.dispatches = 0;
#endif
#if RTOS_BUDGET_WATCHDOG
    t.budget_cycles = 0;
    t.slice_cycles = 0;
#endif
#if RTOS_STACK_GUARD
    if (!RTOS_HW_PROTECT || !local().running) write_stack_guard(t);
#endif
#if RTOS_INTEGRITY_CHECK
    seal_thread_with_frame(t);
#endif
}

#if RTOS_METRICS || RTOS_BUDGET_WATCHDOG
void account(rtos::TimeCycles now) {
    // Snapshot and trap callers both mask IRQs. Account once to avoid double counting.
    const uint64_t delta = static_cast<uint64_t>(static_cast<rtos::TimeCycles>(now - local().last_account));
    if (local().current) {
#if RTOS_METRICS
        local().current->runtime_cycles += delta;
#endif
#if RTOS_BUDGET_WATCHDOG
        if (local().current != &local().idle_thread) {
            local().current->slice_cycles += delta;
        }
#endif
    }
    local().last_account = now;
}
#endif

#if RTOS_BUDGET_WATCHDOG
void check_budget_watchdog(rtos::Thread* thread) {
    if (!thread || thread == &local().idle_thread || thread->state != rtos::State::ready) return;
    if (thread->budget_cycles != 0 && thread->slice_cycles > thread->budget_cycles) {
        const uint64_t used = thread->slice_cycles;
#if RTOS_SYNC
        rtos::Mutex::owner_exit(*thread);
#endif
        thread->state = rtos::State::quarantined;
        thread->slice_cycles = 0;
#if RTOS_HW_SCHED
        sync_hw_slot(*thread);
#endif
        const int slot = registry().index_of(*thread);
        emit(rtos::trace::ev_watchdog_fault,
             (static_cast<uint32_t>(rtos::FaultKind::budget_overrun) << 24) |
             (static_cast<uint32_t>(slot >= 0 ? slot : 0x00FFFFFF) & 0x00FFFFFFu));
        if (registry().budget_fault_hook) {
#if RTOS_INTEGRITY_CHECK
            if (!rtos::integrity::verify_fn(registry().budget_fault_hook, registry().mangled_budget_hook)) {
                stop(rtos::FaultKind::pointer_corrupt, 0u, thread);
            }
#endif
            registry().budget_fault_hook(*thread, used);
        }
    }
}
#endif
} // namespace

namespace rtos {
bool create(Thread& t, Entry e, void* arg, uint8_t priority, void* stack, size_t bytes, const char* name) {
#if RTOS_SMP
    if (cpu_id() != 0) return false;
#endif
    // Reject all extents before publication/frame writes. Actual pointer validity
    // cannot be established by an unprotected machine-mode kernel.
    const auto begin = reinterpret_cast<uintptr_t>(stack);
    const auto control = reinterpret_cast<uintptr_t>(&t);
    if (local().running || t.state != State::unused || !e || !stack || bytes < 512 ||
        (begin & (RTOS_HW_PROTECT ? 31u : 15u)) || (bytes & 15) || bytes > UINTPTR_MAX - begin ||
        detail::ranges_overlap(begin, bytes, control, sizeof(Thread)) ||
        registry().conflicts(begin, bytes) || registry().conflicts(control, sizeof(Thread)) ||
        !registry().add(t)) {
        return false;
    }
    initialize(t, e, arg, priority, stack, bytes, name);
#if RTOS_HW_SCHED
    t.hw_slot = static_cast<uint8_t>(registry().count - 1);
    sync_hw_slot(t);
#endif
#if RTOS_INTEGRITY_CHECK
    seal_registry(registry());
#endif
    return true;
}

#if RTOS_THREAD_POOL
namespace detail {
bool reserve_pool(const void* owner, size_t extent, Thread* threads, unsigned count,
                  void* storage, size_t stride, size_t bytes) {
    const auto base = reinterpret_cast<uintptr_t>(owner);
    auto& r = registry();
    if (local().running || !owner || !count || count > r.capacity-r.count ||
        extent > UINTPTR_MAX-base || r.conflicts(base,extent) || bytes < 512 ||
        (bytes & 15) || stride < bytes || (stride & (RTOS_HW_PROTECT ? 31u : 15u))) return false;
#if RTOS_SMP
    if (cpu_id()) return false;
#endif
    const auto start = reinterpret_cast<uintptr_t>(storage);
    const auto control = reinterpret_cast<uintptr_t>(threads);
    const auto end = base + extent;
    if (start < base || start > end || (start & (RTOS_HW_PROTECT ? 31u : 15u)) ||
        control < base || control > end || count > (end-control)/sizeof(Thread) ||
        count > (end-start)/stride || ranges_overlap(start,count*stride,control,count*sizeof(Thread)))
        return false;
    for (unsigned i=0; i<count; ++i)
        if (threads[i].state != State::unused || r.contains(threads[i])) return false;
    // All checks precede the first publication. No application executes during boot.
    for (unsigned i=0; i<count; ++i) {
        auto& t = threads[i];
        initialize(t, nullptr, nullptr, 0, reinterpret_cast<void*>(start+i*stride), bytes, nullptr);
        t.state = State::finished;
        t.pool = owner;
        t.pool_extent = extent;
        if (!r.add(t)) stop();
    }
#if RTOS_INTEGRITY_CHECK
    seal_registry(r);
#endif
    return true;
}

bool recycle(Thread& t, Entry e, void* argument, uint8_t priority, const char* name) {
    if (!calling_thread() || !e || !registry().contains(t) || &t == local().current ||
        t.generation == UINT32_MAX || t.wait.queue || t.owned_mutexes || t.held_mutexes ||
        (t.state != State::finished && t.state != State::quarantined)) return false;
#if RTOS_SMP
    if (t.dispatched) return false;
    const auto affinity = t.affinity;
#endif
#if RTOS_USER_MODE
    if (t.user) return false;
#endif
#if RTOS_BUDGET_WATCHDOG
    const auto budget = t.budget_cycles;
#endif
    const auto owner = t.pool;
    const auto extent = t.pool_extent;
    const auto generation = t.generation + 1;
    auto* stack = reinterpret_cast<uint32_t*>(t.stack_begin);
    const size_t bytes = t.stack_bytes;
    if (RTOS_HW_PROTECT && !guard_ok(t)) return false;
    // Clear all old payload even when paint instrumentation is disabled.
    for (size_t i=RTOS_HW_PROTECT ? 8 : 0; i<bytes/4; ++i) stack[i] = 0;
    t = {};
    t.pool = owner;
    t.pool_extent = extent;
    t.generation = generation;
    initialize(t,e,argument,priority,stack,bytes,name);
#if RTOS_SMP
    if (!owner) t.affinity = affinity;
#endif
#if RTOS_BUDGET_WATCHDOG
    if (!owner) t.budget_cycles = budget;
#endif
    return true;
}

bool set_pool_execution_budget(Thread& t, uint64_t max_slice_cycles) {
#if RTOS_BUDGET_WATCHDOG
    t.budget_cycles = max_slice_cycles;
    t.slice_cycles = 0;
#if RTOS_HW_SCHED
    const uint32_t hw_budget = max_slice_cycles > UINT32_MAX
                                   ? UINT32_MAX
                                   : static_cast<uint32_t>(max_slice_cycles);
    hw_driver.set_budget(t.hw_slot, hw_budget);
#endif
    return true;
#else
    (void)t;
    (void)max_slice_cycles;
    return false;
#endif
}
}
Result restart(Thread& t) {
    detail::Critical lock;
    if (!detail::calling_thread()) return Result::context;
    if (!registry().contains(t) || t.pool || !t.entry) return Result::invalid;
#if RTOS_USER_MODE
    if (t.user) return Result::invalid;
#endif
    if (t.generation == UINT32_MAX) return Result::overflow;
#if RTOS_THREAD_NAMES
    const char* saved_name = t.name;
#else
    const char* saved_name = nullptr;
#endif
    if (!detail::recycle(t,t.entry,t.argument,t.priority,saved_name)) return Result::busy;
    lock.changed();
    return Result::ok;
}
#endif

#if RTOS_USER_MODE
bool create_user(Thread& t, UserEntry e, uint32_t argument, uint8_t priority,
                 void* stack, size_t bytes, const char* name) {
    const uintptr_t pc = reinterpret_cast<uintptr_t>(e);
    const auto page = reinterpret_cast<uintptr_t>(_user_start);
    const auto end = reinterpret_cast<uintptr_t>(_user_end);
    if (!e || (page & 4095) || pc < page || pc >= end || end-page > 4096 ||
        bytes < 512 || bytes > 32768 || (bytes & (bytes-1)) ||
        (reinterpret_cast<uintptr_t>(stack) & (bytes-1)) ||
        detail::ranges_overlap(page,4096,reinterpret_cast<uintptr_t>(stack),bytes)) return false;
#if defined(__arm__)
    if (!(pc & 1)) return false;
#else
    if (pc & 3) return false;
#endif
#if defined(__aarch64__)
    // The low page remains privileged and acts as an overflow guard.
    if (bytes != 8192 || !port::mapped_stack(reinterpret_cast<uintptr_t>(stack))) return false;
#endif
    // The initial PC never enters the privileged rtos_entry trampoline.
    if (!create(t, [](void*) { stop(); }, nullptr, priority, stack, bytes, name)) return false;
#if !RTOS_STACK_WATERMARK
    // The stack window must never expose residual privileged data.
    for (auto* p = static_cast<uint32_t*>(stack)+8; p < t.context; ++p) *p = 0;
#endif
    t.user = true;
    auto* f = t.context;
#if defined(__riscv)
    f[1] = reinterpret_cast<uintptr_t>(&user_return);
    f[3] = f[4] = 0;
    f[10] = argument;
    f[32] = pc;
    f[33] = 0x80u; // MPIE=1, MPP=U
#elif defined(__aarch64__)
    for (unsigned i=0; i<68; ++i) f[i]=0;
    auto* initial = reinterpret_cast<uint64_t*>(t.user_frame);
    initial[0] = argument;
    initial[30] = reinterpret_cast<uintptr_t>(&user_return);
    initial[31] = pc;
    initial[32] = 0x340; // EL0t, IRQ enabled
    initial[33] = t.stack_begin + bytes;
    t.context = t.user_frame;
#else
    f[10] = argument;
    f[15] = reinterpret_cast<uintptr_t>(&user_return);
    f[16] = pc & ~uintptr_t(1);
#endif
#if RTOS_INTEGRITY_CHECK
    seal_thread_with_frame(t);
#endif
    return true;
}
#endif

bool register_external_irq(IrqHandler handler, void* context) {
    return register_external_irq(0, handler, context);
}

bool register_external_irq(unsigned line, IrqHandler handler, void* context) {
    return register_external_irq(line,handler,context,1);
}
#if RTOS_IRQ_LINES > 1 && !RTOS_CLIC_BASE
bool register_irq_controller(IrqController controller) {
    Lock lock;
    if (local().running || local().controller.enable || !controller.enable ||
        !controller.claim || !controller.complete) return false;
    local().controller = controller;
    return true;
}
#endif
bool register_external_irq(unsigned line, IrqHandler handler, void* context, uint8_t priority) {
    Lock lock;
#if defined(__aarch64__)
    return false; // GIC port currently reserves all peripheral inputs.
#endif
    if (local().running || !handler || line >= irq_count || local().irq[line].handler) return false;
#ifdef RTOS_NVIC_LINES
    if (priority > 3) return false;
#elif RTOS_CLIC_BASE
    if (line < 16 || !priority) return false;
#elif RTOS_IRQ_LINES > 1
    if (!line || !priority || !local().controller.enable) return false;
#else
    if (priority != 1) return false;
#endif
    local().irq[line] = {handler, context, priority};
#if RTOS_INTEGRITY_CHECK
    seal_cpu(local());
#endif
    return true;
}

bool register_hooks(KernelHooks value) {
    Lock lock;
    if (local().running) return false;
    local().hooks = value;
#if RTOS_INTEGRITY_CHECK
    seal_cpu(local());
#endif
    return true;
}

TimeCycles timer_cycles() { Lock lock; return time_now(); }

#if RTOS_SYNC
bool abort_wait(Thread& t) {
    Lock lock;
#if RTOS_THREAD_POOL
    if (t.pool) return false;
#endif
    if (!local().running || local().handling_interrupt || !registry().contains(t) ||
        (t.state != State::sleeping && t.state != State::blocked)) return false;
    if (t.wait.queue) t.wait.queue->complete(t, Result::cancelled);
    t.waiting_notify = false;
    t.wait.result = Result::cancelled;
    t.state = State::ready;
#if RTOS_HW_SCHED
    sync_hw_slot(t);
#endif
    port::reschedule();
    return true;
}
#endif

bool set_execution_budget(Thread& t, uint64_t max_slice_cycles) {
#if RTOS_BUDGET_WATCHDOG
    Lock lock;
#if RTOS_THREAD_POOL
    if (t.pool) return false;
#endif
    if (!registry().contains(t) || t.state == State::finished || t.state == State::quarantined) {
        return false;
    }
    t.budget_cycles = max_slice_cycles;
    t.slice_cycles = 0;
#if RTOS_HW_SCHED
    const uint32_t hw_budget = max_slice_cycles > UINT32_MAX
                                   ? UINT32_MAX
                                   : static_cast<uint32_t>(max_slice_cycles);
    hw_driver.set_budget(t.hw_slot, hw_budget);
#endif
    return true;
#else
    (void)t;
    (void)max_slice_cycles;
    return false;
#endif
}

bool register_budget_fault_hook(BudgetFaultHook hook) {
#if RTOS_BUDGET_WATCHDOG
    Lock lock;
    if (local().running) return false;
    registry().budget_fault_hook = hook;
#if RTOS_INTEGRITY_CHECK
    seal_registry(registry());
#endif
    return true;
#else
    (void)hook;
    return false;
#endif
}

[[noreturn]] RTOS_NO_STACK_PROTECTOR void start(uint32_t hz, uint32_t tick_hz) {
    // First dispatch runs from the boot stack with current==nullptr. Its bootstrap
    // frame is discarded; application stacks already hold synthesized entry frames.
    (void)port::mask_interrupts();
    if (local().running || !tick_hz || hz < tick_hz ||
        registry().conflicts(reinterpret_cast<uintptr_t>(local().idle_stack.words), sizeof(local().idle_stack)) ||
        registry().conflicts(reinterpret_cast<uintptr_t>(&local().idle_thread), sizeof(local().idle_thread))) {
        stop();
    }
    initialize(local().idle_thread, idle, nullptr, 0, local().idle_stack.words, sizeof(local().idle_stack), "idle");
#if RTOS_SMP
    local().tick_rate = tick_hz;
#endif
    local().period = hz / tick_hz;
    local().clock_hz = hz;
    local().running = true;
    port::install_vector();
    const auto now = time_now();
#if RTOS_INTEGRITY_CHECK
    if (cpu_id() == 0) {
        integrity::reseed(static_cast<uint64_t>(now) ^ (uint64_t{hz} << 32) ^ tick_hz);
#if RTOS_BUILD_FIRMWARE && RTOS_STACK_PROTECTOR
        const uintptr_t g = integrity::cookie_ptr() << 8;
        __stack_chk_guard = g ? g : static_cast<uintptr_t>(0x00A5C35Au);
#endif
        for (size_t i = 0; i < registry().count; ++i) {
            write_stack_guard(*registry().threads[i]);
        }
    }
    write_stack_guard(local().idle_thread);
#elif RTOS_BUILD_FIRMWARE && RTOS_STACK_PROTECTOR
    if (cpu_id() == 0) {
        const uintptr_t g = (static_cast<uintptr_t>(now) ^ (static_cast<uintptr_t>(hz) << 8)) << 8;
        __stack_chk_guard = g ? g : static_cast<uintptr_t>(0x00A5C35Au);
    }
#endif
#if RTOS_MT2_BANKS
    // Consume the synthesized frames before the stacks become live. The
    // hardware now owns the continuation, including the interrupted MIE.
    for (unsigned i=0; i<=registry().count; ++i) {
        auto& t = i==registry().count ? local().idle_thread : *registry().threads[i];
        t.resident_bank = static_cast<uint8_t>(i==registry().count ? RTOS_MT2_BANKS : i+1);
        port::seed_bank(t.resident_bank,t.context);
        t.context = nullptr;
    }
#endif
#if RTOS_USER_MODE && defined(__aarch64__)
    port::install_translation();
#endif
#if RTOS_HW_PROTECT && defined(__riscv)
#if RTOS_SMP
    const auto peer_idle = reinterpret_cast<uintptr_t>(cpus[cpu_id()^1].idle_stack.words);
    if (!port::lock_guards(registry(), local().idle_thread,peer_idle)) stop();
#else
    if (!port::lock_guards(registry(), local().idle_thread)) stop();
#endif
#endif
#if RTOS_METRICS || RTOS_BUDGET_WATCHDOG
    local().boot_time = local().last_account = now;
#endif
    local().deadline = now + local().period;
    arm();
    port::enable_timer();
#if RTOS_SMP && RTOS_SMP_PARK
    gate.enable_wait(cpu_id());
#endif
    for (unsigned line = 0; line < irq_count; ++line) {
        if (!local().irq[line].handler) continue;
#ifdef RTOS_NVIC_LINES
        port::enable_external_irq(line,local().irq[line].priority);
#elif RTOS_CLIC_BASE
        port::enable_clic(line,local().irq[line].priority);
#elif RTOS_IRQ_LINES > 1
        auto& c = local().controller;
        if (!c.enable(c.device,line,local().irq[line].priority)) stop();
        port::enable_external_irq();
#else
        port::enable_external_irq();
#endif
    }
#if RTOS_SMP
    if (cpu_id() == 0) {
        shared_deadline = local().deadline;
        __atomic_store_n(&published_hz, hz, __ATOMIC_RELEASE);
    }
#if RTOS_HW_PROTECT
    // Do not allow slot recycling while the peer is reading the boot registry.
    // Both CPUs have installed their mappings before either launches a task.
    __atomic_fetch_add(&protection_ready,1u,__ATOMIC_ACQ_REL);
    while (__atomic_load_n(&protection_ready,__ATOMIC_ACQUIRE) != RTOS_CPU_COUNT) {}
#endif
#endif
#if RTOS_HW_SCHED
    hw_driver.start(local().period, true, RTOS_ROUND_ROBIN != 0);
#endif
#if RTOS_INTEGRITY_CHECK
    if (cpu_id() == 0) {
        for (size_t i = 0; i < registry().count; ++i) {
            seal_thread_with_frame(*registry().threads[i]);
        }
        integrity::run_and_clear_reseal_hooks();
        seal_registry(registry());
    }
    seal_thread_with_frame(local().idle_thread);
    seal_cpu(local());
#endif
    port::reschedule();
    stop();
}

#if RTOS_SMP
bool set_affinity(Thread& t, uint8_t mask) {
    if (cpu_id() || local().running || !mask || mask > 3 || !registry().contains(t)) return false;
    t.affinity = mask;
    return true;
}

[[noreturn]] void start_secondary() {
    if (cpu_id() != 1) stop();
    uint32_t hz;
    while (!(hz = __atomic_load_n(&published_hz, __ATOMIC_ACQUIRE))) {}
    start(hz, cpus[0].tick_rate);
}
#endif

#if RTOS_SYNC && !RTOS_HW_SCHED
PreemptLock::PreemptLock() {
    Lock lock;
    auto* t = detail::calling_thread();
    if (!t || t->preempt_depth == UINT8_MAX) return;
    ++t->preempt_depth;
    owner_ = t;
}
PreemptLock::~PreemptLock() {
    if (!owner_) return;
    bool release;
    {
        Lock lock;
        if (owner_ != detail::calling_thread() || !owner_->preempt_depth) stop();
        release = --owner_->preempt_depth == 0;
    }
    if (release) port::reschedule();
}
#endif

void yield() {
    if (!local().running) return;
    Lock lock;
    local().yield_requested = true;
    port::reschedule();
}

bool sleep_for(Tick delay) {
    if (!local().running || delay > 0x7fffffffu) return false;
    if (!delay) {
        yield();
        return true;
    }
    // A suspended context retains its port mask; restore the caller's prior mask
    // after resume (RISC-V MIE or Cortex-M BASEPRI).
    Lock lock;
#if RTOS_SYNC && !RTOS_HW_SCHED
    if (local().current->preempt_depth) return false;
#endif
    local().current->wake = registry().now + delay;
    local().current->state = State::sleeping;
#if RTOS_BUDGET_WATCHDOG
    local().current->slice_cycles = 0;
#endif
#if RTOS_HW_SCHED
    hw_driver.set_wake(local().current->hw_slot, hw_driver.mtime() + static_cast<uint64_t>(delay) * local().period);
    sync_hw_slot(*local().current);
#endif
    port::reschedule();
    return true;
}

bool sleep_until(Tick& next_wake, Tick step_ticks) {
    if (!local().running || step_ticks == 0 || step_ticks > 0x7fffffffu) return false;
    Lock lock;
#if RTOS_SYNC && !RTOS_HW_SCHED
    if (local().current->preempt_depth) return false;
#endif
    const Tick target = next_wake + step_ticks;
    next_wake = target;
    const Tick remaining = static_cast<Tick>(target - registry().now);
    if (remaining == 0 || remaining >= 0x80000000u) {
        return true; // Deadline already due; no drift accumulated.
    }
    local().current->wake = target;
    local().current->state = State::sleeping;
#if RTOS_BUDGET_WATCHDOG
    local().current->slice_cycles = 0;
#endif
#if RTOS_HW_SCHED
    hw_driver.set_wake(local().current->hw_slot, hw_driver.mtime() + static_cast<uint64_t>(remaining) * local().period);
    sync_hw_slot(*local().current);
#endif
    port::reschedule();
    return true;
}

#if RTOS_SYNC
namespace {
struct Notification { uint32_t& value; bool& pending; };
Notification slot(Thread& t, [[maybe_unused]] unsigned index) {
#if RTOS_NOTIFY_SLOTS > 1
    if (index) return {t.extra_values[index-1], t.extra_pending[index-1]};
#endif
    return {t.notify_value,t.notify_pending};
}
Result notify_locked(Thread& target, unsigned index, uint32_t value, NotifyAction action, bool& should_reschedule) {
    if (index >= RTOS_NOTIFY_SLOTS || !registry().contains(target) || target.state == State::finished || target.state == State::quarantined) {
        return Result::invalid;
    }
    auto selected = slot(target,index);
    if (action == NotifyAction::set_bits) {
        selected.value |= value;
    } else if (action == NotifyAction::overwrite) {
        selected.value = value;
    } else if (action == NotifyAction::increment) {
        selected.value += value;
    } else return Result::invalid;
    selected.pending = true;
    if (target.state == State::blocked && target.waiting_notify
#if RTOS_NOTIFY_SLOTS > 1
        && target.waiting_slot == index
#endif
    ) {
        target.waiting_notify = false;
        target.wait.result = Result::ok;
        target.state = State::ready;
#if RTOS_HW_SCHED
        sync_hw_slot(target);
#endif
        should_reschedule = true;
    }
    return Result::ok;
}
} // namespace

#if RTOS_THREAD_POOL
Result detail::pool_notify(Thread& t, unsigned index, uint32_t value, NotifyAction action, bool& wake) {
    return notify_locked(t,index,value,action,wake);
}
#endif
Result notify(Thread& target, uint32_t value, NotifyAction action) {
    return notify_at(target,0,value,action);
}
Result notify_at(Thread& target, unsigned index, uint32_t value, NotifyAction action) {
    bool wake = false;
    Result r = Result::context;
    {
        Lock lock;
        if (!local().running || local().handling_interrupt || local().current == &local().idle_thread) return Result::context;
#if RTOS_THREAD_POOL
        if (target.pool) return Result::invalid;
#endif
        r = notify_locked(target, index, value, action, wake);
    }
    if (wake) port::reschedule();
    return r;
}

Result notify_from_isr(Thread& target, uint32_t value, NotifyAction action) {
    return notify_at_from_isr(target,0,value,action);
}
Result notify_at_from_isr(Thread& target, unsigned index, uint32_t value, NotifyAction action) {
    Lock lock;
    if (!local().running || !local().handling_interrupt) return Result::context;
    bool wake = false;
#if RTOS_THREAD_POOL
    if (target.pool) return Result::invalid;
#endif
    const Result r = notify_locked(target, index, value, action, wake);
    if (wake) local().reschedule_pending = true;
    return r;
}

Result wait_notification(uint32_t& received, Tick timeout, uint32_t clear_mask) {
    return wait_notification_at(0,received,timeout,clear_mask);
}
Result wait_notification_at(unsigned index, uint32_t& received, Tick timeout, uint32_t clear_mask) {
    Lock lock;
    if (!local().running || local().handling_interrupt || !local().current || local().current == &local().idle_thread) return Result::context;
    if (timeout > 0x7fffffffu) return Result::invalid;
    if (index >= RTOS_NOTIFY_SLOTS) return Result::invalid;
    auto selected = slot(*local().current,index);
    if (selected.pending) {
        received = selected.value;
        selected.value &= ~clear_mask;
        selected.pending = false;
        return Result::ok;
    }
    if (timeout == 0) return Result::empty;
#if !RTOS_HW_SCHED
    if (local().current->preempt_depth) return Result::context;
#endif
    local().current->wake = registry().now + timeout;
#if RTOS_NOTIFY_SLOTS > 1
    local().current->waiting_slot = static_cast<uint8_t>(index);
#endif
    local().current->waiting_notify = true;
    local().current->wait.result = Result::busy;
    local().current->state = State::blocked;
#if RTOS_BUDGET_WATCHDOG
    local().current->slice_cycles = 0;
#endif
#if RTOS_HW_SCHED
    hw_driver.set_wake(local().current->hw_slot, hw_driver.mtime() + static_cast<uint64_t>(timeout) * local().period);
    sync_hw_slot(*local().current);
#endif
    port::reschedule();
    const Result result = local().current->wait.result;
    if (result == Result::ok) {
        received = selected.value;
        selected.value &= ~clear_mask;
        selected.pending = false;
    }
    return result;
}
#endif

Tick ticks() {
    Lock lock;
    return registry().now;
}

[[noreturn]] void exit() {
    Lock lock;
    if (!local().current || local().current == &local().idle_thread) stop();
#if RTOS_SYNC
    Mutex::owner_exit(*local().current);
#endif
    local().current->state = State::finished;
#if RTOS_HW_SCHED
    sync_hw_slot(*local().current);
#endif
    port::reschedule();
    stop();
}

bool set_priority(Thread& t, uint8_t priority) {
    Lock lock;
#if RTOS_THREAD_POOL
    if (t.pool) return false;
#endif
    if (!registry().contains(t) || t.state == State::finished || t.state == State::quarantined) {
        return false;
    }
#if RTOS_INTEGRITY_CHECK
    verify_thread(t, 0u);
#endif
    const uint8_t old_priority = t.priority;
    t.priority = priority;
    if (t.preemption_threshold <= old_priority || t.preemption_threshold < priority) {
        t.preemption_threshold = priority;
    }
#if RTOS_INTEGRITY_CHECK
    seal_thread(t);
#endif
#if RTOS_SYNC
    Mutex::priority_changed(t);
#endif
#if RTOS_HW_SCHED
    sync_hw_slot(t);
#endif
    if (local().running) port::reschedule();
    return true;
}

bool set_preemption_threshold(Thread& t, uint8_t threshold, uint8_t* old_threshold) {
    bool should_reschedule = false;
    {
        Lock lock;
        if (!registry().contains(t) || t.state == State::finished || t.state == State::quarantined) {
            return false;
        }
#if RTOS_INTEGRITY_CHECK
        verify_thread(t, 0u);
#endif
        if (threshold < t.priority) {
            return false;
        }
        const uint8_t prev = t.preemption_threshold;
        if (old_threshold) *old_threshold = prev;
        t.preemption_threshold = threshold;
#if RTOS_INTEGRITY_CHECK
        seal_thread(t);
#endif
        const int slot = registry().index_of(t);
        if (slot >= 0) {
            emit(trace::ev_preempt_threshold,
                 ((static_cast<uint32_t>(slot) & 0xFFFFu) << 16) |
                 (static_cast<uint32_t>(prev) << 8) | threshold);
        }
        should_reschedule = local().running && threshold < prev;
    }
    if (should_reschedule) port::reschedule();
    return true;
}

bool set_preemption_threshold(uint8_t threshold, uint8_t* old_threshold) {
    Thread* self = nullptr;
    {
        Lock lock;
        if (!local().running || !local().current || local().current == &local().idle_thread) return false;
#if RTOS_SYNC
        if (local().handling_interrupt) return false;
#endif
        self = local().current;
    }
    return set_preemption_threshold(*self, threshold, old_threshold);
}

uint8_t preemption_threshold(const Thread& t) {
    Lock lock;
    if (!registry().contains(t)) return 0u;
    return t.preemption_threshold;
}

PreemptionThresholdGuard::PreemptionThresholdGuard(uint8_t threshold) {
    active_ = set_preemption_threshold(threshold, &previous_);
}

PreemptionThresholdGuard::~PreemptionThresholdGuard() {
    if (active_) (void)set_preemption_threshold(previous_, nullptr);
}

SystemInfo snapshot(ThreadInfo* output, size_t capacity) {
    Lock lock;
    SystemInfo result{};
    result.ticks = registry().now;
    result.clock_hz = local().clock_hz;
    result.timer_period_cycles = local().period;
    result.required_threads = registry().count + (local().running ? 1u : 0u);
#if RTOS_METRICS
    result.metrics_enabled = true;
    if (local().running) {
        const auto now = time_now();
        account(now);
        result.elapsed_cycles = now - local().boot_time;
    }
#endif
    if (!output) return result;
    for (size_t i = 0; i < result.required_threads && i < capacity; ++i) {
        auto& t = i < registry().count ? *registry().threads[i] : local().idle_thread;
        auto& row = output[i];
        row.id = &t;
#if RTOS_THREAD_POOL
        row.generation = t.generation;
#endif
#if RTOS_USER_MODE
        row.user = t.user;
        row.fault_cause = t.fault_cause;
        row.fault_address = t.fault_address;
        row.fault_address_valid = t.fault_address_valid;
#endif
#if RTOS_THREAD_NAMES
        row.name = t.name;
#else
        row.name = nullptr;
#endif
        row.state = t.state;
        row.priority = t.priority;
        row.effective_priority = detail::Scheduler::priority(t);
        row.preemption_threshold = t.preemption_threshold;
#if RTOS_SMP
        row.current = t.dispatched;
#else
        row.current = (&t == local().current);
#endif
        row.idle = (&t == &local().idle_thread);
        row.guard_ok = guard_ok(t);
        row.stack_bytes = t.stack_bytes;
#if RTOS_METRICS
#if RTOS_HW_SCHED
        if (&t != &local().idle_thread) {
            row.runtime_cycles = hw_driver.runtime(t.hw_slot);
            row.dispatches = hw_driver.dispatches(t.hw_slot);
        } else {
            row.runtime_cycles = t.runtime_cycles;
            row.dispatches = t.dispatches;
        }
#else
        row.runtime_cycles = t.runtime_cycles;
        row.dispatches = t.dispatches;
#endif
#else
        row.runtime_cycles = 0;
        row.dispatches = 0;
#endif
        ++result.written_threads;
    }
    return result;
}

bool stack_usage(const Thread& thread, StackUsage& output, size_t budget_bytes) {
    Lock lock;
    if (!registry().contains(thread) && !(local().running && &thread == &local().idle_thread)) return false;
#if RTOS_SMP
    // The gate cannot stop writes on a peer's live application stack.
    if (thread.dispatched && &thread != local().current) return false;
#endif
    StackUsage result{};
    result.capacity_bytes = thread.stack_bytes;
    result.guard_ok = guard_ok(thread);
#if RTOS_STACK_WATERMARK
    result.watermark_enabled = true;
    constexpr size_t guard_words = RTOS_STACK_GUARD ? (RTOS_HW_PROTECT ? 8 : 4) : 0;
    const auto* words = reinterpret_cast<const volatile uint32_t*>(thread.stack_begin);
    const auto scan = detail::scan_stack(words + guard_words, thread.stack_bytes / 4 - guard_words, budget_bytes / 4);
    result.inspected_bytes = scan.read_words * 4;
    result.untouched_bytes = scan.untouched_words * 4;
    result.used_bytes = thread.stack_bytes - result.untouched_bytes;
    result.complete = scan.complete;
#else
    (void)budget_bytes;
#endif
    output = result;
    return true;
}
} // namespace rtos

#if defined(RTOS_ARM_STRESS_WITNESS) && RTOS_ARM_STRESS_WITNESS
/// Validation hook runs only after assembly has saved the full integer context.
extern "C" void rtos_arm_stress_tick(const uint32_t* frame, uint64_t elapsed);
#endif
#if defined(RTOS_Z80_STRESS_WITNESS) && RTOS_Z80_STRESS_WITNESS
/// Validation hook runs only after Z80 assembly has saved main, index, and shadow registers.
extern "C" void rtos_z80_stress_tick(const uint32_t* frame, uint64_t elapsed);
#endif

#if RTOS_USER_MODE
#if defined(__arm__)
/// Check space for software and hardware frames without overflowing the address.
extern "C" bool rtos_valid_psp(uintptr_t psp) {
    auto* t = local().current;
    if (!t || psp < t->stack_begin || (psp & 7u)) return false;
    const auto offset = psp-t->stack_begin;
    return offset >= 32+40 && offset <= t->stack_bytes-32;
}
#endif

namespace {
// No user pointer arguments or kernel calls on the untrusted stack. The two
// integer ABIs happen to place a0/a1 and r0/r1 at the same frame indices.
bool user_call(rtos::Thread& t, uint32_t* frame) {
#if defined(__aarch64__)
    auto* regs = reinterpret_cast<uint64_t*>(frame);
    auto& result = regs[0];
    const uint32_t argument = static_cast<uint32_t>(regs[1]);
#else
    auto& result = frame[10];
    const uint32_t argument = frame[11];
#endif
    switch (result) {
    case 0: result = 0; return true;
    case 1: result = registry().now; return false;
    case 2:
        if (argument > 0x7fffffffu) { result = UINT32_MAX; return false; }
        if (argument) {
            t.wake = registry().now + argument;
            t.state = rtos::State::sleeping;
        }
        result = 0;
        return true;
    case 3: t.state = rtos::State::finished; return true;
#if RTOS_USER_IO
    case 4: case 5: case 6:
        result=rtos::user_io_request(t,static_cast<rtos::UserIo>(result),argument);
        return false;
#endif
    default: result = UINT32_MAX; return false;
    }
}
}
#endif

#if RTOS_MT3
// The vector enters on bank zero with a fresh private stack. The hardware
// saved the interrupted bank and owns ECALL advancement. No RAM frame exists.
template<bool CachedYield>
[[noreturn]] static inline void mt3_trap_body(uint32_t cause) {
    uint32_t* frame = nullptr;
#else
extern "C" uint32_t* rtos_trap(uint32_t* frame, uint32_t cause) {
#endif
#if RTOS_CLIC_BASE
    cause = rtos::detail::clic_cause(cause);
    if (cause == 0x7fffffffu) stop();
#endif
#if RTOS_SMP
    // Assembly saved the complete frame and moved to a private trap stack.
    // A synchronous trap can arrive with the scheduler gate already held.
    acquire();
    if (local().current) {
        local().current->suspended_depth = local().depth - 1;
        local().current->dispatched = false;
    }
#endif
    // Called only by context.S after integer state is saved and the port has
    // serialized scheduling interrupts (RISC-V MIE or Cortex-M BASEPRI).
    // Return a selected frame pointer; assembly changes sp after this call unwinds.
#if RTOS_SYNC
    local().handling_interrupt = true;
    local().reschedule_pending = false;
#endif
#if RTOS_INTEGRITY_CHECK
    verify_cpu(local(), cause);
    verify_registry(registry(), cause);
#endif
    if (local().current) {
#if RTOS_INTEGRITY_CHECK
        verify_thread(*local().current, cause);
#endif
#if RTOS_HW_PROTECT && defined(__riscv)
        if (!frame) stop();
        // The transient assembly frame is on the trusted exception stack.
        for (unsigned i=1; i<34; ++i) local().current->saved[i] = frame[i];
        frame = local().current->saved;
#endif
#if RTOS_USER_MODE && defined(__aarch64__)
        if (local().current->user) {
            if (!frame || (frame[64] & 15u)) stop();
            for (unsigned i=0; i<68; ++i) local().current->user_frame[i] = frame[i];
            frame = local().current->user_frame;
        }
#endif
        if (frame) {
            local().current->context = frame;
#if RTOS_INTEGRITY_CHECK
            seal_thread_with_frame(*local().current);
#endif
        }
        if (!guard_ok(*local().current)) stop(rtos::FaultKind::stack_guard, cause, local().current);
    }
    const bool explicit_yield = local().yield_requested;
    local().yield_requested = false;
    bool rotate = explicit_yield;

#if RTOS_USER_MODE
    auto* interrupted = local().current;
    const bool user = interrupted && interrupted->user;
#if defined(__riscv)
    const bool user_fault = user && !(cause & 0x80000000u) && cause != 8;
    if (user && (frame[33] & 0x1800u)) stop();
    if (!user && cause == 8) stop();
#else
    if (!user && cause == 4) stop();
    const bool user_fault = user && cause == 4;
#endif
    if (user_fault) {
        // Capture CPU-local evidence before clearing fault status or
        // installing another thread's permissions. Publish under the gate.
        interrupted->fault_cause = cause;
        interrupted->fault_address = 0;
        interrupted->fault_address_valid =
            rtos::port::user_fault_address(cause,interrupted->fault_address);
        interrupted->state = rtos::State::quarantined;
#if defined(__arm__)
        *reinterpret_cast<volatile uint8_t*>(0xe000ed28) = 0xff; // W1C MemManage status
#endif
        // Reuse the synchronous dispatch path without advancing a faulting PC.
        frame = nullptr;
        cause = 11;
    }
#endif
    const bool interrupt = !rtos::port::is_yield(cause);
#if RTOS_METRICS || RTOS_BUDGET_WATCHDOG
    bool accounted = false;
#endif
    if (interrupt) emit(rtos::trace::ev_irq_enter, cause);
    if (!interrupt) {
        if (local().current && frame) {
            rtos::port::resume_after_yield(frame);
#if RTOS_USER_MODE
            if (user) rotate = user_call(*interrupted, frame);
#endif
#if RTOS_INTEGRITY_CHECK
            seal_thread_with_frame(*local().current);
#endif
        }
#if RTOS_TICKLESS
        if (local().tickless_armed) {
            const auto now = time_now();
            const auto elapsed = rtos::detail::elapsed_ticks(now, local().deadline, local().period);
            if (elapsed > 0x7fffffffu) stop(rtos::FaultKind::clock_overrun, cause, local().current);
            if (elapsed > 0) {
                local().deadline += static_cast<rtos::TimeCycles>(elapsed) * local().period;
                registry().advance(static_cast<rtos::Tick>(elapsed));
            }
            local().tickless_armed = false;
            arm();
        }
#endif
#if RTOS_SMP
    } else if (rtos::port::is_ipi(cause)) {
        rtos::port::ack_ipi();
#endif
    } else if (rtos::port::is_tick(cause)) {
        const auto now = time_now();
        const auto elapsed = rtos::detail::elapsed_ticks(now, local().deadline, local().period);
        // Fail closed if masking exceeded the wrap-safe sleep comparison horizon.
        if (elapsed > 0x7fffffffu) stop(rtos::FaultKind::clock_overrun, cause, local().current);
#if defined(RTOS_ARM_STRESS_WITNESS) && RTOS_ARM_STRESS_WITNESS
        rtos_arm_stress_tick(frame, static_cast<uint64_t>(elapsed));
#endif
#if defined(RTOS_Z80_STRESS_WITNESS) && RTOS_Z80_STRESS_WITNESS
        rtos_z80_stress_tick(frame, static_cast<uint64_t>(elapsed));
#endif
        local().deadline += (elapsed == 1u) ? rtos::TimeCycles{local().period}
                                            : static_cast<rtos::TimeCycles>(elapsed) * local().period;
#if RTOS_SMP
        // Per-CPU preemption timers share one logical timebase.
        const auto global_ticks = rtos::detail::elapsed_ticks(now, shared_deadline, local().period);
        if (global_ticks > 0x7fffffffu) stop(rtos::FaultKind::clock_overrun, cause, local().current);
        shared_deadline += global_ticks * local().period;
        if (global_ticks) registry().advance(static_cast<rtos::Tick>(global_ticks));
#else
        registry().advance(static_cast<rtos::Tick>(elapsed));
#endif
#if RTOS_TICKLESS
        local().tickless_armed = false;
#endif
        arm();
        rotate = (RTOS_ROUND_ROBIN != 0);
    } else if (rtos::port::is_external_irq(cause)) {

#if RTOS_TICKLESS
        if (local().tickless_armed) {
            const auto now = time_now();
            const auto elapsed = rtos::detail::elapsed_ticks(now, local().deadline, local().period);
            if (elapsed > 0x7fffffffu) stop(rtos::FaultKind::clock_overrun, cause, local().current);
            if (elapsed > 0) {
                local().deadline += static_cast<rtos::TimeCycles>(elapsed) * local().period;
                registry().advance(static_cast<rtos::Tick>(elapsed));
            }
            local().tickless_armed = false;
            arm();
        }
#endif
#ifdef RTOS_NVIC_LINES
        const unsigned line = cause - 16;
#elif RTOS_CLIC_BASE
        const unsigned line = cause & 4095u;
#elif RTOS_IRQ_LINES > 1
        auto& c = local().controller;
        if (!c.claim) stop(rtos::FaultKind::irq_fault, cause, local().current);
        const unsigned line = c.claim(c.device);
        if (line) { // A controller may withdraw the interrupt before the claim.
#else
        const unsigned line = 0;
#endif
        if (line >= irq_count || !local().irq[line].handler) stop(rtos::FaultKind::irq_fault, cause, local().current);
#if RTOS_INTEGRITY_CHECK
        if (!rtos::integrity::verify_fn(local().irq[line].handler, local().mangled_irq[line])) {
            stop(rtos::FaultKind::pointer_corrupt, cause, local().current);
        }
#endif
#if RTOS_METRICS || RTOS_BUDGET_WATCHDOG
        account(time_now());
#endif
        local().irq[line].handler(local().irq[line].context);
#if RTOS_IRQ_LINES > 1 && !RTOS_CLIC_BASE && !defined(RTOS_NVIC_LINES)
        c.complete(c.device,line);
        }
#endif
#if RTOS_METRICS || RTOS_BUDGET_WATCHDOG
        // Exclude peripheral ISR execution time from the interrupted thread's slice and runtime.
        local().last_account = time_now();
        accounted = true;
#endif
        rotate = false;
    } else {
        stop(rtos::FaultKind::unhandled_trap, cause, local().current);
    }

#if RTOS_METRICS || RTOS_BUDGET_WATCHDOG
    // Account trap work to the interrupted thread; restore/entry overhead belongs to the next.
    if (!accounted) account(time_now());
#endif
#if RTOS_BUDGET_WATCHDOG
    check_budget_watchdog(local().current);
#endif

    if (interrupt) emit(rtos::trace::ev_irq_exit, cause);
    rtos::Thread* next = nullptr;
#if RTOS_HW_SCHED
    // Reconcile any hardware-expired deadlines or hardware WCET faults first.
    const uint32_t expired = hw_driver.expired_mask();
    if (expired) {
        hw_driver.clear_expired(expired);
        for (unsigned i = 0; i < registry().count; ++i) {
            if ((expired & (1u << i)) != 0) {
                auto& t = *registry().threads[i];
#if RTOS_SYNC
                if (t.state == rtos::State::blocked) {
                    rtos::detail::expire_wait(t, t.wake);
                    if (t.waiting_notify) {
                        t.waiting_notify = false;
                        t.wait.result = rtos::Result::timeout;
                        t.state = rtos::State::ready;
                    }
                }
#endif
                if (t.state == rtos::State::sleeping) {
                    t.state = rtos::State::ready;
                }
                sync_hw_slot(t);
            }
        }
    }
    const uint32_t faults = hw_driver.fault_mask();
    if (faults) {
        hw_driver.clear_faults(faults);
        for (unsigned i = 0; i < registry().count; ++i) {
            if ((faults & (1u << i)) != 0) {
                auto& t = *registry().threads[i];
#if RTOS_SYNC
                t.waiting_notify = false;
                rtos::Mutex::owner_exit(t);
#endif
                const bool first_fault = t.state != rtos::State::quarantined;
                t.state = rtos::State::quarantined;
                if (first_fault) {
                    emit(rtos::trace::ev_watchdog_fault,
                         (static_cast<uint32_t>(rtos::FaultKind::budget_overrun) << 24) |
                         (i & 0x00FFFFFFu));
                }
                if (first_fault && registry().budget_fault_hook)
                    registry().budget_fault_hook(t, hw_driver.read(rtos::hw_sched::thread_offset(
                        t.hw_slot, rtos::hw_sched::kThrSliceUsed)));
                sync_hw_slot(t);
            }
        }
    }
    // Reconcile even lower-priority routed wakes before the next IPC operation.
    const auto ready = hw_driver.ready_mask();
    for (unsigned i = 0; i < registry().count; ++i)
        if (ready & (1u << i)) reconcile_ready(*registry().threads[i]);
    hw_driver.commit(rotate);
    const auto hw_status = hw_driver.status();
    if (hw_status.current_valid && hw_status.current_tid < registry().count) {
        next = registry().threads[hw_status.current_tid];
        reconcile_ready(*next); // A route may have fired during commit.
        if (next->state != rtos::State::ready) stop();
    }
#elif RTOS_MT3
    if constexpr (CachedYield)
        next = rtos::port::mt3_select(registry(),rtos::port::mt3_ready,true);
    else
        next = rtos::port::mt3_dispatch(registry(),local().current,rotate);
#if RTOS_MT3_CHECK
    // Simulation oracle only. It never selects or rewrites the hardware bank.
    rtos::Thread* reference = nullptr;
#if RTOS_SYNC
    auto* incumbent = local().current;
    if (incumbent && incumbent->state == rtos::State::ready && incumbent->preempt_depth)
        reference = incumbent;
    else
#endif
        reference = registry().pick(local().current,rotate);
    if (reference!=next) stop();
#endif
#else
#if RTOS_SYNC
    // IRQ processing and deadlines continue. A fault or exit always wins.
    if (local().current && local().current->preempt_depth &&
        local().current->state == rtos::State::ready) next = local().current;
    else
#endif
        next = registry().pick(local().current, rotate, rtos::cpu_id(), !explicit_yield);
#if RTOS_SMP
    // Only the owner may relinquish its saved frame. The ordinary peer
    // wake below publishes the mobile winner after reserving its substitute.
    const auto& other = cpus[rtos::cpu_id() ^ 1u];
    if (other.current == &other.idle_thread)
        next = registry().balance_idle(next,rtos::cpu_id());
#endif
#endif
    if (!next) next = &local().idle_thread;
#if RTOS_INTEGRITY_CHECK
    verify_thread(*next, cause);
    verify_thread_frame(*next, cause);
#endif
    if (!guard_ok(*next)) stop(rtos::FaultKind::stack_guard, cause, next);
#if RTOS_STARVATION_TICKS
    registry().observe_waits(next, [](unsigned slot) {
        emit(rtos::trace::ev_starvation,slot);
    });
#endif
#if RTOS_BUDGET_WATCHDOG
    // Reset only on voluntary yield/sleep/block; preserve across involuntary preemption.
    if (local().current &&
        (explicit_yield || (next != local().current && local().current->state != rtos::State::ready))) {
        local().current->slice_cycles = 0;
    }
#endif
#if RTOS_METRICS
    ++next->dispatches;
#endif
    local().current = next;
#if RTOS_TRACE
    emit(rtos::trace::ev_dispatch, static_cast<uint32_t>(registry().index_of(*next)));
#endif
#if RTOS_USER_MODE
    if (!rtos::port::user_window(*next)) stop();
#else
    rtos::port::configure_protection(local().current->stack_begin, local().current->stack_bytes);
#endif
#if RTOS_SYNC
    local().reschedule_pending = false;
    local().handling_interrupt = false;
#endif
#if RTOS_MT2_BANKS && !RTOS_MT3
    // The kernel bank remains live through the C++ epilogue. Only mret
    // switches to this thread. ECALL advancement belongs to the hardware.
    rtos::port::select_bank(local().current->resident_bank);
#endif
#if RTOS_MT3
    // Commit the frozen hardware decision directly. The next ordinary trap
    // reloads sp from mscratch, so no C++ caller or stack frame survives.
    asm volatile("mret" ::: "memory");
    __builtin_unreachable();
#else
    auto* resume = local().current->context;
#if RTOS_SMP
    // Only release after publishing the incoming reservation. A blocked caller
    // resumes inside its original critical section, possibly on the other CPU.
    local().current->dispatched = true;
    // Compare the remaining ready set with the peer under the same gate.
    // A null peer is still booting and will select from this registry itself.
    const unsigned peer = rtos::cpu_id() ^ 1u;
    auto* remote = cpus[peer].current;
    // The peer cannot switch inside a preemption scope. Its outermost
    // unlock always reschedules, including when a remote wake raced it.
    // Avoid bouncing IPIs between two locked CPUs with ready waiters.
    if (remote
#if RTOS_SYNC
        && !remote->preempt_depth
#endif
    ) {
        const auto* candidate = registry().pick(nullptr, false, peer);
        if (candidate && (remote == &cpus[peer].idle_thread ||
            Registry::priority(*candidate) > Registry::priority(*remote)))
            rtos::port::send_ipi(peer);
    }
    local().depth = local().current->suspended_depth + 1;
    release();
#endif
    return resume;
#endif
}

#if RTOS_MT3
extern "C" [[noreturn]] void rtos_mt3_trap(uint32_t cause) {
#if !RTOS_SYNC && !RTOS_TICKLESS && !RTOS_BUDGET_WATCHDOG
    // Only an explicit yield preserves the fixed profile's published set.
    // Specialize the same trap body so guards, accounting and the simulation
    // oracle still execute, without carrying the slow path's register pressure.
    if (cause==11 && local().yield_requested && local().current &&
        local().current->state==rtos::State::ready && rtos::port::mt3_ready)
        mt3_trap_body<true>(11);
#endif
    mt3_trap_body<false>(cause);
}
#endif

namespace rtos::detail {
uintptr_t critical_enter() {
    auto state = port::mask_interrupts();
    acquire();
    return state;
}
void critical_leave(uintptr_t state) {
    release();
    port::restore_interrupts(static_cast<port::InterruptState>(state));
}
#if RTOS_INTEGRITY_CHECK
[[noreturn]] void integrity_fault(FaultKind kind, const Thread* culprit) {
    stop(kind, 0u, culprit);
}
void integrity_reseal_thread(Thread& t) {
    if (t.integrity_tag != 0u) {
        t.integrity_tag = integrity::compute_thread_tag(t);
    }
}
#endif
}
#if RTOS_BUILD_FIRMWARE && RTOS_STACK_PROTECTOR
extern "C" [[noreturn]] __attribute__((used)) RTOS_NO_STACK_PROTECTOR void __stack_chk_fail(void) {
    stop(rtos::FaultKind::stack_guard, 0x535350u, local().current);
}
#endif
#if RTOS_SYNC
namespace rtos::detail {
Thread* calling_thread() { return local().running && !local().handling_interrupt && local().current != &local().idle_thread ? local().current : nullptr; }
bool interrupt_context() { return local().handling_interrupt; }
bool synchronization_running() { return local().running; }
Tick synchronization_now() { return registry().now; }
void park_thread() { port::reschedule(); }
void schedule_ready() {
    if (!local().running) return;
    if (local().handling_interrupt) {
        local().reschedule_pending = true;
        return;
    }
    port::reschedule();
}
#if RTOS_HW_SCHED
void hw_sync_thread(const Thread& t) {
    if (t.state == State::blocked) {
        const Tick remaining = static_cast<Tick>(t.wake - registry().now);
        hw_driver.set_wake(t.hw_slot, hw_driver.mtime() + static_cast<uint64_t>(remaining) * local().period);
    }
    sync_hw_slot(t);
}
#endif
} // namespace rtos::detail
#endif
