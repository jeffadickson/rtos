#pragma once
// Deterministic test port. Exceptions observe non-returning firmware edges.
// It models no instruction timings, privilege transitions or register saves.
#include <cstdint>
#include <cstddef>
#if RTOS_CLIC_BASE
#include "rtos_clic.hpp"
#else
#define RTOS_NVIC_LINES 32
#endif
namespace rtos::port {
using InterruptState = unsigned;
struct Halt {};
struct Idle {};
struct Switch {};
inline unsigned mask{}, arms{}, enabled{}, hints{};
inline uint64_t clock{}, compare{};
inline InterruptState mask_interrupts() { return mask++; }
inline void restore_interrupts(unsigned saved) { mask = saved; }
[[noreturn]] inline void halt() { throw Halt{}; }
inline void idle() { if (++hints == 3) throw Idle{}; }
inline uint64_t time_now() { return clock; }
inline void arm(uint64_t deadline) { ++arms; compare = deadline; }
constexpr uint64_t max_tickless_cycles() { return 100; }
inline uint32_t* initialize_context(void* stack, size_t bytes, void(*)()) {
    return static_cast<uint32_t*>(stack) + bytes/4 - 36;
}
inline void install_vector() {}
#if RTOS_CLIC_BASE
inline uint8_t records[RTOS_IRQ_LINES*4]{};
inline void enable_clic(unsigned id,uint8_t level) {
    if (!detail::enable_vector(records,RTOS_IRQ_LINES,id,level)) halt();
}
inline void enable_timer() { enable_clic(7,255); }
#else
inline void enable_timer() {}
#endif
inline void enable_external_irq(unsigned line, uint8_t) { enabled |= 1u << line; }
inline void configure_protection(uintptr_t, size_t) {}
// Lifecycle tests dispatch explicitly after bootstrap so RAII unlocks can return.
inline bool defer_switch{};
inline void reschedule() { if (!defer_switch) throw Switch{}; }
inline bool is_yield(uint32_t cause) { return cause == 11; }
#if RTOS_CLIC_BASE
inline bool is_tick(uint32_t cause) { return cause == 0x80000007u; }
inline bool is_external_irq(uint32_t cause) { return (cause >> 31) && (cause & 4095u) >= 16; }
#else
inline bool is_tick(uint32_t cause) { return cause == 15; }
inline bool is_external_irq(uint32_t cause) { return cause >= 16; }
#endif
inline void resume_after_yield(uint32_t* frame) { frame[32] += 4; }
}
