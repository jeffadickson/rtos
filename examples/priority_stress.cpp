/** NXR-004/005/006. A high-priority observer on each CPU sleeps while
 * two pinned tasks compete. Count actual work separately from dispatches:
 * a timer can reselect the same task without switching to its peer. */
#include "rtos.hpp"

namespace {
using namespace rtos;
enum Phase : unsigned { equal, strict, yielding, cooperative, blocking, count };
struct Group {
    Thread task[3];
    Stack<4096> stack[3];
    unsigned phase{}, work[2]{};
};
constinit Group groups[2];
struct Sample {
    unsigned ticks{}, dispatch[2]{}, ran{};
};
struct Report {
    Sample samples[count];
    unsigned done{};
};
#if RTOS_AMP
// AMP images have separate BSS. The boot CPU clears this page before release.
[[gnu::section(".mailbox")]]
#endif
constinit Report results[2];

#if defined(__riscv)
auto* const uart = reinterpret_cast<volatile uint8_t*>(0x10000000);
#else
auto* const uart = reinterpret_cast<volatile uint32_t*>(0x09000000);
#endif
void print(const char* s) { while (*s) *uart=*s++; }
void number(unsigned n) {
    if (n>=10) number(n/10);
    *uart='0'+n%10;
}
[[noreturn]] void finish(bool ok) {
    print(ok ? "NexRT PASS\n" : "NexRT FAIL\n");
#if defined(__riscv)
    *reinterpret_cast<volatile uint32_t*>(0x100000)=ok ? 0x5555 : 0x13333;
#else
    uint64_t reason[]={0x20026,ok ? 0u : 1u};
    register uintptr_t op asm("x0")=0x20;
    register uintptr_t args asm("x1")=reinterpret_cast<uintptr_t>(reason);
    asm volatile("hlt #0xf000" :: "r"(op), "r"(args) : "memory");
#endif
    for (;;) {}
}

void worker(void* arg) {
    auto& g=groups[cpu_id()];
    const unsigned id=static_cast<unsigned>(reinterpret_cast<uintptr_t>(arg));
    for (;;) {
        // No kernel calls in the first two intervals. In particular the
        // equal-priority test depends entirely on timer preemption.
        __atomic_add_fetch(&g.work[id],1u,__ATOMIC_RELAXED);
        const auto phase=__atomic_load_n(&g.phase,__ATOMIC_ACQUIRE);
        if (phase==cooperative || (id==0 && phase==yielding)) yield();
        if (id==0 && phase==blocking && !sleep_for(5)) finish(false);
    }
}

struct Observation {
    Tick time;
    unsigned work[2];
    uint64_t dispatch[2];
};
Observation observe(Group& g, unsigned second, bool maySleep=false) {
    ThreadInfo rows[6]{};
    const auto info=snapshot(rows,6);
    Observation out{};
    out.time=info.ticks;
    for (unsigned id=0;id<2;++id) {
        unsigned i=0;
        while (i<info.written_threads && rows[i].id!=&g.task[id]) ++i;
        if (i==info.written_threads || !info.metrics_enabled ||
            rows[i].effective_priority!=(id ? second : 4u) ||
            (rows[i].state!=State::ready &&
             !(maySleep && id==0 && rows[i].state==State::sleeping))) finish(false);
        out.dispatch[id]=rows[i].dispatches;
        out.work[id]=__atomic_load_n(&g.work[id],__ATOMIC_RELAXED);
    }
    return out;
}

void supervisor(void*) {
    const unsigned cpu=cpu_id();
    auto& g=groups[cpu];
    for (unsigned phase=0;phase<count;++phase) {
        const unsigned second=(phase==equal || phase==cooperative) ? 4 : 3;
        if (!set_priority(g.task[1],second)) finish(false);
        __atomic_store_n(&g.phase,phase,__ATOMIC_RELEASE);
        const auto begin=observe(g,second);
        if (!sleep_for(100)) finish(false);
        const auto end=observe(g,second,phase==blocking);
        auto& sample=results[cpu].samples[phase];
        sample.ticks=end.time-begin.time;
        for (unsigned i=0;i<2;++i) {
            sample.dispatch[i]=static_cast<unsigned>(end.dispatch[i]-begin.dispatch[i]);
            if (end.work[i]!=begin.work[i]) sample.ran|=1u<<i;
        }
    }
    __atomic_store_n(&results[cpu].done,1u,__ATOMIC_RELEASE);
    if (cpu) return;
    while (!__atomic_load_n(&results[1].done,__ATOMIC_ACQUIRE))
        if (!sleep_for(1)) finish(false);
    bool ok=true;
    print("slicing="); number(RTOS_ROUND_ROBIN);
    print(" cpu phase ticks dispatchA dispatchB ranMask\n");
    const char* names[]={"equal","strict","yield","cooperative","sleep"};
    for (unsigned c=0;c<2;++c) for (unsigned phase=0;phase<count;++phase) {
        const auto& s=results[c].samples[phase];
        number(c); print(" "); print(names[phase]); print(" "); number(s.ticks);
        print(" "); number(s.dispatch[0]); print(" "); number(s.dispatch[1]);
        print(" "); number(s.ran); print("\n");
        if (s.ticks<100) ok=false;
        if (phase==strict || phase==yielding) {
            if (s.ran!=1 || s.dispatch[1]!=0) ok=false;
        } else if (phase==equal && !RTOS_ROUND_ROBIN) {
            if (s.ran!=1 && s.ran!=2) ok=false;
        } else if (s.ran!=3) ok=false;
    }
    finish(ok);
}
}

extern "C" [[noreturn]] void multicore_main(unsigned cpu) {
#if RTOS_SMP
    if (cpu) rtos::start_secondary();
#endif
    for (unsigned c=0;c<2;++c) {
#if RTOS_AMP
        if (c!=cpu) continue;
#endif
        auto& g=groups[c];
        for (unsigned i=0;i<3;++i) {
            if (!rtos::create(g.task[i],i==2 ? supervisor : worker,
                    reinterpret_cast<void*>(uintptr_t(i)),i==2 ? 5 : 4,g.stack[i])) finish(false);
#if RTOS_SMP
            if (!rtos::set_affinity(g.task[i],1u<<c)) finish(false);
#endif
        }
    }
#if defined(__riscv)
    rtos::start(10000000);
#else
    uint64_t hz;
    asm volatile("mrs %0,cntfrq_el0" : "=r"(hz));
    rtos::start(hz);
#endif
}
