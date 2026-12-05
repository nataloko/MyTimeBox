/*
 * vis.c: the music visualiser (plan 21, README "Music visualiser (plan 21)").
 * While Bluetooth music streams (A2DP) and the music display setting is VIS,
 * the main page shows a picture of the music instead of the clock face:
 *
 *   0 bars       16 frequency bands as columns, peak dots that hold and fall
 *   1 mirror     the 16 bands up and down from the middle rows
 *   2 meter      the left and right level as two horizontal bars, peak hold,
 *                green to red
 *   3 waterfall  the bands as a row at the top, scrolling down one row a frame
 *   4 pulse      a ring from the centre that grows with the bass and fades
 *   5 wave       the waveform across the 16 columns (an oscilloscope line)
 *   6 sunburst   the 16 bands as rays from the centre, peak dots
 *   7 fire       flames rising from the bottom, fed by the bands and the bass
 *   8 sparks     on each beat particles flying out from the centre, a dim glow
 *                that follows the level between beats
 *   9 ripples    on each beat a ring growing from the centre and fading
 *  10 scope      left against right (x, y) with fading persistence
 *  11 equaliser  8 bars of 8 segments, green, yellow, red, peak caps
 *
 * Colours: the hour colour of the clock settings (auto: by the hour, or the
 * chosen RGB) shaded by level, or a rainbow across the bands, columns or rows.
 *
 * Analysis (pure, host tested): drivers/audio.c hands every block of the
 * stream's samples to vis_an_feed just before the volume (push_stage), with
 * the frames queued in the DAC ring in front of it, so the result is timed to
 * when the listener hears it and does not depend on the volume. Left and right
 * are mixed to mono, low pass filtered (48 taps, 5 kHz at 44.1 kHz) and kept
 * every fourth sample (11,025 or 12,000 Hz); 16 band pass filters (state
 * variable filters as in the loudness shelves, Q 3.6, centres 69 Hz to 4.4 kHz
 * a third of an octave and a bit apart, so their -3 dB points meet; the low
 * eight at a quarter of that rate) measure the average magnitude of each band
 * over a hop of 25 ms. The levels in dB follow an automatic gain: the loudest
 * band sets the reference (fast up, 4 dB a second down, never below 45 dB under
 * full scale), the display shows the 36 dB below the reference plus 3 dB. The
 * meter has its own (30 dB, 2 dB above). A beat is the bass 6 dB over its
 * running average (beat_of); the scope takes every 64th left and right pair. A
 * result waits in a short queue until its play time.
 *
 * Drawing (pure): once a frame the results that are due are merged (the
 * largest band levels), shown levels jump up at once and fall 1.5 rows a
 * frame; peak dots hold 8 frames, then fall half a row a frame.
 *
 * Glue (BT=1): bt_host.c calls vis_stream with the sink's source at the
 * stream's start and NULL when it closed; with the setting VIS the state (on
 * the heap while it runs: 2,360 bytes) is made, the tap set and a 50 ms timer
 * draws and sends a frame from the main loop when the main page shows and no
 * overlay (alarm, menu, volume) pauses it (media_free), the picture changed
 * (or 1 s passed) and the display link has nothing queued. clock.c leaves the
 * main page to it while vis_draws. Not in the maintenance helper.
 *
 * Volume 0 (2026-11-22): at level 0 Android mutes its media stream and sends
 * silence (the tablet: "Muted: true"), and our volume follows the phone's, so
 * at volume 0 there is nothing to show: the visualiser stops and the clock face
 * shows, as when the music pauses; above 0 it starts again (volume.c calls
 * vis_update when the volume reaches or leaves 0).
 */
#include "app.h"
#include "drivers.h"
#include "audio.h"
#include "vis.h"

#define UL(x) ((unsigned long)(x))

_Static_assert(VIS_NSTYLES == VIS_STYLES, "the visualiser's styles and the setting's range differ");

/* log2 of a power, Q8: 85.04 units a dB */
#define DB(x)        ((int32_t)((x) * 8504 / 100))
#define FS_U         9317		/* a full scale sine at a band's centre (mean |output|) */
#define REF_MIN      (FS_U - DB(45))
#define HEAD_U       DB(3)
#define RANGE_U      DB(36)
#define REL_U        ((DB(4) + VIS_HOPS / 2) / VIS_HOPS)	/* 4 dB a second down */
#define MFS_U        7346		/* a full scale sine on one channel (mean |sample|) */
#define MREF_MIN     (MFS_U - DB(40))
#define MHEAD_U      DB(2)
#define MRANGE_U     DB(30)
#define MREL_U       ((DB(3) + VIS_HOPS / 2) / VIS_HOPS)
#define WPK_MIN      104		/* the waveform's gain stops at -50 dB (peak) */
#define BEAT_U       DB(6)		/* a beat: the bass this far over its running average */
#define BEAT_QUIET   5U		/* then no beat for 5 more hops: 150 ms */
#define BEAT_FLOOR   (REF_MIN - DB(30))	/* the average does not go below this */
#define SCOPE_STEP   64U		/* the scope takes every 64th input frame */
#define SHIFT_IN     10		/* filter input: the sample in Q10 */
#define SHIFT_MAG    8		/* band output >> 8 before it is summed */

#define FALL         24U		/* shown level: 1.5 rows a frame down */
#define PK_HOLD      8U
#define PK_FALL      8U
#define M_FALL       32U
#define M_HOLD       20U		/* the meter's peak: 1 s */
#define M_PK_FALL    8U

/* The decimation low pass: a Hamming windowed sinc of 48 taps, cut off at 5 kHz
 * for 44.1 kHz input (-0.6 dB at 4 kHz, -6 dB at 5 kHz, -24 dB at 6 kHz, below
 * -46 dB from 6.5 kHz), Q15, summing to 32768, symmetric (half kept). */
const int16_t vis_fir[VIS_FIR_N / 2] = {
	-30, -12, 18, 53, 75, 58, -13, -123, -214, -212, -64, 205,
	475, 570, 346, -203, -884, -1338, -1171, -136, 1710, 3975, 6037, 7262,
};

/* The band filters: centres 60 x r^(k + 0.5) Hz with r = (5000 / 60)^(1/16),
 * Q = 1 / (sqrt(r) - 1 / sqrt(r)) = 3.606; per band the trapezoidal state variable
 * filter's a1 = 1 / (1 + g (g + 1/Q)), a2 = g a1, a3 = g a2 with g = tan(pi fc / fs),
 * Q30; bands 0..7 at fs = rate / 16 (2,756.25 or 3,000 Hz), 8..15 at rate / 4
 * (11,025 or 12,000 Hz); first 44.1 kHz input, then 48 kHz (test/host_vis.c
 * checks them against the design). */
