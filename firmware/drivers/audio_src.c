/*
 * audio_src.c: the built in PCM sources (pure, host tested by
 * test/host_audio_units.c): a sine tone with a linear fade in and out (no
 * click at either end: the first and the last sample are 0), the beep set
 * (sequences of such tones and rests) and raw PCM from memory. All mono
 * except raw PCM, which may be stereo.
 */
#include "audio.h"

/* sin(pi / 2 * i / 256) * 32767, rounded (test/host_audio_units.c checks
 * it against the C library) */
static const int16_t quarter_sine[257] = {
	0, 201, 402, 603, 804, 1005, 1206, 1407, 1608, 1809, 2009, 2210,
	2410, 2611, 2811, 3012, 3212, 3412, 3612, 3811, 4011, 4210, 4410, 4609,
	4808, 5007, 5205, 5404, 5602, 5800, 5998, 6195, 6393, 6590, 6786, 6983,
	7179, 7375, 7571, 7767, 7962, 8157, 8351, 8545, 8739, 8933, 9126, 9319,
	9512, 9704, 9896, 10087, 10278, 10469, 10659, 10849, 11039, 11228, 11417, 11605,
	11793, 11980, 12167, 12353, 12539, 12725, 12910, 13094, 13279, 13462, 13645, 13828,
	14010, 14191, 14372, 14553, 14732, 14912, 15090, 15269, 15446, 15623, 15800, 15976,
	16151, 16325, 16499, 16673, 16846, 17018, 17189, 17360, 17530, 17700, 17869, 18037,
	18204, 18371, 18537, 18703, 18868, 19032, 19195, 19357, 19519, 19680, 19841, 20000,
	20159, 20317, 20475, 20631, 20787, 20942, 21096, 21250, 21403, 21554, 21705, 21856,
	22005, 22154, 22301, 22448, 22594, 22739, 22884, 23027, 23170, 23311, 23452, 23592,
	23731, 23870, 24007, 24143, 24279, 24413, 24547, 24680, 24811, 24942, 25072, 25201,
	25329, 25456, 25582, 25708, 25832, 25955, 26077, 26198, 26319, 26438, 26556, 26674,
	26790, 26905, 27019, 27133, 27245, 27356, 27466, 27575, 27683, 27790, 27896, 28001,
	28105, 28208, 28310, 28411, 28510, 28609, 28706, 28803, 28898, 28992, 29085, 29177,
	29268, 29358, 29447, 29534, 29621, 29706, 29791, 29874, 29956, 30037, 30117, 30195,
	30273, 30349, 30424, 30498, 30571, 30643, 30714, 30783, 30852, 30919, 30985, 31050,
	31113, 31176, 31237, 31297, 31356, 31414, 31470, 31526, 31580, 31633, 31685, 31736,
	31785, 31833, 31880, 31926, 31971, 32014, 32057, 32098, 32137, 32176, 32213, 32250,
	32285, 32318, 32351, 32382, 32412, 32441, 32469, 32495, 32521, 32545, 32567, 32589,
	32609, 32628, 32646, 32663, 32678, 32692, 32705, 32717, 32728, 32737, 32745, 32752,
	32757, 32761, 32765, 32766, 32767,
};

int16_t audio_sine(uint32_t phase)
{
	uint32_t x = (phase >> 14) & 0xFFFF, i, f;
	int32_t v;

	if (phase & 0x40000000U)
		x = 0x10000U - x;	/* second and fourth quarter: mirrored */
	i = x >> 8;
	f = x & 0xFF;
	v = quarter_sine[i];
	if (i < 256)
		v += ((quarter_sine[i + 1] - v) * (int32_t)f) >> 8;
	return (int16_t)(phase & 0x80000000U ? -v : v);
}

/* ---- tone ---------------------------------------------------------------------------- */

static int32_t tone_fill(struct audio_source *s, int16_t *buf, uint32_t frames)
{
	struct audio_tone *t = s->ctx;
	uint32_t n, i, k, m;
	int32_t env;

	if (t->pos >= t->total)
		return AUDIO_FILL_END;
	n = t->total - t->pos < frames ? t->total - t->pos : frames;
	for (i = 0; i < n; i++) {
		k = t->pos + i;
		m = t->total - 1 - k;		/* frames to the last one */
		if (k < m)
			m = k;
		env = (int32_t)t->amp;
		if (m < t->ramp)
			env = (int32_t)(t->amp * m / t->ramp);
		buf[i] = (int16_t)((audio_sine(t->phase) * env) >> 15);
		t->phase += t->step;
	}
	t->pos += n;
	return (int32_t)n;
}

