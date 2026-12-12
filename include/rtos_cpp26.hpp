#pragma once
/** @file rtos_cpp26.hpp
 * @brief Freestanding C++20 core vocabulary and diagnostics for NexRT.
 *
 * Strictly zero-heap, zero-exceptions, zero-RTTI, and zero <libstdc++> header
 * dependencies so every primitive compiles identically on host (Clang 20 / GCC 14)
 * and bare-metal RV32IM / ARM Cortex-M3 firmware in freestanding mode.
 *
 * Leverages ISO C++26 / C++23 features:
 *   - User-generated static_assert messages (P2741R3, __cpp_static_assert >= 202306L)
 *   - Deleted functions with reason strings (P2573R2, __cpp_deleted_function >= 202403L)
 *   - Saturation arithmetic (P0543R3 semantics: add_sat, sub_sat, mul_sat, saturate_cast)
 *   - Pack indexing Ts...[I] (P2662R3, __cpp_pack_indexing >= 202311L)
 *   - Ref-qualified overloads for portable const and move semantics
 *   - Optional [[assume(...)]] (P1774R8),
 *     byteswap, to_underlying, unreachable, freestanding Span & monadic Expected.
 */
#include <limits.h>
#include <stddef.h>
#include <stdint.h>

static_assert(__cplusplus >= 202002L, "NexRT requires C++20 or later");

// C++20/23 require a literal. Keep the failed expression and parameter
// names visible even without the compiler's generated-message support.
#if __cplusplus > 202302L && defined(__cpp_static_assert) && __cpp_static_assert >= 202306L
#define RTOS_DIAGNOSTIC(...) __VA_ARGS__
#else
#define RTOS_DIAGNOSTIC(...) #__VA_ARGS__
#endif

#if __cplusplus > 202302L && defined(__cpp_deleted_function) && __cpp_deleted_function >= 202403L
#define RTOS_DELETE(reason) = delete(reason)
#else
#define RTOS_DELETE(reason) = delete
#endif

#if defined(__CPPCHECK__) || __cplusplus <= 202002L || !__has_cpp_attribute(assume)
#define RTOS_ASSUME(expr) ((void)0)
#else
#define RTOS_ASSUME(expr) [[assume(expr)]]
#endif