const int32_t vis_svf[2][VIS_BANDS][3] = { {
	{ 1044483561, 82187098, 6467042 }, { 1032833833, 107311244, 11149618 },
	{ 1015885356, 139528830, 19163869 }, { 990953364, 180276272, 32796230 },
	{ 953990741, 230682371, 55780789 }, { 899067789, 290772350, 94040250 },
	{ 817958132, 357843248, 156550544 }, { 700406290, 423383146, 255927583 },
	{ 991404875, 179594442, 32533796 }, { 954661569, 229850963, 55340517 },
	{ 900063419, 289805683, 93312685 }, { 819419480, 356814804, 155374393 },
	{ 702495155, 422486789, 254087285 }, { 539396535, 467259603, 404770002 },
	{ 328903733, 451447075, 619647760 }, { 103887824, 303343046, 885734247 },
}, {
	{ 1047283056, 75687460, 5469955 }, { 1036872134, 98922325, 9437640 },
	{ 1021783064, 128810554, 16238436 }, { 999655807, 166798459, 27831305 },
	{ 966914007, 214167526, 47437237 }, { 918260477, 271405780, 80218085 },
	{ 846193766, 336891358, 134125057 }, { 740966491, 404342070, 220647643 },
	{ 1000056072, 166160810, 27607867 }, { 967508012, 213382115, 47061034 },
	{ 919143158, 270476397, 79593130 }, { 847495488, 335868410, 133107008 },
	{ 742846290, 403373722, 219036376 }, { 594704812, 457620222, 352134812 },
	{ 397642319, 466291641, 546792643 }, { 169402840, 368620321, 802117256 },
} };

/* ---- analysis --------------------------------------------------------------------------- */

/* the most significant bit set (x > 0) */
static uint32_t msb64(uint64_t x)
{
	uint32_t e = 0, v;

	if (x >> 32) {
		x >>= 32;
		e = 32;
	}
	v = (uint32_t)x;
	if (v >> 16) {
		v >>= 16;
		e += 16;
	}
	if (v >> 8) {
		v >>= 8;
		e += 8;
	}
	if (v >> 4) {
		v >>= 4;
		e += 4;
	}
	if (v >> 2) {
		v >>= 2;
		e += 2;
	}
	return e + (v >> 1);
}

/* log2(x) in Q8 (0 for x 0 and 1): the exponent and log2(1 + f) as
 * f + 0.3466 f (1 - f), within 0.005 */
static int32_t log2q8(uint64_t x)
{
	uint32_t e, f;

	if (x < 2)
		return 0;
	e = msb64(x);
	f = (uint32_t)((e >= 16 ? x >> (e - 16) : x << (16 - e)) & 0xFFFFU);
	f += (uint32_t)(((uint64_t)f * (65536U - f) * 22713U) >> 32);
	return (int32_t)(e * 256U + (f >> 8));
}

uint32_t vis_an_start(struct vis_an *a, uint32_t rate)
{
	memset(a, 0, sizeof(*a));
	if (rate != 44100U && rate != 48000U)
		return 0;
	a->rate = rate;
	a->hop = (rate / VIS_DEC / VIS_HOPS + 3) & ~3U;	/* 276 or 300: 25 ms */
	a->hop_u = (uint32_t)log2q8(a->hop);
	a->lo_u = (uint32_t)log2q8(a->hop / 4);
	a->us_q20 = (uint32_t)((1000000ULL << 20) / rate);
	a->coef = vis_svf[rate == 48000U];
	a->phase = VIS_DEC;
	a->ref = REF_MIN;
	a->mref = MREF_MIN;
	a->wpk = WPK_MIN;
	a->spk = WPK_MIN;
	a->bavg = BEAT_FLOOR;
	return 1;
}

/* The hot loop in ARM state (Thumb-1 has no SMULL / SMLAL), as the loudness
 * shelves (drivers/audiologic.c). */
#ifdef __thumb__
#define VIS_ARM    __attribute__((noinline, target("arm"), optimize("O2")))
#define VIS_INLINE __attribute__((always_inline, target("arm")))
#else
#define VIS_ARM    __attribute__((noinline))
#define VIS_INLINE __attribute__((always_inline))
#endif

/* band filters k0..k1 - 1 on one sample x (Q10); |output| >> 8 summed. The
 * output is truncated, not rounded: the bias is 1 / 1024 of a sample. */
static inline VIS_INLINE void bands_run(struct vis_an *a, uint32_t k0, uint32_t k1, int32_t x)
{
	const int32_t (*c)[3] = a->coef;
	int32_t s0, s1, v1, v2, v3;
	uint32_t k;

	for (k = k0; k < k1; k++) {
		s0 = a->s[k][0];
		s1 = a->s[k][1];
		v3 = x - s1;
		v1 = (int32_t)(((int64_t)c[k][0] * s0 + (int64_t)c[k][1] * v3) >> 30);
		v2 = s1 + (int32_t)(((int64_t)c[k][1] * s0 + (int64_t)c[k][2] * v3) >> 30);
		a->s[k][0] = 2 * v1 - s0;
		a->s[k][1] = 2 * v2 - s1;
		a->mag[k] += (uint32_t)((v1 < 0 ? -v1 : v1) >> SHIFT_MAG);
	}
}

/* n frames into the left and right sums */
static VIS_ARM void level_run(struct vis_an *a, const int16_t *pcm, uint32_t n, uint32_t channels)
{
	uint32_t ch0 = a->ch[0], ch1 = a->ch[1], i;
	int32_t l, r;

	for (i = 0; i < n; i++, pcm += channels) {
		l = pcm[0];
		r = pcm[channels - 1];
		ch0 += (uint32_t)(l < 0 ? -l : l);
		ch1 += (uint32_t)(r < 0 ? -r : r);
	}
	a->ch[0] = ch0;
	a->ch[1] = ch1;
}

/* One decimated sample from the low pass window w (oldest first): into the high
 * bands and the waveform columns, every fourth through the triangle filter (1 2
 * 3 4 3 2 1 / 16: -24 dB from 2.2 kHz, so little folds into the low bands) into
 * the low bands. Bounds: the filter input is at most 2^25 (Q10), the band
 * outputs stay below 2^28 (gain Q = 3.6 at the centre), every product below
 * 2^59. */
