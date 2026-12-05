/*
 * cpuclk.c: the clock step of Bluetooth stage 4a (analysis/bt/09-stage4-plan.md
 * 3.1, README "Clock (BT stage 4a)"): measure the clocks, and switch to the
 * stock firmware's "240 MHz" operating point by copying its register
 * sequence.
 *
 * What stock does, once at app entry: app_set_cpu_240mhz 0x20D704 ->
 * hw_clk_set_asic_hz(240 MHz) 0x23EC9E -> hw_clk_apply_freq 0x2891A4. From
 * the state stage 1 leaves (0x400004 = 0x0802000F: PLL 240 MHz, mode bit 15
 * clear, A = 1, peripheral clock 60 MHz) hw_clk_apply_freq takes the path at
 * 0x2892B6..0x28930E (disassembly of 04_PROG.bin):
 *   0x2892CA  mode bit 15 off if it is set           (FUN_0028917c(0))
 *   0x2892D8  critical section (kern_crit_enter 0x8001DA)
 *   0x2892DE  PLL to 180 MHz                          (hw_pll_set_cpu_hz 0x23E400)
 *   0x2892E4  mode bit 15 on                          (FUN_0028917c(1))
 *   0x2892E8  shift = 0x400004 [8:6], 0 counts as 1
 *   0x2892F8  A = 0 with that shift                   (FUN_0028910c(0, shift))
 *   0x2892FE  PLL 180 -> 240 MHz in 12 MHz steps      (FUN_00289460(240 MHz))
 *   0x289306  A = 0 with shift 1 (local_28)           (FUN_0028910c(0, 1))
 * and the PLL and divider steps each rewrite every open UART's divisor
 * (FUN_002890a8). The routines below copy these one by one; each names the
 * stock address it copies. Left out: the stack probe 0x26EF18 and
 * 0x26B4D0, which returns at once for a non zero argument (both have no
 * effect here), and the clock change callback word 0x803A84 that
 * FUN_0028910c calls when it is non zero (stage 1 bss, set only by stock
 * PROG code).
 *
 * Unlike stock, which runs this from the flash window, the whole sequence
 * runs from RAM (section .clockram, copied by platform_early_init, checked
 * by check.py: no branch out, no flash window or stage 1 address) with
 * CPSR I set and 0x401000 = 0, so nothing fetches from the flash while
 * the PLL and the dividers change. The RAM code has no division (no
 * libgcc call), no constant tables (they would land in .rodata, in the
 * flash) and bounds every busy wait (CLK_POLL_MAX polls; if one never
 * ends the step stops there and reports which). The flash clock divider
 * 0x400018 [7:0] and the LDO are never written. 0x400018 [23:16] is
 * written with every PLL change, as hw_pll_program 0x80273C does.
 *
 * Measurement: 0x400004, 0x400018, the UART0 and UART2 divisor fields, a
 * loop of known length (CLK_LOOP_N iterations of 30 nops, subs and bne,
 * CLK_LOOP_CYCLES = 34 cycles each on the ARM926EJ-S when the loop runs
 * from the cache and the taken branch costs 3 cycles) from RAM and from
 * the flash window with IRQs off, timed with timer A, and the tick IRQ
 * rate against timer A.
 *
 * Registers go through CLK_RD / CLK_WR: test/host_cpuclk.c records the
 * writes and models the busy bits (CLK_HOST).
 */
#include "platform.h"
#include "stage1.h"

/* CLOCK_RAM: the entry points, called from the flash window (long calls);
 * CLOCK_RAM_IN: the helpers, called only from .clockram (direct calls) */
#ifndef CLK_HOST
#define CLK_RD(a)     REG32(a)
#define CLK_WR(a, v)  (REG32(a) = (v))
#define CLOCK_RAM     __attribute__((section(".clockram"), noinline, long_call))
#define CLOCK_RAM_IN  static __attribute__((section(".clockram")))
#else
#define CLOCK_RAM
#define CLOCK_RAM_IN  static
#endif

