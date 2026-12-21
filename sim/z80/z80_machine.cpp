/** @file
 * @brief T-state-accurate virtual Zilog Z80 board simulator built on libz80ex.
 *
 * Loads an ELF32 (EM_Z80) executable or raw binary into 64 KiB RAM, provides a
 * minimal memory-independent I/O peripheral map (console UART, exit port, IRQ
 * controller with software-pendable external lines, and 64-bit monotonic timer
 * comparator), delivers IM 1 interrupts, and fast-forwards safe HALT sleeps.
 */
#include <z80ex/z80ex.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

constexpr uint16_t kElfMachineZ80 = 220u;
constexpr uint32_t kPtLoad = 1u;

// Virtual Z80 board I/O port map (port & 0xFF).
constexpr uint8_t kPortConsoleTx = 0x00u;
constexpr uint8_t kPortExit = 0x01u;
constexpr uint8_t kPortIrqCause = 0x10u;
constexpr uint8_t kPortIrqCtrl = 0x11u;
constexpr uint8_t kPortExtIrqEnable = 0x12u;
constexpr uint8_t kPortExtIrqPending = 0x13u;
constexpr uint8_t kPortExtIrqAck = 0x14u;
constexpr uint8_t kPortTimerLatch = 0x20u;
constexpr uint8_t kPortTimerNowBase = 0x20u;
constexpr uint8_t kPortTimerCmpBase = 0x28u;
constexpr uint8_t kPortTimerStatus = 0x28u;

constexpr uint8_t kIrqCtrlTimer = 0x01u;
constexpr uint8_t kIrqCtrlExt = 0x02u;

struct Machine {
    uint8_t ram[65536]{};
    Z80EX_CONTEXT* cpu{};
    uint64_t total_tstates{};
    uint64_t timer_ticks{};
    uint64_t timer_scale{1};
    uint64_t instructions{};
    uint64_t timer_irqs{};
    uint64_t ext_irqs{};
    uint64_t halts{};
    uint64_t max_tstates{500000000ULL};

    uint8_t irq_ctrl{};
    uint8_t ext_enable{};
    uint8_t ext_pending{};

    uint64_t latched_now{};
    uint64_t staged_compare{};
    uint64_t compare{};
    bool timer_armed{};
    bool timer_pending{};

    bool halted_exit{};
    int exit_code{};
    std::string captured_output;
    bool capture_output{};

    void update_timer_pending() {
        if (timer_armed && timer_ticks >= compare) {
            timer_pending = true;
        }
    }

    bool timer_irq_asserted() const {
        return timer_pending && ((irq_ctrl & kIrqCtrlTimer) != 0);
    }

    bool ext_irq_asserted() const {
        return ((irq_ctrl & kIrqCtrlExt) != 0) && ((ext_pending & ext_enable) != 0);
    }

    bool irq_asserted() const {
        return timer_irq_asserted() || ext_irq_asserted();
    }

    uint8_t irq_cause() const {
        if (timer_irq_asserted()) return 15u;
        if (ext_irq_asserted()) return 16u;
        return 0u;
    }

    void write_console(uint8_t byte) {
        if (capture_output) {
            captured_output.push_back(static_cast<char>(byte));
        } else {
            std::fputc(byte, stdout);
            if (byte == '\n') std::fflush(stdout);
        }
    }
};

uint16_t read_le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t read_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

Z80EX_BYTE mem_read(Z80EX_CONTEXT*, Z80EX_WORD addr, int, void* user) {
    return static_cast<Machine*>(user)->ram[addr];
}

void mem_write(Z80EX_CONTEXT*, Z80EX_WORD addr, Z80EX_BYTE value, void* user) {
    static_cast<Machine*>(user)->ram[addr] = value;
}

