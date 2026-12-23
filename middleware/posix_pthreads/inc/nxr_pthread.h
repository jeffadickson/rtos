/**
 * @file nxr_pthread.h
 * @brief Zero-heap POSIX pthreads and Pthreads+ real-time extensions over NexRT.
 *
 * Uses caller-owned static control blocks and stacks (or bounded constinit fallback
 * pools) with zero heap allocation and zero dynamic C++ constructors. Standard POSIX
 * header wrappers live in `inc/posix/` and are added to include paths only on
 * firmware builds so host glibc `<pthread.h>` is never shadowed.
 */
#ifndef NXR_PTHREAD_H
#define NXR_PTHREAD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Standard POSIX error codes (independent of libc errno.h). */
#define NXR_EPERM       1
#define NXR_ESRCH       3
#define NXR_EAGAIN      11
#define NXR_ENOMEM      12
#define NXR_EBUSY       16
#define NXR_EINVAL      22
#define NXR_ENOSPC      28
#define NXR_EDEADLK     35
#define NXR_ETIMEDOUT   110

/* Detach states and scheduling policies. */
#define NXR_PTHREAD_CREATE_JOINABLE   0
#define NXR_PTHREAD_CREATE_DETACHED   1
#define NXR_SCHED_FIFO                1
#define NXR_SCHED_RR                  2

/* Mutex types and priority protocols. */
#define NXR_PTHREAD_MUTEX_NORMAL      0
#define NXR_PTHREAD_MUTEX_RECURSIVE   1
#define NXR_PTHREAD_MUTEX_ERRORCHECK  2
#define NXR_PTHREAD_MUTEX_DEFAULT     NXR_PTHREAD_MUTEX_NORMAL

#define NXR_PTHREAD_PRIO_NONE         0
#define NXR_PTHREAD_PRIO_INHERIT      1
#define NXR_PTHREAD_PRIO_PROTECT      2

/* Clock IDs. */
#define NXR_CLOCK_REALTIME            0
#define NXR_CLOCK_MONOTONIC           1

/* Event-flag wait options. */
#define NXR_EVF_WAIT_ANY              0x01u
#define NXR_EVF_WAIT_ALL              0x02u
#define NXR_EVF_CLEAR_ON_SUCCESS      0x04u

/* Default maximum pool capacities (can be overridden before compile). */
#ifndef NXR_PTHREAD_MAX_THREADS
#define NXR_PTHREAD_MAX_THREADS       16
#endif
#ifndef NXR_PTHREAD_MAX_MUTEXES
#define NXR_PTHREAD_MAX_MUTEXES       24
#endif
#ifndef NXR_PTHREAD_MAX_SEMS
#define NXR_PTHREAD_MAX_SEMS          24
#endif
#ifndef NXR_PTHREAD_MAX_CONDS
#define NXR_PTHREAD_MAX_CONDS         16
#endif
#ifndef NXR_PTHREAD_MAX_EVFS
#define NXR_PTHREAD_MAX_EVFS          16
#endif

typedef struct {
    int64_t tv_sec;
    int32_t tv_nsec;
    int32_t _pad;
} nxr_timespec_t;

typedef struct {
    int sched_priority;
} nxr_sched_param_t;

/** Caller-owned static control block for a POSIX thread (holds rtos::Thread + join state). */
typedef struct {
#if defined(__cplusplus)
    alignas(16) unsigned char storage[512];
#else
    _Alignas(16) unsigned char storage[512];
#endif
} nxr_pthread_tcb_t;

typedef void* nxr_pthread_t;

typedef struct {
    void* stackaddr;
    size_t stacksize;
    int detachstate;
    int schedpolicy;
    nxr_sched_param_t schedparam;
    nxr_pthread_tcb_t* controladdr;
    const char* name;
    int preemption_threshold; /* -1 = default (equals sched_priority) */
} nxr_pthread_attr_t;

typedef struct {
    int type;
    int protocol;
    int prioceiling;
} nxr_pthread_mutexattr_t;

typedef struct {
    uint32_t magic;
    int slot;
    int type;
    int protocol;
    int prioceiling;
    void* owner;
    uint32_t recursion;
    uint8_t saved_priority;
    uint8_t saved_threshold;
    uint8_t _pad[2];
    uint32_t integrity_tag;
} nxr_pthread_mutex_t;

typedef struct {
    int pshared;
} nxr_pthread_condattr_t;

typedef struct {
    uint32_t magic;
    int guard_slot;
    int sem_slot;
    uint32_t waiters;
    uint32_t integrity_tag;
} nxr_pthread_cond_t;

typedef struct {
    uint32_t magic;
    int slot;
    uint32_t max_value;
    uint32_t integrity_tag;
} nxr_sem_t;

