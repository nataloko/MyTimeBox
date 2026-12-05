/*
 * host_audio_units.c: unit tests of the pure audio code on the build host
 * (drivers/audiologic.c, drivers/audio_src.c):
 *   - the DAC sample rate computation: the asic clock, every common rate
 *     exact with "set sr" equal to the rate, the stock log's 22050 Hz =
 *     0x5622 with register values worked out by hand from the
 *     disassembly, the exact identity asic * den = num * rate * osr for
 *     every rate 4000..48000; argv[1] gets vectors for
 *     test/check_dacsr.py, which runs the vendor machine code on them
 *   - the volume curve (0.5 dB per step), the conversion of the old
 *     volumes (vendor table, interpolation), the sample math (full scale
 *     at every gain, ramps), the conversion (gain ramp, mono to stereo,
 *     0 -> 1), silence
 *   - the sine table against the C library, the tone (length, first and
 *     last sample 0, peak, frequency by zero crossings, no step larger
 *     than the sine's own slope plus the ramp's), the beeps, raw PCM
 *   - the block ring: wrap, underrun to silence, drain stop, flush; a
 *     model of a producer and the DMA completion interleaved at random
 *     (every block sent once, in order, never written while in flight);
 *     a timed model of the DMA and a main loop with random latency
 *     (underruns only when the latency exceeds the ring, the DMA never
 *     stops)
 *   - the amplifier pin rule, blocks for a lead in time
 *
 *   host_audio_units <dacsr-vectors.txt>
 * Exit code 0 when everything passes.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

#define PLL_UNIT 0x0802000FU		/* notes 3.6.2: read on the unit at entry */

static uint32_t rng = 12345;

static uint32_t rnd(uint32_t n)
{
	rng = rng * 1103515245U + 12345U;
	return (rng >> 8) % n;
}

/* ---- sample rate -------------------------------------------------------------- */

static const uint32_t rates[] = { 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100,
				  48000 };

static void test_rate(const char *vec_path)
{
	static const uint32_t plls[] = { PLL_UNIT, 0x0000000FU, 0x08020014U, 0x10000000U };
	struct aud_sr r;
	uint32_t i, k, rate, bad = 0, exact = 0;
	FILE *f;

	CHECK(aud_asic_hz(PLL_UNIT) == 120000000U, "asic of 0x0802000f: %u",
	      aud_asic_hz(PLL_UNIT));
	CHECK(aud_asic_hz(0x0000000FU) == 240000000U, "asic of 0x0000000f");
	CHECK(aud_asic_hz(0x7800003FU) == 432000000U / 16U, "asic of [30:27] 15, [5:0] 63");

	/* stock log: "dac sr = 0x00005622, set sr = 0x00005622"; by hand:
	 * 120e6 / (22050 * 256): gcd 38400, 3125 / 147, odd: 6250 / 294,
	 * x10: 62500 / 2940; 0x400028 = 2940 << 16 | 62500; (65536 - 62500)
	 * >> 1 = 1518; source divider 120 MHz / 120 MHz - 1 = 0 */
	CHECK(aud_sr_calc(120000000U, 22050, &r) == 0 && r.set_sr == 0x5622 && r.idx == 0 &&
	      r.osr == 256 && r.num == 6250 && r.den == 294 && r.num_w == 62500 &&
	      r.den_w == 2940 && r.r28 == (2940U << 16 | 62500U) && r.r2c_lo == 1518 &&
	      !r.src_div, "22050 Hz: set sr %#x num %u den %u r28 %#x lo %u", r.set_sr, r.num,
	      r.den, r.r28, r.r2c_lo);
	CHECK(aud_sr_calc(240000000U, 22050, &r) == 0 && r.src_div == 1, "src divider 1 at 240 MHz");
	for (i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
		CHECK(aud_sr_calc(120000000U, rates[i], &r) == 0 && r.set_sr == rates[i] &&
		      !r.err, "%u Hz exact, set sr %u", rates[i], r.set_sr);
	}
	for (rate = 4000; rate <= 48000; rate++) {
		if (aud_sr_calc(120000000U, rate, &r))
			continue;
		exact++;
		if ((uint64_t)r.asic_hz * r.den != (uint64_t)r.num * rate * r.osr ||
		    r.num >= 0xFFFF || (r.num & 1) || r.set_sr != rate || r.num_w > 0xFFFF ||
		    r.den_w > 0xFFFF)
			bad++;
	}
	CHECK(bad == 0, "%u of %u exact rates break asic * den = num * rate * osr", bad, exact);
	printf("sample rate: %u of the 44001 rates 4000..48000 have an exact divider at 120 MHz\n",
	       exact);
	CHECK(aud_sr_calc(120000000U, 0, &r) < 0, "rate 0 refused");

	f = fopen(vec_path, "w");
	if (!f) {
		CHECK(0, "cannot write %s", vec_path);
		return;
	}
	for (k = 0; k < sizeof(plls) / sizeof(plls[0]); k++) {
		for (i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
			int ret = aud_sr_calc(aud_asic_hz(plls[k]), rates[i], &r);

			fprintf(f, "%u %u %d %u %u %u %u %u %u\n", plls[k], rates[i], ret,
				r.err, r.num, r.den, r.idx, r.osr, r.set_sr);
		}
		for (rate = 4000; rate <= 48000; rate += 997) {
			int ret = aud_sr_calc(aud_asic_hz(plls[k]), rate, &r);

			fprintf(f, "%u %u %d %u %u %u %u %u %u\n", plls[k], rate, ret, r.err,
				r.num, r.den, r.idx, r.osr, r.set_sr);
		}
	}
	fclose(f);
}

