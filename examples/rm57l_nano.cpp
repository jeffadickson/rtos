/** @file
 * @brief Minimal lockstep NexRT baseline for TI Hercules LAUNCHXL2-RM57L.
 */
#include "rtos.hpp"
#include "rm57l_hw.hpp"
#include "rm57l_regs.hpp"

namespace {

static rtos::Thread worker_a, worker_b;
static rtos::Stack<1024> stack_a, stack_b;
static volatile uint32_t count_a{}, count_b{};

void put_u32(uint32_t v) {
    char buf[12];
    int i = 0;
    if (v == 0u) buf[i++] = '0';
    while (v > 0u) { buf[i++] = static_cast<char>('0' + (v % 10u)); v /= 10u; }
    while (i > 0) rm57l::console_write_byte(static_cast<uint8_t>(buf[--i]));
}

void task_a(void*) {
    rm57l::console_puts("\nNexRT rm57l-nano (Hercules Lockstep Cortex-R5F, RTI 1 MHz)\n");
    for (;;) {
        count_a = count_a + 1u;
        rm57l::console_puts("hb a="); put_u32(count_a);
        rm57l::console_puts(" b="); put_u32(count_b);
        rm57l::console_puts(" tk="); put_u32(rtos::ticks());
        rm57l::console_puts("\n");
        (void)rtos::sleep_for(1000u);
    }
}

void task_b(void*) {
    for (;;) {
        count_b = count_b + 1u;
        (void)rtos::sleep_for(250u);
    }
}

} // namespace

extern "C" int main() {
    if (!rtos::create(worker_a, task_a, nullptr, 2u, stack_a, "hb")) return 1;
    if (!rtos::create(worker_b, task_b, nullptr, 1u, stack_b, "cnt")) return 1;
    rtos::start(rm57l::kRtiFrcHz, 1000u);
}
