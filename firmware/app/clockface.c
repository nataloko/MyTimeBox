/*
 * clockface.c: the pictures of the clock app, pure code (no hardware),
 * tested on the host against hand drawn pixel maps (test/host_clock.c).
 * Four colours per picture, so a frame has 2 bits per pixel (83 bytes);
 * the palette is part of every frame (flag 0), so the hour colour can
 * change from frame to frame.
 *
 * Clock (16 x 16, x to the right, y down):
 *   y 0..6    hours, two digits of the chosen font (5x7 classic at
 *             x = 2 and 9; the pair stays centred for the other widths,
 *             see struct clock_font), in the hour colour: the colour of
 *             the hour (12 colours, by hour modulo 12) or a fixed RGB
 *   y 8..14   minutes, same places, in the minute colour (a fixed RGB,
 *             white by default, or the colour of the hour)
 *   y 15      seconds: (s + 1) * 16 / 60 pixels from the left, blue
 *             (empty at s = 0, full at s = 59)
 *   no valid time: "--" "--" in red, the bar from the uptime seconds
 * Clock options (face_clock_opts, from the settings): 12 h shows hours
 * 1..12 (00:30 as 12:30); the hour and minute colours and the font (plan
 * 16 D2, D8).
 *
 * Clock faces (plan 21, face_draw; 0 is the clock above, the others have up to
 * FACE_MAXCOL colours, index 3 is always the colour of the dots clock.c lays
 * over a face (alarm at (0,7), Bluetooth at (15,7)); no valid time: face 0 with
 * the dashes whatever the face):
 *   1 seconds   the digits of face 0 without the bar, and one blue dot on the
 *               border pixels (60, clockwise from the top middle, one per second)
 *   2 date      HH:MM in the 3x5 font at y 2..6 (x 0..14), DD.MM at y 8..12, seven
 *               dots at y 14 (x 1, 3 .. 13, Monday first), today's in the minute colour
 *   3 analogue  12 dim marks on a circle, hour and minute hand as lines from the
 *               middle (7.5, 7.5) with the brightness spread over the pixels they
 *               cross (three levels of the hand's colour), the seconds as a blue dot
 *               on the circle
 *   4 binary    six BCD columns (x 1 3 | 6 8 | 11 13), each bit a 1 x 2 block, bit 3
 *               at the top (y 2..12): hour colour, minute colour, blue; lit bright,
 *               unlit at 1/10
 *   5 night     the digits of face 0 (classic font) in a dim red only, no seconds
 *
 * Status page:
 *   y 1..5    battery percent in a 3x5 font with "%", white, centred;
 *             "--%" if not known
 *   y 8..14   battery outline x 0..13, tip x 14..15 y 10..12; inside
 *             x 1..12 y 9..13 filled from the left, (pct * 12 + 50) / 100
 *             columns: green, red below 20 %, yellow with the charger
 *             plugged; the tip takes the fill colour while the charge
 *             status bit says charging, else white
 */
#include "app.h"

enum { F_BLACK, F_A, F_B, F_C };

/* Clock digit fonts (plan 16 D8): per font the width, then 11 glyphs
 * (0..9 and 10 = '-') of 7 rows, top first, bit (width - 1) = left column.
 * Two digits sit side by side with a 2 pixel gap, the pair centred on the
 * panel: the right digit at x = 9, the left at x = 7 - width. */
struct clock_font {
	const char *name;
	uint8_t width;
	uint8_t glyph[11][7];
};

