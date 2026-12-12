ENTRY(_start)
SECTIONS {
  . = image_base;
  .text : { KEEP(*(.text.boot)) *(.text .text.*) }
  .rodata : { *(.rodata .rodata.*) }
  .data : { *(.data .data.* .sdata .sdata.*) }
  .preinit_array : { KEEP(*(.preinit_array*)) }
  ASSERT(SIZEOF(.preinit_array) == 0, "dynamic preinitialization")
  .init_array : { KEEP(*(.init_array* .ctors*)) }
  .fini_array : { KEEP(*(.fini_array* .dtors*)) }
  ASSERT(SIZEOF(.init_array) == 0 && SIZEOF(.fini_array) == 0, "dynamic lifetime")
  .bss (NOLOAD) : ALIGN(16) {
    _bss_start = .;
    *(.bss .bss.* .sbss .sbss.* COMMON)
    . = ALIGN(16);
    _bss_end = .;
    /* Two 8 KiB trap stacks and two independent 8 KiB bootstrap stacks. */
    . += 16384;
    _stack_top = .;
    . += 16384;
    _boot_top = .;
  }
  ASSERT(_boot_top <= image_base + 0x800000, "partition overflow")
  .mailbox mail_base (NOLOAD) : {
    _mail_begin = .;
    KEEP(*(.mailbox))
    . = ALIGN(32);
    _mail_end = .;
  }
  ASSERT(SIZEOF(.mailbox) <= 4096, "mailbox overflow")
}
