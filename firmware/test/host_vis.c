/*
 * host_vis.c: the music visualiser of plan 21 (app/vis.c) on the host.
 *
 *   tables      the decimation filter and the band filters against their design
 *   bands       a sine at each band's centre lands in that band (44.1 and 48 kHz),
 *               a sweep from 60 Hz to 5 kHz walks across all 16 in order
 *   scale       levels in dB below the gain's floor (10 dB = 71 levels), the full
 *               scale calibration, silence and +-3 LSB noise give an empty picture
 *   gain        loud and quiet music fill the display alike; the gain follows a
 *               drop slowly (4 dB a second)
 *   meter       left and right apart (panned left, right, centre)
 *   timing      results wait for their play time
 *   styles      each style and colour mode inside the frame and the palette, the
 *               clock colour shaded, the rainbow, the shapes
 *   glue        nothing runs without a stream or without VIS; 20 frames a second
 *               at most, unchanged pictures once a second, nothing while an overlay
 *               shows or the link is busy, the switch between VIS and the clock
 *               face when a stream starts and stops or the setting changes
 *   cost        host time of the analysis and of a frame
 *
 * With a directory as argument it also writes preview strips (8 frames side by
 * side, every LED 12 x 12 pixels with a gap) as PPM files: tools/faces-preview.py
 * makes PNG files of them. Exit code 0 when everything passes.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app.h"
#include "drivers.h"
#include "audio.h"
#include "vis.h"

static int failures, checks, verbose;

#define CHECK(cond, ...) do {						\
	checks++;							\
	if (!(cond)) {							\
		failures++;						\
		printf("FAIL %s:%d: ", __FILE__, __LINE__);		\
		printf(__VA_ARGS__);					\
		printf("\n");						\
	}								\
} while (0)

/* ---- fakes of the firmware around vis.c ----------------------------------------------- */

static uint64_t now_us;
static struct swt_set timers;
static struct settings cur;
static uint32_t time_known = 1, page_free = 1, link_busy;
static audio_tap_fn tap_fn;
static uint32_t tap_sets, allocs, live, frame_posts;
static uint32_t sent, sent_len, sent_ncol, sent_bad;
static uint64_t sent_at, min_gap = ~0ULL;
static uint8_t sent_pix[256], sent_pal[VIS_MAXCOL][3];
static char last_log[256];

uint64_t uptime_us(void) { return now_us; }
uint32_t uptime_ms(void) { return (uint32_t)(now_us / 1000U); }
uint32_t crit_enter(void) { return 0; }
void crit_exit(uint32_t saved) { (void)saved; }

int timer_start(uint32_t delay_us, uint32_t period_us, swt_cb cb, void *arg)
{
	return swt_start(&timers, now_us, delay_us, period_us, cb, arg);
}

void timer_stop(int id) { swt_stop(&timers, id); }
const struct settings *settings_get(void) { return &cur; }
uint32_t media_free(void) { return page_free; }
uint32_t screen_tx_busy(void) { return link_busy; }

uint32_t clock_now(struct caltime *t)
{
	static const struct caltime at = { 2026, 11, 15, 18, 30, 0, 0 };

	*t = at;
	return time_known;
}

void audio_set_tap(audio_tap_fn fn)
{
	tap_fn = fn;
	tap_sets++;
}

void *mem_alloc(uint32_t n)
{
	allocs++;
	live++;
	return malloc(n);
}

void mem_free(void *p)
{
	if (p)
		live--;
	free(p);
}

int ev_post(uint16_t type, uint16_t aux, uint32_t arg)
{
	(void)aux;
	(void)arg;
	frame_posts += type == EV_FRAME;
	return 0;
}

void log_printf(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(last_log, sizeof(last_log), fmt, ap);
	va_end(ap);
	if (verbose)
		printf("  log: %s\n", last_log);
}

/* screen.c's frame length for ncol colours */
static uint32_t frame_len(uint32_t ncol)
{
	uint32_t bpp = 0;

	while ((1U << bpp) < ncol)
		bpp++;
	return 7 + 3 * ncol + (256 * bpp + 7) / 8;
}

uint32_t screen_send_frame(const uint8_t *pix, const uint8_t (*pal)[3], uint32_t ncol)
{
	uint32_t i;

	if (sent && now_us - sent_at < min_gap)
		min_gap = now_us - sent_at;
	sent++;
	sent_at = now_us;
	sent_ncol = ncol;
	sent_len = frame_len(ncol);
	for (i = 0; i < 256; i++)
		sent_bad += pix[i] >= ncol;
	sent_bad += ncol < 1 || ncol > VIS_MAXCOL;
	memcpy(sent_pix, pix, 256);
	memcpy(sent_pal, pal, ncol * 3);
	return sent_len;
}

/* ---- test signals --------------------------------------------------------------------------- */

enum { SIG_SILENCE, SIG_SINE, SIG_SWEEP, SIG_MUSIC, SIG_PAN, SIG_NOISE, SIG_QUAD, SIG_STEADY };

struct gen {
	uint32_t kind, rate, n;
	double f, f1, secs, amp;	/* sine and sweep: Hz, end Hz, length; amp: peak, 0..1 */
	double pl, pr;			/* sine: left and right gain */
	double kick_ph, ph[6], hp;
	uint32_t rng;
};

static double rnd(struct gen *g)
{
	g->rng = g->rng * 1664525U + 1013904223U;
	return (double)(g->rng >> 8) / 8388608.0 - 1.0;
}

static void gen_init(struct gen *g, uint32_t kind, uint32_t rate, double f, double amp)
{
	memset(g, 0, sizeof(*g));
	g->kind = kind;
	g->rate = rate;
	g->f = f;
	g->amp = amp;
	g->pl = g->pr = 1.0;
	g->rng = 12345;
}

/* a bass drum every 0.5 s (55 Hz falling from 110, 120 ms), an A major chord with
 * two harmonics, hi-hat noise on the off beats; peak about amp */
static double music(struct gen *g, double t)
{
	static const double chord[3] = { 220.0, 277.18, 329.63 };
	double tb = fmod(t, 0.5), th = fmod(t + 0.25, 0.5), y = 0, f, n;
	uint32_t i;

	f = 55.0 + 55.0 * exp(-tb / 0.03);
	g->kick_ph += 2 * M_PI * f / g->rate;
	y += 0.55 * exp(-tb / 0.12) * sin(g->kick_ph);
	for (i = 0; i < 3; i++) {
		g->ph[i] += 2 * M_PI * chord[i] / g->rate;
		y += 0.09 * (sin(g->ph[i]) + 0.4 * sin(2 * g->ph[i]) + 0.2 * sin(3 * g->ph[i]));
	}
	n = rnd(g);
	y += 0.25 * exp(-th / 0.03) * (n - g->hp);	/* a first difference: the highs */
	g->hp = n;
	return y * g->amp;
}

static void gen_next(struct gen *g, int16_t *lr)
{
	double t = (double)g->n / g->rate, y = 0, l, r, p;

	g->n++;
	switch (g->kind) {
	case SIG_SINE:
		y = g->amp * sin(2 * M_PI * g->f * t);
		break;
	case SIG_SWEEP:
		/* log sweep f .. f1 in secs, then held */
		if (t > g->secs)
			t = g->secs;
		g->kick_ph = 2 * M_PI * g->f * g->secs / log(g->f1 / g->f) * (pow(g->f1 / g->f, t / g->secs) - 1);
		if ((double)g->n / g->rate > g->secs)
			g->kick_ph = 2 * M_PI * g->f1 * ((double)g->n / g->rate);
		y = g->amp * sin(g->kick_ph);
		break;
	case SIG_MUSIC:
	case SIG_PAN:
		y = music(g, t);
		break;
	case SIG_NOISE:
		y = (double)((int32_t)(rnd(g) * 3.5)) / 32767.0;	/* +-3 LSB */
		break;
	case SIG_QUAD:
		/* left a sine, right the same 90 degrees later: a circle on the scope */
		y = g->amp * sin(2 * M_PI * g->f * t);
		g->pr = 0;
		break;
	case SIG_STEADY:
		/* a held bass note and the chord, no beat */
		y = g->amp * (0.5 * sin(2 * M_PI * 82.4 * t) + 0.2 * sin(2 * M_PI * 220.0 * t) +
			      0.2 * sin(2 * M_PI * 277.18 * t));
		break;
	default:
		break;
	}
	l = y * g->pl;
	r = y * g->pr;
	if (g->kind == SIG_PAN) {
		/* left to right over secs */
		p = t / g->secs;
		p = p > 1 ? 1 : p;
		l = y * cos(p * M_PI / 2);
		r = y * sin(p * M_PI / 2);
	}
	if (g->kind == SIG_QUAD)
		r = g->amp * cos(2 * M_PI * g->f * t);
	l = l * 32767.0;
	r = r * 32767.0;
	lr[0] = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : lrint(l));
	lr[1] = (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : lrint(r));
}

