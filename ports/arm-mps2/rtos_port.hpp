#pragma once
/** @file
 * @brief QEMU MPS2 AN385 Cortex-M3 simulation port, single CPU with optional user tasks.
 * SVC remains callable inside BASEPRI critical sections; SysTick is masked.
 * No FPU, TLS or board qualification is supplied.
 */
#include "rtos.hpp"
#include <stddef.h>
#include <stdint.h>
#ifndef RTOS_ARM_TIMER_INITIAL
#define RTOS_ARM_TIMER_INITIAL UINT32_MAX
#endif
static_assert(RTOS_ARM_TIMER_INITIAL>0 && RTOS_ARM_TIMER_INITIAL<=UINT32_MAX);
extern "C" uint32_t arm_vectors[];
#if RTOS_ARM_STRESS_WITNESS
extern "C" void rtos_arm_stress_counter(uint64_t extended,uint32_t low);
#endif
namespace rtos::port {
using InterruptState=uint32_t;
/// Save BASEPRI and mask priority 0x80 and below, preserving a stricter mask.
inline InterruptState mask_interrupts(){
    uint32_t previous;
    asm volatile("mrs %0, basepri\nmsr basepri_max, %1\ndsb\nisb"
                 : "=&r"(previous) : "r"(0x80u) : "memory");
    return previous;
}
/// Restore the caller's mask exactly; SVC priority zero is never masked here.
inline void restore_interrupts(InterruptState previous){
    asm volatile("msr basepri, %0\ndsb\nisb" :: "r"(previous) : "memory");
}
inline void idle(){asm volatile("wfi" ::: "memory");}
/// Fail closed: disable all configurable exceptions via PRIMASK and remain halted.
[[noreturn]] inline void halt(){asm volatile("cpsid i\ndsb\nisb" ::: "memory");for(;;)idle();}
#if RTOS_TIMER_64
inline uint32_t last_counter{};
inline uint64_t counter_epoch{};
/// CMSDK timer zero is a free-running 25 MHz downcounter, without its IRQ.
/// Serialized callers extend wraps; masking for a full 32-bit period is unsupported.
inline uint64_t time_now(){
    const uint32_t low=UINT32_MAX-*reinterpret_cast<volatile uint32_t*>(0x40000004);
    if(low<last_counter)counter_epoch+=uint64_t(1)<<32;
    last_counter=low;
#if RTOS_ARM_STRESS_WITNESS
    rtos_arm_stress_counter(counter_epoch|low,low);
#endif
    return counter_epoch|low;
}
/// Rearm SysTick to the absolute deadline, including catch-up after late delivery.
inline void arm(uint64_t deadline){
    const auto now=time_now();
    const uint64_t delta=deadline>now?deadline-now:0;
    // A zero reload disables SysTick. Retrying a due/near deadline therefore
    // needs at least two cycles; the kernel accounts any lateness on delivery.
    const uint64_t remaining=delta>2?delta:2;
    if(remaining>0x1000000u)halt(); // SysTick has a 24-bit reload register.
    auto* systick=reinterpret_cast<volatile uint32_t*>(0xe000e010);
    systick[0]=0;systick[1]=uint32_t(remaining-1);systick[2]=0;systick[0]=7;
}
/// Maximum single tickless hardware sleep span in cycles (bounded safely below 24-bit SysTick reload).
constexpr uint64_t max_tickless_cycles() { return 0x00f00000ULL; }
#else
inline uint32_t time_now(){
    const uint32_t low=UINT32_MAX-*reinterpret_cast<volatile uint32_t*>(0x40000004);
#if RTOS_ARM_STRESS_WITNESS
    rtos_arm_stress_counter(uint64_t(low),low);
#endif
    return low;
}
inline void arm(uint32_t deadline){
    const uint32_t now=time_now();
    const int32_t diff=static_cast<int32_t>(deadline-now);
    const uint32_t delta=diff>0?static_cast<uint32_t>(diff):0u;
    const uint32_t remaining=delta>2u?delta:2u;
    if(remaining>0x1000000u)halt();
    auto* systick=reinterpret_cast<volatile uint32_t*>(0xe000e010);
    systick[0]=0;systick[1]=remaining-1u;systick[2]=0;systick[0]=7;
}
constexpr uint32_t max_tickless_cycles() { return 0x00f00000u; }
#endif
/// Frame: BASEPRI, EXC_RETURN, r4..r11, then hardware r0..r3/r12/lr/pc/xPSR.
inline uint32_t* initialize_context(void* stack,size_t bytes,void(*entry)()){
    auto* frame=reinterpret_cast<uint32_t*>(static_cast<char*>(stack)+bytes)-18;
    for(unsigned i=0;i<18;++i)frame[i]=0;
    frame[1]=0xfffffffdu; // Thread mode, PSP, basic integer frame.
    frame[16]=reinterpret_cast<uintptr_t>(entry)&~uintptr_t(1);
    frame[17]=0x01000000u; // Thumb state; initial PSP has 8-byte alignment.
    return frame;
}
constexpr size_t saved_frame_words() { return 18u; }
inline uintptr_t frame_return_address(const uint32_t* frame) {
    return static_cast<uintptr_t>(frame[16]);
}
/// This BSP owns the vector table, CMSDK timer zero and SysTick exclusively.
inline void install_vector(){
    // AAPCS handler calls require 8-byte MSP alignment, including interrupted
    // leaf assembly with a four-byte-aligned PSP. Hardware records padding in xPSR.
    auto* ccr=reinterpret_cast<volatile uint32_t*>(0xe000ed14);
    *ccr=*ccr|0x200u;
    *reinterpret_cast<volatile uint32_t*>(0xe000ed08)=reinterpret_cast<uintptr_t>(arm_vectors);
    // Two preemption bits keep BASEPRI 0x40 distinct from SVC priority zero.
    *reinterpret_cast<volatile uint32_t*>(0xe000ed0c) = 0x05fa0500u;
    *reinterpret_cast<volatile uint8_t*>(0xe000ed1f)=0; // SVC priority zero.
    *reinterpret_cast<volatile uint8_t*>(0xe000ed23)=0x80; // SysTick priority.
#if RTOS_HW_PROTECT
    // Enable MemManage fault handler so MPU stack-guard violations trap synchronously.
    auto* shcsr=reinterpret_cast<volatile uint32_t*>(0xe000ed24);
    *shcsr=*shcsr|(1u<<16);
#endif
    auto* timer=reinterpret_cast<volatile uint32_t*>(0x40000000);
    timer[0]=0;timer[2]=UINT32_MAX;timer[1]=RTOS_ARM_TIMER_INITIAL;timer[0]=1;
}
inline void enable_timer(){} // arm() enables SysTick; BASEPRI holds it until dispatch.
#define RTOS_NVIC_LINES 32
inline void enable_external_irq(unsigned line, uint8_t priority) {
    // All registered IRQs must be masked by BASEPRI and cannot nest each other.
    reinterpret_cast<volatile uint8_t*>(0xe000e400)[line] = static_cast<uint8_t>(0x80u | (priority << 4));
    *reinterpret_cast<volatile uint32_t*>(0xe000e100) = 1u << line;
    asm volatile("dsb\nisb" ::: "memory");
}
/// Optional ARMv7-M MPU Region 0 read-only 32-byte stack guard.
inline void configure_protection(uintptr_t stack_begin, size_t stack_bytes){
#if RTOS_HW_PROTECT
    auto* mpu=reinterpret_cast<volatile uint32_t*>(0xe000ed90);
    if(((mpu[0]>>8)&0xffu)==0) halt();
    const uintptr_t guard_base=(stack_begin+31u)&~uintptr_t(31u);
    if(guard_base+32u>stack_begin+stack_bytes)return;
    mpu[1]=0; // Disable MPU while reprogramming Region 0.
    mpu[2]=0; // RNR = Region 0.
    mpu[3]=static_cast<uint32_t>(guard_base); // RBAR (32-byte aligned).
    // RASR: XN=1, AP=0b101 (Priv RO, Unpriv No Access), SIZE=4 (32 bytes), ENABLE=1.
    mpu[4]=(1u<<28)|(5u<<24)|(4u<<1)|1u;
    mpu[1]=5u; // ENABLE | PRIVDEFENA (keep background map for privileged kernel/app RAM).
    asm volatile("dsb\nisb" ::: "memory");
#else
    (void)stack_begin;(void)stack_bytes;
#endif
}
#if RTOS_USER_MODE
extern "C" char _user_start[];
/// Read MMFAR before the kernel clears the sticky MemManage status.
/// Require a valid data violation rather than returning a stale address.
inline bool user_fault_address(uint32_t, uintptr_t& out) {
    const auto status=*reinterpret_cast<volatile uint8_t*>(0xe000ed28);
    if ((status & 0x82u)!=0x82u) return false;
    out=*reinterpret_cast<volatile uint32_t*>(0xe000ed34);
    return true;
}
/// MPU priority increases with region number. The privileged background
/// stays available for handlers. Region 2 overrides the stack bottom.
inline bool user_window(const Thread& t) {
    auto* mpu = reinterpret_cast<volatile uint32_t*>(0xe000ed90);
    const unsigned regions = (mpu[0] >> 8) & 255u;
    if (regions < 3) return false;
    asm volatile("dsb" ::: "memory");
    mpu[1] = 0;
    for (unsigned i=0; i<regions; ++i) { mpu[2]=i; mpu[4]=0; }
    auto map = [&](unsigned index, uintptr_t base, unsigned log2, unsigned access, bool xn) {
        mpu[2] = index;
        mpu[3] = base;
        mpu[4] = (unsigned(xn)<<28) | (access<<24) | (1u<<17) | ((log2-1)<<1) | 1u;
    };
    if (t.user) {
        map(0, reinterpret_cast<uintptr_t>(_user_start), 12, 6, false);
        map(1, t.stack_begin, 31u-__builtin_clz(t.stack_bytes), 3, true);
    }
    map(2, t.stack_begin, 5, 5, true);
    mpu[1] = 5;
    const uint32_t control = t.user ? 1u : 0u;
    asm volatile("dsb\nmsr control,%0\nisb" :: "r"(control) : "memory");
    return true;
}
#endif
/// Synchronous SVC works with BASEPRI=0x80. Calling with PRIMASK set is unsupported.
inline void reschedule(){asm volatile("svc 0" ::: "memory");}
inline bool is_yield(uint32_t cause){return cause==11;}
inline bool is_tick(uint32_t cause){return cause==15;}
inline bool is_external_irq(uint32_t cause){return cause>=16;}
inline void resume_after_yield(uint32_t*){} // Hardware stacked PC already follows SVC.
}
