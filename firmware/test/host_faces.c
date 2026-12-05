/*
 * host_faces.c: the clock faces of plan 21 (app/clockface.c face_draw) on the host:
 * every face at many times stays inside its buffers and palette, the pixels of
 * known times (the seconds dot, the date row, the weekday, the analogue hands, the
 * binary bits), the colours from the settings, the night face red and dim and chosen
 * by face_show.
 * With a directory as argument it also writes the pictures as PPM files (every LED
 * 20 x 20 pixels with a gap): tools/faces-preview.py makes PNG files of them.
 * Exit code 0 when everything passes.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"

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

/* buffers with guard bytes round them */
struct buf {
	uint8_t g0[16];
	uint8_t pix[256];
	uint8_t g1[16];
	uint8_t pal[FACE_MAXCOL][3];
	uint8_t g2[16];
};

static uint32_t draw(struct buf *b, uint32_t face, uint32_t h, uint32_t m, uint32_t s,
		     uint32_t wday, uint32_t day, uint32_t mon, uint32_t h12,
		     const uint8_t *hrgb, const uint8_t *mrgb)
{
	struct caltime t = { 2026, (uint8_t)mon, (uint8_t)day, (uint8_t)h, (uint8_t)m,
			     (uint8_t)s, (uint8_t)wday };

	memset(b, 0xA5, sizeof(*b));
	return face_draw(b->pix, b->pal, face, &t, s, h12, hrgb, mrgb, 0);
}

static uint32_t guards_ok(const struct buf *b)
{
	uint32_t i;

	for (i = 0; i < 16; i++)
		if (b->g0[i] != 0xA5 || b->g1[i] != 0xA5 || b->g2[i] != 0xA5)
			return 0;
	return 1;
}

static uint32_t count(const struct buf *b, uint32_t idx)
{
	uint32_t i, n = 0;

	for (i = 0; i < 256; i++)
		n += b->pix[i] == idx;
	return n;
}

static void rgb_of(const struct buf *b, uint32_t x, uint32_t y, uint8_t *c)
{
	memcpy(c, b->pal[b->pix[y * 16 + x]], 3);
}

static uint32_t same_rgb(const uint8_t *a, const uint8_t *b)
{
	return !memcmp(a, b, 3);
}

static void show(const struct buf *b, const char *what)
{
	uint32_t x, y;

	printf("%s\n", what);
	for (y = 0; y < 16; y++) {
		for (x = 0; x < 16; x++)
			printf("%c", b->pix[y * 16 + x] ? "0123456789abcdef"[b->pix[y * 16 + x] & 15] : '.');
		printf("\n");
	}
}

static void test_bounds(void)
{
	struct buf b;
	uint32_t f, h, m, s, i, n, w, bad = 0, lit;

	for (f = 0; f < FACES; f++)
		for (h = 0; h < 24; h++)
			for (m = 0; m < 60; m += 7)
				for (s = 0; s < 60; s += 3) {
					w = (h + m + s) % 7;
					n = draw(&b, f, h, m, s, w, 1 + (h + s) % 28, 1 + m % 12,
						 h & 1, 0, 0);
					lit = 0;
					for (i = 0; i < 256; i++) {
						lit += b.pix[i] != 0;
						bad += b.pix[i] >= n;
					}
					bad += !guards_ok(&b) || n < 4 || n > FACE_MAXCOL || !lit;
					bad += b.pal[0][0] || b.pal[0][1] || b.pal[0][2];
				}
	CHECK(bad == 0, "faces stay inside the buffers and the palette: %u problems", bad);
	/* no valid time: the dashes of face 0 whatever the face */
	for (f = 0; f < FACES; f++) {
		struct buf c;

		memset(&b, 0xA5, sizeof(b));
		n = face_draw(b.pix, b.pal, f, 0, 5, 0, 0, 0, 0);
		face_clock_opts(c.pix, c.pal, 0, 5, 0, 0, 0, 0);
		CHECK(n == 4 && !memcmp(b.pix, c.pix, 256) && guards_ok(&b), "face %u without time", f);
	}
	CHECK(face_draw(b.pix, b.pal, FACES + 3, &(struct caltime){ 2026, 1, 1, 1, 2, 3, 4 }, 3, 0, 0, 0, 0)
	      == 4, "a face out of range draws face 0");
}