static const struct clock_font fonts[FACE_FONTS] = {
	{ "classic", 5, {
		{ 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E },
		{ 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E },
		{ 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F },
		{ 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E },
		{ 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 },
		{ 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E },
		{ 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E },
		{ 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 },
		{ 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E },
		{ 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C },
		{ 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 } } },
	{ "bold", 6, {
		{ 0x1E, 0x33, 0x33, 0x33, 0x33, 0x33, 0x1E },
		{ 0x0C, 0x1C, 0x0C, 0x0C, 0x0C, 0x0C, 0x3F },
		{ 0x1E, 0x33, 0x03, 0x06, 0x0C, 0x18, 0x3F },
		{ 0x1E, 0x33, 0x03, 0x0E, 0x03, 0x33, 0x1E },
		{ 0x06, 0x0E, 0x1E, 0x36, 0x3F, 0x06, 0x06 },
		{ 0x3F, 0x30, 0x3E, 0x03, 0x03, 0x33, 0x1E },
		{ 0x0E, 0x18, 0x30, 0x3E, 0x33, 0x33, 0x1E },
		{ 0x3F, 0x03, 0x06, 0x0C, 0x0C, 0x0C, 0x0C },
		{ 0x1E, 0x33, 0x33, 0x1E, 0x33, 0x33, 0x1E },
		{ 0x1E, 0x33, 0x33, 0x1F, 0x03, 0x06, 0x1C },
		{ 0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x00 } } },
	{ "slim", 4, {
		{ 0x6, 0x9, 0x9, 0x9, 0x9, 0x9, 0x6 },
		{ 0x2, 0x6, 0x2, 0x2, 0x2, 0x2, 0x7 },
		{ 0x6, 0x9, 0x1, 0x2, 0x4, 0x8, 0xF },
		{ 0xE, 0x1, 0x1, 0x6, 0x1, 0x1, 0xE },
		{ 0x1, 0x3, 0x5, 0x9, 0xF, 0x1, 0x1 },
		{ 0xF, 0x8, 0xE, 0x1, 0x1, 0x9, 0x6 },
		{ 0x6, 0x8, 0xE, 0x9, 0x9, 0x9, 0x6 },
		{ 0xF, 0x1, 0x2, 0x2, 0x4, 0x4, 0x4 },
		{ 0x6, 0x9, 0x9, 0x6, 0x9, 0x9, 0x6 },
		{ 0x6, 0x9, 0x9, 0x7, 0x1, 0x1, 0x6 },
		{ 0x0, 0x0, 0x0, 0xF, 0x0, 0x0, 0x0 } } },
	{ "rounded", 5, {
		{ 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E },
		{ 0x04, 0x0C, 0x14, 0x04, 0x04, 0x04, 0x0E },
		{ 0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F },
		{ 0x0E, 0x11, 0x01, 0x06, 0x01, 0x11, 0x0E },
		{ 0x06, 0x0A, 0x12, 0x12, 0x1F, 0x02, 0x02 },
		{ 0x1E, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E },
		{ 0x0E, 0x10, 0x10, 0x1E, 0x11, 0x11, 0x0E },
		{ 0x1E, 0x01, 0x02, 0x02, 0x04, 0x04, 0x04 },
		{ 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E },
		{ 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x01, 0x0E },
		{ 0x00, 0x00, 0x00, 0x0E, 0x00, 0x00, 0x00 } } },
	{ "segment", 5, {
		{ 0x0E, 0x11, 0x11, 0x00, 0x11, 0x11, 0x0E },
		{ 0x00, 0x01, 0x01, 0x00, 0x01, 0x01, 0x00 },
		{ 0x0E, 0x01, 0x01, 0x0E, 0x10, 0x10, 0x0E },
		{ 0x0E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x0E },
		{ 0x00, 0x11, 0x11, 0x0E, 0x01, 0x01, 0x00 },
		{ 0x0E, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x0E },
		{ 0x0E, 0x10, 0x10, 0x0E, 0x11, 0x11, 0x0E },
		{ 0x0E, 0x01, 0x01, 0x00, 0x01, 0x01, 0x00 },
		{ 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E },
		{ 0x0E, 0x11, 0x11, 0x0E, 0x01, 0x01, 0x0E },
		{ 0x00, 0x00, 0x00, 0x0E, 0x00, 0x00, 0x00 } } },
};

/* 3x5, bit 2 = left column; 10 = '-', 11 = '%' */
static const uint8_t font3x5[12][5] = {
	{ 7, 5, 5, 5, 7 }, { 2, 6, 2, 2, 7 }, { 7, 1, 7, 4, 7 },
	{ 7, 1, 7, 1, 7 }, { 5, 5, 7, 1, 1 }, { 7, 4, 7, 1, 7 },
	{ 7, 4, 7, 5, 7 }, { 7, 1, 1, 1, 1 }, { 7, 5, 7, 5, 7 },
	{ 7, 5, 7, 1, 7 }, { 0, 0, 7, 0, 0 }, { 5, 1, 2, 4, 5 },
};