namespace rtos::cpp26 {

// ---------------------------------------------------------------------------
// Freestanding minimal type traits (no <type_traits> dependency on bare-metal)
// ---------------------------------------------------------------------------

template<class T, class U> inline constexpr bool is_same_v = false;
template<class T> inline constexpr bool is_same_v<T, T> = true;

template<class T> struct remove_cv { using type = T; };
template<class T> struct remove_cv<const T> { using type = T; };
template<class T> struct remove_cv<volatile T> { using type = T; };
template<class T> struct remove_cv<const volatile T> { using type = T; };
template<class T> using remove_cv_t = typename remove_cv<T>::type;

template<class T> struct remove_reference { using type = T; };
template<class T> struct remove_reference<T&> { using type = T; };
template<class T> struct remove_reference<T&&> { using type = T; };
template<class T> using remove_reference_t = typename remove_reference<T>::type;

template<class T> using remove_cvref_t = remove_cv_t<remove_reference_t<T>>;

template<class T> inline constexpr bool is_const_v = false;
template<class T> inline constexpr bool is_const_v<const T> = true;

template<class T> inline constexpr bool is_integral_v =
    is_same_v<remove_cv_t<T>, bool> ||
    is_same_v<remove_cv_t<T>, char> ||
    is_same_v<remove_cv_t<T>, signed char> ||
    is_same_v<remove_cv_t<T>, unsigned char> ||
    is_same_v<remove_cv_t<T>, short> ||
    is_same_v<remove_cv_t<T>, unsigned short> ||
    is_same_v<remove_cv_t<T>, int> ||
    is_same_v<remove_cv_t<T>, unsigned int> ||
    is_same_v<remove_cv_t<T>, long> ||
    is_same_v<remove_cv_t<T>, unsigned long> ||
    is_same_v<remove_cv_t<T>, long long> ||
    is_same_v<remove_cv_t<T>, unsigned long long>;

template<class T> inline constexpr bool is_signed_v =
    is_integral_v<T> && (static_cast<remove_cv_t<T>>(-1) < static_cast<remove_cv_t<T>>(0));

template<class T> inline constexpr bool is_unsigned_v =
    is_integral_v<T> && !is_signed_v<T> && !is_same_v<remove_cv_t<T>, bool>;

template<class T> inline constexpr bool is_enum_v = __is_enum(T);

template<class T>
struct IntLimits {
    static_assert(is_integral_v<T> && !is_same_v<remove_cv_t<T>, bool>,
                  "IntLimits requires a non-bool integral type");
    static constexpr size_t kBits = sizeof(T) * size_t{8};
    static constexpr T max() noexcept {
        if constexpr (is_unsigned_v<T>) {
            return static_cast<T>(~static_cast<T>(0));
        } else {
            return static_cast<T>((uint64_t{1} << (kBits - size_t{1})) - 1u);
        }
    }
    static constexpr T min() noexcept {
        if constexpr (is_unsigned_v<T>) {
            return static_cast<T>(0);
        } else {
            return static_cast<T>(-max() - static_cast<T>(1));
        }
    }
};

template<class T>
constexpr remove_reference_t<T>&& move(T&& v) noexcept {
    return static_cast<remove_reference_t<T>&&>(v);
}

template<class T>
constexpr T&& forward(remove_reference_t<T>& v) noexcept {
    return static_cast<T&&>(v);
}

template<class T>
constexpr T&& forward(remove_reference_t<T>&& v) noexcept {
    return static_cast<T&&>(v);
}

// ---------------------------------------------------------------------------
// C++26 Pack Indexing (P2662R3)
// ---------------------------------------------------------------------------

#if __cplusplus > 202302L && defined(__cpp_pack_indexing) && __cpp_pack_indexing >= 202311L && !defined(__CPPCHECK__)
template<size_t I, class... Ts>
using NthType = Ts...[I];
#else
namespace internal {
template<size_t I, class... Ts> struct NthTypeImpl;
template<class Head, class... Tail>
struct NthTypeImpl<size_t{0}, Head, Tail...> { using type = Head; };
template<size_t I, class Head, class... Tail>
struct NthTypeImpl<I, Head, Tail...> { using type = typename NthTypeImpl<I - size_t{1}, Tail...>::type; };
} // namespace internal
template<size_t I, class... Ts>
using NthType = typename internal::NthTypeImpl<I, Ts...>::type;
#endif

// ---------------------------------------------------------------------------
// C++26 User-Generated static_assert Diagnostics (P2741R3)
// ---------------------------------------------------------------------------

/** @brief Fixed-capacity compile-time message buffer satisfying C++26 P2741R3
 *         (data() + size()) for rich static_assert diagnostics.
 */
template<size_t Capacity = size_t{160}>
struct StaticMessage {
    char buf[Capacity]{};
    size_t len{size_t{0}};

    constexpr const char* data() const noexcept { return buf; }
    constexpr size_t size() const noexcept { return len; }

    constexpr void push(char c) noexcept {
        if (len + size_t{1} < Capacity) {
            buf[len++] = c;
            buf[len] = '\0';
        }
    }

    constexpr void append(const char* s) noexcept {
        if (!s) return;
        for (size_t i = size_t{0}; s[i] != '\0'; ++i) push(s[i]);
    }

    constexpr void append_uint(uint64_t v) noexcept {
        char digits[24]{};
        size_t n = size_t{0};
        do {
            digits[n++] = static_cast<char>('0' + (v % 10u));
            v /= 10u;
        } while (v != 0u);
        while (n > size_t{0}) push(digits[--n]);
    }

