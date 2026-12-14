// NXR-MT6-006. Exercise only the RV32 scheduler on QEMU virt. Custom
// register-bank instructions are deliberately outside this reference test.
#include "scheduler.hpp"

using namespace rtos;
using detail::Scheduler;
constexpr unsigned slots=Scheduler::capacity;

// QEMU virt enters RAM at 0x80000000. Use a private stack one MiB above
// the image and terminate via the test device, independently of NexRT.
asm(".text\n.global _start\n_start:\nli sp,0x80100000\ntail check_choice");
[[noreturn]] static void finish(bool pass) {
    for (auto p=pass ? "PASS MT63\n" : "FAIL MT63\n"; *p; ++p)
        *reinterpret_cast<volatile unsigned char*>(0x10000000)=*p;
    *reinterpret_cast<volatile unsigned*>(0x100000)=pass ? 0x5555 : 0x13333;
    for (;;) asm volatile("wfi");
}

extern "C" [[noreturn]] void check_choice() {
    Scheduler tasks{};
    Thread pool[slots+1]{};
    uint32_t state=0x6331u+slots;
    auto draw=[&]() {
        state^=state<<13;
        state^=state>>17;
        state^=state<<5;
        return state;
    };
    for (unsigned i=0;i<slots;++i) {
        if (!tasks.add(pool[i])) finish(false);
        Scheduler::residents[i]=&pool[i];
    }
    for (unsigned round=0;round<100000;++round) {
        // Exercise idle, absent and registered incumbents. Alternate dense
        // ties with the full priority range, including zero and 255.
        const auto old=draw()%(slots+2);
        auto* previous=old>slots ? nullptr : &pool[old];
        const auto owner=draw()%(slots+1);
        Scheduler::holder=owner==slots ? nullptr : &pool[owner];
        Scheduler::donors=owner==slots ? 0 : draw() & ((1u<<slots)-1) & ~(1u<<owner);
        unsigned boost=0;
        uint8_t original[slots];
        for (unsigned i=0;i<slots;++i) {
            pool[i].state=(draw()%4 && round%31) ? State::ready : State::sleeping;
            pool[i].priority=draw() & (round%2 ? 255u : 3u);
            if ((Scheduler::donors & (1u<<i)) && pool[i].priority>boost)
                boost=pool[i].priority;
            const auto j=draw()%(i+1);
            original[i]=static_cast<uint8_t>(i);
            const auto temp=original[j];
            original[j]=original[i];
            original[i]=temp;
        }
        // Independent composite score. Highest priority wins, followed
        // by incumbent retention and finally earliest position.
        unsigned best=0;
        Thread* expected=nullptr;
        for (unsigned rank=0;rank<slots;++rank) {
            const auto id=tasks.order[rank]=original[rank];
            auto& t=pool[id];
            if (t.state!=State::ready) continue;
            const unsigned weight=id==owner && boost>t.priority ? boost : t.priority;
            const unsigned score=(weight<<6) | ((id==old ? 1u : 0u)<<5) | (slots-rank);
            if (score>best) { best=score; expected=&t; }
        }
        if (tasks.pick(previous,false)!=expected) finish(false);
        for (unsigned i=0;i<slots;++i)
            if (tasks.order[i]!=original[i]) finish(false);
    }
    finish(true);
}
