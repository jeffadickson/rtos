#include "scheduler.hpp"
#include "rtos_port.hpp"
#include "rtos/detail/stack_watermark.hpp"
#if RTOS_SYNC
#include "rtos_sync.hpp"
#include "rtos_mutex.hpp"
#endif
#if RTOS_HW_SCHED
#include "rtos_hw_sched.hpp"
#endif

#include "rtos_trace.hpp"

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
constexpr unsigned irq_count = 1;
#endif
struct IrqSlot { rtos::IrqHandler handler; void* context; };
struct Cpu {
    rtos::Thread idle_thread;
    rtos::Stack<RTOS_IDLE_STACK_BYTES> idle_stack;
    rtos::Thread* current;
    bool running;
    bool yield_requested;
    IrqSlot irq[irq_count];
    rtos::KernelHooks hooks;
#if RTOS_SYNC
    bool handling_interrupt;
    bool reschedule_pending;
#endif
    uint32_t period, clock_hz;
    uint64_t deadline;
#if RTOS_SMP
    unsigned depth;
    uint32_t tick_rate;
#endif
#if RTOS_TICKLESS
    bool tickless_armed;
#endif
#if RTOS_METRICS || RTOS_BUDGET_WATCHDOG
    uint64_t boot_time, last_account;
#endif
};
constinit Cpu cpus[RTOS_CPU_COUNT]{};
Cpu& local() { return cpus[rtos::cpu_id()]; }

struct Registry : rtos::detail::Scheduler {
#if RTOS_BUDGET_WATCHDOG || RTOS_HW_SCHED
    rtos::BudgetFaultHook budget_fault_hook{};
#endif
};
constinit Registry registries[RTOS_SMP ? 1 : RTOS_CPU_COUNT]{};
Registry& registry() { return registries[RTOS_SMP ? 0 : rtos::cpu_id()]; }

#if RTOS_SMP
uint32_t published_hz;
uint64_t shared_deadline;
// FIFO ticket order prevents repeated reacquisition from starving a peer.
unsigned next_ticket, serving;
// IRQs are masked before entry. Nesting belongs to the executing context.
void acquire() {
    if (local().depth++ == 0) {
        const unsigned ticket = __atomic_fetch_add(&next_ticket, 1u, __ATOMIC_RELAXED);
        while (__atomic_load_n(&serving, __ATOMIC_ACQUIRE) != ticket) {}
    }
}
void release() {
    if (--local().depth == 0) (void)__atomic_fetch_add(&serving, 1u, __ATOMIC_RELEASE);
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

[[noreturn]] void stop() {
    if (local().hooks.fatal) local().hooks.fatal(registry().now, rtos::cpu_id());
    rtos::port::halt();
}
void emit(uint16_t event, uint32_t arg) {
#if RTOS_TRACE
    if (local().hooks.event) local().hooks.event(time_now(), event, rtos::cpu_id(), arg);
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
                const uint64_t max_ticks = rtos::port::max_tickless_cycles() / local().period;
                const uint64_t suppress = static_cast<uint64_t>(delay) < max_ticks ? delay : max_ticks;
                if (suppress > 1) {
                    const uint64_t wake_at = local().deadline + (suppress - 1u) * local().period;
                    rtos::port::arm(wake_at);
                    local().tickless_armed = true;
                }
            }
        }
#endif
        rtos::port::idle();
    }
}

// Every synthesized frame enters here; returning application entries finish via exit().
extern "C" [[noreturn]] void rtos_entry() {
    rtos::Thread* self;
    { Lock lock; self = local().current; }
    self->entry(self->argument);
    rtos::exit();
}

bool guard_ok(const rtos::Thread& t) {
#if RTOS_STACK_GUARD
    auto* words = reinterpret_cast<const volatile uint32_t*>(t.stack_begin);
    for (unsigned i = 0; i < 4; ++i) if (words[i] != guard_value) return false;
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
    rtos::detail::paint_stack(static_cast<uint32_t*>(stack), bytes / sizeof(uint32_t));
#endif
    auto* frame = rtos::port::initialize_context(stack, bytes, &rtos_entry);
    t.context = frame;
    t.entry = e;
    t.argument = arg;
    t.priority = priority;
    t.state = rtos::State::ready;
#if RTOS_SYNC
    t.effective_priority = priority;
#endif
    t.name = name;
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
    for (unsigned i = 0; i < 4; ++i) static_cast<uint32_t*>(stack)[i] = guard_value;
#endif
}

