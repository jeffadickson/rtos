/** @file
 * @brief Host deterministic verification of RTOS_TIMER_64=0 (wrap-safe 32-bit timer)
 *        and RTOS_THREAD_NAMES=0 (compact TCB without diagnostic name pointer).
 */
#include "kernel.cpp"
#include <cassert>
#include <type_traits>

static_assert(std::is_same_v<rtos::TimeCycles, uint32_t>,
              "RTOS_TIMER_64=0 must define TimeCycles as uint32_t");
static_assert(sizeof(rtos::TimeCycles) == 4u);

namespace {
struct FullThreadLayoutRef {
    uint32_t* context;
    rtos::Entry entry;
    void* argument;
    rtos::Tick wake;
    uint8_t priority;
    uint8_t preemption_threshold;
    rtos::State state;
    const char* name;
    uintptr_t stack_begin;
    size_t stack_bytes;
};
static_assert(sizeof(rtos::Thread) < sizeof(FullThreadLayoutRef),
              "RTOS_THREAD_NAMES=0 must omit Thread::name from TCB storage");

rtos::Thread g_t{};
rtos::Stack<1024> g_stk{};
void task_fn(void*) {}
} // namespace

int main() {
    using namespace rtos;

    // Wrap-safe 32-bit elapsed_ticks() arithmetic across 0xFFFFFFFFu -> 0u.
    assert(detail::elapsed_ticks(uint32_t{99u}, uint32_t{100u}, uint32_t{10u}) == 0u);
    assert(detail::elapsed_ticks(uint32_t{100u}, uint32_t{100u}, uint32_t{10u}) == 1u);
    assert(detail::elapsed_ticks(uint32_t{135u}, uint32_t{100u}, uint32_t{10u}) == 4u);
    assert(detail::elapsed_ticks(uint32_t{0xFFFFFFEFu}, uint32_t{0xFFFFFFF0u}, uint32_t{16u}) == 0u);
    assert(detail::elapsed_ticks(uint32_t{0xFFFFFFF0u}, uint32_t{0xFFFFFFF0u}, uint32_t{16u}) == 1u);
    assert(detail::elapsed_ticks(uint32_t{0x00000030u}, uint32_t{0xFFFFFFF0u}, uint32_t{16u}) == 5u);

    // Boot near 32-bit wraparound and verify sleep_for + tick wrap cleanly.
    assert(create(g_t, &task_fn, nullptr, 10u, g_stk, "ignored"));
    port::clock = 0xFFFFFFE0ULL;
    try { start(1000u, 100u); } catch (port::Switch&) {}
    port::defer_switch = true;
    assert(rtos_trap(nullptr, 11u) == g_t.context);
    assert(timer_cycles() == 0xFFFFFFE0u);
    assert(port::compare == 0xFFFFFFEAU);

    assert(sleep_for(3u));
    auto* idle_frame = rtos_trap(g_t.context, 11u);
    assert(g_t.state == State::sleeping && idle_frame != g_t.context);

    // Advance clock past 0xFFFFFFFFu across 4 ticks (late = 0x00000008 - 0xFFFFFFEA = 30 -> 4 ticks).
    port::clock = 0x100000008ULL;
    assert(rtos_trap(idle_frame, 15u) == g_t.context);
    assert(ticks() == 4u);
    assert(local().deadline == 0x00000012u);
    assert(g_t.state == State::ready);
    assert(timer_cycles() == 0x00000008u);

    // Snapshot omits Thread::name cleanly.
    ThreadInfo info{};
    const auto sys = snapshot(&info, 1u);
    assert(sys.written_threads == 1u && info.name == nullptr);

    return 0;
}
