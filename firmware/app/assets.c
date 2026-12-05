/*
 * assets.c: the vendor's stored resources, read only, pure code (flash
 * reads go through a function the caller passes: flash_read on the
 * target, the golden dump on the host; test/host_assets.c runs it over
 * the whole golden dump).
 *
 * File table (07-storage-app.md 4, stage 1 boot_find_file 0x8005F4): flash
 * 0x6000, 2 pages read; byte 0 = entry count; entry i at +4 + 32 i: +2
 * name (6 chars, NUL padded), +8 u32 reserved KiB, +12 u32 flash offset,
 * +16 u32 used bytes; the byte before +4 + 32 i (+0 of the 32 byte slot
 * that starts at 32 i) is the flag. No checksum.
 *
 * Frame streams (movie_open_from_page 0x23D084, 04-display.md 4.5): a
 * header page at a page boundary of GIF, MOVIE, ALARM, PIC or DIVM:
 *   byte 2 == 0xAA: u16 length at +0, frames from +2, end = +2 + length
 *   byte 4 == 0xAA: u32 length at +0, frames from +4, end = +4 + length
 *   otherwise:      u32 end offset at +0, frames from +0x100
 * (0xFF 0xFF at +0: empty). The vendor opens streams at fixed offsets
 * inside these files (ALARM +0, +0x60000, +0xC0000 alarm slots,
 * +0x120000 hot gallery, +0x2A0000 and +0x2B0000 gif pass; DIVM n *
 * 0x10000; GIF, MOVIE and PIC at +0), all on 64 KiB boundaries, so every
 * 64 KiB of every such file is probed; positions inside a stream already
 * found are skipped.
 *
 * Divoom frame (04-display.md 4.3, G2-link.md 4.3): AA, u16 length
 * (header included), u16 time ms (0 = 500), u8 flag (0 = new palette,
 * else append), u8 count (flag 0: 0 = 256), count x RGB, 256 indices of
 * bpp bits LSB first, bpp from the whole palette size. Checked here: the
 * length equals 7 + 3 n + ceil(256 bpp / 8) and is at most 1100 bytes
 * (GD32 type 0 limit), a palette of at most 256 colours, an append only
 * after a flag 0 frame, every index below the palette size (the GD32
 * does not check it).
 *
 * Animations: the MOVIE file is one stream of 3778 frames without an
 * index (07-storage-app.md open question 7). Every run of equal frame
 * times there starts with a flag 0 frame, so an animation is taken to
 * start at the first flag 0 frame of a stream and at every flag 0 frame
 * whose display time differs from the previous frame's (inferred).
 */
#include "app.h"

const char *const as_file_names[AS_NFILES] = { "GIF", "MOVIE", "ALARM", "PIC", "DIVM" };

