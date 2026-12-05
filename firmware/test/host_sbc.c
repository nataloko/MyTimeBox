/*
 * host_sbc.c: Bluetooth stage 3 (SBC decoder glue and A2DP sink pipeline)
 * on the build host.
 *
 *   host_sbc <clip dir>                   unit tests, exit 0 when all pass
 *   host_sbc decode <in.sbc> <out.s16>    decode a stream (test/check_sbc.py)
 *
 * Unit tests:
 *   - SBC frame header (sbc_hdr_parse): lengths of every mode against
 *     values worked out by hand, refusals (sync, bitpool range per mode,
 *     A2DP's bitpool cap, short buffer)
 *   - the decoder (sbc_decode) on the four canned clips (app/sbc, .sbc):
 *     every frame decodes to 128 stereo frames; the second and third pass
 *     of a looped clip are equal sample for sample (the clips loop
 *     seamlessly); a scale factor byte changed gives a CRC error, a cut
 *     frame "short"; a format change resets the decoder
 *   - RTP: plain header, CSRCs, header extension, padding, bad version,
 *     too short, padding too long
 *   - the jitter queue against a model over 200,000 random pushes and pops
 *     (wrap, full, frame and sample counts)
 *   - the rate controller in a model of the queue (no decoding) for 2 h:
 *     -300..+300 ppm with 0..40 ms of delivery jitter: the level stays
 *     bounded, the output settles at the offset, no oscillation grows
 *   - sample drop and insert: the frames outside the crossfade are
 *     untouched, one frame less or more, no step above the signal's own
 *     slope times 1 + 2 / (A2DP_XFADE + 1) for sines of 100 Hz .. 15 kHz
 *     (a plain drop of a sample at 1 kHz is about twice the slope); DC
 *     stays DC
 *   - fades, and the AVRCP volume mapping (ends, monotonic, round trip)
 *   - the sink end to end on virtual time with the real decoder and the
 *     main clip sent as A2DP packets: bit exact output after the prefill;
 *     10 min at +100 and -100 ppm with 20 ms jitter (no underrun, no
 *     overrun, samples in = out + drops - inserts + level); an outage of
 *     300 ms (one underrun, faded, recovery); a burst of 400 ms (overrun,
 *     level back to the target); a damaged frame (silence between fades);
 *     a lost packet (counted); the stream end (plays out, then ends); heap
 *     use of the sink with the real allocator.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "platform.h"
#include "audio.h"
#include "a2dp.h"
#include "sbcdec.h"

/* ---- platform fakes ------------------------------------------------------------------ */

static uint64_t fake_us;
static struct heap heap;
static uint8_t heap_mem[64 * 1024] __attribute__((aligned(8)));

uint64_t uptime_us(void) { return fake_us; }
void *mem_alloc(uint32_t n) { return heap_alloc(&heap, n); }
void mem_free(void *p) { heap_free(&heap, p); }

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

static uint8_t *load(const char *path, uint32_t *n)
{
	FILE *f = fopen(path, "rb");
	uint8_t *b;
	long len;

	if (!f || fseek(f, 0, SEEK_END) || (len = ftell(f)) <= 0 || fseek(f, 0, SEEK_SET))
		return 0;
	b = malloc((size_t)len);
	if (!b || fread(b, 1, (size_t)len, f) != (size_t)len)
		return 0;
	fclose(f);
	*n = (uint32_t)len;
	return b;
}

/* ---- frame header ---------------------------------------------------------------------- */

static uint8_t b1(uint32_t rate_idx, uint32_t blocks, uint32_t mode, uint32_t subbands)
{
	return (uint8_t)(rate_idx << 6 | (blocks / 4 - 1) << 4 | mode << 2 |
			 (subbands == 8 ? 1U : 0U));
}

static void test_header(void)
{
	static const struct { uint32_t mode, subbands, blocks, bitpool, len; } t[] = {
		{ SBC_JOINT, 8, 16, 53, 119 },	/* 4 + 8 + (8 + 848) / 8 */
		{ SBC_STEREO, 8, 16, 53, 118 },	/* 4 + 8 + 848 / 8 */
		{ SBC_STEREO, 8, 16, 32, 76 },
		{ SBC_JOINT, 8, 16, 26, 65 },	/* 4 + 8 + 424 / 8 */
		{ SBC_JOINT, 8, 16, 35, 83 },	/* 04-a2dp-audio.md: "middle" */
		{ SBC_JOINT, 8, 16, 51, 115 },
		{ SBC_MONO, 8, 16, 32, 72 },	/* 4 + 4 + 512 / 8 */
		{ SBC_DUAL, 8, 16, 32, 140 },	/* 4 + 8 + 1024 / 8 */
		{ SBC_JOINT, 4, 16, 35, 79 },	/* 4 + 4 + ceil((4 + 560) / 8) */
		{ SBC_MONO, 4, 4, 2, 7 },	/* 4 + 2 + 8 / 8 */
		{ SBC_JOINT, 8, 12, 33, 63 },	/* 4 + 8 + ceil((8 + 396) / 8) */
		{ SBC_DUAL, 8, 16, 128, 524 },	/* the longest */
		{ SBC_STEREO, 8, 16, 250, 512 },
	};
	static const uint32_t rates[4] = { 16000, 32000, 44100, 48000 };
	struct sbc_hdr h;
	uint8_t f[4];
	uint32_t i, r;

	for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		for (r = 0; r < 4; r++) {
			f[0] = SBC_SYNC;
			f[1] = b1(r, t[i].blocks, t[i].mode, t[i].subbands);
			f[2] = (uint8_t)t[i].bitpool;
			f[3] = 0;
			CHECK(!sbc_hdr_parse(f, 4, &h) && h.len == t[i].len && h.rate == rates[r] &&
			      h.blocks == t[i].blocks && h.subbands == t[i].subbands &&
			      h.mode == t[i].mode && h.bitpool == t[i].bitpool &&
			      h.samples == t[i].blocks * t[i].subbands &&
			      h.channels == (t[i].mode == SBC_MONO ? 1U : 2U),
			      "header %u rate %u: len %u, want %u", i, r, h.len, t[i].len);
		}
	}
	f[0] = SBC_SYNC;
	f[1] = b1(2, 16, SBC_JOINT, 8);
	f[2] = 53;
	CHECK(sbc_hdr_parse(f, 3, &h), "3 bytes refused");
	f[0] = 0x9D;
	CHECK(sbc_hdr_parse(f, 4, &h), "no sync word refused");
	f[0] = SBC_SYNC;
	f[2] = 1;
	CHECK(sbc_hdr_parse(f, 4, &h), "bitpool 1 refused");
	f[2] = 0;
	CHECK(sbc_hdr_parse(f, 4, &h), "bitpool 0 refused");
	f[2] = 251;
	CHECK(sbc_hdr_parse(f, 4, &h), "joint bitpool 251 refused (A2DP cap 250)");
	f[2] = 250;
	CHECK(!sbc_hdr_parse(f, 4, &h) && h.len == 513, "joint bitpool 250: 513 bytes");
	f[1] = b1(2, 16, SBC_MONO, 8);
	f[2] = 129;
	CHECK(sbc_hdr_parse(f, 4, &h), "mono bitpool 129 refused (16 x 8)");
	f[1] = b1(2, 16, SBC_STEREO, 4);
	f[2] = 129;
	CHECK(sbc_hdr_parse(f, 4, &h), "stereo 4 subbands bitpool 129 refused (32 x 4)");
	f[2] = 128;
	CHECK(!sbc_hdr_parse(f, 4, &h), "stereo 4 subbands bitpool 128 allowed");
}