/** Pthreads+ fixed-size message queue using caller-owned ring buffer storage. */
typedef struct {
    uint32_t magic;
    int lock_slot;
    int not_empty_slot;
    int not_full_slot;
    unsigned char* buffer;
    size_t msg_size;
    size_t capacity;
    size_t head;
    size_t tail;
    size_t count;
    uint32_t integrity_tag;
} nxr_pthread_fastqueue_t;

/** Pthreads+ 32-bit event flags object backed by static rtos::EventFlags. */
typedef struct {
    uint32_t magic;
    int slot;
    uint32_t integrity_tag;
} nxr_pthread_eventflags_t;

/** Pthreads+ O(1) fixed-size block pool using caller-owned storage (zero heap). */
typedef struct {
    uint32_t magic;
    int lock_slot;
    int sem_slot;
    unsigned char* base;
    size_t block_size;
    size_t block_count;
    size_t stride;
    size_t free_count;
    int32_t free_head;
    uint32_t alloc_mask;
    uint32_t integrity_tag;
} nxr_pthread_mempool_t;

/* Thread attributes (POSIX + static Pthreads+ extensions). */
int nxr_pthread_attr_init(nxr_pthread_attr_t* attr);
int nxr_pthread_attr_destroy(nxr_pthread_attr_t* attr);
int nxr_pthread_attr_setstack(nxr_pthread_attr_t* attr, void* stackaddr, size_t stacksize);
int nxr_pthread_attr_getstack(const nxr_pthread_attr_t* attr, void** stackaddr, size_t* stacksize);
int nxr_pthread_attr_setstacksize(nxr_pthread_attr_t* attr, size_t stacksize);
int nxr_pthread_attr_getstacksize(const nxr_pthread_attr_t* attr, size_t* stacksize);
int nxr_pthread_attr_setdetachstate(nxr_pthread_attr_t* attr, int detachstate);
int nxr_pthread_attr_getdetachstate(const nxr_pthread_attr_t* attr, int* detachstate);
int nxr_pthread_attr_setschedparam(nxr_pthread_attr_t* attr, const nxr_sched_param_t* param);
int nxr_pthread_attr_getschedparam(const nxr_pthread_attr_t* attr, nxr_sched_param_t* param);
int nxr_pthread_attr_setschedpolicy(nxr_pthread_attr_t* attr, int policy);
int nxr_pthread_attr_getschedpolicy(const nxr_pthread_attr_t* attr, int* policy);
int nxr_pthread_attr_setcontroladdr(nxr_pthread_attr_t* attr, nxr_pthread_tcb_t* tcb);
int nxr_pthread_attr_getcontroladdr(const nxr_pthread_attr_t* attr, nxr_pthread_tcb_t** tcb);
int nxr_pthread_attr_setname(nxr_pthread_attr_t* attr, const char* name);
int nxr_pthread_attr_getname(const nxr_pthread_attr_t* attr, const char** name);
int nxr_pthread_attr_setpreemptionthreshold(nxr_pthread_attr_t* attr, int threshold);

/* Thread lifecycle. */
int nxr_pthread_create(nxr_pthread_t* thread, const nxr_pthread_attr_t* attr,
                       void* (*start_routine)(void*), void* arg);
int nxr_pthread_join(nxr_pthread_t thread, void** retval);
int nxr_pthread_detach(nxr_pthread_t thread);
void nxr_pthread_exit(void* retval);
nxr_pthread_t nxr_pthread_self(void);
int nxr_pthread_equal(nxr_pthread_t t1, nxr_pthread_t t2);
int nxr_sched_yield(void);

/* Mutexes. */
int nxr_pthread_mutexattr_init(nxr_pthread_mutexattr_t* attr);
int nxr_pthread_mutexattr_destroy(nxr_pthread_mutexattr_t* attr);
int nxr_pthread_mutexattr_settype(nxr_pthread_mutexattr_t* attr, int type);
int nxr_pthread_mutexattr_gettype(const nxr_pthread_mutexattr_t* attr, int* type);
int nxr_pthread_mutexattr_setprotocol(nxr_pthread_mutexattr_t* attr, int protocol);
int nxr_pthread_mutexattr_getprotocol(const nxr_pthread_mutexattr_t* attr, int* protocol);
int nxr_pthread_mutexattr_setprioceiling(nxr_pthread_mutexattr_t* attr, int prioceiling);
int nxr_pthread_mutexattr_getprioceiling(const nxr_pthread_mutexattr_t* attr, int* prioceiling);
int nxr_pthread_mutex_init(nxr_pthread_mutex_t* mutex, const nxr_pthread_mutexattr_t* attr);
int nxr_pthread_mutex_destroy(nxr_pthread_mutex_t* mutex);
int nxr_pthread_mutex_lock(nxr_pthread_mutex_t* mutex);
int nxr_pthread_mutex_trylock(nxr_pthread_mutex_t* mutex);
int nxr_pthread_mutex_timedlock(nxr_pthread_mutex_t* mutex, const nxr_timespec_t* abstime);
int nxr_pthread_mutex_unlock(nxr_pthread_mutex_t* mutex);

