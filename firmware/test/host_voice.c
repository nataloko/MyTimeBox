/*
 * host_voice.c: block 7 (MP3 playback of the VOICE prompts) on the build
 * host.
 *
 *   host_voice <flash image> <out dir>
 *
 * Unit tests:
 *   - voice_index_parse: the index of the image (52 entries), broken
 *     indexes refused; voice_sum32
 *   - the chunked reader (mp3_in): every read call at most MP3_READ_CHUNK
 *     bytes inside one aligned window, all start alignments and range
 *     sizes, the bytes delivered equal the source, the end of the range
 *     (no read past it), a failing read
 *   - frame headers (mp3_hdr_parse) and the sync search (mp3_sync): junk
 *     with false sync words before the first frame, a header split at the
 *     end of the buffer, the last frame of a range, nothing but junk
 *   - the source on prompts of the image copied to memory and damaged:
 *     junk before the first frame, a frame header destroyed in the middle
 *     (resync, the rest decodes), a range cut inside a frame, only junk
 *     (open fails), random bytes (ends, never stalls); the PCM does not
 *     depend on how many frames fill() is asked for
 *   - the TBXS sound list (app/voicefmt.c, plan 15): the golden file has
 *     none (the stock list), an image built as plan 15 3.2 describes it
 *     (entries 32..43 aliased to the sounds, the others to one silent
 *     clip) is accepted, and every refusal: magic, version, count 0 and
 *     33, default 0 and above the count, entry 52, a bad CRC, bad name
 *     bytes, text after the NUL
 *   - loop mode and the gapless tag (plan 16 D6): the tag parser; prompt
 *     3 without a tag plays once; with a tag in front, three passes in a
 *     row each equal the reference decode's samples skip .. skip + n - 1
 *     bit for bit (no gap, nothing doubled at the joins); a stop in the
 *     loop frees everything; n beyond the data, a skip beyond the data
 *     (the trimming dropped), a range cut inside a frame, junk only
 *   - host_voice --loop <file> <offset> <size> <frames> <out.s16> decodes
 *     one entry of a VOICE region in loop mode (check_make_voice.py)
 *   - plan 18 R1, the mono decoder (MAX_NCHAN 1): prompt 3 with every
 *     frame's mode set to stereo is refused at open (nothing decoded,
 *     nothing left on the heap); one such frame in the middle ends the
 *     stream there (the PCM before it as the clean decode's); Helix's
 *     MP3Decode refuses the header itself, its output buffer untouched
 *     (guard words), and decodes the same frame as mono into 576 samples
 *     only; the heap is consistent after all the decodes (heap_check). check.sh also builds this program on the stereo build of Helix
 *     (host_voice_ref, MAX_NCHAN 2, as before plan 18) and compares the 52
 *     prompts' PCM of both, byte for byte
 * Then the real path: drivers/mp3src.c and app/voice.c reading through
 * platform/flash.c (stage 1 replaced by a simulated 16 MiB flash loaded
 * from the image, IRQs checked off in every call), the file table parsed
 * by app/assets.c: voice_boot (index; the background checksum run on a
 * fake clock: ok, then BAD with one data byte changed, then ok again),
 * and every one of the 52 prompts decoded through the audio_source calls
 * the player makes (open, fill of 128 frames, close). Writes
 * <out dir>/NN.s16 (16 bit mono PCM) and <out dir>/summary.txt (one line
 * per prompt) for test/check_voice.py, which compares them with ffmpeg.
 * Decoder RAM: the heap (platform/heap.c) is the real one, so the bytes a
 * stream takes are exact. Exit code 0 when everything passes.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- platform/flash.c with stage 1 replaced ------------------------------------------ */

#define STAGE1_H
#define FLASH_HOST
#define S1_THUNK_LIT 0x008011C4U
#define R_IRQ_MASK   0x00401000U

static uint32_t fake_irq_mask = 0x00180000U, fake_thunk = 0x00805011U, fake_other;
static uint32_t cpsr_i;

static volatile uint32_t *fake_reg(uint32_t a)
{
	if (a == R_IRQ_MASK)
		return &fake_irq_mask;
	if (a == S1_THUNK_LIT)
		return &fake_thunk;
	return &fake_other;
}
#define REG32(a) (*fake_reg(a))

static uint8_t *chip;
static uint32_t s1_reads, s1_bad_irq, max_read_pages;

static uint32_t s1_hw_flash_read_pages(uint32_t page, void *buf, uint32_t n)
{
	if (!cpsr_i || fake_irq_mask != 0)
		s1_bad_irq++;
	s1_reads++;
	if (n > max_read_pages)
		max_read_pages = n;
	if (((uintptr_t)buf & 3) || page > 0xFFFF || page * 256U + n * 256U > 0x1000000U)
		return 0;
	memcpy(buf, chip + page * 256U, n * 256U);
	return 1;
}

static uint32_t s1_hw_flash_write_pages(uint32_t page, const void *buf, uint32_t n)
{
	(void)page;
	(void)buf;
	(void)n;
	return 0;
}

static uint32_t s1_hw_flash_erase_4k(uint32_t sector)
{
	(void)sector;
	return 0;
}

#include "platform.h"
#include "app.h"
#include "audio.h"
#include "mp3src.h"
#include "mp3dec.h"

const struct irq_patch upd_thunk_patch = { S1_THUNK_LIT, 0x00209E19U, 0x00805011U };

/* ---- platform fakes ------------------------------------------------------------------ */

static uint64_t fake_us;
static struct heap heap;
static uint8_t heap_mem[96 * 1024] __attribute__((aligned(8)));
static struct swt_set timers;
static uint32_t quiet;

uint32_t crit_enter(void)
{
	uint32_t old = cpsr_i ? CPSR_I : 0;

	cpsr_i = 1;
	return old;
}

void crit_exit(uint32_t saved)
{
	cpsr_i = saved & CPSR_I ? 1 : 0;
}

uint64_t uptime_us(void) { return fake_us += 3; }
uint32_t uptime_ms(void) { return (uint32_t)(uptime_us() / 1000U); }
void wdt_feed(void) { }
void ev_register(uint16_t type, ev_handler fn) { (void)type; (void)fn; }
int ev_post(uint16_t type, uint16_t aux, uint32_t arg)
{
	(void)type;
	(void)aux;
	(void)arg;
	return 0;
}
void *mem_alloc(uint32_t n) { return heap_alloc(&heap, n); }
void mem_free(void *p) { heap_free(&heap, p); }
int timer_start(uint32_t delay_us, uint32_t period_us, swt_cb cb, void *arg)
{
	return swt_start(&timers, fake_us, delay_us, period_us, cb, arg);
}
void timer_stop(int id) { swt_stop(&timers, id); }

void log_printf(const char *fmt, ...)
{
	va_list ap;

	if (quiet)
		return;
	va_start(ap, fmt);
	printf("     | ");
	vprintf(fmt, ap);
	printf("\n");
	va_end(ap);
}

/* the player is not part of this test */
uint32_t audio_busy(void) { return 0; }
void audio_stop(void) { }
int audio_play_source(struct audio_source *s) { (void)s; return -1; }

static struct as_table table;
const struct as_table *media_table(void) { return &table; }

#include "../platform/flash.c"

/* ---- checks --------------------------------------------------------------------------- */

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

static uint32_t rng = 2026;

static uint32_t rnd(void)
{
	rng ^= rng << 13;
	rng ^= rng >> 17;
	rng ^= rng << 5;
	return rng;
}

