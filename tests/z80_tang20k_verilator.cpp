/** @file
 * @brief Verilator end-to-end RTL testbench for the Tang Nano 20K Z80 SoC.
 *
 * Drives tang20k_z80_top with real 115200 8N1 UART bit timing (BAUD_DIV=234 @ 27 MHz),
 * decodes uart_tx with strict start/stop framing checks, injects uart_rx frames,
 * exercises S1 reset and S2 button external IRQ, and boots either a built-in
 * diagnostic ROM (--self-test) or compiled NexRT ROM images (--rom-dir).
 */
#include "Vtang20k_z80_top.h"
#include "verilated.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <queue>
#include <string>
#include <vector>

namespace {

constexpr int kBaudDiv = 234;
constexpr int kHalfDiv = kBaudDiv / 2;
constexpr int kRomLoBytes = 32768;
constexpr int kRomHiBytes = 16384;

struct UartMonitor {
    enum class State { Idle, Start, Data, Stop };
    State state{State::Idle};
    int prev_tx{1};
    int cnt{0};
    int bit_idx{0};
    uint8_t shift{0};
    uint64_t framing_errors{0};
    std::string log;
    bool echo{false};

    void step(int tx_pin) {
        switch (state) {
            case State::Idle:
                if (prev_tx == 1 && tx_pin == 0) {
                    state = State::Start;
                    cnt = 0;
                }
                break;
            case State::Start:
                if (++cnt == kHalfDiv) {
                    cnt = 0;
                    if (tx_pin == 0) {
                        state = State::Data;
                        bit_idx = 0;
                        shift = 0;
                    } else {
                        state = State::Idle;
                        ++framing_errors;
                    }
                }
                break;
            case State::Data:
                if (++cnt == kBaudDiv) {
                    cnt = 0;
                    shift = static_cast<uint8_t>((shift >> 1) | ((tx_pin & 1) << 7));
                    if (++bit_idx == 8) {
                        state = State::Stop;
                    }
                }
                break;
            case State::Stop:
                if (++cnt == kBaudDiv) {
                    cnt = 0;
                    state = State::Idle;
                    if (tx_pin != 1) {
                        ++framing_errors;
                    } else {
                        const char ch = static_cast<char>(shift);
                        log.push_back(ch);
                        if (echo) {
                            std::fputc(ch, stdout);
                            if (ch == '\n') std::fflush(stdout);
                        }
                    }
                }
                break;
        }
        prev_tx = tx_pin;
    }

    bool idle() const { return state == State::Idle && prev_tx == 1; }
};

struct UartDriver {
    std::queue<uint8_t> pending;
    bool active{false};
    uint16_t shift{0x3FFu};
    int bit_idx{0};
    int cnt{0};

    void enqueue(uint8_t b) { pending.push(b); }
    void enqueue_str(const std::string& s) {
        for (char c : s) pending.push(static_cast<uint8_t>(c));
    }

    int step() {
        if (!active) {
            if (!pending.empty()) {
                const uint8_t b = pending.front();
                pending.pop();
                // Idle(1, bit10) + Stop(1, bit9) + 8 data LSB-first (bits 8..1) + Start(0, bit0).
                shift = static_cast<uint16_t>(0x0600u | (static_cast<uint16_t>(b) << 1));
                active = true;
                bit_idx = 0;
                cnt = 0;
            } else {
                return 1;
            }
        }
        const int out = shift & 1;
        if (++cnt == kBaudDiv) {
            cnt = 0;
            shift = static_cast<uint16_t>((shift >> 1) | 0x0400u);
            if (++bit_idx == 11) {
                active = false;
            }
        }
        return out;
    }

