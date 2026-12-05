/*
 * host_drv.c: unit tests of drivers/hwlogic.c on the build host:
 *   - CRC4 of the analog bus against a step by step model of the vendor
 *     routine 0x28A7A0 (its eight stack bytes, instruction by
 *     instruction) for every register and data value, and the write
 *     frame layout; argv[2] gets vectors for test/check_crc4.py, which
 *     runs the vendor machine code itself on them
 *   - RTC register fields <-> calendar time (round trip, fixed values)
 *   - BOARD key section parse (against argv[1], analysis/files/
 *     05_BOARD.bin, read independently here) and ladder classification
 *     at every window edge and gap; with BT=1 (check.sh) also the BOARD
 *     directory lookup of Bluetooth stage 1 (board_find_section: the bt
 *     record, trim 0x55 and role 0, every section, names that must not
 *     match)
 *   - the key state machine: debounce, press / long / repeat / release,
 *     a key held at the start, one key to another
 *   - what each key event does (key_action, Bluetooth stage 5): every key
 *     and event type with AVRCP up and down, playing or not, on the
 *     charge-off page; a held plus key against the scan timeline (steps at
 *     the press, 2 s, then every 250 ms, never two at 2 s); the 17 point
 *     volume key step; plan 12: the ringing alarm (clock key snoozes, any
 *     other key stops, the rest of that press does nothing but the power
 *     off), the alarm menu (minus, plus, short clock key, sun) and the
 *     clock key held 2 s (menu) and 6 s (pairing, once per press, also
 *     when the scans run late), through the key state machine
 *   - ADC filters, battery percent and the vendor level 0..9
 *
 *   host_drv <05_BOARD.bin> <crc4-vectors.txt>
 * Exit code 0 when everything passes.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "drivers.h"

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

/* ---- CRC4 ------------------------------------------------------------------- */

/* 0x28A7A0 instruction by instruction: sp+0..7 bytes, r1 = bit count */
static uint32_t crc4_model(uint32_t r0, uint32_t r1)
{
	uint8_t s[8] = { 0 };
	uint32_t r2, r3;

	while (r1 != 0) {			/* 0x28A7F2 cmp r1, #0; bne */
		r1 -= 1;			/* 0x28A7AC */
		r2 = 1U << r1;			/* 0x28A7AE..0x28A7B0 */
		r2 &= r0;			/* 0x28A7B2 */
		r3 = s[7];			/* 0x28A7B6 */
		r2 >>= r1;			/* 0x28A7B8 */
		r2 ^= r3;			/* 0x28A7BA */
		s[0] = (uint8_t)r2;		/* 0x28A7BE */
		s[1] = s[4];			/* 0x28A7C0..0x28A7C2 */
		r2 = s[7];			/* 0x28A7C4 */
		r3 = s[5];			/* 0x28A7C6 */
		s[2] = (uint8_t)(r2 ^ r3);	/* 0x28A7C8..0x28A7CC */
		s[3] = s[6];			/* 0x28A7CE..0x28A7D0 */
		s[4] = s[0] & 1;		/* 0x28A7D2..0x28A7D8 */
		s[5] = s[1] & 1;
		s[6] = s[2] & 1;
		s[7] = s[3] & 1;
	}
	return (uint32_t)(s[7] << 3 | s[6] << 2 | s[5] << 1 | s[4]) & 0xF;
}

static void test_crc4(const char *vec_path)
{
	uint32_t reg, data, v, bad = 0, i;
	FILE *f = fopen(vec_path, "w");

	for (reg = 0; reg < 16; reg++)
		for (data = 0; data <= ANA_DATA_MASK; data++) {
			v = reg << 18 | data << 4;
			if (ana_crc4(v, 23) != crc4_model(v, 23))
				bad++;
		}
	CHECK(bad == 0, "crc4: %u of %u values differ from the model", bad, 16U << 14);
	CHECK(ana_crc4(0, 23) == 0, "crc4 of 0");
	for (i = 0; i < 32; i++)
		CHECK(ana_crc4(0x5A5A5A5AU, i) == crc4_model(0x5A5A5A5AU, i), "crc4 n=%u", i);
	/* write frame layout: reg [21:18], data [17:4], crc [3:0] */
	v = ana_write_frame(0xD, 0x10);
	CHECK((v >> 18) == 0xD && (v >> 4 & 0x3FFF) == 0x10 &&
	      (v & 0xF) == crc4_model(0xD << 18 | 0x10 << 4, 23), "frame reg d data 10: %06x", v);
	v = ana_write_frame(0x1F, 0xFFFFF);
	CHECK(v >> 22 == 0 && (v >> 18) == 0xF && (v >> 4 & 0x3FFF) == 0x3FFF,
	      "frame fields masked: %06x", v);
	if (!f) {
		CHECK(0, "cannot write %s", vec_path);
		return;
	}
	/* vectors for check_crc4.py: every register with a spread of data
	 * values, plus other bit counts */
	srand(1052);
	for (reg = 0; reg < 16; reg++)
		for (i = 0; i < 40; i++) {
			data = i < 2 ? i * ANA_DATA_MASK : (uint32_t)rand() & ANA_DATA_MASK;
			v = reg << 18 | data << 4;
			fprintf(f, "%u %u %u\n", v, 23U, ana_crc4(v, 23));
		}
	for (i = 1; i <= 32; i++)
		fprintf(f, "%u %u %u\n", 0xC3A5F00FU, i, ana_crc4(0xC3A5F00FU, i));
	fclose(f);
}

/* ---- RTC fields ---------------------------------------------------------------- */

