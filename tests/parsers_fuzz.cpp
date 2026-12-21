/** @file tests/parsers_fuzz.cpp
 * @brief CRC-aware fuzzing harness for all NexRT untrusted-input binary & text surfaces:
 *   1. rtos::elf::Loader::load (RV32IM + ARMv7-M ELF32 headers, sections, symbols, relocs)
 *   2. cameo::embed::StaticVm + PackageReceiver + MonitorBridge (CRC-recomputed CEMB v1)
 *   3. rtos::script::Vm::execute (CRC-recomputed .nxs packages & random instructions)
 *   4. rtos::monitor::Session::feed_bytes (arbitrary UART byte streams)
 *
 * Usage:
 *   parsers_fuzz_test [--seed=N] [--iters=M]
 */
#include "rtos_cameo_embed.hpp"
#include "rtos_elf_loader.hpp"
#include "rtos_monitor.hpp"
#include "rtos_script.hpp"
#include "scripts/cameo_axi_diag_image.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

// Minimal host stubs for kernel functions referenced by rtos_cameo_embed.hpp
namespace rtos {
Tick ticks() { return 100u; }
bool sleep_for(Tick) { return true; }
void yield() {}
SystemInfo snapshot(ThreadInfo*, size_t) { return {}; }
} // namespace rtos

namespace {

struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed ? seed : 0xD1B54A32D192ED03ull) {}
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

void push_u16(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xffu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
}

void push_u32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xffu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xffu));
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xffu));
}

std::vector<uint8_t> make_seed_elf32(uint16_t e_machine, bool is_rela) {
    std::vector<uint8_t> text(16, 0u);
    std::vector<uint8_t> strtab = {0, 'm', 'a', 'i', 'n', 0, 'f', 'n', 0, 0, 0, 0};
    std::vector<uint8_t> symtab;
    for (int i = 0; i < 4; ++i) push_u32(symtab, 0u);
    push_u32(symtab, 1u); push_u32(symtab, 0u); push_u32(symtab, 16u);
    symtab.push_back(0x12u); symtab.push_back(0u); push_u16(symtab, 1u);
    push_u32(symtab, 6u); push_u32(symtab, 0u); push_u32(symtab, 0u);
    symtab.push_back(0x10u); symtab.push_back(0u); push_u16(symtab, 0u);

    std::vector<uint8_t> rels;
    push_u32(rels, 0u);
    push_u32(rels, (2u << 8) | (e_machine == 243u ? 1u : 2u));
    if (is_rela) push_u32(rels, 0u);

    const uint32_t text_off = 52u;
    const uint32_t str_off = text_off + static_cast<uint32_t>(text.size());
    const uint32_t sym_off = str_off + static_cast<uint32_t>(strtab.size());
    const uint32_t rel_off = sym_off + static_cast<uint32_t>(symtab.size());
    const uint32_t sh_off = rel_off + static_cast<uint32_t>(rels.size());

    std::vector<uint8_t> elf;
    elf.push_back(0x7fu); elf.push_back('E'); elf.push_back('L'); elf.push_back('F');
    elf.push_back(1u); elf.push_back(1u); elf.push_back(1u);
    for (int i = 0; i < 9; ++i) elf.push_back(0u);
    push_u16(elf, 1u); push_u16(elf, e_machine); push_u32(elf, 1u);
    push_u32(elf, 0u); push_u32(elf, 0u); push_u32(elf, sh_off); push_u32(elf, 0u);
    push_u16(elf, 52u); push_u16(elf, 0u); push_u16(elf, 0u);
    push_u16(elf, 40u); push_u16(elf, 5u); push_u16(elf, 2u);

    elf.insert(elf.end(), text.begin(), text.end());
    elf.insert(elf.end(), strtab.begin(), strtab.end());
    elf.insert(elf.end(), symtab.begin(), symtab.end());
    elf.insert(elf.end(), rels.begin(), rels.end());

    auto push_sh = [&](uint32_t type, uint32_t flags, uint32_t off, uint32_t sz,
                       uint32_t link, uint32_t info, uint32_t align, uint32_t entsz) {
        push_u32(elf, 0u); push_u32(elf, type); push_u32(elf, flags); push_u32(elf, 0u);
        push_u32(elf, off); push_u32(elf, sz); push_u32(elf, link); push_u32(elf, info);
        push_u32(elf, align); push_u32(elf, entsz);
    };
    push_sh(0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u);
    push_sh(1u, 0x6u, text_off, static_cast<uint32_t>(text.size()), 0u, 0u, 4u, 0u);
    push_sh(3u, 0u, str_off, static_cast<uint32_t>(strtab.size()), 0u, 0u, 1u, 0u);
    push_sh(2u, 0u, sym_off, static_cast<uint32_t>(symtab.size()), 2u, 1u, 4u, 16u);
    push_sh(is_rela ? 4u : 9u, 0u, rel_off, static_cast<uint32_t>(rels.size()),
            3u, 1u, 4u, is_rela ? 12u : 8u);
    return elf;
}