static void gen_block(struct gen *g, int16_t *pcm, uint32_t frames)
{
	uint32_t i;

	for (i = 0; i < frames; i++)
		gen_next(g, pcm + 2 * i);
}

/* feed secs of g in blocks of 128 frames (the clock follows them, nothing queued
 * ahead); every result goes to cb */
static void an_run(struct vis_an *a, struct gen *g, double secs,
		   void (*cb)(const struct vis_res *r, double t, void *ctx), void *ctx)
{
	int16_t pcm[2 * AUDIO_BLOCK_FRAMES];
	struct vis_res r;
	uint32_t blocks = (uint32_t)(secs * g->rate / AUDIO_BLOCK_FRAMES), b;
	uint64_t t0 = now_us;

	for (b = 0; b < blocks; b++) {
		gen_block(g, pcm, AUDIO_BLOCK_FRAMES);
		now_us = t0 + (uint64_t)(b * AUDIO_BLOCK_FRAMES) * 1000000U / g->rate;
		vis_an_feed(a, pcm, AUDIO_BLOCK_FRAMES, 2, now_us, 0);
		while (vis_an_take(a, ~0ULL, &r))
			if (cb)
				cb(&r, (double)g->n / g->rate, ctx);
	}
}

static uint32_t argmax(const uint8_t *b)
{
	uint32_t k, m = 0;

	for (k = 1; k < VIS_BANDS; k++)
		if (b[k] > b[m])
			m = k;
	return m;
}

static double centre(uint32_t k)
{
	return 60.0 * pow(5000.0 / 60.0, (k + 0.5) / 16.0);
}

/* ---- tables ----------------------------------------------------------------------------- */

/* the decimation filter's gain (0 dB = 1) at f for rate */
static double fir_gain(double f, double rate)
{
	double re = 0, im = 0, h;
	uint32_t i;

	for (i = 0; i < VIS_FIR_N; i++) {
		h = vis_fir[i < VIS_FIR_N / 2 ? i : VIS_FIR_N - 1 - i] / 32768.0;
		re += h * cos(2 * M_PI * f / rate * i);
		im -= h * sin(2 * M_PI * f / rate * i);
	}
	return sqrt(re * re + im * im);
}

static void test_tables(void)
{
	double r = pow(5000.0 / 60.0, 1.0 / 16.0), q = 1.0 / (sqrt(r) - 1.0 / sqrt(r)), fs, g, d, worst = 0;
	double want[3];
	int32_t sum = 0;
	uint32_t i, k, ri, bad = 0;

	CHECK(fabs(q - 3.606) < 0.001, "band filter Q %.4f (the -3 dB points of neighbours meet)", q);
	CHECK(fabs(centre(0) - 69.0) < 0.5 && fabs(centre(15) - 4355.0) < 1.0,
	      "band centres 69 Hz .. 4355 Hz (%.1f, %.1f)", centre(0), centre(15));
	/* the band filters against their design in double precision */
	for (ri = 0; ri < 2; ri++)
		for (k = 0; k < VIS_BANDS; k++) {
			fs = (ri ? 48000.0 : 44100.0) / (k < VIS_LOW ? 16.0 : 4.0);
			g = tan(M_PI * centre(k) / fs);
			want[0] = 1.0 / (1.0 + g * (g + 1.0 / q));
			want[1] = g * want[0];
			want[2] = g * want[1];
			for (i = 0; i < 3; i++) {
				d = fabs(vis_svf[ri][k][i] - want[i] * 1073741824.0);
				if (d > worst)
					worst = d;
				bad += d > 1.0;
			}
		}
	CHECK(!bad, "band filter coefficients: %u differ from the design by more than 1 (worst %.2f)", bad, worst);
	/* the decimation filter: unity at 0 Hz, the response of the comment */
	for (i = 0; i < VIS_FIR_N / 2; i++)
		sum += 2 * vis_fir[i];
	CHECK(sum == 32768, "decimation filter taps sum to %d (32768)", sum);
	CHECK(fabs(20 * log10(fir_gain(4000, 44100))) < 0.7 && fabs(20 * log10(fir_gain(5000, 44100)) + 6.0) < 0.5 &&
	      20 * log10(fir_gain(6000, 44100)) < -23.0 && 20 * log10(fir_gain(6500, 44100)) < -46.0,
	      "decimation filter: %.1f dB at 4 kHz, %.1f at 5, %.1f at 6, %.1f at 6.5",
	      20 * log10(fir_gain(4000, 44100)), 20 * log10(fir_gain(5000, 44100)),
	      20 * log10(fir_gain(6000, 44100)), 20 * log10(fir_gain(6500, 44100)));
	for (d = 6500, g = -1000; d < 22050; d += 25)
		if (20 * log10(fir_gain(d, 44100)) > g)
			g = 20 * log10(fir_gain(d, 44100));
	CHECK(g < -46.0, "decimation filter: at most %.1f dB from 6.5 kHz up", g);
	printf("ok   tables: band filters within %.2f of the design (Q30), the low pass unity at 0 Hz, "
	       "-6 dB at 5 kHz, at most %.1f dB from 6.5 kHz\n", worst, g);
}

/* ---- bands ------------------------------------------------------------------------------ */

struct band_acc {
	double from;			/* results from this time on count */
	uint32_t n, hits, want;
	uint32_t worst_next;		/* the lowest margin to the next best band */
	uint32_t sum_level;
};

static void band_cb(const struct vis_res *r, double t, void *ctx)
{
	struct band_acc *b = ctx;
	uint32_t k, m = argmax(r->band), next = 0;

	if (t < b->from)
		return;
	b->n++;
	b->hits += m == b->want;
	for (k = 0; k < VIS_BANDS; k++)
		if (k != m && r->band[k] > next)
			next = r->band[k];
	if (r->band[m] - next < b->worst_next)
		b->worst_next = r->band[m] - next;
	b->sum_level += r->band[b->want];
}

static void test_bands(void)
{
	static const uint32_t rates[2] = { 44100, 48000 };
	struct vis_an a;
	struct gen g;
	struct band_acc b;
	uint32_t ri, k, ok;

	for (ri = 0; ri < 2; ri++) {
		ok = 0;
		for (k = 0; k < VIS_BANDS; k++) {
			CHECK(vis_an_start(&a, rates[ri]), "start at %u Hz", rates[ri]);
			gen_init(&g, SIG_SINE, rates[ri], centre(k), 0.1);	/* -20 dBFS */
			memset(&b, 0, sizeof(b));
			b.from = 0.5;
			b.want = k;
			b.worst_next = 255;
			an_run(&a, &g, 1.5, band_cb, &b);
			if (verbose)
				printf("  %u Hz band %2u (%6.0f Hz): %u/%u hits, margin %u\n", rates[ri], k,
				       centre(k), b.hits, b.n, b.worst_next);
			CHECK(b.n >= 38 && b.hits == b.n, "%u Hz: a %.0f Hz sine in band %u (%u of %u results)",
			      rates[ri], centre(k), k, b.hits, b.n);
			/* the neighbours are -3 dB at the edge, so a centre tone stands out: 6 dB
			 * or more over the next band (6 / 36 x 256 = 43 levels) */
			CHECK(b.worst_next >= 40, "%u Hz band %u: the next band %u levels lower (at least 40)",
			      rates[ri], k, b.worst_next);
			ok += b.hits == b.n;
		}
		printf("ok   bands at %u Hz: a sine at each of the 16 centres lands in its band\n", rates[ri]);
		(void)ok;
	}
	/* rates without tables: refused */
	CHECK(!vis_an_start(&a, 22050) && !vis_an_start(&a, 32000), "22,050 and 32,000 Hz refused");
}

struct sweep_acc {
	uint32_t last, back, seen;
	double first_at[VIS_BANDS];
};

static void sweep_cb(const struct vis_res *r, double t, void *ctx)
{
	struct sweep_acc *s = ctx;
	uint32_t m = argmax(r->band);

	if (r->band[m] < 64)
		return;
	if (m < s->last)
		s->back++;
	if (!(s->seen >> m & 1))
		s->first_at[m] = t;
	s->seen |= 1U << m;
	s->last = m;
}

