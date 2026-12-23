/**
 * @file tx_nexrt_firmware.cpp
 * @brief Freestanding zero-heap ThreadX API backend on top of NexRT kernel primitives.
 *
 * Uses only fixed constinit .bss/.data pools (no heap, no placement-new, no static
 * constructors). Also provides rtos::tx_compat::sync_thread_viewer() so OpenOCD,
 * J-Link, and GDB ThreadX thread-viewer plugins inspect native NexRT threads.
 */
#include "tx_api.h"
#include "rtos.hpp"
#include "rtos_port.hpp"
#if RTOS_SYNC
#include "rtos_mutex.hpp"
#include "rtos_sync.hpp"
#endif
#include <string.h>

namespace {

constexpr unsigned kMaxTxThreads   = 8u;
constexpr unsigned kMaxTxMutexes   = 16u;
constexpr unsigned kMaxTxSems      = 16u;
constexpr unsigned kMaxTxEvents    = 16u;
constexpr unsigned kMaxTxTimers    = 16u;
constexpr ULONG    kMaxNexrtWait   = 0x3FFFFFFFu;

constexpr uint8_t tx_prio_to_nexrt(UINT p) {
    return p < TX_MAX_PRIORITIES ? static_cast<uint8_t>(255u - p) : static_cast<uint8_t>(224u);
}

struct ThreadSlot {
    rtos::Thread tcb{};
    TX_THREAD* owner{};
    bool used{};
};

constinit ThreadSlot g_threads[kMaxTxThreads]{};
#if RTOS_SYNC
constinit rtos::Mutex g_mutexes[kMaxTxMutexes]{};
constinit bool g_mutex_used[kMaxTxMutexes]{};
constinit rtos::Semaphore g_sems[kMaxTxSems]{
    {0, UINT32_MAX}, {0, UINT32_MAX}, {0, UINT32_MAX}, {0, UINT32_MAX},
    {0, UINT32_MAX}, {0, UINT32_MAX}, {0, UINT32_MAX}, {0, UINT32_MAX},
    {0, UINT32_MAX}, {0, UINT32_MAX}, {0, UINT32_MAX}, {0, UINT32_MAX},
    {0, UINT32_MAX}, {0, UINT32_MAX}, {0, UINT32_MAX}, {0, UINT32_MAX}
};
constinit bool g_sem_used[kMaxTxSems]{};
constinit rtos::EventFlags g_events[kMaxTxEvents]{};
constinit bool g_event_used[kMaxTxEvents]{};
#endif
constinit TX_TIMER* g_timers[kMaxTxTimers]{};

/* Native-thread shadow nodes for OpenOCD/J-Link ThreadX thread-viewer plugins. */
constinit TX_THREAD g_viewer_nodes[RTOS_MAX_THREADS + 1u]{};
constinit unsigned g_viewer_count = 0u;

TX_THREAD* thread_from_nexrt(const rtos::Thread* t) {
    for (unsigned i = 0; i < kMaxTxThreads; ++i) {
        if (g_threads[i].used && &g_threads[i].tcb == t) return g_threads[i].owner;
    }
    return nullptr;
}

void tx_thread_trampoline(void* arg) {
    auto* tx = static_cast<TX_THREAD*>(arg);
    _tx_thread_current_ptr = tx;
    tx->tx_thread_state = TX_READY;
    if (tx->tx_thread_entry) tx->tx_thread_entry(tx->tx_thread_entry_parameter);
    tx->tx_thread_state = TX_COMPLETED;
}

ULONG& slot_index(unsigned char backend[]) {
    return *reinterpret_cast<ULONG*>(backend);
}

TX_THREAD* find_current_tx() {
    auto* cur = rtos::detail::calling_thread();
    if (cur) {
        if (auto* tx = thread_from_nexrt(cur)) return tx;
    }
    return _tx_thread_current_ptr;
}

} // namespace

