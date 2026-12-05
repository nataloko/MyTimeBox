/*
 * host_loud.c: the loudness compensation of plan 21 (drivers/audiologic.c
 * aud_loud_*) on the build host:
 *   - off: aud_loud_convert is bit identical to the conversion of before
 *     (a frozen copy of aud_convert below) at every rate and channel count,
 *     random gains, ramps and block lengths, also after it was on
 *   - the coefficients against the design in double precision
 *   - the response: sine in, RMS out, at 50, 150, 1000, 6000 and 12000 Hz,
 *     volumes 100, 80, 50, 20, 1, at 22050 (mono, as VOICE), 44100 and 48000
 *     Hz (stereo, as A2DP), against the design; 1 kHz against the plain
 *     volume
 *   - no clipping: full scale sines, squares, white noise and the worst case
 *     signal of each filter (the signs of its impulse response, reversed)
 *     at every volume 1..100 and every rate: the peak never above the
 *     input's, and the samples against a double precision model (a wrap
 *     or a clamp would show); volume jumps between blocks with full scale
 *     noise against the same model
 *   - stability: long silence, long low level noise then silence, the
 *     state cleared by a new source, switching on and off while playing
 *   - the cost: time per stereo frame at 44100 Hz against aud_convert
 * Exit code 0 when everything passes.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "audio.h"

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

#define BLK AUDIO_BLOCK_FRAMES

static uint32_t rng = 4321;

static uint32_t rnd(uint32_t n)
{
	rng = rng * 1103515245U + 12345U;
	return (rng >> 8) % n;
}

static int16_t noise16(void)
{
	return (int16_t)(int32_t)(rnd(65536) - 32768);
}

static const uint32_t all_rates[] = { 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100,
				      48000 };
#define N_RATES (sizeof(all_rates) / sizeof(all_rates[0]))

/* aud_convert as it was before plan 21 (audiologic.c of commit c25c45c), the
 * reference of "off" */
static void ref_convert(int16_t *out, const int16_t *in, uint32_t frames, uint32_t channels,
			uint32_t g0, uint32_t g1)
{
	int32_t g = (int32_t)(g0 << 15), dg, l, r, k;
	uint32_t i;

	dg = frames ? ((int32_t)(g1 << 15) - g) / (int32_t)frames : 0;
	for (i = 0; i < frames; i++) {
		l = in[i * channels];
		r = channels == 2 ? in[i * 2 + 1] : l;
		k = g >> 15;
		out[i * 2] = (int16_t)((l * k) >> 15);
		out[i * 2 + 1] = (int16_t)((r * k) >> 15);
		g += dg;
	}
	for (i = 0; i < frames * 2; i++)
		if (!out[i])
			out[i] = 1;
}

/* ---- the design in double ----------------------------------------------------- */

static double boost_v(uint32_t high, uint32_t vol)	/* V, the shelf's gain */
{
	return pow(10.0, (high ? 4.0 : 10.0) * (100.0 - vol) * 0.5 / 49.5 / 20.0);
}

static uint32_t shelf_used(uint32_t high, uint32_t rate)
{
	return (high ? 6000.0 : 150.0) < 0.45 * rate;
}

/* the shelves after the bilinear transform (the trapezoidal SVF is exactly that):
 * |H|^2 = (V^2 + W^4) / (1 + W^4), W = tan(pi f / rate) / tan(pi f0 / rate), for
 * the low shelf; (V^2 W^4 + 1) / (W^4 + 1) for the high one */
static double design_db(uint32_t rate, uint32_t vol, double f)
{
	double db = 0, v, w;
	uint32_t s;

	for (s = 0; s < 2; s++) {
		if (!shelf_used(s, rate))
			continue;
		v = boost_v(s, vol);
		w = pow(tan(M_PI * f / rate) / tan(M_PI * (s ? 6000.0 : 150.0) / rate), 4);
		db += 10 * log10(s ? (v * v * w + 1) / (w + 1) : (v * v + w) / (1 + w));
	}
	return db;
}

