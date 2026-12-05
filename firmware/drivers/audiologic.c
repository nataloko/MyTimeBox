/*
 * audiologic.c: pure logic of the audio path (no hardware), host tested by
 * test/host_audio_units.c; the sample rate computation also against the
 * vendor machine code run in a Thumb interpreter (test/check_dacsr.py).
 *
 * Evidence: disassembly of analysis/files/04_PROG.bin (Thumb,
 * --adjust-vma=0x200000) and boot0.bin (--adjust-vma=0x800000); the
 * Ghidra decompile of hw_dac_calc_divider 0x22E1DC and
 * hw_dac_write_divider 0x22E15E is wrong in places, the disassembly is
 * what this follows.
 *
 * Sample rate (vendor hw_dac_set_samplerate 0x22E04A):
 *   asic = (4 * PLL[5:0] + 180) MHz / (PLL[30:27] + 1)   (0x23E3C4; the
 *          unit's PLL 0x0802000F gives 120 MHz)
 *   for each oversample ratio osr of the table 0x2BCABC {256, 272, 264,
 *   248, 240, 136, 128, 120}: reduce asic / (rate * osr) by the GCD
 *   (0x22DF88) to num / den, doubled if num is odd (0x22DFCC); exact when
 *   num < 0xFFFF; otherwise the error of a scaled fraction (0x22DFE8..).
 *   The first ratio with error 0 wins (0x22E21E). num / den are only
 *   stored on the exact path, so for a rate without one (or whose error 0
 *   comes from the scaled path) the vendor programs stale values:
 *   aud_sr_calc refuses such a rate.
 *   "set sr" = asic / num * den / osr (0x22E240..0x22E24E), logged by the
 *   vendor next to "dac sr" (stock log: 0x5622 both for 22050 Hz).
 *   Both num and den x10 if both stay <= 0xFFFF (0x22E088..0x22E09E),
 *   0x400028 = den << 16 | num, 0x40002C [15:0] = (0x10000 - num) >> 1
 *   (0x22E160..0x22E186), 0x4000D4 [20:18] = table index (0x22E0A8..),
 *   0x40002C [31:24] = asic / 120 MHz - 1 (0x22E2EC..0x22E336).
 */
#include "audio.h"

/* PROG 0x2BCABC, u16[8], copied to the stack by 0x22E1E6 (check.py) */
const uint16_t aud_osr_table[AUD_OSR_N] __attribute__((used)) = {
	256, 272, 264, 248, 240, 136, 128, 120,
};

/* PROG 0x2A2040, u16[17]: the vendor volume steps (Q10, 1024 = unity,
 * about 2 dB apart; 05-audio.md 4.4), checked by check.py; the volume
 * curve up to settings version 8, kept for aud_vol_from_v8 */
const uint16_t aud_vol_table[17] __attribute__((used)) = {
	0, 10, 21, 45, 65, 81, 102, 129, 162, 204, 257, 324, 408, 513, 646, 813, 1024,
};

/* PROG 0x2BCA5C, the 0x4000C0 [24:20] codes of hw_dac_set_out_gain
 * 0x22DC4A (copied to the stack from literal 0x22DDF0 - 8); the vendor
 * always uses index 5 = 0x10 (aud_pcm_dac_open_hw 0x23F74C) */
const uint8_t aud_gain_codes[8] __attribute__((used)) = {
	0x00, 0x18, 0x14, 0x12, 0x11, 0x10, 0x00, 0x00,
};

uint32_t aud_asic_hz(uint32_t pll)
{
	/* 0x23E3C4: lsls 26 / lsrs 24 = [5:0] * 4; + 180; * 1000000 (literal
	 * 0x23E4C8); lsls 1 / lsrs 28 = [30:27]; + 1; rt_udiv */
	return ((pll & 0x3FU) * 4U + 180U) * 1000000U / (((pll << 1) >> 28) + 1U);
}

/* hw_clk_gcd 0x22DF88 (a = r0, b = r1) */
static uint32_t gcd(uint32_t a, uint32_t b)
{
	uint32_t r;

	if (b == a || !b)
		return b;
	for (;;) {
		r = a - a / b * b;
		if (!r)
			return b;
		a = b;
		b = r;
	}
}