static void test_digits_and_seconds(void)
{
	struct buf a, b;
	uint32_t s, i, n, x, y, bad, seen[256] = { 0 };
	static const uint8_t at[4][2] = { { 8, 0 }, { 15, 8 }, { 7, 15 }, { 0, 7 } };

	for (s = 0; s < 4; s++) {
		draw(&b, 1, 10, 24, s * 15, 1, 16, 11, 0, 0, 0);
		CHECK(count(&b, 3) == 1 && b.pix[at[s][1] * 16 + at[s][0]] == 3,
		      "seconds dot at %u s is (%u,%u)", s * 15, at[s][0], at[s][1]);
	}
	for (s = 0, bad = 0; s < 60; s++) {
		draw(&b, 1, 10, 24, s, 1, 16, 11, 0, 0, 0);
		n = draw(&a, 0, 10, 24, s, 1, 16, 11, 0, 0, 0);
		for (i = 0, x = 99; i < 256; i++)
			if (b.pix[i] == 3)
				x = i;
		y = x == 99 ? 0 : x / 16;
		x = x % 16;
		bad += !(x == 0 || x == 15 || y == 0 || y == 15) || seen[y * 16 + x]++;
		/* the rest is face 0 without its bar */
		for (i = 0; i < 256; i++)
			if (b.pix[i] != 3 && b.pix[i] != (i >= 240 ? 0 : a.pix[i]))
				bad++;
		bad += n != 4;
	}
	CHECK(bad == 0, "seconds face: 60 different border pixels, digits as face 0, no bar");
	for (i = 0, n = 0; i < 256; i++)
		n += seen[i];
	CHECK(n == 60, "60 positions");
}

static void test_date(void)
{
	struct buf b;
	uint8_t ref[256], hc[3], mc[3], c[3];
	uint32_t i, n, x, y, bad;
	static const uint8_t red[3] = { 255, 0, 0 };

	/* 07:05, 16 November, Monday (wday 1) */
	n = draw(&b, 2, 7, 5, 9, 1, 16, 11, 0, 0, 0);
	CHECK(n == 6, "date: 6 colours");
	memset(ref, 0, 256);
	face_put3x5(ref, 0, 2, 0, 1);
	face_put3x5(ref, 4, 2, 7, 1);
	face_put3x5(ref, 8, 2, 0, 2);
	face_put3x5(ref, 12, 2, 5, 2);
	ref[3 * 16 + 7] = ref[5 * 16 + 7] = 2;
	face_put3x5(ref, 0, 8, 1, 4);
	face_put3x5(ref, 4, 8, 6, 4);
	face_put3x5(ref, 8, 8, 1, 4);
	face_put3x5(ref, 12, 8, 1, 4);
	ref[12 * 16 + 7] = 4;
	for (i = 0; i < 7; i++)
		ref[14 * 16 + 1 + 2 * i] = i == 0 ? 2 : 5;
	for (i = 0, bad = 0; i < 256; i++)
		bad += ref[i] != b.pix[i];
	CHECK(bad == 0, "date face 07:05 16.11 Monday: %u pixels differ", bad);
	if (bad)
		show(&b, "date");
	/* the weekday dot follows the day: Sunday (0) is the last */
	for (i = 0; i < 7; i++) {
		draw(&b, 2, 7, 5, 0, i, 16, 11, 0, 0, 0);
		for (x = 0, bad = 0; x < 7; x++)
			bad += b.pix[14 * 16 + 1 + 2 * x] != (x == (i + 6) % 7 ? 2 : 5);
		CHECK(bad == 0, "weekday %u lights dot %u", i, (i + 6) % 7);
	}
	/* colours: the hour colour (here by the hour, 7 = { 64, 64, 255 }), the minute colour */
	memcpy(hc, b.pal[1], 3);
	CHECK(hc[0] == 64 && hc[1] == 64 && hc[2] == 255, "hour colour by the hour: %u %u %u",
	      hc[0], hc[1], hc[2]);
	draw(&b, 2, 7, 5, 0, 1, 16, 11, 0, red, hc);
	rgb_of(&b, 1, 2, c);
	CHECK(same_rgb(c, red), "hour digits in the chosen hour colour");
	rgb_of(&b, 9, 2, mc);
	CHECK(same_rgb(mc, hc), "minute digits in the chosen minute colour");
	CHECK(b.pal[4][0] == hc[0] * 160 / 256 && b.pal[4][2] == hc[2] * 160 / 256,
	      "the date is the minute colour dimmed");
	CHECK(b.pal[5][2] == hc[2] * 24 / 256, "unlit weekdays very dim");
	/* 12 h: 15:30 shows 03:30 */
	draw(&b, 2, 15, 30, 0, 1, 16, 11, 1, 0, 0);
	memset(ref, 0, 256);
	face_put3x5(ref, 0, 2, 0, 1);
	face_put3x5(ref, 4, 2, 3, 1);
	for (y = 2; y < 7; y++)
		for (x = 0; x < 7; x++)
			bad += ref[y * 16 + x] != b.pix[y * 16 + x];
	CHECK(bad == 0, "12 h: 15:30 shows 03");
}