/* ---- the decoder on the clips ------------------------------------------------------------ */

struct clip {
	const char *name;
	uint8_t *b;
	uint32_t n, rate, frames, flen;
};

static struct clip clips[4] = {
	{ "a441j53", 0, 0, 44100, 320, 119 }, { "t480j53", 0, 0, 48000, 32, 119 },
	{ "t441s32", 0, 0, 44100, 32, 76 }, { "t441j26", 0, 0, 44100, 32, 65 },
};

/* decode passes x frames of the clip, looping; pcm gets passes x frames x 256 */
static uint32_t decode_clip(struct sbc_dec *d, const struct clip *c, uint32_t passes,
			    int16_t *pcm)
{
	uint32_t p, i, nf, bad = 0;

	for (p = 0; p < passes; p++)
		for (i = 0; i < c->frames; i++) {
			if (sbc_decode(d, c->b + i * c->flen, c->n - i * c->flen,
				       pcm + ((size_t)p * c->frames + i) * 256, &nf) != SBC_OK ||
			    nf != 128)
				bad++;
		}
	return bad;
}

static void test_decoder(const char *dir)
{
	struct sbc_dec *d = malloc(sbc_dec_size());
	int16_t *pcm, out[256];
	uint8_t frame[SBC_FRAME_MAX];
	char path[512];
	uint32_t k, nf, same;
	enum sbc_err e;

	for (k = 0; k < 4; k++) {
		struct clip *c = &clips[k];

		snprintf(path, sizeof(path), "%s/%s.sbc", dir, c->name);
		c->b = load(path, &c->n);
		CHECK(c->b && c->n == c->frames * c->flen, "%s: %u bytes", path, c->b ? c->n : 0);
		if (!c->b || c->n != c->frames * c->flen)
			exit(1);
		pcm = malloc((size_t)3 * c->frames * 256 * sizeof(int16_t));
		sbc_dec_init(d);
		CHECK(!decode_clip(d, c, 3, pcm), "%s: every frame decodes to 128 frames", c->name);
		same = !memcmp(pcm + (size_t)c->frames * 256, pcm + (size_t)2 * c->frames * 256,
			       (size_t)c->frames * 256 * sizeof(int16_t));
		CHECK(same, "%s: looped, the second and third pass are equal", c->name);
		free(pcm);
	}
	/* damage: a scale factor byte (inside the CRC), a cut frame */
	sbc_dec_init(d);
	memcpy(frame, clips[0].b, 119);
	frame[6] ^= 0x10;
	CHECK(sbc_decode(d, frame, 119, out, &nf) == SBC_E_CRC && !nf, "scale factor changed: crc");
	CHECK(sbc_decode(d, clips[0].b, 118, out, &nf) == SBC_E_SHORT, "cut frame: short");
	frame[0] = 0x00;
	CHECK(sbc_decode(d, frame, 119, out, &nf) == SBC_E_HEADER, "no sync: header");
	/* a format change resets the decoder: 48 kHz, then 44.1 kHz again
	 * decodes the same as a fresh decoder */
	e = sbc_decode(d, clips[1].b, clips[1].n, out, &nf);
	CHECK(e == SBC_OK && nf == 128, "48 kHz frame after 44.1 kHz ones");
	{
		struct sbc_dec *f = malloc(sbc_dec_size());
		int16_t a[256], b[256];

		sbc_dec_init(f);
		sbc_decode(d, clips[0].b, 119, a, &nf);
		sbc_decode(f, clips[0].b, 119, b, &nf);
		CHECK(!memcmp(a, b, sizeof(a)), "format change: decoder reset (same as a fresh one)");
		free(f);
	}
	CHECK(!strcmp(sbc_err_name(SBC_E_CRC), "crc") && !strcmp(sbc_err_name(9), "?"),
	      "error names");
	printf("decoder state %u bytes (sbc_dec_size on this host)\n", sbc_dec_size());
	free(d);
}

/* ---- RTP ------------------------------------------------------------------------------------ */

static void test_rtp(void)
{
	uint8_t p[64];
	struct a2dp_rtp r;

	memset(p, 0, sizeof(p));
	p[0] = 0x80;
	p[1] = 0x60 | 0x80;
	p[2] = 0x12;
	p[3] = 0x34;
	p[4] = 1;
	p[11] = 7;
	p[12] = 0xAB;
	CHECK(!a2dp_rtp_parse(p, 20, &r) && r.off == 12 && r.len == 8 && r.seq == 0x1234 &&
	      r.ts == 0x01000000 && r.ssrc == 7 && r.pt == 0x60 && r.marker == 1, "plain header");
	p[0] = 0x82;				/* two CSRCs */
	CHECK(!a2dp_rtp_parse(p, 30, &r) && r.off == 20 && r.len == 10, "two CSRCs");
	CHECK(a2dp_rtp_parse(p, 20, &r), "two CSRCs, no payload");
	p[0] = 0x90;				/* extension of 2 words */
	p[14] = 0;
	p[15] = 2;
	CHECK(!a2dp_rtp_parse(p, 30, &r) && r.off == 24 && r.len == 6, "extension");
	CHECK(a2dp_rtp_parse(p, 23, &r), "extension past the end");
	p[0] = 0xA0;				/* padding of 3 */
	p[29] = 3;
	CHECK(!a2dp_rtp_parse(p, 30, &r) && r.off == 12 && r.len == 15, "padding");
	p[29] = 19;
	CHECK(a2dp_rtp_parse(p, 30, &r), "padding longer than the payload");
	p[29] = 0;
	CHECK(a2dp_rtp_parse(p, 30, &r), "padding count 0");
	p[0] = 0x40;
	CHECK(a2dp_rtp_parse(p, 30, &r), "version 1");
	p[0] = 0x80;
	CHECK(a2dp_rtp_parse(p, 11, &r), "11 bytes");
	CHECK(a2dp_rtp_parse(p, 12, &r), "header only");
}

