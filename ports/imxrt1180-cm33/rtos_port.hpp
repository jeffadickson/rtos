#pragma once
/** @file
 * @brief NXP i.MX RT1180 Cortex-M33 (300 MHz) NexRT port interface.
 */
#include "rtos.hpp"
#include "imxrt1180_regs.hpp"
#include <stddef.h>
#include <stdint.h>

extern "C" uint32_t arm_vectors[];

namespace rtos::port {

using InterruptState = uint32_t;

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
    static uint32_t last_lo = 0u;
    static uint64_t hi = 0u;
    const uint32_t now = imxrt1180::reg32(imxrt1180::kGpt1Cnt);
    if (now < last_lo) hi += (1ULL << 32);
    last_lo = now;
    return hi | now;
}
constexpr uint64_t max_tickless_cycles() { return 0x7FFFFFFFULL; }

inline void arm(uint64_t deadline) {
    const uint64_t now = time_now();
    const uint64_t delta_gpt = (deadline > now) ? (deadline - now) : 1u;
    uint64_t reload = (delta_gpt * (imxrt1180::kCoreClockHz / 1'000'000u)) / (imxrt1180::kGpt1Hz / 1'000'000u);
    if (reload == 0u) reload = 1u;
    if (reload > 0x00FFFFFFu) reload = 0x00FFFFFFu;
    imxrt1180::reg32(imxrt1180::kSysTickRvr) = static_cast<uint32_t>(reload - 1u);
    imxrt1180::reg32(imxrt1180::kSysTickCvr) = 0u;
}
#else
inline uint32_t time_now() { return imxrt1180::reg32(imxrt1180::kGpt1Cnt); }
constexpr uint32_t max_tickless_cycles() { return 0x7FFFFFFFu; }

inline void arm(uint32_t deadline) {
    const uint32_t now = time_now();
    const int32_t diff = static_cast<int32_t>(deadline - now);
    const uint32_t delta_gpt = (diff > 0) ? static_cast<uint32_t>(diff) : 1u;
    constexpr uint32_t kNum = imxrt1180::kCoreClockHz / 1'000'000u;
    constexpr uint32_t kDen = imxrt1180::kGpt1Hz / 1'000'000u;
    uint32_t reload = (delta_gpt > (0x00FFFFFFu / kNum) * kDen) ? 0x00FFFFFFu : ((delta_gpt * kNum) / kDen);
    if (reload == 0u) reload = 1u;
    imxrt1180::reg32(imxrt1180::kSysTickRvr) = reload - 1u;
    imxrt1180::reg32(imxrt1180::kSysTickCvr) = 0u;
}
#endif

inline uint32_t* initialize_context(void* stack, size_t bytes, void (*entry)()) {
    const uintptr_t top = (reinterpret_cast<uintptr_t>(stack) + bytes) & ~uintptr_t(7u);
    auto* frame = reinterpret_cast<uint32_t*>(top - 72u);
    for (unsigned i = 0; i < 18u; ++i) frame[i] = 0u;
    frame[1] = 0xFFFFFFFDu;
    frame[16] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(entry));
    frame[17] = 0x01000000u;
    return frame;
}
constexpr size_t saved_frame_words() { return 18u; }
inline uintptr_t frame_return_address(const uint32_t* frame) {
    return static_cast<uintptr_t>(frame[16]);
}

inline void install_vector() {
    imxrt1180::reg32(imxrt1180::kScbCcr) |= 0x200u;
    imxrt1180::reg32(imxrt1180::kScbVtor) = reinterpret_cast<uintptr_t>(arm_vectors);
    imxrt1180::reg32(imxrt1180::kScbAircr) = 0x05FA0500u;
    imxrt1180::reg8(imxrt1180::kScbShpr2 + 3u) = 0x00u;
    imxrt1180::reg8(imxrt1180::kScbShpr3 + 3u) = 0x80u;
    asm volatile("dsb\nisb" ::: "memory");
}

inline void enable_timer() { imxrt1180::reg32(imxrt1180::kSysTickCsr) = 0x07u; }
inline void enable_external_irq() {}
inline void configure_protection(uintptr_t, size_t) {}
inline void reschedule() { asm volatile("svc 0" ::: "memory"); }
inline bool is_yield(uint32_t cause) { return cause == 11u; }
inline bool is_tick(uint32_t cause) { return cause == 15u; }
inline bool is_external_irq(uint32_t cause) { return cause >= 16u; }
inline void resume_after_yield(uint32_t*) {}

} // namespace rtos::port
