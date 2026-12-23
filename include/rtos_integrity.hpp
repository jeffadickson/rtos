#pragma once
/** @file rtos_integrity.hpp
 * @brief Clean-room, zero-heap runtime control-block and pointer integrity helpers (RTOS_INTEGRITY_CHECK).
 *
 * Uses classic keyed SplitMix32 mixing and XOR pointer mangling with a boot-seeded odd
 * cookie. All helpers are freestanding and constinit-friendly (no heap, no tables, no
 * dynamic C++ constructors).
 */
#include <stddef.h>
#include <stdint.h>
#include "rtos.hpp"

namespace rtos::integrity {

/// Boot-seeded non-zero odd cookie; reseeded during start() from hardware/boot timer entropy.
inline constinit uint32_t g_cookie = 0xA5C35A3Cu;

/// Single SplitMix32 mixing step (no lookup tables, constant time).
constexpr uint32_t avalanche32(uint32_t x) noexcept {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

/// Mix a 32-bit word into an ongoing integrity digest.
constexpr uint32_t mix32(uint32_t h, uint32_t v) noexcept {
    return avalanche32(h ^ (v + 0x9E3779B9u + (h << 6) + (h >> 2)));
}

/// Mix a pointer-width value into an ongoing integrity digest on both 32-bit and 64-bit targets.
constexpr uint32_t mix_ptr(uint32_t h, uintptr_t p) noexcept {
    h = mix32(h, static_cast<uint32_t>(p));
    if constexpr (sizeof(uintptr_t) > 4) {
        h = mix32(h, static_cast<uint32_t>(p >> 32));
    }
    return h;
}

/// Finalize digest and guarantee a non-zero tag so 0u unambiguously denotes unsealed storage.
constexpr uint32_t finish(uint32_t h) noexcept {
    h = avalanche32(h);
    return h == 0u ? 1u : h;
}

/// Reseed the boot integrity cookie from platform entropy (always keeps it non-zero and odd).
inline void reseed(uint64_t entropy) noexcept {
    uint32_t h = mix32(g_cookie, static_cast<uint32_t>(entropy));
    h = mix32(h, static_cast<uint32_t>(entropy >> 32));
    g_cookie = finish(h) | 1u;
}

/// Widen the 32-bit cookie to pointer width without shift-count warnings on ILP32 targets.
inline uintptr_t cookie_ptr() noexcept {
    const uint32_t c = g_cookie;
    uintptr_t wide = static_cast<uintptr_t>(c);
    if constexpr (sizeof(uintptr_t) > 4) {
        wide |= static_cast<uintptr_t>(c ^ 0x5A3CA5C3u) << 32;
    }
    return wide;
}

/// Encode a function pointer with the boot cookie.
template <typename Fn>
inline uintptr_t mangle_fn(Fn fn) noexcept {
    return reinterpret_cast<uintptr_t>(fn) ^ cookie_ptr();
}

/// Verify a live function pointer against its stored mangled shadow copy.
template <typename Fn>
inline bool verify_fn(Fn fn, uintptr_t mangled) noexcept {
    return (reinterpret_cast<uintptr_t>(fn) ^ cookie_ptr()) == mangled;
}

/// Return true if s is a defined rtos::State enumerator.
constexpr bool thread_state_valid(State s) noexcept {
    return static_cast<uint8_t>(s) <= static_cast<uint8_t>(State::quarantined);
}

/// Verify saved context pointer alignment and bounds against the thread's permanent stack.
inline bool thread_context_in_bounds(const Thread& t) noexcept {
    if (!t.context || !t.stack_begin) return true;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(t.context);
    if ((addr & 3u) != 0u) return false;
#if RTOS_HW_PROTECT && defined(__riscv)
    if (addr == reinterpret_cast<uintptr_t>(&t.saved[0])) return true;
#endif
#if RTOS_USER_MODE && defined(__aarch64__)
    if (addr == reinterpret_cast<uintptr_t>(&t.user_frame[0])) return true;
#endif
    if (t.stack_bytes > UINTPTR_MAX - t.stack_begin) return false;
    const uintptr_t end = t.stack_begin + t.stack_bytes;
    return addr >= t.stack_begin && addr <= end;
}

#if RTOS_INTEGRITY_CHECK
/// Compute the keyed integrity tag over immutable and kernel-tracked Thread fields.
inline uint32_t compute_thread_tag(const Thread& t) noexcept {
    uint32_t h = g_cookie;
    h = mix_ptr(h, reinterpret_cast<uintptr_t>(&t));
    h = mix_ptr(h, reinterpret_cast<uintptr_t>(t.entry));
    h = mix_ptr(h, reinterpret_cast<uintptr_t>(t.argument));
    h = mix_ptr(h, t.stack_begin);
    h = mix_ptr(h, static_cast<uintptr_t>(t.stack_bytes));
    h = mix32(h, (static_cast<uint32_t>(t.priority) << 8) | static_cast<uint32_t>(t.preemption_threshold));
    h = mix_ptr(h, reinterpret_cast<uintptr_t>(t.context));
    h = mix_ptr(h, t.mangled_entry);
    return finish(h);
}
#endif

} // namespace rtos::integrity
