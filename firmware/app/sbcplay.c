/*
 * sbcplay.c: Bluetooth stage 3 without the radio (README "Bluetooth stage
 * 3"): the canned SBC clips played through the A2DP sink pipeline
 * (drivers/a2dp.c) by a fake media channel, the decoder benchmark, and the
 * commands of the stage, run by cmd_handle in main context. Replies are
 * single "@@" lines (tools/tbx.py sbcbench, sbcplay, screenslice, loopgap):
 *
 *   @@TBX SBCBENCH [frames]
 *       decodes frames frames (1..10000, default 200) of every clip without
 *       output (refused while a sound plays), each decode timed with timer
 *       A; one line per clip, then a summary:
 *       "@@SBCBENCH clip=<name> rate= mode= bitpool= bytes=<frame> frames=
 *       errors= cold=<min>/<avg>/<max> (us, the first 3) warm=<min>/<avg>/
 *       <max> period=<us of audio per frame> load=<warm avg / period, %>",
 *       "@@SBCBENCH ok clips= frames= asic=<Hz> ram=<decoder bytes>
 *       heap=<with headers>", "@@SBCBENCH err busy|nomem"
 *   @@TBX SBCPLAY [seconds [ppm [jitter_ms [clip]]]]
 *       plays clip (default 0) for seconds (1..3600, default 10) as AVDTP
 *       media packets (RTP header, SBC media payload header, as many frames
 *       as fit a 672 byte MTU) sent at the clip's rate offset by ppm
 *       (-1000..1000: + = the sender's clock runs fast), each delivered up
 *       to jitter_ms (0..200, default 10) late (uniform, never reordered),
 *       looping the clip; replies at once "@@SBCPLAY ok clip= rate= s= ppm=
 *       jitter= per=<frames per packet> flen=<frame bytes>" ("@@SBCPLAY err
 *       busy|noclip n= count=|start"; busy also while Bluetooth audio
 *       streams), and when the stream has played out
 *       (or was stopped: AUDIO STOP, another sound, update mode) two
 *       "@@SBCSTAT" lines and "@@SBCPLAY done end=<end-of-stream|stopped|..>
 *       underruns=<sink> plunderruns=<player ring> inserts= drops=
 *       qmin=<us> qmax=<us> gap=<longest main loop pass, us> gap5= gap10=
 *       gap20= gap40=<passes over 5, 10, 20, 40 ms> passes=". The heartbeat
 *       is quiet while it plays (its UART0 lines block the main loop for
 *       tens of ms: README "Bluetooth stage 3").
 *   @@TBX SCREENSLICE <0|1>
 *       display packets sliced (1, the default) or written in one blocking
 *       call (0, the old way): "@@SCREENSLICE ok <0|1> packets= writes=
 *       waits= timerfails= maxqueued="
 *   @@TBX LOOPGAP [RESET]
 *       "@@LOOPGAP max=<us> passes= over5= over10= over20= over40=
 *       sliced=<0|1>" since the last reset (RESET: then resets)
 *
 * Fake media channel: packet k is due when the frames before it have
 * played at the clip's rate scaled by 1 / (1 + ppm 1e-6) on timer A (the
 * DAC and timer A run from the same crystal, so the offset seen by the
 * sink is ppm), plus a pseudo random delay of 0..jitter_ms, never earlier
 * than the packet before it. A 1 ms software timer delivers every packet
 * whose time has come (at most FEED_MAX per run), as a host stack would
 * from its process call. Arguments of %lu are cast (the file also runs on
 * the host in test/host_a2dp.c).
 */
#include "app.h"
#include "drivers.h"
#include "audio.h"
#include "a2dp.h"
#include "bt_host.h"

#define UL(x) ((unsigned long)(x))
#define MTU        672U			/* AVDTP media channel L2CAP MTU (04-a2dp-audio.md 4) */
#define FEED_US    1000U		/* delivery timer period */
#define FEED_MAX   16U			/* packets per timer run at most */
#define RTP_PT     96U			/* dynamic payload type, as phones send */
#define RTP_SSRC   0x54424F58U		/* "TBOX" */

extern const uint8_t sbc_clip_a441j53[], sbc_clip_a441j53_end[];
extern const uint8_t sbc_clip_t480j53[], sbc_clip_t480j53_end[];
extern const uint8_t sbc_clip_t441s32[], sbc_clip_t441s32_end[];
extern const uint8_t sbc_clip_t441j26[], sbc_clip_t441j26_end[];