static uint32_t le32(const uint8_t *b)
{
	return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

static void put32(uint8_t *b, uint32_t v)
{
	b[0] = (uint8_t)v;
	b[1] = (uint8_t)(v >> 8);
	b[2] = (uint8_t)(v >> 16);
	b[3] = (uint8_t)(v >> 24);
}

/* ---- a byte range in memory, with the read calls checked -------------------------------- */

static uint8_t *mem;
static uint32_t mem_n, mem_calls, mem_bad_chunk, mem_past_end, mem_fail_at = ~0U;
static uint32_t rng_lo, rng_hi;		/* the range the reader may touch */

static uint32_t mem_rd(uint32_t addr, void *dst, uint32_t len)
{
	mem_calls++;
	if (!len || len > MP3_READ_CHUNK ||
	    addr / MP3_READ_CHUNK != (addr + len - 1) / MP3_READ_CHUNK)
		mem_bad_chunk++;
	if (addr < rng_lo || addr + len > rng_hi)
		mem_past_end++;
	if (mem_calls == mem_fail_at || addr + len > mem_n)
		return 0;
	memcpy(dst, mem + addr, len);
	return 1;
}

static void mem_set(const uint8_t *b, uint32_t n)
{
	free(mem);
	mem = malloc(n ? n : 1);
	memcpy(mem, b, n);
	mem_n = n;
	mem_calls = mem_bad_chunk = mem_past_end = 0;
	mem_fail_at = ~0U;
	rng_lo = 0;
	rng_hi = n;
}

/* ---- index -------------------------------------------------------------------------------- */

static void test_index(const uint8_t *voice, uint32_t used)
{
	struct voice_index v;
	uint8_t raw[VOICE_INDEX_BYTES];
	uint32_t i, sum = 0;
	int r;

	memcpy(raw, voice, sizeof(raw));
	r = voice_index_parse(raw, used, &v);
	CHECK(r == 0 && v.n == VOICE_ENTRIES, "index of the image parses: %d", r);
	CHECK(v.e[0].off == 0x400 && v.e[0].size == 0x3AC6, "entry 0: %x %x", v.e[0].off,
	      v.e[0].size);
	for (i = 0; i < VOICE_ENTRIES; i++)
		CHECK(v.e[i].off == le32(voice + 8 * i) && v.e[i].size == le32(voice + 8 * i + 4),
		      "entry %u as stored", i);
	CHECK(v.sum == le32(voice + 0x1A0) && v.length == le32(voice + 0x1A4) &&
	      v.length == used - VOICE_DATA, "sum32 %08x and length %u", v.sum, v.length);
	sum = voice_sum32(0, voice + VOICE_DATA, v.length);
	CHECK(sum == v.sum, "sum32 of the image's data %08x = stored %08x", sum, v.sum);
	CHECK(voice_sum32(voice_sum32(0, voice + VOICE_DATA, 1000), voice + VOICE_DATA + 1000,
			  v.length - 1000) == sum, "sum32 in two parts");

	put32(raw + 8 * 7, 0x3FF);		/* offset inside the index */
	CHECK(voice_index_parse(raw, used, &v) == -2 && v.n == 0, "offset < 0x400 refused");
	memcpy(raw, voice, sizeof(raw));
	put32(raw + 8 * 51 + 4, 0);
	CHECK(voice_index_parse(raw, used, &v) == -2, "size 0 refused");
	memcpy(raw, voice, sizeof(raw));
	put32(raw + 8 * 51 + 4, used - le32(raw + 8 * 51) + 1);
	CHECK(voice_index_parse(raw, used, &v) == -2, "entry past the used bytes refused");
	memcpy(raw, voice, sizeof(raw));
	put32(raw + 8 * 51, 0xFFFFFF00U);
	CHECK(voice_index_parse(raw, used, &v) == -2, "huge offset refused (no overflow)");
	memcpy(raw, voice, sizeof(raw));
	put32(raw + 0x1A4, used);
	CHECK(voice_index_parse(raw, used, &v) == -3, "data length past the file refused");
	memcpy(raw, voice, sizeof(raw));
	CHECK(voice_index_parse(raw, 0x3FF, &v) == -1, "file shorter than the index refused");
	/* every entry inside the summed data too (review M2): the golden data ends at 0x586700 and
	 * its last entry at 0x5866f0 */
	{
		uint32_t end = 0, e;

		for (i = 0; i < VOICE_ENTRIES; i++) {
			e = le32(voice + 8 * i) + le32(voice + 8 * i + 4);
			end = e > end ? e : end;
		}
		memcpy(raw, voice, sizeof(raw));
		put32(raw + 0x1A4, end - VOICE_DATA);
		CHECK(voice_index_parse(raw, used, &v) == 0, "data length ending at the last entry's end "
		      "(%x): taken", end);
		put32(raw + 0x1A4, end - VOICE_DATA - 1);
		CHECK(voice_index_parse(raw, used, &v) == -2 && v.n == 0, "an entry one byte past the summed "
		      "data (inside the used bytes) refused");
		memcpy(raw, voice, sizeof(raw));
		put32(raw + 0x1A4, 0);
		CHECK(voice_index_parse(raw, used, &v) == -2, "data length 0 with entries: refused");
	}
	memset(raw, 0xFF, sizeof(raw));
	CHECK(voice_index_parse(raw, used, &v) < 0, "erased index refused");
}

/* ---- the sound list (plan 15) ------------------------------------------------------------- */

static uint32_t test_crc32(const uint8_t *p, uint32_t n)
{
	uint32_t c = 0xFFFFFFFFU, k;

	while (n--) {
		c ^= *p++;
		for (k = 0; k < 8; k++)
			c = c >> 1 ^ (0xEDB88320U & -(c & 1U));
	}
	return ~c;
}

/* the header (VOICE_DATA bytes) of a plan 15 image with n sounds of 100 bytes each: entries 0..n-1 the sounds, 32..43
 * the sounds again in turn, the others one 50 byte silent clip; the list names "sound <i>" */
static uint32_t build_head(uint8_t *h, uint32_t n, uint32_t def)
{
	uint32_t i, used = VOICE_DATA + n * 100U + 50U, sil = VOICE_DATA + n * 100U, e, o, k;
	uint8_t *l = h + VOICE_LIST_AT;
	char name[32];

	memset(h, 0, VOICE_DATA);
	for (i = 0; i < VOICE_ENTRIES; i++) {
		if (i < n) {
			o = VOICE_DATA + i * 100U;
			k = 100;
		} else if (i >= 32 && i < 44) {
			o = VOICE_DATA + (i - 32) % n * 100U;
			k = 100;
		} else {
			o = sil;
			k = 50;
		}
		put32(h + 8 * i, o);
		put32(h + 8 * i + 4, k);
	}
	put32(h + VOICE_SUM_AT, 12345);
	put32(h + VOICE_SUM_AT + 4, used - VOICE_DATA);
	memcpy(l, "TBXS", 4);
	l[4] = 1;
	l[5] = (uint8_t)n;
	l[6] = (uint8_t)def;
	for (i = 0; i < n; i++) {
		e = VOICE_LIST_HEAD + i * VOICE_LIST_ENTRY;
		l[e] = (uint8_t)i;
		snprintf(name, sizeof(name), "sound %u", i + 1);
		memcpy(l + e + 1, name, strlen(name));
	}
	e = VOICE_LIST_HEAD + n * VOICE_LIST_ENTRY;
	put32(l + e, test_crc32(l, e));
	return used;
}

static void fix_crc(uint8_t *h)
{
	uint8_t *l = h + VOICE_LIST_AT;
	uint32_t e = VOICE_LIST_HEAD + l[5] * VOICE_LIST_ENTRY;

	put32(l + e, test_crc32(l, e));
}

static void test_list(const uint8_t *voice, uint32_t used)
{
	static uint8_t h[VOICE_DATA];
	struct voice_sounds l;
	struct voice_index v;
	char name[16];
	uint32_t i, img;
	int r;

	/* the golden file has no list: the stock one */
	memcpy(h, voice, VOICE_DATA);
	memset(&l, 0x55, sizeof(l));
	r = voicefmt_list_parse(h, &l);
	CHECK(r == 1 && l.n == 12 && l.def == 8 && !l.listed && l.entry[0] == 34 && l.entry[1] == 35 &&
	      l.entry[2] == 33 && l.entry[3] == 36 && l.entry[4] == 32 && l.entry[5] == 37 && l.entry[6] == 38 &&
	      l.entry[7] == 39 && l.entry[8] == 41 && l.entry[9] == 40 && l.entry[10] == 43 &&
	      l.entry[11] == 42 && !l.entry[12], "golden VOICE: no list, the stock list (%d)", r);
	CHECK(voicefmt_check(h, used, &v, &l) == 1 && v.n == VOICE_ENTRIES && l.n == 12,
	      "golden VOICE: index ok, no list");
	memcpy(h, voice, VOICE_DATA);
	put32(h + 8 * 3, 0x10);
	CHECK(voicefmt_check(h, used, &v, &l) == -2, "an index refusal passes through");
	/* a part of the area not zero and not a list: refused, not "no list" */
	memcpy(h, voice, VOICE_DATA);
	h[VOICE_DATA - 1] = 1;
	CHECK(voicefmt_list_parse(h, &l) == -1, "a stray byte in the empty area: bad magic, not 'no list'");

	/* an image as plan 15 3.2 */
	img = build_head(h, 6, 5);
	r = voicefmt_check(h, img, &v, &l);
	CHECK(r == 0 && v.n == VOICE_ENTRIES && l.n == 6 && l.def == 5 && l.listed, "plan 15 image: ok (%d)", r);
	for (i = 0; i < 6; i++)
		CHECK(l.entry[i] == i, "list entry %u = %u", i, l.entry[i]);
	for (i = 0; i < 6; i++) {
		voicefmt_name(h, i, name);
		CHECK(name[15] == 0 && !strncmp(name, "sound ", 6) && name[6] == (char)('1' + i) && !name[7],
		      "name %u: '%s'", i, name);
	}
	CHECK(v.e[32].off == v.e[0].off && v.e[37].off == v.e[5].off && v.e[38].off == v.e[0].off &&
	      v.e[43].off == v.e[5].off && v.e[6].off == v.e[44].off && v.e[6].size == 50,
	      "entries 32..43 alias the sounds in turn, the others the silent clip");
	img = build_head(h, VOICE_LIST_MAX, 32);
	CHECK(voicefmt_check(h, img, &v, &l) == 0 && l.n == 32 && l.def == 32 && l.entry[31] == 31 &&
	      VOICE_LIST_AT + VOICE_LIST_HEAD + 32 * VOICE_LIST_ENTRY + 4 <= VOICE_DATA,
	      "32 sounds: ok and the list fits before the data");
	build_head(h, 1, 1);
	CHECK(voicefmt_list_parse(h, &l) == 0 && l.n == 1 && l.def == 1, "1 sound: ok");

	/* every refusal */
	img = build_head(h, 6, 5);
	h[VOICE_LIST_AT] = 'X';
	CHECK(voicefmt_list_parse(h, &l) == -1 && voicefmt_check(h, img, &v, &l) == -11, "bad magic: -1 (-11)");
	build_head(h, 6, 5);
	h[VOICE_LIST_AT + 4] = 2;
	fix_crc(h);
	CHECK(voicefmt_list_parse(h, &l) == -2, "version 2: -2");
	build_head(h, 6, 5);
	h[VOICE_LIST_AT + 4] = 0;
	CHECK(voicefmt_list_parse(h, &l) == -2, "version 0: -2");
	build_head(h, 6, 5);
	h[VOICE_LIST_AT + 5] = 0;
	CHECK(voicefmt_list_parse(h, &l) == -3, "count 0: -3");
	h[VOICE_LIST_AT + 5] = 33;
	CHECK(voicefmt_list_parse(h, &l) == -3, "count 33: -3");
	build_head(h, 6, 5);
	h[VOICE_LIST_AT + 6] = 0;
	fix_crc(h);
	CHECK(voicefmt_list_parse(h, &l) == -4, "default 0: -4");
	h[VOICE_LIST_AT + 6] = 7;
	fix_crc(h);
	CHECK(voicefmt_list_parse(h, &l) == -4, "default 7 of 6: -4");
	build_head(h, 6, 5);
	h[VOICE_LIST_AT + VOICE_LIST_HEAD + 3 * VOICE_LIST_ENTRY] = 52;
	fix_crc(h);
	CHECK(voicefmt_list_parse(h, &l) == -5, "entry 52: -5");
	h[VOICE_LIST_AT + VOICE_LIST_HEAD + 3 * VOICE_LIST_ENTRY] = 51;
	fix_crc(h);
	CHECK(voicefmt_list_parse(h, &l) == 0 && l.entry[3] == 51, "entry 51: ok");
	build_head(h, 6, 5);
	h[VOICE_LIST_AT + VOICE_LIST_HEAD + 2 * VOICE_LIST_ENTRY + 3] = 0x1F;
	fix_crc(h);
	CHECK(voicefmt_list_parse(h, &l) == -6, "name byte 0x1F: -6");
	h[VOICE_LIST_AT + VOICE_LIST_HEAD + 2 * VOICE_LIST_ENTRY + 3] = 0x7F;
	fix_crc(h);
	CHECK(voicefmt_list_parse(h, &l) == -6, "name byte 0x7F: -6");
	h[VOICE_LIST_AT + VOICE_LIST_HEAD + 2 * VOICE_LIST_ENTRY + 3] = 0xE9;
	fix_crc(h);
	CHECK(voicefmt_list_parse(h, &l) == -6, "name byte 0xE9: -6");
	build_head(h, 6, 5);
	h[VOICE_LIST_AT + VOICE_LIST_HEAD + 2 * VOICE_LIST_ENTRY + 14] = 'x';	/* text after the NUL */
	fix_crc(h);
	CHECK(voicefmt_list_parse(h, &l) == -6, "text after the NUL: -6");
	build_head(h, 6, 5);
	memset(h + VOICE_LIST_AT + VOICE_LIST_HEAD + 16 + 1, 'z', 15);	/* a full 15 character name is fine */
	fix_crc(h);
	voicefmt_name(h, 1, name);
	CHECK(voicefmt_list_parse(h, &l) == 0 && !strcmp(name, "zzzzzzzzzzzzzzz"), "a 15 character name: ok");
	build_head(h, 6, 5);
	h[VOICE_LIST_AT + VOICE_LIST_HEAD + 5] ^= 1;	/* a name byte changed, the CRC kept */
	CHECK(voicefmt_list_parse(h, &l) == -7 && voicefmt_check(h, img, &v, &l) == -17, "bad CRC: -7 (-17)");
	build_head(h, 6, 5);
	h[VOICE_LIST_AT + VOICE_LIST_HEAD + 6 * VOICE_LIST_ENTRY] ^= 0x80;
	CHECK(voicefmt_list_parse(h, &l) == -7, "bad CRC byte: -7");
	/* the index rules still apply with a list */
	build_head(h, 6, 5);
	put32(h + 8 * 10 + 4, 0);
	CHECK(voicefmt_check(h, img, &v, &l) == -2, "a good list with a bad index: the index code");
}

static void run_checksum(void);

/* the same through voice.c: voice_boot reads the header from the simulated flash */
static void test_list_boot(const uint8_t *voice)
{
	static uint8_t h[VOICE_DATA], gold[VOICE_DATA];
	const struct voice_sounds *l;
	char name[16];
	uint8_t *vh = chip + as_table_find(&table, "VOICE")->off;
	uint32_t i;

	quiet = 1;
	memcpy(gold, voice, VOICE_DATA);	/* voice points into chip, which this test changes */
	memcpy(h, gold, VOICE_DATA);
	voice_boot();
	run_checksum();
	l = voice_sounds();
	CHECK(l->n == 12 && l->def == 8 && !l->listed && l->entry[7] == 39, "voice_boot, golden: the stock list");
	CHECK(!voice_sound_name(1, name) && !strcmp(name, "stock 1") && !voice_sound_name(10, name) &&
	      !strcmp(name, "stock 10") && !voice_sound_name(12, name) && !strcmp(name, "stock 12") &&
	      voice_sound_name(0, name) == -1 && voice_sound_name(13, name) == -1,
	      "stock names 'stock 1'..'stock 12', none outside");
	CHECK(voice_entry_size(39) == voice_index()->e[39].size && voice_entry_size(52) == 0, "entry sizes");

	/* a list over the golden index: sounds 1..4 play entries 40, 39, 38, 41 */
	{
		uint8_t *p = h + VOICE_LIST_AT;
		static const uint8_t ent[4] = { 40, 39, 38, 41 };
		static const char *const nm[4] = { "Kalimba", "Morning joy", "A", "123456789012345" };

		memset(p, 0, 600);
		memcpy(p, "TBXS", 4);
		p[4] = 1;
		p[5] = 4;
		p[6] = 2;
		for (i = 0; i < 4; i++) {
			p[8 + 16 * i] = ent[i];
			memcpy(p + 9 + 16 * i, nm[i], strlen(nm[i]));
		}
		put32(p + 8 + 64, test_crc32(p, 8 + 64));
	}
	memcpy(vh, h, VOICE_DATA);
	voice_boot();
	run_checksum();
	l = voice_sounds();
	CHECK(l->n == 4 && l->def == 2 && l->listed && l->entry[0] == 40 && l->entry[1] == 39 &&
	      l->entry[3] == 41 && !strcmp(voice_sum_state(), "ok"), "voice_boot with a list: 4 sounds, default 2, "
	      "checksum still ok");
	CHECK(!voice_sound_name(1, name) && !strcmp(name, "Kalimba") && !voice_sound_name(2, name) &&
	      !strcmp(name, "Morning joy") && !voice_sound_name(4, name) && !strcmp(name, "123456789012345") &&
	      voice_sound_name(5, name) == -1, "names read from the flash");
	/* a damaged list: the stock list, the index still good */
	vh[VOICE_LIST_AT + 20] ^= 0x01;
	voice_boot();
	run_checksum();
	l = voice_sounds();
	CHECK(l->n == 12 && !l->listed && voice_index()->n == VOICE_ENTRIES,
	      "voice_boot with a bad list CRC: the stock list, the index still good");
	/* a WRITE VOICE of the helper that stopped half way (plan 15 3.6): update.py erases the
	 * header sector first and writes it last, so the header reads erased: no prompts (the alarm
	 * rings the beep, voice_play -1) and the stock list for ALARM SOUNDS */
	memset(vh, 0xFF, VOICE_DATA);
	voice_boot();
	l = voice_sounds();
	CHECK(voice_index()->n == 0 && l->n == 12 && l->def == 8 && !l->listed && l->entry[7] == 39 &&
	      !strcmp(voice_sum_state(), "none") && voice_play(39) == -1 && voice_entry_size(39) == 0,
	      "an erased header (WRITE VOICE cut): no prompts, voice_play -1, the stock list, no checksum");
	CHECK(!voice_sound_name(8, name) && !strcmp(name, "stock 8"), "... the stock names");
	/* the header written over data that is not (the order update.py avoids): the index and the
	 * list are taken, the background checksum says BAD */
	memcpy(vh, h, VOICE_DATA);
	vh[VOICE_DATA + 1000] ^= 0x55;
	voice_boot();
	run_checksum();
	CHECK(voice_index()->n == VOICE_ENTRIES && voice_sounds()->listed && !strcmp(voice_sum_state(), "BAD"),
	      "a good header over other data: the list is used, the checksum BAD");
	vh[VOICE_DATA + 1000] ^= 0x55;
	memcpy(vh, gold, VOICE_DATA);
	voice_boot();
	run_checksum();
	CHECK(voice_sounds()->n == 12 && !voice_sounds()->listed, "golden header restored: the stock list");
}

/* ---- chunked reader --------------------------------------------------------------------- */

static void test_reader(void)
{
	static uint8_t src[20000], buf[MP3_IN_BYTES], got[20000];
	struct mp3_in in;
	uint32_t i, start, n, g, k, t, bad = 0, past = 0, wrong = 0, reads = 0, rounds = 0;

	for (i = 0; i < sizeof(src); i++)
		src[i] = (uint8_t)(rnd() >> 7);
	mem_set(src, sizeof(src));
	for (t = 0; t < 3000; t++) {
		start = t < 2048 ? t : rnd() % 4000;		/* every alignment of two windows */
		n = t % 7 == 0 ? rnd() % 40 + 1 : rnd() % (sizeof(src) - start - 1) + 1;
		rng_lo = start;
		rng_hi = start + n;
		mem_calls = mem_bad_chunk = mem_past_end = 0;
		mp3_in_init(&in, mem_rd, start, n, buf, sizeof(buf));
		for (g = 0; g < n;) {
			if (mp3_in_fill(&in)) {
				wrong++;
				break;
			}
			if (!in.len) {
				wrong++;
				break;
			}
			k = rnd() % (in.len + 1);	/* consume a random part */
			if (!k && mp3_in_eof(&in))
				k = in.len;
			memcpy(got + g, in.buf + in.off, k);
			mp3_in_skip(&in, k);
			g += k;
			rounds++;
		}
		if (memcmp(got, src + start, n) || g != n || !mp3_in_eof(&in) || in.len)
			wrong++;
		if (mp3_in_fill(&in) || in.len || in.bytes != n)
			wrong++;			/* at the end: nothing more */
		bad += mem_bad_chunk;
		past += mem_past_end;
		reads += mem_calls;
	}
	CHECK(!wrong, "reader: 3000 ranges (every start alignment 0..2047, random sizes, random "
	      "consumption, %u rounds): bytes equal the source, end found (%u wrong)", rounds,
	      wrong);
	CHECK(!bad, "reader: %u read calls, %u longer than %u bytes or across an aligned window",
	      reads, bad, MP3_READ_CHUNK);
	CHECK(!past, "reader: %u reads outside the range", past);

	/* a full buffer from an aligned start: two chunk calls of exactly 1 KiB */
	rng_lo = 0;
	rng_hi = sizeof(src);
	mem_calls = 0;
	mp3_in_init(&in, mem_rd, 1024, 10000, buf, sizeof(buf));
	CHECK(!mp3_in_fill(&in) && in.len == MP3_IN_BYTES && mem_calls == 2 && in.reads == 2,
	      "aligned start: %u bytes in %u calls", in.len, mem_calls);
	mp3_in_skip(&in, 100);
	mem_calls = 0;
	CHECK(!mp3_in_fill(&in) && in.len == MP3_IN_BYTES && in.off == 0 && mem_calls == 1 &&
	      !memcmp(in.buf, src + 1124, MP3_IN_BYTES), "top up of 100 bytes: one call, data "
	      "moved to the front");
	mp3_in_init(&in, mem_rd, 1000, 100, buf, sizeof(buf));
	mem_calls = 0;
	CHECK(!mp3_in_fill(&in) && in.len == 100 && mem_calls == 2 && mp3_in_eof(&in),
	      "range across a window boundary: split into 24 + 76 (%u calls)", mem_calls);
	mem_fail_at = 2;
	mem_calls = 0;
	mp3_in_init(&in, mem_rd, 0, 5000, buf, sizeof(buf));
	CHECK(mp3_in_fill(&in) == -1 && in.errors == 1 && in.len == 1024,
	      "a failing read is reported (%u bytes before it kept)", in.len);
	mem_fail_at = ~0U;
}

/* ---- headers and sync ------------------------------------------------------------------- */

/* one 104 byte MPEG-2 Layer III frame, 32 kbps, 22050 Hz, mono, no padding */
static void frame32(uint8_t *f)
{
	uint32_t i;

	f[0] = 0xFF;
	f[1] = 0xF3;
	f[2] = 0x40;
	f[3] = 0xC4;
	for (i = 4; i < 104; i++)
		f[i] = (uint8_t)(0x11 * i);
}

static void test_sync(void)
{
	static const uint8_t hdrs[][4] = {
		{ 0xFF, 0xF3, 0x40, 0xC4 },	/* MPEG-2 32 kbps 22050 mono: 104 bytes */
		{ 0xFF, 0xF3, 0x42, 0xC4 },	/* the same, padded: 105 */
		{ 0xFF, 0xF3, 0xA0, 0xC4 },	/* 96 kbps: 313 */
		{ 0xFF, 0xF3, 0xE0, 0x04 },	/* 160 kbps stereo: 522, 1152 samples */
		{ 0xFF, 0xFB, 0x90, 0xC4 },	/* MPEG-1 128 kbps 44100 mono: 417 */
		{ 0xFF, 0xFB, 0x90, 0x04 },	/* MPEG-1 stereo: 2304 samples, refused */
		{ 0xFF, 0xF3, 0x00, 0xC4 },	/* free format: refused */
		{ 0xFF, 0xF3, 0xF0, 0xC4 },	/* bitrate 15: refused */
		{ 0xFF, 0xF3, 0x4C, 0xC4 },	/* rate 3: refused */
		{ 0xFF, 0xF5, 0x40, 0xC4 },	/* Layer II: refused */
		{ 0xFF, 0xEB, 0x40, 0xC4 },	/* version 1 (reserved): refused */
		{ 0xFE, 0xF3, 0x40, 0xC4 },	/* no sync */
	};
	static const int32_t want[] = { 104, 105, 313, 522, 417, -1, -1, -1, -1, -1, -1, -1 };
	uint8_t b[2000];
	struct mp3_hdr h;
	uint32_t i, drop;
	int k;

	for (i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
		k = mp3_hdr_parse(hdrs[i], &h);
		CHECK(want[i] < 0 ? k < 0 : k == 0 && h.len == (uint32_t)want[i],
		      "header %u: %d len %u (want %d)", i, k, k ? 0 : h.len, want[i]);
	}
	mp3_hdr_parse(hdrs[0], &h);
	CHECK(h.version == 1 && h.rate == 22050 && h.kbps == 32 && h.channels == 1 &&
	      h.samples == 576, "MPEG-2 header fields");

	/* frames back to back */
	for (i = 0; i < 10; i++)
		frame32(b + 104 * i);
	k = mp3_sync(b, 1040, 0, &drop);
	CHECK(k == 0, "frames from 0: %d", k);
	/* junk with a false sync word and a false header before the frames */
	memset(b, 0x00, 300);
	b[10] = 0xFF;
	b[11] = 0xF0;		/* sync bits, header refused */
	memcpy(b + 50, hdrs[0], 4);	/* a good header, but no frame 104 bytes later */
	b[200] = 0xFF;
	b[201] = 0xFF;
	b[202] = 0xFF;
	for (i = 0; i < 10; i++)
		frame32(b + 300 + 104 * i);
	k = mp3_sync(b, 1340, 0, &drop);
	CHECK(k == 300, "junk with false syncs, first frame at 300: %d", k);
	/* the next header is not in the buffer yet: keep from the candidate */
	k = mp3_sync(b, 300 + 104, 0, &drop);
	CHECK(k == -1 && drop == 300, "chain not checkable yet: %d drop %u", k, drop);
	/* ... unless the range ends there: the last frame */
	k = mp3_sync(b, 300 + 104, 1, &drop);
	CHECK(k == 300, "last frame of the range: %d", k);
	/* a header split at the end of the buffer */
	k = mp3_sync(b, 302, 0, &drop);
	CHECK(k == -1 && drop == 300, "header split at the end: %d drop %u", k, drop);
	k = mp3_sync(b, 302, 1, &drop);
	CHECK(k == -1 && drop == 302, "... at the end of the range: all dropped (%u)", drop);
	/* a frame cut short at the end of the range: not a frame */
	k = mp3_sync(b, 300 + 60, 1, &drop);
	CHECK(k == -1 && drop == 360, "frame cut at the end of the range: %d drop %u", k, drop);
	/* no sync word: everything goes but a last 0xFF */
	memset(b, 0x55, 100);
	b[99] = 0xFF;
	k = mp3_sync(b, 100, 0, &drop);
	CHECK(k == -1 && drop == 99, "junk ending in 0xFF: drop %u", drop);
	k = mp3_sync(b, 99, 0, &drop);
	CHECK(k == -1 && drop == 99, "junk: drop %u", drop);
	k = mp3_sync(b, 0, 0, &drop);
	CHECK(k == -1 && drop == 0, "empty buffer");
	/* different rate in the next header: not a chain */
	frame32(b);
	frame32(b + 104);
	b[104 + 2] = 0x44;	/* 24000 Hz */
	frame32(b + 208);
	k = mp3_sync(b, 312, 0, &drop);
	CHECK(k == -1 && drop == 208, "rate change in the second header: no chain at 0 or 104, "
	      "208 waits for its next header (%d, drop %u)", k, drop);
	k = mp3_sync(b, 312, 1, &drop);
	CHECK(k == 208, "... the last frame of the range at 208 (%d)", k);
}

/* ---- the source on damaged prompts ------------------------------------------------------ */

/* decode a whole source through the audio_source calls; returns the PCM
 * frames (at most max), -1 if open failed, -2 if it did not end */
static int32_t run_source(struct mp3_src *m, int16_t *pcm, uint32_t max, uint32_t ask,
			  uint32_t *calls)
{
	int16_t buf[4096];
	uint32_t got = 0, c = 0;
	int32_t n;

	if (m->src.open(&m->src))
		return -1;
	for (;;) {
		if (++c > 2000000) {
			m->src.close(&m->src);
			return -2;
		}
		n = m->src.fill(&m->src, buf, ask);
		if (n == AUDIO_FILL_END)
			break;
		if (n < 0 || (uint32_t)n > ask) {
			m->src.close(&m->src);
			return -2;
		}
		if (pcm && got + (uint32_t)n <= max)
			memcpy(pcm + got, buf, (size_t)n * 2);
		got += (uint32_t)n;
	}
	m->src.close(&m->src);
	if (calls)
		*calls = c;
	return (int32_t)got;
}

static int32_t first_diff(const int16_t *a, const int16_t *b, int32_t n)
{
	int32_t i;

	for (i = 0; i < n; i++)
		if (a[i] != b[i])
			return i;
	return -1;
}

static void test_damage(const uint8_t *voice)
{
	static int16_t ref[1600000], pcm[1600000];
	const uint8_t *p3 = voice + le32(voice + 8 * 3);
	uint32_t n3 = le32(voice + 8 * 3 + 4), i, calls, frames, off, k;
	struct mp3_src m;
	uint8_t *b;
	int32_t r, r2;

	/* prompt 3 as stored: the reference */
	mem_set(p3, n3);
	mp3_src_init(&m, "t", mem_rd, 0, n3);
	r = run_source(&m, ref, 1600000, AUDIO_BLOCK_FRAMES, &calls);
	frames = m.st.frames;
	CHECK(r == 983 * 576 && frames == 983 && !m.st.errors && !m.st.lead &&
	      !strcmp(m.st.end, "end-of-data"), "prompt 3: %d PCM frames, %u frames, %u errors, "
	      "lead %u, end %s", r, frames, m.st.errors, m.st.lead, m.st.end);
	CHECK(!mem_bad_chunk && !mem_past_end, "prompt 3: reads in chunks inside the range");
	k = m.st.ram - MP3_IN_BYTES - MP3_PCM_MAX * 2;
	i = MAX_NCHAN > 1 ? 23816 : 13364;	/* plan 18 R1: the mono build */
	CHECK(k >= i && k <= i + 64, "decoder RAM %u bytes: Helix %u (%u on the ARM "
	      "build; this host has 8 byte pointers) + input %u + PCM %u", m.st.ram, k, i,
	      MP3_IN_BYTES, MP3_PCM_MAX * 2);
	CHECK(MAX_NCHAN > 1 || (m.st.heap >= MP3_SRC_HEAP && m.st.heap <= MP3_SRC_HEAP + 64),
	      "heap of an open source %u bytes: MP3_SRC_HEAP %u (the ARM build) plus the host's "
	      "longer pointers", m.st.heap, MP3_SRC_HEAP);
	/* other fill sizes give the same PCM */
	for (k = 0; k < 3; k++) {
		static const uint32_t asks[3] = { 1, 1000, 4096 };

		mem_set(p3, n3);
		mp3_src_init(&m, "t", mem_rd, 0, n3);
		r2 = run_source(&m, pcm, 1600000, asks[k], 0);
		CHECK(r2 == r && !memcmp(pcm, ref, (size_t)r * 2), "fill of %u frames: same PCM "
		      "(%d frames, first difference at %d)", asks[k], r2, first_diff(pcm, ref, r));
	}

	/* junk before the first frame: 100 bytes with false syncs */
	b = malloc(n3 + 100);
	for (i = 0; i < 100; i++)
		b[i] = (uint8_t)rnd();
	b[20] = 0xFF;
	b[21] = 0xF3;
	b[22] = 0x40;
	b[23] = 0xC4;
	b[60] = 0xFF;
	b[61] = 0xFB;
	memcpy(b + 100, p3, n3);
	mem_set(b, n3 + 100);
	mp3_src_init(&m, "t", mem_rd, 0, n3 + 100);
	r2 = run_source(&m, pcm, 1600000, AUDIO_BLOCK_FRAMES, 0);
	CHECK(r2 == r && m.st.lead == 100 && !m.st.resyncs && !memcmp(pcm, ref, (size_t)r * 2),
	      "100 junk bytes with false syncs first: lead %u, same PCM", m.st.lead);

	/* frame 300's header destroyed: resync, one frame lost, the rest decodes */
	memcpy(b, p3, n3);
	for (off = 0, i = 0; i < 300; i++) {
		struct mp3_hdr h;

		mp3_hdr_parse(b + off, &h);
		off += h.len;
	}
	b[off] = 0x00;
	b[off + 1] = 0x00;
	mem_set(b, n3);
	mp3_src_init(&m, "t", mem_rd, 0, n3);
	r2 = run_source(&m, pcm, 1600000, AUDIO_BLOCK_FRAMES, &calls);
	CHECK(r2 > 0 && m.st.errors >= 1 && m.st.resyncs == 1 && m.st.frames >= frames - 3 &&
	      !strcmp(m.st.end, "end-of-data") && !memcmp(pcm, ref, 299 * 576 * 2),
	      "header of frame 300 destroyed: %d PCM frames, %u frames, %u errors, %u resyncs "
	      "(%u bytes skipped), end %s; the first 299 frames equal", r2, m.st.frames,
	      m.st.errors, m.st.resyncs, m.st.skipped, m.st.end);
	CHECK(r2 >= r - 3 * 576, "... the stream keeps its length within 3 frames (%d of %d)", r2,
	      r);

	/* side info garbage in frame 500 (header intact): silence or errors, no stall */
	memcpy(b, p3, n3);
	for (off = 0, i = 0; i < 500; i++) {
		struct mp3_hdr h;

		mp3_hdr_parse(b + off, &h);
		off += h.len;
	}
	for (i = 4; i < 60; i++)
		b[off + i] = (uint8_t)rnd();
	mem_set(b, n3);
	mp3_src_init(&m, "t", mem_rd, 0, n3);
	r2 = run_source(&m, pcm, 1600000, AUDIO_BLOCK_FRAMES, 0);
	CHECK(r2 >= r - 4 * 576 && !strcmp(m.st.end, "end-of-data") &&
	      !memcmp(pcm, ref, 499 * 576 * 2), "side info and data of frame 500 garbled: %d PCM "
	      "frames, %u errors (last %d), %u resyncs", r2, m.st.errors, m.st.last_err,
	      m.st.resyncs);

	/* the range cut inside a frame */
	mem_set(p3, n3);
	mp3_src_init(&m, "t", mem_rd, 0, n3 / 2 + 37);
	r2 = run_source(&m, pcm, 1600000, AUDIO_BLOCK_FRAMES, 0);
	CHECK(r2 > 0 && !memcmp(pcm, ref, (size_t)r2 * 2) && !mem_past_end &&
	      !strcmp(m.st.end, "truncated-frame"), "range cut inside a frame: %d PCM frames "
	      "equal, end %s", r2, m.st.end);

	/* nothing but junk: open fails, nothing stays allocated */
	{
		struct heap_stats a, z;

		memset(b, 0x00, 5000);
		mem_set(b, 5000);
		heap_get_stats(&heap, &a);
		mp3_src_init(&m, "t", mem_rd, 0, 5000);
		CHECK(m.src.open(&m.src) == -1 && !strcmp(m.st.end, "no-frame"),
		      "only junk: open fails (%s)", m.st.end ? m.st.end : "?");
		heap_get_stats(&heap, &z);
		CHECK(z.used == a.used, "... and frees everything (%u -> %u)", a.used, z.used);
		mp3_src_init(&m, "t", mem_rd, 0, 0);
		CHECK(m.src.open(&m.src) == -1, "empty range: open fails");
	}

	/* random bytes: whatever it finds, it ends */
	for (k = 0; k < 20; k++) {
		for (i = 0; i < 65536; i++)
			b[i] = (uint8_t)rnd();
		for (i = 0; i < 40; i++) {	/* sprinkle plausible headers */
			off = rnd() % 65000;
			memcpy(b + off, p3 + 300 + (i & 1) * 104, 4);
		}
		mem_set(b, 65536);
		mp3_src_init(&m, "t", mem_rd, 0, 65536);
		r2 = run_source(&m, 0, 0, AUDIO_BLOCK_FRAMES, &calls);
		CHECK(r2 != -2 && calls < 70000, "random bytes %u: ends (%d, %u calls, %u errors, %u "
		      "resyncs)", k, r2, calls, m.st.errors, m.st.resyncs);
	}
	free(b);
}

/* ---- plan 18 R1: the mono decoder ------------------------------------------------------- */

#if MAX_NCHAN < 2
static void test_stereo(const uint8_t *voice)
{
	static int16_t ref[1600000], pcm[1600000];
	static short out[2 * 1152 + 64];
	const uint8_t *p3 = voice + le32(voice + 8 * 3);
	uint32_t n3 = le32(voice + 8 * 3 + 4), i, k, off, mid = 0;
	struct heap_stats a, z;
	struct mp3_hdr h;
	struct mp3_src m;
	MP3FrameInfo fi;
	HMP3Decoder d;
	unsigned char *p;
	uint8_t *b = malloc(n3);
	int32_t r, r2;
	int left, err;

	mem_set(p3, n3);
	mp3_src_init(&m, "t", mem_rd, 0, n3);
	r = run_source(&m, ref, 1600000, AUDIO_BLOCK_FRAMES, 0);
	/* every frame's mode bits 11 (mono) -> 00 (stereo) */
	memcpy(b, p3, n3);
	for (off = 0, i = 0; off + 4 <= n3 && !mp3_hdr_parse(b + off, &h); i++, off += h.len) {
		if (i == 500)
			mid = off;
		b[off + 3] &= 0x3F;
	}
	heap_get_stats(&heap, &a);
	mem_set(b, n3);
	mp3_src_init(&m, "t", mem_rd, 0, n3);
	r2 = run_source(&m, pcm, 1600000, AUDIO_BLOCK_FRAMES, 0);
	heap_get_stats(&heap, &z);
	CHECK(i == 983 && off == n3 && r2 == -1 && !strcmp(m.st.end, "stereo") && !m.decodes &&
	      !m.st.frames && z.used == a.used && !m.dec && !m.mem,
	      "plan 18: prompt 3 as stereo (%u frames): refused at open (%d, %s), no decode, the heap "
	      "as before", i, r2, m.st.end);
	/* frame 500 alone stereo: the stream ends there, before Helix sees it */
	memcpy(b, p3, n3);
	b[mid + 3] &= 0x3F;
	mem_set(b, n3);
	mp3_src_init(&m, "t", mem_rd, 0, n3);
	r2 = run_source(&m, pcm, 1600000, AUDIO_BLOCK_FRAMES, 0);
	heap_get_stats(&heap, &z);
	CHECK(r == 983 * 576 && r2 == 500 * 576 && m.st.frames == 500 && m.decodes == 500 &&
	      !strcmp(m.st.end, "format-change") && !memcmp(pcm, ref, (size_t)r2 * 2) && z.used == a.used,
	      "plan 18: a stereo frame in the middle (frame 500): the stream ends there (%d PCM frames, "
	      "%u decodes, %s), the PCM before it as the clean decode's", r2, m.decodes, m.st.end);
	/* Helix itself: the header refused, nothing written; as mono 576 samples and no more */
	d = MP3InitDecoder();
	memcpy(b, p3, n3);
	b[3] &= 0x3F;
	for (i = 0; i < sizeof(out) / 2; i++)
		out[i] = 0x5A5A;
	p = b;
	left = (int)n3;
	err = MP3Decode(d, &p, &left, out, 0);
	for (i = 0; i < sizeof(out) / 2 && out[i] == 0x5A5A; i++)
		;
	CHECK(d && err == ERR_MP3_INVALID_FRAMEHEADER && p == b && left == (int)n3 && i == sizeof(out) / 2,
	      "plan 18: Helix's MP3Decode refuses a stereo header (%d), its output untouched (%u of %u "
	      "guard words)", err, i, (uint32_t)(sizeof(out) / 2));
	b[3] |= 0xC0;
	err = MP3Decode(d, &p, &left, out, 0);
	MP3GetLastFrameInfo(d, &fi);
	for (k = 576; k < sizeof(out) / 2 && out[k] == 0x5A5A; k++)
		;
	CHECK(err == ERR_MP3_NONE && fi.nChans == 1 && fi.outputSamps == 576 && k == sizeof(out) / 2,
	      "plan 18: the same frame as mono: %d samples, %d channel, nothing written after them",
	      fi.outputSamps, fi.nChans);
	MP3FreeDecoder(d);
	heap_get_stats(&heap, &z);
	CHECK(z.used == a.used && !heap_check(&heap) && !z.bad_frees,
	      "plan 18: the decoder freed, the heap consistent after every decode so far (Helix's vbuf, sized "
	      "for the two halves of its FIFO and MAX_NCHAN channels, overran into the next block when only "
	      "MAX_NCHAN was lowered)");
	free(b);
}
#endif

/* ---- loop mode and the gapless tag (plan 16 D6) ----------------------------------------- */

/* open, fill blocks until want PCM frames (or the end), close; the frames got */
static uint32_t run_loop(struct mp3_src *m, int16_t *pcm, uint32_t want)
{
	int16_t buf[2 * AUDIO_BLOCK_FRAMES];	/* a stereo source in host_voice_ref (plan 18) */
	uint32_t got = 0, c = 0, n;
	int32_t r;

	if (m->src.open(&m->src))
		return 0;
	while (got < want && ++c < 4000000) {
		r = m->src.fill(&m->src, buf, AUDIO_BLOCK_FRAMES);
		if (r == AUDIO_FILL_END)
			break;
		n = (uint32_t)r;
		if (n > want - got)
			n = want - got;
		if (m->src.channels == 1)
			memcpy(pcm + got, buf, n * 2);
		got += n;
	}
	m->src.close(&m->src);
	return got;
}

static void test_tag(void)
{
	static const struct {
		const char *s;
		uint32_t len, skip, n;
	} t[] = {
		{ "TBXG skip=1105 n=72765\n", 23, 1105, 72765 },
		{ "TBXG skip=0 n=1\n\xFF\xF3", 16, 0, 1 },
		{ "TBXG skip=65536 n=999999999\n", 28, 65536, 999999999 },
		{ "TBXG skip=65537 n=5\n", 0, 0, 0 },		/* skip too big */
		{ "TBXG skip=1105 n=0\n", 0, 0, 0 },		/* n 0 */
		{ "TBXG skip=1105 n=1234567890\n", 0, 0, 0 },	/* 10 digits */
		{ "TBXG skip=1105 n=72765", 0, 0, 0 },		/* no newline */
		{ "TBXG skip=1105 n=72765\r\n", 0, 0, 0 },
		{ "TBXG skip= n=5\n", 0, 0, 0 },
		{ "TBXG skip=5  n=5\n", 0, 0, 0 },
		{ "tbxg skip=5 n=5\n", 0, 0, 0 },
		{ "TBXS skip=5 n=5\n", 0, 0, 0 },
		{ "\xFF\xF3\x80\xC4", 0, 0, 0 },
		{ "", 0, 0, 0 },
	};
	uint32_t i, skip, n, len;

	for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		skip = n = 7;
		len = mp3_tag_parse((const uint8_t *)t[i].s, (uint32_t)strlen(t[i].s), &skip, &n);
		CHECK(len == t[i].len && (!len || (skip == t[i].skip && n == t[i].n)),
		      "tag %u: length %u (want %u), skip %u, n %u", i, len, t[i].len, skip, n);
	}
	len = mp3_tag_parse((const uint8_t *)"TBXG skip=1105 n=72765\n", 10, &skip, &n);
	CHECK(!len, "tag cut by the buffer: none");
}