namespace rtos::tx_compat {

/**
 * @brief Mirror native NexRT ThreadInfo snapshots into ThreadX debugger viewer globals
 *        (`_tx_thread_created_ptr`, `_tx_thread_current_ptr`, `_tx_thread_created_count`).
 */
void sync_thread_viewer() {
    ThreadInfo rows[RTOS_MAX_THREADS + 1u]{};
    const auto info = snapshot(rows, RTOS_MAX_THREADS + 1u);
    TX_INTERRUPT_SAVE_AREA
    TX_DISABLE
    /* Remove prior shadow viewer nodes only; keep real TX_THREAD objects intact. */
    for (unsigned i = 0; i < g_viewer_count; ++i) {
        _tx_nexrt_unregister_thread_node(&g_viewer_nodes[i]);
    }
    g_viewer_count = 0u;
    TX_THREAD* active = _tx_thread_current_ptr;
    for (size_t i = 0; i < info.written_threads && i < RTOS_MAX_THREADS + 1u; ++i) {
        if (thread_from_nexrt(rows[i].id) != nullptr) continue;
        TX_THREAD& n = g_viewer_nodes[g_viewer_count++];
        memset(&n, 0, sizeof(n));
        n.tx_thread_id = TX_THREAD_ID;
        n.tx_thread_name = rows[i].name ? rows[i].name : (rows[i].idle ? "idle" : "thread");
        n.tx_thread_priority = static_cast<UINT>(255u - rows[i].effective_priority);
        n.tx_thread_preempt_threshold = static_cast<UINT>(255u - rows[i].preemption_threshold);
        n.tx_thread_stack_size = static_cast<ULONG>(rows[i].stack_bytes);
        n.tx_thread_run_count = static_cast<ULONG>(rows[i].dispatches);
        n.tx_thread_state = rows[i].state == State::ready ? TX_READY :
                            rows[i].state == State::sleeping ? TX_SLEEP :
                            rows[i].state == State::blocked ? TX_SUSPENDED :
                            rows[i].state == State::finished ? TX_COMPLETED : TX_TERMINATED;
        _tx_nexrt_register_thread_node(&n);
        if (rows[i].current) active = &n;
    }
    _tx_thread_current_ptr = active;
    TX_RESTORE
}

} // namespace rtos::tx_compat

