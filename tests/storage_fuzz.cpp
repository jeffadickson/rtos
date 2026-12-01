/** @file tests/storage_fuzz.cpp
 * @brief Stateful differential, double-power-cut, bad-block/ECC fault-injection,
 *        and raw-image corruption fuzzer for NexRT's RTOS_STORAGE JournalFs and
 *        22-bit Hamming-256 SECDED codec.
 *
 * Usage:
 *   storage_fuzz_test [--seed=N] [--campaigns=C] [--raw-iters=R]
 *
 * Designed to run fast inside CTest (including GCC ASan + UBSan) and scale to
 * deep multi-million-op campaigns via CLI flags.
 */
#include "rtos_storage.hpp"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <vector>

using namespace rtos::storage;

namespace {

struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed ? seed : 0x9E3779B97F4A7C15ull) {}
    uint64_t next64() {
        uint64_t x = state;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        state = x;
        return x * 0x2545F4914F6CDD1Dull;
    }
    uint32_t next32() { return static_cast<uint32_t>(next64() >> 32); }
    uint32_t range(uint32_t n) { return n ? (next32() % n) : 0u; }
    bool chance(uint32_t num, uint32_t den) { return range(den) < num; }
};

/// Adversarial raw flash emulator supporting variable-byte torn writes, partial
/// erases, 1-bit ECC upsets, and mid-flight bad-block failures.
template<uint32_t Blocks, uint32_t PagesPerBlock, uint32_t PageBytes>
struct AdversarialFlash {
    static constexpr uint32_t kTotalPages = Blocks * PagesPerBlock;
    std::vector<uint8_t> mem;
    std::vector<bool> ecc_flipped;
    std::vector<bool> factory_bad;

    int32_t cut_countdown{-1};
    uint32_t cut_tear_bytes{PageBytes / 2u};
    bool power_lost{false};
    int32_t fail_prog_block{-1};
    int32_t fail_erase_block{-1};

    AdversarialFlash()
        : mem(size_t(kTotalPages) * PageBytes, 0xFFu),
          ecc_flipped(kTotalPages, false),
          factory_bad(Blocks, false) {}

    void reset_erased() {
        std::fill(mem.begin(), mem.end(), 0xFFu);
        std::fill(ecc_flipped.begin(), ecc_flipped.end(), false);
        std::fill(factory_bad.begin(), factory_bad.end(), false);
        cut_countdown = -1;
        power_lost = false;
        fail_prog_block = -1;
        fail_erase_block = -1;
    }

    void restore_power() {
        power_lost = false;
        cut_countdown = -1;
    }

    FlashBackend backend() {
        Geometry g{PageBytes, 0u, PagesPerBlock, Blocks, 500u, FlashKind::parallel_nand, true};
        return {this, g, &read_cb, &prog_cb, &erase_cb, &bad_cb};
    }

    static bool bad_cb(void* ctx, uint32_t b) {
        const auto* s = static_cast<const AdversarialFlash*>(ctx);
        return b >= Blocks || s->factory_bad[b];
    }

    static IoStatus read_cb(void* ctx, uint32_t b, uint32_t p,
                            uint8_t* data, size_t len, uint8_t*, size_t) {
        auto* s = static_cast<AdversarialFlash*>(ctx);
        if (!data || len != PageBytes || b >= Blocks || p >= PagesPerBlock) return IoStatus::invalid;
        const size_t row = size_t(b) * PagesPerBlock + p;
        std::memcpy(data, s->mem.data() + row * PageBytes, PageBytes);
        // Simulate hardware/SW SECDED 1-bit correction reporting when an upset was tagged on this page
        if (s->ecc_flipped[row]) {
            return IoStatus::ecc_corrected;
        }
        return IoStatus::ok;
    }

