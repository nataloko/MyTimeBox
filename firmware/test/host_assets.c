/*
 * host_assets.c: app/assets.c and app/font.c on the build host against the
 * golden flash dump.
 *
 *   host_assets <golden dump> <04_PROG.bin>
 *
 *   - file table: the golden table and the swapped one (PROG <-> PROG1,
 *     BOARD <-> BOAR1, as make-flash-patch.py writes it) parse to the 14
 *     entries of analysis/file-table.txt; broken tables are refused; the
 *     CRC32 of the table sector is printed (the boot log shows it)
 *   - the animation index over the whole dump: which streams, how many
 *     frames and animations; every stream whole
 *   - every frame of every animation, played in order as the player does
 *     (as_frame_decode, the GD32 model as_gd_accept, as_frame_encode for
 *     what the GD32 would not take): every frame parses and fits the
 *     1100 byte limit; the picture the GD32 would show is computed by an
 *     independent model of its decoder (written here from G2-link.md 4.3)
 *     from the bytes actually sent and compared with our decoder's
 *   - synthetic frames and streams: each refusal, the append beyond the
 *     GD32 capacity (sent re-encoded, same picture), truncated streams,
 *     the three header flavours, a first frame with flag 1
 *   - FONT: font_index at the range edges (35,203 glyphs in all), glyphs
 *     '0', 'A', ':' and 'g' of the FONT file against bitmaps drawn here,
 *     a text strip of "12:34" against a drawn picture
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

static uint8_t *flash;		/* the 16 MiB image the read function serves */
static uint32_t reads;

static uint32_t rd(uint32_t addr, void *dst, uint32_t len)
{
	if (addr >= FLASH_SIZE || len > FLASH_SIZE - addr)
		return 0;
	memcpy(dst, flash + addr, len);
	reads++;
	return 1;
}

static uint8_t *load(const char *path, size_t want)
{
	FILE *f = fopen(path, "rb");
	uint8_t *b = malloc(want ? want : FLASH_SIZE);
	size_t n;

	if (!f || !b) {
		perror(path);
		exit(2);
	}
	n = fread(b, 1, want ? want : FLASH_SIZE, f);
	fclose(f);
	if (want && n != want) {
		fprintf(stderr, "%s: %zu bytes, expected %zu\n", path, n, want);
		exit(2);
	}
	return b;
}

/* ---- file table ------------------------------------------------------------------ */

static const struct {
	const char *name;
	uint32_t off, resv, used;
} golden_files[14] = {
	{ "BIOS1", 0x8000, 0x6000, 0x5000 }, { "GIF", 0xE000, 0x8000, 0x8000 },
	{ "FONT", 0x16000, 0x114000, 0x113060 }, { "VOICE", 0x12A000, 0x596000, 0x586700 },
	{ "PROG", 0x6C0000, 0xDF000, 0xD26B0 }, { "BOARD", 0x79F000, 0x1000, 0x340 },
	{ "PROG1", 0x7A0000, 0xDF000, 0xD26B0 }, { "BOAR1", 0x87F000, 0x1000, 0x340 },
	{ "PFILE", 0x880000, 0x50000, 0x50000 }, { "LEAVE", 0x8D0000, 0x1F0000, 0x1EF000 },
	{ "MOVIE", 0xAC0000, 0x160000, 0x160000 }, { "PIC", 0xC20000, 0x40000, 0x40000 },
	{ "ALARM", 0xC60000, 0x300000, 0x300000 }, { "DIVM", 0xF60000, 0xA0000, 0x80000 },
};

/* make-flash-patch.py swap_slot_names on the 512 bytes */
static void swap_names(uint8_t *t)
{
	static const char *const pairs[4][2] = {
		{ "PROG", "PROG1" }, { "PROG1", "PROG" }, { "BOARD", "BOAR1" }, { "BOAR1", "BOARD" },
	};
	uint32_t i, k;
	char cur[7];

	for (i = 0; i < t[0]; i++) {
		uint8_t *n = t + 4 + 32 * i + 2;

		memcpy(cur, n, 6);
		cur[6] = 0;
		for (k = 0; k < 4; k++)
			if (!strcmp(cur, pairs[k][0])) {
				memset(n, 0, 6);
				memcpy(n, pairs[k][1], strlen(pairs[k][1]));
				break;
			}
	}
}