static void test_binary(void)
{
	struct buf b;
	uint32_t n, col, bit, ok = 1, h, m, s, x, y;
	/* 09:41:30 */
	static const uint8_t val[6] = { 0, 9, 4, 1, 3, 0 }, bits[6] = { 2, 4, 3, 4, 3, 4 };
	static const uint8_t cx[6] = { 1, 3, 6, 8, 11, 13 }, on[6] = { 1, 1, 2, 2, 3, 3 };

	n = draw(&b, 4, 9, 41, 30, 1, 16, 11, 0, 0, 0);
	CHECK(n == 7, "binary: 7 colours");
	for (col = 0; col < 6; col++)
		for (bit = 0; bit < 4; bit++)
			for (y = 0; y < 2; y++) {
				uint32_t want = bit >= bits[col] ? 0 :
					val[col] >> bit & 1 ? on[col] : on[col] + 3;
				uint32_t got = b.pix[(2 + 3 * (3 - bit) + y) * 16 + cx[col]];

				if (got != want) {
					ok = 0;
					printf("column %u bit %u: %u, want %u\n", col, bit, got, want);
				}
			}
	CHECK(ok, "binary 09:41:30: every bit");
	/* lit bits: hour 0 and 9 = 1001 (2), minute 4 = 100 and 1 = 0001 (2), second 3 = 011 (2)
	 * and 0 (0): 2 bits of 2 pixels in each group */
	CHECK(count(&b, 1) == 2 * 2 && count(&b, 2) == 2 * 2 && count(&b, 3) == 2 * 2,
	      "lit pixels per group: %u %u %u", count(&b, 1), count(&b, 2), count(&b, 3));
	/* unlit bits very dim: every colour 1/10 of its lit colour, the same hue */
	CHECK(b.pal[4][2] * 10 / 2 <= b.pal[1][2] + 12 && b.pal[4][2] < b.pal[1][2] / 8,
	      "unlit hour bits very dim");
	/* every time of the day decodes back */
	for (h = 0, ok = 1; h < 24; h++)
		for (m = 0; m < 60; m += 11)
			for (s = 0; s < 60; s += 13) {
				uint32_t v[6] = { h / 10, h % 10, m / 10, m % 10, s / 10, s % 10 };

				draw(&b, 4, h, m, s, 0, 1, 1, 0, 0, 0);
				for (col = 0; col < 6; col++) {
					uint32_t d = 0;

					for (bit = 0; bit < bits[col]; bit++)
						d |= (uint32_t)(b.pix[(2 + 3 * (3 - bit)) * 16 + cx[col]] == on[col]) << bit;
					ok &= d == v[col];
				}
			}
	CHECK(ok, "binary: every time decodes back");
	for (x = 0, ok = 1; x < 16; x++)
		ok &= b.pix[7 * 16] == 0 && b.pix[7 * 16 + 15] == 0;
	CHECK(ok, "binary: the alarm and Bluetooth pixels (0,7) and (15,7) are free");
	/* 15:00 in 12 h */
	draw(&b, 4, 15, 0, 0, 0, 1, 1, 1, 0, 0);
	CHECK(b.pix[11 * 16 + 3] == 1 && b.pix[8 * 16 + 3] == 1 && b.pix[5 * 16 + 3] == 4 &&
	      b.pix[2 * 16 + 3] == 4 && b.pix[11 * 16 + 1] == 4, "binary 12 h: 15 shows 03");
}