#define MHZ           1000000U
#define PLL_BUSY      (1U << 12)	/* hw_pll_program 0x80276E..0x802772 */
#define DIV_BUSY_A    (1U << 26)	/* FUN_0028910c 0x289146..0x28914A */
#define DIV_BUSY_B    (1U << 14)	/* 0x28914C..0x289150 */
#define MODE_BIT      (1U << 15)	/* FUN_0028917c, FUN_0023e488 */
#define DIV_GO        0x04004000U	/* literal 0x289174 */
#define DIV_MASK      0xFFE1FE3FU	/* literal 0x289170, after bics 0xF << 22 */
#define RAMP_SPIN     5000U		/* literal 0x2894CC */
#define RAMP_STEP_HZ  12000000U		/* literal 0x2894B8: the step for 240 MHz */
#define PLL_LOW_HZ    180000000U	/* literal 0x23E4CC, 0x2894C8 */

/* ---- RAM: arithmetic -------------------------------------------------------- */

/* n / d and its remainder by shift and subtract (rt_udiv 0x8009AC returns
 * both); d != 0. */
CLOCK_RAM_IN __attribute__((noinline)) uint32_t clk_udiv(uint32_t n, uint32_t d, uint32_t *rem)
{
	uint32_t q = 0, bit = 1;

	while (d < n && !(d & 0x80000000U)) {
		d <<= 1;
		bit <<= 1;
	}
	while (bit) {
		if (n >= d) {
			n -= d;
			q |= bit;
		}
		d >>= 1;
		bit >>= 1;
	}
	*rem = n;
	return q;
}

CLOCK_RAM_IN uint32_t clk_div(uint32_t n, uint32_t d)
{
	uint32_t r;

	return clk_udiv(n, d, &r);
}

/* hw_clk_get_pll_hz 0x8026C4: (4 x [5:0] + 180) MHz */
CLOCK_RAM_IN uint32_t pll_hz(uint32_t r)
{
	uint32_t mhz = (r & 0x3FU) * 4 + 180;

	/* keeps the compiler from folding * 4 * MHZ into 4,000,000, a word
	 * that would look like a flash window address to check.py */
	__asm__("" : "+r"(mhz));
	return mhz * MHZ;
}

/* hw_clk_get_div_a_hz 0x23E3E2: PLL / ([20:17] + 1) */
CLOCK_RAM_IN uint32_t div_a_hz(uint32_t r)
{
	return clk_div(pll_hz(r), (r >> 17 & 0xFU) + 1);
}

/* hw_clk_get_asic_hz 0x23E3C4: PLL / ([30:27] + 1) */
CLOCK_RAM_IN uint32_t asic_hz(uint32_t r)
{
	return clk_div(pll_hz(r), (r >> 27 & 0xFU) + 1);
}

/* hw_clk_get_peripheral_hz 0x802778: PLL / (A + 1) / ([25:22] + 1) >>
 * [8:6] (0 counts as 1) */
CLOCK_RAM_IN uint32_t periph_hz(uint32_t r)
{
	uint32_t shift = r >> 6 & 7;

	if (!shift)
		shift = 1;
	return clk_div(div_a_hz(r), (r >> 22 & 0xFU) + 1) >> shift;
}

CLOCK_RAM uint32_t clk_ram_periph_hz(uint32_t r)
{
	return periph_hz(r);
}

/* hw_clk_get_freq 0x23EC88: bit 15 set: PLL / (A + 1), else the
 * peripheral clock */
CLOCK_RAM_IN uint32_t freq_hz(uint32_t r)
{
	return r & MODE_BIT ? div_a_hz(r) : periph_hz(r);
}

/* FUN_002890a8 0x2890CC..0x2890D2: peripheral Hz / baud - 1 (truncated) */
CLOCK_RAM_IN uint32_t uart_div(uint32_t periph, uint32_t baud)
{
	return clk_div(periph, baud) - 1;
}

CLOCK_RAM uint32_t clk_ram_uart_div(uint32_t periph, uint32_t baud)
{
	return uart_div(periph, baud);
}

/* hw_clk_set_asic_hz 0x23ECD2..0x23ECE6: nothing to do when the clock is
 * already the PLL clock and both are 240 MHz */
CLOCK_RAM uint32_t clk_ram_at_240(uint32_t r)
{
	return pll_hz(r) == CLK_HZ_240 && freq_hz(r) == CLK_HZ_240;
}