const struct sbc_clip sbc_clips[SBC_CLIPS] = {
	{ "a441j53", sbc_clip_a441j53, sbc_clip_a441j53_end },
	{ "t480j53", sbc_clip_t480j53, sbc_clip_t480j53_end },
	{ "t441s32", sbc_clip_t441s32, sbc_clip_t441s32_end },
	{ "t441j26", sbc_clip_t441j26, sbc_clip_t441j26_end },
};

static const char *const mode_names[4] = { "mono", "dual", "stereo", "joint" };

static struct a2dp_sink sink;

static struct {
	uint32_t active;		/* the sink is open */
	uint32_t sending;		/* packets still to come */
	const struct sbc_clip *clip;
	uint32_t pos;			/* offset of the next frame in the clip */
	uint32_t flen, fsamples, per;	/* frame bytes, PCM frames per frame, frames per packet */
	uint32_t rate, seconds, jitter_us;
	int32_t ppm;
	uint32_t seq, ts, rng, packets;
	uint64_t sent, total;		/* PCM frames sent, to send */
	uint64_t t0, arrive;		/* stream start; arrival of the packet in pkt */
	uint8_t *pkt;			/* heap, MTU bytes */
	uint32_t pkt_len;
	int feed_id;			/* timer id + 1 */
} play;

static uint32_t rnd(void)
{
	uint32_t x = play.rng;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	play.rng = x;
	return x;
}

/* When the sender has played sent PCM frames on its own clock. */
static uint64_t due_us(uint64_t sent)
{
	int64_t base = (int64_t)(sent * 1000000U / play.rate);

	return play.t0 + (uint64_t)(base - base * play.ppm / (1000000 + play.ppm));
}

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

/* The next packet into play.pkt and its arrival time. */
static void build(void)
{
	uint8_t *p = play.pkt;
	uint32_t n = A2DP_RTP_LEN + A2DP_MEDIA_HDR, i;
	uint64_t at;

	p[0] = 0x80;				/* RTP version 2, no padding, extension, CSRC */
	p[1] = RTP_PT;
	p[2] = (uint8_t)(play.seq >> 8);
	p[3] = (uint8_t)play.seq;
	put32(p + 4, play.ts);
	put32(p + 8, RTP_SSRC);
	p[A2DP_RTP_LEN] = (uint8_t)play.per;	/* not fragmented, frame count */
	for (i = 0; i < play.per; i++) {
		memcpy(p + n, play.clip->data + play.pos, play.flen);
		n += play.flen;
		play.pos += play.flen;
		if (play.clip->data + play.pos >= play.clip->end)
			play.pos = 0;
	}
	play.pkt_len = n;
	at = due_us(play.sent) + (play.jitter_us ? rnd() % (play.jitter_us + 1U) : 0);
	if (at > play.arrive)
		play.arrive = at;
	play.seq = (play.seq + 1U) & 0xFFFFU;
	play.ts += play.per * play.fsamples;
	play.sent += play.per * play.fsamples;
}

static void stop_feed(void)
{
	if (play.feed_id)
		timer_stop(play.feed_id - 1);
	play.feed_id = 0;
}

static void feed(int id, void *arg)
{
	uint32_t k;

	(void)id;
	(void)arg;
	for (k = 0; k < FEED_MAX && play.sending && uptime_us() >= play.arrive; k++) {
		a2dp_sink_media(&sink, play.pkt, play.pkt_len);
		play.packets++;
		if (play.sent >= play.total) {
			play.sending = 0;
			a2dp_sink_end(&sink);
			stop_feed();
		} else {
			build();
		}
	}
}

static uint32_t avg(const struct a2dp_time *t)
{
	return t->n ? (uint32_t)(t->sum / t->n) : 0;
}

