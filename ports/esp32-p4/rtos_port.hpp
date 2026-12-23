#pragma once
/** @file
 * @brief Espressif ESP32-P4 (dual 400 MHz RV32IMAC, CLIC, 16 MHz SYSTIMER) NexRT port.
 */
#include "rtos.hpp"
#include "esp32p4_regs.hpp"
#include <stddef.h>
#include <stdint.h>

extern "C" void rtos_vector();
extern "C" char _stack_top[];
extern "C" char _stack1_top[];

namespace rtos::port {

using InterruptState = uint32_t;

inline unsigned cpu_id() {
#if RTOS_CPU_COUNT > 1
    unsigned hart = 0u;
    asm volatile("csrr %0, mhartid" : "=r"(hart));
    return hart & 1u;
#else
    return 0u;
#endif
}

inline InterruptState mask_interrupts() {
    InterruptState prev = 0u;
    asm volatile("csrrci %0, mstatus, 8" : "=r"(prev) :: "memory");
    return prev;
}

inline void restore_interrupts(InterruptState previous) {
    if ((previous & 8u) != 0u) asm volatile("csrsi mstatus, 8" ::: "memory");
}

inline void idle() { asm volatile("wfi" ::: "memory"); }
[[noreturn]] inline void halt() {
    (void)mask_interrupts();
    for (;;) asm volatile("wfi" ::: "memory");
}

/// Read 52-bit SYSTIMER UNIT0 counter (16 MHz).
#if RTOS_TIMER_64
inline uint64_t time_now() {
    esp32p4::reg32(esp32p4::kSystimerUnit0Op) = esp32p4::kSystimerUnit0Upd;
    for (unsigned i = 0; i < 64u; ++i) {
        if ((esp32p4::reg32(esp32p4::kSystimerUnit0Op) & esp32p4::kSystimerUnit0Valid) != 0u) break;
    }
    const uint32_t hi = esp32p4::reg32(esp32p4::kSystimerUnit0ValHi) & 0x000FFFFFu;
    const uint32_t lo = esp32p4::reg32(esp32p4::kSystimerUnit0ValLo);
    return (uint64_t(hi) << 32) | uint64_t(lo);
}

constexpr uint64_t max_tickless_cycles() { return 0x7FFFFFFFULL; }

inline void arm(uint64_t deadline) {
    const unsigned cpu = cpu_id();
    const uint32_t bit = 1u << cpu;
    esp32p4::reg32(esp32p4::kSystimerIntClr) = bit;
    const uint64_t hi = (deadline >> 32) & 0x000FFFFFULL;
    const uint32_t lo = static_cast<uint32_t>(deadline & 0xFFFFFFFFULL);
    if (cpu == 0u) {
        esp32p4::reg32(esp32p4::kSystimerTarget0Conf) = 0u; // One-shot target mode (UNIT0).
        esp32p4::reg32(esp32p4::kSystimerTarget0Hi) = static_cast<uint32_t>(hi);
        esp32p4::reg32(esp32p4::kSystimerTarget0Lo) = lo;
        esp32p4::reg32(esp32p4::kSystimerComp0Load) = 1u;
    } else {
        esp32p4::reg32(esp32p4::kSystimerTarget1Conf) = 0u;
        esp32p4::reg32(esp32p4::kSystimerTarget1Hi) = static_cast<uint32_t>(hi);
        esp32p4::reg32(esp32p4::kSystimerTarget1Lo) = lo;
        esp32p4::reg32(esp32p4::kSystimerComp1Load) = 1u;
    }
    esp32p4::reg32(esp32p4::kSystimerIntEna) |= bit;
}
#else
inline uint32_t time_now() {
    esp32p4::reg32(esp32p4::kSystimerUnit0Op) = esp32p4::kSystimerUnit0Upd;
    for (unsigned i = 0; i < 64u; ++i) {
        if ((esp32p4::reg32(esp32p4::kSystimerUnit0Op) & esp32p4::kSystimerUnit0Valid) != 0u) break;
    }
    return esp32p4::reg32(esp32p4::kSystimerUnit0ValLo);
}

constexpr uint32_t max_tickless_cycles() { return 0x7FFFFFFFu; }

inline void arm(uint32_t deadline) {
    const unsigned cpu = cpu_id();
    const uint32_t bit = 1u << cpu;
    esp32p4::reg32(esp32p4::kSystimerIntClr) = bit;
    esp32p4::reg32(esp32p4::kSystimerUnit0Op) = esp32p4::kSystimerUnit0Upd;
    for (unsigned i = 0; i < 64u; ++i) {
        if ((esp32p4::reg32(esp32p4::kSystimerUnit0Op) & esp32p4::kSystimerUnit0Valid) != 0u) break;
    }
    const uint32_t hi = esp32p4::reg32(esp32p4::kSystimerUnit0ValHi) & 0x000FFFFFu;
    const uint32_t lo = esp32p4::reg32(esp32p4::kSystimerUnit0ValLo);
    const int32_t delta = static_cast<int32_t>(deadline - lo);
    uint32_t cmp_hi = hi;
    if (delta > 0 && deadline < lo) cmp_hi = (cmp_hi + 1u) & 0x000FFFFFu;
    else if (delta < 0 && deadline > lo) cmp_hi = (cmp_hi - 1u) & 0x000FFFFFu;
    if (cpu == 0u) {
        esp32p4::reg32(esp32p4::kSystimerTarget0Conf) = 0u;
        esp32p4::reg32(esp32p4::kSystimerTarget0Hi) = cmp_hi;
        esp32p4::reg32(esp32p4::kSystimerTarget0Lo) = deadline;
        esp32p4::reg32(esp32p4::kSystimerComp0Load) = 1u;
    } else {
        esp32p4::reg32(esp32p4::kSystimerTarget1Conf) = 0u;
        esp32p4::reg32(esp32p4::kSystimerTarget1Hi) = cmp_hi;
        esp32p4::reg32(esp32p4::kSystimerTarget1Lo) = deadline;
        esp32p4::reg32(esp32p4::kSystimerComp1Load) = 1u;
    }
    esp32p4::reg32(esp32p4::kSystimerIntEna) |= bit;
}
#endif

inline uint32_t* initialize_context(void* stack, size_t bytes, void (*entry)()) {
    const uintptr_t top = (reinterpret_cast<uintptr_t>(stack) + bytes) & ~uintptr_t(15u);
    auto* frame = reinterpret_cast<uint32_t*>(top) - 36;
    for (unsigned i = 0; i < 36u; ++i) frame[i] = 0u;
    frame[2] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(frame + 36));
    asm volatile("mv %0, gp" : "=r"(frame[3]));
    asm volatile("mv %0, tp" : "=r"(frame[4]));
    frame[32] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(entry));
    frame[33] = 0x1880u; // MPP=M, MPIE=1, MIE=0
    return frame;
}
constexpr size_t saved_frame_words() { return 36u; }
inline uintptr_t frame_return_address(const uint32_t* frame) {
    return static_cast<uintptr_t>(frame[32]);
}

