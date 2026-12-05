/*
 * cpu.S: ARM mode code of the firmware. ARMv5 Thumb has no mrs, msr or
 * coprocessor instructions, so everything touching the CPSR or CP15 lives
 * here. Thumb callers reach these with BLX (build.sh links with
 * --use-blx, so ld turns BL between ARM and Thumb into BLX, no veneers).
 *
 * Exception handlers at the PROG addresses the stage 1 vector table
 * branches to (ARM "b" instructions, so these must be ARM code):
 *   0x800004 b 0x26EF34  undefined instruction
 *   0x80000C b 0x26EE24  prefetch abort
 *   0x800010 b 0x26EE5C  data abort
 * (disassembly of boot0.bin at 0x800000..0x80001C). The vendor handlers
 * at these addresses are ARM too (exc_undefined_handler 0x26EF34,
 * exc_prefetch_abort 0x26EE24, exc_data_abort 0x26EE5C).
 *
 * The handlers send what is still in the log ring (log_flush, log.c), then
 * print the exception kind, the raw lr, the SPSR and the CP15
 * fault address and status with stage 1 boot_print, then stop; the running
 * watchdog then resets the unit. lr is the faulting instruction + 4 (ARM)
 * or + 2 (Thumb) for undefined, + 4 for prefetch abort, + 8 for data
 * abort. Stage 1 sets no undefined mode stack (kern_stack_init 0x801408
 * sets FIQ, IRQ, ABT, SVC only), so the report switches to its own stack.
 * Exception: a data abort while probe_read32 or probe_read16 is armed is
 * skipped (the probe reports the fault instead), see irq_probe_vectors.
 *
 * IRQ entry: irq_entry is the target of the redirect written by
 * irq_install (irq.c); it runs on the stage 1 IRQ stack (top 0x820000).
 */
	.syntax unified
	.arm

	.macro FUNC name
	.section .text.\name,"ax",%progbits
	.global \name
	.type \name, %function
	.balign 4
\name:
	.endm

	.macro ENDF name
	.size \name, . - \name
	.endm

	.equ PSR_I, 0x80
	.equ PSR_F, 0x40

/* uint32_t crit_enter(void): CPSR I set, previous CPSR returned. The
 * outermost section (I was clear) starts the IRQ off clock of diag.c;
 * a nested one or one in IRQ mode returns at once. */
FUNC crit_enter
	mrs	r0, cpsr
	orr	r1, r0, #PSR_I
	msr	cpsr_c, r1
	tst	r0, #PSR_I
	bxne	lr
	push	{r0, lr}
	bl	diag_crit_begin
	pop	{r0, pc}
ENDF crit_enter

/* void crit_exit(uint32_t saved): put back only the saved I bit, so a
 * nested section leaves IRQs masked for its enclosing one. Leaving the
 * outermost section (saved I clear) first stops the clock of diag.c,
 * with the caller's address for the report. */
FUNC crit_exit
	tst	r0, #PSR_I
	bne	1f
	push	{r0, lr}
	mov	r0, lr
	bl	diag_crit_end
	pop	{r0, lr}
1:	mrs	r1, cpsr
	bic	r1, r1, #PSR_I
	and	r0, r0, #PSR_I
	orr	r1, r1, r0
	msr	cpsr_c, r1
	bx	lr
ENDF crit_exit

FUNC cpu_irq_enable
	mrs	r0, cpsr
	bic	r0, r0, #PSR_I
	msr	cpsr_c, r0
	bx	lr
ENDF cpu_irq_enable

FUNC cpu_fiq_disable
	mrs	r0, cpsr
	orr	r0, r0, #PSR_F
	msr	cpsr_c, r0
	bx	lr
ENDF cpu_fiq_disable

FUNC cpu_get_cpsr
	mrs	r0, cpsr
	bx	lr
ENDF cpu_get_cpsr

FUNC cpu_get_sp
	mov	r0, sp
	bx	lr
