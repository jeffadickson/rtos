/**
 * @file tx_api.h
 * @brief Zero-heap Eclipse ThreadX API shim backed by NexRT (firmware) or pthreads (host CTest).
 *
 * Preserves OpenOCD / J-Link ThreadX thread-viewer control-block fields and globals
 * (`_tx_thread_current_ptr`, `_tx_thread_created_ptr`, `_tx_thread_created_count`,
 * `_tx_thread_system_state`, `_tx_build_options`, `_tx_version_id`).
 */
#ifndef TX_API_H
#define TX_API_H

#include "tx_port.h"
#include "tx_trace.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Control block IDs matching upstream ThreadX. */
#define TX_THREAD_ID                            0x54485244UL /* "THRD" */
#define TX_TIMER_ID                             0x54494D52UL /* "TIMR" */
#define TX_SEMAPHORE_ID                         0x53454D41UL /* "SEMA" */
#define TX_MUTEX_ID                             0x4D555445UL /* "MUTE" */
#define TX_EVENT_FLAGS_ID                       0x45564E54UL /* "EVNT" */
#define TX_QUEUE_ID                             0x51554555UL /* "QUEU" */
#define TX_BLOCK_POOL_ID                        0x424C4F43UL /* "BLOC" */
#define TX_BYTE_POOL_ID                         0x42595445UL /* "BYTE" */

/* Return codes. */
#define TX_SUCCESS                              0x00u
#define TX_DELETED                              0x01u
#define TX_POOL_ERROR                           0x02u
#define TX_PTR_ERROR                            0x03u
#define TX_WAIT_ERROR                           0x04u
#define TX_SIZE_ERROR                           0x05u
#define TX_GROUP_ERROR                          0x06u
#define TX_NO_EVENTS                            0x07u
#define TX_OPTION_ERROR                         0x08u
#define TX_QUEUE_ERROR                          0x09u
#define TX_QUEUE_EMPTY                          0x0Au
#define TX_QUEUE_FULL                           0x0Bu
#define TX_SEMAPHORE_ERROR                      0x0Cu
#define TX_NO_INSTANCE                          0x0Du
#define TX_THREAD_ERROR                         0x0Eu
#define TX_PRIORITY_ERROR                       0x0Fu
#define TX_NO_MEMORY                            0x10u
#define TX_START_ERROR                          0x10u
#define TX_DELETE_ERROR                         0x11u
#define TX_RESUME_ERROR                         0x12u
#define TX_CALLER_ERROR                         0x13u
#define TX_SUSPEND_ERROR                        0x14u
#define TX_TIMER_ERROR                          0x15u
#define TX_TICK_ERROR                           0x16u
#define TX_ACTIVATE_ERROR                       0x17u
#define TX_THRESH_ERROR                         0x18u
#define TX_SUSPEND_LIFTED                       0x19u
#define TX_WAIT_ABORTED                         0x1Au
#define TX_WAIT_ABORT_ERROR                     0x1Bu
#define TX_MUTEX_ERROR                          0x1Cu
#define TX_NOT_AVAILABLE                        0x1Du
#define TX_NOT_OWNED                            0x1Eu
#define TX_INHERIT_ERROR                        0x1Fu
#define TX_NOT_DONE                             0x20u
#define TX_CEILING_EXCEEDED                     0x21u
#define TX_INVALID_CEILING                      0x22u
#define TX_FEATURE_NOT_ENABLED                  0xFFu

/* Internal timer block embedded in TX_THREAD for NetX Duo suspend timeouts. */
typedef struct TX_TIMER_INTERNAL_STRUCT {
    ULONG                     tx_timer_internal_remaining_ticks;
    ULONG                     tx_timer_internal_re_initialize_ticks;
    VOID                    (*tx_timer_internal_timeout_function)(ULONG);
    ULONG                     tx_timer_internal_timeout_param;
} TX_TIMER_INTERNAL;