static VIS_ARM void dec_out(struct vis_an *a, const int16_t *w)
{
	int32_t x, acc = 0;
	uint32_t k, j;

	/* the taps are symmetric */
#pragma GCC unroll 24
	for (k = 0; k < VIS_FIR_N / 2; k++)
		acc += vis_fir[k] * (w[k] + w[VIS_FIR_N - 1 - k]);
	x = (acc + (1 << 14)) >> 15;
	x = x > 32767 ? 32767 : x < -32768 ? -32768 : x;
	a->wsum += x;
	if (++a->wn == 4) {
		a->wave[a->wpos] = (int16_t)(a->wsum >> 2);
		if (++a->wpos == VIS_WAVE_N)
			a->wpos = 0;
		a->wsum = 0;
		a->wn = 0;
	}
	j = a->lo_pos++;
	a->lo[j & 7] = (int16_t)x;
	if ((a->n++ & 3) == 3)
		bands_run(a, 0, VIS_LOW,
			  (a->lo[j & 7] + 2 * a->lo[(j - 1) & 7] + 3 * a->lo[(j - 2) & 7] +
			   4 * a->lo[(j - 3) & 7] + 3 * a->lo[(j - 4) & 7] + 2 * a->lo[(j - 5) & 7] +
			   a->lo[(j - 6) & 7]) << (SHIFT_IN - 4));
	bands_run(a, VIS_LOW, VIS_BANDS, x << SHIFT_IN);
}

/* n frames (never past the end of a hop): the mono mix into the low pass ring,
 * every VIS_DEC-th frame an output (dec_out) */
static VIS_ARM void dec_run(struct vis_an *a, const int16_t *pcm, uint32_t n, uint32_t channels)
{
	int16_t *fir = a->fir;
	uint32_t i, pos = a->fir_pos, phase = a->phase;

	for (i = 0; i < n; i++, pcm += channels) {
		fir[pos] = fir[pos + VIS_FIR_N] = (int16_t)((pcm[0] + pcm[channels - 1]) >> 1);
		if (++pos == VIS_FIR_N)
			pos = 0;
		if (--phase)
			continue;
		phase = VIS_DEC;
		dec_out(a, fir + pos);	/* the window starts at the oldest sample */
	}
	a->fir_pos = pos;
	a->phase = phase;
}

/* level 0..255 of a log2 power u (Q8) between bottom and bottom + range */
static uint8_t level_of(int32_t u, int32_t bottom, int32_t range)
{
	int32_t v = u - bottom;

	if (v <= 0)
		return 0;
	v = v * (int32_t)VIS_LEVEL_MAX / range;
	return (uint8_t)(v > 255 ? 255 : v);
}

/* a reference that follows m: up half the way a hop, down rel a hop, not below min */
static int32_t follow(int32_t ref, int32_t m, int32_t rel, int32_t min)
{
	ref = m > ref ? ref + (m - ref + 1) / 2 : ref - rel;
	return ref < min ? min : ref;
}

/* waveform column k, oldest first */
#define WAVE(a, k) ((a)->wave[((a)->wpos + (k)) % VIS_WAVE_N])

/* the beat (plan 21, second set of styles): the bass (the loudest of bands 0..2)
 * BEAT_U over its running average (1/8 a hop: about 0.2 s), above the gain's
 * reference less 24 dB and its floor less 6 dB, and not within 150 ms of the last
 * one; the strength 1..255 by how far over (12 dB more is full). A beat lifts the
 * average to BEAT_U under it at once. */
static uint8_t beat_of(struct vis_an *a, const int32_t *u)
{
	int32_t ub = u[0], d;
	uint8_t b = 0;
	uint32_t k;

	for (k = 1; k < 3; k++)
		if (u[k] > ub)
			ub = u[k];
	if (ub < BEAT_FLOOR)
		ub = BEAT_FLOOR;
	if (a->bquiet) {
		a->bquiet--;
	} else if (ub > a->bavg + BEAT_U && ub > a->ref - DB(24) && ub > REF_MIN - DB(6)) {
		d = (ub - a->bavg - BEAT_U) * 254 / DB(12);
		b = (uint8_t)(1 + (d > 254 ? 254 : d));
		a->bquiet = BEAT_QUIET;
		a->beats++;
		/* the bar moves up to the beat: a kick that fades, or a held note
		 * that started, does not count again */
		if (a->bavg < ub - BEAT_U)
			a->bavg = ub - BEAT_U;
	}
	a->bavg += (ub - a->bavg) / 8;
	return b;
}

/* the scope's left and right pairs, oldest first, with their own peak gain */
static void scope_of(struct vis_an *a, struct vis_res *r)
{
	int32_t pk = 0, v;
	uint32_t k, c;

	for (k = 0; k < VIS_SCOPE_N; k++)
		for (c = 0; c < 2; c++) {
			v = a->scope[k][c] < 0 ? -a->scope[k][c] : a->scope[k][c];
			if (v > pk)
				pk = v;
		}
	a->spk = pk > a->spk ? pk : a->spk - (a->spk >> 5);
	if (a->spk < WPK_MIN)
		a->spk = WPK_MIN;
	for (k = 0; k < VIS_SCOPE_N; k++) {
		c = (a->spos + k) % VIS_SCOPE_N;
		r->sx[k] = (int8_t)(pk < WPK_MIN ? 0 : a->scope[c][0] * 127 / a->spk);
		r->sy[k] = (int8_t)(pk < WPK_MIN ? 0 : a->scope[c][1] * 127 / a->spk);
	}
}

/* every SCOPE_STEP-th of n frames into the scope's ring */
static void scope_take(struct vis_an *a, const int16_t *pcm, uint32_t n, uint32_t channels)
{
	for (; a->sphase < n; a->sphase += SCOPE_STEP) {
		a->scope[a->spos][0] = pcm[a->sphase * channels];
		a->scope[a->spos][1] = pcm[a->sphase * channels + channels - 1];
		a->spos = (a->spos + 1) % VIS_SCOPE_N;
	}
	a->sphase -= n;
}

/* a hop is over: the levels, the gains, the beat, the waveform, the scope; the
 * result queued */
