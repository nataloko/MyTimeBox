/*
 * mp3src.h: an MP3 PCM source for the audio player (block 7, README "Block 7").
 *
 *   byte range in flash (or anything with a read function)
 *     -> mp3_in: chunked reader into an input buffer (at most
 *        MP3_READ_CHUNK bytes per read call, never across an aligned
 *        MP3_READ_CHUNK window: one stage 1 call each through flash.c)
 *     -> mp3_sync: first frame (skips junk before it), and again after a
 *        frame that does not decode
 *     -> Helix fixed point decoder (third_party/helix-mp3), one frame per
 *        call, timed with timer A (uptime_us); mono only (plan 18 R1: a
 *        stereo stream is refused at open)
 *     -> PCM frames of the stream's rate and channels -> audio.c's fill()
 *
 * Loop mode (plan 16 D6, alarm rings: voice_ring): when the data ends the
 * source goes back to the first frame of the same range and decodes on
 * into the same stream (no AUDIO_FILL_END, so the player neither drains
 * nor plays a lead in). The decoder's state is kept across the join; it
 * only touches the first ~1060 output samples of a pass, which the
 * encoder delay covers. If the range starts with a gapless tag
 * (tools/make-voice.py)
 *
 *   "TBXG skip=<s> n=<n>\n"   (ASCII, no 0xFF: an older build's frame
 *                               sync skips it as junk before the first frame)
 *
 * each pass hands out decoded samples s .. s + n - 1 only (s: the encoder
 * delay plus the decoder delay; n: the sound's length) and restarts as
 * soon as it has them, so the last real sample of a pass is followed by
 * the first of the next. Without a tag the loop mode is off: the stream
 * ends as before and the caller starts it again. Outside the loop mode
 * the tag is not read (skipped as junk, as before).
 *
 * Pure apart from the decoder, the heap (mem_alloc) and uptime_us: runs on
 * the host in the tests (test/host_voice.c, test/host_audio.c).
 */
#ifndef MP3SRC_H
#define MP3SRC_H

#include <stdint.h>
#include "audio.h"

#define MP3_IN_BYTES    2048U	/* input buffer: the longest frame accepted (1441 bytes) and the next header */
#define MP3_IN_LOW      (MP3_IN_BYTES - 512U)	/* topped up when fewer bytes are left */
#define MP3_READ_CHUNK  1024U	/* bytes per read call, inside one aligned window of this size */
#define MP3_PCM_MAX     1152U	/* samples per frame accepted: MPEG-2 / 2.5 mono or stereo, MPEG-1 mono */
#define MP3_COLD_FRAMES 3U	/* the first decodes of a stream are timed apart (cold caches) */
#define MP3_TRIES       8U	/* decode attempts (resyncs) per fill call at most */
#define MP3_TAG_MAX     40U	/* gapless tag: bytes at most, newline included */
#define MP3_TAG_SKIP_MAX 0x10000U	/* samples skipped at a start at most */
/* Heap an open source takes, headers included (ARM build, plan 18): the 8
 * Helix blocks of the mono decoder (13,432) and the input and PCM block
 * (4,360); the firmware logs it as "decoder 17716 bytes (heap 17792)" */
#define MP3_SRC_HEAP    17792U

typedef uint32_t (*mp3_read_fn)(uint32_t addr, void *dst, uint32_t len);	/* 1 ok */

/* ---- chunked reader of a byte range ----------------------------------------- */

struct mp3_in {
	mp3_read_fn rd;
	uint32_t pos, end;		/* next address to read, end of the range */
	uint8_t *buf;
	uint32_t size;
	uint32_t off, len;		/* unread data at buf[off .. off + len) */
	uint32_t reads, bytes, errors;	/* read calls, bytes read, failed reads */
};

void mp3_in_init(struct mp3_in *in, mp3_read_fn rd, uint32_t addr, uint32_t n,
		 uint8_t *buf, uint32_t size);
/* Move the unread bytes to the front, then read until the buffer is full
 * or the range ends. 0 ok, -1 a read failed (counted). */
int mp3_in_fill(struct mp3_in *in);
void mp3_in_skip(struct mp3_in *in, uint32_t n);	/* n <= len */
uint32_t mp3_in_eof(const struct mp3_in *in);		/* the whole range was read */

/* ---- Layer III frame header (pure) -------------------------------------------- */

struct mp3_hdr {
	uint32_t version;		/* 0 MPEG-1, 1 MPEG-2, 2 MPEG-2.5 */
	uint32_t rate, kbps, channels;
	uint32_t samples;		/* PCM frames (per channel) */
	uint32_t len;			/* bytes, padding included */
};