    constexpr void append_int(int64_t v) noexcept {
        if (v < 0) {
            push('-');
            const uint64_t mag = static_cast<uint64_t>(-(v + 1)) + 1u;
            append_uint(mag);
        } else {
            append_uint(static_cast<uint64_t>(v));
        }
    }
};

/** @brief Format a compile-time OrderedLock hierarchy violation message. */
template<uint8_t AcquireLevel, uint8_t HeldLevel>
constexpr StaticMessage<size_t{160}> format_lock_order_error() noexcept {
    StaticMessage<size_t{160}> m{};
    m.append("Lock-order violation: cannot acquire OrderedLock<");
    m.append_uint(AcquireLevel);
    m.append("> while holding LockToken<");
    m.append_uint(HeldLevel);
    m.append("> (require AcquireLevel > HeldLevel)");
    return m;
}

/** @brief Format a compile-time numeric range diagnostic message. */
constexpr StaticMessage<size_t{160}> format_range_error(
    const char* name, uint64_t value, uint64_t lo, uint64_t hi) noexcept {
    StaticMessage<size_t{160}> m{};
    m.append(name);
    m.append("=");
    m.append_uint(value);
    m.append(" out of allowed range [");
    m.append_uint(lo);
    m.append("..");
    m.append_uint(hi);
    m.append("]");
    return m;
}

/** @brief Format a compile-time alignment diagnostic message. */
constexpr StaticMessage<size_t{160}> format_alignment_error(
    const char* name, uint64_t value, uint64_t align) noexcept {
    StaticMessage<size_t{160}> m{};
    m.append(name);
    m.append("=");
    m.append_uint(value);
    m.append(" must be a multiple of ");
    m.append_uint(align);
    return m;
}

/** @brief Format a compile-time size-limit diagnostic message. */
constexpr StaticMessage<size_t{160}> format_size_limit_error(
    const char* name, uint64_t actual, uint64_t limit) noexcept {
    StaticMessage<size_t{160}> m{};
    m.append(name);
    m.append(" size ");
    m.append_uint(actual);
    m.append(" exceeds bound ");
    m.append_uint(limit);
    return m;
}

// ---------------------------------------------------------------------------
// C++26 Saturation Arithmetic (P0543R3 freestanding)
// ---------------------------------------------------------------------------

/** @brief Saturating addition; clamps to [min(T), max(T)] on overflow without UB. */
template<class T>
[[nodiscard]] constexpr T add_sat(T x, T y) noexcept {
    static_assert(is_integral_v<T> && !is_same_v<remove_cv_t<T>, bool>,
                  "add_sat requires a non-bool integral type");
    T out{};
    if (!__builtin_add_overflow(x, y, &out)) return out;
    if constexpr (is_unsigned_v<T>) {
        return IntLimits<T>::max();
    } else {
        return (y < T{0}) ? IntLimits<T>::min() : IntLimits<T>::max();
    }
}

/** @brief Saturating subtraction; clamps to [min(T), max(T)] on overflow without UB. */
template<class T>
[[nodiscard]] constexpr T sub_sat(T x, T y) noexcept {
    static_assert(is_integral_v<T> && !is_same_v<remove_cv_t<T>, bool>,
                  "sub_sat requires a non-bool integral type");
    T out{};
    if (!__builtin_sub_overflow(x, y, &out)) return out;
    if constexpr (is_unsigned_v<T>) {
        return T{0};
    } else {
        return (y < T{0}) ? IntLimits<T>::max() : IntLimits<T>::min();
    }
}

/** @brief Saturating multiplication; clamps to [min(T), max(T)] on overflow without UB. */
template<class T>
[[nodiscard]] constexpr T mul_sat(T x, T y) noexcept {
    static_assert(is_integral_v<T> && !is_same_v<remove_cv_t<T>, bool>,
                  "mul_sat requires a non-bool integral type");
    T out{};
    if (!__builtin_mul_overflow(x, y, &out)) return out;
    if constexpr (is_unsigned_v<T>) {
        return IntLimits<T>::max();
    } else {
        const bool neg = (x < T{0}) != (y < T{0});
        return neg ? IntLimits<T>::min() : IntLimits<T>::max();
    }
}

/** @brief Saturating narrow/cross-sign cast; clamps x to [min(To), max(To)]. */
template<class To, class From>
[[nodiscard]] constexpr To saturate_cast(From x) noexcept {
    static_assert(is_integral_v<To> && !is_same_v<remove_cv_t<To>, bool>);
    static_assert(is_integral_v<From> && !is_same_v<remove_cv_t<From>, bool>);
    if constexpr (is_signed_v<From> && is_unsigned_v<To>) {
        if (x < From{0}) return To{0};
        const auto ux = static_cast<uint64_t>(x);
        const auto hi = static_cast<uint64_t>(IntLimits<To>::max());
        return (ux > hi) ? IntLimits<To>::max() : static_cast<To>(ux);
    } else if constexpr (is_unsigned_v<From> && is_signed_v<To>) {
        const auto ux = static_cast<uint64_t>(x);
        const auto hi = static_cast<uint64_t>(IntLimits<To>::max());
        return (ux > hi) ? IntLimits<To>::max() : static_cast<To>(ux);
    } else if constexpr (is_unsigned_v<From> && is_unsigned_v<To>) {
        const auto ux = static_cast<uint64_t>(x);
        const auto hi = static_cast<uint64_t>(IntLimits<To>::max());
        return (ux > hi) ? IntLimits<To>::max() : static_cast<To>(ux);
    } else {
        const auto sx = static_cast<int64_t>(x);
        if (sx < static_cast<int64_t>(IntLimits<To>::min())) return IntLimits<To>::min();
        if (sx > static_cast<int64_t>(IntLimits<To>::max())) return IntLimits<To>::max();
        return static_cast<To>(sx);
    }
}

/** @brief In-place saturating increment for RTOS telemetry/diagnostic counters. */
template<class T>
constexpr void sat_inc(T& counter) noexcept {
    counter = add_sat(counter, static_cast<T>(1));
}

// ---------------------------------------------------------------------------
// C++23/26 Freestanding Bit & Utility Primitives
// ---------------------------------------------------------------------------

/** @brief Unconditional unreachable marker (P0627R6 freestanding). */
[[noreturn]] inline void unreachable() noexcept {
    __builtin_unreachable();
}

/** @brief Convert a scoped/unscoped enum to its underlying integer type (P1682R3). */
template<class Enum>
[[nodiscard]] constexpr auto to_underlying(Enum e) noexcept {
    static_assert(is_enum_v<Enum>, "to_underlying requires an enumeration type");
    return static_cast<__underlying_type(Enum)>(e);
}

/** @brief Byte-order reversal for 1/2/4/8-byte unsigned integers (P1272R4). */
template<class T>
[[nodiscard]] constexpr T byteswap(T v) noexcept {
    static_assert(is_integral_v<T>, "byteswap requires an integral type");
    if constexpr (sizeof(T) == size_t{1}) {
        return v;
    } else if constexpr (sizeof(T) == size_t{2}) {
        return static_cast<T>(__builtin_bswap16(static_cast<uint16_t>(v)));
    } else if constexpr (sizeof(T) == size_t{4}) {
        return static_cast<T>(__builtin_bswap32(static_cast<uint32_t>(v)));
    } else if constexpr (sizeof(T) == size_t{8}) {
        return static_cast<T>(__builtin_bswap64(static_cast<uint64_t>(v)));
    } else {
        static_assert(sizeof(T) <= size_t{8}, "Unsupported integer width for byteswap");
        return v;
    }
}

/** @brief Constexpr bit-reinterpretation between equally sized trivially copyable types. */
template<class To, class From>
[[nodiscard]] constexpr To bit_cast(const From& src) noexcept {
    static_assert(sizeof(To) == sizeof(From), "bit_cast requires equal object sizes");
    static_assert(__is_trivially_copyable(To) && __is_trivially_copyable(From),
                  "bit_cast requires trivially copyable types");
    return __builtin_bit_cast(To, src);
}

// ---------------------------------------------------------------------------
// Freestanding Span<T, Extent> (with static/dynamic extent & bounds-checked subviews)
// ---------------------------------------------------------------------------

inline constexpr size_t kDynamicExtent = ~size_t{0};

/** @brief Zero-overhead non-owning contiguous view usable on bare-metal & host. */
template<class T, size_t Extent = kDynamicExtent>
class Span {
    T* data_{nullptr};
    size_t size_{Extent == kDynamicExtent ? size_t{0} : Extent};

public:
    using element_type = T;
    using value_type = remove_cv_t<T>;
    static constexpr size_t extent = Extent;

