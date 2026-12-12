// Both CPUs must take user faults and resume trusted execution.
#include "rtos_user.hpp"
#include "rtos_amp.hpp"
using namespace rtos;
namespace {
#if defined(__aarch64__)
using Private = UserStack<8192>;
#else
using Private = UserStack<1024>;
#endif
constinit Private stacks[6];
constinit Thread tasks[6], observer;
constinit Stack<4096> supervisor;
constinit volatile uint32_t sentinel = 123;
#if !RTOS_SMP
[[gnu::section(".mailbox")]] constinit amp::AmpChannel<unsigned,2> results;
#endif
RTOS_USER_TEXT void normal(uint32_t seed) {
    volatile uint32_t n = seed;
    for (unsigned i=0; i<32; ++i) {
        user::yield();
        if (!user::sleep_for(1) || n != seed) for (;;) user::yield();
    }
}
RTOS_USER_TEXT void denied(uint32_t address) {
    *reinterpret_cast<volatile uint32_t*>(static_cast<uintptr_t>(address)) = 0;
}
[[noreturn]] void finish(bool ok) {
#if defined(__riscv)
    auto* uart = reinterpret_cast<volatile uint8_t*>(0x10000000);
#else
    auto* uart = reinterpret_cast<volatile uint32_t*>(0x09000000);
#endif
    for (auto* p = ok ? "NexRT PASS\n" : "NexRT FAIL\n"; *p; ++p) *uart = *p;
#if defined(__riscv)
    *reinterpret_cast<volatile uint32_t*>(0x100000) = ok ? 0x5555 : 0x13333;
#else
    uint64_t args[]{0x20026,ok ? 0u : 1u};
    register uintptr_t op asm("x0")=0x20, ptr asm("x1")=reinterpret_cast<uintptr_t>(args);
    asm volatile("hlt #0xf000" :: "r"(op),"r"(ptr) : "memory");
#endif
    for (;;) {}
}
void check(void*) {
    ThreadInfo rows[8]{};
    for (;;) {
        if (ticks()>1000) finish(false);
        snapshot(rows,8);
        unsigned complete = 0;
        for (unsigned i=0; i<6; ++i) {
            if (rows[i].state == (i<2 ? State::finished : State::quarantined)) ++complete;
        }
        if (complete == 6) break;
        sleep_for(1);
    }
    if (sentinel != 123) finish(false);
#if !RTOS_SMP
    if (cpu_id()) {
        if (!results.send(42)) finish(false);
        return;
    }
    unsigned value{};
    while (!results.receive(value)) sleep_for(1);
    if (value!=42) finish(false);
#endif
    finish(true);
}
}
extern "C" [[noreturn]] void multicore_main(unsigned cpu) {
#if RTOS_SMP
    if (cpu) start_secondary();
#else
    (void)cpu;
#endif
    for (unsigned i=0; i<6; ++i) {
        const auto peer = &stacks[1-(i%2)].words[sizeof(Private)/4-100];
        const auto arg = i<2 ? i : static_cast<uint32_t>(i<4 ? reinterpret_cast<uintptr_t>(&sentinel)
                                                            : reinterpret_cast<uintptr_t>(peer));
        if (!create_user(tasks[i],i<2 ? normal : denied,arg,3,stacks[i])) finish(false);
#if RTOS_SMP
        if (!set_affinity(tasks[i],1u<<(i%2))) finish(false);
#endif
    }
    if (!create(observer,check,nullptr,1,supervisor)) finish(false);
#if defined(__riscv)
    start(10000000);
#else
    uint64_t hz;
    asm volatile("mrs %0,cntfrq_el0" : "=r"(hz));
    start(hz);
#endif
}
