/** @file
 * @brief Single-core ARMv8-M PMSAv8 MPU + User-Mode + Tickless profile for Pico 2 W.
 *
 * Covers the mutually-exclusive single-CPU NexRT features that cannot coexist with
 * dual-core SMP: RTOS_HW_PROTECT, RTOS_USER_MODE, RTOS_USER_IO, and RTOS_TICKLESS,
 * alongside CYW43439 Wi-Fi+BLE, USB-CDC, DMA, QSPI JournalFs, and queued logging.
 */
#include "rtos_ipc.hpp"
#include "rtos_user.hpp"
#include "rtos_dma.hpp"
#include "rtos_storage.hpp"
#include "rtos_ethernet.hpp"
#include "rtos_web.hpp"
#include "rtos_trace.hpp"
#include "rp2350_hw.hpp"
#include "rp2350_usb_cdc.hpp"
#include "rp2350_dma.hpp"
#include "rp2350_flash.hpp"
#include "cyw43_radio.hpp"
#include "net_stack.hpp"
#include "ble_stack.hpp"

namespace {

constexpr uint32_t kTimerHz = 1'000'000u;

static rtos::Logger<8, 96> logger;
static rtos::Thread sup_thread, user_ok_thread, user_fault_thread, radio_thread;
static rtos::Stack<2048> sup_stack, radio_stack;
static rtos::UserStack<1024> user_ok_stack, user_fault_stack;
static rtos::ThreadInfo rows[5];
static volatile uint32_t user_io_writes{}, user_io_reads{};
static volatile uint8_t user_mailbox{};

static pico2w::Rp2350DmaChannel hw_dma;
static rtos::dma::Channel dma_ch;
alignas(32) static uint8_t dma_buf[64]{};

static pico2w::Rp2350FlashBackend flash_hw;
static pico2w::Cyw43Radio radio;
static pico2w::NetStack net;
static pico2w::BleStack ble;
static rtos::trace::TraceRing<64> trace_ring;

int console_sink(void*, const char* data, size_t len) {
    pico2w::console_write(data, len);
    return static_cast<int>(len);
}

// Isolated unprivileged user task executing strictly inside the 4 KiB .user_text RX page.
RTOS_USER_TEXT void user_worker(uint32_t) {
    for (uint32_t i = 0; i < 4u; ++i) {
        const uint32_t w_arg = 1u | ((0x41u + i) << 8);
        (void)rtos::user::file(rtos::UserIo::write, w_arg);
        (void)rtos::user::file(rtos::UserIo::read, 1u);
        (void)rtos::user::sleep_for(25u);
    }
    rtos::user::exit();
}

// Unprivileged fault probe: intentional read of kernel SRAM triggers MemManage quarantine.
RTOS_USER_TEXT void user_fault_probe(uint32_t) {
    volatile uint32_t* forbidden = reinterpret_cast<volatile uint32_t*>(0x40000000u);
    volatile uint32_t v = *forbidden;
    (void)v;
    rtos::user::exit();
}

void radio_worker(void*) {
    pico2w::usb_cdc().init();
    const bool wifi_ok = radio.init();
    if (wifi_ok) {
        (void)radio.led_set(true);
        (void)radio.start_ap("NexRT-Pico2W-Prot", "", 6u);
        pico2w::NetStack::Config cfg{};
        for (size_t i = 0; i < 6u; ++i) cfg.mac[i] = radio.mac_address()[i];
        cfg.ip = {192, 168, 4, 1};
        cfg.netmask = {255, 255, 255, 0};
        cfg.gateway = {192, 168, 4, 1};
        cfg.dhcp_server = true;
        (void)net.initialize(radio.net_mac(), cfg);
        pico2w::HciTransport hci{
            &radio,
            [](void* ctx, uint8_t* b, uint32_t m, uint32_t* o) {
                return static_cast<pico2w::Cyw43Radio*>(ctx)->bt_read(b, m, o);
            },
            [](void* ctx, uint8_t* b, uint32_t n) {
                return static_cast<pico2w::Cyw43Radio*>(ctx)->bt_write(b, n);
            }
        };
        (void)ble.initialize(hci, "NexRT-P2W-Prot",
                             [](void* ctx, bool on) { (void)static_cast<pico2w::Cyw43Radio*>(ctx)->led_set(on); },
                             nullptr, &radio);
    }
    for (;;) {
        pico2w::usb_cdc().poll();
        if (wifi_ok) {
            radio.poll();
            net.poll(pico2w::time_ms_32());
            ble.poll();
        }
        (void)rtos::sleep_for(5u);
    }
}

void supervisor(void*) {
    (void)logger.printf("\nNexRT pico2w-protected (RP2350 PMSAv8 MPU + User-Mode + Tickless)\n");
    (void)logger.drain(console_sink, nullptr, 96u);

    // Exercise RP2350 DMA channel 2 under MPU protection.
    const rtos::dma::Buffer buf{dma_buf, reinterpret_cast<uintptr_t>(dma_buf), sizeof(dma_buf), 32u};
    bool dma_ok = dma_ch.initialize(hw_dma.backend(2u), buf, rtos::dma::Direction::transmit);
    if (dma_ok) {
        rtos::dma::Ticket t{};
        dma_ok = (dma_ch.transmit(dma_buf, 16u, t) == rtos::dma::Status::ok);
        while (dma_ok && dma_ch.poll(t) == rtos::dma::Status::pending) {}
    }

    (void)rtos::sleep_for(250u); // Allow tickless idle + user tasks to execute.
    trace_ring.record(pico2w::time_us_64(), rtos::trace::ev_boot, 0u, user_io_writes);
    const auto fbe = flash_hw.backend();
    const bool flash_ok = (fbe.read_page != nullptr && fbe.program_page != nullptr && fbe.erase_block != nullptr);
    const auto info = rtos::snapshot(rows, 5u);
    bool fault_quarantined = false;
    for (size_t i = 0; i < info.written_threads; ++i) {
        if (rows[i].id == &user_fault_thread && rows[i].state == rtos::State::quarantined) {
            fault_quarantined = true;
        }
    }
    (void)logger.printf("PROT dma=%u flash=%u io_w=%lu io_r=%lu fault_q=%u tk=%lu\n",
                        static_cast<unsigned>(dma_ok),
                        static_cast<unsigned>(flash_ok),
                        static_cast<unsigned long>(user_io_writes),
                        static_cast<unsigned long>(user_io_reads),
                        static_cast<unsigned>(fault_quarantined),
                        static_cast<unsigned long>(info.ticks));
    for (;;) {
        (void)logger.drain(console_sink, nullptr, 96u);
        (void)rtos::sleep_for(1000u);
    }
}

} // namespace

namespace rtos {
uint32_t user_io_request(Thread&, UserIo op, uint32_t arg) {
    if (op == UserIo::write) {
        user_mailbox = static_cast<uint8_t>((arg >> 8) & 0xFFu);
        user_io_writes = user_io_writes + 1u;
        return 0u;
    }
    if (op == UserIo::read) {
        user_io_reads = user_io_reads + 1u;
        return 0x100u | user_mailbox;
    }
    return 0u;
}
} // namespace rtos

extern "C" int main() {
    if (!rtos::create(sup_thread, supervisor, nullptr, 4u, sup_stack, "sup")) return 1;
    if (!rtos::create(radio_thread, radio_worker, nullptr, 2u, radio_stack, "radio")) return 1;
    if (!rtos::create_user(user_ok_thread, user_worker, 0u, 3u, user_ok_stack, "u_ok")) return 1;
    if (!rtos::create_user(user_fault_thread, user_fault_probe, 0u, 3u, user_fault_stack, "u_flt")) return 1;
    rtos::start(kTimerHz, 1000u);
}