/* hw_clk_fraction_approx 0x22DFAC: the error; num / den are stored only
 * on the exact path (0x22DFD4..0x22DFE0), the scaled path can also give
 * 0 without storing them (*stored says which) */
static uint32_t fraction(uint32_t asic, uint32_t target, uint32_t *num, uint32_t *den,
			 uint32_t *stored)
{
	uint32_t g = gcd(asic, target), d, n, k, e;

	if (!g)
		return 0xFFFFFFFFU;
	d = target / g;
	n = asic / g;
	if (n & 1) {
		n <<= 1;
		d <<= 1;
	}
	*stored = 0;
	if (n < 0xFFFF) {
		*num = n;
		*den = d;
		*stored = 1;
		return 0;
	}
	k = (n >> 16) + 1;
	d /= k;
	n /= k;
	if (n & 1) {
		d--;
		n--;
	}
	if (!n)
		return 0xFFFFFFFFU;	/* the vendor would divide by 0 here */
	e = asic / n * d;
	return e > target ? e - target : target - e;
}

int aud_sr_calc(uint32_t asic, uint32_t rate, struct aud_sr *r)
{
	uint32_t i, e, best = 0xFFFFFFFFU, num = 0, den = 0, stored = 0, best_stored = 0;

	r->asic_hz = asic;
	r->rate = rate;
	r->idx = 0;
	r->osr = aud_osr_table[0];
	r->num = r->den = r->num_w = r->den_w = r->set_sr = 0;
	r->r28 = r->r2c_lo = 0;
	r->src_div = asic / AUD_SRC_HZ;
	if (r->src_div >= 1)
		r->src_div--;
	if (!rate || !asic) {
		r->err = best;
		return -1;
	}
	for (i = 0; i < AUD_OSR_N; i++) {
		e = fraction(asic, rate * aud_osr_table[i], &num, &den, &stored);
		if (e < best) {
			best = e;
			best_stored = stored;
			r->idx = i;
			r->osr = aud_osr_table[i];
		}
		if (!best)
			break;
	}
	r->err = best;
	if (best || !best_stored)
		return -1;
	r->num = num;
	r->den = den;
	r->set_sr = asic / num * den / r->osr;
	r->num_w = num;
	r->den_w = den;
	if (num * 10U <= 0xFFFFU && den * 10U <= 0xFFFFU) {
		r->num_w = num * 10U;
		r->den_w = den * 10U;
	}
	r->r28 = r->den_w << 16 | r->num_w;
	r->r2c_lo = ((0x10000U - r->num_w) >> 1) & 0xFFFFU;
	return 0;
}

/* the vendor curve: Q10, linear between the 17 steps */
static uint32_t gain_v8(uint32_t vol)
{
	uint32_t pos, i, f;

	if (vol >= 100)
		return aud_vol_table[16];
	pos = vol * 16U * 256U / 100U;		/* table position, Q8 */
	i = pos >> 8;
	f = pos & 0xFF;
	return aud_vol_table[i] + (((uint32_t)(aud_vol_table[i + 1] - aud_vol_table[i]) * f) >> 8);
}

#define STEP_DOWN_Q32 0xF1ADF93DU	/* 10^(-0.5 / 20) x 2^32: one volume step down */

uint32_t aud_gain(uint32_t vol)
{
	uint32_t g = 1U << 30;		/* Q30, unity at volume 100 */

	if (!vol)
		return 0;
	for (; vol < 100; vol++)
		g = (uint32_t)((uint64_t)g * STEP_DOWN_Q32 >> 32);
	return (g + (1U << 14)) >> 15;
}

uint32_t aud_vol_from_v8(uint32_t old)
{
	uint32_t g, v = 1;

	if (!old)
		return 0;
	g = gain_v8(old) << 5;		/* Q15 */
	/* the nearest in dB: past the geometric mean of two neighbours */
	while (v < 100 && g * g > aud_gain(v) * aud_gain(v + 1))
		v++;
	return v;
}

