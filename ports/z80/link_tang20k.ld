/* Single-hart Zilog Z80 split ROM/RAM linker script for Sipeed Tang Nano 20K.
 * 48 KiB BSRAM ROM (0x0000..0xBFFF) holds vectors, code, rodata, and .data LMA.
 * 16 KiB BSRAM RAM (0xC000..0xFFF0) holds .data VMA, .bss, thread stacks, and boot stack.
 */
ENTRY(_start)
PROVIDE(__boot_stack_bytes = 1024);
/* Under -ffreestanding Clang mangles C++ int main() as _Z4mainv (with _ prefix). */
PROVIDE(_main = __Z4mainv);

MEMORY {
  ROM (rx)  : ORIGIN = 0x0000, LENGTH = 0xC000
  RAM (rwx) : ORIGIN = 0xC000, LENGTH = 0x3FF0
}

SECTIONS {
  .vectors 0x0000 : {
    KEEP(*(.vectors))
  } > ROM

  .text : {
    *(.text*)
    *(.rodata*)
  } > ROM

  .data : {
    _data_start = .;
    *(.data*)
    _data_end = .;
  } > RAM AT > ROM
  _data_load = LOADADDR(.data);

  .bss (NOLOAD) : {
    . = ALIGN(16);
    _bss_start = .;
    *(.bss*)
    *(COMMON)
    . = ALIGN(16);
    _bss_end = .;
  } > RAM

  .init_array : { KEEP(*(.init_array .init_array.* .ctors .ctors.*)) } > ROM
  .preinit_array : { KEEP(*(.preinit_array .preinit_array.*)) } > ROM
  .fini_array : { KEEP(*(.fini_array .fini_array.* .dtors .dtors.*)) } > ROM
  ASSERT(SIZEOF(.init_array) == 0, "Runtime C++ constructors are unsupported; use constant initialization")
  ASSERT(SIZEOF(.preinit_array) == 0, "Runtime preinitialization is unsupported")
  ASSERT(SIZEOF(.fini_array) == 0, "Runtime finalization is unsupported")

  _stack_top = ORIGIN(RAM) + LENGTH(RAM);
  _boot_stack_bottom = _stack_top - __boot_stack_bytes;
  ASSERT(__boot_stack_bytes >= 512 && __boot_stack_bytes <= LENGTH(RAM) && (__boot_stack_bytes % 16) == 0, "Invalid boot stack reserve")
  ASSERT(_bss_end <= _boot_stack_bottom, "Static RAM overlaps exception/boot stack")
  ASSERT(_data_load + (_data_end - _data_start) <= ORIGIN(ROM) + LENGTH(ROM), "Initialized data image overflows ROM")
  /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) }
}
