/** @file
 * @brief Comprehensive compile-time and runtime verification of NexRT's ISO C++26 port.
 *
 * Exercises:
 *   1. Selected C++20 or newer mode and P2741R3 user-generated static_asserts
 *   2. P0543R3 freestanding saturation arithmetic (add_sat, sub_sat, mul_sat, saturate_cast)
 *   3. P2662R3 pack indexing (NthType) and compile-time multi-lock rtos::safe::with_locks()
 *   4. P2169R4 placeholder variables (`_`) for multiple RAII critical sections in one scope
 *   5. Const and mutable access across Expected, Ring::peek, StaticTask::thread, Flash Mocks
 *   6. P2128R6 multidimensional subscript `flash[block, page]` and `Pool[slot, offset]`
 *   7. P1169R4 `static operator()` stateless constexpr Hamming256Codec and Crc32C
 *   8. Freestanding Span<T, Extent> and monadic Expected<T, E> pipelines across
 *      JournalFs, FixedPool, Queue, and TypedChannel.
 */
#include "sync_model.hpp"
#include "rtos_cpp26.hpp"
#include "rtos_safe.hpp"
#include "rtos_static.hpp"
#include "rtos_pool.hpp"
#include "rtos_storage.hpp"
#include "rtos_flash_mocks.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace rtos;
using namespace rtos::cpp26;

// ---------------------------------------------------------------------------
// 1. Compile-time ISO C++26 feature & constexpr verification
// ---------------------------------------------------------------------------

static_assert(__cplusplus >= 202002L);
using Probe = Expected<int,unsigned>;
Probe& probe(); // Unevaluated expressions only.
static_assert(is_same_v<decltype(static_cast<Probe&>(probe()).value()),int&>);
static_assert(is_same_v<decltype(static_cast<const Probe&>(probe()).error()),const unsigned&>);
static_assert(is_same_v<decltype(Probe{1}.value()),int&&>);

// P2741R3 user-generated static_assert messages
static_assert(true, RTOS_DIAGNOSTIC(format_lock_order_error<1, 2>()));
static_assert(true, RTOS_DIAGNOSTIC(format_range_error("TestParam", 7u, 1u, 16u)));
static_assert(true, RTOS_DIAGNOSTIC(format_alignment_error("TestAlign", 64u, 16u)));
static_assert(true, RTOS_DIAGNOSTIC(format_size_limit_error("TestMsg", 32u, 128u)));

// P2662R3 pack indexing via NthType
static_assert(is_same_v<NthType<size_t{0}, uint8_t, uint16_t, uint32_t>, uint8_t>);
static_assert(is_same_v<NthType<size_t{1}, uint8_t, uint16_t, uint32_t>, uint16_t>);
static_assert(is_same_v<NthType<size_t{2}, uint8_t, uint16_t, uint32_t>, uint32_t>);

// P0543R3 freestanding saturation arithmetic (unsigned + signed edge cases)
static_assert(add_sat<uint32_t>(UINT32_MAX, 1u) == UINT32_MAX);
static_assert(add_sat<uint32_t>(100u, 250u) == 350u);
static_assert(sub_sat<uint32_t>(0u, 1u) == 0u);
static_assert(sub_sat<uint32_t>(5u, 99u) == 0u);
static_assert(mul_sat<uint16_t>(1000u, 1000u) == UINT16_MAX);
static_assert(add_sat<int8_t>(120, 20) == 127);
static_assert(add_sat<int8_t>(-120, -20) == -128);
static_assert(sub_sat<int8_t>(-120, 20) == -128);
static_assert(sub_sat<int8_t>(120, -20) == 127);
static_assert(mul_sat<int8_t>(-50, 10) == -128);
static_assert(mul_sat<int8_t>(-50, -10) == 127);
static_assert(saturate_cast<uint8_t>(-42) == 0u);
static_assert(saturate_cast<uint8_t>(999) == 255u);
static_assert(saturate_cast<int8_t>(300u) == 127);
static_assert(saturate_cast<int16_t>(-100000) == INT16_MIN);

// Freestanding byteswap, to_underlying, bit_cast
static_assert(byteswap(uint16_t{0x1234u}) == 0x3412u);
static_assert(byteswap(uint32_t{0x12345678u}) == 0x78563412u);
static_assert(byteswap(uint64_t{0x0102030405060708ull}) == 0x0807060504030201ull);
static_assert(to_underlying(storage::FsResult::ok) == 0u);
static_assert(bit_cast<uint32_t>(int32_t{-1}) == 0xFFFFFFFFu);

