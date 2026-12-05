/*
 * host_mic.c: the microphone driver (drivers/mic.c, plan 20 M8.0) on the
 * build host, registers through a recording model. The expected values are
 * worked out by hand from the study note analysis/bt/ctrl/m8-mic.md, not
 * from the driver:
 *   - the divider at the 120 MHz asic clock: 8000 Hz 3750/128 osr 512,
 *     32000 Hz 3750/256 osr 256 (note 3 table);
 *   - mic_open(5) write by write from a closed state: clock 6 on and its
 *     reset pulse, 0x4000C4 bit 24 pulse, 0x400024 bits 20:19 cleared,
 *     0x490000 = 3, the L2 buffer of DMA id 0, MIC ON, ADCS ON, path, gain
 *     5 at [20:18], the rate (0x400020 = 0x00800EA6, 0x400024 [15:0] =
 *     0x78AD, the bit 17 latch, 0x4000D4 bit 16 cleared, bit 18), mono;
 *   - one block: line 0 masked (when it was enabled) before the receive
 *     start bit, with CPSR I set; the L2 side 0x410038, the RAM side
 *     0x41003C, 0x410040 = 0x80 | busy, 0x410000 bit 18; the D cache
 *     maintained before the start and after the end; completion when
 *     0x410040 bit 13 clears; bit 18 cleared before line 0 is unmasked;
 *   - mic_close in the note's order, 0x4000C0 bits 1:0 set only when bits
 *     19:18 are both set and the player is idle;
 *   - refusals and timeouts: the player busy, a gain above 10, buffers out
 *     of the window or not aligned, a small L2 slot, the rate latch stuck,
 *     a block that never ends (0.5 s; the slot then kept at the close), the
 *     player starting during a block.
 * Exit code 0 when everything passes.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "stage1.h"
#include "drivers.h"
#include "audio.h"

#undef s1_hw_clk_gate
#undef s1_hw_clk_module_reset
#undef s1_hw_l2_alloc_buf
#undef s1_hw_l2_buf_addr

/* calls into stage 1 and the cache, recorded among the writes */
#define EV        0xEE000000U
#define EV_GATE   (EV | 0x100U)	/* | id << 4 | on */
#define EV_RESET  (EV | 0x200U)	/* | id */
#define EV_ALLOC  (EV | 0x300U)	/* | id */
#define EV_FREE   (EV | 0x400U)	/* | id */
#define EV_DCACHE (EV | 0x500U)

#define MIC_RD(a)     host_rd(a)
#define MIC_WR(a, v)  host_wr(a, v)
#define MIC_DCACHE()  host_event(EV_DCACHE)
#define MIC_ADDR(p)   (t_base + (uint32_t)((const char *)(p) - (const char *)tbuf))

static uint32_t host_rd(uint32_t a);
static void host_wr(uint32_t a, uint32_t v);
static void host_event(uint32_t ev);
static uint32_t s1_hw_clk_gate(uint32_t id, uint32_t on);
static uint32_t s1_hw_clk_module_reset(uint32_t id);
static uint32_t s1_hw_l2_alloc_buf(uint32_t id);
static uint32_t s1_hw_l2_buf_addr(uint32_t id, uint32_t *addr, uint32_t *size, uint32_t *slot);

static int16_t tbuf[MIC_BLOCK / 2U + 2U] __attribute__((aligned(4)));
static uint32_t t_base = 0x0081F000U;

#include "../drivers/mic.c"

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

#define A_C0    0x004000C0U
#define A_C4    0x004000C4U
#define A_D4    0x004000D4U
#define A_DIV   0x00400020U
#define A_CLK   0x00400024U
#define A_CFG   0x00490000U
#define A_CTL   0x00410000U
#define A_RXB   0x00410038U
#define A_RXA   0x0041003CU
#define A_RXL   0x00410040U
#define A_EN    0x00410030U
#define A_MASK  0x00401000U