static void test_loop(const uint8_t *voice)
{
	static int16_t ref[600000], pcm[1900000];
	const uint8_t *p3 = voice + le32(voice + 8 * 3);
	uint32_t n3 = le32(voice + 8 * 3 + 4), i, k, got, tn, skip = 1105, total, ok;
	struct heap_stats a, z;
	struct mp3_src m;
	char tag[48];
	uint8_t *b;
	int32_t r;

	test_tag();
	/* prompt 3 decoded once: the reference */
	mem_set(p3, n3);
	mp3_src_init(&m, "t", mem_rd, 0, n3);
	r = run_source(&m, ref, 600000, AUDIO_BLOCK_FRAMES, 0);
	CHECK(r == 983 * 576, "loop reference: prompt 3, %d PCM frames", r);

	/* no tag: the loop mode is off, the stream ends as voice_play's (the alarm starts it again) */
	mem_set(p3, n3);
	mp3_src_init(&m, "t", mem_rd, 0, n3);
	m.loop = 1;
	got = run_loop(&m, pcm, 3 * (uint32_t)r);
	CHECK(got == (uint32_t)r && !m.loop && !m.st.loops && !strcmp(m.st.end, "end-of-data") &&
	      !memcmp(pcm, ref, got * 2), "loop mode without a tag: plays once, same PCM, ends (%u, %s)",
	      got, m.st.end);

	/* a tag in front of prompt 3: each pass hands out ref[skip .. skip + total), three passes
	 * in a row with nothing between them, bit for bit (the decoder state carried over the join
	 * only reaches into the skipped samples) */
	total = (uint32_t)r - skip - 300;
	tn = (uint32_t)snprintf(tag, sizeof(tag), "TBXG skip=%u n=%u\n", skip, total);
	b = malloc(n3 + tn);
	memcpy(b, tag, tn);
	memcpy(b + tn, p3, n3);
	mem_set(b, n3 + tn);
	mp3_src_init(&m, "t", mem_rd, 0, n3 + tn);
	m.loop = 1;
	heap_get_stats(&heap, &a);
	got = run_loop(&m, pcm, 3 * total + 5000);
	heap_get_stats(&heap, &z);
	for (k = 0, ok = 1; k < 3; k++)
		if (memcmp(pcm + k * total, ref + skip, total * 2)) {
			ok = 0;
			for (i = 0; i < total && pcm[k * total + i] == ref[skip + i]; i++)
				;
			printf("     | pass %u differs first at sample %u: %d, want %d\n", k, i,
			       pcm[k * total + i], ref[skip + i]);
		}
	CHECK(got == 3 * total + 5000 && m.loop && m.tag_len == tn && m.skip == skip &&
	      m.total == total && m.st.loops == 3 && !m.st.lead && !m.st.resyncs && !m.st.errors,
	      "tagged prompt 3 in loop mode: %u PCM frames, tag %u bytes, %u loops, lead %u, "
	      "resyncs %u, errors %u", got, m.tag_len, m.st.loops, m.st.lead, m.st.resyncs,
	      m.st.errors);
	CHECK(ok, "tagged: passes 1, 2 and 3 each equal the reference's samples %u .. %u", skip,
	      skip + total - 1);
	CHECK(!memcmp(pcm + 3 * total, ref + skip, 5000 * 2), "tagged: the 4th pass starts the same");
	CHECK(!strcmp(m.st.end, "closed") && z.used == a.used, "a stop during the loop: closed, the heap "
	      "as before (%s, %u -> %u)", m.st.end, a.used, z.used);
	CHECK(!mem_past_end && !mem_bad_chunk, "tagged: reads in chunks inside the range");

	/* n beyond the data: each pass runs to the end of the data and starts again */
	tn = (uint32_t)snprintf(tag, sizeof(tag), "TBXG skip=%u n=999999\n", skip);
	memcpy(b, tag, tn);
	memcpy(b + tn, p3, n3);
	mem_set(b, n3 + tn);
	mp3_src_init(&m, "t", mem_rd, 0, n3 + tn);
	m.loop = 1;
	k = (uint32_t)r - skip;
	got = run_loop(&m, pcm, 2 * k + 1000);
	CHECK(got == 2 * k + 1000 && m.st.loops == 2 && !memcmp(pcm, ref + skip, k * 2) &&
	      !memcmp(pcm + k, ref + skip, k * 2), "n beyond the data: passes of %u frames to the end "
	      "of the data (%u loops)", k, m.st.loops);

	/* a skip longer than the data: nothing would play, so the trimming is dropped */
	tn = (uint32_t)snprintf(tag, sizeof(tag), "TBXG skip=60000 n=1000\n");
	memcpy(b, tag, tn);
	memcpy(b + tn, p3, 40 * 208);		/* about 40 frames: 23,040 samples */
	mem_set(b, tn + 40 * 208);
	mp3_src_init(&m, "t", mem_rd, 0, tn + 40 * 208);
	m.loop = 1;
	got = run_loop(&m, pcm, 200000);
	CHECK(got == 200000 && m.st.tag_dropped && !m.skip && !m.total && m.st.loops >= 5,
	      "a skip beyond the data: the trimming dropped, it loops untrimmed (%u frames, %u loops)",
	      got, m.st.loops);

	/* the range cut inside a frame with a tag: the cut frame ends the pass, the loop goes on */
	tn = (uint32_t)snprintf(tag, sizeof(tag), "TBXG skip=%u n=999999\n", skip);
	memcpy(b, tag, tn);
	memcpy(b + tn, p3, n3);
	mem_set(b, tn + n3 / 2 + 37);
	mp3_src_init(&m, "t", mem_rd, 0, tn + n3 / 2 + 37);
	m.loop = 1;
	got = run_loop(&m, pcm, 600000);
	CHECK(got == 600000 && m.st.loops >= 2 && !mem_past_end, "a tagged range cut inside a frame: "
	      "loops on (%u loops)", m.st.loops);

	/* nothing but junk after a tag: open fails as before */
	memcpy(b, tag, tn);
	memset(b + tn, 0, 3000);
	mem_set(b, tn + 3000);
	mp3_src_init(&m, "t", mem_rd, 0, tn + 3000);
	m.loop = 1;
	CHECK(m.src.open(&m.src) == -1, "a tag and junk only: open fails");
	free(b);
}

