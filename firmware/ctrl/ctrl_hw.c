/*
 * ctrl_hw.c: bring up and stop of our own controller (plan 20 M2), the
 * minimum recipe of analysis/bt/ctrl/m2-recipe.md section 4, steps M1..M23
 * in its order with its values; the order inside a step is the trace order
 * of the recipe's FACT rows (section 1). Clean room: nothing here comes from
 * the vendor code.
 *
 *   M1   BOARD bt record (trim, role), the 0x4000C8 RF clock pulse, the
 *        analog bus and analog register 0xF (recipe 1a, as bt/bt_hw.c)
 *   M2   baseband clock on (0x400010 |= 0x300), one 20 ms reset pulse
 *   M3   shared RAM 0x4F1000..0x4F1BFF zero, top down
 *   M4   pointer registers (B4..B9, B11; no voice pointers)
 *   M5   LE defaults (B12, B13)
 *   M6   RamBase: the block of the link's radio buffers (ctrl_link.c)
 *   M7   all 30 interrupt enables 0x4F013A..0x4F0100 zero
 *   M8   ring idle (C9)
 *   M9   our IRQ 9 handler (ctrl_ring.c), only after M7
 *   M10  0x4F0138 bit 0 clear, sleep control 0x4F08B8 = 0 (B19 order)
 *   M11  command loop 0x7000..0x7700, one write per two ticks
 *   M12  timing block, clock entry 0, 0x4F08C0 (C14 without 0x4F0910, C15, C16)
 *   M13  6 ticks
 *   M14  the RF register list (18 writes), RF 0x66 = 0x3604
 *   M15  ADPLL poll: 100 ticks, RF 0x66 bit 2 clear; 10 tries, then an
 *        error (the vendor's fallback sweep is not copied); the 11 table
 *        values RF 0x3C0..0x3D4 are read and logged
 *   M16  100 ticks, RF 0x64, RF 0x0C
 *   M17  the shaping table in its write window (with the 64 reads back the
 *        vendor makes; their values are not used)
 *   M18  8 ticks
 *   M19  RF power block (C26..C31). No RF register access of any kind after
 *        this (recipe section 5 item 1)
 *   M20  link masks zero
 *   M21  LE access address bytes
 *   M22  TX power code 0x37
 *   M23  per slot counters, accept list count
 *
 * Every tick wait reads the clock 0x4F0808 coherently and is bounded by
 * the microsecond timer; a clock that does not run ends the bring up with
 * step "clock" and the radio off. Writes are never verified by reading
 * back (risk 5); the reads that are in the vendor sequence are made and
 * ignored.
 *
 * Skipping (ablation, see ctrl.h): rows of the recipe marked U can be left
 * out one at a time, OWN START skip=ID,...; each such write group carries
 * its recipe row (SK_xx) and is wrapped in CTRL_SKIPPED. The skip table
 * below lists them. Nothing else is skippable.
 *
 * Main context only (the handler it installs is ctrl_ring.c's).
 */
#include "platform.h"
#include "stage1.h"
#include "drivers.h"
#include "app.h"
#include "ctrl.h"

#if CTRL_OWN
#include "ctrl_reg.h"

#define UL(x) ((unsigned long)(x))	/* the same source runs on the host */
#define TRIM_BASE       0x7600U		/* RF 0x3C = 0x7600 + trim (recipe section 3) */
#define TRIM_EXPECTED   0x55U		/* BOARD bt +0x60 on unit 1 */
#define ANA_REG_F       0xFU
#define ANA_F_VALUE     0x2000U		/* A4 */
#define ANA_WAIT_US     2000000U	/* W9: we give up after 2 s */
#define WAIT_SLACK_US   2000U		/* tick waits: n + 2 ticks plus this */
#define RB              0x80000000U	/* table address flag: read back after the write */

struct ctrl_w {
	uint32_t a, v;			/* address (| RB), halfword value */
	uint32_t sk;			/* enum ctrl_skip: left out when that row is skipped */
};

