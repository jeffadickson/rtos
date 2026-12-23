#pragma once
/** @file
 * @brief Single-hart Zilog Z80 simulation port (IM 1, CMOS LD A,I mask contract).
 *
 * Uses a 24-byte (12-word) saved frame matching ports/z80/context.S and virtual
 * board I/O ports 0x00..0x2F implemented in sim/z80/z80_machine.cpp.
 * Single-hart only; hardware protection, user mode, and HW scheduler are unsupported.
 */
#include <stddef.h>
#include <stdint.h>

static_assert(RTOS_CPU_COUNT == 1 && !RTOS_SMP, "Z80 port supports single-hart UP only");
static_assert(!RTOS_HW_PROTECT && !RTOS_USER_MODE && !RTOS_HW_SCHED,
              "Z80 port does not implement HW protection, user mode, or HW scheduler");

extern "C" uint8_t rtos_z80_mask_interrupts();
extern "C" void rtos_z80_restore_interrupts(uint8_t state);
extern "C" uint8_t rtos_z80_read_iff();
extern "C" uint8_t rtos_z80_in(uint8_t port);
extern "C" void rtos_z80_out(uint8_t port, uint8_t value);
extern "C" [[noreturn]] void rtos_z80_fault();
#if defined(RTOS_Z80_STRESS_WITNESS) && RTOS_Z80_STRESS_WITNESS
extern "C" void rtos_z80_stress_counter(uint64_t now);
#endif

