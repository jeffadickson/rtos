#pragma once
// Services also work in configurations without IPC. Hosted tests use a real
// recursive mutex. Firmware shares the kernel's nestable interrupt/CPU lock.
#if __STDC_HOSTED__
#include <mutex>
namespace rtos::detail {
class ServiceLock {
    inline static std::recursive_mutex gate;
    std::lock_guard<std::recursive_mutex> guard{gate};
};
}
#else
#include <stdint.h>
namespace rtos::detail {
uintptr_t critical_enter();
void critical_leave(uintptr_t);
class ServiceLock {
    uintptr_t saved_ = critical_enter();
public:
    ServiceLock() = default;
    ServiceLock(const ServiceLock&) = delete;
    ~ServiceLock() { critical_leave(saved_); }
};
}
#endif
