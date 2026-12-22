/** @file
 * @brief Host test verifying TraceXBuffer (.trx) binary ABI, circular wrap, and TraceRing import.
 */
#include "rtos_tracex.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

int main(int argc, char** argv) {
    using namespace rtos::trace;
    static_assert(sizeof(TraceXHeader) == 48u);
    static_assert(sizeof(TraceXObjectEntry) == 48u);
    static_assert(sizeof(TraceXEventEntry) == 32u);

    TraceXBuffer<4, 8> buf;
    buf.init(0x20000000u, 0xFFFFFFFFu);
    assert(buf.initialized());
    assert(buf.register_thread(0x30000100u, "ctrl", 200u, 0x40000000u, 2048u));
    assert(buf.register_thread(0x30000200u, "net", 150u, 0x40001000u, 4096u));
    assert(buf.register_object(tx_obj_mutex, 0x50000000u, "bus_mtx", 1u, 0u));

    // Emit 12 events into 8-slot circular buffer to verify wrap behavior.
    buf.set_current_thread(0x30000100u, nexrt_to_tx_priority(200u), nexrt_to_tx_priority(220u));
    for (uint32_t i = 0; i < 12u; ++i) {
        if (i == 5u) buf.on_kernel_event(1000u + i * 10u, ev_irq_enter, 0u, 14u);
        else if (i == 6u) buf.on_kernel_event(1000u + i * 10u, ev_irq_exit, 0u, 14u);
        else if (i == 7u) buf.on_kernel_event(1000u + i * 10u, ev_preempt_threshold, 0u, (0u << 16) | (200u << 8) | 220u);
        else buf.on_kernel_event(1000u + i * 10u, ev_dispatch, 0u, i & 1u);
    }
    assert(buf.total_recorded() == 12u);

    // Check header sentinels and wrapped current pointer (12 % 8 = 4).
    const uint8_t* raw = buf.data();
    uint32_t id = 0, r2 = 0, r3 = 0, r4 = 0, cur = 0, start = 0;
    std::memcpy(&id, raw + 0, 4);
    std::memcpy(&start, raw + 24, 4);
    std::memcpy(&cur, raw + 32, 4);
    std::memcpy(&r2, raw + 36, 4);
    std::memcpy(&r3, raw + 40, 4);
    std::memcpy(&r4, raw + 44, 4);
    assert(id == kTraceXMagic);
    assert(r2 == kTraceXReserved2 && r3 == kTraceXReserved3 && r4 == kTraceXReserved4);
    assert(cur == start + 4u * 32u);

    // Test import from TraceRing.
    TraceRing<8> ring;
    ring.record(100u, ev_boot, 0u, 0u);
    ring.record(200u, ev_dispatch, 0u, 0u);
    ring.record(300u, ev_sleep, 0u, 5u);
    rtos::ThreadInfo threads[1]{};
    threads[0].name = "worker";
    threads[0].priority = 180u;
    threads[0].stack_bytes = 1024u;
    TraceXBuffer<4, 8> imported;
    imported.import_ring(ring, threads, 1u);
    assert(imported.total_recorded() == 3u);

    if (argc == 2 && argv[1] && argv[1][0] != '\0') {
        FILE* f = std::fopen(argv[1], "wb");
        assert(f != nullptr);
        const size_t wrote = std::fwrite(buf.data(), 1u, buf.size_bytes(), f);
        std::fclose(f);
        assert(wrote == buf.size_bytes());
    }
    return 0;
}
