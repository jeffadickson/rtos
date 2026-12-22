/**
 * @file tx_port.h
 * @brief Eclipse ThreadX port header mapping ThreadX types and critical sections onto NexRT.
 *
 * Matches ThreadX LP64 (Linux host) and ILP32 (ARM/RISC-V firmware) type widths
 * without dynamic heap allocation.
 */
#ifndef TX_PORT_H
#define TX_PORT_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#ifndef __cplusplus
#include <stdalign.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define TX_MAX_PRIORITIES                       32u
#ifndef TX_TIMER_TICKS_PER_SECOND
#ifdef RTOS_TICK_HZ
#define TX_TIMER_TICKS_PER_SECOND               RTOS_TICK_HZ
#else
#define TX_TIMER_TICKS_PER_SECOND               1000u
#endif
#endif

#define TX_MINIMUM_STACK                        512u
#define TX_INT_DISABLE                          1u
#define TX_INT_ENABLE                           0u
#define TX_ENABLE_EVENT_TRACE

#ifndef NXR_TX_BASIC_TYPES_DEFINED
#define NXR_TX_BASIC_TYPES_DEFINED
typedef void                                    VOID;
typedef char                                    CHAR;
typedef unsigned char                           UCHAR;
typedef int                                     INT;
typedef unsigned int                            UINT;
typedef short                                   SHORT;
typedef unsigned short                          USHORT;
typedef uint64_t                                ULONG64;
#define ULONG64_DEFINED

#if UINTPTR_MAX > 0xFFFFFFFFu
/* LP64 host (match upstream ports/linux/gnu/inc/tx_port.h) */
typedef int                                     LONG;
typedef unsigned int                            ULONG;
#define ALIGN_TYPE_DEFINED
typedef uintptr_t                               ALIGN_TYPE;
#else
/* 32-bit embedded targets */
typedef long                                    LONG;
typedef unsigned long                           ULONG;
#define ALIGN_TYPE_DEFINED
typedef uintptr_t                               ALIGN_TYPE;
#endif
#endif /* NXR_TX_BASIC_TYPES_DEFINED */

#if UINTPTR_MAX > 0xFFFFFFFFu
#define TX_BYTE_BLOCK_FREE                      ((ALIGN_TYPE)0xFFFFEEEEFFFFEEEEULL)
#else
#define TX_BYTE_BLOCK_FREE                      ((ALIGN_TYPE)0xFFFFEEEEUL)
#endif

#ifndef TX_NAME_CONST
#define TX_NAME_CONST                           const
#endif

#define TX_NO_WAIT                              ((ULONG)0u)
#define TX_WAIT_FOREVER                         ((ULONG)0xFFFFFFFFUL)
#define TX_AND                                  2u
#define TX_AND_CLEAR                            3u
#define TX_OR                                   0u
#define TX_OR_CLEAR                             1u
#define TX_1_ULONG                              1u
#define TX_2_ULONG                              2u
#define TX_4_ULONG                              4u
#define TX_8_ULONG                              8u
#define TX_16_ULONG                             16u
#define TX_NO_TIME_SLICE                        0u
#define TX_AUTO_START                           1u
#define TX_DONT_START                           0u
#define TX_AUTO_ACTIVATE                        1u
#define TX_NO_ACTIVATE                          0u
#define TX_TRUE                                 1u
#define TX_FALSE                                0u
#define TX_NULL                                 ((void *)0)
#define TX_INHERIT                              1u
#define TX_NO_INHERIT                           0u
#define TX_LOOP_FOREVER                         1
#define TX_THREAD_EXIT                          0u

#define TX_THREAD_EXTENSION_0
#define TX_THREAD_EXTENSION_1
#define TX_THREAD_EXTENSION_2
#define TX_THREAD_EXTENSION_3
#define TX_BLOCK_POOL_EXTENSION
#define TX_BYTE_POOL_EXTENSION
#define TX_EVENT_FLAGS_GROUP_EXTENSION
#define TX_MUTEX_EXTENSION
#define TX_QUEUE_EXTENSION
#define TX_SEMAPHORE_EXTENSION
#define TX_TIMER_EXTENSION