static void test_rtc_fields(void)
{
	struct caltime t = { 2026, 11, 10, 12, 34, 56, 2 }, u;
	uint32_t r[3], s, i;

	rtc_cal_to_regs(&t, r);
	/* by hand from the vendor layout (0x22E8CE): reg 0 = 56 | 34 << 6,
	 * reg 1 = 12 | 10 << 5 | 2 << 10, reg 2 = 11 | 26 << 4 */
	CHECK(r[0] == 0x8B8 && r[1] == 0x94C && r[2] == 0x1AB, "regs %x %x %x", r[0], r[1], r[2]);
	rtc_regs_to_cal(r, &u);
	CHECK(!memcmp(&t, &u, sizeof(t)), "round trip 2026-11-10 12:34:56");
	r[0] = 0x3FFF;
	r[1] = 0x3FFF;
	r[2] = 0x3FFF;
	rtc_regs_to_cal(r, &u);
	CHECK(u.sec == 63 && u.min == 63 && u.hour == 31 && u.day == 31 && u.wday == 7 &&
	      u.month == 15 && u.year == 2127, "all ones decode to field maxima");
	CHECK(!cal_valid(&u), "all ones is not a valid time");
	r[0] = r[1] = r[2] = 0;
	rtc_regs_to_cal(r, &u);
	CHECK(u.year == 2000 && u.month == 0 && !cal_valid(&u), "all zero: month 0, not valid");
	for (i = 0, s = 0; i < 20000; i++, s += 199999) {
		cal_from_seconds(s % (128U * 365 * 86400), &t);
		rtc_cal_to_regs(&t, r);
		rtc_regs_to_cal(r, &u);
		if (memcmp(&t, &u, sizeof(t)))
			break;
	}
	CHECK(i == 20000, "round trip of 20000 times, failed at %u", i);
}

/* ---- keys ------------------------------------------------------------------------ */

static uint32_t rd16(const uint8_t *p)
{
	return p[0] | p[1] << 8;
}

static void test_key_board(const char *board_path)
{
	static const struct { uint16_t lo, hi; uint8_t code; } want[6] = {
		{ 468, 538, 0 }, { 205, 275, 1 }, { 0, 70, 2 },
		{ 727, 797, 3 }, { 1020, 1090, 4 }, { 135, 205, 5 },
	};
	struct key_board kb;
	uint8_t b[832];
	FILE *f = fopen(board_path, "rb");
	uint32_t i, mv, code;

	CHECK(f && fread(b, 1, sizeof(b), f) == sizeof(b), "read %s", board_path);
	if (f)
		fclose(f);
	CHECK(!memcmp(b + 0xD0, board_key, BOARD_KEY_LEN), "board_key = BOARD +0xD0");
#if BT
	{
		static const struct { const char *name; uint32_t off; } sec[] = {
			{ "bt", 0x50 }, { "sys", 0xB4 }, { "gpio", 0xC6 }, { "key", 0xD0 },
			{ "led", 0x14C }, { "pinlist", 0x2D0 },
		};
		uint32_t off = 0;

		for (i = 0; i < 6; i++)
			CHECK(board_find_section(b, sec[i].name, &off) == 0 && off == sec[i].off,
			      "BOARD section %s at %#x (%#x)", sec[i].name, sec[i].off, off);
		CHECK(board_find_section(b, "bt", &off) == 0 && b[off + BOARD_BT_TRIM] == 0x55 &&
		      b[off + BOARD_BT_ROLE] == 0, "bt record: trim 0x55, role 0");
		CHECK(board_find_section(b, "b", &off) < 0 && board_find_section(b, "btx", &off) < 0 &&
		      board_find_section(b, "pinlistx", &off) < 0 && board_find_section(b, "", &off) < 0,
		      "names: whole names only (as 0x22F4BC)");
	}
#endif
	for (i = 0; i < 9; i++)
		CHECK(board_sys[i] == rd16(b + 0xB4 + 2 * i), "board_sys[%u]", i);
	CHECK(key_board_parse(board_key, BOARD_KEY_LEN, &kb) == 0, "parse");
	CHECK(kb.adc_pin == 0x36 && kb.n == 6 && kb.lo_mv == 0 && kb.hi_mv == 1090,
	      "header: pin %x n %u %u..%u", kb.adc_pin, kb.n, kb.lo_mv, kb.hi_mv);
	CHECK(kb.gpio_n == 1 && kb.gpio_pin == 0x38 && kb.gpio_level == 1 && kb.gpio_code == 6,
	      "gpio key %u %x %u %u", kb.gpio_n, kb.gpio_pin, kb.gpio_level, kb.gpio_code);
	for (i = 0; i < 6; i++)
		CHECK(kb.k[i].min_mv == want[i].lo && kb.k[i].max_mv == want[i].hi &&
		      kb.k[i].code == want[i].code, "window %u", i);
	CHECK(key_board_parse(board_key, 0x30, &kb) < 0, "short section refused");

	key_board_parse(board_key, BOARD_KEY_LEN, &kb);
	for (i = 0; i < 6; i++) {
		CHECK(key_classify(&kb, want[i].lo) == want[i].code ||
		      (want[i].lo == 205 && key_classify(&kb, 205) == 1), "low edge %u", i);
		CHECK(key_classify(&kb, want[i].hi) == want[i].code ||
		      (want[i].hi == 205 && key_classify(&kb, 205) == 1), "high edge %u", i);
		CHECK(key_classify(&kb, (want[i].lo + want[i].hi) / 2) == want[i].code, "mid %u", i);
	}
	CHECK(key_classify(&kb, 205) == 1, "205 mV goes to the earlier entry, code 1");
	/* every value: gaps give none, the class is the first window holding it */
	for (mv = 0; mv <= 3500; mv++) {
		uint32_t exp = KEY_NONE;

		if (mv <= 1090)
			for (i = 0; i < 6; i++)
				if (want[i].lo <= mv && mv <= want[i].hi) {
					exp = want[i].code;
					break;
				}
		code = key_classify(&kb, mv);
		if (code != exp) {
			CHECK(0, "classify %u mV: %u, want %u", mv, code, exp);
			break;
		}
	}
	CHECK(key_classify(&kb, 71) == KEY_NONE && key_classify(&kb, 300) == KEY_NONE &&
	      key_classify(&kb, 1091) == KEY_NONE && key_classify(&kb, 3300) == KEY_NONE,
	      "gaps and idle level");
}

struct run {
	struct key_track t;
	uint32_t now;
	struct key_ev ev[64];
	uint32_t n;
};

static void feed(struct run *r, uint32_t code, uint32_t scans)
{
	struct key_ev e[3];
	uint32_t i, k, n;

	for (i = 0; i < scans; i++) {
		n = key_track_step(&r->t, code, r->now, e);
		CHECK(n <= 3, "at most 3 events");
		for (k = 0; k < n && r->n < 64; k++)
			r->ev[r->n++] = e[k];
		r->now += 20;
	}
}