static void test_sweep(void)
{
	struct vis_an a;
	struct gen g;
	struct sweep_acc s;
	uint32_t k, order = 1;

	vis_an_start(&a, 44100);
	gen_init(&g, SIG_SWEEP, 44100, 50.0, 0.25);
	g.f1 = 6000.0;
	g.secs = 8.0;
	memset(&s, 0, sizeof(s));
	an_run(&a, &g, 8.0, sweep_cb, &s);
	for (k = 1; k < VIS_BANDS; k++)
		order &= s.first_at[k] > s.first_at[k - 1];
	if (verbose)
		for (k = 0; k < VIS_BANDS; k++)
			printf("  sweep: band %2u first at %.2f s\n", k, s.first_at[k]);
	CHECK(s.seen == 0xFFFF && order && s.back == 0,
	      "a sweep 50 Hz .. 6 kHz walks across the bands: seen %04x, in order %u, steps back %u",
	      s.seen, order, s.back);
	printf("ok   sweep: every band in order, never back (band 0 at %.2f s, band 15 at %.2f s)\n",
	       s.first_at[0], s.first_at[15]);
}

/* ---- scale, silence, noise --------------------------------------------------------------- */

struct last_acc {
	struct vis_res r;
	uint32_t max_band, max_lv, max_wave;
};

static void last_cb(const struct vis_res *r, double t, void *ctx)
{
	struct last_acc *l = ctx;
	uint32_t k;

	(void)t;
	l->r = *r;
	for (k = 0; k < VIS_BANDS; k++)
		if (r->band[k] > l->max_band)
			l->max_band = r->band[k];
	for (k = 0; k < 2; k++)
		if (r->lv[k] > l->max_lv)
			l->max_lv = r->lv[k];
	for (k = 0; k < 16; k++)
		if ((uint32_t)abs(r->wave[k]) > l->max_wave)
			l->max_wave = (uint32_t)abs(r->wave[k]);
}

static uint32_t level_at(uint32_t k, double dbfs)
{
	struct vis_an a;
	struct gen g;
	struct last_acc l;

	vis_an_start(&a, 44100);
	gen_init(&g, SIG_SINE, 44100, centre(k), pow(10.0, dbfs / 20.0));
	memset(&l, 0, sizeof(l));
	an_run(&a, &g, 1.0, last_cb, &l);
	return l.r.band[k];
}

static void test_scale(void)
{
	struct vis_an a;
	struct gen g;
	struct last_acc l;
	struct vis_view v;
	uint8_t pix[256], pal[VIS_MAXCOL][3], rgb[3] = { 0, 160, 255 };
	uint32_t k, s, lit, l45, l55, l65, worst45 = 0, worst_step = 0, d;
	int32_t e;

	/* below the gain's floor (45 dB under full scale) the display shows 36 dB:
	 * 256 levels, 71 for 10 dB; a sine at the floor itself at 33 / 36 of it (234),
	 * the full scale calibration (FS_U) within 1 dB (7 levels; the top band is
	 * 1.7 dB down in the decimation filter) */
	for (k = 0; k < VIS_BANDS; k++) {
		l45 = level_at(k, -45.0);
		l55 = level_at(k, -55.0);
		l65 = level_at(k, -65.0);
		e = (int32_t)l45 - 234;
		if ((uint32_t)abs(e) > worst45)
			worst45 = (uint32_t)abs(e);
		d = (uint32_t)abs((int32_t)(l45 - l55) - 71) > (uint32_t)abs((int32_t)(l55 - l65) - 71) ?
		    (uint32_t)abs((int32_t)(l45 - l55) - 71) : (uint32_t)abs((int32_t)(l55 - l65) - 71);
		if (d > worst_step)
			worst_step = d;
		if (verbose)
			printf("  band %2u: -45 dBFS %u, -55 %u, -65 %u\n", k, l45, l55, l65);
		CHECK(abs(e) <= (k == 15 ? 16 : 8), "band %u: a sine at -45 dBFS shows %u (234 expected)", k, l45);
		CHECK(d <= 3, "band %u: 10 dB steps %u, %u levels (71 expected)", k, l45 - l55, l55 - l65);
	}
	printf("ok   scale: a sine at the gain's floor within %u levels of 234 (1 dB = 7), 10 dB steps "
	       "within %u of 71\n", worst45, worst_step);

	/* silence and +-3 LSB noise: nothing, in every style */
	for (s = 0; s < 2; s++) {
		vis_an_start(&a, 44100);
		gen_init(&g, s ? SIG_NOISE : SIG_SILENCE, 44100, 0, 0);
		memset(&l, 0, sizeof(l));
		an_run(&a, &g, 5.0, last_cb, &l);
		CHECK(!l.max_band && !l.max_lv && !l.max_wave,
		      "%s: band %u, meter %u, wave %u (all 0 expected)", s ? "noise +-3 LSB" : "silence",
		      l.max_band, l.max_lv, l.max_wave);
		for (k = 0; k < VIS_STYLES; k++) {
			vis_view_reset(&v);
			for (d = 0; d < 20; d++)
				vis_view_step(&v, &l.r, k);
			vis_render(&v, k, d & 1, rgb, pix, pal);
			for (lit = 0, e = 0; e < 256; e++)
				lit += pix[e] != 0;
			/* the meter shows its dim track: no level, no peak */
			if (k == VIS_METER)
				CHECK(lit == 128 && pix[2 * 16] == 10 && pix[10 * 16 + 15] == 10,
				      "%s: the meter shows only its track", s ? "noise" : "silence");
			else if (k == VIS_EQ)
				CHECK(lit == 128 && pix[15 * 16] == 6 && pix[1 * 16 + 15] == 6 && !pix[14 * 16],
				      "%s: the equaliser shows only its dim segments", s ? "noise" : "silence");
			else
				CHECK(!lit, "%s: style %u shows %u pixels (none expected)", s ? "noise" : "silence",
				      k, lit);
		}
	}
	printf("ok   silence and +-3 LSB noise: no band, no level, no wave, empty pictures\n");
}

/* ---- the automatic gain --------------------------------------------------------------------- */

struct gain_acc {
	double from;
	uint32_t n, sum_top, max_top;	/* the loudest band per result: sum, largest */
	double recover;			/* first time the loudest band is back at 200 */
};

static void gain_cb(const struct vis_res *r, double t, void *ctx)
{
	struct gain_acc *a = ctx;
	uint32_t m = r->band[argmax(r->band)];

	if (t >= a->from) {
		a->n++;
		a->sum_top += m;
		if (m > a->max_top)
			a->max_top = m;
		if (!a->recover && m >= 200)
			a->recover = t;
	}
}

static void test_gain(void)
{
	struct vis_an a;
	struct gen g;
	struct gain_acc loud, quiet, drop;

	vis_an_start(&a, 44100);
	gen_init(&g, SIG_MUSIC, 44100, 0, 0.5);		/* about -6 dBFS peak */
	memset(&loud, 0, sizeof(loud));
	loud.from = 3.0;
	an_run(&a, &g, 6.0, gain_cb, &loud);
	vis_an_start(&a, 44100);
	gen_init(&g, SIG_MUSIC, 44100, 0, 0.5 * 0.063);	/* 24 dB quieter */
	memset(&quiet, 0, sizeof(quiet));
	quiet.from = 3.0;
	an_run(&a, &g, 6.0, gain_cb, &quiet);
	/* the beat comes and goes: the loudest band reaches the top on the beat (at
	 * least 15 rows) and is about 12 rows on average */
	CHECK(loud.n && quiet.n && abs((int)(loud.sum_top / loud.n) - (int)(quiet.sum_top / quiet.n)) <= 8 &&
	      loud.sum_top / loud.n >= 160 && loud.max_top >= 240 && quiet.max_top >= 240,
	      "loud and 24 dB quieter music fill the display alike: loudest band %u and %u on average, "
	      "%u and %u at most", loud.sum_top / loud.n, quiet.sum_top / quiet.n, loud.max_top, quiet.max_top);
	/* loud, then 24 dB quieter: back to full in about 24 / 4 = 6 s, not at once */
	vis_an_start(&a, 44100);
	gen_init(&g, SIG_MUSIC, 44100, 0, 0.5);
	an_run(&a, &g, 4.0, 0, 0);
	g.amp = 0.5 * 0.063;
	memset(&drop, 0, sizeof(drop));
	drop.from = 4.0;
	an_run(&a, &g, 10.0, gain_cb, &drop);
	CHECK(drop.recover >= 4.0 + 3.0 && drop.recover <= 4.0 + 7.0,
	      "24 dB drop: the display is full again after %.2f s (3 to 7 s expected)", drop.recover - 4.0);
	printf("ok   gain: loud and quiet music show %u and %u (loudest band), a 24 dB drop is full again "
	       "after %.1f s\n", loud.sum_top / loud.n, quiet.sum_top / quiet.n, drop.recover - 4.0);
}