/* the skippable rows: ID, the minimum recipe step, what it writes */
const struct ctrl_skip_row ctrl_skip_tab[SK_N] = {
	[SK_B4]  = { "B4", "M4", "0x4F0D02 = 0x0780 (AES data offset)" },
	[SK_B6]  = { "B6", "M4", "0x4F0290 = 0x01A0, 0x4F044C = 0x0220 (TX and RX descriptor offsets)" },
	[SK_B8A] = { "B8A", "M4", "0x4F08D0 = 0x0280 (offset of the sync word block 0x4F1280)" },
	[SK_B8B] = { "B8B", "M4", "0x4F08D6 = 0x0308 (offset of the slot counters 0x4F1308)" },
	[SK_B8C] = { "B8C", "M4", "0x4F08CE = 0x0368 (offset of the block 0x4F1368, no software use)" },
	[SK_B9]  = { "B9", "M4", "0x4F0D00 = 0x03B8, 0x13B8, 0x33B8 (crypto context offset, two enable "
		     "bits one at a time)" },
	[SK_B13] = { "B13", "M5", "0x4F0A86, 0x4F0A96, 0x4F0AA6, 0x4F0AB6 = 8 (LE link record field +6)" },
	[SK_B19] = { "B19", "M10", "0x4F0138 bit 0 clear, 0x4F08B8 = 0 (sequencer end interrupt and "
		     "sleep control off)" },
	[SK_B20] = { "B20", "M6", "0x4F0010 = RamBase" },
	[SK_C8]  = { "C8", "M23", "EBRAM 0x4F130C + 0xC k = 0 and 0x4F130E + 0xC k = 0x3E81, k = 0..7 "
		     "(slot silence counter and limit)" },
	[SK_C11] = { "C11", "M11", "0x4F08A0 = 0x7000 + 0x100 k, k = 0..7, one write per two ticks "
		     "(per data slot command, 20 ms)" },
	[SK_C14] = { "C14", "M12", "0x4F08C6, 0x4F08C8, 0x4F08F2, 0x4F08F4, 0x4F0906, 0x4F090C, "
		     "0x4F0916, 0x4F0918, 0x4F08F6 (timing and mode block, not 0x4F0910)" },
	[SK_C15] = { "C15", "M12", "0x4F0800, 0x4F080E, 0x4F0802 = 0, 0x4F0804 = 0x000A (clock entry 0)" },
	[SK_C16] = { "C16", "M12", "0x4F08C0 = 0 (channel offset)" },
	[SK_C17] = { "C17", "M13", "wait 6 ticks before the RF list (no write)" },
	[SK_C22] = { "C22", "M16", "wait 100 ticks after the ADPLL calibration (no write)" },
	[SK_C25] = { "C25", "M18", "wait 8 ticks after the shaping table (no write)" },
	[SK_C32] = { "C32", "M20", "0x4F0014 = 0, 0x4F08CC = 0 (all data slots inactive)" },
	[SK_C38] = { "C38", "M23", "0x4F0A2C = 0 (accept list count)" },
	[SK_D1]  = { "D1", "M24", "slot 1 crypto context 0x4F13E0..0x4F1407 = 0" },
	[SK_D2]  = { "D2", "M24", "0x4F0208, 0x4F020A = 1; 0x4F11B6, 0x4F11BE = 0 (TX buffers free)" },
	[SK_D3]  = { "D3", "M24", "0x4F0404, 0x4F0406 = 1; 0x4F1230, 0x4F1232 = 0 (RX buffers armed)" },
	[SK_D5]  = { "D5", "M24", "0x4F08A0 = 0x7100 (slot 1 command)" },
	[SK_D9]  = { "D9", "M24", "0x4F0A2E = 0 (address type bits)" },
	[SK_D10] = { "D10", "M24", "0x4F0A84 = 0x0096 (LE link record 0 field +4)" },
	[SK_D11] = { "D11", "M24", "0x4F0124 bit 8 (LE advertising event enable; ADV only)" },
	[SK_D13] = { "D13", "M25", "timer 2 start (0x4F0120 bit 2, 0x4F1300 = 2): the ring is then "
		     "started at once (E1) instead of one tick later" },
};