/* face 3 palette: 1 the hour colour, 2 the minute colour, 3 the seconds, 4 and 5 the marks */
static uint32_t at(const struct buf *b, uint32_t x, uint32_t y)
{
	return b->pix[y * 16 + x];
}

static void test_analog(void)
{
	struct buf b;
	uint32_t n, x, y, bad, hand, i;

	/* 12:00:01: both hands up the middle column, the hour hand (4 px) over the minute
	 * hand (6 px); one pixel wide (the dial's middle is the pixel (7, 7)) */
	n = draw(&b, 3, 12, 0, 1, 1, 16, 11, 0, 0, 0);
	CHECK(n == 6, "analogue: 6 colours");
	CHECK(count(&b, 4) == 8 && count(&b, 5) == 4, "12 hour marks, 12, 3, 6 and 9 brighter: %u dim, %u bright",
	      count(&b, 4), count(&b, 5));
	show(&b, "analogue 12:00:01");
	for (y = 3, bad = 0; y <= 7; y++)
		bad += at(&b, 7, y) != 1;
	CHECK(bad == 0 && at(&b, 7, 2) == 2 && at(&b, 7, 1) == 2 && at(&b, 7, 0) == 5 && at(&b, 8, 0) == 3,
	      "12:00: hour colour rows 3..7, minute colour rows 1..2, the 12 mark, the seconds dot at 1 s beside it");
	for (y = 0, bad = 0; y < 16; y++)
		for (x = 0; x < 16; x++)
			bad += x != 7 && (at(&b, x, y) == 1 || at(&b, x, y) == 2);
	CHECK(bad == 0, "12:00: the hands are one pixel wide (column 7 only)");
	CHECK(at(&b, 7, 8) == 0, "the hands do not go below the middle");
	/* 3 o'clock: hour hand to the right on row 7 (x 8..11), minute hand up */
	draw(&b, 3, 3, 0, 0, 1, 16, 11, 0, 0, 0);
	show(&b, "analogue 03:00:00");
	for (x = 8, bad = 0; x <= 11; x++)
		bad += at(&b, x, 7) != 1;
	CHECK(bad == 0 && at(&b, 12, 7) == 0 && at(&b, 7, 6) == 2 && at(&b, 7, 1) == 2,
	      "3:00: hour hand x 8..11 on row 7, minute hand up to row 1");
	/* the seconds dot on the rim: 0, 15, 30, 45 s */
	{
		static const uint8_t pos[4][2] = { { 7, 0 }, { 14, 7 }, { 7, 14 }, { 0, 7 } };

		for (i = 0; i < 4; i++) {
			draw(&b, 3, 6, 20, i * 15, 1, 16, 11, 0, 0, 0);
			CHECK(at(&b, pos[i][0], pos[i][1]) == 3 && count(&b, 3) == 1,
			      "analogue seconds dot at %u s is (%u,%u)", i * 15, pos[i][0], pos[i][1]);
		}
	}
	/* 6:30: the minute hand straight down to row 13, the hour hand between 6 and 7 */
	draw(&b, 3, 6, 30, 0, 1, 16, 11, 0, 0, 0);
	show(&b, "analogue 06:30:00");
	CHECK(at(&b, 7, 13) == 2 && at(&b, 7, 14) == 5, "6:30: minute hand down to row 13, the 6 mark below it");
	/* every hand pixel lies on one of the lines: at 1:50 (hour 55 deg, minute 300 deg)
	 * within 0.71 pixel of the line through the middle (7, 7) */
	draw(&b, 3, 1, 50, 0, 1, 16, 11, 0, 0, 0);
	for (y = 0, bad = 0, hand = 0; y < 16; y++)
		for (x = 0; x < 16; x++)
			if (at(&b, x, y) == 1 || at(&b, x, y) == 2) {
				int32_t dx = (int32_t)x * 1000 - 7000, dy = (int32_t)y * 1000 - 7000;
				int32_t dm = (dx * -500 + dy * 866) / 1000;	/* off the minute hand (300 deg) */
				int32_t dh = (dx * -574 - dy * 819) / 1000;	/* off the hour hand (55 deg) */

				hand++;
				if (!((dm > -710 && dm < 710) || (dh > -710 && dh < 710)))
					bad++;
			}
	CHECK(bad == 0 && hand >= 9, "1:50 hand pixels on the lines: %u off, %u in all", bad, hand);
	show(&b, "analogue 01:50:00");
}