/* ---- the meter --------------------------------------------------------------------------- */

static void test_meter(void)
{
	static const double pans[3][2] = { { 1.0, 0.1 }, { 0.1, 1.0 }, { 0.7, 0.7 } };
	static const char *const names[3] = { "left", "right", "centre" };
	struct vis_an a;
	struct gen g;
	struct last_acc l;
	uint32_t p;

	for (p = 0; p < 3; p++) {
		vis_an_start(&a, 44100);
		gen_init(&g, SIG_SINE, 44100, 440.0, 0.3);
		g.pl = pans[p][0];
		g.pr = pans[p][1];
		memset(&l, 0, sizeof(l));
		an_run(&a, &g, 2.0, last_cb, &l);
		if (p == 0)
			CHECK(l.r.lv[0] >= 230 && l.r.lv[1] + 150 <= l.r.lv[0],
			      "panned left (R 20 dB down): L %u, R %u", l.r.lv[0], l.r.lv[1]);
		else if (p == 1)
			CHECK(l.r.lv[1] >= 230 && l.r.lv[0] + 150 <= l.r.lv[1],
			      "panned right: L %u, R %u", l.r.lv[0], l.r.lv[1]);
		else
			CHECK(l.r.lv[0] == l.r.lv[1] && l.r.lv[0] >= 230, "centre: L %u, R %u", l.r.lv[0],
			      l.r.lv[1]);
		if (verbose)
			printf("  meter %s: L %u R %u\n", names[p], l.r.lv[0], l.r.lv[1]);
	}
	printf("ok   meter: left and right apart (20 dB = 170 levels), equal in the centre\n");
}

/* ---- results wait for their play time ------------------------------------------------------- */

static void test_timing(void)
{
	struct vis_an a;
	struct vis_res r;
	int16_t pcm[2 * AUDIO_BLOCK_FRAMES];
	struct gen g;
	uint32_t b;
	uint64_t due0;

	vis_an_start(&a, 44100);
	gen_init(&g, SIG_SINE, 44100, 1000, 0.1);
	now_us = 1000000;
	/* blocks with 16 blocks queued ahead: the hop (276 x 4 = 1104 frames) ends in
	 * the 9th block: due when the ring has played to it */
	for (b = 0; b < 9; b++) {
		gen_block(&g, pcm, AUDIO_BLOCK_FRAMES);
		vis_an_feed(&a, pcm, AUDIO_BLOCK_FRAMES, 2, now_us, 16 * AUDIO_BLOCK_FRAMES);
	}
	CHECK(a.nres == 1, "one result after 1,152 frames (%u)", a.nres);
	due0 = a.res[0].due_us;
	/* frame 1104 of the hop is frame 80 of the 9th block: 2048 + 80 frames after now */
	CHECK(due0 == now_us + (uint64_t)(2048 + 80) * 1000000U / 44100U ||
	      due0 + 1 == now_us + (uint64_t)(2048 + 80) * 1000000U / 44100U,
	      "due %llu us after the feed (%llu expected)", (unsigned long long)(due0 - now_us),
	      (unsigned long long)((2048 + 80) * 1000000ULL / 44100U));
	CHECK(!vis_an_take(&a, due0 - 1, &r) && a.nres == 1, "not taken before its time");
	CHECK(vis_an_take(&a, due0, &r) == 1 && a.nres == 0 && r.due_us == due0, "taken at its time");
	/* a full queue drops the oldest */
	for (b = 0; b < 9 * (VIS_RES_N + 2); b++) {
		gen_block(&g, pcm, AUDIO_BLOCK_FRAMES);
		vis_an_feed(&a, pcm, AUDIO_BLOCK_FRAMES, 2, now_us, 0);
	}
	CHECK(a.nres == VIS_RES_N && a.dropped >= 1, "a full queue keeps %u, dropped %u", a.nres, a.dropped);
	/* merged: the largest bands */
	CHECK(vis_an_take(&a, ~0ULL, &r) == VIS_RES_N && r.band[argmax(r.band)] > 0, "all taken, merged");
	printf("ok   timing: a result waits for its play time (ring ahead and the frame in its block), "
	       "a full queue drops the oldest\n");
}

/* ---- the styles ----------------------------------------------------------------------------- */

struct pic {
	uint8_t g0[16];
	uint8_t pix[256];
	uint8_t g1[16];
	uint8_t pal[VIS_MAXCOL][3];
	uint8_t g2[16];
};

static uint32_t guards_ok(const struct pic *p)
{
	uint32_t i;

	for (i = 0; i < 16; i++)
		if (p->g0[i] != 0xA5 || p->g1[i] != 0xA5 || p->g2[i] != 0xA5)
			return 0;
	return 1;
}

/* a non black colour of the clock mode is the hour colour shaded (each channel
 * the same fraction, within rounding), white or red; the meter adds its dim grey */
static uint32_t clock_colour_ok(const uint8_t *c, const uint8_t *rgb, uint32_t style)
{
	uint32_t i, k;

	if (!c[0] && !c[1] && !c[2])
		return 1;
	if ((c[0] == 255 && c[1] == 255 && c[2] == 255) || (style == VIS_METER && c[0] == 255 && !c[1] && !c[2]) ||
	    ((style == VIS_METER || style == VIS_EQ) && c[0] == 20 && c[1] == 20 && c[2] == 20))
		return 1;
	for (k = 1; k <= 256; k++) {
		for (i = 0; i < 3 && c[i] == rgb[i] * k / 256; i++)
			;
		if (i == 3)
			return 1;
	}
	return 0;
}