static void test_table(void)
{
	uint8_t raw[AS_TABLE_BYTES], bad[AS_TABLE_BYTES];
	struct as_table t;
	uint32_t i, ok = 1;
	const struct as_file *f;

	memcpy(raw, flash + AS_TABLE_ADDR, sizeof(raw));
	CHECK(as_table_parse(raw, &t) == 0 && t.n == 14, "golden table parses, %u entries", t.n);
	for (i = 0; i < 14 && i < t.n; i++)
		if (strcmp(t.f[i].name, golden_files[i].name) || t.f[i].off != golden_files[i].off ||
		    t.f[i].resv != golden_files[i].resv || t.f[i].used != golden_files[i].used) {
			ok = 0;
			printf("entry %u: %s %#x %#x %#x\n", i, t.f[i].name, t.f[i].off,
			       t.f[i].resv, t.f[i].used);
		}
	CHECK(ok, "golden table entries equal analysis/file-table.txt");
	CHECK(t.f[3].flag == 1 && t.f[6].flag == 1 && t.f[4].flag == 0 && t.f[3].attr1 == 0,
	      "flags (VOICE 1, PROG1 1, PROG 0) and VOICE attr1 0");
	f = as_table_find(&t, "MOVIE");
	CHECK(f && f->off == 0xAC0000, "find MOVIE");
	CHECK(!as_table_find(&t, "MOVI") && !as_table_find(&t, "MOVIEX"), "no prefix match");
	printf("file table: golden sector CRC32 %08x, first 512 bytes %08x\n",
	       store_crc32(0, flash + AS_TABLE_ADDR, FLASH_SECTOR),
	       store_crc32(0, raw, sizeof(raw)));

	memcpy(bad, raw, sizeof(bad));
	swap_names(bad);
	CHECK(as_table_parse(bad, &t) == 0 && as_table_find(&t, "PROG")->off == 0x7A0000 &&
	      as_table_find(&t, "PROG1")->off == 0x6C0000 &&
	      as_table_find(&t, "BOARD")->off == 0x87F000, "swapped table parses");
	{
		uint8_t sector[FLASH_SECTOR];

		memcpy(sector, flash + AS_TABLE_ADDR, sizeof(sector));
		memcpy(sector, bad, sizeof(bad));
		printf("file table: swapped sector CRC32 %08x, first 512 bytes %08x\n",
		       store_crc32(0, sector, FLASH_SECTOR), store_crc32(0, bad, sizeof(bad)));
	}

	memcpy(bad, raw, sizeof(bad));
	bad[0] = 0;
	CHECK(as_table_parse(bad, &t) == -1 && t.n == 0, "count 0 refused");
	bad[0] = 16;
	CHECK(as_table_parse(bad, &t) == -1, "count 16 refused");
	bad[0] = 0xFF;
	CHECK(as_table_parse(bad, &t) == -1, "erased table refused");
	memcpy(bad, raw, sizeof(bad));
	bad[4 + 32 * 2 + 2] = 0;
	CHECK(as_table_parse(bad, &t) == -2, "empty name refused");
	memcpy(bad, raw, sizeof(bad));
	bad[4 + 32 * 2 + 3] = 0x07;
	CHECK(as_table_parse(bad, &t) == -2, "control character in a name refused");
	memcpy(bad, raw, sizeof(bad));
	bad[4 + 32 * 13 + 12 + 2] = 0xFF;	/* DIVM offset 0xFF..: off the chip */
	CHECK(as_table_parse(bad, &t) == -3, "offset beyond the chip refused");
	memcpy(bad, raw, sizeof(bad));
	bad[4 + 32 * 13 + 16 + 3] = 0x01;	/* DIVM used > reserved */
	CHECK(as_table_parse(bad, &t) == -3, "used beyond reserved refused");
}

/* ---- an independent model of the GD32 decoder (G2-link.md 4.3) ------------------------ */

struct gd {
	uint32_t has, size, cap;
	uint8_t pal[256][3];
	uint8_t fb[256][3];
};

static uint32_t gd_bpp(uint32_t n)
{
	uint32_t b;

	n &= 0xFF;
	if (!n)
		return 8;
	for (b = 0; b < 9; b++)
		if (n == 1U << b)
			return b;
	for (b = 8; b > 0; b--)
		if (n >> b & 1)
			return b + 1;
	return 0;
}

