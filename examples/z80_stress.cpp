/** @file
 * @brief Bounded real-kernel single-hart Zilog Z80 stress simulation.
 *
 * Exercises external IRQ fan-in, callee-saved and full asynchronous IRQ
 * register/shadow-register canaries, masked timer catch-up, 64-bit monotonic
 * counter continuity, interrupt mask preservation across suspension, priority
 * inheritance, owner-dead mutex recovery, contended FIFO/mutex/semaphore IPC,
 * round-robin slicing, direct notifications, Atomics, PreemptLock, optional
 * queued printf logging, and optional tickless idle suppression.
 */
#include "rtos_ipc.hpp"

extern "C" uint8_t rtos_z80_mask_interrupts();
extern "C" void rtos_z80_restore_interrupts(uint8_t state);
extern "C" uint8_t rtos_z80_read_iff();
extern "C" uint8_t rtos_z80_in(uint8_t port);
extern "C" void rtos_z80_out(uint8_t port, uint8_t value);
extern "C" uint8_t rtos_z80_callee_canary(uint8_t inject);
extern "C" uint8_t rtos_z80_irq_canary(uint8_t inject);
extern "C" char rtos_z80_irq_live_begin[];
extern "C" char rtos_z80_irq_live_end[];

#if !RTOS_Z80_STRESS_WITNESS
#error "Z80 stress requires validation witnesses; ordinary applications leave them disabled"
#endif

/// Called by ports/z80/canaries.S while callee-saved IX holds its canary.
extern "C" void rtos_z80_canary_park() { (void)rtos::sleep_for(2u); }

#ifndef RTOS_Z80_STRESS_ROUNDS
#define RTOS_Z80_STRESS_ROUNDS 200u
#endif
#ifndef RTOS_STRESS_QUEUE_CAPACITY
#define RTOS_STRESS_QUEUE_CAPACITY 8
#endif

