/**
 * @file tx_pools.c
 * @brief Zero-heap ThreadX block/byte pools, debugger viewer globals, and TraceX writer.
 */
#define TX_POOLS_C_IMPL
#include "tx_api.h"

/* Standard ThreadX debugger/viewer awareness globals (OpenOCD, J-Link, GDB). */
TX_THREAD *          _tx_thread_current_ptr = (TX_THREAD *)0;
TX_THREAD *          _tx_thread_created_ptr = (TX_THREAD *)0;
volatile ULONG       _tx_thread_created_count = 0u;
volatile ULONG       _tx_thread_system_state = 0u;
volatile UINT        _tx_thread_preempt_disable = 0u;
TX_THREAD            _tx_timer_thread;
ULONG                _tx_build_options = 0u;
TX_NAME_CONST CHAR   _tx_version_id[] =
    "NexRT Eclipse ThreadX Compatibility Shim v6.5 (Zero-Heap)";

UINT _tx_mutex_get(TX_MUTEX *m, ULONG w) { return tx_mutex_get(m, w); }
UINT _tx_mutex_put(TX_MUTEX *m) { return tx_mutex_put(m); }
UINT _tx_thread_terminate(TX_THREAD *t) { return tx_thread_terminate(t); }

/* Live TraceX buffer state (caller-supplied static memory only). */
TX_TRACE_BUFFER_ENTRY *_tx_trace_buffer_current_ptr = (TX_TRACE_BUFFER_ENTRY *)0;
static TX_TRACE_HEADER       *g_trace_hdr = (TX_TRACE_HEADER *)0;
static TX_TRACE_OBJECT_ENTRY *g_trace_reg = (TX_TRACE_OBJECT_ENTRY *)0;
static ULONG                  g_trace_reg_count = 0u;
static TX_TRACE_BUFFER_ENTRY *g_trace_buf = (TX_TRACE_BUFFER_ENTRY *)0;
static ULONG                  g_trace_ev_count = 0u;
static ULONG                  g_trace_ev_idx = 0u;
static ULONG                  g_trace_filter = TX_TRACE_ALL_EVENTS;

void _tx_nexrt_register_thread_node(TX_THREAD *t) {
    TX_INTERRUPT_SAVE_AREA
    if (!t) return;
    TX_DISABLE
    if (_tx_thread_created_ptr == (TX_THREAD *)0) {
        _tx_thread_created_ptr = t;
        t->tx_thread_created_next = t;
        t->tx_thread_created_previous = t;
    } else {
        TX_THREAD *head = _tx_thread_created_ptr;
        TX_THREAD *tail = head->tx_thread_created_previous;
        t->tx_thread_created_next = head;
        t->tx_thread_created_previous = tail;
        tail->tx_thread_created_next = t;
        head->tx_thread_created_previous = t;
    }
    _tx_thread_created_count++;
    TX_RESTORE
    TX_TRACE_OBJECT_REGISTER(TX_TRACE_OBJECT_TYPE_THREAD, t, t->tx_thread_name,
                             TX_POINTER_TO_ULONG_CONVERT(t->tx_thread_stack_start),
                             t->tx_thread_stack_size);
}

void _tx_nexrt_unregister_thread_node(TX_THREAD *t) {
    TX_INTERRUPT_SAVE_AREA
    if (!t || _tx_thread_created_count == 0u) return;
    TX_DISABLE
    if (t->tx_thread_created_next == t) {
        _tx_thread_created_ptr = (TX_THREAD *)0;
    } else {
        t->tx_thread_created_previous->tx_thread_created_next = t->tx_thread_created_next;
        t->tx_thread_created_next->tx_thread_created_previous = t->tx_thread_created_previous;
        if (_tx_thread_created_ptr == t) {
            _tx_thread_created_ptr = t->tx_thread_created_next;
        }
    }
    t->tx_thread_created_next = (TX_THREAD *)0;
    t->tx_thread_created_previous = (TX_THREAD *)0;
    _tx_thread_created_count--;
    TX_RESTORE
    TX_TRACE_OBJECT_UNREGISTER(t);
}

/* ---------- TX_BLOCK_POOL (zero-heap fixed blocks) ---------- */

static size_t align_up(size_t v, size_t a) {
    return (v + a - 1u) & ~(a - 1u);
}

