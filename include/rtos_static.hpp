#pragma once
#include <stddef.h>
#include <stdint.h>
#include "rtos_cpp26.hpp"
namespace rtos::static_storage {
enum class Result : uint8_t { ok, invalid, empty, full, stale, busy, timeout, unsupported, quarantined };
struct Bytes {
    const uint8_t* data{};
    size_t size{};
    constexpr bool valid() const noexcept { return data || size == size_t{0}; }
    [[nodiscard]] constexpr cpp26::Span<const uint8_t> as_span() const noexcept { return {data, size}; }
};
struct MutableBytes {
    uint8_t* data{};
    size_t size{};
    constexpr bool valid() const noexcept { return data || size == size_t{0}; }
    [[nodiscard]] constexpr cpp26::Span<uint8_t> as_span() const noexcept { return {data, size}; }
};
inline constexpr bool checked_add(size_t a, size_t b, size_t& out) noexcept {
    if (b > SIZE_MAX - a) return false;
    out = a + b;
    return true;
}
inline constexpr void saturate(uint32_t& value) noexcept {
    cpp26::sat_inc(value);
}
/// Single-owner static FIFO, not a scheduler-aware Queue; full rejects the new value.
template<class T, size_t Capacity> class Ring {
    static_assert(Capacity > size_t{0},
                  RTOS_DIAGNOSTIC(cpp26::format_range_error("Ring::Capacity", Capacity, size_t{1}, SIZE_MAX)));
    T slots[Capacity]{};
    size_t head{}, used{};
    uint32_t drops_{};
public:
    Result push(const T& value) {
        if (used == Capacity) { cpp26::sat_inc(drops_); return Result::full; }
        slots[(head + used) % Capacity] = value;
        ++used;
        return Result::ok;
    }
    Result pop(T& value) {
        if (!used) return Result::empty;
        value = slots[head];
        head = (head + size_t{1}) % Capacity;
        --used;
        return Result::ok;
    }
    /// C++26 monadic pop returning Expected<T, Result>.
    [[nodiscard]] cpp26::Expected<T, Result> pop_expected() {
        T out{};
        const Result r = pop(out);
        if (r != Result::ok) return cpp26::unexpected(r);
        return out;
    }
    /// Borrow the front element until the next mutation.
    T* peek() noexcept { return used ? &slots[head] : nullptr; }
    const T* peek() const noexcept { return used ? &slots[head] : nullptr; }
    size_t size() const noexcept { return used; }
    static constexpr size_t capacity() noexcept { return Capacity; }
    uint32_t drops() const noexcept { return drops_; }
    void clear() noexcept { head = used = size_t{0}; }
};
struct Token { uint16_t slot{}; uint32_t generation{}; };
/** Fixed storage loans identified by slot plus generation. A stale token cannot
 * release a new loan; generation exhaustion quarantines rather than wrapping.
 * Caller serializes all access. This pool does not establish DMA/cache ownership.
 */
template<size_t Count, size_t BytesPerBlock> class Pool {
    static_assert(Count > size_t{0} && Count <= size_t{65535},
                  RTOS_DIAGNOSTIC(cpp26::format_range_error("Pool::Count", Count, size_t{1}, size_t{65535})));
    static_assert(BytesPerBlock > size_t{0},
                  RTOS_DIAGNOSTIC(cpp26::format_range_error("Pool::BytesPerBlock", BytesPerBlock, size_t{1}, SIZE_MAX)));
    alignas(16) uint8_t data_[Count][BytesPerBlock]{};
    uint32_t generation_[Count]{};
    bool loaned_[Count]{}, quarantined_[Count]{};
public:
    Result acquire(Token& token, MutableBytes& bytes) {
        for (size_t i = size_t{0}; i < Count; ++i) {
            if (!loaned_[i] && !quarantined_[i]) {
                if (generation_[i] == UINT32_MAX) { quarantined_[i] = true; continue; }
                loaned_[i] = true;
                token = {uint16_t(i), ++generation_[i]};
                bytes = {data_[i], BytesPerBlock};
                return Result::ok;
            }
        }
        return Result::full;
    }
    Result release(Token token) {
        if (token.slot >= Count) return Result::invalid;
        if (!loaned_[token.slot] || generation_[token.slot] != token.generation) return Result::stale;
        loaned_[token.slot] = false;
        return Result::ok;
    }
    Result quarantine(Token token) {
        if (token.slot >= Count || !loaned_[token.slot] || generation_[token.slot] != token.generation) return Result::stale;
        loaned_[token.slot] = false;
        quarantined_[token.slot] = true;
        return Result::quarantined;
    }
    bool conserved() const {
        size_t total = size_t{0};
        for (size_t i = size_t{0}; i < Count; ++i) {
            if (loaned_[i] && quarantined_[i]) return false;
            ++total;
        }
        return total == Count;
    }
    /// Portable two-index accessor. C++23 also supports bracket syntax.
    [[nodiscard]] auto&& at(size_t slot, size_t offset) noexcept {
        RTOS_ASSUME(slot < Count && offset < BytesPerBlock);
        return this->data_[slot][offset];
    }
    [[nodiscard]] auto&& at(size_t slot, size_t offset) const noexcept {
        RTOS_ASSUME(slot < Count && offset < BytesPerBlock);
        return this->data_[slot][offset];
    }
#if __cplusplus > 202002L && defined(__cpp_multidimensional_subscript)
    [[nodiscard]] auto&& operator[](size_t slot, size_t offset) noexcept { return at(slot, offset); }
    [[nodiscard]] auto&& operator[](size_t slot, size_t offset) const noexcept { return at(slot, offset); }
#endif
};
// Containers require a single owner or an external lock; they are not ISR/SMP synchronization primitives.
} // namespace rtos::static_storage