/* Condition variables. */
int nxr_pthread_condattr_init(nxr_pthread_condattr_t* attr);
int nxr_pthread_condattr_destroy(nxr_pthread_condattr_t* attr);
int nxr_pthread_cond_init(nxr_pthread_cond_t* cond, const nxr_pthread_condattr_t* attr);
int nxr_pthread_cond_destroy(nxr_pthread_cond_t* cond);
int nxr_pthread_cond_wait(nxr_pthread_cond_t* cond, nxr_pthread_mutex_t* mutex);
int nxr_pthread_cond_timedwait(nxr_pthread_cond_t* cond, nxr_pthread_mutex_t* mutex,
                               const nxr_timespec_t* abstime);
int nxr_pthread_cond_signal(nxr_pthread_cond_t* cond);
int nxr_pthread_cond_broadcast(nxr_pthread_cond_t* cond);

/* Counting semaphores. */
int nxr_sem_init(nxr_sem_t* sem, int pshared, unsigned int value);
int nxr_sem_destroy(nxr_sem_t* sem);
int nxr_sem_wait(nxr_sem_t* sem);
int nxr_sem_trywait(nxr_sem_t* sem);
int nxr_sem_timedwait(nxr_sem_t* sem, const nxr_timespec_t* abstime);
int nxr_sem_post(nxr_sem_t* sem);
int nxr_sem_getvalue(nxr_sem_t* sem, int* sval);

/* Clocks & sleep. */
int nxr_clock_gettime(int clk_id, nxr_timespec_t* tp);
int nxr_clock_getres(int clk_id, nxr_timespec_t* res);
int nxr_nanosleep(const nxr_timespec_t* req, nxr_timespec_t* rem);
int nxr_usleep(uint32_t usec);

/* Pthreads+ Fast Queue (caller-owned ring storage). */
int nxr_pthread_fastqueue_create(nxr_pthread_fastqueue_t* fq, void* buffer,
                                 size_t msg_size, size_t capacity);
int nxr_pthread_fastqueue_destroy(nxr_pthread_fastqueue_t* fq);
int nxr_pthread_fastqueue_send(nxr_pthread_fastqueue_t* fq, const void* msg);
int nxr_pthread_fastqueue_trysend(nxr_pthread_fastqueue_t* fq, const void* msg);
int nxr_pthread_fastqueue_timedsend(nxr_pthread_fastqueue_t* fq, const void* msg,
                                    const nxr_timespec_t* abstime);
int nxr_pthread_fastqueue_receive(nxr_pthread_fastqueue_t* fq, void* msg);
int nxr_pthread_fastqueue_tryreceive(nxr_pthread_fastqueue_t* fq, void* msg);
int nxr_pthread_fastqueue_timedreceive(nxr_pthread_fastqueue_t* fq, void* msg,
                                       const nxr_timespec_t* abstime);

/* Pthreads+ Event Flags. */
int nxr_pthread_eventflags_create(nxr_pthread_eventflags_t* ev);
int nxr_pthread_eventflags_destroy(nxr_pthread_eventflags_t* ev);
int nxr_pthread_eventflags_set(nxr_pthread_eventflags_t* ev, uint32_t bits);
int nxr_pthread_eventflags_clear(nxr_pthread_eventflags_t* ev, uint32_t bits);
int nxr_pthread_eventflags_wait(nxr_pthread_eventflags_t* ev, uint32_t requested,
                                uint32_t options, uint32_t* observed);
int nxr_pthread_eventflags_timedwait(nxr_pthread_eventflags_t* ev, uint32_t requested,
                                     uint32_t options, uint32_t* observed,
                                     const nxr_timespec_t* abstime);

/* Pthreads+ Fixed-Size Memory Pool (caller-owned storage, max 32 blocks per pool). */
int nxr_pthread_mempool_create(nxr_pthread_mempool_t* pool, void* storage,
                               size_t storage_bytes, size_t block_size);
int nxr_pthread_mempool_destroy(nxr_pthread_mempool_t* pool);
int nxr_pthread_mempool_allocate(nxr_pthread_mempool_t* pool, void** out_block);
int nxr_pthread_mempool_tryallocate(nxr_pthread_mempool_t* pool, void** out_block);
int nxr_pthread_mempool_release(nxr_pthread_mempool_t* pool, void* block);

#ifdef __cplusplus
}
#endif

#endif /* NXR_PTHREAD_H */