static void finish(struct vis_an *a, uint64_t due)
{
	struct vis_res *r;
	int32_t u[VIS_BANDS], m[2], mx = -1, v, pk = 0;
	uint32_t k, start, fu;

	if (a->nres == VIS_RES_N) {
		for (k = 0; k + 1 < VIS_RES_N; k++)
			a->res[k] = a->res[k + 1];
		a->nres--;
		a->dropped++;
	}
	r = &a->res[a->nres++];
	r->due_us = due;
	/* the power of the mean magnitude: 2 x (log2 sum - log2 count) */
	for (k = 0; k < VIS_BANDS; k++) {
		u[k] = a->mag[k] ? 2 * (log2q8(a->mag[k]) - (int32_t)(k < VIS_LOW ? a->lo_u : a->hop_u)) :
		       -0x10000;
		if (u[k] > mx)
			mx = u[k];
		a->mag[k] = 0;
	}
	a->ref = follow(a->ref, mx, REL_U, REF_MIN);
	for (k = 0; k < VIS_BANDS; k++)
		r->band[k] = level_of(u[k], a->ref + HEAD_U - RANGE_U, RANGE_U);
	r->beat = beat_of(a, u);
	scope_of(a, r);
	fu = (uint32_t)log2q8(a->frames);
	mx = -1;
	for (k = 0; k < 2; k++) {
		m[k] = a->ch[k] ? 2 * (log2q8(a->ch[k]) - (int32_t)fu) : -0x10000;
		if (m[k] > mx)
			mx = m[k];
		a->ch[k] = 0;
	}
	a->mref = follow(a->mref, mx, MREL_U, MREF_MIN);
	for (k = 0; k < 2; k++)
		r->lv[k] = level_of(m[k], a->mref + MHEAD_U - MRANGE_U, MRANGE_U);
	a->frames = 0;
	a->n = 0;
	/* the waveform: 16 columns from the first rising zero crossing in the
	 * older 24 (a still picture of a steady tone), its own peak gain */
	for (start = 1; start < VIS_WAVE_N - 16; start++)
		if (WAVE(a, start - 1) < 0 && WAVE(a, start) >= 0)
			break;
	for (k = 0; k < 16; k++) {
		v = WAVE(a, start + k);
		v = v < 0 ? -v : v;
		if (v > pk)
			pk = v;
	}
	a->wpk = pk > a->wpk ? pk : a->wpk - (a->wpk >> 5);
	if (a->wpk < WPK_MIN)
		a->wpk = WPK_MIN;
	for (k = 0; k < 16; k++) {
		v = pk < WPK_MIN ? 0 : WAVE(a, start + k) * 127 / a->wpk;
		r->wave[k] = (int8_t)(v > 127 ? 127 : v < -127 ? -127 : v);
	}
	a->made++;
}

void vis_an_feed(struct vis_an *a, const int16_t *pcm, uint32_t frames, uint32_t channels,
		 uint64_t now_us, uint32_t ahead)
{
	uint32_t i = 0, n;

	if (!a->rate)
		return;
	while (i < frames) {
		/* up to the end of the hop: hop x VIS_DEC frames */
		n = a->hop * VIS_DEC - a->frames;
		if (n > frames - i)
			n = frames - i;
		scope_take(a, pcm + i * channels, n, channels);
		level_run(a, pcm + i * channels, n, channels);
		dec_run(a, pcm + i * channels, n, channels);
		a->frames += n;
		i += n;
		if (a->frames == a->hop * VIS_DEC)
			finish(a, now_us + ((uint64_t)(ahead + i) * a->us_q20 >> 20));
	}
}

uint32_t vis_an_take(struct vis_an *a, uint64_t until_us, struct vis_res *r)
{
	uint32_t n = 0, k;

	while (n < a->nres && a->res[n].due_us <= until_us) {
		if (!n) {
			*r = a->res[0];
		} else {
			for (k = 0; k < VIS_BANDS; k++)
				if (a->res[n].band[k] > r->band[k])
					r->band[k] = a->res[n].band[k];
			for (k = 0; k < 2; k++)
				if (a->res[n].lv[k] > r->lv[k])
					r->lv[k] = a->res[n].lv[k];
			if (a->res[n].beat > r->beat)
				r->beat = a->res[n].beat;
			memcpy(r->wave, a->res[n].wave, sizeof(r->wave));
			memcpy(r->sx, a->res[n].sx, sizeof(r->sx));
			memcpy(r->sy, a->res[n].sy, sizeof(r->sy));
			r->due_us = a->res[n].due_us;
		}
		n++;
	}
	for (k = n; k < a->nres; k++)
		a->res[k - n] = a->res[k];
	a->nres -= n;
	return n;
}

/* ---- drawing ---------------------------------------------------------------------------- */

/* distance of pixel i from the centre (7.5, 7.5) in half pixels, rounded down */
static uint32_t half_dist(uint32_t i)
{
	int32_t dx = 2 * (int32_t)(i & 15) - 15, dy = 2 * (int32_t)(i >> 4) - 15;
	uint32_t d2 = (uint32_t)(dx * dx + dy * dy), d = 0;

	while ((d + 1) * (d + 1) <= d2)
		d++;
	return d;
}

void vis_view_reset(struct vis_view *v)
{
	uint32_t i;

	memset(v, 0, sizeof(*v));
	for (i = 0; i < 256; i++)
		v->dist[i] = (uint8_t)half_dist(i);
	v->rng = 1;
}

/* the shown level: up at once, down by fall a frame */
static uint16_t settle(uint16_t cur, uint32_t t, uint32_t fall)
{
	if (t >= cur)
		return (uint16_t)t;
	return (uint16_t)(cur - t > fall ? cur - fall : t);
}

/* a peak: up with the level, held for hold frames, then down by fall a frame */
static void peak(uint16_t *pk, uint8_t *held, uint16_t lev, uint32_t hold, uint32_t fall)
{
	if (lev >= *pk) {
		*pk = lev;
		*held = (uint8_t)hold;
	} else if (*held) {
		(*held)--;
	} else {
		*pk = (uint16_t)(*pk > lev + fall ? *pk - fall : lev);
	}
}

/* rows 0..16 of a level 0..256 */
static uint32_t rows(uint32_t lev, uint32_t n)
{
	return (lev * n + VIS_LEVEL_MAX / 2) / VIS_LEVEL_MAX;
}

/* the 16 directions clockwise from straight up: x, y of a step of 256 (Q8) */
const int16_t vis_dir[16][2] = {
	{ 0, -256 }, { 98, -237 }, { 181, -181 }, { 237, -98 }, { 256, 0 }, { 237, 98 },
	{ 181, 181 }, { 98, 237 }, { 0, 256 }, { -98, 237 }, { -181, 181 }, { -237, 98 },
	{ -256, 0 }, { -237, -98 }, { -181, -181 }, { -98, -237 },
};

#define CENTRE_Q8  1920			/* 7.5 pixels, Q8 */
#define FIRE_COOL  31U			/* heat lost a row: 0..31 at random */
#define SPARK_LIFE 12U
#define RIP_LIFE   16U
#define RIP_SPEED  24U			/* 1.5 half pixels a frame, Q4 */

/* 0..65535 (a linear congruential generator: the flicker and the sparks) */
static uint32_t rnd(struct vis_view *v)
{
	v->rng = v->rng * 1664525U + 1013904223U;
	return v->rng >> 16;
}

/* the loudest shown level of bands k0..k1 - 1 */
static uint32_t loudest(const struct vis_view *v, uint32_t k0, uint32_t k1)
{
	uint32_t m = 0;

	for (; k0 < k1; k0++)
		if (v->lev[k0] > m)
			m = v->lev[k0];
	return m;
}

