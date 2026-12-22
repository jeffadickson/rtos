/** @file
 * @brief Minimal single-core NexRT baseline for NXP FRDM-MCXN947 (Cortex-M33).
 */
#include "rtos.hpp"
#include "mcxn947_hw.hpp"
#include "mcxn947_regs.hpp"

namespace {

static rtos::Thread worker_a, worker_b;
static rtos::Stack<1024> stack_a, stack_b;
static volatile uint32_t count_a{}, count_b{};

void put_u32(uint32_t v) {
    char buf[12];
    int i = 0;
    if (v == 0u) buf[i++] = '0';
    while (v > 0u) { buf[i++] = static_cast<char>('0' + (v % 10u)); v /= 10u; }
    while (i > 0) mcxn947::console_write_byte(static_cast<uint8_t>(buf[--i]));
}

void task_a(void*) {
    mcxn947::console_puts("\nNexRT mcxn947-nano (Cortex-M33 @ 150 MHz)\n");
    for (;;) {
        count_a = count_a + 1u;
        mcxn947::console_puts("hb a="); put_u32(count_a);
        mcxn947::console_puts(" b="); put_u32(count_b);
        mcxn947::console_puts(" tk="); put_u32(rtos::ticks());
        mcxn947::console_puts("\n");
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
    rtos::start(mcxn947::kOstimerHz, 1000u);
}