static void test_styles(void)
{
	static const uint8_t rgbs[2][3] = { { 0, 160, 255 }, { 255, 64, 0 } };
	struct vis_view v;
	struct vis_res r;
	struct pic p;
	uint32_t st, rb, ci, i, k, n, used, bad, lit, distinct, x, y, rad0, rad1;
	uint8_t seen[VIS_MAXCOL];

	srand(7);
	for (st = 0; st < VIS_STYLES; st++)
		for (rb = 0; rb < 2; rb++)
			for (ci = 0; ci < 2; ci++) {
				bad = 0;
				vis_view_reset(&v);
				for (i = 0; i < 200; i++) {
					for (k = 0; k < VIS_BANDS; k++)
						r.band[k] = (uint8_t)(i % 7 == 0 ? 0 : rand() % 256);
					r.lv[0] = (uint8_t)(rand() % 256);
					r.lv[1] = (uint8_t)(rand() % 256);
					for (k = 0; k < 16; k++)
						r.wave[k] = (int8_t)(rand() % 255 - 127);
					for (k = 0; k < VIS_SCOPE_N; k++) {
						r.sx[k] = (int8_t)(rand() % 255 - 127);
						r.sy[k] = (int8_t)(rand() % 255 - 127);
					}
					r.beat = (uint8_t)(i % 9 == 0 ? 1 + rand() % 255 : 0);
					vis_view_step(&v, i % 5 == 4 ? 0 : &r, st);
					memset(&p, 0xA5, sizeof(p));
					n = vis_render(&v, st, rb, rgbs[ci], p.pix, p.pal);
					bad += !guards_ok(&p) || n < 2 || n > VIS_MAXCOL;
					memset(seen, 0, sizeof(seen));
					for (k = 0; k < 256; k++) {
						bad += p.pix[k] >= n;
						if (p.pix[k] < n)
							seen[p.pix[k]] = 1;
					}
					bad += p.pal[0][0] || p.pal[0][1] || p.pal[0][2];
					for (k = 1; k < n && !rb; k++)
						bad += seen[k] && !clock_colour_ok(p.pal[k], rgbs[ci], st);
				}
				CHECK(!bad, "style %u %s colour %u: %u faults (guards, palette size, indices, "
				      "colours)", st, rb ? "rainbow" : "clock", ci, bad);
			}
	printf("ok   styles: 200 random frames each, both colour modes and two hour colours: inside "
	       "the frame and the palette, clock colours shaded\n");

	/* the shapes: bars as tall as their level, peaks above; mirror symmetric */
	vis_view_reset(&v);
	for (k = 0; k < VIS_BANDS; k++)
		r.band[k] = (uint8_t)(k * 16);
	r.lv[0] = 255;
	r.lv[1] = 128;
	vis_view_step(&v, &r, VIS_BARS);
	n = vis_render(&v, VIS_BARS, 0, rgbs[0], p.pix, p.pal);
	for (bad = 0, k = 0; k < VIS_BANDS; k++)
		for (y = 0; y < 16; y++)
			bad += (p.pix[y * 16 + k] != 0) != (16 - y <= k);	/* k rows high: k * 16 levels */
	CHECK(!bad && n == 10, "bars: column k is k rows high, peak at its top (%u wrong, %u colours)", bad, n);
	CHECK(p.pix[15 * 16 + 15] == 1 && p.pix[4 * 16 + 15] == 6 && p.pix[2 * 16 + 15] == 7 &&
	      p.pix[1 * 16 + 15] == 9, "bars: dim at the bottom (1), brighter up (6, 7), the peak white (9)");
	n = vis_render(&v, VIS_BARS, 1, rgbs[0], p.pix, p.pal);
	for (distinct = 0, k = 1; k < VIS_BANDS; k++)
		distinct += p.pix[15 * 16 + k] != p.pix[15 * 16 + k - 1];
	CHECK(n == 16 && distinct >= 12, "bars rainbow: 16 colours, %u hue changes along the bottom row", distinct);
	vis_view_step(&v, &r, VIS_MIRROR);
	n = vis_render(&v, VIS_MIRROR, 0, rgbs[0], p.pix, p.pal);
	for (bad = 0, k = 0; k < 128; k++)
		bad += p.pix[(7 - k / 16) * 16 + k % 16] != p.pix[(8 + k / 16) * 16 + k % 16];
	CHECK(!bad && p.pix[7 * 16 + 15] == 1 && p.pix[8 * 16 + 15] == 1, "mirror: up and down alike, "
	      "brightest in the middle (%u differ)", bad);
	/* meter: L full, R half */
	vis_view_step(&v, &r, VIS_METER);
	vis_render(&v, VIS_METER, 1, rgbs[0], p.pix, p.pal);
	for (lit = 0, x = 0; x < 16; x++)
		lit += p.pix[3 * 16 + x] != 10;
	for (y = 0, x = 0; x < 16; x++)
		y += p.pix[11 * 16 + x] != 10;
	CHECK(lit == 16 && y == 8 && p.pix[3 * 16] == 1 && p.pix[3 * 16 + 15] == 8,
	      "meter: left 16 columns, right 8 (%u, %u), green at 0, red at 15", lit, y);
	CHECK(p.pal[1][1] == 255 && !p.pal[1][0] && p.pal[8][0] == 255 && !p.pal[8][1], "meter: green to red");
	/* waterfall: the rows move down */
	vis_view_reset(&v);
	vis_view_step(&v, &r, VIS_WATERFALL);
	memset(&r, 0, sizeof(r));
	for (i = 0; i < 3; i++)
		vis_view_step(&v, &r, VIS_WATERFALL);
	vis_render(&v, VIS_WATERFALL, 0, rgbs[0], p.pix, p.pal);
	CHECK(p.pix[3 * 16 + 15] == 14 && p.pix[3 * 16 + 1] == 1 && p.pix[3 * 16] == 0,
	      "waterfall: the first spectrum three rows down (%u %u %u)", p.pix[3 * 16 + 15], p.pix[3 * 16 + 1],
	      p.pix[3 * 16]);
	/* pulse: the ring's radius grows with the bass */
	for (i = 0; i < 2; i++) {
		vis_view_reset(&v);
		memset(&r, 0, sizeof(r));
		r.band[0] = (uint8_t)(i ? 250 : 100);
		vis_view_step(&v, &r, VIS_PULSE);
		vis_render(&v, VIS_PULSE, 0, rgbs[0], p.pix, p.pal);
		for (x = 8; x < 16 && p.pix[7 * 16 + x] != 7; x++)
			;
		if (i)
			rad1 = x;
		else
			rad0 = x;
	}
	CHECK(rad0 < rad1 && rad1 <= 15, "pulse: the ring at x %u for a small bass, %u for a big one", rad0, rad1);
	/* no more bass: the ring shrinks with the level and leaves a trail that fades a
	 * step a frame, then all is dark */
	vis_view_step(&v, 0, VIS_PULSE);
	vis_render(&v, VIS_PULSE, 0, rgbs[0], p.pix, p.pal);
	for (lit = 0, k = 0; k < 256; k++)
		lit += p.pix[k] == 6;
	for (i = 0; i < 19; i++)		/* the level falls in 11 frames, the glow in 7 */
		vis_view_step(&v, 0, VIS_PULSE);
	vis_render(&v, VIS_PULSE, 0, rgbs[0], p.pix, p.pal);
	for (used = 0, k = 0; k < 256; k++)
		used += p.pix[k] != 0;
	CHECK(lit > 0 && !used, "pulse: a fading trail (%u pixels at 6), dark 20 frames later (%u lit)", lit, used);
	/* wave: one point a column, joined */
	vis_view_reset(&v);
	for (k = 0; k < 16; k++)
		r.wave[k] = (int8_t)(k < 8 ? 127 : -127);
	vis_view_step(&v, &r, VIS_WAVE);
	n = vis_render(&v, VIS_WAVE, 0, rgbs[0], p.pix, p.pal);
	for (used = 0, bad = 0, x = 0; x < 16; x++) {
		for (lit = 0, y = 0; y < 16; y++)
			lit += p.pix[y * 16 + x] == 1;
		bad += lit != 1;
	}
	for (y = 1; y < 15; y++)
		used += p.pix[y * 16 + 8] == 2;
	CHECK(n == 3 && !bad && p.pix[0 * 16 + 0] == 1 && p.pix[15 * 16 + 15] == 1 && used == 14,
	      "wave: one point a column at the top then the bottom, the jump joined (%u columns wrong, "
	      "%u joined)", bad, used);
	printf("ok   shapes: bars, mirror, meter, waterfall, pulse and wave as designed\n");
}

/* ---- the beat ------------------------------------------------------------------------------- */

struct beat_acc {
	uint32_t n, near, strong;
	double last, min_gap;
};

static void beat_cb(const struct vis_res *r, double t, void *ctx)
{
	struct beat_acc *b = ctx;
	double since = fmod(t, 0.5);	/* the kicks of SIG_MUSIC are at multiples of 0.5 s */

	if (!r->beat)
		return;
	if (b->n && t - b->last < b->min_gap)
		b->min_gap = t - b->last;
	b->n++;
	b->near += since < 0.06;	/* the hop that holds the kick's start ends within 25 ms of it */
	b->strong += r->beat >= 64;
	b->last = t;
}

static void test_beats(void)
{
	struct vis_an a;
	struct gen g;
	struct beat_acc b;
	uint32_t s;

	/* the kick pattern: one beat a kick (16 in 8 s), each right at its kick */
	vis_an_start(&a, 44100);
	gen_init(&g, SIG_MUSIC, 44100, 0, 0.5);
	memset(&b, 0, sizeof(b));
	b.min_gap = 99;
	an_run(&a, &g, 8.0, beat_cb, &b);
	CHECK(b.n >= 15 && b.n <= 16 && b.near == b.n && b.min_gap >= 0.15,
	      "kicks: %u beats in 8 s (16 kicks), %u at a kick, %u strong, at least %.3f s apart", b.n, b.near,
	      b.strong, b.min_gap);
	printf("ok   beats: %u at the 16 kicks of 8 s of music (%u strong), none between\n", b.n, b.strong);
	/* the same 24 dB quieter: the same beats */
	vis_an_start(&a, 44100);
	gen_init(&g, SIG_MUSIC, 44100, 0, 0.5 * 0.063);
	memset(&b, 0, sizeof(b));
	b.min_gap = 99;
	an_run(&a, &g, 8.0, beat_cb, &b);
	CHECK(b.n >= 15 && b.n <= 16 && b.near == b.n, "kicks 24 dB quieter: %u beats, %u at a kick", b.n, b.near);
	/* steady music: at most the start; silence and noise: none */
	for (s = 0; s < 3; s++) {
		vis_an_start(&a, 44100);
		gen_init(&g, s == 0 ? SIG_STEADY : s == 1 ? SIG_SILENCE : SIG_NOISE, 44100, 0, 0.5);
		memset(&b, 0, sizeof(b));
		b.min_gap = 99;
		an_run(&a, &g, 8.0, beat_cb, &b);
		CHECK(b.n <= (s ? 0U : 1U), "%s: %u beats in 8 s", s == 0 ? "steady music" : s == 1 ? "silence" : "noise",
		      b.n);
	}
	printf("ok   beats: steady music at most its start, silence and noise none\n");
}