#define TX_THREAD_USER_EXTENSION
#define TX_MUTEX_USER_EXTENSION
#define TX_SEMAPHORE_USER_EXTENSION
#define TX_QUEUE_USER_EXTENSION
#define TX_EVENT_FLAGS_GROUP_USER_EXTENSION
#define TX_BLOCK_POOL_USER_EXTENSION
#define TX_BYTE_POOL_USER_EXTENSION
#define TX_TIMER_USER_EXTENSION

#define TX_THREAD_STATE_READY                   0u
#define TX_READY                                0u
#define TX_COMPLETED                            1u
#define TX_TERMINATED                           2u
#define TX_SUSPENDED                            3u
#define TX_SLEEP                                4u
#define TX_QUEUE_SUSP                           5u
#define TX_SEMAPHORE_SUSP                       6u
#define TX_EVENT_FLAG                           7u
#define TX_BLOCK_MEMORY                         8u
#define TX_BYTE_MEMORY                          9u
#define TX_IO_DRIVER                            10u
#define TX_FILE                                 11u
#define TX_TCP_IP                               12u
#define TX_MUTEX_SUSP                           13u
#define TX_PRIORITY_CHANGE                      14u

#define TX_PORT_SPECIFIC_PRE_INITIALIZATION
#define TX_PORT_SPECIFIC_POST_INITIALIZATION
#define TX_PORT_SPECIFIC_PRE_SCHEDULER_INITIALIZATION

/* Interrupt / critical-section hooks implemented by firmware or host backend. */
ULONG tx_nexrt_irq_disable(void);
void  tx_nexrt_irq_restore(ULONG saved_state);
ULONG tx_nexrt_system_state(void);

#ifdef TX_INTERRUPT_SAVE_AREA
#undef TX_INTERRUPT_SAVE_AREA
#endif
#ifdef TX_DISABLE
#undef TX_DISABLE
#endif
#ifdef TX_RESTORE
#undef TX_RESTORE
#endif
#define TX_INTERRUPT_SAVE_AREA                  ULONG _tx_interrupt_posture = 0u;
#define TX_DISABLE                              _tx_interrupt_posture = tx_nexrt_irq_disable();
#define TX_RESTORE                              tx_nexrt_irq_restore(_tx_interrupt_posture);

#define TX_THREAD_GET_SYSTEM_STATE()            tx_nexrt_system_state()
#define TX_THREAD_GET_CURRENT(p)                (p) = _tx_thread_current_ptr;

#define TX_POINTER_TO_ULONG_CONVERT(a)          ((ULONG)(ALIGN_TYPE)(a))
#define TX_ULONG_TO_POINTER_CONVERT(a)          ((VOID *)(ALIGN_TYPE)(a))
#define TX_VOID_TO_UCHAR_POINTER_CONVERT(a)     ((UCHAR *)(a))
#define TX_UCHAR_TO_VOID_POINTER_CONVERT(a)     ((VOID *)(a))
#define TX_UCHAR_POINTER_ADD(a, b)              ((UCHAR *)(a) + (b))

#define TX_MEMSET(a, b, c)                      memset((a), (b), (size_t)(c))

/* Optional inline caller checking macros used by NetX Duo / FileX / USBX. */
#define TX_CALLER_CHECKING_EXTERNS
#define TX_THREADS_ONLY_CALLER_CHECKING
#define TX_INIT_AND_THREADS_CALLER_CHECKING
#define TX_NOT_ISR_CALLER_CHECKING
#define TX_THREAD_WAIT_ABORT_CALLER_CHECKING

#ifdef __cplusplus
}
#endif

#endif /* TX_PORT_H */
