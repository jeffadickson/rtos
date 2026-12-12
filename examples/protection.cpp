/** QEMU-only witness for static guards, user faults and generation-safe reuse.
 * RV32 ends with a deliberate M-mode store into a locked stack sentinel.
 */
#include "rtos_user.hpp"
#include "rtos_thread_pool.hpp"
#include "rtos_init.hpp"
#include "rtos_poll.hpp"
#include "rtos_irq.hpp"
namespace {
using namespace rtos;
constinit Thread tasks[4], supervisor;
constinit UserStack<1024> private_stacks[4];
constinit Stack<4096> supervisor_stack;
constinit ThreadPool<1,1024> workers;
constinit volatile uint32_t sentinel = 0x11223344;
constinit volatile unsigned runs;
[[maybe_unused]] constinit volatile bool testing_guard;

[[noreturn]] void finish(bool ok) {
#if defined(__riscv)
    auto* uart = reinterpret_cast<volatile uint8_t*>(0x10000000);
    for (const char* p = ok ? "PROTECTION PASS\n" : "PROTECTION FAIL\n"; *p; ++p) *uart = *p;
    *reinterpret_cast<volatile uint32_t*>(0x100000) = ok ? 0x5555 : 0x13333;
#else
    register uint32_t op asm("r0") = 4;
    register const char* msg asm("r1") = ok ? "PROTECTION PASS\n" : "PROTECTION FAIL\n";
    asm volatile("bkpt 0xab" : "+r"(op) : "r"(msg) : "memory");
    const uint32_t args[]{0x20026,ok ? 0u : 1u};
    op = 0x20;
    register const uint32_t* address asm("r1") = args;
    asm volatile("bkpt 0xab" : "+r"(op) : "r"(address) : "memory");
#endif
    for (;;) {}
}
void check(bool condition) { if (!condition) finish(false); }
void fatal(Tick, unsigned) {
#if defined(__riscv)
    uint32_t cause, address;
    asm volatile("csrr %0,mcause\ncsrr %1,mtval" : "=r"(cause), "=r"(address));
    finish(testing_guard && cause == 7 && address == reinterpret_cast<uintptr_t>(supervisor_stack.words)
           && supervisor_stack.words[0] == 0x51accede);
#else
    finish(false);
#endif
}

// Each entry is isolated from kernel data and from every other user stack.
RTOS_USER_TEXT void normal(uint32_t arg) {
    volatile uint32_t word = arg;
    const auto before = user::ticks();
    user::yield();
    const bool slept = user::sleep_for(3);
    if (!slept || word != 123 || user::ticks()-before < 3 ||
        user::call(99) != UINT32_MAX || user::sleep_for(0x80000000u))
        for (;;) user::yield();
}
RTOS_USER_TEXT void forbidden_write(uint32_t address) {
    *reinterpret_cast<volatile uint32_t*>(address) = 0;
}
RTOS_USER_TEXT void forbidden_read(uint32_t address) {
    (void)*reinterpret_cast<volatile uint32_t*>(address);
}
void job(void*) {
    uint32_t value{};
    check(wait_notification_at(2,value) == Result::empty);
    check(wait_notification_at(3,value,50) == Result::ok && value == 77);
    check(wait_notification_at(0,value) == Result::ok && value == 7);
    runs = runs + 1;
}
constinit Thread permanent;
constinit Stack<1024> permanent_stack;
constinit volatile unsigned launches;
void repeat(void*) { launches = launches+1; }
#if defined(__riscv) && RTOS_IRQ_LINES > 1
constinit Semaphore tx(0,1);
void uart_ready(void*) {
    *reinterpret_cast<volatile uint8_t*>(0x10000001) = 0;
    check(tx.release_from_isr() == Result::ok);
}
#endif
void monitor(void*) {
    check(launches == 1);
    {
        PreemptLock deferred;
        check(deferred.acquired() && restart(permanent) == Result::ok && launches == 1);
        const auto now = ticks();
        while (ticks()==now) {} // Verify timer IRQ progress without thread preemption.
        check(launches == 1);
    }
    check(launches == 2);
#if defined(__riscv) && RTOS_IRQ_LINES > 1
    PollSet<2> ready;
    EventFlags unused;
    size_t index{};
    check(ready.add(unused,1)==Result::ok && ready.add(tx)==Result::ok);
    *reinterpret_cast<volatile uint8_t*>(0x10000001) = 2; // 16550 THRE interrupt
    check(ready.wait(index,50)==Result::ok && index==1 && tx.acquire()==Result::ok);
#endif
    sleep_for(6);
    check(tasks[0].state == State::finished && sentinel == 0x11223344);
    for (unsigned i=1; i<4; ++i) {
        check(tasks[i].state == State::quarantined);
        const uintptr_t expected = i==3 ? reinterpret_cast<uintptr_t>(&private_stacks[0].words[64])
                                        : reinterpret_cast<uintptr_t>(&sentinel);
        check(tasks[i].fault_address_valid && tasks[i].fault_address==expected);
#if defined(__riscv)
        check(tasks[i].fault_cause == (i == 2 ? 5u : 7u));
#else
        check(tasks[i].fault_cause == 4);
#endif
    }
    decltype(workers)::Handle h{};
    check(workers.spawn(h,job,nullptr,5) == Result::ok);
    for (unsigned i=0; i<32; ++i) {
        const auto old = h;
        check(workers.reclaim(h) == Result::busy);
        check(workers.notify(h,7) == Result::ok);
        check(workers.notify(h,19,2) == Result::ok);
        check(workers.notify(h,77,3) == Result::ok);
        check(runs == i+1);
        if (i < 31) check(workers.restart(h,job,nullptr,5) == Result::ok);
        else check(workers.reclaim(h) == Result::ok);
        check(workers.notify(old,1) == Result::invalid);
        check(workers.set_priority(old,9) == Result::invalid);
    }
#if defined(__riscv)
    testing_guard = true;
    *static_cast<volatile uint32_t*>(supervisor_stack.words) = 0;
    finish(false);
#else
    finish(true);
#endif
}
bool reserve() { return workers.reserve(); }
bool hooks() { return register_hooks({nullptr,fatal}); }
constexpr InitStep steps[]{{1,reserve},{2,hooks}};
}