/* fire: heat 0..255 in hist. The bottom row gets a third of its band's level and
 * two thirds of the bass, times 75..100 % at random; every row above takes the
 * mean of the three below it and the one two below, less 0..FIRE_COOL */
static void fire_step(struct vis_view *v)
{
	uint8_t *h = v->hist;
	uint32_t x, y, t, c, bass = loudest(v, 0, 3);

	for (x = 0; x < 16; x++) {
		t = (v->lev[x] + 2 * bass) / 3 * (192 + (rnd(v) & 63)) / 256;
		h[240 + x] = (uint8_t)(t > 255 ? 255 : t);
	}
	for (y = 0; y < 15; y++)
		for (x = 0; x < 16; x++) {
			t = (h[(y + 1) * 16 + (x ? x - 1 : x)] + h[(y + 1) * 16 + x] +
			     h[(y + 1) * 16 + (x < 15 ? x + 1 : x)] + h[(y < 14 ? y + 2 : 15) * 16 + x]) / 4;
			c = rnd(v) & FIRE_COOL;
			t = t > c ? t - c : 0;
			h[y * 16 + x] = (uint8_t)t;
		}
}

/* sparks: glow 0..7 in hist fading 2 a frame, a dim disc that follows the level,
 * on a beat 8..15 particles from near the centre outwards (12 frames) */
static void sparks_step(struct vis_view *v)
{
	struct vis_spark *p;
	uint32_t i, k, n, rad = rows(loudest(v, 0, VIS_BANDS), 6), sp, d;

	for (i = 0; i < 256; i++) {
		v->hist[i] = v->hist[i] > 2 ? v->hist[i] - 2 : 0;
		if (v->dist[i] < rad && !v->hist[i])
			v->hist[i] = 1;
	}
	for (n = v->beat ? 8 + v->beat / 32U : 0; n; n--) {
		/* a free particle, or the one closest to its end */
		for (p = &v->sp[0], k = 1; k < VIS_SPARKS && p->life; k++)
			if (v->sp[k].life < p->life)
				p = &v->sp[k];
		d = rnd(v) & 15;
		sp = 96 + rnd(v) % 128;		/* 0.375 .. 0.87 pixels a frame */
		p->x = (int16_t)(CENTRE_Q8 + (int32_t)(rnd(v) & 255) - 128);
		p->y = (int16_t)(CENTRE_Q8 + (int32_t)(rnd(v) & 255) - 128);
		p->vx = (int16_t)(vis_dir[d][0] * (int32_t)sp / 256);
		p->vy = (int16_t)(vis_dir[d][1] * (int32_t)sp / 256);
		p->life = SPARK_LIFE;
	}
	for (k = 0; k < VIS_SPARKS; k++) {
		p = &v->sp[k];
		if (!p->life)
			continue;
		p->x = (int16_t)(p->x + p->vx);
		p->y = (int16_t)(p->y + p->vy);
		p->life--;
		if (p->x < 0 || p->x >= 4096 || p->y < 0 || p->y >= 4096) {
			p->life = 0;
			continue;
		}
		i = (uint32_t)(p->y >> 8) * 16 + (uint32_t)(p->x >> 8);
		d = p->life / 2U + 2;		/* 7 when new, 2 at the end */
		if (d > v->hist[i])
			v->hist[i] = (uint8_t)(d > 7 ? 7 : d);
	}
}

/* ripples: on a beat a ring from the centre, 1.5 half pixels a frame outwards,
 * fading over RIP_LIFE frames; up to VIS_RIPPLES at once (a new one replaces the
 * oldest); glow 0..7 in hist, the brightest ring wins */
static void ripples_step(struct vis_view *v)
{
	uint32_t i, k, g, rr, o = 0;

	memset(v->hist, 0, sizeof(v->hist));
	if (v->beat) {
		for (k = 1; k < VIS_RIPPLES; k++)
			if (v->rip_life[k] < v->rip_life[o])
				o = k;
		v->rip_r[o] = 0;
		v->rip_life[o] = RIP_LIFE;
	}
	for (k = 0; k < VIS_RIPPLES; k++) {
		if (!v->rip_life[k])
			continue;
		g = (v->rip_life[k] * 7U + RIP_LIFE - 1) / RIP_LIFE;
		rr = v->rip_r[k] >> 4;
		for (i = 0; i < 256; i++)
			if (v->dist[i] + 1U >= rr && v->dist[i] <= rr + 1 && g > v->hist[i])
				v->hist[i] = (uint8_t)g;
		v->rip_r[k] = (uint16_t)(v->rip_r[k] + RIP_SPEED);
		v->rip_life[k]--;
	}
}

/* scope: left on x (left to right), right on y (bottom to top); new points at
 * glow 7, everything fading a step a frame; nothing for silence */
static void scope_step(struct vis_view *v)
{
	uint32_t i, any = 0;

	for (i = 0; i < 256; i++)
		if (v->hist[i])
			v->hist[i]--;
	for (i = 0; i < VIS_SCOPE_N; i++)
		any |= v->sx[i] || v->sy[i];
	for (i = 0; v->fresh && any && i < VIS_SCOPE_N; i++)
		v->hist[((uint32_t)(128 - v->sy[i]) >> 4) * 16 + ((uint32_t)(v->sx[i] + 128) >> 4)] = 7;
}

/* no case table in the code: its halfword offsets read as addresses to check.py's
 * literal scan (as bt_host.c's -fno-jump-tables) */
#define NO_TABLES __attribute__((optimize("no-jump-tables")))