/* ---- jitter queue --------------------------------------------------------------------------- */

static void test_queue(void)
{
	static uint8_t mem[2048], ref[64][600], got[600];
	static uint32_t ref_len[64], ref_smp[64];
	uint32_t head = 0, tail = 0, used = 0, samples = 0, i, len, ok = 1, fulls = 0;
	struct a2dp_q q;

	a2dp_q_init(&q, mem, sizeof(mem));
	CHECK(!a2dp_q_pop(&q, got, sizeof(got)), "empty queue pops nothing");
	for (i = 0; i < 200000 && ok; i++) {
		if (rnd() % 2 && head - tail < 64) {
			len = 7 + rnd() % (SBC_FRAME_MAX - 6);
			for (uint32_t k = 0; k < len; k++)
				ref[head % 64][k] = (uint8_t)rnd();
			ref_len[head % 64] = len;
			ref_smp[head % 64] = 16 + rnd() % 113;
			if (a2dp_q_push(&q, ref[head % 64], len, ref_smp[head % 64])) {
				ok = used + len + 4 > sizeof(mem);
				fulls++;
				continue;
			}
			ok = used + len + 4 <= sizeof(mem);
			used += len + 4;
			samples += ref_smp[head % 64];
			head++;
		} else if (head != tail) {
			len = a2dp_q_pop(&q, got, sizeof(got));
			ok = len == ref_len[tail % 64] && !memcmp(got, ref[tail % 64], len);
			used -= len + 4;
			samples -= ref_smp[tail % 64];
			tail++;
		}
		ok = ok && q.frames == head - tail && q.samples == samples &&
		     q.head - q.tail == used && a2dp_q_fits(&q, 500) == (used + 504 <= sizeof(mem));
	}
	CHECK(ok, "queue against the model, step %u (%u refused when full)", i, fulls);
	/* offsets near the 32 bit wrap */
	a2dp_q_init(&q, mem, sizeof(mem));
	q.head = q.tail = 0xFFFFFF00U;
	for (i = 0, ok = 1; i < 100 && ok; i++) {
		memset(ref[0], (int)i, 300);
		ok = !a2dp_q_push(&q, ref[0], 300, 128) && a2dp_q_pop(&q, got, sizeof(got)) == 300 &&
		     !memcmp(got, ref[0], 300) && !q.frames && !q.samples;
	}
	CHECK(ok && q.head < 0x10000U, "queue across the 32 bit wrap of its offsets");
	CHECK(fulls > 1000, "the full queue was hit %u times", fulls);
}

/* ---- rate controller in a model of the queue ------------------------------------------------ */

struct rc_run {
	double min_ms, max_ms;		/* level over the whole run */
	double early_dev, late_dev;	/* largest |avg level - target| in min 10..40, last 30 */
	double ppm_mean_late;		/* controller output, last 30 min */
	double ppm_at_10min;
};

/* Level model: the sender delivers packets of 5 frames of 128 samples at
 * rate x (1 + ppm), each up to jitter_ms late (uniform, not reordered); the
 * sink takes one frame per step and plays it in 128 / (1 + u) output
 * samples. The level is measured after each frame, as decode_one does,
 * with the decoded PCM held (one frame). burst_ms: that much more arrives
 * at once right after the prefill (the Pixel 8a's start burst, step 4.3:
 * the queue reached 189 ms against the 70 ms target). */
static void rc_model(int32_t ppm, uint32_t jitter_ms, uint32_t burst_ms, double seconds,
		     struct rc_run *o)
{
	const double rate = 44100.0, fus = 128 * 1e6 / rate;
	struct a2dp_rc c;
	double t = 0, next_send = 0, arrive = 0, lv, sum_late = 0;
	uint64_t produced = 0, consumed = 0, n_late = 0;

	a2dp_rc_init(&c, A2DP_TARGET_MS * 1000U);
	memset(o, 0, sizeof(*o));
	o->min_ms = 1e9;
	o->max_ms = o->early_dev = o->late_dev = 0;
	/* prefill: deliver until the target is reached */
	while ((produced - consumed) * fus < A2DP_TARGET_MS * 1000.0) {
		produced += 5;
		next_send += 5 * fus / (1 + ppm * 1e-6);
	}
	t = next_send;
	arrive = t;
	a2dp_rc_restart(&c, (uint32_t)((produced - consumed) * fus), A2DP_TARGET_MS * 1000U);
	produced += (uint64_t)(burst_ms * 1000.0 / fus);
	while (t < seconds * 1e6) {
		/* packets that have arrived by now */
		while (arrive <= t) {
			produced += 5;
			next_send += 5 * fus / (1 + ppm * 1e-6);
			double a = next_send + (jitter_ms ? (rnd() % (jitter_ms * 1000 + 1)) : 0);
			arrive = a > arrive ? a : arrive;
		}
		if (produced == consumed) {	/* underrun: the model fails loudly */
			o->min_ms = 0;
			return;
		}
		consumed++;
		lv = (double)(produced - consumed + 1) * fus;
		a2dp_rc_update(&c, (uint32_t)lv, (uint32_t)fus);
		t += fus / (1 + c.ppm * 1e-6);
		if (lv / 1000 < o->min_ms)
			o->min_ms = lv / 1000;
		if (lv / 1000 > o->max_ms)
			o->max_ms = lv / 1000;
		double dev = fabs(c.avg_q8 / 256.0 - A2DP_TARGET_MS * 1000.0) / 1000;
		if (t > 600e6 && t < 2400e6 && dev > o->early_dev)
			o->early_dev = dev;
		if (t > seconds * 1e6 - 1800e6) {
			if (dev > o->late_dev)
				o->late_dev = dev;
			sum_late += c.ppm;
			n_late++;
		}
		if (fabs(t - 600e6) < fus)
			o->ppm_at_10min = c.ppm;
	}
	o->ppm_mean_late = n_late ? sum_late / (double)n_late : 0;
}

