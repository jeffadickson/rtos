/* Validation-only register and shadow-register preservation probes for Z80.
 * Garbage-collected from normal builds when unreferenced.
 * Positive return = 1; negative injection probes must return 0.
 */
.section .text.z80_canaries,"ax",@progbits
.global _rtos_z80_callee_canary
.global _rtos_z80_irq_canary
.global _rtos_z80_irq_live_begin
.global _rtos_z80_irq_live_end

/* uint8_t rtos_z80_callee_canary(uint8_t inject)
 * Sets IX = 0x5A3C (the LLVM-Z80 callee-saved register), sleeps across ticks,
 * optionally injects a 1-bit mismatch when inject != 0, and checks IX.
 */
_rtos_z80_callee_canary:
    push ix
    push af                   /* Save inject flag across park call */
    ld ix, 0x5A3C
    call _rtos_z80_canary_park
    pop af                    /* A = inject */
    or a
    jr z, .Lcallee_check
    push ix
    pop hl
    ld a, l
    xor 1
    ld l, a
    push hl
    pop ix
.Lcallee_check:
    push ix
    pop hl
    ld a, h
    cp 0x5A
    jr nz, .Lcallee_fail
    ld a, l
    cp 0x3C
    jr nz, .Lcallee_fail
    ld a, 1
    pop ix
    ret
.Lcallee_fail:
    xor a
    pop ix
    ret

/* uint8_t rtos_z80_irq_canary(uint8_t inject)
 * Holds distinctive values in A, F (S=1,Z=0,P=0,C=1), B, C, D, E, H, L,
 * IX, IY, AND shadow registers AF', BC', DE', HL' across real timer IRQs inside
 * the [_rtos_z80_irq_live_begin, _rtos_z80_irq_live_end) witness window.
 * inject=0: positive test; 1: corrupt D; 2: corrupt F; 3: corrupt HL'.
 */
_rtos_z80_irq_canary:
    push ix
    push iy
    ld (canary_inject), a
    ld bc, 2500
    ld (canary_loops), bc
.Lirq_loop:
    /* Load shadow registers first so main flags/regs are set last. */
    ld hl, 0xA142
    push hl
    pop af                    /* A'=0xA1, F'=0x42 */
    ld bc, 0xB1C2
    ld de, 0xD1E2
    ld hl, 0x7182
    ex af, af'
    exx
    /* Load main index and general registers. */
    ld ix, 0x2468
    ld iy, 0x1357
    ld bc, 0x1122
    ld de, 0x3344
    ld hl, 0x5566
    ld a, (canary_inject)
    cp 1
    jr nz, .Lno_inj_d
    ld d, 0x32                /* Negative probe 1: corrupt D */
.Lno_inj_d:
    cp 3
    jr nz, .Lno_inj_sh
    exx
    ld hl, 0x7183             /* Negative probe 3: corrupt HL' */
    exx
.Lno_inj_sh:
    cp 2
    jr z, .Linj_flags
    /* Set deterministic flags: xor a (Z=1,N=0,P=1,C=0), sub 1 -> A=0xFF, S=1,Z=0,N=1,C=1 */
    xor a
    sub 1
    jr .Lflags_ready
.Linj_flags:
    xor a
    add a, 1                  /* Negative probe 2: A=1, S=0,Z=0,N=0,C=0 */
.Lflags_ready:
    ld a, 0x99                /* LD r,n preserves F! */
_rtos_z80_irq_live_begin:
    .rept 128
    nop
    .endr
_rtos_z80_irq_live_end:
    /* Snapshot AF immediately before anything modifies flags or A. */
    push af
    ld (canary_hl), hl
    ld (canary_de), de
    ld (canary_bc), bc
    ld (canary_ix), ix
    ld (canary_iy), iy
    pop hl                    /* H=A, L=F */
    ld (canary_af), hl
    /* Snapshot shadow bank. */
    ex af, af'
    exx
    push af
    ld (canary_hlp), hl
    ld (canary_dep), de
    ld (canary_bcp), bc
    pop hl
    ld (canary_afp), hl
    exx
    ex af, af'

    /* Verify main registers (A=0x99; check S=1,Z=0,N=1,C=1 masked by 0xC3). */
    ld a, (canary_af + 1)
    cp 0x99
    jr nz, .Lirq_fail
    ld a, (canary_af)
    and 0xC3                  /* S(0x80)|Z(0x40)|N(0x02)|C(0x01) */
    cp 0x83
    jr nz, .Lirq_fail
    ld hl, (canary_bc)
    ld a, h
    cp 0x11
    jr nz, .Lirq_fail
    ld a, l
    cp 0x22
    jr nz, .Lirq_fail
    ld hl, (canary_de)
    ld a, h
    cp 0x33
    jr nz, .Lirq_fail
    ld a, l
    cp 0x44
    jr nz, .Lirq_fail
    ld hl, (canary_hl)
    ld a, h
    cp 0x55
    jr nz, .Lirq_fail
    ld a, l
    cp 0x66
    jr nz, .Lirq_fail
    ld hl, (canary_ix)
    ld a, h
    cp 0x24
    jr nz, .Lirq_fail
    ld a, l
    cp 0x68
    jr nz, .Lirq_fail
    ld hl, (canary_iy)
    ld a, h
    cp 0x13
    jr nz, .Lirq_fail
    ld a, l
    cp 0x57
    jr nz, .Lirq_fail
    /* Verify shadow bank (skip undocumented F' bits 3/5). */
    ld a, (canary_afp + 1)
    cp 0xA1
    jr nz, .Lirq_fail
    ld a, (canary_afp)
    and 0xD7
    cp 0x42                   /* 0x42 & 0xD7 == 0x42 */
    jr nz, .Lirq_fail
    ld hl, (canary_bcp)
    ld a, h
    cp 0xB1
    jr nz, .Lirq_fail
    ld a, l
    cp 0xC2
    jr nz, .Lirq_fail
    ld hl, (canary_dep)
    ld a, h
    cp 0xD1
    jr nz, .Lirq_fail
    ld a, l
    cp 0xE2
    jr nz, .Lirq_fail
    ld hl, (canary_hlp)
    ld a, h
    cp 0x71
    jr nz, .Lirq_fail
    ld a, l
    cp 0x82
    jr nz, .Lirq_fail

    ld hl, (canary_loops)
    dec hl
    ld (canary_loops), hl
    ld a, h
    or l
    jp nz, .Lirq_loop
    ld a, 1
    pop iy
    pop ix
    ret
.Lirq_fail:
    xor a
    pop iy
    pop ix
    ret

.section .bss.z80_canaries,"aw",@nobits
canary_inject: .space 1
canary_loops:  .space 2
canary_af:     .space 2
canary_bc:     .space 2
canary_de:     .space 2
canary_hl:     .space 2
canary_ix:     .space 2
canary_iy:     .space 2
canary_afp:    .space 2
canary_bcp:    .space 2
canary_dep:    .space 2
canary_hlp:    .space 2
