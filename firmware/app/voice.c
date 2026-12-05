/*
 * voice.c: the stored voice prompts (block 7, README "Block 7"). The VOICE
 * file (file table, by name; flash 0x12A000 in the golden dump) holds 52
 * MP3 prompts (tools/extract-voice.py, analysis/audio/voice/index.md):
 *
 *   0x000  52 x { u32 offset from the file start, u32 size }
 *   0x1A0  u32 sum32 of the data bytes, u32 length of the data
 *   0x400  data (MPEG-2 Layer III, 22,050 Hz mono; some entries start
 *          with 4..80 junk bytes before the first frame)
 *
 * At boot the index and the sound list (plan 15, voicefmt.c: pure, host
 * tested) are read and checked; the sum32 of the 5.5 MiB of data is checked in the background
 * (VOICE_SUM_STEP bytes every SUM_PERIOD_US through flash.c, paused while
 * a sound plays) and logged when done. A prompt plays through
 * drivers/mp3src.c, which reads it from flash in chunks and decodes it in
 * the player's fill() calls (main context, one frame per call). An alarm
 * ring (voice_ring, plan 16 D6) opens it in mp3src.c's loop mode: an entry
 * with a gapless tag (tools/make-voice.py) then loops without a gap.
 *
 * Memory: the source takes MP3_SRC_HEAP (17,792 bytes, the mono decoder of
 * plan 18 R1) and the player its 8 KiB ring. Bluetooth stage 2 (D4) refused
 * every prompt while the radio was on (the stereo decoder, 28 KB, did not
 * fit beside the radio's two private heaps); since plan 18 a prompt is
 * refused by memory only (the open fails, "no-memory"), so an alarm ring
 * (app/alarm.c checks the room first) plays with the radio on. A stereo
 * entry is refused at open ("stereo"). No bench while the radio is on.
 *
 * Arguments of %lu are cast to unsigned long (the same source runs on the
 * host in test/host_audio.c and test/host_voice.c).
 */
#include "app.h"
#include "audio.h"
#include "mp3src.h"
#if BT
#include "bt.h"
#define RADIO_ON() bt_radio_on()
#else
#define RADIO_ON() 0
#endif

#define UL(x) ((unsigned long)(x))

#define VOICE_SUM_STEP 0x2000U		/* bytes summed per step */
#define SUM_PERIOD_US  10000U

static struct voice_index vx;
static struct voice_sounds sl;		/* the alarm sounds; n 0 until set (stock then) */
static uint32_t base;			/* flash address of the VOICE file */
static struct mp3_src vs, bench;
static uint32_t vs_used, bench_used;

static struct {
	int timer1;			/* timer id + 1, 0 = none */
	uint32_t state;			/* 0 none, 1 pending, 2 ok, 3 bad */
	uint32_t pos, sum, paused;
	uint64_t read_us;
	uint8_t *buf;
} chk;

/* ---- the checksum in the background ---------------------------------------------------- */

static void sum_step(int id, void *arg)
{
	uint32_t n, k, a;
	uint64_t t0;

	(void)id;
	(void)arg;
	if (audio_busy()) {
		chk.paused++;
		return;
	}
	t0 = uptime_us();
	for (k = 0; k < VOICE_SUM_STEP && chk.pos < vx.length; k += n) {
		n = vx.length - chk.pos < FLASH_READ_CHUNK ? vx.length - chk.pos : FLASH_READ_CHUNK;
		a = base + VOICE_DATA + chk.pos;
		if (!flash_read(a, chk.buf, n)) {
			log_printf("voice: checksum: read at %08lx FAILED", UL(a));
			chk.pos = vx.length;
			chk.sum = ~vx.sum;
			break;
		}
		chk.sum = voice_sum32(chk.sum, chk.buf, n);
		chk.pos += n;
	}
	chk.read_us += uptime_us() - t0;
	if (chk.pos < vx.length)
		return;
	timer_stop(chk.timer1 - 1);
	chk.timer1 = 0;
	mem_free(chk.buf);
	chk.buf = 0;
	chk.state = chk.sum == vx.sum ? 2 : 3;
	log_printf("voice: checksum %s: sum32 of %lu data bytes %08lx, stored %08lx (%lu ms "
		   "reading, paused %lu times for a sound)", chk.state == 2 ? "ok" : "MISMATCH",
		   UL(vx.length), UL(chk.sum), UL(vx.sum), UL(chk.read_us / 1000), UL(chk.paused));
}

