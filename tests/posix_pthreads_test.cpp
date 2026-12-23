/** @file
 * @brief Host deterministic verification of zero-heap POSIX pthreads and Pthreads+
 *        extensions over NexRT with RTOS_INTEGRITY_CHECK=1 enabled.
 */
#include "kernel.cpp"
#include "nxr_pthread.cpp"
#include <cassert>

namespace {

static nxr_pthread_tcb_t g_tcb_a{}, g_tcb_b{};
static rtos::Stack<2048> g_stk_a{}, g_stk_b{};
static uint32_t g_stage = 0u;
static void* g_ret_a = nullptr;

static nxr_pthread_mutex_t g_rec_mtx{}, g_err_mtx{}, g_ceil_mtx{};
static nxr_pthread_cond_t g_cond{};
static nxr_sem_t g_sem{};
static nxr_pthread_fastqueue_t g_fq{};
static uint32_t g_fq_buf[4]{};
static nxr_pthread_eventflags_t g_evf{};
static nxr_pthread_mempool_t g_mp{};
alignas(8) static uint8_t g_mp_buf[4u * 16u]{};

void* worker_b(void*) {
    // Wait on sem posted by worker_a, then signal condvar and exit.
    assert(nxr_sem_wait(&g_sem) == 0);
    assert(nxr_pthread_mutex_lock(&g_err_mtx) == 0);
    g_stage = 2u;
    assert(nxr_pthread_cond_signal(&g_cond) == 0);
    assert(nxr_pthread_mutex_unlock(&g_err_mtx) == 0);
    nxr_pthread_exit(reinterpret_cast<void*>(0xBEEF));
    return nullptr;
}

void* worker_a(void*) {
    assert(nxr_pthread_self() != nullptr);
    g_stage = 1u;
    assert(nxr_sched_yield() == 0);
    return reinterpret_cast<void*>(0xCAFE);
}

} // namespace

