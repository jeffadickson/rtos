/** @file
 * @brief Minimal single-hart Zilog Z80 simulation exercising core NexRT scheduling.
 *
 * Uses strictly boot-static storage inside 64 KiB RAM. Reports snapshots and
 * stack watermarks over virtual board console port 0x00 and exits via port 0x01.
 */
#include "rtos.hpp"

extern "C" uint8_t rtos_z80_in(uint8_t port);
extern "C" void rtos_z80_out(uint8_t port, uint8_t value);

namespace {

#ifdef RTOS_Z80_TIMER_HZ
constexpr uint32_t kTimerHz = RTOS_Z80_TIMER_HZ;
#else
constexpr uint32_t kTimerHz = 4'000'000u;
#endif

rtos::Thread worker_thread;
rtos::Thread reporter_thread;
rtos::Stack<512> worker_stack;
rtos::Stack<512> reporter_stack;
rtos::ThreadInfo rows[3];

volatile uint32_t worker_beats{};
volatile bool worker_done{};

void put_char(char ch) {
    while ((rtos_z80_in(0x02u) & 0x01u) == 0u) {}
    rtos_z80_out(0x00u, static_cast<uint8_t>(ch));
}

void put_str(const char* text) {
    while (*text) {
        const char ch = *text++;
#if defined(RTOS_TARGET_TANG20K_Z80) && RTOS_TARGET_TANG20K_Z80
        if (ch == '\n') put_char('\r');
#endif
        put_char(ch);
    }
}

void flush_uart() {
    while ((rtos_z80_in(0x02u) & 0x02u) == 0u) {}
}

void put_u32(uint32_t value) {
    char buf[12]{};
    unsigned at = 10u;
    do {
        buf[--at] = static_cast<char>('0' + (value % 10u));
        value /= 10u;
    } while (value != 0u);
    put_str(buf + at);
}

[[noreturn]] void fail(const char* message) {
    put_str("FAIL: ");
    put_str(message);
    put_str("\n");
    flush_uart();
    rtos_z80_out(0x01u, 1u);
    for (;;) asm volatile("halt" ::: "memory");
}

void check(bool condition, const char* message) {
    if (!condition) fail(message);
}

void worker(void*) {
    rtos::Tick next = rtos::ticks();
    for (uint32_t i = 0; i < 6u; ++i) {
        worker_beats = worker_beats + 1u;
        if (i == 2u) {
            rtos::yield();
        } else if ((i & 1u) == 0u) {
            check(rtos::sleep_for(1u), "worker sleep_for");
        } else {
            check(rtos::sleep_until(next, 2u), "worker sleep_until");
        }
    }
    worker_done = true;
    rtos::exit();
}

void reporter(void*) {
    check(rtos::set_priority(worker_thread, 3u), "raise worker priority");
    for (uint32_t wait = 0; wait < 200u && !worker_done; ++wait) {
        check(rtos::sleep_for(1u), "reporter sleep");
    }
    check(worker_done && worker_beats == 6u, "worker completion");
    check(rtos::sleep_for(1u), "grace tick for exit");

    const auto info = rtos::snapshot(rows, 3u);
    check(info.required_threads == 3u && info.written_threads == 3u, "snapshot count");
    put_str("Z80 nano: ticks=");
    put_u32(info.ticks);
    put_str(" beats=");
    put_u32(worker_beats);
    put_str(" cycles=");
    put_u32(static_cast<uint32_t>(info.elapsed_cycles));
    put_str("\n");

    for (size_t i = 0; i < info.written_threads; ++i) {
        check(rows[i].guard_ok, "stack guard corrupted");
        check(rows[i].dispatches > 0u, "missing dispatches");
        rtos::StackUsage usage{};
        check(rtos::stack_usage(*rows[i].id, usage, 512u), "stack_usage");
        put_str("THREAD ");
        put_str(rows[i].name ? rows[i].name : "?");
        put_str(" prio=");
        put_u32(rows[i].priority);
        put_str(" disp=");
        put_u32(static_cast<uint32_t>(rows[i].dispatches));
        put_str(" stack=");
        put_u32(usage.used_bytes);
        put_str("/");
        put_u32(usage.capacity_bytes);
        put_str(" guard=");
        put_u32(rows[i].guard_ok ? 1u : 0u);
        put_str("\n");
    }

    put_str("Z80_NANO_PASS\n");
    flush_uart();
    rtos_z80_out(0x01u, 0u);
    for (;;) asm volatile("halt" ::: "memory");
}

} // namespace

extern "C" int main() {
    if (!rtos::create(worker_thread, worker, nullptr, 2u, worker_stack, "worker")) return 1;
    if (!rtos::create(reporter_thread, reporter, nullptr, 1u, reporter_stack, "reporter")) return 1;
    rtos::start(kTimerHz);
}