#if RTOS_INTEGRITY_CHECK
static uint32_t tx_mix32(uint32_t h, uint32_t v) {
    h ^= v + 0x9E3779B9u + (h << 6) + (h >> 2);
    h ^= h >> 16; h *= 0x7FEB352Du;
    h ^= h >> 15; h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}
static uint32_t tx_mix_ptr(uint32_t h, uintptr_t p) {
    h = tx_mix32(h, (uint32_t)p);
    if (sizeof(uintptr_t) > 4u) h = tx_mix32(h, (uint32_t)((uint64_t)p >> 32));
    return h;
}
static ULONG tx_block_pool_tag(const TX_BLOCK_POOL *p) {
    uint32_t h = 0x7854504Cu;
    h = tx_mix_ptr(h, (uintptr_t)p);
    h = tx_mix32(h, (uint32_t)p->tx_block_pool_id);
    h = tx_mix32(h, (uint32_t)p->tx_block_pool_available);
    h = tx_mix32(h, (uint32_t)p->tx_block_pool_total);
    h = tx_mix_ptr(h, (uintptr_t)p->tx_block_pool_available_list);
    h = tx_mix_ptr(h, (uintptr_t)p->tx_block_pool_start);
    h = tx_mix32(h, (uint32_t)p->tx_block_pool_size);
    h = tx_mix32(h, (uint32_t)p->tx_block_pool_block_size);
    return (ULONG)(h ? h : 1u);
}
static ULONG tx_byte_pool_tag(const TX_BYTE_POOL *p) {
    uint32_t h = 0x78544259u;
    h = tx_mix_ptr(h, (uintptr_t)p);
    h = tx_mix32(h, (uint32_t)p->tx_byte_pool_id);
    h = tx_mix32(h, (uint32_t)p->tx_byte_pool_available);
    h = tx_mix32(h, (uint32_t)p->tx_byte_pool_fragments);
    h = tx_mix_ptr(h, (uintptr_t)p->tx_byte_pool_list);
    h = tx_mix_ptr(h, (uintptr_t)p->tx_byte_pool_start);
    h = tx_mix32(h, (uint32_t)p->tx_byte_pool_size);
    return (ULONG)(h ? h : 1u);
}
#endif

UINT tx_block_pool_create(TX_BLOCK_POOL *pool_ptr, TX_NAME_CONST CHAR *name_ptr,
                          ULONG block_size, VOID *pool_start, ULONG pool_size) {
    if (!pool_ptr || !pool_start || block_size == 0u) return TX_SIZE_ERROR;
    const size_t align = sizeof(void *);
    const size_t header_sz = align_up(sizeof(TX_BLOCK_POOL *), align);
    const size_t stride = align_up((size_t)block_size + header_sz, align);
    uintptr_t base = align_up((uintptr_t)pool_start, align);
    uintptr_t end = (uintptr_t)pool_start + (size_t)pool_size;
    if (base >= end || (size_t)(end - base) < stride) return TX_SIZE_ERROR;

    size_t count = (size_t)(end - base) / stride;
    UCHAR *cur = (UCHAR *)base;
    UCHAR *head = (UCHAR *)0;
    for (size_t i = 0; i < count; ++i) {
        UCHAR *blk = cur + i * stride;
        *((TX_BLOCK_POOL **)blk) = pool_ptr;
        *((UCHAR **)(blk + header_sz)) = head;
        head = blk;
    }

    pool_ptr->tx_block_pool_id = TX_BLOCK_POOL_ID;
    pool_ptr->tx_block_pool_name = name_ptr ? name_ptr : "blkpool";
    pool_ptr->tx_block_pool_available = (ULONG)count;
    pool_ptr->tx_block_pool_total = (ULONG)count;
    pool_ptr->tx_block_pool_available_list = head;
    pool_ptr->tx_block_pool_start = (UCHAR *)base;
    pool_ptr->tx_block_pool_size = pool_size;
    pool_ptr->tx_block_pool_block_size = block_size;
    pool_ptr->tx_block_pool_created_next = (TX_BLOCK_POOL *)0;
    pool_ptr->tx_block_pool_created_previous = (TX_BLOCK_POOL *)0;
#if RTOS_INTEGRITY_CHECK
    pool_ptr->tx_block_pool_integrity_tag = tx_block_pool_tag(pool_ptr);
#endif

    TX_TRACE_OBJECT_REGISTER(TX_TRACE_OBJECT_TYPE_BLOCK_POOL, pool_ptr, pool_ptr->tx_block_pool_name,
                             pool_ptr->tx_block_pool_total, pool_ptr->tx_block_pool_block_size);
    return TX_SUCCESS;
}