/* returns 1 if the frame was decoded into fb */
static uint32_t gd_decode(struct gd *g, const uint8_t *f)
{
	uint32_t n, i, k, b, v, bit, base;

	if (f[0] != 0xAA)
		return 0;
	if (f[5] == 0) {
		g->size = f[6] ? f[6] : 256;
		g->cap = 2 * g->size < 0x20 ? 0x40 : 2 * g->size > 0x100 ? 0x100 : 2 * g->size;
		g->has = 1;
		for (i = 0; i < g->size; i++)
			memcpy(g->pal[i], f + 7 + 3 * i, 3);
		n = g->size;
	} else {
		n = f[6];
		if (!g->has || g->size + n > g->cap)
			return 0;
		for (i = 0; i < n; i++)
			memcpy(g->pal[g->size + i], f + 7 + 3 * i, 3);
		g->size += n;
	}
	base = 7 + 3 * n;
	b = gd_bpp(g->size);
	for (i = 0; i < 256; i++) {
		v = 0;
		for (k = 0; k < b; k++) {
			bit = b * i + k;
			v |= (uint32_t)(f[base + (bit >> 3)] >> (bit & 7) & 1) << k;
		}
		memcpy(g->fb[i], g->pal[v], 3);	/* no index check, like the GD32 */
	}
	return 1;
}

/* ---- the player over the whole index --------------------------------------------------------- */

struct play_stats {
	uint32_t frames, raw, encoded, bad, longest, mismatch, gd_refused;
};

static void play_anim(const struct as_anim *a, struct play_stats *ps)
{
	static uint8_t f[AS_FRAME_MAX], e[AS_FRAME_MAX];
	struct as_pal pal = { 0 };
	struct as_gd model = { 0 };
	struct gd g = { 0 };
	uint8_t idx[256];
	uint32_t pos = a->start, len, before, i, n, loop;

	/* twice through, as the player loops */
	for (loop = 0; loop < 2; loop++, pos = a->start) {
		pal.valid = 0;
		while (pos < a->end) {
			len = flash[pos + 1] | flash[pos + 2] << 8;
			if (flash[pos] != 0xAA || len < 7 || len > AS_FRAME_MAX || pos + len > a->end) {
				ps->bad++;
				break;
			}
			memcpy(f, flash + pos, len);
			before = pal.valid ? pal.n : 0;
			ps->frames++;
			if (len > ps->longest)
				ps->longest = len;
			if (as_frame_decode(f, len, &pal, idx) != AS_OK) {
				ps->bad++;
				pos += len;
				continue;
			}
			if (as_gd_accept(&model, f, before)) {
				ps->raw++;
				if (!gd_decode(&g, f))
					ps->gd_refused++;
			} else {
				n = as_frame_encode(&pal, idx, as_frame_time(f), e);
				as_gd_set(&model, pal.n);
				ps->encoded++;
				if (n > AS_FRAME_MAX || !gd_decode(&g, e))
					ps->gd_refused++;
			}
			for (i = 0; i < 256; i++)
				if (memcmp(g.fb[i], pal.rgb[idx[i]], 3)) {
					ps->mismatch++;
					break;
				}
			pos += len;
		}
	}
}