    static IoStatus prog_cb(void* ctx, uint32_t b, uint32_t p,
                            const uint8_t* data, size_t len, const uint8_t*, size_t) {
        auto* s = static_cast<AdversarialFlash*>(ctx);
        if (!data || len != PageBytes || b >= Blocks || p >= PagesPerBlock) return IoStatus::invalid;
        if (s->power_lost) return IoStatus::bus_error;
        if (static_cast<int32_t>(b) == s->fail_prog_block) {
            // Leave partially programmed debris on a P_FAIL block
            const size_t off = (size_t(b) * PagesPerBlock + p) * PageBytes;
            for (size_t i = 0; i < 16u; ++i) s->mem[off + i] &= data[i];
            return IoStatus::bad_block;
        }
        const size_t row = size_t(b) * PagesPerBlock + p;
        const size_t off = row * PageBytes;
        if (s->cut_countdown == 0) {
            // Sudden power loss mid-page-program at arbitrary byte offset!
            const size_t torn = s->cut_tear_bytes < PageBytes ? s->cut_tear_bytes : (PageBytes - 1u);
            for (size_t i = 0; i < torn; ++i) {
                s->mem[off + i] &= data[i];
            }
            if (torn < PageBytes) {
                // Partially flipped transition byte
                s->mem[off + torn] &= static_cast<uint8_t>(data[torn] | 0xA5u);
            }
            s->power_lost = true;
            return IoStatus::bus_error;
        }
        if (s->cut_countdown > 0) --s->cut_countdown;
        for (size_t i = 0; i < PageBytes; ++i) {
            s->mem[off + i] &= data[i]; // Flash 1->0 AND programming semantics
        }
        s->ecc_flipped[row] = false;
        return IoStatus::ok;
    }

    static IoStatus erase_cb(void* ctx, uint32_t b) {
        auto* s = static_cast<AdversarialFlash*>(ctx);
        if (b >= Blocks) return IoStatus::invalid;
        if (s->power_lost) return IoStatus::bus_error;
        if (static_cast<int32_t>(b) == s->fail_erase_block) {
            return IoStatus::bad_block;
        }
        const size_t off = size_t(b) * PagesPerBlock * PageBytes;
        if (s->cut_countdown == 0) {
            // Sudden power loss mid-erase: random subset of bytes half-erased
            const size_t span = size_t(PagesPerBlock) * PageBytes;
            for (size_t i = 0; i < span; i += 7u) {
                s->mem[off + i] |= 0x55u;
            }
            s->power_lost = true;
            return IoStatus::bus_error;
        }
        if (s->cut_countdown > 0) --s->cut_countdown;
        std::memset(s->mem.data() + off, 0xFFu, size_t(PagesPerBlock) * PageBytes);
        for (uint32_t p = 0; p < PagesPerBlock; ++p) {
            s->ecc_flipped[size_t(b) * PagesPerBlock + p] = false;
        }
        return IoStatus::ok;
    }
};

struct FileOracle {
    std::optional<std::vector<uint8_t>> committed;
    std::optional<std::vector<uint8_t>> pending;
    bool in_flight{false};
};

template<size_t MaxFiles, size_t MaxBlocks, size_t PageBytes>
void verify_fs_against_oracle(JournalFs<MaxBlocks, MaxFiles, PageBytes>& fs,
                              const std::array<FileOracle, MaxFiles>& oracle,
                              uint64_t seed, uint32_t campaign) {
    uint8_t rd_buf[PageBytes]{};
    uint32_t matched_live = 0u;
    for (uint32_t id = 0; id < MaxFiles; ++id) {
        size_t got_len = 0;
        const FsResult r = fs.read_file(id, rd_buf, sizeof(rd_buf), got_len);
        auto matches = [&](const std::optional<std::vector<uint8_t>>& expect) -> bool {
            if (!expect.has_value()) return r == FsResult::not_found;
            return r == FsResult::ok && got_len == expect->size() &&
                   (got_len == 0 || std::memcmp(rd_buf, expect->data(), got_len) == 0);
        };
        if (!oracle[id].in_flight) {
            if (!matches(oracle[id].committed)) {
                std::fprintf(stderr, "STORAGE_FUZZ_FAIL seed=%llu campaign=%u file=%u (committed mismatch, r=%u len=%zu)\n",
                             static_cast<unsigned long long>(seed), campaign, id, static_cast<unsigned>(r), got_len);
                std::abort();
            }
        } else {
            if (!matches(oracle[id].committed) && !matches(oracle[id].pending)) {
                std::fprintf(stderr, "STORAGE_FUZZ_FAIL seed=%llu campaign=%u file=%u (torn in-flight corruption, r=%u len=%zu)\n",
                             static_cast<unsigned long long>(seed), campaign, id, static_cast<unsigned>(r), got_len);
                std::abort();
            }
        }
        if (r == FsResult::ok) ++matched_live;
    }
    const FsStats st = fs.stats();
    if (st.live_files != matched_live) {
        std::fprintf(stderr, "STORAGE_FUZZ_FAIL seed=%llu campaign=%u live_files mismatch (%u vs %u)\n",
                     static_cast<unsigned long long>(seed), campaign, st.live_files, matched_live);
        std::abort();
    }
}