UINT tx_block_pool_delete(TX_BLOCK_POOL *pool_ptr) {
    if (!pool_ptr || pool_ptr->tx_block_pool_id != TX_BLOCK_POOL_ID) return TX_POOL_ERROR;
    TX_TRACE_OBJECT_UNREGISTER(pool_ptr);
    pool_ptr->tx_block_pool_id = 0u;
    pool_ptr->tx_block_pool_available = 0u;
    pool_ptr->tx_block_pool_available_list = (UCHAR *)0;
#if RTOS_INTEGRITY_CHECK
    pool_ptr->tx_block_pool_integrity_tag = 0u;
#endif
    return TX_SUCCESS;
}

UINT tx_block_allocate(TX_BLOCK_POOL *pool_ptr, VOID **block_ptr, ULONG wait_option) {
    TX_INTERRUPT_SAVE_AREA
    (void)wait_option;
    if (!pool_ptr || pool_ptr->tx_block_pool_id != TX_BLOCK_POOL_ID) return TX_POOL_ERROR;
    if (!block_ptr) return TX_PTR_ERROR;
    const size_t align = sizeof(void *);
    const size_t header_sz = align_up(sizeof(TX_BLOCK_POOL *), align);

    TX_DISABLE
#if RTOS_INTEGRITY_CHECK
    if (pool_ptr->tx_block_pool_integrity_tag != tx_block_pool_tag(pool_ptr)) {
        TX_RESTORE
        *block_ptr = (VOID *)0;
        return TX_POOL_ERROR;
    }
#endif
    if (pool_ptr->tx_block_pool_available == 0u || !pool_ptr->tx_block_pool_available_list) {
        TX_RESTORE
        *block_ptr = (VOID *)0;
        return TX_NO_MEMORY;
    }
    UCHAR *blk = pool_ptr->tx_block_pool_available_list;
#if RTOS_INTEGRITY_CHECK
    {
        const size_t stride = align_up((size_t)pool_ptr->tx_block_pool_block_size + header_sz, align);
        uintptr_t start = (uintptr_t)pool_ptr->tx_block_pool_start;
        uintptr_t addr = (uintptr_t)blk;
        if (addr < start || addr >= start + (size_t)pool_ptr->tx_block_pool_total * stride ||
            ((addr - start) % stride) != 0u) {
            TX_RESTORE
            *block_ptr = (VOID *)0;
            return TX_POOL_ERROR;
        }
    }
#endif
    pool_ptr->tx_block_pool_available_list = *((UCHAR **)(blk + header_sz));
    pool_ptr->tx_block_pool_available--;
    *((TX_BLOCK_POOL **)blk) = pool_ptr;
#if RTOS_INTEGRITY_CHECK
    pool_ptr->tx_block_pool_integrity_tag = tx_block_pool_tag(pool_ptr);
#endif
    TX_RESTORE

    *block_ptr = (VOID *)(blk + header_sz);
    return TX_SUCCESS;
}

UINT tx_block_release(VOID *block_ptr) {
    TX_INTERRUPT_SAVE_AREA
    if (!block_ptr) return TX_PTR_ERROR;
    const size_t align = sizeof(void *);
    const size_t header_sz = align_up(sizeof(TX_BLOCK_POOL *), align);
    UCHAR *blk = ((UCHAR *)block_ptr) - header_sz;
    TX_BLOCK_POOL *pool_ptr = *((TX_BLOCK_POOL **)blk);
    if (!pool_ptr || pool_ptr->tx_block_pool_id != TX_BLOCK_POOL_ID) return TX_PTR_ERROR;

    TX_DISABLE
#if RTOS_INTEGRITY_CHECK
    {
        const size_t stride = align_up((size_t)pool_ptr->tx_block_pool_block_size + header_sz, align);
        uintptr_t start = (uintptr_t)pool_ptr->tx_block_pool_start;
        uintptr_t addr = (uintptr_t)blk;
        if (pool_ptr->tx_block_pool_integrity_tag != tx_block_pool_tag(pool_ptr) ||
            addr < start || addr >= start + (size_t)pool_ptr->tx_block_pool_total * stride ||
            ((addr - start) % stride) != 0u ||
            pool_ptr->tx_block_pool_available >= pool_ptr->tx_block_pool_total) {
            TX_RESTORE
            return TX_POOL_ERROR;
        }
    }
#endif
    *((UCHAR **)(blk + header_sz)) = pool_ptr->tx_block_pool_available_list;
    pool_ptr->tx_block_pool_available_list = blk;
    pool_ptr->tx_block_pool_available++;
#if RTOS_INTEGRITY_CHECK
    pool_ptr->tx_block_pool_integrity_tag = tx_block_pool_tag(pool_ptr);
#endif
    TX_RESTORE
    return TX_SUCCESS;
}