/* ---- volume, conversion -------------------------------------------------------- */

/* the vendor curve as up to settings version 8, in floating point: linear
 * between the 17 steps of aud_vol_table, the table position in Q8 */
static double old_gain(uint32_t v)
{
	uint32_t pos = v * 16U * 256U / 100U, i = pos >> 8, f = pos & 0xFF;

	if (v >= 100)
		return 1.0;
	return (aud_vol_table[i] + (((uint32_t)(aud_vol_table[i + 1] - aud_vol_table[i]) * f) >> 8)) /
	       1024.0;
}

static double gain_db(uint32_t v)
{
	return 20.0 * log10(aud_gain(v) / (double)AUD_GAIN_UNITY);
}

/* the 0.5 dB curve: the ends, every step, the distance from the ideal */
static void test_curve(void)
{
	uint32_t v, old, want, best, conv_ok = 1;
	double e, worst_step = 0, worst_curve = 0, step, d, bd;

	CHECK(aud_gain(0) == 0 && aud_gain(100) == AUD_GAIN_UNITY && aud_gain(150) == AUD_GAIN_UNITY,
	      "gain ends: 0 silent, 100 and above unity (%u, %u)", aud_gain(0), aud_gain(100));
	for (v = 1; v <= 100; v++) {
		e = fabs(gain_db(v) - (v - 100.0) * 0.5);
		if (e > worst_curve)
			worst_curve = e;
		if (v == 1)
			continue;
		CHECK(aud_gain(v) > aud_gain(v - 1), "gain rising at %u", v);
		step = gain_db(v) - gain_db(v - 1);
		if (fabs(step - 0.5) > worst_step)
			worst_step = fabs(step - 0.5);
	}
	CHECK(worst_step <= 0.1, "every step 0.5 dB within 0.1 dB (worst %.4f dB)", worst_step);
	CHECK(worst_curve <= 0.2, "the curve within 0.2 dB of (v - 100) x 0.5 dB (worst %.4f dB)",
	      worst_curve);
	CHECK(fabs(gain_db(1) + 49.5) <= 0.1, "volume 1 at -49.5 dB (%.3f)", gain_db(1));
	printf("curve: volume 1 gain %u (%.3f dB), worst step error %.4f dB, worst curve error "
	       "%.4f dB\n", aud_gain(1), gain_db(1), worst_step, worst_curve);

	/* settings version 8 and older: each old volume to the nearest in dB */
	for (old = 0; old <= 100; old++) {
		want = 0;
		if (old) {
			d = 20.0 * log10(old_gain(old));
			for (v = 1, best = 1, bd = 1e9; v <= 100; v++)
				if (fabs(gain_db(v) - d) < bd) {
					bd = fabs(gain_db(v) - d);
					best = v;
				}
			want = best;
		}
		if (aud_vol_from_v8(old) != want) {
			CHECK(0, "old volume %u: %u, nearest in dB %u", old, aud_vol_from_v8(old), want);
			conv_ok = 0;
		}
		if (old && !aud_vol_from_v8(old))
			conv_ok = 0;
	}
	CHECK(conv_ok, "every old volume 0..100 to the nearest gain in dB, never 0 from non-zero");
	CHECK(aud_vol_from_v8(12) == 32 && aud_vol_from_v8(15) == 39 && aud_vol_from_v8(44) == 64 &&
	      aud_vol_from_v8(80) == 87 && aud_vol_from_v8(100) == 100 && aud_vol_from_v8(0) == 0 &&
	      aud_vol_from_v8(1) == 1 && aud_vol_from_v8(2) == 1 && aud_vol_from_v8(3) == 4,
	      "conversion examples: 12 -> 32, 15 -> 39, 44 -> 64, 80 -> 87, 100, 0, 1, 2 -> 1, 3 -> 4");
	CHECK(old_gain(25) * 1024 == 65 && old_gain(50) * 1024 == 162 && old_gain(75) * 1024 == 408,
	      "old curve: volume 25, 50, 75 = vendor steps 4, 8, 12");
}