int main() {
    check(initialize_subsystems(steps).status == InitStatus::ok);
    // Invalid registrations must leave the same control block reusable.
    check(!create_user(tasks[0],nullptr,0,3,private_stacks[0]));
    check(!create_user(tasks[0],normal,0,3,private_stacks[0].words+1,512));
    check(!create_user(tasks[0],normal,0,3,private_stacks[0].words,768));
    private_stacks[0].words[64] = 0xfeed1234u;
    check(create_user(tasks[0],normal,123,3,private_stacks[0]));
    check(private_stacks[0].words[64] != 0xfeed1234u);
    check(create_user(tasks[1],forbidden_write,reinterpret_cast<uintptr_t>(&sentinel),3,private_stacks[1]));
    check(create_user(tasks[2],forbidden_read,reinterpret_cast<uintptr_t>(&sentinel),3,private_stacks[2]));
    check(create_user(tasks[3],forbidden_write,reinterpret_cast<uintptr_t>(&private_stacks[0].words[64]),
                      3,private_stacks[3]));
    check(create(permanent,repeat,nullptr,4,permanent_stack));
#if defined(__riscv) && RTOS_IRQ_LINES > 1
    static Plic plic{reinterpret_cast<volatile uint32_t*>(0x0c000000),
                     reinterpret_cast<volatile uint32_t*>(0x0c002000),
                     reinterpret_cast<volatile uint32_t*>(0x0c200000),7};
    check(register_irq_controller(plic.controller()));
    check(!register_external_irq(0,uart_ready,nullptr,2));
    check(register_external_irq(10,uart_ready,nullptr,2));
#endif
    check(create(supervisor,monitor,nullptr,1,supervisor_stack));
#if defined(__riscv)
    start(10000000);
#else
    start(25000000);
#endif
}
