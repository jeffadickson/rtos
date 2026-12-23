#pragma once
/** @file
 * @brief NXP FRDM-MCXN947 (dual Cortex-M33 @ 150 MHz) NexRT port interface.
 */
#include "rtos.hpp"
#include "mcxn947_regs.hpp"
#include <stddef.h>
#include <stdint.h>

extern "C" uint32_t arm_vectors[];

namespace rtos::port {

using InterruptState = uint32_t;

inline unsigned cpu_id() {
#if RTOS_CPU_COUNT > 1
    return (mcxn947::reg32(mcxn947::kScbVtor) != reinterpret_cast<uintptr_t>(arm_vectors)) ? 1u : 0u;
#else
    return 0u;
#endif
}

inline InterruptState mask_interrupts() {
    uint32_t prev = 0u;
    asm volatile("mrs %0, basepri\nmovs r1, #0x80\nmsr basepri_max, r1\ndsb\nisb" : "=r"(prev) :: "r1", "memory");
    return prev;
}

inline void restore_interrupts(InterruptState previous) {
    asm volatile("msr basepri, %0\ndsb\nisb" :: "r"(previous) : "memory");
}

inline void idle() { asm volatile("wfi" ::: "memory"); }
[[noreturn]] inline void halt() {
    asm volatile("cpsid i" ::: "memory");
    for (;;) asm volatile("wfi" ::: "memory");
}

#if RTOS_TIMER_64
inline uint64_t time_now() {
    uint32_t hi1 = 0u, lo = 0u, hi2 = 0u;
    do {
        hi1 = mcxn947::reg32(mcxn947::kOstimerEvHi);
        lo  = mcxn947::reg32(mcxn947::kOstimerEvLo);
        hi2 = mcxn947::reg32(mcxn947::kOstimerEvHi);
    } while (hi1 != hi2);
    return mcxn947::gray_to_bin64((uint64_t(hi1 & 0x3FFu) << 32) | uint64_t(lo));
}

constexpr uint64_t max_tickless_cycles() { return 0x7FFFFFFFULL; }

inline void arm(uint64_t deadline) {
    const uint64_t now = time_now();
    const uint64_t delta_us = (deadline > now) ? (deadline - now) : 1u;
    uint64_t reload = delta_us * (mcxn947::kCoreClockHz / mcxn947::kOstimerHz);
    if (reload == 0u) reload = 1u;
    if (reload > 0x00FFFFFFu) reload = 0x00FFFFFFu;
    mcxn947::reg32(mcxn947::kSysTickRvr) = static_cast<uint32_t>(reload - 1u);
    mcxn947::reg32(mcxn947::kSysTickCvr) = 0u;
}
#else
inline uint32_t time_now() {
    uint32_t hi1 = 0u, lo = 0u, hi2 = 0u;
    do {
        hi1 = mcxn947::reg32(mcxn947::kOstimerEvHi);
        lo  = mcxn947::reg32(mcxn947::kOstimerEvLo);
        hi2 = mcxn947::reg32(mcxn947::kOstimerEvHi);
    } while (hi1 != hi2);
    return static_cast<uint32_t>(mcxn947::gray_to_bin64((uint64_t(hi1 & 0x3FFu) << 32) | uint64_t(lo)));
}

constexpr uint32_t max_tickless_cycles() { return 0x7FFFFFFFu; }

inline void arm(uint32_t deadline) {
    const uint32_t now = time_now();
    const int32_t diff = static_cast<int32_t>(deadline - now);
    const uint32_t delta_us = (diff > 0) ? static_cast<uint32_t>(diff) : 1u;
    constexpr uint32_t kScale = mcxn947::kCoreClockHz / mcxn947::kOstimerHz;
    uint32_t reload = (delta_us > (0x00FFFFFFu / kScale)) ? 0x00FFFFFFu : (delta_us * kScale);
    if (reload == 0u) reload = 1u;
    mcxn947::reg32(mcxn947::kSysTickRvr) = reload - 1u;
    mcxn947::reg32(mcxn947::kSysTickCvr) = 0u;
}
#endif

inline uint32_t* initialize_context(void* stack, size_t bytes, void (*entry)()) {
    const uintptr_t top = (reinterpret_cast<uintptr_t>(stack) + bytes) & ~uintptr_t(7u);
    auto* frame = reinterpret_cast<uint32_t*>(top - 72u);
    for (unsigned i = 0; i < 18u; ++i) frame[i] = 0u;
    frame[0] = 0u;          // BASEPRI
    frame[1] = 0xFFFFFFFDu; // EXC_RETURN: Thread mode, PSP
    frame[16] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(entry));
    frame[17] = 0x01000000u; // xPSR Thumb bit
    return frame;
}
constexpr size_t saved_frame_words() { return 18u; }
inline uintptr_t frame_return_address(const uint32_t* frame) {
    return static_cast<uintptr_t>(frame[16]);
}

inline void install_vector() {
    mcxn947::reg32(mcxn947::kScbCcr) |= 0x200u;
    mcxn947::reg32(mcxn947::kScbAircr) = 0x05FA0500u;
    mcxn947::reg8(mcxn947::kScbShpr2 + 3u) = 0x00u; // SVC prio 0
    mcxn947::reg8(mcxn947::kScbShpr3 + 3u) = 0x80u; // SysTick prio 0x80
#if RTOS_SMP
    mcxn947::reg8(mcxn947::kNvicIprBase + mcxn947::kIrqMailbox) = 0x80u;
    mcxn947::reg32(mcxn947::kNvicIser0 + (mcxn947::kIrqMailbox / 32u) * 4u) =
        1u << (mcxn947::kIrqMailbox % 32u);
#endif
    asm volatile("dsb\nisb" ::: "memory");
}

inline void enable_timer() {
    mcxn947::reg32(mcxn947::kSysTickCsr) = 0x07u; // ENABLE | TICKINT | CLKSOURCE
}

inline void enable_external_irq() {}

#if RTOS_SMP
inline void send_ipi(unsigned target_cpu) {
    asm volatile("dsb ishst" ::: "memory");
    const uintptr_t reg = (target_cpu == 0u) ? mcxn947::kMboxIrq0Set : mcxn947::kMboxIrq1Set;
    mcxn947::reg32(reg) = 1u;
}
inline bool is_ipi(uint32_t cause) { return cause == (16u + mcxn947::kIrqMailbox); }
inline void ack_ipi() {
    const uintptr_t reg = (cpu_id() == 0u) ? mcxn947::kMboxIrq0Clr : mcxn947::kMboxIrq1Clr;
    mcxn947::reg32(reg) = 1u;
    asm volatile("dsb" ::: "memory");
}
#endif

inline void configure_protection(uintptr_t, size_t) {}
inline void reschedule() { asm volatile("svc 0" ::: "memory"); }
inline bool is_yield(uint32_t cause) { return cause == 11u; }
inline bool is_tick(uint32_t cause) { return cause == 15u; }
inline bool is_external_irq(uint32_t cause) {
#if RTOS_SMP
    return cause >= 16u && !is_ipi(cause);
#else
    return cause >= 16u;
#endif
}
inline void resume_after_yield(uint32_t*) {}

} // namespace rtos::port