/// 1. Stateful differential & double-power-cut / ECC / bad-block crash fuzzer.
void fuzz_journalfs_stateful(uint64_t seed, uint32_t campaigns) {
    constexpr uint32_t kBlocks = 8u;
    constexpr uint32_t kPagesPerBlock = 6u;
    constexpr uint32_t kPageBytes = 256u;
    constexpr size_t kMaxFiles = 8u;

    Rng rng(seed);
    uint64_t total_ops = 0;
    uint64_t total_power_cuts = 0;
    uint64_t total_double_cuts = 0;

    for (uint32_t c = 0; c < campaigns; ++c) {
        AdversarialFlash<kBlocks, kPagesPerBlock, kPageBytes> flash;
        if (rng.chance(1, 3)) {
            // Randomly mark 1 factory bad block
            flash.factory_bad[rng.range(kBlocks)] = true;
        }

        JournalFs<kBlocks, kMaxFiles, kPageBytes> fs;
        assert(fs.format(flash.backend()) == FsResult::ok);

        std::array<FileOracle, kMaxFiles> oracle{};
        const size_t max_payload = fs.max_file_bytes();

        auto run_op = [&](JournalFs<kBlocks, kMaxFiles, kPageBytes>& cur_fs) {
            const uint32_t op = rng.range(100u);
            const uint32_t id = rng.range(kMaxFiles);
            ++total_ops;

            if (op < 55u) {
                // Variable-length write (including 0, 1, boundary sizes, and max_file_bytes)
                size_t len = 0;
                const uint32_t bucket = rng.range(6u);
                if (bucket == 0u) len = 0u;
                else if (bucket == 1u) len = 1u;
                else if (bucket == 2u) len = max_payload;
                else if (bucket == 3u) len = max_payload - 1u;
                else len = 2u + rng.range(static_cast<uint32_t>(max_payload - 1u));

                std::vector<uint8_t> payload(len);
                for (size_t i = 0; i < len; ++i) payload[i] = static_cast<uint8_t>(rng.next32());

                oracle[id].pending = payload;
                oracle[id].in_flight = true;
                const FsResult r = cur_fs.write_file(id, payload.empty() ? nullptr : payload.data(), len);
                if (r == FsResult::ok) {
                    oracle[id].committed = payload;
                    oracle[id].in_flight = false;
                } else if (!flash.power_lost) {
                    // Clean failure without power loss (e.g. no_space/io_error) must leave committed intact!
                    oracle[id].in_flight = false;
                }
            } else if (op < 75u) {
                // Delete file (sometimes absent -> must return not_found)
                const bool was_present = oracle[id].committed.has_value();
                if (was_present) {
                    oracle[id].pending = std::nullopt;
                    oracle[id].in_flight = true;
                }
                const FsResult r = cur_fs.delete_file(id);
                if (!was_present) {
                    assert(r == FsResult::not_found);
                } else if (r == FsResult::ok) {
                    oracle[id].committed = std::nullopt;
                    oracle[id].in_flight = false;
                } else if (!flash.power_lost) {
                    oracle[id].in_flight = false;
                }
            } else if (op < 88u) {
                // Read & verify live state
                uint8_t buf[kPageBytes]{};
                size_t out_len = 0;
                const FsResult r = cur_fs.read_file(id, buf, sizeof(buf), out_len);
                if (oracle[id].committed.has_value()) {
                    assert(r == FsResult::ok && out_len == oracle[id].committed->size());
                    if (out_len > 0) assert(std::memcmp(buf, oracle[id].committed->data(), out_len) == 0);
                } else {
                    assert(r == FsResult::not_found);
                }
            } else if (op < 95u) {
                // Explicit GC step (never corrupts any committed file)
                (void)cur_fs.gc_step();
            } else {
                // Inject 1-bit ECC correction event on a random page to trigger scrubbing!
                const uint32_t row = rng.range(kBlocks * kPagesPerBlock);
                flash.ecc_flipped[row] = true;
            }
        };

        // Phase A: Warm-up clean workload to populate blocks and trigger wear/GC
        for (uint32_t i = 0; i < 20u; ++i) {
            run_op(fs);
        }
        verify_fs_against_oracle(fs, oracle, seed, c);

        // Phase B: Arm first sudden power cut at a random countdown & random tear byte offset
        flash.cut_tear_bytes = 1u + rng.range(kPageBytes - 1u);
        flash.cut_countdown = static_cast<int32_t>(rng.range(10u));
        for (uint32_t i = 0; i < 25u && !flash.power_lost; ++i) {
            run_op(fs);
        }
        if (flash.power_lost) ++total_power_cuts;

        // Cold reboot #1: remount fresh JournalFs and verify strict atomicity!
        flash.restore_power();
        JournalFs<kBlocks, kMaxFiles, kPageBytes> recovered1;
        assert(recovered1.mount(flash.backend()) == FsResult::ok);
        verify_fs_against_oracle(recovered1, oracle, seed, c);

        // Snap oracle to whichever atomic version (old or new) survived power cut #1
        for (uint32_t id = 0; id < kMaxFiles; ++id) {
            if (!oracle[id].in_flight) continue;
            uint8_t buf[kPageBytes]{};
            size_t len = 0;
            const FsResult r = recovered1.read_file(id, buf, sizeof(buf), len);
            if (r == FsResult::ok) oracle[id].committed = std::vector<uint8_t>(buf, buf + len);
            else oracle[id].committed = std::nullopt;
            oracle[id].in_flight = false;
        }

        // Phase C: Double-fault! Arm a SECOND power cut right during post-recovery GC/writes
        flash.cut_tear_bytes = 1u + rng.range(kPageBytes - 1u);
        flash.cut_countdown = static_cast<int32_t>(rng.range(6u));
        for (uint32_t i = 0; i < 15u && !flash.power_lost; ++i) {
            run_op(recovered1);
        }
        if (flash.power_lost) ++total_double_cuts;

        // Cold reboot #2: verify zero corruption even after back-to-back power failures!
        flash.restore_power();
        JournalFs<kBlocks, kMaxFiles, kPageBytes> recovered2;
        assert(recovered2.mount(flash.backend()) == FsResult::ok);
        verify_fs_against_oracle(recovered2, oracle, seed, c);

        // Verify post-recovery writability with a fresh sentinel write on file 0
        const uint8_t sentinel[12] = {'N','E','X','R','T','_','F','U','Z','Z','O','K'};
        const FsResult wr = recovered2.write_file(0u, sentinel, sizeof(sentinel));
        if (wr == FsResult::ok) {
            uint8_t check[32]{};
            size_t clen = 0;
            assert(recovered2.read_file(0u, check, sizeof(check), clen) == FsResult::ok);
            assert(clen == sizeof(sentinel) && std::memcmp(check, sentinel, sizeof(sentinel)) == 0);
        }
    }

    std::printf("PASS: JournalFs stateful crash/double-fault fuzzer (%u campaigns, %llu ops, %llu cuts, %llu double-cuts, seed=%llu)\n",
                campaigns, static_cast<unsigned long long>(total_ops),
                static_cast<unsigned long long>(total_power_cuts),
                static_cast<unsigned long long>(total_double_cuts),
                static_cast<unsigned long long>(seed));
}