    constexpr Span() noexcept requires (Extent == kDynamicExtent || Extent == size_t{0}) = default;
    constexpr Span(T* ptr, size_t count) noexcept : data_(ptr), size_(count) {
        if constexpr (Extent != kDynamicExtent) {
            RTOS_ASSUME(count == Extent);
            size_ = Extent;
        }
    }
    template<size_t N>
    constexpr Span(T (&arr)[N]) noexcept requires (Extent == kDynamicExtent || Extent == N)
        : data_(arr), size_(N) {}

    // Implicit mutable -> const view conversion
    template<class U, size_t OtherExtent>
        requires (!is_const_v<U> && is_same_v<const U, T> &&
                  (Extent == kDynamicExtent || Extent == OtherExtent))
    constexpr Span(const Span<U, OtherExtent>& other) noexcept
        : data_(other.data()), size_(other.size()) {}

    [[nodiscard]] constexpr T* data() const noexcept { return data_; }
    [[nodiscard]] constexpr size_t size() const noexcept { return size_; }
    [[nodiscard]] constexpr size_t size_bytes() const noexcept { return size_ * sizeof(T); }
    [[nodiscard]] constexpr bool empty() const noexcept { return size_ == size_t{0}; }
    [[nodiscard]] constexpr bool valid() const noexcept { return data_ != nullptr || size_ == size_t{0}; }