/* the coefficients in double: a1 a2 a3 of the SVF, the mix m0 m1 m2 */
static void design(double *a, double *m, uint32_t high, uint32_t rate, uint32_t vol)
{
	double g = tan(M_PI * (high ? 6000.0 : 150.0) / rate), v = boost_v(high, vol);

	a[0] = 1 / (1 + g * (g + sqrt(2)));
	a[1] = g * a[0];
	a[2] = g * a[1];
	if (!shelf_used(high, rate)) {
		a[0] = a[1] = a[2] = 0;
		v = 1;
	}
	m[0] = high ? v : 1;
	m[1] = sqrt(2) * (sqrt(v) - (high ? v : 1));
	m[2] = high ? 1 - v : v - 1;
}

static double vol_db(uint32_t vol)
{
	return 20 * log10(aud_gain(vol) / 32768.0);
}

/* ---- a double model of the fixed point path (same coefficients, same gain ramp) ---- */

struct model {
	double a[2][3], m[2][3];
	double s[2][2][2];
};

static void model_coefs(struct model *mo, const struct aud_loud *f)
{
	uint32_t i, j;

	for (i = 0; i < 2; i++)
		for (j = 0; j < 3; j++) {
			mo->a[i][j] = f->a[i][j] / 1073741824.0;
			mo->m[i][j] = f->m[i][j] / 536870912.0;
		}
}

static double model_shelf(const double *a, const double *m, double *s, double v0)
{
	double v3 = v0 - s[1], v1 = a[0] * s[0] + a[1] * v3, v2 = s[1] + a[1] * s[0] + a[2] * v3;

	s[0] = 2 * v1 - s[0];
	s[1] = 2 * v2 - s[1];
	return m[0] * v0 + m[1] * v1 + m[2] * v2;
}

static double model_cascade(struct model *mo, uint32_t ch, double x)
{
	return model_shelf(mo->a[1], mo->m[1], mo->s[ch][1],
			   model_shelf(mo->a[0], mo->m[0], mo->s[ch][0], x));
}

/* the model's output for one block, as aud_loud_convert without fades; returns
 * the largest difference from out in LSB */
static double model_block(struct model *m, const int16_t *out, const int16_t *in,
			  uint32_t frames, uint32_t channels, uint32_t g0, uint32_t g1)
{
	int32_t g = (int32_t)(g0 << 15), dg = ((int32_t)(g1 << 15) - g) / (int32_t)frames;
	double y, d, worst = 0;
	uint32_t i, ch;

	for (i = 0; i < frames; i++) {
		for (ch = 0; ch < channels; ch++) {
			y = model_cascade(m, ch, in[i * channels + ch]);
			y = y * (g >> 15) / 32768.0;
			d = fabs(y - out[i * 2 + ch]);
			if (out[i * 2 + ch] == 1 && fabs(y) < 1.5)
				d = 0;		/* the 0 -> 1 pass */
			if (d > worst)
				worst = d;
		}
		g += dg;
	}
	return worst;
}

/* ---- tests --------------------------------------------------------------------- */

static int16_t in[48000 * 2 * 2], out[48000 * 2 * 2], ref[48000 * 2 * 2];

static void test_off(void)
{
	struct aud_loud f;
	uint32_t r, ch, i, n, g0, g1, rounds = 0, same = 1, after = 1;

	memset(&f, 0, sizeof(f));
	for (r = 0; r < N_RATES; r++)
		for (ch = 1; ch <= 2; ch++) {
			aud_loud_set(&f, 0);
			aud_loud_start(&f, all_rates[r]);
			for (i = 0; i < 400; i++, rounds++) {
				n = 1 + rnd(BLK);
				g0 = rnd(4) ? rnd(AUD_GAIN_UNITY + 1) : AUD_GAIN_UNITY;
				g1 = rnd(4) ? rnd(AUD_GAIN_UNITY + 1) : g0;
				for (uint32_t k = 0; k < n * ch; k++)
					in[k] = rnd(8) ? noise16() : (int16_t)(rnd(2) ? 32767 : -32768);
				aud_loud_convert(&f, out, in, n, ch, g0, g1, 1 + rnd(100));
				ref_convert(ref, in, n, ch, g0, g1);
				if (memcmp(out, ref, n * 4))
					same = 0;
			}
			/* on for a while, then off: after the fade block, bit identical again */
			aud_loud_set(&f, 1);
			for (i = 0; i < 20; i++) {
				for (uint32_t k = 0; k < BLK * ch; k++)
					in[k] = noise16();
				aud_loud_convert(&f, out, in, BLK, ch, 20000, 20000, 60);
			}
			aud_loud_set(&f, 0);
			aud_loud_convert(&f, out, in, BLK, ch, 20000, 20000, 60);	/* the fade */
			for (i = 0; i < 50; i++) {
				for (uint32_t k = 0; k < BLK * ch; k++)
					in[k] = noise16();
				aud_loud_convert(&f, out, in, BLK, ch, 20000, 30000, 60);
				ref_convert(ref, in, BLK, ch, 20000, 30000);
				if (memcmp(out, ref, BLK * 4))
					after = 0;
			}
		}
	CHECK(same, "off: bit identical to the old conversion (%u blocks: every rate, 1 and 2 "
	      "channels, random gains, ramps and lengths, full scale)", rounds);
	CHECK(after, "off after on: bit identical again from the block after the fade");
}