/* ---- the second set of styles -------------------------------------------------------------- */

static uint32_t count_at_least(const uint8_t *h, uint32_t g)
{
	uint32_t i, n = 0;

	for (i = 0; i < 256; i++)
		n += h[i] >= g;
	return n;
}

/* the mean distance from the centre (half pixels) of the glow at least g */
static double mean_dist(const struct vis_view *v, uint32_t g)
{
	uint32_t i, n = 0, sum = 0;

	for (i = 0; i < 256; i++)
		if (v->hist[i] >= g) {
			n++;
			sum += v->dist[i];
		}
	return n ? (double)sum / n : 0;
}

struct scope_acc {
	struct vis_view *v;
	uint32_t on_diag, off_diag;
};

static void scope_cb(const struct vis_res *r, double t, void *ctx)
{
	struct scope_acc *s = ctx;
	uint32_t i, x, y;

	vis_view_step(s->v, r, VIS_SCOPE);
	if (t < 1.0)
		return;
	for (i = 0; i < 256; i++)
		if (s->v->hist[i] == 7) {
			x = i & 15;
			y = i >> 4;
			if (x + y == 15 || x + y == 16)
				s->on_diag++;
			else
				s->off_diag++;
		}
}

static void test_new_styles(void)
{
	static const uint8_t rgb[3] = { 0, 160, 255 };
	struct vis_view v;
	struct vis_res r;
	struct pic p;
	struct vis_an a;
	struct gen g;
	struct scope_acc sc;
	uint32_t i, k, n, bad, lit, y, x, rows_hot, d0, n0;
	double m2, m8;

	/* sunburst: only band 4 (straight right): row 7 from x 8 to 15, the peak white at 15 */
	vis_view_reset(&v);
	memset(&r, 0, sizeof(r));
	r.band[4] = 255;
	vis_view_step(&v, &r, VIS_SUNBURST);
	n = vis_render(&v, VIS_SUNBURST, 0, rgb, p.pix, p.pal);
	for (bad = 0, lit = 0, i = 0; i < 256; i++)
		if (p.pix[i]) {
			lit++;
			bad += (i >> 4) != 7 || (i & 15) < 8;
		}
	CHECK(n == 10 && lit == 8 && !bad && p.pix[7 * 16 + 15] == 9 && p.pix[7 * 16 + 8] == 1,
	      "sunburst: band 4 is a ray to the right (%u lit, %u off it), dim at the centre, the peak white", lit, bad);
	r.band[4] = 0;
	r.band[12] = 128;		/* straight left, half way */
	vis_view_reset(&v);
	vis_view_step(&v, &r, VIS_SUNBURST);
	n = vis_render(&v, VIS_SUNBURST, 1, rgb, p.pix, p.pal);
	for (lit = 0, x = 0; x < 8; x++)
		lit += p.pix[7 * 16 + x] != 0;
	/* 4 pixels from 7.5 to 3.5: x 7 down to 3 */
	CHECK(n == 16 && lit == 5 && p.pix[7 * 16 + 7] == 1 + 12 * 14 / 16 && p.pix[7 * 16 + 3] && !p.pix[7 * 16 + 2],
	      "sunburst rainbow: band 12 half way to the left (%u pixels), in its hue", lit);

	/* fire: loud bands heat the bottom, the heat rises; silence: dark again */
	vis_view_reset(&v);
	memset(&r, 0, sizeof(r));
	memset(r.band, 220, sizeof(r.band));
	for (i = 0; i < 20; i++)
		vis_view_step(&v, &r, VIS_FIRE);
	for (rows_hot = 0, y = 0; y < 16; y++) {
		for (lit = 0, x = 0; x < 16; x++)
			lit += v.hist[y * 16 + x] >= 32;
		rows_hot += lit >= 8;
	}
	n = vis_render(&v, VIS_FIRE, 1, rgb, p.pix, p.pal);
	CHECK(n == 16 && rows_hot >= 5 && rows_hot <= 14 && v.hist[15 * 16 + 8] >= 150 && v.hist[0] < 64 &&
	      p.pal[15][0] == 255 && p.pal[15][1] == 255 && p.pal[15][2] == 255 && p.pal[5][0] == 255 &&
	      !p.pal[5][2], "fire: the bottom hot (%u), %u rows burning, the top cool (%u); black, red .. white",
	      v.hist[15 * 16 + 8], rows_hot, v.hist[0]);
	n = vis_render(&v, VIS_FIRE, 0, rgb, p.pix, p.pal);
	CHECK(n == 8 && p.pix[15 * 16 + 8] >= 4, "fire in the clock colour: 8 shades (%u)", n);
	for (i = 0; i < 40; i++)
		vis_view_step(&v, 0, VIS_FIRE);
	CHECK(!count_at_least(v.hist, 1), "fire: dark 2 s after the music stops");

	/* sparks: nothing without music; a glow with it; a beat throws particles outwards */
	vis_view_reset(&v);
	memset(&r, 0, sizeof(r));
	for (i = 0; i < 5; i++)
		vis_view_step(&v, &r, VIS_SPARK);
	CHECK(!count_at_least(v.hist, 1), "sparks: dark without music");
	memset(r.band, 128, sizeof(r.band));
	for (i = 0; i < 5; i++)
		vis_view_step(&v, &r, VIS_SPARK);
	CHECK(count_at_least(v.hist, 1) && !count_at_least(v.hist, 2), "sparks: only the dim glow between beats");
	r.beat = 200;
	vis_view_step(&v, &r, VIS_SPARK);
	r.beat = 0;
	vis_view_step(&v, &r, VIS_SPARK);
	m2 = mean_dist(&v, 4);
	n0 = count_at_least(v.hist, 4);
	for (i = 0; i < 6; i++)
		vis_view_step(&v, &r, VIS_SPARK);
	m8 = mean_dist(&v, 3);
	for (i = 0; i < 12; i++)
		vis_view_step(&v, &r, VIS_SPARK);
	CHECK(n0 >= 6 && m8 > m2 + 4 && !count_at_least(v.hist, 2),
	      "sparks: a beat throws %u particles, out from %.1f to %.1f half pixels, gone 20 frames later",
	      n0, m2, m8);
	n = vis_render(&v, VIS_SPARK, 0, rgb, p.pix, p.pal);
	CHECK(n == 8, "sparks: 8 colours in the clock colour");

	/* ripples: a ring per beat, growing; two overlap */
	vis_view_reset(&v);
	memset(&r, 0, sizeof(r));
	for (i = 0; i < 5; i++)
		vis_view_step(&v, &r, VIS_RIPPLE);
	CHECK(!count_at_least(v.hist, 1), "ripples: dark without beats");
	r.beat = 100;
	vis_view_step(&v, &r, VIS_RIPPLE);
	r.beat = 0;
	for (i = 0; i < 4; i++)
		vis_view_step(&v, &r, VIS_RIPPLE);
	m2 = mean_dist(&v, 1);
	r.beat = 100;
	vis_view_step(&v, &r, VIS_RIPPLE);
	r.beat = 0;
	for (i = 0; i < 2; i++)
		vis_view_step(&v, &r, VIS_RIPPLE);
	for (d0 = 0, n0 = 0, i = 0; i < 256; i++)
		if (v.hist[i]) {
			d0 |= v.dist[i] <= 6 ? 1U : 0;		/* the new ring */
			d0 |= v.dist[i] >= 9 ? 2U : 0;		/* the first one, further out */
			n0 += v.hist[i] > 0;
		}
	CHECK(m2 >= 4 && m2 <= 8 && d0 == 3, "ripples: the first ring at %.1f half pixels after 4 frames, then two "
	      "rings at once (%x)", m2, d0);
	for (i = 0; i < 20; i++)
		vis_view_step(&v, &r, VIS_RIPPLE);
	CHECK(!count_at_least(v.hist, 1), "ripples: faded 20 frames later");

	/* scope: mono music on the diagonal; a left and right 90 degrees apart off it */
	for (k = 0; k < 2; k++) {
		vis_view_reset(&v);
		vis_an_start(&a, 44100);
		gen_init(&g, k ? SIG_QUAD : SIG_MUSIC, 44100, 330.0, 0.5);
		memset(&sc, 0, sizeof(sc));
		sc.v = &v;
		an_run(&a, &g, 3.0, scope_cb, &sc);
		if (k)
			CHECK(sc.off_diag > 4 * sc.on_diag && sc.off_diag > 100,
			      "scope: wide stereo spreads out (%u points off the diagonal, %u on it)", sc.off_diag,
			      sc.on_diag);
		else
			CHECK(sc.on_diag > 100 && !sc.off_diag, "scope: mono on the diagonal (%u on, %u off)",
			      sc.on_diag, sc.off_diag);
	}

	/* equaliser: bar b at the louder of bands 2b, 2b + 1; segments on the odd rows */
	vis_view_reset(&v);
	memset(&r, 0, sizeof(r));
	for (k = 0; k < 8; k++)
		r.band[2 * k + 1] = (uint8_t)(k * 32);
	vis_view_step(&v, &r, VIS_EQ);
	n = vis_render(&v, VIS_EQ, 1, rgb, p.pix, p.pal);
	for (bad = 0, k = 0; k < 8; k++)
		for (y = 0; y < 16; y++) {
			x = p.pix[y * 16 + 2 * k];
			bad += x != p.pix[y * 16 + 2 * k + 1];
			if (!(y & 1))
				bad += x != 0;
			else if (15 - y < 2 * k)	/* segment (15 - y) / 2 below the bar's top */
				bad += x != ((15 - y) / 2 == k - 1 ? 4U : (15 - y) / 2 < 5 ? 1U : (15 - y) / 2 < 7 ? 2U : 3U);
			else
				bad += x != 5;
		}
	CHECK(n == 6 && !bad && p.pal[1][1] == 255 && !p.pal[1][0] && p.pal[3][0] == 255 && !p.pal[3][1],
	      "equaliser: 8 bars 2 wide, k segments for bar k, green, yellow, red, white caps, dim gaps (%u wrong)", bad);
	n = vis_render(&v, VIS_EQ, 0, rgb, p.pix, p.pal);
	CHECK(n == 7, "equaliser in the clock colour: 7 colours (%u)", n);
	printf("ok   new styles: sunburst rays, fire rising and dying, sparks and ripples on beats, the scope's "
	       "diagonal and spread, the equaliser's segments\n");
}