static void test_controller(void)
{
	static const int32_t ppms[] = { 0, 100, -100, 300, -300, 50 };
	static const uint32_t jit[] = { 0, 20, 40 };
	struct rc_run o;
	uint32_t i, j;

	for (i = 0; i < sizeof(ppms) / sizeof(ppms[0]); i++) {
		for (j = 0; j < sizeof(jit) / sizeof(jit[0]); j++) {
			rc_model(ppms[i], jit[j], 0, 7200, &o);
			printf("controller %+4d ppm, jitter %2u ms: level %.1f..%.1f ms, output "
			       "%.0f ppm at 10 min, last 30 min mean %.1f ppm, average level within "
			       "%.2f ms (min 10..40: %.2f ms)\n", ppms[i], jit[j], o.min_ms, o.max_ms,
			       o.ppm_at_10min, o.ppm_mean_late, o.late_dev, o.early_dev);
			/* bounded (never empty), the output settles at the offset, the
			 * average level stays near the target within the noise the
			 * jitter leaves after averaging, and it does not grow */
			CHECK(o.min_ms > 10 && o.max_ms < 150, "%+d ppm %u ms: level %.1f..%.1f ms",
			      ppms[i], jit[j], o.min_ms, o.max_ms);
			CHECK(fabs(o.ppm_mean_late - ppms[i]) < 5, "%+d ppm %u ms: settles at %.1f ppm",
			      ppms[i], jit[j], o.ppm_mean_late);
			CHECK(o.late_dev < 2.0 + jit[j] / 8.0 && o.late_dev <= o.early_dev * 1.3 + 0.5,
			      "%+d ppm %u ms: average level within %.2f ms late, %.2f ms early",
			      ppms[i], jit[j], o.late_dev, o.early_dev);
		}
	}
	/* a start burst (the Pixel 8a, step 4.3): the queue 118 ms over the
	 * target after the prefill. P alone is over the limit until the level
	 * is within 50 ms of the target, so the integral must not grow meanwhile
	 * (conditional integration); then the level comes down to the target
	 * without falling far below it (on the unit, with the integral wound up,
	 * it fell to 11.6 ms) and the output still settles at the offset */
	{
		static const int32_t bp[] = { 0, 100, -100 };
		uint32_t rng_saved = rng;	/* the later tests keep their jitter sequence */

		for (i = 0; i < sizeof(bp) / sizeof(bp[0]); i++) {
			rc_model(bp[i], 20, 118, 7200, &o);
			printf("controller %+4d ppm, jitter 20 ms, start burst 118 ms: level %.1f..%.1f ms, "
			       "output %.0f ppm at 10 min, last 30 min mean %.1f ppm\n", bp[i], o.min_ms,
			       o.max_ms, o.ppm_at_10min, o.ppm_mean_late);
			/* well clear of empty: 20 ms of jitter alone dips the level about
			 * 20 ms under the target (the cases above); the old controller,
			 * integral wound up, reached 23.2 / 29.0 / 17.4 ms here */
			CHECK(o.min_ms > A2DP_TARGET_MS - 40, "%+d ppm, start burst 118 ms: the level never "
			      "falls below %u ms (%.1f ms)", bp[i], A2DP_TARGET_MS - 40, o.min_ms);
			CHECK(fabs(o.ppm_mean_late - bp[i]) < 5, "%+d ppm, start burst: settles at %.1f ppm",
			      bp[i], o.ppm_mean_late);
		}
		rng = rng_saved;
	}
	/* limits */
	{
		struct a2dp_rc c;
		uint32_t k;

		a2dp_rc_init(&c, 70000);
		for (k = 0; k < 2000000; k++)
			a2dp_rc_update(&c, 190000, 2902);
		CHECK(c.ppm == A2DP_PPM_MAX && (c.integ >> A2DP_KI_SHIFT) < 10,
		      "level far above: output %d at the limit, the integral not increased while P alone "
		      "is over the limit (%lld ppm, only from the first updates while the average rose)",
		      c.ppm, (long long)(c.integ >> A2DP_KI_SHIFT));
		for (k = 0; k < 20000; k++)
			a2dp_rc_update(&c, 50000, 2902);
		CHECK(c.ppm < A2DP_PPM_MAX - 200, "level below the target: the output leaves the "
		      "limit at once (%d ppm)", c.ppm);
		/* the clamp still holds when the integral itself drives the output
		 * to the limit: a level just above the target for a long time */
		a2dp_rc_init(&c, 70000);
		for (k = 0; k < 20000000; k++)
			a2dp_rc_update(&c, 74000, 2902);
		CHECK(c.ppm == A2DP_PPM_MAX && c.integ <= (int64_t)A2DP_PPM_MAX << A2DP_KI_SHIFT &&
		      c.integ > 0, "level 4 ms above for a long time: output at the limit through the "
		      "integral, which stays within its clamp");
		a2dp_rc_init(&c, 70000);
		for (k = 0; k < 2000000; k++)
			a2dp_rc_update(&c, 0, 2902);
		CHECK(c.ppm == -A2DP_PPM_MAX, "level 0: output at the lower limit");
	}
}

/* ---- PCM operations ----------------------------------------------------------------------- */

static void sine(int16_t *b, uint32_t n, double hz, double amp)
{
	uint32_t i;

	for (i = 0; i < n; i++) {
		b[2 * i] = (int16_t)lrint(amp * sin(2 * M_PI * hz * i / 44100.0));
		b[2 * i + 1] = (int16_t)lrint(-amp * sin(2 * M_PI * hz * i / 44100.0 + 0.3));
	}
}

static uint32_t max_step(const int16_t *b, uint32_t n)
{
	uint32_t i, m = 0, d, c;

	for (i = 1; i < n; i++)
		for (c = 0; c < 2; c++) {
			d = (uint32_t)abs(b[2 * i + c] - b[2 * i - 2 + c]);
			if (d > m)
				m = d;
		}
	return m;
}