static void test_index(struct as_index *x)
{
	uint8_t raw[AS_TABLE_BYTES];
	struct as_table t;
	struct play_stats ps = { 0 };
	uint32_t i, k, sum, ok, whole = 1, starts_flag0 = 1;
	const struct as_stream *s;

	memcpy(raw, flash + AS_TABLE_ADDR, sizeof(raw));
	as_table_parse(raw, &t);
	reads = 0;
	as_index_build(x, &t, rd);
	printf("index: %u streams, %u animations, %u frames, longest %u bytes, %u probes, "
	       "%u reads of 1 KiB\n", x->ns, x->n, x->frames, x->max_frame, x->probes, reads);
	for (k = 0; k < x->ns; k++) {
		s = &x->s[k];
		printf("  stream %-5s +%06x: frames %06x..%06x, %u frames, %u animations, "
		       "%u skipped, status %u\n", as_file_names[s->file],
		       s->hdr - as_table_find(&t, as_file_names[s->file])->off, s->first, s->end,
		       s->frames, s->anims, s->skipped, s->status);
		if (s->status != AS_STREAM_OK || s->stop != s->end || s->skipped)
			whole = 0;
	}
	printf("  per file: GIF %u MOVIE %u ALARM %u PIC %u DIVM %u animations\n",
	       x->count[AS_GIF], x->count[AS_MOVIE], x->count[AS_ALARM], x->count[AS_PIC],
	       x->count[AS_DIVM]);
	CHECK(whole, "every stream is walked to its stored end, no frame skipped");
	CHECK(x->ns == 3 && x->s[0].file == AS_GIF && x->s[0].hdr == 0xE000 &&
	      x->s[1].file == AS_MOVIE && x->s[1].hdr == 0xAC0000 && x->s[1].end == 0xAC0000 + 0x7DB60 &&
	      x->s[2].file == AS_ALARM && x->s[2].hdr == 0xC60000 + 0x2B0000,
	      "streams: GIF +0, MOVIE +0 (to 0x7DB60), ALARM +0x2B0000 (gif pass slot 2)");
	CHECK(x->s[0].frames == 2 && x->s[1].frames == 3778,
	      "GIF 2 frames, MOVIE 3778 frames (04-display.md 5.3)");
	CHECK(x->read_errors == 0 && x->dropped == 0, "no read errors, nothing dropped");
	CHECK(x->max_frame <= AS_FRAME_MAX, "longest frame %u <= 1100", x->max_frame);
	for (sum = 0, i = 0; i < x->n; i++) {
		sum += x->a[i].frames;
		if (flash[x->a[i].start] != 0xAA || flash[x->a[i].start + 5] != 0)
			starts_flag0 = 0;
	}
	CHECK(sum == x->frames, "animation frame counts add up (%u)", sum);
	CHECK(starts_flag0, "every animation starts with a flag 0 frame");
	ok = 1;
	for (i = 0; i < AS_NFILES; i++)
		for (k = 0; k < x->count[i]; k++)
			if (x->a[x->first[i] + k].file != i)
				ok = 0;
	CHECK(ok, "first[] and count[] select each file's animations");

	for (i = 0; i < x->n; i++)
		play_anim(&x->a[i], &ps);
	printf("player: %u frames played (every animation twice): %u sent unchanged, %u "
	       "re-encoded, %u bad, longest %u bytes\n", ps.frames, ps.raw, ps.encoded, ps.bad,
	       ps.longest);
	CHECK(ps.bad == 0, "every frame parses (%u bad)", ps.bad);
	CHECK(ps.encoded == 0 && ps.raw == ps.frames,
	      "every frame goes to the GD32 unchanged (%u re-encoded)", ps.encoded);
	CHECK(ps.gd_refused == 0 && ps.mismatch == 0,
	      "the GD32 model shows exactly our decoded picture for every frame (%u refused, "
	      "%u differ)", ps.gd_refused, ps.mismatch);
}

/* ---- synthetic frames and streams -------------------------------------------------------------- */

/* a flag 0 frame of n colours (1..256), pixel i = i % n */
static uint32_t make_frame(uint8_t *f, uint32_t flag, uint32_t n, uint32_t total, uint32_t t)
{
	uint32_t b = as_bpp(total), len = 7 + 3 * n + (256 * b + 7) / 8, i, k, bit;

	memset(f, 0, len);
	f[0] = 0xAA;
	f[1] = (uint8_t)len;
	f[2] = (uint8_t)(len >> 8);
	f[3] = (uint8_t)t;
	f[4] = (uint8_t)(t >> 8);
	f[5] = (uint8_t)flag;
	f[6] = (uint8_t)n;
	for (i = 0; i < n; i++) {
		f[7 + 3 * i] = (uint8_t)(i * 7);
		f[8 + 3 * i] = (uint8_t)(i * 13 + flag);
		f[9 + 3 * i] = (uint8_t)(255 - i);
	}
	for (i = 0; i < 256; i++)
		for (k = 0; k < b; k++) {
			bit = i * b + k;
			if ((i % total) >> k & 1)
				f[7 + 3 * n + (bit >> 3)] |= (uint8_t)(1U << (bit & 7));
		}
	return len;
}

