/* Single-hart Zilog Z80 full context switch and interrupt/IO primitives.
 *
 * Saved-frame ABI: 24 bytes (12 x 16-bit words) pushed on the interrupted stack:
 *   +0  : saved_iff (0 = DI, 1 = EI)
 *   +2  : HL'
 *   +4  : DE'
 *   +6  : BC'
 *   +8  : AF'
 *   +10 : IY
 *   +12 : IX
 *   +14 : HL
 *   +16 : DE
 *   +18 : BC
 *   +20 : AF
 *   +22 : PC (pushed by RST 0x30 or IM 1 interrupt acknowledge)
 *
 * Verified LLVM-Z80 __sdcccall(1) ABI:
 *   uint32_t* rtos_trap(uint32_t* frame, uint32_t cause)
 *     - frame -> HL
 *     - cause -> 4 bytes little-endian on stack (high word pushed first, low word second)
 *     - return -> DE (callee cleans up the 4-byte stack argument)
 *   uint8_t rtos_z80_mask_interrupts(void)     -> returns in A
 *   void    rtos_z80_restore_interrupts(uint8_t)-> arg in A
 *   uint8_t rtos_z80_read_iff(void)            -> returns in A
 *   uint8_t rtos_z80_in(uint8_t port)          -> arg in A, returns in A
 *   void    rtos_z80_out(uint8_t port, uint8_t value) -> port in A, value in L
 *
 * Requires CMOS Z80 LD A,I behavior (no NMOS interrupt-during-LD-A,I P/V erratum).
 */
.section .text.z80_context,"ax",@progbits
.global rtos_z80_yield_trap
.global rtos_z80_irq_trap
.global _rtos_z80_mask_interrupts
.global _rtos_z80_restore_interrupts
.global _rtos_z80_read_iff
.global _rtos_z80_in
.global _rtos_z80_out

rtos_z80_yield_trap:
    push af
    push bc
    push de
    push hl
    push ix
    push iy
    ex af, af'
    exx
    push af
    push bc
    push de
    push hl
    exx
    ex af, af'
    ld hl, 0                  /* reschedule() masked interrupts prior to RST 0x30. */
    push hl                   /* +0: saved_iff = 0 */
    ld hl, 0
    add hl, sp                /* arg0 (HL) = frame pointer */
    ld sp, _stack_top         /* Switch to dedicated boot/trap stack. */
    ld bc, 0
    push bc                   /* cause[31:16] = 0 */
    ld c, 11                  /* cause[15:0]  = 11 (yield/block) */
    push bc
    call _rtos_trap           /* Returns next frame in DE; callee pops cause. */
    jr rtos_z80_restore

rtos_z80_irq_trap:
    push af
    push bc
    push de
    push hl
    push ix
    push iy
    ex af, af'
    exx
    push af
    push bc
    push de
    push hl
    exx
    ex af, af'
    ld hl, 1                  /* IM 1 entry implies interrupts were enabled (IFF=1). */
    push hl                   /* +0: saved_iff = 1 */
    ld hl, 0
    add hl, sp                /* arg0 (HL) = frame pointer */
    ld sp, _stack_top         /* Switch to dedicated boot/trap stack. */
    ld bc, 0
    push bc                   /* cause[31:16] = 0 */
    in a, (0x10)              /* Read virtual board IRQ_CAUSE port (15=tick, 16=ext). */
    ld c, a
    push bc                   /* cause[15:0] = IRQ_CAUSE */
    call _rtos_trap           /* Returns next frame in DE; callee pops cause. */

rtos_z80_restore:
    ex de, hl                 /* HL = selected thread's saved frame */
    ld sp, hl
    pop bc                    /* +0: saved_iff in C */
    ld a, c
    or a
    jr nz, .Lrestore_ei
    pop hl                    /* +2: HL' */
    pop de                    /* +4: DE' */
    pop bc                    /* +6: BC' */
    pop af                    /* +8: AF' */
    exx
    ex af, af'
    pop iy                    /* +10: IY */
    pop ix                    /* +12: IX */
    pop hl                    /* +14: HL */
    pop de                    /* +16: DE */
    pop bc                    /* +18: BC */
    pop af                    /* +20: AF */
    reti                      /* +22: PC; IFF1 remains 0 */
.Lrestore_ei:
    pop hl                    /* +2: HL' */
    pop de                    /* +4: DE' */
    pop bc                    /* +6: BC' */
    pop af                    /* +8: AF' */
    exx
    ex af, af'
    pop iy                    /* +10: IY */
    pop ix                    /* +12: IX */
    pop hl                    /* +14: HL */
    pop de                    /* +16: DE */
    pop bc                    /* +18: BC */
    pop af                    /* +20: AF */
    ei                        /* Deferred by 1 instruction: RETI finishes first. */
    reti                      /* +22: PC; interrupts live at resumed PC */

_rtos_z80_mask_interrupts:
    ld a, i                   /* P/V = IFF2 (CMOS Z80 contract) */
    di
    ld a, 0                   /* Preserves flags */
    ret po                    /* Was disabled -> return 0 */
    inc a                     /* Was enabled  -> return 1 */
    ret

_rtos_z80_restore_interrupts:
    or a
    ret z
    ei
    ret

_rtos_z80_read_iff:
    ld a, i                   /* P/V = IFF2 */
    ld a, 0                   /* Preserves flags */
    ret po
    inc a
    ret

_rtos_z80_in:
    ld c, a
    in a, (c)
    ret

_rtos_z80_out:
    ld c, a
    out (c), l
    ret