static void test_coefs(void)
{
	struct aud_loud f;
	double a[3], m[3], e, worst_a = 0, worst_m = 0;
	uint32_t r, v, sh, j, ident = 1;

	memset(&f, 0, sizeof(f));
	for (r = 0; r < N_RATES; r++) {
		aud_loud_start(&f, all_rates[r]);
		for (v = 1; v <= 100; v++) {
			aud_loud_coefs(&f, v);
			for (sh = 0; sh < 2; sh++) {
				design(a, m, sh, all_rates[r], v);
				for (j = 0; j < 3; j++) {
					e = fabs(f.a[sh][j] / 1073741824.0 - a[j]) / (a[j] > 1e-3 ? a[j] : 1e-3);
					if (e > worst_a)
						worst_a = e;
					e = fabs(f.m[sh][j] / 536870912.0 - m[j]);
					if (e > worst_m)
						worst_m = e;
				}
			}
			if (v == 100 && (f.m[0][0] != 1 << 29 || f.m[0][1] || f.m[0][2] ||
					 f.m[1][0] != 1 << 29 || f.m[1][1] || f.m[1][2]))
				ident = 0;
		}
	}
	CHECK(worst_a < 1e-6 && worst_m < 5e-7, "coefficients against the double design at every rate "
	      "and volume: filter within %.1e relative, mix within %.1e (up to 99 rounded steps of "
	      "the boost)", worst_a, worst_m);
	CHECK(ident, "volume 100: both shelves pass the sample through");
	aud_loud_start(&f, 44100);
	aud_loud_coefs(&f, 50);
	CHECK(f.c_vol == 50 && f.c_rate == 44100, "coefficients cached for 44100 Hz, volume 50");
	aud_loud_coefs(&f, 0);
	CHECK(f.c_vol == 1, "volume 0 takes the coefficients of volume 1");
	printf("coefficients: filter worst relative error %.2e, mix worst %.2e\n", worst_a, worst_m);
}

/* RMS gain in dB of a sine at hz through the whole path at constant volume */
static double measure(uint32_t rate, uint32_t ch, uint32_t vol, double hz)
{
	struct aud_loud f;
	uint32_t n = rate * 3 / 2, i, k, skip = rate / 2, g = aud_gain(vol);
	double si = 0, so = 0;

	memset(&f, 0, sizeof(f));
	aud_loud_set(&f, 1);
	aud_loud_start(&f, rate);
	for (i = 0; i < n; i++)
		for (k = 0; k < ch; k++)
			in[i * ch + k] = (int16_t)lrint(16384 * sin(2 * M_PI * hz * i / rate));
	for (i = 0; i < n; i += BLK)
		aud_loud_convert(&f, out + i * 2, in + i * ch, n - i < BLK ? n - i : BLK, ch, g, g,
				 vol);
	for (i = skip; i < n; i++) {
		si += (double)in[i * ch] * in[i * ch];
		so += (double)out[i * 2] * out[i * 2];
		if (ch == 1 && out[i * 2 + 1] != out[i * 2])
			return 999;	/* mono: L = R */
	}
	return 10 * log10(so / si);
}