/* The conditions of hw_clk_apply_freq that lead to the path copied here,
 * for the target 240 MHz: PLL / 240 MHz = 1, odd, so A = 0 (0x2891DA..
 * 0x2891F6); PLL >> 1 is not the peripheral clock (0x28925E); the clock
 * at entry is at most 180 MHz and A is 0 (0x2892B6..0x2892C8). The
 * minimum asic word 0x803AB4 (0x2891E6) is 0 in our firmware. */
CLOCK_RAM uint32_t clk_ram_path_ok(uint32_t r)
{
	return pll_hz(r) == CLK_HZ_240 && (pll_hz(r) >> 1) != periph_hz(r) &&
	       freq_hz(r) <= PLL_LOW_HZ;
}

/* ---- RAM: the stock routines ---------------------------------------------------- */

struct clk_run {
	const struct clk_uarts *u;
	uint32_t waits;			/* busy waits so far */
	uint32_t failed;		/* the busy wait that did not end, 0 = none */
};

/* One busy wait, at most CLK_POLL_MAX reads of 0x400004 in all; 0 when it
 * ended. hw_pll_program: while bit 12 is set (0x80276E..0x802772,
 * bits_b 0). FUN_0028910c: while bit 26 is set, then one read for bit 14
 * and back to the bit 26 loop while that is set (0x289146..0x289150). */
CLOCK_RAM_IN uint32_t clk_busy(struct clk_run *k, uint32_t bits_a, uint32_t bits_b)
{
	uint32_t n = 0;

	k->waits++;
	for (;;) {
		if (n++ == CLK_POLL_MAX)
			break;
		if (CLK_RD(R_PLL) & bits_a)
			continue;
		if (!bits_b)
			return 0;
		if (n++ == CLK_POLL_MAX)
			break;
		if (!(CLK_RD(R_PLL) & bits_b))
			return 0;
	}
	k->failed = k->waits;
	return 1;
}

/* FUN_002890a8: for UART n = 0..2 in the stage 1 open mask, the divisor
 * field [15:0] = peripheral Hz / baud - 1, ORed with 0x30E00000 if that
 * value is odd, else 0x30A00000 (literals 0x289104, 0x289108; the same
 * choice hw_uart_open 0x802294..0x8022A4 makes). The upper half is kept
 * and ORed (0x2890D4..0x2890EE): the stock rewrite never clears bit 22.
 * A UART with no baud rate is skipped (no division by 0; cannot happen
 * for a UART stage 1 opened). */
CLOCK_RAM_IN void clk_uart_rewrite(const struct clk_uarts *u, uint32_t periph)
{
	uint32_t n, d, a;

	for (n = 0; n < 3; n++) {
		if (!(u->mask >> n & 1) || !u->baud[n])
			continue;
		a = R_UART0 + n * 0x1000;
		d = uart_div(periph, u->baud[n]);
		CLK_WR(a, (d & 0xFFFF) | (CLK_RD(a) & 0xFFFF0000U) |
		       (d & 1 ? 0x30E00000U : 0x30A00000U));
	}
}

/* FUN_0028917c: 0x400004 bit 15 set or cleared */
CLOCK_RAM_IN void clk_mode(uint32_t on)
{
	uint32_t r = CLK_RD(R_PLL);

	CLK_WR(R_PLL, on ? r | MODE_BIT : r & ~MODE_BIT);
}

/* hw_clk_div_calc 0x8026A8: 0 if a < b, else a / b - 1 when b divides a
 * exactly, else a / b truncated (both: a / b rounded up, minus 1) */
CLOCK_RAM_IN uint32_t clk_div_calc(uint32_t a, uint32_t b)
{
	uint32_t q, rem;

	if (a < b)
		return 0;
	q = clk_udiv(a, b, &rem);
	return rem ? q : q - 1;
}

/* hw_pll_set_cpu_hz 0x23E400 with hw_pll_program 0x80273C (through thunk
 * 0x26F228) inside: 0 done or nothing to do, 1 the PLL busy bit stayed
 * set. hz is one of 180, 192, .. 240 MHz here, inside its range check
 * 180..400 MHz (0x23E40E..0x23E41A). */