static const uint8_t hour_rgb[12][3] = {
	{ 255, 64, 0 }, { 255, 128, 0 }, { 255, 200, 0 }, { 160, 255, 0 },
	{ 0, 255, 64 }, { 0, 255, 200 }, { 0, 160, 255 }, { 64, 64, 255 },
	{ 160, 0, 255 }, { 255, 0, 200 }, { 255, 0, 96 }, { 255, 32, 32 },
};

static const uint8_t black[3] = { 0, 0, 0 };
static const uint8_t white[3] = { 255, 255, 255 };
static const uint8_t red[3] = { 255, 0, 0 };
static const uint8_t green[3] = { 0, 255, 0 };
static const uint8_t yellow[3] = { 255, 200, 0 };
static const uint8_t blue[3] = { 0, 64, 255 };
static const uint8_t grey[3] = { 40, 40, 40 };

#define HOUR_Y   0
#define MIN_Y    8
#define DIGIT_X1 9		/* the right digit; the left at DIGIT_X1 - 2 - width */
#define BAR_Y    15
#define DASH     10
#define PERCENT  11

static void set_rgb(uint8_t *dst, const uint8_t *src)
{
	dst[0] = src[0];
	dst[1] = src[1];
	dst[2] = src[2];
}

/* two digits (or dashes, glyph DASH) of one font in a 7 row band */
static void put_pair(uint8_t *pix, uint32_t y0, const struct clock_font *f,
		     uint32_t g0, uint32_t g1, uint8_t c)
{
	uint32_t r, k, p;
	uint32_t x[2] = { DIGIT_X1 - 2 - f->width, DIGIT_X1 }, g[2] = { g0, g1 };

	for (p = 0; p < 2; p++)
		for (r = 0; r < 7; r++)
			for (k = 0; k < f->width; k++)
				if (f->glyph[g[p]][r] >> (f->width - 1 - k) & 1)
					pix[(y0 + r) * 16 + x[p] + k] = c;
}

const char *face_font_name(uint32_t font)
{
	return font < FACE_FONTS ? fonts[font].name : fonts[0].name;
}

void face_put3x5(uint8_t *pix, uint32_t x0, uint32_t y0, uint32_t g, uint8_t c)
{
	uint32_t r, k;

	for (r = 0; r < 5; r++)
		for (k = 0; k < 3; k++)
			if (font3x5[g][r] >> (2 - k) & 1)
				pix[(y0 + r) * 16 + x0 + k] = c;
}

static uint32_t draw_clock(uint8_t *pix, uint8_t (*pal)[3], const struct caltime *t,
			   uint32_t sec, const uint8_t *hrgb, const uint8_t *mrgb,
			   uint32_t font, uint32_t bar)
{
	const struct clock_font *f = &fonts[font < FACE_FONTS ? font : 0];
	uint32_t i, n;

	memset(pix, F_BLACK, 256);
	set_rgb(pal[F_BLACK], black);
	set_rgb(pal[F_A], !t ? red : hrgb ? hrgb : hour_rgb[t->hour % 12]);
	set_rgb(pal[F_B], !t ? red : mrgb ? mrgb : pal[F_A]);
	set_rgb(pal[F_C], blue);
	put_pair(pix, HOUR_Y, f, t ? t->hour / 10U : DASH, t ? t->hour % 10U : DASH, F_A);
	put_pair(pix, MIN_Y, f, t ? t->min / 10U : DASH, t ? t->min % 10U : DASH, F_B);
	n = bar ? (sec % 60 + 1) * 16 / 60 : 0;
	for (i = 0; i < n; i++)
		pix[BAR_Y * 16 + i] = F_C;
	return FACE_COLOURS;
}

void face_hour_rgb(uint8_t *rgb, const struct caltime *t, const uint8_t *hrgb)
{
	set_rgb(rgb, hrgb ? hrgb : t ? hour_rgb[t->hour % 12] : white);
}

/* the plain clock: classic font, hour colour by the hour, minutes white */
uint32_t face_clock(uint8_t *pix, uint8_t (*pal)[3], const struct caltime *t,
		    uint32_t sec)
{
	return draw_clock(pix, pal, t, sec, 0, white, 0, 1);
}

uint32_t face_clock_opts(uint8_t *pix, uint8_t (*pal)[3], const struct caltime *t,
			 uint32_t sec, uint32_t hour12, const uint8_t *hrgb,
			 const uint8_t *mrgb, uint32_t font)
{
	struct caltime c;

	if (t && hour12) {
		c = *t;
		c.hour = (uint8_t)(c.hour % 12 ? c.hour % 12 : 12);
		t = &c;
	}
	return draw_clock(pix, pal, t, sec, hrgb, mrgb, font, 1);
}

