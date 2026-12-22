#pragma once
/**
 * @file rtos_tracex.hpp
 * @brief Zero-heap Eclipse ThreadX TraceX (.trx) binary buffer and NexRT trace adapter.
 *
 * Layout matches eclipse-threadx/threadx common/inc/tx_trace.h and
 * eclipse-threadx/tracex tml_library.cpp (little-endian TXTB header 48 B,
 * object registry entries 48 B with 32-byte names, circular event entries 32 B).
 */
#include <stddef.h>
#include <stdint.h>
#include "rtos.hpp"
#include "rtos_trace.hpp"

namespace rtos::trace {

inline constexpr uint32_t kTraceXMagic = 0x54585442u; ///< "TXTB" (LE bytes: 42 54 58 54)
inline constexpr uint16_t kTraceXNameBytes = 32u;
inline constexpr uint32_t kTraceXReserved2 = 0xAAAAAAAAu;
inline constexpr uint32_t kTraceXReserved3 = 0xBBBBBBBBu;
inline constexpr uint32_t kTraceXReserved4 = 0xCCCCCCCCu;
inline constexpr uint32_t kTraceXIsrThreadPtr = 0xFFFFFFFFu;
inline constexpr uint32_t kTraceXInitThreadPtr = 0xF0F0F0F0u;
inline constexpr uint32_t kTraceXInvalidEvent = 0xFFFFFFFFu;

/// TraceX object registry types (tx_trace.h).
enum TraceXObjectType : uint8_t {
    tx_obj_invalid     = 0u,
    tx_obj_thread      = 1u,
    tx_obj_timer       = 2u,
    tx_obj_queue       = 3u,
    tx_obj_semaphore   = 4u,
    tx_obj_mutex       = 5u,
    tx_obj_event_flags = 6u,
    tx_obj_block_pool  = 7u,
    tx_obj_byte_pool   = 8u,
};

/// Standard ThreadX TraceX event IDs (tx_trace.h).
enum TraceXEventId : uint32_t {
    tx_ev_thread_resume            = 1u,
    tx_ev_thread_suspend           = 2u,
    tx_ev_isr_enter                = 3u,
    tx_ev_isr_exit                 = 4u,
    tx_ev_time_slice               = 5u,
    tx_ev_mutex_get                = 52u,
    tx_ev_mutex_put                = 57u,
    tx_ev_queue_receive            = 68u,
    tx_ev_queue_send               = 69u,
    tx_ev_semaphore_get            = 83u,
    tx_ev_semaphore_put            = 88u,
    tx_ev_thread_preemption_change = 107u,
    tx_ev_thread_priority_change   = 108u,
    tx_ev_thread_relinquish        = 109u,
    tx_ev_thread_sleep             = 112u,
    tx_ev_user_base                = 4096u,
};

/// Fixed 48-byte TraceX control header (always serialized little-endian).
struct TraceXHeader {
    uint32_t id{};
    uint32_t timer_valid_mask{};
    uint32_t trace_base_address{};
    uint32_t registry_start_pointer{};
    uint16_t reserved1{};
    uint16_t object_name_size{};
    uint32_t registry_end_pointer{};
    uint32_t buffer_start_pointer{};
    uint32_t buffer_end_pointer{};
    uint32_t buffer_current_pointer{};
    uint32_t reserved2{};
    uint32_t reserved3{};
    uint32_t reserved4{};
};
static_assert(sizeof(TraceXHeader) == 48u, "TraceXHeader must be 48 bytes");

/// Fixed 48-byte TraceX object registry entry (16-byte header + 32-byte name).
struct TraceXObjectEntry {
    uint8_t available{};
    uint8_t type{};
    uint8_t reserved1{};
    uint8_t reserved2{};
    uint32_t object_pointer{};
    uint32_t param_1{};
    uint32_t param_2{};
    uint8_t name[kTraceXNameBytes]{};
};
static_assert(sizeof(TraceXObjectEntry) == 48u, "TraceXObjectEntry must be 48 bytes");

/// Fixed 32-byte TraceX circular event entry.
struct TraceXEventEntry {
    uint32_t thread_pointer{};
    uint32_t thread_priority{};
    uint32_t event_id{};
    uint32_t time_stamp{};
    uint32_t info[4]{};
};
static_assert(sizeof(TraceXEventEntry) == 32u, "TraceXEventEntry must be 32 bytes");

/// Convert NexRT priority (255 = highest) to ThreadX priority (0 = highest, 31 = lowest).
constexpr uint32_t nexrt_to_tx_priority(uint8_t p) {
    return static_cast<uint32_t>(255u - p);
}

/**
 * @brief Zero-heap circular TraceX `.trx` buffer directly readable by Eclipse
 *        ThreadX TraceX, `Rtos.Tools tracex-inspect`, and HTML Thread Viewer.
 */
template<size_t MaxObjects, size_t MaxEvents>
class TraceXBuffer {
    static_assert(MaxObjects >= 1u && MaxObjects <= 128u, "MaxObjects must be in 1..128");
    static_assert(MaxEvents >= 4u && MaxEvents <= 4096u, "MaxEvents must be in 4..4096");