/* ---- boot -------------------------------------------------------------------------------- */

void voice_boot(void)
{
	const struct as_file *f = as_table_find(media_table(), "VOICE");
	uint8_t *raw;
	uint32_t i, lo = 0, hi = 0;
	int r;

	memset(&chk, 0, sizeof(chk));
	voicefmt_stock(&sl);
	if (!f) {
		log_printf("voice: no VOICE file in the table: no prompts");
		return;
	}
	raw = mem_alloc(VOICE_DATA);
	if (!raw) {
		log_printf("voice: no memory for the header: no prompts");
		return;
	}
	if (!flash_read(f->off, raw, VOICE_DATA)) {
		log_printf("voice: index read at %08lx FAILED: no prompts", UL(f->off));
		mem_free(raw);
		return;
	}
	r = voicefmt_check(raw, f->used, &vx, &sl);
	if (r < -10) {
		log_printf("voice: sound list at +%03lx INVALID (%d): the stock list", UL(VOICE_LIST_AT),
			   r + 10);
		voicefmt_stock(&sl);
		r = 1;
	} else if (r < 0) {
		log_printf("voice: VOICE at %08lx used %08lx: index parse FAILED (%d): no prompts",
			   UL(f->off), UL(f->used), r);
		mem_free(raw);
		return;
	}
	mem_free(raw);
	if (r)
		log_printf("voice: no sound list: the stock list (%lu sounds, default %lu)", UL(sl.n),
			   UL(sl.def));
	else
		log_printf("voice: sound list TBXS: %lu sounds, default %lu", UL(sl.n), UL(sl.def));
	base = f->off;
	for (i = 0; i < vx.n; i++) {
		if (vx.e[i].size < vx.e[lo].size)
			lo = i;
		if (vx.e[i].size > vx.e[hi].size)
			hi = i;
	}
	log_printf("voice: VOICE at %08lx used %08lx: %lu prompts (entry 0 at +%05lx, %lu..%lu "
		   "bytes: entries %lu, %lu), data %lu bytes, stored sum32 %08lx; checking it in "
		   "the background", UL(base), UL(f->used), UL(vx.n), UL(vx.e[0].off),
		   UL(vx.e[lo].size), UL(vx.e[hi].size), UL(lo), UL(hi), UL(vx.length),
		   UL(vx.sum));
	chk.buf = mem_alloc(FLASH_READ_CHUNK);
	chk.state = 1;
	if (chk.buf)
		chk.timer1 = timer_start(SUM_PERIOD_US, SUM_PERIOD_US, sum_step, 0) + 1;
	if (!chk.timer1) {
		chk.state = 0;
		mem_free(chk.buf);
		chk.buf = 0;
		log_printf("voice: no memory or timer for the checksum: not checked");
	}
}

const struct voice_index *voice_index(void)
{
	return &vx;
}

const struct voice_sounds *voice_sounds(void)
{
	if (!sl.n)
		voicefmt_stock(&sl);
	return &sl;
}

uint32_t voice_entry_size(uint32_t entry)
{
	return entry < vx.n ? vx.e[entry].size : 0;
}

int voice_sound_name(uint32_t n, char *out)
{
	const struct voice_sounds *l = voice_sounds();
	uint8_t b[VOICE_LIST_ENTRY];
	uint32_t i;

	if (n < 1 || n > l->n)
		return -1;
	if (!l->listed) {
		static const char s[] = "stock ";

		for (i = 0; i < sizeof(s) - 1; i++)
			out[i] = s[i];
		if (n >= 10)
			out[i++] = (char)('0' + n / 10);
		out[i++] = (char)('0' + n % 10);
		out[i] = 0;
		return 0;
	}
	if (!base || !flash_read(base + VOICE_LIST_AT + VOICE_LIST_HEAD + (n - 1) * VOICE_LIST_ENTRY, b,
				 VOICE_LIST_ENTRY))
		return -2;
	for (i = 0; i < VOICE_LIST_NAME; i++)
		out[i] = (char)b[1 + i];
	out[VOICE_LIST_NAME] = 0;
	return 0;
}