void aud_convert(int16_t *out, const int16_t *in, uint32_t frames, uint32_t channels,
		 uint32_t g0, uint32_t g1)
{
	/* Q15 gain with 15 more bits of fraction: at most 2^30, and the
	 * truncated step never carries it past g1, so the gain stays within
	 * 0..AUD_GAIN_UNITY and a sample times it within int32 */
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
	/* vendor feeder 0x80254C..0x802562: every 0 sample becomes 1 */
	for (i = 0; i < frames * 2; i++)
		if (!out[i])
			out[i] = 1;
}

/* ---- loudness compensation (plan 21, README "Loudness (plan 21)") ------------------ */

/* Each shelf is a state variable filter (A. Simper's trapezoidal SVF) with
 * fixed poles at f0, Q 0.707, whose band pass (v1) and low pass (v2) outputs
 * are mixed by the volume: low shelf v0 + sqrt 2 (sqrt V - 1) v1 + (V - 1) v2,
 * high shelf V v0 + sqrt 2 (sqrt V - V) v1 + (1 - V) v2, V the boost (V = 1:
 * the sample passes through). |H|^2 = (V^2 f0^4 + f^4) / (f0^4 + f^4) for the
 * low shelf (f and f0 swapped for the high one): monotonic, from V to 1. The
 * filters' state does not depend on V, so a volume change only changes the
 * mix: the output is at once the new response to the whole past input, with
 * no transient, and its peak stays within the new response's bound. */

#define ONE_Q30    (1LL << 30)
#define PI_Q30     3373259426LL		/* pi x 2^30 */
#define SQRT2_Q30  1518500250LL		/* sqrt 2 x 2^30 = 1 / Q */
/* one volume step down from 100 raises V and sqrt V by these, Q30: 10 / 99 dB
 * per step for the bass (+10 dB at volume 1), 4 / 99 dB for the treble (+4 dB) */
static const int32_t loud_step[AUD_LOUD_N][2] = {
	{ 1086301489, 1080003399 },	/* 10^(10 / 99 / 20), 10^(10 / 99 / 40) */
	{ 1078748170, 1076242086 },	/* 10^(4 / 99 / 20), 10^(4 / 99 / 40) */
};
static const uint32_t loud_hz[AUD_LOUD_N] = { AUD_LOUD_BASS_HZ, AUD_LOUD_TREBLE_HZ };

#define LOUD_SHIFT 11			/* extra fraction bits of the filters' samples */

static int64_t mul_q30(int64_t a, int64_t b)
{
	return (a * b + (1 << 29)) >> 30;
}

/* sin and cos of x (Q30, 0 <= x <= pi / 2) by their series, int64: every term
 * and product stays below 2^62 */
static void sincos_q30(int64_t x, int64_t *s, int64_t *c)
{
	int64_t x2 = mul_q30(x, x), ts = x, tc = ONE_Q30;
	int32_t k;

	*s = ts;
	*c = tc;
	for (k = 1; k < 12; k++) {
		ts = -mul_q30(ts, x2) / ((2 * k) * (2 * k + 1));
		tc = -mul_q30(tc, x2) / ((2 * k - 1) * (2 * k));
		*s += ts;
		*c += tc;
	}
}

/* The SVF coefficients of a shelf at the rate, Q30. With g = tan(pi f0 / rate),
 * s and c the sin and cos of pi f0 / rate: a1 = 1 / (1 + g (g + sqrt 2)) =
 * c^2 / (1 + sqrt 2 s c), a2 = g a1 = s c / (..), a3 = g a2 = s^2 / (..): no
 * division by a small c, all within 0..1. f0 at 0.45 x rate or above: none
 * (a3 = 0 marks it; the shelf passes the sample through). */
static void shelf_poles(int32_t *a, uint32_t f0, uint32_t rate)
{
	int64_t s, c, d;

	a[0] = a[1] = a[2] = 0;
	if (f0 * 20U >= rate * 9U)
		return;
	sincos_q30(PI_Q30 * f0 / rate, &s, &c);
	d = ONE_Q30 + mul_q30(SQRT2_Q30, mul_q30(s, c));
	a[0] = (int32_t)((c * c + d / 2) / d);
	a[1] = (int32_t)((s * c + d / 2) / d);
	a[2] = (int32_t)((s * s + d / 2) / d);
}