    [[nodiscard]] constexpr T* begin() const noexcept { return data_; }
    [[nodiscard]] constexpr T* end() const noexcept { return data_ ? data_ + size_ : nullptr; }

    [[nodiscard]] constexpr T& operator[](size_t index) const noexcept {
        RTOS_ASSUME(index < size_);
        return data_[index];
    }

    [[nodiscard]] constexpr Span<T> first(size_t count) const noexcept {
        const size_t n = (count < size_) ? count : size_;
        return Span<T>(data_, n);
    }

    [[nodiscard]] constexpr Span<T> last(size_t count) const noexcept {
        const size_t n = (count < size_) ? count : size_;
        return Span<T>(data_ ? data_ + (size_ - n) : nullptr, n);
    }

    [[nodiscard]] constexpr Span<T> subspan(size_t offset, size_t count = kDynamicExtent) const noexcept {
        if (offset >= size_) return Span<T>(nullptr, size_t{0});
        const size_t avail = size_ - offset;
        const size_t n = (count == kDynamicExtent || count > avail) ? avail : count;
        return Span<T>(data_ + offset, n);
    }
};

// ---------------------------------------------------------------------------
// Freestanding Monadic Expected<T, E> (ref-qualified overloads, zero exceptions)
// ---------------------------------------------------------------------------

/** @brief Tag wrapper carrying an error value into Expected<T, E>. */
template<class E>
struct Unexpected {
    E value;
    constexpr explicit Unexpected(const E& e) noexcept : value(e) {}
    constexpr explicit Unexpected(E&& e) noexcept : value(cpp26::move(e)) {}
};

template<class E>
[[nodiscard]] constexpr Unexpected<remove_cvref_t<E>> unexpected(E&& e) noexcept {
    return Unexpected<remove_cvref_t<E>>(cpp26::forward<E>(e));
}

/** @brief Zero-exception, zero-heap sum type for deterministic RTOS error handling.
 *
 * Uses shared implementations for const/non-const/rvalue
 * accessors and monadic combinators (and_then, transform, or_else, transform_error).
 */
template<class T, class E>
class Expected {
    static_assert(!is_same_v<remove_cv_t<T>, void>);
    // Defaulted union copies start the source's active member lifetime.
    static_assert(__is_trivially_copyable(T) && __is_trivially_copyable(E));
    union Storage {
        T val;
        E err;
        constexpr Storage() noexcept {}
        constexpr Storage(const T& v) noexcept : val(v) {}
        constexpr Storage(T&& v) noexcept : val(cpp26::move(v)) {}
        constexpr Storage(const Unexpected<E>& u) noexcept : err(u.value) {}
        constexpr Storage(Unexpected<E>&& u) noexcept : err(cpp26::move(u.value)) {}
        constexpr ~Storage() noexcept = default;
    } storage_;
    bool has_val_{false};

public:
    using value_type = T;
    using error_type = E;

    constexpr Expected() noexcept : storage_(T{}), has_val_(true) {}
    constexpr Expected(const T& v) noexcept : storage_(v), has_val_(true) {}
    constexpr Expected(T&& v) noexcept : storage_(cpp26::move(v)), has_val_(true) {}
    constexpr Expected(const Unexpected<E>& u) noexcept : storage_(u), has_val_(false) {}
    constexpr Expected(Unexpected<E>&& u) noexcept : storage_(cpp26::move(u)), has_val_(false) {}

    constexpr Expected(const Expected&) noexcept = default;
    constexpr Expected& operator=(const Expected&) noexcept = default;

    [[nodiscard]] constexpr bool has_value() const noexcept { return has_val_; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return has_val_; }