uint32_t voice_addr(uint32_t n)
{
	return n < vx.n ? base + vx.e[n].off : 0;
}

const char *voice_sum_state(void)
{
	static const char *const names[] = { "none", "pending", "ok", "BAD" };

	return names[chk.state & 3];
}

/* ---- play, bench ------------------------------------------------------------------------- */

static int start(uint32_t n, uint32_t loop)
{
	if (!vx.n)
		return -1;
	if (n >= vx.n)
		return -2;
	if (audio_busy())
		audio_stop();		/* closes the prompt playing (if any) before vs is reused */
	mp3_src_init(&vs, "voice", flash_read, base + vx.e[n].off, vx.e[n].size);
	vs.loop = loop;
	vs_used = 1;
	if (audio_play_source(&vs.src)) {
		log_printf("voice: prompt %lu at %08lx (%lu bytes) refused: %s", UL(n),
			   UL(base + vx.e[n].off), UL(vx.e[n].size), vs.st.end ? vs.st.end : "player");
		return -3;
	}
	log_printf("voice: prompt %lu at %08lx, %lu bytes: %lu Hz, %lu channel(s), first frame "
		   "%lu kbps, %lu bytes before it; decoder %lu bytes (heap %lu)", UL(n),
		   UL(base + vx.e[n].off), UL(vx.e[n].size), UL(vs.src.rate), UL(vs.src.channels),
		   UL(vs.st.kbps_first), UL(vs.st.lead), UL(vs.st.ram), UL(vs.st.heap));
	return (int)vs.loop;
}

int voice_play(uint32_t n)
{
	return start(n, 0);
}

int voice_ring(uint32_t n)
{
	return start(n, 1);
}

int voice_bench(uint32_t n, uint32_t frames)
{
	uint32_t got = 0;
	uint64_t t0;
	int r;

	if (!vx.n)
		return -1;
	if (n >= vx.n)
		return -2;
	if (audio_busy())
		return -4;
	if (RADIO_ON())
		return -5;
	mp3_src_init(&bench, "bench", flash_read, base + vx.e[n].off, vx.e[n].size);
	bench_used = 1;
	if (mp3_open(&bench))
		return -3;
	t0 = uptime_us();
	while (got < frames && (r = mp3_decode(&bench)) != MP3_END) {
		if (r == MP3_FRAME)
			got++;
		wdt_feed();
	}
	if (!bench.st.end)
		bench.st.end = "frames";	/* stopped after the frames asked for */
	mp3_close(&bench);
	log_printf("voice: bench prompt %lu: %lu frames in %lu ms (reads %lu, %lu bytes), "
		   "errors %lu, decode us cold %lu/%lu/%lu warm %lu/%lu/%lu (min/avg/max)", UL(n),
		   UL(bench.st.frames), UL((uptime_us() - t0) / 1000), UL(bench.in.reads),
		   UL(bench.in.bytes), UL(bench.st.errors), UL(bench.st.cold.min),
		   UL(bench.st.cold.n ? bench.st.cold.sum / bench.st.cold.n : 0),
		   UL(bench.st.cold.max), UL(bench.st.warm.min),
		   UL(bench.st.warm.n ? bench.st.warm.sum / bench.st.warm.n : 0),
		   UL(bench.st.warm.max));
	return 0;
}

const struct mp3_src *voice_source(void)
{
	return vs_used ? &vs : 0;
}

const struct mp3_src *voice_bench_result(void)
{
	return bench_used ? &bench : 0;
}

void voice_heartbeat(void)
{
	static uint32_t last;
	const struct mp3_stats *s = &vs.st;
	uint32_t n = s->cold.n + s->warm.n;

	if (!vs_used || n == last)
		return;
	last = n;
	log_printf("hb: voice %lu frames, %lu errors, %lu resyncs, lead %lu, %lu samples, decode "
		   "us cold max %lu, warm avg %lu max %lu, read max %lu us, loops %lu, %s",
		   UL(s->frames), UL(s->errors), UL(s->resyncs), UL(s->lead), UL(s->samples),
		   UL(s->cold.max), UL(s->warm.n ? s->warm.sum / s->warm.n : 0), UL(s->warm.max),
		   UL(s->read_us_max), UL(s->loops), s->end ? s->end : "playing");
}
