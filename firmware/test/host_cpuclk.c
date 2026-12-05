/*
 * host_cpuclk.c: the clock step of Bluetooth stage 4a (platform/cpuclk.c,
 * its RAM part) on the build host, registers through a recording model:
 *   - the UART divisor computation: the peripheral clock from 0x400004 at
 *     the boot state (60 MHz) and after the step (120 MHz), the divisors
 *     of 115200 and 230400 baud and the resulting baud error, the odd /
 *     even flag of FUN_002890a8;
 *   - the register write sequence from the boot state 0x0802000F, compared
 *     write by write with the stock order worked out by hand from the
 *     disassembly (hw_clk_apply_freq 0x2892B6..0x28930E, hw_pll_set_cpu_hz
 *     0x23E400, hw_pll_program 0x80273C, FUN_0028917c, FUN_0028910c,
 *     FUN_00289460, FUN_002890a8);
 *   - busy bits that clear late (bit 14 after bit 26), and busy bits that
 *     never clear: the step stops after exactly CLK_POLL_MAX reads of that
 *     wait, writes nothing more and reports which wait;
 *   - the start state checks: already at 240 MHz, a state the copied path
 *     does not start from, mode bit 15 set at the start.
 * Exit code 0 when everything passes.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CLK_HOST
#define CLK_RD(a)     host_rd(a)
#define CLK_WR(a, v)  host_wr(a, v)

#include "platform.h"
#include "stage1.h"

static uint32_t host_rd(uint32_t a);
static void host_wr(uint32_t a, uint32_t v);

#include "../platform/cpuclk.c"

static int failures, checks;

#define CHECK(cond, ...) do {						\
	checks++;							\
	if (!(cond)) {							\
		failures++;						\
		printf("FAIL %s:%d: ", __FILE__, __LINE__);		\
		printf(__VA_ARGS__);					\
		printf("\n");						\
	}								\
} while (0)

/* ---- register model ------------------------------------------------------------ */

#define B12 (1U << 12)
#define B14 (1U << 14)
#define B26 (1U << 26)

static uint32_t reg4, reg18, uart[3];
static uint32_t left12, left14, left26;	/* reads that still show the bit */
static uint32_t lat12, lat14, lat26;	/* reads a busy bit stays set after a write */
static uint32_t stuck;			/* busy bits that never clear */
static uint32_t pll_writes, stuck12_from;	/* bit 12 sticks from this PLL write on */
static uint32_t pll_reads, reads_since_write;
static struct { uint32_t a, v; } wr[64];
static uint32_t n_wr;

static uint32_t host_rd(uint32_t a)
{
	if (a == R_PLL) {
		pll_reads++;
		reads_since_write++;
		if (left12 && !--left12 && !(stuck & B12))
			reg4 &= ~B12;
		if (left14 && !--left14 && !(stuck & B14))
			reg4 &= ~B14;
		if (left26 && !--left26 && !(stuck & B26))
			reg4 &= ~B26;
		return reg4;
	}
	if (a == R_CLK_18)
		return reg18;
	if (a == R_UART0 || a == R_UART0 + 0x1000 || a == R_UART2_CFG)
		return uart[(a - R_UART0) >> 12];
	printf("FAIL read of %08x\n", a);
	exit(1);
}

static void host_wr(uint32_t a, uint32_t v)
{
	if (n_wr < 64) {
		wr[n_wr].a = a;
		wr[n_wr].v = v;
	}
	n_wr++;
	reads_since_write = 0;
	if (a == R_PLL) {
		if (v & B12 && stuck12_from && ++pll_writes >= stuck12_from)
			stuck |= B12;
		reg4 = v;
		left12 = v & B12 ? lat12 : 0;
		left14 = v & B14 ? lat14 : 0;
		left26 = v & B26 ? lat26 : 0;
	} else if (a == R_CLK_18) {
		reg18 = v;
	} else if (a == R_UART0 || a == R_UART0 + 0x1000 || a == R_UART2_CFG) {
		uart[(a - R_UART0) >> 12] = v;
	} else {
		printf("FAIL write of %08x to %08x\n", v, a);
		exit(1);
	}
}

/* the state stage 1 leaves: PLL 240 MHz, A = 1, mode bit 15 clear; the
 * flash divider [7:0] = 2 is an example (the unit's value is measured by
 * step 4.0); UART0 and UART2 as hw_uart_open(n, baud) set them at 60 MHz */