static void test_response(void)
{
	static const uint32_t rates[] = { 22050, 44100, 48000 }, chs[] = { 1, 2, 2 };
	static const uint32_t vols[] = { 100, 80, 50, 20, 1 };
	static const double hz[] = { 50, 150, 1000, 6000, 12000 };
	uint32_t r, v, h;
	double m, d, e, worst = 0, worst1k = 0;

	printf("loudness response: shelf gain in dB (measured gain minus the volume's; the "
	       "design in brackets)\n");
	for (r = 0; r < 3; r++) {
		printf("  %5u Hz %s     50 Hz           150 Hz          1 kHz           6 kHz"
		       "           12 kHz\n", rates[r], chs[r] == 1 ? "mono  " : "stereo");
		for (v = 0; v < 5; v++) {
			printf("    volume %3u", vols[v]);
			for (h = 0; h < 5; h++) {
				if (hz[h] >= rates[r] / 2.0) {
					printf("    (above Nyquist)");
					continue;
				}
				m = measure(rates[r], chs[r], vols[v], hz[h]) - vol_db(vols[v]);
				d = design_db(rates[r], vols[v], hz[h]);
				e = fabs(m - d);
				if (e > worst)
					worst = e;
				if (hz[h] == 1000 && fabs(m) > worst1k)
					worst1k = fabs(m);
				printf("  %6.2f (%5.2f)", m, d);
			}
			printf("\n");
		}
	}
	printf("response: worst difference from the design %.3f dB, 1 kHz worst %.3f dB from the "
	       "plain volume\n", worst, worst1k);
	CHECK(worst <= 0.5, "every measured gain within 0.5 dB of the design (worst %.3f dB)", worst);
	CHECK(worst1k <= 0.2, "1 kHz within 0.2 dB of the plain volume (worst %.3f dB)", worst1k);
	d = design_db(44100, 1, 50);
	CHECK(d > 9.5 && d < 10.0 && design_db(44100, 1, 20) > 9.9,
	      "volume 1: about +10 dB bass (50 Hz %.2f dB, 20 Hz %.2f dB)", d, design_db(44100, 1, 20));
	d = design_db(44100, 1, 15000);
	CHECK(d > 3.8 && d <= 4.0, "volume 1: about +4 dB treble (15 kHz %.2f dB)", d);
}

/* the cascade's impulse response (double, the fixed point coefficients) */
static void impulse(const struct aud_loud *f, double *h, uint32_t n)
{
	struct model m;
	uint32_t i;

	memset(&m, 0, sizeof(m));
	model_coefs(&m, f);
	for (i = 0; i < n; i++)
		h[i] = model_cascade(&m, 0, i ? 0 : 1);
}

#define CLIP_N 9600U			/* 0.2 s at 48 kHz, longer than any filter's ringing */

/* one signal through at constant volume: the output peak over the input peak, and
 * the largest difference from the double model in LSB */
static void clip_run(uint32_t rate, uint32_t vol, uint32_t n, double *peak_ratio, double *err)
{
	struct aud_loud f;
	struct model m;
	uint32_t i, g = aud_gain(vol), pin = 0, pout = 0;
	double e;

	memset(&f, 0, sizeof(f));
	memset(&m, 0, sizeof(m));
	aud_loud_set(&f, 1);
	aud_loud_start(&f, rate);
	aud_loud_coefs(&f, vol);
	model_coefs(&m, &f);
	*err = 0;
	for (i = 0; i < n; i += BLK) {
		uint32_t b = n - i < BLK ? n - i : BLK;

		aud_loud_convert(&f, out, in + i * 2, b, 2, g, g, vol);
		e = model_block(&m, out, in + i * 2, b, 2, g, g);
		if (e > *err)
			*err = e;
		for (uint32_t k = 0; k < b * 2; k++) {
			if ((uint32_t)abs(in[i * 2 + k]) > pin)
				pin = (uint32_t)abs(in[i * 2 + k]);
			if ((uint32_t)abs(out[k]) > pout)
				pout = (uint32_t)abs(out[k]);
		}
	}
	*peak_ratio = (double)pout / pin;
}

