/*
 * a2dp.c: the A2DP sink audio pipeline (Bluetooth stage 3, README
 * "Bluetooth stage 3"; interface and data path in a2dp.h).
 *
 * Memory: one heap block while the source is open (src.open .. src.close):
 * the decoder state (sbc_dec_size), the jitter queue (A2DP_QUEUE_BYTES),
 * one frame popped from it (SBC_FRAME_MAX) and the decoded PCM
 * (A2DP_PCM_FRAMES stereo frames, plus one for an insert).
 *
 * The level is the jitter queue's, in microseconds of audio at the stream
 * rate. The decoded PCM lookahead (one to three frames, refilled to one
 * request plus A2DP_FADE frames) and the player's ring of DMA blocks
 * (audio.c, kept full: silence while buffering; 46 ms at 44.1 kHz) add
 * a near constant latency and are not part of it, so they cannot bias
 * the controller.
 *
 * Start: the queue fills to A2DP_TARGET_MS plus half the largest packet;
 * the packet that completes the prefill may overshoot by up to a packet.
 * Rather than trim that to the target (a minute of sample drops), the
 * level the stream starts at is the one held: right after the first
 * decodes the queue is at the top of its saw tooth (a packet brings
 * several frames at once, each decode takes one), so the level measured
 * after each decode averages (packet - 1 frame) / 2 below it; that average
 * (at least A2DP_TARGET_MS, at most A2DP_HOLD_MAX_MS) is the controller's
 * target until the next start. Above the cap the excess is trimmed (up to
 * 500 ppm); before the cap a start above twice the target fell back to the
 * target itself, and the queue took about five minutes of drops to come
 * down (Pixel 8a, plan 20 M5.4). The delay report follows the held level
 * (bt_host.c, a2dp_sink_held_us).
 *
 * Rate matching (04-a2dp-audio.md 4.3, option A): the level is measured
 * after every decoded frame and averaged (first order, 1 / 2^A2DP_AVG_SHIFT
 * per frame: about 1.5 s); the error against the held level drives a PI
 * controller: P = error / A2DP_KP_US ppm (10 ppm per ms), I = sum(error x
 * dt) >> A2DP_KI_SHIFT (Ki 5.8e-5 / s^2), output limited to
 * +-A2DP_PPM_MAX, the integral clamped to the same limit and not increased
 * while the output is at the limit in the error's direction (conditional
 * integration: without it a start burst of 120 ms over the target, Pixel
 * 8a step 4.3, drove the integral to its clamp while P alone was over the
 * limit, and the level then fell to 11.6 ms before it unwound). The
 * level is an integrator of the clock offset, so the loop is
 * s^2 + Kp s + Ki: natural frequency 7.6 mrad/s, damping 0.66; a +100 ppm
 * offset moves the level by about 6 ms at most and the integral settles at
 * the offset within about 15 minutes (test/host_sbc.c). The output is spent
 * per PCM frame: acc += ppm per frame played; at +1,000,000 one stereo
 * frame is dropped, at -1,000,000 one is inserted, each with an
 * A2DP_XFADE frame crossfade (a time warp of 1 / 33 over 0.7 ms at 44.1 kHz,
 * no step).
 */
#include "platform.h"
#include "a2dp.h"

#define A2DP_TARGET_US (A2DP_TARGET_MS * 1000U)
#define LEVEL_CAP_US   2000000		/* level clamp before the average (Q8 in int32) */
#define ENTRY_HDR      4U		/* queue entry: u16 length, u16 PCM frames */
#define MILLION        1000000

/* ---- RTP ------------------------------------------------------------------------ */

static uint32_t be16(const uint8_t *p)
{
	return (uint32_t)p[0] << 8 | p[1];
}

static uint32_t be32(const uint8_t *p)
{
	return be16(p) << 16 | be16(p + 2);
}

int a2dp_rtp_parse(const uint8_t *p, uint32_t n, struct a2dp_rtp *r)
{
	uint32_t off = A2DP_RTP_LEN + 4U * (p[0] & 0x0FU), pad = 0;

	if (n < A2DP_RTP_LEN || p[0] >> 6 != 2 || off > n)
		return -1;
	if (p[0] & 0x10) {			/* header extension: id, length in words */
		if (off + 4 > n)
			return -1;
		off += 4 + 4 * be16(p + off + 2);
		if (off > n)
			return -1;
	}
	if (p[0] & 0x20) {			/* padding: count in the last byte */
		pad = p[n - 1];
		if (!pad || pad > n - off)
			return -1;
	}
	r->marker = p[1] >> 7;
	r->pt = p[1] & 0x7FU;
	r->seq = be16(p + 2);
	r->ts = be32(p + 4);
	r->ssrc = be32(p + 8);
	r->off = off;
	r->len = n - off - pad;
	return r->len ? 0 : -1;
}