static void test_key_track(void)
{
	struct run r;
	uint32_t i;

	/* held at the start, then released: nothing; then a short press */
	memset(&r, 0, sizeof(r));
	key_track_init(&r.t);
	feed(&r, 6, 200);			/* 4 s held from the start */
	CHECK(r.n == 0, "held at start: %u events", r.n);
	feed(&r, KEY_NONE, 5);
	CHECK(r.n == 0, "release of a key held at start: %u events", r.n);
	feed(&r, 6, 5);				/* 100 ms */
	feed(&r, KEY_NONE, 5);
	CHECK(r.n == 2 && r.ev[0].type == KEY_PRESS && r.ev[0].code == 6 &&
	      r.ev[1].type == KEY_RELEASE && r.ev[1].held_ms == 100,
	      "short press: n %u, held %u", r.n, r.n > 1 ? r.ev[1].held_ms : 0);

	/* not pressed at the start: armed at once; long press and repeats */
	memset(&r, 0, sizeof(r));
	key_track_init(&r.t);
	feed(&r, KEY_NONE, 3);
	feed(&r, 3, 150);			/* 3 s */
	feed(&r, KEY_NONE, 3);
	CHECK(r.n >= 3 && r.ev[0].type == KEY_PRESS && r.ev[1].type == KEY_LONG &&
	      r.ev[1].held_ms == 2000, "long after 2000 ms (n %u, held %u)", r.n,
	      r.n > 1 ? r.ev[1].held_ms : 0);
	/* the press is taken at t = 80 ms, the long press at 2080, repeats
	 * due at 2330, 2580, 2830 (seen at the next 20 ms scan, the schedule
	 * does not drift); the release is taken at 3080 */
	for (i = 2; i + 1 < r.n; i++)
		CHECK(r.ev[i].type == KEY_REPEAT && r.ev[i].held_ms >= 2000 + 250 * (i - 1) &&
		      r.ev[i].held_ms < 2000 + 250 * (i - 1) + 20,
		      "repeat %u held %u", i, r.ev[i].held_ms);
	CHECK(r.n == 6 && r.ev[5].type == KEY_RELEASE, "3 repeats then release (n %u)", r.n);

	/* bounce: alternating readings never settle */
	memset(&r, 0, sizeof(r));
	key_track_init(&r.t);
	feed(&r, KEY_NONE, 3);
	for (i = 0; i < 50; i++) {
		feed(&r, 0, 1);
		feed(&r, KEY_NONE, 1);
	}
	CHECK(r.n == 0, "bouncing reading: %u events", r.n);
	/* one scan of noise inside a press does not release it */
	feed(&r, 0, 5);
	feed(&r, 4, 1);
	feed(&r, 0, 5);
	feed(&r, KEY_NONE, 2);
	CHECK(r.n == 2 && r.ev[0].type == KEY_PRESS && r.ev[1].type == KEY_RELEASE &&
	      r.ev[1].code == 0, "single noisy scan ignored (n %u)", r.n);

	/* straight from one key to another */
	memset(&r, 0, sizeof(r));
	key_track_init(&r.t);
	feed(&r, KEY_NONE, 2);
	feed(&r, 1, 10);
	feed(&r, 5, 10);
	feed(&r, KEY_NONE, 2);
	CHECK(r.n == 4 && r.ev[0].type == KEY_PRESS && r.ev[0].code == 1 &&
	      r.ev[1].type == KEY_RELEASE && r.ev[1].code == 1 &&
	      r.ev[2].type == KEY_PRESS && r.ev[2].code == 5 &&
	      r.ev[3].type == KEY_RELEASE && r.ev[3].code == 5, "key 1 to key 5 (n %u)", r.n);
}

/* ---- what a key does (Bluetooth stage 5) ------------------------------------------------- */

static const char *const act_names[] = {
	"none", "reset", "power off", "status", "pair", "bright up", "bright down", "mode next",
	"mode prev", "anim next", "anim prev", "12/24 h", "colour", "vol up", "vol down", "play",
	"pause", "next", "prev", "menu", "menu minus", "menu plus", "menu ok", "menu back",
	"snooze", "alarm stop",
};
#define ACTS (sizeof(act_names) / sizeof(act_names[0]))

