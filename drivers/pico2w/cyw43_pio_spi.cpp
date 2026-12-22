/** @file
 * @brief Bare-metal RP2350 PIO0 + DMA ch0/ch1 3-pin half-duplex gSPI driver
 *        for the Pico 2 W CYW43439 Wi-Fi + Bluetooth chip.
 *
 * Implements spi_gap01_sample0 on PIO0 SM0 with verified encodings:
 *   0: out pins, 1    side 0  (0x6001)
 *   1: jmp x-- 0      side 1  (0x1040)
 *   2: set pindirs, 0 side 0  (0xE080)
 *   3: nop            side 1  (0xB042)
 *   4: in pins, 1     side 0  (0x4001)
 *   5: jmp y-- 4      side 1  (0x1084)
 */
#include "rp2350_hw.hpp"
#include "rp2350_regs.hpp"

extern "C" {
#include "cyw43_configport.h"
#include "cyw43_ll.h"
#include "cyw43_internal.h"
#include "cyw43_spi.h"
}

namespace {

constexpr unsigned kPioSm = 0u;
constexpr unsigned kDmaOut = 0u;
constexpr unsigned kDmaIn = 1u;
constexpr uint16_t kSpiProg[6] = {
    0x6001u, // out pins, 1 side 0
    0x1040u, // jmp x-- 0 side 1
    0xE080u, // set pindirs, 0 side 0
    0xB042u, // nop side 1
    0x4001u, // in pins, 1 side 0
    0x1084u, // jmp y-- 4 side 1
};
constexpr uint32_t kLp1End = 2u;
constexpr uint32_t kEnd = 6u;

inline uint32_t swap16x2(uint32_t a) {
    asm volatile("rev16 %0, %0" : "+l"(a));
    return a;
}

inline uint32_t make_cmd(bool write, bool inc, uint32_t fn, uint32_t addr, uint32_t sz) {
    return (uint32_t(write) << 31) | (uint32_t(inc) << 30) | (fn << 28) |
           ((addr & 0x1FFFFu) << 11) | sz;
}

inline void pio_sm_enable(bool on) {
    if (on) rp2350::reg_set(rp2350::kPio0Ctrl, 1u << kPioSm);
    else    rp2350::reg_clr(rp2350::kPio0Ctrl, 1u << kPioSm);
}

inline void pio_sm_exec(uint16_t instr) {
    rp2350::reg32(rp2350::kPio0SmBase(kPioSm) + rp2350::kPioSmInstrOff) = instr;
}

inline void pio_sm_set_wrap(uint32_t bottom, uint32_t top) {
    const uintptr_t reg = rp2350::kPio0SmBase(kPioSm) + rp2350::kPioSmExecCtrlOff;
    uint32_t v = rp2350::reg32(reg);
    v &= ~((0x1Fu << 12) | (0x1Fu << 7));
    v |= ((top & 0x1Fu) << 12) | ((bottom & 0x1Fu) << 7);
    rp2350::reg32(reg) = v;
}

inline void pio_sm_clear_fifos() {
    const uintptr_t shift = rp2350::kPio0SmBase(kPioSm) + rp2350::kPioSmShiftCtrlOff;
    rp2350::reg_xor(shift, 1u << 31); // Toggle FJOIN_RX to flush FIFOs.
    rp2350::reg_xor(shift, 1u << 31);
}

inline void pio_sm_restart() {
    rp2350::reg_set(rp2350::kPio0Ctrl, (1u << (4u + kPioSm)) | (1u << (8u + kPioSm)));
}

inline void pio_sm_set_pindir(uint32_t pin, bool output) {
    const uintptr_t pin_reg = rp2350::kPio0SmBase(kPioSm) + rp2350::kPioSmPinCtrlOff;
    const uint32_t saved = rp2350::reg32(pin_reg);
    rp2350::reg32(pin_reg) = (1u << 26) | ((pin & 0x1Fu) << 5); // SET_COUNT=1, SET_BASE=pin.
    pio_sm_exec(static_cast<uint16_t>(0xE080u | (output ? 1u : 0u))); // set pindirs, output.
    rp2350::reg32(pin_reg) = saved;
}

inline void dma_wait(unsigned ch) {
    const uintptr_t ctrl = rp2350::kDmaChBase(ch) + rp2350::kDmaCtrlTrigOff;
    while ((rp2350::reg32(ctrl) & rp2350::kDmaCtrlBusy) != 0u) {}
}

inline void start_comms() {
    pico2w::gpio_set_func(CYW43_PIN_WL_DATA_OUT, rp2350::kFuncPio0);
    pico2w::gpio_set_func(CYW43_PIN_WL_CLOCK, rp2350::kFuncPio0);
    pico2w::gpio_set_pad(CYW43_PIN_WL_CLOCK, true, false, false, true, true, true, 3u);
    pico2w::gpio_put(CYW43_PIN_WL_CS, false);
}

inline void stop_comms() {
    pico2w::gpio_put(CYW43_PIN_WL_CS, true);
    // ~100 ns settle before sampling IRQ line.
    for (int i = 0; i < 16; ++i) { asm volatile("nop"); }
}

} // namespace

