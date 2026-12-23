#pragma once
/** @file
 * @brief ESP32-S3 (dual Xtensa LX7) NexRT hardware port interface.
 *
 * Uses PRID bit 13 for core identity, RSIL/WSR PS (INTLEVEL=3) for critical
 * sections, 16 MHz 52-bit SYSTIMER UNIT0 (TARGET0 = Core 0, TARGET1 = Core 1)
 * for monotonic time and preemption ticks, FROM_CPU_INTR0/1 for SMP IPIs, and
 * syscall for synchronous yield.
 */
#include "rtos.hpp"
#include "esp32s3_regs.hpp"
#include <stddef.h>
#include <stdint.h>

extern "C" uint32_t _xt_vectors[];

namespace rtos::port {

using InterruptState = uint32_t;

inline unsigned cpu_id() {
#if RTOS_CPU_COUNT > 1
    uint32_t prid = 0u;
    asm volatile("rsr %0, prid" : "=r"(prid));
    return (prid >> 13) & 1u;
#else
    return 0u;
#endif
}

inline InterruptState mask_interrupts() {
    uint32_t prev = 0u;
    asm volatile("rsil %0, 3" : "=r"(prev) :: "memory");
    return prev;
}

inline void restore_interrupts(InterruptState previous) {
    asm volatile("wsr %0, ps\nrsync" :: "r"(previous) : "memory");
}

inline void idle() { asm volatile("waiti 0" ::: "memory"); }

[[noreturn]] inline void halt() {
    asm volatile("rsil a2, 7" ::: "a2", "memory");
    for (;;) asm volatile("waiti 7" ::: "memory");
}

/// Read coherent 52-bit 16 MHz SYSTIMER UNIT0 counter.
#if RTOS_TIMER_64
inline uint64_t time_now() {
    esp32s3::reg32(esp32s3::kSystimerUnit0Op) = esp32s3::kSystimerUnit0Upd;
    for (unsigned i = 0; i < 64u; ++i) {
        if ((esp32s3::reg32(esp32s3::kSystimerUnit0Op) & esp32s3::kSystimerUnit0Valid) != 0u) break;
    }
    const uint32_t hi = esp32s3::reg32(esp32s3::kSystimerUnit0ValHi) & 0x000FFFFFu;
    const uint32_t lo = esp32s3::reg32(esp32s3::kSystimerUnit0ValLo);
    return (uint64_t(hi) << 32) | uint64_t(lo);
}

constexpr uint64_t max_tickless_cycles() { return 0x3FFFFFFFULL; }

/// Program this core's SYSTIMER target comparator (TARGET0 on Core 0, TARGET1 on Core 1).
inline void arm(uint64_t deadline) {
    const unsigned cpu = cpu_id();
    const uint32_t bit = 1u << cpu;
    esp32s3::reg32(esp32s3::kSystimerIntClr) = bit;
    const uint64_t now = time_now();
    const uint64_t target = (deadline > now + 16u) ? deadline : (now + 16u);
    const uintptr_t hi_reg = (cpu == 0u) ? esp32s3::kSystimerTgt0Hi : esp32s3::kSystimerTgt1Hi;
    const uintptr_t lo_reg = (cpu == 0u) ? esp32s3::kSystimerTgt0Lo : esp32s3::kSystimerTgt1Lo;
    const uintptr_t ld_reg = (cpu == 0u) ? esp32s3::kSystimerComp0Load : esp32s3::kSystimerComp1Load;
    esp32s3::reg32(hi_reg) = static_cast<uint32_t>((target >> 32) & 0x000FFFFFu);
    esp32s3::reg32(lo_reg) = static_cast<uint32_t>(target);
    esp32s3::reg32(ld_reg) = 1u;
}
#else
inline uint32_t time_now() {
    esp32s3::reg32(esp32s3::kSystimerUnit0Op) = esp32s3::kSystimerUnit0Upd;
    for (unsigned i = 0; i < 64u; ++i) {
        if ((esp32s3::reg32(esp32s3::kSystimerUnit0Op) & esp32s3::kSystimerUnit0Valid) != 0u) break;
    }
    return esp32s3::reg32(esp32s3::kSystimerUnit0ValLo);
}

constexpr uint32_t max_tickless_cycles() { return 0x3FFFFFFFu; }

inline void arm(uint32_t deadline) {
    const unsigned cpu = cpu_id();
    const uint32_t bit = 1u << cpu;
    esp32s3::reg32(esp32s3::kSystimerIntClr) = bit;
    esp32s3::reg32(esp32s3::kSystimerUnit0Op) = esp32s3::kSystimerUnit0Upd;
    for (unsigned i = 0; i < 64u; ++i) {
        if ((esp32s3::reg32(esp32s3::kSystimerUnit0Op) & esp32s3::kSystimerUnit0Valid) != 0u) break;
    }
    const uint32_t hi = esp32s3::reg32(esp32s3::kSystimerUnit0ValHi) & 0x000FFFFFu;
    const uint32_t lo = esp32s3::reg32(esp32s3::kSystimerUnit0ValLo);
    const int32_t diff = static_cast<int32_t>(deadline - lo);
    const uint32_t target_lo = (diff > 16) ? deadline : (lo + 16u);
    uint32_t cmp_hi = hi;
    if (target_lo < lo) cmp_hi = (cmp_hi + 1u) & 0x000FFFFFu;
    const uintptr_t hi_reg = (cpu == 0u) ? esp32s3::kSystimerTgt0Hi : esp32s3::kSystimerTgt1Hi;
    const uintptr_t lo_reg = (cpu == 0u) ? esp32s3::kSystimerTgt0Lo : esp32s3::kSystimerTgt1Lo;
    const uintptr_t ld_reg = (cpu == 0u) ? esp32s3::kSystimerComp0Load : esp32s3::kSystimerComp1Load;
    esp32s3::reg32(hi_reg) = cmp_hi;
    esp32s3::reg32(lo_reg) = target_lo;
    esp32s3::reg32(ld_reg) = 1u;
}
#endif

/// Build initial 36-word (144-byte) Windowed ABI exception frame matching context.S.
inline uint32_t* initialize_context(void* stack, size_t bytes, void (*entry)()) {
    const uintptr_t top = (reinterpret_cast<uintptr_t>(stack) + bytes) & ~uintptr_t(15u);
    auto* frame = reinterpret_cast<uint32_t*>(top - 144u);
    for (unsigned i = 0; i < 36u; ++i) frame[i] = 0u;
    frame[0] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(entry));
    frame[1] = 0x00040020u; // PS: WOE=1, UM=1, CALLINC=0, EXCM=0, INTLEVEL=0
    frame[8] = 0u;          // a0 = return address
    frame[9] = static_cast<uint32_t>(top - 16u); // a1 = thread SP
    return frame;
}
constexpr size_t saved_frame_words() { return 36u; }
inline uintptr_t frame_return_address(const uint32_t* frame) {
    return static_cast<uintptr_t>(frame[0]);
}