/* Thread control block — leading field order matches OpenOCD/J-Link ThreadX awareness. */
typedef struct TX_THREAD_STRUCT {
    ULONG                     tx_thread_id;
    ULONG                     tx_thread_run_count;
    VOID                     *tx_thread_stack_ptr;
    VOID                     *tx_thread_stack_start;
    VOID                     *tx_thread_stack_end;
    ULONG                     tx_thread_stack_size;
    ULONG                     tx_thread_time_slice;
    ULONG                     tx_thread_new_time_slice;
    struct TX_THREAD_STRUCT  *tx_thread_ready_next;
    struct TX_THREAD_STRUCT  *tx_thread_ready_previous;
    TX_NAME_CONST CHAR       *tx_thread_name;
    UINT                      tx_thread_priority;
    UINT                      tx_thread_state;
    UINT                      tx_thread_delayed_suspend;
    UINT                      tx_thread_suspending;
    UINT                      tx_thread_preempt_threshold;
    struct TX_THREAD_STRUCT  *tx_thread_created_next;
    struct TX_THREAD_STRUCT  *tx_thread_created_previous;
    VOID                    (*tx_thread_entry)(ULONG);
    ULONG                     tx_thread_entry_parameter;
    ULONG                     tx_thread_user_priority;
    UINT                      tx_thread_created_flag;
    VOID                     *tx_thread_nexrt_impl;
    VOID                     *tx_thread_additional_suspend_info;
    VOID                    (*tx_thread_suspend_cleanup)(struct TX_THREAD_STRUCT *thread_ptr);
    VOID                     *tx_thread_suspend_control_block;
    struct TX_THREAD_STRUCT  *tx_thread_suspended_next;
    struct TX_THREAD_STRUCT  *tx_thread_suspended_previous;
    UINT                      tx_thread_suspend_status;
    ULONG                     tx_thread_suspend_info;
    TX_TIMER_INTERNAL         tx_thread_timer;
    VOID                     *tx_thread_nx_extension;
    INT                       bsd_errno;
    alignas(8) unsigned char  tx_thread_backend[256];
} TX_THREAD;

typedef struct TX_TIMER_STRUCT {
    ULONG                     tx_timer_id;
    TX_NAME_CONST CHAR       *tx_timer_name;
    VOID                    (*tx_timer_expiration_function)(ULONG);
    ULONG                     tx_timer_expiration_input;
    ULONG                     tx_timer_initial_ticks;
    ULONG                     tx_timer_reschedule_ticks;
    ULONG                     tx_timer_remaining_ticks;
    UINT                      tx_timer_active;
    struct TX_TIMER_STRUCT   *tx_timer_created_next;
    struct TX_TIMER_STRUCT   *tx_timer_created_previous;
    TX_TIMER_INTERNAL         tx_timer_internal;
    VOID                     *tx_timer_nx_extension;
} TX_TIMER;

typedef struct TX_SEMAPHORE_STRUCT {
    ULONG                     tx_semaphore_id;
    TX_NAME_CONST CHAR       *tx_semaphore_name;
    ULONG                     tx_semaphore_count;
    struct TX_SEMAPHORE_STRUCT *tx_semaphore_created_next;
    struct TX_SEMAPHORE_STRUCT *tx_semaphore_created_previous;
    alignas(8) unsigned char  tx_semaphore_backend[192];
} TX_SEMAPHORE;

typedef struct TX_MUTEX_STRUCT {
    ULONG                     tx_mutex_id;
    TX_NAME_CONST CHAR       *tx_mutex_name;
    ULONG                     tx_mutex_ownership_count;
    TX_THREAD                *tx_mutex_owner;
    UINT                      tx_mutex_inherit;
    struct TX_MUTEX_STRUCT   *tx_mutex_created_next;
    struct TX_MUTEX_STRUCT   *tx_mutex_created_previous;
    alignas(8) unsigned char  tx_mutex_backend[192];
} TX_MUTEX;

typedef struct TX_EVENT_FLAGS_GROUP_STRUCT {
    ULONG                     tx_event_flags_group_id;
    TX_NAME_CONST CHAR       *tx_event_flags_group_name;
    ULONG                     tx_event_flags_group_current;
    TX_THREAD                *tx_event_flags_group_suspension_list;
    ULONG                     tx_event_flags_group_suspended_count;
    struct TX_EVENT_FLAGS_GROUP_STRUCT *tx_event_flags_group_created_next;
    struct TX_EVENT_FLAGS_GROUP_STRUCT *tx_event_flags_group_created_previous;
    alignas(8) unsigned char  tx_event_flags_backend[192];
} TX_EVENT_FLAGS_GROUP;

typedef struct TX_QUEUE_STRUCT {
    ULONG                     tx_queue_id;
    TX_NAME_CONST CHAR       *tx_queue_name;
    UINT                      tx_queue_message_size;
    ULONG                     tx_queue_capacity;
    ULONG                     tx_queue_enqueued;
    ULONG                     tx_queue_available_storage;
    ULONG                    *tx_queue_start;
    ULONG                    *tx_queue_end;
    ULONG                    *tx_queue_read;
    ULONG                    *tx_queue_write;
    struct TX_QUEUE_STRUCT   *tx_queue_created_next;
    struct TX_QUEUE_STRUCT   *tx_queue_created_previous;
    alignas(8) unsigned char  tx_queue_backend[192];
} TX_QUEUE;

