#pragma once
// Fixed single-hart MT4. Only bank zero can publish readiness commands.
#include "mt3.hpp"

namespace rtos::port {
// One priority update can precede a synchronous trap. Ordinary interrupts
// are masked across the update and ECALL. The fast vector cannot call NexRT.
inline constinit Thread* mt4_changed{};
inline constinit uint32_t mt4_waiting{};

#if RTOS_MT6
// The local mask covers the failed take through the sleeping ECALL.
// Only that trap consumes the pending channel. Reservations persist
// independently until their owning task next runs.
inline constinit unsigned mt6_arm_channel{};
#if RTOS_MT62
// Duplicate grants are rejected at retirement before a task may resume.
inline constexpr uint32_t mt6_reserved=0;
#else
inline constinit uint32_t mt6_reserved{};
#endif

#if RTOS_MT64
// One masked poll per bank-zero timer entry. Success freezes the same
// source register as MEIP without replacing the interrupted task PC.
inline bool mt64_claim_late() {
    unsigned taken;
    asm volatile("csrrwi %0,0x7e1,1" : "=r"(taken) :: "memory");
    return taken != 0;
}
#endif

#if RTOS_MT65
// Final serialized check before selecting a bank. No blocking ECALLs.
inline bool mt65_claim_before_select() {
    unsigned taken;
    asm volatile("csrrwi %0,0x7e2,1" : "=r"(taken) :: "memory");
    return taken != 0;
}
#endif

// Frozen at ordinary or timer-side acceptance. Only line zero owns wait_external.
inline unsigned mt6_claim() {
    unsigned line;
    asm volatile("csrr %0,0x7d5" : "=r"(line));
    return line;
}
#endif

inline uint32_t mt4_bit(const Thread& t) {
    return uint32_t{1} << (t.resident_bank-1);
}

inline void mt4_priority(const Thread& t) {
    const uint32_t descriptor=(uint32_t{t.priority}<<5)|(t.resident_bank-1);
    asm volatile("csrw 0x7c7,%0" :: "r"(descriptor) : "memory");
}

// Write one transition for the outgoing bank, then mirror only newly
// runnable threads. Checked builds independently expire the software waits.
inline Thread* mt4_dispatch(detail::Scheduler& tasks, Thread* current,
                            bool rotate, bool external) {
#if RTOS_MT6
    external=external && mt6_claim()==0;
#endif
    if (!current) {
        for (unsigned i=0;i<tasks.count;++i) mt4_priority(*tasks.threads[i]);
        const uint32_t initial=(uint32_t{1}<<tasks.count)-1;
        asm volatile("csrw 0x7ca,%0" :: "r"(initial) : "memory");
    } else if (current->state==State::sleeping) {
        if (mt4_waiting & mt4_bit(*current))
            asm volatile("csrw 0x7d0,%0" :: "r"(current->wake) : "memory");
        else
            asm volatile("csrw 0x7cb,%0" :: "r"(current->wake) : "memory");
#if RTOS_MT6
        if (mt6_arm_channel) {
            asm volatile("csrw 0x7d7,%0" :: "r"(mt6_arm_channel-1) : "memory");
            mt6_arm_channel=0;
        }
#endif
    } else if (current->state==State::finished) {
        asm volatile("csrw 0x7cc,zero" ::: "memory");
    }
    if (mt4_changed) {
        mt4_priority(*mt4_changed);
        mt4_changed=nullptr;
    }
    if (external) asm volatile("csrw 0x7cf,zero" ::: "memory");
    uint32_t ready;
#if RTOS_MT67
    // At this serialized snapshot no mirror or selection is committed yet.
    // A redirect restarts selection with the same rotation as 0x7c8.
    const uint32_t command=rotate ? 0x80000000u : 0u;
    asm volatile("csrrw %0,0x7e4,%1" : "=r"(ready) : "r"(command) : "memory");
#else
    asm volatile("csrr %0,0x7ce" : "=r"(ready) :: "memory");
#endif
    if (ready>>tasks.count) halt();
#if RTOS_MT3_CHECK
    uint32_t expected=0;
    for (unsigned i=0;i<tasks.count;++i) {
        auto& t=*tasks.threads[i];
        const uint32_t bit=uint32_t{1}<<i;
        if (external && (mt4_waiting & bit)) t.state=State::ready;
        if (t.state==State::ready) expected|=bit;
    }
    if (ready!=expected) halt();
#else
    for (uint32_t woke=ready & ~mt3_ready;woke;woke&=woke-1)
        tasks.threads[__builtin_ctz(woke)]->state=State::ready;
#endif
    mt4_waiting &= ~ready;
    mt3_ready=ready;
    return mt3_select(tasks,ready,rotate);
}
} // namespace rtos::port