    static constexpr size_t kHeaderBytes = sizeof(TraceXHeader);
    static constexpr size_t kRegistryBytes = MaxObjects * sizeof(TraceXObjectEntry);
    static constexpr size_t kEventsBytes = MaxEvents * sizeof(TraceXEventEntry);
    static constexpr size_t kTotalBytes = kHeaderBytes + kRegistryBytes + kEventsBytes;

    struct alignas(8) RawLayout {
        TraceXHeader header{};
        TraceXObjectEntry registry[MaxObjects]{};
        TraceXEventEntry events[MaxEvents]{};
    };
    static_assert(sizeof(RawLayout) == kTotalBytes, "TraceXBuffer layout must have zero padding");

    RawLayout layout_{};
    uint32_t base_addr_{};
    uint32_t timer_mask_{0xFFFFFFFFu};
    size_t write_index_{};
    uint32_t total_recorded_{};
    uint32_t current_thread_ptr_{kTraceXInitThreadPtr};
    uint32_t current_priority_{};
    uint32_t current_threshold_{};
    bool initialized_{};

    static void copy_name(uint8_t dst[kTraceXNameBytes], const char* src) {
        for (size_t i = 0; i < kTraceXNameBytes; ++i) dst[i] = 0u;
        if (!src) return;
        for (size_t i = 0; i + 1u < kTraceXNameBytes && src[i] != '\0'; ++i) {
            dst[i] = static_cast<uint8_t>(src[i]);
        }
    }

    uint32_t ptr_of_event(size_t idx) const {
        return static_cast<uint32_t>(base_addr_ + kHeaderBytes + kRegistryBytes + idx * sizeof(TraceXEventEntry));
    }

public:
    constexpr TraceXBuffer() = default;

    /// Initialize header, empty object registry, and invalid event entries.
    void init(uint32_t base_address = 0x10000000u, uint32_t timer_valid_mask = 0xFFFFFFFFu) {
        base_addr_ = base_address;
        timer_mask_ = timer_valid_mask;
        write_index_ = 0u;
        total_recorded_ = 0u;
        current_thread_ptr_ = kTraceXInitThreadPtr;
        current_priority_ = 0u;
        current_threshold_ = 0u;

        auto& h = layout_.header;
        h.id = kTraceXMagic;
        h.timer_valid_mask = timer_valid_mask;
        h.trace_base_address = base_addr_;
        h.registry_start_pointer = static_cast<uint32_t>(base_addr_ + kHeaderBytes);
        h.reserved1 = 0u;
        h.object_name_size = kTraceXNameBytes;
        h.registry_end_pointer = static_cast<uint32_t>(base_addr_ + kHeaderBytes + kRegistryBytes);
        h.buffer_start_pointer = static_cast<uint32_t>(base_addr_ + kHeaderBytes + kRegistryBytes);
        h.buffer_end_pointer = static_cast<uint32_t>(base_addr_ + kTotalBytes);
        h.buffer_current_pointer = h.buffer_start_pointer;
        h.reserved2 = kTraceXReserved2;
        h.reserved3 = kTraceXReserved3;
        h.reserved4 = kTraceXReserved4;

        for (size_t i = 0; i < MaxObjects; ++i) {
            auto& e = layout_.registry[i];
            e.available = 1u;
            e.type = tx_obj_invalid;
            e.reserved1 = 0u;
            e.reserved2 = 0u;
            e.object_pointer = 0u;
            e.param_1 = 0u;
            e.param_2 = 0u;
            copy_name(e.name, nullptr);
        }
        for (size_t i = 0; i < MaxEvents; ++i) {
            auto& ev = layout_.events[i];
            ev.thread_pointer = 0u;
            ev.thread_priority = 0u;
            ev.event_id = kTraceXInvalidEvent;
            ev.time_stamp = 0u;
            ev.info[0] = ev.info[1] = ev.info[2] = ev.info[3] = 0u;
        }
        initialized_ = true;
    }

    bool initialized() const { return initialized_; }
    uint32_t total_recorded() const { return total_recorded_; }
    const uint8_t* data() const { return reinterpret_cast<const uint8_t*>(&layout_); }
    static constexpr size_t size_bytes() { return kTotalBytes; }
    static constexpr size_t max_objects() { return MaxObjects; }
    static constexpr size_t max_events() { return MaxEvents; }

    /// Register or update a generic ThreadX object (mutex, queue, semaphore, timer, pool).
    bool register_object(TraceXObjectType type, uint32_t object_ptr, const char* name,
                         uint32_t param1 = 0u, uint32_t param2 = 0u, uint32_t tx_priority = 0u) {
        if (!initialized_ || object_ptr == 0u) return false;
        size_t slot = MaxObjects;
        for (size_t i = 0; i < MaxObjects; ++i) {
            if (layout_.registry[i].object_pointer == object_ptr) {
                slot = i;
                break;
            }
            if (slot == MaxObjects && layout_.registry[i].available != 0u) {
                slot = i;
            }
        }
        if (slot == MaxObjects) return false;
        auto& e = layout_.registry[slot];
        e.available = 0u;
        e.type = static_cast<uint8_t>(type);
        if (type == tx_obj_thread) {
            e.reserved1 = static_cast<uint8_t>(0x80u | ((tx_priority >> 8) & 0x03u));
            e.reserved2 = static_cast<uint8_t>(tx_priority & 0xFFu);
        } else {
            e.reserved1 = 0u;
            e.reserved2 = 0u;
        }
        e.object_pointer = object_ptr;
        e.param_1 = param1;
        e.param_2 = param2;
        copy_name(e.name, name);
        return true;
    }