/* ---- jitter queue ------------------------------------------------------------------ */

void a2dp_q_init(struct a2dp_q *q, uint8_t *mem, uint32_t size)
{
	q->mem = mem;
	q->size = size;
	q->head = q->tail = 0;
	q->frames = q->samples = 0;
}

static void q_put(struct a2dp_q *q, uint32_t at, const uint8_t *s, uint32_t n)
{
	uint32_t o = at & (q->size - 1U), k = q->size - o;

	if (k > n)
		k = n;
	memcpy(q->mem + o, s, k);
	memcpy(q->mem, s + k, n - k);
}

static void q_get(const struct a2dp_q *q, uint32_t at, uint8_t *d, uint32_t n)
{
	uint32_t o = at & (q->size - 1U), k = q->size - o;

	if (k > n)
		k = n;
	memcpy(d, q->mem + o, k);
	memcpy(d + k, q->mem, n - k);
}

uint32_t a2dp_q_fits(const struct a2dp_q *q, uint32_t len)
{
	return q->size - (q->head - q->tail) >= ENTRY_HDR + len;
}

int a2dp_q_push(struct a2dp_q *q, const uint8_t *f, uint32_t len, uint32_t samples)
{
	uint8_t h[ENTRY_HDR];

	if (!a2dp_q_fits(q, len))
		return -1;
	h[0] = (uint8_t)len;
	h[1] = (uint8_t)(len >> 8);
	h[2] = (uint8_t)samples;
	h[3] = (uint8_t)(samples >> 8);
	q_put(q, q->head, h, ENTRY_HDR);
	q_put(q, q->head + ENTRY_HDR, f, len);
	q->head += ENTRY_HDR + len;
	q->frames++;
	q->samples += samples;
	return 0;
}

uint32_t a2dp_q_pop(struct a2dp_q *q, uint8_t *dst, uint32_t max)
{
	uint8_t h[ENTRY_HDR];
	uint32_t len;

	if (q->head == q->tail)
		return 0;
	q_get(q, q->tail, h, ENTRY_HDR);
	len = (uint32_t)h[0] | (uint32_t)h[1] << 8;
	if (dst)
		q_get(q, q->tail + ENTRY_HDR, dst, len < max ? len : max);
	q->tail += ENTRY_HDR + len;
	q->frames--;
	q->samples -= (uint32_t)h[2] | (uint32_t)h[3] << 8;
	return len;
}

/* ---- rate controller ----------------------------------------------------------------- */

void a2dp_rc_init(struct a2dp_rc *c, uint32_t target_us)
{
	c->target_us = (int32_t)target_us;
	c->avg_q8 = c->target_us << 8;
	c->integ = 0;
	c->ppm = 0;
}

void a2dp_rc_restart(struct a2dp_rc *c, uint32_t avg_us, uint32_t target_us)
{
	c->avg_q8 = (int32_t)(avg_us > LEVEL_CAP_US ? LEVEL_CAP_US : avg_us) << 8;
	c->target_us = (int32_t)(target_us > LEVEL_CAP_US ? LEVEL_CAP_US : target_us);
}

int32_t a2dp_rc_update(struct a2dp_rc *c, uint32_t level_us, uint32_t dt_us)
{
	int32_t lv = (int32_t)(level_us > LEVEL_CAP_US ? LEVEL_CAP_US : level_us), e, ppm;
	int64_t lim = (int64_t)A2DP_PPM_MAX << A2DP_KI_SHIFT;

	c->avg_q8 += ((lv << 8) - c->avg_q8) >> A2DP_AVG_SHIFT;
	e = (c->avg_q8 >> 8) - c->target_us;
	ppm = e / A2DP_KP_US + (int32_t)(c->integ >> A2DP_KI_SHIFT);
	if (!((ppm >= A2DP_PPM_MAX && e > 0) || (ppm <= -A2DP_PPM_MAX && e < 0))) {
		c->integ += (int64_t)e * (int64_t)dt_us;
		if (c->integ > lim)
			c->integ = lim;
		else if (c->integ < -lim)
			c->integ = -lim;
	}
	ppm = e / A2DP_KP_US + (int32_t)(c->integ >> A2DP_KI_SHIFT);
	if (ppm > A2DP_PPM_MAX)
		ppm = A2DP_PPM_MAX;
	else if (ppm < -A2DP_PPM_MAX)
		ppm = -A2DP_PPM_MAX;
	c->ppm = ppm;
	return ppm;
}

