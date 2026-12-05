/*
 * display.c: the 16x16 picture of the demo (pure code, host tested by
 * test/host_screen.c and test/check_wire.py, which renders it again from
 * its own copy of the font).
 *
 *   y 1      quarter second bar: x = 4q..4q+3 green for quarter q = 0..3
 *   y 3..7   uptime seconds modulo 10000, four digits of a 3x5 font at
 *            x = 1, 5, 9, 13, white
 *   y 9..13  the build number (BUILD_NUM: the commits since the tag
 *            platform-v1, 273 in the build id platform-v1-273-g37815cc; the
 *            app shows it as 1.273), modulo 10000, centred, blue; nothing
 *            for a negative number (a build id without it)
 *   y 15     status row: green if every self test passed, red otherwise
 * Five colours, so frames have 3 bits per pixel: 7 + 15 + 96 = 118 bytes.
 */
#include "app.h"

enum { C_BLACK, C_WHITE, C_GREEN, C_RED, C_BLUE };

const uint8_t display_palette[DISPLAY_COLOURS][3] = {
	{ 0, 0, 0 }, { 255, 255, 255 }, { 0, 255, 0 }, { 255, 0, 0 }, { 0, 128, 255 },
};

/* one byte per row, top row first, bit 2 = left column */
static const uint8_t font3x5[10][5] = {
	{ 7, 5, 5, 5, 7 }, { 2, 6, 2, 2, 7 }, { 7, 1, 7, 4, 7 },
	{ 7, 1, 7, 1, 7 }, { 5, 5, 7, 1, 1 }, { 7, 4, 7, 1, 7 },
	{ 7, 4, 7, 5, 7 }, { 7, 1, 1, 1, 1 }, { 7, 5, 7, 5, 7 },
	{ 7, 5, 7, 1, 7 },
};

#define BAR_Y     1
#define DIGITS_X  1
#define DIGITS_Y  3
#define BUILD_Y   9
#define STATUS_Y  15

static void digit(uint8_t *pix, uint32_t x0, uint32_t y0, uint32_t d, uint8_t c)
{
	uint32_t r, k;

	for (r = 0; r < 5; r++)
		for (k = 0; k < 3; k++)
			if (font3x5[d][r] >> (2 - k) & 1)
				pix[(y0 + r) * 16 + x0 + k] = c;
}

void display_render(uint8_t *pix, uint32_t seconds, uint32_t quarter,
		    uint32_t ok, int32_t build)
{
	uint32_t v = seconds % 10000, i, n, x;

	memset(pix, C_BLACK, 256);
	digit(pix, DIGITS_X, DIGITS_Y, v / 1000, C_WHITE);
	digit(pix, DIGITS_X + 4, DIGITS_Y, v / 100 % 10, C_WHITE);
	digit(pix, DIGITS_X + 8, DIGITS_Y, v / 10 % 10, C_WHITE);
	digit(pix, DIGITS_X + 12, DIGITS_Y, v % 10, C_WHITE);
	if (build >= 0) {
		v = (uint32_t)build % 10000;
		n = v >= 1000 ? 4 : v >= 100 ? 3 : v >= 10 ? 2 : 1;
		x = (16 - (4 * n - 1)) / 2;
		for (i = n; i-- > 0; v /= 10)
			digit(pix, x + 4 * i, BUILD_Y, v % 10, C_BLUE);
	}
	for (i = 0; i < 4; i++)
		pix[BAR_Y * 16 + (quarter & 3) * 4 + i] = C_GREEN;
	for (i = 0; i < 16; i++)
		pix[STATUS_Y * 16 + i] = ok ? C_GREEN : C_RED;
}
