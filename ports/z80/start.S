/* Single-hart Zilog Z80 reset and restart/interrupt vector table.
 * Vectors occupy fixed addresses 0x0000..0x0068 in .vectors.
 * Unused RST slots and NMI fail closed via _rtos_z80_fault.
 * RST 0x30 triggers synchronous yield/block; IM 1 (0x0038) handles timer/ext IRQs.
 */
.section .vectors,"ax",@progbits
.global _start
_start:
    di
    im 1
    jp .Lz80_boot
.org 0x08
    jp _rtos_z80_fault
.org 0x10
    jp _rtos_z80_fault
.org 0x18
    jp _rtos_z80_fault
.org 0x20
    jp _rtos_z80_fault
.org 0x28
    jp _rtos_z80_fault
.org 0x30
    jp rtos_z80_yield_trap
.org 0x38
    jp rtos_z80_irq_trap
.org 0x66
    jp _rtos_z80_fault

.section .text.start,"ax",@progbits
.Lz80_boot:
    ld sp, _stack_top
    /* Copy initialized .data from _data_load to [_data_start, _data_end) when LMA != VMA. */
    ld hl, _data_load
    ld de, _data_start
    or a
    sbc hl, de
    jr z, .Ldata_done
    ld hl, _data_end
    or a
    sbc hl, de
    ld b, h
    ld c, l
    ld a, b
    or c
    jr z, .Ldata_done
    ld hl, _data_load
    ldir
.Ldata_done:
    /* Clear aligned .bss [_bss_start, _bss_end), safely handling size 0 and 1. */
    ld hl, _bss_start
    ld de, _bss_end
    ld a, e
    sub l
    ld c, a
    ld a, d
    sbc a, h
    ld b, a
    or c
    jr z, .Lbss_done
    ld (hl), 0
    dec bc
    ld a, b
    or c
    jr z, .Lbss_done
    ld d, h
    ld e, l
    inc de
    ldir
.Lbss_done:
    call _main
    jp _rtos_z80_fault
