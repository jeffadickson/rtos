#pragma once
/** @file
 * @brief TI Sitara AM243x (LP-AM243, dual Cortex-R5F @ 800 MHz) NexRT port interface.
 */
#include "rtos.hpp"
#include "am243x_regs.hpp"
#include <stddef.h>
#include <stdint.h>

namespace rtos::port {

using InterruptState = uint32_t;

inline unsigned cpu_id() {
#if RTOS_CPU_COUNT > 1
    uint32_t mpidr = 0u;
    asm volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(mpidr));
    return mpidr & 1u;
#else
    return 0u;
#endif
}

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

/// Read coherent 64-bit GTC0 monotonic counter (200 MHz).
#if RTOS_TIMER_64
inline uint64_t time_now() {
    uint32_t hi1 = 0u, lo = 0u, hi2 = 0u;
    do {
        hi1 = am243x::reg32(am243x::kGtcCntCvHi);
        lo  = am243x::reg32(am243x::kGtcCntCvLo);
        hi2 = am243x::reg32(am243x::kGtcCntCvHi);
    } while (hi1 != hi2);
    return (uint64_t(hi1) << 32) | uint64_t(lo);
}

constexpr uint64_t max_tickless_cycles() { return 0x7FFFFFFFULL; }

inline void arm(uint64_t deadline) {
    const unsigned cpu = cpu_id();
    const uintptr_t tbase = (cpu == 0u) ? am243x::kTimer0Base : am243x::kTimer1Base;
    am243x::reg32(tbase + am243x::kTimerIrqSts) = am243x::kTimerOvfBit;
    am243x::reg32(tbase + am243x::kTimerIrqEoi) = 0u;
    const uint64_t now = time_now();
    uint64_t span = (deadline > now) ? (deadline - now) : 200u;
    if (span > 0x7FFFFFFFULL) span = 0x7FFFFFFFULL;
    const uint32_t load = 0xFFFFFFFFu - static_cast<uint32_t>(span);
    am243x::reg32(tbase + am243x::kTimerTclr) = 0u;
    am243x::reg32(tbase + am243x::kTimerTldr) = load;
    am243x::reg32(tbase + am243x::kTimerTcrr) = load;
    am243x::reg32(tbase + am243x::kTimerTclr) = 0x01u; // ST = 1 (one-shot)
}
#else
inline uint32_t time_now() { return am243x::reg32(am243x::kGtcCntCvLo); }

constexpr uint32_t max_tickless_cycles() { return 0x7FFFFFFFu; }

inline void arm(uint32_t deadline) {
    const unsigned cpu = cpu_id();
    const uintptr_t tbase = (cpu == 0u) ? am243x::kTimer0Base : am243x::kTimer1Base;
    am243x::reg32(tbase + am243x::kTimerIrqSts) = am243x::kTimerOvfBit;
    am243x::reg32(tbase + am243x::kTimerIrqEoi) = 0u;
    const uint32_t now = time_now();
    const int32_t diff = static_cast<int32_t>(deadline - now);
    const uint32_t span = (diff > 0) ? static_cast<uint32_t>(diff) : 200u;
    const uint32_t load = 0xFFFFFFFFu - span;
    am243x::reg32(tbase + am243x::kTimerTclr) = 0u;
    am243x::reg32(tbase + am243x::kTimerTldr) = load;
    am243x::reg32(tbase + am243x::kTimerTcrr) = load;
    am243x::reg32(tbase + am243x::kTimerTclr) = 0x01u;
}
#endif

inline uint32_t* initialize_context(void* stack, size_t bytes, void (*entry)()) {
    const uintptr_t top = (reinterpret_cast<uintptr_t>(stack) + bytes) & ~uintptr_t(7u);
    auto* frame = reinterpret_cast<uint32_t*>(top - 64u);
    for (unsigned i = 0; i < 16u; ++i) frame[i] = 0u;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(entry);
    frame[14] = static_cast<uint32_t>(addr & ~uintptr_t(1u));
    frame[15] = (addr & 1u) ? 0x7Fu : 0x5Fu; // SYS mode, FIQ masked, IRQ live, Thumb if bit 0 set
    return frame;
}
constexpr size_t saved_frame_words() { return 16u; }
inline uintptr_t frame_return_address(const uint32_t* frame) {
    return static_cast<uintptr_t>(frame[14]);
}

inline void install_vector() {
    const unsigned cpu = cpu_id();
    const unsigned timer_irq = (cpu == 0u) ? am243x::kIrqTimer0 : am243x::kIrqTimer1;
    am243x::reg32(am243x::vim_int_pri(timer_irq)) = 4u;
    am243x::reg32(am243x::vim_int_en(timer_irq)) = 1u << (timer_irq & 31u);
    const uintptr_t tbase = (cpu == 0u) ? am243x::kTimer0Base : am243x::kTimer1Base;
    am243x::reg32(tbase + am243x::kTimerIrqIntEna) = am243x::kTimerOvfBit;
#if RTOS_SMP
    const unsigned mbox_irq = (cpu == 0u) ? am243x::kIrqMailbox0 : am243x::kIrqMailbox1;
    am243x::reg32(am243x::vim_int_pri(mbox_irq)) = 4u;
    am243x::reg32(am243x::vim_int_en(mbox_irq)) = 1u << (mbox_irq & 31u);
#endif
    am243x::reg32(am243x::kVimIrqPriMask) = 0x0Fu;
    asm volatile("dsb\nisb" ::: "memory");
}

inline void enable_timer() {}
inline void enable_external_irq() {
    am243x::reg32(am243x::vim_int_pri(am243x::kIrqUart0)) = 6u;
    am243x::reg32(am243x::vim_int_en(am243x::kIrqUart0)) = 1u << (am243x::kIrqUart0 & 31u);
}

#if RTOS_SMP
inline void send_ipi(unsigned target_cpu) {
    asm volatile("dsb ishst" ::: "memory");
    const uintptr_t mbox = am243x::kMailbox0Base + (target_cpu * 0x10000u);
    am243x::reg32(mbox + am243x::kMboxMsgOff) = 1u;
}
inline bool is_ipi(uint32_t cause) {
    const unsigned mbox_irq = (cpu_id() == 0u) ? am243x::kIrqMailbox0 : am243x::kIrqMailbox1;
    return cause == (0x80000000u | mbox_irq);
}
inline void ack_ipi() {
    const uintptr_t mbox = am243x::kMailbox0Base + (cpu_id() * 0x10000u);
    const uint32_t msg = am243x::reg32(mbox + am243x::kMboxMsgOff);
    (void)msg;
    am243x::reg32(mbox + am243x::kMboxIrqClrOff) = 1u;
    asm volatile("dsb" ::: "memory");
}
#endif

inline void configure_protection(uintptr_t, size_t) {}
inline void reschedule() { asm volatile("svc #0" ::: "memory"); }
inline bool is_yield(uint32_t cause) { return cause == 11u; }
inline bool is_tick(uint32_t cause) {
    const unsigned timer_irq = (cpu_id() == 0u) ? am243x::kIrqTimer0 : am243x::kIrqTimer1;
    return cause == (0x80000000u | timer_irq);
}
inline bool is_external_irq(uint32_t cause) {
#if RTOS_SMP
    return (cause & 0x80000000u) != 0u && !is_tick(cause) && !is_ipi(cause);
#else
    return (cause & 0x80000000u) != 0u && !is_tick(cause);
#endif
}
inline void resume_after_yield(uint32_t*) {}

} // namespace rtos::port