static void test_pcm(void)
{
	static const double hz[] = { 100, 1000, 5000, 15000 };
	int16_t x[2 * 400], y[2 * 402];
	uint32_t i, k, n = 400, p = 150, sx, sy, ok;
	double lim;

	for (i = 0; i < sizeof(hz) / sizeof(hz[0]); i++) {
		sine(x, n, hz[i], 20000);
		sx = max_step(x, n);
		lim = sx * (1 + 2.0 / (A2DP_XFADE + 1)) + 2;
		memcpy(y, x, sizeof(x));
		a2dp_pcm_drop(y, n, p);
		sy = max_step(y, n - 1);
		ok = !memcmp(y, x, p * 4) &&
		     !memcmp(y + 2 * (p + A2DP_XFADE), x + 2 * (p + A2DP_XFADE + 1),
			     (n - p - A2DP_XFADE - 1) * 4);
		CHECK(ok && sy <= lim, "drop at %.0f Hz: untouched outside, step %u (signal %u, "
		      "limit %.0f)", hz[i], sy, sx, lim);
		memcpy(y, x, sizeof(x));
		a2dp_pcm_insert(y, n, p);
		sy = max_step(y, n + 1);
		ok = !memcmp(y, x, p * 4) &&
		     !memcmp(y + 2 * (p + A2DP_XFADE + 1), x + 2 * (p + A2DP_XFADE),
			     (n - p - A2DP_XFADE) * 4) &&
		     !memcmp(y + 2 * (p + A2DP_XFADE), x + 2 * (p + A2DP_XFADE - 1), 4);
		CHECK(ok && sy <= lim, "insert at %.0f Hz: untouched outside, step %u (signal %u, "
		      "limit %.0f)", hz[i], sy, sx, lim);
		if (hz[i] == 1000) {
			/* without the crossfade: drop sample p outright */
			memcpy(y, x, sizeof(x));
			a2dp_pcm_drop(y, n, p);
			k = max_step(y, n - 1);
			memcpy(y, x, sizeof(x));
			memmove(y + 2 * p, y + 2 * (p + 1), (n - p - 1) * 4);
			printf("drop at 1 kHz: largest step %u with the crossfade, %u without "
			       "(signal %u)\n", k, max_step(y, n - 1), sx);
		}
	}
	for (i = 0; i < n; i++) {
		x[2 * i] = 1234;
		x[2 * i + 1] = -4321;
	}
	memcpy(y, x, sizeof(x));
	a2dp_pcm_drop(y, n, p);
	a2dp_pcm_insert(y, n - 1, p + 7);
	CHECK(!memcmp(x, y, sizeof(x)), "DC through a drop and an insert stays DC");
	/* fades */
	for (i = 0; i < 300; i++)
		x[2 * i] = x[2 * i + 1] = 10000;
	a2dp_pcm_fade(x, 300, 128, 0);
	ok = 1;
	for (k = 1; k < 300; k++)
		ok = ok && x[2 * k] <= x[2 * k - 2];
	CHECK(ok && x[0] < 10000 && x[2 * 127] == 0 && x[2 * 299] == 0 && x[1] == x[0],
	      "fade out: falling, 0 from frame 127 on");
	for (i = 0; i < 300; i++)
		x[2 * i] = x[2 * i + 1] = -10000;
	a2dp_pcm_fade(x, 300, 128, 1);
	ok = 1;
	for (k = 1; k < 128; k++)
		ok = ok && x[2 * k] <= x[2 * k - 2];
	CHECK(ok && x[0] > -200 && x[2 * 127] == -10000 && x[2 * 299] == -10000,
	      "fade in: rising to full, the rest untouched");
}

static void test_volume(void)
{
	uint32_t v, ok = 1, prev = 0;

	CHECK(a2dp_avrcp_to_volume(0) == 0 && a2dp_avrcp_to_volume(127) == 100 &&
	      a2dp_avrcp_to_volume(200) == 100, "AVRCP 0, 127, out of range");
	CHECK(a2dp_volume_to_avrcp(0) == 0 && a2dp_volume_to_avrcp(100) == 127 &&
	      a2dp_volume_to_avrcp(150) == 127, "volume 0, 100, out of range");
	for (v = 0; v <= 127; v++) {
		ok = ok && a2dp_avrcp_to_volume(v) >= prev &&
		     aud_gain(a2dp_avrcp_to_volume(v)) >= aud_gain(prev) &&
		     (uint32_t)abs((int)a2dp_volume_to_avrcp(a2dp_avrcp_to_volume(v)) - (int)v) <= 1;
		prev = a2dp_avrcp_to_volume(v);
	}
	for (v = 0; v <= 100; v++)
		ok = ok && a2dp_avrcp_to_volume(a2dp_volume_to_avrcp(v)) == v;
	CHECK(ok, "monotonic in volume and gain, volume -> AVRCP -> volume exact, AVRCP -> "
	      "volume -> AVRCP within 1");
}

/* ---- the sink end to end on virtual time --------------------------------------------------- */

struct feed {
	const struct clip *c;
	int32_t ppm;
	uint32_t jitter_us, per, pos, seq, skip_seq, corrupt_at;
	uint64_t sent, t0, arrive, stall_from, stall_to, burst_at;
	uint8_t pkt[700];
	uint32_t len, packets;
};

static void feed_build(struct feed *f)
{
	uint32_t n = 13, i;
	uint64_t base = f->sent * 1000000U / f->c->rate, at;

	memset(f->pkt, 0, 13);
	f->pkt[0] = 0x80;
	f->pkt[1] = 96;
	f->pkt[2] = (uint8_t)(f->seq >> 8);
	f->pkt[3] = (uint8_t)f->seq;
	f->pkt[12] = (uint8_t)f->per;
	for (i = 0; i < f->per; i++) {
		memcpy(f->pkt + n, f->c->b + f->pos, f->c->flen);
		if (f->corrupt_at && f->sent / 128 + i == f->corrupt_at)
			f->pkt[n + 6] ^= 0x10;		/* a scale factor: CRC error */
		n += f->c->flen;
		f->pos = (f->pos + f->c->flen) % f->c->n;
	}
	f->len = n;
	at = f->t0 + base - (uint64_t)((int64_t)base * f->ppm / (1000000 + f->ppm)) +
	     (f->jitter_us ? rnd() % (f->jitter_us + 1) : 0);
	if (at > f->arrive)
		f->arrive = at;
	f->seq = (f->seq + 1) & 0xFFFF;
	if (f->seq == f->skip_seq)
		f->seq = (f->seq + 1) & 0xFFFF;		/* that packet is lost */
	f->sent += f->per * 128U;
}

struct run {
	uint64_t t0, blocks;		/* the DAC clock: start, blocks so far */
	uint64_t out_frames;		/* PCM frames taken by the "DAC" */
	uint32_t max_step_fade;		/* largest step around underrun and bad frame fades */
	int16_t *rec;			/* the output, if kept */
	uint32_t no_ops;		/* hold the rate matching accumulator at 0 */
	uint64_t rec_n;
	int32_t end;			/* fill returned AUDIO_FILL_END */
};

/* Run the sink for seconds of DAC time (each block of 128 frames taken at
 * its time), delivering the feed's packets as they arrive; end_at: stop
 * feeding then and suspend the stream. */
static void sink_run(struct a2dp_sink *s, struct feed *f, double seconds, double end_at,
		     struct run *r)
{
	int16_t blk[256];
	uint64_t t_dac;
	int32_t n;
	uint32_t ending = 0;