/* full scale at every gain and in ramps both ways: no overflow, never
 * past the int16 range, the first frame at g0, the next block at g1 */
static void test_sample_math(void)
{
	static const int16_t fs[4] = { 32767, -32768, -32767, 12345 };
	static const uint32_t lens[] = { 1, 2, 3, 7, AUDIO_BLOCK_FRAMES, 1000 };
	static int16_t in[2000], out[2000];
	uint32_t g, k, i, n, up, gain_ok = 1, ramp_ok = 1;
	int32_t want, prev[2];

	for (g = 0; g <= AUD_GAIN_UNITY; g++) {
		memcpy(in, fs, sizeof(fs));
		aud_convert(out, in, 2, 2, g, g);
		for (k = 0; k < 4; k++) {
			want = (int32_t)(((int64_t)fs[k] * g) >> 15);
			if (!want)
				want = 1;
			if (out[k] != want)
				gain_ok = 0;
		}
	}
	CHECK(gain_ok, "every gain 0..32768: full scale times the gain, exact (unity: unchanged)");
	for (k = 0; k < sizeof(lens) / sizeof(lens[0]); k++) {
		n = lens[k];
		for (up = 0; up <= 1; up++) {
			uint32_t g0 = up ? 0 : AUD_GAIN_UNITY, g1 = up ? AUD_GAIN_UNITY : 0;

			for (i = 0; i < n; i++) {
				in[2 * i] = 32767;
				in[2 * i + 1] = -32768;
			}
			aud_convert(out, in, n, 2, g0, g1);
			if (out[0] != (up ? 1 : 32767) || out[1] != (up ? 1 : -32768))
				ramp_ok = 0;
			prev[0] = out[0];
			prev[1] = out[1];
			for (i = 0; i < n; i++) {
				if (out[2 * i] < 1 || out[2 * i + 1] > 1)
					ramp_ok = 0;		/* a sign flip: overflow */
				if (up ? out[2 * i] < prev[0] || out[2 * i + 1] > prev[1] :
					 out[2 * i] > prev[0] || out[2 * i + 1] < prev[1])
					ramp_ok = 0;		/* not monotonic */
				prev[0] = out[2 * i];
				prev[1] = out[2 * i + 1];
			}
			/* the last frame at (n - 1) / n of the way */
			want = (int32_t)((up ? 32767.0 * (n - 1) / n : 32767.0 / n) + 0.5);
			if (abs(out[2 * n - 2] - want) > 2 && !(want == 0 && out[2 * n - 2] == 1))
				ramp_ok = 0;
			aud_convert(out, in, 1, 2, g1, g1);
			if (out[0] != (up ? 32767 : 1) || out[1] != (up ? -32768 : 1))
				ramp_ok = 0;
			if (!ramp_ok) {
				CHECK(0, "ramp %s over %u frames", up ? "0 -> unity" : "unity -> 0", n);
				break;
			}
		}
	}
	CHECK(ramp_ok, "ramps 0 -> unity and unity -> 0 over 1 .. 1000 frames at full scale: no "
	      "overflow, monotonic, first frame at g0, the next block at g1");
}