static void test_clipping(void)
{
	static const double sines[] = { 20, 50, 100, 150, 300, 1000, 3000, 6000, 9000, 12000, 15000,
					20000 };
	static const double squares[] = { 20, 50, 100, 150, 300, 1000, 3000 };
	static double h[CLIP_N];
	struct aud_loud f;
	uint32_t r, v, i, s, signals = 0, over = 0, wv = 0, wr = 0, ev = 0, er = 0;
	double pr, e, worst = 0, worst_err = 0, worst_rel = 0, below = 0;

	memset(&f, 0, sizeof(f));
	for (r = 0; r < N_RATES; r++) {
		uint32_t rate = all_rates[r];

		for (v = 1; v <= 100; v++) {
			double lim = aud_gain(v) / 32768.0;

			for (s = 0; s < 12 + 7 + 2; s++) {
				if (s < 12) {
					if (sines[s] >= rate / 2.0)
						continue;
					for (i = 0; i < CLIP_N; i++) {
						double x = sin(2 * M_PI * sines[s] * i / rate);

						in[2 * i] = (int16_t)(x >= 0 ? lrint(32767 * x) : lrint(32768 * x));
						in[2 * i + 1] = (int16_t)-in[2 * i] - (in[2 * i] == -32768);
					}
				} else if (s < 19) {
					uint32_t per = (uint32_t)lrint(rate / squares[s - 12]);

					for (i = 0; i < CLIP_N; i++) {
						in[2 * i] = (int16_t)((i % per) < per / 2 ? 32767 : -32768);
						in[2 * i + 1] = (int16_t)(-1 - in[2 * i]);
					}
				} else if (s == 19) {
					for (i = 0; i < CLIP_N * 2; i++)
						in[i] = noise16();
				} else {
					/* the worst case: x[n] = sign(h[N - 1 - n]) at full scale */
					aud_loud_start(&f, rate);
					aud_loud_coefs(&f, v);
					impulse(&f, h, CLIP_N);
					for (i = 0; i < CLIP_N; i++) {
						in[2 * i] = (int16_t)(h[CLIP_N - 1 - i] >= 0 ? 32767 : -32768);
						in[2 * i + 1] = (int16_t)(-1 - in[2 * i]);
					}
				}
				signals++;
				clip_run(rate, v, CLIP_N, &pr, &e);
				if (pr > 1.0)
					over++;
				if (pr > worst) {
					worst = pr;
					wv = v;
					wr = rate;
				}
				if (v < 100 && pr / lim > worst_rel)
					worst_rel = pr / lim;
				if (v < 100 && pr > below)
					below = pr;
				if (e > worst_err) {
					worst_err = e;
					ev = v;
					er = rate;
				}
			}
		}
	}
	CHECK(!over, "%u full scale signals (sines 20 Hz..20 kHz, squares 20 Hz..3 kHz, white noise, "
	      "each filter's worst case), every volume 1..100, every rate 8000..48000: the output "
	      "peak never above the input's (%u above; highest ratio %.4f at volume %u, %u Hz)",
	      signals, over, worst, wv, wr);
	CHECK(worst_err < 1.0, "every sample within 1 LSB of the double model: no wrap, no clamp "
	      "(worst %.3f LSB at volume %u, %u Hz)", worst_err, ev, er);
	CHECK(below < 0.97, "below volume 100 the output peak at most 0.97 of the input's (%.4f)",
	      below);
	printf("no clipping: %u signals; highest output peak / input peak %.4f (volume %u, %u Hz), "
	       "below volume 100 %.4f; the highest peak over the volume's own gain %.4f (%.2f dB "
	       "of boost on a full scale peak); worst difference from the double model %.3f "
	       "LSB\n", signals, worst, wv, wr, below, worst_rel, 20 * log10(worst_rel), worst_err);
}

/* volume changes between blocks (jumps and steps) with full scale noise and
 * squares: the coefficients of the louder end; against the model, peaks */
