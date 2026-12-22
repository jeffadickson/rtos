/** @file
 * @brief Flight-safe lockstep Cortex-R5F firmware for TI Hercules LAUNCHXL2-RM57L.
 *
 * Demonstrates:
 *   - .retained BootHandoff & CrashRecord preserved across warm DWWD resets
 *   - CP15 PMSAv7 MPU stack-guard protection (RTOS_HW_PROTECT=1)
 *   - Hardware windowed DWWD wired to hardened rtos::watchdog::Supervisor
 *   - Rich KernelHooks::fatal_report -> HealthManager::record_fatal
 *   - Per-thread execution budget watchdog + starvation detection + trace ring
 *   - ARMv7-R register survival canaries (pos + neg) & ESM health telemetry
 */
#include "rtos.hpp"
#include "rtos_atomic.hpp"
#include "rtos_boot.hpp"
#include "rtos_clock.hpp"
#include "rtos_pool.hpp"
#include "rtos_rm.hpp"
#include "rtos_topic.hpp"
#include "rtos_trace.hpp"
#include "rtos_watchdog.hpp"
#include "rtos_workqueue.hpp"
#include "rm57l_hw.hpp"
#include "rm57l_regs.hpp"

extern "C" uint32_t rtos_r5f_callee_canary(uint32_t inject);
extern "C" uint32_t rtos_r5f_irq_canary(uint32_t inject);
extern "C" void rtos_r5f_canary_park() { (void)rtos::sleep_for(2u); }

namespace {

__attribute__((section(".retained"))) static rtos::boot::BootHandoff g_handoff;
__attribute__((section(".retained"))) static rtos::watchdog::CrashRecord g_crash;

static rtos::boot::HealthManager g_health;
static rtos::watchdog::Supervisor<4> g_wdt_sup;
static rtos::trace::TraceRing<64> g_trace;
static rtos::RateMonotonicPeriod g_rm_ctrl;
static rtos::EpochClock g_epoch;
static rtos::FixedPool<32, 8> g_pool;
static rtos::WorkQueue<4> g_work_q;
static rtos::Barrier<2> g_barrier;

static rtos::Thread t_sup, t_ctrl, t_work;
static rtos::Stack<2048> s_sup, s_ctrl, s_work;
static size_t g_sup_id_ctrl = 0u, g_sup_id_work = 0u;
static rtos::AtomicU32 g_canary_ok, g_budget_faults;

rtos::boot::BootReason decode_reset(uint32_t esr) {
    if ((esr & rm57l::kSysEsrWdRst) != 0u) return rtos::boot::BootReason::watchdog;
    if ((esr & rm57l::kSysEsrCpuRst) != 0u) return rtos::boot::BootReason::cpu_fault;
    if ((esr & rm57l::kSysEsrSwRst) != 0u) return rtos::boot::BootReason::ground_command;
    return rtos::boot::BootReason::power_on;
}

void put_u32(uint32_t v) {
    char buf[12];
    int i = 0;
    if (v == 0u) buf[i++] = '0';
    while (v > 0u) { buf[i++] = static_cast<char>('0' + (v % 10u)); v /= 10u; }
    while (i > 0) rm57l::console_write_byte(static_cast<uint8_t>(buf[--i]));
}

void on_trace_event(uint64_t cycles, uint16_t id, unsigned cpu, uint32_t arg) {
    g_trace.record(cycles, id, static_cast<uint16_t>(cpu), arg);
}

void on_fatal_report(const rtos::FaultReport& r) {
    g_health.record_fatal(static_cast<uint32_t>(r.kind), r.cause, r.thread_slot, r.tick, r.tick);
}

void on_budget_fault(const rtos::Thread&, uint64_t) {
    g_budget_faults.fetch_add(1u);
}

void on_wdt_trace(void*, uint16_t id, uint32_t arg) {
    g_trace.record(rm57l::time_us_64(), id, 0u, arg);
}

void on_wdt_fatal(void*, uint32_t code, uint32_t task_id, rtos::Tick now, rtos::Tick last_ck) {
    g_health.record_fatal(code, 0u, task_id, now, last_ck);
}

void ctrl_task(void*) {
    (void)g_barrier.wait(50u);
    for (;;) {
        (void)g_rm_ctrl.wait(100u);
        (void)g_wdt_sup.checkin(g_sup_id_ctrl, rtos::ticks());
    }
}

void work_task(void*) {
    (void)g_barrier.wait(50u);
    for (;;) {
        (void)rtos::sleep_for(100u);
        (void)g_wdt_sup.checkin(g_sup_id_work, rtos::ticks());
    }
}

void supervisor_task(void*) {
    const uint32_t esr = rm57l::reset_reason_raw();
    const auto esm = rm57l::esm_status();
    const bool can_ok = (rtos_r5f_callee_canary(0u) == 1u && rtos_r5f_callee_canary(1u) == 0u &&
                         rtos_r5f_irq_canary(0u) == 1u && rtos_r5f_irq_canary(1u) == 0u);
    g_canary_ok.store(can_ok ? 1u : 0u);

    const rtos::Tick now = rtos::ticks();
    (void)g_wdt_sup.initialize(&rm57l::dwwd_pet_cb, nullptr, &g_crash);
    g_wdt_sup.set_trace_hook(&on_wdt_trace, nullptr);
    g_wdt_sup.set_fatal_hook(&on_wdt_fatal, nullptr);
    // 50% hardware DWWD window: preload=0x0FFF => ~447 ms @ 75 MHz; enforce >=250 ms between pets.
    (void)g_wdt_sup.set_pet_window(250u, now);
    (void)g_wdt_sup.register_task(g_sup_id_ctrl, 250u, now, 50u, &t_ctrl, "ctrl", 0u);
    (void)g_wdt_sup.register_task(g_sup_id_work, 250u, now, 50u, &t_work, "work", 0u);
    rm57l::dwwd_init(0x0FFFu, rm57l::DwwdWindow::p50, false);

    (void)g_health.confirm_boot_healthy();
    rm57l::console_puts("\nNexRT rm57l-flight (Lockstep R5F, MPU+ECC+DWWD) esr=");
    put_u32(esr);
    rm57l::console_puts(" esm1="); put_u32(esm.sr1);
    rm57l::console_puts(" can="); put_u32(g_canary_ok.load());
    rm57l::console_puts(" safe="); put_u32(g_health.in_safe_mode() ? 1u : 0u);
    rm57l::console_puts("\n");

    for (;;) {
        (void)rtos::sleep_for(50u);
        (void)g_wdt_sup.evaluate(rtos::ticks());
    }
}

} // namespace

extern "C" int main() {
    rtos::boot::bootloader_prepare_handoff(g_handoff, decode_reset(rm57l::reset_reason_raw()), 0x843F1167u, 3u);
    (void)g_health.initialize(&g_handoff, &g_crash);
    (void)g_epoch.initialize(1000u);
    (void)rtos::register_hooks({&on_trace_event, nullptr, &on_fatal_report});
    (void)rtos::register_budget_fault_hook(&on_budget_fault);

    if (!rtos::create(t_sup, supervisor_task, nullptr, 5u, s_sup, "sup")) return 1;
    if (!rtos::create(t_ctrl, ctrl_task, nullptr, 4u, s_ctrl, "ctrl")) return 1;
    if (!rtos::create(t_work, work_task, nullptr, 3u, s_work, "work")) return 1;
    (void)rtos::set_execution_budget(t_ctrl, 20000u); // 20 ms continuous WCET budget
    (void)rtos::set_execution_budget(t_work, 20000u);
    rtos::start(rm57l::kRtiFrcHz, 1000u);
}