static const struct clk_uarts boot_uarts = { 0x5, { 115200, 0, 230400 } };

static void boot_state(void)
{
	reg4 = 0x0802000FU;
	reg18 = 0x00000002U;
	uart[0] = 0x30E00207U;	/* 60e6 / 115200 - 1 = 519, odd */
	uart[1] = 0;
	uart[2] = 0x30E40103U;	/* 259, odd, |= 0x140000 */
	lat12 = 3;
	lat14 = 2;
	lat26 = 2;
	stuck = 0;
	pll_writes = stuck12_from = 0;
	left12 = left14 = left26 = 0;
	n_wr = 0;
	pll_reads = 0;
}

/* ---- UART divisors -------------------------------------------------------------- */

static void test_divisors(void)
{
	static const struct { uint32_t reg, hz; } clk[] = {
		{ 0x0802000FU, 60000000U },	/* boot: 240 / (A 1 + 1) >> 1 */
		{ 0x0800804FU, 120000000U },	/* after the step: 240 / 1 >> 1 */
		{ 0x08000000U, 90000000U },	/* 180 MHz, A = 0 */
		{ 0x0802004FU, 60000000U },	/* shift field 1 = the default */
		{ 0x0842008FU, 15000000U },	/* [25:22] = 1, shift 2 */
	};
	static const struct { uint32_t hz, baud, div; } d[] = {
		{ 60000000U, 115200, 519 }, { 60000000U, 230400, 259 },
		{ 120000000U, 115200, 1040 }, { 120000000U, 230400, 519 },
	};
	uint32_t i, got;
	double real, err;

	for (i = 0; i < sizeof(clk) / sizeof(clk[0]); i++) {
		got = clk_ram_periph_hz(clk[i].reg);
		CHECK(got == clk[i].hz, "peripheral clock of %08x: %u, expected %u", clk[i].reg,
		      got, clk[i].hz);
	}
	for (i = 0; i < sizeof(d) / sizeof(d[0]); i++) {
		got = clk_ram_uart_div(d[i].hz, d[i].baud);
		real = (double)d[i].hz / (got + 1);
		err = (real / d[i].baud - 1) * 100;
		printf("  %3u MHz %6u baud: divisor %4u (%s, flag %08x), %.0f baud, %+.3f %%\n",
		       d[i].hz / 1000000, d[i].baud, got, got & 1 ? "odd" : "even",
		       got & 1 ? 0x30E00000U : 0x30A00000U, real, err);
		CHECK(got == d[i].div, "%u Hz / %u baud: divisor %u, expected %u", d[i].hz,
		      d[i].baud, got, d[i].div);
		CHECK(err > -0.5 && err < 0.5, "baud error %.3f %%", err);
	}
	/* the divisor the unit shows today (UART2 259 at 60 MHz, plan F2) */
	CHECK(clk_ram_uart_div(clk_ram_periph_hz(0x0802000FU), 230400) == 259, "UART2 at boot");
	/* the division itself */
	{
		uint32_t r, q;
		uint32_t n[] = { 0, 1, 7, 240000000U, 0xFFFFFFFFU, 0x80000000U, 1041 };
		uint32_t dd[] = { 1, 3, 7, 115200, 0x10000, 3, 0xFFFFFFFFU };
		uint32_t a, b;

		for (a = 0; a < 7; a++)
			for (b = 0; b < 7; b++) {
				q = clk_udiv(n[a], dd[b], &r);
				CHECK(q == n[a] / dd[b] && r == n[a] % dd[b], "%u / %u = %u rem %u",
				      n[a], dd[b], q, r);
			}
		CHECK(clk_div_calc(180000000U, 80000000U) == 2 &&
		      clk_div_calc(240000000U, 80000000U) == 2 &&
		      clk_div_calc(192000000U, 60000000U) == 3 &&
		      clk_div_calc(50000000U, 60000000U) == 0, "hw_clk_div_calc");
	}
}

/* ---- the write sequence ---------------------------------------------------------- */

