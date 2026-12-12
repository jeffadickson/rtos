#pragma once
#include "rtos.hpp"
namespace rtos::port {
extern "C" char image_base[], _user_start[];
// QEMU virt identity map, 4 KiB pages, 32-bit VA. CPU-private roots avoid
// sharing a writable user mapping across CPUs. Kernel and device pages deny EL0.
struct alignas(4096) Translation {
    uint64_t root[512], low[512], ram[512], leaves[5][512];
    uintptr_t exposed;
};
inline constinit Translation tables[2]{};
inline uintptr_t first_block() { return reinterpret_cast<uintptr_t>(image_base) & ~uintptr_t(0x1fffff); }
inline bool mapped_stack(uintptr_t p) {
    return p >= first_block() && p-first_block() <= sizeof(tables[0].leaves)/8*4096-8192;
}
constexpr uint64_t normal = (1ul<<10) | (3ul<<8) | (1ul<<54); // AF, inner shareable, UXN
inline uint64_t& page(Translation& t, uintptr_t p) {
    return t.leaves[(p-first_block())>>21][(p>>12)&511];
}
inline void install_translation() {
    auto& t = tables[cpu_id()];
    t.root[0] = reinterpret_cast<uintptr_t>(t.low) | 3;
    t.root[1] = reinterpret_cast<uintptr_t>(t.ram) | 3;
    for (unsigned i=0; i<512; ++i) {
        t.low[i] = (uintptr_t(i)<<21) | (3ul<<53) | (1ul<<10) | 5; // Device-nGnRnE
        t.ram[i] = (0x40000000ul+(uintptr_t(i)<<21)) | normal | 1;
    }
    for (unsigned i=0; i<5; ++i) {
        const auto p = first_block()+(i<<21);
        t.ram[(p>>21)&511] = reinterpret_cast<uintptr_t>(t.leaves[i]) | 3;
        for (unsigned j=0; j<512; ++j) t.leaves[i][j] = (p+(j<<12)) | normal | 3;
    }
    const auto text = reinterpret_cast<uintptr_t>(_user_start);
    if (text < first_block() || text-first_block() >= 5*0x200000 || (text&4095)) halt();
    page(t,text) = text | (1ul<<53) | (1ul<<10) | (3ul<<8) | (3ul<<6) | 3; // user RX, PXN
    const uint64_t tcr = 32 | (1ul<<23) | (3ul<<12) | (1ul<<10) | (1ul<<8);
    asm volatile("dsb sy\nmsr mair_el1,%0\nmsr tcr_el1,%1\nmsr ttbr0_el1,%2\nisb\n"
                 "tlbi vmalle1\ndsb sy\nisb" :: "r"(255ul),"r"(tcr),"r"(t.root) : "memory");
    uint64_t sctlr;
    asm volatile("mrs %0,sctlr_el1" : "=r"(sctlr));
    asm volatile("msr sctlr_el1,%0\nisb" :: "r"(sctlr | 0x1005ul) : "memory");
}
/// The lower-EL vector groups synchronous faults under cause 4. Publish
/// FAR only for instruction/data aborts with a valid address.
inline bool user_fault_address(uint32_t, uintptr_t& out) {
    uint64_t syndrome;
    asm volatile("mrs %0,esr_el1" : "=r"(syndrome) :: "memory");
    const unsigned ec=(syndrome>>26)&63u;
    if ((ec!=0x20 && ec!=0x24) || (syndrome & (1u<<10))) return false;
    asm volatile("mrs %0,far_el1" : "=r"(out) :: "memory");
    return true;
}
inline bool user_window(const Thread& thread) {
    auto& t = tables[cpu_id()];
    const uintptr_t next = thread.user ? thread.stack_begin+4096 : 0;
    if (t.exposed == next) return true;
    if (next && !mapped_stack(thread.stack_begin)) return false;
    // Break before make on this CPU. All other roots are independent.
    if (t.exposed) page(t,t.exposed) = 0;
    if (next) page(t,next) = 0;
    asm volatile("dsb ishst\ntlbi vmalle1\ndsb ish\nisb" ::: "memory");
    if (t.exposed) page(t,t.exposed) = t.exposed | normal | 3;
    if (next) page(t,next) = next | normal | (1ul<<53) | (1ul<<6) | 3;
    t.exposed = next;
    asm volatile("dsb ishst\nisb" ::: "memory");
    return true;
}
}