void noop_icache(uintptr_t, size_t, void*) {}

/// 1. ELF32 Loader structure-aware + raw mutation fuzzer (RV32IM & ARMv7-M).
void fuzz_elf_loader(uint64_t seed, uint32_t iters) {
    Rng rng(seed ^ 0xE1F32000ull);
    const auto seed_rv = make_seed_elf32(243u, true);
    const auto seed_arm = make_seed_elf32(40u, false);

    alignas(16) uint8_t arena[256]{};
    const rtos::elf::ExportSymbol exports[] = {
        {"fn", reinterpret_cast<uintptr_t>(arena) + 0x80u, 1u},
    };
    rtos::elf::LoadConfig cfg{};
    cfg.expected_arch = rtos::elf::TargetArch::any;
    cfg.exports = exports;
    cfg.export_count = 1u;
    cfg.entry_symbol = "main";
    cfg.sync_icache = noop_icache;

    rtos::elf::Loader loader;
    uint32_t ok_count = 0;

    for (uint32_t i = 0; i < iters; ++i) {
        std::vector<uint8_t> img;
        const uint32_t kind = rng.range(4u);
        if (kind == 0u) {
            img = seed_rv;
        } else if (kind == 1u) {
            img = seed_arm;
        } else if (kind == 2u) {
            // Random length 0..384 bytes
            img.resize(rng.range(385u));
            for (auto& b : img) b = static_cast<uint8_t>(rng.next32());
        } else {
            // Mutate copy of seed + truncate or extend
            img = rng.chance(1, 2) ? seed_rv : seed_arm;
            const size_t new_sz = rng.range(static_cast<uint32_t>(img.size() + 64u));
            img.resize(new_sz, static_cast<uint8_t>(rng.next32()));
        }

        if (!img.empty() && kind != 2u) {
            const uint32_t muts = 1u + rng.range(10u);
            for (uint32_t m = 0; m < muts; ++m) {
                const uint32_t pos = rng.range(static_cast<uint32_t>(img.size()));
                const uint32_t op = rng.range(4u);
                if (op == 0u) img[pos] ^= static_cast<uint8_t>(1u << rng.range(8u));
                else if (op == 1u) img[pos] = 0xFFu;
                else if (op == 2u) img[pos] = 0x00u;
                else img[pos] = static_cast<uint8_t>(rng.next32());
            }
        }

        const size_t arena_sz = rng.chance(1, 4) ? rng.range(sizeof(arena) + 1u) : sizeof(arena);
        rtos::elf::LoadedModule mod{};
        const auto st = loader.load(img.empty() ? nullptr : img.data(), img.size(), arena, arena_sz, cfg, mod);
        if (st == rtos::elf::LoadStatus::ok) {
            ++ok_count;
            assert(mod.state == rtos::elf::SlotState::ready);
            assert(mod.arena_used <= arena_sz);
            rtos::elf::Loader::unload(mod, arena, arena_sz);
        }
    }
    std::printf("PASS: ELF32 loader fuzzer (%u mutated ELF blobs, %u valid loads, seed=%llu)\n",
                iters, ok_count, static_cast<unsigned long long>(seed));
}

