/** Two-CPU end-to-end QEMU witness. Success requires real timer wakeups,
 * cross-core progress and (SMP only) migration of a live stack. */
#include "rtos_amp_link.hpp"
#include "rtos_sync.hpp"
#include "rtos_trace.hpp"
#include "rtos_thread_pool.hpp"

namespace {
constinit rtos::Thread threads[3];
constinit rtos::Stack<4096> stacks[3];

[[noreturn]] void finish(bool pass, unsigned line=__builtin_LINE()) {
#if defined(__riscv)
    auto* uart = reinterpret_cast<volatile uint8_t*>(0x10000000);
#else
    auto* uart = reinterpret_cast<volatile uint32_t*>(0x09000000);
#endif
    if (!pass) {
        *uart='0'+rtos::cpu_id();
        *uart=':';
        *uart='0'+line/100;
        *uart='0'+line/10%10;
        *uart='0'+line%10;
        *uart=' ';
    }
    for (auto* p = pass ? "NexRT PASS\n" : "NexRT FAIL\n"; *p; ++p) *uart = *p;
#if defined(__riscv)
    *reinterpret_cast<volatile uint32_t*>(0x100000) = pass ? 0x5555 : 0x13333;
#else
    // QEMU semihosting SYS_EXIT_EXTENDED.
    uint64_t reason[] = {0x20026, pass ? 0u : 1u};
    register uintptr_t op asm("x0") = 0x20;
    register uintptr_t args asm("x1") = reinterpret_cast<uintptr_t>(reason);
    asm volatile("hlt #0xf000" :: "r"(op), "r"(args) : "memory");
#endif
    for (;;) {}
}

#if RTOS_THREAD_POOL
constinit rtos::ThreadPool<1,2048> jobs;
unsigned completed;
void complete(void*) { __atomic_add_fetch(&completed,1u,__ATOMIC_RELEASE); }
void exercise_pool() {
    decltype(jobs)::Handle h{};
    for (unsigned i=0; i<16; ++i) {
        if (jobs.spawn(h,complete,nullptr,6) != rtos::Result::ok) finish(false);
        // The other CPU can still be returning through the exit trampoline.
        rtos::Result result;
        while ((result = jobs.reclaim(h)) == rtos::Result::busy) rtos::sleep_for(1);
        if (result != rtos::Result::ok || __atomic_load_n(&completed,__ATOMIC_ACQUIRE) != i+1 ||
            jobs.notify(h,1) != rtos::Result::invalid) finish(false);
    }
}
#endif

#if RTOS_SMP
constinit rtos::Semaphore baton(1,1);
unsigned passes;
unsigned migrated;
unsigned done;
unsigned seen;
unsigned ipis, deferred_ipis, phase;
constinit rtos::Thread holder;
constinit rtos::Stack<2048> hold_stack;

// Both participants have a real timer. Keep a broken handshake bounded.
void await_phase(unsigned expected) {
    const auto start = rtos::ticks();
    while (__atomic_load_n(&phase,__ATOMIC_ACQUIRE) < expected)
        if (rtos::ticks()-start > 500) finish(false);
}
void hold(void*) {
    {
        rtos::PreemptLock outer;
        if (!outer.acquired()) finish(false);
        {
            rtos::PreemptLock inner;
            if (!inner.acquired()) finish(false);
            __atomic_store_n(&phase,1u,__ATOMIC_RELEASE);
            await_phase(2);
        }
        // A ready high-priority waiter cannot run until outer unlock.
        if (__atomic_load_n(&phase,__ATOMIC_ACQUIRE)!=2) finish(false);
    }
    if (__atomic_load_n(&phase,__ATOMIC_ACQUIRE)<3) finish(false);
}
constinit rtos::Thread listener, sender;
constinit rtos::Stack<4096> listen_stack, send_stack;

// Observe actual remote interrupt delivery, independent of periodic time slicing.
void trace_event(uint64_t, uint16_t event, unsigned cpu, uint32_t cause) {
    if (event == rtos::trace::ev_irq_enter && (cause == 1 || cause == 0x80000003u)) {
        if (cpu==1 && __atomic_load_n(&phase,__ATOMIC_ACQUIRE)==1)
            __atomic_fetch_add(&deferred_ipis,1u,__ATOMIC_RELAXED);
        __atomic_fetch_add(&ipis, 1u, __ATOMIC_RELAXED);
    }
}
void listen(void*) {
    uint32_t value{};
    if (rtos::wait_notification(value,500)!=rtos::Result::ok || value!=17 ||
        __atomic_load_n(&phase,__ATOMIC_ACQUIRE)!=2) finish(false);
    __atomic_store_n(&phase,3u,__ATOMIC_RELEASE);
    if (rtos::wait_notification(value, 500) != rtos::Result::ok || value != 42 ||
        rtos::cpu_id() != 1) finish(false);
}
void send(void*) {
    await_phase(1);
    if (rtos::notify(listener,17)!=rtos::Result::ok) finish(false);
    // Repeat scheduling decisions with a ready waiter pinned to CPU 1.
    for (unsigned i=0;i<32;++i) rtos::yield();
    if (__atomic_load_n(&deferred_ipis,__ATOMIC_RELAXED)) finish(false);
    __atomic_store_n(&phase,2u,__ATOMIC_RELEASE);
    await_phase(3);
#if RTOS_THREAD_POOL
    exercise_pool();
#endif
    rtos::ThreadInfo first{};
    do {
        rtos::snapshot(&first, 1);
        if (first.state == rtos::State::blocked) break;
        rtos::yield();
    } while (rtos::ticks() < 500);
    if (first.id != &listener || first.state != rtos::State::blocked ||
        rtos::notify(listener, 42) != rtos::Result::ok) finish(false);
}

// Force preemptions, park inside IPC and verify mutual exclusion after migration.
void worker(void* arg) {
    const unsigned first = rtos::cpu_id();
    for (unsigned i = 0; i < 300; ++i) {
        if (baton.acquire(500) != rtos::Result::ok) finish(false);
        const unsigned before = passes;
        if ((i % 23) == 0) rtos::sleep_for(1);
        if (passes != before) finish(false);
        passes = before + 1;
        const unsigned cpu = rtos::cpu_id();
        if (arg && cpu != 1) finish(false);
        seen |= 1u << cpu;
        if (cpu != first) ++migrated;
        if (baton.release() != rtos::Result::ok) finish(false);
        rtos::yield();
    }
    if (__atomic_add_fetch(&done,1u,__ATOMIC_ACQ_REL) == 3)
        finish(__atomic_load_n(&ipis,__ATOMIC_RELAXED) && passes == 900 && migrated && seen == 3 && rtos::ticks() >= 42);
}
#else
// Both images use the same retained layout. The rendezvous marker is
// test instrumentation, independent of the link's generation protocol.
using Link = rtos::amp::AmpLink<unsigned,8>;
using Status = Link::Result;
struct SharedPage {
    Link link;
    uint32_t queued{};
};
[[gnu::section(".mailbox")]] constinit SharedPage page;
extern "C" [[noreturn]] void amp_warm_restart();

void retry(rtos::Tick start) {
    if (rtos::ticks()-start>=500 || !rtos::sleep_for(1)) finish(false);
}

// A successful local rendezvous can precede the other consumer's drain.
// Retry only backpressure, never replay an ambiguous publication.
void post(const Link::Session& session, unsigned value, rtos::Tick start) {
    Status result;
    while ((result=page.link.send(session,value))==Status::full) retry(start);
    if (result!=Status::ok) finish(false);
}

void worker(void*) {
    const auto cpu=rtos::cpu_id();
    Link::Session session;
    if (page.link.begin(cpu,session)!=Status::ok) finish(false);
#if RTOS_THREAD_POOL
    exercise_pool();
#endif
    unsigned stale=0;
    for (;;) {
        const auto start=rtos::ticks();
        for (;;) {
            uint32_t dropped;
            const auto result=page.link.connect(session,dropped);
            stale+=dropped;
            if (result==Status::ok) break;
            if (result!=Status::waiting && result!=Status::changed) finish(false);
            retry(start);
        }
        const unsigned mine=session.generation(), peer=session.peer_generation();
        if (mine==2 && peer==2) break;
        // First reboot CPU 1, then CPU 0. Both rings must be full at
        // each restart, even when the peer joins several ticks later.
        const unsigned primary=cpu ? peer : mine;
        const unsigned secondary=cpu ? mine : peer;
        if (primary!=1 || secondary>2) finish(false);
        const bool reboot=cpu==(secondary==1 ? 1u : 0u);
        if (reboot) {
            while (__atomic_load_n(&page.queued,__ATOMIC_ACQUIRE)!=secondary) retry(start);
        }
        for (unsigned i=0;i<8;++i)
            post(session,0xf000u+i,start);
        if (page.link.send(session,99)!=Status::full) finish(false);
        if (reboot) amp_warm_restart();
        __atomic_store_n(&page.queued,secondary,__ATOMIC_RELEASE);
        while (page.link.status(session)==Status::ok) retry(start);
        unsigned untouched=123;
        if (page.link.receive(session,untouched)!=Status::changed || untouched!=123)
            finish(false);
    }
    // CPU 0 rebooted last, losing its earlier private discard count.
    if (stale!=(cpu ? 16u : 8u)) finish(false);
    for (unsigned i=1;i<=32;++i) {
        const auto start=rtos::ticks();
        unsigned message{};
        if (!cpu) post(session,i,start);
        Status result;
        while ((result=page.link.receive(session,message))==Status::empty) retry(start);
        if (result!=Status::ok || message!=(cpu ? i : i+100)) finish(false);
        if (cpu) post(session,message+100,start);
        rtos::sleep_for(1);
    }
    if (!cpu) finish(rtos::ticks()>=32);
}
#endif
}

