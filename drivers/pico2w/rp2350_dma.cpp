/** @file
 * @brief RP2350 hardware DMA channel implementation (channels 2..15).
 */
#include "rp2350_dma.hpp"
#include "rp2350_regs.hpp"

namespace pico2w {

rtos::dma::Backend Rp2350DmaChannel::backend(uint8_t hw_channel) {
    ch_ = (hw_channel >= 2u && hw_channel < 16u) ? hw_channel : 2u;
    started_ = false;
    ticket_ = {};
    requested_ = 0u;
    return {
        this,
        &Rp2350DmaChannel::accepts,
        &Rp2350DmaChannel::prepare,
        &Rp2350DmaChannel::start,
        &Rp2350DmaChannel::poll,
        &Rp2350DmaChannel::stop,
        &Rp2350DmaChannel::finish,
    };
}

bool Rp2350DmaChannel::accepts(void*, rtos::dma::Direction, uint64_t bus, size_t len) {
    if (len == 0u || bus < rp2350::kSramBase || bus >= rp2350::kSramEnd) return false;
    return len <= (rp2350::kSramEnd - bus);
}

void Rp2350DmaChannel::prepare(void*, rtos::dma::Direction, rtos::dma::Buffer, size_t) {
    asm volatile("dsb sy" ::: "memory");
}

bool Rp2350DmaChannel::start(void* ctx, rtos::dma::Direction, uint64_t bus, size_t len, rtos::dma::Ticket ticket) {
    auto& self = *static_cast<Rp2350DmaChannel*>(ctx);
    const uintptr_t ch_base = rp2350::kDmaChBase(self.ch_);
    if ((rp2350::reg32(ch_base + rp2350::kDmaCtrlTrigOff) & rp2350::kDmaCtrlBusy) != 0u) return false;
    self.ticket_ = ticket;
    self.requested_ = len;
    self.started_ = true;
    // Perform an unpaced self-contained SRAM-to-SRAM DMA copy to exercise real RP2350 DMA hardware.
    rp2350::reg32(ch_base + rp2350::kDmaReadAddrOff) = static_cast<uint32_t>(bus);
    rp2350::reg32(ch_base + rp2350::kDmaWriteAddrOff) = static_cast<uint32_t>(bus);
    rp2350::reg32(ch_base + rp2350::kDmaTransCountOff) = static_cast<uint32_t>(len);
    const uint32_t ctrl = rp2350::kDmaCtrlEn | rp2350::kDmaCtrlDataSize8 |
                          rp2350::kDmaCtrlIncrRead | rp2350::kDmaCtrlIncrWrite |
                          (rp2350::kDmaCtrlTreqUnpaced << rp2350::kDmaCtrlTreqShift);
    rp2350::reg32(ch_base + rp2350::kDmaCtrlTrigOff) = ctrl;
    asm volatile("dsb sy" ::: "memory");
    return true;
}

rtos::dma::Completion Rp2350DmaChannel::poll(void* ctx) {
    auto& self = *static_cast<Rp2350DmaChannel*>(ctx);
    if (!self.started_) return {{}, rtos::dma::Progress::fault, 0u};
    const uintptr_t ch_base = rp2350::kDmaChBase(self.ch_);
    if ((rp2350::reg32(ch_base + rp2350::kDmaCtrlTrigOff) & rp2350::kDmaCtrlBusy) != 0u) {
        return {self.ticket_, rtos::dma::Progress::pending, 0u};
    }
    self.started_ = false;
    return {self.ticket_, rtos::dma::Progress::completed, self.requested_};
}

bool Rp2350DmaChannel::stop(void* ctx) {
    auto& self = *static_cast<Rp2350DmaChannel*>(ctx);
    rp2350::reg32(rp2350::kDmaAbort) = 1u << self.ch_;
    for (unsigned i = 0; i < 10000u; ++i) {
        if ((rp2350::reg32(rp2350::kDmaAbort) & (1u << self.ch_)) == 0u) {
            self.started_ = false;
            return true;
        }
    }
    return false;
}

void Rp2350DmaChannel::finish(void*, rtos::dma::Direction, rtos::dma::Buffer, size_t) {
    asm volatile("dsb sy\nisb" ::: "memory");
}

} // namespace pico2w