static const uint32_t addrs[] = { A_C0, A_C4, A_D4, A_DIV, A_CLK, A_CFG, A_CTL, A_RXB, A_RXA, A_RXL,
				  A_EN, A_MASK };
#define NREG (sizeof(addrs) / sizeof(addrs[0]))
static uint32_t reg[NREG];
static struct { uint32_t a, v; } wr[128];
static uint32_t n_wr;
static uint32_t cpsr_i, bad_crit, bad_order;
static uint32_t lat17, stuck17, left17;	/* bit 17 latch: reads it stays set */
static uint32_t rx_lat, rx_stuck, rx_left;	/* receive busy: reads it stays set */
static uint64_t now;
static uint32_t alloc_ok, slot_size;
static struct audio_status aud;

static uint32_t *find(uint32_t a)
{
	uint32_t i;

	for (i = 0; i < NREG; i++)
		if (addrs[i] == a)
			return &reg[i];
	printf("FAIL access to %08x\n", a);
	exit(1);
}

static void record(uint32_t a, uint32_t v)
{
	if (n_wr < sizeof(wr) / sizeof(wr[0])) {
		wr[n_wr].a = a;
		wr[n_wr].v = v;
	}
	n_wr++;
}

static uint32_t host_rd(uint32_t a)
{
	uint32_t *r = find(a);

	if (a == A_CLK && left17 && !--left17 && !stuck17)
		*r &= ~(1U << 17);
	if (a == A_RXL && rx_left && !--rx_left && !rx_stuck)
		*r &= ~L2_BUSY;
	return *r;
}

static void host_wr(uint32_t a, uint32_t v)
{
	uint32_t *r = find(a);

	record(a, v);
	if ((a == A_CTL || a == A_MASK) && !cpsr_i)
		bad_crit++;
	/* the receive never starts with line 0 enabled, line 0 is never
	 * enabled with the receive start bit set */
	if (a == A_CTL && (v & L2_RX_START) && (*find(A_MASK) & 1U))
		bad_order++;
	if (a == A_MASK && (v & 1U) && (*find(A_CTL) & L2_RX_START))
		bad_order++;
	*r = v;
	if (a == A_CLK && (v & (1U << 17)))
		left17 = lat17;
	if (a == A_RXL && (v & L2_BUSY))
		rx_left = rx_lat;
}

static void host_event(uint32_t ev)
{
	record(ev, 0);
}

static uint32_t s1_hw_clk_gate(uint32_t id, uint32_t on)
{
	host_event(EV_GATE | id << 4 | on);
	return 1;
}

static uint32_t s1_hw_clk_module_reset(uint32_t id)
{
	host_event(EV_RESET | id);
	return 1;
}

static uint32_t s1_hw_l2_alloc_buf(uint32_t id)
{
	host_event(EV_ALLOC | id);
	return alloc_ok;
}

/* slot 2 of the large slots, page 3: 0x800000 + 0x3000 + 2 x 0x200 */
static uint32_t s1_hw_l2_buf_addr(uint32_t id, uint32_t *addr, uint32_t *size, uint32_t *slot)
{
	if (id != 0 || !alloc_ok)
		return 0;
	*slot = 2;
	*addr = 0x00803400U;
	*size = slot_size;
	return 1;
}

uint32_t l2_free_buf(uint32_t id)
{
	host_event(EV_FREE | id);
	return 1;
}

uint32_t crit_enter(void)
{
	uint32_t s = cpsr_i;

	cpsr_i = CPSR_I;
	return s;
}

void crit_exit(uint32_t saved)
{
	cpsr_i = saved & CPSR_I;
}

uint64_t uptime_us(void)
{
	now += 100;
	return now;
}

void delay_us(uint32_t us)
{
	now += us;
}

void log_printf(const char *fmt, ...)
{
	(void)fmt;
}