static uint32_t rd16(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

static uint32_t rd32(const uint8_t *p)
{
	return rd16(p) | rd16(p + 2) << 16;
}

uint32_t as_bpp(uint32_t n)
{
	uint32_t b = 0;

	n &= 0xFF;
	if (n == 0)
		return 8;
	if (n == 1)
		return 0;
	while ((1U << b) < n)
		b++;
	return b;
}

/* ---- file table ------------------------------------------------------------------- */

int as_table_parse(const uint8_t *raw, struct as_table *t)
{
	uint32_t i, k, kib;
	const uint8_t *e;
	struct as_file *f;

	memset(t, 0, sizeof(*t));
	if (raw[0] == 0 || raw[0] > AS_MAX_FILES)
		return -1;
	for (i = 0; i < raw[0]; i++) {
		e = raw + 4 + 32 * i;
		f = &t->f[i];
		for (k = 0; k < 6 && e[2 + k]; k++) {
			if (e[2 + k] < 0x21 || e[2 + k] > 0x7E)
				return -2;
			f->name[k] = (char)e[2 + k];
		}
		if (!k)
			return -2;
		f->flag = i ? raw[32 * i] : 0;	/* entry 0's flag byte holds the count */
		f->attr0 = e[0];
		f->attr1 = e[1];
		kib = rd32(e + 8);
		f->off = rd32(e + 12);
		f->used = rd32(e + 16);
		if (kib > FLASH_SIZE / 1024)
			return -3;
		f->resv = kib * 1024;
		if (f->off >= FLASH_SIZE || f->resv > FLASH_SIZE - f->off || f->used > f->resv)
			return -3;
	}
	t->n = raw[0];
	return 0;
}

static uint32_t name_eq(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

const struct as_file *as_table_find(const struct as_table *t, const char *name)
{
	uint32_t i;

	for (i = 0; i < t->n; i++)
		if (name_eq(t->f[i].name, name))
			return &t->f[i];
	return 0;
}

/* ---- cached sequential reader for the index walk ----------------------------------------- */

#define RCACHE 1024U

struct rcache {
	as_read_fn rd;
	uint32_t base, valid, errors;
	uint8_t buf[RCACHE];
};

static uint32_t rc_get(struct rcache *c, uint32_t addr, uint8_t *dst, uint32_t n)
{
	uint32_t i;

	if (!c->valid || addr < c->base || addr + n > c->base + RCACHE) {
		c->base = addr & ~(FLASH_PAGE - 1);
		if (c->base > FLASH_SIZE - RCACHE)
			c->base = FLASH_SIZE - RCACHE;
		c->valid = c->rd(c->base, c->buf, RCACHE);
		if (!c->valid) {
			c->errors++;
			return 0;
		}
	}
	for (i = 0; i < n; i++)
		dst[i] = c->buf[addr - c->base + i];
	return 1;
}

/* ---- streams and animations ---------------------------------------------------------------- */

/* Header page at hdr inside a file that ends at limit: first frame and
 * end, 0 if it is no stream. */
static uint32_t probe(struct rcache *c, uint32_t hdr, uint32_t limit, uint32_t *first,
		      uint32_t *end)
{
	uint8_t h[8], f[7];
	uint32_t len;

	if (!rc_get(c, hdr, h, sizeof(h)) || (h[0] == 0xFF && h[1] == 0xFF))
		return 0;
	if (h[2] == 0xAA) {
		*first = hdr + 2;
		len = rd16(h);
	} else if (h[4] == 0xAA) {
		*first = hdr + 4;
		len = rd32(h);
	} else {
		*first = hdr + FLASH_PAGE;
		len = rd32(h);
		if (len < FLASH_PAGE)
			return 0;
		len -= FLASH_PAGE;
	}
	if (*first >= limit || len < 7 || len > limit - *first)
		return 0;
	*end = *first + len;
	/* the first frame must be a flag 0 frame of a sane length */
	if (!rc_get(c, *first, f, sizeof(f)) || f[0] != 0xAA || f[5] != 0 ||
	    rd16(f + 1) < 7 || rd16(f + 1) > AS_FRAME_MAX)
		return 0;
	return 1;
}

static void walk(struct as_index *x, struct rcache *c, struct as_stream *s, uint32_t file)
{
	uint8_t h[7];
	uint32_t a = s->first, len, n, pal = 0, base = 0, t, prev_t = 0, cur = 0, open = 0;

	s->status = AS_STREAM_OK;
	while (a < s->end) {
		if (s->end - a < 7 || !rc_get(c, a, h, sizeof(h)))
			break;
		len = rd16(h + 1);
		if (h[0] != 0xAA || len < 7 || len > AS_FRAME_MAX || len > s->end - a)
			break;
		n = h[5] == 0 ? (h[6] ? h[6] : 256U) : h[6];
		if (h[5] != 0 && !base) {
			s->skipped++;		/* no palette yet: cannot start here */
			a += len;
			continue;
		}
		pal = h[5] == 0 ? n : pal + n;
		if (pal > 256 || len != 7 + 3 * n + (256 * as_bpp(pal) + 7) / 8)
			break;
		base = 1;
		t = rd16(h + 3);
		if (!t)
			t = 500;
		if (h[5] == 0 && (!open || t != prev_t)) {
			if (x->n >= AS_MAX_ANIMS) {
				x->dropped++;
				s->status = AS_STREAM_FULL;
				open = 0;
				break;
			}
			cur = x->n++;
			x->a[cur].start = a;
			x->a[cur].frames = 0;
			x->a[cur].time_ms = (uint16_t)t;
			x->a[cur].file = (uint8_t)file;
			x->a[cur].stream = (uint8_t)x->ns;
			x->count[file]++;
			s->anims++;
			open = 1;
		}
		x->a[cur].frames++;
		x->a[cur].end = a + len;
		s->frames++;
		x->frames++;
		if (len > x->max_frame)
			x->max_frame = len;
		prev_t = t;
		a += len;
	}
	s->stop = a;
	if (a != s->end && s->status == AS_STREAM_OK)
		s->status = AS_STREAM_TRUNCATED;
}

void as_index_build(struct as_index *x, const struct as_table *t, as_read_fn rd)
{
	static struct rcache c;
	const struct as_file *f;
	struct as_stream *s;
	uint32_t file, off, first, end, k, inside;

	memset(x, 0, sizeof(*x));
	c.rd = rd;
	c.valid = 0;
	c.errors = 0;
	for (file = 0; file < AS_NFILES; file++) {
		x->first[file] = x->n;
		f = as_table_find(t, as_file_names[file]);
		if (!f)
			continue;
		for (off = 0; off < f->resv; off += AS_PROBE_STEP) {
			inside = 0;
			for (k = 0; k < x->ns; k++)
				if (f->off + off >= x->s[k].hdr && f->off + off < x->s[k].end)
					inside = 1;
			if (inside)
				continue;
			x->probes++;
			if (!probe(&c, f->off + off, f->off + f->resv, &first, &end))
				continue;
			if (x->ns >= AS_MAX_STREAMS) {
				x->dropped++;
				continue;
			}
			s = &x->s[x->ns];
			memset(s, 0, sizeof(*s));
			s->hdr = f->off + off;
			s->first = first;
			s->end = end;
			s->file = (uint8_t)file;
			walk(x, &c, s, file);
			x->ns++;
		}
	}
	x->read_errors = c.errors;
}

/* ---- frames ---------------------------------------------------------------------------------- */

uint32_t as_frame_time(const uint8_t *f)
{
	uint32_t t = rd16(f + 3);

	return t ? t : 500;
}

const char *as_err_name(uint32_t e)
{
	static const char *const names[] = {
		"ok", "header", "length", "append without palette", "palette over 256",
		"index beyond palette",
	};

	return e < sizeof(names) / sizeof(names[0]) ? names[e] : "?";
}

enum as_err as_frame_decode(const uint8_t *f, uint32_t len, struct as_pal *p,
			    uint8_t *idx)
{
	uint32_t n, total, base, b, i, k, bit, v;
	const uint8_t *px;

	if (len < 7 || len > AS_FRAME_MAX || f[0] != 0xAA || rd16(f + 1) != len)
		return AS_E_HDR;
	n = f[5] == 0 ? (f[6] ? f[6] : 256U) : f[6];
	if (f[5] != 0 && !p->valid)
		return AS_E_NOBASE;
	base = f[5] == 0 ? 0 : p->n;
	total = base + n;
	if (total > 256) {
		p->valid = 0;
		return AS_E_PAL;
	}
	b = as_bpp(total);
	if (len != 7 + 3 * n + (256 * b + 7) / 8) {
		p->valid = 0;
		return AS_E_LEN;
	}
	for (i = 0; i < n; i++) {
		p->rgb[base + i][0] = f[7 + 3 * i];
		p->rgb[base + i][1] = f[8 + 3 * i];
		p->rgb[base + i][2] = f[9 + 3 * i];
	}
	px = f + 7 + 3 * n;
	for (i = 0; i < 256; i++) {
		v = 0;
		for (k = 0; k < b; k++) {
			bit = i * b + k;
			v |= (uint32_t)(px[bit >> 3] >> (bit & 7) & 1) << k;
		}
		if (v >= total) {
			p->valid = 0;
			return AS_E_INDEX;
		}
		idx[i] = (uint8_t)v;
	}
	p->n = total;
	p->valid = 1;
	return AS_OK;
}

/* ---- the GD32 decoder palette ------------------------------------------------------------------ */

uint32_t as_gd_cap(uint32_t n)
{
	uint32_t c = 2 * n;

	return c < 0x20 ? 0x40 : c > 0x100 ? 0x100 : c;
}

void as_gd_set(struct as_gd *g, uint32_t n)
{
	g->valid = 1;
	g->count = n;
	g->cap = as_gd_cap(n);
}

uint32_t as_gd_accept(struct as_gd *g, const uint8_t *f, uint32_t pal_before)
{
	if (f[5] == 0) {
		as_gd_set(g, f[6] ? f[6] : 256U);
		return 1;
	}
	if (g->valid && g->count == pal_before && g->count + f[6] <= g->cap) {
		g->count += f[6];
		return 1;
	}
	return 0;
}

uint32_t as_frame_encode(const struct as_pal *p, const uint8_t *idx, uint32_t time_ms,
			 uint8_t *out)
{
	uint32_t n = p->n, b = as_bpp(n), len = 7 + 3 * n + (256 * b + 7) / 8;
	uint32_t i, k, bit;
	uint8_t *px = out + 7 + 3 * n;

	out[0] = 0xAA;
	out[1] = (uint8_t)len;
	out[2] = (uint8_t)(len >> 8);
	out[3] = (uint8_t)time_ms;
	out[4] = (uint8_t)(time_ms >> 8);
	out[5] = 0;
	out[6] = (uint8_t)n;		/* 256 -> 0 */
	for (i = 0; i < n; i++) {
		out[7 + 3 * i] = p->rgb[i][0];
		out[8 + 3 * i] = p->rgb[i][1];
		out[9 + 3 * i] = p->rgb[i][2];
	}
	memset(px, 0, (256 * b + 7) / 8);
	for (i = 0; i < 256; i++)
		for (k = 0; k < b; k++) {
			bit = i * b + k;
			if (idx[i] >> k & 1)
				px[bit >> 3] |= (uint8_t)(1U << (bit & 7));
		}
	return len;
}