typedef struct TX_BLOCK_POOL_STRUCT {
    ULONG                     tx_block_pool_id;
    TX_NAME_CONST CHAR       *tx_block_pool_name;
    ULONG                     tx_block_pool_available;
    ULONG                     tx_block_pool_total;
    UCHAR                    *tx_block_pool_available_list;
    UCHAR                    *tx_block_pool_start;
    ULONG                     tx_block_pool_size;
    ULONG                     tx_block_pool_block_size;
    struct TX_BLOCK_POOL_STRUCT *tx_block_pool_created_next;
    struct TX_BLOCK_POOL_STRUCT *tx_block_pool_created_previous;
#if RTOS_INTEGRITY_CHECK
    ULONG                     tx_block_pool_integrity_tag;
#endif
} TX_BLOCK_POOL;

typedef struct TX_BYTE_POOL_STRUCT {
    ULONG                     tx_byte_pool_id;
    TX_NAME_CONST CHAR       *tx_byte_pool_name;
    ULONG                     tx_byte_pool_available;
    ULONG                     tx_byte_pool_fragments;
    UCHAR                    *tx_byte_pool_list;
    UCHAR                    *tx_byte_pool_search;
    UCHAR                    *tx_byte_pool_start;
    ULONG                     tx_byte_pool_size;
    struct TX_BYTE_POOL_STRUCT *tx_byte_pool_created_next;
    struct TX_BYTE_POOL_STRUCT *tx_byte_pool_created_previous;
#if RTOS_INTEGRITY_CHECK
    ULONG                     tx_byte_pool_integrity_tag;
#endif
} TX_BYTE_POOL;

/* Standard ThreadX debugger/viewer awareness globals (OpenOCD, J-Link, GDB). */
#if (!defined(RTOS_BUILD_FIRMWARE) || !RTOS_BUILD_FIRMWARE) && !defined(TX_POOLS_C_IMPL)
TX_THREAD **tx_nexrt_tls_current_ptr(void);
#define _tx_thread_current_ptr (*tx_nexrt_tls_current_ptr())
#else
extern TX_THREAD *            _tx_thread_current_ptr;
#endif
extern TX_THREAD *            _tx_thread_created_ptr;
extern volatile ULONG         _tx_thread_created_count;
extern volatile ULONG         _tx_thread_system_state;
extern volatile UINT          _tx_thread_preempt_disable;
extern TX_THREAD              _tx_timer_thread;
extern ULONG                  _tx_build_options;
extern TX_NAME_CONST CHAR     _tx_version_id[];

/* Internal list/pool/trace and NetX Duo suspension hooks. */
void _tx_nexrt_register_thread_node(TX_THREAD *thread_ptr);
void _tx_nexrt_unregister_thread_node(TX_THREAD *thread_ptr);
VOID _tx_thread_system_suspend(TX_THREAD *thread_ptr);
VOID _tx_thread_system_resume(TX_THREAD *thread_ptr);
VOID _tx_thread_system_preempt_check(VOID);
UINT _tx_mutex_get(TX_MUTEX *mutex_ptr, ULONG wait_option);
UINT _tx_mutex_put(TX_MUTEX *mutex_ptr);
UINT _tx_thread_terminate(TX_THREAD *thread_ptr);

/* Thread APIs. */
UINT tx_thread_create(TX_THREAD *thread_ptr, TX_NAME_CONST CHAR *name_ptr,
                      VOID (*entry_function)(ULONG), ULONG entry_input,
                      VOID *stack_start, ULONG stack_size,
                      UINT priority, UINT preempt_threshold,
                      ULONG time_slice, UINT auto_start);
UINT tx_thread_delete(TX_THREAD *thread_ptr);
TX_THREAD *tx_thread_identify(VOID);
UINT tx_thread_info_get(TX_THREAD *thread_ptr, CHAR **name, UINT *state, ULONG *run_count,
                        UINT *priority, UINT *preemption_threshold, ULONG *time_slice,
                        TX_THREAD **next_thread, TX_THREAD **next_suspended_thread);
UINT tx_thread_preemption_change(TX_THREAD *thread_ptr, UINT new_threshold, UINT *old_threshold);
UINT tx_thread_priority_change(TX_THREAD *thread_ptr, UINT new_priority, UINT *old_priority);
UINT tx_thread_relinquish(VOID);
UINT tx_thread_reset(TX_THREAD *thread_ptr);
UINT tx_thread_resume(TX_THREAD *thread_ptr);
UINT tx_thread_sleep(ULONG timer_ticks);
UINT tx_thread_suspend(TX_THREAD *thread_ptr);
UINT tx_thread_terminate(TX_THREAD *thread_ptr);
UINT tx_thread_wait_abort(TX_THREAD *thread_ptr);