/// 2. CRC-aware Cameo.Embed StaticVm + PackageReceiver + MonitorBridge fuzzer.
void fuzz_cameo_embed(uint64_t seed, uint32_t iters) {
    using Req = nexrt::tests::cameo_diag::kAxiDiagImage_requirements;
    using FuzzVm = cameo::embed::StaticVm<
        Req::stack_slots, Req::frames, Req::globals,
        Req::boxes, Req::closures, Req::records, Req::record_slots,
        48, 32, 8>;

    Rng rng(seed ^ 0xCA3E0E3Bull);
    static FuzzVm vm;
    static cameo::nexrt::MonitorBridge<FuzzVm, 4096> bridge;
    bridge.attach(vm, 256u);

    auto noop_bus_read = [](void*, uint64_t, uint8_t, uint64_t& out) noexcept -> bool {
        out = 0x00000004u;
        return true;
    };
    auto noop_bus_write = [](void*, uint64_t, uint8_t, uint64_t) noexcept -> bool {
        return true;
    };
    auto noop_fence = [](void*) noexcept {};
    vm.set_bus_backend({nullptr, noop_bus_read, noop_bus_write, noop_fence});
    (void)vm.add_memory_window(cameo::nexrt::AxiWindowPresets::riscue_uartlite());
    (void)vm.add_memory_window(cameo::nexrt::AxiWindowPresets::nexrt_hwsched());
    (void)vm.add_memory_window(cameo::nexrt::AxiWindowPresets::ram_window(0x20000000ULL, 0x200u, true));

    static cameo::nexrt::HostServices host{};
    host.install_into(vm);

    const std::vector<uint8_t> base_img(
        nexrt::tests::cameo_diag::kAxiDiagImage,
        nexrt::tests::cameo_diag::kAxiDiagImage + sizeof(nexrt::tests::cameo_diag::kAxiDiagImage));

    uint32_t loaded_count = 0;
    for (uint32_t i = 0; i < iters; ++i) {
        std::vector<uint8_t> img = base_img;
        const uint32_t mut_kind = rng.range(5u);
        if (mut_kind == 0u) {
            // Mutate bytecode / section table bytes while keeping header length & recomputing CRC-32C!
            const uint32_t flips = 1u + rng.range(16u);
            for (uint32_t f = 0; f < flips; ++f) {
                const size_t pos = 16u + rng.range(static_cast<uint32_t>(img.size() - 16u));
                img[pos] ^= static_cast<uint8_t>(1u << rng.range(8u));
            }
        } else if (mut_kind == 1u) {
            // Mutate header counts / offsets [16..80)
            for (uint32_t f = 0; f < 4u; ++f) {
                const size_t pos = 16u + rng.range(64u);
                img[pos] = static_cast<uint8_t>(rng.next32());
            }
        } else if (mut_kind == 2u) {
            // Truncate or grow random slice
            const size_t n = rng.range(static_cast<uint32_t>(img.size()));
            img.resize(n);
            if (img.size() >= 12u) {
                const uint32_t sz = static_cast<uint32_t>(img.size());
                img[8] = static_cast<uint8_t>(sz & 0xFFu);
                img[9] = static_cast<uint8_t>((sz >> 8) & 0xFFu);
                img[10] = static_cast<uint8_t>((sz >> 16) & 0xFFu);
                img[11] = static_cast<uint8_t>((sz >> 24) & 0xFFu);
            }
        } else if (mut_kind == 4u) {
            // Synthesize valid CRC-32C CEMB v1 program exercising Op::AShr, math.clamp/gcd/lcm, and string.* arena
            auto put_u16 = [](std::vector<uint8_t>& v, uint16_t x) {
                v.push_back(static_cast<uint8_t>(x & 0xFFu));
                v.push_back(static_cast<uint8_t>((x >> 8) & 0xFFu));
            };
            auto put_i16 = [&](std::vector<uint8_t>& v, int16_t x) {
                put_u16(v, static_cast<uint16_t>(x));
            };
            auto put_u32 = [](std::vector<uint8_t>& v, uint32_t x) {
                v.push_back(static_cast<uint8_t>(x & 0xFFu));
                v.push_back(static_cast<uint8_t>((x >> 8) & 0xFFu));
                v.push_back(static_cast<uint8_t>((x >> 16) & 0xFFu));
                v.push_back(static_cast<uint8_t>((x >> 24) & 0xFFu));
            };
            auto put_u64 = [&](std::vector<uint8_t>& v, uint64_t x) {
                put_u32(v, static_cast<uint32_t>(x & 0xFFFFFFFFu));
                put_u32(v, static_cast<uint32_t>(x >> 32));
            };
            auto set_u32 = [](std::vector<uint8_t>& v, size_t off, uint32_t x) {
                v[off + 0] = static_cast<uint8_t>(x & 0xFFu);
                v[off + 1] = static_cast<uint8_t>((x >> 8) & 0xFFu);
                v[off + 2] = static_cast<uint8_t>((x >> 16) & 0xFFu);
                v[off + 3] = static_cast<uint8_t>((x >> 24) & 0xFFu);
            };
            auto emit_instr = [&](std::vector<uint8_t>& code, cameo::embed::Op op, int16_t a, int16_t b, int16_t c) {
                code.push_back(static_cast<uint8_t>(op));
                code.push_back(0u);
                put_i16(code, a);
                put_i16(code, b);
                put_i16(code, c);
            };

            const uint32_t slen = rng.range(40u);
            std::string s1(slen, 'a');
            for (char& ch : s1) ch = static_cast<char>(0x20u + rng.range(95u));
            std::string s2(rng.range(6u), 'a');
            for (char& ch : s2) ch = static_cast<char>(0x20u + rng.range(95u));

            std::vector<uint8_t> str_data;
            std::vector<uint8_t> str_descs;
            auto add_str = [&](const std::string& st) -> uint32_t {
                const uint32_t off = static_cast<uint32_t>(str_data.size());
                const uint32_t len = static_cast<uint32_t>(st.size());
                for (char ch : st) str_data.push_back(static_cast<uint8_t>(ch));
                str_data.push_back(0u);
                put_u32(str_descs, off);
                put_u32(str_descs, len);
                put_u32(str_descs, cameo::embed::fnv1a32(cameo::embed::StringView(st.data(), st.size())));
                return static_cast<uint32_t>((str_descs.size() / 12u) - 1u);
            };
            const uint32_t sid1 = add_str(s1);
            const uint32_t sid2 = add_str(s2);

            std::vector<uint8_t> consts;
            auto add_k_int = [&](int64_t val) {
                consts.push_back(static_cast<uint8_t>(cameo::embed::ConstKind::Int));
                for (int pad = 0; pad < 7; ++pad) consts.push_back(0u);
                put_u64(consts, static_cast<uint64_t>(val));
            };
            auto add_k_str = [&](uint32_t sid) {
                consts.push_back(static_cast<uint8_t>(cameo::embed::ConstKind::String));
                for (int pad = 0; pad < 7; ++pad) consts.push_back(0u);
                put_u64(consts, sid);
            };
            const int64_t iv0 = static_cast<int64_t>(rng.next32()) - 0x80000000LL;
            const int64_t iv1 = static_cast<int64_t>(rng.range(140u)) - 70;
            const int64_t iv2 = static_cast<int64_t>(rng.next32()) - 0x80000000LL;
            add_k_int(iv0);  // K0
            add_k_int(iv1);  // K1
            add_k_int(iv2);  // K2
            add_k_str(sid1); // K3
            add_k_str(sid2); // K4

            std::vector<uint8_t> code;
            uint32_t icount = 0;
            auto push_op = [&](cameo::embed::Op op, int16_t a, int16_t b, int16_t c) {
                emit_instr(code, op, a, b, c);
                ++icount;
            };
            // Always exercise Op::AShr with randomized operands
            push_op(cameo::embed::Op::LoadK, 0, 0, 0);
            push_op(cameo::embed::Op::LoadK, 1, 1, 0);
            push_op(cameo::embed::Op::AShr, 2, 0, 1);

            const uint32_t op_sel = rng.range(28u);
            if (op_sel < 3u) {
                const uint16_t bids[3]{
                    static_cast<uint16_t>(cameo::embed::BuiltinId::Clamp),
                    static_cast<uint16_t>(cameo::embed::BuiltinId::Gcd),
                    static_cast<uint16_t>(cameo::embed::BuiltinId::Lcm),
                };
                push_op(cameo::embed::Op::LoadBuiltin, 0, static_cast<int16_t>(bids[op_sel]), 0);
                push_op(cameo::embed::Op::LoadK, 1, 0, 0);
                push_op(cameo::embed::Op::LoadK, 2, 1, 0);
                push_op(cameo::embed::Op::LoadK, 3, 2, 0);
                push_op(cameo::embed::Op::Call, 0, op_sel == 0u ? 4 : 3, 2);
            } else {
                const uint16_t str_bid = static_cast<uint16_t>(
                    static_cast<uint16_t>(cameo::embed::BuiltinId::StrLen) + (op_sel - 3u) % 24u);
                push_op(cameo::embed::Op::LoadBuiltin, 0, static_cast<int16_t>(str_bid), 0);
                push_op(cameo::embed::Op::LoadK, 1, 3, 0);
                push_op(cameo::embed::Op::LoadK, 2, 4, 0);
                push_op(cameo::embed::Op::LoadK, 3, 0, 0);
                const int16_t call_b = (str_bid == static_cast<uint16_t>(cameo::embed::BuiltinId::StrIndexOf)) ? 4 : 3;
                push_op(cameo::embed::Op::Call, 0, call_b, 4);
            }
            push_op(cameo::embed::Op::Return, 0, 2, 0);

            std::vector<uint8_t> protos;
            put_u32(protos, 0u);      // code_offset
            put_u32(protos, icount);  // code_count
            put_u32(protos, 0u);      // const_offset
            put_u16(protos, 5u);      // const_count
            put_u16(protos, 0u);      // upval_offset
            put_u16(protos, 0u);      // upval_count
            put_u16(protos, 0u);      // name_str_id
            protos.push_back(0u);     // num_params
            protos.push_back(8u);     // max_stack
            protos.push_back(0u);     // flags
            protos.push_back(0u);     // pad

            img.assign(80u, 0u);
            img[0] = 'C'; img[1] = 'E'; img[2] = 'M'; img[3] = 'B';
            img[4] = 1u; img[5] = 0u;
            img[16] = 1u; img[17] = 0u; // p_count = 1
            img[18] = 5u; img[19] = 0u; // c_count = 5
            set_u32(img, 20u, icount);  // i_count
            img[30] = 2u; img[31] = 0u; // s_count = 2
            img[32] = 8u; img[33] = 0u; // req_stack = 8
            img[34] = 1u; img[35] = 0u; // req_frames = 1

            const uint32_t p_off = static_cast<uint32_t>(img.size());
            img.insert(img.end(), protos.begin(), protos.end());
            const uint32_t c_off = static_cast<uint32_t>(img.size());
            img.insert(img.end(), consts.begin(), consts.end());
            const uint32_t i_off = static_cast<uint32_t>(img.size());
            img.insert(img.end(), code.begin(), code.end());
            const uint32_t empty_off = static_cast<uint32_t>(img.size());
            const uint32_t s_off = static_cast<uint32_t>(img.size());
            img.insert(img.end(), str_descs.begin(), str_descs.end());
            const uint32_t sd_off = static_cast<uint32_t>(img.size());
            img.insert(img.end(), str_data.begin(), str_data.end());

            set_u32(img, 8u, static_cast<uint32_t>(img.size()));
            set_u32(img, 44u, p_off);
            set_u32(img, 48u, c_off);
            set_u32(img, 52u, i_off);
            set_u32(img, 56u, empty_off);
            set_u32(img, 60u, empty_off);
            set_u32(img, 64u, empty_off);
            set_u32(img, 68u, s_off);
            set_u32(img, 72u, sd_off);
            set_u32(img, 76u, static_cast<uint32_t>(str_data.size()));
        } else {
            // Pure random bytes with valid CEMB magic prefix
            img.resize(16u + rng.range(512u));
            for (auto& b : img) b = static_cast<uint8_t>(rng.next32());
            img[0] = 'C'; img[1] = 'E'; img[2] = 'M'; img[3] = 'B';
            img[4] = 1u; img[5] = 0u;
            const uint32_t sz = static_cast<uint32_t>(img.size());
            img[8] = static_cast<uint8_t>(sz & 0xFFu);
            img[9] = static_cast<uint8_t>((sz >> 8) & 0xFFu);
            img[10] = static_cast<uint8_t>((sz >> 16) & 0xFFu);
            img[11] = static_cast<uint8_t>((sz >> 24) & 0xFFu);
        }

        // Recompute Castagnoli CRC-32C on 70% of mutations (always on synthesized kind 4)
        if (img.size() >= 16u && (mut_kind == 4u || rng.chance(7, 10))) {
            const uint32_t crc = cameo::embed::crc32c(img.data() + 16u, img.size() - 16u);
            img[12] = static_cast<uint8_t>(crc & 0xFFu);
            img[13] = static_cast<uint8_t>((crc >> 8) & 0xFFu);
            img[14] = static_cast<uint8_t>((crc >> 16) & 0xFFu);
            img[15] = static_cast<uint8_t>((crc >> 24) & 0xFFu);
        }

        const auto lst = vm.load(cameo::embed::Span<const uint8_t>(img.data(), img.size()));
        if (lst == cameo::embed::Status::Ok) {
            ++loaded_count;
            const auto mr = vm.run_main(256u);
            if (mr.status == cameo::embed::Status::Ok && mut_kind != 4u) {
                const cameo::embed::Value arg[1] = {cameo::embed::Value::from_int(1)};
                cameo::embed::Value out[1]{};
                (void)vm.call_export("diagnose_bus", arg, out, 256u);
            }
        }

        // Also fuzz PackageReceiver::feed_hex with random ASCII strings
        cameo::embed::PackageReceiver<256> rx;
        char hex_line[65]{};
        const size_t hlen = rng.range(64u);
        for (size_t k = 0; k < hlen; ++k) {
            hex_line[k] = static_cast<char>(0x20u + rng.range(95u));
        }
        (void)rx.feed_hex(cameo::embed::StringView(hex_line, hlen));
        (void)rx.verify();
    }
    std::printf("PASS: Cameo.Embed CEMB v1 fuzzer (%u CRC-aware mutated images, %u passed validator, seed=%llu)\n",
                iters, loaded_count, static_cast<unsigned long long>(seed));
}

