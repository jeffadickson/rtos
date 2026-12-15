#include "scheduler.hpp"
#include "rtos_port.hpp"
#if RTOS_SMP && RTOS_SMP_PARK
#include "dual_gate.hpp"
#endif
#if RTOS_MT3
#include "mt3.hpp"
#endif
#if RTOS_MT4
#include "mt4.hpp"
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
#include "rtos_user.hpp"
#include "rtos_thread_pool.hpp"
#if RTOS_USER_MODE
extern "C" char _user_start[], _user_end[];
extern "C" __attribute__((section(".user_first"), aligned(4096))) void user_return() { rtos::user::exit(); }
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
constexpr unsigned irq_count = RTOS_MT6 ? 4 : RTOS_IRQ_LINES;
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
#if RTOS_TRACE
        { Lock lock; emit(rtos::trace::ev_idle,0); }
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
#if RTOS_MT63
    // Keep the expected word in a register across all four volatile reads.
    // Otherwise RV32 can rematerialize the 32-bit constant inside the mask.
    uint32_t expected=guard_value;
    asm("" : "+r"(expected));
    return words[0]==expected && words[1]==expected &&
           words[2]==expected && words[3]==expected;
#else
    for (unsigned i = 0; i < (RTOS_HW_PROTECT ? 8u : 4u); ++i) if (words[i] != guard_value) return false;
    return true;