/* host_voice --loop <file> <offset> <size> <PCM frames> <out.s16>: one entry of a VOICE
 * region file decoded in loop mode (check_make_voice.py compares the joins with the source) */
static int loop_main(char **argv)
{
	static int16_t pcm[8000000];
	struct mp3_src m;
	uint32_t off = (uint32_t)strtoul(argv[3], 0, 0), size = (uint32_t)strtoul(argv[4], 0, 0);
	uint32_t want = (uint32_t)strtoul(argv[5], 0, 0), got;
	uint8_t *b;
	FILE *f = fopen(argv[2], "rb");
	long n;

	if (!f || fseek(f, 0, SEEK_END) || (n = ftell(f)) < 0 || (uint64_t)off + size > (uint64_t)n ||
	    want > sizeof(pcm) / 2) {
		fprintf(stderr, "host_voice --loop: bad file or arguments\n");
		return 2;
	}
	b = malloc(size);
	fseek(f, (long)off, SEEK_SET);
	if (fread(b, 1, size, f) != size)
		return 2;
	fclose(f);
	mem_set(b, size);
	free(b);
	mp3_src_init(&m, "loop", mem_rd, 0, size);
	m.loop = 1;
	got = run_loop(&m, pcm, want);
	f = fopen(argv[6], "wb");
	if (!f || fwrite(pcm, 2, got, f) != got || fclose(f))
		return 2;
	printf("loop=%u tag=%u skip=%u n=%u loops=%u frames=%u errors=%u resyncs=%u lead=%u got=%u "
	       "end=%s\n", m.loop, m.tag_len, m.skip, m.total, m.st.loops, m.st.frames, m.st.errors,
	       m.st.resyncs, m.st.lead, got, m.st.end ? m.st.end : "-");
	return 0;
}