/* ---- the glue ------------------------------------------------------------------------------- */

static struct audio_source src = { "bt", 44100, 2, 0, 0, 0, 0 };
static const struct audio_source *tap_src = &src;	/* whose blocks the player hands on */
static struct gen glue_gen;

/* ms of time in 1 ms steps: the player's blocks to the tap, the timers */
static void glue_run(uint32_t ms)
{
	static uint64_t next_block;
	int16_t pcm[2 * AUDIO_BLOCK_FRAMES];
	uint32_t i;

	for (i = 0; i < ms; i++) {
		now_us += 1000;
		while (next_block <= now_us) {
			gen_block(&glue_gen, pcm, AUDIO_BLOCK_FRAMES);
			if (tap_fn)
				tap_fn(tap_src, pcm, AUDIO_BLOCK_FRAMES, 2, 16 * AUDIO_BLOCK_FRAMES);
			next_block += AUDIO_BLOCK_FRAMES * 1000000ULL / 44100U;
		}
		swt_run(&timers, now_us);
	}
}

static void test_glue(void)
{
	struct audio_source other = src;
	uint32_t s0, f0, a0, p0;
	struct vis_stats st;

	swt_init(&timers);
	now_us = 0;
	gen_init(&glue_gen, SIG_MUSIC, 44100, 0, 0.5);
	memset(&cur, 0, sizeof(cur));
	cur.hour_auto = 1;
	cur.volume = 55;			/* the default; at 0 the visualiser does not run */
	cur.music_anim = MUSIC_CLOCK;

	/* no stream: nothing */
	vis_update();
	glue_run(500);
	CHECK(!vis_draws() && !tap_fn && !sent && !allocs, "no stream: no tap, no frames, no memory");
	/* a stream with the clock face chosen: nothing */
	vis_stream(&src);
	glue_run(1000);
	CHECK(!vis_draws() && !tap_fn && !sent && !allocs && !tap_sets,
	      "a stream with MUSICDISP CLOCK: no tap, no timer, no frames, no memory");
	vis_stream(0);
	cur.music_anim = MUSIC_ANIM;
	vis_stream(&src);
	glue_run(500);
	CHECK(!vis_draws() && !sent && !allocs, "a stream with MUSICDISP ANIM: nothing");
	vis_stream(0);

	/* VIS and a stream: the visualiser, 20 frames a second at most */
	cur.music_anim = MUSIC_VIS;
	vis_stream(&src);
	CHECK(vis_draws() && tap_fn && live == 1, "VIS and a stream: the visualiser runs (tap, memory)");
	glue_run(1000);
	f0 = sent;
	glue_run(4000);
	CHECK(sent - f0 >= 76 && sent - f0 <= 80 && min_gap >= VIS_FRAME_US && !sent_bad,
	      "4 s of music: %u frames (76..80), at least %llu us apart, %u bad", sent - f0,
	      (unsigned long long)min_gap, sent_bad);
	CHECK(sent_ncol == 10 && sent_len == 165, "bars in the clock colour: 10 colours, %u bytes", sent_len);
	/* blocks of another source (a prompt over the stream) are not looked at: no
	 * new results once the waiting ones are taken */
	tap_src = &other;
	glue_run(200);
	vis_get_stats(&st);
	s0 = st.results;
	glue_run(1000);
	vis_get_stats(&st);
	CHECK(st.results == s0, "blocks of another source: not analysed (%u results)", st.results - s0);
	tap_src = &src;
	/* the overlay: nothing sent; afterwards the picture at once */
	page_free = 0;
	f0 = sent;
	glue_run(500);
	CHECK(sent == f0, "an overlay shows: no frames (%u)", sent - f0);
	page_free = 1;
	glue_run(50);
	CHECK(sent == f0 + 1, "the overlay gone: the picture again at the next tick (%u)", sent - f0);
	/* the link busy with other packets: frames left out, counted */
	link_busy = 1;
	f0 = sent;
	vis_get_stats(&st);
	s0 = st.busy;
	glue_run(300);
	vis_get_stats(&st);
	CHECK(sent == f0 && st.busy - s0 >= 5, "the link busy: no frame queued behind (%u left out)", st.busy - s0);
	link_busy = 0;
	/* each style and colour mode goes out */
	for (cur.vis_style = 0; cur.vis_style < VIS_STYLES; cur.vis_style++)
		for (cur.vis_rainbow = 0; cur.vis_rainbow < 2; cur.vis_rainbow++) {
			glue_run(300);
			printf("     style %u %-7s: %2u colours, frame %3u bytes, %3u on the wire\n", cur.vis_style,
			       cur.vis_rainbow ? "rainbow" : "clock", sent_ncol, sent_len, sent_len + 36);
			CHECK(!sent_bad && sent_len + 36 <= 219, "style %u: the frame fits 219 bytes on the wire",
			      cur.vis_style);
		}
	cur.vis_style = 0;
	cur.vis_rainbow = 0;
	/* silence: an unchanged picture goes once a second */
	glue_gen.kind = SIG_SILENCE;
	glue_run(3000);			/* the peaks hold and fall: about 2 s */
	f0 = sent;
	glue_run(3000);
	CHECK(sent - f0 >= 2 && sent - f0 <= 4, "silence: the same picture once a second (%u in 3 s)", sent - f0);
	glue_gen.kind = SIG_MUSIC;

	/* MUSICDISP CLOCK during the stream: off, the clock face posted at once */
	p0 = frame_posts;
	cur.music_anim = MUSIC_CLOCK;
	vis_update();
	f0 = sent;
	glue_run(500);
	CHECK(!vis_draws() && !tap_fn && !live && sent == f0 && frame_posts == p0 + 1,
	      "MUSICDISP CLOCK during the stream: off, memory freed, the clock face asked for at once");
	cur.music_anim = MUSIC_VIS;
	vis_update();
	glue_run(500);
	CHECK(vis_draws() && sent > f0, "MUSICDISP VIS during the stream: on again (%u frames)", sent - f0);
	/* volume 0 during the stream (the phone mutes and sends silence): off, the clock face at once;
	 * above 0 again: on again */
	p0 = frame_posts;
	cur.volume = 0;
	vis_update();
	f0 = sent;
	glue_run(500);
	CHECK(!vis_draws() && !tap_fn && !live && sent == f0 && frame_posts == p0 + 1,
	      "volume 0 during the stream: off, memory freed, the clock face asked for at once");
	cur.volume = 1;
	vis_update();
	glue_run(500);
	CHECK(vis_draws() && sent > f0, "volume 1 again: on again (%u frames)", sent - f0);
	/* the volume set to 0 without vis_update (SETTINGS LOAD): the next tick stops */
	cur.volume = 0;
	glue_run(60);
	CHECK(!vis_draws() && !live, "volume 0 by SETTINGS LOAD: off at the next tick");
	cur.volume = 55;
	vis_update();
	CHECK(vis_draws(), "volume 55: on");
	/* a stream starting at volume 0: no visualiser until the volume goes up */
	vis_stream(0);
	cur.volume = 0;
	vis_stream(&src);
	CHECK(!vis_draws() && !live, "a stream starting at volume 0: no visualiser");
	cur.volume = 55;
	vis_update();
	CHECK(vis_draws(), "the volume up during it: the visualiser starts");
	/* the setting changed without vis_update (SETTINGS LOAD): the next tick stops */
	cur.music_anim = MUSIC_ANIM;
	glue_run(60);
	CHECK(!vis_draws() && !live, "the setting changed by SETTINGS LOAD: off at the next tick");
	cur.music_anim = MUSIC_VIS;
	vis_update();
	/* the stream ends: off, the clock face */
	p0 = frame_posts;
	a0 = allocs;
	vis_stream(0);
	f0 = sent;
	glue_run(500);
	CHECK(!vis_draws() && !tap_fn && !live && sent == f0 && frame_posts == p0 + 1 && allocs == a0,
	      "the stream ends: off, memory freed, the clock face at once, no frames");
	/* a stream at a rate without tables: the clock face */
	src.rate = 32000;
	vis_stream(&src);
	CHECK(!vis_draws() && !live && !tap_fn, "a 32 kHz stream: no visualiser (%s)", last_log);
	vis_stream(0);
	src.rate = 44100;
	printf("ok   glue: nothing without a stream or VIS, 20 frames a second, overlays, a busy link, "
	       "unchanged pictures once a second, on and off with the stream and the setting\n");
}

