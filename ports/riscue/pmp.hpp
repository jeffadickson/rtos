#pragma once
#include "rtos.hpp"
// RV32 standard PMP, 16 entries, no Smepmp policy, no paging. This port
// owns the entire bank from reset. Unsupported CSR access traps at boot.
namespace rtos::port {
inline bool pmp_address(unsigned index, uintptr_t base, size_t size) {
    if (size < 8 || (size & (size-1)) || (base & (size-1))) return false;
    const uint32_t address = (base >> 2) | ((size >> 3) - 1);
    uint32_t read;
    // CSRs have immediate indices, never memory-mapped dynamic addresses.
    switch (index) {
    case 0: asm volatile("csrw pmpaddr0, %1\ncsrr %0, pmpaddr0" : "=r"(read) : "r"(address) : "memory"); break;
    case 1: asm volatile("csrw pmpaddr1, %1\ncsrr %0, pmpaddr1" : "=r"(read) : "r"(address) : "memory"); break;
    case 2: asm volatile("csrw pmpaddr2, %1\ncsrr %0, pmpaddr2" : "=r"(read) : "r"(address) : "memory"); break;
    case 3: asm volatile("csrw pmpaddr3, %1\ncsrr %0, pmpaddr3" : "=r"(read) : "r"(address) : "memory"); break;
    case 4: asm volatile("csrw pmpaddr4, %1\ncsrr %0, pmpaddr4" : "=r"(read) : "r"(address) : "memory"); break;
    case 5: asm volatile("csrw pmpaddr5, %1\ncsrr %0, pmpaddr5" : "=r"(read) : "r"(address) : "memory"); break;
    case 6: asm volatile("csrw pmpaddr6, %1\ncsrr %0, pmpaddr6" : "=r"(read) : "r"(address) : "memory"); break;
    case 7: asm volatile("csrw pmpaddr7, %1\ncsrr %0, pmpaddr7" : "=r"(read) : "r"(address) : "memory"); break;
    case 8: asm volatile("csrw pmpaddr8, %1\ncsrr %0, pmpaddr8" : "=r"(read) : "r"(address) : "memory"); break;
    case 9: asm volatile("csrw pmpaddr9, %1\ncsrr %0, pmpaddr9" : "=r"(read) : "r"(address) : "memory"); break;
    case 10: asm volatile("csrw pmpaddr10, %1\ncsrr %0, pmpaddr10" : "=r"(read) : "r"(address) : "memory"); break;
    case 11: asm volatile("csrw pmpaddr11, %1\ncsrr %0, pmpaddr11" : "=r"(read) : "r"(address) : "memory"); break;
    case 12: asm volatile("csrw pmpaddr12, %1\ncsrr %0, pmpaddr12" : "=r"(read) : "r"(address) : "memory"); break;
    case 13: asm volatile("csrw pmpaddr13, %1\ncsrr %0, pmpaddr13" : "=r"(read) : "r"(address) : "memory"); break;
    case 14: asm volatile("csrw pmpaddr14, %1\ncsrr %0, pmpaddr14" : "=r"(read) : "r"(address) : "memory"); break;
    case 15: asm volatile("csrw pmpaddr15, %1\ncsrr %0, pmpaddr15" : "=r"(read) : "r"(address) : "memory"); break;
    default: return false;
    }
    return read == address;
}

inline bool pmp_config(unsigned word, uint32_t value) {
    uint32_t read;
    switch (word) {
    case 0: asm volatile("csrw pmpcfg0, %1\ncsrr %0, pmpcfg0" : "=r"(read) : "r"(value) : "memory"); break;
    case 1: asm volatile("csrw pmpcfg1, %1\ncsrr %0, pmpcfg1" : "=r"(read) : "r"(value) : "memory"); break;
    case 2: asm volatile("csrw pmpcfg2, %1\ncsrr %0, pmpcfg2" : "=r"(read) : "r"(value) : "memory"); break;
    case 3: asm volatile("csrw pmpcfg3, %1\ncsrr %0, pmpcfg3" : "=r"(read) : "r"(value) : "memory"); break;
    default: return false;
    }
    return read == value;
}

/// Program all addresses before making any irreversible lock writes.
/// Each 32-byte guard is NAPOT, locked, read-only and non-executable.
/// Lower-numbered guards override the larger U-mode stack window.
template<class Scheduler>
bool lock_guards(const Scheduler& registry, const Thread& idle, uintptr_t peer_idle=0) {
#if RTOS_USER_MODE
    // MPP is WARL. Never launch a user entry on an M-only implementation.
    uint32_t isa;
    asm volatile("csrr %0,misa" : "=r"(isa));
    if (!(isa & (1u << 20))) return false;
#endif
    const unsigned count = registry.count + 1 + (peer_idle ? 1u : 0u);
    if (count > (RTOS_USER_MODE ? 12u : 16u)) return false;
    uint32_t cfg[4]{};
    for (unsigned i=0; i<4; ++i) if (!pmp_config(i,0)) return false;
    for (unsigned i=0; i<count; ++i) {
        const auto base = i < registry.count ? registry.threads[i]->stack_begin :
                          i == registry.count ? idle.stack_begin : peer_idle;
        if (!pmp_address(i,base,32)) return false;
        cfg[i/4] |= 0x99u << ((i%4)*8);
    }
    for (unsigned i=0; i<4; ++i) if (!pmp_config(i,cfg[i])) return false;
    asm volatile("fence rw,rw" ::: "memory");
    return true;
}
#if RTOS_USER_MODE
extern "C" char _user_start[];
/// Only memory exceptions carry an address here. Some RV32 implementations
/// report zero for mtval, so treat zero conservatively as unavailable.
inline bool user_fault_address(uint32_t cause, uintptr_t& out) {
    if (cause!=0 && cause!=1 && cause!=4 && cause!=5 && cause!=6 && cause!=7)
        return false;
    uintptr_t value;
    asm volatile("csrr %0,mtval" : "=r"(value) :: "memory");
    if (!value) return false;
    out=value;
    return true;
}
inline bool user_window(const Thread& t) {
    // Revoke before changing the dynamic pair. Never rewrite a locked entry.
    if (!pmp_config(3,0)) return false;
    if (!t.user) return true;
    if (!pmp_address(12,reinterpret_cast<uintptr_t>(_user_start),4096) ||
        !pmp_address(13,t.stack_begin,t.stack_bytes) ||
        !pmp_config(3,0x1b1du)) return false;
    asm volatile("fence rw,rw" ::: "memory");
    return true;
}
#endif
}