/* ---------- TX_BYTE_POOL (zero-heap coalescing first-fit) ---------- */

typedef struct TX_BYTE_HDR {
    TX_BYTE_POOL *owner;
    size_t        payload_size;
    int           used;
    struct TX_BYTE_HDR *next;
#if RTOS_INTEGRITY_CHECK
    ULONG         hdr_tag;
#endif
} TX_BYTE_HDR;

#if RTOS_INTEGRITY_CHECK
static ULONG tx_byte_hdr_tag(const TX_BYTE_HDR *hdr) {
    uint32_t h = 0x48445254u;
    h = tx_mix_ptr(h, (uintptr_t)hdr);
    h = tx_mix_ptr(h, (uintptr_t)hdr->owner);
    h = tx_mix_ptr(h, (uintptr_t)hdr->payload_size);
    h = tx_mix32(h, (uint32_t)hdr->used);
    h = tx_mix_ptr(h, (uintptr_t)hdr->next);
    return (ULONG)(h ? h : 1u);
}
#endif

UINT tx_byte_pool_create(TX_BYTE_POOL *pool_ptr, TX_NAME_CONST CHAR *name_ptr,
                         VOID *pool_start, ULONG pool_size) {
    if (!pool_ptr || !pool_start) return TX_SIZE_ERROR;
    const size_t align = sizeof(ALIGN_TYPE) > 8u ? sizeof(ALIGN_TYPE) : 8u;
    uintptr_t base = align_up((uintptr_t)pool_start, align);
    uintptr_t end = (uintptr_t)pool_start + (size_t)pool_size;
    const size_t hdr_sz = align_up(sizeof(TX_BYTE_HDR), align);
    if (base >= end || (size_t)(end - base) <= hdr_sz + align) return TX_SIZE_ERROR;

    TX_BYTE_HDR *first = (TX_BYTE_HDR *)base;
    first->owner = pool_ptr;
    first->payload_size = ((size_t)(end - base) - hdr_sz) & ~(align - 1u);
    first->used = 0;
    first->next = (TX_BYTE_HDR *)0;
#if RTOS_INTEGRITY_CHECK
    first->hdr_tag = tx_byte_hdr_tag(first);
#endif

    pool_ptr->tx_byte_pool_id = TX_BYTE_POOL_ID;
    pool_ptr->tx_byte_pool_name = name_ptr ? name_ptr : "bytepool";
    pool_ptr->tx_byte_pool_available = (ULONG)first->payload_size;
    pool_ptr->tx_byte_pool_fragments = 1u;
    pool_ptr->tx_byte_pool_list = (UCHAR *)first;
    pool_ptr->tx_byte_pool_search = (UCHAR *)first;
    pool_ptr->tx_byte_pool_start = (UCHAR *)base;
    pool_ptr->tx_byte_pool_size = (ULONG)first->payload_size;
    pool_ptr->tx_byte_pool_created_next = (TX_BYTE_POOL *)0;
    pool_ptr->tx_byte_pool_created_previous = (TX_BYTE_POOL *)0;
#if RTOS_INTEGRITY_CHECK
    pool_ptr->tx_byte_pool_integrity_tag = tx_byte_pool_tag(pool_ptr);
#endif

    TX_TRACE_OBJECT_REGISTER(TX_TRACE_OBJECT_TYPE_BYTE_POOL, pool_ptr, pool_ptr->tx_byte_pool_name,
                             pool_ptr->tx_byte_pool_size, 0u);
    return TX_SUCCESS;
}