static void test_volume(void)
{
	int16_t in[AUDIO_BLOCK_FRAMES * 2], out[AUDIO_BLOCK_FRAMES * 2];
	uint32_t i, mono_ok = 1, zero_ok = 1, ramp_ok = 1, pass_ok = 1;

	test_curve();
	test_sample_math();
	for (i = 0; i < AUDIO_BLOCK_FRAMES; i++)
		in[i] = (int16_t)(i * 200 - 12000);
	aud_convert(out, in, AUDIO_BLOCK_FRAMES, 1, 16384, 16384);
	for (i = 0; i < AUDIO_BLOCK_FRAMES; i++) {
		int16_t want = (int16_t)((in[i] * 16384) >> 15);

		if (!want)
			want = 1;
		if (out[2 * i] != want || out[2 * i + 1] != want)
			mono_ok = 0;
	}
	CHECK(mono_ok, "mono to stereo: L = R = sample * gain");
	for (i = 0; i < AUDIO_BLOCK_FRAMES * 2; i++)
		in[i] = (int16_t)((i & 1 ? -1 : 1) * (int)(i * 100));
	aud_convert(out, in, AUDIO_BLOCK_FRAMES, 2, AUD_GAIN_UNITY, AUD_GAIN_UNITY);
	for (i = 0; i < AUDIO_BLOCK_FRAMES * 2; i++)
		if (out[i] != (in[i] ? in[i] : 1))
			pass_ok = 0;
	CHECK(pass_ok, "stereo at unity gain: unchanged but 0 -> 1");
	memset(in, 0, sizeof(in));
	aud_convert(out, in, AUDIO_BLOCK_FRAMES, 2, AUD_GAIN_UNITY, AUD_GAIN_UNITY);
	for (i = 0; i < AUDIO_BLOCK_FRAMES * 2; i++)
		if (out[i] != 1)
			zero_ok = 0;
	CHECK(zero_ok, "zeros become 1 (vendor feeder 0x802554)");
	for (i = 0; i < AUDIO_BLOCK_FRAMES; i++)
		in[i] = 20000;
	aud_convert(out, in, AUDIO_BLOCK_FRAMES, 1, 0, AUD_GAIN_UNITY);
	for (i = 1; i < AUDIO_BLOCK_FRAMES; i++)
		if (out[2 * i] < out[2 * i - 2] || out[2 * i] - out[2 * i - 2] > 200)
			ramp_ok = 0;
	CHECK(ramp_ok && out[0] == 1 && out[2 * AUDIO_BLOCK_FRAMES - 2] > 19600,
	      "gain ramp 0 -> unity over a block: rising in steps of at most 200 (%d .. %d)",
	      out[0], out[2 * AUDIO_BLOCK_FRAMES - 2]);
	aud_silence(out, AUDIO_BLOCK_FRAMES);
	for (i = 0, zero_ok = 1; i < AUDIO_BLOCK_FRAMES * 2; i++)
		if (out[i] != 1)
			zero_ok = 0;
	CHECK(zero_ok, "silence is 1 (vendor underrun fill after the 0 -> 1 pass)");
}

/* ---- sources ----------------------------------------------------------------------- */

static void test_sine(void)
{
	uint32_t i;
	double worst = 0, e;

	for (i = 0; i < 65536; i++) {
		uint32_t ph = i << 16 | (i * 7919U & 0xFFFF);

		e = fabs(audio_sine(ph) - 32767.0 * sin(ph * 2.0 * M_PI / 4294967296.0));
		if (e > worst)
			worst = e;
	}
	/* table rounding 0.5, interpolation 0.15, phase quantisation (16 bits
	 * per quarter) 0.8, truncation of the fraction 1 */
	CHECK(worst <= 3.0, "sine within 3 LSB of the C library: worst %.2f", worst);
	CHECK(audio_sine(0) == 0 && audio_sine(0x40000000U) == 32767 &&
	      audio_sine(0x80000000U) == 0 && audio_sine(0xC0000000U) == -32767,
	      "sine at 0, 90, 180, 270 degrees");
}

/* run a source to its end in blocks of AUDIO_BLOCK_FRAMES */
static uint32_t drain(struct audio_source *s, int16_t *buf, uint32_t max)
{
	uint32_t n = 0;
	int32_t r;

	while ((r = s->fill(s, buf + n * s->channels,
			    max - n < AUDIO_BLOCK_FRAMES ? max - n : AUDIO_BLOCK_FRAMES)) >= 0) {
		n += (uint32_t)r;
		if (n >= max)
			break;
	}
	return n;
}