/* ---- PCM operations ------------------------------------------------------------------- */

/* crossfade weight of frame k of A2DP_XFADE, Q15: (k + 1) / (A2DP_XFADE + 1) */
static int32_t xw(uint32_t k)
{
	return (int32_t)(((k + 1U) << 15) / (A2DP_XFADE + 1U));
}

void a2dp_pcm_drop(int16_t *b, uint32_t n, uint32_t p)
{
	int16_t o[2 * (A2DP_XFADE + 2U)];
	uint32_t k, c;
	int32_t a, d;

	memcpy(o, b + 2 * p, sizeof(o));
	for (k = 0; k < A2DP_XFADE; k++) {
		for (c = 0; c < 2; c++) {
			a = o[2 * k + c];
			d = o[2 * k + 2 + c] - a;
			b[2 * (p + k) + c] = (int16_t)(a + ((d * xw(k)) >> 15));
		}
	}
	memmove(b + 2 * (p + A2DP_XFADE), b + 2 * (p + A2DP_XFADE + 1U),
		(n - p - A2DP_XFADE - 1U) * 2U * sizeof(int16_t));
}

void a2dp_pcm_insert(int16_t *b, uint32_t n, uint32_t p)
{
	int16_t o[2 * (A2DP_XFADE + 1U)];
	uint32_t k, c;
	int32_t a, d;

	memcpy(o, b + 2 * (p - 1U), sizeof(o));
	/* after the move frame j > p holds x[j - 1]: p + XFADE is x[p + XFADE - 1] */
	memmove(b + 2 * (p + 1U), b + 2 * p, (n - p) * 2U * sizeof(int16_t));
	for (k = 0; k < A2DP_XFADE; k++) {
		for (c = 0; c < 2; c++) {
			a = o[2 * (k + 1U) + c];
			d = o[2 * k + c] - a;
			b[2 * (p + k) + c] = (int16_t)(a + ((d * xw(k)) >> 15));
		}
	}
}

void a2dp_pcm_fade(int16_t *b, uint32_t n, uint32_t len, uint32_t in)
{
	uint32_t i;
	int32_t g;

	for (i = 0; i < n; i++) {
		if (i >= len) {
			if (in)
				break;
			g = 0;
		} else {
			g = (int32_t)(((in ? i + 1U : len - 1U - i) << 15) / len);
		}
		b[2 * i] = (int16_t)((b[2 * i] * g) >> 15);
		b[2 * i + 1] = (int16_t)((b[2 * i + 1] * g) >> 15);
	}
}

/* ---- AVRCP volume ------------------------------------------------------------------- */

uint32_t a2dp_avrcp_to_volume(uint32_t v)
{
	if (v > 127)
		v = 127;
	return (v * 100U + 63U) / 127U;
}

uint32_t a2dp_volume_to_avrcp(uint32_t vol)
{
	if (vol > 100)
		vol = 100;
	return (vol * 127U + 50U) / 100U;
}

/* ---- the sink ------------------------------------------------------------------------- */

static uint32_t us_of(const struct a2dp_sink *s, uint32_t frames)
{
	return (uint32_t)((uint64_t)frames * MILLION / s->rate);
}

uint32_t a2dp_sink_level_us(const struct a2dp_sink *s)
{
	return us_of(s, s->q.samples);
}

uint32_t a2dp_sink_held_us(const struct a2dp_sink *s)
{
	return s->state == A2DP_PLAYING ? (uint32_t)s->rc.target_us : 0;
}

void a2dp_time_add(struct a2dp_time *t, uint32_t us)
{
	if (!t->n || us < t->min)
		t->min = us;
	if (us > t->max)
		t->max = us;
	t->n++;
	t->sum += us;
}

