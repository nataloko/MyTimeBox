/*
 * a2dp.h: the A2DP sink audio pipeline (Bluetooth stage 3, README
 * "Bluetooth stage 3"; design: analysis/bt/04-a2dp-audio.md section 4).
 *
 *   AVDTP media packet (from the host stack in stage 4, from the canned
 *   stream of app/sbcplay.c in stage 3), main context
 *     -> a2dp_sink_media: RTP header (12 bytes, CSRCs, extension, padding),
 *        sequence gaps counted, SBC media payload header (frame count;
 *        fragmented frames refused), every frame's header checked
 *     -> jitter queue: whole SBC frames, A2DP_QUEUE_BYTES; full: the oldest
 *        frames are dropped down to the target level (overrun)
 *     -> the source's fill (audio.c, main context): start up prefill to
 *        A2DP_TARGET_MS plus half the largest packet (the level then
 *        averages the target as packets come and go), then one frame
 *        decoded at a time (sbcdec.c) into a
 *        PCM buffer that keeps one frame of lookahead
 *     -> rate matching: the jitter queue level, measured after every
 *        decode, averaged over about 1.5 s, drives a PI controller whose
 *        output (ppm) drops
 *        or inserts single stereo samples with an A2DP_XFADE sample
 *        crossfade
 *     -> the player's ring of DMA blocks (audio.c; volume there)
 *   Underrun (queue empty while playing): the PCM left is faded out,
 *   silence until the prefill level is back, then a fade in. A frame that
 *   does not decode becomes a frame of silence between a fade out and a
 *   fade in. Stream end (AVDTP suspend): the queue plays out, the last
 *   samples fade out, the source ends.
 *
 * The rate is fixed per stream (AVDTP configuration; the DAC divider is
 * exact for 44100 and 48000 at the 120 MHz asic clock); frames of another
 * rate are refused. Pure apart from the decoder, the heap (mem_alloc) and
 * uptime_us (decode times): runs on the host (test/host_sbc.c,
 * test/host_a2dp.c).
 */
#ifndef A2DP_H
#define A2DP_H

#include <stdint.h>
#include "audio.h"
#include "sbcdec.h"

#define A2DP_QUEUE_BYTES 8192U		/* jitter queue (a power of two): 66 frames of 119 bytes, 191 ms */
#define A2DP_TARGET_MS   70U		/* prefill and the controller's level target */
#define A2DP_HOLD_MAX_MS 140U		/* highest start level held (an overshoot above is trimmed) */
#define A2DP_FADE        128U		/* fade out / in at an underrun or a bad frame */
#define A2DP_XFADE       32U		/* crossfade of a sample insert or drop */
#define A2DP_PCM_FRAMES  (4U * SBC_FRAME_SAMPLES)	/* decoded PCM held (2 KiB) */
#define A2DP_PPM_MAX     500		/* controller output limit */
#define A2DP_KP_US       100		/* P: 1 ppm per 100 us of level error */
#define A2DP_KI_SHIFT    34		/* I: ppm = sum(error us x dt us) >> 34 */
#define A2DP_AVG_SHIFT   9		/* level average: 1/512 per decoded frame */
#define A2DP_COLD        3U		/* first decodes timed apart (cold caches) */
#define A2DP_RTP_LEN     12U
#define A2DP_MEDIA_HDR   1U		/* SBC media payload header (A2DP 1.3, 4.3.4) */

/* ---- RTP (RFC 3550) ------------------------------------------------------------ */

struct a2dp_rtp {
	uint32_t seq, ts, ssrc, pt, marker;
	uint32_t off, len;		/* payload: after CSRCs and extension, padding removed */
};

/* 0 if p[0..n) is an RTP version 2 packet with a payload; -1 otherwise */
int a2dp_rtp_parse(const uint8_t *p, uint32_t n, struct a2dp_rtp *r);

/* ---- jitter queue: whole frames, oldest first ---------------------------------- */