/// 2. Untrusted / corrupted raw flash image fuzzer on JournalFs::mount().
void fuzz_journalfs_raw_mount(uint64_t seed, uint32_t iters) {
    constexpr uint32_t kBlocks = 6u;
    constexpr uint32_t kPagesPerBlock = 4u;
    constexpr uint32_t kPageBytes = 256u;
    constexpr size_t kMaxFiles = 6u;

    Rng rng(seed ^ 0xA5A55A5Au);

    // Prepare a valid baseline populated flash image to mutate from
    AdversarialFlash<kBlocks, kPagesPerBlock, kPageBytes> baseline;
    {
        JournalFs<kBlocks, kMaxFiles, kPageBytes> fs;
        assert(fs.format(baseline.backend()) == FsResult::ok);
        for (uint32_t i = 0; i < 10u; ++i) {
            uint8_t payload[24]{};
            std::memset(payload, static_cast<int>(0x20u + i), sizeof(payload));
            (void)fs.write_file(i % kMaxFiles, payload, sizeof(payload));
        }
    }

    for (uint32_t iter = 0; iter < iters; ++iter) {
        AdversarialFlash<kBlocks, kPagesPerBlock, kPageBytes> flash;
        const uint32_t mode = rng.range(4u);
        if (mode == 0u) {
            // Mutate valid baseline image
            flash.mem = baseline.mem;
        } else if (mode == 1u) {
            // Pure random garbage
            for (auto& b : flash.mem) b = static_cast<uint8_t>(rng.next32());
        } else if (mode == 2u) {
            // All-zeroes or all-0xFF with injected crafted headers
            std::fill(flash.mem.begin(), flash.mem.end(), rng.chance(1, 2) ? 0x00u : 0xFFu);
        } else {
            // Crafted RecordHeaders with valid header_crc32 but adversarial fields!
            flash.mem = baseline.mem;
            const uint32_t target_row = rng.range(kBlocks * kPagesPerBlock);
            uint8_t* page = flash.mem.data() + size_t(target_row) * kPageBytes;
            RecordHeader hdr{};
            hdr.magic = kJournalMagic;
            hdr.version = rng.chance(4, 5) ? kJournalVersion : static_cast<uint16_t>(rng.next32());
            hdr.type = static_cast<uint8_t>(rng.range(8u));
            hdr.file_id = rng.chance(1, 2) ? rng.range(kMaxFiles) : (kMaxFiles + rng.range(100u));
            hdr.payload_bytes = rng.chance(1, 2)
                                    ? (kPageBytes - sizeof(RecordHeader) + 1u + rng.range(1000u))
                                    : rng.range(kPageBytes - sizeof(RecordHeader) + 1u);
            hdr.sequence = rng.chance(1, 4) ? UINT64_MAX : rng.next64();
            hdr.erase_count = rng.next32();
            const size_t safe_len = hdr.payload_bytes <= (kPageBytes - sizeof(RecordHeader))
                                        ? hdr.payload_bytes
                                        : (kPageBytes - sizeof(RecordHeader));
            hdr.payload_crc32 = rng.chance(1, 2)
                                    ? crc32c(page + sizeof(RecordHeader), safe_len)
                                    : rng.next32();
            hdr.header_crc32 = crc32c(&hdr, offsetof(RecordHeader, header_crc32));
            std::memcpy(page, &hdr, sizeof(hdr));
        }

        // Apply additional random byte corruptions
        const uint32_t flips = 1u + rng.range(12u);
        for (uint32_t f = 0; f < flips; ++f) {
            flash.mem[rng.range(static_cast<uint32_t>(flash.mem.size()))] ^= static_cast<uint8_t>(1u << rng.range(8u));
        }

        JournalFs<kBlocks, kMaxFiles, kPageBytes> fs;
        const FsResult mr = fs.mount(flash.backend());
        if (mr == FsResult::ok) {
            uint8_t rd[kPageBytes]{};
            for (uint32_t id = 0; id < kMaxFiles; ++id) {
                size_t len = 0;
                const FsResult rr = fs.read_file(id, rd, sizeof(rd), len);
                if (rr == FsResult::ok) {
                    assert(len <= fs.max_file_bytes());
                }
            }
            (void)fs.gc_step();
            const uint8_t probe[4] = {1, 2, 3, 4};
            (void)fs.write_file(0u, probe, sizeof(probe));
        }
    }

    std::printf("PASS: JournalFs raw-image corruption fuzzer (%u crafted/mutated images, seed=%llu)\n",
                iters, static_cast<unsigned long long>(seed));
}