Z80EX_BYTE port_read(Z80EX_CONTEXT*, Z80EX_WORD port, void* user) {
    auto& m = *static_cast<Machine*>(user);
    const uint8_t p = static_cast<uint8_t>(port & 0xFFu);
    if (p == kPortIrqCause) return m.irq_cause();
    if (p == kPortIrqCtrl) return m.irq_ctrl;
    if (p == kPortExtIrqEnable) return m.ext_enable;
    if (p == kPortExtIrqPending) return m.ext_pending;
    if (p >= kPortTimerNowBase && p < kPortTimerNowBase + 8u) {
        const unsigned shift = static_cast<unsigned>(p - kPortTimerNowBase) * 8u;
        return static_cast<uint8_t>((m.latched_now >> shift) & 0xFFu);
    }
    if (p == kPortTimerStatus) {
        return static_cast<uint8_t>((m.timer_armed ? 1u : 0u) | (m.timer_pending ? 2u : 0u));
    }
    return 0xFFu;
}

void port_write(Z80EX_CONTEXT*, Z80EX_WORD port, Z80EX_BYTE value, void* user) {
    auto& m = *static_cast<Machine*>(user);
    const uint8_t p = static_cast<uint8_t>(port & 0xFFu);
    if (p == kPortConsoleTx) {
        m.write_console(value);
        return;
    }
    if (p == kPortExit) {
        m.halted_exit = true;
        m.exit_code = value;
        return;
    }
    if (p == kPortIrqCtrl) {
        m.irq_ctrl = value & 0x03u;
        return;
    }
    if (p == kPortExtIrqEnable) {
        m.ext_enable = value;
        return;
    }
    if (p == kPortExtIrqPending) {
        m.ext_pending |= value;
        return;
    }
    if (p == kPortExtIrqAck) {
        m.ext_pending = static_cast<uint8_t>(m.ext_pending & ~value);
        return;
    }
    if (p == kPortTimerLatch) {
        m.latched_now = m.timer_ticks;
        return;
    }
    if (p >= kPortTimerCmpBase && p < kPortTimerCmpBase + 8u) {
        const unsigned byte_index = static_cast<unsigned>(p - kPortTimerCmpBase);
        const unsigned shift = byte_index * 8u;
        const uint64_t mask = ~(uint64_t{0xFFu} << shift);
        m.staged_compare = (m.staged_compare & mask) | (uint64_t{value} << shift);
        if (byte_index == 7u) {
            m.compare = m.staged_compare;
            m.timer_armed = true;
            m.timer_pending = (m.timer_ticks >= m.compare);
        }
        return;
    }
}

Z80EX_BYTE int_read(Z80EX_CONTEXT*, void*) {
    // IM 1 uses RST 38h (0xFF) on the data bus during interrupt acknowledge.
    return 0xFFu;
}

bool load_image(Machine& m, const std::string& path, bool raw, uint16_t& entry) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        std::fprintf(stderr, "FAIL: cannot open image '%s'\n", path.c_str());
        return false;
    }
    const auto end_pos = in.tellg();
    if (end_pos <= 0) {
        std::fprintf(stderr, "FAIL: empty image '%s'\n", path.c_str());
        return false;
    }
    const size_t size = static_cast<size_t>(end_pos);
    std::vector<uint8_t> data(size);
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size))) {
        std::fprintf(stderr, "FAIL: failed reading image '%s'\n", path.c_str());
        return false;
    }
    if (raw) {
        if (size > sizeof(m.ram)) {
            std::fprintf(stderr, "FAIL: raw image exceeds 64 KiB (%zu bytes)\n", size);
            return false;
        }
        std::memcpy(m.ram, data.data(), size);
        entry = 0u;
        return true;
    }
    if (size < 52u || data[0] != 0x7Fu || data[1] != 'E' || data[2] != 'L' || data[3] != 'F') {
        std::fprintf(stderr, "FAIL: not a valid ELF32 image '%s'\n", path.c_str());
        return false;
    }
    if (data[4] != 1u || data[5] != 1u) {
        std::fprintf(stderr, "FAIL: expected 32-bit little-endian ELF\n");
        return false;
    }
    const uint16_t e_type = read_le16(data.data() + 16);
    const uint16_t e_machine = read_le16(data.data() + 18);
    const uint32_t e_entry = read_le32(data.data() + 24);
    const uint32_t e_phoff = read_le32(data.data() + 28);
    const uint16_t e_phentsize = read_le16(data.data() + 42);
    const uint16_t e_phnum = read_le16(data.data() + 44);
    if (e_type != 2u || e_machine != kElfMachineZ80) {
        std::fprintf(stderr, "FAIL: expected ET_EXEC EM_Z80 (220), got type=%u machine=%u\n",
                     e_type, e_machine);
        return false;
    }
    if (e_entry >= 65536u || e_phentsize < 32u) {
        std::fprintf(stderr, "FAIL: invalid ELF entry (0x%x) or phdr size (%u)\n",
                     e_entry, e_phentsize);
        return false;
    }
    for (uint16_t i = 0; i < e_phnum; ++i) {
        const uint64_t off = uint64_t{e_phoff} + uint64_t{i} * uint64_t{e_phentsize};
        if (off + 32u > size) {
            std::fprintf(stderr, "FAIL: truncated ELF program header %u\n", i);
            return false;
        }
        const uint8_t* ph = data.data() + off;
        if (read_le32(ph) != kPtLoad) continue;
        const uint32_t p_offset = read_le32(ph + 4);
        const uint32_t p_vaddr = read_le32(ph + 8);
        const uint32_t p_filesz = read_le32(ph + 16);
        const uint32_t p_memsz = read_le32(ph + 20);
        if (p_filesz > p_memsz ||
            uint64_t{p_offset} + uint64_t{p_filesz} > size ||
            uint64_t{p_vaddr} + uint64_t{p_memsz} > sizeof(m.ram)) {
            std::fprintf(stderr,
                         "FAIL: PT_LOAD %u out of bounds (off=%u vaddr=0x%x filesz=%u memsz=%u)\n",
                         i, p_offset, p_vaddr, p_filesz, p_memsz);
            return false;
        }
        if (p_filesz > 0u) {
            std::memcpy(m.ram + p_vaddr, data.data() + p_offset, p_filesz);
        }
        if (p_memsz > p_filesz) {
            std::memset(m.ram + p_vaddr + p_filesz, 0, p_memsz - p_filesz);
        }
    }
    entry = static_cast<uint16_t>(e_entry);
    return true;
}

