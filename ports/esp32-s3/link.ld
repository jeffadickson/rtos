/* ESP32-S3 (Xtensa LX7 dual-core) bare-metal linker script.
 * Places vectors and code in internal IRAM and data/rodata/BSS/stacks in DRAM
 * for deterministic zero-cache-miss ROM image boot at flash offset 0x0000.
 */
ENTRY(_start)
PROVIDE(__boot_stack_bytes = 4096);
PROVIDE(__boot_stack_total = 2 * __boot_stack_bytes);
/* Under -ffreestanding GCC mangles int main() as _Z4mainv per [basic.start.main]. */
PROVIDE(main = _Z4mainv);

MEMORY {
  IRAM (rx) : ORIGIN = 0x40374000, LENGTH = 176K
  DRAM (rw) : ORIGIN = 0x3FCB0000, LENGTH = 192K
}

SECTIONS {
  .vectors : ALIGN(1024) {
    _vec_base = .;
    KEEP(*(.vectors))
    . = ALIGN(16);
  } > IRAM

  .text : ALIGN(4) {
    *(.literal .literal.* .text .text.*)
    . = ALIGN(4);
  } > IRAM

  .rodata : ALIGN(4) {
    *(.rodata .rodata.* .gnu.linkonce.r.*)
    . = ALIGN(4);
  } > DRAM

  .data : ALIGN(4) {
    _data_start = .;
    *(.data .data.* .gnu.linkonce.d.*)
    . = ALIGN(4);
    _data_end = .;
  } > DRAM

  .bss (NOLOAD) : ALIGN(16) {
    _bss_start = .;
    *(.bss .bss.* COMMON)
    . = ALIGN(16);
    _bss_end = .;
  } > DRAM

  .init_array    : { KEEP(*(.init_array .init_array.* .ctors .ctors.*)) } > DRAM
  .preinit_array : { KEEP(*(.preinit_array .preinit_array.*)) } > DRAM
  .fini_array    : { KEEP(*(.fini_array .fini_array.* .dtors .dtors.*)) } > DRAM
  ASSERT(SIZEOF(.init_array) == 0,    "Runtime C++ constructors are unsupported; use constant initialization")
  ASSERT(SIZEOF(.preinit_array) == 0, "Runtime preinitialization is unsupported")
  ASSERT(SIZEOF(.fini_array) == 0,    "Runtime finalization is unsupported")

  _stack_top = ORIGIN(DRAM) + LENGTH(DRAM);
  _stack1_top = _stack_top - __boot_stack_bytes;
  _boot_stack_bottom = _stack_top - __boot_stack_total;
  ASSERT(__boot_stack_bytes >= 512 && __boot_stack_total <= LENGTH(DRAM) && (__boot_stack_bytes % 16) == 0, "Invalid boot stack reserve")
  ASSERT(_bss_end <= _boot_stack_bottom, "Static DRAM overlaps boot/exception stacks")
}
