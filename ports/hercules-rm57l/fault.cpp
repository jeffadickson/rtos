/** @file
 * @brief Raw SCI1 fault dump with ESM error status for TI Hercules RM57L843.
 */
#include "rm57l_regs.hpp"

namespace {

void put_ch(char c) {
    while ((rm57l::reg32(rm57l::kSciFlr) & rm57l::kSciFlrTxRdy) == 0u) {}
    rm57l::reg32(rm57l::kSciTd) = static_cast<uint8_t>(c);
}

void put_str(const char* s) {
    while (*s) {
        if (*s == '\n') put_ch('\r');
        put_ch(*s++);
    }
}

void put_hex(uint32_t v) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    put_str("0x");
    for (int i = 28; i >= 0; i -= 4) put_ch(kHex[(v >> i) & 0xFu]);
}

} // namespace

extern "C" [[noreturn]] void rtos_rm57l_fault() {
    asm volatile("cpsid if" ::: "memory");
    put_str("\nHERCULES RM57L FAULT ESM sr1=");
    put_hex(rm57l::reg32(rm57l::kEsmSr1));
    put_str(" sr2=");
    put_hex(rm57l::reg32(rm57l::kEsmSr2));
    put_str(" sr3=");
    put_hex(rm57l::reg32(rm57l::kEsmSr3));
    put_str(" epsr=");
    put_hex(rm57l::reg32(rm57l::kEsmEpsr));
    put_str("\n");
    for (;;) asm volatile("wfi" ::: "memory");
}
