/**
 * @file nxr_pthread.cpp
 * @brief Zero-heap POSIX pthreads and Pthreads+ real-time extensions over NexRT.
 *
 * Uses only constinit static storage and caller-owned control blocks/buffers:
 * zero heap allocation, zero placement-new, zero dynamic C++ constructors.
 */
#include "nxr_pthread.h"
#include "rtos.hpp"
#include "rtos_mutex.hpp"
#include "rtos_sync.hpp"
#if RTOS_INTEGRITY_CHECK
#include "rtos_integrity.hpp"
#endif
#include <string.h>

namespace {

constexpr uint32_t kMagicMutex = 0x50584D58u; /* "PXMX" */
constexpr uint32_t kMagicCond  = 0x50584356u; /* "PXCV" */
constexpr uint32_t kMagicSem   = 0x5058534Du; /* "PXSM" */
constexpr uint32_t kMagicFq    = 0x50584651u; /* "PXFQ" */
constexpr uint32_t kMagicEvf   = 0x50584556u; /* "PXEV" */
constexpr uint32_t kMagicPool  = 0x50584D50u; /* "PXMP" */
constexpr size_t   kMinStack   = 512u;
constexpr size_t   kDefaultStack = 1024u;
constexpr int      kDefaultPriority = 10;

struct ThreadNode {
    rtos::Thread tcb;
    void* (*entry)(void*);
    void* arg;
    void* retval;
    int slot;
    bool used;
    bool detached;
    bool finished;
    bool joined;
#if RTOS_INTEGRITY_CHECK
    uintptr_t mangled_entry;
#endif
    uint32_t integrity_tag;
};

static_assert(sizeof(ThreadNode) <= sizeof(nxr_pthread_tcb_t::storage),
              "nxr_pthread_tcb_t::storage is too small for ThreadNode");

/* Constinit static pools (zero heap, zero runtime constructors). */
constinit ThreadNode g_thread_pool[NXR_PTHREAD_MAX_THREADS]{};
constinit ThreadNode* g_thread_slots[NXR_PTHREAD_MAX_THREADS]{};
constinit bool g_thread_slot_used[NXR_PTHREAD_MAX_THREADS]{};

constinit rtos::Mutex g_mtx_pool[NXR_PTHREAD_MAX_MUTEXES]{};
constinit bool g_mtx_used[NXR_PTHREAD_MAX_MUTEXES]{};

/* Each semaphore slot pairs a guard mutex with a wakeup token semaphore. */
struct SemSlot {
    bool used;
    uint32_t count;
    uint32_t max_value;
    uint32_t waiters;
};
constinit SemSlot g_sem_meta[NXR_PTHREAD_MAX_SEMS]{};
constinit rtos::Mutex g_sem_guard[NXR_PTHREAD_MAX_SEMS]{};
constinit rtos::Semaphore g_sem_wake[NXR_PTHREAD_MAX_SEMS]{
#define NXR_SEM_INIT {0u, UINT32_MAX}
    NXR_SEM_INIT, NXR_SEM_INIT, NXR_SEM_INIT, NXR_SEM_INIT,
    NXR_SEM_INIT, NXR_SEM_INIT, NXR_SEM_INIT, NXR_SEM_INIT,
    NXR_SEM_INIT, NXR_SEM_INIT, NXR_SEM_INIT, NXR_SEM_INIT,
    NXR_SEM_INIT, NXR_SEM_INIT, NXR_SEM_INIT, NXR_SEM_INIT,
    NXR_SEM_INIT, NXR_SEM_INIT, NXR_SEM_INIT, NXR_SEM_INIT,
    NXR_SEM_INIT, NXR_SEM_INIT, NXR_SEM_INIT, NXR_SEM_INIT
#undef NXR_SEM_INIT
};
static_assert(NXR_PTHREAD_MAX_SEMS <= 24, "Expand g_sem_wake initializer list if increasing NXR_PTHREAD_MAX_SEMS");

constinit rtos::EventFlags g_evf_pool[NXR_PTHREAD_MAX_EVFS]{};
constinit bool g_evf_used[NXR_PTHREAD_MAX_EVFS]{};

/* Join signaling uses one bit per thread slot (fits up to 32 slots in one EventFlags). */
static_assert(NXR_PTHREAD_MAX_THREADS <= 32, "g_join_events supports at most 32 thread slots");
constinit rtos::EventFlags g_join_events{};

#if RTOS_INTEGRITY_CHECK
uint32_t tag_thread_node(const ThreadNode& n) {
    uint32_t h = rtos::integrity::g_cookie;
    h = rtos::integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(&n));
    h = rtos::integrity::mix_ptr(h, n.mangled_entry);
    h = rtos::integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(n.arg));
    h = rtos::integrity::mix32(h, static_cast<uint32_t>(n.slot));
    h = rtos::integrity::mix32(h, (n.used ? 2u : 0u) | (n.detached ? 1u : 0u));
    return rtos::integrity::finish(h);
}
void seal_thread_node(ThreadNode& n) {
    n.mangled_entry = rtos::integrity::mangle_fn(n.entry);
    n.integrity_tag = tag_thread_node(n);
}
void check_thread_node(const ThreadNode& n) {
    if (n.integrity_tag == 0u) return;
    if (!rtos::integrity::verify_fn(n.entry, n.mangled_entry)) {
        rtos::detail::integrity_fault(rtos::FaultKind::pointer_corrupt, &n.tcb);
    }
    if (tag_thread_node(n) != n.integrity_tag) {
        rtos::detail::integrity_fault(rtos::FaultKind::control_block_corrupt, &n.tcb);
    }
}
void reseal_posix_threads() noexcept {
    for (int i = 0; i < NXR_PTHREAD_MAX_THREADS; ++i) {
        if (g_thread_slot_used[i] && g_thread_slots[i] && g_thread_slots[i]->used) {
            seal_thread_node(*g_thread_slots[i]);
        }
    }
}
uint32_t tag_mutex(const nxr_pthread_mutex_t& m) {
    uint32_t h = rtos::integrity::g_cookie;
    h = rtos::integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(&m));
    h = rtos::integrity::mix32(h, m.magic);
    h = rtos::integrity::mix32(h, static_cast<uint32_t>(m.slot));
    h = rtos::integrity::mix32(h, static_cast<uint32_t>(m.type));
    h = rtos::integrity::mix32(h, static_cast<uint32_t>(m.protocol));
    h = rtos::integrity::mix32(h, static_cast<uint32_t>(m.prioceiling));
    return rtos::integrity::finish(h);
}
uint32_t tag_cond(const nxr_pthread_cond_t& c) {
    uint32_t h = rtos::integrity::g_cookie;
    h = rtos::integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(&c));
    h = rtos::integrity::mix32(h, c.magic);
    h = rtos::integrity::mix32(h, static_cast<uint32_t>(c.guard_slot));
    h = rtos::integrity::mix32(h, static_cast<uint32_t>(c.sem_slot));
    return rtos::integrity::finish(h);
}
uint32_t tag_sem(const nxr_sem_t& s) {
    uint32_t h = rtos::integrity::g_cookie;
    h = rtos::integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(&s));
    h = rtos::integrity::mix32(h, s.magic);
    h = rtos::integrity::mix32(h, static_cast<uint32_t>(s.slot));
    h = rtos::integrity::mix32(h, s.max_value);
    return rtos::integrity::finish(h);
}
uint32_t tag_fq(const nxr_pthread_fastqueue_t& q) {
    uint32_t h = rtos::integrity::g_cookie;
    h = rtos::integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(&q));
    h = rtos::integrity::mix32(h, q.magic);
    h = rtos::integrity::mix32(h, static_cast<uint32_t>(q.lock_slot));
    h = rtos::integrity::mix32(h, static_cast<uint32_t>(q.not_empty_slot));
    h = rtos::integrity::mix32(h, static_cast<uint32_t>(q.not_full_slot));
    h = rtos::integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(q.buffer));
    h = rtos::integrity::mix_ptr(h, static_cast<uintptr_t>(q.msg_size));
    h = rtos::integrity::mix_ptr(h, static_cast<uintptr_t>(q.capacity));
    return rtos::integrity::finish(h);
}
uint32_t tag_evf(const nxr_pthread_eventflags_t& e) {
    uint32_t h = rtos::integrity::g_cookie;
    h = rtos::integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(&e));
    h = rtos::integrity::mix32(h, e.magic);
    h = rtos::integrity::mix32(h, static_cast<uint32_t>(e.slot));
    return rtos::integrity::finish(h);
}
uint32_t tag_pool(const nxr_pthread_mempool_t& p) {
    uint32_t h = rtos::integrity::g_cookie;
    h = rtos::integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(&p));
    h = rtos::integrity::mix32(h, p.magic);
    h = rtos::integrity::mix_ptr(h, reinterpret_cast<uintptr_t>(p.base));
    h = rtos::integrity::mix_ptr(h, static_cast<uintptr_t>(p.stride));
    h = rtos::integrity::mix_ptr(h, static_cast<uintptr_t>(p.block_count));
    h = rtos::integrity::mix_ptr(h, static_cast<uintptr_t>(p.free_count));
    h = rtos::integrity::mix32(h, static_cast<uint32_t>(p.free_head));
    h = rtos::integrity::mix32(h, p.alloc_mask);
    return rtos::integrity::finish(h);
}
void check_mutex_tag(const nxr_pthread_mutex_t& m) {
    if (tag_mutex(m) != m.integrity_tag) {
        rtos::detail::integrity_fault(rtos::FaultKind::control_block_corrupt, nullptr);
    }
}
void check_cond_tag(nxr_pthread_cond_t& c) {
    if (!rtos::integrity::g_reseeded) return;
    if (c.integrity_tag == 0u) { c.integrity_tag = tag_cond(c); return; }
    if (tag_cond(c) != c.integrity_tag) {
        rtos::detail::integrity_fault(rtos::FaultKind::control_block_corrupt, nullptr);
    }
}
void check_sem_tag(nxr_sem_t& s) {
    if (!rtos::integrity::g_reseeded) return;
    if (s.integrity_tag == 0u) { s.integrity_tag = tag_sem(s); return; }
    if (tag_sem(s) != s.integrity_tag) {
        rtos::detail::integrity_fault(rtos::FaultKind::control_block_corrupt, nullptr);
    }
}
void check_fq_tag(nxr_pthread_fastqueue_t& q) {
    if (!rtos::integrity::g_reseeded) return;
    if (q.integrity_tag == 0u) { q.integrity_tag = tag_fq(q); return; }
    if (tag_fq(q) != q.integrity_tag) {
        rtos::detail::integrity_fault(rtos::FaultKind::control_block_corrupt, nullptr);
    }
}
void check_evf_tag(nxr_pthread_eventflags_t& e) {
    if (!rtos::integrity::g_reseeded) return;
    if (e.integrity_tag == 0u) { e.integrity_tag = tag_evf(e); return; }
    if (tag_evf(e) != e.integrity_tag) {
        rtos::detail::integrity_fault(rtos::FaultKind::control_block_corrupt, nullptr);
    }
}
void check_pool_tag(const nxr_pthread_mempool_t& p) {
    if (tag_pool(p) != p.integrity_tag) {
        rtos::detail::integrity_fault(rtos::FaultKind::control_block_corrupt, nullptr);
    }
}
void seal_mutex(nxr_pthread_mutex_t& m) { m.integrity_tag = tag_mutex(m); }
void seal_cond(nxr_pthread_cond_t& c) { c.integrity_tag = rtos::integrity::g_reseeded ? tag_cond(c) : 0u; }
void seal_sem(nxr_sem_t& s) { s.integrity_tag = rtos::integrity::g_reseeded ? tag_sem(s) : 0u; }
void seal_fq(nxr_pthread_fastqueue_t& q) { q.integrity_tag = rtos::integrity::g_reseeded ? tag_fq(q) : 0u; }
void seal_evf(nxr_pthread_eventflags_t& e) { e.integrity_tag = rtos::integrity::g_reseeded ? tag_evf(e) : 0u; }
void seal_pool(nxr_pthread_mempool_t& p) { p.integrity_tag = tag_pool(p); }
#else
void seal_thread_node(ThreadNode&) {}
void check_thread_node(const ThreadNode&) {}
void check_mutex_tag(const nxr_pthread_mutex_t&) {}
void check_cond_tag(nxr_pthread_cond_t&) {}
void check_sem_tag(nxr_sem_t&) {}
void check_fq_tag(nxr_pthread_fastqueue_t&) {}
void check_evf_tag(nxr_pthread_eventflags_t&) {}
void check_pool_tag(const nxr_pthread_mempool_t&) {}
void seal_mutex(nxr_pthread_mutex_t&) {}
void seal_cond(nxr_pthread_cond_t&) {}
void seal_sem(nxr_sem_t&) {}
void seal_fq(nxr_pthread_fastqueue_t&) {}
void seal_evf(nxr_pthread_eventflags_t&) {}
void seal_pool(nxr_pthread_mempool_t&) {}
#endif