static void test_frames(void)
{
	static uint8_t f[2048], e[AS_FRAME_MAX];
	struct as_pal p = { 0 };
	struct as_gd g = { 0 };
	struct gd ref = { 0 };
	uint8_t idx[256];
	uint32_t len, n, i, same;

	CHECK(as_bpp(1) == 0 && as_bpp(2) == 1 && as_bpp(3) == 2 && as_bpp(4) == 2 &&
	      as_bpp(5) == 3 && as_bpp(16) == 4 && as_bpp(17) == 5 && as_bpp(256) == 8 &&
	      as_bpp(255) == 8 && as_bpp(129) == 8, "bits per index rule");
	CHECK(as_gd_cap(1) == 0x40 && as_gd_cap(15) == 0x40 && as_gd_cap(16) == 32 &&
	      as_gd_cap(40) == 80 && as_gd_cap(200) == 256 && as_gd_cap(256) == 256,
	      "GD32 capacity rule");

	len = make_frame(f, 1, 4, 4, 100);
	CHECK(as_frame_decode(f, len, &p, idx) == AS_E_NOBASE, "append before any flag 0 frame");
	len = make_frame(f, 0, 4, 4, 100);
	CHECK(as_frame_decode(f, len, &p, idx) == AS_OK && p.n == 4 && p.valid, "flag 0, 4 colours");
	CHECK(as_frame_decode(f, len - 1, &p, idx) == AS_E_HDR, "length field != bytes");
	f[0] = 0xAB;
	CHECK(as_frame_decode(f, len, &p, idx) == AS_E_HDR, "no AA");
	len = make_frame(f, 0, 4, 4, 100);
	f[6] = 5;
	CHECK(as_frame_decode(f, len, &p, idx) == AS_E_LEN && !p.valid, "count vs length");
	len = make_frame(f, 0, 3, 4, 100);	/* 3 colours, indices up to 3 */
	CHECK(as_frame_decode(f, len, &p, idx) == AS_E_INDEX && !p.valid, "index beyond palette");
	len = make_frame(f, 0, 200, 200, 100);
	CHECK(as_frame_decode(f, len, &p, idx) == AS_OK, "200 colours");
	len = make_frame(f, 1, 57, 257, 100);
	f[6] = 57;
	CHECK(as_frame_decode(f, len, &p, idx) == AS_E_PAL, "palette over 256");
	len = make_frame(f, 0, 256, 256, 0);
	CHECK(len == 1031 && f[6] == 0 && as_frame_decode(f, len, &p, idx) == AS_OK && p.n == 256,
	      "256 colours (count byte 0): 1031 bytes");
	CHECK(as_frame_time(f) == 500, "time 0 means 500 ms");
	f[1] = (uint8_t)1101;
	f[2] = (uint8_t)(1101 >> 8);
	CHECK(as_frame_decode(f, 1101, &p, idx) == AS_E_HDR, "over 1100 bytes refused");

	/* GD32 capacity: 20 colours (cap 40), append 16 (36, fits), append 8 (44 > 40) */
	memset(&p, 0, sizeof(p));
	memset(&g, 0, sizeof(g));
	memset(&ref, 0, sizeof(ref));
	len = make_frame(f, 0, 20, 20, 50);
	CHECK(as_frame_decode(f, len, &p, idx) == AS_OK && as_gd_accept(&g, f, 0) &&
	      gd_decode(&ref, f) && g.cap == 40, "flag 0, 20 colours, GD32 capacity 40");
	len = make_frame(f, 1, 16, 36, 50);
	CHECK(as_frame_decode(f, len, &p, idx) == AS_OK && as_gd_accept(&g, f, 20) &&
	      gd_decode(&ref, f) && g.count == 36, "append 16: 36, GD32 takes it");
	len = make_frame(f, 1, 8, 44, 50);
	CHECK(as_frame_decode(f, len, &p, idx) == AS_OK && p.n == 44, "append 8: 44 for us");
	CHECK(!as_gd_accept(&g, f, 36) && !gd_decode(&ref, f) && g.count == 36,
	      "GD32 would drop the append beyond its capacity");
	n = as_frame_encode(&p, idx, as_frame_time(f), e);
	as_gd_set(&g, p.n);
	same = gd_decode(&ref, e);
	for (i = 0; i < 256 && same; i++)
		same = !memcmp(ref.fb[i], p.rgb[idx[i]], 3);
	CHECK(n == 7 + 3 * 44 + 192 && e[5] == 0 && e[6] == 44 && same && g.cap == 88,
	      "re-encoded as flag 0 of 44 colours (%u bytes): the GD32 shows the same picture", n);
	CHECK(as_frame_decode(e, n, &p, idx) == AS_OK && p.n == 44, "the re-encoded frame parses");
	/* after a skipped frame the next append is not trusted */
	memset(&p, 0, sizeof(p));
	len = make_frame(f, 0, 4, 4, 50);
	as_frame_decode(f, len, &p, idx);
	len = make_frame(f, 0, 3, 4, 50);
	as_frame_decode(f, len, &p, idx);
	len = make_frame(f, 1, 2, 6, 50);
	CHECK(as_frame_decode(f, len, &p, idx) == AS_E_NOBASE, "append after a bad frame refused");
}