    bool busy() const { return active || !pending.empty(); }
};

void write_hex(const std::filesystem::path& path, const std::vector<uint8_t>& buf, size_t offset, size_t len) {
    std::ofstream out(path);
    if (!out) {
        std::fprintf(stderr, "FAIL: cannot write %s\n", path.c_str());
        std::exit(1);
    }
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (size_t i = 0; i < len; ++i) {
        const uint8_t b = (offset + i < buf.size()) ? buf[offset + i] : 0u;
        out.put(kHex[(b >> 4) & 0x0Fu]);
        out.put(kHex[b & 0x0Fu]);
        out.put('\n');
    }
}

void build_selftest_rom(std::vector<uint8_t>& rom) {
    rom.assign(kRomLoBytes + kRomHiBytes, 0x00u);
    size_t p = 0;
    auto at = [&](size_t addr) { p = addr; };
    auto emit = [&](uint8_t b) { rom[p++] = b; };
    auto emit16 = [&](uint16_t w) {
        emit(static_cast<uint8_t>(w & 0xFFu));
        emit(static_cast<uint8_t>((w >> 8) & 0xFFu));
    };
    auto emit_tx = [&](uint8_t ch) {
        // wait: IN A,(0x02); AND 1; JR Z, wait; LD A, ch; OUT (0x00), A
        emit(0xDB); emit(0x02);
        emit(0xE6); emit(0x01);
        emit(0x28); emit(0xFA);
        emit(0x3E); emit(ch);
        emit(0xD3); emit(0x00);
    };
    auto emit_flush = [&]() {
        // wait: IN A,(0x02); AND 2; JR Z, wait
        emit(0xDB); emit(0x02);
        emit(0xE6); emit(0x02);
        emit(0x28); emit(0xFA);
    };
    auto jr_placeholder = [&](uint8_t op) {
        emit(op);
        const size_t fix = p++;
        return fix;
    };
    auto jr_patch = [&](size_t fix) {
        const int disp = static_cast<int>(p) - static_cast<int>(fix + 1);
        if (disp < -128 || disp > 127) {
            std::fprintf(stderr, "FAIL: JR displacement out of range: %d\n", disp);
            std::exit(1);
        }
        rom[fix] = static_cast<uint8_t>(static_cast<int8_t>(disp));
    };

    // Reset vector at 0x0000: DI; IM 1; LD SP, 0xFFF0; JP 0x0080
    at(0x0000);
    emit(0xF3);
    emit(0xED); emit(0x56);
    emit(0x31); emit16(0xFFF0);
    emit(0xC3); emit16(0x0080);

    // IM 1 interrupt vector at 0x0038
    at(0x0038);
    emit(0xF5);             // PUSH AF
    emit(0xDB); emit(0x10); // IN A, (0x10) IRQ_CAUSE
    emit(0xFE); emit(15u);  // CP 15 (timer)
    const size_t j_timer = jr_placeholder(0x28);
    emit(0xFE); emit(16u);  // CP 16 (ext)
    const size_t j_done1 = jr_placeholder(0x20);
    // External IRQ handler: read 0x13, W1C ack 0x14, store at 0xC002
    emit(0xDB); emit(0x13);
    emit(0xD3); emit(0x14);
    emit(0x32); emit16(0xC002);
    const size_t j_done2 = jr_placeholder(0x18);
    // Timer IRQ handler: disable timer IRQ, mark 0xC001 = 1
    jr_patch(j_timer);
    emit(0x3E); emit(0x00);
    emit(0xD3); emit(0x11);
    emit(0x3E); emit(0x01);
    emit(0x32); emit16(0xC001);
    // Done: POP AF; EI; RETI
    jr_patch(j_done1);
    jr_patch(j_done2);
    emit(0xF1);
    emit(0xFB);
    emit(0xED); emit(0x4D);

    // Main program at 0x0080
    at(0x0080);
    // Clear flags 0xC001, 0xC002
    emit(0xAF);
    emit(0x32); emit16(0xC001);
    emit(0x32); emit16(0xC002);

    // 1) RAM R/W test at 0xC000
    emit(0x3E); emit(0x5A);
    emit(0x32); emit16(0xC000);
    emit(0x3A); emit16(0xC000);
    emit(0xFE); emit(0x5A);
    const size_t f1_ok = jr_placeholder(0x28);
    emit(0xC3); emit16(0x0180);
    jr_patch(f1_ok);

    // 2) ROM write-protect test at 0x0000 (must stay 0xF3 = DI)
    emit(0xAF);
    emit(0x32); emit16(0x0000);
    emit(0x3A); emit16(0x0000);
    emit(0xFE); emit(0xF3);
    const size_t f2_ok = jr_placeholder(0x28);
    emit(0xC3); emit16(0x0180);
    jr_patch(f2_ok);

    // 3) UART TX "OK"
    emit_tx('O');
    emit_tx('K');

    // 4) UART RX wait and echo back ('Z')
    const size_t rx_wait = p;
    emit(0xDB); emit(0x02);
    emit(0xE6); emit(0x04);
    emit(0x28); emit(static_cast<uint8_t>(static_cast<int8_t>(static_cast<int>(rx_wait) - static_cast<int>(p + 1))));
    emit(0xDB); emit(0x00); // read RX byte into A
    emit(0x47);             // LD B, A
    const size_t tx_wait_echo = p;
    emit(0xDB); emit(0x02);
    emit(0xE6); emit(0x01);
    emit(0x28); emit(static_cast<uint8_t>(static_cast<int8_t>(static_cast<int>(tx_wait_echo) - static_cast<int>(p + 1))));
    emit(0x78);             // LD A, B
    emit(0xD3); emit(0x00); // echo byte

    // 5) Arm 64-bit timer compare = 0x0000000000010000 (65536 cycles) and HALT
    emit(0x3E); emit(0x00);
    emit(0xD3); emit(0x28);
    emit(0xD3); emit(0x29);
    emit(0x3E); emit(0x01);
    emit(0xD3); emit(0x2A);
    emit(0x3E); emit(0x00);
    for (uint8_t port = 0x2Bu; port <= 0x2Fu; ++port) {
        emit(0xD3); emit(port);
    }
    emit(0x3E); emit(0x01);
    emit(0xD3); emit(0x11); // enable timer IRQ
    emit(0xFB);             // EI
    emit(0x76);             // HALT (wakes on timer IRQ)

    emit(0x3A); emit16(0xC001);
    emit(0xFE); emit(0x01);
    const size_t f3_ok = jr_placeholder(0x28);
    emit(0xC3); emit16(0x0180);
    jr_patch(f3_ok);

    // 6) Mask IRQs, clear any stale RX pending bit, enable S2 button IRQ (line 2), signal 'T', EI; HALT
    emit(0xF3);
    emit(0x3E); emit(0xFF);
    emit(0xD3); emit(0x14);
    emit(0x3E); emit(0x04);
    emit(0xD3); emit(0x12);
    emit(0x3E); emit(0x02);
    emit(0xD3); emit(0x11);
    emit_tx('T');
    emit_flush();
    emit(0xFB);
    emit(0x76);

    emit(0x3A); emit16(0xC002);
    emit(0xE6); emit(0x04);
    const size_t f4_ok = jr_placeholder(0x20);
    emit(0xC3); emit16(0x0180);
    jr_patch(f4_ok);

    // 7) PASS: emit 'B', flush, write 0 to status port 0x01, DI, HALT
    emit_tx('B');
    emit_flush();
    emit(0xF3);
    emit(0x3E); emit(0x00);
    emit(0xD3); emit(0x01);
    emit(0x76);
    emit(0x18); emit(0xFD);

    // FAIL handler at 0x0180: write 1 to status port 0x01, DI, HALT
    at(0x0180);
    emit(0xF3);
    emit(0x3E); emit(0x01);
    emit(0xD3); emit(0x01);
    emit(0x76);
    emit(0x18); emit(0xFD);
}

void tick(Vtang20k_z80_top& dut, UartMonitor& mon, UartDriver& drv) {
    dut.uart_rx = drv.step();
    dut.clk = 0;
    dut.eval();
    dut.clk = 1;
    dut.eval();
    mon.step(dut.uart_tx);
}

int run_selftest(bool active_low) {
    const int btn_idle = active_low ? 1 : 0;
    const int btn_press = active_low ? 0 : 1;

    std::vector<uint8_t> rom;
    build_selftest_rom(rom);

    const auto tmp = std::filesystem::temp_directory_path() /
                     (active_low ? "nexrt_z80_tang_primer_20k_selftest" : "nexrt_z80_tang20k_selftest");
    std::filesystem::create_directories(tmp);
    const auto lo_path = tmp / "rom_lo.hex";
    const auto hi_path = tmp / "rom_hi.hex";
    write_hex(lo_path, rom, 0, kRomLoBytes);
    write_hex(hi_path, rom, kRomLoBytes, kRomHiBytes);

    const std::string arg_lo = "+ROM_LO=" + lo_path.string();
    const std::string arg_hi = "+ROM_HI=" + hi_path.string();
    const char* argv[] = {"z80_tang20k_verilator", arg_lo.c_str(), arg_hi.c_str()};
    Verilated::commandArgs(3, const_cast<char**>(argv));

    Vtang20k_z80_top dut;
    UartMonitor mon;
    UartDriver drv;

    dut.clk = 0;
    dut.btn_rst = btn_idle;
    dut.btn_user = btn_idle;
    dut.uart_rx = 1;
    dut.eval();

    bool sent_rx = false;
    bool pressed_s2 = false;
    int s2_cycles = 0;
    bool passed = false;

    for (uint64_t cycle = 0; cycle < 300000; ++cycle) {
        if (!sent_rx && mon.log.find("OK") != std::string::npos) {
            drv.enqueue('Z');
            sent_rx = true;
        }
        if (!pressed_s2 && mon.log.find("OKZT") != std::string::npos) {
            pressed_s2 = true;
            s2_cycles = 40;
            dut.btn_user = btn_press;
        } else if (s2_cycles > 0) {
            if (--s2_cycles == 0) dut.btn_user = btn_idle;
        }

        tick(dut, mon, drv);

        if ((dut.leds & (1 << 4)) == 0) {
            std::fprintf(stderr, "FAIL: self-test ROM asserted FAIL LED (log='%s')\n", mon.log.c_str());
            return 1;
        }
        if (mon.framing_errors != 0) {
            std::fprintf(stderr, "FAIL: UART framing error during self-test (%llu)\n",
                         static_cast<unsigned long long>(mon.framing_errors));
            return 1;
        }
        if (mon.log == "OKZTB" && (dut.leds & (1 << 3)) == 0 && (dut.leds & (1 << 5)) == 0 && mon.idle()) {
            passed = true;
            break;
        }
    }

    if (!passed) {
        std::fprintf(stderr, "FAIL: self-test timeout (log='%s', leds=0x%02x)\n", mon.log.c_str(), dut.leds);
        return 1;
    }

    // Exercise reset button and confirm clean reboot emitting "OK".
    mon.log.clear();
    dut.btn_rst = btn_press;
    for (int i = 0; i < 40; ++i) tick(dut, mon, drv);
    dut.btn_rst = btn_idle;

    bool reboot_ok = false;
    for (uint64_t cycle = 0; cycle < 40000; ++cycle) {
        tick(dut, mon, drv);
        if (mon.framing_errors != 0) {
            std::fprintf(stderr, "FAIL: UART framing error after reset\n");
            return 1;
        }
        if (mon.log.find("OK") != std::string::npos) {
            reboot_ok = true;
            break;
        }
    }
    std::filesystem::remove_all(tmp);

    if (!reboot_ok) {
        std::fprintf(stderr, "FAIL: reset button did not reboot cleanly (log='%s')\n", mon.log.c_str());
        return 1;
    }

    std::printf("PASS: %s Z80 SoC RTL self-test (ROM/RAM, 115200 8N1 TX/RX, timer IRQ, user ext IRQ, LEDs, reset)\n",
                active_low ? "Tang Primer 20K Dock" : "Tang Nano 20K");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    bool selftest = false;
    bool active_low = false;
    std::string rom_dir;
    std::vector<std::string> expect;
    std::string wait_marker;
    std::string send_rx;
    bool press_s2 = false;
    uint64_t max_cycles = 40000000ULL;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--self-test") {
            selftest = true;
        } else if (arg == "--active-low") {
            active_low = true;
        } else if (arg == "--rom-dir" && i + 1 < argc) {
            rom_dir = argv[++i];
        } else if (arg == "--expect" && i + 1 < argc) {
            expect.push_back(argv[++i]);
        } else if (arg == "--wait-for" && i + 1 < argc) {
            wait_marker = argv[++i];
        } else if (arg == "--send-rx" && i + 1 < argc) {
            send_rx = argv[++i];
        } else if (arg == "--press-s2") {
            press_s2 = true;
        } else if (arg == "--max-cycles" && i + 1 < argc) {
            max_cycles = std::strtoull(argv[++i], nullptr, 10);
        } else {
            std::fprintf(stderr,
                         "Usage: %s --self-test [--active-low] | --rom-dir DIR [--active-low] [--wait-for M] [--expect M]... [--send-rx STR] [--press-s2] [--max-cycles N]\n",
                         argv[0]);
            return 1;
        }
    }

    if (selftest) {
        return run_selftest(active_low);
    }

    if (rom_dir.empty()) {
        std::fprintf(stderr, "FAIL: missing --rom-dir or --self-test\n");
        return 1;
    }

    const auto lo_path = std::filesystem::path(rom_dir) / "rom_lo.hex";
    const auto hi_path = std::filesystem::path(rom_dir) / "rom_hi.hex";
    if (!std::filesystem::exists(lo_path) || !std::filesystem::exists(hi_path)) {
        std::fprintf(stderr, "FAIL: missing rom_lo.hex or rom_hi.hex in %s\n", rom_dir.c_str());
        return 1;
    }

    const std::string arg_lo = "+ROM_LO=" + lo_path.string();
    const std::string arg_hi = "+ROM_HI=" + hi_path.string();
    const char* vargs[] = {argv[0], arg_lo.c_str(), arg_hi.c_str()};
    Verilated::commandArgs(3, const_cast<char**>(vargs));

    const int btn_idle = active_low ? 1 : 0;
    const int btn_press = active_low ? 0 : 1;

    Vtang20k_z80_top dut;
    UartMonitor mon;
    mon.echo = true;
    UartDriver drv;

    dut.clk = 0;
    dut.btn_rst = btn_idle;
    dut.btn_user = btn_idle;
    dut.uart_rx = 1;
    dut.eval();

    bool phase1_done = wait_marker.empty() && send_rx.empty() && !press_s2;
    bool rx_sent = send_rx.empty();
    bool s2_sent = !press_s2;
    int s2_hold = 0;
    int idle_tail = 0;

    auto all_matched = [&]() {
        for (const auto& m : expect) {
            if (mon.log.find(m) == std::string::npos) return false;
        }
        return true;
    };

    for (uint64_t cycle = 0; cycle < max_cycles; ++cycle) {
        if (!phase1_done && !wait_marker.empty() && mon.log.find(wait_marker) != std::string::npos) {
            phase1_done = true;
        }
        if (phase1_done && !rx_sent) {
            drv.enqueue_str(send_rx);
            rx_sent = true;
        }
        if (phase1_done && rx_sent && !drv.busy() && !s2_sent && mon.idle()) {
            dut.btn_user = btn_press;
            s2_hold = 40;
            s2_sent = true;
        } else if (s2_hold > 0) {
            if (--s2_hold == 0) dut.btn_user = btn_idle;
        }

        tick(dut, mon, drv);

        if (mon.framing_errors != 0) {
            std::fprintf(stderr, "\nFAIL: UART framing error (%llu)\n",
                         static_cast<unsigned long long>(mon.framing_errors));
            return 1;
        }
        if (mon.log.find("FAIL:") != std::string::npos) {
            std::fprintf(stderr, "\nFAIL: guest reported FAIL marker\n");
            return 1;
        }
        if ((dut.leds & (1 << 4)) == 0) {
            std::fprintf(stderr, "\nFAIL: hardware FAIL LED4 illuminated (leds=0x%02x)\n", dut.leds);
            return 1;
        }

        const bool actions_done = phase1_done && rx_sent && s2_sent && s2_hold == 0 && !drv.busy();
        const bool pass_led = (dut.leds & (1 << 3)) == 0;
        if (actions_done && all_matched() && (!expect.empty() || pass_led) && mon.idle()) {
            if (++idle_tail >= kBaudDiv * 2) {
                std::printf("\nRTL_SIM_PASS: cycles=%llu framing_errors=0 leds=0x%02x\n",
                            static_cast<unsigned long long>(cycle), dut.leds);
                return 0;
            }
        } else {
            idle_tail = 0;
        }
    }

    std::fprintf(stderr, "\nFAIL: RTL simulation timed out after %llu cycles (leds=0x%02x)\n",
                 static_cast<unsigned long long>(max_cycles), dut.leds);
    return 1;
}