void audio_tone_init(struct audio_tone *t, uint32_t rate, uint32_t hz, uint32_t ms,
		     uint32_t amp)
{
	t->src.name = "tone";
	t->src.rate = rate;
	t->src.channels = 1;
	t->src.open = 0;
	t->src.fill = tone_fill;
	t->src.close = 0;
	t->src.ctx = t;
	t->hz = hz;
	t->amp = amp > 32767 ? 32767 : amp;
	t->phase = 0;
	t->step = rate ? (uint32_t)(((uint64_t)hz << 32) / rate) : 0;
	t->pos = 0;
	t->total = (uint32_t)((uint64_t)ms * rate / 1000U);
	t->ramp = rate * AUDIO_RAMP_MS / 1000U;
	if (t->ramp > t->total / 2)
		t->ramp = t->total / 2;
	if (!t->ramp)
		t->ramp = 1;
}

/* ---- beeps --------------------------------------------------------------------------- */

const struct audio_beep_def audio_beeps[AUDIO_BEEPS] = {
	{ "click", 6000, 1, { { 2000, 15 } } },
	{ "beep", 10000, 1, { { 1000, 120 } } },
	{ "double", 10000, 3, { { 1500, 80 }, { 0, 60 }, { 1500, 80 } } },
	{ "alarm", 12000, 7, { { 2000, 100 }, { 0, 100 }, { 2000, 100 }, { 0, 100 },
			       { 2000, 100 }, { 0, 100 }, { 2000, 100 } } },
	{ "chime", 10000, 2, { { 880, 180 }, { 660, 320 } } },
	{ "up", 10000, 3, { { 523, 90 }, { 659, 90 }, { 784, 140 } } },
	{ "down", 10000, 3, { { 784, 90 }, { 659, 90 }, { 523, 140 } } },
	{ "error", 12000, 1, { { 300, 250 } } },
	/* sound effects (plan 16 D7): C5 E5 A5 up, A5 E5 C5 down, E5 B5 up, B5 E5 down */
	{ "fx-on", 8000, 3, { { 523, 100 }, { 659, 100 }, { 880, 220 } } },
	{ "fx-off", 8000, 3, { { 880, 100 }, { 659, 100 }, { 523, 220 } } },
	{ "fx-connect", 8000, 2, { { 659, 90 }, { 988, 170 } } },
	{ "fx-disconnect", 8000, 2, { { 988, 90 }, { 659, 170 } } },
};

static void note_start(struct audio_notes *s)
{
	const struct audio_note *n = &s->def->note[s->i];

	audio_tone_init(&s->tone, s->src.rate, n->hz, n->ms, n->hz ? s->def->amp : 0);
}

static int32_t notes_fill(struct audio_source *src, int16_t *buf, uint32_t frames)
{
	struct audio_notes *s = src->ctx;
	uint32_t got = 0;
	int32_t n;

	while (got < frames && s->i < s->def->n) {
		n = tone_fill(&s->tone.src, buf + got, frames - got);
		if (n == AUDIO_FILL_END) {
			if (++s->i < s->def->n)
				note_start(s);
			continue;
		}
		got += (uint32_t)n;
	}
	return got || s->i < s->def->n ? (int32_t)got : AUDIO_FILL_END;
}

void audio_notes_init(struct audio_notes *s, const struct audio_beep_def *def,
		      uint32_t rate)
{
	s->src.name = def->name;
	s->src.rate = rate;
	s->src.channels = 1;
	s->src.open = 0;
	s->src.fill = notes_fill;
	s->src.close = 0;
	s->src.ctx = s;
	s->def = def;
	s->i = 0;
	note_start(s);
}

uint32_t audio_notes_frames(const struct audio_beep_def *def, uint32_t rate)
{
	uint32_t i, n = 0;

	for (i = 0; i < def->n; i++)
		n += (uint32_t)((uint64_t)def->note[i].ms * rate / 1000U);
	return n;
}

/* ---- raw PCM ------------------------------------------------------------------------- */

static int32_t pcm_fill(struct audio_source *s, int16_t *buf, uint32_t frames)
{
	struct audio_pcm *p = s->ctx;
	uint32_t n, i;

	if (p->pos >= p->frames)
		return AUDIO_FILL_END;
	n = p->frames - p->pos < frames ? p->frames - p->pos : frames;
	for (i = 0; i < n * s->channels; i++)
		buf[i] = p->data[p->pos * s->channels + i];
	p->pos += n;
	return (int32_t)n;
}

void audio_pcm_init(struct audio_pcm *p, const int16_t *data, uint32_t frames,
		    uint32_t rate, uint32_t channels)
{
	p->src.name = "pcm";
	p->src.rate = rate;
	p->src.channels = channels;
	p->src.open = 0;
	p->src.fill = pcm_fill;
	p->src.close = 0;
	p->src.ctx = p;
	p->data = data;
	p->frames = frames;
	p->pos = 0;
}