/* a synthetic flash with streams in a MOVIE file */
static void test_streams(void)
{
	static uint8_t raw[AS_TABLE_BYTES];
	static struct as_index x;
	struct as_table t;
	uint8_t *saved = flash, *img = calloc(1, FLASH_SIZE);
	uint32_t m = 0x100000, a, len, k;

	memset(img, 0xFF, FLASH_SIZE);
	memset(raw, 0, sizeof(raw));
	raw[0] = 2;
	memcpy(raw + 4 + 2, "MOVIE", 5);
	raw[4 + 8 + 1] = 0x08;			/* 0x800 KiB = 2 MiB */
	raw[4 + 12 + 2] = 0x10;			/* offset 0x100000 */
	raw[4 + 16 + 2] = 0x20;			/* used 2 MiB */
	memcpy(raw + 32 + 4 + 2, "DIVM", 4);
	raw[32 + 4 + 8 + 0] = 0x40;		/* 64 KiB */
	raw[32 + 4 + 12 + 2] = 0x40;		/* offset 0x400000 */
	CHECK(as_table_parse(raw, &t) == 0 && t.n == 2, "synthetic table");
	flash = img;

	/* +0: flavour c, two animations (time 100 then 200) */
	a = m + 0x100;
	a += make_frame(img + a, 0, 4, 4, 100);
	a += make_frame(img + a, 1, 2, 6, 100);
	a += make_frame(img + a, 0, 2, 2, 200);
	a += make_frame(img + a, 0, 2, 2, 200);	/* same time: same animation */
	img[m] = (uint8_t)(a - m);
	img[m + 1] = (uint8_t)((a - m) >> 8);
	img[m + 2] = 0;
	img[m + 3] = 0;
	/* +0x10000: flavour b (byte 4 == AA), one animation */
	a = m + 0x10000 + 4;
	len = make_frame(img + a, 0, 8, 8, 300);
	a += len;
	img[m + 0x10000] = (uint8_t)len;
	img[m + 0x10001] = 0;
	img[m + 0x10002] = 0;
	img[m + 0x10003] = 0;
	/* +0x20000: flavour a (byte 2 == AA), u16 length */
	a = m + 0x20000 + 2;
	len = make_frame(img + a, 0, 2, 2, 400);
	img[m + 0x20000] = (uint8_t)len;
	img[m + 0x20001] = 0;
	/* +0x30000: first frame flag 1: no stream */
	a = m + 0x30000 + 0x100;
	len = make_frame(img + a, 1, 2, 2, 100);
	img[m + 0x30000] = (uint8_t)(0x100 + len);
	img[m + 0x30001] = (uint8_t)((0x100 + len) >> 8);
	img[m + 0x30002] = img[m + 0x30003] = 0;
	/* +0x40000: a broken third frame: truncated after two frames */
	a = m + 0x40000 + 0x100;
	a += make_frame(img + a, 0, 4, 4, 100);
	a += make_frame(img + a, 1, 2, 6, 100);
	len = make_frame(img + a, 1, 2, 8, 100);
	img[a + 6] = 3;				/* count no longer matches the length */
	a += len;
	img[m + 0x40000] = (uint8_t)(a - m - 0x40000);
	img[m + 0x40001] = (uint8_t)((a - m - 0x40000) >> 8);
	img[m + 0x40002] = img[m + 0x40003] = 0;
	/* +0x50000: total beyond the file: no stream */
	img[m + 0x50000] = 0;
	img[m + 0x50001] = 0;
	img[m + 0x50002] = 0x30;
	img[m + 0x50003] = 0;
	make_frame(img + m + 0x50100, 0, 2, 2, 100);
	/* DIVM +0: a stream that starts with two appends (skipped) */
	a = 0x400000 + 0x100;
	make_frame(img + a, 0, 2, 2, 100);
	img[a + 5] = 1;				/* first frame flag 1: the probe refuses */
	img[0x400000] = 0;
	img[0x400001] = 0x02;

	as_index_build(&x, &t, rd);
	CHECK(x.ns == 4, "4 streams found (flavours c, b, a and a truncated one): %u", x.ns);
	CHECK(x.count[AS_MOVIE] == 5 && x.s[0].anims == 2 && x.a[0].frames == 2 &&
	      x.a[1].frames == 2 && x.a[0].time_ms == 100 && x.a[1].time_ms == 200,
	      "flavour c: 2 animations split at the time change (%u, %u frames)",
	      x.a[0].frames, x.a[1].frames);
	CHECK(x.s[1].first == m + 0x10004 && x.s[1].frames == 1 && x.a[2].time_ms == 300,
	      "flavour b: frames from +4");
	CHECK(x.s[2].first == m + 0x20002 && x.s[2].frames == 1 && x.a[3].time_ms == 400,
	      "flavour a: frames from +2");
	CHECK(x.s[3].hdr == m + 0x40000 && x.s[3].status == AS_STREAM_TRUNCATED &&
	      x.s[3].frames == 2 && x.s[3].stop < x.s[3].end, "broken frame: stream truncated");
	CHECK(x.count[AS_DIVM] == 0, "a stream starting with an append is not taken");
	for (k = 0; k < x.n; k++)
		CHECK(img[x.a[k].start + 5] == 0, "animation %u starts with flag 0", k);
	flash = saved;
	free(img);
}