/// 3. CRC-aware NexRT Script VM fuzzer (random instructions, opcodes, flags, syscalls).
void fuzz_script_vm(uint64_t seed, uint32_t iters) {
    Rng rng(seed ^ 0x5C819700ull);
    rtos::script::Vm vm;
    auto dummy_sys = [](rtos::script::SyscallId, uint32_t, uint32_t, uint32_t& out, void*) -> bool {
        out = 42u;
        return true;
    };
    rtos::script::HostPolicy pol{};
    pol.max_fuel_cap = 128u;
    pol.allow_poke = true;
    pol.allow_vault_write = true;
    pol.on_syscall = dummy_sys;

    uint8_t pkg[1024]{};
    uint32_t code[128]{};
    uint32_t halted = 0, fuel_hit = 0;

    for (uint32_t i = 0; i < iters; ++i) {
        const uint32_t nwords = 1u + rng.range(48u);
        for (uint32_t w = 0; w < nwords; ++w) {
            if (rng.chance(3, 4)) {
                // Valid-range opcode 0x00..0x17 with random registers/immediates
                const uint8_t op = static_cast<uint8_t>(rng.range(0x18u));
                const uint8_t rd = static_cast<uint8_t>(rng.range(16u));
                const uint8_t ra = static_cast<uint8_t>(rng.range(16u));
                const uint16_t imm = static_cast<uint16_t>(rng.next32());
                code[w] = (uint32_t(op) << 24) | (uint32_t(rd) << 20) | (uint32_t(ra) << 16) | imm;
            } else {
                code[w] = rng.next32();
            }
        }
        const uint32_t max_fuel = 1u + rng.range(256u);
        const uint16_t flags = static_cast<uint16_t>(rng.range(8u));
        const size_t sz = rtos::script::build_package(code, nwords, max_fuel, flags, pkg, sizeof(pkg));
        assert(sz > 0u);

        // Corrupt 20% of packages after building to test validate() fail-closed
        if (rng.chance(1, 5)) {
            pkg[rng.range(static_cast<uint32_t>(sz))] ^= 0xFFu;
        }
        const auto res = vm.execute(pkg, sz, pol);
        assert(res.instructions_executed <= pol.max_fuel_cap);
        if (res.status == rtos::script::Status::halted) ++halted;
        if (res.status == rtos::script::Status::fuel_exhausted) ++fuel_hit;
    }
    std::printf("PASS: Script VM fuzzer (%u random programs, %u halted, %u fuel-capped, seed=%llu)\n",
                iters, halted, fuel_hit, static_cast<unsigned long long>(seed));
}