struct a2dp_q {
	uint8_t *mem;
	uint32_t size;			/* a power of two: the offsets run free */
	uint32_t head, tail;		/* bytes, free running */
	uint32_t frames;		/* queued */
	uint32_t samples;		/* PCM frames they decode to */
};

void a2dp_q_init(struct a2dp_q *q, uint8_t *mem, uint32_t size);
uint32_t a2dp_q_fits(const struct a2dp_q *q, uint32_t len);	/* 1 if a frame of len fits */
/* Append one frame of len bytes (samples PCM frames). 0 ok, -1 no room. */
int a2dp_q_push(struct a2dp_q *q, const uint8_t *f, uint32_t len, uint32_t samples);
/* Take the oldest frame into dst (max bytes): its length, 0 if empty. */
uint32_t a2dp_q_pop(struct a2dp_q *q, uint8_t *dst, uint32_t max);

/* ---- rate controller ------------------------------------------------------------ */

struct a2dp_rc {
	int32_t target_us;
	int32_t avg_q8;			/* level average, us << 8 */
	int64_t integ;			/* sum of error x dt, us x us */
	int32_t ppm;			/* output: + drop samples (queue too full), - insert */
};

void a2dp_rc_init(struct a2dp_rc *c, uint32_t target_us);
/* (Re)start at a level: the average starts at avg_us, the level is held
 * at target_us from now on; the integral (the clock offset) is kept. */
void a2dp_rc_restart(struct a2dp_rc *c, uint32_t avg_us, uint32_t target_us);
/* One measurement of the level after a decode of dt_us of audio: new ppm. */
int32_t a2dp_rc_update(struct a2dp_rc *c, uint32_t level_us, uint32_t dt_us);

/* ---- PCM operations (interleaved stereo int16, n frames) ------------------------ */

/* Remove one frame at p with an A2DP_XFADE crossfade: frames p .. p + XFADE
 * - 1 slide from x[k] towards x[k + 1], x[p + XFADE] is dropped. Needs
 * p + A2DP_XFADE + 1 < n. */
void a2dp_pcm_drop(int16_t *b, uint32_t n, uint32_t p);
/* Add one frame at p (b has room for n + 1): frames p .. p + XFADE - 1
 * slide from x[k] towards x[k - 1], then x[p + XFADE - 1] repeats. Needs
 * 1 <= p and p + A2DP_XFADE <= n. */
void a2dp_pcm_insert(int16_t *b, uint32_t n, uint32_t p);
/* Linear fade of n frames: in (gain (i + 1) / len) or out ((len - 1 - i) /
 * len) over the first len of them; out sets the rest to 0. */
void a2dp_pcm_fade(int16_t *b, uint32_t n, uint32_t len, uint32_t in);

/* ---- AVRCP absolute volume (0..127) <-> our volume (0..100) --------------------- */

uint32_t a2dp_avrcp_to_volume(uint32_t v);	/* round(v x 100 / 127) */
uint32_t a2dp_volume_to_avrcp(uint32_t vol);	/* round(vol x 127 / 100) */

/* ---- the sink: an audio source fed from outside ---------------------------------- */

enum a2dp_state { A2DP_CLOSED, A2DP_BUFFERING, A2DP_PLAYING };

struct a2dp_time {
	uint32_t n, min, max;		/* microseconds */
	uint64_t sum;
};

void a2dp_time_add(struct a2dp_time *t, uint32_t us);

/* The first bad input frame of a stream (Bluetooth stage 5, plan 3.6: a
 * 6 hour run counted one without detail) */
enum a2dp_bad_why { A2DP_BAD_NONE, A2DP_BAD_HEADER, A2DP_BAD_SHORT, A2DP_BAD_RATE, A2DP_BAD_QUEUE };