/* ---- the other clock faces (plan 21) ------------------------------------------ */

#define FACE_SECOND 1U
#define FACE_DATE   2U
#define FACE_ANALOG 3U
#define FACE_BINARY 4U

/* sin of 0..90 degrees x 255 */
static const uint8_t sin_tab[91] = {
	0, 4, 9, 13, 18, 22, 27, 31, 35, 40, 44, 49, 53,
	57, 62, 66, 70, 75, 79, 83, 87, 91, 96, 100, 104, 108,
	112, 116, 120, 124, 127, 131, 135, 139, 143, 146, 150, 153, 157,
	160, 164, 167, 171, 174, 177, 180, 183, 186, 190, 192, 195, 198,
	201, 204, 206, 209, 211, 214, 216, 219, 221, 223, 225, 227, 229,
	231, 233, 235, 236, 238, 240, 241, 243, 244, 245, 246, 247, 248,
	249, 250, 251, 252, 253, 253, 254, 254, 254, 255, 255, 255, 255,
};

/* the pixel index (y * 16 + x) of the border (60 of them) for a second, clockwise from the top
 * middle (8, 0): along the top to the right, down, along the bottom to the left, up */
static uint32_t border_pixel(uint32_t s)
{
	s %= 60;
	if (s < 8)
		return s + 8;			/* y 0, x 8..15 */
	if (s < 23)
		return (s - 7) * 16 + 15;	/* x 15, y 1..15 */
	if (s < 38)
		return 15 * 16 + 14 - (s - 23);	/* y 15, x 14..0 */
	if (s < 53)
		return (14 - (s - 38)) * 16;	/* x 0, y 14..0 */
	return s - 52;				/* y 0, x 1..7 */
}

static void dim_rgb(uint8_t *dst, const uint8_t *src, uint32_t k)
{
	dst[0] = (uint8_t)(src[0] * k / 256);
	dst[1] = (uint8_t)(src[1] * k / 256);
	dst[2] = (uint8_t)(src[2] * k / 256);
}

/* the clock colours of the hour and the minute parts */
static void face_colours(uint8_t (*pal)[3], const struct caltime *t, const uint8_t *hrgb,
			 const uint8_t *mrgb)
{
	set_rgb(pal[F_BLACK], black);
	set_rgb(pal[F_A], hrgb ? hrgb : hour_rgb[t->hour % 12]);
	set_rgb(pal[F_B], mrgb ? mrgb : pal[F_A]);
	set_rgb(pal[F_C], blue);
}

static void put_two(uint8_t *pix, uint32_t x0, uint32_t y0, uint32_t v, uint8_t c)
{
	face_put3x5(pix, x0, y0, v / 10, c);
	face_put3x5(pix, x0 + 4, y0, v % 10, c);
}

/* face 2: x 0..6 and 8..14 (the colon or dot at 7), as 4 + 4 pixels plus the mark */
static uint32_t draw_date(uint8_t *pix, uint8_t (*pal)[3], const struct caltime *t,
			  const uint8_t *hrgb, const uint8_t *mrgb)
{
	uint32_t i;

	memset(pix, F_BLACK, 256);
	face_colours(pal, t, hrgb, mrgb);
	dim_rgb(pal[4], pal[F_B], 160);		/* the date */
	dim_rgb(pal[5], pal[F_B], 24);		/* the weekdays that are not today */
	put_two(pix, 0, 2, t->hour, F_A);
	put_two(pix, 8, 2, t->min, F_B);
	pix[3 * 16 + 7] = F_B;
	pix[5 * 16 + 7] = F_B;
	put_two(pix, 0, 8, t->day, 4);
	put_two(pix, 8, 8, t->month, 4);
	pix[12 * 16 + 7] = 4;
	for (i = 0; i < 7; i++)
		pix[14 * 16 + 1 + 2 * i] = i == (t->wday + 6U) % 7U ? F_B : 5;
	return 6;
}

/* the sine of a whole number of degrees x 255, and the cosine */
static int32_t sin_deg(uint32_t d)
{
	d %= 360;
	if (d <= 90)
		return sin_tab[d];
	if (d <= 180)
		return sin_tab[180 - d];
	return d <= 270 ? -(int32_t)sin_tab[d - 180] : -(int32_t)sin_tab[360 - d];
}