static void test_night(void)
{
	struct buf b;
	struct settings s;
	uint32_t i, n, lit, bad;
	static const uint8_t green[3] = { 0, 255, 0 };

	n = draw(&b, FACE_NIGHT, 23, 59, 59, 1, 16, 11, 0, green, green);
	CHECK(n <= 4, "night: %u colours", n);
	for (i = 0, bad = 0; i < n; i++)
		bad += b.pal[i][1] || b.pal[i][2] || b.pal[i][0] > 64;
	CHECK(bad == 0, "night: every colour red only and dim");
	for (i = 0, lit = 0; i < 256; i++)
		lit += b.pix[i] != 0;
	CHECK(lit > 20 && lit < 100, "night: only the digits, %u pixels", lit);
	{
		struct buf c;

		draw(&c, FACE_NIGHT, 23, 59, 3, 1, 16, 11, 0, 0, 0);
		CHECK(!memcmp(b.pix, c.pix, 256), "night: no seconds (59 s and 3 s the same)");
		draw(&c, FACE_NIGHT, 23, 59, 3, 1, 16, 11, 0, 0, 0);
		CHECK(c.pal[3][0] == b.pal[3][0] && c.pal[3][0] > 0 && c.pal[3][0] <= 64,
		      "night: the overlay colour (index 3) is dim red");
		draw(&c, FACE_NIGHT, 0, 5, 3, 1, 16, 11, 0, 0, 0);
		CHECK(c.pix[0] == 0 && c.pix[1 * 16 + 2] != 0, "night 00:05 has a zero tens digit");
	}
	/* chosen by face_show: night flag, automatic brightness, in the night, time known */
	settings_default(&s);
	s.face = 3;
	s.night_face = 1;
	s.bright_auto = 1;
	s.night_from = 22 * 60;
	s.night_to = 7 * 60;
	CHECK(face_show(&s, 1, 23 * 60 + 30) == FACE_NIGHT, "night face at 23:30");
	CHECK(face_show(&s, 1, 3 * 60) == FACE_NIGHT, "night face at 03:00");
	CHECK(face_show(&s, 1, 12 * 60) == 3, "the chosen face at noon");
	CHECK(face_show(&s, 1, 7 * 60) == 3, "the chosen face at 07:00");
	CHECK(face_show(&s, 0, 23 * 60) == 3, "the chosen face without a time");
	s.bright_auto = 0;
	CHECK(face_show(&s, 1, 23 * 60) == 3, "no night face without automatic brightness");
	s.bright_auto = 1;
	s.night_face = 0;
	CHECK(face_show(&s, 1, 23 * 60) == 3, "no night face with the flag off");
}