void audio_get_status(struct audio_status *st)
{
	*st = aud;
}

uint32_t aud_hal_asic_hz(void)
{
	return 120000000U;
}

/* ---- states ---------------------------------------------------------------------- */

#define C0_IDLE  0x00001F03U	/* after HP OFF: 0xC00, 0x1000, 0x300, 3; bits 19:18 clear */
#define C4_IDLE  0x00C0C000U	/* MIC OFF (15:14), ADCS OFF (23:22) */

static void closed_state(void)
{
	memset(reg, 0, sizeof(reg));
	*find(A_C0) = C0_IDLE;
	*find(A_C4) = C4_IDLE;
	*find(A_D4) = 0x00010000U;	/* bit 16 left from a 32 kHz capture */
	*find(A_CLK) = 0x00180000U;	/* after hw_adc_deinit */
	*find(A_CTL) = 0x00000080U;	/* a slot field of the UART */
	*find(A_MASK) = 0x00180000U;	/* timers A and B; line 0 masked (player idle) */
	memset(&mic, 0, sizeof(mic));
	memset(&aud, 0, sizeof(aud));
	n_wr = 0;
	cpsr_i = 0;
	bad_crit = bad_order = 0;
	lat17 = 3;
	stuck17 = left17 = 0;
	rx_lat = 50;
	rx_stuck = rx_left = 0;
	alloc_ok = 1;
	slot_size = 0x200U;
	t_base = 0x0081F000U;
}

static uint32_t same(const uint32_t (*exp)[2], uint32_t n, uint32_t from, const char *what)
{
	uint32_t i, ok = 1;

	for (i = 0; i < n; i++)
		if (from + i >= n_wr || wr[from + i].a != exp[i][0] || wr[from + i].v != exp[i][1]) {
			printf("FAIL %s: write %u: got %08x = %08x, expected %08x = %08x\n", what, i,
			       from + i < n_wr ? wr[from + i].a : 0, from + i < n_wr ? wr[from + i].v : 0,
			       exp[i][0], exp[i][1]);
			ok = 0;
			break;
		}
	if (ok && from + n != n_wr) {
		printf("FAIL %s: %u writes, expected %u\n", what, n_wr - from, n);
		ok = 0;
	}
	return ok;
}

/* ---- tests ----------------------------------------------------------------------- */

static void test_divider(void)
{
	struct mic_div d;

	CHECK(mic_divider(120000000U, 8000U, &d) && d.osr == 512 && d.num == 3750 && d.den == 128 &&
	      d.set_sr == 8000, "8000 Hz: osr %u num %u den %u set sr %u", d.osr, d.num, d.den,
	      d.set_sr);
	CHECK(mic_divider(120000000U, 32000U, &d) && d.osr == 256 && d.num == 3750 && d.den == 256 &&
	      d.set_sr == 32000, "32000 Hz: osr %u num %u den %u set sr %u", d.osr, d.num, d.den,
	      d.set_sr);
	CHECK(mic_divider(120000000U, 24000U, &d) && d.osr == 512, "24000 Hz still osr 512");
	CHECK(!mic_divider(0, 8000U, &d) && !mic_divider(120000000U, 0, &d), "zero refused");
}

