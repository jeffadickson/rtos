// Same workload on both ports. The harness holds MEIP until the handler
// increments a mailbox. Fast entry never calls C++, blocks or uses the stack.
#include "rtos.hpp"
extern "C" {
volatile uint32_t mt_fast_enabled=1;
volatile uint32_t mt_ack,mt_ready,mt_done;
void mt_fast();
}
#if RTOS_MT2_BANKS
#if defined(RTOS_MT68_VECTOR) || RTOS_MT69
// MT6.8. Each 32-byte slot is a complete stackless handler. Keep the
// source in t2 for MT6.8. MT6.9 posts the matching channel before ACK.
extern "C" void mt_vectors();
asm(R"(
.section .text
.balign 128
.global mt_vectors
mt_vectors:
    .option push
    .option norelax
    .irp line,0,1,2,3
)"
#if RTOS_MT69
R"(    csrwi 0x7d6,4+\line
)"
#else
R"(    li t2,\line
)"
#endif
R"(
    la t0,mt_ack
    lw t1,0(t0)
    addi t1,t1,1
    sw t1,0(t0)
    mret
    nop
    .endr
    .option pop
)");
#endif
asm(R"(
.section .text
.balign 4
.global mt_fast
mt_fast:
    .option push
    .option norelax
    la t0,mt_ack
    .option pop
    lw t1,0(t0)
    addi t1,t1,1
    sw t1,0(t0)
    mret
)");
#endif
namespace {
#if defined(RTOS_MT3_FULL)
// Fill every application bank. Shorter secondary workloads exercise
// permanent task exits while two workers continue taking timer interrupts.
constexpr unsigned count=RTOS_MT2_BANKS-1;
rtos::Stack<512> stacks[count];
#else
constexpr unsigned count=2;
rtos::Stack<1024> stacks[count];
#endif
rtos::Thread workers[count];
volatile unsigned progress[count];
#if RTOS_MT69 && !defined(RTOS_MT6_STRESS)
// The same worker code runs under ordinary and fast routing. Do not
// let the sender yield after the equal-priority control case.
volatile uint32_t completed69;
void normal(void* context) {
    const unsigned line=reinterpret_cast<uintptr_t>(context);
    if (line!=mt_ack%4 || !rtos::hardware_post(line)) mt_done=0xbad;
    mt_ack=mt_ack+1;
}
#elif defined(RTOS_MT6_STRESS)
// The bench offers four simultaneous held levels in six groups.
// Each handler must be called once per group in rotating order.
void normal(void* context) {
    const unsigned line=reinterpret_cast<uintptr_t>(context);
    if (line!=mt_ack%4 || !rtos::hardware_post(line)) mt_done=0xbad;
    mt_ack=mt_ack+1;
}
volatile unsigned preemptions;
volatile unsigned transfers;
#else
void normal(void*) { mt_ack=mt_ack+1; }
#endif
void run(void* argument) {
    const unsigned id=reinterpret_cast<uintptr_t>(argument);
    uint32_t expected=0x27510000u+id;
    // Keep a live callee-saved value across yields and timer interrupts.
    register uint32_t live asm("s4")=expected;
    mt_ready=1;
#if defined(RTOS_MT62_PI_TEST)
    // Owner starts at 3. The waiter raises a third task to 128 before
    // donating 255. That third task must only run after the release.
    static volatile unsigned phase;
    const auto start=rtos::hardware_task_cycles();
    if (id==0) {
        if (!rtos::hardware_mutex_lock() || rtos::hardware_mutex_lock() ||
            !rtos::set_priority(workers[1],255) || phase!=1) { mt_done=0xbad; return; }
        phase=2;
        if (!rtos::hardware_mutex_unlock() || phase!=4 ||
            !rtos::set_priority(workers[0],2)) { mt_done=0xbad; return; }
    } else if (id==1) {
        if (!rtos::set_priority(workers[2],128) || rtos::hardware_mutex_unlock()) {
            mt_done=0xbad; return;
        }
        phase=1;
        if (!rtos::hardware_mutex_lock() || phase!=2 || !rtos::hardware_mutex_unlock()) {
            mt_done=0xbad; return;
        }
        phase=3;
        if (!rtos::set_priority(workers[1],2)) { mt_done=0xbad; return; }
    } else if (id==2) {
        if (phase!=3) { mt_done=0xbad; return; }
        phase=4;
        if (!rtos::set_priority(workers[2],2)) { mt_done=0xbad; return; }
    }
    if (!start || rtos::hardware_task_cycles()<=start) { mt_done=0xbad; return; }
#endif
#if RTOS_MT69 && !defined(RTOS_MT6_STRESS)
    if (id==0) {
        for (unsigned k=0;k<24;++k) {
            if (k==1 && !rtos::set_priority(workers[0],255)) { mt_done=0xbad; return; }
            if (!rtos::hardware_take(k%4,8) || mt_ack!=k+1) { mt_done=0xbad; return; }
            // Observable application endpoint after the reservation is consumed.
            mt_ready=k+2;
            if (rtos::hardware_take(k%4)) { mt_done=0xbad; return; }
        }
        completed69=1;
        if (!rtos::set_priority(workers[0],2)) { mt_done=0xbad; return; }
    } else {
        while (!mt_ack) asm volatile("" : "+r"(live));
        rtos::yield();
        while (!completed69) asm volatile("" : "+r"(live));
    }
#elif defined(RTOS_MT6_STRESS)
    if (id==0) {
        if (!rtos::set_priority(workers[0],255)) { mt_done=0xbad; return; }
        // The bench holds off the first four-pin group until this task
        // blocks. Source zero must grant the token from its ISR.
        if (!rtos::hardware_take(0,8)) { mt_done=0xbad; return; }
        for (unsigned epoch=1;epoch<=16;++epoch) {
            const auto start=rtos::ticks();
            if (!rtos::sleep_for(1) || rtos::ticks()==start) { mt_done=0xbad; return; }
            if (epoch<16) preemptions=epoch;
        }
        // No other consumer exists. Every acknowledged source must
        // account for exactly six tokens, including simultaneous requests.
        for (unsigned slot=0;slot<4;++slot) {
            for (unsigned j=slot==0 ? 1u : 0u;j<6;++j)
                if (!rtos::hardware_take(slot)) { mt_done=0xbad; return; }
            if (rtos::hardware_take(slot)) { mt_done=0xbad; return; }
        }
        if (rtos::hardware_take(0,2)) { mt_done=0xbad; return; }
        preemptions=16;
        for (unsigned n=0;n<64;++n) {
            if (!rtos::hardware_take(n%4,8)) { mt_done=0xbad; return; }
            // Reuse the start mailbox after all IRQs for an observable
            // application marker, independent of scheduler internals.
            mt_ready=n+2;
            transfers=n+1;
        }
        if (!rtos::set_priority(workers[0],2)) {
            mt_done=0xbad; return;
        }
    } else if (id==1) {
        // No ECALL here. Only hardware preemption can resume worker 0.
        while (preemptions<16) asm volatile("" : "+r"(live));
        // The higher-priority receiver must run before post returns.
        for (unsigned n=0;n<64;++n)
            if (!rtos::hardware_post(n%4) || transfers!=n+1 || rtos::hardware_take(n%4)) {
                mt_done=0xbad; return;
            }
    }
#endif
#if defined(RTOS_MT_BURST)
    // First challenge incumbent retention at equal priority. Then verify
    // eight priority handoffs, with each level acknowledged before return.
    if (id==0) {
        if (!rtos::wait_external(8) || mt_ack!=1 || !rtos::set_priority(workers[id],255)) {
            mt_done=0xbad; return;
        }
        for (unsigned i=2;i<=9;++i) {
            if (!rtos::wait_external(8) || mt_ack!=i) { mt_done=0xbad; return; }
            // Mark application progress after both wait return and device ACK.
            mt_ready=i;
        }
        if (!rtos::set_priority(workers[id],2)) { mt_done=0xbad; return; }
    }
#endif
#if defined(RTOS_MT4_EVENTS)
    // Normal MEIP releases all current event waiters. The independent
    // stackless route must leave them sleeping until the timer expires.
    if (id==0) {
        if (rtos::wait_external(0) || rtos::wait_external(0x80000000u) ||
            !rtos::set_priority(workers[id],255)) { mt_done=0xbad; return; }
        const auto start=rtos::ticks();
        if (!rtos::wait_external(3) ||
            (mt_fast_enabled ? rtos::ticks()-start<3 : mt_ack==0) ||
            !rtos::set_priority(workers[id],2)) { mt_done=0xbad; return; }
    }
#endif
#if defined(RTOS_MT_BUSY)
    // Keep both workers runnable. The completion sentinel must exceed
    // every progress value so an unfinished peer cannot look finished.
    constexpr unsigned iterations=256;
#else
    constexpr unsigned iterations=64;
#endif
    for (unsigned i=1;i<=(id<2 ? iterations : 8u);++i) {
#if RTOS_MT3_CHECK && RTOS_SYNC && !defined(RTOS_MT3_FULL)
        // Force a priority inversion of the ready order while dispatch is
        // deferred. No other worker may run until the final unlock. Vary
        // both priority endpoints to exercise the full unsigned range.
        if (i%16==3) {
            rtos::PreemptLock outer;
            const unsigned before=progress[1-id];
            {
                rtos::PreemptLock inner;
                if (!outer.acquired() || !inner.acquired() ||
                    !rtos::set_priority(workers[id],0)) { mt_done=0xbad; return; }
                rtos::yield();
            }
            if (progress[1-id]!=before || rtos::sleep_for(1)) { mt_done=0xbad; return; }
        }
        if ((i%16==4 || i%16==5) && !rtos::set_priority(workers[id],i%16==4 ? 255 : 2)) {
            mt_done=0xbad;
            return;
        }
#endif
        expected=expected*33u+i;
        live=live*33u+i;
        asm volatile("" : "+r"(live));
        progress[id]=i;
#if defined(RTOS_MT_BUSY)
        rtos::yield();
#else
        if (i%8==0) rtos::sleep_for(1);
        else rtos::yield();
#endif
        asm volatile("" : "+r"(live));
        if (live!=expected) { mt_done=0xbad; return; }
    }
    // Publish completion only after all workers validated their final return.
    progress[id]=iterations+1;
    for (unsigned peer=0;peer<count;++peer) if (progress[peer]!=iterations+1) return;
    if (!mt_done) mt_done=0x600d;
}
}
extern "C" int main() {
    for (unsigned i=0;i<count;++i)
        if (!rtos::create(workers[i],run,reinterpret_cast<void*>(i),2,stacks[i])) return 1;
#if defined(RTOS_MT62_PI_TEST)
    if (!rtos::set_priority(workers[0],3) || rtos::hardware_mutex_lock() ||
        rtos::hardware_mutex_unlock()) return 3;
#endif
    (void)mt_fast_enabled; // Keep the same test control word in the RAM image.
#if defined(RTOS_MT6_STRESS) || RTOS_MT69
    if (rtos::hardware_take(4) || rtos::hardware_post(4) ||
        rtos::register_external_irq(4,normal,nullptr)) return 2;
    for (unsigned line=0;line<4;++line)
        if (!rtos::register_external_irq(line,normal,reinterpret_cast<void*>(line))) return 2;
#else
    if (!rtos::register_external_irq(normal)) return 2;
#endif
#if RTOS_MT2_BANKS
#if RTOS_MT69
    if (mt_fast_enabled) asm volatile("csrw 0x7e6,%0" :: "r"(&mt_vectors) : "memory");
#elif defined(RTOS_MT68_VECTOR)
    if (mt_fast_enabled) asm volatile("csrw 0x7e5,%0" :: "r"(&mt_vectors) : "memory");
#else
    if (mt_fast_enabled) asm volatile("csrw 0x7c5,%0" :: "r"(&mt_fast) : "memory");
#endif
#endif
    rtos::start(50000000,1000);
}