static void check_tone(uint32_t rate, uint32_t hz, uint32_t ms, uint32_t amp)
{
	static int16_t b[48000 * 3];
	struct audio_tone t;
	uint32_t n, i, cross = 0, first = 0, last = 0, ramp = rate * AUDIO_RAMP_MS / 1000;
	int32_t peak = 0, step = 0, d;
	double f, slope;

	audio_tone_init(&t, rate, hz, ms, amp);
	n = drain(&t.src, b, sizeof(b) / sizeof(b[0]));
	CHECK(n == (uint64_t)ms * rate / 1000, "%u Hz at %u: %u frames for %u ms", hz, rate, n, ms);
	CHECK(t.src.fill(&t.src, b, 10) == AUDIO_FILL_END, "%u Hz at %u: then the end", hz, rate);
	CHECK(b[0] == 0 && b[n - 1] == 0, "%u Hz at %u: first and last sample 0 (%d, %d)", hz,
	      rate, b[0], b[n - 1]);
	for (i = 0; i < n; i++) {
		if (abs(b[i]) > peak)
			peak = abs(b[i]);
		if (i) {
			d = abs(b[i] - b[i - 1]);
			if (d > step)
				step = d;
		}
		if (i > ramp && i < n - ramp && b[i - 1] < 0 && b[i] >= 0) {
			if (!cross)
				first = i;
			last = i;
			cross++;
		}
	}
	f = cross > 1 ? (cross - 1) * (double)rate / (last - first) : 0;
	slope = amp * 2 * M_PI * hz / rate + (double)amp / ramp + 2;
	CHECK(peak <= (int32_t)amp && peak >= (int32_t)(amp * 0.99), "%u Hz at %u: peak %d of %u",
	      hz, rate, peak, amp);
	CHECK(fabs(f - hz) <= hz * 0.002 + 0.5, "%u Hz at %u: zero crossings give %.2f Hz", hz,
	      rate, f);
	CHECK(step <= slope, "%u Hz at %u: largest step %d <= slope %.0f (no click)", hz, rate,
	      step, slope);
}

static void test_tone(void)
{
	check_tone(22050, 1000, 2000, 8192);
	check_tone(8000, 1000, 1000, 8192);
	check_tone(48000, 440, 1500, 32767);
	check_tone(44100, 10000, 500, 16000);
	check_tone(11025, 300, 1000, 12000);
	check_tone(16000, 7000, 300, 8192);
}

static void test_beeps(void)
{
	static int16_t b[22050 * 3];
	struct audio_notes s;
	uint32_t i, k, n, maxhz;
	int32_t step, d;
	double slope;

	for (i = 0; i < AUDIO_BEEPS; i++) {
		const struct audio_beep_def *def = &audio_beeps[i];

		audio_notes_init(&s, def, 22050);
		n = drain(&s.src, b, sizeof(b) / sizeof(b[0]));
		CHECK(n == audio_notes_frames(def, 22050) && n > 0,
		      "beep %u %s: %u frames", i, def->name, n);
		CHECK(s.src.fill(&s.src, b, 10) == AUDIO_FILL_END, "beep %u: then the end", i);
		for (k = 0, maxhz = 0; k < def->n; k++)
			if (def->note[k].hz > maxhz)
				maxhz = def->note[k].hz;
		slope = def->amp * 2 * M_PI * maxhz / 22050 + def->amp / (22050.0 * 3 / 1000) + 2;
		for (k = 1, step = 0; k < n; k++) {
			d = abs(b[k] - b[k - 1]);
			if (d > step)
				step = d;
		}
		CHECK(b[0] == 0 && b[n - 1] == 0 && step <= slope,
		      "beep %u %s: starts and ends at 0, largest step %d <= %.0f", i, def->name,
		      step, slope);
	}
}