/* the stock open, gain 5 */
static const uint32_t open5[][2] = {
	{ EV_GATE | 6 << 4 | 1, 0 },	/* 2.1.1 clock 6 on */
	{ EV_RESET | 6, 0 },		/* 2.1.2 */
	{ A_C4, 0x01C0C000U },		/* 2.1.3 bit 24 */
	{ A_C4, 0x00C0C000U },
	{ A_CLK, 0x00000000U },		/* 2.1.4 bits 20:19 cleared */
	{ A_CFG, 0x00000003U },		/* 2.1.5 */
	{ EV_ALLOC | 0, 0 },		/* 2.1.6 */
	{ A_C4, 0x00C00000U },		/* 2.2 MIC ON: 15:14 cleared */
	{ A_C0, 0x00001F00U },		/* ADCS ON: 1:0 cleared */
	{ A_C4, 0x20C00000U },		/* 2.3 bit 29 */
	{ A_C4, 0x20D40000U },		/* 2.4 gain 5 at [20:18], 21 and 13 clear */
	{ A_CLK, 0x00000000U },		/* 3.1 bit 18 cleared */
	{ A_CLK, 0x00000000U },		/* 3.2 bit 16 cleared */
	{ A_DIV, 0x00800EA6U },		/* 3.3 den 128 << 16 | num 3750 */
	{ A_CLK, 0x000078ADU },		/* 3.4 (0x10000 - 3750) >> 1 */
	{ A_CLK, 0x000278ADU },		/* 3.5 latch */
	{ A_CLK, 0x000178ADU },		/* 3.6 bit 16 (bit 17 cleared by the model) */
	{ A_D4, 0x00000000U },		/* 3.7 osr 512: bit 16 cleared */
	{ A_CLK, 0x000578ADU },		/* 3.8 bit 18 */
	{ A_C4, 0x24958000U },		/* 3.9 mono: 22, 27 cleared; 23, 26, 16, 15 set */
	{ A_CFG, 0x00008003U },		/* 14 cleared, 15 set */
	{ A_CTL, 0x00000080U },		/* no stale receive start */
};

/* the stock close after open5 (0x4000C0 bits 19:18 clear: bits 1:0 left) */
static const uint32_t close5[][2] = {
	{ A_C4, 0x04958000U },		/* path off: 29 */
	{ A_C4, 0x00D58000U },		/* ADCS OFF: 27:26 cleared, 23:22 set */
	{ A_C4, 0x00D5C000U },		/* MIC OFF: 15:14 set */
	{ A_CLK, 0x001D78ADU },		/* hw_adc_deinit: 20:19 set */
	{ A_CFG, 0x00008002U },		/* bit 0 cleared */
	{ EV_GATE | 6 << 4 | 0, 0 },	/* clock 6 gated */
	{ EV_FREE | 0, 0 },		/* L2 id 0 freed */
};

static void test_open_close(void)
{
	closed_state();
	CHECK(mic_open(5) == 0, "mic_open(5)");
	CHECK(same(open5, sizeof(open5) / sizeof(open5[0]), 0, "open"), "open in the note's order");
	CHECK(!bad_crit, "0x410000 written with CPSR I set");
	n_wr = 0;
	CHECK(mic_open(5) == MIC_EOPEN, "a second open refused");
	CHECK(n_wr == 0, "nothing written by the refused open");
	mic_close();
	CHECK(same(close5, sizeof(close5) / sizeof(close5[0]), 0, "close"), "close in the note's order");
	CHECK(!mic.open, "closed");

	/* the headphone ramp bits 19:18 set: the last ADC user sets 1:0 */
	closed_state();
	*find(A_C0) = C0_IDLE | 0xC0000U;
	CHECK(mic_open(5) == 0, "open");
	n_wr = 0;
	mic_close();
	CHECK(n_wr > 1 && wr[1].a == A_C0 && wr[1].v == (C0_IDLE & ~3U) + 0xC0003U,
	      "close: 0x4000C0 |= 3 with 19:18 set (%08x)", wr[1].v);
	/* the same, but the player has the DAC: left alone */
	closed_state();
	*find(A_C0) = C0_IDLE | 0xC0000U;
	CHECK(mic_open(5) == 0, "open");
	aud.state = AUDIO_PLAY;
	aud.dac_open = 1;
	n_wr = 0;
	mic_close();
	CHECK(n_wr > 1 && wr[1].a != A_C0, "close: 0x4000C0 left alone while the player plays");
}