int main() {
    using namespace rtos;

    // 1. Attribute APIs + static control block + preemption threshold extension.
    nxr_pthread_attr_t attr{};
    assert(nxr_pthread_attr_init(&attr) == 0);
    assert(nxr_pthread_attr_setstack(&attr, g_stk_a.words, sizeof(g_stk_a)) == 0);
    assert(nxr_pthread_attr_setcontroladdr(&attr, &g_tcb_a) == 0);
    assert(nxr_pthread_attr_setname(&attr, "posix_a") == 0);
    assert(nxr_pthread_attr_setdetachstate(&attr, NXR_PTHREAD_CREATE_JOINABLE) == 0);
    assert(nxr_pthread_attr_setschedpolicy(&attr, NXR_SCHED_FIFO) == 0);
    nxr_sched_param_t sp{20};
    assert(nxr_pthread_attr_setschedparam(&attr, &sp) == 0);
    assert(nxr_pthread_attr_setpreemptionthreshold(&attr, 25) == 0);

    void* qstk = nullptr;
    size_t qsz = 0u;
    nxr_pthread_tcb_t* qtcb = nullptr;
    const char* qname = nullptr;
    int qval = 0;
    assert(nxr_pthread_attr_getstack(&attr, &qstk, &qsz) == 0 && qstk == g_stk_a.words && qsz == sizeof(g_stk_a));
    assert(nxr_pthread_attr_getcontroladdr(&attr, &qtcb) == 0 && qtcb == &g_tcb_a);
    assert(nxr_pthread_attr_getname(&attr, &qname) == 0 && strcmp(qname, "posix_a") == 0);
    assert(nxr_pthread_attr_getdetachstate(&attr, &qval) == 0 && qval == NXR_PTHREAD_CREATE_JOINABLE);
    assert(nxr_pthread_attr_getschedpolicy(&attr, &qval) == 0 && qval == NXR_SCHED_FIFO);
    nxr_sched_param_t qsp{};
    assert(nxr_pthread_attr_getschedparam(&attr, &qsp) == 0 && qsp.sched_priority == 20);

    nxr_pthread_t th_a = nullptr, th_b = nullptr;
    assert(nxr_pthread_create(&th_a, &attr, &worker_a, nullptr) == 0);
    assert(nxr_pthread_equal(th_a, th_a) == 1);

    nxr_pthread_attr_t attr_b{};
    assert(nxr_pthread_attr_init(&attr_b) == 0);
    assert(nxr_pthread_attr_setstack(&attr_b, g_stk_b.words, sizeof(g_stk_b)) == 0);
    assert(nxr_pthread_attr_setcontroladdr(&attr_b, &g_tcb_b) == 0);
    assert(nxr_pthread_attr_setname(&attr_b, "posix_b") == 0);
    sp.sched_priority = 15;
    assert(nxr_pthread_attr_setschedparam(&attr_b, &sp) == 0);
    assert(nxr_pthread_create(&th_b, &attr_b, &worker_b, nullptr) == 0);
    assert(nxr_pthread_equal(th_a, th_b) == 0);

    // Confirm threshold was applied to underlying rtos::Thread.
    auto* node_a = static_cast<ThreadNode*>(th_a);
    assert(preemption_threshold(node_a->tcb) == 25u);

    // Reject invalid threshold below priority.
    assert(nxr_pthread_attr_setpreemptionthreshold(&attr, 5) == 0);
    nxr_pthread_t bad_th = nullptr;
    assert(nxr_pthread_create(&bad_th, &attr, &worker_a, nullptr) == NXR_EINVAL);

    // 2. Boot scheduler deterministically and act as thread A.
    try { start(1000000u, 1000u); } catch (port::Switch&) {}
    port::defer_switch = true;
    auto* node_b = static_cast<ThreadNode*>(th_b);
    assert(node_a->integrity_tag != 0u && node_b->integrity_tag != 0u);
    assert(rtos_trap(nullptr, 11u) == node_a->tcb.context);
    assert(nxr_pthread_equal(nxr_pthread_self(), th_a) == 1);

    // Confirm ThreadNode::entry tamper is caught before invoking the callback.
    {
        auto saved_entry = node_a->entry;
        node_a->entry = +[](void*) -> void* { assert(false && "tampered entry ran"); return nullptr; };
        bool halted = false;
        try { thread_trampoline(node_a); } catch (port::Halt&) { halted = true; }
        assert(halted);
        node_a->entry = saved_entry;
    }

    // 3. Recursive mutex.
    nxr_pthread_mutexattr_t mattr{};
    assert(nxr_pthread_mutexattr_init(&mattr) == 0);
    assert(nxr_pthread_mutexattr_settype(&mattr, NXR_PTHREAD_MUTEX_RECURSIVE) == 0);
    assert(nxr_pthread_mutexattr_setprotocol(&mattr, NXR_PTHREAD_PRIO_INHERIT) == 0);
    assert(nxr_pthread_mutex_init(&g_rec_mtx, &mattr) == 0);
    assert(nxr_pthread_mutex_lock(&g_rec_mtx) == 0);
    assert(nxr_pthread_mutex_lock(&g_rec_mtx) == 0);
    assert(nxr_pthread_mutex_unlock(&g_rec_mtx) == 0);
    assert(nxr_pthread_mutex_destroy(&g_rec_mtx) == NXR_EBUSY);
    assert(nxr_pthread_mutex_unlock(&g_rec_mtx) == 0);
    assert(nxr_pthread_mutex_destroy(&g_rec_mtx) == 0);

    // 4. Errorcheck mutex detects self-deadlock.
    assert(nxr_pthread_mutexattr_settype(&mattr, NXR_PTHREAD_MUTEX_ERRORCHECK) == 0);
    assert(nxr_pthread_mutex_init(&g_err_mtx, &mattr) == 0);
    assert(nxr_pthread_mutex_lock(&g_err_mtx) == 0);
    assert(nxr_pthread_mutex_lock(&g_err_mtx) == NXR_EDEADLK);
    assert(nxr_pthread_mutex_unlock(&g_err_mtx) == 0);

    // 5. Priority-protect (ceiling) mutex boosts and restores priority + threshold.
    assert(nxr_pthread_mutexattr_settype(&mattr, NXR_PTHREAD_MUTEX_NORMAL) == 0);
    assert(nxr_pthread_mutexattr_setprotocol(&mattr, NXR_PTHREAD_PRIO_PROTECT) == 0);
    assert(nxr_pthread_mutexattr_setprioceiling(&mattr, 40) == 0);
    assert(nxr_pthread_mutex_init(&g_ceil_mtx, &mattr) == 0);
    assert(nxr_pthread_mutex_lock(&g_ceil_mtx) == 0);
    assert(node_a->tcb.priority == 40u);
    assert(nxr_pthread_mutex_unlock(&g_ceil_mtx) == 0);
    assert(node_a->tcb.priority == 20u && preemption_threshold(node_a->tcb) == 25u);
    assert(nxr_pthread_mutex_destroy(&g_ceil_mtx) == 0);
    assert(nxr_pthread_mutexattr_destroy(&mattr) == 0);

    // 6. Clocks, sleep, semaphore, and condvar.
    nxr_timespec_t ts{}, res{};
    assert(nxr_clock_gettime(NXR_CLOCK_MONOTONIC, &ts) == 0);
    assert(nxr_clock_getres(NXR_CLOCK_MONOTONIC, &res) == 0 && res.tv_nsec == 1000000);
    assert(nxr_usleep(1000u) == 0);
    assert(node_a->tcb.state == State::sleeping);
    // Wake thread A via tick.
    port::clock = 1000u;
    local().deadline = 1000u;
    registry().now = 0u;
    node_b->tcb.state = State::blocked; // Keep B parked for this step.
    assert(rtos_trap(node_a->tcb.context, 15u) == node_a->tcb.context);
    assert(node_a->tcb.state == State::ready);

    assert(nxr_sem_init(&g_sem, 0, 1u) == 0);
    int sval = 0;
    assert(nxr_sem_getvalue(&g_sem, &sval) == 0 && sval == 1);
    assert(nxr_sem_trywait(&g_sem) == 0);
    assert(nxr_sem_trywait(&g_sem) == NXR_EAGAIN);
    assert(nxr_sem_post(&g_sem) == 0);
    assert(nxr_sem_getvalue(&g_sem, &sval) == 0 && sval == 1);
    g_sem.integrity_tag ^= 1u;
    {
        bool halted = false;
        try { (void)nxr_sem_post(&g_sem); } catch (port::Halt&) { halted = true; }
        assert(halted);
    }
    g_sem.integrity_tag ^= 1u;
    assert(nxr_sem_destroy(&g_sem) == 0);

    assert(nxr_pthread_cond_init(&g_cond, nullptr) == 0);
    assert(nxr_pthread_cond_signal(&g_cond) == 0);
    assert(nxr_pthread_cond_broadcast(&g_cond) == 0);
    g_cond.integrity_tag ^= 1u;
    {
        bool halted = false;
        try { (void)nxr_pthread_cond_signal(&g_cond); } catch (port::Halt&) { halted = true; }
        assert(halted);
    }
    g_cond.integrity_tag ^= 1u;
    assert(nxr_pthread_cond_destroy(&g_cond) == 0);

    // 7. Pthreads+ Fast Queue.
    assert(nxr_pthread_fastqueue_create(&g_fq, g_fq_buf, sizeof(uint32_t), 4u) == 0);
    for (uint32_t i = 1u; i <= 4u; ++i) {
        assert(nxr_pthread_fastqueue_trysend(&g_fq, &i) == 0);
    }
    uint32_t extra = 99u;
    assert(nxr_pthread_fastqueue_trysend(&g_fq, &extra) == NXR_EAGAIN);
    for (uint32_t i = 1u; i <= 4u; ++i) {
        uint32_t got = 0u;
        assert(nxr_pthread_fastqueue_tryreceive(&g_fq, &got) == 0 && got == i);
    }
    assert(nxr_pthread_fastqueue_tryreceive(&g_fq, &extra) == NXR_EAGAIN);
    g_fq.integrity_tag ^= 1u;
    {
        bool halted = false;
        try { (void)nxr_pthread_fastqueue_trysend(&g_fq, &extra); } catch (port::Halt&) { halted = true; }
        assert(halted);
    }
    g_fq.integrity_tag ^= 1u;
    assert(nxr_pthread_fastqueue_destroy(&g_fq) == 0);

    // 8. Pthreads+ Event Flags.
    assert(nxr_pthread_eventflags_create(&g_evf) == 0);
    assert(nxr_pthread_eventflags_set(&g_evf, 0x05u) == 0);
    uint32_t obs = 0u;
    assert(nxr_pthread_eventflags_wait(&g_evf, 0x05u, NXR_EVF_WAIT_ALL | NXR_EVF_CLEAR_ON_SUCCESS, &obs) == 0);
    assert(obs == 0x05u);
    nxr_timespec_t past{0, 0, 0};
    assert(nxr_pthread_eventflags_timedwait(&g_evf, 0x01u, NXR_EVF_WAIT_ANY, &obs, &past) == NXR_ETIMEDOUT);
    g_evf.integrity_tag ^= 1u;
    {
        bool halted = false;
        try { (void)nxr_pthread_eventflags_set(&g_evf, 0x01u); } catch (port::Halt&) { halted = true; }
        assert(halted);
    }
    g_evf.integrity_tag ^= 1u;
    assert(nxr_pthread_eventflags_destroy(&g_evf) == 0);

    // 9. Pthreads+ Fixed Memory Pool (exhaustion, double-free rejection, integrity check).
    assert(nxr_pthread_mempool_create(&g_mp, g_mp_buf, sizeof(g_mp_buf), 16u) == 0);
    void* blks[4]{};
    for (int i = 0; i < 4; ++i) {
        assert(nxr_pthread_mempool_tryallocate(&g_mp, &blks[i]) == 0 && blks[i] != nullptr);
    }
    void* ovf = nullptr;
    assert(nxr_pthread_mempool_tryallocate(&g_mp, &ovf) == NXR_EAGAIN);
    assert(nxr_pthread_mempool_destroy(&g_mp) == NXR_EBUSY);
    assert(nxr_pthread_mempool_release(&g_mp, blks[0]) == 0);
    assert(nxr_pthread_mempool_release(&g_mp, blks[0]) == NXR_EINVAL); // Double-free rejected!
    assert(nxr_pthread_mempool_release(&g_mp, g_mp_buf + 3) == NXR_EINVAL); // Misaligned rejected!
    for (int i = 1; i < 4; ++i) {
        assert(nxr_pthread_mempool_release(&g_mp, blks[i]) == 0);
    }

    // Tamper pool integrity tag -> must trigger FaultKind::control_block_corrupt halt.
    g_mp.integrity_tag ^= 0x1u;
    bool halted = false;
    try { (void)nxr_pthread_mempool_tryallocate(&g_mp, &ovf); } catch (port::Halt&) { halted = true; }
    assert(halted);
    g_mp.integrity_tag ^= 0x1u;
    assert(nxr_pthread_mempool_destroy(&g_mp) == 0);

    // 10. Join already-finished thread and detach lifecycle.
    node_b->finished = true;
    node_b->retval = reinterpret_cast<void*>(0x1234);
    assert(nxr_pthread_join(th_b, &g_ret_a) == 0 && g_ret_a == reinterpret_cast<void*>(0x1234));
    assert(nxr_pthread_attr_destroy(&attr) == 0);
    assert(nxr_pthread_attr_destroy(&attr_b) == 0);

    return 0;
}
