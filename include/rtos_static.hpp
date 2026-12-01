#pragma once
#include <stddef.h>
#include <stdint.h>
#include "rtos_cpp26.hpp"
namespace rtos::static_storage {
enum class Result : uint8_t { ok, invalid, empty, full, stale, busy, timeout, unsupported, quarantined };
struct Bytes {
    const uint8_t* data{};
    size_t size{};
    constexpr bool valid() const noexcept { return data || size == 0uz; }
    [[nodiscard]] constexpr cpp26::Span<const uint8_t> as_span() const noexcept { return {data, size}; }
};
struct MutableBytes {
    uint8_t* data{};
    size_t size{};
    constexpr bool valid() const noexcept { return data || size == 0uz; }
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
    static_assert(Capacity > 0uz,
                  cpp26::format_range_error("Ring::Capacity", Capacity, 1uz, SIZE_MAX));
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
        head = (head + 1uz) % Capacity;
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
    /// Unified const/non-const peek via C++23/26 Deducing `this` (P0847R7).
    template<class Self>
    auto* peek(this Self&& self) noexcept {
        return self.used ? &self.slots[self.head] : nullptr;
    }
    size_t size() const noexcept { return used; }
    static constexpr size_t capacity() noexcept { return Capacity; }
    uint32_t drops() const noexcept { return drops_; }
    void clear() noexcept { head = used = 0uz; }
};
struct Token { uint16_t slot{}; uint32_t generation{}; };
/** Fixed storage loans identified by slot plus generation. A stale token cannot
 * release a new loan; generation exhaustion quarantines rather than wrapping.
 * Caller serializes all access. This pool does not establish DMA/cache ownership.
 */
template<size_t Count, size_t BytesPerBlock> class Pool {
    static_assert(Count > 0uz && Count <= 65535uz,
                  cpp26::format_range_error("Pool::Count", Count, 1uz, 65535uz));
    static_assert(BytesPerBlock > 0uz,
                  cpp26::format_range_error("Pool::BytesPerBlock", BytesPerBlock, 1uz, SIZE_MAX));
    alignas(16) uint8_t data_[Count][BytesPerBlock]{};
    uint32_t generation_[Count]{};
    bool loaned_[Count]{}, quarantined_[Count]{};
public:
    Result acquire(Token& token, MutableBytes& bytes) {
        for (size_t i = 0uz; i < Count; ++i) {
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
        size_t total = 0uz;
        for (size_t i = 0uz; i < Count; ++i) {
            if (loaned_[i] && quarantined_[i]) return false;
            ++total;
        }
        return total == Count;
    }
    /// C++23/26 multidimensional subscript (P2128R6) + Deducing `this` for direct byte inspection.
    template<class Self>
    [[nodiscard]] auto&& operator[](this Self&& self, size_t slot, size_t offset) noexcept {
        RTOS_ASSUME(slot < Count && offset < BytesPerBlock);
        return self.data_[slot][offset];
    }
};
// Containers require a single owner or an external lock; they are not ISR/SMP synchronization primitives.
} // namespace rtos::static_storage
