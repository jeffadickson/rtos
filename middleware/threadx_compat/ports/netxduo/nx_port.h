/**
 * @file nx_port.h
 * @brief Zero-heap Eclipse NetX Duo port header layered on NexRT's tx_api.h shim.
 */
#ifndef NX_PORT_H
#define NX_PORT_H

#ifdef NX_INCLUDE_USER_DEFINE_FILE
#include "nx_user.h"
#endif

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#ifndef NX_LITTLE_ENDIAN
#define NX_LITTLE_ENDIAN                    1
#endif

#ifndef NX_IP_PERIODIC_RATE
#ifdef TX_TIMER_TICKS_PER_SECOND
#define NX_IP_PERIODIC_RATE                 TX_TIMER_TICKS_PER_SECOND
#else
#define NX_IP_PERIODIC_RATE                 1000u
#endif
#endif

#define NX_CHANGE_ULONG_ENDIAN(arg)         (arg) = __builtin_bswap32((uint32_t)(arg))
#define NX_CHANGE_USHORT_ENDIAN(arg)        (arg) = __builtin_bswap16((uint16_t)(arg))

#ifndef htonl
#define htonl(val)                          __builtin_bswap32((uint32_t)(val))
#endif
#ifndef ntohl
#define ntohl(val)                          __builtin_bswap32((uint32_t)(val))
#endif
#ifndef htons
#define htons(val)                          __builtin_bswap16((uint16_t)(val))
#endif
#ifndef ntohs
#define ntohs(val)                          __builtin_bswap16((uint16_t)(val))
#endif

/* Deterministic zero-heap PRNG — avoids libc rand()/srand() on freestanding targets. */
#ifdef __cplusplus
extern "C" {
#endif
unsigned int nx_nexrt_rand(void);
void         nx_nexrt_srand(unsigned int seed);
#ifdef __cplusplus
}
#endif
#ifndef NX_RAND
#define NX_RAND                             nx_nexrt_rand
#endif
#ifndef NX_SRAND
#define NX_SRAND                            nx_nexrt_srand
#endif

#define NX_ASSERT_FAIL                      for (;;) {}
#define NX_CALLER_CHECKING_EXTERNS
#define NX_THREADS_ONLY_CALLER_CHECKING
#define NX_INIT_AND_THREADS_CALLER_CHECKING
#define NX_NOT_ISR_CALLER_CHECKING
#define NX_THREAD_WAIT_CALLER_CHECKING

#ifdef __cplusplus
extern "C" {
#endif
extern CHAR _nx_version_id[];
void *tx_nexrt_current_timer_ext(void);
#ifdef __cplusplus
}
#endif

#define NX_THREAD_EXTENSION_PTR_SET(a, b) \
    __atomic_store_n(&((a)->tx_thread_nx_extension), (VOID *)(b), __ATOMIC_RELEASE);
#define NX_THREAD_EXTENSION_PTR_GET(a, b, c) \
    do { \
        VOID *_nx_ext_p = __atomic_load_n(&(_tx_thread_current_ptr->tx_thread_nx_extension), __ATOMIC_ACQUIRE); \
        while (!_nx_ext_p) { \
            tx_thread_relinquish(); \
            _nx_ext_p = __atomic_load_n(&(_tx_thread_current_ptr->tx_thread_nx_extension), __ATOMIC_ACQUIRE); \
        } \
        (a) = (b *)_nx_ext_p; \
    } while (0);
#define NX_TIMER_EXTENSION_PTR_SET(a, b) \
    __atomic_store_n(&((a)->tx_timer_nx_extension), (VOID *)(b), __ATOMIC_RELEASE);
#define NX_TIMER_EXTENSION_PTR_GET(a, b, c) \
    do { (a) = (b *)tx_nexrt_current_timer_ext(); } while (0);

#define NX_THREAD_TIME_SLICE                TX_NO_TIME_SLICE

#endif /* NX_PORT_H */
