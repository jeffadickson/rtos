#pragma once
// QEMU virt, two coherent CPUs, integer context only. The RISC-V build
// reuses the complete RV32 machine-mode frame and CLINT interface.
#if defined(__riscv)
#include "../riscue/rtos_port.hpp"
namespace rtos::port {
inline bool is_ipi(uint32_t cause) { return cause == 0x80000003u; }
inline void send_ipi(unsigned cpu) {
    asm volatile("fence rw,ow" ::: "memory");
    reinterpret_cast<volatile uint32_t*>(0x02000000)[cpu] = 1;
}
inline void ack_ipi() {
    reinterpret_cast<volatile uint32_t*>(0x02000000)[cpu_id()] = 0;
    asm volatile("fence ow,rw" ::: "memory");
}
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
inline uint64_t time_now() {
    uint64_t cycles;
    asm volatile("isb\nmrs %0,cntpct_el0" : "=r"(cycles));
    return cycles;
}
inline void arm(uint64_t cycles) {
    asm volatile("msr cntp_cval_el0,%0\nisb" :: "r"(cycles) : "memory");
}
inline volatile uint32_t& reg(uintptr_t address) {
    return *reinterpret_cast<volatile uint32_t*>(address);
}
inline void install_vector() {
    const uintptr_t top = reinterpret_cast<uintptr_t>(_stack_top) - cpu_id()*8192;
    asm volatile("msr vbar_el1,%0\nmsr tpidr_el1,%1\nisb" :: "r"(vectors), "r"(top) : "memory");
    // GICv2 distributor and banked CPU interface. PPI 30 is CNTP.
    if (!cpu_id()) reg(0x08000000) = 1;
    reg(0x08000100) = 1u << 30;
    reg(0x08010004) = 255;
    reg(0x08010000) = 1;
    asm volatile("dsb sy\nisb" ::: "memory");
}
// GICv2 SGI 1 is dedicated to remote rescheduling. EOI uses the full IAR.
inline void send_ipi(unsigned cpu) {
    asm volatile("dsb ishst" ::: "memory");
    reg(0x08000f00) = (1u << (16+cpu)) | 1u;
}
inline bool is_ipi(uint32_t cause) { return cause == 1; }
inline void ack_ipi() {}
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
}
#endif

#if RTOS_USER_MODE && defined(__aarch64__)
#include "mmu.hpp"
#endif