int run_machine(Machine& m, uint16_t entry, bool summary) {
    m.cpu = z80ex_create(mem_read, &m, mem_write, &m, port_read, &m, port_write, &m, int_read, &m);
    if (!m.cpu) {
        std::fprintf(stderr, "FAIL: z80ex_create failed\n");
        return 2;
    }
    z80ex_reset(m.cpu);
    z80ex_set_reg(m.cpu, regPC, entry);

    const auto wall_start = std::chrono::steady_clock::now();
    int result = 0;

    while (!m.halted_exit) {
        if (m.total_tstates >= m.max_tstates) {
            std::fprintf(stderr, "FAIL: max T-states reached (%llu) at PC=0x%04x\n",
                         static_cast<unsigned long long>(m.total_tstates),
                         static_cast<unsigned>(z80ex_get_reg(m.cpu, regPC)));
            result = 3;
            break;
        }

        if (m.irq_asserted() && z80ex_int_possible(m.cpu)) {
            const bool is_timer = m.timer_irq_asserted();
            const int t = z80ex_int(m.cpu);
            if (t > 0) {
                if (is_timer) ++m.timer_irqs;
                else ++m.ext_irqs;
                m.total_tstates += static_cast<uint64_t>(t);
                m.timer_ticks += static_cast<uint64_t>(t) * m.timer_scale;
                m.update_timer_pending();
                continue;
            }
        }

        if (z80ex_doing_halt(m.cpu)) {
            ++m.halts;
            if (z80ex_get_reg(m.cpu, regIFF1) == 0) {
                std::fprintf(stderr, "FAIL: Z80 halted with interrupts disabled at PC=0x%04x\n",
                             static_cast<unsigned>(z80ex_get_reg(m.cpu, regPC)));
                result = 2;
                break;
            }
            if (!m.irq_asserted()) {
                if (!m.timer_armed || ((m.irq_ctrl & kIrqCtrlTimer) == 0) || m.compare <= m.timer_ticks) {
                    std::fprintf(stderr, "FAIL: Z80 halted with no enabled wake source at PC=0x%04x\n",
                                 static_cast<unsigned>(z80ex_get_reg(m.cpu, regPC)));
                    result = 2;
                    break;
                }
                const uint64_t delta_timer = m.compare - m.timer_ticks;
                uint64_t t_step = (delta_timer + m.timer_scale - 1u) / m.timer_scale;
                t_step = (t_step + 3u) & ~uint64_t{3u};
                if (t_step == 0u) t_step = 4u;
                if (t_step > m.max_tstates - m.total_tstates) {
                    std::fprintf(stderr, "FAIL: HALT fast-forward exceeds max T-states at PC=0x%04x\n",
                                 static_cast<unsigned>(z80ex_get_reg(m.cpu, regPC)));
                    result = 3;
                    break;
                }
                m.total_tstates += t_step;
                m.timer_ticks += t_step * m.timer_scale;
                m.update_timer_pending();
                continue;
            }
        }

        const int t = z80ex_step(m.cpu);
        m.total_tstates += static_cast<uint64_t>(t);
        m.timer_ticks += static_cast<uint64_t>(t) * m.timer_scale;
        if (z80ex_last_op_type(m.cpu) == 0u) {
            ++m.instructions;
        }
        m.update_timer_pending();
    }

    if (m.halted_exit) {
        result = m.exit_code;
    }

    const auto wall_end = std::chrono::steady_clock::now();
    const auto wall_ms = std::chrono::duration_cast<std::chrono::milliseconds>(wall_end - wall_start).count();

    if (!m.capture_output) std::fflush(stdout);
    if (summary) {
        std::printf(
            "SIM_SUMMARY: exit=%d tstates=%llu instructions=%llu timer_scale=%llu "
            "timer_irqs=%llu ext_irqs=%llu halts=%llu wall_ms=%lld\n",
            result,
            static_cast<unsigned long long>(m.total_tstates),
            static_cast<unsigned long long>(m.instructions),
            static_cast<unsigned long long>(m.timer_scale),
            static_cast<unsigned long long>(m.timer_irqs),
            static_cast<unsigned long long>(m.ext_irqs),
            static_cast<unsigned long long>(m.halts),
            static_cast<long long>(wall_ms));
        std::fflush(stdout);
    }

    z80ex_destroy(m.cpu);
    m.cpu = nullptr;
    return result;
}

