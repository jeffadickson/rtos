/** @file tests/hw_sched_axi_verilator.cpp
 * @brief Verilator AXI4-Lite protocol, simultaneous RW collision, SLVERR, and
 *        randomized arbitration testbench for rtl/nexrt_hw_sched_axi.sv.
 */
#include "Vnexrt_hw_sched_axi.h"
#include "verilated.h"
#include "rtos_hw_sched.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>

namespace {

constexpr uint32_t kBaseAddr = 0x10010000u;
constexpr uint32_t kVersionWord = rtos::hw_sched::kVersion;
constexpr uint32_t kAxiRespOkay = 0u;
constexpr uint32_t kAxiRespSlverr = 2u;

struct Rng {
    uint32_t state{0x9E3779B9u};
    uint32_t next() noexcept {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    uint32_t range(uint32_t n) noexcept { return next() % n; }
};

class AxiSchedHarness {
public:
    Vnexrt_hw_sched_axi dut{};

    void clear_axi() noexcept {
        dut.s_axi_awaddr = 0u;
        dut.s_axi_awvalid = 0u;
        dut.s_axi_wdata = 0u;
        dut.s_axi_wstrb = 0u;
        dut.s_axi_wvalid = 0u;
        dut.s_axi_bready = 0u;
        dut.s_axi_araddr = 0u;
        dut.s_axi_arvalid = 0u;
        dut.s_axi_rready = 0u;
    }

    void tick() noexcept {
        dut.clk = 1;
        dut.eval();
        dut.clk = 0;
        dut.eval();
    }

    void reset() noexcept {
        dut.clk = 0;
        dut.rst_n = 0;
        dut.periph_irq = 0;
        dut.fi_valid = 0;
        dut.fi_double = 0;
        dut.fi_slot = 0;
        dut.fi_mask = 0;
        clear_axi();
        dut.eval();
        for (int i = 0; i < 4; ++i) tick();
        dut.rst_n = 1;
        dut.eval();
    }

    /// Perform an AXI4-Lite write with configurable AW/W skew (-3..+3) and BREADY stall.
    uint32_t axi_write(uint32_t addr, uint32_t data, uint8_t wstrb = 0xFu,
                       int aw_w_skew = 0, int bready_delay = 0) noexcept {
        bool aw_done = false;
        bool w_done = false;
        bool b_done = false;
        uint32_t bresp = 0xFFu;
        int cyc = 0;
        int b_wait = 0;

        while (!b_done) {
            assert(cyc < 64 && "AXI write timed out");
            const bool drive_aw = !aw_done && (aw_w_skew <= 0 || cyc >= aw_w_skew);
            const bool drive_w = !w_done && (aw_w_skew >= 0 || cyc >= -aw_w_skew);
            dut.s_axi_awaddr = addr;
            dut.s_axi_awvalid = drive_aw ? 1u : 0u;
            dut.s_axi_wdata = data;
            dut.s_axi_wstrb = wstrb;
            dut.s_axi_wvalid = drive_w ? 1u : 0u;
            dut.s_axi_bready = (dut.s_axi_bvalid && b_wait >= bready_delay) ? 1u : 0u;
            dut.eval();

            const bool aw_hs = dut.s_axi_awvalid && dut.s_axi_awready;
            const bool w_hs = dut.s_axi_wvalid && dut.s_axi_wready;
            const bool b_hs = dut.s_axi_bvalid && dut.s_axi_bready;
            if (dut.s_axi_bvalid && !b_hs) ++b_wait;
            if (b_hs) {
                bresp = dut.s_axi_bresp;
                b_done = true;
            }
            if (aw_hs) aw_done = true;
            if (w_hs) w_done = true;
            tick();
            ++cyc;
        }
        dut.s_axi_awvalid = 0u;
        dut.s_axi_wvalid = 0u;
        dut.s_axi_bready = 0u;
        dut.eval();
        return bresp;
    }

    struct ReadResult {
        uint32_t data;
        uint32_t resp;
    };