NO_TABLES void vis_view_step(struct vis_view *v, const struct vis_res *r, uint32_t style)
{
	uint32_t k, i, t, bass, rad, d;

	if (style != v->style) {
		memset(v->hist, 0, sizeof(v->hist));
		memset(v->sp, 0, sizeof(v->sp));
		memset(v->rip_life, 0, sizeof(v->rip_life));
		v->style = (uint8_t)style;
	}
	for (k = 0; k < VIS_BANDS; k++) {
		t = r ? r->band[k] + (r->band[k] >> 7) : 0;	/* 255 -> 256 */
		v->lev[k] = settle(v->lev[k], t, FALL);
		peak(&v->pk[k], &v->hold[k], v->lev[k], PK_HOLD, PK_FALL);
	}
	for (k = 0; k < 2; k++) {
		t = r ? r->lv[k] + (r->lv[k] >> 7) : 0;
		v->mlev[k] = settle(v->mlev[k], t, M_FALL);
		peak(&v->mpk[k], &v->mhold[k], v->mlev[k], M_HOLD, M_PK_FALL);
	}
	for (k = 0; k < 16; k++)
		v->wave[k] = r ? r->wave[k] : (int8_t)(v->wave[k] * 3 / 4);
	v->fresh = r != 0;
	v->beat = r ? r->beat : 0;
	if (r) {
		memcpy(v->sx, r->sx, sizeof(v->sx));
		memcpy(v->sy, r->sy, sizeof(v->sy));
	}
	if (style == VIS_FIRE)
		fire_step(v);
	else if (style == VIS_SPARK)
		sparks_step(v);
	else if (style == VIS_RIPPLE)
		ripples_step(v);
	else if (style == VIS_SCOPE)
		scope_step(v);
	else if (style == VIS_WATERFALL) {
		/* one row down, the new spectrum on top: colour index 0..15 by level */
		memmove(v->hist + 16, v->hist, 240);
		for (k = 0; k < VIS_BANDS; k++)
			v->hist[k] = (uint8_t)rows(v->lev[k], 15);
	} else if (style == VIS_PULSE) {
		/* glow 0..7: everything fades a step; the ring at the bass's radius
		 * (up to 8 pixels) at full, the inside of it at least dim (1) */
		bass = v->lev[0];
		for (k = 1; k < 3; k++)
			if (v->lev[k] > bass)
				bass = v->lev[k];
		rad = rows(bass, 16);
		for (i = 0; i < 256; i++) {
			if (v->hist[i])
				v->hist[i]--;
			if (rad < 2)
				continue;
			d = v->dist[i];
			if (d + 1 >= rad && d <= rad + 1)
				v->hist[i] = 7;
			else if (d < rad && !v->hist[i])
				v->hist[i] = 1;
		}
	}
}

static void put_rgb(uint8_t *d, uint32_t r, uint32_t g, uint32_t b)
{
	d[0] = (uint8_t)r;
	d[1] = (uint8_t)g;
	d[2] = (uint8_t)b;
}

/* rgb x k / 256 */
static void shade(uint8_t *d, const uint8_t *rgb, uint32_t k)
{
	put_rgb(d, rgb[0] * k / 256U, rgb[1] * k / 256U, rgb[2] * k / 256U);
}

/* full colour at h 0..1535 round the wheel (0 red, 256 yellow, 512 green,
 * 768 cyan, 1024 blue, 1280 magenta), times k / 256 */
static void hue(uint8_t *d, uint32_t h, uint32_t k)
{
	uint32_t s = h % 256U, seg = h / 256U % 6U, up = s, down = 255U - s;
	uint32_t r = seg == 0 || seg == 5 ? 255U : seg == 1 ? down : seg == 4 ? up : 0;
	uint32_t g = seg == 1 || seg == 2 ? 255U : seg == 0 ? up : seg == 3 ? down : 0;
	uint32_t b = seg == 3 || seg == 4 ? 255U : seg == 2 ? up : seg == 5 ? down : 0;

	put_rgb(d, r * k / 256U, g * k / 256U, b * k / 256U);
}

#define C_WHITE 255, 255, 255
#define RAINBOW 14U			/* hues of the rainbow, red to violet */

/* the rainbow's colours at 1..RAINBOW */
static void rainbow_pal(uint8_t (*pal)[3])
{
	uint32_t i;

	for (i = 0; i < RAINBOW; i++)
		hue(pal[1 + i], i * 1280U / (RAINBOW - 1), 256);
}

/* bars (0) and mirror (1): 16 columns; clock colour shaded by row (bars: dim at
 * the bottom; mirror: bright in the middle), or a rainbow hue per band; white
 * peak dots */
static uint32_t draw_bands(const struct vis_view *v, uint32_t mirror, uint32_t rainbow,
			   const uint8_t *rgb, uint8_t *pix, uint8_t (*pal)[3])
{
	uint32_t k, j, h, p, c, white = rainbow ? 1 + RAINBOW : 9;

	if (rainbow)
		rainbow_pal(pal);
	else
		for (j = 0; j < 8; j++)
			shade(pal[1 + j], rgb, mirror ? 256 - j * 192 / 7 : 64 + j * 192 / 7);
	put_rgb(pal[white], C_WHITE);
	for (k = 0; k < VIS_BANDS; k++) {
		h = rows(v->lev[k], mirror ? 8 : 16);
		p = rows(v->pk[k], mirror ? 8 : 16);
		for (j = 0; j < h; j++) {
			c = rainbow ? 1 + k * RAINBOW / VIS_BANDS : 1 + (mirror ? j : j / 2);
			if (mirror) {
				pix[(7 - j) * 16 + k] = (uint8_t)c;
				pix[(8 + j) * 16 + k] = (uint8_t)c;
			} else {
				pix[(15 - j) * 16 + k] = (uint8_t)c;
			}
		}
		if (p) {
			if (mirror) {
				pix[(8 - p) * 16 + k] = (uint8_t)white;
				pix[(7 + p) * 16 + k] = (uint8_t)white;
			} else {
				pix[(16 - p) * 16 + k] = (uint8_t)white;
			}
		}
	}
	return white + 1;
}

/* meter: left at rows 2..5, right at 10..13; columns green to red (rainbow) or the
 * clock colour rising in brightness with red at the end; white peak; the unlit
 * part dim */
static uint32_t draw_meter(const struct vis_view *v, uint32_t rainbow, const uint8_t *rgb,
			   uint8_t *pix, uint8_t (*pal)[3])
{
	uint32_t ch, x, y, h, p, c;

	for (c = 0; c < 8; c++) {
		if (rainbow)
			hue(pal[1 + c], 512 - c * 512 / 7, 256);	/* green .. yellow .. red */
		else if (c < 7)
			shade(pal[1 + c], rgb, 80 + c * 176 / 6);
		else
			put_rgb(pal[1 + c], 255, 0, 0);
	}
	put_rgb(pal[9], C_WHITE);
	put_rgb(pal[10], 20, 20, 20);
	for (ch = 0; ch < 2; ch++) {
		h = rows(v->mlev[ch], 16);
		p = rows(v->mpk[ch], 16);
		for (y = ch ? 10 : 2; y < (ch ? 14U : 6U); y++)
			for (x = 0; x < 16; x++)
				pix[y * 16 + x] = (uint8_t)(x < h ? 1 + x / 2 : p && x == p - 1 ? 9 : 10);
	}
	return 11;
}

/* waterfall: the rows of hist; the clock colour from dim to full, or blue to red */
static uint32_t draw_waterfall(const struct vis_view *v, uint32_t rainbow, const uint8_t *rgb,
			       uint8_t *pix, uint8_t (*pal)[3])
{
	uint32_t i;

	for (i = 1; i < 16; i++) {
		if (rainbow)
			hue(pal[i], 1024 - (i - 1) * 1024 / 14, 256);
		else
			shade(pal[i], rgb, 16 + i * 240 / 15);
	}
	memcpy(pix, v->hist, 256);
	return 16;
}