static void test_volume_jumps(void)
{
	struct aud_loud f;
	struct model m;
	uint32_t r, i, b, vol, prev, g0, g1, cv, pout = 0;
	double e, worst = 0;

	for (r = 0; r < N_RATES; r++) {
		memset(&f, 0, sizeof(f));
		memset(&m, 0, sizeof(m));
		aud_loud_set(&f, 1);
		aud_loud_start(&f, all_rates[r]);
		prev = 100;
		for (b = 0; b < 3000; b++) {
			vol = rnd(3) ? (rnd(2) ? 1 + rnd(100) : 100) : (prev > 1 ? prev - 1 : 2);
			if (rnd(4) == 0)
				vol = prev < 100 ? prev + 1 : 99;
			g0 = aud_gain(prev);
			g1 = aud_gain(vol);
			cv = vol > prev ? vol : prev;
			for (i = 0; i < BLK; i++) {
				if (b & 64) {
					in[2 * i] = noise16();
					in[2 * i + 1] = noise16();
				} else {
					in[2 * i] = (int16_t)(((b * BLK + i) / 37) & 1 ? 32767 : -32768);
					in[2 * i + 1] = (int16_t)(-1 - in[2 * i]);
				}
			}
			aud_loud_convert(&f, out, in, BLK, 2, g0, g1, cv);
			model_coefs(&m, &f);
			e = model_block(&m, out, in, BLK, 2, g0, g1);
			if (e > worst)
				worst = e;
			for (i = 0; i < BLK * 2; i++)
				if ((uint32_t)abs(out[i]) > pout)
					pout = (uint32_t)abs(out[i]);
			prev = vol;
		}
	}
	CHECK(worst < 1.0 && pout <= 32768, "volume jumps and steps between blocks with full scale "
	      "noise and squares, every rate: within 1 LSB of the model (worst %.3f), peak %u",
	      worst, pout);
	printf("volume jumps: worst difference from the model %.3f LSB, output peak %u of 32768\n",
	       worst, pout);
}

static void test_stability(void)
{
	static const uint32_t vols[] = { 100, 60, 1 };
	struct aud_loud f;
	struct model m;
	uint32_t i, k, v, quiet = 1, settle, slow = 0, clear = 1;
	double e, drift = 0;
	int32_t smax = 0;

	/* unity gain with the shelves of each volume: the filters' own low level
	 * behaviour, not hidden by the volume */
	for (v = 0; v < 3; v++) {
		memset(&f, 0, sizeof(f));
		memset(&m, 0, sizeof(m));
		aud_loud_set(&f, 1);
		aud_loud_start(&f, 48000);
		memset(in, 0, BLK * 4);
		for (i = 0; i < 48000 * 60 / BLK; i++) {		/* 60 s of silence */
			aud_loud_convert(&f, out, in, BLK, 2, AUD_GAIN_UNITY, AUD_GAIN_UNITY, vols[v]);
			for (k = 0; k < BLK * 2; k++)
				if (out[k] != 1)
					quiet = 0;
		}
		model_coefs(&m, &f);
		for (i = 0; i < 48000 * 60 / BLK; i++) {		/* 60 s of +-3 LSB noise */
			for (k = 0; k < BLK * 2; k++)
				in[k] = (int16_t)((int32_t)rnd(7) - 3);
			aud_loud_convert(&f, out, in, BLK, 2, AUD_GAIN_UNITY, AUD_GAIN_UNITY, vols[v]);
			e = model_block(&m, out, in, BLK, 2, AUD_GAIN_UNITY, AUD_GAIN_UNITY);
			if (e > drift)
				drift = e;
		}
		memset(in, 0, BLK * 4);
		settle = 0;
		for (i = 0; i < 48000 * 10 / BLK; i++) {		/* then 10 s of silence */
			aud_loud_convert(&f, out, in, BLK, 2, AUD_GAIN_UNITY, AUD_GAIN_UNITY, vols[v]);
			for (k = 0; k < BLK * 2; k++)
				if (out[k] != 1)
					settle = (i + 1) * BLK;
		}
		if (settle > 48000 / 10)
			slow = settle;
		for (k = 0; k < 2; k++)
			for (i = 0; i < 2; i++)
				for (uint32_t j = 0; j < 2; j++)
					if (abs(f.s[k][i][j]) > smax)
						smax = abs(f.s[k][i][j]);
		aud_loud_start(&f, 48000);
		for (k = 0; k < 2; k++)
			for (i = 0; i < 2; i++)
				for (uint32_t j = 0; j < 2; j++)
					if (f.s[k][i][j])
						clear = 0;
	}
	CHECK(quiet, "60 s of silence (shelves of volumes 100, 60, 1, unity gain): every output "
	      "sample 1 (0 -> 1)");
	CHECK(drift < 1.0, "60 s of +-3 LSB noise: within 1 LSB of the double model all along, no "
	      "drift (worst %.3f LSB)", drift);
	CHECK(!slow, "then silence: the output all 1 again within 0.1 s (%u frames); the state "
	      "left at most %d (Q11, %.4f LSB)", slow, smax, smax / 2048.0);
	CHECK(clear, "a new source clears the filters' state");
	printf("stability: noise against the model %.3f LSB; after it, silence: state left at most "
	       "%d / 2048 LSB\n", drift, smax);
}