extern "C" [[noreturn]] void multicore_main(unsigned cpu) {
#if defined(__riscv)
    const uint32_t hz = 10000000; // virt CLINT timebase
#else
    uint64_t hz;
    asm volatile("mrs %0,cntfrq_el0" : "=r"(hz));
#endif
#if RTOS_SMP
    if (!rtos::register_hooks({trace_event, nullptr})) finish(false);
    if (cpu) rtos::start_secondary();
    if (!rtos::create(listener, listen, nullptr, 5, listen_stack) ||
        !rtos::create(sender, send, nullptr, 4, send_stack) ||
        !rtos::create(holder,hold,nullptr,3,hold_stack) ||
        !rtos::set_affinity(holder,2) || !rtos::set_affinity(listener, 2) || !rtos::set_affinity(sender, 1)) finish(false);
    for (unsigned i = 0; i < 3; ++i)
        if (!rtos::create(threads[i], worker, i == 0 ? &threads[0] : nullptr, 2, stacks[i])) finish(false);
    if (rtos::set_affinity(threads[0], 0) || rtos::set_affinity(threads[0], 4) ||
        !rtos::set_affinity(threads[0], 2)) finish(false);
#else
    if (cpu != SECONDARY) finish(false);
    if (!rtos::create(threads[cpu], worker, nullptr, 2, stacks[cpu])) finish(false);
#endif
#if RTOS_THREAD_POOL
    if (!jobs.reserve()) finish(false);
#endif
    rtos::start(hz);
}
