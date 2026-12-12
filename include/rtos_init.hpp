#pragma once
#include <stddef.h>
#include <stdint.h>

namespace rtos {
/// Explicit startup steps. The linker does not run callbacks before main.
struct InitStep { uint16_t order; bool (*run)(); };
enum class InitStatus : uint8_t { ok, invalid, failed };
struct InitResult { InitStatus status; size_t index; };

/// Validate the complete ordered table before executing any hardware actions.
/// On failure earlier effects remain. The caller owns device-specific recovery.
template<size_t N>
InitResult initialize_subsystems(const InitStep (&steps)[N]) {
    for (size_t i=0; i<N; ++i)
        if (!steps[i].run || (i && steps[i-1].order >= steps[i].order))
            return {InitStatus::invalid, i};
    for (size_t i=0; i<N; ++i)
        if (!steps[i].run()) return {InitStatus::failed, i};
    return {InitStatus::ok, N};
}
}