static void test_gain(void)
{
	static const struct { uint32_t g, field, b13; } t[] = {
		{ 0, 0, 0 }, { 5, 5, 0 }, { 7, 7, 0 }, { 8, 5, 1 }, { 9, 6, 1 }, { 10, 7, 1 },
	};
	uint32_t i, c4;

	for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		closed_state();
		*find(A_C4) = C4_IDLE | 0x003C2000U;	/* a stale field, bit 21 and 13 set */
		CHECK(mic_open(t[i].g) == 0, "open gain %u", t[i].g);
		c4 = wr[10].v;
		CHECK(wr[10].a == A_C4 && (c4 >> 18 & 0xFU) == t[i].field && (c4 >> 13 & 1U) == t[i].b13,
		      "gain %u: [21:18] %u bit 13 %u (expected %u, %u)", t[i].g, c4 >> 18 & 0xFU,
		      c4 >> 13 & 1U, t[i].field, t[i].b13);
		mic_close();
	}
	closed_state();
	CHECK(mic_open(11) == MIC_EARGS && n_wr == 0, "gain 11 refused, nothing written");
}

static void test_refusals(void)
{
	closed_state();
	aud.state = AUDIO_HOLD;
	aud.dac_open = 1;
	CHECK(mic_open(5) == MIC_EBUSY && n_wr == 0, "the player holds the DAC: busy, nothing written");
	aud.state = AUDIO_IDLE;
	aud.dac_open = 0;

	closed_state();
	slot_size = 0x80U;
	CHECK(mic_open(5) == MIC_EL2 && !mic.open, "a small L2 slot refused");
	CHECK(n_wr > 0 && wr[n_wr - 1].a == (EV_FREE | 0) && wr[n_wr - 2].a == (EV_GATE | 6 << 4),
	      "and the open undone (clock gated, slot freed)");

	closed_state();
	alloc_ok = 0;
	CHECK(mic_open(5) == MIC_EL2 && !mic.open, "no L2 slot");
	CHECK(n_wr > 0 && wr[n_wr - 1].a == (EV_GATE | 6 << 4), "clock gated, nothing freed");

	closed_state();
	stuck17 = 1;
	CHECK(mic_open(5) == MIC_ELATCH && !mic.open, "rate latch stuck: MIC_ELATCH");
	CHECK(now > 0 && wr[n_wr - 1].a == (EV_FREE | 0), "and the open undone");

	closed_state();
	CHECK(mic_start_block(tbuf) == MIC_ECLOSED && mic_block_done() == MIC_ECLOSED,
	      "no block while closed");
	CHECK(!strcmp(mic_strerror(MIC_ETIME), "timeout") && !strcmp(mic_strerror(MIC_EBUSY), "busy") &&
	      !strcmp(mic_strerror(MIC_EAUDIO), "audio") && !strcmp(mic_strerror(-99), "?"),
	      "error names");
}