/// 4. Monitor UART byte-stream fuzzer (arbitrary bytes, backspaces, overflows, tokens).
void fuzz_monitor_stream(uint64_t seed, uint32_t iters) {
    Rng rng(seed ^ 0x30417080ull);
    size_t sink_bytes = 0;
    auto sink = [](const char*, size_t len, void* ctx) -> size_t {
        *static_cast<size_t*>(ctx) += len;
        return len;
    };

    rtos::monitor::Session mon;
    mon.initialize(sink, &sink_bytes, rtos::monitor::Hooks{});

    static constexpr const char* kTokens[] = {
        "help", "sched", "cycles", "time", "io", "vault", "guard",
        "flightlog", "runs", "abort", "script", "0x100", "0xffffffff",
        "bad", "a", "b", "c"
    };

    char buf[300]{};
    for (uint32_t i = 0; i < iters; ++i) {
        if (rng.chance(1, 2)) {
            // Pure random UART byte chunk (including \0, \b, 0x7f, \r, \n, high bytes)
            const size_t len = rng.range(sizeof(buf));
            for (size_t k = 0; k < len; ++k) {
                const uint32_t pick = rng.range(16u);
                if (pick == 0u) buf[k] = '\n';
                else if (pick == 1u) buf[k] = '\r';
                else if (pick == 2u) buf[k] = '\b';
                else if (pick == 3u) buf[k] = 0x7f;
                else if (pick == 4u) buf[k] = ' ';
                else buf[k] = static_cast<char>(rng.next32() & 0xFFu);
            }
            mon.feed_bytes(buf, len);
        } else {
            // Structured token soup with 1..14 tokens (tests >8 token rejection & abort parser)
            std::string line;
            const uint32_t ntok = 1u + rng.range(14u);
            for (uint32_t t = 0; t < ntok; ++t) {
                if (t > 0u) line.push_back(rng.chance(1, 2) ? ' ' : '\t');
                line.append(kTokens[rng.range(static_cast<uint32_t>(sizeof(kTokens) / sizeof(kTokens[0])))]);
            }
            line.push_back('\n');
            mon.feed_bytes(line.data(), line.size());
        }
    }
    assert(sink_bytes > 0u);
    std::printf("PASS: Monitor UART stream fuzzer (%u chunks, %zu bytes emitted, %u cmds, %u overflows, seed=%llu)\n",
                iters, sink_bytes, mon.command_count(), mon.line_overflow_count(),
                static_cast<unsigned long long>(seed));
}

} // namespace

int main(int argc, char** argv) {
    uint64_t seed = 0x20261129ull;
    uint32_t iters = 400u;

    for (int i = 1; i < argc; ++i) {
        if (std::strncmp(argv[i], "--seed=", 7) == 0) {
            seed = std::strtoull(argv[i] + 7, nullptr, 0);
        } else if (std::strncmp(argv[i], "--iters=", 8) == 0) {
            iters = static_cast<uint32_t>(std::strtoul(argv[i] + 8, nullptr, 0));
        }
    }

    fuzz_elf_loader(seed, iters);
    fuzz_cameo_embed(seed, iters);
    fuzz_script_vm(seed, iters * 2u);
    fuzz_monitor_stream(seed, iters);
    return 0;
}