	if (!r->blocks && !r->t0)		/* a preset start: the DAC's first block then */
		r->t0 = f->t0;
	while (1) {
		t_dac = r->t0 + 50000 + r->blocks * 128U * 1000000U / f->c->rate;
		if (t_dac > r->t0 + (uint64_t)(seconds * 1e6))
			break;
		while (!ending && f->arrive <= t_dac) {
			if (f->arrive >= r->t0 + (uint64_t)(end_at * 1e6)) {
				a2dp_sink_end(s);
				ending = 1;
				break;
			}
			fake_us = f->arrive;
			if (f->burst_at && f->arrive >= f->burst_at) {
				/* the sender jumps 400 ms ahead: that much at once */
				uint64_t until = f->sent + 400U * f->c->rate / 1000U;

				f->burst_at = 0;
				while (f->sent < until) {
					a2dp_sink_media(s, f->pkt, f->len);
					feed_build(f);
				}
				f->t0 -= 400000;
				f->arrive = fake_us;
				continue;
			}
			if (!(f->arrive >= f->stall_from && f->arrive < f->stall_to))
				a2dp_sink_media(s, f->pkt, f->len);
			f->packets++;
			feed_build(f);
		}
		fake_us = t_dac;
		if (r->no_ops)
			s->acc = 0;
		n = s->src.fill(&s->src, blk, 128);
		if (n == AUDIO_FILL_END) {
			r->end = 1;
			break;
		}
		if (r->rec && r->rec_n + (uint64_t)n <= 44100U * 4)
			memcpy(r->rec + 2 * r->rec_n, blk, (size_t)n * 4);
		r->rec_n += (uint64_t)n;
		r->out_frames += (uint64_t)n;
		r->blocks++;
	}
}

static void feed_init(struct feed *f, const struct clip *c, int32_t ppm, uint32_t jitter_ms)
{
	memset(f, 0, sizeof(*f));
	f->c = c;
	f->ppm = ppm;
	f->jitter_us = jitter_ms * 1000U;
	f->per = (672 - 13) / c->flen;
	f->seq = 0xFFF0;			/* wraps during the run */
	f->skip_seq = 0x10000;			/* none lost */
	f->t0 = 1000000;
	f->stall_from = f->stall_to = 0;
	feed_build(f);
}

static int sink_open(struct a2dp_sink *s, uint32_t rate)
{
	a2dp_sink_setup(s, "test", rate);
	return s->src.open(&s->src);
}

/* samples in = out + drops - inserts + what is still queued or decoded */
static int balance(const struct a2dp_sink *s)
{
	uint64_t in = (uint64_t)(s->st.frames_in - s->st.dropped - s->st.prestart) * 128U;
	uint64_t held = s->q.samples + s->pcm_len - s->pcm_pos;

	return in == (uint64_t)s->st.samples + s->st.drops - s->st.inserts + held;
}