UINT tx_byte_pool_delete(TX_BYTE_POOL *pool_ptr) {
    if (!pool_ptr || pool_ptr->tx_byte_pool_id != TX_BYTE_POOL_ID) return TX_POOL_ERROR;
    TX_TRACE_OBJECT_UNREGISTER(pool_ptr);
    pool_ptr->tx_byte_pool_id = 0u;
    pool_ptr->tx_byte_pool_available = 0u;
    pool_ptr->tx_byte_pool_list = (UCHAR *)0;
#if RTOS_INTEGRITY_CHECK
    pool_ptr->tx_byte_pool_integrity_tag = 0u;
#endif
    return TX_SUCCESS;
}

UINT tx_byte_allocate(TX_BYTE_POOL *pool_ptr, VOID **memory_ptr, ULONG memory_size, ULONG wait_option) {
    TX_INTERRUPT_SAVE_AREA
    (void)wait_option;
    if (!pool_ptr || pool_ptr->tx_byte_pool_id != TX_BYTE_POOL_ID) return TX_POOL_ERROR;
    if (!memory_ptr || memory_size == 0u) return TX_SIZE_ERROR;
    const size_t align = sizeof(ALIGN_TYPE) > 8u ? sizeof(ALIGN_TYPE) : 8u;
    const size_t hdr_sz = align_up(sizeof(TX_BYTE_HDR), align);
    const size_t need = align_up((size_t)memory_size, align);

    TX_DISABLE
#if RTOS_INTEGRITY_CHECK
    if (pool_ptr->tx_byte_pool_integrity_tag != tx_byte_pool_tag(pool_ptr)) {
        TX_RESTORE
        *memory_ptr = (VOID *)0;
        return TX_POOL_ERROR;
    }
#endif
    TX_BYTE_HDR *cur = (TX_BYTE_HDR *)pool_ptr->tx_byte_pool_list;
    while (cur) {
#if RTOS_INTEGRITY_CHECK
        if (cur->owner != pool_ptr || cur->hdr_tag != tx_byte_hdr_tag(cur)) {
            TX_RESTORE
            *memory_ptr = (VOID *)0;
            return TX_POOL_ERROR;
        }
#endif
        if (!cur->used && cur->payload_size >= need) {
            if (cur->payload_size >= need + hdr_sz + align) {
                TX_BYTE_HDR *rem = (TX_BYTE_HDR *)(((UCHAR *)cur) + hdr_sz + need);
                rem->owner = pool_ptr;
                rem->payload_size = cur->payload_size - need - hdr_sz;
                rem->used = 0;
                rem->next = cur->next;
#if RTOS_INTEGRITY_CHECK
                rem->hdr_tag = tx_byte_hdr_tag(rem);
#endif
                cur->next = rem;
                cur->payload_size = need;
                pool_ptr->tx_byte_pool_fragments++;
                pool_ptr->tx_byte_pool_available -= (ULONG)(need + hdr_sz);
            } else {
                pool_ptr->tx_byte_pool_available -= (ULONG)cur->payload_size;
            }
            cur->used = 1;
#if RTOS_INTEGRITY_CHECK
            cur->hdr_tag = tx_byte_hdr_tag(cur);
            pool_ptr->tx_byte_pool_integrity_tag = tx_byte_pool_tag(pool_ptr);
#endif
            TX_RESTORE
            *memory_ptr = (VOID *)(((UCHAR *)cur) + hdr_sz);
            return TX_SUCCESS;
        }
        cur = cur->next;
    }
    TX_RESTORE
    *memory_ptr = (VOID *)0;
    return TX_NO_MEMORY;
}