/* pulse, sparks, ripples, scope: the glow 1..7 of hist as the clock colour's
 * brightness; rainbow: five hues outwards, three brightness steps each */
static uint32_t draw_glow(const struct vis_view *v, uint32_t rainbow, const uint8_t *rgb,
			   uint8_t *pix, uint8_t (*pal)[3])
{
	static const uint8_t tier_k[3] = { 80, 160, 255 };
	uint32_t i, g, hb;

	if (!rainbow) {
		for (i = 1; i < 8; i++)
			shade(pal[i], rgb, 32 + i * 224 / 7);
		memcpy(pix, v->hist, 256);
		return 8;
	}
	for (hb = 0; hb < 5; hb++)
		for (g = 0; g < 3; g++)
			hue(pal[1 + hb * 3 + g], hb * 320, tier_k[g]);
	for (i = 0; i < 256; i++) {
		g = v->hist[i];
		if (!g)
			continue;
		hb = v->dist[i] / 5U;
		pix[i] = (uint8_t)(1 + (hb > 4 ? 4 : hb) * 3 + (g >= 6 ? 2 : g >= 3 ? 1 : 0));
	}
	return 16;
}

/* wave: a point per column joined to the last by a line; nothing for silence */
static uint32_t draw_wave(const struct vis_view *v, uint32_t rainbow, const uint8_t *rgb,
			  uint8_t *pix, uint8_t (*pal)[3])
{
	uint32_t x, y, prev = 0, lo, hi, c, seg, any = 0;

	if (rainbow)
		rainbow_pal(pal);
	else {
		shade(pal[1], rgb, 256);
		shade(pal[2], rgb, 112);
	}
	for (x = 0; x < 16; x++)
		any |= v->wave[x] != 0;
	for (x = 0; any && x < 16; x++) {
		y = (uint32_t)(7 - ((v->wave[x] * 8) >> 7));
		c = rainbow ? 1 + x * RAINBOW / 16 : 1;
		seg = rainbow ? c : 2;
		if (x) {
			lo = prev < y ? prev : y;
			hi = prev < y ? y : prev;
			for (lo++; lo < hi; lo++)
				pix[lo * 16 + x] = (uint8_t)seg;
		}
		pix[y * 16 + x] = (uint8_t)c;
		prev = y;
	}
	return rainbow ? 1 + RAINBOW : 3;
}

/* sunburst: band k as a ray from the centre at k x 22.5 degrees clockwise from
 * straight up, up to 8 pixels long; clock colour from 25 % at the centre to full
 * at 8 pixels, or a hue per band; white peak dots */
static uint32_t draw_sunburst(const struct vis_view *v, uint32_t rainbow, const uint8_t *rgb,
			      uint8_t *pix, uint8_t (*pal)[3])
{
	uint32_t k, t, len, p, white = rainbow ? 1 + RAINBOW : 9;
	int32_t x, y;

	if (rainbow)
		rainbow_pal(pal);
	else
		for (t = 0; t < 8; t++)
			shade(pal[1 + t], rgb, 64 + t * 192 / 7);
	put_rgb(pal[white], C_WHITE);
	for (k = 0; k < VIS_BANDS; k++) {
		len = rows(v->lev[k], 16);		/* half pixels */
		p = rows(v->pk[k], 16);
		for (t = 1; t <= (p > len ? p : len); t++) {
			x = CENTRE_Q8 + (int32_t)t * vis_dir[k][0] / 2;
			y = CENTRE_Q8 + (int32_t)t * vis_dir[k][1] / 2;
			if (x < 0 || x >= 4096 || y < 0 || y >= 4096)
				break;
			if (t <= len)
				pix[(y >> 8) * 16 + (x >> 8)] =
					(uint8_t)(rainbow ? 1 + k * RAINBOW / VIS_BANDS : 1 + (t - 1) / 2);
			if (t == p)
				pix[(y >> 8) * 16 + (x >> 8)] = (uint8_t)white;
		}
	}
	return white + 1;
}

/* fire: the heat of hist; the clock colour in 8 steps, or black, red, orange,
 * yellow, white in 16 */
static uint32_t draw_fire(const struct vis_view *v, uint32_t rainbow, const uint8_t *rgb,
			  uint8_t *pix, uint8_t (*pal)[3])
{
	uint32_t i, t;

	if (!rainbow) {
		for (i = 1; i < 8; i++)
			shade(pal[i], rgb, 32 + i * 224 / 7);
		for (i = 0; i < 256; i++)
			pix[i] = (uint8_t)(v->hist[i] >> 5);
		return 8;
	}
	for (i = 1; i < 16; i++) {
		t = i * 17 * 3;			/* red, then green on top of it, then blue */
		put_rgb(pal[i], t > 255 ? 255 : t, t > 510 ? 255 : t > 255 ? t - 255 : 0,
			t > 510 ? t - 510 : 0);
	}
	for (i = 0; i < 256; i++)
		pix[i] = (uint8_t)(v->hist[i] >> 4);
	return 16;
}

/* equaliser: 8 bars 2 pixels wide (bands 2b and 2b + 1, the louder), 8 segments
 * on the odd rows (a dark row between); lit: green, yellow from the 6th, red at
 * the 8th (rainbow) or the clock colour in 4 steps; the peak cap white; unlit
 * segments dim grey */
static uint32_t draw_eq(const struct vis_view *v, uint32_t rainbow, const uint8_t *rgb,
			uint8_t *pix, uint8_t (*pal)[3])
{
	uint32_t b, g, h, p, c, white = rainbow ? 4 : 5;

	if (rainbow) {
		put_rgb(pal[1], 0, 255, 0);
		put_rgb(pal[2], 255, 200, 0);
		put_rgb(pal[3], 255, 0, 0);
	} else {
		for (g = 0; g < 4; g++)
			shade(pal[1 + g], rgb, 64 + g * 64);
	}
	put_rgb(pal[white], C_WHITE);
	put_rgb(pal[white + 1], 20, 20, 20);
	for (b = 0; b < 8; b++) {
		h = rows(v->lev[2 * b] > v->lev[2 * b + 1] ? v->lev[2 * b] : v->lev[2 * b + 1], 8);
		p = rows(v->pk[2 * b] > v->pk[2 * b + 1] ? v->pk[2 * b] : v->pk[2 * b + 1], 8);
		for (g = 0; g < 8; g++) {
			if (p && g == p - 1)
				c = white;
			else if (g >= h)
				c = white + 1;
			else
				c = rainbow ? (g < 5 ? 1 : g < 7 ? 2 : 3) : 1 + g / 2;
			pix[(15 - 2 * g) * 16 + 2 * b] = (uint8_t)c;
			pix[(15 - 2 * g) * 16 + 2 * b + 1] = (uint8_t)c;
		}
	}
	return white + 2;
}

