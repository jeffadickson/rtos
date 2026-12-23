#pragma once
#include <stddef.h>
#include <stdint.h>
#if RTOS_CLIC_BASE
#include "rtos_clic.hpp"
#endif
extern "C" void rtos_vector();
extern "C" char _stack_top[];
namespace rtos::port {
#if RTOS_CPU_COUNT > 1
inline unsigned cpu_id() {
    unsigned hart;
    asm volatile("csrr %0,mhartid" : "=r"(hart));
    return hart;
}
#endif
using InterruptState = uint32_t;
/** Atomically read mstatus and clear MIE (bit 3) on this hart. The '=r' output
 * permits compiler register allocation; immediate 8 is the CSR bit mask. The
 * memory clobber orders compiler RAM accesses, not hardware MMIO, DMA or SMP.
 */
inline InterruptState mask_interrupts() { InterruptState previous; asm volatile("csrrci %0, mstatus, 8" : "=r"(previous) :: "memory"); return previous; }
/// Restore saved MIE only. Nested callers unwind in order with MIE still masked.
inline void restore_interrupts(InterruptState previous) { if(previous & 8) asm volatile("csrsi mstatus, 8" ::: "memory"); }
/// Power/wait hint; current RISCue may implement WFI as a NOP.
inline void idle() { asm volatile("wfi"); }
/// Fail closed: disable interrupts and remain in the hint loop forever.
[[noreturn]] inline void halt() { (void)mask_interrupts(); for(;;) idle(); }
#if RTOS_TIMER_64
/// Read split MMIO high/low/high; retry on rollover to avoid a torn RV32 value.
/// Board integration must provide accessible, ordered 32-bit timer registers.
inline uint64_t time_now() {
    auto* timer=reinterpret_cast<volatile uint32_t*>(RTOS_MTIME_ADDRESS);
    uint32_t hi,lo,again;
    do { hi=timer[1]; lo=timer[0]; again=timer[1]; } while(hi!=again);
    return (uint64_t(hi)<<32)|lo;
}
/// High=max, low, final high prevents a transient early compare on this board.
/// This assumes ordered MMIO; another port must supply its own verified ordering.
inline void arm(uint64_t deadline) {
    auto* compare=reinterpret_cast<volatile uint32_t*>(RTOS_MTIMECMP_ADDRESS);
#if RTOS_CPU_COUNT > 1
    compare += 2 * cpu_id();
#endif
    compare[1]=0xffffffffu; compare[0]=uint32_t(deadline); compare[1]=deadline>>32;
}
/// Maximum single tickless hardware sleep span in cycles (64-bit mtimecmp bounded to 32-bit span).
constexpr uint64_t max_tickless_cycles() { return 0x7fffffffULL; }
#else
/// Read low 32 bits of MMIO mtime directly without 64-bit arithmetic.
inline uint32_t time_now() {
    auto* timer=reinterpret_cast<volatile uint32_t*>(RTOS_MTIME_ADDRESS);
    return timer[0];
}
/// Project wrap-safe 32-bit deadline onto the current high 32-bit mtime epoch.
inline void arm(uint32_t deadline) {
    auto* timer=reinterpret_cast<volatile uint32_t*>(RTOS_MTIME_ADDRESS);
    uint32_t hi,lo,again;
    do { hi=timer[1]; lo=timer[0]; again=timer[1]; } while(hi!=again);
    uint32_t cmp_hi=hi;
    const int32_t delta=static_cast<int32_t>(deadline-lo);
    if(delta>0 && deadline<lo) ++cmp_hi;
    else if(delta<0 && deadline>lo) --cmp_hi;
    auto* compare=reinterpret_cast<volatile uint32_t*>(RTOS_MTIMECMP_ADDRESS);
#if RTOS_CPU_COUNT > 1
    compare += 2 * cpu_id();
#endif
    compare[1]=0xffffffffu; compare[0]=deadline; compare[1]=cmp_hi;
}
constexpr uint32_t max_tickless_cycles() { return 0x7fffffffu; }
#endif
/** Construct context.S's 36-word frame in validated permanent stack storage.
 * Slot 2 is the original stack top, slot 32 the entry trampoline. 0x1880 means
 * MPP=M, MPIE=1, MIE=0: the first mret enables IRQs after restoring all registers.
 * gp/tp inherit bootstrap register values; tp preservation is not TLS support.
 * See the Sphinx assembly-port frame table before changing either implementation.
 */
inline uint32_t* initialize_context(void* stack,size_t bytes,void (*entry)()) {
    auto* frame=reinterpret_cast<uint32_t*>(static_cast<char*>(stack)+bytes)-36;
    for(unsigned i=0;i<36;++i) frame[i]=0;
    frame[2]=reinterpret_cast<uintptr_t>(frame+36);
    asm volatile("mv %0, gp" : "=r"(frame[3])); // Allocated register output is stored in x3's slot.
    asm volatile("mv %0, tp" : "=r"(frame[4])); // Preserve bootstrap x4 without inventing a TLS base.
    frame[32]=reinterpret_cast<uintptr_t>(entry); frame[33]=0x1880u;
    return frame;
}
constexpr size_t saved_frame_words() { return 36u; }
inline uintptr_t frame_return_address(const uint32_t* frame) {
    return static_cast<uintptr_t>(frame[32]);
}
#if RTOS_CLIC_BASE
// Hardware fetches a function pointer per source. All slots enter the
// same full integer save routine and dispatch by the hardware mcause ID.
alignas(4096) inline constinit void (*clic_vectors[RTOS_IRQ_LINES])(){};
inline void enable_clic(unsigned id,uint8_t level) {
    if (!detail::enable_vector(reinterpret_cast<volatile uint8_t*>(RTOS_CLIC_BASE),
                               RTOS_IRQ_LINES,id,level)) halt();
    asm volatile("fence iorw,iorw" ::: "memory");
}
#endif
#if RTOS_MT2_BANKS
/// Select a resident bank without modifying the executing register file.
inline void select_bank(unsigned bank) {
    asm volatile("csrw 0x7c0,%0" :: "r"(bank) : "memory");
}
/// Seed once during boot. PC is written last and publishes the bank.
inline void seed_bank(unsigned bank, const uint32_t* f) {
    unsigned capacity;
    asm volatile("csrr %0,0x7c6" : "=r"(capacity));
    if (capacity != RTOS_MT2_BANKS) halt();
    select_bank(bank);
    asm volatile("csrw 0x7c2,%0\ncsrw 0x7c3,%1\ncsrw 0x7c4,%2\ncsrw 0x7c1,%3"
                 :: "r"(f[2]),"r"(f[3]),"r"(f[4]),"r"(f[32]) : "memory");
}
#endif
/// Set the dedicated trap stack in mscratch and aligned direct mtvec.
inline void install_vector() {
#if RTOS_CPU_COUNT > 1
    // Each trap stack is distinct from all boot stacks.
    asm volatile("csrw mscratch, %0" :: "r"(reinterpret_cast<uintptr_t>(_stack_top) - 8192 * cpu_id()) : "memory");
#else
    asm volatile("csrw mscratch, %0" :: "r"(_stack_top) : "memory");
#endif
#if RTOS_CLIC_BASE
    for (auto& vector : clic_vectors) vector = &rtos_vector;
    const uintptr_t base = reinterpret_cast<uintptr_t>(&rtos_vector) | 3u;
    uintptr_t vector, table;
    asm volatile("fence rw,rw\ncsrw mtvec,%2\ncsrw 0x307,%3\ncsrr %0,mtvec\ncsrr %1,0x307"
                 : "=r"(vector),"=r"(table) : "r"(base),"r"(clic_vectors) : "memory");
    if (vector != base || table != reinterpret_cast<uintptr_t>(clic_vectors)) halt();
#else
    asm volatile("csrw mtvec, %0" :: "r"(&rtos_vector) : "memory");
#endif
}
/// Enable MTIE (bit 7); external interrupts remain masked unless explicitly enabled.
inline void enable_timer() {
#if RTOS_CLIC_BASE
    enable_clic(7,255);
#else
    constexpr unsigned mask = 0x80u | (RTOS_SMP ? 8u : 0u); // MSIE for remote rescheduling.
    asm volatile("csrs mie, %0" :: "r"(mask) : "memory");
#endif
}
/// Enable MEIE (bit 11) for a registered external peripheral IRQ handler.
inline void enable_external_irq() { asm volatile("csrs mie, %0" :: "r"(0x800u) : "memory"); }
static_assert(!RTOS_RISCUE_BANKED, "Banked trap ABI needs a dedicated kernel bank and atomic mret selection");
inline void configure_protection(uintptr_t, size_t) {}
/// A synchronous 32-bit ECALL traps even with MIE clear; memory clobber orders RAM.
inline void reschedule() { asm volatile("ecall" ::: "memory"); }
/// Machine-mode ECALL: exception code 11, interrupt bit clear.
inline bool is_yield(uint32_t cause) { return cause==11 || (RTOS_USER_MODE && cause==8); }
/// Machine timer: interrupt bit 31 set plus exception code 7.
inline bool is_tick(uint32_t cause) { return cause==0x80000007u; }
/// Machine external interrupt: interrupt bit 31 set plus exception code 11.
inline bool is_external_irq(uint32_t cause) {
#if RTOS_CLIC_BASE
    return (cause & 0x80000000u) && (cause & 4095u) >= 16;
#else
    return cause==0x8000000bu;
#endif
}
/// Skip only ECALL's four bytes; a timer trap retains the interrupted PC.
inline void resume_after_yield(uint32_t* frame) { frame[32]+=4; }
}

#if RTOS_HW_PROTECT
#include "pmp.hpp"
#endif