ENDF cpu_get_sp

FUNC cpu_get_sctlr
	mrc	p15, 0, r0, c1, c0, 0
	bx	lr
ENDF cpu_get_sctlr

/* Idle like the vendor main loop: it calls hw_cpu_wfi 0x800C80
 * (mcr p15, 0, r0, c7, c0, 4) through thunk 0x26F2A8 at 0x28EBC8 when its
 * queues are empty. The write buffer is drained first (ARM926 c7, c10, 4).
 * The main loop calls this with CPSR I set; the core wakes on a pending
 * IRQ and the IRQ is taken once the caller restores I. The sleep is not
 * IRQ latency (the IRQ ends it), so the IRQ off clock restarts after it. */
FUNC cpu_wfi
	mov	r0, #0
	mcr	p15, 0, r0, c7, c10, 4
	mcr	p15, 0, r0, c7, c0, 4
	push	{r4, lr}
	bl	diag_crit_begin
	pop	{r4, pc}
ENDF cpu_wfi

/* After writing instructions into RAM: test, clean and invalidate the
 * whole D cache (loop as stage 1 0x800CE8), drain the write buffer,
 * invalidate the whole I cache (as stage 1 0x800CE0). Clean before
 * invalidate, so no dirty line is lost whatever the page attributes. */
FUNC cpu_code_patched
1:	mrc	p15, 0, APSR_nzcv, c7, c14, 3
	bne	1b
	mov	r0, #0
	mcr	p15, 0, r0, c7, c10, 4
	mcr	p15, 0, r0, c7, c5, 0
	bx	lr
ENDF cpu_code_patched

/* Drain the write buffer (c7, c10, 4) so a DMA that reads RAM sees every
 * store before it: the RAM above 0x803000 is cached write through
 * (boot_mmu_setup 0x804168, flags 0xFFA), so no line is ever dirty. */
FUNC cpu_drain_wb
	mov	r0, #0
	mcr	p15, 0, r0, c7, c10, 4
	bx	lr
ENDF cpu_drain_wb

/* uint32_t probe_read32(uint32_t addr, uint32_t *val) */
FUNC probe_read32
	ldr	r2, =probe_state
	mov	r3, #1
	str	r3, [r2]		@ armed
	ldr	r3, [r0]		@ may abort: exc_data_abort sets 2 and skips
	ldr	r12, [r2]
	cmp	r12, #1
	streq	r3, [r1]
	moveq	r0, #1
	movne	r0, #0
	mov	r12, #0
	str	r12, [r2]		@ disarmed
	bx	lr
	.ltorg
ENDF probe_read32

/* uint32_t probe_read16(uint32_t addr, uint32_t *val): as probe_read32 for
 * one halfword, stored zero extended. The abort handler skips exactly one
 * instruction (the ldrh), so it needs no change. */
FUNC probe_read16
	ldr	r2, =probe_state
	mov	r3, #1
	str	r3, [r2]		@ armed
	ldrh	r3, [r0]		@ may abort: exc_data_abort sets 2 and skips
	ldr	r12, [r2]
	cmp	r12, #1
	streq	r3, [r1]
	moveq	r0, #1
	movne	r0, #0
	mov	r12, #0
	str	r12, [r2]		@ disarmed
	bx	lr
	.ltorg
ENDF probe_read16

/* void upd_cpu_irq_off(void): CPSR I and F set. In .ramcode (copied to RAM
 * by platform_early_init) because the updater calls it while the flash
 * window is paused (updater.c). */
	.section .ramcode,"ax",%progbits
	.global upd_cpu_irq_off
	.type upd_cpu_irq_off, %function
	.balign 4
upd_cpu_irq_off:
	mrs	r0, cpsr
	orr	r0, r0, #(PSR_I | PSR_F)
	msr	cpsr_c, r0
	bx	lr
	.size upd_cpu_irq_off, . - upd_cpu_irq_off