extern "C" {

ULONG tx_nexrt_irq_disable(void) {
    return static_cast<ULONG>(rtos::port::mask_interrupts());
}

void tx_nexrt_irq_restore(ULONG saved_state) {
    rtos::port::restore_interrupts(static_cast<rtos::port::InterruptState>(saved_state));
}

ULONG tx_nexrt_system_state(void) {
    return _tx_thread_system_state;
}

UINT tx_thread_create(TX_THREAD* thread_ptr, TX_NAME_CONST CHAR* name_ptr,
                      VOID (*entry_function)(ULONG), ULONG entry_input,
                      VOID* stack_start, ULONG stack_size,
                      UINT priority, UINT preempt_threshold,
                      ULONG time_slice, UINT auto_start) {
    if (!thread_ptr || !entry_function || !stack_start) return TX_PTR_ERROR;
    if (stack_size < TX_MINIMUM_STACK) return TX_SIZE_ERROR;
    if (priority >= TX_MAX_PRIORITIES || preempt_threshold > priority) return TX_PRIORITY_ERROR;

    unsigned idx = kMaxTxThreads;
    {
        TX_INTERRUPT_SAVE_AREA
        TX_DISABLE
        for (unsigned i = 0; i < kMaxTxThreads; ++i) {
            if (!g_threads[i].used) { g_threads[i].used = true; idx = i; break; }
        }
        TX_RESTORE
    }
    if (idx == kMaxTxThreads) return TX_NO_MEMORY;

    memset(thread_ptr, 0, sizeof(*thread_ptr));
    thread_ptr->tx_thread_id = TX_THREAD_ID;
    thread_ptr->tx_thread_name = name_ptr ? name_ptr : "tx_thread";
    thread_ptr->tx_thread_entry = entry_function;
    thread_ptr->tx_thread_entry_parameter = entry_input;
    thread_ptr->tx_thread_stack_start = stack_start;
    thread_ptr->tx_thread_stack_size = stack_size;
    thread_ptr->tx_thread_stack_end = static_cast<UCHAR*>(stack_start) + stack_size;
    thread_ptr->tx_thread_stack_ptr = stack_start;
    thread_ptr->tx_thread_priority = priority;
    thread_ptr->tx_thread_user_priority = priority;
    thread_ptr->tx_thread_preempt_threshold = preempt_threshold;
    thread_ptr->tx_thread_time_slice = time_slice;
    thread_ptr->tx_thread_new_time_slice = time_slice;
    thread_ptr->tx_thread_state = auto_start ? TX_READY : TX_SUSPENDED;
    thread_ptr->tx_thread_created_flag = 1u;
    slot_index(thread_ptr->tx_thread_backend) = idx;
    g_threads[idx].owner = thread_ptr;
    thread_ptr->tx_thread_nexrt_impl = &g_threads[idx].tcb;

    if (!rtos::create(g_threads[idx].tcb, &tx_thread_trampoline, thread_ptr,
                      tx_prio_to_nexrt(priority), stack_start, stack_size,
                      thread_ptr->tx_thread_name)) {
        g_threads[idx].used = false;
        g_threads[idx].owner = nullptr;
        return TX_THREAD_ERROR;
    }
    if (preempt_threshold < priority) {
        (void)rtos::set_preemption_threshold(g_threads[idx].tcb, tx_prio_to_nexrt(preempt_threshold));
    }
    _tx_nexrt_register_thread_node(thread_ptr);
    TX_TRACE_IN_LINE_INSERT(TX_TRACE_THREAD_CREATE, thread_ptr, priority, stack_start, stack_size, TX_TRACE_INTERNAL_EVENTS);
    return TX_SUCCESS;
}

UINT tx_thread_delete(TX_THREAD* thread_ptr) {
    if (!thread_ptr || thread_ptr->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
    _tx_nexrt_unregister_thread_node(thread_ptr);
    thread_ptr->tx_thread_id = 0u;
    return TX_SUCCESS;
}

TX_THREAD* tx_thread_identify(VOID) { return find_current_tx(); }

UINT tx_thread_info_get(TX_THREAD* thread_ptr, CHAR** name, UINT* state, ULONG* run_count,
                        UINT* priority, UINT* preemption_threshold, ULONG* time_slice,
                        TX_THREAD** next_thread, TX_THREAD** next_suspended_thread) {
    if (!thread_ptr || thread_ptr->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
    if (name) *name = const_cast<CHAR*>(thread_ptr->tx_thread_name);
    if (state) *state = thread_ptr->tx_thread_state;
    if (run_count) *run_count = thread_ptr->tx_thread_run_count;
    if (priority) *priority = thread_ptr->tx_thread_priority;
    if (preemption_threshold) *preemption_threshold = thread_ptr->tx_thread_preempt_threshold;
    if (time_slice) *time_slice = thread_ptr->tx_thread_time_slice;
    if (next_thread) *next_thread = thread_ptr->tx_thread_created_next;
    if (next_suspended_thread) *next_suspended_thread = nullptr;
    return TX_SUCCESS;
}

UINT tx_thread_preemption_change(TX_THREAD* thread_ptr, UINT new_threshold, UINT* old_threshold) {
    if (!thread_ptr || thread_ptr->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
    if (new_threshold > thread_ptr->tx_thread_priority) return TX_THRESH_ERROR;
    if (old_threshold) *old_threshold = thread_ptr->tx_thread_preempt_threshold;
    thread_ptr->tx_thread_preempt_threshold = new_threshold;
    if (auto* t = static_cast<rtos::Thread*>(thread_ptr->tx_thread_nexrt_impl)) {
        (void)rtos::set_preemption_threshold(*t, tx_prio_to_nexrt(new_threshold));
    }
    TX_TRACE_IN_LINE_INSERT(TX_TRACE_THREAD_PREEMPTION_CHANGE, thread_ptr, new_threshold,
                            old_threshold ? *old_threshold : 0u, thread_ptr->tx_thread_state,
                            TX_TRACE_INTERNAL_EVENTS);
    return TX_SUCCESS;
}

UINT tx_thread_priority_change(TX_THREAD* thread_ptr, UINT new_priority, UINT* old_priority) {
    if (!thread_ptr || thread_ptr->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
    if (new_priority >= TX_MAX_PRIORITIES) return TX_PRIORITY_ERROR;
    if (old_priority) *old_priority = thread_ptr->tx_thread_priority;
    thread_ptr->tx_thread_priority = new_priority;
    if (thread_ptr->tx_thread_preempt_threshold > new_priority) {
        thread_ptr->tx_thread_preempt_threshold = new_priority;
    }
    if (auto* t = static_cast<rtos::Thread*>(thread_ptr->tx_thread_nexrt_impl)) {
        (void)rtos::set_priority(*t, tx_prio_to_nexrt(new_priority));
    }
    return TX_SUCCESS;
}

UINT tx_thread_relinquish(VOID) { rtos::yield(); return TX_SUCCESS; }
UINT tx_thread_reset(TX_THREAD* thread_ptr) { return thread_ptr ? TX_SUCCESS : TX_THREAD_ERROR; }
UINT tx_thread_resume(TX_THREAD* thread_ptr) {
    if (!thread_ptr || thread_ptr->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
    thread_ptr->tx_thread_state = TX_READY;
    return TX_SUCCESS;
}
UINT tx_thread_sleep(ULONG timer_ticks) {
    while (timer_ticks > 0u) {
        const ULONG chunk = timer_ticks > kMaxNexrtWait ? kMaxNexrtWait : timer_ticks;
        if (!rtos::sleep_for(static_cast<rtos::Tick>(chunk))) return TX_CALLER_ERROR;
        timer_ticks -= chunk;
    }
    return TX_SUCCESS;
}
UINT tx_thread_suspend(TX_THREAD* thread_ptr) {
    if (!thread_ptr || thread_ptr->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
    thread_ptr->tx_thread_state = TX_SUSPENDED;
    return TX_SUCCESS;
}
UINT tx_thread_terminate(TX_THREAD* thread_ptr) {
    if (!thread_ptr || thread_ptr->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
    thread_ptr->tx_thread_state = TX_TERMINATED;
    return TX_SUCCESS;
}
UINT tx_thread_wait_abort(TX_THREAD* thread_ptr) {
    if (!thread_ptr || thread_ptr->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
#if RTOS_SYNC
    if (auto* t = static_cast<rtos::Thread*>(thread_ptr->tx_thread_nexrt_impl)) {
        (void)rtos::abort_wait(*t);
    }
#endif
    return TX_SUCCESS;
}

/* ---------- Mutex ---------- */

UINT tx_mutex_create(TX_MUTEX* mutex_ptr, TX_NAME_CONST CHAR* name_ptr, UINT inherit) {
#if RTOS_SYNC
    if (!mutex_ptr) return TX_MUTEX_ERROR;
    unsigned idx = kMaxTxMutexes;
    TX_INTERRUPT_SAVE_AREA
    TX_DISABLE
    for (unsigned i = 0; i < kMaxTxMutexes; ++i) {
        if (!g_mutex_used[i]) { g_mutex_used[i] = true; idx = i; break; }
    }
    TX_RESTORE
    if (idx == kMaxTxMutexes) return TX_NO_MEMORY;
    memset(mutex_ptr, 0, sizeof(*mutex_ptr));
    mutex_ptr->tx_mutex_id = TX_MUTEX_ID;
    mutex_ptr->tx_mutex_name = name_ptr ? name_ptr : "mutex";
    mutex_ptr->tx_mutex_inherit = inherit;
    slot_index(mutex_ptr->tx_mutex_backend) = idx;
    TX_TRACE_OBJECT_REGISTER(TX_TRACE_OBJECT_TYPE_MUTEX, mutex_ptr, mutex_ptr->tx_mutex_name, inherit, 0u);
    return TX_SUCCESS;
#else
    (void)mutex_ptr; (void)name_ptr; (void)inherit;
    return TX_FEATURE_NOT_ENABLED;
#endif
}

UINT tx_mutex_delete(TX_MUTEX* mutex_ptr) {
#if RTOS_SYNC
    if (!mutex_ptr || mutex_ptr->tx_mutex_id != TX_MUTEX_ID) return TX_MUTEX_ERROR;
    g_mutex_used[slot_index(mutex_ptr->tx_mutex_backend)] = false;
    TX_TRACE_OBJECT_UNREGISTER(mutex_ptr);
    mutex_ptr->tx_mutex_id = 0u;
    return TX_SUCCESS;
#else
    (void)mutex_ptr; return TX_FEATURE_NOT_ENABLED;
#endif
}

UINT tx_mutex_get(TX_MUTEX* mutex_ptr, ULONG wait_option) {
#if RTOS_SYNC
    if (!mutex_ptr || mutex_ptr->tx_mutex_id != TX_MUTEX_ID) return TX_MUTEX_ERROR;
    TX_THREAD* self = find_current_tx();
    if (self && mutex_ptr->tx_mutex_owner == self) {
        mutex_ptr->tx_mutex_ownership_count++;
        return TX_SUCCESS;
    }
    auto& m = g_mutexes[slot_index(mutex_ptr->tx_mutex_backend)];
    rtos::Result r = rtos::Result::busy;
    if (wait_option == TX_NO_WAIT) {
        r = m.lock(rtos::NoWait);
    } else if (wait_option == TX_WAIT_FOREVER) {
        do { r = m.lock(static_cast<rtos::Tick>(kMaxNexrtWait)); } while (r == rtos::Result::timeout);
    } else {
        ULONG rem = wait_option;
        while (rem > 0u) {
            const ULONG chunk = rem > kMaxNexrtWait ? kMaxNexrtWait : rem;
            r = m.lock(static_cast<rtos::Tick>(chunk));
            if (r != rtos::Result::timeout) break;
            rem -= chunk;
        }
    }
    if (r != rtos::Result::ok) return TX_NOT_AVAILABLE;
    mutex_ptr->tx_mutex_owner = self;
    mutex_ptr->tx_mutex_ownership_count = 1u;
    return TX_SUCCESS;
#else
    (void)mutex_ptr; (void)wait_option; return TX_FEATURE_NOT_ENABLED;
#endif
}

UINT tx_mutex_put(TX_MUTEX* mutex_ptr) {
#if RTOS_SYNC
    if (!mutex_ptr || mutex_ptr->tx_mutex_id != TX_MUTEX_ID) return TX_MUTEX_ERROR;
    if (mutex_ptr->tx_mutex_ownership_count == 0u) return TX_NOT_OWNED;
    mutex_ptr->tx_mutex_ownership_count--;
    if (mutex_ptr->tx_mutex_ownership_count == 0u) {
        mutex_ptr->tx_mutex_owner = nullptr;
        (void)g_mutexes[slot_index(mutex_ptr->tx_mutex_backend)].unlock();
    }
    return TX_SUCCESS;
#else
    (void)mutex_ptr; return TX_FEATURE_NOT_ENABLED;
#endif
}

/* ---------- Semaphore ---------- */

UINT tx_semaphore_create(TX_SEMAPHORE* semaphore_ptr, TX_NAME_CONST CHAR* name_ptr, ULONG initial_count) {
#if RTOS_SYNC
    if (!semaphore_ptr) return TX_SEMAPHORE_ERROR;
    unsigned idx = kMaxTxSems;
    TX_INTERRUPT_SAVE_AREA
    TX_DISABLE
    for (unsigned i = 0; i < kMaxTxSems; ++i) {
        if (!g_sem_used[i]) { g_sem_used[i] = true; idx = i; break; }
    }
    TX_RESTORE
    if (idx == kMaxTxSems) return TX_NO_MEMORY;
    memset(semaphore_ptr, 0, sizeof(*semaphore_ptr));
    semaphore_ptr->tx_semaphore_id = TX_SEMAPHORE_ID;
    semaphore_ptr->tx_semaphore_name = name_ptr ? name_ptr : "sem";
    semaphore_ptr->tx_semaphore_count = initial_count;
    slot_index(semaphore_ptr->tx_semaphore_backend) = idx;
    /* Drain/prime static semaphore to initial_count. */
    while (g_sems[idx].acquire(rtos::NoWait) == rtos::Result::ok) {}
    for (ULONG i = 0; i < initial_count; ++i) (void)g_sems[idx].release();
    TX_TRACE_OBJECT_REGISTER(TX_TRACE_OBJECT_TYPE_SEMAPHORE, semaphore_ptr, semaphore_ptr->tx_semaphore_name, initial_count, 0u);
    return TX_SUCCESS;
#else
    (void)semaphore_ptr; (void)name_ptr; (void)initial_count; return TX_FEATURE_NOT_ENABLED;
#endif
}

UINT tx_semaphore_delete(TX_SEMAPHORE* semaphore_ptr) {
#if RTOS_SYNC
    if (!semaphore_ptr || semaphore_ptr->tx_semaphore_id != TX_SEMAPHORE_ID) return TX_SEMAPHORE_ERROR;
    g_sem_used[slot_index(semaphore_ptr->tx_semaphore_backend)] = false;
    TX_TRACE_OBJECT_UNREGISTER(semaphore_ptr);
    semaphore_ptr->tx_semaphore_id = 0u;
    return TX_SUCCESS;
#else
    (void)semaphore_ptr; return TX_FEATURE_NOT_ENABLED;
#endif
}

UINT tx_semaphore_get(TX_SEMAPHORE* semaphore_ptr, ULONG wait_option) {
#if RTOS_SYNC
    if (!semaphore_ptr || semaphore_ptr->tx_semaphore_id != TX_SEMAPHORE_ID) return TX_SEMAPHORE_ERROR;
    auto& s = g_sems[slot_index(semaphore_ptr->tx_semaphore_backend)];
    rtos::Result r = rtos::Result::empty;
    if (wait_option == TX_NO_WAIT) {
        r = s.acquire(rtos::NoWait);
    } else if (wait_option == TX_WAIT_FOREVER) {
        do { r = s.acquire(static_cast<rtos::Tick>(kMaxNexrtWait)); } while (r == rtos::Result::timeout);
    } else {
        ULONG rem = wait_option;
        while (rem > 0u) {
            const ULONG chunk = rem > kMaxNexrtWait ? kMaxNexrtWait : rem;
            r = s.acquire(static_cast<rtos::Tick>(chunk));
            if (r != rtos::Result::timeout) break;
            rem -= chunk;
        }
    }
    return r == rtos::Result::ok ? TX_SUCCESS : TX_NO_INSTANCE;
#else
    (void)semaphore_ptr; (void)wait_option; return TX_FEATURE_NOT_ENABLED;
#endif
}

UINT tx_semaphore_put(TX_SEMAPHORE* semaphore_ptr) {
#if RTOS_SYNC
    if (!semaphore_ptr || semaphore_ptr->tx_semaphore_id != TX_SEMAPHORE_ID) return TX_SEMAPHORE_ERROR;
    return g_sems[slot_index(semaphore_ptr->tx_semaphore_backend)].release() == rtos::Result::ok
               ? TX_SUCCESS : TX_NO_INSTANCE;
#else
    (void)semaphore_ptr; return TX_FEATURE_NOT_ENABLED;
#endif
}

/* ---------- Event Flags ---------- */

UINT tx_event_flags_create(TX_EVENT_FLAGS_GROUP* group_ptr, TX_NAME_CONST CHAR* name_ptr) {
#if RTOS_SYNC
    if (!group_ptr) return TX_GROUP_ERROR;
    unsigned idx = kMaxTxEvents;
    TX_INTERRUPT_SAVE_AREA
    TX_DISABLE
    for (unsigned i = 0; i < kMaxTxEvents; ++i) {
        if (!g_event_used[i]) { g_event_used[i] = true; idx = i; break; }
    }
    TX_RESTORE
    if (idx == kMaxTxEvents) return TX_NO_MEMORY;
    memset(group_ptr, 0, sizeof(*group_ptr));
    group_ptr->tx_event_flags_group_id = TX_EVENT_FLAGS_ID;
    group_ptr->tx_event_flags_group_name = name_ptr ? name_ptr : "flags";
    slot_index(group_ptr->tx_event_flags_backend) = idx;
    (void)g_events[idx].clear(0xFFFFFFFFu);
    TX_TRACE_OBJECT_REGISTER(TX_TRACE_OBJECT_TYPE_EVENT_FLAGS, group_ptr, group_ptr->tx_event_flags_group_name, 0u, 0u);
    return TX_SUCCESS;
#else
    (void)group_ptr; (void)name_ptr; return TX_FEATURE_NOT_ENABLED;
#endif
}

UINT tx_event_flags_delete(TX_EVENT_FLAGS_GROUP* group_ptr) {
#if RTOS_SYNC
    if (!group_ptr || group_ptr->tx_event_flags_group_id != TX_EVENT_FLAGS_ID) return TX_GROUP_ERROR;
    g_event_used[slot_index(group_ptr->tx_event_flags_backend)] = false;
    TX_TRACE_OBJECT_UNREGISTER(group_ptr);
    group_ptr->tx_event_flags_group_id = 0u;
    return TX_SUCCESS;
#else
    (void)group_ptr; return TX_FEATURE_NOT_ENABLED;
#endif
}

UINT tx_event_flags_get(TX_EVENT_FLAGS_GROUP* group_ptr, ULONG requested_flags, UINT get_option,
                        ULONG* actual_flags_ptr, ULONG wait_option) {
#if RTOS_SYNC
    if (!group_ptr || group_ptr->tx_event_flags_group_id != TX_EVENT_FLAGS_ID) return TX_GROUP_ERROR;
    if (!actual_flags_ptr) return TX_PTR_ERROR;
    const bool all = (get_option == TX_AND || get_option == TX_AND_CLEAR);
    const bool clear = (get_option == TX_OR_CLEAR || get_option == TX_AND_CLEAR);
    auto& e = g_events[slot_index(group_ptr->tx_event_flags_backend)];
    uint32_t obs = 0u;
    rtos::Result r = rtos::Result::empty;
    if (wait_option == TX_NO_WAIT) {
        r = e.wait(requested_flags, obs, rtos::NoWait, all, clear);
    } else if (wait_option == TX_WAIT_FOREVER) {
        do { r = e.wait(requested_flags, obs, static_cast<rtos::Tick>(kMaxNexrtWait), all, clear); }
        while (r == rtos::Result::timeout);
    } else {
        ULONG rem = wait_option;
        while (rem > 0u) {
            const ULONG chunk = rem > kMaxNexrtWait ? kMaxNexrtWait : rem;
            r = e.wait(requested_flags, obs, static_cast<rtos::Tick>(chunk), all, clear);
            if (r != rtos::Result::timeout) break;
            rem -= chunk;
        }
    }
    if (r != rtos::Result::ok) return TX_NO_EVENTS;
    *actual_flags_ptr = obs;
    group_ptr->tx_event_flags_group_current = e.snapshot().bits;
    return TX_SUCCESS;
#else
    (void)group_ptr; (void)requested_flags; (void)get_option; (void)actual_flags_ptr; (void)wait_option;
    return TX_FEATURE_NOT_ENABLED;
#endif
}

UINT tx_event_flags_set(TX_EVENT_FLAGS_GROUP* group_ptr, ULONG flags_to_set, UINT set_option) {
#if RTOS_SYNC
    if (!group_ptr || group_ptr->tx_event_flags_group_id != TX_EVENT_FLAGS_ID) return TX_GROUP_ERROR;
    auto& e = g_events[slot_index(group_ptr->tx_event_flags_backend)];
    if (set_option == TX_AND) {
        const uint32_t to_clear = ~flags_to_set;
        if (to_clear) (void)e.clear(to_clear);
    } else if (flags_to_set != 0u) {
        (void)e.set(flags_to_set);
    }
    group_ptr->tx_event_flags_group_current = e.snapshot().bits;
    return TX_SUCCESS;
#else
    (void)group_ptr; (void)flags_to_set; (void)set_option; return TX_FEATURE_NOT_ENABLED;
#endif
}

/* ---------- Queue (static ring buffer) ---------- */

UINT tx_queue_create(TX_QUEUE* q, TX_NAME_CONST CHAR* name_ptr, UINT msg_words,
                     VOID* start, ULONG size_bytes) {
    if (!q || !start || msg_words == 0u || size_bytes < msg_words * sizeof(ULONG)) return TX_QUEUE_ERROR;
    memset(q, 0, sizeof(*q));
    q->tx_queue_id = TX_QUEUE_ID;
    q->tx_queue_name = name_ptr ? name_ptr : "queue";
    q->tx_queue_message_size = msg_words;
    q->tx_queue_capacity = size_bytes / (msg_words * (ULONG)sizeof(ULONG));
    q->tx_queue_available_storage = q->tx_queue_capacity;
    q->tx_queue_start = static_cast<ULONG*>(start);
    q->tx_queue_end = q->tx_queue_start + q->tx_queue_capacity * msg_words;
    q->tx_queue_read = q->tx_queue_start;
    q->tx_queue_write = q->tx_queue_start;
    return TX_SUCCESS;
}

UINT tx_queue_delete(TX_QUEUE* q) {
    if (!q || q->tx_queue_id != TX_QUEUE_ID) return TX_QUEUE_ERROR;
    q->tx_queue_id = 0u;
    return TX_SUCCESS;
}

UINT tx_queue_send(TX_QUEUE* q, VOID* src, ULONG wait_option) {
    (void)wait_option;
    if (!q || q->tx_queue_id != TX_QUEUE_ID || !src) return TX_QUEUE_ERROR;
    TX_INTERRUPT_SAVE_AREA
    TX_DISABLE
    if (q->tx_queue_available_storage == 0u) { TX_RESTORE return TX_QUEUE_FULL; }
    memcpy(q->tx_queue_write, src, q->tx_queue_message_size * sizeof(ULONG));
    q->tx_queue_write += q->tx_queue_message_size;
    if (q->tx_queue_write >= q->tx_queue_end) q->tx_queue_write = q->tx_queue_start;
    q->tx_queue_enqueued++;
    q->tx_queue_available_storage--;
    TX_RESTORE
    return TX_SUCCESS;
}

UINT tx_queue_receive(TX_QUEUE* q, VOID* dst, ULONG wait_option) {
    (void)wait_option;
    if (!q || q->tx_queue_id != TX_QUEUE_ID || !dst) return TX_QUEUE_ERROR;
    TX_INTERRUPT_SAVE_AREA
    TX_DISABLE
    if (q->tx_queue_enqueued == 0u) { TX_RESTORE return TX_QUEUE_EMPTY; }
    memcpy(dst, q->tx_queue_read, q->tx_queue_message_size * sizeof(ULONG));
    q->tx_queue_read += q->tx_queue_message_size;
    if (q->tx_queue_read >= q->tx_queue_end) q->tx_queue_read = q->tx_queue_start;
    q->tx_queue_enqueued--;
    q->tx_queue_available_storage++;
    TX_RESTORE
    return TX_SUCCESS;
}

UINT tx_queue_flush(TX_QUEUE* q) {
    if (!q || q->tx_queue_id != TX_QUEUE_ID) return TX_QUEUE_ERROR;
    TX_INTERRUPT_SAVE_AREA
    TX_DISABLE
    q->tx_queue_read = q->tx_queue_start;
    q->tx_queue_write = q->tx_queue_start;
    q->tx_queue_enqueued = 0u;
    q->tx_queue_available_storage = q->tx_queue_capacity;
    TX_RESTORE
    return TX_SUCCESS;
}

/* ---------- Time & Software Timers ---------- */

static ULONG g_time_offset = 0u;

ULONG tx_time_get(VOID) { return static_cast<ULONG>(rtos::ticks()) + g_time_offset; }
VOID tx_time_set(ULONG new_time) { g_time_offset = new_time - static_cast<ULONG>(rtos::ticks()); }

UINT tx_timer_create(TX_TIMER* t, TX_NAME_CONST CHAR* name_ptr,
                     VOID (*fn)(ULONG), ULONG input,
                     ULONG initial_ticks, ULONG reschedule_ticks, UINT auto_activate) {
    if (!t || !fn || initial_ticks == 0u) return TX_TIMER_ERROR;
    unsigned idx = kMaxTxTimers;
    TX_INTERRUPT_SAVE_AREA
    TX_DISABLE
    for (unsigned i = 0; i < kMaxTxTimers; ++i) {
        if (!g_timers[i]) { g_timers[i] = t; idx = i; break; }
    }
    TX_RESTORE
    if (idx == kMaxTxTimers) return TX_NO_MEMORY;
    memset(t, 0, sizeof(*t));
    t->tx_timer_id = TX_TIMER_ID;
    t->tx_timer_name = name_ptr ? name_ptr : "timer";
    t->tx_timer_expiration_function = fn;
    t->tx_timer_expiration_input = input;
    t->tx_timer_internal.tx_timer_internal_timeout_function = fn;
    t->tx_timer_internal.tx_timer_internal_timeout_param = input;
    t->tx_timer_initial_ticks = initial_ticks;
    t->tx_timer_reschedule_ticks = reschedule_ticks;
    t->tx_timer_remaining_ticks = initial_ticks;
    t->tx_timer_active = auto_activate ? 1u : 0u;
    return TX_SUCCESS;
}

UINT tx_timer_activate(TX_TIMER* t) {
    if (!t || t->tx_timer_id != TX_TIMER_ID) return TX_TIMER_ERROR;
    t->tx_timer_remaining_ticks = t->tx_timer_initial_ticks;
    t->tx_timer_active = 1u;
    return TX_SUCCESS;
}

UINT tx_timer_deactivate(TX_TIMER* t) {
    if (!t || t->tx_timer_id != TX_TIMER_ID) return TX_TIMER_ERROR;
    t->tx_timer_active = 0u;
    return TX_SUCCESS;
}

UINT tx_timer_delete(TX_TIMER* t) {
    if (!t || t->tx_timer_id != TX_TIMER_ID) return TX_TIMER_ERROR;
    TX_INTERRUPT_SAVE_AREA
    TX_DISABLE
    for (unsigned i = 0; i < kMaxTxTimers; ++i) {
        if (g_timers[i] == t) g_timers[i] = nullptr;
    }
    TX_RESTORE
    t->tx_timer_id = 0u;
    return TX_SUCCESS;
}

UINT tx_timer_change(TX_TIMER* t, ULONG initial_ticks, ULONG reschedule_ticks) {
    if (!t || t->tx_timer_id != TX_TIMER_ID || initial_ticks == 0u) return TX_TIMER_ERROR;
    t->tx_timer_initial_ticks = initial_ticks;
    t->tx_timer_reschedule_ticks = reschedule_ticks;
    t->tx_timer_remaining_ticks = initial_ticks;
    return TX_SUCCESS;
}

static VOID* g_current_timer_ext = nullptr;
VOID* tx_nexrt_current_timer_ext(void) { return g_current_timer_ext; }

VOID tx_nexrt_timer_tick(ULONG elapsed_ticks) {
    for (unsigned i = 0; i < kMaxTxTimers; ++i) {
        TX_TIMER* t = g_timers[i];
        if (!t || t->tx_timer_id != TX_TIMER_ID || !t->tx_timer_active) continue;
        if (elapsed_ticks >= t->tx_timer_remaining_ticks) {
            if (t->tx_timer_reschedule_ticks > 0u) {
                t->tx_timer_remaining_ticks = t->tx_timer_reschedule_ticks;
            } else {
                t->tx_timer_active = 0u;
                t->tx_timer_remaining_ticks = 0u;
            }
            VOID (*cb)(ULONG) = t->tx_timer_internal.tx_timer_internal_timeout_function
                                    ? t->tx_timer_internal.tx_timer_internal_timeout_function
                                    : t->tx_timer_expiration_function;
            if (cb) {
                g_current_timer_ext = __atomic_load_n(&t->tx_timer_nx_extension, __ATOMIC_ACQUIRE);
                cb(t->tx_timer_internal.tx_timer_internal_timeout_param);
                g_current_timer_ext = nullptr;
            }
        } else {
            t->tx_timer_remaining_ticks -= elapsed_ticks;
        }
    }
}

VOID _tx_thread_system_suspend(TX_THREAD* t) {
    if (!t) return;
    if (_tx_thread_preempt_disable > 0u) {
        _tx_thread_preempt_disable = _tx_thread_preempt_disable - 1u;
    }
#if RTOS_SYNC
    if (!t->tx_thread_suspending) return;
    const ULONG wait = t->tx_thread_timer.tx_timer_internal_remaining_ticks;
    uint32_t obs = 0u;
    rtos::Result r = rtos::Result::timeout;
    if (wait == TX_WAIT_FOREVER) {
        do {
            r = rtos::wait_notification(obs, static_cast<rtos::Tick>(kMaxNexrtWait));
        } while (r == rtos::Result::timeout && t->tx_thread_suspending);
    } else if (wait > 0u) {
        ULONG rem = wait;
        while (rem > 0u && t->tx_thread_suspending) {
            const ULONG chunk = rem > kMaxNexrtWait ? kMaxNexrtWait : rem;
            r = rtos::wait_notification(obs, static_cast<rtos::Tick>(chunk));
            if (r != rtos::Result::timeout) break;
            rem -= chunk;
        }
    }
    if (t->tx_thread_suspending) {
        t->tx_thread_suspending = TX_FALSE;
        t->tx_thread_state = TX_READY;
        auto fn = t->tx_thread_suspend_cleanup;
        t->tx_thread_suspend_cleanup = nullptr;
        if (fn) fn(t);
    }
#else
    (void)t;
#endif
}

VOID _tx_thread_system_resume(TX_THREAD* t) {
    if (!t) return;
    t->tx_thread_suspending = TX_FALSE;
    t->tx_thread_state = TX_READY;
    t->tx_thread_suspend_cleanup = nullptr;
#if RTOS_SYNC
    if (auto* nt = static_cast<rtos::Thread*>(t->tx_thread_nexrt_impl)) {
        (void)rtos::notify(*nt, 1u);
    }
#endif
}

VOID _tx_thread_system_preempt_check(VOID) {
    rtos::yield();
}

VOID tx_nexrt_host_shutdown(VOID) {}

} // extern "C"