inline void clic_enable_line(unsigned cpu, unsigned clic_id, uint8_t ctl) {
    esp32p4::reg8(esp32p4::clic_int_attr(cpu, clic_id)) = 0xC0u; // MODE=11 (M), TRIG=00 (level), SHV=0 (direct mtvec)
    esp32p4::reg8(esp32p4::clic_int_ctl(cpu, clic_id)) = ctl;
    esp32p4::reg8(esp32p4::clic_int_ie(cpu, clic_id)) = 1u;
}

inline void install_vector() {
    const unsigned cpu = cpu_id();
    const uintptr_t stack_top = reinterpret_cast<uintptr_t>((cpu == 0u) ? _stack_top : _stack1_top);
    asm volatile("csrw mscratch, %0" :: "r"(stack_top) : "memory");
    asm volatile("csrw mtvec, %0" :: "r"(reinterpret_cast<uintptr_t>(&rtos_vector) | 3u) : "memory");
    asm volatile("csrw 0x347, zero" ::: "memory"); // Clear mintthresh so enabled CLIC lines fire.

    const uintptr_t intr_base = (cpu == 0u) ? esp32p4::kIntrCore0Base : esp32p4::kIntrCore1Base;
    const uintptr_t timer_map = (cpu == 0u) ? esp32p4::kIntrMapSystimer0Off : esp32p4::kIntrMapSystimer1Off;
    esp32p4::reg32(intr_base + timer_map) = esp32p4::kMatrixTimerLine;
    clic_enable_line(cpu, esp32p4::kClicTimerId, 0xC0u);
#if RTOS_SMP
    const uintptr_t ipi_map = (cpu == 0u) ? esp32p4::kIntrMapFromCpu0Off : esp32p4::kIntrMapFromCpu1Off;
    esp32p4::reg32(intr_base + ipi_map) = esp32p4::kMatrixIpiLine;
    clic_enable_line(cpu, esp32p4::kClicIpiId, 0xC0u);
#endif
    asm volatile("fence iorw, iorw" ::: "memory");
}

inline void enable_timer() {
    const unsigned cpu = cpu_id();
    esp32p4::reg32(esp32p4::kSystimerIntEna) |= (1u << cpu);
}

inline void enable_external_irq() {
    esp32p4::reg32(esp32p4::kIntrCore0Base + esp32p4::kIntrMapUart0Off) = esp32p4::kMatrixUart0Line;
    clic_enable_line(0u, esp32p4::kClicUart0Id, 0xA0u);
    asm volatile("fence iorw, iorw" ::: "memory");
}

#if RTOS_SMP
inline void send_ipi(unsigned target_cpu) {
    asm volatile("fence rw, rw" ::: "memory");
    const uintptr_t reg = (target_cpu == 0u) ? esp32p4::kHpSysFromCpu0 : esp32p4::kHpSysFromCpu1;
    esp32p4::reg32(reg) = 1u;
}
inline bool is_ipi(uint32_t cause) {
    return (cause & 0x80000000u) != 0u && (cause & 0xFFFu) == esp32p4::kClicIpiId;
}
inline void ack_ipi() {
    const uintptr_t reg = (cpu_id() == 0u) ? esp32p4::kHpSysFromCpu0 : esp32p4::kHpSysFromCpu1;
    esp32p4::reg32(reg) = 0u;
    asm volatile("fence rw, rw" ::: "memory");
}
#endif

inline void configure_protection(uintptr_t, size_t) {}
inline void reschedule() { asm volatile("ecall" ::: "memory"); }
inline bool is_yield(uint32_t cause) { return cause == 11u; }
inline bool is_tick(uint32_t cause) {
    return (cause & 0x80000000u) != 0u && (cause & 0xFFFu) == esp32p4::kClicTimerId;
}
inline bool is_external_irq(uint32_t cause) {
    if ((cause & 0x80000000u) == 0u) return false;
    const unsigned id = cause & 0xFFFu;
#if RTOS_SMP
    return id >= esp32p4::kClicExtOffset && id != esp32p4::kClicTimerId && id != esp32p4::kClicIpiId;
#else
    return id >= esp32p4::kClicExtOffset && id != esp32p4::kClicTimerId;
#endif
}
inline void resume_after_yield(uint32_t* frame) { frame[32] += 4u; }

} // namespace rtos::port