/* worked out by hand from the stock code for the boot state above */
static const struct { uint32_t a, v; const char *what; } stock[] = {
	/* hw_pll_set_cpu_hz(180 MHz): flash clock 240 / 3 = 80 MHz, d = 2,
	 * N 0, asic divider 1; peripheral 180 / 1 >> 1 = 90 MHz */
	{ R_CLK_18, 0x00020002U, "180: 0x400018 [23:16] = 2" },
	{ R_PLL, 0x08001000U, "180: N 0, [30:27] 1, A 0, bit 12" },
	{ R_UART0, 0x30E0030CU, "180: UART0 780 (90e6 / 115200 - 1), bit 22 kept" },
	{ R_UART2_CFG, 0x30E40185U, "180: UART2 389" },
	/* FUN_0028917c(1) */
	{ R_PLL, 0x08008000U, "mode bit 15 on" },
	/* FUN_0028910c(0, 1) */
	{ R_PLL, 0x0C00C040U, "A 0, shift 1, bits 26 and 14" },
	{ R_UART0, 0x30E0030CU, "UART0 780" },
	{ R_UART2_CFG, 0x30E40185U, "UART2 389" },
	/* FUN_00289460: 180 is there already; 192 .. 240 MHz */
	{ R_CLK_18, 0x00030002U, "192: flash 180 / 3 = 60 MHz, d = 3" },
	{ R_PLL, 0x08009043U, "192: N 3" },
	{ R_UART0, 0x30E00340U, "192: UART0 832" },
	{ R_UART2_CFG, 0x30E4019FU, "192: UART2 415" },
	{ R_CLK_18, 0x00030002U, "204: d = 3" },
	{ R_PLL, 0x08009046U, "204: N 6" },
	{ R_UART0, 0x30E00374U, "204: UART0 884" },
	{ R_UART2_CFG, 0x30E401B9U, "204: UART2 441" },
	{ R_CLK_18, 0x00030002U, "216: d = 3" },
	{ R_PLL, 0x08009049U, "216: N 9" },
	{ R_UART0, 0x30E003A8U, "216: UART0 936" },
	{ R_UART2_CFG, 0x30E401D3U, "216: UART2 467" },
	{ R_CLK_18, 0x00030002U, "228: d = 3" },
	{ R_PLL, 0x0800904CU, "228: N 12" },
	{ R_UART0, 0x30E003DCU, "228: UART0 988" },
	{ R_UART2_CFG, 0x30E401EDU, "228: UART2 493" },
	{ R_CLK_18, 0x00030002U, "240: d = 3" },
	{ R_PLL, 0x0800904FU, "240: N 15" },
	{ R_UART0, 0x30E00410U, "240: UART0 1040" },
	{ R_UART2_CFG, 0x30E40207U, "240: UART2 519" },
	/* FUN_0028910c(0, 1) */
	{ R_PLL, 0x0C00C04FU, "A 0, shift 1, bits 26 and 14" },
	{ R_UART0, 0x30E00410U, "UART0 1040" },
	{ R_UART2_CFG, 0x30E40207U, "UART2 519" },
};
#define N_STOCK (sizeof(stock) / sizeof(stock[0]))