namespace {

#ifdef RTOS_Z80_TIMER_HZ
constexpr uint32_t kTimerHz = RTOS_Z80_TIMER_HZ;
#else
constexpr uint32_t kTimerHz = 4'000'000u;
#endif
constexpr uint32_t kRounds = RTOS_Z80_STRESS_ROUNDS;
static_assert(kRounds >= 10u && kRounds <= 100000u);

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

uint64_t read_raw_timer() {
    rtos_z80_out(0x20u, 0u);
    uint64_t value = 0u;
    auto* bytes = reinterpret_cast<uint8_t*>(&value);
    bytes[0] = rtos_z80_in(0x20u);
    bytes[1] = rtos_z80_in(0x21u);
    bytes[2] = rtos_z80_in(0x22u);
    bytes[3] = rtos_z80_in(0x23u);
    bytes[4] = rtos_z80_in(0x24u);
    bytes[5] = rtos_z80_in(0x25u);
    bytes[6] = rtos_z80_in(0x26u);
    bytes[7] = rtos_z80_in(0x27u);
    return value;
}

struct Message {
    uint16_t producer;
    uint16_t sequence;
    uint32_t value;
};

static rtos::Thread threads[7];
static rtos::Stack<512> stacks[7];
static rtos::ThreadInfo rows[8];

static rtos::Queue<Message, RTOS_STRESS_QUEUE_CAPACITY> fifo;
static rtos::Queue<Message, 2> timeout_fifo;
static rtos::Semaphore owner_go(0u, 1u), high_go(0u, 1u), medium_go(0u, 1u);
static rtos::Semaphore masked_waiter_go(0u, 1u);
static rtos::Semaphore ping(1u, 1u), pong(0u, 1u), empty(0u, 1u);
static rtos::EventFlags phase, completed, irq_seen;
static rtos::Mutex inheritance, counts, abandoned_mutex;
static rtos::AtomicU32 inherited, inheritance_done, stop_cpu, atomic_counter;
#if RTOS_LOGGING
static rtos::Logger<4, 48> logger;
static uint32_t log_bytes{};
int log_sink(void*, const char*, size_t len) {
    log_bytes += static_cast<uint32_t>(len);
    return static_cast<int>(len);
}
#endif

static uint32_t shared{}, produced{}, consumed{}, cpu_rounds{};
static uint32_t irq_mask_val = 1u;

constexpr uint32_t kBeginStress = 1u;
constexpr uint32_t kOwnerLocked = 2u;
constexpr uint32_t kHighDone = 4u;
constexpr uint32_t kMaskedReady = 8u;
constexpr uint32_t kMaskedDone = 16u;
constexpr uint32_t kOwnerAbandon = 32u;

// ISR witness variables; written only inside serialized callbacks.
static volatile uint32_t live_window_hits{}, first_elapsed{};
static volatile bool catchup_pending{}, counter_seen{}, counter_bad{};
static uint64_t previous_counter{};

void peripheral_isr(void* ctx) {
    rtos_z80_out(0x14u, 0x01u); // W1C acknowledge external IRQ line 0.
    check(irq_seen.set_from_isr(*static_cast<uint32_t*>(ctx)) == rtos::Result::ok, "ISR event set");
}

void low_owner(void*) {
    check(owner_go.acquire(200u) == rtos::Result::ok, "owner start");
    check(inheritance.lock() == rtos::Result::ok, "owner lock");
    ++shared;
    check(phase.set(kOwnerLocked) == rtos::Result::ok, "owner notify");
    const auto info = rtos::snapshot(rows, 8u);
    for (size_t i = 0; i < info.written_threads; ++i) {
        if (rows[i].current) {
            inherited.store((rows[i].priority == 1u && rows[i].effective_priority == 4u) ? 1u : 0u);
        }
    }
    check(inherited.load() == 1u, "missing priority donation");
    check(inheritance.unlock() == rtos::Result::ok, "owner unlock");
    uint32_t bits = 0u;
    check(phase.wait_any(kOwnerAbandon, bits, 500u) == rtos::Result::ok, "owner abandon gate");
    check(abandoned_mutex.lock() == rtos::Result::ok, "abandoned mutex lock");
    // Exit while holding abandoned_mutex to test owner-dead fault propagation.
    rtos::exit();
}

void high_waiter(void*) {
    check(masked_waiter_go.acquire(200u) == rtos::Result::ok, "masked waiter start");
    check(phase.set(kMaskedReady) == rtos::Result::ok, "masked waiter ready");
    check(empty.acquire(4u) == rtos::Result::timeout, "masked waiter expiry");
    check(phase.set(kMaskedDone) == rtos::Result::ok, "masked waiter completion");
    check(high_go.acquire(200u) == rtos::Result::ok, "high start");
    check(inheritance.lock(100u) == rtos::Result::ok, "priority inversion timeout");
    ++shared;
    check(inheritance.unlock() == rtos::Result::ok, "high unlock");
    inheritance_done.store(1u);
    check(phase.set(kHighDone) == rtos::Result::ok, "high completion");
}

static volatile uint32_t hog_acc{};

void cpu_hog(void*) {
    check(medium_go.acquire(200u) == rtos::Result::ok, "medium start");
    uint32_t value = 1u;
    while (!inheritance_done.load()) {
        value = value * 1664525u + 1013904223u;
        hog_acc = value;
    }
    uint32_t bits = 0u;
    check(phase.wait_any(kBeginStress, bits, 500u) == rtos::Result::ok, "CPU start");
    while (!stop_cpu.load()) {
        for (unsigned i = 0; i < 64u; ++i) {
            value = value * 1664525u + 1013904223u;
        }
        hog_acc = value;
        ++cpu_rounds;
    }
    check(completed.set(16u) == rtos::Result::ok, "CPU completion");
}

void producer(void* tag) {
    uint32_t bits = 0u;
    check(phase.wait_any(kBeginStress, bits, 500u) == rtos::Result::ok, "producer start gate");
    const auto id = static_cast<uint16_t>(reinterpret_cast<uintptr_t>(tag));
    uint32_t value = 0x12340000u + id;
    for (uint32_t seq = 1u; seq <= kRounds; ++seq) {
        value = value * 1664525u + 1013904223u + id;
        {
            rtos::LockGuard lock(counts, 200u);
            check(lock.owns_lock(), "producer mutex");
            ++produced;
            if ((seq & 31u) == 0u) rtos::yield();
        }
        check(fifo.send({id, static_cast<uint16_t>(seq), value}, 200u) == rtos::Result::ok, "FIFO send");
        if ((seq & 15u) == 0u) rtos::yield();
    }
    // Exchange semaphore tokens between the two producer threads.
    auto& take = (id == 0u) ? ping : pong;
    auto& give = (id == 0u) ? pong : ping;
    for (uint32_t i = 0u; i < kRounds; ++i) {
        check(take.acquire(200u) == rtos::Result::ok, "semaphore acquire");
        check(give.release() == rtos::Result::ok, "semaphore release");
    }
    check(completed.set(1u << id) == rtos::Result::ok, "producer completion");
}

void consumer(void*) {
    uint32_t bits = 0u;
    check(phase.wait_any(kBeginStress, bits, 500u) == rtos::Result::ok, "consumer start gate");
    uint16_t seq[2]{};
    uint32_t vals[2]{0x12340000u, 0x12340001u};
    for (uint32_t i = 0u; i < kRounds * 2u; ++i) {
        Message msg{};
        check(fifo.receive(msg, 200u) == rtos::Result::ok, "FIFO receive");
        check(msg.producer < 2u, "FIFO producer ID");
        const auto id = msg.producer;
        check(msg.sequence == ++seq[id], "FIFO sequence");
        vals[id] = vals[id] * 1664525u + 1013904223u + id;
        check(msg.value == vals[id], "FIFO payload corruption");
        rtos::LockGuard lock(counts, 200u);
        check(lock.owns_lock(), "consumer mutex");
        ++consumed;
    }
    check(seq[0] == kRounds && seq[1] == kRounds, "FIFO conservation");
    uint32_t note = 0u;
    check(rtos::wait_notification(note, 200u) == rtos::Result::ok && note == 0x5A01u, "direct notify");
    check(completed.set(4u) == rtos::Result::ok, "consumer completion");
}

void coordinator(void*) {
    // 1) External IRQ line 0 + post-start registration seal.
    check(!rtos::register_external_irq(0u, peripheral_isr, &irq_mask_val), "IRQ seal");
    rtos_z80_out(0x13u, 0x01u); // Software-pend external IRQ line 0.
    uint32_t observed = 0u;
    check(irq_seen.wait_all(1u, observed, 10u) == rtos::Result::ok && observed == 1u, "external IRQ fan-in");
    put_str("PASS: external IRQ line 0\n");

    // 2) Callee-saved IX and full main/index/shadow-register IRQ canaries.
    check(rtos_z80_callee_canary(0u) == 1u, "callee IX canary");
    check(rtos_z80_callee_canary(1u) == 0u, "callee IX negative probe");
    check(rtos_z80_irq_canary(1u) == 0u, "IRQ reg D negative probe");
    check(rtos_z80_irq_canary(2u) == 0u, "IRQ flags negative probe");
    check(rtos_z80_irq_canary(3u) == 0u, "IRQ shadow HL' negative probe");
    live_window_hits = 0u;
    const auto canary_before = rtos::ticks();
    check(rtos_z80_irq_canary(0u) == 1u, "IRQ register/shadow canary");
    check(rtos::ticks() != canary_before, "IRQ canary spanned no tick");
    check(live_window_hits > 0u, "no IRQ inside live register window");
    put_str("PASS: register and shadow-register canaries\n");

    // 3) Masked timer catch-up & 64-bit monotonic counter continuity.
    const uint32_t period = kTimerHz / RTOS_TICK_HZ;
    check(masked_waiter_go.release() == rtos::Result::ok, "masked waiter release");
    check(phase.wait_any(kMaskedReady, observed, 100u) == rtos::Result::ok, "masked waiter ready");
    for (unsigned i = 0u; i < 3u && empty.snapshot().waiters != 1u; ++i) {
        check(rtos::sleep_for(1u), "wait for masked waiter enrollment");
    }
    check(empty.snapshot().waiters == 1u, "masked waiter not blocked");
    const uint8_t prev_mask = rtos_z80_mask_interrupts();
    const auto catchup_before = rtos::ticks();
    const uint64_t t0 = read_raw_timer();
    while (read_raw_timer() - t0 < uint64_t{period} * 5ULL) {
        asm volatile("nop");
    }
    check(rtos::ticks() == catchup_before, "masked timer tick delivered");
    first_elapsed = 0u;
    catchup_pending = true;
    rtos_z80_restore_interrupts(prev_mask);
    while (catchup_pending) {
        check(read_raw_timer() - t0 < uint64_t{period} * 20ULL, "timer catch-up deadline");
    }
    check(first_elapsed >= 5u, "missed periods not accounted");
    check(empty.snapshot().waiters == 0u, "catch-up did not expire waiter");
    check(phase.wait_any(kMaskedDone, observed, 100u) == rtos::Result::ok, "expired peer did not resume");
    check(counter_seen && !counter_bad, "64-bit timer monotonicity lost");
    put_str("WITNESS: live_hits=");
    put_u32(live_window_hits);
    put_str(" first_elapsed=");
    put_u32(first_elapsed);
    put_str(" ticks=");
    put_u32(rtos::ticks());
    put_str("\n");
    put_str("PASS: masked timer catch-up and counter continuity\n");

    // 4) Interrupt mask preservation across API calls and suspension.
    check(rtos_z80_read_iff() == 1u, "initial IFF state");
    rtos::StackUsage masked_usage{};
    (void)rtos_z80_mask_interrupts();
    check(rtos::stack_usage(threads[0], masked_usage, 64u) && rtos_z80_read_iff() == 0u,
          "stack_usage altered masked IFF");
    const auto masked_before = rtos::ticks();
    check(empty.acquire(2u) == rtos::Result::timeout && rtos_z80_read_iff() == 0u,
          "suspension altered masked IFF");
    check(static_cast<rtos::Tick>(rtos::ticks() - masked_before) >= 2u, "ticks stalled on peers");
    rtos_z80_restore_interrupts(1u);
    check(rtos_z80_read_iff() == 1u, "IFF restore unwind");

    // Finite timeouts, FIFO bounds, semaphore overflow, and priority inheritance.
    Message unchanged{9u, 8u, 7u};
    check(timeout_fifo.receive(unchanged, 2u) == rtos::Result::timeout && unchanged.value == 7u, "empty FIFO timeout");
    check(timeout_fifo.send({0u, 1u, 11u}) == rtos::Result::ok, "FIFO fill 1");
    check(timeout_fifo.send({0u, 2u, 22u}) == rtos::Result::ok, "FIFO fill 2");
    check(timeout_fifo.send({0u, 3u, 33u}) == rtos::Result::full, "FIFO full");
    check(timeout_fifo.send({0u, 3u, 33u}, 2u) == rtos::Result::timeout, "full FIFO timeout");
    check(timeout_fifo.receive(unchanged) == rtos::Result::ok && unchanged.value == 11u, "FIFO pop 1");
    check(timeout_fifo.receive(unchanged) == rtos::Result::ok && unchanged.value == 22u, "FIFO pop 2");
    check(empty.acquire(2u) == rtos::Result::timeout, "semaphore timeout");
    check(empty.release() == rtos::Result::ok && empty.release() == rtos::Result::overflow, "semaphore max");
    check(empty.acquire() == rtos::Result::ok, "semaphore drain");
    check(phase.wait_any(0x80000000u, observed, 2u) == rtos::Result::timeout, "event timeout");

    check(owner_go.release() == rtos::Result::ok, "release owner");
    check(phase.wait_any(kOwnerLocked, observed, 100u) == rtos::Result::ok, "owner locked");
    check(high_go.release() == rtos::Result::ok, "release high");
    check(medium_go.release() == rtos::Result::ok, "release medium");
    check(phase.wait_any(kHighDone, observed, 200u) == rtos::Result::ok, "inheritance done");
    check(shared == 2u && inherited.load() == 1u, "inheritance result");
    put_str("PASS: finite timeouts, FIFO limits, priority inheritance\n");

    // 5) Owner-dead mutex recovery, PreemptLock, Atomics, and contended IPC stress.
    check(phase.set(kOwnerAbandon) == rtos::Result::ok, "owner abandon release");
    bool dead = false;
    for (unsigned i = 0u; i < 50u; ++i) {
        if (abandoned_mutex.snapshot().owner_dead) {
            dead = true;
            break;
        }
        check(rtos::sleep_for(1u), "wait for owner exit");
    }
    check(dead && abandoned_mutex.lock() == rtos::Result::owner_dead, "expected owner_dead");
    check(abandoned_mutex.recover_after_quiescence() == rtos::Result::ok, "mutex recover");

    {
        rtos::PreemptLock plock;
        check(plock.acquired(), "PreemptLock acquire");
        check(!rtos::sleep_for(1u), "sleep forbidden under PreemptLock");
    }

    uint32_t expected = 0u;
    check(atomic_counter.compare_exchange(expected, 10u) && atomic_counter.fetch_add(5u) == 10u &&
              atomic_counter.load() == 15u,
          "AtomicU32 ops");

    check(phase.set(kBeginStress) == rtos::Result::ok, "begin stress");
    check(rtos::notify(threads[6], 0x5A01u, rtos::NotifyAction::overwrite) == rtos::Result::ok, "notify consumer");
    const auto done = completed.wait_all(1u | 2u | 4u, observed, kRounds * 8u + 1000u);
    if (done != rtos::Result::ok) {
        put_str("PROGRESS: produced=");
        put_u32(produced);
        put_str(" consumed=");
        put_u32(consumed);
        put_str(" done=");
        put_u32(completed.snapshot().bits);
        put_str("\n");
        fail("IPC stress deadline");
    }
    stop_cpu.store(1u);
    check(completed.wait_all(16u, observed, 200u) == rtos::Result::ok, "CPU hog stop");
    check(produced == kRounds * 2u && consumed == kRounds * 2u && cpu_rounds > 0u, "work conservation");
    check(rtos::sleep_for(2u), "grace ticks for worker exit");

#if RTOS_LOGGING
    check(logger.printf("z80log=%lu", static_cast<unsigned long>(produced)).result == rtos::Result::ok, "logger printf");
    check(logger.drain(log_sink, nullptr, 48u) == rtos::Result::ok && log_bytes > 0u, "logger drain");
    put_str("PASS: queued printf logging\n");
#endif

#if RTOS_TICKLESS
    const auto tickless_before = rtos::ticks();
    check(rtos::sleep_for(50u), "tickless sleep");
    const auto tickless_delta = static_cast<rtos::Tick>(rtos::ticks() - tickless_before);
    check(tickless_delta >= 50u, "tickless wake early");
    put_str("PASS: tickless idle wake delta=");
    put_u32(tickless_delta);
    put_str("\n");
#endif

    // 6) Final snapshot, guard checks, and stack watermark report.
    const auto info = rtos::snapshot(rows, 8u);
    check(info.required_threads == 8u && info.written_threads == 8u, "snapshot thread count");
    put_str("SUMMARY: ticks=");
    put_u32(info.ticks);
    put_str(" produced=");
    put_u32(produced);
    put_str(" cpu_rounds=");
    put_u32(cpu_rounds);
    put_str(" cycles=");
    put_u32(static_cast<uint32_t>(info.elapsed_cycles));
    put_str("\n");

    for (size_t i = 0; i < info.written_threads; ++i) {
        check(rows[i].guard_ok, "stack guard failed");
        check(rows[i].dispatches > 0u, "zero dispatches");
        rtos::StackUsage usage{};
        check(rtos::stack_usage(*rows[i].id, usage, 512u), "stack_usage");
        put_str("STACK ");
        put_str(rows[i].name ? rows[i].name : "?");
        put_str("=");
        put_u32(usage.used_bytes);
        put_str("/");
        put_u32(usage.capacity_bytes);
        put_str(" disp=");
        put_u32(static_cast<uint32_t>(rows[i].dispatches));
        put_str("\n");
    }

    put_str("Z80_STRESS_PASS\n");
    flush_uart();
    rtos_z80_out(0x01u, 0u);
    for (;;) asm volatile("halt" ::: "memory");
}

} // namespace