int alloc_mtx_slot() {
    rtos::detail::Critical lock;
    for (int i = 0; i < NXR_PTHREAD_MAX_MUTEXES; ++i) {
        if (!g_mtx_used[i]) {
            g_mtx_used[i] = true;
            return i;
        }
    }
    return -1;
}

void free_mtx_slot(int slot) {
    if (slot < 0 || slot >= NXR_PTHREAD_MAX_MUTEXES) return;
    rtos::detail::Critical lock;
    g_mtx_used[slot] = false;
}

int alloc_sem_slot(uint32_t initial, uint32_t max_val) {
    rtos::detail::Critical lock;
    for (int i = 0; i < NXR_PTHREAD_MAX_SEMS; ++i) {
        if (!g_sem_meta[i].used) {
            g_sem_meta[i] = {true, initial, max_val, 0u};
            return i;
        }
    }
    return -1;
}

void free_sem_slot(int slot) {
    if (slot < 0 || slot >= NXR_PTHREAD_MAX_SEMS) return;
    rtos::detail::Critical lock;
    g_sem_meta[slot] = {};
}

int alloc_evf_slot() {
    rtos::detail::Critical lock;
    for (int i = 0; i < NXR_PTHREAD_MAX_EVFS; ++i) {
        if (!g_evf_used[i]) {
            g_evf_used[i] = true;
            return i;
        }
    }
    return -1;
}

void free_evf_slot(int slot) {
    if (slot < 0 || slot >= NXR_PTHREAD_MAX_EVFS) return;
    rtos::detail::Critical lock;
    g_evf_used[slot] = false;
}