CLOCK_RAM_IN uint32_t clk_pll_set(struct clk_run *k, uint32_t hz)
{
	uint32_t mhz = clk_div(hz, MHZ) & ~3U, r = CLK_RD(R_PLL), t = mhz * MHZ;
	uint32_t da = div_a_hz(r), flash, d, n, m = 0, r18;

	/* hw_clk_get_div18_hz 0x8026DC: the flash clock now, PLL / ([7:0] + 1) */
	flash = clk_div(pll_hz(r), (CLK_RD(R_CLK_18) & 0xFF) + 1);
	/* 0x23E430..0x23E43C: already there, and the asic clock at most
	 * 180 MHz: no change */
	if (t == da && asic_hz(r) <= PLL_LOW_HZ)
		return 0;
	n = (mhz - 180) >> 2;				/* 0x23E442..0x23E444 */
	while (PLL_LOW_HZ * m + PLL_LOW_HZ <= t)	/* 0x23E44A..0x23E454 */
		m++;
	d = clk_div_calc(t, flash);			/* 0x23E46E */
	/* hw_pll_program(d, n, m): 0x400018 [23:16] = d (0x802742..
	 * 0x80274E), then 0x400004: [5:0] = n, [30:27] = m, [20:17] = 0,
	 * bit 12 set (0x802750..0x80276C), wait for bit 12 (0x80276E) */
	r18 = CLK_RD(R_CLK_18);
	CLK_WR(R_CLK_18, (r18 & ~0x00FF0000U) | d << 16);
	r = CLK_RD(R_PLL);
	CLK_WR(R_PLL, ((((r >> 6) << 6) | n) & ~(0xFU << 27) & ~(0xFU << 17)) | m << 27 |
	       PLL_BUSY);
	if (clk_busy(k, PLL_BUSY, 0))
		return 1;
	/* 0x23E47A..0x23E47E: the UART divisors for the new clock */
	clk_uart_rewrite(k->u, periph_hz(CLK_RD(R_PLL)));
	return 0;
}

/* FUN_0028910c(a, shift): 0x400004 [25:22] = 0, [20:17] = a, [8:6] =
 * shift, bits 26 and 14 set (0x289128..0x289144), wait until both clear
 * (0x289146..0x289150), then the UART divisors (0x289152..0x289158). */
CLOCK_RAM_IN uint32_t clk_div_a(struct clk_run *k, uint32_t a, uint32_t shift)
{
	uint32_t r = CLK_RD(R_PLL);

	CLK_WR(R_PLL, (r & ~(0xFU << 22) & DIV_MASK) | a << 17 | shift << 6 | DIV_GO);
	if (clk_busy(k, DIV_BUSY_A, DIV_BUSY_B))
		return 1;
	clk_uart_rewrite(k->u, periph_hz(CLK_RD(R_PLL)));
	return 0;
}

/* FUN_00289460(240 MHz): 180, 192, .. 240 MHz, each followed by an empty
 * loop of 5,000 iterations (0x28948C..0x289496) */
CLOCK_RAM_IN uint32_t clk_ramp(struct clk_run *k)
{
	uint32_t hz, i;

	for (hz = PLL_LOW_HZ; hz <= CLK_HZ_240; hz += RAMP_STEP_HZ) {
		if (clk_pll_set(k, hz))
			return 1;
		for (i = 0; i < RAMP_SPIN; i++)
			__asm__ volatile("");
	}
	return 0;
}

/* hw_clk_apply_freq 0x2892CA..0x289306 (the path in the header) */
CLOCK_RAM uint32_t clk_ram_switch_240(const struct clk_uarts *u)
{
	struct clk_run k;
	uint32_t shift;

	k.u = u;
	k.waits = 0;
	k.failed = 0;
	if (CLK_RD(R_PLL) & MODE_BIT)			/* 0x2892CA..0x2892D4 */
		clk_mode(0);
	if (clk_pll_set(&k, PLL_LOW_HZ))		/* 0x2892DE */
		return k.failed;
	clk_mode(1);					/* 0x2892E4 */
	shift = (CLK_RD(R_PLL) & 0x1C0) >> 6;		/* 0x2892E8..0x2892F4 */
	if (!shift)
		shift = 1;
	if (clk_div_a(&k, 0, shift))			/* 0x2892F8 */
		return k.failed;
	if (clk_ramp(&k))				/* 0x2892FE */
		return k.failed;
	if (clk_div_a(&k, 0, 1))			/* 0x289302..0x289306 */
		return k.failed;
	return 0;
}

