#pragma once
#include "rtos.hpp"
#if RTOS_IRQ_LINES > 1 && !RTOS_CLIC_BASE
namespace rtos {
/// Standard PLIC. Supply this hart's enable and threshold register windows.
/// The caller owns reset, routing and controller-specific fencing.
struct Plic {
    volatile uint32_t* priority;
    volatile uint32_t* enables;
    volatile uint32_t* context; // threshold followed by claim/complete
    uint8_t maximum;
    IrqController controller() {
        return {this, [](void* p,unsigned line,uint8_t level) {
            auto& d = *static_cast<Plic*>(p);
            if (!line || line >= RTOS_IRQ_LINES || !level || level > d.maximum ||
                !d.priority || !d.enables || !d.context) return false;
            d.priority[line] = level;
            d.context[0] = 0;
            auto& bits = d.enables[line/32];
            bits = bits | (1u<<(line%32));
            return d.priority[line] == level && (bits & (1u<<(line%32))) != 0;
        }, [](void* p) -> unsigned { return static_cast<Plic*>(p)->context[1]; },
        [](void* p,unsigned line) { static_cast<Plic*>(p)->context[1] = line; }};
    }
};

/// Non-vectored CLIC bridge for boards presenting an aggregated external
/// interrupt. The BSP supplies pending-source arbitration and acknowledgment.
/// Native vectored entry requires a separate trap ABI.
struct Clic {
    volatile uint8_t* records; // four bytes per source, pending/enable/attr/ctl
    unsigned (*pending)();
    void (*ack)(unsigned);
    IrqController controller() {
        return {this, [](void* p,unsigned line,uint8_t level) {
            auto& d = *static_cast<Clic*>(p);
            if (!line || line >= RTOS_IRQ_LINES || !d.records || !d.pending || !d.ack) return false;
            auto* r = d.records + line*4;
            if (r[2] & 1u) return false;
            r[3] = level;
            r[1] = 1;
            return (r[1] & 1u) != 0;
        }, [](void* p) { return static_cast<Clic*>(p)->pending(); },
        [](void* p,unsigned line) { static_cast<Clic*>(p)->ack(line); }};
    }
};
}
#endif