const char *a2dp_bad_name(uint32_t why)
{
	static const char *const names[] = { "none", "header", "short", "rate", "queue" };

	return names[why <= A2DP_BAD_QUEUE ? why : 0];
}

/* the first bad input frame of the stream: f has n bytes left in the packet */
static void bad_in(struct a2dp_sink *s, const struct a2dp_rtp *r, uint32_t len, uint32_t nf,
		   uint32_t k, const uint8_t *f, uint32_t n, const struct sbc_hdr *h, uint32_t why)
{
	struct a2dp_bad_in *b = &s->st.bad_in;
	uint32_t i;

	if (b->why)
		return;
	b->why = why;
	b->seq = r->seq;
	b->frames = nf;
	b->index = k;
	b->len = len;
	b->flen = h ? h->len : 0;
	b->frate = h ? h->rate : 0;
	b->nhdr = n < 4 ? n : 4;
	for (i = 0; i < b->nhdr; i++)
		b->hdr[i] = f[i];
}

/* 0 queued, -1 longer than the whole queue (counted as a bad input frame) */
static int queue_frame(struct a2dp_sink *s, const uint8_t *f, uint32_t len, uint32_t samples)
{
	if (!a2dp_q_fits(&s->q, len)) {
		/* full: drop the oldest frames down to the target, never block.
		 * Before the player's first fill (its cold start lead in plays
		 * silence for longer than the queue holds) that is the expected
		 * start up trim, counted apart from overruns. */
		if (s->pulled)
			s->st.overruns++;
		while (s->q.frames && (!a2dp_q_fits(&s->q, len) ||
				       a2dp_sink_level_us(s) > A2DP_TARGET_US)) {
			a2dp_q_pop(&s->q, 0, 0);
			if (s->pulled)
				s->st.dropped++;
			else
				s->st.prestart++;
		}
	}
	if (a2dp_q_push(&s->q, f, len, samples)) {
		s->st.bad_frames_in++;		/* longer than the whole queue: not an SBC frame */
		return -1;
	}
	s->st.frames_in++;
	if (s->q.frames > s->st.queue_max)
		s->st.queue_max = s->q.frames;
	return 0;
}

void a2dp_sink_media(struct a2dp_sink *s, const uint8_t *p, uint32_t n)
{
	struct a2dp_rtp r;
	struct sbc_hdr h;
	uint32_t off, end, k, nf, d, why, got = 0;

	if (s->state == A2DP_CLOSED || s->ending)
		return;
	if (a2dp_rtp_parse(p, n, &r) || r.len < A2DP_MEDIA_HDR) {
		s->st.bad_packets++;
		return;
	}
	if (s->seq_ok) {
		d = (r.seq - s->seq_next) & 0xFFFFU;
		if (d >= 0x8000U) {		/* repeated or late: already played past it */
			s->st.bad_packets++;
			return;
		}
		s->st.lost += d;
	}
	s->seq_next = (r.seq + 1U) & 0xFFFFU;
	s->seq_ok = 1;
	if (p[r.off] & 0x80) {			/* F: a fragment of one frame */
		s->st.fragmented++;
		return;
	}
	s->st.packets++;
	s->st.bytes += n;
	nf = p[r.off] & 0x0FU;
	off = r.off + A2DP_MEDIA_HDR;
	end = r.off + r.len;
	for (k = 0; k < nf; k++) {
		why = end - off < 4 ? A2DP_BAD_SHORT :
		      sbc_hdr_parse(p + off, end - off, &h) ? A2DP_BAD_HEADER :
		      h.len > end - off ? A2DP_BAD_SHORT : h.rate != s->rate ? A2DP_BAD_RATE : 0;
		if (why) {
			bad_in(s, &r, n, nf, k, p + off, end - off, why == A2DP_BAD_HEADER ||
			       end - off < 4 ? 0 : &h, why);
			s->st.bad_frames_in += nf - k;
			return;
		}
		if (queue_frame(s, p + off, h.len, h.samples))
			bad_in(s, &r, n, nf, k, p + off, end - off, &h, A2DP_BAD_QUEUE);
		off += h.len;
		got += h.samples;
		s->frame_samples = h.samples;
	}
	if (got > s->pkt_max)
		s->pkt_max = got;
}

void a2dp_sink_end(struct a2dp_sink *s)
{
	s->ending = 1;
}