static void test_sink(void)
{
	struct a2dp_sink s;
	struct feed f;
	struct run r;
	struct heap_stats hs0, hs;
	struct sbc_dec *d = malloc(sbc_dec_size());
	int16_t *ref = malloc((size_t)44100 * 4 * 4), *rec = malloc((size_t)44100 * 4 * 4);
	uint32_t i, nf, lead, j, step, ok, n_ref;

	/* 1. bit exact after the prefill (no offset, no jitter, 2 s) */
	heap_get_stats(&heap, &hs0);
	CHECK(!sink_open(&s, 44100), "sink opens");
	heap_get_stats(&heap, &hs);
	CHECK(hs.used - hs0.used == s.heap && s.ram < s.heap,
	      "heap use %u = reported %u (requested %u)", hs.used - hs0.used, s.heap, s.ram);
	printf("sink heap %u bytes (requested %u: decoder %u, queue %u, frame %u, PCM %u)\n",
	       s.heap, s.ram, sbc_dec_size(), A2DP_QUEUE_BYTES, SBC_FRAME_MAX,
	       (A2DP_PCM_FRAMES + 1) * 4);
	feed_init(&f, &clips[0], 0, 0);
	memset(&r, 0, sizeof(r));
	r.rec = rec;
	r.no_ops = 1;				/* the decode path alone */
	sink_run(&s, &f, 3.0, 99, &r);
	sbc_dec_init(d);
	n_ref = 0;
	for (i = 0; i < 2 * 320 && n_ref + 128 <= 44100U * 4; i++) {
		sbc_decode(d, clips[0].b + (i % 320) * 119, 119, ref + 2 * n_ref, &nf);
		n_ref += nf;
	}
	lead = s.st.silence;			/* frames of silence before the first frame */
	/* the first decoded frame is faded in; after it the output is the decode */
	ok = r.rec_n > lead + n_ref && s.st.inserts + s.st.drops == 0 &&
	     !memcmp(rec + 2 * (lead + 128), ref + 2 * 128, (size_t)(n_ref - 128) * 4);
	CHECK(ok, "no offset, no jitter: after %u frames of prefill silence the output equals "
	      "the decode sample for sample (%u frames compared, %u ops)", lead, n_ref - 128,
	      s.st.inserts + s.st.drops);
	/* the first packet came 50 ms before the first DAC block */
	CHECK(lead * 1000 / 44100 + 50 >= A2DP_TARGET_MS && lead * 1000 / 44100 + 50 <=
	      A2DP_TARGET_MS + 20, "prefill %u ms (target %u + half a packet)",
	      lead * 1000 / 44100 + 50, A2DP_TARGET_MS);
	CHECK(balance(&s), "sample balance");
	s.src.close(&s.src);
	heap_get_stats(&heap, &hs);
	CHECK(hs.used == hs0.used, "close frees the sink's memory");
	/* the same with rate matching on: what is left of the start offset */
	sink_open(&s, 44100);
	feed_init(&f, &clips[0], 0, 0);
	memset(&r, 0, sizeof(r));
	sink_run(&s, &f, 60.0, 99, &r);
	printf("sink 60 s, no offset, no jitter: %u drops %u inserts, controller %d..%d ppm\n",
	       s.st.drops, s.st.inserts, s.st.ppm_min, s.st.ppm_max);
	CHECK(s.st.drops + s.st.inserts <= 20 && s.st.ppm_max - s.st.ppm_min <= 30,
	      "no offset: %u ops in 60 s, controller %d..%d ppm", s.st.drops + s.st.inserts,
	      s.st.ppm_min, s.st.ppm_max);
	s.src.close(&s.src);

	/* 2. ten minutes at +-100 ppm with 20 ms jitter */
	for (j = 0; j < 2; j++) {
		int32_t ppm = j ? -100 : 100;

		sink_open(&s, 44100);
		feed_init(&f, &clips[0], ppm, 20);
		memset(&r, 0, sizeof(r));
		sink_run(&s, &f, 600.0, 999, &r);
		printf("sink 600 s %+d ppm 20 ms: underruns %u overruns %u drops %u inserts %u "
		       "level %u..%u us, controller %d ppm (%d..%d), decode %u frames\n", ppm,
		       s.st.underruns, s.st.overruns, s.st.drops, s.st.inserts,
		       s.st.level_min_us, s.st.level_max_us, s.rc.ppm, s.st.ppm_min,
		       s.st.ppm_max, s.st.decoded);
		CHECK(!s.st.underruns && !s.st.overruns && !s.st.dropped && !s.st.bad_frames &&
		      !s.st.lost && s.st.starts == 1, "%+d ppm: no underrun, overrun, loss", ppm);
		CHECK(s.st.level_min_us > 30000 && s.st.level_max_us < 140000,
		      "%+d ppm: level %u..%u us", ppm, s.st.level_min_us, s.st.level_max_us);
		CHECK(ppm > 0 ? s.st.drops > 1500 && s.st.inserts < 20 : s.st.inserts > 1500 &&
		      s.st.drops < 20, "%+d ppm: %u drops, %u inserts", ppm, s.st.drops,
		      s.st.inserts);
		CHECK(balance(&s), "%+d ppm: sample balance", ppm);
		s.src.close(&s.src);
	}

	/* 3. outage of 300 ms at 5 s: one underrun, faded, recovery */
	sink_open(&s, 44100);
	feed_init(&f, &clips[0], 0, 5);
	f.stall_from = f.t0 + 5000000;
	f.stall_to = f.t0 + 5300000;
	memset(&r, 0, sizeof(r));
	r.rec = rec;
	sink_run(&s, &f, 4.0, 999, &r);		/* before the outage */
	step = max_step(rec, (uint32_t)(r.rec_n < 44100 * 4 ? r.rec_n : 44100 * 4));
	r.rec = 0;
	sink_run(&s, &f, 4.9, 999, &r);
	r.rec = rec;
	r.rec_n = 0;
	sink_run(&s, &f, 6.5, 999, &r);		/* across it */
	{
		uint32_t s2 = max_step(rec, (uint32_t)r.rec_n);

		CHECK(s.st.underruns == 1 && s.st.starts == 2 && s2 <= step + step / 8,
		      "outage: %u underrun, %u starts, largest step across it %u (music %u)",
		      s.st.underruns, s.st.starts, s2, step);
	}
	CHECK(balance(&s), "outage: sample balance");
	s.src.close(&s.src);

	/* 4. a burst of 400 ms: overrun, back to the target */
	sink_open(&s, 44100);
	feed_init(&f, &clips[0], 0, 5);
	f.burst_at = f.t0 + 3000000;
	memset(&r, 0, sizeof(r));
	sink_run(&s, &f, 6.0, 999, &r);
	CHECK(s.st.overruns >= 1 && s.st.dropped > 0 && !s.st.underruns &&
	      a2dp_sink_level_us(&s) < 120000, "burst: %u overruns, %u frames dropped, %u "
	      "underruns, level %u us", s.st.overruns, s.st.dropped, s.st.underruns,
	      a2dp_sink_level_us(&s));
	CHECK(balance(&s), "burst: sample balance");
	s.src.close(&s.src);

	/* 5. a damaged frame and a lost packet */
	sink_open(&s, 44100);
	feed_init(&f, &clips[0], 0, 5);
	f.corrupt_at = 500;
	f.skip_seq = 0x0010;
	memset(&r, 0, sizeof(r));
	r.rec = rec;
	sink_run(&s, &f, 3.5, 999, &r);
	CHECK(s.st.bad_frames == 1 && s.st.lost == 1 && !s.st.underruns,
	      "damaged frame %u, lost packets %u, underruns %u", s.st.bad_frames, s.st.lost,
	      s.st.underruns);
	CHECK(max_step(rec, (uint32_t)(r.rec_n < 44100 * 4 ? r.rec_n : 44100 * 4)) <= step + step / 8,
	      "damaged frame: no step above the music's");
	CHECK(balance(&s), "damaged frame: sample balance");
	s.src.close(&s.src);

	/* 6. stream end: plays out, then the source ends */
	sink_open(&s, 44100);
	feed_init(&f, &clips[0], 0, 5);
	memset(&r, 0, sizeof(r));
	r.rec = rec;
	sink_run(&s, &f, 10.0, 2.0, &r);
	CHECK(r.end && s.st.end && !strcmp(s.st.end, "end-of-stream") && !s.st.underruns &&
	      !s.q.frames && rec[2 * (r.rec_n - 1)] == 0, "end: plays out, faded, ends");
	CHECK(r.out_frames >= 2 * 44100U && balance(&s), "end: %llu frames, balance",
	      (unsigned long long)r.out_frames);
	s.src.close(&s.src);
	CHECK(!strcmp(s.st.end, "end-of-stream"), "close keeps the end reason");

	/* 7. 48 kHz clip, frames of another rate refused */
	sink_open(&s, 48000);
	feed_init(&f, &clips[1], 0, 5);
	memset(&r, 0, sizeof(r));
	sink_run(&s, &f, 3.0, 999, &r);
	CHECK(!s.st.underruns && s.st.decoded > 1000 && !s.st.bad_frames_in, "48 kHz plays");
	a2dp_sink_media(&s, f.pkt, f.len);
	feed_init(&f, &clips[0], 0, 0);
	f.pkt[2] = (uint8_t)(s.seq_next >> 8);
	f.pkt[3] = (uint8_t)s.seq_next;
	a2dp_sink_media(&s, f.pkt, f.len);
	CHECK(s.st.bad_frames_in == f.per, "44.1 kHz frames refused by a 48 kHz sink (%u)",
	      s.st.bad_frames_in);
	/* the first bad input frame's detail (stage 5, plan 3.6): this packet */
	CHECK(s.st.bad_in.why == A2DP_BAD_RATE && !strcmp(a2dp_bad_name(s.st.bad_in.why), "rate") &&
	      s.st.bad_in.seq == (uint32_t)(f.pkt[2] << 8 | f.pkt[3]) &&
	      s.st.bad_in.frames == f.per && s.st.bad_in.index == 0 && s.st.bad_in.len == f.len &&
	      s.st.bad_in.flen == clips[0].flen && s.st.bad_in.frate == 44100 &&
	      s.st.bad_in.nhdr == 4 && !memcmp(s.st.bad_in.hdr, f.pkt + 13, 4) &&
	      s.st.bad_in.hdr[0] == 0x9C, "bad frame detail: rate, seq %u, frame %u of %u, %u bytes, "
	      "header %02x, length %u, rate %u", s.st.bad_in.seq, s.st.bad_in.index,
	      s.st.bad_in.frames, s.st.bad_in.len, s.st.bad_in.hdr[0], s.st.bad_in.flen,
	      s.st.bad_in.frate);
	f.pkt[2] = (uint8_t)(s.seq_next >> 8);
	f.pkt[3] = (uint8_t)s.seq_next;
	f.pkt[13] = 0;					/* not a sync word: the first one stays */
	a2dp_sink_media(&s, f.pkt, f.len);
	CHECK(s.st.bad_in.why == A2DP_BAD_RATE && s.st.bad_frames_in == 2 * f.per,
	      "only the first bad frame of the stream is kept (%u)", s.st.bad_frames_in);
	s.src.close(&s.src);

	/* a packet cut in its last frame, and a bad header in a new stream */
	sink_open(&s, 44100);
	CHECK(s.st.bad_in.why == A2DP_BAD_NONE, "a new stream starts without a bad frame");
	feed_init(&f, &clips[0], 0, 0);
	a2dp_sink_media(&s, f.pkt, f.len - 10);
	CHECK(s.st.bad_frames_in == 1 && s.st.frames_in == f.per - 1 &&
	      s.st.bad_in.why == A2DP_BAD_SHORT && s.st.bad_in.index == f.per - 1 &&
	      s.st.bad_in.frames == f.per && s.st.bad_in.len == f.len - 10 &&
	      s.st.bad_in.flen == clips[0].flen && s.st.bad_in.frate == 44100,
	      "cut short: frame %u of %u, %u bytes, length %u", s.st.bad_in.index, s.st.bad_in.frames,
	      s.st.bad_in.len, s.st.bad_in.flen);
	s.src.close(&s.src);
	sink_open(&s, 44100);
	feed_init(&f, &clips[0], 0, 0);
	f.pkt[13 + clips[0].flen] = 0x55;		/* the second frame's sync word */
	a2dp_sink_media(&s, f.pkt, f.len);
	CHECK(s.st.bad_in.why == A2DP_BAD_HEADER && s.st.bad_in.index == 1 &&
	      s.st.bad_in.flen == 0 && s.st.bad_in.frate == 0 && s.st.bad_in.hdr[0] == 0x55 &&
	      s.st.bad_frames_in == f.per - 1, "bad header: frame %u, %u frames refused",
	      s.st.bad_in.index, s.st.bad_frames_in);
	s.src.close(&s.src);

	/* 8. the phone sends more than the prefill before the first fill (plan
	 * 20 M5.4) and stays that far ahead: up to A2DP_HOLD_MAX_MS the level it
	 * starts at is held, above it the cap (before the cap: the target, and
	 * minutes of 500 ppm drops); the delay report reads the held level */
	for (j = 0; j < 2; j++) {
		uint32_t want = j ? 165000U : 100000U, lvl, held, avg;
		uint64_t pend;

		sink_open(&s, 44100);
		feed_init(&f, &clips[0], 0, 0);
		fake_us = f.arrive;
		while (a2dp_sink_level_us(&s) < want) {
			a2dp_sink_media(&s, f.pkt, f.len);
			feed_build(&f);
		}
		lvl = a2dp_sink_level_us(&s);
		CHECK(!a2dp_sink_held_us(&s), "%u ms queued: nothing held before playback",
		      want / 1000U);
		/* the packet already built comes one packet time from now, the rest at their spacing */
		pend = (f.sent - f.per * 128U) * 1000000U / 44100U;
		f.t0 = fake_us + (uint64_t)f.per * 128U * 1000000U / 44100U - pend;
		f.arrive = f.t0 + pend;
		memset(&r, 0, sizeof(r));
		r.t0 = fake_us - 50000;			/* the first DAC block now */
		sink_run(&s, &f, 0.1, 999, &r);
		held = a2dp_sink_held_us(&s);
		if (j)
			CHECK(held == A2DP_HOLD_MAX_MS * 1000U, "start at %u us queued: %u us held "
			      "(the cap)", lvl, held);
		else
			CHECK(held > A2DP_TARGET_MS * 1000U && held < lvl && held + 15000U > lvl,
			      "start at %u us queued: %u us held (the start level)", lvl, held);
		sink_run(&s, &f, 120.0, 999, &r);
		avg = (uint32_t)(s.rc.avg_q8 >> 8);
		printf("sink start at %u us queued: held %u us, after 120 s level %u us, %u drops "
		       "%u inserts, controller %d..%d ppm\n", lvl, held, avg, s.st.drops,
		       s.st.inserts, s.st.ppm_min, s.st.ppm_max);
		CHECK(a2dp_sink_held_us(&s) == held && avg + 3000U > held && avg < held + 10000U &&
		      !s.st.underruns && !s.st.overruns && balance(&s), "start at %u us: after 120 s "
		      "the level %u us near the held %u us, %u underruns %u overruns", lvl, avg, held,
		      s.st.underruns, s.st.overruns);
		s.src.close(&s.src);
		CHECK(!a2dp_sink_held_us(&s), "closed: nothing held");
	}
	free(ref);
	free(rec);
	free(d);
}

