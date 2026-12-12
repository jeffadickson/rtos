#pragma once
#include "rtos.hpp"

#if RTOS_USER_MODE
// All user entries and leaf helpers must fit the shared linker RX page.
// No kernel pointers cross the syscall boundary.
#define RTOS_USER_TEXT __attribute__((section(".user_text"),noinline,used))
namespace rtos {
using UserEntry = void (*)(uint32_t);
template<size_t Bytes> struct alignas(Bytes) UserStack {
    static_assert(Bytes >= 512 && Bytes <= 32768 && !(Bytes & (Bytes-1)));
    uint32_t words[Bytes/4]{};
};
/// Trusted boot registration. The argument is copied into the initial register frame.
bool create_user(Thread&, UserEntry, uint32_t argument, uint8_t priority,
                 void* stack, size_t bytes, const char* name = nullptr);
template<size_t N>
bool create_user(Thread& t, UserEntry e, uint32_t argument, uint8_t priority,
                 UserStack<N>& stack, const char* name = nullptr) {
    return create_user(t,e,argument,priority,stack.words,N,name);
}

#if RTOS_USER_IO
/// Boot-defined, nonblocking scalar I/O policy. Runs under the trap gate.
/// Select authority from the calling thread, never from its argument.
enum class UserIo : uint32_t { read=4, write, collect };
uint32_t user_io_request(Thread&, UserIo, uint32_t);
#endif

namespace user {
/// Scalar-only ABI. No dereference of user-supplied addresses in privileged code.
[[gnu::always_inline]] inline uint32_t call(uint32_t op, uint32_t value = 0) {
#if defined(__riscv)
    register uint32_t a asm("a0") = op, b asm("a1") = value;
    asm volatile("ecall" : "+r"(a) : "r"(b) : "memory");
#elif defined(__aarch64__)
    register uint64_t a asm("x0") = op, b asm("x1") = value;
    asm volatile("svc #0" : "+r"(a) : "r"(b) : "memory");
#elif defined(__arm__)
    register uint32_t a asm("r0") = op, b asm("r1") = value;
    asm volatile("svc 0" : "+r"(a) : "r"(b) : "memory");
#endif
    return a;
}
#if RTOS_USER_IO
/// One-byte record protocol. Argument bits 0..7 select file, 8..15 data.
/// Zero means accepted, one pending, UINT32_MAX rejected. Successful
/// collection returns 0x100 plus the byte (zero data for a write).
[[gnu::always_inline]] inline uint32_t file(UserIo op, uint32_t argument=0) {
    return call(static_cast<uint32_t>(op),argument);
}
#endif
[[gnu::always_inline]] inline void yield() { (void)call(0); }
[[gnu::always_inline]] inline Tick ticks() { return call(1); }
[[gnu::always_inline]] inline bool sleep_for(Tick delay) { return call(2, delay) == 0; }
[[noreturn,gnu::always_inline]] inline void exit() { (void)call(3); __builtin_unreachable(); }
}
}
#endif