/* code, type, held, avrcp, playing, off, expected */
static const struct {
	uint8_t code, type;
	uint16_t held;
	uint8_t avrcp, playing, off, act;
} key_cases[] = {
	/* AVRCP down: as before stage 5 */
	{ KEY_CODE_POWER, KEY_PRESS, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_POWER, KEY_LONG, 2000, 0, 0, 0, KA_POWER_OFF },
	{ KEY_CODE_POWER, KEY_RELEASE, 100, 0, 0, 0, KA_NONE },
	{ KEY_CODE_STATUS, KEY_PRESS, 0, 0, 0, 0, KA_STATUS },
	{ KEY_CODE_STATUS, KEY_LONG, 2000, 0, 0, 0, KA_MENU },
	{ KEY_CODE_STATUS, KEY_REPEAT, 2250, 0, 0, 0, KA_NONE },
	{ KEY_CODE_STATUS, KEY_REPEAT, 5999, 0, 0, 0, KA_NONE },
	{ KEY_CODE_STATUS, KEY_REPEAT, 6000, 0, 0, 0, KA_PAIR },
	{ KEY_CODE_STATUS, KEY_REPEAT, 9000, 0, 0, 0, KA_PAIR },
	{ KEY_CODE_STATUS, KEY_RELEASE, 100, 0, 0, 0, KA_NONE },
	{ KEY_CODE_UP, KEY_PRESS, 0, 0, 0, 0, KA_BRIGHT_UP },
	{ KEY_CODE_UP, KEY_LONG, 2000, 0, 0, 0, KA_NONE },
	{ KEY_CODE_UP, KEY_REPEAT, 2250, 0, 0, 0, KA_BRIGHT_UP },
	{ KEY_CODE_UP, KEY_RELEASE, 100, 0, 0, 0, KA_NONE },
	{ KEY_CODE_DOWN, KEY_PRESS, 0, 0, 0, 0, KA_BRIGHT_DOWN },
	{ KEY_CODE_DOWN, KEY_LONG, 2000, 0, 0, 0, KA_NONE },
	{ KEY_CODE_DOWN, KEY_REPEAT, 2500, 0, 0, 0, KA_BRIGHT_DOWN },
	{ KEY_CODE_DOWN, KEY_RELEASE, 3000, 0, 0, 0, KA_NONE },
	{ KEY_CODE_MODE, KEY_PRESS, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_MODE, KEY_RELEASE, 1999, 0, 0, 0, KA_MODE_NEXT },
	{ KEY_CODE_MODE, KEY_LONG, 2000, 0, 0, 0, KA_MODE_PREV },
	{ KEY_CODE_MODE, KEY_REPEAT, 2250, 0, 0, 0, KA_NONE },
	{ KEY_CODE_MODE, KEY_RELEASE, 2000, 0, 0, 0, KA_NONE },
	{ KEY_CODE_ANIM, KEY_PRESS, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_ANIM, KEY_RELEASE, 80, 0, 0, 0, KA_ANIM_NEXT },
	{ KEY_CODE_ANIM, KEY_LONG, 2000, 0, 0, 0, KA_ANIM_PREV },
	{ KEY_CODE_ANIM, KEY_RELEASE, 2600, 0, 0, 0, KA_NONE },
	{ KEY_CODE_PLAY, KEY_PRESS, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_PLAY, KEY_RELEASE, 300, 0, 0, 0, KA_HOUR12 },
	{ KEY_CODE_PLAY, KEY_RELEASE, 300, 0, 1, 0, KA_HOUR12 },
	{ KEY_CODE_PLAY, KEY_LONG, 2000, 0, 0, 0, KA_COLOUR },
	{ KEY_CODE_PLAY, KEY_RELEASE, 2100, 0, 0, 0, KA_NONE },
	{ 7, KEY_PRESS, 0, 0, 0, 0, KA_NONE },
	{ 7, KEY_RELEASE, 100, 1, 0, 0, KA_NONE },
	/* AVRCP up (D3): volume, play / pause, next / previous (D4 a) */
	{ KEY_CODE_POWER, KEY_LONG, 2000, 1, 1, 0, KA_POWER_OFF },
	{ KEY_CODE_STATUS, KEY_PRESS, 0, 1, 1, 0, KA_STATUS },
	{ KEY_CODE_STATUS, KEY_LONG, 2000, 1, 0, 0, KA_MENU },
	{ KEY_CODE_STATUS, KEY_REPEAT, 6010, 1, 1, 0, KA_PAIR },
	{ KEY_CODE_UP, KEY_PRESS, 0, 1, 0, 0, KA_VOL_UP },
	{ KEY_CODE_UP, KEY_LONG, 2000, 1, 0, 0, KA_VOL_UP },
	{ KEY_CODE_UP, KEY_REPEAT, 2250, 1, 1, 0, KA_VOL_UP },
	{ KEY_CODE_UP, KEY_RELEASE, 100, 1, 0, 0, KA_NONE },
	{ KEY_CODE_UP, KEY_RELEASE, 2600, 1, 1, 0, KA_NONE },
	{ KEY_CODE_DOWN, KEY_PRESS, 0, 1, 1, 0, KA_VOL_DOWN },
	{ KEY_CODE_DOWN, KEY_LONG, 2000, 1, 1, 0, KA_VOL_DOWN },
	{ KEY_CODE_DOWN, KEY_REPEAT, 2500, 1, 0, 0, KA_VOL_DOWN },
	{ KEY_CODE_DOWN, KEY_RELEASE, 50, 1, 0, 0, KA_NONE },
	{ KEY_CODE_MODE, KEY_PRESS, 0, 1, 0, 0, KA_NONE },
	{ KEY_CODE_MODE, KEY_RELEASE, 120, 1, 0, 0, KA_MODE_NEXT },
	{ KEY_CODE_MODE, KEY_LONG, 2000, 1, 0, 0, KA_MODE_PREV },
	{ KEY_CODE_MODE, KEY_RELEASE, 2300, 1, 0, 0, KA_NONE },
	{ KEY_CODE_ANIM, KEY_PRESS, 0, 1, 1, 0, KA_NONE },
	{ KEY_CODE_ANIM, KEY_RELEASE, 120, 1, 1, 0, KA_NEXT },
	{ KEY_CODE_ANIM, KEY_LONG, 2000, 1, 1, 0, KA_PREV },
	{ KEY_CODE_ANIM, KEY_REPEAT, 2250, 1, 1, 0, KA_NONE },
	{ KEY_CODE_ANIM, KEY_RELEASE, 2300, 1, 1, 0, KA_NONE },
	{ KEY_CODE_PLAY, KEY_PRESS, 0, 1, 1, 0, KA_NONE },
	{ KEY_CODE_PLAY, KEY_RELEASE, 150, 1, 1, 0, KA_PAUSE },
	{ KEY_CODE_PLAY, KEY_RELEASE, 150, 1, 0, 0, KA_PLAY },
	{ KEY_CODE_PLAY, KEY_LONG, 2000, 1, 1, 0, KA_COLOUR },
	{ KEY_CODE_PLAY, KEY_REPEAT, 2250, 1, 1, 0, KA_NONE },
	{ KEY_CODE_PLAY, KEY_RELEASE, 2400, 1, 0, 0, KA_NONE },
	/* the charge-off page: only a power key press (a reset) */
	{ KEY_CODE_POWER, KEY_PRESS, 0, 0, 0, 1, KA_RESET },
	{ KEY_CODE_POWER, KEY_PRESS, 0, 1, 1, 1, KA_RESET },
	{ KEY_CODE_POWER, KEY_LONG, 2000, 0, 0, 1, KA_NONE },
	{ KEY_CODE_STATUS, KEY_PRESS, 0, 0, 0, 1, KA_NONE },
	{ KEY_CODE_UP, KEY_PRESS, 0, 1, 0, 1, KA_NONE },
	{ KEY_CODE_PLAY, KEY_RELEASE, 100, 1, 1, 1, KA_NONE },
};