/* ---- decode tool for check_sbc.py ------------------------------------------------------------ */

static int decode_file(const char *in, const char *out)
{
	struct sbc_dec *d = malloc(sbc_dec_size());
	struct sbc_hdr h;
	int16_t pcm[256];
	uint32_t n, pos = 0, nf, frames = 0;
	uint8_t *b = load(in, &n);
	FILE *f = fopen(out, "wb");
	enum sbc_err e;

	if (!b || !f || !d)
		return 2;
	sbc_dec_init(d);
	while (pos < n) {
		if (sbc_hdr_parse(b + pos, n - pos, &h) || h.len > n - pos) {
			fprintf(stderr, "%s: no frame at %u\n", in, pos);
			return 1;
		}
		e = sbc_decode(d, b + pos, n - pos, pcm, &nf);
		if (e != SBC_OK) {
			fprintf(stderr, "%s: frame %u at %u: %s\n", in, frames, pos, sbc_err_name(e));
			return 1;
		}
		fwrite(pcm, 4, nf, f);
		pos += h.len;
		frames++;
	}
	fclose(f);
	printf("%s: %u frames\n", in, frames);
	return 0;
}

int main(int argc, char **argv)
{
	heap_init(&heap, heap_mem, sizeof(heap_mem));
	if (argc == 4 && !strcmp(argv[1], "decode"))
		return decode_file(argv[2], argv[3]);
	if (argc != 2) {
		fprintf(stderr, "usage: host_sbc <clip dir> | host_sbc decode <in.sbc> <out.s16>\n");
		return 2;
	}
	test_header();
	test_decoder(argv[1]);
	test_rtp();
	test_queue();
	test_controller();
	test_pcm();
	test_volume();
	test_sink();
	printf("host_sbc: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