UINT tx_byte_release(VOID *memory_ptr) {
    TX_INTERRUPT_SAVE_AREA
    if (!memory_ptr) return TX_PTR_ERROR;
    const size_t align = sizeof(ALIGN_TYPE) > 8u ? sizeof(ALIGN_TYPE) : 8u;
    const size_t hdr_sz = align_up(sizeof(TX_BYTE_HDR), align);
    TX_BYTE_HDR *hdr = (TX_BYTE_HDR *)(((UCHAR *)memory_ptr) - hdr_sz);
    TX_BYTE_POOL *pool_ptr = hdr->owner;
    if (!pool_ptr || pool_ptr->tx_byte_pool_id != TX_BYTE_POOL_ID || !hdr->used) return TX_PTR_ERROR;

    TX_DISABLE
#if RTOS_INTEGRITY_CHECK
    if (pool_ptr->tx_byte_pool_integrity_tag != tx_byte_pool_tag(pool_ptr) ||
        hdr->hdr_tag != tx_byte_hdr_tag(hdr)) {
        TX_RESTORE
        return TX_POOL_ERROR;
    }
#endif
    hdr->used = 0;
#if RTOS_INTEGRITY_CHECK
    hdr->hdr_tag = tx_byte_hdr_tag(hdr);
#endif
    pool_ptr->tx_byte_pool_available += (ULONG)hdr->payload_size;
    /* Coalesce adjacent free blocks. */
    TX_BYTE_HDR *cur = (TX_BYTE_HDR *)pool_ptr->tx_byte_pool_list;
    while (cur && cur->next) {
#if RTOS_INTEGRITY_CHECK
        if (cur->owner != pool_ptr || cur->hdr_tag != tx_byte_hdr_tag(cur) ||
            cur->next->owner != pool_ptr || cur->next->hdr_tag != tx_byte_hdr_tag(cur->next)) {
            TX_RESTORE
            return TX_POOL_ERROR;
        }
#endif
        if (!cur->used && !cur->next->used) {
            TX_BYTE_HDR *nxt = cur->next;
            cur->payload_size += hdr_sz + nxt->payload_size;
            cur->next = nxt->next;
#if RTOS_INTEGRITY_CHECK
            cur->hdr_tag = tx_byte_hdr_tag(cur);
#endif
            pool_ptr->tx_byte_pool_available += (ULONG)hdr_sz;
            if (pool_ptr->tx_byte_pool_fragments > 1u) pool_ptr->tx_byte_pool_fragments--;
        } else {
            cur = cur->next;
        }
    }
#if RTOS_INTEGRITY_CHECK
    pool_ptr->tx_byte_pool_integrity_tag = tx_byte_pool_tag(pool_ptr);
#endif
    TX_RESTORE
    return TX_SUCCESS;
}

/* ---------- Live TraceX (.trx) recorder ---------- */

UINT tx_trace_enable(VOID *trace_buffer_start, ULONG trace_buffer_size, ULONG registry_entries) {
    TX_INTERRUPT_SAVE_AREA
    if (!trace_buffer_start || registry_entries == 0u) return TX_SIZE_ERROR;
    size_t hdr_bytes = sizeof(TX_TRACE_HEADER);
    size_t reg_bytes = (size_t)registry_entries * sizeof(TX_TRACE_OBJECT_ENTRY);
    if ((size_t)trace_buffer_size < hdr_bytes + reg_bytes + sizeof(TX_TRACE_BUFFER_ENTRY)) {
        return TX_SIZE_ERROR;
    }
    size_t ev_bytes = (size_t)trace_buffer_size - hdr_bytes - reg_bytes;
    ULONG ev_count = (ULONG)(ev_bytes / sizeof(TX_TRACE_BUFFER_ENTRY));
    if (ev_count == 0u) return TX_SIZE_ERROR;

    TX_DISABLE
    UCHAR *base = (UCHAR *)trace_buffer_start;
    ULONG base_addr = TX_POINTER_TO_ULONG_CONVERT(base);
    g_trace_hdr = (TX_TRACE_HEADER *)base;
    g_trace_reg = (TX_TRACE_OBJECT_ENTRY *)(base + hdr_bytes);
    g_trace_reg_count = registry_entries;
    g_trace_buf = (TX_TRACE_BUFFER_ENTRY *)(base + hdr_bytes + reg_bytes);
    _tx_trace_buffer_current_ptr = g_trace_buf;
    g_trace_ev_count = ev_count;
    g_trace_ev_idx = 0u;
    g_trace_filter = TX_TRACE_ALL_EVENTS;

    memset(g_trace_reg, 0, reg_bytes);
    for (ULONG i = 0; i < g_trace_reg_count; ++i) {
        g_trace_reg[i].tx_trace_object_entry_available = (UCHAR)TX_TRUE;
        g_trace_reg[i].tx_trace_object_entry_type = TX_TRACE_OBJECT_TYPE_NOT_VALID;
    }
    memset(g_trace_buf, 0, (size_t)ev_count * sizeof(TX_TRACE_BUFFER_ENTRY));
    for (ULONG i = 0; i < ev_count; ++i) {
        g_trace_buf[i].tx_trace_buffer_entry_event_id = TX_TRACE_INVALID_EVENT;
    }

    g_trace_hdr->tx_trace_header_id = TX_TRACE_VALID;
    g_trace_hdr->tx_trace_header_timer_valid_mask = TX_TRACE_TIME_MASK;
    g_trace_hdr->tx_trace_header_trace_base_address = base_addr;
    g_trace_hdr->tx_trace_header_registry_start_pointer = base_addr + (ULONG)hdr_bytes;
    g_trace_hdr->tx_trace_header_reserved1 = 0u;
    g_trace_hdr->tx_trace_header_object_name_size = TX_TRACE_OBJECT_REGISTRY_NAME;
    g_trace_hdr->tx_trace_header_registry_end_pointer = base_addr + (ULONG)(hdr_bytes + reg_bytes);
    g_trace_hdr->tx_trace_header_buffer_start_pointer = base_addr + (ULONG)(hdr_bytes + reg_bytes);
    g_trace_hdr->tx_trace_header_buffer_end_pointer =
        base_addr + (ULONG)(hdr_bytes + reg_bytes + (size_t)ev_count * sizeof(TX_TRACE_BUFFER_ENTRY));
    g_trace_hdr->tx_trace_header_buffer_current_pointer = g_trace_hdr->tx_trace_header_buffer_start_pointer;
    g_trace_hdr->tx_trace_header_reserved2 = 0xAAAAAAAAUL;
    g_trace_hdr->tx_trace_header_reserved3 = 0xBBBBBBBBUL;
    g_trace_hdr->tx_trace_header_reserved4 = 0xCCCCCCCCUL;
    TX_RESTORE

    /* Register already-created threads into the TraceX registry. */
    TX_THREAD *t = _tx_thread_created_ptr;
    for (ULONG i = 0; i < _tx_thread_created_count && t; ++i) {
        _tx_trace_object_register(TX_TRACE_OBJECT_TYPE_THREAD, t, (CHAR *)t->tx_thread_name,
                                  TX_POINTER_TO_ULONG_CONVERT(t->tx_thread_stack_start),
                                  t->tx_thread_stack_size);
        t = t->tx_thread_created_next;
    }
    return TX_SUCCESS;
}