static void test_key_action(void)
{
	struct key_ctx c;
	struct run r;
	uint32_t i, a, v, steps = 0, at[16], k, want_up, want_down;

	memset(&c, 0, sizeof(c));
	for (i = 0; i < sizeof(key_cases) / sizeof(key_cases[0]); i++) {
		c.avrcp = key_cases[i].avrcp;
		c.playing = key_cases[i].playing;
		c.off = key_cases[i].off;
		a = key_action(key_cases[i].code, key_cases[i].type, key_cases[i].held, &c);
		CHECK(a == key_cases[i].act, "key %u type %u held %u avrcp %u playing %u off %u: %s, "
		      "expected %s", key_cases[i].code, key_cases[i].type, key_cases[i].held,
		      key_cases[i].avrcp, key_cases[i].playing, key_cases[i].off,
		      act_names[a < ACTS ? a : 0], act_names[key_cases[i].act]);
	}

	/* plus held 3 s with AVRCP up, through the key state machine: a step
	 * at the press, at 2 s (the long press) and at every repeat (2250,
	 * 2500, 2750 after the press), none twice in one scan */
	memset(&r, 0, sizeof(r));
	key_track_init(&r.t);
	feed(&r, KEY_NONE, 3);
	feed(&r, KEY_CODE_UP, 150);
	feed(&r, KEY_NONE, 3);
	c.avrcp = 1;
	c.playing = 0;
	c.off = 0;
	for (i = 0; i < r.n; i++) {
		a = key_action(r.ev[i].code, r.ev[i].type, r.ev[i].held_ms, &c);
		if (a == KA_VOL_UP && steps < 16)
			at[steps++] = r.ev[i].held_ms;
	}
	CHECK(steps == 5 && at[0] == 0 && at[1] == 2000 && at[2] >= 2250 && at[2] < 2270 &&
	      at[3] >= 2500 && at[3] < 2520 && at[4] >= 2750 && at[4] < 2770,
	      "plus held 3 s: %u steps at %u, %u, %u, %u, %u ms", steps, at[0], steps > 1 ? at[1] : 0,
	      steps > 2 ? at[2] : 0, steps > 3 ? at[3] : 0, steps > 4 ? at[4] : 0);
	/* the same hold with AVRCP down: brightness at the press and the repeats only */
	c.avrcp = 0;
	for (i = 0, steps = 0; i < r.n; i++)
		if (key_action(r.ev[i].code, r.ev[i].type, r.ev[i].held_ms, &c) == KA_BRIGHT_UP)
			steps++;
	CHECK(steps == 4, "plus held 3 s without AVRCP: %u brightness steps (press and 3 repeats)",
	      steps);

	/* the volume key step: the next multiple of 4 strictly above / below */
	for (v = 0; v <= 100; v++) {
		want_up = 100;
		for (k = 0; k <= 100; k += 4)
			if (k > v) {
				want_up = k;
				break;
			}
		want_down = 0;
		for (k = 100; k > 0; k -= 4)
			if (k - 4 < v) {
				want_down = k - 4;
				break;
			}
		if (vol_key_step(v, 1) != want_up || vol_key_step(v, 0) != want_down) {
			CHECK(0, "volume %u: up %u (want %u), down %u (want %u)", v, vol_key_step(v, 1),
			      want_up, vol_key_step(v, 0), want_down);
			break;
		}
	}
	CHECK(vol_key_step(30, 1) == 32 && vol_key_step(32, 1) == 36 && vol_key_step(31, 0) == 28 &&
	      vol_key_step(32, 0) == 28 && vol_key_step(1, 0) == 0 && vol_key_step(0, 0) == 0 &&
	      vol_key_step(100, 1) == 100 && vol_key_step(99, 1) == 100 && vol_key_step(100, 0) == 96 &&
	      vol_key_step(130, 1) == 100, "volume steps 30 up 32, 32 up 36, 31 and 32 down 28, ends kept");
	for (v = 0, k = 0; v < 100 && k < 30; k++)
		v = vol_key_step(v, 1);
	CHECK(v == 100 && k == 25, "0 to 100 in 25 presses (%u)", k);
	for (k = 0; v > 0 && k < 30; k++)
		v = vol_key_step(v, 0);
	CHECK(v == 0 && k == 25, "100 to 0 in 25 presses (%u)", k);

	/* the phone's change after a fine volume: to the key step next to it, as a key press */
	CHECK(vol_phone_step(41, 36) == 40 && vol_phone_step(41, 44) == 44 && vol_phone_step(43, 48) == 44 &&
	      vol_phone_step(43, 40) == 40, "phone after 41: 36 and 44 give 40 and 44; after 43: 48 and 40 give 44 and 40 (the Pixel's steps)");
	CHECK(vol_phone_step(41, 42) == 44 && vol_phone_step(41, 52) == 44 && vol_phone_step(41, 53) == 53 &&
	      vol_phone_step(41, 32) == 40 && vol_phone_step(41, 31) == 31 && vol_phone_step(41, 41) == 41,
	      "phone after 41: a small step goes to the key step too, up to 4 dB past it, a longer jump is kept, no change kept");
	CHECK(vol_phone_step(40, 36) == 36 && vol_phone_step(40, 41) == 41 && vol_phone_step(0, 3) == 3 &&
	      vol_phone_step(100, 99) == 99, "phone after a key step: kept as it is");
	CHECK(vol_phone_step(98, 100) == 100 && vol_phone_step(98, 130) == 100 && vol_phone_step(2, 0) == 0 &&
	      vol_phone_step(1, 2) == 4 && vol_phone_step(99, 90) == 96 && vol_phone_step(130, 90) == 90,
	      "phone after a fine volume at the ends: 100 and 0 kept, above 100 taken as 100");
	{
		uint32_t bad = 0, to, r, c;

		for (v = 0; v <= 100; v++)
			for (to = 0; to <= 100; to++) {
				r = vol_phone_step(v, to);
				if (!(v % 4) || to == v) {
					bad += r != to;
					continue;
				}
				c = vol_key_step(v, to > v);
				bad += r != c && r != to;		/* the key step or the phone's own value */
				bad += (r > v) != (to > v);		/* never against the phone's direction */
				bad += r == to && to != c && (to > v ? to <= c + 8 : to + 8 >= c);	/* kept only past 4 dB */
			}
		CHECK(bad == 0, "phone step: every pair 0..100: the key step in the phone's direction or the phone's own value past 4 dB (%u wrong)",
		      bad);
	}
}

/* ---- plan 12: a ringing alarm and the alarm menu ------------------------------------------ */