    [[nodiscard]] constexpr auto&& value() & noexcept {
        RTOS_ASSUME(has_val_);
        return storage_.val;
    }
    [[nodiscard]] constexpr auto&& value() const & noexcept {
        RTOS_ASSUME(has_val_);
        return storage_.val;
    }
    [[nodiscard]] constexpr auto&& value() && noexcept {
        RTOS_ASSUME(has_val_);
        return cpp26::move(*this).storage_.val;
    }
    [[nodiscard]] constexpr auto&& value() const && noexcept {
        RTOS_ASSUME(has_val_);
        return cpp26::move(*this).storage_.val;
    }

    [[nodiscard]] constexpr auto&& operator*() & noexcept {
        return value();
    }
    [[nodiscard]] constexpr auto&& operator*() const & noexcept {
        return value();
    }
    [[nodiscard]] constexpr auto&& operator*() && noexcept {
        return cpp26::move(*this).value();
    }
    [[nodiscard]] constexpr auto&& operator*() const && noexcept {
        return cpp26::move(*this).value();
    }

    [[nodiscard]] constexpr auto&& error() & noexcept {
        RTOS_ASSUME(!has_val_);
        return storage_.err;
    }
    [[nodiscard]] constexpr auto&& error() const & noexcept {
        RTOS_ASSUME(!has_val_);
        return storage_.err;
    }
    [[nodiscard]] constexpr auto&& error() && noexcept {
        RTOS_ASSUME(!has_val_);
        return cpp26::move(*this).storage_.err;
    }
    [[nodiscard]] constexpr auto&& error() const && noexcept {
        RTOS_ASSUME(!has_val_);
        return cpp26::move(*this).storage_.err;
    }