/* The mix of a shelf at the volume, Q29: m0 v0 + m1 v1 + m2 v2 */
static void shelf_mix(int32_t *m, uint32_t high, uint32_t vol, uint32_t on)
{
	int64_t v = ONE_Q30, r = ONE_Q30;
	uint32_t i;

	for (i = vol; i < 100 && on; i++) {
		v = mul_q30(v, loud_step[high][0]);
		r = mul_q30(r, loud_step[high][1]);
	}
	if (!high) {
		m[0] = 1 << 29;
		m[1] = (int32_t)(mul_q30(SQRT2_Q30, r - ONE_Q30) >> 1);
		m[2] = (int32_t)((v - ONE_Q30) >> 1);
	} else {
		m[0] = (int32_t)(v >> 1);
		m[1] = (int32_t)(mul_q30(SQRT2_Q30, r - v) >> 1);
		m[2] = (int32_t)((ONE_Q30 - v) >> 1);
	}
}

static void loud_clear(struct aud_loud *f)
{
	int32_t *p = &f->s[0][0][0];
	uint32_t i;

	for (i = 0; i < sizeof(f->s) / sizeof(f->s[0][0][0]); i++)
		p[i] = 0;
}

void aud_loud_set(struct aud_loud *f, uint32_t on)
{
	f->want = on ? 1U : 0U;
}

void aud_loud_start(struct aud_loud *f, uint32_t rate)
{
	loud_clear(f);
	f->on = f->want;
	f->rate = rate;
}

void aud_loud_coefs(struct aud_loud *f, uint32_t vol)
{
	uint32_t i;

	if (!vol)
		vol = 1;			/* silent anyway: the boosts of volume 1 */
	if (vol > 100)
		vol = 100;
	if (f->c_rate != f->rate) {
		for (i = 0; i < AUD_LOUD_N; i++)
			shelf_poles(f->a[i], loud_hz[i], f->rate);
		f->c_rate = f->rate;
		f->c_vol = 0;
	}
	if (f->c_vol == vol)
		return;
	for (i = 0; i < AUD_LOUD_N; i++)
		shelf_mix(f->m[i], i, vol, f->a[i][2] != 0);
	f->c_vol = vol;
}

/* The inner loops in ARM state: Thumb-1 has no 32 x 32 -> 64 bit multiply
 * (SMULL / SMLAL), its library call would cost several times more. A block
 * goes through in pieces of LOUD_CHUNK samples per channel, one pass per
 * shelf, so each pass keeps its coefficients and state in registers. */
#ifdef __thumb__
#define LOUD_INLINE __attribute__((always_inline, target("arm")))
#define LOUD_ARM    __attribute__((noinline, target("arm"), optimize("O2")))	/* inlined, it would be Thumb */
#else
#define LOUD_INLINE __attribute__((always_inline))
#define LOUD_ARM    __attribute__((noinline))
#endif
#define LOUD_CHUNK 32U

/* One shelf over n samples in place; st = its two integrators. Bounds: the
 * input is at most 2^26 (full scale, Q11) and every signal in here is a
 * fixed filter of it whose impulse response sums (in magnitude) to at most
 * 4.2 (the whole cascade at volume 1, host_loud.c), so all values stay below
 * 2^29, every product below 2^60 and every sum below 2^62: no clamp needed. */
static inline LOUD_INLINE void shelf_pass(int32_t *buf, uint32_t n, const int32_t *a,
					  const int32_t *m, int32_t *st, uint32_t high)
{
	int32_t a0 = a[0], a1 = a[1], a2 = a[2], m0 = m[0], m1 = m[1], m2 = m[2];
	int32_t s0 = st[0], s1 = st[1], v0, v1, v2, v3;
	uint32_t i;

	for (i = 0; i < n; i++) {
		v0 = buf[i];
		v3 = v0 - s1;
		v1 = (int32_t)(((int64_t)a0 * s0 + (int64_t)a1 * v3 + (1 << 29)) >> 30);
		v2 = s1 + (int32_t)(((int64_t)a1 * s0 + (int64_t)a2 * v3 + (1 << 29)) >> 30);
		s0 = 2 * v1 - s0;
		s1 = 2 * v2 - s1;
		/* the mix truncated: its bias is 1 / 4096 of an output LSB at most */
		if (high)
			buf[i] = (int32_t)(((int64_t)m0 * v0 + (int64_t)m1 * v1 + (int64_t)m2 * v2) >> 29);
		else
			buf[i] = v0 + (int32_t)(((int64_t)m1 * v1 + (int64_t)m2 * v2) >> 29);
	}
	st[0] = s0;
	st[1] = s1;
}