int alloc_thread_slot(ThreadNode* node) {
    rtos::detail::Critical lock;
    for (int i = 0; i < NXR_PTHREAD_MAX_THREADS; ++i) {
        if (!g_thread_slot_used[i]) {
            g_thread_slot_used[i] = true;
            g_thread_slots[i] = node;
            return i;
        }
    }
    return -1;
}

void free_thread_slot(int slot) {
    if (slot < 0 || slot >= NXR_PTHREAD_MAX_THREADS) return;
    rtos::detail::Critical lock;
    g_thread_slot_used[slot] = false;
    g_thread_slots[slot] = nullptr;
}

ThreadNode* find_node(const rtos::Thread* t) {
    if (!t) return nullptr;
    for (int i = 0; i < NXR_PTHREAD_MAX_THREADS; ++i) {
        if (g_thread_slot_used[i] && g_thread_slots[i] && &g_thread_slots[i]->tcb == t) {
            return g_thread_slots[i];
        }
    }
    return nullptr;
}

rtos::Tick abstime_to_ticks(const nxr_timespec_t* abstime) {
    if (!abstime || abstime->tv_sec < 0 || abstime->tv_nsec < 0 || abstime->tv_nsec >= 1000000000) {
        return 0u;
    }
    nxr_timespec_t now{};
    (void)nxr_clock_gettime(NXR_CLOCK_MONOTONIC, &now);
    const int64_t dsec = abstime->tv_sec - now.tv_sec;
    const int64_t dnsec = static_cast<int64_t>(abstime->tv_nsec) - now.tv_nsec;
    const int64_t total_ns = dsec * 1000000000LL + dnsec;
    if (total_ns <= 0) return 0u;
    const uint64_t tick_ns = 1000000000ULL / static_cast<uint64_t>(RTOS_TICK_HZ);
    uint64_t t = (static_cast<uint64_t>(total_ns) + tick_ns - 1u) / tick_ns;
    if (t > rtos::MaxWait) t = rtos::MaxWait;
    return static_cast<rtos::Tick>(t);
}

int sem_slot_post(int slot) {
    if (slot < 0 || slot >= NXR_PTHREAD_MAX_SEMS) return NXR_EINVAL;
    rtos::Result r = g_sem_guard[slot].lock(rtos::MaxWait);
    if (r != rtos::Result::ok) return NXR_EBUSY;
    SemSlot& s = g_sem_meta[slot];
    if (!s.used) {
        (void)g_sem_guard[slot].unlock();
        return NXR_EINVAL;
    }
    if (s.waiters > 0u) {
        s.waiters--;
        (void)g_sem_wake[slot].release();
    } else if (s.count < s.max_value) {
        s.count++;
    } else {
        (void)g_sem_guard[slot].unlock();
        return NXR_EAGAIN;
    }
    (void)g_sem_guard[slot].unlock();
    return 0;
}

int sem_slot_wait(int slot, bool nonblock, rtos::Tick timeout) {
    if (slot < 0 || slot >= NXR_PTHREAD_MAX_SEMS) return NXR_EINVAL;
    if (g_sem_guard[slot].lock(rtos::MaxWait) != rtos::Result::ok) return NXR_EBUSY;
    SemSlot& s = g_sem_meta[slot];
    if (!s.used) {
        (void)g_sem_guard[slot].unlock();
        return NXR_EINVAL;
    }
    if (s.count > 0u) {
        s.count--;
        (void)g_sem_guard[slot].unlock();
        return 0;
    }
    if (nonblock) {
        (void)g_sem_guard[slot].unlock();
        return NXR_EAGAIN;
    }
    if (timeout == 0u) {
        (void)g_sem_guard[slot].unlock();
        return NXR_ETIMEDOUT;
    }
    s.waiters++;
    (void)g_sem_guard[slot].unlock();
    const rtos::Result wr = g_sem_wake[slot].acquire(timeout);
    if (wr == rtos::Result::ok) return 0;
    /* Reconcile post/timeout race under guard. */
    if (g_sem_guard[slot].lock(rtos::MaxWait) == rtos::Result::ok) {
        if (g_sem_wake[slot].acquire(rtos::NoWait) == rtos::Result::ok) {
            (void)g_sem_guard[slot].unlock();
            return 0;
        }
        if (g_sem_meta[slot].waiters > 0u) g_sem_meta[slot].waiters--;
        (void)g_sem_guard[slot].unlock();
    }
    return wr == rtos::Result::timeout ? NXR_ETIMEDOUT : NXR_EINVAL;
}

void finish_thread(ThreadNode* node, void* retval) {
    node->retval = retval;
    node->finished = true;
    const uint32_t bit = 1u << static_cast<unsigned>(node->slot);
    if (node->detached) {
        free_thread_slot(node->slot);
        node->used = false;
    } else {
        (void)g_join_events.set(bit);
    }
    rtos::exit();
}

void thread_trampoline(void* raw) {
    auto* node = static_cast<ThreadNode*>(raw);
    if (!node) rtos::exit();
    check_thread_node(*node);
    void* res = node->entry ? node->entry(node->arg) : nullptr;
    finish_thread(node, res);
}

} // namespace