/* ---- the cost on the host -------------------------------------------------------------------- */

static double secs_now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

static void test_cost(void)
{
	enum { SECS = 60 };
	static int16_t pcm[SECS * 44100 * 2];
	struct vis_an a;
	struct vis_view v;
	struct vis_res r;
	struct gen g;
	uint8_t pix[256], pal[VIS_MAXCOL][3], rgb[3] = { 0, 160, 255 };
	double t0, t_an, t_fr;
	uint32_t i, k, n = 0, frames = 0;

	gen_init(&g, SIG_MUSIC, 44100, 0, 0.5);
	gen_block(&g, pcm, SECS * 44100);
	vis_an_start(&a, 44100);
	t0 = secs_now();
	for (i = 0; i + AUDIO_BLOCK_FRAMES <= SECS * 44100; i += AUDIO_BLOCK_FRAMES) {
		vis_an_feed(&a, pcm + 2 * i, AUDIO_BLOCK_FRAMES, 2, 0, 0);
		n += vis_an_take(&a, ~0ULL, &r);
	}
	t_an = secs_now() - t0;
	vis_view_reset(&v);
	t0 = secs_now();
	for (i = 0; i < SECS * VIS_FPS; i++)
		for (k = 0; k < VIS_STYLES; k++) {
			vis_view_step(&v, &r, k);
			frames += vis_render(&v, k, i & 1, rgb, pix, pal) > 0;
		}
	t_fr = secs_now() - t0;
	CHECK(n >= SECS * VIS_HOPS * 99 / 100, "%u results in %u s", n, SECS);
	printf("ok   cost on this host: analysis %.1f ns a stereo frame (%.3f %% of a core at 44.1 kHz), "
	       "a frame drawn %.2f us (%.4f %% at 20 a second)\n", t_an * 1e9 / (SECS * 44100.0),
	       t_an * 100.0 / SECS, t_fr * 1e6 / frames, t_fr * 1e6 / frames * VIS_FPS * 1e-4);
}

/* ---- previews -------------------------------------------------------------------------------- */

#define LED 12
#define GAP 2
#define STRIP 8

static void write_strip(const char *dir, const char *name, uint8_t pix[STRIP][256],
			uint8_t pal[STRIP][VIS_MAXCOL][3])
{
	char path[256];
	FILE *f;
	uint32_t w = STRIP * (16 * LED + 8) - 8, h = 16 * LED, x, y, fr, fx, px, py;

	snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
	f = fopen(path, "wb");
	if (!f) {
		perror(path);
		exit(2);
	}
	fprintf(f, "P6\n%u %u\n255\n", w, h);
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			fr = x / (16 * LED + 8);
			fx = x % (16 * LED + 8);
			px = fx % LED;
			py = y % LED;
			if (fx >= 16 * LED) {
				fputc(255, f); fputc(255, f); fputc(255, f);
			} else if (px < GAP / 2 || px >= LED - GAP / 2 || py < GAP / 2 || py >= LED - GAP / 2) {
				fputc(24, f); fputc(24, f); fputc(28, f);
			} else {
				fwrite(pal[fr][pix[fr][y / LED * 16 + fx / LED]], 1, 3, f);
			}
		}
	fclose(f);
}

static void previews(const char *dir)
{
	static const char *const styles[VIS_STYLES] = { "bars", "mirror", "meter", "waterfall", "pulse",
							"wave", "sunburst", "fire", "sparks", "ripples",
							"scope", "equaliser" };
	static const char *const sigs[3] = { "music", "sweep", "pan" };
	/* the frames shown: from first, every step frames */
	static const uint32_t first[3] = { 40, 5, 5 }, step[3] = { 2, 10, 10 };
	static uint8_t pix[STRIP][256], pal[STRIP][VIS_MAXCOL][3];
	int16_t pcm[2 * AUDIO_BLOCK_FRAMES];
	uint8_t rgb[3];
	struct caltime t = { 2026, 11, 15, 18, 30, 0, 0 };
	struct vis_an a;
	struct vis_view v;
	struct vis_res r;
	struct gen g;
	uint32_t s, st, rb, fr, shot, blocks = 0;
	uint64_t played;
	char n[64];

	face_hour_rgb(rgb, &t, 0);		/* the hour colour by the hour: 18 h, blue */
	for (s = 0; s < 3; s++)
		for (st = 0; st < VIS_STYLES; st++)
			for (rb = 0; rb < 2; rb++) {
				vis_an_start(&a, 44100);
				vis_view_reset(&v);
				if (s == 1) {
					gen_init(&g, SIG_SWEEP, 44100, 50.0, 0.25);
					g.f1 = 6000.0;
					g.secs = 4.0;
				} else {
					gen_init(&g, s ? SIG_PAN : SIG_MUSIC, 44100, 0, 0.5);
					g.secs = 4.0;
				}
				now_us = 0;
				blocks = 0;
				for (fr = 0, shot = 0; shot < STRIP; fr++) {
					/* 50 ms of audio into the ring (16 blocks ahead), then a frame */
					played = (uint64_t)(fr + 1) * VIS_FRAME_US;
					while ((uint64_t)blocks * AUDIO_BLOCK_FRAMES * 1000000U / 44100U < played) {
						gen_block(&g, pcm, AUDIO_BLOCK_FRAMES);
						now_us = (uint64_t)blocks * AUDIO_BLOCK_FRAMES * 1000000U / 44100U;
						vis_an_feed(&a, pcm, AUDIO_BLOCK_FRAMES, 2, now_us,
							    16 * AUDIO_BLOCK_FRAMES);
						blocks++;
					}
					now_us = played;
					vis_view_step(&v, vis_an_take(&a, now_us + 10000, &r) ? &r : 0, st);
					if (fr >= first[s] && (fr - first[s]) % step[s] == 0) {
						vis_render(&v, st, rb, rgb, pix[shot], pal[shot]);
						shot++;
					}
				}
				snprintf(n, sizeof(n), "vis-%s-%u-%s-%s", sigs[s], st, styles[st],
					 rb ? "rainbow" : "clock");
				write_strip(dir, n, pix, pal);
			}
}

int main(int argc, char **argv)
{
	verbose = getenv("VIS_VERBOSE") != 0;
	test_tables();
	test_bands();
	test_sweep();
	test_scale();
	test_gain();
	test_meter();
	test_timing();
	test_styles();
	test_beats();
	test_new_styles();
	test_glue();
	test_cost();
	if (argc > 1)
		previews(argv[1]);
	printf("host_vis: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