#endif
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
    if (!RTOS_HW_PROTECT || !local().running)
        for (unsigned i = 0; i < (RTOS_HW_PROTECT ? 8u : 4u); ++i)
            static_cast<uint32_t*>(stack)[i] = guard_value;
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
}
Result restart(Thread& t) {
    detail::Critical lock;
    if (!detail::calling_thread()) return Result::context;
    if (!registry().contains(t) || t.pool || !t.entry) return Result::invalid;
#if RTOS_USER_MODE
    if (t.user) return Result::invalid;
#endif
    if (t.generation == UINT32_MAX) return Result::overflow;
    if (!detail::recycle(t,t.entry,t.argument,t.priority,t.name)) return Result::busy;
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
#if RTOS_MT2_BANKS
    // Consume the synthesized frames before the stacks become live. The
    // hardware now owns the continuation, including the interrupted MIE.
    for (unsigned i=0; i<=registry().count; ++i) {
        auto& t = i==registry().count ? local().idle_thread : *registry().threads[i];
        t.resident_bank = static_cast<uint8_t>(i==registry().count ? RTOS_MT2_BANKS : i+1);
#if RTOS_MT62
        // Publish the identity and inclusive SP interval before the PC.
        if (i<registry().count) detail::Scheduler::residents[i]=&t;
        port::select_bank(t.resident_bank);
        asm volatile("csrw 0x7da,%0\ncsrw 0x7db,%1\ncsrw 0x7dc,%2"
            :: "r"(&t),"r"(t.stack_begin+16),"r"(t.stack_begin+t.stack_bytes) : "memory");
#endif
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
    const auto now = time_now();
#if RTOS_METRICS || RTOS_BUDGET_WATCHDOG
    local().boot_time = local().last_account = now;
#endif
    local().deadline = now + local().period;
    arm();
#if RTOS_MT5
#if RTOS_MT66
    // The one-shot vector belongs to this firmware. Install before launch.
    asm volatile("la t0,rtos_mt66_vector\ncsrw 0x7e3,t0" ::: "t0", "memory");
#endif
    // Capture the first absolute mtime compare and the fixed tick stride.
    asm volatile("csrw 0x7d1,%0" :: "r"(local().period) : "memory");
#endif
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

#if RTOS_MT61
// The suspended task keeps its own pointer in its private register bank
// or stack. A direct arrival is masked until both scheduler views agree.
// Ordinary mret has already updated current and accounted the dispatch.
static inline void mt61_arrive(Thread* self, bool grant=false) {
#if RTOS_MT62
    // Hardware already changed banks. The checked build also retains the
    // suspended task pointer as an independent identity oracle.
    Thread* active;
    asm volatile("csrr %0,0x7da" : "=r"(active) :: "memory");
#if RTOS_MT3_CHECK
    if (self!=active) stop();
#endif
    self=active;
#endif
    auto* previous=local().current;
    if (previous==self) return;
    if (!previous || !guard_ok(*previous) || !guard_ok(*self)) stop();
    if (grant) {
        const auto bit=port::mt4_bit(*self);
        if (self->state!=State::sleeping ||
            ((port::mt6_reserved | port::mt3_ready | port::mt4_waiting) & bit)) stop();
#if !RTOS_MT62
        port::mt6_reserved|=bit;
#endif
        port::mt3_ready|=bit;
        self->state=State::ready;
    }
#if RTOS_MT3_CHECK
    if (registry().pick(previous,!grant)!=self) stop();
#endif
#if RTOS_METRICS
    account(time_now());
    ++self->dispatches;
#endif
    local().current=self;
}
#endif

void yield() {
    if (!local().running) return;
    Lock lock;
#if RTOS_MT61
    auto* self=local().current;
    unsigned switched;
    // On fallback the ECALL parks this same continuation. A peer can
    // subsequently switch back here without passing through bank zero.
    asm volatile("csrrwi %0,0x7d8,1" : "=r"(switched) :: "memory");
    if (!switched) {
        local().yield_requested=true;
        port::reschedule();
    }
    mt61_arrive(self);
#else
    local().yield_requested = true;
    port::reschedule();
#endif
}

// Visible time freezes across a masked operation and its scheduling trap.
static Tick visible_ticks() {
#if RTOS_MT5
    Tick stamp;
    asm volatile("csrr %0,0x7d2" : "=r"(stamp) :: "memory");
    return stamp;
#else
    return registry().now;
#endif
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
#if RTOS_MT6
    // The sleeping bank keeps this pointer across the masked reschedule.
    auto* sleeper=local().current;
#endif
    local().current->wake = visible_ticks() + delay;
    local().current->state = State::sleeping;
#if RTOS_BUDGET_WATCHDOG
    local().current->slice_cycles = 0;
#endif
#if RTOS_HW_SCHED
    hw_driver.set_wake(local().current->hw_slot, hw_driver.mtime() + static_cast<uint64_t>(delay) * local().period);
    sync_hw_slot(*local().current);
#endif
    port::reschedule();
#if RTOS_MT6
    // A timer may interrupt idle or another ready application. Reconcile
    // the newly expired set before this continuation restores MIE.
    uint32_t ready;
    asm volatile("csrr %0,0x7d4" : "=r"(ready) :: "memory");
    if (ready) {
        auto& tasks=registry();
        auto* previous=local().current;
        const auto prior=port::mt3_ready;
        const Tick now=visible_ticks();
        const Tick elapsed=now-tasks.now;
        if (!previous || (prior & ~ready) || ready>>tasks.count ||
            (previous!=&local().idle_thread && !(prior & port::mt4_bit(*previous))) ||
            !((ready & ~prior) & port::mt4_bit(*sleeper)) || !elapsed || elapsed>0x7fffffffu ||
            !guard_ok(*previous) || !guard_ok(*sleeper)) stop();
#if RTOS_MT3_CHECK
        tasks.advance(elapsed);
        uint32_t expected=0;
        for (unsigned i=0;i<tasks.count;++i)
            if (tasks.threads[i]->state==State::ready) expected|=uint32_t{1}<<i;
        if (ready!=expected || tasks.pick(previous,true)!=sleeper) stop();
#else
        tasks.now=now;
        for (auto bits=ready & ~prior;bits;bits&=bits-1)
            tasks.threads[__builtin_ctz(bits)]->state=State::ready;
#endif
        port::mt4_waiting&=~ready;
        port::mt3_ready=ready;
#if RTOS_METRICS
        account(time_now());
        ++sleeper->dispatches;
#endif
        local().current=sleeper;
    }
#if RTOS_MT61
    // A direct MEIP also resumes within sleep_for. Its still-armed
    // event bit belongs to wait_external, which must run the callback
    // before reconciling the broadcast. Never credit it a semaphore.
    else if (local().current!=sleeper && !(port::mt4_waiting & port::mt4_bit(*sleeper)))
        mt61_arrive(sleeper,true);
#endif
#endif
    return true;
}

#if RTOS_MT6
// Serialize the command and status read against local interrupt handlers.
// The hardware rejects overflow and underflow without changing the count.
static bool mt6_command(unsigned slot, bool post) {
    if (slot>=4) return false;
    Lock lock;
    unsigned result;
    const unsigned op=slot | (post ? 4u : 0u);
#if RTOS_MT61
    if (post) {
        auto* self=local().current;
        unsigned switched;
        // The WB result belongs to the sender's bank. The receiver
        // may overwrite the shared IO status before this task resumes.
        asm volatile("csrrw %0,0x7d9,%1" : "=r"(switched) : "r"(op) : "memory");
        if (switched) {
            mt61_arrive(self);
            return true;
        }
        asm volatile("csrr %0,0x7d6" : "=r"(result) :: "memory");
    } else
#endif
    asm volatile("csrw 0x7d6,%1\ncsrr %0,0x7d6" : "=r"(result) : "r"(op) : "memory");
    if (post && result) {
        uint32_t status;
        asm volatile("csrr %0,0x7d7" : "=r"(status) :: "memory");
        const auto grant=status & 0x7fffffffu;
        if (grant) {
            if ((grant & (grant-1)) || grant>>registry().count ||
                (grant & (port::mt6_reserved | port::mt3_ready | port::mt4_waiting))) stop();
            auto* receiver=registry().threads[__builtin_ctz(grant)];
            if (receiver->state!=State::sleeping) stop();
#if !RTOS_MT62
            port::mt6_reserved|=grant;
#endif
            port::mt3_ready|=grant;
            receiver->state=State::ready;
            // Bank zero already dispatches after the callback. A task
            // yields immediately when a higher priority was released.
            if (!(status>>31) && detail::Scheduler::priority(*receiver)>detail::Scheduler::priority(*local().current))
                port::reschedule();
        }
    }
    return result!=0;
}

bool hardware_post(unsigned slot) { return mt6_command(slot,true); }
#if RTOS_MT62
uint64_t hardware_task_cycles() {
    uint32_t high,low,again;
    do {
        asm volatile("csrr %0,0x7de\ncsrr %1,0x7dd\ncsrr %2,0x7de"
            : "=r"(high),"=r"(low),"=r"(again) :: "memory");
    } while (high!=again);
    return (uint64_t{high}<<32)|low;
}

// The CSR returns the owner before the serialized operation. The hardware
// tracks donors by bank. The software oracle computes their maximum from
// the registry so checked builds can challenge every scheduling decision.
bool hardware_mutex_lock() {
    for (;;) {
        {
            Lock lock;
            Thread* self;
            asm volatile("csrr %0,0x7da" : "=r"(self) :: "memory");
            if (!local().running || !self || self==&local().idle_thread) return false;
            unsigned owner;
            asm volatile("csrrwi %0,0x7e0,1" : "=r"(owner) :: "memory");
            if (!owner) return true;
            if (owner==self->resident_bank) return false;
            if (owner>registry().count) stop();
            detail::Scheduler::holder=registry().threads[owner-1];
            detail::Scheduler::donors|=port::mt4_bit(*self);
        }
        yield();
    }
}

bool hardware_mutex_unlock() {
    Lock lock;
    Thread* self;
    asm volatile("csrr %0,0x7da" : "=r"(self) :: "memory");
    if (!local().running || !self || self==&local().idle_thread) return false;
    unsigned owner;
    asm volatile("csrrwi %0,0x7e0,2" : "=r"(owner) :: "memory");
    if (owner!=self->resident_bank) return false;
    detail::Scheduler::holder=nullptr;
    detail::Scheduler::donors=0;
    port::reschedule();
    return true;
}
#endif

bool hardware_take(unsigned slot, Tick timeout) {
    if (slot>=4 || timeout>0x7fffffffu) return false;
    if (!timeout) return mt6_command(slot,false);
    Lock lock;
    auto* self=local().current;
    if (!local().running || !self || self==&local().idle_thread) return false;
    if (mt6_command(slot,false)) return true;
    [[maybe_unused]] const auto bit=port::mt4_bit(*self);
    port::mt6_arm_channel=slot+1;
    if (!sleep_for(timeout)) {
        port::mt6_arm_channel=0;
        return false;
    }
    // A post reserved the token at retirement, so never take it twice.
#if RTOS_MT62
    unsigned received;
    asm volatile("csrrw %0,0x7df,zero" : "=r"(received) :: "memory");
#else
    const bool received=(port::mt6_reserved & bit)!=0;
    port::mt6_reserved&=~bit;
#endif
    return received;
}
#endif

#if RTOS_MT4
bool wait_external(Tick timeout) {
    Lock lock;
    auto* t=local().current;
    if (!t || t==&local().idle_thread || !timeout || timeout>0x7fffffffu) return false;
    port::mt4_waiting |= port::mt4_bit(*t);
#if RTOS_MT5
    if (!sleep_for(timeout)) return false;
    // A hardware handoff resumes inside both masks. Handle the level IRQ
    // on the receiver's stack before restoring MIE. No second dispatch.
    unsigned bank;
    asm volatile("csrr %0,0x7d3" : "=r"(bank) :: "memory");
    if (bank) {
        auto* outgoing=local().current;
        auto& irq=local().irq[0];
        if (bank!=t->resident_bank || !outgoing || !irq.handler ||
            !guard_ok(*outgoing) || !guard_ok(*t)) stop();
        irq.handler(irq.context);
#if RTOS_METRICS
        account(time_now());
        ++t->dispatches;
#endif
        // The same edge released every armed waiter, even though only
        // the highest-ranked one was granted the processor.
        const auto released=port::mt4_waiting;
        for (auto bits=released;bits;bits&=bits-1)
            registry().threads[__builtin_ctz(bits)]->state=State::ready;
        port::mt3_ready|=released;
        port::mt4_waiting=0;
#if RTOS_MT3_CHECK
        if (registry().pick(outgoing,false)!=t) stop();
#endif
        local().current=t;
    }
    return true;
#else
    return sleep_for(timeout);
#endif
}
#endif

bool sleep_until(Tick& next_wake, Tick step_ticks) {
    if (!local().running || step_ticks == 0 || step_ticks > 0x7fffffffu) return false;
    Lock lock;
#if RTOS_SYNC && !RTOS_HW_SCHED
    if (local().current->preempt_depth) return false;
#endif
    const Tick target = next_wake + step_ticks;
    next_wake = target;
    const Tick remaining = static_cast<Tick>(target - visible_ticks());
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
    return visible_ticks();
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
    t.priority = priority;
#if RTOS_MT4
    if (local().running) port::mt4_changed=&t;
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
template<bool CachedYield, bool External=false, bool Tail=false>
[[noreturn]] static inline void mt3_trap_body(uint32_t cause) {
    // A separate ordinary MEIP entry lets the compiler fold cause decoding
    // without moving callbacks ahead of visible time or guard validation.
    if constexpr (External) cause=0x8000000bu;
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
#if RTOS_MT66
    // Both chain sites already validated the current stack. No task
    // instruction or clock publication can intervene in bank zero.
    if (!Tail && local().current) {
#else
    if (local().current) {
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
        if (frame) local().current->context = frame;
        if (!guard_ok(*local().current)) stop();
    }
    const bool explicit_yield = local().yield_requested;
    local().yield_requested = false;
    bool rotate = explicit_yield;
#if RTOS_MT64
    bool merged_irq = false;
#endif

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
    if (interrupt) emit(rtos::trace::ev_irq_enter, cause);
    if (!interrupt) {
        if (local().current && frame) {
            rtos::port::resume_after_yield(frame);
#if RTOS_USER_MODE
            if (user) rotate = user_call(*interrupted, frame);
#endif
        }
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
#if !RTOS_MT5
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
#if RTOS_MT4 && !RTOS_MT3_CHECK
        registry().now+=static_cast<rtos::Tick>(elapsed);
#else
        registry().advance(static_cast<rtos::Tick>(elapsed));
#endif
#if RTOS_MT4
        asm volatile("csrw 0x7cd,%0" :: "r"(registry().now) : "memory");
#endif
#endif
#if RTOS_TICKLESS
        local().tickless_armed = false;
#endif
        arm();
#endif
        rotate = (RTOS_ROUND_ROBIN != 0);
#if RTOS_MT64
        // Preserve timer rotation even when the callback wakes a waiter.
        merged_irq = rtos::port::mt64_claim_late();
        if (merged_irq) {
            const unsigned line = rtos::port::mt6_claim();
            if (line >= irq_count || !local().irq[line].handler) stop();
            local().irq[line].handler(local().irq[line].context);
        }
#endif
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
#if RTOS_MT6
        const unsigned line = rtos::port::mt6_claim();
#elif defined(RTOS_NVIC_LINES)
        const unsigned line = cause - 16;
#elif RTOS_CLIC_BASE
        const unsigned line = cause & 4095u;
#elif RTOS_IRQ_LINES > 1
        auto& c = local().controller;
        if (!c.claim) stop();
        const unsigned line = c.claim(c.device);
        if (line) { // A controller may withdraw the interrupt before the claim.
#else
        const unsigned line = 0;
#endif
        if (line >= irq_count || !local().irq[line].handler) stop();
        local().irq[line].handler(local().irq[line].context);
#if RTOS_IRQ_LINES > 1 && !RTOS_CLIC_BASE && !defined(RTOS_NVIC_LINES)
        c.complete(c.device,line);
        }
#endif
        rotate = false;
#if RTOS_MT66
        if constexpr (Tail) {
            unsigned deferred_rotation;
            asm volatile("csrr %0,0x7e3" : "=r"(deferred_rotation));
            rotate=deferred_rotation!=0;
        }
#endif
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
#elif RTOS_MT3
#if RTOS_MT65
    // A blocking ECALL can still have an unpublished semaphore arm.
    // Only a fallback yield and an unclaimed timer may call out here.
    if ((explicit_yield && cause==11) || (!merged_irq && rtos::port::is_tick(cause))) {
        if (rtos::port::mt65_claim_before_select()) {
            const unsigned line=rtos::port::mt6_claim();
            if (line>=irq_count || !local().irq[line].handler) stop();
            local().irq[line].handler(local().irq[line].context);
            merged_irq=true;
        }
    }
    // A callback can change readiness, invalidating the cached selection.
    if (CachedYield && !merged_irq)
#else
    if constexpr (CachedYield)
#endif
        next = rtos::port::mt3_select(registry(),rtos::port::mt3_ready,true);
#if RTOS_MT4
    else
        next = rtos::port::mt4_dispatch(registry(),local().current,rotate,
#if RTOS_MT64
                                        merged_irq ||
#endif
                                        rtos::port::is_external_irq(cause));
#else
    else
        next = rtos::port::mt3_dispatch(registry(),local().current,rotate);
#endif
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
        next = registry().pick(local().current, rotate, rtos::cpu_id());
#if RTOS_SMP
    // Only the owner may relinquish its saved frame. The ordinary peer
    // wake below publishes the mobile winner after reserving its substitute.
    const auto& other = cpus[rtos::cpu_id() ^ 1u];
    if (other.current == &other.idle_thread)
        next = registry().balance_idle(next,rtos::cpu_id());
#endif
#endif
    if (!next) next = &local().idle_thread;
    if (!guard_ok(*next)) stop();
#if RTOS_STARVATION_TICKS
    registry().observe_waits(next, [](unsigned slot) {
        emit(rtos::trace::ev_starvation,slot);
    });
#endif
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

#if RTOS_MT66
// Bank zero keeps the frozen line and starts with a fresh kernel stack.
extern "C" [[noreturn]] void rtos_mt66_trap() {
    mt3_trap_body<false,true,true>(0x8000000bu);
}
#endif
#if RTOS_MT3
extern "C" [[noreturn]] void rtos_mt3_trap(uint32_t cause) {
#if RTOS_MT69
    // A fast post already reserved the token. A nonwinning waiter
    // becomes eligible without rotating the incumbent or posting again.
    if (cause==0x80000010u) {
        unsigned status;
        asm volatile("csrr %0,0x7d7" : "=r"(status) :: "memory");
        const auto grant=status & 0x7fffffffu;
        if (!(status>>31) || !grant || (grant & (grant-1)) ||
            grant>>registry().count ||
            (grant & (rtos::port::mt3_ready | rtos::port::mt4_waiting))) stop();
        auto* waiter=registry().threads[__builtin_ctz(grant)];
        if (waiter->state!=rtos::State::sleeping) stop();
        waiter->state=rtos::State::ready;
        rtos::port::mt3_ready|=grant;
        cause=11; // Internal reschedule only. The interrupted PC is saved.
    }
#endif
#if RTOS_MT5
    const auto stamp=rtos::visible_ticks();
    const auto delta=rtos::Tick(stamp-registry().now);
    if (delta>0x7fffffffu) stop();
#if RTOS_MT63
    if (!delta && rtos::port::is_external_irq(cause)) mt3_trap_body<false,true>(cause);
#endif
    if (delta) {
#if RTOS_MT3_CHECK
        registry().advance(delta);
#else
        registry().now=stamp;
#endif
        mt3_trap_body<false>(cause);
    }
#endif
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