int run_self_test() {
    Machine m{};
    m.capture_output = true;
    m.max_tstates = 100000ULL;

    // Minimal Z80 self-test program verifying:
    //  1) DI -> LD A,I sets P/V=0
    //  2) EI -> LD A,I sets P/V=1
    //  3) Timer comparator arms, HALT wakes on IM 1 interrupt at 0x0038
    //  4) IRQ handler checks IRQ_CAUSE==15, disarms timer, prints "OK\n", exits 0 via port 0x01
    //  5) EI; RETI from a trap works cleanly.
    const std::vector<uint8_t> code = {
        // 0x0000:
        0xF3,             // di
        0xED, 0x56,       // im 1
        0x31, 0xF0, 0xFF, // ld sp, 0xFFF0
        0xED, 0x57,       // ld a, i  (IFF2=0 -> P/V=0)
        0xEA, 0x80, 0x00, // jp pe, 0x0080 (fail)
        0xFB,             // ei
        0xED, 0x57,       // ld a, i  (IFF2=1 -> P/V=1)
        0xE2, 0x80, 0x00, // jp po, 0x0080 (fail)
        0xF3,             // di
        0x3E, 0xF4,       // ld a, 0xF4 (500 & 0xFF)
        0xD3, 0x28,       // out (0x28), a
        0x3E, 0x01,       // ld a, 0x01 (500 >> 8)
        0xD3, 0x29,       // out (0x29), a
        0xAF,             // xor a
        0xD3, 0x2A,       // out (0x2A), a
        0xD3, 0x2B,       // out (0x2B), a
        0xD3, 0x2C,       // out (0x2C), a
        0xD3, 0x2D,       // out (0x2D), a
        0xD3, 0x2E,       // out (0x2E), a
        0xD3, 0x2F,       // out (0x2F), a (commit compare=500)
        0x3E, 0x01,       // ld a, 0x01 (enable timer IRQ)
        0xD3, 0x11,       // out (0x11), a
        0xFB,             // ei
        0x76,             // halt
        0x18, 0xFE,       // jr -2 (should continue here after reti)
    };
    std::memcpy(m.ram, code.data(), code.size());

    // Put IM 1 handler at 0x0038: jp 0x0040
    m.ram[0x0038] = 0xC3;
    m.ram[0x0039] = 0x40;
    m.ram[0x003A] = 0x00;

    // 0x0040: check IRQ_CAUSE == 15, print "OK\n", disarm timer (compare=0xFF..FF), exit 0
    const std::vector<uint8_t> isr = {
        0xDB, 0x10,       // in a, (0x10)
        0xFE, 0x0F,       // cp 15
        0xC2, 0x80, 0x00, // jp nz, 0x0080
        0x3E, 0xFF,       // ld a, 0xFF
        0xD3, 0x2F,       // out (0x2F), a (disarm compare high byte)
        0x3E, 'O',        // ld a, 'O'
        0xD3, 0x00,       // out (0x00), a
        0x3E, 'K',        // ld a, 'K'
        0xD3, 0x00,       // out (0x00), a
        0x3E, '\n',       // ld a, '\n'
        0xD3, 0x00,       // out (0x00), a
        0xAF,             // xor a
        0xD3, 0x01,       // out (0x01), a (exit 0)
        0xFB,             // ei
        0xED, 0x4D,       // reti
    };
    std::memcpy(m.ram + 0x0040, isr.data(), isr.size());

    // 0x0080: fail sink
    const std::vector<uint8_t> fail = {
        0x3E, 0x01,       // ld a, 1
        0xD3, 0x01,       // out (0x01), a
        0x76,             // halt
    };
    std::memcpy(m.ram + 0x0080, fail.data(), fail.size());

    const int rc = run_machine(m, 0u, false);
    if (rc != 0 || m.captured_output != "OK\n" || m.timer_irqs != 1u || m.halts == 0u) {
        std::fprintf(stderr,
                     "FAIL: z80_machine self-test rc=%d out='%s' timer_irqs=%llu halts=%llu\n",
                     rc, m.captured_output.c_str(),
                     static_cast<unsigned long long>(m.timer_irqs),
                     static_cast<unsigned long long>(m.halts));
        return 1;
    }

    // Second probe: verify halted with interrupts disabled fails closed.
    Machine m2{};
    m2.capture_output = true;
    m2.ram[0] = 0xF3; // di
    m2.ram[1] = 0x76; // halt
    if (run_machine(m2, 0u, false) != 2) {
        std::fprintf(stderr, "FAIL: expected DI+HALT fail-closed exit code 2\n");
        return 1;
    }

    std::printf("PASS: z80_machine self-test (DI/EI/LD A,I, IM 1 timer IRQ, HALT fast-forward, console/exit, DI+HALT fail-closed)\n");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    Machine m{};
    bool raw = false;
    bool summary = false;
    std::string image_path;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--self-test") {
            return run_self_test();
        }
        if (arg == "--raw") {
            raw = true;
        } else if (arg == "--summary") {
            summary = true;
        } else if (arg == "--timer-scale" && i + 1 < argc) {
            const unsigned long long scale = std::strtoull(argv[++i], nullptr, 10);
            if (scale < 1u || scale > 16u) {
                std::fprintf(stderr, "FAIL: --timer-scale must be in 1..16\n");
                return 1;
            }
            m.timer_scale = scale;
        } else if (arg == "--max-tstates" && i + 1 < argc) {
            const unsigned long long limit = std::strtoull(argv[++i], nullptr, 10);
            if (limit == 0u) {
                std::fprintf(stderr, "FAIL: --max-tstates must be positive\n");
                return 1;
            }
            m.max_tstates = limit;
        } else if (!arg.empty() && arg[0] == '-') {
            std::fprintf(stderr, "FAIL: unknown option '%s'\n", arg.c_str());
            return 1;
        } else if (image_path.empty()) {
            image_path = arg;
        } else {
            std::fprintf(stderr, "FAIL: unexpected argument '%s'\n", arg.c_str());
            return 1;
        }
    }

    if (image_path.empty()) {
        std::fprintf(stderr, "Usage: nexrt_z80_machine [--self-test] [--raw] [--summary] [--timer-scale K] [--max-tstates N] IMAGE\n");
        return 1;
    }

    uint16_t entry = 0u;
    if (!load_image(m, image_path, raw, entry)) {
        return 1;
    }
    return run_machine(m, entry, summary);
}
