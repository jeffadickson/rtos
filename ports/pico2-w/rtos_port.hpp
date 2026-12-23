#pragma once
/** @file
 * @brief Raspberry Pi Pico 2 W (RP2350 Dual Cortex-M33) port for NexRT.
 *
 * Uses SIO->CPUID for core identity, TIMER0 (1 MHz 64-bit monotonic counter) with
 * ALARM0 (Core 0) / ALARM1 (Core 1) for preemption ticks, SIO doorbells for SMP
 * reschedule IPIs, RAM-resident SIO_IRQ_FIFO (priority 0x40) for Core 1 QSPI
 * flash lockout, and ARMv8-M PMSAv8 MPU for hardware stack guards and user tasks.
 */
#include "rtos.hpp"
#include "rp2350_regs.hpp"
#include <stddef.h>
#include <stdint.h>

extern "C" uint32_t arm_vectors[];

namespace rtos::port {

using InterruptState = uint32_t;

inline unsigned cpu_id() {
#if RTOS_CPU_COUNT > 1
    return rp2350::reg32(rp2350::kSioCpuid) & 1u;
#else
    return 0u;
#endif
}

/// Save BASEPRI and mask priority 0x80 and below (SVC=0 and SIO_IRQ_FIFO=0x40 stay live).
inline InterruptState mask_interrupts() {
    uint32_t previous;
    asm volatile("mrs %0, basepri\nmsr basepri_max, %1\ndsb\nisb"
                 : "=&r"(previous) : "r"(0x80u) : "memory");
    return previous;
}

/// Restore caller's BASEPRI mask exactly.
inline void restore_interrupts(InterruptState previous) {
    asm volatile("msr basepri, %0\ndsb\nisb" :: "r"(previous) : "memory");
}

inline void idle() { asm volatile("wfi" ::: "memory"); }

[[noreturn]] inline void halt() {
    asm volatile("cpsid i\ndsb\nisb" ::: "memory");
    for (;;) idle();
}

/// Coherent lock-free 64-bit read of RP2350 TIMER0 (1 MHz monotonic).
#if RTOS_TIMER_64
inline uint64_t time_now() {
    uint32_t hi, lo, hi2;
    do {
        hi = rp2350::reg32(rp2350::kTimer0RawH);
        lo = rp2350::reg32(rp2350::kTimer0RawL);
        hi2 = rp2350::reg32(rp2350::kTimer0RawH);
    } while (hi != hi2);
    return (uint64_t(hi) << 32) | uint64_t(lo);
}

/// Maximum single tickless sleep span in microseconds (~1073 seconds).
constexpr uint64_t max_tickless_cycles() { return 0x3FFFFFFFULL; }

/// Clear this core's TIMER0 alarm IRQ and program the next absolute microsecond deadline.
inline void arm(uint64_t deadline) {
    const unsigned cpu = cpu_id();
    const uint32_t bit = 1u << cpu;
    const uintptr_t alarm_reg = rp2350::kTimer0Alarm0 + cpu * 4u;
    // W1C any latched alarm interrupt before programming the new compare value.
    rp2350::reg32(rp2350::kTimer0Intr) = bit;
    const uint64_t now = time_now();
    const uint64_t target = (deadline > now + 2u) ? deadline : (now + 2u);
    const uint64_t capped = (target - now > max_tickless_cycles()) ? (now + max_tickless_cycles()) : target;
    rp2350::reg32(alarm_reg) = static_cast<uint32_t>(capped);
    asm volatile("dsb\nisb" ::: "memory");
    // Guard against a race where the counter passed target during the register write.
    const uint64_t check = time_now();
    if (capped <= check) {
        rp2350::reg32(alarm_reg) = static_cast<uint32_t>(check + 2u);
    }
}
#else
inline uint32_t time_now() { return rp2350::reg32(rp2350::kTimer0RawL); }

constexpr uint32_t max_tickless_cycles() { return 0x3FFFFFFFu; }

inline void arm(uint32_t deadline) {
    const unsigned cpu = cpu_id();
    const uint32_t bit = 1u << cpu;
    const uintptr_t alarm_reg = rp2350::kTimer0Alarm0 + cpu * 4u;
    rp2350::reg32(rp2350::kTimer0Intr) = bit;
    const uint32_t now = time_now();
    const int32_t diff = static_cast<int32_t>(deadline - now);
    uint32_t span = (diff > 2) ? static_cast<uint32_t>(diff) : 2u;
    if (span > max_tickless_cycles()) span = max_tickless_cycles();
    const uint32_t target = now + span;
    rp2350::reg32(alarm_reg) = target;
    asm volatile("dsb\nisb" ::: "memory");
    const uint32_t check = time_now();
    if (static_cast<int32_t>(target - check) <= 0) {
        rp2350::reg32(alarm_reg) = check + 2u;
    }
}
#endif

/// Initial integer exception frame: BASEPRI, EXC_RETURN, r4..r11, HW r0..r3/r12/lr/pc/xPSR.
inline uint32_t* initialize_context(void* stack, size_t bytes, void (*entry)()) {
    auto* frame = reinterpret_cast<uint32_t*>(static_cast<char*>(stack) + bytes) - 18;
    for (unsigned i = 0; i < 18; ++i) frame[i] = 0;
    frame[1] = 0xFFFFFFFDu; // Thread mode, PSP, basic integer frame.
    frame[16] = reinterpret_cast<uintptr_t>(entry) & ~uintptr_t(1u);
    frame[17] = 0x01000000u; // Thumb state.
    return frame;
}
constexpr size_t saved_frame_words() { return 18u; }
inline uintptr_t frame_return_address(const uint32_t* frame) {
    return static_cast<uintptr_t>(frame[16]);
}

#define RTOS_NVIC_LINES 52

inline void enable_external_irq(unsigned line, uint8_t priority) {
    if (line >= rp2350::kNvicLines) halt();
    rp2350::reg8(rp2350::kNvicIprBase + line) = static_cast<uint8_t>(0x80u | ((priority & 0x7u) << 4));
    const uintptr_t iser = (line < 32u) ? rp2350::kNvicIser0 : rp2350::kNvicIser1;
    rp2350::reg32(iser) = 1u << (line & 31u);
    asm volatile("dsb\nisb" ::: "memory");
}

inline void install_vector() {
    const unsigned cpu = cpu_id();
    // Ensure 8-byte MSP alignment on exception entry.
    rp2350::reg32(rp2350::kScbCcr) |= 0x200u;
    rp2350::reg32(rp2350::kScbVtor) = reinterpret_cast<uintptr_t>(arm_vectors);
    // Two preemption bits keep BASEPRI=0x80 distinct from SVC=0 and SIO_IRQ_FIFO=0x40.
    rp2350::reg32(rp2350::kScbAircr) = 0x05FA0500u;
    // SVC priority 0 (SHPR2 byte 3 = 0xE000ED1F).
    rp2350::reg8(rp2350::kScbShpr2 + 3u) = 0x00u;
    // SysTick unused; keep masked at 0x80.
    rp2350::reg8(rp2350::kScbShpr3 + 3u) = 0x80u;
#if RTOS_HW_PROTECT
    // Enable MemManage fault handler for PMSAv8 MPU stack-guard & user isolation.
    rp2350::reg32(rp2350::kScbShcsr) |= (1u << 16);
    // MAIR0 Attr 0 = Normal memory, Inner/Outer Write-Back Write-Allocate (0xFF).
    rp2350::reg32(rp2350::kMpuMair0) = 0x000000FFu;
#endif
    // Per-core TIMER0 alarm IRQ (line 0 on Core 0, line 1 on Core 1).
    const unsigned timer_irq = rp2350::kIrqTimer0_0 + cpu;
    rp2350::reg_set(rp2350::kTimer0Inte, 1u << cpu);
    rp2350::reg8(rp2350::kNvicIprBase + timer_irq) = 0x80u;
    rp2350::reg32(rp2350::kNvicIser0) = 1u << timer_irq;
#if RTOS_SMP
    // SIO_IRQ_BELL (line 26, prio 0x80) delivers SMP reschedule IPIs.
    rp2350::reg8(rp2350::kNvicIprBase + rp2350::kIrqSioBell) = 0x80u;
    rp2350::reg32(rp2350::kNvicIser0) = 1u << rp2350::kIrqSioBell;
    // SIO_IRQ_FIFO (line 25, prio 0x40) runs in RAM for QSPI flash Core 1 lockout.
    rp2350::reg8(rp2350::kNvicIprBase + rp2350::kIrqSioFifo) = 0x40u;
    rp2350::reg32(rp2350::kNvicIser0) = 1u << rp2350::kIrqSioFifo;
#endif
    asm volatile("dsb\nisb" ::: "memory");
}

inline void enable_timer() {} // arm() sets ALARM[cpu]; NVIC line already enabled.

#if RTOS_SMP
inline void send_ipi(unsigned cpu) {
    (void)cpu; // RP2350 doorbell out always targets the peer core.
    asm volatile("dsb ishst" ::: "memory");
    rp2350::reg32(rp2350::kSioDoorbellOutSet) = 1u;
}
inline bool is_ipi(uint32_t cause) { return cause == (16u + rp2350::kIrqSioBell); }
inline void ack_ipi() {
    rp2350::reg32(rp2350::kSioDoorbellInClr) = 1u;
    asm volatile("dsb" ::: "memory");
}
#endif

/// Optional ARMv8-M PMSAv8 MPU Region 2 read-only 32-byte stack guard.
inline void configure_protection(uintptr_t stack_begin, size_t stack_bytes) {
#if RTOS_HW_PROTECT
    if (((rp2350::reg32(rp2350::kMpuType) >> 8) & 0xFFu) < 3u) halt();
    const uintptr_t guard_base = (stack_begin + 31u) & ~uintptr_t(31u);
    if (guard_base + 32u > stack_begin + stack_bytes) return;
    const uintptr_t guard_limit = guard_base; // RLAR covers [BASE, LIMIT+31] = 32 bytes.
    asm volatile("dsb" ::: "memory");
    rp2350::reg32(rp2350::kMpuCtrl) = 0u;
    rp2350::reg32(rp2350::kMpuMair0) = 0x000000FFu;
    rp2350::reg32(rp2350::kMpuRnr) = 2u;
    // RBAR: SH=0b10 (Outer Shareable), AP=0b10 (Priv RO, Unpriv NA), XN=1.
    rp2350::reg32(rp2350::kMpuRbar) = static_cast<uint32_t>(guard_base) | (2u << 3) | (2u << 1) | 1u;
    // RLAR: LIMIT | AttrIndx=0 | EN=1.
    rp2350::reg32(rp2350::kMpuRlar) = static_cast<uint32_t>(guard_limit) | 1u;
    rp2350::reg32(rp2350::kMpuCtrl) = 5u; // ENABLE | PRIVDEFENA.
    asm volatile("dsb\nisb" ::: "memory");
#else
    (void)stack_begin;
    (void)stack_bytes;
#endif
}

#if RTOS_USER_MODE
extern "C" char _user_start[];
inline bool user_fault_address(uint32_t, uintptr_t& out) {
    const uint8_t status = rp2350::reg8(rp2350::kScbCfsr);
    if ((status & 0x82u) != 0x82u) return false;
    out = rp2350::reg32(rp2350::kScbMmfar);
    return true;
}
/// PMSAv8 strictly non-overlapping regions: 0=.user_text RO/exec, 1=usable stack RW/XN, 2=32B guard Priv-RO/XN.
inline bool user_window(const Thread& t) {
    const unsigned regions = (rp2350::reg32(rp2350::kMpuType) >> 8) & 0xFFu;
    if (regions < 3u) return false;
    asm volatile("dsb" ::: "memory");
    rp2350::reg32(rp2350::kMpuCtrl) = 0u;
    rp2350::reg32(rp2350::kMpuMair0) = 0x000000FFu;
    for (unsigned i = 0; i < 3u; ++i) {
        rp2350::reg32(rp2350::kMpuRnr) = i;
        rp2350::reg32(rp2350::kMpuRlar) = 0u;
    }
    const uintptr_t guard_base = (t.stack_begin + 31u) & ~uintptr_t(31u);
    const uintptr_t stack_end = t.stack_begin + t.stack_bytes;
    if (t.user) {
        const uintptr_t ubase = reinterpret_cast<uintptr_t>(_user_start) & ~uintptr_t(31u);
        // Region 0: .user_text 4 KiB page, RO all (AP=0b11), executable (XN=0).
        rp2350::reg32(rp2350::kMpuRnr) = 0u;
        rp2350::reg32(rp2350::kMpuRbar) = static_cast<uint32_t>(ubase) | (2u << 3) | (3u << 1) | 0u;
        rp2350::reg32(rp2350::kMpuRlar) = static_cast<uint32_t>(ubase + 4096u - 32u) | 1u;
        // Region 1: usable stack above 32B guard, RW all (AP=0b01), XN=1.
        if (stack_end > guard_base + 32u) {
            const uintptr_t sbase = guard_base + 32u;
            const uintptr_t slimit = (stack_end - 32u) & ~uintptr_t(31u);
            rp2350::reg32(rp2350::kMpuRnr) = 1u;
            rp2350::reg32(rp2350::kMpuRbar) = static_cast<uint32_t>(sbase) | (2u << 3) | (1u << 1) | 1u;
            rp2350::reg32(rp2350::kMpuRlar) = static_cast<uint32_t>(slimit) | 1u;
        }
    }
    // Region 2: 32B stack guard, Priv RO / Unpriv NA (AP=0b10), XN=1.
    rp2350::reg32(rp2350::kMpuRnr) = 2u;
    rp2350::reg32(rp2350::kMpuRbar) = static_cast<uint32_t>(guard_base) | (2u << 3) | (2u << 1) | 1u;
    rp2350::reg32(rp2350::kMpuRlar) = static_cast<uint32_t>(guard_base) | 1u;
    rp2350::reg32(rp2350::kMpuCtrl) = 5u; // ENABLE | PRIVDEFENA.
    const uint32_t control = t.user ? 1u : 0u;
    asm volatile("dsb\nmsr control, %0\nisb" :: "r"(control) : "memory");
    return true;
}
#endif

inline void reschedule() { asm volatile("svc 0" ::: "memory"); }
inline bool is_yield(uint32_t cause) { return cause == 11u; }
inline bool is_tick(uint32_t cause) { return cause == (16u + cpu_id()); }
inline bool is_external_irq(uint32_t cause) {
#if RTOS_SMP
    return cause >= 16u && !is_tick(cause) && !is_ipi(cause);
#else
    return cause >= 16u && !is_tick(cause);
#endif
}
inline void resume_after_yield(uint32_t*) {}

} // namespace rtos::port
