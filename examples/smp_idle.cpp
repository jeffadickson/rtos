/** Dual QEMU scheduling probe. Check idle entry, remote dispatch and
 * starvation separately. The test observer never changes task priorities. */
#include "rtos.hpp"
#include "rtos_sync.hpp"
#include "rtos_trace.hpp"

#if !RTOS_SMP || !RTOS_TRACE || !RTOS_METRICS
#error This example needs the SMP build with trace and metrics
#endif

namespace {
using namespace rtos;
constexpr unsigned rounds=32;
constexpr Tick window=100;
constinit Thread leader[2], pinned[2], mobile;
constinit Stack<8192> stacks[5];
unsigned idle[2], wakes[2], ran[2], alarms, reporter;
unsigned pinnedWaits, migrations, entered, alerts[5], observedAlerts;
unsigned load(const unsigned& n) { return __atomic_load_n(&n,__ATOMIC_ACQUIRE); }
void increment(unsigned& n) { __atomic_add_fetch(&n,1u,__ATOMIC_RELEASE); }

// Called under the scheduler gate. No printing or scheduler calls here.
void event(uint64_t, uint16_t kind, unsigned cpu, uint32_t slot) {
    if (kind==trace::ev_starvation && slot<5) increment(alerts[slot]);
    if (kind==trace::ev_idle) increment(idle[cpu]);
    if (kind==trace::ev_deadline_miss || kind==trace::ev_watchdog_fault) increment(alarms);
}

#if defined(__riscv)
auto* const uart=reinterpret_cast<volatile uint8_t*>(0x10000000);
#else
auto* const uart=reinterpret_cast<volatile uint32_t*>(0x09000000);
#endif
void print(const char* s) { while (*s) *uart=*s++; }
void field(const char* label,unsigned n) {
    print(label);
    char digits[10];
    unsigned used=0;
    do { digits[used++]=static_cast<char>('0'+n%10); } while (n/=10);
    while (used) *uart=digits[--used];
}
[[noreturn]] void finish(unsigned line=0) {
    if (__atomic_exchange_n(&reporter,1u,__ATOMIC_ACQ_REL)) for (;;) {}
    if (line) field("failure line=",line);
    field(" idle0=",load(idle[0])); field(" idle1=",load(idle[1]));
    field(" work0=",load(wakes[0])); field(" work1=",load(wakes[1]));
    field(" pinned0=",load(ran[0])); field(" pinned1=",load(ran[1]));
    if (!line) {
        field(" observedWaits=",load(pinnedWaits));
    }
    field(" migrations=",load(migrations));
    field(" waitAlerts=",load(observedAlerts));
    field(" deadlineOrBudget=",load(alarms));
    print(line ? "\nNexRT FAIL\n" : "\nNexRT PASS\n");
#if defined(__riscv)
    *reinterpret_cast<volatile uint32_t*>(0x100000)=line ? 0x13333 : 0x5555;
#else
    uint64_t reason[]={0x20026,line ? 1u : 0u};
    register uintptr_t op asm("x0")=0x20;
    register uintptr_t args asm("x1")=reinterpret_cast<uintptr_t>(reason);
    asm volatile("hlt #0xf000" :: "r"(op), "r"(args) : "memory");
#endif
    for (;;) {}
}
#define CHECK(x) do { if (!(x)) finish(__LINE__); } while (false)

ThreadInfo inspect(const Thread& task) {
    ThreadInfo rows[5]{};
    const auto info=snapshot(rows,5);
    for (unsigned i=0;i<info.written_threads;++i)
        if (rows[i].id==&task) return rows[i];
    finish(__LINE__);
}
unsigned receive() {
    uint32_t value{};
    CHECK(wait_notification(value,5000)==Result::ok);
    return value;
}
void send(Thread& to,unsigned value) { CHECK(notify(to,value)==Result::ok); }

void pinned_task(void*) {
    for (;;) {
        const unsigned value=receive();
        if (value==3) {
            // Stay runnable until the mobile thread confirms overlap.
            const auto start=ticks();
            increment(entered);
            while (load(migrations)!=load(entered)) CHECK(ticks()-start<1000);
            continue;
        }
        const unsigned target=value-1;
        CHECK(cpu_id()==target);
        increment(ran[target]);
        send(leader[target],1);
    }
}

// A busy higher-priority leader on this CPU must exclude the local
// lower-priority task. A fresh idle entry on the *other* CPU is required.
void exclusion(unsigned cpu) {
    const auto before=inspect(pinned[cpu]);
    CHECK(before.state==State::blocked);
    // Count only this interval. A slow secondary can cause an independent
    // ready wait between boot registration and the initial blocking call.
    const auto prior=load(alerts[2*cpu+1]);
    send(pinned[cpu],cpu+1);
    const auto start=ticks();
    const auto remote=load(idle[cpu^1]);
    while (ticks()-start<window || load(idle[cpu^1])==remote)
        CHECK(ticks()-start<1000);
    const auto after=inspect(pinned[cpu]);
    CHECK(after.state==State::ready && !after.current);
    CHECK(after.dispatches==before.dispatches);
    // The two pinned tasks occupy registration slots 1 and 3.
    const auto delta=load(alerts[2*cpu+1])-prior;
    CHECK(delta<=1);
    if constexpr (RTOS_STARVATION_TICKS < window)
        CHECK(delta==(RTOS_STARVATION_TICKS ? 1u : 0u));
    if (delta) increment(observedAlerts);
    increment(pinnedWaits);
}

// Alternate directions. Neither task may block to help the scheduler
// until both are simultaneously dispatched on their respective CPUs.
void placement() {
    for (unsigned n=1;n<=2*rounds;++n) {
        const unsigned cpu=n&1u, peer=cpu^1u;
        CHECK(cpu_id()==cpu);
        const auto first=load(idle[peer]);
        const auto limit=ticks();
        while (load(idle[peer])==first) CHECK(ticks()-limit<1000);
        CHECK(inspect(pinned[cpu]).state==State::blocked);
        send(pinned[cpu],3);
        while (load(entered)!=n) CHECK(ticks()-limit<1000);
        CHECK(cpu_id()==peer && inspect(pinned[cpu]).current);
        increment(migrations);
    }
    send(leader[0],3);
}

void mobile_task(void*) {
    for (;;) {
        const unsigned value=receive();
        if (value==3) {
            placement();
            return;
        }
        const unsigned target=value-1;
        CHECK(cpu_id()==target);
        increment(wakes[target]);
    }
}

void exercise(unsigned cpu) {
    unsigned peer=cpu^1;
    exclusion(cpu);
    for (unsigned n=1;n<=rounds;++n) {
        // Establish that this notification unblocks a real waiter and
        // that the peer entered idle after the previous work completed.
        const auto start=ticks();
        const auto old=load(idle[peer]);
        while (inspect(mobile).state!=State::blocked || load(idle[peer])==old)
            CHECK(ticks()-start<1000);
        send(mobile,peer+1);
        // Keep the sender ready. Progress must come from the other CPU.
        while (load(wakes[peer])!=n) CHECK(ticks()-start<1000);
    }
    CHECK(load(ran[cpu])==0);
    CHECK(receive()==1 && load(ran[cpu])==1);
}

void agent(void*) {
    // Confirm the secondary has run application code before timing idle.
    send(leader[0],4);
    CHECK(receive()==1);
    exercise(1);
    send(leader[0],2);
}

void coordinate(void*) {
    CHECK(receive()==4);
    // Sleep until every other application task has entered its wait.
    const auto start=ticks();
    while (inspect(leader[1]).state!=State::blocked || inspect(mobile).state!=State::blocked ||
           inspect(pinned[0]).state!=State::blocked || inspect(pinned[1]).state!=State::blocked) {
        CHECK(ticks()-start<1000 && sleep_for(1));
    }
    const unsigned a=load(idle[0]), b=load(idle[1]);
    CHECK(sleep_for(50));
    CHECK(load(idle[0])!=a && load(idle[1])!=b);
    exercise(0);
    send(leader[1],1);
    CHECK(receive()==2);
    // Do not let the last handoff race the peer's exit or a previous wait.
    const auto limit=ticks();
    while (inspect(leader[1]).state!=State::finished || inspect(pinned[1]).state!=State::blocked ||
           inspect(mobile).state!=State::blocked) CHECK(ticks()-limit<1000);
    send(mobile,3);
    // Stay ready until the mobile thread has actually started on CPU 1.
    while (!inspect(mobile).current) CHECK(ticks()-limit<1000);
    CHECK(receive()==3);
    CHECK(load(migrations)==2*rounds);
    finish();
}
}

extern "C" [[noreturn]] void multicore_main(unsigned cpu) {
    CHECK(rtos::register_hooks({event,nullptr}));
    if (cpu) rtos::start_secondary();
    for (unsigned i=0;i<2;++i) {
        CHECK(rtos::create(leader[i],i ? agent : coordinate,nullptr,6,stacks[i]));
        CHECK(rtos::set_affinity(leader[i],1u<<i));
        CHECK(rtos::create(pinned[i],pinned_task,nullptr,1,stacks[2+i]));
        CHECK(rtos::set_affinity(pinned[i],1u<<i));
    }
    CHECK(rtos::create(mobile,mobile_task,nullptr,3,stacks[4]));
    CHECK(rtos::set_affinity(mobile,3));
#if defined(__riscv)
    rtos::start(10000000);
#else
    uint64_t hz;
    asm volatile("mrs %0,cntfrq_el0" : "=r"(hz));
    rtos::start(hz);
#endif
}
