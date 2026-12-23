#pragma once
// QEMU virt, two coherent CPUs, integer context only. The RISC-V build
// reuses the complete RV32 machine-mode frame and CLINT interface.
#if RTOS_SMP && RTOS_SMP_PARK
#include "dual_gate.hpp"
namespace rtos::port {
inline constinit detail::RescheduleLatch requests[2]{};
}
#endif
#if defined(__riscv)
#include "../riscue/rtos_port.hpp"
namespace rtos::port {
inline bool is_ipi(uint32_t cause) { return cause == 0x80000003u; }
inline void send_ipi(unsigned cpu) {
#if RTOS_SMP && RTOS_SMP_PARK
    if (!requests[cpu].request()) return;
#endif
    asm volatile("fence rw,ow" ::: "memory");
    reinterpret_cast<volatile uint32_t*>(0x02000000)[cpu] = 1;
}
inline void ack_ipi() {
#if RTOS_SMP && RTOS_SMP_PARK
    requests[cpu_id()].acknowledge();
#endif
    reinterpret_cast<volatile uint32_t*>(0x02000000)[cpu_id()] = 0;
    asm volatile("fence ow,rw" ::: "memory");
}
#if RTOS_SMP && RTOS_SMP_PARK
struct GateBell {
    static unsigned prepare() {
        // MIE stays masked. A due timer must not keep waking a waiting hart.
        unsigned saved;
        asm volatile("csrrwi %0,mie,8" : "=r"(saved) :: "memory");
        return saved;
    }
    static void wait() { asm volatile("wfi" ::: "memory"); }
    // A real MSIP remains asserted until its handler acquires the gate.
    // Do not issue a second, potentially late, wake behind that handler.
    static bool needs_signal() { return !requests[cpu_id() ^ 1u].pending(); }
    static bool pending() {
        asm volatile("fence r,i" ::: "memory");
        return reinterpret_cast<volatile uint32_t*>(0x02000000)[cpu_id()] & 1u;
    }
    static void signal() {
        asm volatile("fence rw,ow" ::: "memory");
        reinterpret_cast<volatile uint32_t*>(0x02000000)[cpu_id() ^ 1u] = 1;
    }
    static void finish(unsigned saved) {
        if (!requests[cpu_id()].pending()) ack_ipi();
        asm volatile("csrw mie,%0" :: "r"(saved) : "memory");
    }
};
#endif
}
#else
#include <stdint.h>
#include <stddef.h>
extern "C" char vectors[], _stack_top[];
namespace rtos::port {
using InterruptState = uintptr_t;
inline unsigned cpu_id() {
    uintptr_t id;
    asm volatile("mrs %0,mpidr_el1" : "=r"(id));
    return id & 255;
}
inline InterruptState mask_interrupts() {
    uintptr_t mask;
    asm volatile("mrs %0,daif\nmsr daifset,#2" : "=r"(mask) :: "memory");
    return mask;
}
inline void restore_interrupts(InterruptState mask) {
    asm volatile("msr daif,%0" :: "r"(mask) : "memory");
}
inline void idle() { asm volatile("wfi" ::: "memory"); }
[[noreturn]] inline void halt() { mask_interrupts(); for (;;) idle(); }
#if RTOS_TIMER_64
inline uint64_t time_now() {
    uint64_t cycles;
    asm volatile("isb\nmrs %0,cntpct_el0" : "=r"(cycles));
    return cycles;
}
inline void arm(uint64_t cycles) {
    asm volatile("msr cntp_cval_el0,%0\nisb" :: "r"(cycles) : "memory");
}
#else
inline uint32_t time_now() {
    uint64_t cycles;
    asm volatile("isb\nmrs %0,cntpct_el0" : "=r"(cycles));
    return static_cast<uint32_t>(cycles);
}
inline void arm(uint32_t deadline) {
    uint64_t now;
    asm volatile("isb\nmrs %0,cntpct_el0" : "=r"(now));
    const uint32_t lo = static_cast<uint32_t>(now);
    uint64_t hi = now >> 32;
    const int32_t delta = static_cast<int32_t>(deadline - lo);
    if (delta > 0 && deadline < lo) ++hi;
    else if (delta < 0 && deadline > lo) --hi;
    const uint64_t target = (hi << 32) | uint64_t(deadline);
    asm volatile("msr cntp_cval_el0,%0\nisb" :: "r"(target) : "memory");
}
#endif
inline volatile uint32_t& reg(uintptr_t address) {
    return *reinterpret_cast<volatile uint32_t*>(address);
}
inline void install_vector() {
    const uintptr_t top = reinterpret_cast<uintptr_t>(_stack_top) - cpu_id()*8192;
    asm volatile("msr vbar_el1,%0\nmsr tpidr_el1,%1\nisb" :: "r"(vectors), "r"(top) : "memory");
    // GICv2 distributor and banked CPU interface. PPI 30 is CNTP.
    if (!cpu_id()) reg(0x08000000) = 1;
    reg(0x08000100) = 1u << 30;
#if RTOS_SMP && RTOS_SMP_PARK
    // SGI 2 must be able to wake WFI even inside an active SGI 1 or timer
    // handler. Set the two scheduler sources below its priority.
    auto* priority = reinterpret_cast<volatile uint8_t*>(0x08000400);
    priority[1] = 0x80;
    priority[30] = 0x80;
    priority[2] = 0;
#endif
    reg(0x08010004) = 255;
    reg(0x08010000) = 1;
    asm volatile("dsb sy\nisb" ::: "memory");
}
// GICv2 SGI 1 is dedicated to remote rescheduling. EOI uses the full IAR.
inline void send_ipi(unsigned cpu) {
#if RTOS_SMP && RTOS_SMP_PARK
    // SGI 1 may already be active while its handler queues for the gate.
    // SGI 2 remains independent and must still wake a parked handler.
    if (!requests[cpu].request()) return;
#endif
    asm volatile("dsb ishst" ::: "memory");
    reg(0x08000f00) = (1u << (16+cpu)) | 1u;
}
inline bool is_ipi(uint32_t cause) { return cause == 1; }
inline void ack_ipi() {
#if RTOS_SMP && RTOS_SMP_PARK
    requests[cpu_id()].acknowledge();
#endif
}
#if RTOS_SMP && RTOS_SMP_PARK
struct GateBell {
    static unsigned prepare() {
        const unsigned saved = reg(0x08010004);
        reg(0x08010004) = 0x40;
        asm volatile("dsb sy\nisb" ::: "memory");
        return saved;
    }
    static void wait() { asm volatile("wfi" ::: "memory"); }
    static bool needs_signal() { return true; }
    static bool pending() {
        // Read the banked SGI 2 pending-source byte before acknowledging it.
        return (reg(0x08000f20) & (0xffu << 16)) != 0;
    }
    static void signal() {
        asm volatile("dsb sy" ::: "memory");
        reg(0x08000f00) = (1u << (16 + (cpu_id() ^ 1u))) | 2u;
    }
    static void finish(unsigned saved) {
        // Clear only SGI 2 (GICD_CPENDSGIR0), preserving reschedule SGI 1.
        reg(0x08000f10) = 0xffu << 16;
        reg(0x08010004) = saved;
        asm volatile("dsb sy\nisb" ::: "memory");
    }
};
#endif
inline void enable_timer() {
    asm volatile("msr cntp_ctl_el0,%0\nisb" :: "r"(1ul) : "memory");
}
inline void enable_external_irq() { halt(); }
inline void configure_protection(uintptr_t, size_t) {}
inline void reschedule() { asm volatile("svc #0" ::: "memory"); }
inline bool is_yield(uint32_t cause) { return cause == 11; }
inline bool is_tick(uint32_t cause) { return cause == 30; }
inline bool is_external_irq(uint32_t) { return false; }
inline void resume_after_yield(uint32_t*) {}
inline uint32_t* initialize_context(void* stack, size_t bytes, void (*entry)()) {
    auto* frame = reinterpret_cast<uint64_t*>(static_cast<char*>(stack)+bytes)-34;
    for (unsigned i=0; i<34; ++i) frame[i]=0;
    frame[31]=reinterpret_cast<uintptr_t>(entry);
    frame[32]=0x345; // EL1h, IRQ enabled, debug/SError/FIQ masked.
    return reinterpret_cast<uint32_t*>(frame);
}
constexpr size_t saved_frame_words() { return 68u; }
inline uintptr_t frame_return_address(const uint32_t* frame) {
    return static_cast<uintptr_t>(reinterpret_cast<const uint64_t*>(frame)[31]);
}
}
#endif

#if RTOS_USER_MODE && defined(__aarch64__)
#include "mmu.hpp"
#endif
