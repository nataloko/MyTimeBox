/*
 * irq.c: the firmware owns the IRQ: redirect, dispatch, line control.
 *
 * Why: the stage 1 IRQ handler 0x800AF4 calls fixed thunks into the vendor
 * PROG (0x800D0C..0x800DD8), runs the vendor soft timers and the display
 * TX pump from timer B (0x8020B0 -> 0x80134C) and switches to vendor micro
 * tasks on exit (0x800BAC..0x800C38 -> 0x801608 / 0x801624). None of that
 * fits this firmware, so IRQ entry is redirected to irq_entry (cpu.S).
 *
 * Where (stage1.h has the disassembly): the IRQ vector word 0x800018
 * (b 0x800AF4) and, as a second line, the first two words of 0x800AF4.
 * How the boot ROM forwards the CPU vector at 0x18 to 0x800018 is not
 * known (01-boot.md open question 1; irq_probe_vectors logs the words at
 * 0x0..0x1C). The stage 1 vectors use relative branches that are only
 * right when executed at 0x8000xx, and nothing else references 0x800018
 * or 0x800AF4 (literal scan), so the ROM must execute the word at
 * 0x800018. Both patches are absolute loads of pc, not branches:
 *   0x800014 = &irq_entry          (reserved vector slot, unused on ARMv5)
 *   0x800018 = e51ff00c            ldr pc, [pc, #-12]  -> [0x800014]
 *   0x800AF8 = &irq_entry
 *   0x800AF4 = e51ff004            ldr pc, [pc, #-4]   -> [0x800AF8]
 * so they reach 0x2xxxxx from anywhere, also if the RAM were mirrored at
 * address 0 (a relative "b" written at 0x800018 would then branch 8 MiB
 * too low). The 0x800AF4 patch only matters if something still entered
 * the stage 1 handler; it costs nothing because that handler is dead once
 * the vector is patched. Neither changes lr, so irq_entry sees lr_irq as
 * the CPU set it. Literals are written before the instructions that load
 * them, with IRQ and FIQ masked; then cpu_code_patched cleans and
 * invalidates the D cache, drains the write buffer and invalidates the I
 * cache. Cache attributes (boot_mmu_setup 0x804168): 0x800000..0x802FFF
 * are small pages with flags 0xFF2 (C = 0, B = 0: uncached, unbuffered),
 * so the stores go straight to RAM; VA 0..0x3FFFFF is a cached write
 * through section (0xC1A), which is why the whole caches are maintained
 * rather than single lines. firmware/check.py decodes the table below
 * against boot0.bin and the ELF.
 *
 * Dispatch: pending = 0x401008 & 0x401000 (as 0x800AFC..0x800B18); every
 * pending line with a handler is served in one entry, in the vendor order
 * (0x800B1C..0x800BA8), then the remaining lines in ascending order. The
 * handlers acknowledge their source (the vendor method per source; for
 * the timers in time.c). A pending enabled line without a handler is
 * masked in 0x401000 and counted, so it cannot storm. No nesting: IRQs
 * stay masked in IRQ mode, FIQ stays disabled. Each handler run and each
 * whole entry is timed with timer A (diag.c keeps the maxima).
 */
#include "platform.h"
#include "stage1.h"

const struct irq_patch irq_patch_table[4] = {
	{ S1_VEC_RESERVED,   0xE1A00000U, (uint32_t)irq_entry },
	{ S1_VEC_IRQ,        0xEA0002B5U, 0xE51FF00CU },
	{ S1_IRQ_HANDLER_W1, 0xE92D5FFFU, (uint32_t)irq_entry },
	{ S1_IRQ_HANDLER,    0xE24EE004U, 0xE51FF004U },
};

/* 0x800B1C..0x800BA8, then the lines the vendor never tests */
static const uint8_t irq_order[32] = {
	19, 20, 21, 0, 7, 2, 3, 4, 9, 16, 25, 14, 23, 22, 24, 18, 17, 13,
	1, 5, 6, 8, 10, 11, 12, 15, 26, 27, 28, 29, 30, 31,
};

static void (*handlers[32])(void);
static volatile uint32_t counts[32];
static volatile uint32_t entries;
static volatile uint32_t spurious;
static volatile uint32_t spurious_bits;

/* Interrupts stay off until irq_install: stage 1 leaves 0x401000 = 1 (L2
 * DMA, hello-run1 log) with CPSR I clear (kern_stack_init 0x801408 uses
 * msr values 0x11, 0x12, 0x17, 0x13), and nothing in the firmware needs
 * the stage 1 L2 DMA IRQ (UART writes poll, as with hello). FIQ is disabled
 * at the CPU and its mask (0 at entry) is written 0. */