UINT tx_trace_disable(VOID) {
    TX_INTERRUPT_SAVE_AREA
    TX_DISABLE
    g_trace_hdr = (TX_TRACE_HEADER *)0;
    g_trace_reg = (TX_TRACE_OBJECT_ENTRY *)0;
    g_trace_buf = (TX_TRACE_BUFFER_ENTRY *)0;
    _tx_trace_buffer_current_ptr = (TX_TRACE_BUFFER_ENTRY *)0;
    g_trace_reg_count = 0u;
    g_trace_ev_count = 0u;
    g_trace_ev_idx = 0u;
    TX_RESTORE
    return TX_SUCCESS;
}

UINT tx_trace_event_filter(ULONG event_filter_bits) {
    g_trace_filter = event_filter_bits;
    return TX_SUCCESS;
}

UINT tx_trace_user_event_insert(ULONG event_id, ULONG info_1, ULONG info_2, ULONG info_3, ULONG info_4) {
    _tx_trace_event_insert(event_id, info_1, info_2, info_3, info_4, TX_TRACE_USER_EVENTS);
    return TX_SUCCESS;
}

void _tx_trace_object_register(UCHAR object_type, VOID *object_ptr, CHAR *object_name,
                               ULONG parameter_1, ULONG parameter_2) {
    TX_INTERRUPT_SAVE_AREA
    if (!g_trace_reg || !object_ptr) return;
    ULONG obj_id = TX_POINTER_TO_ULONG_CONVERT(object_ptr);

    TX_DISABLE
    ULONG slot = g_trace_reg_count;
    for (ULONG i = 0; i < g_trace_reg_count; ++i) {
        if (g_trace_reg[i].tx_trace_object_entry_thread_pointer == obj_id) {
            slot = i;
            break;
        }
        if (slot == g_trace_reg_count && g_trace_reg[i].tx_trace_object_entry_available != 0u) {
            slot = i;
        }
    }
    if (slot < g_trace_reg_count) {
        TX_TRACE_OBJECT_ENTRY *e = &g_trace_reg[slot];
        e->tx_trace_object_entry_available = (UCHAR)TX_FALSE;
        e->tx_trace_object_entry_type = object_type;
        e->tx_trace_object_entry_reserved1 = 0u;
        e->tx_trace_object_entry_reserved2 = 0u;
        if (object_type == TX_TRACE_OBJECT_TYPE_THREAD) {
            TX_THREAD *t = (TX_THREAD *)object_ptr;
            e->tx_trace_object_entry_reserved1 = (UCHAR)(0x80u | ((t->tx_thread_priority >> 8) & 0x03u));
            e->tx_trace_object_entry_reserved2 = (UCHAR)(t->tx_thread_priority & 0xFFu);
        }
        e->tx_trace_object_entry_thread_pointer = obj_id;
        e->tx_trace_object_entry_param_1 = parameter_1;
        e->tx_trace_object_entry_param_2 = parameter_2;
        memset(e->tx_trace_object_entry_name, 0, TX_TRACE_OBJECT_REGISTRY_NAME);
        if (object_name) {
            for (ULONG i = 0; i + 1u < TX_TRACE_OBJECT_REGISTRY_NAME && object_name[i] != '\0'; ++i) {
                e->tx_trace_object_entry_name[i] = (UCHAR)object_name[i];
            }
        }
    }
    TX_RESTORE
}