/* The sink's source was closed (stream over, stopped, replaced). */
static void done(struct a2dp_sink *s)
{
	const struct a2dp_stats *a = &s->st;
	struct audio_status st;

	stop_feed();
	audio_get_status(&st);
	mem_free(play.pkt);
	play.pkt = 0;
	play.active = play.sending = 0;
	log_bare("@@SBCSTAT clip=%s rate=%lu s=%lu ppm=%ld jitter=%lu packets=%lu accepted=%lu "
		 "lost=%lu bad=%lu frag=%lu framesin=%lu badin=%lu overruns=%lu dropped=%lu "
		 "prestart=%lu",
		 play.clip->name, UL(play.rate), UL(play.seconds), (long)play.ppm,
		 UL(play.jitter_us / 1000U), UL(play.packets), UL(a->packets), UL(a->lost),
		 UL(a->bad_packets), UL(a->fragmented), UL(a->frames_in), UL(a->bad_frames_in),
		 UL(a->overruns), UL(a->dropped), UL(a->prestart));
	log_bare("@@SBCSTAT decoded=%lu badframes=%lu starts=%lu silence=%lu samples=%lu ctl=%ld "
		 "ctlmin=%ld ctlmax=%ld qframes=%lu dec=%lu/%lu/%lu/%lu ram=%lu heap=%lu",
		 UL(a->decoded), UL(a->bad_frames), UL(a->starts), UL(a->silence),
		 UL(a->samples), (long)s->rc.ppm, (long)(a->starts ? a->ppm_min : 0),
		 (long)(a->starts ? a->ppm_max : 0), UL(a->queue_max), UL(a->cold.max),
		 UL(a->warm.min), UL(avg(&a->warm)), UL(a->warm.max), UL(s->ram), UL(s->heap));
	log_bare("@@SBCPLAY done end=%s underruns=%lu plunderruns=%lu inserts=%lu drops=%lu "
		 "qmin=%lu qmax=%lu gap=%lu gap5=%lu gap10=%lu gap20=%lu gap40=%lu passes=%lu",
		 a->end ? a->end : "?", UL(a->underruns), UL(st.underruns), UL(a->inserts),
		 UL(a->drops), UL(a->starts ? a->level_min_us : 0), UL(a->level_max_us),
		 UL(loop_gap.max_us), UL(loop_gap.over[0]), UL(loop_gap.over[1]),
		 UL(loop_gap.over[2]), UL(loop_gap.over[3]), UL(loop_gap.passes));
}

int sbcplay_start(uint32_t seconds, int32_t ppm, uint32_t jitter_ms, uint32_t n)
{
	const struct sbc_clip *c;
	struct sbc_hdr h;

	if (play.active)
		return -1;
#if BT
	if (bt_host_streaming())
		return -1;		/* it would cut the Bluetooth stream (stage 4 D6) */
#endif
	if (n >= SBC_CLIPS)
		return -2;
	c = &sbc_clips[n];
	if (sbc_hdr_parse(c->data, (uint32_t)(c->end - c->data), &h))
		return -3;
	play.pkt = mem_alloc(MTU);
	if (!play.pkt)
		return -3;
	a2dp_sink_setup(&sink, "sbc", h.rate);
	play.clip = c;
	play.pos = 0;
	play.flen = h.len;
	play.fsamples = h.samples;
	play.per = (MTU - A2DP_RTP_LEN - A2DP_MEDIA_HDR) / h.len;
	if (play.per > 15)
		play.per = 15;			/* the frame count field has 4 bits */
	play.rate = h.rate;
	play.seconds = seconds;
	play.ppm = ppm;
	play.jitter_us = jitter_ms * 1000U;
	play.seq = 0x1234;
	play.ts = 0;
	play.rng = 0x2545F491U;
	play.packets = 0;
	play.sent = 0;
	play.total = (uint64_t)seconds * h.rate;
	play.arrive = 0;
	loop_gap_reset();
	if (audio_play_source(&sink.src)) {
		mem_free(play.pkt);
		play.pkt = 0;
		return -3;
	}
	sink.on_close = done;
	play.active = play.sending = 1;
	play.t0 = uptime_us();
	build();
	play.feed_id = timer_start(FEED_US, FEED_US, feed, 0) + 1;
	if (!play.feed_id) {			/* no timer: the stream ends at once */
		play.sending = 0;
		a2dp_sink_end(&sink);
	}
	return 0;
}

uint32_t sbcplay_busy(void)
{
	return play.active;
}

