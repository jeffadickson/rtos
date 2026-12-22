#pragma once
/**
 * @file rtos_usbx.hpp
 * @brief Zero-heap USBX standalone initialization and descriptor helpers for NexRT.
 */
#include <stddef.h>
#include <stdint.h>
#include "ux_api.h"
#include "ux_device_class_cdc_acm.h"

extern "C" void ux_nexrt_set_time_fn(ULONG (*fn)(void));

namespace rtos::usb {

inline UINT init_standalone(void* pool, size_t pool_bytes, ULONG (*time_fn)(void) = nullptr) {
    if (time_fn) ux_nexrt_set_time_fn(time_fn);
    return ux_system_initialize(pool, static_cast<ULONG>(pool_bytes), UX_NULL, 0u);
}

inline void pump_device() {
    if (_ux_system_slave && _ux_system_slave->ux_system_slave_dcd.ux_slave_dcd_function) {
        (void)ux_device_stack_tasks_run();
    }
}

} // namespace rtos::usb