/* switching on and off while a 60 Hz sine plays at volume 40 (bass +6.1 dB): the
 * largest step between two output samples around each switch, against the same
 * change of level by the volume ramp (40 -> 52 -> 40, 6 dB) and the steady sine's */
static int32_t switch_run(uint32_t loud, int32_t *steady)
{
	struct aud_loud f;
	uint32_t i, b, v0, v1, n = 44100 * 2;
	int32_t d, last = 0, at = 0;

	memset(&f, 0, sizeof(f));
	aud_loud_start(&f, 44100);
	for (b = 0; b < n / BLK; b++) {
		v0 = v1 = 40;
		if (loud) {
			if (b == 200)
				aud_loud_set(&f, 1);
			if (b == 400)
				aud_loud_set(&f, 0);
		} else {
			v0 = b > 200 && b <= 400 ? 52 : 40;
			v1 = b >= 200 && b < 400 ? 52 : 40;
		}
		aud_loud_convert(&f, out, in + b * BLK * 2, BLK, 2, aud_gain(v0), aud_gain(v1), 40);
		for (i = 0; i < BLK; i++) {
			d = abs(out[2 * i] - last);
			last = out[2 * i];
			if (b == 0)
				continue;
			if (b == 200 || b == 201 || b == 400 || b == 401) {
				if (d > at)
					at = d;
			} else if (d > *steady) {
				*steady = d;
			}
		}
	}
	return at;
}

static void test_switch(void)
{
	uint32_t i;
	int32_t steady_l = 0, steady_v = 0, sw, vs;

	for (i = 0; i < 44100 * 2; i++)
		in[2 * i] = in[2 * i + 1] = (int16_t)lrint(20000 * sin(2 * M_PI * 60 * i / 44100.0));
	sw = switch_run(1, &steady_l);
	vs = switch_run(0, &steady_v);
	CHECK(sw <= vs + vs / 10, "switching loudness on and off while playing: the largest step "
	      "between samples %d, the same level change by the volume ramp %d (steady %d)", sw, vs,
	      steady_l);
	printf("switch: 60 Hz sine at volume 40, largest step between two samples at the switches "
	       "%d, at a 6 dB volume ramp %d, steady (boosted) %d\n", sw, vs, steady_l);
}

static double now_s(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

static void test_cost(void)
{
	struct aud_loud f;
	uint32_t i, b, n = 44100 * 20;
	double t0, t_on, t_off;
	static int16_t blk[BLK * 2];
	volatile int16_t sink = 0;

	for (i = 0; i < BLK * 2; i++)
		blk[i] = noise16();
	memset(&f, 0, sizeof(f));
	aud_loud_set(&f, 1);
	aud_loud_start(&f, 44100);
	t0 = now_s();
	for (b = 0; b < n / BLK; b++) {
		aud_loud_convert(&f, out, blk, BLK, 2, 16000, 16000, 50);
		sink ^= out[b & 255];
	}
	t_on = now_s() - t0;
	t0 = now_s();
	for (b = 0; b < n / BLK; b++) {
		aud_convert(out, blk, BLK, 2, 16000, 16000);
		sink ^= out[b & 255];
	}
	t_off = now_s() - t0;
	printf("cost on the host (-O1): 20 s of 44100 Hz stereo, loudness on %.1f ms (%.1f ns per "
	       "frame), off %.1f ms (%.1f ns per frame); %.3f %% of real time on\n", t_on * 1e3,
	       t_on * 1e9 / n, t_off * 1e3, t_off * 1e9 / n, t_on / 20 * 100);
	(void)sink;
}

int main(void)
{
	test_off();
	test_coefs();
	test_response();
	test_clipping();
	test_volume_jumps();
	test_stability();
	test_switch();
	test_cost();
	printf("host_loud: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