/* plan 16 D7: the four effects (the notes, rising and falling, short) and their gate */
static void test_fx(void)
{
	static const char *const names[AUDIO_FX_N] = { "on", "off", "connect", "disconnect" };
	static const char *const beep_names[AUDIO_FX_N] = { "fx-on", "fx-off", "fx-connect",
							    "fx-disconnect" };
	static const uint32_t want_n[AUDIO_FX_N] = { 3, 3, 2, 2 };
	struct aud_fx_ctx c;
	uint32_t fx, k, ms, bits;

	CHECK(AUDIO_FX_N == 4 && AUDIO_FX_BEEP + AUDIO_FX_N == AUDIO_BEEPS,
	      "effects: four beeps at the end of the table");
	CHECK(!aud_fx_name(AUDIO_FX_N) && !aud_fx_name(99), "effects: no name beyond the last");
	for (fx = 0; fx < AUDIO_FX_N; fx++) {
		const struct audio_beep_def *def = &audio_beeps[AUDIO_FX_BEEP + fx];
		uint32_t rising = fx == AUDIO_FX_ON || fx == AUDIO_FX_CONNECT, mono = 1;

		CHECK(aud_fx_name(fx) && !strcmp(aud_fx_name(fx), names[fx]), "effect %u is %s", fx,
		      names[fx]);
		CHECK(!strcmp(def->name, beep_names[fx]) && def->n == want_n[fx],
		      "effect %s: beep %s with %u notes", names[fx], def->name, def->n);
		for (k = 0, ms = 0; k < def->n; k++) {
			ms += def->note[k].ms;
			if (k && rising && def->note[k].hz <= def->note[k - 1].hz)
				mono = 0;
			if (k && !rising && def->note[k].hz >= def->note[k - 1].hz)
				mono = 0;
			if (!def->note[k].hz)
				mono = 0;	/* no rests: the notes follow each other */
		}
		CHECK(mono, "effect %s: %s notes, no rest", names[fx], rising ? "rising" : "falling");
		CHECK(ms < 600 && ms >= 200, "effect %s: %u ms (under 0.6 s)", names[fx], ms);
		CHECK(def->amp <= 10000 && def->amp >= 6000, "effect %s: amplitude %u", names[fx],
		      def->amp);
	}
	CHECK(audio_beeps[AUDIO_FX_BEEP].note[0].hz == audio_beeps[AUDIO_FX_BEEP + 1].note[2].hz &&
	      audio_beeps[AUDIO_FX_BEEP + 2].note[0].hz == audio_beeps[AUDIO_FX_BEEP + 3].note[1].hz,
	      "effects: the falling ones are the rising ones backwards");
	/* the gate: every combination of the six inputs; the first reason in the order of
	 * the function, none only for key click on and nothing else set */
	for (bits = 0; bits < 64; bits++) {
		const char *r, *want;

		c.keyclick = bits & 1;
		c.ring = bits >> 1 & 1;
		c.pause = bits >> 2 & 1;
		c.display_off = bits >> 3 & 1;
		c.stream = bits >> 4 & 1;
		c.busy = bits >> 5 & 1;
		r = aud_fx_gate(&c);
		want = !c.keyclick ? "keyclick off" : c.ring ? "alarm ring" : c.pause ? "alarm pause" :
		       c.display_off ? "display off" : c.stream ? "streaming" : c.busy ? "busy" : 0;
		if ((r || want) && (!r || !want || strcmp(r, want))) {
			CHECK(0, "gate %02x: %s, expected %s", bits, r ? r : "ok", want ? want : "ok");
			return;
		}
	}
	CHECK(1, "gate: all 64 input combinations give the expected reason");
}

static void test_pcm(void)
{
	static const int16_t data[10] = { 1, -1, 2, -2, 3, -3, 4, -4, 5, -5 };
	struct audio_pcm p;
	int16_t b[16];

	audio_pcm_init(&p, data, 5, 16000, 2);
	CHECK(p.src.fill(&p.src, b, 3) == 3 && !memcmp(b, data, 12), "raw PCM: 3 frames");
	CHECK(p.src.fill(&p.src, b, 8) == 2 && !memcmp(b, data + 6, 8), "raw PCM: the last 2");
	CHECK(p.src.fill(&p.src, b, 8) == AUDIO_FILL_END, "raw PCM: then the end");
}

/* ---- ring ---------------------------------------------------------------------------- */

#define NB AUDIO_RING_BLOCKS

static uint8_t mem[NB * AUDIO_BLOCK_BYTES], sil[AUDIO_BLOCK_BYTES];

static void stamp(uint8_t *b, uint32_t seq)
{
	memcpy(b, &seq, 4);
	memcpy(b + AUDIO_BLOCK_BYTES - 4, &seq, 4);
}

static uint32_t seq_of(const uint8_t *b)
{
	uint32_t a, z;

	memcpy(&a, b, 4);
	memcpy(&z, b + AUDIO_BLOCK_BYTES - 4, 4);
	return a == z ? a : 0xFFFFFFFFU;
}