extern "C" {

/* ---------- Thread Attributes ---------- */

int nxr_pthread_attr_init(nxr_pthread_attr_t* attr) {
    if (!attr) return NXR_EINVAL;
    memset(attr, 0, sizeof(*attr));
    attr->stacksize = kDefaultStack;
    attr->detachstate = NXR_PTHREAD_CREATE_JOINABLE;
    attr->schedpolicy = NXR_SCHED_FIFO;
    attr->schedparam.sched_priority = kDefaultPriority;
    attr->preemption_threshold = -1;
    return 0;
}

int nxr_pthread_attr_destroy(nxr_pthread_attr_t* attr) {
    if (!attr) return NXR_EINVAL;
    memset(attr, 0, sizeof(*attr));
    return 0;
}

int nxr_pthread_attr_setstack(nxr_pthread_attr_t* attr, void* stackaddr, size_t stacksize) {
    if (!attr || !stackaddr || stacksize < kMinStack || (stacksize % 16u) != 0u) return NXR_EINVAL;
    attr->stackaddr = stackaddr;
    attr->stacksize = stacksize;
    return 0;
}

int nxr_pthread_attr_getstack(const nxr_pthread_attr_t* attr, void** stackaddr, size_t* stacksize) {
    if (!attr || !stackaddr || !stacksize) return NXR_EINVAL;
    *stackaddr = attr->stackaddr;
    *stacksize = attr->stacksize;
    return 0;
}

int nxr_pthread_attr_setstacksize(nxr_pthread_attr_t* attr, size_t stacksize) {
    if (!attr || stacksize < kMinStack || (stacksize % 16u) != 0u) return NXR_EINVAL;
    attr->stacksize = stacksize;
    return 0;
}

int nxr_pthread_attr_getstacksize(const nxr_pthread_attr_t* attr, size_t* stacksize) {
    if (!attr || !stacksize) return NXR_EINVAL;
    *stacksize = attr->stacksize;
    return 0;
}

int nxr_pthread_attr_setdetachstate(nxr_pthread_attr_t* attr, int detachstate) {
    if (!attr || (detachstate != NXR_PTHREAD_CREATE_JOINABLE && detachstate != NXR_PTHREAD_CREATE_DETACHED)) {
        return NXR_EINVAL;
    }
    attr->detachstate = detachstate;
    return 0;
}

int nxr_pthread_attr_getdetachstate(const nxr_pthread_attr_t* attr, int* detachstate) {
    if (!attr || !detachstate) return NXR_EINVAL;
    *detachstate = attr->detachstate;
    return 0;
}

int nxr_pthread_attr_setschedparam(nxr_pthread_attr_t* attr, const nxr_sched_param_t* param) {
    if (!attr || !param || param->sched_priority < 0 || param->sched_priority > 255) return NXR_EINVAL;
    attr->schedparam = *param;
    return 0;
}

int nxr_pthread_attr_getschedparam(const nxr_pthread_attr_t* attr, nxr_sched_param_t* param) {
    if (!attr || !param) return NXR_EINVAL;
    *param = attr->schedparam;
    return 0;
}

int nxr_pthread_attr_setschedpolicy(nxr_pthread_attr_t* attr, int policy) {
    if (!attr || (policy != NXR_SCHED_FIFO && policy != NXR_SCHED_RR)) return NXR_EINVAL;
    attr->schedpolicy = policy;
    return 0;
}

int nxr_pthread_attr_getschedpolicy(const nxr_pthread_attr_t* attr, int* policy) {
    if (!attr || !policy) return NXR_EINVAL;
    *policy = attr->schedpolicy;
    return 0;
}

int nxr_pthread_attr_setcontroladdr(nxr_pthread_attr_t* attr, nxr_pthread_tcb_t* tcb) {
    if (!attr) return NXR_EINVAL;
    attr->controladdr = tcb;
    return 0;
}

int nxr_pthread_attr_getcontroladdr(const nxr_pthread_attr_t* attr, nxr_pthread_tcb_t** tcb) {
    if (!attr || !tcb) return NXR_EINVAL;
    *tcb = attr->controladdr;
    return 0;
}

int nxr_pthread_attr_setname(nxr_pthread_attr_t* attr, const char* name) {
    if (!attr) return NXR_EINVAL;
    attr->name = name;
    return 0;
}

int nxr_pthread_attr_getname(const nxr_pthread_attr_t* attr, const char** name) {
    if (!attr || !name) return NXR_EINVAL;
    *name = attr->name;
    return 0;
}

int nxr_pthread_attr_setpreemptionthreshold(nxr_pthread_attr_t* attr, int threshold) {
    if (!attr || threshold < 0 || threshold > 255) return NXR_EINVAL;
    attr->preemption_threshold = threshold;
    return 0;
}

/* ---------- Thread Lifecycle ---------- */

int nxr_pthread_create(nxr_pthread_t* thread, const nxr_pthread_attr_t* attr,
                       void* (*start_routine)(void*), void* arg) {
    if (!thread || !start_routine || !attr || !attr->stackaddr || attr->stacksize < kMinStack) {
        return NXR_EINVAL;
    }
    const uint8_t prio = static_cast<uint8_t>(attr->schedparam.sched_priority);
    if (attr->preemption_threshold >= 0 && static_cast<uint8_t>(attr->preemption_threshold) < prio) {
        return NXR_EINVAL;
    }
    ThreadNode* node = nullptr;
    if (attr->controladdr) {
        node = reinterpret_cast<ThreadNode*>(attr->controladdr->storage);
        *node = ThreadNode{};
    } else {
        rtos::detail::Critical lock;
        for (int i = 0; i < NXR_PTHREAD_MAX_THREADS; ++i) {
            if (!g_thread_pool[i].used) {
                g_thread_pool[i] = ThreadNode{};
                g_thread_pool[i].used = true;
                node = &g_thread_pool[i];
                break;
            }
        }
        if (!node) return NXR_EAGAIN;
    }
    const int slot = alloc_thread_slot(node);
    if (slot < 0) {
        node->used = false;
        return NXR_EAGAIN;
    }
    node->used = true;
    node->entry = start_routine;
    node->arg = arg;
    node->slot = slot;
    node->detached = (attr->detachstate == NXR_PTHREAD_CREATE_DETACHED);
    node->finished = false;
    node->joined = false;

    if (!rtos::create(node->tcb, &thread_trampoline, node, prio,
                      attr->stackaddr, attr->stacksize, attr->name ? attr->name : "pthread")) {
        free_thread_slot(slot);
        node->used = false;
        return NXR_EINVAL;
    }
    if (attr->preemption_threshold >= 0) {
        const uint8_t thr = static_cast<uint8_t>(attr->preemption_threshold);
        if (thr < prio || !rtos::set_preemption_threshold(node->tcb, thr)) {
            free_thread_slot(slot);
            node->used = false;
            return NXR_EINVAL;
        }
    }
    seal_thread_node(*node);
#if RTOS_INTEGRITY_CHECK
    if (!rtos::integrity::g_reseeded) {
        (void)rtos::integrity::register_reseal_hook(&reseal_posix_threads);
    }
#endif
    *thread = node;
    return 0;
}

int nxr_pthread_join(nxr_pthread_t thread, void** retval) {
    auto* node = static_cast<ThreadNode*>(thread);
    if (!node || node->slot < 0 || node->slot >= NXR_PTHREAD_MAX_THREADS) return NXR_ESRCH;
    check_thread_node(*node);
    if (node->detached || node->joined) return NXR_EINVAL;
    if (node == static_cast<ThreadNode*>(nxr_pthread_self())) return NXR_EDEADLK;
    const uint32_t bit = 1u << static_cast<unsigned>(node->slot);
    if (!node->finished) {
        uint32_t obs = 0u;
        const rtos::Result r = g_join_events.wait_any(bit, obs, rtos::MaxWait, rtos::EventClear::yes);
        if (r != rtos::Result::ok) return NXR_ETIMEDOUT;
    } else {
        (void)g_join_events.clear(bit);
    }
    if (retval) *retval = node->retval;
    node->joined = true;
    free_thread_slot(node->slot);
    node->used = false;
    node->integrity_tag = 0u;
    return 0;
}

int nxr_pthread_detach(nxr_pthread_t thread) {
    auto* node = static_cast<ThreadNode*>(thread);
    if (!node || !node->used) return NXR_ESRCH;
    check_thread_node(*node);
    if (node->detached) return NXR_EINVAL;
    node->detached = true;
    if (node->finished) {
        free_thread_slot(node->slot);
        node->used = false;
        node->integrity_tag = 0u;
    } else {
        seal_thread_node(*node);
    }
    return 0;
}

void nxr_pthread_exit(void* retval) {
    auto* node = find_node(rtos::detail::calling_thread());
    if (node) finish_thread(node, retval);
    rtos::exit();
}

nxr_pthread_t nxr_pthread_self(void) {
    return find_node(rtos::detail::calling_thread());
}

int nxr_pthread_equal(nxr_pthread_t t1, nxr_pthread_t t2) {
    return t1 == t2 ? 1 : 0;
}

int nxr_sched_yield(void) {
    rtos::yield();
    return 0;
}

/* ---------- Mutexes ---------- */

int nxr_pthread_mutexattr_init(nxr_pthread_mutexattr_t* attr) {
    if (!attr) return NXR_EINVAL;
    attr->type = NXR_PTHREAD_MUTEX_NORMAL;
    attr->protocol = NXR_PTHREAD_PRIO_INHERIT;
    attr->prioceiling = 0;
    return 0;
}

int nxr_pthread_mutexattr_destroy(nxr_pthread_mutexattr_t* attr) {
    if (!attr) return NXR_EINVAL;
    memset(attr, 0, sizeof(*attr));
    return 0;
}

int nxr_pthread_mutexattr_settype(nxr_pthread_mutexattr_t* attr, int type) {
    if (!attr || (type != NXR_PTHREAD_MUTEX_NORMAL && type != NXR_PTHREAD_MUTEX_RECURSIVE &&
                  type != NXR_PTHREAD_MUTEX_ERRORCHECK)) return NXR_EINVAL;
    attr->type = type;
    return 0;
}

int nxr_pthread_mutexattr_gettype(const nxr_pthread_mutexattr_t* attr, int* type) {
    if (!attr || !type) return NXR_EINVAL;
    *type = attr->type;
    return 0;
}

int nxr_pthread_mutexattr_setprotocol(nxr_pthread_mutexattr_t* attr, int protocol) {
    if (!attr || (protocol != NXR_PTHREAD_PRIO_NONE && protocol != NXR_PTHREAD_PRIO_INHERIT &&
                  protocol != NXR_PTHREAD_PRIO_PROTECT)) return NXR_EINVAL;
    attr->protocol = protocol;
    return 0;
}

int nxr_pthread_mutexattr_getprotocol(const nxr_pthread_mutexattr_t* attr, int* protocol) {
    if (!attr || !protocol) return NXR_EINVAL;
    *protocol = attr->protocol;
    return 0;
}

int nxr_pthread_mutexattr_setprioceiling(nxr_pthread_mutexattr_t* attr, int prioceiling) {
    if (!attr || prioceiling < 0 || prioceiling > 255) return NXR_EINVAL;
    attr->prioceiling = prioceiling;
    return 0;
}

int nxr_pthread_mutexattr_getprioceiling(const nxr_pthread_mutexattr_t* attr, int* prioceiling) {
    if (!attr || !prioceiling) return NXR_EINVAL;
    *prioceiling = attr->prioceiling;
    return 0;
}

int nxr_pthread_mutex_init(nxr_pthread_mutex_t* mutex, const nxr_pthread_mutexattr_t* attr) {
    if (!mutex) return NXR_EINVAL;
    const int slot = alloc_mtx_slot();
    if (slot < 0) return NXR_ENOMEM;
    memset(mutex, 0, sizeof(*mutex));
    mutex->magic = kMagicMutex;
    mutex->slot = slot;
    mutex->type = attr ? attr->type : NXR_PTHREAD_MUTEX_NORMAL;
    mutex->protocol = attr ? attr->protocol : NXR_PTHREAD_PRIO_INHERIT;
    mutex->prioceiling = attr ? attr->prioceiling : 0;
    seal_mutex(*mutex);
    return 0;
}

int nxr_pthread_mutex_destroy(nxr_pthread_mutex_t* mutex) {
    if (!mutex || mutex->magic != kMagicMutex) return NXR_EINVAL;
    check_mutex_tag(*mutex);
    if (mutex->owner != nullptr) return NXR_EBUSY;
    free_mtx_slot(mutex->slot);
    mutex->magic = 0u;
    mutex->slot = -1;
    return 0;
}

static int mutex_lock_impl(nxr_pthread_mutex_t* mutex, rtos::Tick timeout, bool trylock) {
    if (!mutex || mutex->magic != kMagicMutex) return NXR_EINVAL;
    check_mutex_tag(*mutex);
    auto* self = rtos::detail::calling_thread();
    if (!self) return NXR_EPERM;
    {
        rtos::detail::Critical lock;
        if (mutex->owner == self) {
            if (mutex->type == NXR_PTHREAD_MUTEX_RECURSIVE) {
                if (mutex->recursion == UINT32_MAX) return NXR_EAGAIN;
                mutex->recursion++;
                return 0;
            }
            if (mutex->type == NXR_PTHREAD_MUTEX_ERRORCHECK) return NXR_EDEADLK;
        }
        if (mutex->protocol == NXR_PTHREAD_PRIO_PROTECT &&
            self->priority > static_cast<uint8_t>(mutex->prioceiling)) {
            return NXR_EINVAL;
        }
    }
    const rtos::Result r = g_mtx_pool[mutex->slot].lock(trylock ? rtos::NoWait : timeout);
    if (r == rtos::Result::busy) return trylock ? NXR_EBUSY : NXR_ETIMEDOUT;
    if (r == rtos::Result::timeout) return NXR_ETIMEDOUT;
    if (r == rtos::Result::deadlock) return NXR_EDEADLK;
    if (r != rtos::Result::ok) return NXR_EINVAL;
    mutex->owner = self;
    mutex->recursion = 1u;
    if (mutex->protocol == NXR_PTHREAD_PRIO_PROTECT) {
        mutex->saved_priority = self->priority;
        mutex->saved_threshold = self->preemption_threshold;
        const uint8_t ceil = static_cast<uint8_t>(mutex->prioceiling);
        if (ceil > self->priority) {
            (void)rtos::set_priority(*self, ceil);
        }
    }
    return 0;
}

int nxr_pthread_mutex_lock(nxr_pthread_mutex_t* mutex) {
    return mutex_lock_impl(mutex, rtos::MaxWait, false);
}

int nxr_pthread_mutex_trylock(nxr_pthread_mutex_t* mutex) {
    return mutex_lock_impl(mutex, rtos::NoWait, true);
}

int nxr_pthread_mutex_timedlock(nxr_pthread_mutex_t* mutex, const nxr_timespec_t* abstime) {
    if (!abstime) return NXR_EINVAL;
    const rtos::Tick ticks = abstime_to_ticks(abstime);
    if (ticks == 0u) {
        const int r = mutex_lock_impl(mutex, rtos::NoWait, true);
        return r == NXR_EBUSY ? NXR_ETIMEDOUT : r;
    }
    return mutex_lock_impl(mutex, ticks, false);
}

int nxr_pthread_mutex_unlock(nxr_pthread_mutex_t* mutex) {
    if (!mutex || mutex->magic != kMagicMutex) return NXR_EINVAL;
    check_mutex_tag(*mutex);
    auto* self = rtos::detail::calling_thread();
    if (!self || mutex->owner != self) return NXR_EPERM;
    if (mutex->recursion > 1u) {
        mutex->recursion--;
        return 0;
    }
    const bool restore_prio = (mutex->protocol == NXR_PTHREAD_PRIO_PROTECT);
    const uint8_t saved_p = mutex->saved_priority;
    const uint8_t saved_t = mutex->saved_threshold;
    mutex->owner = nullptr;
    mutex->recursion = 0u;
    const rtos::Result r = g_mtx_pool[mutex->slot].unlock();
    if (restore_prio && self->priority != saved_p) {
        (void)rtos::set_priority(*self, saved_p);
        if (saved_t >= saved_p) (void)rtos::set_preemption_threshold(*self, saved_t);
    }
    return r == rtos::Result::ok ? 0 : NXR_EPERM;
}

/* ---------- Condition Variables ---------- */

int nxr_pthread_condattr_init(nxr_pthread_condattr_t* attr) {
    if (!attr) return NXR_EINVAL;
    attr->pshared = 0;
    return 0;
}

int nxr_pthread_condattr_destroy(nxr_pthread_condattr_t* attr) {
    if (!attr) return NXR_EINVAL;
    memset(attr, 0, sizeof(*attr));
    return 0;
}

int nxr_pthread_cond_init(nxr_pthread_cond_t* cond, const nxr_pthread_condattr_t*) {
    if (!cond) return NXR_EINVAL;
    const int gs = alloc_mtx_slot();
    if (gs < 0) return NXR_ENOMEM;
    const int ss = alloc_sem_slot(0u, UINT32_MAX);
    if (ss < 0) {
        free_mtx_slot(gs);
        return NXR_ENOMEM;
    }
    memset(cond, 0, sizeof(*cond));
    cond->magic = kMagicCond;
    cond->guard_slot = gs;
    cond->sem_slot = ss;
    seal_cond(*cond);
    return 0;
}

int nxr_pthread_cond_destroy(nxr_pthread_cond_t* cond) {
    if (!cond || cond->magic != kMagicCond) return NXR_EINVAL;
    check_cond_tag(*cond);
    if (cond->waiters > 0u) return NXR_EBUSY;
    free_sem_slot(cond->sem_slot);
    free_mtx_slot(cond->guard_slot);
    cond->magic = 0u;
    cond->integrity_tag = 0u;
    return 0;
}

static int cond_wait_impl(nxr_pthread_cond_t* cond, nxr_pthread_mutex_t* mutex,
                          bool timed, const nxr_timespec_t* abstime) {
    if (!cond || cond->magic != kMagicCond || !mutex || mutex->magic != kMagicMutex) return NXR_EINVAL;
    check_cond_tag(*cond);
    check_mutex_tag(*mutex);
    const rtos::Tick wait_ticks = timed ? abstime_to_ticks(abstime) : rtos::MaxWait;
    if (g_mtx_pool[cond->guard_slot].lock(rtos::MaxWait) != rtos::Result::ok) return NXR_EBUSY;
    cond->waiters++;
    (void)g_mtx_pool[cond->guard_slot].unlock();

    const int ur = nxr_pthread_mutex_unlock(mutex);
    if (ur != 0) {
        if (g_mtx_pool[cond->guard_slot].lock(rtos::MaxWait) == rtos::Result::ok) {
            if (cond->waiters > 0u) cond->waiters--;
            (void)g_mtx_pool[cond->guard_slot].unlock();
        }
        return ur;
    }

    const int wr = sem_slot_wait(cond->sem_slot, false, wait_ticks);
    if (wr == NXR_ETIMEDOUT) {
        if (g_mtx_pool[cond->guard_slot].lock(rtos::MaxWait) == rtos::Result::ok) {
            if (cond->waiters > 0u) cond->waiters--;
            (void)g_mtx_pool[cond->guard_slot].unlock();
        }
    }
    const int lr = nxr_pthread_mutex_lock(mutex);
    return wr != 0 ? wr : lr;
}

int nxr_pthread_cond_wait(nxr_pthread_cond_t* cond, nxr_pthread_mutex_t* mutex) {
    return cond_wait_impl(cond, mutex, false, nullptr);
}

int nxr_pthread_cond_timedwait(nxr_pthread_cond_t* cond, nxr_pthread_mutex_t* mutex,
                               const nxr_timespec_t* abstime) {
    if (!abstime) return NXR_EINVAL;
    return cond_wait_impl(cond, mutex, true, abstime);
}

int nxr_pthread_cond_signal(nxr_pthread_cond_t* cond) {
    if (!cond || cond->magic != kMagicCond) return NXR_EINVAL;
    check_cond_tag(*cond);
    if (g_mtx_pool[cond->guard_slot].lock(rtos::MaxWait) != rtos::Result::ok) return NXR_EBUSY;
    if (cond->waiters > 0u) {
        cond->waiters--;
        (void)sem_slot_post(cond->sem_slot);
    }
    (void)g_mtx_pool[cond->guard_slot].unlock();
    return 0;
}

int nxr_pthread_cond_broadcast(nxr_pthread_cond_t* cond) {
    if (!cond || cond->magic != kMagicCond) return NXR_EINVAL;
    check_cond_tag(*cond);
    if (g_mtx_pool[cond->guard_slot].lock(rtos::MaxWait) != rtos::Result::ok) return NXR_EBUSY;
    const uint32_t n = cond->waiters;
    cond->waiters = 0u;
    for (uint32_t i = 0; i < n; ++i) {
        (void)sem_slot_post(cond->sem_slot);
    }
    (void)g_mtx_pool[cond->guard_slot].unlock();
    return 0;
}

/* ---------- Semaphores ---------- */

int nxr_sem_init(nxr_sem_t* sem, int, unsigned int value) {
    if (!sem) return NXR_EINVAL;
    const int slot = alloc_sem_slot(static_cast<uint32_t>(value), UINT32_MAX);
    if (slot < 0) return NXR_ENOSPC;
    memset(sem, 0, sizeof(*sem));
    sem->magic = kMagicSem;
    sem->slot = slot;
    sem->max_value = UINT32_MAX;
    seal_sem(*sem);
    return 0;
}

int nxr_sem_destroy(nxr_sem_t* sem) {
    if (!sem || sem->magic != kMagicSem) return NXR_EINVAL;
    check_sem_tag(*sem);
    free_sem_slot(sem->slot);
    sem->magic = 0u;
    sem->integrity_tag = 0u;
    return 0;
}

int nxr_sem_wait(nxr_sem_t* sem) {
    if (!sem || sem->magic != kMagicSem) return NXR_EINVAL;
    check_sem_tag(*sem);
    return sem_slot_wait(sem->slot, false, rtos::MaxWait);
}

int nxr_sem_trywait(nxr_sem_t* sem) {
    if (!sem || sem->magic != kMagicSem) return NXR_EINVAL;
    check_sem_tag(*sem);
    return sem_slot_wait(sem->slot, true, rtos::NoWait);
}

int nxr_sem_timedwait(nxr_sem_t* sem, const nxr_timespec_t* abstime) {
    if (!sem || sem->magic != kMagicSem || !abstime) return NXR_EINVAL;
    check_sem_tag(*sem);
    return sem_slot_wait(sem->slot, false, abstime_to_ticks(abstime));
}

int nxr_sem_post(nxr_sem_t* sem) {
    if (!sem || sem->magic != kMagicSem) return NXR_EINVAL;
    check_sem_tag(*sem);
    return sem_slot_post(sem->slot);
}

int nxr_sem_getvalue(nxr_sem_t* sem, int* sval) {
    if (!sem || sem->magic != kMagicSem || !sval) return NXR_EINVAL;
    check_sem_tag(*sem);
    rtos::detail::Critical lock;
    *sval = static_cast<int>(g_sem_meta[sem->slot].count);
    return 0;
}

/* ---------- Clocks & Sleep ---------- */

int nxr_clock_gettime(int clk_id, nxr_timespec_t* tp) {
    if (!tp || (clk_id != NXR_CLOCK_MONOTONIC && clk_id != NXR_CLOCK_REALTIME)) return NXR_EINVAL;
    const uint64_t ticks = static_cast<uint64_t>(rtos::ticks());
    const uint64_t hz = static_cast<uint64_t>(RTOS_TICK_HZ);
    tp->tv_sec = static_cast<int64_t>(ticks / hz);
    tp->tv_nsec = static_cast<int32_t>((ticks % hz) * (1000000000ULL / hz));
    tp->_pad = 0;
    return 0;
}

int nxr_clock_getres(int clk_id, nxr_timespec_t* res) {
    if (!res || (clk_id != NXR_CLOCK_MONOTONIC && clk_id != NXR_CLOCK_REALTIME)) return NXR_EINVAL;
    res->tv_sec = 0;
    res->tv_nsec = static_cast<int32_t>(1000000000ULL / static_cast<uint64_t>(RTOS_TICK_HZ));
    res->_pad = 0;
    return 0;
}

int nxr_nanosleep(const nxr_timespec_t* req, nxr_timespec_t* rem) {
    if (!req || req->tv_sec < 0 || req->tv_nsec < 0 || req->tv_nsec >= 1000000000) return NXR_EINVAL;
    const uint64_t total_ns = static_cast<uint64_t>(req->tv_sec) * 1000000000ULL +
                              static_cast<uint64_t>(req->tv_nsec);
    const uint64_t tick_ns = 1000000000ULL / static_cast<uint64_t>(RTOS_TICK_HZ);
    uint64_t ticks = (total_ns + tick_ns - 1u) / tick_ns;
    if (ticks == 0u) {
        rtos::yield();
    } else {
        if (ticks > rtos::MaxWait) ticks = rtos::MaxWait;
        if (!rtos::sleep_for(static_cast<rtos::Tick>(ticks))) return NXR_EINVAL;
    }
    if (rem) { rem->tv_sec = 0; rem->tv_nsec = 0; rem->_pad = 0; }
    return 0;
}

int nxr_usleep(uint32_t usec) {
    nxr_timespec_t req{static_cast<int64_t>(usec / 1000000u),
                       static_cast<int32_t>((usec % 1000000u) * 1000u), 0};
    return nxr_nanosleep(&req, nullptr);
}

/* ---------- Pthreads+ Fast Queue ---------- */

int nxr_pthread_fastqueue_create(nxr_pthread_fastqueue_t* fq, void* buffer,
                                 size_t msg_size, size_t capacity) {
    if (!fq || !buffer || msg_size == 0u || capacity == 0u) return NXR_EINVAL;
    const int ls = alloc_mtx_slot();
    if (ls < 0) return NXR_ENOMEM;
    const int nes = alloc_sem_slot(0u, static_cast<uint32_t>(capacity));
    if (nes < 0) { free_mtx_slot(ls); return NXR_ENOMEM; }
    const int nfs = alloc_sem_slot(static_cast<uint32_t>(capacity), static_cast<uint32_t>(capacity));
    if (nfs < 0) { free_sem_slot(nes); free_mtx_slot(ls); return NXR_ENOMEM; }
    memset(fq, 0, sizeof(*fq));
    fq->magic = kMagicFq;
    fq->lock_slot = ls;
    fq->not_empty_slot = nes;
    fq->not_full_slot = nfs;
    fq->buffer = static_cast<unsigned char*>(buffer);
    fq->msg_size = msg_size;
    fq->capacity = capacity;
    seal_fq(*fq);
    return 0;
}

int nxr_pthread_fastqueue_destroy(nxr_pthread_fastqueue_t* fq) {
    if (!fq || fq->magic != kMagicFq) return NXR_EINVAL;
    check_fq_tag(*fq);
    free_sem_slot(fq->not_full_slot);
    free_sem_slot(fq->not_empty_slot);
    free_mtx_slot(fq->lock_slot);
    fq->magic = 0u;
    fq->integrity_tag = 0u;
    return 0;
}

static int fq_send_impl(nxr_pthread_fastqueue_t* fq, const void* msg, bool nonblock, rtos::Tick ticks) {
    if (!fq || fq->magic != kMagicFq || !msg) return NXR_EINVAL;
    check_fq_tag(*fq);
    const int wr = sem_slot_wait(fq->not_full_slot, nonblock, ticks);
    if (wr != 0) return wr;
    if (g_mtx_pool[fq->lock_slot].lock(rtos::MaxWait) != rtos::Result::ok) return NXR_EBUSY;
    memcpy(fq->buffer + fq->head * fq->msg_size, msg, fq->msg_size);
    fq->head = (fq->head + 1u) % fq->capacity;
    fq->count++;
    (void)g_mtx_pool[fq->lock_slot].unlock();
    (void)sem_slot_post(fq->not_empty_slot);
    return 0;
}

static int fq_recv_impl(nxr_pthread_fastqueue_t* fq, void* msg, bool nonblock, rtos::Tick ticks) {
    if (!fq || fq->magic != kMagicFq || !msg) return NXR_EINVAL;
    check_fq_tag(*fq);
    const int wr = sem_slot_wait(fq->not_empty_slot, nonblock, ticks);
    if (wr != 0) return wr;
    if (g_mtx_pool[fq->lock_slot].lock(rtos::MaxWait) != rtos::Result::ok) return NXR_EBUSY;
    memcpy(msg, fq->buffer + fq->tail * fq->msg_size, fq->msg_size);
    fq->tail = (fq->tail + 1u) % fq->capacity;
    fq->count--;
    (void)g_mtx_pool[fq->lock_slot].unlock();
    (void)sem_slot_post(fq->not_full_slot);
    return 0;
}

int nxr_pthread_fastqueue_send(nxr_pthread_fastqueue_t* fq, const void* msg) {
    return fq_send_impl(fq, msg, false, rtos::MaxWait);
}
int nxr_pthread_fastqueue_trysend(nxr_pthread_fastqueue_t* fq, const void* msg) {
    return fq_send_impl(fq, msg, true, rtos::NoWait);
}
int nxr_pthread_fastqueue_timedsend(nxr_pthread_fastqueue_t* fq, const void* msg,
                                    const nxr_timespec_t* abstime) {
    if (!abstime) return NXR_EINVAL;
    return fq_send_impl(fq, msg, false, abstime_to_ticks(abstime));
}
int nxr_pthread_fastqueue_receive(nxr_pthread_fastqueue_t* fq, void* msg) {
    return fq_recv_impl(fq, msg, false, rtos::MaxWait);
}
int nxr_pthread_fastqueue_tryreceive(nxr_pthread_fastqueue_t* fq, void* msg) {
    return fq_recv_impl(fq, msg, true, rtos::NoWait);
}
int nxr_pthread_fastqueue_timedreceive(nxr_pthread_fastqueue_t* fq, void* msg,
                                       const nxr_timespec_t* abstime) {
    if (!abstime) return NXR_EINVAL;
    return fq_recv_impl(fq, msg, false, abstime_to_ticks(abstime));
}

/* ---------- Pthreads+ Event Flags ---------- */

int nxr_pthread_eventflags_create(nxr_pthread_eventflags_t* ev) {
    if (!ev) return NXR_EINVAL;
    const int slot = alloc_evf_slot();
    if (slot < 0) return NXR_ENOMEM;
    memset(ev, 0, sizeof(*ev));
    ev->magic = kMagicEvf;
    ev->slot = slot;
    /* Clear any stale bits from prior lifetime of this static slot. */
    (void)g_evf_pool[slot].clear(0xFFFFFFFFu);
    seal_evf(*ev);
    return 0;
}

int nxr_pthread_eventflags_destroy(nxr_pthread_eventflags_t* ev) {
    if (!ev || ev->magic != kMagicEvf) return NXR_EINVAL;
    check_evf_tag(*ev);
    free_evf_slot(ev->slot);
    ev->magic = 0u;
    ev->integrity_tag = 0u;
    return 0;
}

int nxr_pthread_eventflags_set(nxr_pthread_eventflags_t* ev, uint32_t bits) {
    if (!ev || ev->magic != kMagicEvf || bits == 0u) return NXR_EINVAL;
    check_evf_tag(*ev);
    return g_evf_pool[ev->slot].set(bits) == rtos::Result::ok ? 0 : NXR_EINVAL;
}

int nxr_pthread_eventflags_clear(nxr_pthread_eventflags_t* ev, uint32_t bits) {
    if (!ev || ev->magic != kMagicEvf || bits == 0u) return NXR_EINVAL;
    check_evf_tag(*ev);
    return g_evf_pool[ev->slot].clear(bits) == rtos::Result::ok ? 0 : NXR_EINVAL;
}

static int evf_wait_impl(nxr_pthread_eventflags_t* ev, uint32_t requested,
                         uint32_t options, uint32_t* observed, rtos::Tick ticks) {
    if (!ev || ev->magic != kMagicEvf || requested == 0u || !observed) return NXR_EINVAL;
    check_evf_tag(*ev);
    const bool all = (options & NXR_EVF_WAIT_ALL) != 0u;
    const bool clr = (options & NXR_EVF_CLEAR_ON_SUCCESS) != 0u;
    const rtos::Result r = g_evf_pool[ev->slot].wait(requested, *observed, ticks, all, clr);
    if (r == rtos::Result::ok) return 0;
    if (r == rtos::Result::timeout || r == rtos::Result::empty) return NXR_ETIMEDOUT;
    return NXR_EINVAL;
}

int nxr_pthread_eventflags_wait(nxr_pthread_eventflags_t* ev, uint32_t requested,
                                uint32_t options, uint32_t* observed) {
    return evf_wait_impl(ev, requested, options, observed, rtos::MaxWait);
}

int nxr_pthread_eventflags_timedwait(nxr_pthread_eventflags_t* ev, uint32_t requested,
                                     uint32_t options, uint32_t* observed,
                                     const nxr_timespec_t* abstime) {
    if (!abstime) return NXR_EINVAL;
    return evf_wait_impl(ev, requested, options, observed, abstime_to_ticks(abstime));
}

/* ---------- Pthreads+ Fixed-Size Memory Pool ---------- */

int nxr_pthread_mempool_create(nxr_pthread_mempool_t* pool, void* storage,
                               size_t storage_bytes, size_t block_size) {
    if (!pool || !storage || block_size == 0u) return NXR_EINVAL;
    size_t stride = (block_size + 7u) & ~size_t{7u};
    if (stride < sizeof(int32_t)) stride = sizeof(int32_t);
    const size_t count = storage_bytes / stride;
    if (count == 0u || count > 32u) return NXR_EINVAL;
    const int ls = alloc_mtx_slot();
    if (ls < 0) return NXR_ENOMEM;
    const int ss = alloc_sem_slot(static_cast<uint32_t>(count), static_cast<uint32_t>(count));
    if (ss < 0) { free_mtx_slot(ls); return NXR_ENOMEM; }
    memset(pool, 0, sizeof(*pool));
    pool->magic = kMagicPool;
    pool->lock_slot = ls;
    pool->sem_slot = ss;
    pool->base = static_cast<unsigned char*>(storage);
    pool->block_size = block_size;
    pool->block_count = count;
    pool->stride = stride;
    pool->free_count = count;
    pool->free_head = 0;
    pool->alloc_mask = 0u;
    for (size_t i = 0; i < count; ++i) {
        const int32_t next = (i + 1u < count) ? static_cast<int32_t>(i + 1u) : -1;
        memcpy(pool->base + i * stride, &next, sizeof(next));
    }
    seal_pool(*pool);
    return 0;
}

int nxr_pthread_mempool_destroy(nxr_pthread_mempool_t* pool) {
    if (!pool || pool->magic != kMagicPool) return NXR_EINVAL;
    check_pool_tag(*pool);
    if (pool->free_count != pool->block_count) return NXR_EBUSY;
    free_sem_slot(pool->sem_slot);
    free_mtx_slot(pool->lock_slot);
    pool->magic = 0u;
    return 0;
}

static int mempool_alloc_impl(nxr_pthread_mempool_t* pool, void** out_block, bool nonblock) {
    if (!pool || pool->magic != kMagicPool || !out_block) return NXR_EINVAL;
    check_pool_tag(*pool);
    *out_block = nullptr;
    const int wr = sem_slot_wait(pool->sem_slot, nonblock, rtos::MaxWait);
    if (wr != 0) return wr;
    if (g_mtx_pool[pool->lock_slot].lock(rtos::MaxWait) != rtos::Result::ok) return NXR_EBUSY;
    check_pool_tag(*pool);
    if (pool->free_head < 0 || static_cast<size_t>(pool->free_head) >= pool->block_count) {
        (void)g_mtx_pool[pool->lock_slot].unlock();
        return NXR_ENOMEM;
    }
    const int32_t idx = pool->free_head;
    int32_t next = -1;
    unsigned char* blk = pool->base + static_cast<size_t>(idx) * pool->stride;
    memcpy(&next, blk, sizeof(next));
    pool->free_head = next;
    pool->free_count--;
    pool->alloc_mask |= (1u << static_cast<unsigned>(idx));
    seal_pool(*pool);
    (void)g_mtx_pool[pool->lock_slot].unlock();
    *out_block = blk;
    return 0;
}

int nxr_pthread_mempool_allocate(nxr_pthread_mempool_t* pool, void** out_block) {
    return mempool_alloc_impl(pool, out_block, false);
}

int nxr_pthread_mempool_tryallocate(nxr_pthread_mempool_t* pool, void** out_block) {
    return mempool_alloc_impl(pool, out_block, true);
}

int nxr_pthread_mempool_release(nxr_pthread_mempool_t* pool, void* block) {
    if (!pool || pool->magic != kMagicPool || !block) return NXR_EINVAL;
    if (g_mtx_pool[pool->lock_slot].lock(rtos::MaxWait) != rtos::Result::ok) return NXR_EBUSY;
    check_pool_tag(*pool);
    const uintptr_t base = reinterpret_cast<uintptr_t>(pool->base);
    const uintptr_t addr = reinterpret_cast<uintptr_t>(block);
    const uintptr_t total = pool->block_count * pool->stride;
    if (addr < base || addr >= base + total || ((addr - base) % pool->stride) != 0u) {
        (void)g_mtx_pool[pool->lock_slot].unlock();
        return NXR_EINVAL;
    }
    const size_t idx = static_cast<size_t>((addr - base) / pool->stride);
    const uint32_t bit = 1u << static_cast<unsigned>(idx);
    if ((pool->alloc_mask & bit) == 0u) {
        (void)g_mtx_pool[pool->lock_slot].unlock();
        return NXR_EINVAL; /* Double-free rejected fail-closed. */
    }
    pool->alloc_mask &= ~bit;
    const int32_t prev_head = pool->free_head;
    memcpy(block, &prev_head, sizeof(prev_head));
    pool->free_head = static_cast<int32_t>(idx);
    pool->free_count++;
    seal_pool(*pool);
    (void)g_mtx_pool[pool->lock_slot].unlock();
    (void)sem_slot_post(pool->sem_slot);
    return 0;
}

} // extern "C"
