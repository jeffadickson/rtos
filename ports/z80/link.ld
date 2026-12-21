/* Single-hart Zilog Z80 flat 64 KiB RAM simulation linker script.
 * Code, constants, data, BSS, and boot stack all share 0x0000..0xFFF0 so every
 * symbol fits in 16-bit R_Z80_16 relocations with 16-byte stack-top alignment.
 */
ENTRY(_start)
PROVIDE(__boot_stack_bytes = 1024);
/* Under -ffreestanding Clang mangles C++ int main() as _Z4mainv (with _ prefix). */
PROVIDE(_main = __Z4mainv);

MEMORY {
  RAM (rwx) : ORIGIN = 0x0000, LENGTH = 0xFFF0
}

SECTIONS {
  .vectors 0x0000 : {
    KEEP(*(.vectors))
  } > RAM

  .text : {
    *(.text*)
    *(.rodata*)
  } > RAM

  .data : {
    _data_start = .;
    *(.data*)
    _data_end = .;
  } > RAM
  _data_load = LOADADDR(.data);

  .bss (NOLOAD) : {
    . = ALIGN(16);
    _bss_start = .;
    *(.bss*)
    *(COMMON)
    . = ALIGN(16);
    _bss_end = .;
  } > RAM

  .init_array : { KEEP(*(.init_array .init_array.* .ctors .ctors.*)) } > RAM
  .preinit_array : { KEEP(*(.preinit_array .preinit_array.*)) } > RAM
  .fini_array : { KEEP(*(.fini_array .fini_array.* .dtors .dtors.*)) } > RAM
  ASSERT(SIZEOF(.init_array) == 0, "Runtime C++ constructors are unsupported; use constant initialization")
  ASSERT(SIZEOF(.preinit_array) == 0, "Runtime preinitialization is unsupported")
  ASSERT(SIZEOF(.fini_array) == 0, "Runtime finalization is unsupported")

  _stack_top = ORIGIN(RAM) + LENGTH(RAM);
  _boot_stack_bottom = _stack_top - __boot_stack_bytes;
  ASSERT(__boot_stack_bytes >= 512 && __boot_stack_bytes <= LENGTH(RAM) && (__boot_stack_bytes % 16) == 0, "Invalid boot stack reserve")
  ASSERT(_bss_end <= _boot_stack_bottom, "Static RAM overlaps exception/boot stack")
  /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) }
}