extern "C" void rtos_z80_stress_counter(uint64_t now) {
    if (counter_seen && now < previous_counter) counter_bad = true;
    previous_counter = now;
    counter_seen = true;
}

extern "C" void rtos_z80_stress_tick(const uint32_t* frame, uint64_t elapsed) {
    if (catchup_pending) {
        first_elapsed = static_cast<uint32_t>(elapsed);
        catchup_pending = false;
    }
    if (!frame) return;
    const uintptr_t pc = reinterpret_cast<const uint16_t*>(frame)[11];
    const uintptr_t begin = reinterpret_cast<uintptr_t>(rtos_z80_irq_live_begin);
    const uintptr_t end = reinterpret_cast<uintptr_t>(rtos_z80_irq_live_end);
    if (pc >= begin && pc < end) {
        live_window_hits = live_window_hits + 1u;
    }
}

extern "C" int main() {
    if (!rtos::register_external_irq(0u, peripheral_isr, &irq_mask_val)) return 1;
    if (!rtos::create(threads[0], coordinator, nullptr, 5u, stacks[0], "coord")) return 1;
    if (!rtos::create(threads[1], low_owner, nullptr, 1u, stacks[1], "low")) return 1;
    if (!rtos::create(threads[2], high_waiter, nullptr, 4u, stacks[2], "high")) return 1;
    if (!rtos::create(threads[3], cpu_hog, nullptr, 2u, stacks[3], "hog")) return 1;
    if (!rtos::create(threads[4], producer, reinterpret_cast<void*>(0u), 2u, stacks[4], "prod0")) return 1;
    if (!rtos::create(threads[5], producer, reinterpret_cast<void*>(1u), 2u, stacks[5], "prod1")) return 1;
    if (!rtos::create(threads[6], consumer, nullptr, 2u, stacks[6], "cons")) return 1;
    rtos::start(kTimerHz);
}