/* Mutex APIs. */
UINT tx_mutex_create(TX_MUTEX *mutex_ptr, TX_NAME_CONST CHAR *name_ptr, UINT inherit);
UINT tx_mutex_delete(TX_MUTEX *mutex_ptr);
UINT tx_mutex_get(TX_MUTEX *mutex_ptr, ULONG wait_option);
UINT tx_mutex_put(TX_MUTEX *mutex_ptr);

/* Semaphore APIs. */
UINT tx_semaphore_create(TX_SEMAPHORE *semaphore_ptr, TX_NAME_CONST CHAR *name_ptr, ULONG initial_count);
UINT tx_semaphore_delete(TX_SEMAPHORE *semaphore_ptr);
UINT tx_semaphore_get(TX_SEMAPHORE *semaphore_ptr, ULONG wait_option);
UINT tx_semaphore_put(TX_SEMAPHORE *semaphore_ptr);

/* Event flags APIs. */
UINT tx_event_flags_create(TX_EVENT_FLAGS_GROUP *group_ptr, TX_NAME_CONST CHAR *name_ptr);
UINT tx_event_flags_delete(TX_EVENT_FLAGS_GROUP *group_ptr);
UINT tx_event_flags_get(TX_EVENT_FLAGS_GROUP *group_ptr, ULONG requested_flags, UINT get_option,
                        ULONG *actual_flags_ptr, ULONG wait_option);
UINT tx_event_flags_set(TX_EVENT_FLAGS_GROUP *group_ptr, ULONG flags_to_set, UINT set_option);

/* Queue APIs. */
UINT tx_queue_create(TX_QUEUE *queue_ptr, TX_NAME_CONST CHAR *name_ptr, UINT message_size,
                     VOID *queue_start, ULONG queue_size);
UINT tx_queue_delete(TX_QUEUE *queue_ptr);
UINT tx_queue_send(TX_QUEUE *queue_ptr, VOID *source_ptr, ULONG wait_option);
UINT tx_queue_receive(TX_QUEUE *queue_ptr, VOID *destination_ptr, ULONG wait_option);
UINT tx_queue_flush(TX_QUEUE *queue_ptr);

/* Timer & time APIs. */
ULONG tx_time_get(VOID);
VOID  tx_time_set(ULONG new_time);
UINT  tx_timer_create(TX_TIMER *timer_ptr, TX_NAME_CONST CHAR *name_ptr,
                      VOID (*expiration_function)(ULONG), ULONG expiration_input,
                      ULONG initial_ticks, ULONG reschedule_ticks, UINT auto_activate);
UINT  tx_timer_activate(TX_TIMER *timer_ptr);
UINT  tx_timer_deactivate(TX_TIMER *timer_ptr);
UINT  tx_timer_delete(TX_TIMER *timer_ptr);
UINT  tx_timer_change(TX_TIMER *timer_ptr, ULONG initial_ticks, ULONG reschedule_ticks);
VOID  tx_nexrt_timer_tick(ULONG elapsed_ticks);

/* Static memory pools (tx_pools.c — zero heap). */
UINT tx_block_pool_create(TX_BLOCK_POOL *pool_ptr, TX_NAME_CONST CHAR *name_ptr,
                          ULONG block_size, VOID *pool_start, ULONG pool_size);
UINT tx_block_pool_delete(TX_BLOCK_POOL *pool_ptr);
UINT tx_block_allocate(TX_BLOCK_POOL *pool_ptr, VOID **block_ptr, ULONG wait_option);
UINT tx_block_release(VOID *block_ptr);

UINT tx_byte_pool_create(TX_BYTE_POOL *pool_ptr, TX_NAME_CONST CHAR *name_ptr,
                         VOID *pool_start, ULONG pool_size);
UINT tx_byte_pool_delete(TX_BYTE_POOL *pool_ptr);
UINT tx_byte_allocate(TX_BYTE_POOL *pool_ptr, VOID **memory_ptr, ULONG memory_size, ULONG wait_option);
UINT tx_byte_release(VOID *memory_ptr);

/* Live TraceX APIs (tx_pools.c — zero heap). */
UINT tx_trace_enable(VOID *trace_buffer_start, ULONG trace_buffer_size, ULONG registry_entries);
UINT tx_trace_disable(VOID);
UINT tx_trace_event_filter(ULONG event_filter_bits);
UINT tx_trace_user_event_insert(ULONG event_id, ULONG info_1, ULONG info_2, ULONG info_3, ULONG info_4);

/* Optional clean host shutdown hook (no-op on firmware). */
VOID tx_nexrt_host_shutdown(VOID);

#ifdef __cplusplus
}
#endif

#endif /* TX_API_H */
