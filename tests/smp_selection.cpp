/** Independent eligibility and maximum-priority oracle for the shared registry.
 * Replay seed 0x4E585254. Only the scheduling decision is modeled here. */
#include "scheduler.hpp"
#include <cassert>
#include <random>

int main() {
    std::mt19937 random(0x4E585254);
    rtos::detail::Scheduler scheduler;
    rtos::Thread tasks[RTOS_MAX_THREADS]{};
    for (auto& task : tasks) assert(scheduler.add(task));
    for (unsigned trial = 0; trial < 20000; ++trial) {
        for (auto& task : tasks) {
            task.state = random()%3 ? rtos::State::ready : rtos::State::sleeping;
            task.priority = static_cast<uint8_t>(random()%8);
            task.affinity = static_cast<uint8_t>(1 + random()%3);
            task.dispatched = false;
        }
        for (unsigned cpu = 0; cpu < 2; ++cpu) {
            int highest = -1;
            for (const auto& task : tasks) {
                if (task.state != rtos::State::ready || task.dispatched) continue;
                if (task.affinity == (cpu ? 1 : 2)) continue;
                if (task.priority > highest) highest = task.priority;
            }
            auto* selected = scheduler.pick(&tasks[random()%RTOS_MAX_THREADS], random()%2, cpu);
            assert((selected == nullptr) == (highest < 0));
            if (!selected) continue;
            assert(selected->state == rtos::State::ready && !selected->dispatched);
            assert(selected->priority == highest && (selected->affinity & (1u<<cpu)));
            selected->dispatched = true;
        }
    }
}