/* 0 if b[0..3] is a Layer III header this source decodes (not free
 * format, at most MP3_PCM_MAX samples), else -1 */
int mp3_hdr_parse(const uint8_t *b, struct mp3_hdr *h);
/* First frame in buf[0 .. n): a header found by MP3FindSyncWord that
 * parses and is followed by another header of the same version, rate and
 * channels (or ends exactly at n when eof: the last frame). Returns its
 * offset; or -1 with *drop = the bytes before which no frame can start
 * (more data is needed to decide about the rest; at eof the rest holds no
 * frame). */
int mp3_sync(const uint8_t *buf, uint32_t n, uint32_t eof, uint32_t *drop);

/* Gapless tag "TBXG skip=<s> n=<n>\n" at b[0 .. len): its length (the
 * newline included) with *skip and *n set, or 0 if there is none or it is
 * malformed (n 0, s above MP3_TAG_SKIP_MAX, more than 9 digits). Pure. */
uint32_t mp3_tag_parse(const uint8_t *b, uint32_t len, uint32_t *skip, uint32_t *n);

/* ---- the source ------------------------------------------------------------- */

struct mp3_time {
	uint32_t n, min, max;		/* microseconds */
	uint64_t sum;
};

struct mp3_stats {
	uint32_t frames;		/* decoded */
	uint32_t errors;		/* MP3Decode errors */
	uint32_t resyncs;		/* syncs after the first one */
	uint32_t lead;			/* bytes before the first frame */
	uint32_t skipped;		/* bytes dropped by the resyncs */
	uint32_t samples;		/* PCM frames handed to the player */
	uint32_t kbps_first, kbps_min, kbps_max;
	int32_t last_err;		/* last MP3Decode error code */
	uint32_t ram, heap;		/* bytes requested; heap use with headers */
	uint32_t read_us_max;		/* longest top up (flash reads) */
	uint32_t loops;			/* loop mode: restarts at the first frame */
	uint32_t tag_dropped;		/* loop mode: a pass gave nothing with the tag's
					 * trimming, so it was dropped */
	struct mp3_time cold, warm;	/* MP3Decode time, first MP3_COLD_FRAMES / the rest */
	const char *end;		/* why the stream ended, 0 while it runs */
};

struct mp3_src {
	struct audio_source src;
	void *dec;			/* Helix decoder (HMP3Decoder) */
	uint8_t *mem;			/* input buffer and PCM, one heap block */
	int16_t *pcm;
	struct mp3_in in;
	uint32_t addr, size;		/* the byte range */
	uint32_t pcm_pos, pcm_len;	/* PCM frames in pcm */
	uint32_t synced, ended, decodes;
	uint32_t loop;			/* set before open: loop mode (alarm rings) */
	uint32_t tag_len, skip, total;	/* loop mode: the gapless tag's bytes, samples
					 * skipped at each start, samples per pass
					 * (0: no tag, no trimming) */
	uint32_t pdec, ppos, pvis;	/* this pass: decodes, PCM frames decoded, handed out */
	uint32_t wrap;			/* the pass is over: restart before the next decode */
	struct mp3_stats st;
};

enum { MP3_END = -1, MP3_AGAIN = 0, MP3_FRAME = 1 };

/* Set up the source for addr .. addr + size (nothing allocated yet; loop
 * mode off: set m->loop = 1 after this for a ring). */
void mp3_src_init(struct mp3_src *m, const char *name, mp3_read_fn rd, uint32_t addr,
		  uint32_t size);
/* src.open: allocate the decoder and buffers, read, find the first frame,
 * set src.rate and src.channels. 0 ok; -1 (nothing left allocated; st.end
 * "stereo" for a first frame with more channels than MAX_NCHAN). */
int mp3_open(struct mp3_src *m);
/* Decode the next frame into m->pcm (pcm_len frames): MP3_FRAME; a frame
 * whose data is bad gives its length of silence (MP3_FRAME, counted);
 * MP3_AGAIN: no output but progress (bytes dropped by a resync); MP3_END:
 * the range is over (or a read failed, or the format changed). In loop
 * mode the end of the range (or of a pass of the tag) restarts instead;
 * a frame wholly inside the tag's skip gives MP3_FRAME with no PCM. */
int mp3_decode(struct mp3_src *m);
void mp3_close(struct mp3_src *m);	/* src.close: frees everything */

#endif