/* Decode the oldest queued frame and append its PCM (a frame that does
 * not decode: the PCM not yet played fades out, the frame's length of
 * silence follows, the next frame fades in). */
static void decode_one(struct a2dp_sink *s)
{
	struct sbc_hdr h;
	enum sbc_err e;
	uint32_t len, frames, t0, us, level;
	int16_t *out;

	if (s->pcm_pos > 1) {			/* keep one frame played (insert needs it) */
		memmove(s->pcm, s->pcm + 2 * (s->pcm_pos - 1U),
			(s->pcm_len - s->pcm_pos + 1U) * 2U * sizeof(int16_t));
		s->pcm_len -= s->pcm_pos - 1U;
		s->pcm_pos = 1;
	}
	len = a2dp_q_pop(&s->q, s->frame, SBC_FRAME_MAX);
	out = s->pcm + 2 * s->pcm_len;
	t0 = (uint32_t)uptime_us();
	e = sbc_decode(s->dec, s->frame, len, out, &frames);
	us = (uint32_t)uptime_us() - t0;
	a2dp_time_add(s->st.decoded < A2DP_COLD ? &s->st.cold : &s->st.warm, us);
	s->st.decoded++;
	if (e != SBC_OK) {
		s->st.bad_frames++;
		a2dp_pcm_fade(s->pcm + 2 * s->pcm_pos, s->pcm_len - s->pcm_pos,
			      s->pcm_len - s->pcm_pos, 0);
		frames = sbc_hdr_parse(s->frame, len, &h) ? SBC_FRAME_SAMPLES : h.samples;
		memset(out, 0, frames * 2U * sizeof(int16_t));
		s->fade_next = 1;
	} else if (s->fade_next) {
		a2dp_pcm_fade(out, frames, frames < A2DP_FADE ? frames : A2DP_FADE, 1);
		s->fade_next = 0;
	}
	s->pcm_len += frames;
	if (s->state != A2DP_PLAYING || s->ending)
		return;				/* the queue drains at the end: not a level */
	level = a2dp_sink_level_us(s);
	if (level < s->st.level_min_us)
		s->st.level_min_us = level;
	if (level > s->st.level_max_us)
		s->st.level_max_us = level;
	a2dp_rc_update(&s->rc, level, us_of(s, frames));
	if (s->rc.ppm < s->st.ppm_min)
		s->st.ppm_min = s->rc.ppm;
	if (s->rc.ppm > s->st.ppm_max)
		s->st.ppm_max = s->rc.ppm;
}

/* Play out what is left after the queue ran dry (underrun or stream end):
 * faded once, then BUFFERING. Returns the frames written. */
static uint32_t play_out(struct a2dp_sink *s, int16_t *buf, uint32_t need)
{
	uint32_t avail = s->pcm_len - s->pcm_pos, n = avail < need ? avail : need;

	if (!s->fade_next) {			/* not yet faded: fade all of it now */
		a2dp_pcm_fade(s->pcm + 2 * s->pcm_pos, avail, avail, 0);
		s->fade_next = 1;
	}
	memcpy(buf, s->pcm + 2 * s->pcm_pos, n * 2U * sizeof(int16_t));
	s->pcm_pos += n;
	s->st.samples += n;
	if (s->pcm_pos == s->pcm_len) {
		if (!s->ending)
			s->st.underruns++;
		s->state = A2DP_BUFFERING;
	}
	return n;
}

