/**
 * @file tx_host_pthread.cpp
 * @brief POSIX pthread/condvar host backend for running upstream Eclipse ThreadX
 *        libraries (NetX Duo, FileX, USBX) inside Linux CTest executables.
 */
#include "tx_api.h"
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <string.h>
#include <time.h>

namespace {

pthread_mutex_t g_sys_mtx = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t  g_sys_cv  = PTHREAD_COND_INITIALIZER;
volatile ULONG  g_ticks = 0u;
bool            g_tick_running = false;
bool            g_tick_stop = false;
pthread_t       g_tick_thread{};
thread_local TX_THREAD* tls_self = nullptr;

constexpr unsigned kMaxTimers = 32u;
TX_TIMER* g_timers[kMaxTimers]{};

struct ThreadImpl {
    pthread_t th{};
    pthread_mutex_t mtx{};
    pthread_cond_t cv{};
    bool started{};
    bool suspended{};
    bool abort_wait{};
    bool exiting{};
    bool joined{};
    pthread_cond_t* wait_cv{};
};

void timespec_after_ticks(struct timespec& ts, ULONG ticks) {
    clock_gettime(CLOCK_REALTIME, &ts);
    const uint64_t ns = static_cast<uint64_t>(ticks) * (1000000000ULL / TX_TIMER_TICKS_PER_SECOND);
    ts.tv_sec += static_cast<time_t>(ns / 1000000000ULL);
    ts.tv_nsec += static_cast<long>(ns % 1000000000ULL);
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
}

void* tick_main(void*) {
    struct timespec next{};
    clock_gettime(CLOCK_MONOTONIC, &next);
    const long step_ns = static_cast<long>(1000000000L / TX_TIMER_TICKS_PER_SECOND);
    for (;;) {
        pthread_mutex_lock(&g_sys_mtx);
        if (g_tick_stop) {
            pthread_mutex_unlock(&g_sys_mtx);
            return nullptr;
        }
        pthread_mutex_unlock(&g_sys_mtx);

        next.tv_nsec += step_ns;
        if (next.tv_nsec >= 1000000000L) {
            next.tv_sec += 1;
            next.tv_nsec -= 1000000000L;
        }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, nullptr);

        pthread_mutex_lock(&g_sys_mtx);
        if (g_tick_stop) {
            pthread_mutex_unlock(&g_sys_mtx);
            return nullptr;
        }
        g_ticks = g_ticks + 1u;
        pthread_cond_broadcast(&g_sys_cv);
        pthread_mutex_unlock(&g_sys_mtx);
        tx_nexrt_timer_tick(1u);
    }
}

void ensure_tick_started() {
    pthread_mutex_lock(&g_sys_mtx);
    if (!g_tick_running) {
        g_tick_stop = false;
        if (pthread_create(&g_tick_thread, nullptr, &tick_main, nullptr) == 0) {
            g_tick_running = true;
        }
    }
    pthread_mutex_unlock(&g_sys_mtx);
}

ThreadImpl* impl_of(TX_THREAD* t) {
    return reinterpret_cast<ThreadImpl*>(t->tx_thread_backend);
}

void* thread_trampoline(void* arg) {
    auto* t = static_cast<TX_THREAD*>(arg);
    auto* im = impl_of(t);
    tls_self = t;
    pthread_mutex_lock(&im->mtx);
    while (im->suspended && !im->exiting) {
        pthread_cond_wait(&im->cv, &im->mtx);
    }
    pthread_mutex_unlock(&im->mtx);
    if (!im->exiting && t->tx_thread_entry) {
        _tx_thread_current_ptr = t;
        t->tx_thread_state = TX_READY;
        t->tx_thread_run_count++;
        t->tx_thread_entry(t->tx_thread_entry_parameter);
    }
    t->tx_thread_state = TX_COMPLETED;
    return nullptr;
}

pthread_mutex_t g_irq_mtx = PTHREAD_MUTEX_INITIALIZER;
thread_local ULONG tls_irq_depth = 0u;

} // namespace