void _tx_trace_object_unregister(VOID *object_ptr) {
    TX_INTERRUPT_SAVE_AREA
    if (!g_trace_reg || !object_ptr) return;
    ULONG obj_id = TX_POINTER_TO_ULONG_CONVERT(object_ptr);
    TX_DISABLE
    for (ULONG i = 0; i < g_trace_reg_count; ++i) {
        if (g_trace_reg[i].tx_trace_object_entry_thread_pointer == obj_id) {
            g_trace_reg[i].tx_trace_object_entry_available = (UCHAR)TX_TRUE;
        }
    }
    TX_RESTORE
}

void _tx_trace_event_insert(ULONG event_id, ULONG info_1, ULONG info_2, ULONG info_3, ULONG info_4,
                            ULONG filter) {
    TX_INTERRUPT_SAVE_AREA
    if (!g_trace_buf || !g_trace_hdr || g_trace_ev_count == 0u) return;
    if ((g_trace_filter & filter) == 0u) return;

    TX_DISABLE
    TX_TRACE_BUFFER_ENTRY *e = &g_trace_buf[g_trace_ev_idx];
    ULONG sys = tx_nexrt_system_state();
    TX_THREAD *cur = _tx_thread_current_ptr;
    if (sys == 0u && cur != (TX_THREAD *)0) {
        e->tx_trace_buffer_entry_thread_pointer = TX_POINTER_TO_ULONG_CONVERT(cur);
        e->tx_trace_buffer_entry_thread_priority =
            0x80000000UL | ((cur->tx_thread_preempt_threshold & 0x7FFFu) << 16) |
            (cur->tx_thread_priority & 0xFFFFu);
    } else if (sys != 0u && sys < 0xF0F0F0F0UL) {
        e->tx_trace_buffer_entry_thread_pointer = 0xFFFFFFFFUL;
        e->tx_trace_buffer_entry_thread_priority = TX_POINTER_TO_ULONG_CONVERT(cur);
    } else {
        e->tx_trace_buffer_entry_thread_pointer = 0xF0F0F0F0UL;
        e->tx_trace_buffer_entry_thread_priority = 0u;
    }
    e->tx_trace_buffer_entry_event_id = event_id;
    e->tx_trace_buffer_entry_time_stamp = TX_TRACE_TIME_SOURCE & TX_TRACE_TIME_MASK;
    e->tx_trace_buffer_entry_information_field_1 = info_1;
    e->tx_trace_buffer_entry_information_field_2 = info_2;
    e->tx_trace_buffer_entry_information_field_3 = info_3;
    e->tx_trace_buffer_entry_information_field_4 = info_4;

    g_trace_ev_idx++;
    if (g_trace_ev_idx >= g_trace_ev_count) g_trace_ev_idx = 0u;
    _tx_trace_buffer_current_ptr = &g_trace_buf[g_trace_ev_idx];
    g_trace_hdr->tx_trace_header_buffer_current_pointer =
        g_trace_hdr->tx_trace_header_buffer_start_pointer +
        g_trace_ev_idx * (ULONG)sizeof(TX_TRACE_BUFFER_ENTRY);
    TX_RESTORE
}