/* ---- the real path: flash.c, voice.c, all 52 prompts ------------------------------------ */

static uint32_t chunk_bad, chunk_calls;

static uint32_t checked_flash_read(uint32_t addr, void *dst, uint32_t len)
{
	chunk_calls++;
	if (!len || len > MP3_READ_CHUNK ||
	    addr / MP3_READ_CHUNK != (addr + len - 1) / MP3_READ_CHUNK)
		chunk_bad++;
	return flash_read(addr, dst, len);
}

static void run_checksum(void)
{
	uint32_t n = 0;

	while (!strcmp(voice_sum_state(), "pending") && n++ < 100000) {
		fake_us += 10000;
		swt_run(&timers, fake_us);
	}
}

static void test_all(const char *outdir)
{
	static const uint32_t lead_want[VOICE_ENTRIES] = {
		[9] = 80, [15] = 28, [38] = 28, [41] = 4, [42] = 4, [43] = 28, [45] = 28, [46] = 4,
	};
	/* 41, 42 and 46 start without an Info frame, cut out of a longer
	 * stream: their first frames refer to bit reservoir bytes that are
	 * not in the entry (MP3Decode: main data underflow), played as one
	 * frame of silence each */
	static const uint32_t err_want[VOICE_ENTRIES] = { [41] = 1, [42] = 1, [46] = 2 };
	static int16_t pcm[3000 * 576];
	const struct voice_index *v;
	struct mp3_src m;
	struct heap_stats a, b, z;
	FILE *sum, *f;
	char path[512];
	uint32_t n, total = 0, s1_before, ok_all = 1, heap_max = 0, ram = 0, heap_bytes = 0;
	uint32_t a32;
	int32_t r;

	quiet = 0;
	voice_boot();
	v = voice_index();
	CHECK(v->n == VOICE_ENTRIES, "voice_boot: VOICE found by name, index parsed");
	CHECK(voice_addr(0) == 0x12A400 && voice_addr(51) == 0x12A000 + v->e[51].off,
	      "entry addresses from the file table (0 at %06x)", voice_addr(0));
	CHECK(!strcmp(voice_sum_state(), "pending"), "checksum pending after boot");
	run_checksum();
	CHECK(!strcmp(voice_sum_state(), "ok"), "background checksum: %s", voice_sum_state());
	a32 = 0x12A000 + VOICE_DATA + 123456;
	chip[a32] ^= 0x10;
	voice_boot();
	run_checksum();
	CHECK(!strcmp(voice_sum_state(), "BAD"), "one data byte changed: %s", voice_sum_state());
	chip[a32] ^= 0x10;
	voice_boot();
	run_checksum();
	CHECK(!strcmp(voice_sum_state(), "ok"), "restored: %s", voice_sum_state());
	quiet = 1;

	snprintf(path, sizeof(path), "%s/summary.txt", outdir);
	sum = fopen(path, "w");
	if (!sum) {
		perror(path);
		exit(2);
	}
	for (n = 0; n < VOICE_ENTRIES; n++) {
		mp3_src_init(&m, "voice", checked_flash_read, voice_addr(n), v->e[n].size);
		heap_get_stats(&heap, &a);
		if (m.src.open(&m.src)) {
			CHECK(0, "prompt %u: open failed (%s)", n, m.st.end);
			ok_all = 0;
			continue;
		}
		heap_get_stats(&heap, &b);
		m.src.close(&m.src);
		heap_get_stats(&heap, &z);
		CHECK(z.used == a.used, "prompt %u: open and close leave the heap as it was", n);
		if (b.used - a.used > heap_max)
			heap_max = b.used - a.used;
		ram = m.st.ram;
		heap_bytes = m.st.heap;
		CHECK(b.used - a.used == m.st.heap, "prompt %u: heap use %u = counted %u", n,
		      b.used - a.used, m.st.heap);

		chunk_bad = chunk_calls = 0;
		s1_before = s1_reads;
		mp3_src_init(&m, "voice", checked_flash_read, voice_addr(n), v->e[n].size);
		r = run_source(&m, pcm, sizeof(pcm) / 2, AUDIO_BLOCK_FRAMES, 0);
		if (r < 0) {
			CHECK(0, "prompt %u: decode %d", n, r);
			ok_all = 0;
			continue;
		}
		snprintf(path, sizeof(path), "%s/%02u.s16", outdir, n);
		f = fopen(path, "wb");
		if (!f || fwrite(pcm, 2, (size_t)r, f) != (size_t)r || fclose(f)) {
			perror(path);
			exit(2);
		}
		fprintf(sum, "%02u frames=%u errors=%u lasterr=%d resyncs=%u lead=%u skipped=%u "
			"samples=%d rate=%u ch=%u kbps=%u-%u first=%u reads=%u s1reads=%u bytes=%u "
			"ram=%u heap=%u end=%s\n", n, m.st.frames, m.st.errors, m.st.last_err,
			m.st.resyncs, m.st.lead, m.st.skipped, r, m.src.rate, m.src.channels,
			m.st.kbps_min, m.st.kbps_max, m.st.kbps_first, m.in.reads,
			s1_reads - s1_before, m.in.bytes, m.st.ram, m.st.heap, m.st.end);
		total += m.st.frames + m.st.errors;
		if (m.st.errors != err_want[n] || (m.st.errors && m.st.last_err != -2) ||
		    m.st.resyncs || m.st.lead != lead_want[n] || strcmp(m.st.end, "end-of-data") ||
		    m.src.rate != 22050 || m.src.channels != 1 ||
		    (uint32_t)r != (m.st.frames + m.st.errors) * 576 || m.in.bytes != v->e[n].size ||
		    chunk_bad || s1_reads - s1_before != m.in.reads)
			ok_all = 0;
		CHECK(m.st.lead == lead_want[n] && m.st.errors == err_want[n] &&
		      (!m.st.errors || m.st.last_err == -2) && !m.st.resyncs &&
		      !strcmp(m.st.end, "end-of-data") &&
		      (uint32_t)r == (m.st.frames + m.st.errors) * 576, "prompt %02u: %u frames, "
		      "lead %u (want %u), %u errors (want %u main data underflows), %u resyncs, %d "
		      "PCM frames, end %s", n, m.st.frames, m.st.lead, lead_want[n], m.st.errors,
		      err_want[n], m.st.resyncs, r, m.st.end);
		CHECK(m.in.bytes == v->e[n].size && !chunk_bad && s1_reads - s1_before == m.in.reads,
		      "prompt %02u: all %u bytes read in %u calls of at most 1 KiB, one stage 1 call "
		      "each (%u)", n, m.in.bytes, m.in.reads, s1_reads - s1_before);
	}
	fclose(sum);
	CHECK(ok_all, "all 52 prompts: 22050 Hz mono, every frame decoded (but the 4 underflows "
	      "at the cut starts of 41, 42, 46), no resync, junk leads skipped, whole entry read");
	CHECK(total == 54651, "frames in all prompts: %u (54,651 counted by the frame scan of "
	      "analysis/audio/decoder-evaluation.md)", total);
	CHECK(!s1_bad_irq && max_read_pages <= 4, "every stage 1 read with IRQs off, at most 4 "
	      "pages (%u)", max_read_pages);
	printf("decoder memory (this host build): %u bytes requested, heap %u bytes with headers "
	       "(largest per stream %u)\n", ram, heap_bytes, heap_max);
}

