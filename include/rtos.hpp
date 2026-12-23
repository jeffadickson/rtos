#pragma once
/** @file rtos.hpp
 * @brief Static thread API; see the Sphinx API and metrics chapters.
 * All functions below are main/application-thread APIs, never peripheral-ISR APIs.
 * Objects, stacks, arguments and borrowed names must outlive kernel execution.
 */
#include <stddef.h>
#include <stdint.h>
#include "rtos_config.hpp"
#include "rtos_wait.hpp"

namespace rtos {
/// Dense processor index, zero on a single processor. May change across preemption.
unsigned cpu_id();
#if RTOS_SMP
/// Set a nonempty two-CPU eligibility mask after create and before start.
bool set_affinity(Thread&, uint8_t mask);
/// Join the boot CPU's sealed scheduler after start() publishes its clock.
[[noreturn]] void start_secondary();
#endif
using Entry = void (*)(void*);
using IrqHandler = void (*)(void*);
using Tick = uint32_t;
#if RTOS_TIMER_64
using TimeCycles = uint64_t;
#else
using TimeCycles = uint32_t;
#endif
enum class State : uint8_t { unused, ready, sleeping, finished, blocked, quarantined };
/** @brief Permanent thread control block, default-initialized before create().
 * Fields are kernel-owned after registration; use set_priority() and snapshot()
 * rather than editing or concurrently inspecting them. The running thread is
 * represented as ready. A finished or quarantined thread keeps its reserved
 * storage forever.
 */
struct Thread {
    /// Saved frame belongs to the port; entry/argument are the application call.
    uint32_t* context{};
#if RTOS_MT2_BANKS
    uint8_t resident_bank{}; // immutable after boot, independent of ready order
#endif
#if RTOS_THREAD_POOL
    const void* pool{};
    size_t pool_extent{}; // Includes free-list metadata and alignment padding.
    uint32_t generation{};
#endif
#if RTOS_USER_MODE
    bool user{};
    uint32_t fault_cause{};
    // Diagnostic only. Some traps and implementations omit the address.
    uintptr_t fault_address{};
    bool fault_address_valid{};
#if defined(__aarch64__)
    // The shared exception stack must be released before a user task migrates.
    alignas(16) uint32_t user_frame[68]{};
#endif
#endif
#if RTOS_HW_PROTECT && defined(__riscv)
    // Trap frames live in privileged storage even for a forged user SP.
    alignas(16) uint32_t saved[36]{};
#endif
#if RTOS_SMP
    uint8_t affinity{3};       // Boot mask, bit n permits execution on CPU n.
    unsigned suspended_depth{}; // Critical nesting travels with a migrated frame.
    bool dispatched{};         // Reserved by exactly one CPU while running.
#endif
    Entry entry{};
    void* argument{};
    Tick wake{};
#if RTOS_STARVATION_TICKS
    Tick ready_since{}; // First scheduling observation of this undispatched wait.
    bool tracking_wait{}, wait_reported{};
#endif
    /// Base priority: larger numbers win. Effective priority includes donations.
    uint8_t priority{};
    /// Preemption-Threshold ceiling (>= priority). Threads with priority <= ceiling cannot preempt.
    uint8_t preemption_threshold{};
#if RTOS_SYNC && !RTOS_HW_SCHED
    uint8_t preempt_depth{}; // Remains local to this thread across IRQs.
#endif
#if RTOS_SYNC
    uint8_t effective_priority{};
    detail::WaitNode wait{};
    /// Intrusive ownership/wait links are valid only under the scheduler lock.
    Mutex* owned_mutexes{};
    Mutex* waiting_mutex{};
    uint8_t held_mutexes{};
    /// Direct-to-task 32-bit notification state (zero extra kernel objects).
    uint32_t notify_value{};
    bool notify_pending{};
    bool waiting_notify{};
#if RTOS_NOTIFY_SLOTS > 1
    uint8_t waiting_slot{};
    uint32_t extra_values[RTOS_NOTIFY_SLOTS-1]{};
    bool extra_pending[RTOS_NOTIFY_SLOTS-1]{};
#endif
#endif
    State state{State::unused};
#if RTOS_HW_SCHED
    uint8_t hw_slot{};
#endif
#if RTOS_THREAD_NAMES
    const char* name{}; // Borrowed immutable string; must outlive the kernel.
#endif
    uintptr_t stack_begin{};
    size_t stack_bytes{};
#if RTOS_METRICS
    /// Timer residency and dispatch totals; includes attributed trap overhead.
    uint64_t runtime_cycles{};
    uint64_t dispatches{};
#endif
#if RTOS_BUDGET_WATCHDOG
    /// Maximum continuous execution cycles before quarantine (0 = unlimited).
    uint64_t budget_cycles{};
    uint64_t slice_cycles{};
#endif
#if RTOS_INTEGRITY_CHECK
    /// Boot-cookie-mangled entry/saved-PC copies and keyed tags for TCB & frame verification.
    uintptr_t mangled_entry{};
    uintptr_t mangled_saved_pc{};
    uint32_t frame_integrity_tag{};
    uint32_t integrity_tag{};
#endif
};
using BudgetFaultHook = void (*)(const Thread&, uint64_t used_cycles);
#if RTOS_SYNC
/// Direct-to-task notification update policy.
enum class NotifyAction : uint8_t { set_bits, overwrite, increment };
#endif
/** @brief Boot-owned, ABI-aligned stack; Bytes includes the initial saved frame.
 * The compile-time minimum is a layout check, not a proven application bound.
 * Budget call chains, formatter scratch and trap/C++ handler use separately.
 */
template<size_t Bytes> struct alignas(RTOS_HW_PROTECT ? 32 : 16) Stack {
    static_assert(Bytes >= 512 && Bytes % 16 == 0);
    uint32_t words[Bytes / 4]{};
};
/** @brief Register a thread at boot without allocating or running its entry.
 * @param priority Base priority in 0..255; larger values take precedence.
 * @param stack Permanent writable storage, aligned to 16 bytes.
 * @param bytes Storage extent: at least 512 bytes and a multiple of 16.
 * @param name Optional borrowed immutable diagnostic name.
 * @return false on a sealed/full registry, invalid input or storage overlap;
 * failure does not modify the candidate or registry. Actual pointer validity
 * and argument lifetime remain the caller's responsibility.
 */
bool create(Thread&, Entry, void*, uint8_t priority, void* stack, size_t bytes,
            const char* name = nullptr);
template<size_t N>
bool create(Thread& t, Entry e, void* arg, uint8_t p, Stack<N>& s, const char* name = nullptr) {
    return create(t, e, arg, p, s.words, N, name);
}
/** @brief Register a boot-static handler on peripheral input zero.
 * Must be called before start(). The handler runs in interrupt context and may
 * invoke *_from_isr() primitives; any woken higher-priority thread is scheduled
 * immediately upon IRQ exit without waiting for the next timer tick.
 */
bool register_external_irq(IrqHandler handler, void* context = nullptr);
/// NVIC lines 0..31 on MPS2. A single machine interrupt input uses line zero.
bool register_external_irq(unsigned line, IrqHandler handler, void* context);
/// NVIC uses subpriorities 0..3. Routed RV32 sources use board priority encoding.
bool register_external_irq(unsigned line, IrqHandler handler, void* context, uint8_t priority);
#if RTOS_IRQ_LINES > 1 && !RTOS_CLIC_BASE
/// Boot-owned controller adapter. Claim returns zero on a spurious interrupt.
struct IrqController {
    void* device;
    bool (*enable)(void*, unsigned, uint8_t);
    unsigned (*claim)(void*);
    void (*complete)(void*, unsigned);
};
bool register_irq_controller(IrqController);
#endif
#if RTOS_SYNC && !RTOS_HW_SCHED
/// Prevent local thread preemption until the outer scope exits. IRQs remain live.
/// Blocking operations fail in this scope. Never use it to protect shared SMP data.
class PreemptLock {
    Thread* owner_{};
public:
    PreemptLock();
    ~PreemptLock();
    PreemptLock(const PreemptLock&) = delete;
    PreemptLock& operator=(const PreemptLock&) = delete;
    bool acquired() const { return owner_ != nullptr; }
};
#endif
/// Classification of fatal kernel traps reported through KernelHooks::fatal_report.
enum class FaultKind : uint8_t {
    none = 0,
    stack_guard = 1,
    budget_overrun = 2,
    unhandled_trap = 3,
    clock_overrun = 4,
    irq_fault = 5,
    kernel_invariant = 6,
    control_block_corrupt = 7,
    pointer_corrupt = 8
};
/// Diagnostic record captured by the kernel immediately before halting.
struct FaultReport {
    Tick tick{};
    unsigned cpu{};
    FaultKind kind{FaultKind::none};
    uint32_t thread_slot{UINT32_MAX};
    uint32_t cause{};
    const char* thread_name{};
};
/// Hooks run serialized in trap context. No blocking, re-entry or allocation.
struct KernelHooks {
    void (*event)(uint64_t cycles, uint16_t event_id, unsigned cpu, uint32_t argument){};
    void (*fatal)(Tick now, unsigned cpu){};
    void (*fatal_report)(const FaultReport& report){};
};
bool register_hooks(KernelHooks hooks);
#if RTOS_SYNC
/// Cancel a sleep or pending IPC wait without manufacturing a successful grant.
bool abort_wait(Thread&);
#endif
/** @brief Configure a per-thread continuous execution budget (WCET watchdog).
 * Requires RTOS_BUDGET_WATCHDOG=1; returns false when disabled or unregistered.
 * Zero disables enforcement for that thread. Overrun transitions the thread to
 * State::quarantined and abandons owned mutexes with Result::owner_dead.
 */
bool set_execution_budget(Thread&, uint64_t max_slice_cycles);
/** @brief Register an optional boot-time supervisor hook for WCET overruns. */
bool register_budget_fault_hook(BudgetFaultHook hook);
/** @brief Seal registration, install the timer/vector and dispatch; never returns.
 * clock_hz is the real machine-timer frequency, not a measured CPU-usage value.
 * Zero tick rate, clock below tick rate, repeated start or private-idle storage
 * conflict halts. Zero application threads is valid. No runtime constructors run.
 */
[[noreturn]] void start(uint32_t clock_hz, uint32_t tick_hz = RTOS_TICK_HZ);
#if RTOS_THREAD_POOL
/// Restart the same trusted permanent job. Raw references identify this
/// logical task across restarts. Use ThreadPool handles for unrelated jobs.
detail::WaitResult restart(Thread&);
#endif
/// Reconsider priorities and rotate equal-priority peers; a no-op before start.
void yield();
// Zero yields. Delays must be <= INT32_MAX ticks. Returns false for invalid delay.
bool sleep_for(Tick ticks);
/** @brief Drift-free periodic sleep: advances next_wake by period and sleeps until due.
 * Period must be in 1..INT32_MAX. If next_wake is already reached, advances next_wake
 * and returns true immediately without blocking.
 */
bool sleep_until(Tick& next_wake, Tick period);
#if RTOS_SYNC
/// Index zero retains the original API. A waiter selects exactly one slot.
detail::WaitResult notify_at(Thread&, unsigned index, uint32_t, NotifyAction = NotifyAction::set_bits);
detail::WaitResult notify_at_from_isr(Thread&, unsigned index, uint32_t, NotifyAction = NotifyAction::set_bits);
detail::WaitResult wait_notification_at(unsigned index, uint32_t&, Tick timeout = 0, uint32_t clear_mask = UINT32_MAX);
/// Deliver a lightweight 32-bit direct-to-task notification from thread context.
detail::WaitResult notify(Thread& target, uint32_t value, NotifyAction action = NotifyAction::set_bits);
/// Deliver a lightweight 32-bit direct-to-task notification from ISR context.
detail::WaitResult notify_from_isr(Thread& target, uint32_t value, NotifyAction action = NotifyAction::set_bits);
/// Wait at most timeout ticks for a direct-to-task notification; clears selected bits on receipt.
detail::WaitResult wait_notification(uint32_t& received, Tick timeout = 0, uint32_t clear_mask = 0xFFFFFFFFu);
#endif
/// Read the wrapping logical tick count under IRQ masking; zero before start.
Tick ticks();
/// Monotonic timer cycles, in start() clock units.
TimeCycles timer_cycles();
/// Finish the caller permanently; owned mutexes become explicitly owner-dead.
[[noreturn]] void exit();
// Boot-registered threads only; reconsiders priorities immediately without rotating peers.
bool set_priority(Thread&, uint8_t priority);
/** @brief Configure a thread's ThreadX-style Preemption-Threshold ceiling (>= base priority).
 * Threads with effective priority <= threshold cannot preempt this thread on ticks or IRQs.
 * Explicit yield(), sleep(), and blocking waits still surrender the CPU.
 */
bool set_preemption_threshold(Thread& thread, uint8_t threshold, uint8_t* old_threshold = nullptr);
/** @brief Configure the calling thread's Preemption-Threshold ceiling. */
bool set_preemption_threshold(uint8_t threshold, uint8_t* old_threshold = nullptr);
/** @brief Read a thread's configured Preemption-Threshold ceiling (zero if unregistered). */
uint8_t preemption_threshold(const Thread& thread);
/// RAII scope that raises the calling thread's preemption threshold and restores it on exit.
class PreemptionThresholdGuard {
    uint8_t previous_{};
    bool active_{};
public:
    explicit PreemptionThresholdGuard(uint8_t threshold);
    ~PreemptionThresholdGuard();
    PreemptionThresholdGuard(const PreemptionThresholdGuard&) = delete;
    PreemptionThresholdGuard& operator=(const PreemptionThresholdGuard&) = delete;
    bool active() const { return active_; }
    uint8_t previous() const { return previous_; }
};
struct ThreadInfo {
    /// Borrowed identities and names remain valid for the kernel lifetime.
    const Thread* id{};
#if RTOS_THREAD_POOL
    uint32_t generation{};
#endif
#if RTOS_USER_MODE
    bool user{};
    uint32_t fault_cause{};
    // Diagnostic only. Some traps and implementations omit the address.
    uintptr_t fault_address{};
    bool fault_address_valid{};
#endif
    const char* name{};
    State state{};
    uint8_t priority{}, effective_priority{};
    bool current{}, idle{}, guard_ok{};
    size_t stack_bytes{};
    uint64_t runtime_cycles{}, dispatches{};
    uint8_t preemption_threshold{};
};
struct SystemInfo {
    Tick ticks{};
    uint32_t clock_hz{}, timer_period_cycles{};
    uint64_t elapsed_cycles{};
    size_t required_threads{}, written_threads{};
    bool metrics_enabled{};
};
/** @brief Copy coherent diagnostics into caller-owned storage under IRQ masking.
 * Idle is the final row after start. Null/zero output returns the required count;
 * a short buffer is valid and reports written_threads separately. Names are
 * borrowed, not copied. Disabled metrics return zero counters, not fake usage.
 */
SystemInfo snapshot(ThreadInfo* output, size_t capacity);
/** @brief Explicit stack-paint observation, separate from ordinary snapshots.
 * used_bytes includes the guard reservation and initial context frame; with an
 * incomplete scan it is an upper estimate of the paint-derived use. Paint can
 * match real data and does not prove headroom or account for untouched reserved
 * stack frames. inspected_bytes excludes the separate four-word guard check.
 */
struct StackUsage {
    size_t capacity_bytes{},inspected_bytes{},untouched_bytes{},used_bytes{};
    bool watermark_enabled{},complete{},guard_ok{};
};
/** @brief Inspect a registered stack under the local interrupt mask.
 * At most floor(budget_bytes/4) paint words plus four guard words are read. No
 * allocation, scheduling or rescan is hidden in this call. The default 256-byte
 * budget can produce an incomplete observation. Full scans require an explicit
 * larger budget and corresponding interrupt-latency allowance. Invalid identities
 * leave output unchanged. Disabled watermarking returns metadata with zero usage.
 */
bool stack_usage(const Thread&,StackUsage& output,size_t budget_bytes=256);
}