#if RTOS_METRICS || RTOS_BUDGET_WATCHDOG
void account(uint64_t now) {
    // Snapshot and trap callers both mask IRQs. Account once to avoid double counting.
    const uint64_t delta = now - local().last_account;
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
        if (registry().budget_fault_hook) registry().budget_fault_hook(*thread, used);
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
        (begin & 15) || (bytes & 15) || bytes > UINTPTR_MAX - begin ||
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
    return true;
}

bool register_external_irq(IrqHandler handler, void* context) {
    return register_external_irq(0, handler, context);
}

bool register_external_irq(unsigned line, IrqHandler handler, void* context) {
    Lock lock;
#if defined(__aarch64__)
    return false; // GIC port currently reserves all peripheral inputs.
#endif
    if (local().running || !handler || line >= irq_count || local().irq[line].handler) return false;
    local().irq[line] = {handler, context};
    return true;
}

bool register_hooks(KernelHooks value) {
    Lock lock;
    if (local().running) return false;
    local().hooks = value;
    return true;
}

uint64_t timer_cycles() { Lock lock; return time_now(); }

#if RTOS_SYNC
bool abort_wait(Thread& t) {
    Lock lock;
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
    return true;
#else
    (void)hook;
    return false;
#endif
}

[[noreturn]] void start(uint32_t hz, uint32_t tick_hz) {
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
#if RTOS_METRICS || RTOS_BUDGET_WATCHDOG
    local().boot_time = local().last_account = now;
#endif
    local().deadline = now + local().period;
    arm();
    port::enable_timer();
    for (unsigned line = 0; line < irq_count; ++line) {
        if (!local().irq[line].handler) continue;
#ifdef RTOS_NVIC_LINES
        port::enable_external_irq(line);
#else
        port::enable_external_irq();
#endif
    }
#if RTOS_SMP
    if (cpu_id() == 0) {
        shared_deadline = local().deadline;
        __atomic_store_n(&published_hz, hz, __ATOMIC_RELEASE);
    }
#endif
#if RTOS_HW_SCHED
    hw_driver.start(local().period, true, RTOS_ROUND_ROBIN != 0);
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
Result notify_locked(Thread& target, uint32_t value, NotifyAction action, bool& should_reschedule) {
    if (!registry().contains(target) || target.state == State::finished || target.state == State::quarantined) {
        return Result::invalid;
    }
    if (action == NotifyAction::set_bits) {
        target.notify_value |= value;
    } else if (action == NotifyAction::overwrite) {
        target.notify_value = value;
    } else {
        target.notify_value += value;
    }
    target.notify_pending = true;
    if (target.state == State::blocked && target.waiting_notify) {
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

Result notify(Thread& target, uint32_t value, NotifyAction action) {
    bool wake = false;
    Result r = Result::context;
    {
        Lock lock;
        if (!local().running || local().handling_interrupt || local().current == &local().idle_thread) return Result::context;
        r = notify_locked(target, value, action, wake);
    }
    if (wake) port::reschedule();
    return r;
}

Result notify_from_isr(Thread& target, uint32_t value, NotifyAction action) {
    Lock lock;
    if (!local().running || !local().handling_interrupt) return Result::context;
    bool wake = false;
    const Result r = notify_locked(target, value, action, wake);
    if (wake) local().reschedule_pending = true;
    return r;
}

Result wait_notification(uint32_t& received, Tick timeout, uint32_t clear_mask) {
    Lock lock;
    if (!local().running || local().handling_interrupt || !local().current || local().current == &local().idle_thread) return Result::context;
    if (timeout > 0x7fffffffu) return Result::invalid;
    if (local().current->notify_pending) {
        received = local().current->notify_value;
        local().current->notify_value &= ~clear_mask;
        local().current->notify_pending = false;
        return Result::ok;
    }
    if (timeout == 0) return Result::empty;
    local().current->wake = registry().now + timeout;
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
        received = local().current->notify_value;
        local().current->notify_value &= ~clear_mask;
        local().current->notify_pending = false;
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
    if (!registry().contains(t) || t.state == State::finished || t.state == State::quarantined) {
        return false;
    }
    t.priority = priority;
#if RTOS_SYNC
    Mutex::priority_changed(t);
#endif
#if RTOS_HW_SCHED
    sync_hw_slot(t);
#endif
    if (local().running) port::reschedule();
    return true;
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
        row.name = t.name;
        row.state = t.state;
        row.priority = t.priority;
        row.effective_priority = detail::Scheduler::priority(t);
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
    constexpr size_t guard_words = RTOS_STACK_GUARD ? 4 : 0;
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

extern "C" uint32_t* rtos_trap(uint32_t* frame, uint32_t cause) {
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
    if (local().current) {
        if (frame) local().current->context = frame;
        if (!guard_ok(*local().current)) stop();
    }
    const bool explicit_yield = local().yield_requested;
    local().yield_requested = false;
    bool rotate = explicit_yield;

    const bool interrupt = !rtos::port::is_yield(cause);
    if (interrupt) emit(rtos::trace::ev_irq_enter, cause);
    if (!interrupt) {
        if (local().current && frame) rtos::port::resume_after_yield(frame);
#if RTOS_TICKLESS
        if (local().tickless_armed) {
            const auto now = time_now();
            const auto elapsed = rtos::detail::elapsed_ticks(now, local().deadline, local().period);
            if (elapsed > 0x7fffffffu) stop();
            if (elapsed > 0) {
                local().deadline += elapsed * local().period;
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
        if (elapsed > 0x7fffffffu) stop();
#if defined(RTOS_ARM_STRESS_WITNESS) && RTOS_ARM_STRESS_WITNESS
        rtos_arm_stress_tick(frame, elapsed);
#endif
        local().deadline += elapsed * local().period;
#if RTOS_SMP
        // Per-CPU preemption timers share one logical timebase.
        const auto global_ticks = rtos::detail::elapsed_ticks(now, shared_deadline, local().period);
        if (global_ticks > 0x7fffffffu) stop();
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
            if (elapsed > 0x7fffffffu) stop();
            if (elapsed > 0) {
                local().deadline += elapsed * local().period;
                registry().advance(static_cast<rtos::Tick>(elapsed));
            }
            local().tickless_armed = false;
            arm();
        }
#endif
#ifdef RTOS_NVIC_LINES
        const unsigned line = cause - 16;
#else
        const unsigned line = 0;
#endif
        if (line >= irq_count || !local().irq[line].handler) stop();
        local().irq[line].handler(local().irq[line].context);
        rotate = false;
    } else {
        stop();
    }

#if RTOS_METRICS || RTOS_BUDGET_WATCHDOG
    // Account trap work to the interrupted thread; restore/entry overhead belongs to the next.
    account(time_now());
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
#else
    next = registry().pick(local().current, rotate, rtos::cpu_id());
#endif
    if (!next) next = &local().idle_thread;
    if (!guard_ok(*next)) stop();
#if RTOS_BUDGET_WATCHDOG
    if (next != local().current && local().current) local().current->slice_cycles = 0;
#endif
#if RTOS_METRICS
    ++next->dispatches;
#endif
    local().current = next;
#if RTOS_TRACE
    emit(rtos::trace::ev_dispatch, static_cast<uint32_t>(registry().index_of(*next)));
#endif
    rtos::port::configure_protection(local().current->stack_begin, local().current->stack_bytes);
#if RTOS_SYNC
    local().reschedule_pending = false;
    local().handling_interrupt = false;
#endif
    auto* resume = local().current->context;
#if RTOS_SMP
    // Only release after publishing the incoming reservation. A blocked caller
    // resumes inside its original critical section, possibly on the other CPU.
    local().current->dispatched = true;
    // Compare the remaining ready set with the peer under the same gate.
    // A null peer is still booting and will select from this registry itself.
    const unsigned peer = rtos::cpu_id() ^ 1u;
    auto* remote = cpus[peer].current;
    if (remote) {
        const auto* candidate = registry().pick(nullptr, false, peer);
        if (candidate && (remote == &cpus[peer].idle_thread ||
            Registry::priority(*candidate) > Registry::priority(*remote)))
            rtos::port::send_ipi(peer);
    }
    local().depth = local().current->suspended_depth + 1;
    release();
#endif
    return resume;
}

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
}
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
