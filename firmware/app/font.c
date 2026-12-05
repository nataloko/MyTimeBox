/*
 * font.c: glyphs of the vendor FONT file and a column strip for scrolling
 * text, pure code (test/host_assets.c renders glyphs of the golden FONT
 * file against hand drawn bitmaps).
 *
 * FONT (flash 0x16000, 0x113060 bytes, no header; 04-display.md 4.6,
 * 07-storage-app.md 8): 35,203 glyphs of 32 bytes, 16 x 16 pixels, one
 * little endian u16 per column from the left, bit n = row n (bit 0 at the
 * top), glyphs left aligned (divoom_disp_font_print 0x23557C). A code
 * point maps to a glyph through 13 ranges (res_font_index_main 0x235524,
 * table at PROG 0x2C28E4, copied below and checked by check.py): index =
 * code point - first + the sizes of the earlier ranges. The ranges hold
 * ASCII 0x21..0x7E (glyphs 0..93; digits and letters 6 to 7 columns wide,
 * rows 4..12, descenders to row 15), Latin, Greek, Cyrillic, Arabic,
 * Thai, Hangul, kana and CJK, so the date and time need no font of their
 * own. Not in the table: space (the vendor draws a blank glyph) and the 5
 * ranges of the ROM fallback table at PROG 0x2BCEE4 (not copied: CJK
 * radicals, strokes, punctuation and full width forms only).
 *
 * The strip: glyph columns up to the last non empty one plus one blank
 * column, as the vendor scroller measures (0x2254DA).
 */
#include "app.h"

const uint16_t font_ranges[26] = {
	0x0021, 0x007E, 0x00A1, 0x02AF, 0x0370, 0x052F, 0x0600, 0x06FF,
	0x0750, 0x077F, 0x0E00, 0x0E7F, 0x1100, 0x11FF, 0x1E00, 0x1FFF,
	0x3040, 0x30FF, 0x3130, 0x318F, 0x31F0, 0x331F, 0x4E00, 0x9FA5,
	0xAC00, 0xD8AF,
};

uint32_t font_index(uint32_t cp, uint32_t *idx)
{
	uint32_t i, sum = 0;

	for (i = 0; i < 13; i++) {
		if (cp >= font_ranges[2 * i] && cp <= font_ranges[2 * i + 1]) {
			*idx = sum + cp - font_ranges[2 * i];
			return 1;
		}
		sum += (uint32_t)font_ranges[2 * i + 1] - font_ranges[2 * i] + 1;
	}
	return 0;
}

void font_glyph_cols(const uint8_t *raw, uint16_t col[16])
{
	uint32_t i;

	for (i = 0; i < 16; i++)
		col[i] = (uint16_t)(raw[2 * i] | raw[2 * i + 1] << 8);
}

uint32_t font_glyph_width(const uint16_t col[16])
{
	uint32_t w = 16;

	while (w && !col[w - 1])
		w--;
	return w;
}

void text_clear(struct text_strip *s)
{
	s->n = 0;
}

void text_add_space(struct text_strip *s, uint32_t w)
{
	while (w-- && s->n < TEXT_COLS)
		s->col[s->n++] = 0;
}

void text_add_glyph(struct text_strip *s, const uint16_t col[16])
{
	uint32_t i, w = font_glyph_width(col);

	for (i = 0; i < w && s->n < TEXT_COLS; i++)
		s->col[s->n++] = col[i];
	text_add_space(s, 1);
}

void text_render(const struct text_strip *s, int32_t x, uint8_t *pix, uint8_t fg)
{
	uint32_t c, y;
	uint16_t v;
	int32_t k;

	for (c = 0; c < 16; c++) {
		k = x + (int32_t)c;
		v = k >= 0 && (uint32_t)k < s->n ? s->col[k] : 0;
		for (y = 0; y < 16; y++)
			pix[y * 16 + c] = v >> y & 1 ? fg : 0;
	}
}