    ReadResult axi_read(uint32_t addr, int rready_delay = 0) noexcept {
        bool ar_done = false;
        bool r_done = false;
        ReadResult res{0u, 0xFFu};
        int cyc = 0;
        int r_wait = 0;

        while (!r_done) {
            assert(cyc < 64 && "AXI read timed out");
            dut.s_axi_araddr = addr;
            dut.s_axi_arvalid = ar_done ? 0u : 1u;
            dut.s_axi_rready = (dut.s_axi_rvalid && r_wait >= rready_delay) ? 1u : 0u;
            dut.eval();

            const bool ar_hs = dut.s_axi_arvalid && dut.s_axi_arready;
            const bool r_hs = dut.s_axi_rvalid && dut.s_axi_rready;
            if (dut.s_axi_rvalid && !r_hs) ++r_wait;
            if (r_hs) {
                res = {dut.s_axi_rdata, dut.s_axi_rresp};
                r_done = true;
            }
            if (ar_hs) ar_done = true;
            tick();
            ++cyc;
        }
        dut.s_axi_arvalid = 0u;
        dut.s_axi_rready = 0u;
        dut.eval();
        return res;
    }
};

void test_version_and_skewed_rw(AxiSchedHarness& h) {
    const auto ver = h.axi_read(kBaseAddr + rtos::hw_sched::kRegVersion);
    assert(ver.resp == kAxiRespOkay);
    assert(ver.data == kVersionWord);

    assert(h.axi_write(kBaseAddr + rtos::hw_sched::kRegQuantum, 0x11223344u, 0xFu, 0, 0) == kAxiRespOkay);
    assert(h.axi_read(kBaseAddr + rtos::hw_sched::kRegQuantum, 2).data == 0x11223344u);

    // AW before W
    assert(h.axi_write(kBaseAddr + rtos::hw_sched::kRegQuantum, 0x55667788u, 0xFu, -3, 2) == kAxiRespOkay);
    assert(h.axi_read(kBaseAddr + rtos::hw_sched::kRegQuantum, 1).data == 0x55667788u);

    // W before AW
    assert(h.axi_write(kBaseAddr + rtos::hw_sched::kRegQuantum, 0xA5A55A5Au, 0xFu, 3, 3) == kAxiRespOkay);
    assert(h.axi_read(kBaseAddr + rtos::hw_sched::kRegQuantum, 3).data == 0xA5A55A5Au);
}

void test_simultaneous_rw_collision(AxiSchedHarness& h) {
    const uint32_t quantum_addr = kBaseAddr + rtos::hw_sched::kRegQuantum;
    const uint32_t version_addr = kBaseAddr + rtos::hw_sched::kRegVersion;
    const uint32_t t0_budget_addr = kBaseAddr + rtos::hw_sched::thread_offset(0u, rtos::hw_sched::kThrBudget);

    auto run_case = [&](uint32_t wr_addr, uint32_t wr_val, uint32_t rd_addr, uint32_t expected_rd) {
        // Stage AW and W so have_aw && have_w are latched and do_write == 1 on the next cycle.
        h.dut.s_axi_awaddr = wr_addr;
        h.dut.s_axi_awvalid = 1u;
        h.dut.s_axi_wdata = wr_val;
        h.dut.s_axi_wstrb = 0xFu;
        h.dut.s_axi_wvalid = 1u;
        h.dut.s_axi_bready = 1u;
        h.dut.s_axi_arvalid = 0u;
        h.dut.s_axi_rready = 1u;
        h.dut.eval();
        assert(h.dut.s_axi_awready == 1u && h.dut.s_axi_wready == 1u);
        h.tick();

        // Now do_write == 1. Assert ARVALID on the exact same cycle!
        h.dut.s_axi_awvalid = 0u;
        h.dut.s_axi_wvalid = 0u;
        h.dut.s_axi_araddr = rd_addr;
        h.dut.s_axi_arvalid = 1u;
        h.dut.eval();
        assert(h.dut.s_axi_arready == 0u && "ARREADY must stall while do_write commits");

        bool b_done = false;
        bool ar_done = false;
        bool r_done = false;
        uint32_t rd_data = 0u;
        uint32_t rd_resp = 0xFFu;
        for (int cyc = 0; cyc < 16 && (!b_done || !r_done); ++cyc) {
            h.dut.s_axi_arvalid = ar_done ? 0u : 1u;
            h.dut.s_axi_bready = 1u;
            h.dut.s_axi_rready = 1u;
            h.dut.eval();
            if (h.dut.s_axi_bvalid && h.dut.s_axi_bready) {
                assert(h.dut.s_axi_bresp == kAxiRespOkay);
                b_done = true;
            }
            if (h.dut.s_axi_arvalid && h.dut.s_axi_arready) ar_done = true;
            if (h.dut.s_axi_rvalid && h.dut.s_axi_rready) {
                rd_data = h.dut.s_axi_rdata;
                rd_resp = h.dut.s_axi_rresp;
                r_done = true;
            }
            h.tick();
        }
        h.clear_axi();
        h.dut.eval();
        assert(b_done && r_done);
        assert(rd_resp == kAxiRespOkay);
        assert(rd_data == expected_rd && "Concurrent read returned wrong address data");
        assert(h.axi_read(wr_addr).data == wr_val);
    };

    assert(h.axi_write(quantum_addr, 0x12345678u) == kAxiRespOkay);
    assert(h.axi_write(t0_budget_addr, 0xCAFEBABEu) == kAxiRespOkay);
    run_case(quantum_addr, 0x00000055u, version_addr, kVersionWord);
    run_case(quantum_addr, 0xDEADBEEFu, t0_budget_addr, 0xCAFEBABEu);
}

void test_slverr_and_non_mutation(AxiSchedHarness& h) {
    const uint32_t quantum_addr = kBaseAddr + rtos::hw_sched::kRegQuantum;
    assert(h.axi_write(quantum_addr, 0x13579BDFu) == kAxiRespOkay);

    // Out-of-window, unaligned, and partial wstrb writes must SLVERR and not mutate.
    assert(h.axi_write(0x10020000u, 0xFFFFFFFFu) == kAxiRespSlverr);
    assert(h.axi_write(quantum_addr + 2u, 0xFFFFFFFFu) == kAxiRespSlverr);
    assert(h.axi_write(quantum_addr, 0x00000000u, 0x3u) == kAxiRespSlverr);
    assert(h.axi_read(quantum_addr).data == 0x13579BDFu);

    // Out-of-window and unaligned reads must SLVERR with zero data.
    const auto oob = h.axi_read(0x10020000u);
    assert(oob.resp == kAxiRespSlverr && oob.data == 0u);
    const auto unaligned = h.axi_read(quantum_addr + 2u);
    assert(unaligned.resp == kAxiRespSlverr && unaligned.data == 0u);
}

void test_arbitration_over_axi(AxiSchedHarness& h) {
    h.reset();
    // Configure thread 1 (priority 3) and thread 2 (priority 7), enable and commit.
    const uint32_t t1_sp = kBaseAddr + rtos::hw_sched::thread_offset(1u, rtos::hw_sched::kThrStatePrio);
    const uint32_t t2_sp = kBaseAddr + rtos::hw_sched::thread_offset(2u, rtos::hw_sched::kThrStatePrio);
    assert(h.axi_write(t1_sp, rtos::hw_sched::pack_state_prio(rtos::State::ready, 3u, 3u)) == kAxiRespOkay);
    assert(h.axi_write(t2_sp, rtos::hw_sched::pack_state_prio(rtos::State::ready, 7u, 7u)) == kAxiRespOkay);
    assert(h.axi_write(kBaseAddr + rtos::hw_sched::kRegQuantum, 50u) == kAxiRespOkay);
    assert(h.axi_write(kBaseAddr + rtos::hw_sched::kRegCtrl,
                       rtos::hw_sched::kCtrlEnable | rtos::hw_sched::kCtrlIrqEn) == kAxiRespOkay);
    assert(h.axi_write(kBaseAddr + rtos::hw_sched::kRegCommit, rtos::hw_sched::kCommitSwitch) == kAxiRespOkay);
    h.tick();
    assert(h.dut.active_valid == 1u);
    assert(h.dut.active_tid == 2u);
    const auto status = h.axi_read(kBaseAddr + rtos::hw_sched::kRegStatus);
    assert(status.resp == kAxiRespOkay);
    assert((status.data & rtos::hw_sched::kStatusCurrentTidMask) == 2u);
    // Sleep thread 2 and verify next_tid_out switches to thread 1.
    assert(h.axi_write(t2_sp, rtos::hw_sched::pack_state_prio(rtos::State::sleeping, 7u, 7u)) == kAxiRespOkay);
    h.tick();
    assert(h.dut.next_valid_out == 1u);
    assert(h.dut.next_tid_out == 1u);
    assert(h.axi_write(kBaseAddr + rtos::hw_sched::kRegCommit, rtos::hw_sched::kCommitSwitch) == kAxiRespOkay);
    h.tick();
    assert(h.dut.active_tid == 1u);
    assert(h.dut.sched_irq == 0u || h.dut.sched_irq == 1u);
}

void test_randomized_protocol_fuzz(AxiSchedHarness& h) {
    h.reset();
    Rng rng{};
    uint32_t exp_quantum = 0u;
    uint32_t exp_budget[4]{};
    const uint32_t addrs[5]{
        kBaseAddr + rtos::hw_sched::kRegQuantum,
        kBaseAddr + rtos::hw_sched::thread_offset(0u, rtos::hw_sched::kThrBudget),
        kBaseAddr + rtos::hw_sched::thread_offset(1u, rtos::hw_sched::kThrBudget),
        kBaseAddr + rtos::hw_sched::thread_offset(2u, rtos::hw_sched::kThrBudget),
        kBaseAddr + rtos::hw_sched::thread_offset(3u, rtos::hw_sched::kThrBudget),
    };
    auto get_exp = [&](uint32_t idx) -> uint32_t& {
        return idx == 0u ? exp_quantum : exp_budget[idx - 1u];
    };

    for (int i = 0; i < 200; ++i) {
        const uint32_t mode = rng.range(3u);
        const uint32_t idx = rng.range(5u);
        const int bstall = static_cast<int>(rng.range(4u));
        const int rstall = static_cast<int>(rng.range(4u));

        if (mode == 0u) {
            const uint32_t val = rng.next();
            const int skew = static_cast<int>(rng.range(7u)) - 3;
            assert(h.axi_write(addrs[idx], val, 0xFu, skew, bstall) == kAxiRespOkay);
            get_exp(idx) = val;
        } else if (mode == 1u) {
            const auto rd = h.axi_read(addrs[idx], rstall);
            assert(rd.resp == kAxiRespOkay);
            assert(rd.data == get_exp(idx));
        } else {
            // Concurrent AW + W + AR with backpressure and distinct read/write addresses.
            const uint32_t widx = idx;
            const uint32_t ridx = (idx + 1u + rng.range(4u)) % 5u;
            const uint32_t wval = rng.next();
            const uint32_t exp_r = get_exp(ridx);

            bool aw_done = false, w_done = false, ar_done = false, b_done = false, r_done = false;
            int bwait = 0, rwait = 0;
            uint32_t got_r = 0u;
            for (int cyc = 0; cyc < 32 && (!b_done || !r_done); ++cyc) {
                h.dut.s_axi_awaddr = addrs[widx];
                h.dut.s_axi_awvalid = aw_done ? 0u : 1u;
                h.dut.s_axi_wdata = wval;
                h.dut.s_axi_wstrb = 0xFu;
                h.dut.s_axi_wvalid = w_done ? 0u : 1u;
                h.dut.s_axi_araddr = addrs[ridx];
                h.dut.s_axi_arvalid = ar_done ? 0u : 1u;
                h.dut.s_axi_bready = (h.dut.s_axi_bvalid && bwait >= bstall) ? 1u : 0u;
                h.dut.s_axi_rready = (h.dut.s_axi_rvalid && rwait >= rstall) ? 1u : 0u;
                h.dut.eval();

                if (h.dut.s_axi_bvalid && !h.dut.s_axi_bready) ++bwait;
                if (h.dut.s_axi_rvalid && !h.dut.s_axi_rready) ++rwait;
                if (h.dut.s_axi_awvalid && h.dut.s_axi_awready) aw_done = true;
                if (h.dut.s_axi_wvalid && h.dut.s_axi_wready) w_done = true;
                if (h.dut.s_axi_arvalid && h.dut.s_axi_arready) ar_done = true;
                if (h.dut.s_axi_bvalid && h.dut.s_axi_bready) {
                    assert(h.dut.s_axi_bresp == kAxiRespOkay);
                    b_done = true;
                }
                if (h.dut.s_axi_rvalid && h.dut.s_axi_rready) {
                    assert(h.dut.s_axi_rresp == kAxiRespOkay);
                    got_r = h.dut.s_axi_rdata;
                    r_done = true;
                }
                h.tick();
            }
            h.clear_axi();
            h.dut.eval();
            assert(b_done && r_done);
            assert(got_r == exp_r);
            get_exp(widx) = wval;
        }
    }
}

} // namespace

int main() {
    AxiSchedHarness h{};
    h.reset();
    test_version_and_skewed_rw(h);
    test_simultaneous_rw_collision(h);
    test_slverr_and_non_mutation(h);
    test_arbitration_over_axi(h);
    test_randomized_protocol_fuzz(h);
    std::printf("PASS: hw_sched_axi_verilator (version, skew, simultaneous RW, SLVERR, arbitration, 200 fuzz ops)\n");
    return 0;
}