int main(int argc, char **argv)
{
	FILE *f;
	const uint8_t *voice;

	if (argc == 7 && !strcmp(argv[1], "--loop")) {
		heap_init(&heap, heap_mem, sizeof(heap_mem));
		quiet = 1;
		return loop_main(argv);
	}
	if (argc != 3) {
		fprintf(stderr, "usage: host_voice <flash image> <out dir>\n"
			"       host_voice --loop <file> <offset> <size> <PCM frames> <out.s16>\n");
		return 2;
	}
	chip = malloc(FLASH_SIZE);
	f = fopen(argv[1], "rb");
	if (!chip || !f || fread(chip, 1, FLASH_SIZE, f) != FLASH_SIZE) {
		perror(argv[1]);
		return 2;
	}
	fclose(f);
	heap_init(&heap, heap_mem, sizeof(heap_mem));
	swt_init(&timers);
	quiet = 1;
	if (as_table_parse(chip + AS_TABLE_ADDR, &table)) {
		printf("FAIL file table of %s does not parse\n", argv[1]);
		return 1;
	}
	voice = chip + as_table_find(&table, "VOICE")->off;

	test_index(voice, as_table_find(&table, "VOICE")->used);
	test_list(voice, as_table_find(&table, "VOICE")->used);
	test_reader();
	test_sync();
	test_damage(voice);
	test_loop(voice);
#if MAX_NCHAN < 2
	test_stereo(voice);
#endif
	test_all(argv[2]);
	test_list_boot(voice);

	printf("host_voice: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
