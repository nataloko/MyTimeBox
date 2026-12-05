/*
 * voicefmt.c: the VOICE file format as pure functions on buffers (plan 15
 * 3.2, 3.4). No flash reads, no player state: voice.c uses it at boot and
 * the maintenance helper (which never links voice.c) will use it to check
 * an image before and after writing it. Host tested (test/host_voice.c).
 *
 *   0x000  52 x { u32 offset from the file start, u32 size }
 *   0x1A0  u32 sum32 of the data bytes, u32 length of the data
 *   0x1A8  optional sound list "TBXS": u8 version 1, u8 count 1..32,
 *          u8 default 1..count, u8 spare, count x { u8 entry, char name[15] }
 *          (ASCII 0x20..0x7E, NUL padded), u32 CRC32 (zlib, little endian)
 *          of the bytes from "TBXS" to the end of the last entry
 *   0x400  data
 *
 * The 600 bytes from 0x1A8 are all zero in the golden file: no list, the
 * stock alarm list.
 */
#include "app.h"

static uint32_t le32(const uint8_t *b)
{
	return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

/* CRC32 as zlib.crc32(p), bitwise */
static uint32_t crc32(const uint8_t *p, uint32_t n)
{
	uint32_t c = 0xFFFFFFFFU, k;

	while (n--) {
		c ^= *p++;
		for (k = 0; k < 8; k++)
			c = c >> 1 ^ (0xEDB88320U & -(c & 1U));
	}
	return ~c;
}

int voice_index_parse(const uint8_t *raw, uint32_t used, struct voice_index *v)
{
	uint32_t i, off, size;

	v->n = 0;
	if (used < VOICE_DATA)
		return -1;
	for (i = 0; i < VOICE_ENTRIES; i++) {
		off = le32(raw + 8 * i);
		size = le32(raw + 8 * i + 4);
		if (off < VOICE_DATA || off >= used || !size || size > used - off)
			return -2;
		v->e[i].off = off;
		v->e[i].size = size;
	}
	v->sum = le32(raw + VOICE_SUM_AT);
	v->length = le32(raw + VOICE_SUM_AT + 4);
	if (v->length > used - VOICE_DATA)
		return -3;
	/* every entry inside the summed data too (review 2026-11-15): the sum32
	 * then covers every byte a prompt plays */
	for (i = 0; i < VOICE_ENTRIES; i++)
		if (v->e[i].off > VOICE_DATA + v->length || v->e[i].size > VOICE_DATA + v->length - v->e[i].off)
			return -2;
	v->n = VOICE_ENTRIES;
	return 0;
}

uint32_t voice_sum32(uint32_t sum, const uint8_t *p, uint32_t n)
{
	while (n--)
		sum += *p++;
	return sum;
}

void voicefmt_stock(struct voice_sounds *l)
{
	/* the stock alarm tunes in the stock menu order (plan 12 D3, plan 15 F3) */
	static const uint8_t stock[VOICE_STOCK_SOUNDS] = { 34, 35, 33, 36, 32, 37, 38, 39, 41, 40, 43, 42 };
	uint32_t i;

	memset(l, 0, sizeof(*l));
	l->n = VOICE_STOCK_SOUNDS;
	l->def = ALARM_SOUND_DEFAULT;
	for (i = 0; i < VOICE_STOCK_SOUNDS; i++)
		l->entry[i] = stock[i];
}

int voicefmt_list_parse(const uint8_t *raw, struct voice_sounds *l)
{
	const uint8_t *p = raw + VOICE_LIST_AT, *e;
	uint32_t i, k, n;

	for (i = 0; i < VOICE_DATA - VOICE_LIST_AT && !p[i]; i++)
		;
	if (i == VOICE_DATA - VOICE_LIST_AT) {
		voicefmt_stock(l);
		return 1;
	}
	if (memcmp(p, "TBXS", 4))
		return -1;
	if (p[4] != 1)
		return -2;
	n = p[5];
	if (n < 1 || n > VOICE_LIST_MAX)
		return -3;
	if (p[6] < 1 || p[6] > n)
		return -4;
	memset(l, 0, sizeof(*l));
	for (i = 0; i < n; i++) {
		e = p + VOICE_LIST_HEAD + i * VOICE_LIST_ENTRY;
		if (e[0] >= VOICE_ENTRIES)
			return -5;
		for (k = 1; k < VOICE_LIST_ENTRY && e[k]; k++)
			if (e[k] < 0x20 || e[k] > 0x7E)
				return -6;
		for (; k < VOICE_LIST_ENTRY; k++)	/* NUL padded: nothing after the first NUL */
			if (e[k])
				return -6;
		l->entry[i] = e[0];
	}
	k = VOICE_LIST_HEAD + n * VOICE_LIST_ENTRY;
	if (crc32(p, k) != le32(p + k))
		return -7;
	l->n = (uint8_t)n;
	l->def = p[6];
	l->listed = 1;
	return 0;
}

void voicefmt_name(const uint8_t *raw, uint32_t i, char *out)
{
	const uint8_t *e = raw + VOICE_LIST_AT + VOICE_LIST_HEAD + i * VOICE_LIST_ENTRY + 1;
	uint32_t k;

	for (k = 0; k < VOICE_LIST_NAME; k++)
		out[k] = (char)e[k];
	out[VOICE_LIST_NAME] = 0;
}

int voicefmt_check(const uint8_t *raw, uint32_t used, struct voice_index *v, struct voice_sounds *l)
{
	int r = voice_index_parse(raw, used, v);

	if (r)
		return r;
	r = voicefmt_list_parse(raw, l);
	return r < 0 ? r - 10 : r;
}