/* n (at most LOUD_CHUNK) frames: the shelves, then the gain g (Q15 with 15
 * more bits, + dg per frame) and the fade (the filtered share w, same form, +
 * dw per frame; no fade: w = 1 << 30, dw = 0), rounded, within int16 */
static LOUD_ARM void loud_run(struct aud_loud *f, int16_t *out, const int16_t *in, uint32_t n,
			      uint32_t channels, int32_t g, int32_t dg, int32_t w, int32_t dw)
{
	int32_t buf[LOUD_CHUNK], x, y, gi, wi, o;
	uint32_t i, ch;

	for (ch = 0; ch < channels; ch++) {
		for (i = 0; i < n; i++)
			buf[i] = (int32_t)in[i * channels + ch] << LOUD_SHIFT;
		shelf_pass(buf, n, f->a[0], f->m[0], f->s[ch][0], 0);
		if (f->a[1][2])
			shelf_pass(buf, n, f->a[1], f->m[1], f->s[ch][1], 1);
		gi = g;
		wi = w;
		for (i = 0; i < n; i++) {
			y = buf[i];
			if (dw) {
				x = (int32_t)in[i * channels + ch] << LOUD_SHIFT;
				y = x + (int32_t)(((int64_t)(y - x) * (wi >> 15)) >> 15);
				wi += dw;
			}
			o = (int32_t)(((int64_t)y * (gi >> 15) + (1 << (14 + LOUD_SHIFT))) >>
				      (15 + LOUD_SHIFT));
			out[i * 2 + ch] = (int16_t)(o > 32767 ? 32767 : o < -32768 ? -32768 : o);
			gi += dg;
		}
	}
	if (channels == 1)
		for (i = 0; i < n; i++)
			out[i * 2 + 1] = out[i * 2];
}

void aud_loud_convert(struct aud_loud *f, int16_t *out, const int16_t *in, uint32_t frames,
		      uint32_t channels, uint32_t g0, uint32_t g1, uint32_t vol)
{
	/* the gain ramp as aud_convert's */
	int32_t g = (int32_t)(g0 << 15), dg, w = 1 << 30, dw = 0;
	uint32_t i, n;

	if (!f->on && !f->want) {
		aud_convert(out, in, frames, channels, g0, g1);
		return;
	}
	if (!frames)
		return;
	dg = ((int32_t)(g1 << 15) - g) / (int32_t)frames;
	if (f->want != f->on) {
		/* switched while playing: one block's cross fade between the plain
		 * and the filtered samples (as long as a volume ramp) */
		dw = (1 << 30) / (int32_t)frames;
		if (f->want) {
			loud_clear(f);
			w = 0;
		} else {
			dw = -dw;
		}
		f->on = f->want;
	}
	aud_loud_coefs(f, vol);
	for (i = 0; i < frames; i += n) {
		n = frames - i < LOUD_CHUNK ? frames - i : LOUD_CHUNK;
		loud_run(f, out + i * 2, in + i * channels, n, channels, g, dg, w, dw);
		g += dg * (int32_t)n;
		w += dw * (int32_t)n;
	}
	for (i = 0; i < frames * 2; i++)
		if (!out[i])
			out[i] = 1;
}

void aud_silence(int16_t *out, uint32_t frames)
{
	uint32_t i;

	/* the vendor's underrun fill (mem_fill32 0x802458 with 0) after the
	 * 0 -> 1 pass */
	for (i = 0; i < frames * 2; i++)
		out[i] = 1;
}