/* ---- font -------------------------------------------------------------------------------------------- */

static const char *const glyph_0[16] = {
	"................", "................", "................", "................",
	".####...........", "#....#..........", "#....#..........", "#....#..........",
	"#....#..........", "#....#..........", "#....#..........", "#....#..........",
	".####...........", "................", "................", "................",
};
static const char *const glyph_A[16] = {
	"................", "................", "................", "................",
	"...#............", "...#............", "..#.#...........", "..#.#...........",
	".#...#..........", ".#...#..........", ".#####..........", "#.....#.........",
	"#.....#.........", "................", "................", "................",
};
static const char *const glyph_colon[16] = {
	"................", "................", "................", "................",
	"................", "................", "#...............", "#...............",
	"................", "................", "................", "#...............",
	"#...............", "................", "................", "................",
};
static const char *const glyph_g[16] = {
	"................", "................", "................", "................",
	"................", "................", ".#####..........", "#....#..........",
	"#....#..........", "#....#..........", "#....#..........", "#...##..........",
	".###.#..........", ".....#..........", ".....#..........", ".####...........",
};
/* "12:34" from the left: '1' (5 columns), blank, '2' (6), blank, ':' (1),
 * blank, then the first column of '3' (rendered from the FONT file by an
 * independent Python script and checked by eye) */
static const char *const strip_1234[16] = {
	"................", "................", "................", "................",
	"..#....####.....", "###...#....#...#", "..#........#.#..", "..#........#.#..",
	"..#.......#.....", "..#.....##......", "..#....#........", "..#...#......#.#",
	"#####.######.#..", "................", "................", "................",
};

static const uint8_t *font_file;

static void glyph(uint32_t cp, uint16_t col[16])
{
	uint32_t gi = 0;

	CHECK(font_index(cp, &gi), "U+%04X in FONT", cp);
	font_glyph_cols(font_file + gi * FONT_GLYPH_BYTES, col);
}

static uint32_t matches(const uint16_t col[16], const char *const rows[16])
{
	uint32_t x, y;

	for (y = 0; y < 16; y++)
		for (x = 0; x < 16; x++)
			if ((col[x] >> y & 1) != (rows[y][x] == '#'))
				return 0;
	return 1;
}

