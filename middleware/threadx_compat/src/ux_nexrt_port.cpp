/**
 * @file ux_nexrt_port.cpp
 * @brief USBX standalone time-source glue (zero heap, no ThreadX dependency).
 */
#include "ux_api.h"

namespace {
ULONG (*g_ux_time_fn)(void) = nullptr;
ULONG g_ux_fallback_ticks = 0u;
}

extern "C" void ux_nexrt_set_time_fn(ULONG (*fn)(void)) {
    g_ux_time_fn = fn;
}

extern "C" ULONG _ux_utility_time_get(VOID) {
    if (g_ux_time_fn) return g_ux_time_fn();
    return ++g_ux_fallback_ticks;
}

extern "C" ALIGN_TYPE _ux_utility_interrupt_disable(VOID) {
    return 0u;
}

extern "C" VOID _ux_utility_interrupt_restore(ALIGN_TYPE flags) {
    (void)flags;
}