static void bench(uint32_t frames)
{
	struct a2dp_time cold, warm;
	struct sbc_hdr h, f;
	struct sbc_dec *d;
	const struct sbc_clip *c;
	uint32_t dsz = (sbc_dec_size() + 7U) & ~7U, ram = dsz + SBC_FRAME_SAMPLES * 4U;
	uint32_t k, i, pos, size, errors, nf, t0, us, period;
	uint8_t *m;

	if (audio_busy() || play.active) {
		log_bare("@@SBCBENCH err busy");
		return;
	}
	m = mem_alloc(ram);
	if (!m) {
		log_bare("@@SBCBENCH err nomem");
		return;
	}
	d = (struct sbc_dec *)(void *)m;
	for (k = 0; k < SBC_CLIPS; k++) {
		c = &sbc_clips[k];
		size = (uint32_t)(c->end - c->data);
		memset(&cold, 0, sizeof(cold));
		memset(&warm, 0, sizeof(warm));
		sbc_dec_init(d);
		errors = pos = 0;
		if (sbc_hdr_parse(c->data, size, &h)) {
			log_bare("@@SBCBENCH clip=%s err header", c->name);
			continue;
		}
		for (i = 0; i < frames; i++) {
			if (sbc_hdr_parse(c->data + pos, size - pos, &f)) {
				errors++;
				break;
			}
			t0 = (uint32_t)uptime_us();
			if (sbc_decode(d, c->data + pos, size - pos, (int16_t *)(void *)(m + dsz),
				       &nf) != SBC_OK)
				errors++;
			us = (uint32_t)uptime_us() - t0;
			a2dp_time_add(i < A2DP_COLD ? &cold : &warm, us);
			pos += f.len;
			if (pos >= size)
				pos = 0;
			wdt_feed();
		}
		period = h.samples * 1000000U / h.rate;
		log_bare("@@SBCBENCH clip=%s rate=%lu mode=%s bitpool=%lu bytes=%lu frames=%lu "
			 "errors=%lu cold=%lu/%lu/%lu warm=%lu/%lu/%lu period=%lu load=%lu.%lu%%",
			 c->name, UL(h.rate), mode_names[h.mode], UL(h.bitpool), UL(h.len),
			 UL(cold.n + warm.n), UL(errors), UL(cold.min), UL(avg(&cold)),
			 UL(cold.max), UL(warm.min), UL(avg(&warm)), UL(warm.max), UL(period),
			 UL(avg(&warm) * 100U / period), UL(avg(&warm) * 1000U / period % 10U));
	}
	mem_free(m);
	log_bare("@@SBCBENCH ok clips=%lu frames=%lu asic=%lu ram=%lu heap=%lu", UL(SBC_CLIPS),
		 UL(frames), UL(aud_hal_asic_hz()), UL(ram),
		 UL(((ram + HEAP_ALIGN - 1U) & ~(uint32_t)(HEAP_ALIGN - 1)) + HEAP_HDR));
}

static void loopgap(const char *what)
{
	log_bare("@@LOOPGAP %smax=%lu passes=%lu over5=%lu over10=%lu over20=%lu over40=%lu "
		 "sliced=%lu", what, UL(loop_gap.max_us), UL(loop_gap.passes),
		 UL(loop_gap.over[0]), UL(loop_gap.over[1]), UL(loop_gap.over[2]),
		 UL(loop_gap.over[3]), UL(screen_sliced()));
}

void sbc_cmd(const struct cmd *c)
{
	struct screen_tx_stats t;
	int r;

	if (c->type == CMD_SBCBENCH) {
		bench(c->value);
	} else if (c->type == CMD_SBCPLAY) {
		r = sbcplay_start(c->value, c->ivalue, c->value2, c->value3);
		if (r == -1)
			log_bare("@@SBCPLAY err busy");
		else if (r == -2)
			log_bare("@@SBCPLAY err noclip n=%lu count=%lu", UL(c->value3),
				 UL(SBC_CLIPS));
		else if (r)
			log_bare("@@SBCPLAY err start");
		else
			log_bare("@@SBCPLAY ok clip=%s rate=%lu s=%lu ppm=%ld jitter=%lu per=%lu "
				 "flen=%lu", play.clip->name, UL(play.rate), UL(play.seconds),
				 (long)play.ppm, UL(c->value2), UL(play.per), UL(play.flen));
	} else if (c->type == CMD_SCREENSLICE) {
		screen_set_sliced(c->value);
		screen_tx_get(&t);
		log_bare("@@SCREENSLICE ok %lu packets=%lu writes=%lu waits=%lu timerfails=%lu "
			 "maxqueued=%lu", UL(screen_sliced()), UL(t.packets), UL(t.writes),
			 UL(t.waits), UL(t.timer_fails), UL(t.max_queued));
	} else if (c->type == CMD_LOOPGAP) {
		loopgap("");
	} else if (c->type == CMD_LOOPGAP_RESET) {
		loopgap("reset ");
		loop_gap_reset();
	}
}