static void test_colours(void)
{
	struct buf b;
	uint8_t c[3];
	static const uint8_t hr[3] = { 10, 200, 30 }, mr[3] = { 200, 20, 90 };
	uint32_t f;

	for (f = 1; f <= 4; f++) {
		draw(&b, f, 14, 20, 40, 1, 16, 11, 0, hr, mr);
		CHECK(same_rgb(b.pal[1], hr) && same_rgb(b.pal[2], mr) && b.pal[3][2] > 200,
		      "face %u: hour, minute colour and blue from the settings", f);
		draw(&b, f, 14, 20, 40, 1, 16, 11, 0, 0, 0);
		CHECK(b.pal[1][0] == 255 && b.pal[1][1] == 200 && b.pal[1][2] == 0 && same_rgb(b.pal[2], b.pal[1]),
		      "face %u: hour colour by the hour (2 pm = hour 2), minute the same", f);
	}
	/* the pixels carry them: the hour digits of face 1 in the hour colour */
	draw(&b, 1, 10, 5, 7, 1, 16, 11, 0, hr, mr);
	rgb_of(&b, 2, 1, c);
	CHECK(same_rgb(c, hr) || b.pix[1 * 16 + 2] == 0, "face 1 hour digit pixel in the hour colour");
	rgb_of(&b, 2, 9, c);
	CHECK(b.pix[9 * 16 + 2] == 0 || same_rgb(c, mr), "face 1 minute digit pixel in the minute colour");
}

static void write_ppm(const char *dir, const char *name, const struct buf *b)
{
	char path[256];
	FILE *f;
	uint32_t x, y, px, py;

	snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
	f = fopen(path, "wb");
	if (!f) {
		perror(path);
		exit(2);
	}
	fprintf(f, "P6\n%u %u\n255\n", 16 * 20, 16 * 20);
	for (y = 0; y < 16 * 20; y++)
		for (x = 0; x < 16 * 20; x++) {
			px = x % 20;
			py = y % 20;
			if (px < 2 || px >= 18 || py < 2 || py >= 18) {
				fputc(24, f); fputc(24, f); fputc(28, f);
			} else {
				fwrite(b->pal[b->pix[y / 20 * 16 + x / 20]], 1, 3, f);
			}
		}
	fclose(f);
}

static void previews(const char *dir)
{
	static const struct { uint8_t h, m, s, wday, day, mon; } times[] = {
		{ 7, 5, 9, 1, 16, 11 }, { 12, 0, 0, 6, 28, 2 }, { 23, 59, 59, 0, 31, 12 },
		{ 9, 41, 30, 3, 15, 11 },
	};
	static const char *const names[] = { "digits", "seconds", "date", "analogue", "binary", "night" };
	static const uint8_t white[3] = { 255, 255, 255 };
	struct buf b;
	uint32_t f, i;
	char n[64];

	for (f = 0; f < FACES; f++)
		for (i = 0; i < sizeof(times) / sizeof(times[0]); i++) {
			/* the settings of a new unit: the hour colour by the hour, the minutes white */
			draw(&b, f, times[i].h, times[i].m, times[i].s, times[i].wday, times[i].day,
			     times[i].mon, 0, 0, white);
			snprintf(n, sizeof(n), "face%u-%s-%02u%02u%02u", f, names[f], times[i].h,
				 times[i].m, times[i].s);
			write_ppm(dir, n, &b);
		}
}

int main(int argc, char **argv)
{
	test_bounds();
	test_digits_and_seconds();
	test_date();
	test_binary();
	test_analog();
	test_night();
	test_colours();
	if (argc > 1)
		previews(argv[1]);
	printf("clock face tests: %d checks, %d failed (plan 21 faces)\n", checks, failures);
	return failures ? 1 : 0;
}