extern "C" {

void cyw43_spi_gpio_setup(void) {
    pico2w::gpio_init_sio(CYW43_PIN_WL_REG_ON, true, false);
    pico2w::gpio_set_pad(CYW43_PIN_WL_REG_ON, true, false, true, false, true, false, 1u);

    pico2w::gpio_init_sio(CYW43_PIN_WL_DATA_OUT, true, false);
    pico2w::gpio_init_sio(CYW43_PIN_WL_CS, true, true);
    pico2w::gpio_init_sio(CYW43_PIN_WL_CLOCK, true, false);
}

void cyw43_spi_reset(void) {
    pico2w::gpio_put(CYW43_PIN_WL_REG_ON, false);
    pico2w::delay_ms(20u);
    pico2w::gpio_put(CYW43_PIN_WL_REG_ON, true);
    pico2w::delay_ms(250u);
    pico2w::gpio_init_sio(CYW43_PIN_WL_HOST_WAKE, false, false);
    pico2w::gpio_set_pad(CYW43_PIN_WL_HOST_WAKE, true, false, false, true, true, false, 1u);
}

int cyw43_spi_init(cyw43_int_t*) {
    pio_sm_enable(false);
    for (unsigned i = 0; i < 6u; ++i) {
        rp2350::reg32(rp2350::kPio0InstrMem(i)) = kSpiProg[i];
    }

    const uintptr_t sm = rp2350::kPio0SmBase(kPioSm);
    // 150 MHz / 3.0 = 50 MHz PIO -> 25 MHz gSPI clock.
    rp2350::reg32(sm + rp2350::kPioSmClkdivOff) = (3u << 16);
    rp2350::reg32(sm + rp2350::kPioSmExecCtrlOff) = ((kEnd - 1u) << 12) | (0u << 7);
    // MSB-first autopull/autopush @ 32 bits.
    rp2350::reg32(sm + rp2350::kPioSmShiftCtrlOff) = (1u << 17) | (1u << 16);
    // SIDESET_COUNT=1, SET_COUNT=1, OUT_COUNT=1, IN=24, SIDESET=29, SET=24, OUT=24.
    rp2350::reg32(sm + rp2350::kPioSmPinCtrlOff) =
        (1u << 29) | (1u << 26) | (1u << 20) |
        (CYW43_PIN_WL_DATA_IN << 15) | (CYW43_PIN_WL_CLOCK << 10) |
        (CYW43_PIN_WL_DATA_OUT << 5) | (CYW43_PIN_WL_DATA_OUT << 0);

    rp2350::reg_set(rp2350::kPio0InputSyncBypass, 1u << CYW43_PIN_WL_DATA_IN);
    pico2w::gpio_set_pad(CYW43_PIN_WL_CLOCK, true, false, false, true, true, true, 3u);
    pico2w::gpio_set_pad(CYW43_PIN_WL_DATA_IN, true, false, false, true, true, false, 1u);
    pico2w::gpio_set_func(CYW43_PIN_WL_DATA_OUT, rp2350::kFuncPio0);
    pico2w::gpio_set_func(CYW43_PIN_WL_CLOCK, rp2350::kFuncPio0);
    pio_sm_set_pindir(CYW43_PIN_WL_CLOCK, true);
    pio_sm_exec(0xE001u); // set pins, 1
    return 0;
}

void cyw43_spi_deinit(cyw43_int_t*) {
    pio_sm_enable(false);
    rp2350::reg32(rp2350::kDmaAbort) = (1u << kDmaOut) | (1u << kDmaIn);
}

int cyw43_spi_transfer(cyw43_int_t*, const uint8_t* tx, size_t tx_length, uint8_t* rx, size_t rx_length) {
    if (!tx && !rx) return -CYW43_EINVAL;
    start_comms();

    if (rx) {
        if (!tx) tx = rx;
        pio_sm_enable(false);
        pio_sm_set_wrap(0u, kEnd - 1u);
        pio_sm_clear_fifos();
        pio_sm_set_pindir(CYW43_PIN_WL_DATA_OUT, true);
        pio_sm_restart();

        rp2350::reg32(rp2350::kPio0Txf(kPioSm)) = static_cast<uint32_t>(tx_length * 8u - 1u);
        pio_sm_exec(0x6020u); // out x, 32
        rp2350::reg32(rp2350::kPio0Txf(kPioSm)) = static_cast<uint32_t>((rx_length - tx_length) * 8u - 1u);
        pio_sm_exec(0x6040u); // out y, 32
        pio_sm_exec(0x0000u); // jmp 0

        rp2350::reg32(rp2350::kDmaAbort) = (1u << kDmaOut) | (1u << kDmaIn);
        const uintptr_t out_ch = rp2350::kDmaChBase(kDmaOut);
        rp2350::reg32(out_ch + rp2350::kDmaReadAddrOff) = reinterpret_cast<uintptr_t>(tx);
        rp2350::reg32(out_ch + rp2350::kDmaWriteAddrOff) = rp2350::kPio0Txf(kPioSm);
        rp2350::reg32(out_ch + rp2350::kDmaTransCountOff) = static_cast<uint32_t>(tx_length / 4u);
        rp2350::reg32(out_ch + rp2350::kDmaCtrlTrigOff) =
            rp2350::kDmaCtrlEn | rp2350::kDmaCtrlDataSize32 | rp2350::kDmaCtrlIncrRead |
            rp2350::kDmaCtrlBswap | ((0u + kPioSm) << rp2350::kDmaCtrlTreqShift);

        const uintptr_t in_ch = rp2350::kDmaChBase(kDmaIn);
        rp2350::reg32(in_ch + rp2350::kDmaReadAddrOff) = rp2350::kPio0Rxf(kPioSm);
        rp2350::reg32(in_ch + rp2350::kDmaWriteAddrOff) = reinterpret_cast<uintptr_t>(rx + tx_length);
        rp2350::reg32(in_ch + rp2350::kDmaTransCountOff) = static_cast<uint32_t>((rx_length - tx_length) / 4u);
        rp2350::reg32(in_ch + rp2350::kDmaCtrlTrigOff) =
            rp2350::kDmaCtrlEn | rp2350::kDmaCtrlDataSize32 | rp2350::kDmaCtrlIncrWrite |
            rp2350::kDmaCtrlBswap | ((4u + kPioSm) << rp2350::kDmaCtrlTreqShift);

        pio_sm_enable(true);
        dma_wait(kDmaOut);
        dma_wait(kDmaIn);
        asm volatile("dsb sy" ::: "memory");
        for (size_t i = 0; i < tx_length; ++i) rx[i] = 0u;
    } else {
        pio_sm_enable(false);
        pio_sm_set_wrap(0u, kLp1End - 1u);
        pio_sm_clear_fifos();
        pio_sm_set_pindir(CYW43_PIN_WL_DATA_OUT, true);
        pio_sm_restart();

        rp2350::reg32(rp2350::kPio0Txf(kPioSm)) = static_cast<uint32_t>(tx_length * 8u - 1u);
        pio_sm_exec(0x6020u); // out x, 32
        rp2350::reg32(rp2350::kPio0Txf(kPioSm)) = 0u;
        pio_sm_exec(0x6040u); // out y, 32
        pio_sm_exec(0x0000u); // jmp 0

        rp2350::reg32(rp2350::kDmaAbort) = 1u << kDmaOut;
        const uintptr_t out_ch = rp2350::kDmaChBase(kDmaOut);
        rp2350::reg32(out_ch + rp2350::kDmaReadAddrOff) = reinterpret_cast<uintptr_t>(tx);
        rp2350::reg32(out_ch + rp2350::kDmaWriteAddrOff) = rp2350::kPio0Txf(kPioSm);
        rp2350::reg32(out_ch + rp2350::kDmaTransCountOff) = static_cast<uint32_t>(tx_length / 4u);
        rp2350::reg32(out_ch + rp2350::kDmaCtrlTrigOff) =
            rp2350::kDmaCtrlEn | rp2350::kDmaCtrlDataSize32 | rp2350::kDmaCtrlIncrRead |
            rp2350::kDmaCtrlBswap | ((0u + kPioSm) << rp2350::kDmaCtrlTreqShift);

        pio_sm_enable(true);
        dma_wait(kDmaOut);
        const uint32_t stall = 1u << (24u + kPioSm);
        rp2350::reg32(rp2350::kPio0Fdebug) = stall;
        while ((rp2350::reg32(rp2350::kPio0Fdebug) & stall) == 0u) {}
        pio_sm_enable(false);
        pio_sm_set_pindir(CYW43_PIN_WL_DATA_IN, false);
    }

    pio_sm_exec(0xA003u); // mov pins, null
    stop_comms();
    return 0;
}

uint32_t read_reg_u32_swap(cyw43_int_t* self, uint32_t fn, uint32_t reg) {
    uint32_t buf[2]{swap16x2(make_cmd(false, true, fn, reg, 4u)), 0u};
    const int ret = cyw43_spi_transfer(self, nullptr, 4u, reinterpret_cast<uint8_t*>(buf), 8u);
    return (ret == 0) ? swap16x2(buf[1]) : static_cast<uint32_t>(ret);
}

int write_reg_u32_swap(cyw43_int_t* self, uint32_t fn, uint32_t reg, uint32_t val) {
    uint32_t buf[2]{swap16x2(make_cmd(true, true, fn, reg, 4u)), swap16x2(val)};
    return cyw43_spi_transfer(self, reinterpret_cast<const uint8_t*>(buf), 8u, nullptr, 0u);
}

static uint32_t read_reg_sized(cyw43_int_t* self, uint32_t fn, uint32_t reg, uint32_t size) {
    constexpr uint32_t kPadWords = CYW43_BACKPLANE_READ_PAD_LEN_BYTES / 4u;
    uint32_t buf[kPadWords + 2u]{};
    const uint32_t pad = (fn == BACKPLANE_FUNCTION) ? CYW43_BACKPLANE_READ_PAD_LEN_BYTES : 0u;
    buf[0] = make_cmd(false, true, fn, reg, size);
    const int ret = cyw43_spi_transfer(self, nullptr, 4u, reinterpret_cast<uint8_t*>(buf), 8u + pad);
    if (ret != 0) return static_cast<uint32_t>(ret);
    return buf[pad ? (kPadWords + 1u) : 1u];
}

uint32_t cyw43_read_reg_u32(cyw43_int_t* self, uint32_t fn, uint32_t reg) { return read_reg_sized(self, fn, reg, 4u); }
int cyw43_read_reg_u16(cyw43_int_t* self, uint32_t fn, uint32_t reg)      { return static_cast<int>(read_reg_sized(self, fn, reg, 2u)); }
int cyw43_read_reg_u8(cyw43_int_t* self, uint32_t fn, uint32_t reg)       { return static_cast<int>(read_reg_sized(self, fn, reg, 1u)); }

static int write_reg_sized(cyw43_int_t* self, uint32_t fn, uint32_t reg, uint32_t val, uint32_t size) {
    uint32_t buf[2]{make_cmd(true, true, fn, reg, size), val};
    return cyw43_spi_transfer(self, reinterpret_cast<const uint8_t*>(buf), 8u, nullptr, 0u);
}

int cyw43_write_reg_u32(cyw43_int_t* self, uint32_t fn, uint32_t reg, uint32_t val) { return write_reg_sized(self, fn, reg, val, 4u); }
int cyw43_write_reg_u16(cyw43_int_t* self, uint32_t fn, uint32_t reg, uint16_t val) { return write_reg_sized(self, fn, reg, val, 2u); }
int cyw43_write_reg_u8(cyw43_int_t* self, uint32_t fn, uint32_t reg, uint32_t val)  { return write_reg_sized(self, fn, reg, val, 1u); }

int cyw43_read_bytes(cyw43_int_t* self, uint32_t fn, uint32_t addr, size_t len, uint8_t* buf) {
    const uint32_t pad = (fn == BACKPLANE_FUNCTION) ? CYW43_BACKPLANE_READ_PAD_LEN_BYTES : 0u;
    const size_t aligned = (len + 3u) & ~3u;
    uint32_t* hdr = &self->spi_header[pad ? 0u : (CYW43_BACKPLANE_READ_PAD_LEN_BYTES / 4u)];
    *hdr = make_cmd(false, true, fn, addr, static_cast<uint32_t>(len));
    const int ret = cyw43_spi_transfer(self, nullptr, 4u, reinterpret_cast<uint8_t*>(hdr), aligned + 4u + pad);
    if (ret != 0) return ret;
    if (buf != self->spid_buf) memcpy(buf, self->spid_buf, len);
    return 0;
}

int cyw43_write_bytes(cyw43_int_t* self, uint32_t fn, uint32_t addr, size_t len, const uint8_t* src) {
    const size_t aligned = (len + 3u) & ~3u;
    if (fn == WLAN_FUNCTION) {
        int tries = 1000;
        while (tries-- > 0) {
            if ((cyw43_read_reg_u32(self, BUS_FUNCTION, SPI_STATUS_REGISTER) & STATUS_F2_RX_READY) != 0u) break;
        }
        if (tries <= 0) return -CYW43_EIO;
    }
    uint32_t* hdr = &self->spi_header[CYW43_BACKPLANE_READ_PAD_LEN_BYTES / 4u];
    *hdr = make_cmd(true, true, fn, addr, static_cast<uint32_t>(len));
    if (src != self->spid_buf) memcpy(self->spid_buf, src, len);
    return cyw43_spi_transfer(self, reinterpret_cast<const uint8_t*>(hdr), aligned + 4u, nullptr, 0u);
}

} // extern "C"