/* code, type, held, menu, ring, held_ring, pair_sent, off, avrcp, expected */
static const struct {
	uint8_t code, type;
	uint16_t held;
	uint8_t menu, ring, held_ring, pair_sent, off, avrcp, act;
} alarm_cases[] = {
	/* ringing (D4): the press of the clock key snoozes, of any other key stops */
	{ KEY_CODE_STATUS, KEY_PRESS, 0, 0, 1, 0, 0, 0, 0, KA_SNOOZE },
	{ KEY_CODE_STATUS, KEY_PRESS, 0, 0, 1, 0, 0, 0, 1, KA_SNOOZE },
	{ KEY_CODE_UP, KEY_PRESS, 0, 0, 1, 0, 0, 0, 0, KA_ALARM_STOP },
	{ KEY_CODE_UP, KEY_PRESS, 0, 0, 1, 0, 0, 0, 1, KA_ALARM_STOP },
	{ KEY_CODE_DOWN, KEY_PRESS, 0, 0, 1, 0, 0, 0, 0, KA_ALARM_STOP },
	{ KEY_CODE_PLAY, KEY_PRESS, 0, 0, 1, 0, 0, 0, 1, KA_ALARM_STOP },
	{ KEY_CODE_ANIM, KEY_PRESS, 0, 0, 1, 0, 0, 0, 0, KA_ALARM_STOP },
	{ KEY_CODE_MODE, KEY_PRESS, 0, 0, 1, 0, 0, 0, 0, KA_ALARM_STOP },
	{ KEY_CODE_POWER, KEY_PRESS, 0, 0, 1, 0, 0, 0, 0, KA_ALARM_STOP },
	{ 7, KEY_PRESS, 0, 0, 1, 0, 0, 0, 0, KA_ALARM_STOP },
	/* a ring over the menu (it closes the menu): the ring map */
	{ KEY_CODE_STATUS, KEY_PRESS, 0, 1, 1, 0, 0, 0, 0, KA_SNOOZE },
	{ KEY_CODE_ANIM, KEY_PRESS, 0, 1, 1, 0, 0, 0, 0, KA_ALARM_STOP },
	/* ringing on the charge-off page: the same; the power key held does nothing there */
	{ KEY_CODE_STATUS, KEY_PRESS, 0, 0, 1, 0, 0, 1, 0, KA_SNOOZE },
	{ KEY_CODE_POWER, KEY_PRESS, 0, 0, 1, 0, 0, 1, 0, KA_ALARM_STOP },
	{ KEY_CODE_POWER, KEY_LONG, 2000, 0, 1, 1, 0, 1, 0, KA_NONE },
	/* only the press counts while ringing */
	{ KEY_CODE_STATUS, KEY_RELEASE, 100, 0, 1, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_STATUS, KEY_LONG, 2000, 0, 1, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_UP, KEY_REPEAT, 2250, 0, 1, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_POWER, KEY_LONG, 2000, 0, 1, 0, 0, 0, 0, KA_POWER_OFF },
	/* the rest of a press that went down in a ring (the ring is over) */
	{ KEY_CODE_STATUS, KEY_LONG, 2000, 0, 0, 1, 0, 0, 0, KA_NONE },
	{ KEY_CODE_STATUS, KEY_REPEAT, 6000, 0, 0, 1, 0, 0, 0, KA_NONE },
	{ KEY_CODE_STATUS, KEY_RELEASE, 300, 0, 0, 1, 0, 0, 0, KA_NONE },
	{ KEY_CODE_UP, KEY_REPEAT, 2250, 0, 0, 1, 0, 0, 0, KA_NONE },
	{ KEY_CODE_ANIM, KEY_RELEASE, 100, 0, 0, 1, 0, 0, 1, KA_NONE },
	{ KEY_CODE_POWER, KEY_LONG, 2000, 0, 0, 1, 0, 0, 0, KA_POWER_OFF },
	{ KEY_CODE_POWER, KEY_LONG, 2000, 0, 0, 1, 0, 1, 0, KA_NONE },
	/* the menu (3.4): minus / plus on the press and the repeats, a short clock
	 * key confirms, the sun key goes back; AVRCP up changes nothing */
	{ KEY_CODE_UP, KEY_PRESS, 0, 1, 0, 0, 0, 0, 0, KA_MENU_PLUS },
	{ KEY_CODE_UP, KEY_PRESS, 0, 1, 0, 0, 0, 0, 1, KA_MENU_PLUS },
	{ KEY_CODE_UP, KEY_LONG, 2000, 1, 0, 0, 0, 0, 1, KA_NONE },
	{ KEY_CODE_UP, KEY_REPEAT, 2250, 1, 0, 0, 0, 0, 0, KA_MENU_PLUS },
	{ KEY_CODE_UP, KEY_RELEASE, 100, 1, 0, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_DOWN, KEY_PRESS, 0, 1, 0, 0, 0, 0, 1, KA_MENU_MINUS },
	{ KEY_CODE_DOWN, KEY_REPEAT, 3000, 1, 0, 0, 0, 0, 0, KA_MENU_MINUS },
	{ KEY_CODE_STATUS, KEY_PRESS, 0, 1, 0, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_STATUS, KEY_RELEASE, 1999, 1, 0, 0, 0, 0, 0, KA_MENU_OK },
	{ KEY_CODE_STATUS, KEY_RELEASE, 2000, 1, 0, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_STATUS, KEY_LONG, 2000, 1, 0, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_STATUS, KEY_REPEAT, 5750, 1, 0, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_STATUS, KEY_REPEAT, 6000, 1, 0, 0, 0, 0, 0, KA_PAIR },
	{ KEY_CODE_STATUS, KEY_REPEAT, 6250, 1, 0, 0, 1, 0, 0, KA_NONE },
	{ KEY_CODE_STATUS, KEY_REPEAT, 6000, 0, 0, 0, 1, 0, 0, KA_NONE },
	{ KEY_CODE_ANIM, KEY_PRESS, 0, 1, 0, 0, 0, 0, 1, KA_MENU_BACK },
	{ KEY_CODE_ANIM, KEY_RELEASE, 100, 1, 0, 0, 0, 0, 1, KA_NONE },
	{ KEY_CODE_ANIM, KEY_LONG, 2000, 1, 0, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_PLAY, KEY_PRESS, 0, 1, 0, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_PLAY, KEY_RELEASE, 100, 1, 0, 0, 0, 0, 1, KA_NONE },
	{ KEY_CODE_MODE, KEY_RELEASE, 100, 1, 0, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_POWER, KEY_PRESS, 0, 1, 0, 0, 0, 0, 0, KA_NONE },
	{ KEY_CODE_POWER, KEY_LONG, 2000, 1, 0, 0, 0, 0, 0, KA_POWER_OFF },
};

