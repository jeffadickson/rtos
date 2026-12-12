// Same workload on both ports. The harness holds MEIP until the handler
// increments a mailbox. Fast entry never calls C++, blocks or uses the stack.
#include "rtos.hpp"
extern "C" {
volatile uint32_t mt_fast_enabled=1;
volatile uint32_t mt_ack,mt_ready,mt_done;
void mt_fast();
}
#if RTOS_MT2_BANKS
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
rtos::Thread workers[2];
rtos::Stack<1024> stacks[2];
volatile unsigned progress[2];
void normal(void*) { mt_ack=mt_ack+1; }
void run(void* argument) {
    const unsigned id=reinterpret_cast<uintptr_t>(argument);
    uint32_t expected=0x27510000u+id;
    // Keep a live callee-saved value across yields and timer interrupts.
    register uint32_t live asm("s4")=expected;
    mt_ready=1;
    for (unsigned i=1;i<=64;++i) {
        expected=expected*33u+i;
        live=live*33u+i;
        asm volatile("" : "+r"(live));
        progress[id]=i;
        if (i%8==0) rtos::sleep_for(1);
        else rtos::yield();
        asm volatile("" : "+r"(live));
        if (live!=expected) { mt_done=0xbad; return; }
    }
    // Publish completion only after both workers validated their final return.
    progress[id]=65;
    if (progress[1-id]==65 && !mt_done) mt_done=0x600d;
}
}
extern "C" int main() {
    for (unsigned i=0;i<2;++i)
        if (!rtos::create(workers[i],run,reinterpret_cast<void*>(i),2,stacks[i])) return 1;
    (void)mt_fast_enabled; // Keep the same test control word in the RAM image.
    if (!rtos::register_external_irq(normal)) return 2;
#if RTOS_MT2_BANKS
    if (mt_fast_enabled) asm volatile("csrw 0x7c5,%0" :: "r"(&mt_fast) : "memory");
#endif
    rtos::start(50000000,1000);
}
