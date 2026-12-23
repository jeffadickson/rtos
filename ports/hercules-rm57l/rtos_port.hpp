#pragma once
/** @file
 * @brief TI Hercules RM57L843 (dual-core lockstep Cortex-R5F, 1 logical CPU) NexRT port.
 *
 * Uses RTI Counter 0 (1 MHz FRC0) + Compare 0 for monotonic timing and tickless
 * compare scheduling, VIM channel 2 for ticks, and optional Cortex-R5F CP15
 * PMSAv7 MPU Region 15 for a 32-byte read-only XN stack guard.
 */
#include "rtos.hpp"
#include "rm57l_regs.hpp"
#include <stddef.h>
#include <stdint.h>

namespace rtos::port {

using InterruptState = uint32_t;

inline InterruptState mask_interrupts() {
    uint32_t cpsr = 0u;
    asm volatile("mrs %0, cpsr\ncpsid i\ndsb\nisb" : "=r"(cpsr) :: "memory");
    return cpsr;
}

inline void restore_interrupts(InterruptState previous) {
    asm volatile("msr cpsr_c, %0\ndsb\nisb" :: "r"(previous) : "memory");
}

inline void idle() { asm volatile("wfi" ::: "memory"); }
[[noreturn]] inline void halt() {
    asm volatile("cpsid if" ::: "memory");
    for (;;) asm volatile("wfi" ::: "memory");
}

#if RTOS_TIMER_64
/// Read 32-bit RTI FRC0 (1 MHz) extended to 64 bits across wraparound.
inline uint64_t time_now() {
    static uint32_t last_lo = 0u;
    static uint64_t hi = 0u;
    const uint32_t now = rm57l::reg32(rm57l::kRtiFrc0);
    if (now < last_lo) hi += (1ULL << 32);
    last_lo = now;
    return hi | uint64_t(now);
}

constexpr uint64_t max_tickless_cycles() { return 0x7FFFFFFFULL; }

inline void arm(uint64_t deadline) {
    rm57l::reg32(rm57l::kRtiIntFlag) = rm57l::kRtiIntCmp0;
    const uint64_t now = time_now();
    uint64_t delta = (deadline > now) ? (deadline - now) : 1u;
    if (delta > 0x7FFFFFFFULL) delta = 0x7FFFFFFFULL;
    const uint32_t frc = rm57l::reg32(rm57l::kRtiFrc0);
    rm57l::reg32(rm57l::kRtiComp0) = frc + static_cast<uint32_t>(delta);
    rm57l::reg32(rm57l::kRtiUdcp0) = 0x7FFFFFFFu;
    rm57l::reg32(rm57l::kRtiSetIntEna) = rm57l::kRtiIntCmp0;
}
#else
/// Read 32-bit RTI FRC0 (1 MHz) directly without 64-bit software extension.
inline uint32_t time_now() { return rm57l::reg32(rm57l::kRtiFrc0); }

constexpr uint32_t max_tickless_cycles() { return 0x7FFFFFFFu; }

inline void arm(uint32_t deadline) {
    rm57l::reg32(rm57l::kRtiIntFlag) = rm57l::kRtiIntCmp0;
    const uint32_t frc = rm57l::reg32(rm57l::kRtiFrc0);
    const int32_t diff = static_cast<int32_t>(deadline - frc);
    const uint32_t delta = (diff > 0) ? static_cast<uint32_t>(diff) : 1u;
    rm57l::reg32(rm57l::kRtiComp0) = frc + delta;
    rm57l::reg32(rm57l::kRtiUdcp0) = 0x7FFFFFFFu;
    rm57l::reg32(rm57l::kRtiSetIntEna) = rm57l::kRtiIntCmp0;
}
#endif

inline uint32_t* initialize_context(void* stack, size_t bytes, void (*entry)()) {
    const uintptr_t top = (reinterpret_cast<uintptr_t>(stack) + bytes) & ~uintptr_t(7u);
    auto* frame = reinterpret_cast<uint32_t*>(top - 64u);
    for (unsigned i = 0; i < 16u; ++i) frame[i] = 0u;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(entry);
    frame[14] = static_cast<uint32_t>(addr & ~uintptr_t(1u));
    frame[15] = (addr & 1u) ? 0x7Fu : 0x5Fu; // SYS mode, FIQ masked, IRQ live
    return frame;
}
constexpr size_t saved_frame_words() { return 16u; }
inline uintptr_t frame_return_address(const uint32_t* frame) {
    return static_cast<uintptr_t>(frame[14]);
}

inline void install_vector() {
    rm57l::reg32(rm57l::vim_req_mask_set(rm57l::kVimRtiCmp0)) = 1u << (rm57l::kVimRtiCmp0 & 31u);
    asm volatile("dsb\nisb" ::: "memory");
}

inline void enable_timer() {
    rm57l::reg32(rm57l::kRtiSetIntEna) = rm57l::kRtiIntCmp0;
}

inline void enable_external_irq() {
    rm57l::reg32(rm57l::vim_req_mask_set(rm57l::kVimSci1High)) = 1u << (rm57l::kVimSci1High & 31u);
    asm volatile("dsb\nisb" ::: "memory");
}

/// Optional Cortex-R5F CP15 PMSAv7 MPU Region 15 read-only XN 32-byte stack guard.
inline void configure_protection(uintptr_t stack_begin, size_t stack_bytes) {
#if RTOS_HW_PROTECT
    const uintptr_t guard_base = (stack_begin + 31u) & ~uintptr_t(31u);
    if (guard_base + 32u > stack_begin + stack_bytes) return;
    const uint32_t rgnr = 15u;
    const uint32_t drbar = static_cast<uint32_t>(guard_base);
    const uint32_t dracr = 0x150Bu; // XN=1, AP=101 (Priv RO, Unpriv NA), Normal WB
    const uint32_t drsr = (4u << 1) | 1u; // 2^(4+1) = 32 bytes, ENABLE=1
    uint32_t sctlr = 0u;
    asm volatile("dsb\n"
                 "mcr p15, 0, %1, c6, c2, 0\n" // RGNR
                 "mcr p15, 0, %2, c6, c1, 0\n" // DRBAR
                 "mcr p15, 0, %3, c6, c1, 4\n" // DRACR
                 "mcr p15, 0, %4, c6, c1, 2\n" // DRSR
                 "mrc p15, 0, %0, c1, c0, 0\n" // SCTLR
                 "orr %0, %0, %5\n"
                 "mcr p15, 0, %0, c1, c0, 0\n"
                 "dsb\nisb"
                 : "=r"(sctlr)
                 : "r"(rgnr), "r"(drbar), "r"(dracr), "r"(drsr), "r"((1u << 17) | 1u) // BR | M
                 : "memory");
#else
    (void)stack_begin;
    (void)stack_bytes;
#endif
}

inline void reschedule() { asm volatile("svc #0" ::: "memory"); }
inline bool is_yield(uint32_t cause) { return cause == 11u; }
inline bool is_tick(uint32_t cause) { return cause == (0x80000000u | rm57l::kVimRtiCmp0); }
inline bool is_external_irq(uint32_t cause) {
    return (cause & 0x80000000u) != 0u && !is_tick(cause);
}
inline void resume_after_yield(uint32_t*) {}

} // namespace rtos::port