NO_TABLES uint32_t vis_render(struct vis_view *v, uint32_t style, uint32_t rainbow, const uint8_t *rgb,
			      uint8_t *pix, uint8_t (*pal)[3])
{
	memset(pix, 0, 256);
	memset(pal, 0, VIS_MAXCOL * 3);
	if (style == VIS_MIRROR)
		return draw_bands(v, 1, rainbow, rgb, pix, pal);
	if (style == VIS_METER)
		return draw_meter(v, rainbow, rgb, pix, pal);
	if (style == VIS_WATERFALL)
		return draw_waterfall(v, rainbow, rgb, pix, pal);
	if (style == VIS_PULSE || style == VIS_SPARK || style == VIS_RIPPLE || style == VIS_SCOPE)
		return draw_glow(v, rainbow, rgb, pix, pal);
	if (style == VIS_SUNBURST)
		return draw_sunburst(v, rainbow, rgb, pix, pal);
	if (style == VIS_FIRE)
		return draw_fire(v, rainbow, rgb, pix, pal);
	if (style == VIS_EQ)
		return draw_eq(v, rainbow, rgb, pix, pal);
	if (style == VIS_WAVE)
		return draw_wave(v, rainbow, rgb, pix, pal);
	return draw_bands(v, 0, rainbow, rgb, pix, pal);
}

/* ---- the glue: a stream, the setting, the frames ----------------------------------------- */

#define LEAD_US   10000U		/* a frame shows about 10 ms after it is queued */
#define RESEND_MS 1000U			/* an unchanged picture again after this */

struct vis_mem {
	struct vis_an an;
	struct vis_view view;
	uint8_t pix[256];
	uint8_t pal[VIS_MAXCOL][3];
};

static struct vis_mem *vm;		/* heap, only while the visualiser runs */
static const struct audio_source *stream;	/* the A2DP sink's source while it plays */
static int tick_id;			/* timer id + 1, 0 = none (no .data) */
static uint32_t force, last_hash, last_ms;
static struct vis_stats vst;

/* drivers/audio.c push_stage: every block before the volume (main context) */
static void vis_tap(const struct audio_source *s, const int16_t *pcm, uint32_t frames,
		uint32_t channels, uint32_t ahead)
{
	if (vm && s == stream)
		vis_an_feed(&vm->an, pcm, frames, channels, uptime_us(), ahead);
}

static uint32_t frame_hash(const uint8_t *pix, const uint8_t (*pal)[3], uint32_t ncol)
{
	uint32_t h = 2166136261U ^ ncol, i;

	for (i = 0; i < 256; i++)
		h = (h ^ pix[i]) * 16777619U;
	for (i = 0; i < ncol * 3; i++)
		h = (h ^ pal[i / 3][i % 3]) * 16777619U;
	return h;
}

/* a stream plays, the music display is VIS and the volume is above 0 */
static uint32_t wanted(void)
{
	const struct settings *s = settings_get();

	return stream && s->music_anim == MUSIC_VIS && s->volume;
}

static void vis_tick(int id, void *arg)
{
	const struct settings *s = settings_get();
	struct vis_res r;
	struct caltime t;
	uint8_t rgb[3];
	uint32_t n, ncol, h, ms;

	(void)id;
	(void)arg;
	if (!vm)
		return;
	if (!wanted()) {
		vis_update();		/* changed without MUSICDISP (SETTINGS LOAD) */
		return;
	}
	n = vis_an_take(&vm->an, uptime_us() + LEAD_US, &r);
	vst.results += n;
	vis_view_step(&vm->view, n ? &r : 0, s->vis_style);
	if (!media_free()) {
		force = 1;		/* an overlay or another page shows: all again after it */
		return;
	}
	face_hour_rgb(rgb, clock_now(&t) ? &t : 0, s->hour_auto ? 0 : s->hour_rgb);
	ncol = vis_render(&vm->view, s->vis_style, s->vis_rainbow, rgb, vm->pix, vm->pal);
	h = frame_hash(vm->pix, (const uint8_t (*)[3])vm->pal, ncol);
	ms = uptime_ms();
	if (!force && h == last_hash && ms - last_ms < RESEND_MS) {
		vst.same++;
		return;
	}
	if (screen_tx_busy()) {
		vst.busy++;		/* other packets still go out: this frame is left out */
		return;
	}
	screen_send_frame(vm->pix, (const uint8_t (*)[3])vm->pal, ncol);
	vst.frames++;
	force = 0;
	last_hash = h;
	last_ms = ms;
}

static void stop(void)
{
	audio_set_tap(0);
	if (tick_id)
		timer_stop(tick_id - 1);
	tick_id = 0;
	mem_free(vm);
	vm = 0;
}

void vis_update(void)
{
	uint32_t want = wanted();

	if (want == (vm != 0))
		return;
	if (!want) {
		vst.dropped += vm->an.dropped;
		log_printf("vis: off: %lu frames, %lu results", UL(vst.frames), UL(vst.results));
		stop();
		ev_post(EV_FRAME, 0, uptime_ms());	/* the clock face at once */
		return;
	}
	vm = mem_alloc(sizeof(*vm));
	if (!vm) {
		vst.nomem++;
		log_printf("vis: no room (%lu bytes): the clock face shows", UL(sizeof(*vm)));
		return;
	}
	if (!vis_an_start(&vm->an, stream->rate)) {
		log_printf("vis: %lu Hz not supported: the clock face shows", UL(stream->rate));
		stop();
		return;
	}
	vis_view_reset(&vm->view);
	tick_id = timer_start(VIS_FRAME_US, VIS_FRAME_US, vis_tick, 0) + 1;
	if (!tick_id) {
		log_printf("vis: no free software timer: the clock face shows");
		stop();
		return;
	}
	audio_set_tap(vis_tap);
	force = 1;
	vst.run++;
	log_printf("vis: on: style %u, %lu Hz, %u frames a second, %lu bytes", settings_get()->vis_style,
		   UL(stream->rate), VIS_FPS, UL(sizeof(*vm)));
}

void vis_stream(const struct audio_source *s)
{
	if (vm && s)
		vis_stream(0);		/* a new stream without the end of the last: from the start */
	stream = s;
	vis_update();
}

uint32_t vis_draws(void)
{
	return vm != 0;
}

void vis_get_stats(struct vis_stats *s)
{
	*s = vst;
	s->dropped += vm ? vm->an.dropped : 0;
}