struct a2dp_bad_in {
	uint32_t why;			/* enum a2dp_bad_why; A2DP_BAD_NONE: none yet */
	uint32_t seq;			/* RTP sequence number of the packet */
	uint32_t frames, index;		/* frames the payload header announced, the bad one (from 0) */
	uint32_t len;			/* packet bytes (RTP header included) */
	uint32_t flen, frate;		/* the frame's parsed length and rate, 0 if it did not parse */
	uint32_t nhdr;			/* bytes in hdr (fewer at the end of the packet) */
	uint8_t hdr[4];			/* its first bytes */
};

const char *a2dp_bad_name(uint32_t why);	/* "header", "short", "rate", "queue" */

struct a2dp_stats {
	uint32_t packets, bytes;	/* media packets and their bytes accepted */
	uint32_t bad_packets;		/* RTP or payload header unusable */
	uint32_t fragmented;		/* refused: fragmented SBC frame */
	uint32_t lost;			/* packets missing by RTP sequence number */
	uint32_t frames_in;		/* frames queued */
	uint32_t bad_frames_in;		/* frame header bad, cut short, other rate */
	struct a2dp_bad_in bad_in;	/* the first of them */
	uint32_t overruns, dropped;	/* queue full events, frames dropped for them */
	uint32_t prestart;		/* frames trimmed to the target before the player
					 * first asked for samples (its cold start lead in,
					 * AUDIO_AMP_WAKE_MS, outlasts the queue): not an
					 * overrun */
	uint32_t decoded, bad_frames;	/* decodes; those that failed (silence) */
	uint32_t underruns;		/* queue ran dry while playing */
	uint32_t starts;		/* prefill reached (first start and after underruns) */
	uint32_t inserts, drops;	/* rate matching */
	uint32_t silence;		/* PCM frames of silence while buffering */
	uint32_t samples;		/* PCM frames handed to the player */
	uint32_t level_min_us, level_max_us;	/* while playing, after each decode */
	uint32_t queue_max;		/* most frames queued */
	int32_t ppm_min, ppm_max;	/* controller output while playing */
	struct a2dp_time cold, warm;	/* decode time per frame */
	const char *end;		/* why the stream ended, 0 while it runs */
};

struct a2dp_sink {
	struct audio_source src;
	uint32_t rate;			/* stream rate (AVDTP configuration) */
	uint32_t state;			/* enum a2dp_state */
	uint32_t ending;		/* suspended: play out, then end */
	uint32_t pulled;		/* the player has asked for samples since open */
	uint8_t *mem;			/* one heap block: decoder, queue, frame, PCM */
	struct sbc_dec *dec;
	struct a2dp_q q;
	uint8_t *frame;			/* one frame popped from the queue */
	int16_t *pcm;
	uint32_t pcm_pos, pcm_len;	/* frames; pcm_pos >= 1 keeps the last frame played */
	uint32_t fade_next;		/* fade in the next decoded frame */
	int32_t acc;			/* rate matching accumulator, ppm x frames */
	uint32_t seq_next, seq_ok;	/* RTP sequence */
	uint32_t pkt_max;		/* most PCM frames one packet brought */
	uint32_t frame_samples;		/* PCM frames of the last frame queued */
	uint32_t ram, heap;		/* bytes requested; heap use with headers */
	struct a2dp_rc rc;
	struct a2dp_stats st;
	void (*on_close)(struct a2dp_sink *s);	/* called by the source's close */
};

/* Set up (nothing allocated): src.open allocates, src.close frees. */
void a2dp_sink_setup(struct a2dp_sink *s, const char *name, uint32_t rate);
/* One AVDTP media packet (RTP header, SBC media payload header, frames). */
void a2dp_sink_media(struct a2dp_sink *s, const uint8_t *p, uint32_t n);
void a2dp_sink_end(struct a2dp_sink *s);	/* stream suspended or closed by the peer */
uint32_t a2dp_sink_level_us(const struct a2dp_sink *s);	/* the jitter queue's */
/* The level held since the last start while playing, else 0 (the delay report). */
uint32_t a2dp_sink_held_us(const struct a2dp_sink *s);

#endif