static void test_ring(void)
{
	struct aud_ring q;
	const uint8_t *b;
	uint32_t i, ok = 1;

	memset(sil, 0xEE, sizeof(sil));
	aud_ring_init(&q, mem, NB, sil);
	CHECK(aud_ring_free(&q) == NB && !aud_ring_start(&q), "empty ring: nothing to start");
	for (i = 0; i < NB; i++) {
		stamp(aud_ring_slot(&q), i);
		aud_ring_push(&q);
	}
	CHECK(aud_ring_free(&q) == 0 && aud_ring_queued(&q) == NB, "full after %u", NB);
	b = aud_ring_start(&q);
	CHECK(b && seq_of(b) == 0 && q.inflight == AUD_INFLIGHT_RING, "start: block 0");
	CHECK(aud_ring_free(&q) == 0, "the block in flight is not free");
	b = aud_ring_done(&q);
	CHECK(b && seq_of(b) == 1 && aud_ring_free(&q) == 1 && q.done == 1, "done: block 1 next");
	stamp(aud_ring_slot(&q), NB);		/* wraps onto block 0's slot */
	aud_ring_push(&q);
	for (i = 2; i <= NB; i++) {
		b = aud_ring_done(&q);
		if (!b || seq_of(b) != i)
			ok = 0;
	}
	CHECK(ok, "wrap: blocks 2..%u in order", NB);
	b = aud_ring_done(&q);
	CHECK(b == sil && q.underruns == 1 && q.inflight == AUD_INFLIGHT_SILENCE,
	      "empty: silence, one underrun");
	b = aud_ring_done(&q);
	CHECK(b == sil && q.underruns == 2 && aud_ring_free(&q) == NB,
	      "silence again; the silence block takes no ring slot");
	stamp(aud_ring_slot(&q), 99);
	aud_ring_push(&q);
	b = aud_ring_done(&q);
	CHECK(b && seq_of(b) == 99, "after the underrun the next block plays");
	q.stop_when_empty = 1;
	b = aud_ring_done(&q);
	CHECK(!b && q.stopped && q.inflight == AUD_INFLIGHT_NONE && q.underruns == 2,
	      "draining: empty ring stops the DMA, no underrun");
	CHECK(!aud_ring_done(&q), "a completion without a transmit is ignored");

	aud_ring_init(&q, mem, NB, sil);
	for (i = 0; i < 5; i++) {
		stamp(aud_ring_slot(&q), i);
		aud_ring_push(&q);
	}
	aud_ring_start(&q);
	aud_ring_flush(&q);
	CHECK(aud_ring_queued(&q) == 1 && aud_ring_done(&q) == sil,
	      "flush keeps only the block in flight");
}

/* Producer and DMA completion interleaved at random: the producer writes
 * a block in two halves (the completion may come between them), the DMA
 * reads its block during the whole flight (checked at the completion). */
static void test_ring_model(void)
{
	struct aud_ring q;
	const uint8_t *fly = 0;
	uint32_t steps, seq_w = 0, seq_r = 0, half = 0, sil_n = 0, bad_order = 0;
	uint32_t corrupt = 0, nulls = 0;
	uint8_t *slot = 0;

	memset(sil, 0xEE, sizeof(sil));
	aud_ring_init(&q, mem, NB, sil);
	for (steps = 0; steps < 2000000; steps++) {
		/* phases where the producer is slower (underruns) and faster */
		if (rnd(100) < ((steps / 20000) & 1 ? 75U : 55U)) {	/* producer */
			if (!half) {
				if (!aud_ring_free(&q))
					continue;
				slot = aud_ring_slot(&q);
				if (slot == fly)
					corrupt++;
				memcpy(slot, &seq_w, 4);
				half = 1;
			} else {
				memcpy(slot + AUDIO_BLOCK_BYTES - 4, &seq_w, 4);
				aud_ring_push(&q);
				seq_w++;
				half = 0;
			}
		} else {				/* DMA completion */
			if (!fly) {
				fly = aud_ring_start(&q);
				continue;
			}
			if (fly == sil) {
				sil_n++;
			} else if (seq_of(fly) != seq_r) {
				if (seq_of(fly) == 0xFFFFFFFFU)
					corrupt++;
				else
					bad_order++;
				seq_r = seq_of(fly) + 1;
			} else {
				seq_r++;
			}
			fly = aud_ring_done(&q);
			if (!fly)
				nulls++;
		}
	}
	CHECK(!corrupt && !bad_order && !nulls && seq_r + aud_ring_queued(&q) >= seq_w - 1 &&
	      sil_n == q.underruns && q.underruns > 0,
	      "random interleaving: %u blocks sent in order, %u silence = %u underruns, %u "
	      "corrupt, %u out of order, %u stops", seq_r, sil_n, q.underruns, corrupt,
	      bad_order, nulls);
}

/* Timed model: the DMA completes a block every block period; the main loop
 * refills the ring (a tone source through aud_convert, as audio.c) after a
 * random latency of up to max_lat_us. Returns the underruns. */