/* during a pause (snooze, unanswered; review 2026-11-14, as the stock): the press of any key but
 * the clock key stops the alarm and is consumed; the clock key as usual; the charge-off page as
 * before (the power key resets). code, type, held, menu, off, avrcp, expected */
static const struct {
	uint8_t code, type;
	uint16_t held;
	uint8_t menu, off, avrcp, act;
} pause_cases[] = {
	{ KEY_CODE_UP, KEY_PRESS, 0, 0, 0, 0, KA_ALARM_STOP },
	{ KEY_CODE_UP, KEY_PRESS, 0, 0, 0, 1, KA_ALARM_STOP },
	{ KEY_CODE_DOWN, KEY_PRESS, 0, 0, 0, 0, KA_ALARM_STOP },
	{ KEY_CODE_PLAY, KEY_PRESS, 0, 0, 0, 1, KA_ALARM_STOP },
	{ KEY_CODE_ANIM, KEY_PRESS, 0, 0, 0, 0, KA_ALARM_STOP },
	{ KEY_CODE_MODE, KEY_PRESS, 0, 0, 0, 0, KA_ALARM_STOP },
	{ KEY_CODE_POWER, KEY_PRESS, 0, 0, 0, 0, KA_ALARM_STOP },
	{ KEY_CODE_UP, KEY_PRESS, 0, 1, 0, 0, KA_ALARM_STOP },
	{ KEY_CODE_ANIM, KEY_PRESS, 0, 1, 0, 0, KA_ALARM_STOP },
	{ KEY_CODE_STATUS, KEY_PRESS, 0, 0, 0, 0, KA_STATUS },
	{ KEY_CODE_STATUS, KEY_LONG, 2000, 0, 0, 0, KA_MENU },
	{ KEY_CODE_STATUS, KEY_REPEAT, 6000, 1, 0, 0, KA_PAIR },
	{ KEY_CODE_STATUS, KEY_RELEASE, 300, 1, 0, 0, KA_MENU_OK },
	{ KEY_CODE_POWER, KEY_LONG, 2000, 0, 0, 0, KA_POWER_OFF },
	{ KEY_CODE_UP, KEY_REPEAT, 2250, 0, 0, 0, KA_BRIGHT_UP },
	{ KEY_CODE_ANIM, KEY_RELEASE, 100, 0, 0, 0, KA_ANIM_NEXT },
	{ KEY_CODE_POWER, KEY_PRESS, 0, 0, 1, 0, KA_RESET },
	{ KEY_CODE_UP, KEY_PRESS, 0, 0, 1, 0, KA_NONE },
};

/* clock.c's handling of a key event: the context, then what it keeps */
static uint32_t ctx_action(struct key_ctx *c, const struct key_ev *e, uint32_t *menu)
{
	uint32_t a;

	if (e->type == KEY_PRESS)
		c->held_ring = c->pair_sent = 0;
	c->menu = (uint8_t)*menu;
	a = key_action(e->code, e->type, e->held_ms, c);
	if (e->type == KEY_PRESS && (c->ring || a == KA_ALARM_STOP))
		c->held_ring = 1;
	if (a == KA_MENU)
		*menu = 1;
	if (a == KA_PAIR) {
		c->pair_sent = 1;
		*menu = 0;
	}
	return a;
}