// Compile-time constexpr Hamming-256 SECDED via C++23/26 static operator()!
consteval bool verify_constexpr_hamming256() {
    uint8_t block[size_t{256}]{};
    for (size_t i = size_t{0}; i < size_t{256}; ++i) {
        block[i] = static_cast<uint8_t>((i * size_t{37} + size_t{11}) & size_t{0xFF});
    }
    const auto ecc = storage::Hamming256Codec{}(Span<const uint8_t, size_t{256}>(block, size_t{256}));
    if (storage::Hamming256Codec::correct(Span<uint8_t, size_t{256}>(block, size_t{256}), ecc) != storage::EccStatus::clean) {
        return false;
    }
    // Flip 1 data bit and verify exact constexpr repair
    block[size_t{173}] ^= 0x40u;
    if (storage::Hamming256Codec::correct(Span<uint8_t, size_t{256}>(block, size_t{256}), ecc) != storage::EccStatus::corrected_1bit) {
        return false;
    }
    if (block[size_t{173}] != static_cast<uint8_t>((size_t{173} * size_t{37} + size_t{11}) & size_t{0xFF})) {
        return false;
    }
    // Flip 2 bits and verify uncorrectable detection
    block[size_t{3}] ^= 0x01u;
    block[size_t{99}] ^= 0x80u;
    return storage::Hamming256Codec::correct(Span<uint8_t, size_t{256}>(block, size_t{256}), ecc) ==
           storage::EccStatus::uncorrectable_2bit;
}
static_assert(verify_constexpr_hamming256(), "Compile-time constexpr Hamming-256 SECDED self-test failed");

// Compile-time constexpr monadic Expected<T, E> pipeline with Deducing `this`
consteval int verify_constexpr_expected() {
    auto ok = Expected<int, uint8_t>(21)
                  .transform([](int v) { return v * 2; })
                  .and_then([](int v) -> Expected<int, uint8_t> { return v + 1; })
                  .value_or(-1);
    auto err = Expected<int, uint8_t>(unexpected(uint8_t{7}))
                   .transform([](int v) { return v * 2; })
                   .or_else([](uint8_t e) -> Expected<int, uint8_t> { return int(e) * 10; })
                   .value_or(-1);
    return ok + err; // 43 + 70 = 113
}
static_assert(verify_constexpr_expected() == 113);

namespace {
static Thread worker{};
static safe::OrderedLock<uint32_t, 1> lock_a(10u);
static safe::OrderedLock<uint32_t, 3> lock_b(20u);
static safe::OrderedLock<uint32_t, 7> lock_c(30u);
static FixedPool<size_t{32}, size_t{4}> slab_pool{};
static safe::TypedChannel<uint32_t, size_t{4}> chan{};
static storage::mocks::SerialNorMock<size_t{8}, size_t{8}, size_t{256}> nor_mock{};
static storage::mocks::ParallelNandMock<size_t{8}, size_t{8}, size_t{256}, size_t{16}> nand_mock{};
static storage::JournalFs<size_t{8}, size_t{8}, size_t{256}> jfs{};
} // namespace

static void test_static_message_formatting() {
    const auto m = format_lock_order_error<1, 4>();
    assert(std::strcmp(m.data(),
                       "Lock-order violation: cannot acquire OrderedLock<1> while holding LockToken<4> (require AcquireLevel > HeldLevel)") == 0);
    assert(m.size() == std::strlen(m.data()));

    const auto r = format_range_error("RTOS_MAX_THREADS", 300u, 1u, 255u);
    assert(std::strcmp(r.data(), "RTOS_MAX_THREADS=300 out of allowed range [1..255]") == 0);
}