static void test_block(uint32_t line0)
{
	uint32_t i, n, polls = 0, done_at = 0;
	int r;
	const uint32_t blk[][2] = {
		{ EV_DCACHE, 0 },
		{ A_RXB, 0x08083400U },		/* 0x80 words << 20 | 0x3400 | 0x80000 */
		{ A_RXA, 0x0001F000U },		/* 0x81F000 & 0x3FFFF */
		{ A_RXL, 0x00002080U },		/* 0x200 / 4 | busy */
		{ A_CTL, 0x00040080U },		/* bit 18 */
	};

	closed_state();
	if (line0)
		*find(A_MASK) |= 1U;
	CHECK(mic_open(5) == 0, "open");
	n = n_wr;
	CHECK(mic_start_block(tbuf) == 0, "start");
	i = n;
	if (line0) {
		CHECK(wr[n + 1].a == A_MASK && wr[n + 1].v == 0x00180000U, "line 0 masked first");
		/* the same writes, with the mask write taken out */
		memmove(&wr[n + 1], &wr[n + 2], (n_wr - n - 2) * sizeof(wr[0]));
		n_wr--;
	}
	CHECK(same(blk, 5, i, line0 ? "block (line 0 on)" : "block"), "one block's writes");
	CHECK(mic_start_block(tbuf) == MIC_EDMA, "a second start while running refused");
	n = n_wr;
	while ((r = mic_block_done()) == 0)
		polls++;
	done_at = polls;
	CHECK(r == 1, "block done (%d)", r);
	CHECK(polls >= rx_lat - 2 && polls <= rx_lat, "done when bit 13 clears: %u polls", done_at);
	CHECK(wr[n].a == A_CTL && wr[n].v == 0x00000080U, "bit 18 cleared first");
	if (line0)
		CHECK(n_wr == n + 3 && wr[n + 1].a == A_MASK && wr[n + 1].v == 0x00180001U &&
		      wr[n + 2].a == EV_DCACHE, "then line 0 unmasked, then the D cache");
	else
		CHECK(n_wr == n + 2 && wr[n + 1].a == EV_DCACHE && *find(A_MASK) == 0x00180000U,
		      "line 0 stays masked, then the D cache");
	CHECK(!bad_crit && !bad_order && !cpsr_i, "CPSR I around 0x410000 and the mask; never line 0 "
	      "enabled with bit 18 set (%u, %u)", bad_crit, bad_order);
	CHECK(mic_block_done() == MIC_ECLOSED, "no block running after the end");
	mic_close();
}

static void test_bufs(void)
{
	closed_state();
	CHECK(mic_open(5) == 0, "open");
	CHECK(mic_start_block((char *)tbuf + 2) == MIC_EBUF, "not word aligned");
	t_base = 0x0083FF00U;
	CHECK(mic_start_block(tbuf) == MIC_EBUF, "past the 0x3FFFF window");
	t_base = 0x007FF000U;
	CHECK(mic_start_block(tbuf) == MIC_EBUF, "below 0x800000");
	t_base = 0x0083FE00U;
	CHECK(mic_start_block(tbuf) == 0, "the last 0x200 bytes of the window");
	CHECK(!mic.unmask && *find(A_RXA) == 0x3FE00U, "RAM side 0x3FE00");
	mic_close();
}

static void test_timeouts(void)
{
	uint64_t t0;
	uint32_t n;
	int r;

	/* a block that never ends: MIC_ETIME after 0.5 s; the close waits 0.5 s
	 * more, then keeps the slot and refuses the next open */
	closed_state();
	rx_stuck = 1;
	CHECK(mic_open(5) == 0 && mic_start_block(tbuf) == 0, "open, start");
	t0 = now;
	while ((r = mic_block_done()) == 0)
		;
	CHECK(r == MIC_ETIME && now - t0 > 500000U && now - t0 < 501000U, "MIC_ETIME after %lu us",
	      (unsigned long)(now - t0));
	n = n_wr;
	mic_close();
	CHECK(mic.stuck && wr[n].a == A_CTL && wr[n].v == 0x00000080U, "close: bit 18 cleared");
	CHECK(wr[n_wr - 1].a == (EV_GATE | 6 << 4), "close: clock gated, the slot not freed");
	CHECK(mic_open(5) == MIC_EDMA, "the next open refused (slot kept)");

	/* the player starts during a block */
	closed_state();
	CHECK(mic_open(5) == 0 && mic_start_block(tbuf) == 0, "open, start");
	aud.state = AUDIO_PLAY;
	aud.dac_open = 1;
	CHECK(mic_block_done() == MIC_EAUDIO, "the player started: MIC_EAUDIO");
	mic_close();
	CHECK(!mic.open && !mic.running && !mic.stuck, "closed after the receive ended");
}

int main(void)
{
	test_divider();
	test_open_close();
	test_gain();
	test_refusals();
	test_block(0);
	test_block(1);
	test_bufs();
	test_timeouts();
	printf("host_mic: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