uint32_t ctrl_skip_bits;

static int same(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

uint32_t ctrl_skip_parse(const char *s, uint32_t *mask, char *bad, uint32_t nbad)
{
	uint32_t m = 0, n, k;
	char t[8], c;

	for (;;) {
		for (n = 0; *s && *s != ','; s++)
			if (n < sizeof(t) - 1U)
				t[n++] = (c = *s) >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
		t[n] = 0;
		for (k = 0; k < SK_N && !same(t, ctrl_skip_tab[k].id); k++)
			;
		if (k == SK_N) {
			fmt_snprintf(bad, nbad, "%s", n ? t : "-");
			return 0;
		}
		m |= 1U << k;
		if (!*s)
			break;
		s++;
	}
	*mask = m;
	return 1;
}

void ctrl_skip_text(uint32_t mask, char *b, uint32_t n)
{
	uint32_t k, w = 0;

	for (k = 0; k < SK_N && w + 1U < n; k++)
		if (mask >> k & 1U)
			w += (uint32_t)fmt_snprintf(b + w, n - w, w ? ",%s" : "%s", ctrl_skip_tab[k].id);
	if (!w)
		fmt_snprintf(b, n, "-");
}

static uint32_t bb_on;			/* clock on and reset released, until the stop */
static uint32_t cmd_clk, cmd_any;	/* clock of the last command write (W2) */

static const char *const step_names[] = {
	"ok", "irq", "board", "ana", "clock", "adpll", "timer", "heap",
};

const char *ctrl_step_name(uint32_t step)
{
	return step_names[step < sizeof(step_names) / sizeof(step_names[0]) ? step : 0];
}

/* ---- the recipe's lists of halfword writes ---------------------------------------------- */

/* M4: B4..B8 (trace order i:891..902); then 0x4F0D00 (below); then B11 */
static const struct ctrl_w m4_ptrs[] = {
	{ 0x004F0D02U, 0x0780, SK_B4 }, { 0x004F0000U, 0x0100, SK_NONE },
	{ 0x004F0290U, 0x01A0, SK_B6 }, { 0x004F044CU, 0x0220, SK_B6 },
	{ 0x004F08D0U, 0x0280, SK_B8A }, { 0x004F08D4U, 0x0300, SK_NONE },
	{ 0x004F08D6U, 0x0308, SK_B8B }, { 0x004F08CEU, 0x0368, SK_B8C },
};
static const struct ctrl_w m4_le_ptrs[] = {
	{ 0x004F0A30U, 0x0000, SK_NONE }, { 0x004F0A34U, 0x0714, SK_NONE },
	{ 0x004F0A32U, 0x0720, SK_NONE },
};

/* M5: B12 (0x4F0A20 and 0x4F0A22 read back), B13 */
static const struct ctrl_w m5_le[] = {
	{ 0x004F0A44U, 0x0078, SK_NONE }, { 0x004F0A22U, 0x0200, SK_NONE },
	{ 0x004F0A20U | RB, 0x0280, SK_NONE },
	{ 0x004F0A86U, 0x0008, SK_B13 }, { 0x004F0A96U, 0x0008, SK_B13 },
	{ 0x004F0AA6U, 0x0008, SK_B13 }, { 0x004F0AB6U, 0x0008, SK_B13 },
};

/* M12: C14 without the scan mode register 0x4F0910, C15, C16 */
static const struct ctrl_w m12_timing[] = {
	{ 0x004F08C6U, 0x0011, SK_C14 }, { 0x004F08C8U | RB, 0x002B, SK_C14 },
	{ 0x004F08F2U, 0x1004, SK_C14 }, { 0x004F08F4U, 0x0008, SK_C14 },
	{ 0x004F0906U, 0x0001, SK_C14 }, { 0x004F090CU, 0x0000, SK_C14 },
	{ 0x004F0916U, 0x1200, SK_C14 }, { 0x004F0918U, 0x1200, SK_C14 },
	{ 0x004F08F6U, 0x0000, SK_C14 },
	{ 0x004F0800U, 0x0000, SK_C15 }, { 0x004F080EU, 0x0000, SK_C15 },
	{ 0x004F0802U, 0x0000, SK_C15 }, { 0x004F0804U, 0x000A, SK_C15 },
	{ 0x004F08C0U | RB, 0x0000, SK_C16 },
};

/* M14: C18 steps 2..18 (step 1, RF 0x3C, is the trim), the vendor's values as
 * data; 0x1A is the variant unit 1 uses, 0x10 and 0x14 the TX configuration
 * words of unit 1's BOARD flag (recipe section 3) */
static const struct ctrl_w m14_rf[] = {
	{ RF(0x0C), 0xA83F, SK_NONE }, { RF(0x0E), 0xFF1A, SK_NONE }, { RF(0x22), 0x03FE, SK_NONE },
	{ RF(0x28), 0x8586, SK_NONE }, { RF(0x60), 0x0011, SK_NONE }, { RF(0x24), 0x008B, SK_NONE },
	{ RF(0x26), 0x6346, SK_NONE }, { RF(0x2C), 0xE950, SK_NONE }, { RF(0x34), 0x047A, SK_NONE },
	{ RF(0x0A), 0x1010, SK_NONE }, { RF(0x18), 0x0331, SK_NONE }, { RF(0x10), 0x4E37, SK_NONE },
	{ RF(0x1C), 0x0060, SK_NONE }, { RF(0x1A), 0x0F01, SK_NONE }, { RF(0x1E), 0x0A76, SK_NONE },
	{ RF(0x16), 0x4522, SK_NONE }, { RF(0x14), 0xF0C2, SK_NONE },
};

/* M17: C24, the 64 halfwords at RF 0x100..0x17E in order (words, not
 * halfwords: no pair of them reads as an address to check.py) */
static const uint32_t m17_shape[64] = {
	0x0193, 0x0193, 0x0193, 0x0193, 0x0193, 0x0193, 0x0193, 0x0193,
	0x0193, 0x0193, 0x0193, 0x0193, 0x0193, 0x0000, 0x0000, 0x0000,
	0x002F, 0x0088, 0x00D7, 0x0117, 0x0147, 0x0167, 0x017C, 0x0188,
	0x018E, 0x0191, 0x0192, 0x0193, 0x0193, 0x0000, 0x0000, 0x0000,
	0x0042, 0x00BF, 0x0193, 0x0193, 0x0193, 0x0193, 0x0193, 0x0193,
	0x0193, 0x0193, 0x0193, 0x00BF, 0x0042, 0x0000, 0x0000, 0x0000,
	0x0193, 0x0193, 0x0192, 0x0191, 0x018E, 0x0188, 0x017C, 0x0167,
	0x0147, 0x0117, 0x00D7, 0x0088, 0x002F, 0x0000, 0x0000, 0x0000,
};

/* M19: C26..C31 (0x4F0C0C is a byte, written apart); 0x4F08BE gets the two
 * values of C30 as constants, never from a read (it reads back 0x8000) */
static const struct ctrl_w m19_power_a[] = {
	{ 0x004F08BEU, 0x200F, SK_NONE }, { 0x004F08C2U, 0x0300, SK_NONE },
	{ 0x004F0C34U, 0x262B, SK_NONE },
};
static const struct ctrl_w m19_power_b[] = {
	{ 0x004F08DEU, 0xCB64, SK_NONE }, { 0x004F0C12U | RB, 0x079E, SK_NONE },
	{ 0x004F0C16U, 0x0000, SK_NONE }, { 0x004F08BCU | RB, 0x1A02, SK_NONE },
	{ 0x004F08BEU, 0x200F, SK_NONE }, { 0x004F08BEU, 0xA00F, SK_NONE },
	{ 0x004F0C1AU, 0x002B, SK_NONE }, { 0x004F0C2AU, 0x0000, SK_NONE },
	{ 0x004F0C1CU | RB, 0x2090, SK_NONE },
};

/* M21: C34, the LE advertising access address 0x8E89BED6 and the second word */
static const uint8_t m21_aa[8] = { 0xD6, 0xBE, 0x89, 0x8E, 0x29, 0x41, 0x76, 0x71 };

static void wlist(const struct ctrl_w *t, uint32_t n)
{
	uint32_t i, a;

	for (i = 0; i < n; i++) {
		if (t[i].sk != SK_NONE && CTRL_SKIPPED(t[i].sk))
			continue;
		a = t[i].a & ~RB;
		WR16(a, t[i].v);
		if (t[i].a & RB)
			(void)RD16(a);
	}
}

#define WLIST(t) wlist((t), sizeof(t) / sizeof((t)[0]))

/* ---- clock and the bounded waits ---------------------------------------------------------- */

uint32_t ctrl_clock(uint32_t *clk)
{
	uint32_t a, b, i;

	a = RD32(BB_CLOCK) & CTRL_CLK_MASK;
	for (i = 0; i < 4; i++) {
		b = RD32(BB_CLOCK) & CTRL_CLK_MASK;
		if (a == b) {
			*clk = a;
			return 1;
		}
		a = b;
	}
	return 0;
}

uint32_t ctrl_wait_ticks(uint32_t n)
{
	uint64_t t0 = uptime_us(), lim = (uint64_t)(n + 2U) * CTRL_TICK_US + WAIT_SLACK_US;
	uint32_t c0, c;

	if (!ctrl_clock(&c0))
		return 0;
	for (;;) {
		if (ctrl_clock(&c) && ((c - c0) & CTRL_CLK_MASK) > n)
			return 1;
		if (uptime_us() - t0 > lim)
			return 0;
		wdt_feed();
	}
}

uint32_t ctrl_cmd_write(uint32_t v)
{
	uint64_t t0 = uptime_us();
	uint32_t c;

	for (;;) {
		if (ctrl_clock(&c) && (!cmd_any || ((c - cmd_clk) & CTRL_CLK_MASK) >= 2U))
			break;
		if (uptime_us() - t0 > 3U * CTRL_TICK_US + WAIT_SLACK_US)
			return 0;
		wdt_feed();
	}
	WR16(BB_CMD, v);
	cmd_clk = c;
	cmd_any = 1;
	return 1;
}

/* ---- system register steps (recipe 1a; the same as bt/bt_hw.c's) ------------------------ */

static void clk2_rmw(uint32_t clear, uint32_t set)
{
	uint32_t s = crit_enter();

	WR32(R_CLK_GATE2, (RD32(R_CLK_GATE2) & ~clear) | set);
	crit_exit(s);
}

/* A6: bit 24 low, 10 ms, bit 24 high with bit 25 low, 10 ms, bit 25 high */
static void reset_pulse(void)
{
	clk2_rmw(CLK2_BB_RESET1, 0);
	delay_ms(10);
	clk2_rmw(CLK2_BB_RESET2, CLK2_BB_RESET1);
	delay_ms(10);
	clk2_rmw(0, CLK2_BB_RESET2);
}

static int board_bt(uint32_t *trim, uint32_t *role)
{
	const struct as_file *f = as_table_find(media_table(), "BOARD");
	uint8_t dir[BOARD_DIR_BYTES], b[2];
	uint32_t off;

	if (!f || !flash_read(f->off, dir, sizeof(dir)) ||
	    board_find_section(dir, "bt", &off) || off + BOARD_BT_ROLE >= f->used ||
	    !flash_read(f->off + off + BOARD_BT_TRIM, b, 2))
		return 0;
	*trim = b[0];
	*role = b[1];
	return 1;
}

static uint32_t ms_since(uint64_t t0)
{
	return (uint32_t)((uptime_us() - t0) / 1000U);
}

static uint32_t fail(struct ctrl_start *r, uint32_t step, uint64_t t0)
{
	ctrl_hw_stop();
	r->step = step;
	r->ms = ms_since(t0);
	log_printf("own: bring up FAILED at step %s after %lu ms, radio off", ctrl_step_name(step),
		   UL(r->ms));
	return 0;
}

/* ---- bring up ----------------------------------------------------------------------------- */

uint32_t ctrl_hw_start(struct ctrl_start *r)
{
	uint64_t t0 = uptime_us();
	uint32_t trim, role, v, i, a, n, ok;

	memset(r, 0, sizeof(*r));
	if (bb_on)
		return 0;
	/* line 9 needs our IRQ redirect (as bt_hw_init) */
	if (tick_get_mode() != TICK_IRQ) {
		log_printf("own: refused: IRQs are not ours (tick mode %d)", (int)tick_get_mode());
		r->step = CTRL_STEP_IRQ;
		return 0;
	}

	/* M1: A1 BOARD bt record, A2 RF clock pulse, A3 analog bus, A4 reg 0xF */
	ok = board_bt(&trim, &role);
	if (!ok || role != 0) {
		log_printf("own: BOARD bt record %s", ok ? "has role byte != 0" : "not found");
		r->step = CTRL_STEP_BOARD;
		return 0;
	}
	r->trim = TRIM_BASE | trim;
	v = crit_enter();
	WR32(R_ANA_C8, RD32(R_ANA_C8) & ~ANA_C8_RF_RESET);
	crit_exit(v);
	delay_us(100);
	v = crit_enter();
	WR32(R_ANA_C8, RD32(R_ANA_C8) | ANA_C8_RF_CLOCK);
	crit_exit(v);
	delay_ms(100);
	r->c8 = RD32(R_ANA_C8);
	v = crit_enter();
	WR32(R_ANA_BUS, RD32(R_ANA_BUS) | ANA_BUS_ENABLE);
	crit_exit(v);
	v = ana_set_wait_limit(ANA_WAIT_US);
	ok = ana_read(ANA_REG_F, &r->anaf_before);
	ok = ok && ana_write(ANA_REG_F, ANA_F_VALUE) && ana_read(ANA_REG_F, &r->anaf_after);
	ana_set_wait_limit(v);
	log_printf("own: M1 BOARD trim 0x%02lx%s, role 0; 0x4000C8 %08lx; analog reg 0xF %04lx -> "
		   "%04lx%s", UL(trim), trim == TRIM_EXPECTED ? "" : " (not 0x55 as on unit 1)",
		   UL(r->c8), UL(r->anaf_before), UL(r->anaf_after), ok ? "" : " (bus timeout)");
	if (!ok) {
		r->step = CTRL_STEP_ANA;
		r->ms = ms_since(t0);
		return 0;
	}

	/* M2: B1 clock on (no baseband access before it), B2 one reset pulse */
	clk2_rmw(0, CLK2_BB_CLOCK);
	reset_pulse();
	bb_on = 1;
	cmd_any = 0;

	/* M3: B3, 768 words from 0x4F1BFC down */
	for (a = EB_END; a > EB_FIRST; a -= 4)
		WR32(a - 4, 0);
	/* M4: pointer registers; B9 sets the two enable bits one at a time */
	WLIST(m4_ptrs);
	if (!CTRL_SKIPPED(SK_B9)) {
		WR16(BB_CRYPTO_BASE, 0x03B8);
		(void)RD16(BB_CRYPTO_BASE);
		WR16(BB_CRYPTO_BASE, 0x13B8);
		(void)RD16(BB_CRYPTO_BASE);
		WR16(BB_CRYPTO_BASE, 0x33B8);
	}
	WLIST(m4_le_ptrs);
	/* M5 */
	WLIST(m5_le);
	(void)RD16(0x004F0A22U);
	/* M6 (with a host the block comes from the heap, M5.2) */
#if CTRL_HCI
	if (!ctrl_pool_open())
		return fail(r, CTRL_STEP_HEAP, t0);
#endif
	r->rambase = (uint32_t)(uintptr_t)ctrl_pool();
	if (!CTRL_SKIPPED(SK_B20))
		WR32(BB_RAMBASE, r->rambase);
	/* M7: all enables off, descending, before the handler goes in */
	for (a = BB_EN_LAST + 2U; a > BB_EN_FIRST; a -= 2)
		WR16(a - 2, 0);
	/* M8: C9 under the ring lock; the read index 0x4F0005 is not written */
	WR8(BB_RING_LOCK, 1);
	for (i = 0; i < CTRL_RING_N; i++) {
		a = EB_RING + 4U * i;
		WR16(a, (RD16(a) & 0xF0U) + 0x6001U);
	}
	WR8(BB_RING_SIZE, CTRL_RING_N);
	WR8(BB_RING_WR, 0);
	WR8(BB_RING_LOCK, 0);
	ctrl_ring_init();
	/* M9: C6, A7 */
	irq_attach(IRQ_BT, ctrl_isr);
	irq_line_enable(IRQ_BT);
	log_printf("own: M2..M9 clock on, reset pulse, shared RAM clear, pointers, LE defaults, "
		   "RamBase %08lx, enables off, ring idle, IRQ 9 handler in (%lu ms)", UL(r->rambase),
		   UL(ms_since(t0)));

	/* M10: B19 */
	if (!CTRL_SKIPPED(SK_B19)) {
		WR16(BB_EN_SEQ, RD16(BB_EN_SEQ) & ~1U);
		WR16(BB_SLEEP, 0);
	}
	/* M11: C11, 0x7000 + 0x100 k */
	for (i = 0; i < 8 && !CTRL_SKIPPED(SK_C11); i++)
		if (!ctrl_cmd_write(0x7000U + 0x100U * i))
			return fail(r, CTRL_STEP_CLOCK, t0);
	/* M12 (C14, C15, C16), M13 (C17) */
	WLIST(m12_timing);
	if (!CTRL_SKIPPED(SK_C17) && !ctrl_wait_ticks(6))
		return fail(r, CTRL_STEP_CLOCK, t0);
	log_printf("own: M10..M13 command loop 0x7000..0x7700, timing block, 6 ticks (%lu ms)",
		   UL(ms_since(t0)));

	/* M14: C18, C19 */
	WR16(RF(RF_TRIM), r->trim);
	WLIST(m14_rf);
	WR16(RF(RF_ADPLL), 0x3604);
	/* M15: C20, C21 (W4) */
	v = RF_ADPLL_BUSY;
	for (n = 1; n <= CTRL_ADPLL_TRIES; n++) {
		if (!ctrl_wait_ticks(100))
			return fail(r, CTRL_STEP_CLOCK, t0);
		v = RD16(RF(RF_ADPLL));
		if (n == 1)
			r->adpll_first = v;
		if (!(v & RF_ADPLL_BUSY))
			break;
	}
	r->adpll_tries = n > CTRL_ADPLL_TRIES ? CTRL_ADPLL_TRIES : n;
	for (i = 0; i < CTRL_ADPLL_TAB; i++)
		r->adpll_tab[i] = RD16(RF(RF_ADPLL_TAB + 2U * i));
	log_printf("own: M14..M15 RF list, ADPLL bit 2 %s at the first poll (RF 0x66 %04lx), "
		   "%s after %lu poll(s)", r->adpll_first & RF_ADPLL_BUSY ? "set" : "clear",
		   UL(r->adpll_first), v & RF_ADPLL_BUSY ? "NO LOCK" : "locked", UL(r->adpll_tries));
	log_printf("own: ADPLL table %04lx %04lx %04lx %04lx %04lx %04lx %04lx %04lx %04lx %04lx "
		   "%04lx", UL(r->adpll_tab[0]), UL(r->adpll_tab[1]), UL(r->adpll_tab[2]),
		   UL(r->adpll_tab[3]), UL(r->adpll_tab[4]), UL(r->adpll_tab[5]), UL(r->adpll_tab[6]),
		   UL(r->adpll_tab[7]), UL(r->adpll_tab[8]), UL(r->adpll_tab[9]), UL(r->adpll_tab[10]));
	if (v & RF_ADPLL_BUSY)
		return fail(r, CTRL_STEP_ADPLL, t0);

	/* M16: C22, C23 */
	if (!CTRL_SKIPPED(SK_C22) && !ctrl_wait_ticks(100))
		return fail(r, CTRL_STEP_CLOCK, t0);
	WR16(RF(0x64), 0x1A5D);
	WR16(RF(0x0C), 0xA947);
	/* M17: C24 */
	WR16(RF(RF_SHAPE_WIN), 0x2000);
	for (i = 0; i < 64; i++)
		WR16(RF(RF_SHAPE + 2U * i), m17_shape[i]);
	for (i = 0; i < 64; i++)
		(void)RD16(RF(RF_SHAPE + 2U * i));
	WR16(RF(RF_SHAPE_WIN), 0);
	/* M18: C25 */
	if (!CTRL_SKIPPED(SK_C25) && !ctrl_wait_ticks(8))
		return fail(r, CTRL_STEP_CLOCK, t0);
	/* M19: C26..C31; from here on no RF register access of any kind */
	WLIST(m19_power_a);
	WR8(0x004F0C0CU, 0x39);
	WLIST(m19_power_b);

	/* M20: C32 */
	if (!CTRL_SKIPPED(SK_C32)) {
		WR16(BB_LINK_MASK, 0);
		WR16(BB_LINK_MASK2, 0);
	}
	/* M21: C34 */
	for (i = 0; i < sizeof(m21_aa); i++)
		WR8(EB_ACCESS_ADDR + i, m21_aa[i]);
	/* M22: C35 */
	WR16(BB_TXPOWER, 0x0037);
	/* M23: C8 for the eight data slots, C38 */
	for (i = 0; i < 8 && !CTRL_SKIPPED(SK_C8); i++) {
		WR16(EB_SLOT_CNT + 0xCU * i, 0x0000);
		WR16(EB_SLOT_CNT + 0xCU * i + 2U, 0x3E81);
	}
	if (!CTRL_SKIPPED(SK_C38))
		WR16(BB_LE_ACCEPT_N, 0);
	r->ms = ms_since(t0);
	log_printf("own: M16..M23 RF 0x64 0x0C, shaping table, RF power block, access address, "
		   "TX power 0x37, counters: up in %lu ms", UL(r->ms));
	return 1;
}

/* ---- stop --------------------------------------------------------------------------------- */

void ctrl_hw_stop(void)
{
	uint32_t a;

	if (!bb_on)
		return;
	irq_line_disable(IRQ_BT);
	for (a = BB_EN_LAST + 2U; a > BB_EN_FIRST; a -= 2)
		WR16(a - 2, 0);
	irq_attach(IRQ_BT, 0);
	reset_pulse();
	clk2_rmw(CLK2_BB_CLOCK, 0);
	bb_on = 0;
#if CTRL_HCI
	ctrl_pool_close();
#endif
}

uint32_t ctrl_hw_on(void)
{
	return bb_on;
}
#endif