void irq_mask_all(void)
{
	REG32(R_IRQ_MASK) = 0;
	REG32(R_FIQ_MASK) = 0;
	cpu_fiq_disable();
}

/* Log what the CPU fetches at its IRQ vector. Reads only; a read that
 * aborts is reported, not fatal (probe_read32). */
void irq_probe_vectors(void)
{
	uint32_t w[8], ok = 0, a, lit;
	int i;

	for (i = 0; i < 8; i++) {
		w[i] = 0;
		ok |= probe_read32((uint32_t)i * 4, &w[i]) << i;
	}
	if (ok != 0xFF) {
		log_printf("irq: vector page 0x0..0x1c not readable (mask %02lx)", ok);
		return;
	}
	log_printf("irq: vector page 0x00: %08lx %08lx %08lx %08lx",
		   w[0], w[1], w[2], w[3]);
	log_printf("irq: vector page 0x10: %08lx %08lx %08lx %08lx",
		   w[4], w[5], w[6], w[7]);
	if ((w[6] & 0xFFFFF000U) == 0xE59FF000U) {
		/* ldr pc, [pc, #imm]: the literal holds the forwarding target */
		a = 0x18 + 8 + (w[6] & 0xFFF);
		if (probe_read32(a, &lit))
			log_printf("irq: CPU IRQ vector loads pc from 0x%lx = %08lx", a, lit);
	} else if ((w[6] & 0xFF000000U) == 0xEA000000U) {
		a = 0x18 + 8 + (uint32_t)(((int32_t)(w[6] << 8)) >> 6);
		log_printf("irq: CPU IRQ vector is b 0x%08lx%s", a,
			   w[6] == 0xEA0002B5U ? " (the stage 1 word: RAM copy or mirror at 0)" : "");
	}
}

int irq_install(void)
{
	uint32_t i, v, s;

	for (i = 0; i < 4; i++) {
		v = REG32(irq_patch_table[i].addr);
		if (v != irq_patch_table[i].old && v != irq_patch_table[i].new) {
			log_printf("irq: 0x%06lx holds %08lx, expected %08lx: "
				   "redirect refused", irq_patch_table[i].addr, v,
				   irq_patch_table[i].old);
			return -1;
		}
	}
	s = crit_enter();
	for (i = 0; i < 4; i++)
		REG32(irq_patch_table[i].addr) = irq_patch_table[i].new;
	cpu_code_patched();
	crit_exit(s);
	for (i = 0; i < 4; i++) {
		v = REG32(irq_patch_table[i].addr);
		if (v != irq_patch_table[i].new) {
			log_printf("irq: 0x%06lx reads %08lx after writing %08lx",
				   irq_patch_table[i].addr, v, irq_patch_table[i].new);
			return -1;
		}
	}
	log_printf("irq: redirect written: 0x800014=%08lx 0x800018=%08lx "
		   "0x800af4=%08lx 0x800af8=%08lx",
		   REG32(S1_VEC_RESERVED), REG32(S1_VEC_IRQ),
		   REG32(S1_IRQ_HANDLER), REG32(S1_IRQ_HANDLER_W1));
	return 0;
}

void irq_attach(uint32_t line, void (*fn)(void))
{
	uint32_t s;

	if (line >= 32)
		return;
	s = crit_enter();
	handlers[line] = fn;
	crit_exit(s);
}

void irq_line_enable(uint32_t line)
{
	uint32_t s = crit_enter();

	REG32(R_IRQ_MASK) |= 1U << line;
	crit_exit(s);
}

void irq_line_disable(uint32_t line)
{
	uint32_t s = crit_enter();

	REG32(R_IRQ_MASK) &= ~(1U << line);
	crit_exit(s);
}

void irq_dispatch(void)
{
	uint32_t pending = REG32(R_IRQ_STATUS) & REG32(R_IRQ_MASK);
	uint32_t i, line, bit, start, t0, t1;

	entries++;
	start = t0 = timer_a_count();
	for (i = 0; i < 32 && pending; i++) {
		line = irq_order[i];
		bit = 1U << line;
		if (!(pending & bit) || !handlers[line])
			continue;
		handlers[line]();
		t1 = timer_a_count();
		diag_isr_done(line, t0, t1);
		t0 = t1;
		counts[line]++;
		pending &= ~bit;
	}
	if (pending) {
		REG32(R_IRQ_MASK) &= ~pending;
		spurious_bits |= pending;
		spurious++;
	}
	diag_entry_done(start, timer_a_count());
}

uint32_t irq_count(uint32_t line)
{
	return line < 32 ? counts[line] : 0;
}

uint32_t irq_entries(void)
{
	return entries;
}

uint32_t irq_spurious(void)
{
	return spurious;
}

uint32_t irq_spurious_bits(void)
{
	return spurious_bits;
}