static void test_key_alarm(void)
{
	struct key_ctx c;
	struct run r;
	uint32_t i, a, menu, n_menu, n_pair, n_ok, menu_at, pair_at, gap;

	memset(&c, 0, sizeof(c));
	for (i = 0; i < sizeof(alarm_cases) / sizeof(alarm_cases[0]); i++) {
		c.menu = alarm_cases[i].menu;
		c.ring = alarm_cases[i].ring;
		c.held_ring = alarm_cases[i].held_ring;
		c.pair_sent = alarm_cases[i].pair_sent;
		c.off = alarm_cases[i].off;
		c.avrcp = alarm_cases[i].avrcp;
		c.playing = 0;
		a = key_action(alarm_cases[i].code, alarm_cases[i].type, alarm_cases[i].held, &c);
		CHECK(a == alarm_cases[i].act, "alarm context: key %u type %u held %u menu %u ring %u "
		      "held_ring %u pair_sent %u off %u avrcp %u: %s, expected %s", alarm_cases[i].code,
		      alarm_cases[i].type, alarm_cases[i].held, c.menu, c.ring, c.held_ring,
		      c.pair_sent, c.off, c.avrcp, act_names[a < ACTS ? a : 0],
		      act_names[alarm_cases[i].act]);
	}

	memset(&c, 0, sizeof(c));
	for (i = 0; i < sizeof(pause_cases) / sizeof(pause_cases[0]); i++) {
		c.pause = 1;
		c.menu = pause_cases[i].menu;
		c.off = pause_cases[i].off;
		c.avrcp = pause_cases[i].avrcp;
		a = key_action(pause_cases[i].code, pause_cases[i].type, pause_cases[i].held, &c);
		CHECK(a == pause_cases[i].act, "pause: key %u type %u held %u menu %u off %u avrcp %u: %s, "
		      "expected %s", pause_cases[i].code, pause_cases[i].type, pause_cases[i].held, c.menu,
		      c.off, c.avrcp, act_names[a < ACTS ? a : 0], act_names[pause_cases[i].act]);
	}
	/* a pause: plus pressed and held 3 s stops the alarm once and nothing else (consumed) */
	memset(&r, 0, sizeof(r));
	memset(&c, 0, sizeof(c));
	key_track_init(&r.t);
	feed(&r, KEY_NONE, 3);
	feed(&r, KEY_CODE_UP, 150);
	feed(&r, KEY_NONE, 3);
	menu = n_ok = 0;
	for (i = 0; i < r.n; i++) {
		c.pause = i == 0;	/* the stop ends the pause */
		a = ctx_action(&c, &r.ev[i], &menu);
		if (i == 0)
			CHECK(a == KA_ALARM_STOP, "pause: the plus press stops the alarm");
		else if (a != KA_NONE)
			n_ok++;
	}
	CHECK(!n_ok, "pause: the rest of that press does nothing (no brightness step: %u actions)", n_ok);

	/* the clock key held 7 s through the key state machine (D6): the status page at the
	 * press, the menu at 2 s, pairing once at 6 s (the menu closes), nothing at the
	 * release; then a short press in the menu confirms. With the scans 400 ms late
	 * around 6 s (two repeats at once after the gap) pairing still comes once. */
	for (gap = 0; gap < 2; gap++) {
		memset(&r, 0, sizeof(r));
		memset(&c, 0, sizeof(c));
		key_track_init(&r.t);
		feed(&r, KEY_NONE, 3);
		feed(&r, KEY_CODE_STATUS, 290);
		if (gap) {
			r.now += 400;
			feed(&r, KEY_CODE_STATUS, 60);
		} else {
			feed(&r, KEY_CODE_STATUS, 60);
		}
		feed(&r, KEY_NONE, 3);
		menu = n_menu = n_pair = n_ok = menu_at = pair_at = 0;
		for (i = 0; i < r.n; i++) {
			a = ctx_action(&c, &r.ev[i], &menu);
			if (i == 0)
				CHECK(a == KA_STATUS, "held 7 s: the press toggles the status page (%s)",
				      act_names[a < ACTS ? a : 0]);
			n_menu += a == KA_MENU;
			n_ok += a == KA_MENU_OK;
			if (a == KA_MENU)
				menu_at = r.ev[i].held_ms;
			if (a == KA_PAIR) {
				n_pair++;
				pair_at = r.ev[i].held_ms;
			}
		}
		CHECK(n_menu == 1 && menu_at == 2000 && n_pair == 1 && pair_at >= 6000 &&
		      pair_at < (gap ? 6700U : 6270U) && !n_ok && !menu,
		      "clock key held 7 s%s: menu %u at %u ms, pairing %u at %u ms, ok %u, menu "
		      "open %u", gap ? " (scans late at 6 s)" : "", n_menu, menu_at, n_pair, pair_at,
		      n_ok, menu);
	}
	/* held 3 s: the menu stays open, the release does nothing; a short press confirms */
	memset(&r, 0, sizeof(r));
	memset(&c, 0, sizeof(c));
	key_track_init(&r.t);
	feed(&r, KEY_NONE, 3);
	feed(&r, KEY_CODE_STATUS, 150);
	feed(&r, KEY_NONE, 3);
	feed(&r, KEY_CODE_STATUS, 10);
	feed(&r, KEY_NONE, 3);
	menu = n_menu = n_pair = n_ok = 0;
	for (i = 0; i < r.n; i++) {
		a = ctx_action(&c, &r.ev[i], &menu);
		n_menu += a == KA_MENU;
		n_pair += a == KA_PAIR;
		n_ok += a == KA_MENU_OK;
	}
	CHECK(n_menu == 1 && !n_pair && n_ok == 1 && menu, "held 3 s then a short press: menu %u, "
	      "pairing %u, ok %u, menu open %u", n_menu, n_pair, n_ok, menu);
	/* a ring: the clock key pressed and held 7 s snoozes once and nothing else */
	memset(&r, 0, sizeof(r));
	memset(&c, 0, sizeof(c));
	key_track_init(&r.t);
	feed(&r, KEY_NONE, 3);
	feed(&r, KEY_CODE_STATUS, 350);
	feed(&r, KEY_NONE, 3);
	menu = n_menu = n_pair = n_ok = 0;
	for (i = 0, a = 0; i < r.n; i++) {
		c.ring = i == 0;	/* the snooze ends the ring */
		a = ctx_action(&c, &r.ev[i], &menu);
		if (i == 0)
			CHECK(a == KA_SNOOZE, "ring: the clock key press snoozes");
		else if (a != KA_NONE)
			n_ok++;
	}
	CHECK(!n_ok && !menu, "ring: the rest of the held clock key does nothing (%u actions)", n_ok);
}

/* ---- filters and battery -------------------------------------------------------------- */

static void test_battery(void)
{
	static const uint32_t a[6] = { 500, 510, 490, 900, 505, 10 };
	static const uint32_t b[4] = { 3980, 4000, 3900, 4100 };
	uint32_t mv, l;

	CHECK(filt6(a) == (500 + 510 + 490 + 505) / 4, "filt6 drops 900 and 10: %u", filt6(a));
	CHECK(filt4(b) == (3980 + 4000) / 2, "filt4 drops 3900 and 4100: %u", filt4(b));
	CHECK(bat_percent(3300, 3300, 4150) == 0 && bat_percent(3000, 3300, 4150) == 0 &&
	      bat_percent(4150, 3300, 4150) == 100 && bat_percent(4300, 3300, 4150) == 100 &&
	      bat_percent(3725, 3300, 4150) == 50 && bat_percent(3988, 3300, 4150) == 80,
	      "percent points");
	for (mv = 3000; mv <= 4400; mv++) {
		l = mv < 3300 ? 0 : (mv - 3300) * 10 / 850;
		if (l > 9)
			l = 9;
		if (bat_level9(mv, 3300, 4150) != l || bat_percent(mv, 3300, 4150) > 100 ||
		    (mv > 3300 && mv < 4150 && bat_percent(mv, 3300, 4150) !=
		     (mv - 3300) * 100 / 850)) {
			CHECK(0, "battery at %u mV", mv);
			break;
		}
	}
	CHECK(bat_percent(4000, 4150, 4150) == 0, "empty == full gives 0");
}

int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: host_drv <05_BOARD.bin> <crc4-vectors.txt>\n");
		return 2;
	}
	test_crc4(argv[2]);
	test_rtc_fields();
	test_key_board(argv[1]);
	test_key_track();
	test_key_action();
	test_key_alarm();
	test_battery();
	printf("driver logic tests: %d checks, %d failed (crc4, rtc fields, key board, "
	       "key states, key actions and volume steps, alarm keys, battery)\n", checks, failures);
	return failures ? 1 : 0;
}