static uint32_t timed_model(uint32_t rate, uint32_t max_lat_us, uint32_t seconds,
			    uint32_t *sent)
{
	static int16_t st[AUDIO_BLOCK_FRAMES];
	struct aud_ring q;
	struct audio_tone t;
	const uint8_t *fly;
	uint64_t now = 0, next_done, next_main = 0, end = (uint64_t)seconds * 1000000U;
	uint64_t block_us = (uint64_t)AUDIO_BLOCK_FRAMES * 1000000U / rate;
	int32_t n;

	aud_silence((int16_t *)sil, AUDIO_BLOCK_FRAMES);
	aud_ring_init(&q, mem, NB, sil);
	audio_tone_init(&t, rate, 1000, seconds * 1000 + 1000, 8192);
	while (aud_ring_free(&q)) {
		t.src.fill(&t.src, st, AUDIO_BLOCK_FRAMES);
		aud_convert((int16_t *)aud_ring_slot(&q), st, AUDIO_BLOCK_FRAMES, 1, 16384, 16384);
		aud_ring_push(&q);
	}
	fly = aud_ring_start(&q);
	next_done = block_us;
	while (now < end) {
		now = next_done < next_main ? next_done : next_main;
		if (now == next_done) {
			fly = aud_ring_done(&q);
			if (!fly)
				return 0xFFFFFFFFU;	/* the DMA stopped */
			next_done += block_us;
		} else {
			while (aud_ring_free(&q)) {
				n = t.src.fill(&t.src, st, AUDIO_BLOCK_FRAMES);
				if (n != (int32_t)AUDIO_BLOCK_FRAMES)
					break;
				aud_convert((int16_t *)aud_ring_slot(&q), st, AUDIO_BLOCK_FRAMES, 1,
					    16384, 16384);
				aud_ring_push(&q);
			}
			next_main = now + 1 + rnd(max_lat_us);
		}
	}
	*sent = q.done;
	return q.underruns;
}

static void test_timed(void)
{
	uint32_t u, sent;

	/* the ring holds 16 * 128 frames: 42.7 ms at 48 kHz, 256 ms at 8 kHz */
	u = timed_model(48000, 30000, 20, &sent);
	CHECK(u == 0 && sent > 7400, "48 kHz, main loop late up to 30 ms: %u underruns, %u blocks",
	      u, sent);
	u = timed_model(8000, 200000, 20, &sent);
	CHECK(u == 0, "8 kHz, late up to 200 ms: %u underruns", u);
	u = timed_model(48000, 80000, 20, &sent);
	CHECK(u > 0 && u != 0xFFFFFFFFU && sent > 7400,
	      "48 kHz, late up to 80 ms: %u underruns played as silence, DMA kept running (%u "
	      "blocks)", u, sent);
}

/* ---- misc --------------------------------------------------------------------------- */

static void test_misc(void)
{
	uint32_t v[100], i;

	for (i = 0; i < 100; i++)
		v[i] = 4800;
	CHECK(!aud_pa_variant(v, 10), "4.8 V steady: BOARD pin");
	v[3] = 5100;
	CHECK(!aud_pa_variant(v, 10), "spread 300 mV: BOARD pin");
	v[3] = 5101;
	CHECK(aud_pa_variant(v, 10), "spread 301 mV: variant (min + 300 < max)");
	for (i = 0; i < 100; i++)
		v[i] = 1499;
	CHECK(aud_pa_variant(v, 100), "mean 1499 mV: variant");
	for (i = 0; i < 100; i++)
		v[i] = 1500;
	CHECK(!aud_pa_variant(v, 100), "mean 1500 mV: BOARD pin");
	CHECK(aud_blocks_for_ms(20, 22050, 1) == 4 && aud_blocks_for_ms(20, 8000, 1) == 2 &&
	      aud_blocks_for_ms(20, 48000, 1) == 8 && aud_blocks_for_ms(1, 8000, 2) == 2,
	      "lead blocks for 20 ms");
}

int main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: host_audio_units <dacsr-vectors.txt>\n");
		return 2;
	}
	test_rate(argv[1]);
	test_volume();
	test_sine();
	test_tone();
	test_beeps();
	test_fx();
	test_pcm();
	test_ring();
	test_ring_model();
	test_timed();
	test_misc();
	printf("audio unit tests: %d checks, %d failed (sample rate, volume, conversion, sine, "
	       "tone, beeps, raw PCM, ring, interleaving and timed DMA models, pin rule)\n",
	       checks, failures);
	return failures ? 1 : 0;
}