    [[nodiscard]] constexpr T value_or(const T& fallback) const noexcept {
        return has_val_ ? storage_.val : fallback;
    }

private:
    template<class Self, class Fn>
    static constexpr auto and_then_impl(Self&& self, Fn&& fn) noexcept {
        using Ret = remove_cvref_t<decltype(fn(cpp26::forward<Self>(self).value()))>;
        if (self.has_val_) return fn(cpp26::forward<Self>(self).value());
        return Ret(unexpected(cpp26::forward<Self>(self).error()));
    }
public:
    template<class Fn> [[nodiscard]] constexpr auto and_then(Fn&& fn) & noexcept {
        return and_then_impl(*this,cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto and_then(Fn&& fn) const & noexcept {
        return and_then_impl(*this,cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto and_then(Fn&& fn) && noexcept {
        return and_then_impl(cpp26::move(*this),cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto and_then(Fn&& fn) const && noexcept {
        return and_then_impl(cpp26::move(*this),cpp26::forward<Fn>(fn));
    }

private:
    template<class Self, class Fn>
    static constexpr auto transform_impl(Self&& self, Fn&& fn) noexcept {
        using U = remove_cvref_t<decltype(fn(cpp26::forward<Self>(self).value()))>;
        if constexpr (is_same_v<U, void>) {
            if (self.has_val_) {
                fn(cpp26::forward<Self>(self).value());
                return Expected<void, E>{};
            }
            return Expected<void, E>(unexpected(cpp26::forward<Self>(self).error()));
        } else {
            if (self.has_val_) return Expected<U, E>(fn(cpp26::forward<Self>(self).value()));
            return Expected<U, E>(unexpected(cpp26::forward<Self>(self).error()));
        }
    }
public:
    template<class Fn> [[nodiscard]] constexpr auto transform(Fn&& fn) & noexcept {
        return transform_impl(*this,cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto transform(Fn&& fn) const & noexcept {
        return transform_impl(*this,cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto transform(Fn&& fn) && noexcept {
        return transform_impl(cpp26::move(*this),cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto transform(Fn&& fn) const && noexcept {
        return transform_impl(cpp26::move(*this),cpp26::forward<Fn>(fn));
    }

private:
    template<class Self, class Fn>
    static constexpr auto or_else_impl(Self&& self, Fn&& fn) noexcept {
        using Ret = remove_cvref_t<decltype(fn(cpp26::forward<Self>(self).error()))>;
        if (self.has_val_) return Ret(cpp26::forward<Self>(self).value());
        return fn(cpp26::forward<Self>(self).error());
    }
public:
    template<class Fn> [[nodiscard]] constexpr auto or_else(Fn&& fn) & noexcept {
        return or_else_impl(*this,cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto or_else(Fn&& fn) const & noexcept {
        return or_else_impl(*this,cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto or_else(Fn&& fn) && noexcept {
        return or_else_impl(cpp26::move(*this),cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto or_else(Fn&& fn) const && noexcept {
        return or_else_impl(cpp26::move(*this),cpp26::forward<Fn>(fn));
    }

private:
    template<class Self, class Fn>
    static constexpr auto transform_error_impl(Self&& self, Fn&& fn) noexcept {
        using G = remove_cvref_t<decltype(fn(cpp26::forward<Self>(self).error()))>;
        if (self.has_val_) return Expected<T, G>(cpp26::forward<Self>(self).value());
        return Expected<T, G>(unexpected(fn(cpp26::forward<Self>(self).error())));
    }
public:
    template<class Fn> [[nodiscard]] constexpr auto transform_error(Fn&& fn) & noexcept {
        return transform_error_impl(*this,cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto transform_error(Fn&& fn) const & noexcept {
        return transform_error_impl(*this,cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto transform_error(Fn&& fn) && noexcept {
        return transform_error_impl(cpp26::move(*this),cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto transform_error(Fn&& fn) const && noexcept {
        return transform_error_impl(cpp26::move(*this),cpp26::forward<Fn>(fn));
    }
};

/** @brief Specialization of Expected<void, E> for fallible operations with no payload. */
template<class E>
class Expected<void, E> {
    E err_{};
    bool has_val_{true};

public:
    using value_type = void;
    using error_type = E;

    constexpr Expected() noexcept = default;
    constexpr Expected(const Unexpected<E>& u) noexcept : err_(u.value), has_val_(false) {}
    constexpr Expected(Unexpected<E>&& u) noexcept : err_(cpp26::move(u.value)), has_val_(false) {}

    [[nodiscard]] constexpr bool has_value() const noexcept { return has_val_; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return has_val_; }

    [[nodiscard]] constexpr auto&& error() & noexcept {
        RTOS_ASSUME(!has_val_);
        return err_;
    }
    [[nodiscard]] constexpr auto&& error() const & noexcept {
        RTOS_ASSUME(!has_val_);
        return err_;
    }
    [[nodiscard]] constexpr auto&& error() && noexcept {
        RTOS_ASSUME(!has_val_);
        return cpp26::move(*this).err_;
    }
    [[nodiscard]] constexpr auto&& error() const && noexcept {
        RTOS_ASSUME(!has_val_);
        return cpp26::move(*this).err_;
    }

private:
    template<class Self, class Fn>
    static constexpr auto and_then_impl(Self&& self, Fn&& fn) noexcept {
        using Ret = remove_cvref_t<decltype(fn())>;
        if (self.has_val_) return fn();
        return Ret(unexpected(cpp26::forward<Self>(self).error()));
    }
public:
    template<class Fn> [[nodiscard]] constexpr auto and_then(Fn&& fn) & noexcept {
        return and_then_impl(*this,cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto and_then(Fn&& fn) const & noexcept {
        return and_then_impl(*this,cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto and_then(Fn&& fn) && noexcept {
        return and_then_impl(cpp26::move(*this),cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto and_then(Fn&& fn) const && noexcept {
        return and_then_impl(cpp26::move(*this),cpp26::forward<Fn>(fn));
    }

private:
    template<class Self, class Fn>
    static constexpr auto or_else_impl(Self&& self, Fn&& fn) noexcept {
        using Ret = remove_cvref_t<decltype(fn(cpp26::forward<Self>(self).error()))>;
        if (self.has_val_) return Ret{};
        return fn(cpp26::forward<Self>(self).error());
    }
public:
    template<class Fn> [[nodiscard]] constexpr auto or_else(Fn&& fn) & noexcept {
        return or_else_impl(*this,cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto or_else(Fn&& fn) const & noexcept {
        return or_else_impl(*this,cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto or_else(Fn&& fn) && noexcept {
        return or_else_impl(cpp26::move(*this),cpp26::forward<Fn>(fn));
    }
    template<class Fn> [[nodiscard]] constexpr auto or_else(Fn&& fn) const && noexcept {
        return or_else_impl(cpp26::move(*this),cpp26::forward<Fn>(fn));
    }
};

} // namespace rtos::cpp26