/* Face 3 is a dial 15 pixels wide with its middle on the pixel (7, 7), so an
 * upright or level hand is one pixel wide (with 16 pixels the middle falls
 * between four pixels and every such hand came out two pixels wide; smoothing
 * across pixels turned the hands into smudges, the user found it unreadable).
 * The pixel at q quarter pixels from the middle, deg degrees clockwise from 12
 * o'clock, rounded to the nearest pixel (positions in 1/256 pixel). */
static uint32_t dial_pixel(uint32_t deg, uint32_t q)
{
	int32_t x = 7 * 256 + (int32_t)q * 64 * sin_deg(deg) / 255;
	int32_t y = 7 * 256 - (int32_t)q * 64 * sin_deg(deg + 90) / 255;

	return (uint32_t)((y + 128) >> 8) * 16 + (uint32_t)((x + 128) >> 8);
}

/* a hand: crisp pixels from half a pixel off the middle out to len quarter pixels */
static void draw_hand(uint8_t *pix, uint32_t deg, uint32_t len, uint8_t c)
{
	uint32_t q;

	for (q = 2; q <= len; q++)
		pix[dial_pixel(deg, q)] = c;
}

/* face 3: the marks (12, 3, 6 and 9 brighter), the minute hand (6 pixels, the minute
 * colour), the hour hand on top (4 pixels, the hour colour), the middle, the seconds
 * on the rim */
static uint32_t draw_analog(uint8_t *pix, uint8_t (*pal)[3], const struct caltime *t,
			    uint32_t sec, const uint8_t *hrgb, const uint8_t *mrgb)
{
	static const uint8_t bright_grey[3] = { 110, 110, 110 };
	uint32_t i;

	memset(pix, F_BLACK, 256);
	face_colours(pal, t, hrgb, mrgb);
	set_rgb(pal[4], grey);
	set_rgb(pal[5], bright_grey);
	for (i = 0; i < 12; i++)
		pix[dial_pixel(i * 30U, 28)] = i % 3 ? 4 : 5;
	draw_hand(pix, t->min * 6U + sec / 10, 24, F_B);
	draw_hand(pix, t->hour % 12 * 30U + t->min / 2U, 16, F_A);
	pix[7 * 16 + 7] = F_A;
	pix[dial_pixel(sec % 60 * 6U, 28)] = F_C;
	return 6;
}

/* face 4: one BCD digit v of bits bits at column x */
static void put_bcd(uint8_t *pix, uint32_t x, uint32_t v, uint32_t bits, uint8_t on, uint8_t off)
{
	uint32_t b, y;

	for (b = 0; b < bits; b++)
		for (y = 0; y < 2; y++)
			pix[(2 + 3 * (3 - b) + y) * 16 + x] = v >> b & 1 ? on : off;
}

static uint32_t draw_binary(uint8_t *pix, uint8_t (*pal)[3], const struct caltime *t,
			    uint32_t sec, const uint8_t *hrgb, const uint8_t *mrgb)
{
	memset(pix, F_BLACK, 256);
	face_colours(pal, t, hrgb, mrgb);
	dim_rgb(pal[4], pal[F_A], 26);
	dim_rgb(pal[5], pal[F_B], 26);
	dim_rgb(pal[6], pal[F_C], 26);
	put_bcd(pix, 1, t->hour / 10U, 2, F_A, 4);
	put_bcd(pix, 3, t->hour % 10U, 4, F_A, 4);
	put_bcd(pix, 6, t->min / 10U, 3, F_B, 5);
	put_bcd(pix, 8, t->min % 10U, 4, F_B, 5);
	put_bcd(pix, 11, sec / 10U % 6, 3, F_C, 6);
	put_bcd(pix, 13, sec % 10U, 4, F_C, 6);
	return 7;
}

static uint32_t draw_night(uint8_t *pix, uint8_t (*pal)[3], const struct caltime *t)
{
	static const uint8_t dark_red[3] = { 48, 0, 0 };
	uint32_t i;

	memset(pix, F_BLACK, 256);
	set_rgb(pal[F_BLACK], black);
	for (i = 1; i < FACE_COLOURS; i++)
		set_rgb(pal[i], dark_red);
	put_pair(pix, HOUR_Y, &fonts[0], t->hour / 10U, t->hour % 10U, F_A);
	put_pair(pix, MIN_Y, &fonts[0], t->min / 10U, t->min % 10U, F_B);
	return FACE_COLOURS;
}

