#pragma once
#include <stdint.h>
namespace rtos::detail {
/// Smclicshv draft v0.9, machine level, non-nesting. Preserve the BSP's
/// trigger mode. Deliverability requires a nonzero implemented level.
inline bool enable_vector(volatile uint8_t* records, unsigned count,
                          unsigned id, uint8_t level) {
    if (!records || id >= count || (id < 16 && id != 7) || !level) return false;
    auto* r = records+4*id;
    r[1] = 0;
    r[2] = static_cast<uint8_t>(r[2] | 0xc1u);
    r[3] = level;
    if ((r[2]&0xc1u) != 0xc1u || !r[3]) return false;
    r[1] = 1;
    return (r[1]&1u) != 0;
}

/// Remove aliased MPP/MPIE bits, retaining the interrupt flag and 12-bit ID.
/// A vector fetch fault or nested level cannot use the ordinary thread ABI.
constexpr uint32_t clic_cause(uint32_t raw) {
    return (raw & 0x40ff0000u) ? 0x7fffffffu : raw & 0x80000fffu;
}
}