/* ---- ring of DMA blocks ---------------------------------------------------------- */

#define BARRIER() __asm__ volatile("" ::: "memory")

void aud_ring_init(struct aud_ring *q, uint8_t *mem, uint32_t nblk, const uint8_t *silence)
{
	q->mem = mem;
	q->silence = silence;
	q->nblk = nblk;
	q->head = q->tail = 0;
	q->inflight = AUD_INFLIGHT_NONE;
	q->stop_when_empty = 0;
	q->done = q->underruns = q->stopped = 0;
}

uint32_t aud_ring_queued(const struct aud_ring *q)
{
	return q->head - q->tail;
}

uint32_t aud_ring_free(const struct aud_ring *q)
{
	return q->nblk - aud_ring_queued(q);
}

static uint8_t *block(const struct aud_ring *q, uint32_t n)
{
	return q->mem + (n % q->nblk) * AUDIO_BLOCK_BYTES;
}

uint8_t *aud_ring_slot(struct aud_ring *q)
{
	return block(q, q->head);
}

void aud_ring_push(struct aud_ring *q)
{
	BARRIER();			/* the block's bytes before the count */
	q->head = q->head + 1;
}

void aud_ring_flush(struct aud_ring *q)
{
	q->head = q->tail + (q->inflight == AUD_INFLIGHT_RING ? 1U : 0U);
}

const uint8_t *aud_ring_start(struct aud_ring *q)
{
	q->stopped = 0;
	if (q->head == q->tail) {
		q->inflight = AUD_INFLIGHT_NONE;
		return 0;
	}
	q->inflight = AUD_INFLIGHT_RING;
	return block(q, q->tail);
}

const uint8_t *aud_ring_done(struct aud_ring *q)
{
	if (q->inflight == AUD_INFLIGHT_NONE)
		return 0;
	if (q->inflight == AUD_INFLIGHT_RING)
		q->tail = q->tail + 1;
	q->done = q->done + 1;
	if (q->head != q->tail) {
		q->inflight = AUD_INFLIGHT_RING;
		return block(q, q->tail);
	}
	if (q->stop_when_empty) {
		q->inflight = AUD_INFLIGHT_NONE;
		q->stopped = 1;
		return 0;
	}
	q->underruns = q->underruns + 1;
	q->inflight = AUD_INFLIGHT_SILENCE;
	return q->silence;
}

/* ---- misc --------------------------------------------------------------------------- */

uint32_t aud_pa_variant(const uint32_t *mv, uint32_t n)
{
	uint32_t i, sum = 0, lo = 0xFFFFFFFFU, hi = 0;

	if (!n)
		return 0;
	for (i = 0; i < n; i++) {
		sum += mv[i];
		if (mv[i] < lo)
			lo = mv[i];
		if (mv[i] > hi)
			hi = mv[i];
	}
	/* 0x20DD02: mean < 0x5DC || min + 300 < max */
	return sum / n < 0x5DCU || lo + 300U < hi;
}

uint32_t aud_blocks_for_ms(uint32_t ms, uint32_t rate, uint32_t min)
{
	uint32_t frames = (uint32_t)((uint64_t)ms * rate / 1000U);
	uint32_t n = (frames + AUDIO_BLOCK_FRAMES - 1) / AUDIO_BLOCK_FRAMES;

	return n < min ? min : n;
}

/* ---- sound effects gate ---------------------------------------------------------------- */

static const char *const fx_names[AUDIO_FX_N] = { "on", "off", "connect", "disconnect" };

const char *aud_fx_name(uint32_t fx)
{
	return fx < AUDIO_FX_N ? fx_names[fx] : 0;
}

/* the key click setting is the switch; never over an alarm, a stream or any
 * sound that plays (skipped, not queued) */
const char *aud_fx_gate(const struct aud_fx_ctx *c)
{
	if (!c->keyclick)
		return "keyclick off";
	if (c->ring)
		return "alarm ring";
	if (c->pause)
		return "alarm pause";
	if (c->display_off)
		return "display off";
	if (c->stream)
		return "streaming";
	if (c->busy)
		return "busy";
	return 0;
}