static int32_t sink_fill(struct audio_source *a, int16_t *buf, uint32_t frames)
{
	struct a2dp_sink *s = a->ctx;
	uint32_t out = 0, need, avail, n, hold, start;

	s->pulled = 1;
	while (out < frames) {
		need = frames - out;
		start = 0;
		if (s->state == A2DP_BUFFERING) {
			if (s->ending && !s->q.frames)
				break;
			if (!s->q.frames || (!s->ending && a2dp_sink_level_us(s) <
					     A2DP_TARGET_US + us_of(s, s->pkt_max / 2U))) {
				memset(buf + 2 * out, 0, need * 2U * sizeof(int16_t));
				s->st.silence += need;
				out = frames;
				break;
			}
			s->state = A2DP_PLAYING;
			s->st.starts++;
			s->fade_next = 1;
			start = 1;
		}
		while (s->pcm_len - s->pcm_pos < need + A2DP_FADE && s->q.frames)
			decode_one(s);
		if (start) {
			hold = a2dp_sink_level_us(s) - us_of(s, s->pkt_max > s->frame_samples ?
							  (s->pkt_max - s->frame_samples) / 2U : 0);
			if (s->ending || hold < A2DP_TARGET_US)
				hold = A2DP_TARGET_US;
			else if (hold > A2DP_HOLD_MAX_MS * 1000U)
				hold = A2DP_HOLD_MAX_MS * 1000U;
			a2dp_rc_restart(&s->rc, hold, hold);
		}
		avail = s->pcm_len - s->pcm_pos;
		if (!s->q.frames && avail < need + A2DP_XFADE + 2U) {
			out += play_out(s, buf + 2 * out, need);
			continue;
		}
		n = need < avail - A2DP_XFADE - 2U ? need : avail - A2DP_XFADE - 2U;
		s->acc += s->rc.ppm * (int32_t)n;
		if (s->acc >= MILLION) {
			a2dp_pcm_drop(s->pcm, s->pcm_len, s->pcm_pos);
			s->pcm_len--;
			s->acc -= MILLION;
			s->st.drops++;
		} else if (s->acc <= -MILLION) {
			a2dp_pcm_insert(s->pcm, s->pcm_len, s->pcm_pos);
			s->pcm_len++;
			s->acc += MILLION;
			s->st.inserts++;
		}
		memcpy(buf + 2 * out, s->pcm + 2 * s->pcm_pos, n * 2U * sizeof(int16_t));
		s->pcm_pos += n;
		s->st.samples += n;
		out += n;
	}
	if (!out && s->ending && !s->q.frames && s->pcm_pos == s->pcm_len) {
		if (!s->st.end)
			s->st.end = "end-of-stream";
		return AUDIO_FILL_END;
	}
	return (int32_t)out;
}

static int sink_open(struct audio_source *a)
{
	struct a2dp_sink *s = a->ctx;
	uint32_t dsz = (sbc_dec_size() + 7U) & ~7U;
	uint32_t n = dsz + A2DP_QUEUE_BYTES + SBC_FRAME_MAX + (A2DP_PCM_FRAMES + 1U) * 4U;
	uint8_t *m;

	memset(&s->st, 0, sizeof(s->st));
	s->pulled = 0;
	s->st.level_min_us = 0xFFFFFFFFU;
	s->st.ppm_min = A2DP_PPM_MAX;
	s->st.ppm_max = -A2DP_PPM_MAX;
	m = mem_alloc(n);
	if (!m) {
		s->st.end = "no-memory";
		return -1;
	}
	s->mem = m;
	s->ram = n;
	s->heap = ((n + HEAP_ALIGN - 1U) & ~(uint32_t)(HEAP_ALIGN - 1)) + HEAP_HDR;
	s->dec = (struct sbc_dec *)(void *)m;
	sbc_dec_init(s->dec);
	a2dp_q_init(&s->q, m + dsz, A2DP_QUEUE_BYTES);
	s->frame = m + dsz + A2DP_QUEUE_BYTES;
	s->pcm = (int16_t *)(void *)(s->frame + SBC_FRAME_MAX);
	s->pcm[0] = s->pcm[1] = 0;		/* one played frame of silence */
	s->pcm_pos = s->pcm_len = 1;
	s->fade_next = 1;
	s->acc = 0;
	s->seq_ok = 0;
	s->pkt_max = 0;
	s->frame_samples = 0;
	s->ending = 0;
	a2dp_rc_init(&s->rc, A2DP_TARGET_US);
	s->state = A2DP_BUFFERING;
	a->rate = s->rate;
	a->channels = 2;
	return 0;
}

static void sink_close(struct audio_source *a)
{
	struct a2dp_sink *s = a->ctx;

	if (!s->st.end)
		s->st.end = s->ending ? "suspended" : "stopped";
	mem_free(s->mem);
	s->mem = 0;
	s->state = A2DP_CLOSED;
	if (s->on_close)
		s->on_close(s);
}

void a2dp_sink_setup(struct a2dp_sink *s, const char *name, uint32_t rate)
{
	memset(s, 0, sizeof(*s));
	s->src.name = name;
	s->src.rate = rate;
	s->src.channels = 2;
	s->src.open = sink_open;
	s->src.fill = sink_fill;
	s->src.close = sink_close;
	s->src.ctx = s;
	s->rate = rate;
	s->state = A2DP_CLOSED;
}
