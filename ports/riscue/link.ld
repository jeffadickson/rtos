OUTPUT_ARCH(riscv)
ENTRY(_start)
/* Direct linker users retain the conservative default. CMake supplies --defsym. */
PROVIDE(__boot_stack_bytes = 4096);
/* Under -ffreestanding Clang mangles int main() as _Z4mainv per [basic.start.main]. */
PROVIDE(main = _Z4mainv);
MEMORY { RAM (rwx) : ORIGIN = DEFINED(__virt_ram) ? 0x80000000 : 0, LENGTH = DEFINED(__virt_ram) ? 0x40000 : 0x7f00 }
SECTIONS {
 .text : { KEEP(*(.text.start)) *(.text*) } > RAM
 /* Empty in privileged-only images. Isolate the entire RX page from kernel text. */
 .user_text : {
   _user_start = .;
   KEEP(*(.user_first))
   KEEP(*(.user_text .user_text.*))
   _user_end = .;
   . = _user_end == _user_start ? . : ALIGN(4096);
 } > RAM
 ASSERT(_user_end - _user_start <= 4096, "User text exceeds one page")
 .rodata : { *(.rodata*) } > RAM
 .data : { . = ALIGN(16); PROVIDE(__global_pointer$ = . + 0x800); *(.data*) *(.sdata*) } > RAM
 .init_array : { KEEP(*(.init_array .init_array.* .ctors .ctors.*)) } > RAM
 .preinit_array : { KEEP(*(.preinit_array .preinit_array.*)) } > RAM
 .fini_array : { KEEP(*(.fini_array .fini_array.* .dtors .dtors.*)) } > RAM
 ASSERT(SIZEOF(.init_array) == 0, "Runtime C++ constructors are unsupported; use constant initialization")
 ASSERT(SIZEOF(.preinit_array) == 0, "Runtime preinitialization is unsupported")
 ASSERT(SIZEOF(.fini_array) == 0, "Runtime finalization is unsupported")
 .bss (NOLOAD) : { . = ALIGN(16); _bss_start = .; *(.bss*) *(.sbss*) *(COMMON) . = ALIGN(16); _bss_end = .; } > RAM
 _stack_top = ORIGIN(RAM) + LENGTH(RAM);
 _boot_stack_bottom = _stack_top - __boot_stack_bytes;
 ASSERT(__boot_stack_bytes >= 512 && __boot_stack_bytes <= LENGTH(RAM) && (__boot_stack_bytes % 16) == 0, "Invalid boot stack reserve")
 ASSERT(_bss_end <= _boot_stack_bottom, "Insufficient boot stack reserve")
 /DISCARD/ : { *(.eh_frame*) *(.comment*) }
}