/// 3. Bit-exact differential fuzz of optimized branchless hamming256_encode vs textbook formula.
void fuzz_hamming256_differential(uint64_t seed, uint32_t iters) {
    Rng rng(seed ^ 0x55AA33CCu);
    auto ref_encode = [](const uint8_t data[256], uint8_t ecc[3]) {
        uint32_t p_even = 0, p_odd = 0;
        for (uint32_t byte_idx = 0; byte_idx < 256u; ++byte_idx) {
            const uint8_t b = data[byte_idx];
            for (uint32_t bit = 0; bit < 8u; ++bit) {
                if (((b >> bit) & 1u) != 0u) {
                    const uint32_t idx = (byte_idx << 3) | bit;
                    p_odd ^= idx;
                    p_even ^= (~idx) & 0x7FFu;
                }
            }
        }
        const uint32_t packed = (p_even & 0x7FFu) | ((p_odd & 0x7FFu) << 11);
        ecc[0] = static_cast<uint8_t>(packed & 0xFFu);
        ecc[1] = static_cast<uint8_t>((packed >> 8) & 0xFFu);
        ecc[2] = static_cast<uint8_t>((packed >> 16) & 0x3Fu);
    };

    for (uint32_t i = 0; i < iters; ++i) {
        uint8_t data[256]{};
        for (auto& b : data) b = static_cast<uint8_t>(rng.next32());
        uint8_t fast_ecc[3]{}, slow_ecc[3]{};
        hamming256_encode(data, fast_ecc);
        ref_encode(data, slow_ecc);
        assert(std::memcmp(fast_ecc, slow_ecc, 3u) == 0);

        // Random 1-bit flip must always correct back to original
        uint8_t copy[256]{};
        std::memcpy(copy, data, 256u);
        const uint32_t bit = rng.range(2048u);
        copy[bit >> 3] ^= static_cast<uint8_t>(1u << (bit & 7u));
        assert(hamming256_correct(copy, fast_ecc) == EccStatus::corrected_1bit);
        assert(std::memcmp(copy, data, 256u) == 0);

        // Random distinct 2-bit flip must always report uncorrectable_2bit
        const uint32_t b1 = rng.range(2048u);
        uint32_t b2 = rng.range(2047u);
        if (b2 >= b1) ++b2;
        copy[b1 >> 3] ^= static_cast<uint8_t>(1u << (b1 & 7u));
        copy[b2 >> 3] ^= static_cast<uint8_t>(1u << (b2 & 7u));
        assert(hamming256_correct(copy, fast_ecc) == EccStatus::uncorrectable_2bit);
    }
    std::printf("PASS: Hamming-256 differential fuzzer (%u random 256B blocks, seed=%llu)\n",
                iters, static_cast<unsigned long long>(seed));
}

} // namespace

int main(int argc, char** argv) {
    uint64_t seed = 0x20261129ull;
    uint32_t campaigns = 160u;
    uint32_t raw_iters = 400u;

    for (int i = 1; i < argc; ++i) {
        if (std::strncmp(argv[i], "--seed=", 7) == 0) {
            seed = std::strtoull(argv[i] + 7, nullptr, 0);
        } else if (std::strncmp(argv[i], "--campaigns=", 12) == 0) {
            campaigns = static_cast<uint32_t>(std::strtoul(argv[i] + 12, nullptr, 0));
        } else if (std::strncmp(argv[i], "--raw-iters=", 12) == 0) {
            raw_iters = static_cast<uint32_t>(std::strtoul(argv[i] + 12, nullptr, 0));
        }
    }

    fuzz_hamming256_differential(seed, 500u);
    fuzz_journalfs_stateful(seed, campaigns);
    fuzz_journalfs_raw_mount(seed, raw_iters);
    return 0;
}