namespace rtos::port {

using InterruptState = uint8_t;

inline constexpr uint8_t kPortIrqCtrl = 0x11u;
inline constexpr uint8_t kPortExtIrqEnable = 0x12u;
inline constexpr uint8_t kPortExtIrqPending = 0x13u;
inline constexpr uint8_t kPortExtIrqAck = 0x14u;
inline constexpr uint8_t kPortTimerLatch = 0x20u;
inline constexpr uint8_t kPortTimerNowBase = 0x20u;
inline constexpr uint8_t kPortTimerCmpBase = 0x28u;

/// Read IFF2 via LD A,I and mask interrupts with DI (CMOS Z80 contract).
inline InterruptState mask_interrupts() {
    return rtos_z80_mask_interrupts();
}

/// Restore prior interrupt enable state exactly.
inline void restore_interrupts(InterruptState previous) {
    rtos_z80_restore_interrupts(previous);
}

/// Enter low-power wait until the next enabled interrupt.
inline void idle() {
    asm volatile("halt" ::: "memory");
}

/// Fail closed: disable interrupts and signal exit code 1 to the simulator.
[[noreturn]] inline void halt() {
    (void)mask_interrupts();
    rtos_z80_fault();
}

#if RTOS_TIMER_64
/// Atomically latch and read the 64-bit monotonic virtual board timer.
inline uint64_t time_now() {
    rtos_z80_out(kPortTimerLatch, 0u);
    uint64_t value = 0u;
    auto* bytes = reinterpret_cast<uint8_t*>(&value);
    bytes[0] = rtos_z80_in(kPortTimerNowBase + 0u);
    bytes[1] = rtos_z80_in(kPortTimerNowBase + 1u);
    bytes[2] = rtos_z80_in(kPortTimerNowBase + 2u);
    bytes[3] = rtos_z80_in(kPortTimerNowBase + 3u);
    bytes[4] = rtos_z80_in(kPortTimerNowBase + 4u);
    bytes[5] = rtos_z80_in(kPortTimerNowBase + 5u);
    bytes[6] = rtos_z80_in(kPortTimerNowBase + 6u);
    bytes[7] = rtos_z80_in(kPortTimerNowBase + 7u);
#if defined(RTOS_Z80_STRESS_WITNESS) && RTOS_Z80_STRESS_WITNESS
    rtos_z80_stress_counter(value);
#endif
    return value;
}

/// Program the 64-bit timer comparator; writing byte 7 commits atomically.
inline void arm(uint64_t deadline) {
    const auto* bytes = reinterpret_cast<const uint8_t*>(&deadline);
    rtos_z80_out(kPortTimerCmpBase + 0u, bytes[0]);
    rtos_z80_out(kPortTimerCmpBase + 1u, bytes[1]);
    rtos_z80_out(kPortTimerCmpBase + 2u, bytes[2]);
    rtos_z80_out(kPortTimerCmpBase + 3u, bytes[3]);
    rtos_z80_out(kPortTimerCmpBase + 4u, bytes[4]);
    rtos_z80_out(kPortTimerCmpBase + 5u, bytes[5]);
    rtos_z80_out(kPortTimerCmpBase + 6u, bytes[6]);
    rtos_z80_out(kPortTimerCmpBase + 7u, bytes[7]);
}

/// Maximum single tickless idle span in timer cycles.
constexpr uint64_t max_tickless_cycles() { return 0x7fffffffULL; }
#else
/// Atomically latch and read the low 32 bits of the virtual board timer.
inline uint32_t time_now() {
    rtos_z80_out(kPortTimerLatch, 0u);
    uint32_t value = 0u;
    auto* bytes = reinterpret_cast<uint8_t*>(&value);
    bytes[0] = rtos_z80_in(kPortTimerNowBase + 0u);
    bytes[1] = rtos_z80_in(kPortTimerNowBase + 1u);
    bytes[2] = rtos_z80_in(kPortTimerNowBase + 2u);
    bytes[3] = rtos_z80_in(kPortTimerNowBase + 3u);
#if defined(RTOS_Z80_STRESS_WITNESS) && RTOS_Z80_STRESS_WITNESS
    rtos_z80_stress_counter(uint64_t(value));
#endif
    return value;
}

/// Project wrap-safe 32-bit deadline onto the latched high 32-bit epoch.
inline void arm(uint32_t deadline) {
    rtos_z80_out(kPortTimerLatch, 0u);
    uint32_t lo = 0u, hi = 0u;
    auto* lo_bytes = reinterpret_cast<uint8_t*>(&lo);
    auto* hi_bytes = reinterpret_cast<uint8_t*>(&hi);
    lo_bytes[0] = rtos_z80_in(kPortTimerNowBase + 0u);
    lo_bytes[1] = rtos_z80_in(kPortTimerNowBase + 1u);
    lo_bytes[2] = rtos_z80_in(kPortTimerNowBase + 2u);
    lo_bytes[3] = rtos_z80_in(kPortTimerNowBase + 3u);
    hi_bytes[0] = rtos_z80_in(kPortTimerNowBase + 4u);
    hi_bytes[1] = rtos_z80_in(kPortTimerNowBase + 5u);
    hi_bytes[2] = rtos_z80_in(kPortTimerNowBase + 6u);
    hi_bytes[3] = rtos_z80_in(kPortTimerNowBase + 7u);
    const int32_t delta = static_cast<int32_t>(deadline - lo);
    if (delta > 0 && deadline < lo) ++hi;
    else if (delta < 0 && deadline > lo) --hi;
    const auto* d_bytes = reinterpret_cast<const uint8_t*>(&deadline);
    const auto* h_bytes = reinterpret_cast<const uint8_t*>(&hi);
    rtos_z80_out(kPortTimerCmpBase + 0u, d_bytes[0]);
    rtos_z80_out(kPortTimerCmpBase + 1u, d_bytes[1]);
    rtos_z80_out(kPortTimerCmpBase + 2u, d_bytes[2]);
    rtos_z80_out(kPortTimerCmpBase + 3u, d_bytes[3]);
    rtos_z80_out(kPortTimerCmpBase + 4u, h_bytes[0]);
    rtos_z80_out(kPortTimerCmpBase + 5u, h_bytes[1]);
    rtos_z80_out(kPortTimerCmpBase + 6u, h_bytes[2]);
    rtos_z80_out(kPortTimerCmpBase + 7u, h_bytes[3]);
}

constexpr uint32_t max_tickless_cycles() { return 0x7fffffffu; }
#endif

/// Construct context.S's 24-byte (12-word) Z80 frame at the top of stack storage.
/// Slot 0 holds saved_iff = 1 (enable interrupts on first RETI); slot 11 holds entry PC.
inline uint32_t* initialize_context(void* stack, size_t bytes, void (*entry)()) {
    auto* frame = reinterpret_cast<uint16_t*>(static_cast<char*>(stack) + bytes) - 12;
    for (unsigned i = 0; i < 12u; ++i) frame[i] = 0u;
    frame[0] = 1u;
    frame[11] = reinterpret_cast<uintptr_t>(entry);
    return reinterpret_cast<uint32_t*>(frame);
}
constexpr size_t saved_frame_words() { return 6u; }
inline uintptr_t frame_return_address(const uint32_t* frame) {
    return static_cast<uintptr_t>(reinterpret_cast<const uint16_t*>(frame)[11]);
}

/// Configure IM 1 and clear all virtual board interrupt enables and pending flags.
inline void install_vector() {
    asm volatile("im 1" ::: "memory");
    rtos_z80_out(kPortIrqCtrl, 0u);
    rtos_z80_out(kPortExtIrqEnable, 0u);
    rtos_z80_out(kPortExtIrqAck, 0xFFu);
}

/// Enable virtual board timer IRQ (bit 0 of IRQ_CTRL).
inline void enable_timer() {
    rtos_z80_out(kPortIrqCtrl, static_cast<uint8_t>(rtos_z80_in(kPortIrqCtrl) | 0x01u));
}

/// Enable virtual board external IRQ line 0 (bit 1 of IRQ_CTRL, bit 0 of EXT_IRQ_ENABLE).
inline void enable_external_irq() {
    rtos_z80_out(kPortExtIrqEnable, static_cast<uint8_t>(rtos_z80_in(kPortExtIrqEnable) | 0x01u));
    rtos_z80_out(kPortIrqCtrl, static_cast<uint8_t>(rtos_z80_in(kPortIrqCtrl) | 0x02u));
}

inline void configure_protection(uintptr_t, size_t) {}

/// Enter scheduler synchronously via RST 0x30 with interrupts masked.
/// Restores caller's interrupt enable state upon resumption.
inline void reschedule() {
    const InterruptState saved = mask_interrupts();
    asm volatile("rst 0x30" ::: "memory");
    restore_interrupts(saved);
}

inline bool is_yield(uint32_t cause) { return cause == 11u; }
inline bool is_tick(uint32_t cause) { return cause == 15u; }
inline bool is_external_irq(uint32_t cause) { return cause >= 16u; }
inline void resume_after_yield(uint32_t*) {} // RST 0x30 already pushed the following PC.

} // namespace rtos::port