static void test_sequence(void)
{
	uint32_t i, r;

	boot_state();
	CHECK(clk_ram_path_ok(reg4) && !clk_ram_at_240(reg4), "boot state: path ok, not at 240");
	r = clk_ram_switch_240(&boot_uarts);
	CHECK(r == 0, "switch: %u", r);
	CHECK(n_wr == N_STOCK, "%u writes, stock order has %u", n_wr, (uint32_t)N_STOCK);
	for (i = 0; i < N_STOCK && i < n_wr; i++)
		CHECK(wr[i].a == stock[i].a && wr[i].v == stock[i].v,
		      "write %u: %08x = %08x, stock %08x = %08x (%s)", i + 1, wr[i].a, wr[i].v,
		      stock[i].a, stock[i].v, stock[i].what);
	CHECK(reg4 == 0x0800804FU && clk_ram_at_240(reg4) && !clk_ram_path_ok(reg4),
	      "end state %08x at 240", reg4);
	CHECK(clk_ram_periph_hz(reg4) == 120000000U, "peripheral clock 120 MHz after");
	CHECK((uart[0] & 0xFFFF) == 1040 && (uart[2] & 0xFFFF) == 519 && !uart[1],
	      "UART0 1040, UART2 519, UART1 (closed) untouched");
	CHECK((reg18 & 0xFF) == 2, "0x400018 [7:0] (flash divider) never written");
	printf("  stock sequence: %u writes, %u reads of 0x400004, end 0x400004=%08x "
	       "0x400018=%08x\n", n_wr, pll_reads, reg4, reg18);

	/* mode bit 15 set at the start (A = 1: 120 MHz, still <= 180):
	 * cleared first, then the same sequence */
	boot_state();
	reg4 = 0x0802800FU;
	CHECK(clk_ram_path_ok(reg4), "bit 15 set, A 1: path ok");
	r = clk_ram_switch_240(&boot_uarts);
	CHECK(r == 0 && n_wr == N_STOCK + 1 && wr[0].a == R_PLL && wr[0].v == 0x0802000FU,
	      "bit 15 cleared first (%u writes, first %08x = %08x)", n_wr, wr[0].a, wr[0].v);
	for (i = 0; i < N_STOCK && i + 1 < n_wr; i++)
		CHECK(wr[i + 1].a == stock[i].a && wr[i + 1].v == stock[i].v,
		      "bit 15 start, write %u", i + 2);

	/* busy bits that clear late: bit 14 long after bit 26 (the double
	 * loop of FUN_0028910c), bit 12 after 1000 reads */
	boot_state();
	lat12 = 1000;
	lat14 = 50;
	lat26 = 3;
	r = clk_ram_switch_240(&boot_uarts);
	CHECK(r == 0 && n_wr == N_STOCK && reg4 == 0x0800804FU, "late busy bits: same result");

	/* only the UART2 open: UART0 untouched */
	{
		struct clk_uarts u2 = { 0x4, { 115200, 0, 230400 } };

		boot_state();
		r = clk_ram_switch_240(&u2);
		CHECK(r == 0 && uart[0] == 0x30E00207U && (uart[2] & 0xFFFF) == 519,
		      "mask 4: only UART2 rewritten");
	}
}

static void test_stuck(void)
{
	static const struct { uint32_t bit; uint32_t step, writes; const char *what; } t[] = {
		{ B12, 1, 2, "PLL busy bit 12 (180 MHz)" },
		{ B26, 2, 2 + 2 + 1 + 1, "divider busy bit 26 (A = 0)" },
		{ B14, 2, 2 + 2 + 1 + 1, "divider busy bit 14 (A = 0)" },
	};
	uint32_t i, r;

	for (i = 0; i < 3; i++) {
		boot_state();
		stuck = t[i].bit;
		r = clk_ram_switch_240(&boot_uarts);
		CHECK(r == t[i].step, "%s stuck: result %u, expected wait %u", t[i].what, r,
		      t[i].step);
		CHECK(n_wr == t[i].writes, "%s stuck: %u writes, expected %u (none after the "
		      "wait)", t[i].what, n_wr, t[i].writes);
		CHECK(reads_since_write == CLK_POLL_MAX, "%s stuck: %u reads after the last "
		      "write, expected CLK_POLL_MAX %u", t[i].what, reads_since_write,
		      (uint32_t)CLK_POLL_MAX);
	}
	/* bit 12 sticks at the 4th PLL write (the ramp's 216 MHz step): waits
	 * 180, A = 0, 192, 204, then 216 is wait 5; the writes up to it */
	boot_state();
	stuck12_from = 4;
	r = clk_ram_switch_240(&boot_uarts);
	CHECK(r == 5 && n_wr == 4 + 1 + 3 + 4 + 4 + 2 && wr[n_wr - 1].a == R_PLL &&
	      wr[n_wr - 1].v == 0x08009049U && reads_since_write == CLK_POLL_MAX,
	      "bit 12 stuck at 216 MHz: wait %u, %u writes, last %08x", r, n_wr,
	      wr[n_wr - 1].v);
}

static void test_states(void)
{
	CHECK(clk_ram_at_240(0x0800804FU), "0x0800804F at 240");
	CHECK(!clk_ram_at_240(0x0802000FU), "0x0802000F not at 240");
	CHECK(!clk_ram_at_240(0x0802804FU), "bit 15, A 1: 120 MHz, not at 240");
	CHECK(!clk_ram_path_ok(0x0802000EU), "PLL 236 MHz: not the copied path");
	CHECK(!clk_ram_path_ok(0x0800004FU), "A 0, bit 15 clear: peripheral = PLL >> 1, "
	      "another stock path");
	CHECK(!clk_ram_path_ok(0x0800804FU), "at 240: not the path");
	CHECK(clk_ram_path_ok(0x0802000FU), "boot state: the path");
}

int main(void)
{
	test_divisors();
	test_sequence();
	test_stuck();
	test_states();
	printf("host_cpuclk: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