/* IRQ entry. lr_irq = interrupted instruction + 4. Saves the caller saved
 * registers (AAPCS: irq_dispatch keeps r4..r11), 6 words, so sp stays 8
 * byte aligned (IRQ sp is 0x820000 on entry, no nesting). The return
 * restores CPSR from SPSR_irq. */
FUNC irq_entry
	sub	lr, lr, #4
	push	{r0-r3, r12, lr}
	bl	irq_dispatch
	ldmfd	sp!, {r0-r3, r12, pc}^
ENDF irq_entry

	.section .fixed_0026ee24,"ax",%progbits
	.global exc_prefetch_abort
	.type exc_prefetch_abort, %function
exc_prefetch_abort:
	ldr	r0, =msg_pabt
	b	exc_report
	.ltorg
	.size exc_prefetch_abort, . - exc_prefetch_abort

	.section .fixed_0026ee5c,"ax",%progbits
	.global exc_data_abort
	.type exc_data_abort, %function
exc_data_abort:
	push	{r0, r1}		@ ABT stack, top 0x81EE00 (stage 1)
	ldr	r0, =probe_state
	ldr	r1, [r0]
	cmp	r1, #1
	moveq	r1, #2
	streq	r1, [r0]
	popeq	{r0, r1}
	subseq	pc, lr, #4		@ resume after the probed load
	pop	{r0, r1}
	ldr	r0, =msg_dabt
	b	exc_report
	.ltorg
	.size exc_data_abort, . - exc_data_abort

	.section .fixed_0026ef34,"ax",%progbits
	.global exc_undefined
	.type exc_undefined, %function
exc_undefined:
	ldr	r0, =msg_undef
	b	exc_report
	.ltorg
	.size exc_undefined, . - exc_undefined

	.section .text.exc_report,"ax",%progbits
	.type exc_report, %function
exc_report:
	mov	r4, lr
	mrs	r5, spsr
	mrc	p15, 0, r6, c6, c0, 0	@ fault address
	mrc	p15, 0, r7, c5, c0, 0	@ fault status
	ldr	sp, =exc_stack_top
	mov	r8, r0			@ the kind message
	bl	log_flush		@ lines still in the log ring (log.c) first
	mov	r0, r8
	mov	r1, r4
	mov	r2, #1
	ldr	r3, =0x0080010D		@ S1_BOOT_PRINT (stage1.h)
	blx	r3
	ldr	r0, =msg_spsr
	mov	r1, r5
	mov	r2, #1
	ldr	r3, =0x0080010D
	blx	r3
	ldr	r0, =msg_far
	mov	r1, r6
	mov	r2, #1
	ldr	r3, =0x0080010D
	blx	r3
	ldr	r0, =msg_fsr
	mov	r1, r7
	mov	r2, #1
	ldr	r3, =0x0080010D
	blx	r3
	ldr	r0, =msg_halt
	mov	r1, #0
	mov	r2, #1
	ldr	r3, =0x0080010D
	blx	r3
1:	b	1b
	.ltorg
	.size exc_report, . - exc_report

	.section .rodata.exc_msgs,"a",%progbits
msg_undef:
	.asciz "tb: EXC undefined instruction, lr="
msg_pabt:
	.asciz "tb: EXC prefetch abort, lr="
msg_dabt:
	.asciz "tb: EXC data abort, lr="
msg_spsr:
	.asciz "tb: EXC spsr="
msg_far:
	.asciz "tb: EXC far (aborts only)="
msg_fsr:
	.asciz "tb: EXC fsr (aborts only)="
msg_halt:
	.asciz "tb: EXC halted, the watchdog resets the unit"

	.section .bss.exc_stack,"aw",%nobits
	.balign 8
exc_stack:
	.space 512
exc_stack_top:

	.section .bss.probe_state,"aw",%nobits
	.balign 4
probe_state:
	.space 4