uint32_t face_draw(uint8_t *pix, uint8_t (*pal)[3], uint32_t face, const struct caltime *t,
		   uint32_t sec, uint32_t hour12, const uint8_t *hrgb, const uint8_t *mrgb,
		   uint32_t font)
{
	struct caltime c;
	uint32_t n;

	if (!t || face == 0 || face >= FACES)
		return face_clock_opts(pix, pal, t, sec, hour12, hrgb, mrgb, font);
	if (hour12) {
		c = *t;
		c.hour = (uint8_t)(c.hour % 12 ? c.hour % 12 : 12);
		t = &c;
	}
	switch (face) {
	case FACE_SECOND:
		n = draw_clock(pix, pal, t, sec, hrgb, mrgb, font, 0);
		pix[border_pixel(sec)] = F_C;
		return n;
	case FACE_DATE:
		return draw_date(pix, pal, t, hrgb, mrgb);
	case FACE_ANALOG:
		return draw_analog(pix, pal, t, sec, hrgb, mrgb);
	case FACE_BINARY:
		return draw_binary(pix, pal, t, sec, hrgb, mrgb);
	default:
		return draw_night(pix, pal, t);
	}
}

uint32_t face_status(uint8_t *pix, uint8_t (*pal)[3], uint32_t pct,
		     uint32_t charger, uint32_t charging)
{
	uint8_t g[4];
	uint32_t n = 0, i, x, y, cols;

	memset(pix, F_BLACK, 256);
	set_rgb(pal[F_BLACK], black);
	set_rgb(pal[F_A], white);
	set_rgb(pal[F_B], charger ? yellow : pct < 20 ? red : green);
	set_rgb(pal[F_C], black);
	if (pct > 100) {
		g[n++] = DASH;
		g[n++] = DASH;
	} else {
		if (pct >= 100)
			g[n++] = 1;
		if (pct >= 10)
			g[n++] = (uint8_t)(pct / 10 % 10);
		g[n++] = (uint8_t)(pct % 10);
	}
	g[n++] = PERCENT;
	x = (16 - (4 * n - 1)) / 2;
	for (i = 0; i < n; i++)
		face_put3x5(pix, x + 4 * i, 1, g[i], F_A);
	for (x = 0; x <= 13; x++) {
		pix[8 * 16 + x] = F_A;
		pix[14 * 16 + x] = F_A;
	}
	for (y = 8; y <= 14; y++) {
		pix[y * 16] = F_A;
		pix[y * 16 + 13] = F_A;
	}
	for (y = 10; y <= 12; y++)
		for (x = 14; x <= 15; x++)
			pix[y * 16 + x] = charging ? F_B : F_A;
	cols = pct > 100 ? 0 : (pct * 12 + 50) / 100;
	for (y = 9; y <= 13; y++)
		for (x = 0; x < cols; x++)
			pix[y * 16 + 1 + x] = F_B;
	return FACE_COLOURS;
}

uint32_t face_volume(uint8_t *pix, uint8_t (*pal)[3], uint32_t vol,
		     const struct caltime *t, const uint8_t *hrgb)
{
	uint8_t g[3];
	uint32_t n = 0, i, x, y, cols;

	if (vol > 100)
		vol = 100;
	memset(pix, F_BLACK, 256);
	set_rgb(pal[F_BLACK], black);
	set_rgb(pal[F_A], white);
	set_rgb(pal[F_B], hrgb ? hrgb : t ? hour_rgb[t->hour % 12] : white);
	set_rgb(pal[F_C], grey);
	if (vol >= 100)
		g[n++] = 1;
	if (vol >= 10)
		g[n++] = (uint8_t)(vol / 10 % 10);
	g[n++] = (uint8_t)(vol % 10);
	x = (16 - (4 * n - 1)) / 2;
	for (i = 0; i < n; i++)
		face_put3x5(pix, x + 4 * i, 2, g[i], F_A);
	cols = (vol * 16 + 50) / 100;
	for (y = 10; y <= 13; y++)
		for (x = 0; x < 16; x++)
			pix[y * 16 + x] = x < cols ? F_B : F_C;
	return FACE_COLOURS;
}