inline void install_vector() {
    const unsigned cpu = cpu_id();
    asm volatile("wsr %0, vecbase\nrsync" :: "r"(_xt_vectors) : "memory");

    // Ensure SYSTIMER clock and UNIT0 + TARGET0/1 are enabled.
    esp32s3::reg32(esp32s3::kSystimerConf) |=
        esp32s3::kSystimerClkEn | esp32s3::kSystimerUnit0Work |
        esp32s3::kSystimerTgt0Work | esp32s3::kSystimerTgt1Work;
    const uintptr_t tconf = (cpu == 0u) ? esp32s3::kSystimerTgt0Conf : esp32s3::kSystimerTgt1Conf;
    esp32s3::reg32(tconf) = 0u; // target alarm mode using UNIT0
    esp32s3::reg32(esp32s3::kSystimerIntEna) |= (1u << cpu);

    const uintptr_t mbase = (cpu == 0u) ? esp32s3::kIntrCore0Base : esp32s3::kIntrCore1Base;
    // Route this core's SYSTIMER target to Level-1 line 0.
    esp32s3::reg32(mbase + ((cpu == 0u) ? esp32s3::kIntrSystimer0Off : esp32s3::kIntrSystimer1Off)) =
        esp32s3::kIrqLineTick;

    uint32_t ena = (1u << esp32s3::kIrqLineTick);
#if RTOS_SMP
    // Route FROM_CPU_INTR[cpu] to Level-1 line 1 for SMP reschedule IPIs.
    esp32s3::reg32(mbase + ((cpu == 0u) ? esp32s3::kIntrFromCpu0Off : esp32s3::kIntrFromCpu1Off)) =
        esp32s3::kIrqLineIpi;
    ena |= (1u << esp32s3::kIrqLineIpi);
#endif
    asm volatile("wsr %0, intenable\nrsync" :: "r"(ena) : "memory");
}

inline void enable_timer() {} // arm() enables alarm; intenable configured in install_vector().

inline void enable_external_irq() {
    const unsigned cpu = cpu_id();
    const uintptr_t mbase = (cpu == 0u) ? esp32s3::kIntrCore0Base : esp32s3::kIntrCore1Base;
    esp32s3::reg32(mbase + esp32s3::kIntrUart0MapOff) = esp32s3::kIrqLineUart0;
    uint32_t ena = 0u;
    asm volatile("rsr %0, intenable" : "=r"(ena));
    ena |= (1u << esp32s3::kIrqLineUart0);
    asm volatile("wsr %0, intenable\nrsync" :: "r"(ena) : "memory");
}

#if RTOS_SMP
inline void send_ipi(unsigned target_cpu) {
    asm volatile("memw" ::: "memory");
    const uintptr_t reg = (target_cpu == 0u) ? esp32s3::kSysFromCpu0 : esp32s3::kSysFromCpu1;
    esp32s3::reg32(reg) = 1u;
}
inline bool is_ipi(uint32_t cause) { return cause == (0x80000000u | esp32s3::kIrqLineIpi); }
inline void ack_ipi() {
    const unsigned cpu = cpu_id();
    const uintptr_t reg = (cpu == 0u) ? esp32s3::kSysFromCpu0 : esp32s3::kSysFromCpu1;
    esp32s3::reg32(reg) = 0u;
    asm volatile("memw" ::: "memory");
}
#endif

inline void configure_protection(uintptr_t, size_t) {}

inline void reschedule() { asm volatile("syscall" ::: "memory"); }
inline bool is_yield(uint32_t cause) { return cause == 1u; }
inline bool is_tick(uint32_t cause) { return cause == (0x80000000u | esp32s3::kIrqLineTick); }
inline bool is_external_irq(uint32_t cause) {
#if RTOS_SMP
    return (cause & 0x80000000u) != 0u && !is_tick(cause) && !is_ipi(cause);
#else
    return (cause & 0x80000000u) != 0u && !is_tick(cause);
#endif
}
inline void resume_after_yield(uint32_t*) {}

} // namespace rtos::port
