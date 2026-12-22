/**
 * @file tx_trace.h
 * @brief Eclipse ThreadX TraceX (.trx) binary trace API backed by NexRT's zero-heap trace buffer.
 */
#ifndef TX_TRACE_H
#define TX_TRACE_H

#include "tx_port.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TX_TRACE_VALID                          0x54585442UL
#define TX_TRACE_OBJECT_REGISTRY_NAME           32u
#define TX_TRACE_INVALID_EVENT                  0xFFFFFFFFUL

#define TX_TRACE_OBJECT_TYPE_NOT_VALID          ((UCHAR)0u)
#define TX_TRACE_OBJECT_TYPE_THREAD             ((UCHAR)1u)
#define TX_TRACE_OBJECT_TYPE_TIMER              ((UCHAR)2u)
#define TX_TRACE_OBJECT_TYPE_QUEUE              ((UCHAR)3u)
#define TX_TRACE_OBJECT_TYPE_SEMAPHORE          ((UCHAR)4u)
#define TX_TRACE_OBJECT_TYPE_MUTEX              ((UCHAR)5u)
#define TX_TRACE_OBJECT_TYPE_EVENT_FLAGS        ((UCHAR)6u)
#define TX_TRACE_OBJECT_TYPE_BLOCK_POOL         ((UCHAR)7u)
#define TX_TRACE_OBJECT_TYPE_BYTE_POOL          ((UCHAR)8u)

#define TX_TRACE_ALL_EVENTS                     0xFFFFFFFFUL
#define TX_TRACE_USER_EVENTS                    0x00008000UL
#define TX_TRACE_INTERNAL_EVENTS                0x00000001UL
#define TX_TRACE_USER_EVENT_START               4096u
#define TX_TRACE_USER_EVENT_END                 65535u

#define TX_TRACE_THREAD_RESUME                  1u
#define TX_TRACE_THREAD_SUSPEND                 2u
#define TX_TRACE_ISR_ENTER                      3u
#define TX_TRACE_ISR_EXIT                       4u
#define TX_TRACE_TIME_SLICE                     5u
#define TX_TRACE_MUTEX_CREATE                   50u
#define TX_TRACE_MUTEX_GET                      52u
#define TX_TRACE_MUTEX_PUT                      57u
#define TX_TRACE_QUEUE_CREATE                   60u
#define TX_TRACE_QUEUE_RECEIVE                  68u
#define TX_TRACE_QUEUE_SEND                     69u
#define TX_TRACE_SEMAPHORE_CREATE               81u
#define TX_TRACE_SEMAPHORE_GET                  83u
#define TX_TRACE_SEMAPHORE_PUT                  88u
#define TX_TRACE_THREAD_CREATE                  100u
#define TX_TRACE_THREAD_PREEMPTION_CHANGE       107u
#define TX_TRACE_THREAD_PRIORITY_CHANGE         108u
#define TX_TRACE_THREAD_RELINQUISH              109u
#define TX_TRACE_THREAD_SLEEP                   112u
#define TX_TRACE_TIMER_CREATE                   124u

#ifndef TX_TRACE_TIME_SOURCE
#define TX_TRACE_TIME_SOURCE                    tx_time_get()
#endif
#ifndef TX_TRACE_TIME_MASK
#define TX_TRACE_TIME_MASK                      0xFFFFFFFFUL
#endif

typedef struct TX_TRACE_HEADER_STRUCT {
    ULONG  tx_trace_header_id;
    ULONG  tx_trace_header_timer_valid_mask;
    ULONG  tx_trace_header_trace_base_address;
    ULONG  tx_trace_header_registry_start_pointer;
    USHORT tx_trace_header_reserved1;
    USHORT tx_trace_header_object_name_size;
    ULONG  tx_trace_header_registry_end_pointer;
    ULONG  tx_trace_header_buffer_start_pointer;
    ULONG  tx_trace_header_buffer_end_pointer;
    ULONG  tx_trace_header_buffer_current_pointer;
    ULONG  tx_trace_header_reserved2;
    ULONG  tx_trace_header_reserved3;
    ULONG  tx_trace_header_reserved4;
} TX_TRACE_HEADER;

typedef struct TX_TRACE_OBJECT_ENTRY_STRUCT {
    UCHAR tx_trace_object_entry_available;
    UCHAR tx_trace_object_entry_type;
    UCHAR tx_trace_object_entry_reserved1;
    UCHAR tx_trace_object_entry_reserved2;
    ULONG tx_trace_object_entry_thread_pointer;
    ULONG tx_trace_object_entry_param_1;
    ULONG tx_trace_object_entry_param_2;
    UCHAR tx_trace_object_entry_name[TX_TRACE_OBJECT_REGISTRY_NAME];
} TX_TRACE_OBJECT_ENTRY;

typedef struct TX_TRACE_BUFFER_ENTRY_STRUCT {
    ULONG tx_trace_buffer_entry_thread_pointer;
    ULONG tx_trace_buffer_entry_thread_priority;
    ULONG tx_trace_buffer_entry_event_id;
    ULONG tx_trace_buffer_entry_time_stamp;
    ULONG tx_trace_buffer_entry_information_field_1;
    ULONG tx_trace_buffer_entry_information_field_2;
    ULONG tx_trace_buffer_entry_information_field_3;
    ULONG tx_trace_buffer_entry_information_field_4;
} TX_TRACE_BUFFER_ENTRY;

extern TX_TRACE_BUFFER_ENTRY *_tx_trace_buffer_current_ptr;

void _tx_trace_object_register(UCHAR object_type, VOID *object_ptr, CHAR *object_name,
                               ULONG parameter_1, ULONG parameter_2);
void _tx_trace_object_unregister(VOID *object_ptr);
void _tx_trace_event_insert(ULONG event_id, ULONG info_1, ULONG info_2, ULONG info_3, ULONG info_4,
                            ULONG filter);

#define TX_TRACE_INITIALIZE
#define TX_TRACE_OBJECT_REGISTER(t, p, n, a, b) \
    _tx_trace_object_register((UCHAR)(t), (VOID *)(p), (CHAR *)(n), (ULONG)(a), (ULONG)(b))
#define TX_TRACE_OBJECT_UNREGISTER(o) \
    _tx_trace_object_unregister((VOID *)(o))
#define TX_TRACE_IN_LINE_INSERT(i, a, b, c, d, f) \
    _tx_trace_event_insert((ULONG)(i), (ULONG)(ALIGN_TYPE)(a), (ULONG)(ALIGN_TYPE)(b), \
                           (ULONG)(ALIGN_TYPE)(c), (ULONG)(ALIGN_TYPE)(d), (ULONG)(f))

#ifdef __cplusplus
}
#endif

#endif /* TX_TRACE_H */