#ifndef CLK_HOST

/* ---- the measurement loops --------------------------------------------------- */

/* n iterations of 30 nops (mov r8, r8), subs and bne: 32 instructions,
 * 34 cycles each from the cache. The same bytes from RAM and from the
 * flash window. subs is given as its encoding: GCC's Thumb output may be
 * in divided or unified syntax, which spell it differently. */
#define CLK_LOOP_BODY						\
	"1:\n"							\
	"	.rept 30\n"					\
	"	nop\n"						\
	"	.endr\n"					\
	"	.inst.n 0x3801\n"	/* subs r0, #1 */	\
	"	bne 1b\n"					\
	"	bx lr\n"

__attribute__((section(".clockram"), naked, noinline, long_call))
void clk_ram_loop(uint32_t n)
{
	(void)n;
	__asm__ volatile(CLK_LOOP_BODY);
}

__attribute__((naked, noinline))
static void clk_xip_loop(uint32_t n)
{
	(void)n;
	__asm__ volatile(CLK_LOOP_BODY);
}

static uint32_t loop_us(void (*fn)(uint32_t))
{
	uint32_t s = crit_enter();
	uint64_t t0 = uptime_us();

	fn(CLK_LOOP_N);
	t0 = uptime_us() - t0;
	crit_exit(s);
	return (uint32_t)t0;
}

static uint32_t loop_mhz(uint32_t us)
{
	return us ? (CLK_LOOP_N * CLK_LOOP_CYCLES + us / 2) / us : 0;
}

/* 50 tick IRQs against timer A, from the first tick seen; 0 when the
 * tick is polled or stops */
#define TICKS_TIMED 50U

static uint32_t tick_rate(void)
{
	uint64_t t0 = uptime_us(), t1;
	uint32_t c0 = tick_count();

	if (tick_get_mode() != TICK_IRQ)
		return 0;
	while (tick_count() == c0)
		if (uptime_us() - t0 > 20000)
			return 0;
	t0 = uptime_us();
	c0 = tick_count();
	do {
		t1 = uptime_us();
		if (t1 - t0 > 200000)
			return 0;
	} while (tick_count() - c0 < TICKS_TIMED);
	return (uint32_t)((TICKS_TIMED * 1000000ULL + (t1 - t0) / 2) / (t1 - t0));
}

static void read_uarts(struct clk_uarts *u)
{
	const volatile uint32_t *baud = (const volatile uint32_t *)S1_UART_BAUD_TABLE;
	uint32_t n;

	/* one literal for the table, the words at base + 4n (check.py allows
	 * only the stage 1 addresses stage1.h names) */
	__asm__("" : "+r"(baud));
	u->mask = REG8(S1_UART_OPEN_MASK);
	for (n = 0; n < 3; n++)
		u->baud[n] = baud[n];
}

void cpuclk_measure(struct cpuclk_meas *m)
{
	m->pll = REG32(R_PLL);
	m->flash = REG32(R_CLK_18);
	m->periph_hz = clk_ram_periph_hz(m->pll);
	m->mask = REG8(S1_UART_OPEN_MASK);
	/* only a UART stage 1 opened: before screen_power_on UART2's clock
	 * may be gated, and a read of a gated block may abort *(inferred)* */
	m->u0 = m->mask & 1 ? REG32(R_UART0) & 0xFFFF : 0;
	m->u2 = m->mask & 4 ? REG32(R_UART2_CFG) & 0xFFFF : 0;
	m->ram_us = loop_us(clk_ram_loop);
	m->xip_us = loop_us(clk_xip_loop);
	m->cpu_mhz = loop_mhz(m->ram_us);
	m->xip_mhz = loop_mhz(m->xip_us);
	m->tick_hz = tick_rate();
	/* the two loops hold IRQs off for up to 11 ms each (their times are in
	 * the line): not the figure the heartbeat's critical section maximum
	 * is for (step 4.2 compares it), so it starts again from here */
	diag_crit_reset();
}