static void test_font(const uint8_t *prog)
{
	static struct text_strip s;
	uint16_t col[16];
	uint8_t pix[256];
	uint32_t i, x, y, ok, idx, sum = 0;
	const char *text = "12:34";

	font_file = flash + 0x16000;
	CHECK(!memcmp(font_ranges, prog + 0x2C28E4 - 0x200000, sizeof(font_ranges)),
	      "font_ranges equals PROG 0x2C28E4");
	for (i = 0; i < 13; i++)
		sum += (uint32_t)font_ranges[2 * i + 1] - font_ranges[2 * i] + 1;
	CHECK(sum == FONT_GLYPHS && sum * FONT_GLYPH_BYTES == 0x113060,
	      "13 ranges = %u glyphs = the FONT file's used size", sum);
	CHECK(font_index(0x21, &idx) && idx == 0, "'!' is glyph 0");
	CHECK(font_index(0x7E, &idx) && idx == 93, "'~' is glyph 93");
	CHECK(font_index(0xA1, &idx) && idx == 94, "U+00A1 is glyph 94");
	CHECK(font_index(0xD8AF, &idx) && idx == FONT_GLYPHS - 1, "U+D8AF is the last glyph");
	CHECK(font_index(0x4E00, &idx) && font_index(0x9FA5, &idx), "CJK range");
	CHECK(!font_index(0x20, &idx) && !font_index(0x7F, &idx) && !font_index(0xA0, &idx) &&
	      !font_index(0x3000, &idx) && !font_index(0xFFFF, &idx) && !font_index(0x10000, &idx),
	      "space, DEL, NBSP, U+3000 (ROM table), U+FFFF are not in FONT");

	glyph('0', col);
	CHECK(matches(col, glyph_0) && font_glyph_width(col) == 6, "glyph '0'");
	glyph('A', col);
	CHECK(matches(col, glyph_A) && font_glyph_width(col) == 7, "glyph 'A'");
	glyph(':', col);
	CHECK(matches(col, glyph_colon) && font_glyph_width(col) == 1, "glyph ':'");
	glyph('g', col);
	CHECK(matches(col, glyph_g), "glyph 'g' (descender to row 15)");

	text_clear(&s);
	for (i = 0; text[i]; i++) {
		glyph((uint8_t)text[i], col);
		text_add_glyph(&s, col);
	}
	CHECK(s.n == 6 + 7 + 2 + 7 + 7, "\"12:34\" is %u columns (glyph widths + 1)", s.n);
	text_render(&s, 0, pix, 3);
	ok = 1;
	for (y = 0; y < 16; y++)
		for (x = 0; x < 16; x++)
			if (pix[y * 16 + x] != (strip_1234[y][x] == '#' ? 3 : 0))
				ok = 0;
	CHECK(ok, "\"12:34\" window at column 0 against the drawn picture");
	text_render(&s, -10, pix, 1);
	ok = 1;
	for (y = 0; y < 16; y++)
		for (x = 0; x < 16; x++)
			if (pix[y * 16 + x] != (x >= 10 && strip_1234[y][x - 10] == '#'))
				ok = 0;
	CHECK(ok, "window at column -10: blank, then the text");
	text_render(&s, (int32_t)s.n, pix, 1);
	for (ok = 1, i = 0; i < 256; i++)
		ok &= pix[i] == 0;
	CHECK(ok, "window after the end is blank");
	text_clear(&s);
	for (i = 0; i < 100; i++)
		text_add_space(&s, 5);
	CHECK(s.n == TEXT_COLS, "strip stops at %u columns", TEXT_COLS);
}

int main(int argc, char **argv)
{
	static struct as_index x;
	uint8_t *prog;

	if (argc != 3) {
		fprintf(stderr, "usage: host_assets <golden dump> <04_PROG.bin>\n");
		return 2;
	}
	flash = load(argv[1], FLASH_SIZE);
	prog = load(argv[2], 0xD26B0);
	test_table();
	test_index(&x);
	test_frames();
	test_streams();
	test_font(prog);
	printf("host_assets: %d of %d checks failed\n", failures, checks);
	return failures ? 1 : 0;
}