extern "C" {

ULONG tx_nexrt_irq_disable(void) {
    const ULONG prev = tls_irq_depth;
    if (tls_irq_depth++ == 0u) pthread_mutex_lock(&g_irq_mtx);
    return prev;
}

void tx_nexrt_irq_restore(ULONG saved_state) {
    if (tls_irq_depth > 0u) {
        tls_irq_depth--;
        if (tls_irq_depth == 0u && saved_state == 0u) pthread_mutex_unlock(&g_irq_mtx);
    }
}

ULONG tx_nexrt_system_state(void) {
    return _tx_thread_system_state;
}

UINT tx_thread_create(TX_THREAD* t, TX_NAME_CONST CHAR* name_ptr,
                      VOID (*entry)(ULONG), ULONG input,
                      VOID* stack_start, ULONG stack_size,
                      UINT priority, UINT preempt_threshold,
                      ULONG time_slice, UINT auto_start) {
    if (!t || !entry) return TX_PTR_ERROR;
    ensure_tick_started();
    memset(t, 0, sizeof(*t));
    static_assert(sizeof(ThreadImpl) <= sizeof(t->tx_thread_backend));
    auto* im = impl_of(t);
    pthread_mutex_init(&im->mtx, nullptr);
    pthread_cond_init(&im->cv, nullptr);
    im->suspended = (auto_start == TX_DONT_START);

    t->tx_thread_id = TX_THREAD_ID;
    t->tx_thread_name = name_ptr ? name_ptr : "tx_thread";
    t->tx_thread_entry = entry;
    t->tx_thread_entry_parameter = input;
    t->tx_thread_stack_start = stack_start;
    t->tx_thread_stack_size = stack_size;
    t->tx_thread_stack_end = static_cast<UCHAR*>(stack_start) + stack_size;
    t->tx_thread_stack_ptr = stack_start;
    t->tx_thread_priority = priority;
    t->tx_thread_user_priority = priority;
    t->tx_thread_preempt_threshold = preempt_threshold;
    t->tx_thread_time_slice = time_slice;
    t->tx_thread_new_time_slice = time_slice;
    t->tx_thread_state = auto_start ? TX_READY : TX_SUSPENDED;
    t->tx_thread_created_flag = 1u;

    _tx_nexrt_register_thread_node(t);
    if (pthread_create(&im->th, nullptr, &thread_trampoline, t) != 0) {
        _tx_nexrt_unregister_thread_node(t);
        return TX_THREAD_ERROR;
    }
    im->started = true;
    TX_TRACE_IN_LINE_INSERT(TX_TRACE_THREAD_CREATE, t, priority, stack_start, stack_size, TX_TRACE_INTERNAL_EVENTS);
    return TX_SUCCESS;
}

UINT tx_thread_delete(TX_THREAD* t) {
    if (!t || t->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
    auto* im = impl_of(t);
    pthread_mutex_lock(&im->mtx);
    __atomic_store_n(&im->exiting, true, __ATOMIC_RELEASE);
    pthread_cond_broadcast(&im->cv);
    pthread_mutex_unlock(&im->mtx);
    pthread_mutex_lock(&g_sys_mtx);
    if (im->wait_cv) pthread_cond_broadcast(im->wait_cv);
    pthread_mutex_unlock(&g_sys_mtx);
    if (im->started && !im->joined && !pthread_equal(im->th, pthread_self())) {
        pthread_join(im->th, nullptr);
        im->joined = true;
    }
    _tx_nexrt_unregister_thread_node(t);
    pthread_cond_destroy(&im->cv);
    pthread_mutex_destroy(&im->mtx);
    t->tx_thread_id = 0u;
    return TX_SUCCESS;
}

TX_THREAD* tx_thread_identify(VOID) { return *tx_nexrt_tls_current_ptr(); }

UINT tx_thread_info_get(TX_THREAD* t, CHAR** name, UINT* state, ULONG* run_count,
                        UINT* priority, UINT* preemption_threshold, ULONG* time_slice,
                        TX_THREAD** next_thread, TX_THREAD** next_suspended_thread) {
    if (!t || t->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
    if (name) *name = const_cast<CHAR*>(t->tx_thread_name);
    if (state) *state = t->tx_thread_state;
    if (run_count) *run_count = t->tx_thread_run_count;
    if (priority) *priority = t->tx_thread_priority;
    if (preemption_threshold) *preemption_threshold = t->tx_thread_preempt_threshold;
    if (time_slice) *time_slice = t->tx_thread_time_slice;
    if (next_thread) *next_thread = t->tx_thread_created_next;
    if (next_suspended_thread) *next_suspended_thread = nullptr;
    return TX_SUCCESS;
}

UINT tx_thread_preemption_change(TX_THREAD* t, UINT new_threshold, UINT* old_threshold) {
    if (!t || t->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
    if (new_threshold > t->tx_thread_priority) return TX_THRESH_ERROR;
    if (old_threshold) *old_threshold = t->tx_thread_preempt_threshold;
    t->tx_thread_preempt_threshold = new_threshold;
    return TX_SUCCESS;
}

UINT tx_thread_priority_change(TX_THREAD* t, UINT new_priority, UINT* old_priority) {
    if (!t || t->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
    if (old_priority) *old_priority = t->tx_thread_priority;
    t->tx_thread_priority = new_priority;
    return TX_SUCCESS;
}

static inline void maybe_exit_if_terminating(void) {
    TX_THREAD* self = tls_self;
    if (self && __atomic_load_n(&impl_of(self)->exiting, __ATOMIC_ACQUIRE)) {
        self->tx_thread_state = TX_TERMINATED;
        pthread_exit(nullptr);
    }
}

UINT tx_thread_relinquish(VOID) {
    maybe_exit_if_terminating();
    sched_yield();
    return TX_SUCCESS;
}
UINT tx_thread_reset(TX_THREAD* t) { return t ? TX_SUCCESS : TX_THREAD_ERROR; }

UINT tx_thread_resume(TX_THREAD* t) {
    if (!t || t->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
    auto* im = impl_of(t);
    pthread_mutex_lock(&im->mtx);
    im->suspended = false;
    t->tx_thread_state = TX_READY;
    pthread_cond_broadcast(&im->cv);
    pthread_mutex_unlock(&im->mtx);
    return TX_SUCCESS;
}

UINT tx_thread_sleep(ULONG timer_ticks) {
    ensure_tick_started();
    maybe_exit_if_terminating();
    if (timer_ticks == 0u) { sched_yield(); return TX_SUCCESS; }
    struct timespec ts{};
    ts.tv_sec = static_cast<time_t>(timer_ticks / TX_TIMER_TICKS_PER_SECOND);
    ts.tv_nsec = static_cast<long>((timer_ticks % TX_TIMER_TICKS_PER_SECOND) * (1000000000L / TX_TIMER_TICKS_PER_SECOND));
    nanosleep(&ts, nullptr);
    maybe_exit_if_terminating();
    return TX_SUCCESS;
}

UINT tx_thread_suspend(TX_THREAD* t) {
    if (!t || t->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
    auto* im = impl_of(t);
    pthread_mutex_lock(&im->mtx);
    im->suspended = true;
    t->tx_thread_state = TX_SUSPENDED;
    if (tls_self == t) {
        while (im->suspended && !im->exiting && !im->abort_wait) {
            pthread_cond_wait(&im->cv, &im->mtx);
        }
        im->abort_wait = false;
    }
    pthread_mutex_unlock(&im->mtx);
    maybe_exit_if_terminating();
    return TX_SUCCESS;
}

UINT tx_thread_terminate(TX_THREAD* t) {
    if (!t || t->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
    auto* im = impl_of(t);
    pthread_mutex_lock(&im->mtx);
    __atomic_store_n(&im->exiting, true, __ATOMIC_RELEASE);
    t->tx_thread_state = TX_TERMINATED;
    pthread_cond_broadcast(&im->cv);
    pthread_mutex_unlock(&im->mtx);
    pthread_mutex_lock(&g_sys_mtx);
    if (im->wait_cv) pthread_cond_broadcast(im->wait_cv);
    pthread_mutex_unlock(&g_sys_mtx);
    if (im->started && !im->joined && !pthread_equal(im->th, pthread_self())) {
        pthread_join(im->th, nullptr);
        im->joined = true;
    }
    return TX_SUCCESS;
}

UINT tx_thread_wait_abort(TX_THREAD* t) {
    if (!t || t->tx_thread_id != TX_THREAD_ID) return TX_THREAD_ERROR;
    auto* im = impl_of(t);
    pthread_mutex_lock(&im->mtx);
    __atomic_store_n(&im->abort_wait, true, __ATOMIC_RELEASE);
    pthread_cond_broadcast(&im->cv);
    pthread_mutex_unlock(&im->mtx);
    pthread_mutex_lock(&g_sys_mtx);
    if (im->wait_cv) pthread_cond_broadcast(im->wait_cv);
    pthread_cond_broadcast(&g_sys_cv);
    pthread_mutex_unlock(&g_sys_mtx);
    return TX_SUCCESS;
}

/* ---------- Mutex ---------- */

UINT tx_mutex_create(TX_MUTEX* m, TX_NAME_CONST CHAR* name_ptr, UINT inherit) {
    if (!m) return TX_MUTEX_ERROR;
    memset(m, 0, sizeof(*m));
    m->tx_mutex_id = TX_MUTEX_ID;
    m->tx_mutex_name = name_ptr ? name_ptr : "mutex";
    m->tx_mutex_inherit = inherit;
    auto* pm = reinterpret_cast<pthread_mutex_t*>(m->tx_mutex_backend);
    pthread_mutexattr_t attr{};
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(pm, &attr);
    pthread_mutexattr_destroy(&attr);
    TX_TRACE_OBJECT_REGISTER(TX_TRACE_OBJECT_TYPE_MUTEX, m, m->tx_mutex_name, inherit, 0u);
    return TX_SUCCESS;
}

UINT tx_mutex_delete(TX_MUTEX* m) {
    if (!m || m->tx_mutex_id != TX_MUTEX_ID) return TX_MUTEX_ERROR;
    pthread_mutex_destroy(reinterpret_cast<pthread_mutex_t*>(m->tx_mutex_backend));
    TX_TRACE_OBJECT_UNREGISTER(m);
    m->tx_mutex_id = 0u;
    return TX_SUCCESS;
}

UINT tx_mutex_get(TX_MUTEX* m, ULONG wait_option) {
    maybe_exit_if_terminating();
    if (!m || m->tx_mutex_id != TX_MUTEX_ID) return TX_MUTEX_ERROR;
    auto* pm = reinterpret_cast<pthread_mutex_t*>(m->tx_mutex_backend);
    int rc;
    if (wait_option == TX_NO_WAIT) rc = pthread_mutex_trylock(pm);
    else if (wait_option == TX_WAIT_FOREVER) rc = pthread_mutex_lock(pm);
    else {
        struct timespec ts{};
        timespec_after_ticks(ts, wait_option);
        rc = pthread_mutex_timedlock(pm, &ts);
    }
    if (rc != 0) return TX_NOT_AVAILABLE;
    m->tx_mutex_owner = tls_self;
    m->tx_mutex_ownership_count++;
    return TX_SUCCESS;
}

UINT tx_mutex_put(TX_MUTEX* m) {
    maybe_exit_if_terminating();
    if (!m || m->tx_mutex_id != TX_MUTEX_ID) return TX_MUTEX_ERROR;
    if (m->tx_mutex_ownership_count == 0u) return TX_NOT_OWNED;
    m->tx_mutex_ownership_count--;
    if (m->tx_mutex_ownership_count == 0u) m->tx_mutex_owner = nullptr;
    pthread_mutex_unlock(reinterpret_cast<pthread_mutex_t*>(m->tx_mutex_backend));
    return TX_SUCCESS;
}

/* ---------- Semaphore ---------- */

struct SemImpl { pthread_mutex_t mtx; pthread_cond_t cv; };

UINT tx_semaphore_create(TX_SEMAPHORE* s, TX_NAME_CONST CHAR* name_ptr, ULONG initial_count) {
    if (!s) return TX_SEMAPHORE_ERROR;
    memset(s, 0, sizeof(*s));
    static_assert(sizeof(SemImpl) <= sizeof(s->tx_semaphore_backend));
    auto* im = reinterpret_cast<SemImpl*>(s->tx_semaphore_backend);
    pthread_mutex_init(&im->mtx, nullptr);
    pthread_cond_init(&im->cv, nullptr);
    s->tx_semaphore_id = TX_SEMAPHORE_ID;
    s->tx_semaphore_name = name_ptr ? name_ptr : "sem";
    s->tx_semaphore_count = initial_count;
    return TX_SUCCESS;
}

UINT tx_semaphore_delete(TX_SEMAPHORE* s) {
    if (!s || s->tx_semaphore_id != TX_SEMAPHORE_ID) return TX_SEMAPHORE_ERROR;
    auto* im = reinterpret_cast<SemImpl*>(s->tx_semaphore_backend);
    pthread_cond_destroy(&im->cv);
    pthread_mutex_destroy(&im->mtx);
    s->tx_semaphore_id = 0u;
    return TX_SUCCESS;
}

UINT tx_semaphore_get(TX_SEMAPHORE* s, ULONG wait_option) {
    if (!s || s->tx_semaphore_id != TX_SEMAPHORE_ID) return TX_SEMAPHORE_ERROR;
    auto* im = reinterpret_cast<SemImpl*>(s->tx_semaphore_backend);
    pthread_mutex_lock(&im->mtx);
    struct timespec ts{};
    if (wait_option != TX_NO_WAIT && wait_option != TX_WAIT_FOREVER) timespec_after_ticks(ts, wait_option);
    while (s->tx_semaphore_count == 0u) {
        if (wait_option == TX_NO_WAIT) { pthread_mutex_unlock(&im->mtx); return TX_NO_INSTANCE; }
        int rc = (wait_option == TX_WAIT_FOREVER)
                     ? pthread_cond_wait(&im->cv, &im->mtx)
                     : pthread_cond_timedwait(&im->cv, &im->mtx, &ts);
        if (rc == ETIMEDOUT) { pthread_mutex_unlock(&im->mtx); return TX_NO_INSTANCE; }
    }
    s->tx_semaphore_count--;
    pthread_mutex_unlock(&im->mtx);
    return TX_SUCCESS;
}

UINT tx_semaphore_put(TX_SEMAPHORE* s) {
    if (!s || s->tx_semaphore_id != TX_SEMAPHORE_ID) return TX_SEMAPHORE_ERROR;
    auto* im = reinterpret_cast<SemImpl*>(s->tx_semaphore_backend);
    pthread_mutex_lock(&im->mtx);
    s->tx_semaphore_count++;
    pthread_cond_signal(&im->cv);
    pthread_mutex_unlock(&im->mtx);
    return TX_SUCCESS;
}

/* ---------- Event Flags ---------- */

struct EvImpl { pthread_cond_t cv; unsigned waiters; };

UINT tx_event_flags_create(TX_EVENT_FLAGS_GROUP* g, TX_NAME_CONST CHAR* name_ptr) {
    if (!g) return TX_GROUP_ERROR;
    memset(g, 0, sizeof(*g));
    static_assert(sizeof(EvImpl) <= sizeof(g->tx_event_flags_backend));
    auto* im = reinterpret_cast<EvImpl*>(g->tx_event_flags_backend);
    pthread_cond_init(&im->cv, nullptr);
    im->waiters = 0u;
    g->tx_event_flags_group_id = TX_EVENT_FLAGS_ID;
    g->tx_event_flags_group_name = name_ptr ? name_ptr : "flags";
    TX_TRACE_OBJECT_REGISTER(TX_TRACE_OBJECT_TYPE_EVENT_FLAGS, g, g->tx_event_flags_group_name, 0u, 0u);
    return TX_SUCCESS;
}

UINT tx_event_flags_delete(TX_EVENT_FLAGS_GROUP* g) {
    if (!g || g->tx_event_flags_group_id != TX_EVENT_FLAGS_ID) return TX_GROUP_ERROR;
    auto* im = reinterpret_cast<EvImpl*>(g->tx_event_flags_backend);
    pthread_mutex_lock(&g_sys_mtx);
    g->tx_event_flags_group_id = 0u;
    pthread_cond_broadcast(&im->cv);
    while (im->waiters > 0u) {
        pthread_cond_wait(&im->cv, &g_sys_mtx);
    }
    pthread_mutex_unlock(&g_sys_mtx);
    pthread_cond_destroy(&im->cv);
    TX_TRACE_OBJECT_UNREGISTER(g);
    return TX_SUCCESS;
}

UINT tx_event_flags_get(TX_EVENT_FLAGS_GROUP* g, ULONG req, UINT opt, ULONG* actual, ULONG wait_option) {
    maybe_exit_if_terminating();
    if (!g || g->tx_event_flags_group_id != TX_EVENT_FLAGS_ID || !actual) return TX_GROUP_ERROR;
    const bool all = (opt == TX_AND || opt == TX_AND_CLEAR);
    const bool clr = (opt == TX_OR_CLEAR || opt == TX_AND_CLEAR);
    auto* im = reinterpret_cast<EvImpl*>(g->tx_event_flags_backend);
    pthread_mutex_lock(&g_sys_mtx);
    struct timespec ts{};
    if (wait_option != TX_NO_WAIT && wait_option != TX_WAIT_FOREVER) timespec_after_ticks(ts, wait_option);
    for (;;) {
        TX_THREAD* self = *tx_nexrt_tls_current_ptr();
        if (self && __atomic_load_n(&impl_of(self)->exiting, __ATOMIC_ACQUIRE)) {
            impl_of(self)->wait_cv = nullptr;
            self->tx_thread_state = TX_TERMINATED;
            pthread_mutex_unlock(&g_sys_mtx);
            pthread_exit(nullptr);
        }
        if (g->tx_event_flags_group_id != TX_EVENT_FLAGS_ID) {
            pthread_mutex_unlock(&g_sys_mtx);
            return TX_DELETED;
        }
        const ULONG cur = g->tx_event_flags_group_current;
        const bool ok = all ? ((cur & req) == req) : ((cur & req) != 0u);
        if (ok) {
            *actual = cur;
            if (clr) g->tx_event_flags_group_current &= ~req;
            pthread_mutex_unlock(&g_sys_mtx);
            return TX_SUCCESS;
        }
        if (wait_option == TX_NO_WAIT) { pthread_mutex_unlock(&g_sys_mtx); return TX_NO_EVENTS; }
        if (self && __atomic_exchange_n(&impl_of(self)->abort_wait, false, __ATOMIC_ACQ_REL)) {
            pthread_mutex_unlock(&g_sys_mtx);
            return TX_WAIT_ABORTED;
        }
        if (self) impl_of(self)->wait_cv = &im->cv;
        im->waiters++;
        int rc = (wait_option == TX_WAIT_FOREVER)
                     ? pthread_cond_wait(&im->cv, &g_sys_mtx)
                     : pthread_cond_timedwait(&im->cv, &g_sys_mtx, &ts);
        if (self) impl_of(self)->wait_cv = nullptr;
        if (--im->waiters == 0u) pthread_cond_broadcast(&im->cv);
        if (self && __atomic_load_n(&impl_of(self)->exiting, __ATOMIC_ACQUIRE)) {
            self->tx_thread_state = TX_TERMINATED;
            pthread_mutex_unlock(&g_sys_mtx);
            pthread_exit(nullptr);
        }
        if (rc == ETIMEDOUT) { pthread_mutex_unlock(&g_sys_mtx); return TX_NO_EVENTS; }
    }
}

UINT tx_event_flags_set(TX_EVENT_FLAGS_GROUP* g, ULONG flags, UINT opt) {
    if (!g || g->tx_event_flags_group_id != TX_EVENT_FLAGS_ID) return TX_GROUP_ERROR;
    auto* im = reinterpret_cast<EvImpl*>(g->tx_event_flags_backend);
    pthread_mutex_lock(&g_sys_mtx);
    if (opt == TX_AND) g->tx_event_flags_group_current &= flags;
    else g->tx_event_flags_group_current |= flags;
    pthread_cond_broadcast(&im->cv);
    pthread_mutex_unlock(&g_sys_mtx);
    return TX_SUCCESS;
}

/* ---------- Queue ---------- */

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
UINT tx_queue_delete(TX_QUEUE* q) { if (!q) return TX_QUEUE_ERROR; q->tx_queue_id = 0u; return TX_SUCCESS; }
UINT tx_queue_send(TX_QUEUE* q, VOID* src, ULONG) {
    if (!q || !src || q->tx_queue_available_storage == 0u) return TX_QUEUE_FULL;
    memcpy(q->tx_queue_write, src, q->tx_queue_message_size * sizeof(ULONG));
    q->tx_queue_write += q->tx_queue_message_size;
    if (q->tx_queue_write >= q->tx_queue_end) q->tx_queue_write = q->tx_queue_start;
    q->tx_queue_enqueued++; q->tx_queue_available_storage--;
    return TX_SUCCESS;
}
UINT tx_queue_receive(TX_QUEUE* q, VOID* dst, ULONG) {
    if (!q || !dst || q->tx_queue_enqueued == 0u) return TX_QUEUE_EMPTY;
    memcpy(dst, q->tx_queue_read, q->tx_queue_message_size * sizeof(ULONG));
    q->tx_queue_read += q->tx_queue_message_size;
    if (q->tx_queue_read >= q->tx_queue_end) q->tx_queue_read = q->tx_queue_start;
    q->tx_queue_enqueued--; q->tx_queue_available_storage++;
    return TX_SUCCESS;
}
UINT tx_queue_flush(TX_QUEUE* q) {
    if (!q) return TX_QUEUE_ERROR;
    q->tx_queue_read = q->tx_queue_write = q->tx_queue_start;
    q->tx_queue_enqueued = 0u; q->tx_queue_available_storage = q->tx_queue_capacity;
    return TX_SUCCESS;
}

/* ---------- Time & Timers ---------- */

ULONG tx_time_get(VOID) { ensure_tick_started(); return g_ticks; }
VOID tx_time_set(ULONG new_time) { pthread_mutex_lock(&g_sys_mtx); g_ticks = new_time; pthread_mutex_unlock(&g_sys_mtx); }

UINT tx_timer_create(TX_TIMER* t, TX_NAME_CONST CHAR* name_ptr,
                     VOID (*fn)(ULONG), ULONG input,
                     ULONG initial_ticks, ULONG reschedule_ticks, UINT auto_activate) {
    if (!t || !fn || initial_ticks == 0u) return TX_TIMER_ERROR;
    ensure_tick_started();
    pthread_mutex_lock(&g_sys_mtx);
    unsigned idx = kMaxTimers;
    for (unsigned i = 0; i < kMaxTimers; ++i) if (!g_timers[i]) { g_timers[i] = t; idx = i; break; }
    pthread_mutex_unlock(&g_sys_mtx);
    if (idx == kMaxTimers) return TX_NO_MEMORY;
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
    pthread_mutex_lock(&g_sys_mtx);
    t->tx_timer_remaining_ticks = t->tx_timer_initial_ticks;
    t->tx_timer_active = 1u;
    pthread_mutex_unlock(&g_sys_mtx);
    return TX_SUCCESS;
}
UINT tx_timer_deactivate(TX_TIMER* t) {
    if (!t || t->tx_timer_id != TX_TIMER_ID) return TX_TIMER_ERROR;
    pthread_mutex_lock(&g_sys_mtx);
    t->tx_timer_active = 0u;
    pthread_mutex_unlock(&g_sys_mtx);
    return TX_SUCCESS;
}
UINT tx_timer_delete(TX_TIMER* t) {
    if (!t || t->tx_timer_id != TX_TIMER_ID) return TX_TIMER_ERROR;
    pthread_mutex_lock(&g_sys_mtx);
    for (unsigned i = 0; i < kMaxTimers; ++i) if (g_timers[i] == t) g_timers[i] = nullptr;
    pthread_mutex_unlock(&g_sys_mtx);
    t->tx_timer_id = 0u;
    return TX_SUCCESS;
}
UINT tx_timer_change(TX_TIMER* t, ULONG init_t, ULONG resched_t) {
    if (!t || t->tx_timer_id != TX_TIMER_ID || init_t == 0u) return TX_TIMER_ERROR;
    pthread_mutex_lock(&g_sys_mtx);
    t->tx_timer_initial_ticks = init_t;
    t->tx_timer_reschedule_ticks = resched_t;
    t->tx_timer_remaining_ticks = init_t;
    pthread_mutex_unlock(&g_sys_mtx);
    return TX_SUCCESS;
}
static thread_local void* tls_timer_ext = nullptr;
VOID* tx_nexrt_current_timer_ext(void) { return tls_timer_ext; }

VOID tx_nexrt_timer_tick(ULONG elapsed) {
    VOID (*cb[kMaxTimers])(ULONG){};
    ULONG arg[kMaxTimers]{};
    VOID* ext[kMaxTimers]{};
    unsigned fire = 0u;
    pthread_mutex_lock(&g_sys_mtx);
    for (unsigned i = 0; i < kMaxTimers; ++i) {
        TX_TIMER* t = g_timers[i];
        if (!t || t->tx_timer_id != TX_TIMER_ID || !t->tx_timer_active) continue;
        if (elapsed >= t->tx_timer_remaining_ticks) {
            t->tx_timer_remaining_ticks = t->tx_timer_reschedule_ticks;
            if (t->tx_timer_reschedule_ticks == 0u) t->tx_timer_active = 0u;
            cb[fire] = t->tx_timer_internal.tx_timer_internal_timeout_function
                           ? t->tx_timer_internal.tx_timer_internal_timeout_function
                           : t->tx_timer_expiration_function;
            arg[fire] = t->tx_timer_internal.tx_timer_internal_timeout_param;
            ext[fire] = __atomic_load_n(&t->tx_timer_nx_extension, __ATOMIC_ACQUIRE);
            fire++;
        } else {
            t->tx_timer_remaining_ticks -= elapsed;
        }
    }
    pthread_mutex_unlock(&g_sys_mtx);
    for (unsigned i = 0; i < fire; ++i) {
        if (cb[i]) {
            tls_timer_ext = ext[i];
            cb[i](arg[i]);
            tls_timer_ext = nullptr;
        }
    }
}

TX_THREAD** tx_nexrt_tls_current_ptr(void) {
    if (!tls_self) {
        thread_local TX_THREAD tls_host_main{};
        thread_local bool init = false;
        if (!init) {
            init = true;
            memset(&tls_host_main, 0, sizeof(tls_host_main));
            tls_host_main.tx_thread_id = TX_THREAD_ID;
            tls_host_main.tx_thread_name = "host_main";
            tls_host_main.tx_thread_state = TX_READY;
            auto* im = impl_of(&tls_host_main);
            pthread_mutex_init(&im->mtx, nullptr);
            pthread_cond_init(&im->cv, nullptr);
        }
        tls_self = &tls_host_main;
    }
    return &tls_self;
}

VOID _tx_thread_system_suspend(TX_THREAD* t) {
    if (!t) return;
    if (_tx_thread_preempt_disable > 0u) {
        _tx_thread_preempt_disable = _tx_thread_preempt_disable - 1u;
    }
    auto* im = impl_of(t);
    pthread_mutex_lock(&im->mtx);
    if (!t->tx_thread_suspending) {
        pthread_mutex_unlock(&im->mtx);
        return;
    }
    const ULONG wait = t->tx_thread_timer.tx_timer_internal_remaining_ticks;
    struct timespec ts{};
    if (wait != TX_WAIT_FOREVER && wait > 0u) timespec_after_ticks(ts, wait);
    int rc = 0;
    while (t->tx_thread_suspending && !im->exiting && !im->abort_wait) {
        if (wait == 0u) { rc = ETIMEDOUT; break; }
        rc = (wait == TX_WAIT_FOREVER)
                 ? pthread_cond_wait(&im->cv, &im->mtx)
                 : pthread_cond_timedwait(&im->cv, &im->mtx, &ts);
        if (rc == ETIMEDOUT) break;
    }
    im->abort_wait = false;
    if (t->tx_thread_suspending) {
        t->tx_thread_suspending = TX_FALSE;
        t->tx_thread_state = TX_READY;
        auto fn = t->tx_thread_suspend_cleanup;
        t->tx_thread_suspend_cleanup = nullptr;
        pthread_mutex_unlock(&im->mtx);
        if (fn) fn(t);
        return;
    }
    pthread_mutex_unlock(&im->mtx);
}

VOID _tx_thread_system_resume(TX_THREAD* t) {
    if (!t) return;
    auto* im = impl_of(t);
    pthread_mutex_lock(&im->mtx);
    t->tx_thread_suspending = TX_FALSE;
    t->tx_thread_state = TX_READY;
    t->tx_thread_suspend_cleanup = nullptr;
    pthread_cond_broadcast(&im->cv);
    pthread_mutex_unlock(&im->mtx);
}

VOID _tx_thread_system_preempt_check(VOID) {
    sched_yield();
}

VOID tx_nexrt_host_shutdown(VOID) {
    pthread_mutex_lock(&g_sys_mtx);
    const bool running = g_tick_running;
    g_tick_stop = true;
    g_tick_running = false;
    pthread_cond_broadcast(&g_sys_cv);
    pthread_mutex_unlock(&g_sys_mtx);
    if (running) pthread_join(g_tick_thread, nullptr);
}

} // extern "C"