void cpuclk_log(const char *what, const struct cpuclk_meas *m)
{
	log_printf("clock: %s: 0x400004=%08lx 0x400018=%08lx, peripheral %lu Hz, UART divisors "
		   "%lu %lu (open mask %02lx); loop %lu MHz from RAM (%lu us), %lu MHz from "
		   "flash (%lu us); tick %lu Hz", what, m->pll, m->flash, m->periph_hz, m->u0,
		   m->u2, m->mask, m->cpu_mhz, m->ram_us, m->xip_mhz, m->xip_us, m->tick_hz);
}

uint32_t cpuclk_pll(void)
{
	return REG32(R_PLL);
}

/* Each open UART's transmitter idle (bit 19 of +4, the wait of stage 1
 * 0x8023F2), at most 20 ms each, then 1 ms for the last byte to leave the
 * shift register (inferred: the bit may mean "ready for the next chunk") */
static void uarts_quiet(const struct clk_uarts *u)
{
	uint64_t t0;
	uint32_t n;

	for (n = 0; n < 3; n++) {
		if (!(u->mask >> n & 1))
			continue;
		t0 = uptime_us();
		while (!(REG32(R_UART0_ST + n * 0x1000) & UART_TX_READY) &&
		       uptime_us() - t0 < 20000)
			;
	}
	delay_us(1000);
}

static uint32_t switched;	/* the step ran and ended since this boot */

enum cpuclk_result cpuclk_set_240(uint32_t *step)
{
	struct clk_uarts u;
	uint32_t r = REG32(R_PLL), s, mask, failed;
	uint64_t t0;

	*step = 0;
	if (clk_ram_at_240(r)) {
		log_printf("clock: 0x400004=%08lx is the 240 MHz point already: nothing done", r);
		return CLK_ALREADY;
	}
	if (!clk_ram_path_ok(r)) {
		log_printf("clock: 0x400004=%08lx is not a state the stock 240 MHz path starts "
			   "from: nothing done", r);
		return CLK_STATE;
	}
	read_uarts(&u);
	log_printf("clock: to 240 MHz (stock sequence from RAM, IRQs off), 0x400004=%08lx "
		   "0x400018=%08lx, UART open mask %02lx, baud %lu %lu %lu", r,
		   REG32(R_CLK_18), u.mask, u.baud[0], u.baud[1], u.baud[2]);
	log_flush();
	uarts_quiet(&u);
	s = crit_enter();
	mask = REG32(R_IRQ_MASK);
	REG32(R_IRQ_MASK) = 0;
	t0 = uptime_us();
	failed = clk_ram_switch_240(&u);
	t0 = uptime_us() - t0;
	REG32(R_IRQ_MASK) = mask;
	crit_exit(s);
	if (failed) {
		*step = failed;
		log_printf("clock: FAILED: busy wait %lu did not end after %lu polls, "
			   "0x400004=%08lx 0x400018=%08lx (power cycle returns to the boot clock)",
			   failed, (uint32_t)CLK_POLL_MAX, REG32(R_PLL), REG32(R_CLK_18));
		return CLK_BUSY;
	}
	switched = 1;
	/* UART2 only if open: at boot it is not yet (cpuclk_measure) */
	log_printf("clock: done in %lu us, 0x400004=%08lx 0x400018=%08lx, UART divisors %lu %lu",
		   (uint32_t)t0, REG32(R_PLL), REG32(R_CLK_18),
		   u.mask & 1 ? REG32(R_UART0) & 0xFFFF : 0,
		   u.mask & 4 ? REG32(R_UART2_CFG) & 0xFFFF : 0);
	return CLK_DONE;
}

uint32_t cpuclk_switched(void)
{
	return switched;
}

void cpuclk_boot(uint32_t want_240)
{
	struct cpuclk_meas m;
	uint32_t step;

	cpuclk_measure(&m);
	cpuclk_log("at boot", &m);
	if (!want_240)
		return;
	if (cpuclk_set_240(&step) != CLK_DONE)
		return;
	cpuclk_measure(&m);
	cpuclk_log("after the switch", &m);
}

#endif
