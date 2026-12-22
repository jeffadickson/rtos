#pragma once
/** @file
 * @brief RP2350 hardware DMA backend implementing rtos::dma::Backend on channels 2..15.
 * Channels 0..1 are reserved exclusively for CYW43439 PIO0 gSPI.
 */
#include "rtos_dma.hpp"

namespace pico2w {

class Rp2350DmaChannel {
public:
    constexpr Rp2350DmaChannel() = default;
    rtos::dma::Backend backend(uint8_t hw_channel);
private:
    uint8_t ch_{2u};
    bool started_{false};
    rtos::dma::Ticket ticket_{};
    size_t requested_{0u};
    static bool accepts(void* ctx, rtos::dma::Direction dir, uint64_t bus, size_t len);
    static void prepare(void* ctx, rtos::dma::Direction dir, rtos::dma::Buffer buf, size_t len);
    static bool start(void* ctx, rtos::dma::Direction dir, uint64_t bus, size_t len, rtos::dma::Ticket ticket);
    static rtos::dma::Completion poll(void* ctx);
    static bool stop(void* ctx);
    static void finish(void* ctx, rtos::dma::Direction dir, rtos::dma::Buffer buf, size_t len);
};

} // namespace pico2w