    /// Register a thread using NexRT priority (0..255, higher wins) mapped into TraceX priority.
    bool register_thread(uint32_t thread_ptr, const char* name, uint8_t nexrt_priority,
                         uint32_t stack_start = 0u, uint32_t stack_size = 0u) {
        return register_object(tx_obj_thread, thread_ptr, name, stack_start, stack_size,
                               nexrt_to_tx_priority(nexrt_priority));
    }

    /// Update the active thread context attributed to subsequent thread-context events.
    void set_current_thread(uint32_t thread_ptr, uint32_t tx_priority, uint32_t tx_threshold) {
        current_thread_ptr_ = thread_ptr;
        current_priority_ = tx_priority;
        current_threshold_ = tx_threshold;
    }

    /// Record one 32-byte TraceX event into the circular buffer.
    void record(uint32_t event_id, uint32_t timestamp,
                uint32_t info1 = 0u, uint32_t info2 = 0u,
                uint32_t info3 = 0u, uint32_t info4 = 0u,
                bool in_isr = false, uint32_t thread_override = 0u) {
        if (!initialized_) return;
        auto& ev = layout_.events[write_index_];
        if (in_isr) {
            ev.thread_pointer = kTraceXIsrThreadPtr;
            ev.thread_priority = thread_override ? thread_override : current_thread_ptr_;
        } else if (thread_override == kTraceXInitThreadPtr) {
            ev.thread_pointer = kTraceXInitThreadPtr;
            ev.thread_priority = 0u;
        } else {
            ev.thread_pointer = thread_override ? thread_override : current_thread_ptr_;
            ev.thread_priority = 0x80000000u |
                                 ((current_threshold_ & 0x7FFFu) << 16) |
                                 (current_priority_ & 0xFFFFu);
        }
        ev.event_id = event_id;
        ev.time_stamp = timestamp & timer_mask_;
        ev.info[0] = info1;
        ev.info[1] = info2;
        ev.info[2] = info3;
        ev.info[3] = info4;

        ++write_index_;
        if (write_index_ >= MaxEvents) write_index_ = 0u;
        layout_.header.buffer_current_pointer = ptr_of_event(write_index_);
        ++total_recorded_;
    }

    /// Map a NexRT KernelHooks::event callback record into a TraceX entry.
    void on_kernel_event(uint64_t cycles, uint16_t event_id, unsigned cpu, uint32_t argument) {
        const uint32_t ts = static_cast<uint32_t>(cycles & timer_mask_);
        switch (event_id) {
            case ev_irq_enter:
                record(tx_ev_isr_enter, ts, 0u, argument, cpu, 0u, true);
                break;
            case ev_irq_exit:
                record(tx_ev_isr_exit, ts, 0u, argument, cpu, 0u, true);
                break;
            case ev_idle:
                record(tx_ev_thread_suspend, ts, current_thread_ptr_, 0u, cpu, 0u, false, kTraceXInitThreadPtr);
                break;
            case ev_dispatch:
                record(tx_ev_thread_resume, ts, argument, cpu, 0u, 0u, false);
                break;
            case ev_sleep:
                record(tx_ev_thread_sleep, ts, argument, cpu, 0u, 0u, false);
                break;
            case ev_preempt_threshold:
                record(tx_ev_thread_preemption_change, ts,
                       (argument >> 16) & 0xFFFFu, argument & 0xFFu, (argument >> 8) & 0xFFu, cpu, false);
                break;
            default:
                record(tx_ev_user_base + event_id, ts, argument, cpu, 0u, 0u, false);
                break;
        }
    }

    /// Populate this TraceX buffer from a NexRT TraceRing and optional ThreadInfo snapshot.
    template<size_t RingCap>
    void import_ring(const TraceRing<RingCap>& ring, const ThreadInfo* threads, size_t thread_count,
                     uint32_t base_address = 0x10000000u) {
        init(base_address, 0xFFFFFFFFu);
        for (size_t i = 0; i < thread_count; ++i) {
            const uint32_t tid = 0x20000000u + static_cast<uint32_t>(i * 0x100u);
            register_thread(tid, threads[i].name ? threads[i].name : "thread",
                            threads[i].priority, 0x30000000u + static_cast<uint32_t>(i * 0x1000u),
                            static_cast<uint32_t>(threads[i].stack_bytes));
        }
        const size_t n = ring.count();
        for (size_t i = 0; i < n; ++i) {
            Event ev{};
            if (ring.read_oldest(i, ev)) {
                on_kernel_event(ev.timestamp, ev.event_id, ev.source_id, ev.arg);
            }
        }
    }
};

} // namespace rtos::trace