static void test_multi_lock_and_placeholders() {
    model::use(worker, 2);
    model::scheduler.add(worker);

    // P2169R4: multiple anonymous `_` RAII critical sections in the same scope
    {
#if __cplusplus > 202302L && defined(__cpp_placeholder_variables)
        detail::Critical _;
        detail::Critical _;
#else
        detail::Critical outer;
        detail::Critical inner;
#endif
    }

    // P2662R3 pack-indexed multi-lock acquisition (levels 1 < 3 < 7)
    uint32_t sum = 0u;
    const Result res = safe::with_locks(
        safe::RootLockToken{}, 10u,
        [&](auto tok, uint32_t& a, uint32_t& b, uint32_t& c) {
            static_assert(decltype(tok)::level == 7u);
            a += 1u;
            b += 2u;
            c += 3u;
            sum = a + b + c;
        },
        lock_a, lock_b, lock_c);
    assert(res == Result::ok);
    assert(sum == 66u);
    assert(lock_a.snapshot().owner == nullptr);
    assert(lock_b.snapshot().owner == nullptr);
    assert(lock_c.snapshot().owner == nullptr);

    // Monadic FixedPool::allocate_expected() returning static-extent Span<uint8_t, 32>
    auto blk = slab_pool.allocate_expected();
    assert(blk.has_value());
    assert(blk.value().size() == size_t{32});
    blk.value()[size_t{0}] = 0xA5u;
    blk.value()[size_t{31}] = 0x5Au;
    assert(slab_pool.release(blk.value()) == Result::ok);

    // Monadic TypedChannel::ThreadReceiver::receive_expected()
    auto tx = chan.thread_sender();
    auto rx = chan.thread_receiver();
    assert(rx.receive_expected().error() == Result::empty);
    assert(tx.send(1234u) == Result::ok);
    const uint32_t doubled = rx.receive_expected()
                                 .transform([](uint32_t v) { return v * 2u; })
                                 .value_or(0u);
    assert(doubled == 2468u);

    // Ring const and mutable peek() + pop_expected() + Pool multidimensional operator[slot, offset]
    static_storage::Ring<uint32_t, size_t{4}> ring{};
    assert(ring.push(77u) == static_storage::Result::ok);
    const auto& cring = ring;
    assert(*ring.peek() == 77u);
    assert(*cring.peek() == 77u);
    assert(ring.pop_expected().value_or(0u) == 77u);
    assert(ring.pop_expected().error() == static_storage::Result::empty);

    static_storage::Pool<size_t{2}, size_t{16}> pool{};
    static_storage::Token tok{};
    static_storage::MutableBytes mb{};
    assert(pool.acquire(tok, mb) == static_storage::Result::ok);
#if __cplusplus > 202002L && defined(__cpp_multidimensional_subscript)
    pool[tok.slot, size_t{5}] = 0xCCu;
#else
    pool.at(tok.slot, size_t{5}) = 0xCCu;
#endif
    const auto& cpool = pool;
    assert((cpool.at(tok.slot, size_t{5})) == 0xCCu);
    assert(mb.as_span()[size_t{5}] == 0xCCu);
    assert(pool.release(tok) == static_storage::Result::ok);
}

static void test_storage_span_expected_and_multidim_flash() {
    storage::SerialNorAdapter adapter{};
    assert(adapter.initialize(nor_mock.spi_bus(), 8u, 8u, 256u, 100u));
    const auto backend = adapter.backend();
    assert(jfs.format(backend) == storage::FsResult::ok);

    const uint8_t payload[6] = {'C', '+', '+', '2', '6', '!'};
    uint8_t read_buf[32]{};

    // Monadic mount -> write -> read pipeline using Span + Expected
    auto chain = jfs.mount_expected(backend)
                     .and_then([&](const storage::FsStats&) {
                         return jfs.write_file_expected(2u, Span<const uint8_t>(payload));
                     })
                     .and_then([&]() {
                         return jfs.read_file_expected(2u, Span<uint8_t>(read_buf));
                     });
    assert(chain.has_value());
    assert(chain.value().size() == size_t{6});
    assert(std::memcmp(chain.value().data(), payload, size_t{6}) == 0);

    // P1169R4 static operator() CRC32C functor over Span
    const uint32_t c1 = storage::Crc32C{}(Span<const uint8_t>(payload));
    const uint32_t c2 = storage::crc32c(payload, sizeof(payload));
    assert(c1 == c2);

    // P2128R6 multidimensional flash[block, page] on SerialNorMock & ParallelNandMock
#if __cplusplus > 202002L && defined(__cpp_multidimensional_subscript)
    auto page00 = nor_mock[0u, 0u];
#else
    auto page00 = nor_mock.at(0u, 0u);
#endif
    static_assert(decltype(page00)::extent == size_t{256});
    assert(page00.size() == size_t{256});
    const auto& cnor = nor_mock;
    assert((cnor.at(0u, 0u))[size_t{0}] == page00[size_t{0}]);

    nand_mock.at(1u, 2u)[size_t{17}] = 0x3Cu;
    const auto& cnand = nand_mock;
    assert((cnand.at(1u, 2u))[size_t{17}] == 0x3Cu);

    // Monadic delete + not_found verification
    auto del = jfs.delete_file_expected(2u);
    assert(del.has_value());
    auto missing = jfs.read_file_expected(2u, Span<uint8_t>(read_buf));
    assert(!missing.has_value());
    assert(missing.error() == storage::FsResult::not_found);
}

int main() {
    test_static_message_formatting();
    test_multi_lock_and_placeholders();
    test_storage_span_expected_and_multidim_flash();
    std::printf("Portable vocabulary test passed (__cplusplus=%ld).\n", __cplusplus);
    return 0;
}
