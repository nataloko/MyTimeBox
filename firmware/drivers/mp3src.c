/*
 * mp3src.c: MP3 PCM source on the Helix fixed point decoder (block 7,
 * README "Block 7"; interface in mp3src.h).
 *
 * Memory, all from the heap and only while a stream is open: the Helix
 * state (8 blocks, 13,364 bytes on the ARM build with MAX_NCHAN 1, mono
 * only since plan 18 R1; 23,816 in stereo: MP3DecInfo with the
 * 1,940 byte main data buffer, the frame header, side info, scale factor,
 * Huffman, dequantiser, IMDCT and subband states; third_party/helix-mp3
 * real/buffers.c) and one block for the input buffer (MP3_IN_BYTES) and
 * one frame of PCM (MP3_PCM_MAX samples). Helix's malloc and free are
 * mp3_malloc and mp3_free below (build.sh: -Dmalloc=mp3_malloc
 * -Dfree=mp3_free for its files), which count the bytes. In all
 * MP3_SRC_HEAP bytes of heap (mp3src.h).
 *
 * Mono only (plan 18 R1): Helix's buffers are sized for MAX_NCHAN 1
 * channel, so a frame with two must never reach MP3Decode. mp3_open
 * refuses a stream whose first frame has two ("stereo"), and every later
 * frame must have the stream's channels before it is decoded (else the
 * stream ends, "format-change"); Helix's own header unpacking refuses one
 * too (third_party/helix-mp3/UPSTREAM.md).
 *
 * Decoding (mp3_decode, one frame per call):
 *   - top up the input when fewer than MP3_IN_LOW bytes are left
 *     (mp3_in_fill: read calls of at most MP3_READ_CHUNK bytes inside one
 *     aligned window, so each is one stage 1 call of flash.c)
 *   - not in sync (start, or after a frame that did not parse): mp3_sync
 *     finds the next frame (MP3FindSyncWord, then the header and the next
 *     header must agree), the bytes before it are dropped (the junk lead
 *     of some VOICE entries; counted)
 *   - every frame's header is checked first (same rate and channels as
 *     the stream, at most MP3_PCM_MAX samples, whole frame in the buffer)
 *   - MP3Decode, timed with uptime_us (timer A, 1 us): the first
 *     MP3_COLD_FRAMES calls of a stream apart (code and tables not yet in
 *     the caches), the rest as warm
 *   - errors: a frame whose header or side info does not parse is
 *     skipped one byte at a time through a resync; a frame that parsed
 *     but whose data is bad (bit reservoir not filled, scale factors,
 *     Huffman codes, ...) was consumed by Helix, which zeroed the output:
 *     it plays as one frame of silence. Every error is counted; nothing
 *     can stall, every call consumes bytes or ends the stream.
 * The LAME "Info" frame at the start of most VOICE entries is a valid
 * frame with no audio data: it decodes to one frame of silence.
 *
 * Loop mode (plan 16 D6, mp3src.h): the end of the data, or the end of a
 * pass of the gapless tag, sets wrap; the next decode puts the reader
 * back at the first byte after the tag and syncs again, keeping the
 * Helix state (main data buffer, overlap and filterbank history). The
 * first frame of a LAME stream has no bit reservoir (main_data_begin 0),
 * and the old overlap and history reach at most 576 + 480 output samples
 * into the new pass, inside the skip (LAME's 576 + the decoder's 529).
 * A pass that hands out nothing with the tag's trimming (a wrong tag)
 * drops the trimming; a pass without a single frame ends the stream.
 */
#include "platform.h"
#include "mp3src.h"
#include "mp3dec.h"

static struct mp3_stats *acct;		/* stats of the stream allocating now */

/* Helix's allocator (buffers.c, through -Dmalloc / -Dfree) */
void *mp3_malloc(__SIZE_TYPE__ n);
void mp3_free(void *p);

void *mp3_malloc(__SIZE_TYPE__ n)
{
	void *p = mem_alloc((uint32_t)n);

	if (p && acct) {
		acct->ram += (uint32_t)n;
		acct->heap += (((uint32_t)n + HEAP_ALIGN - 1) & ~(uint32_t)(HEAP_ALIGN - 1)) +
			      HEAP_HDR;
	}
	return p;
}

void mp3_free(void *p)
{
	mem_free(p);
}

/* ---- chunked reader --------------------------------------------------------------- */

void mp3_in_init(struct mp3_in *in, mp3_read_fn rd, uint32_t addr, uint32_t n,
		 uint8_t *buf, uint32_t size)
{
	in->rd = rd;
	in->pos = addr;
	in->end = addr + n;
	in->buf = buf;
	in->size = size;
	in->off = in->len = 0;
	in->reads = in->bytes = in->errors = 0;
}

int mp3_in_fill(struct mp3_in *in)
{
	uint32_t n;

	if (in->off) {
		memmove(in->buf, in->buf + in->off, in->len);
		in->off = 0;
	}
	while (in->len < in->size && in->pos < in->end) {
		n = MP3_READ_CHUNK - (in->pos & (MP3_READ_CHUNK - 1));
		if (n > in->size - in->len)
			n = in->size - in->len;
		if (n > in->end - in->pos)
			n = in->end - in->pos;
		in->reads++;
		if (!in->rd(in->pos, in->buf + in->len, n)) {
			in->errors++;
			return -1;
		}
		in->pos += n;
		in->len += n;
		in->bytes += n;
	}
	return 0;
}

void mp3_in_skip(struct mp3_in *in, uint32_t n)
{
	if (n > in->len)
		n = in->len;
	in->off += n;
	in->len -= n;
}

uint32_t mp3_in_eof(const struct mp3_in *in)
{
	return in->pos >= in->end;
}

/* ---- frame header ------------------------------------------------------------------- */

static const uint16_t kbps_tab[2][16] = {
	{ 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 },	/* MPEG-1 */
	{ 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 },	/* MPEG-2, 2.5 */
};
static const uint16_t rate_tab[3][3] = {
	{ 44100, 48000, 32000 }, { 22050, 24000, 16000 }, { 11025, 12000, 8000 },
};

int mp3_hdr_parse(const uint8_t *b, struct mp3_hdr *h)
{
	uint32_t v = (uint32_t)(b[1] >> 3) & 3U, bri = (uint32_t)b[2] >> 4;
	uint32_t sri = (uint32_t)(b[2] >> 2) & 3U;

	if (b[0] != 0xFF || (b[1] & 0xE0) != 0xE0 || v == 1 || ((b[1] >> 1) & 3) != 1 ||
	    bri == 0 || bri == 15 || sri == 3)
		return -1;
	h->version = v == 3 ? 0 : v == 2 ? 1 : 2;
	h->rate = rate_tab[h->version][sri];
	h->kbps = kbps_tab[h->version ? 1 : 0][bri];
	h->channels = (b[3] >> 6) == 3 ? 1 : 2;
	h->samples = h->version ? 576 : 1152;
	h->len = (h->version ? 72U : 144U) * h->kbps * 1000U / h->rate + ((b[2] >> 1) & 1U);
	return h->samples * h->channels <= MP3_PCM_MAX ? 0 : -1;
}

int mp3_sync(const uint8_t *buf, uint32_t n, uint32_t eof, uint32_t *drop)
{
	struct mp3_hdr h, h2;
	uint32_t i = 0;
	int k;

	while (i + 1 < n) {
		k = MP3FindSyncWord((unsigned char *)buf + i, (int)(n - i));
		if (k < 0)
			break;
		i += (uint32_t)k;
		if (i + 4 > n) {
			*drop = eof ? n : i;
			return -1;
		}
		if (mp3_hdr_parse(buf + i, &h)) {
			i++;
			continue;
		}
		if (eof && i + h.len == n)
			return (int)i;		/* the last frame of the range */
		if (i + h.len + 4 <= n) {
			if (!mp3_hdr_parse(buf + i + h.len, &h2) && h2.version == h.version &&
			    h2.rate == h.rate && h2.channels == h.channels)
				return (int)i;
			i++;
			continue;
		}
		if (eof) {			/* runs past the end: not a whole frame */
			i++;
			continue;
		}
		*drop = i;			/* the next header is not read yet */
		return -1;
	}
	/* no sync word: keep a last 0xFF, which may start one */
	*drop = eof || !n ? n : buf[n - 1] == 0xFF ? n - 1 : n;
	return -1;
}

/* ---- gapless tag --------------------------------------------------------------------- */

uint32_t mp3_tag_parse(const uint8_t *b, uint32_t len, uint32_t *skip, uint32_t *n)
{
	static const char *const keys[2] = { "TBXG skip=", " n=" };
	const char *k;
	uint32_t i = 0, f, d, v[2];

	if (len > MP3_TAG_MAX)
		len = MP3_TAG_MAX;
	for (f = 0; f < 2; f++) {
		for (k = keys[f]; *k; k++, i++)
			if (i >= len || b[i] != (uint8_t)*k)
				return 0;
		v[f] = 0;
		for (d = 0; i < len && b[i] >= '0' && b[i] <= '9' && d < 9; d++, i++)
			v[f] = v[f] * 10U + (uint32_t)(b[i] - '0');
		if (!d)
			return 0;
	}
	if (i >= len || b[i] != '\n' || !v[1] || v[0] > MP3_TAG_SKIP_MAX)
		return 0;
	*skip = v[0];
	*n = v[1];
	return i + 1;
}

/* ---- the source -------------------------------------------------------------------- */

static void end(struct mp3_src *m, const char *why)
{
	m->ended = 1;
	if (!m->st.end)
		m->st.end = why;
}

/* The data is over: in loop mode the next decode restarts (0), else the
 * stream ends (-1). A pass that handed out nothing drops the tag's
 * trimming; one without a frame ends the stream (it would never play). */
static int data_end(struct mp3_src *m)
{
	if (!m->loop || !m->pdec) {
		end(m, m->decodes ? "end-of-data" : "no-frame");
		return -1;
	}
	if (!m->pvis && m->total) {
		m->skip = m->total = 0;
		m->st.tag_dropped = 1;
	}
	m->wrap = 1;
	return 0;
}

/* loop mode: back to the first frame, the decoder state kept */
static void restart(struct mp3_src *m)
{
	m->in.pos = m->addr + m->tag_len;
	m->in.end = m->addr + m->size;
	m->in.off = m->in.len = 0;
	m->synced = m->wrap = 0;
	m->pdec = m->ppos = m->pvis = 0;
	m->pcm_pos = m->pcm_len = 0;
	m->st.loops++;
}

/* A frame was decoded into pcm[0 .. pcm_len): count it in the pass and,
 * with the tag, hand out only the samples skip .. skip + total - 1 of the
 * pass; the pass is over once they are all decoded. */
static void trim(struct mp3_src *m)
{
	uint32_t p = m->ppos, l = m->pcm_len, lo = 0, hi = l, a = m->skip, b = m->skip + m->total;

	m->ppos += l;
	if (m->total) {
		lo = a > p ? (a - p < l ? a - p : l) : 0;
		hi = b > p ? (b - p < l ? b - p : l) : 0;
		if (hi < lo)
			hi = lo;
		if (m->ppos >= b)
			m->wrap = 1;
	}
	m->pcm_pos = lo;
	m->pcm_len = hi;
	m->pvis += hi - lo;
}

static void time_add(struct mp3_time *t, uint32_t us)
{
	if (!t->n || us < t->min)
		t->min = us;
	if (us > t->max)
		t->max = us;
	t->n++;
	t->sum += us;
}

/* Top up the input when it runs low. 0 ok, -1 read error (stream ended). */
static int top_up(struct mp3_src *m)
{
	uint64_t t0;
	uint32_t us;

	if (m->in.len >= MP3_IN_LOW || mp3_in_eof(&m->in))
		return 0;
	t0 = uptime_us();
	if (mp3_in_fill(&m->in)) {
		end(m, "read-error");
		return -1;
	}
	us = (uint32_t)(uptime_us() - t0);
	if (us > m->st.read_us_max)
		m->st.read_us_max = us;
	return 0;
}

/* Find the next frame: 1 in sync, 0 bytes dropped (call again), -1 end. */
static int sync_step(struct mp3_src *m)
{
	uint32_t drop;
	int k;

	if (top_up(m))
		return -1;
	k = mp3_sync(m->in.buf + m->in.off, m->in.len, mp3_in_eof(&m->in), &drop);
	if (k < 0) {
		if (m->pdec)
			m->st.skipped += drop;
		else if (!m->st.loops)
			m->st.lead += drop;
		mp3_in_skip(&m->in, drop);
		if (mp3_in_eof(&m->in) && !m->in.len)
			return data_end(m) ? -1 : 0;
		return 0;
	}
	if (m->pdec) {			/* after the first sync of a pass: a resync */
		m->st.resyncs++;
		m->st.skipped += (uint32_t)k;
	} else if (!m->st.loops) {
		m->st.lead += (uint32_t)k;
	}
	mp3_in_skip(&m->in, (uint32_t)k);
	m->synced = 1;
	return 1;
}

int mp3_decode(struct mp3_src *m)
{
	MP3FrameInfo fi;
	struct mp3_hdr h;
	unsigned char *p, *start;
	uint64_t t0;
	uint32_t us;
	int left, err, r;

	if (m->ended)
		return MP3_END;
	if (m->wrap)
		restart(m);
	if (!m->synced) {
		r = sync_step(m);
		if (r <= 0)
			return r < 0 ? MP3_END : MP3_AGAIN;
	}
	if (top_up(m))
		return MP3_END;
	if (m->in.len < 4 && mp3_in_eof(&m->in))
		return data_end(m) ? MP3_END : MP3_AGAIN;
	start = m->in.buf + m->in.off;
	if (m->in.len < 4 || mp3_hdr_parse(start, &h)) {
		m->st.errors++;
		m->st.last_err = ERR_MP3_INVALID_FRAMEHEADER;
		mp3_in_skip(&m->in, 1);
		m->synced = 0;
		return MP3_AGAIN;
	}
	if (h.rate != m->src.rate || h.channels != m->src.channels) {
		end(m, "format-change");
		return MP3_END;
	}
	if (h.len > m->in.len) {
		/* only at the end: the input holds MP3_IN_LOW */
		if (m->loop && m->pdec) {
			data_end(m);		/* restarts */
			return MP3_AGAIN;
		}
		end(m, "truncated-frame");
		return MP3_END;
	}
	p = start;
	left = (int)m->in.len;
	t0 = uptime_us();
	err = MP3Decode(m->dec, &p, &left, m->pcm, 0);
	us = (uint32_t)(uptime_us() - t0);
	time_add(m->decodes < MP3_COLD_FRAMES ? &m->st.cold : &m->st.warm, us);
	m->decodes++;
	m->pdec++;
	if (err == ERR_MP3_NONE) {
		MP3GetLastFrameInfo(m->dec, &fi);
		m->pcm_len = (uint32_t)fi.outputSamps / h.channels;
		m->pcm_pos = 0;
		m->st.frames++;
		if (!m->st.kbps_min || h.kbps < m->st.kbps_min)
			m->st.kbps_min = h.kbps;
		if (h.kbps > m->st.kbps_max)
			m->st.kbps_max = h.kbps;
		mp3_in_skip(&m->in, (uint32_t)(p - start));
		trim(m);
		return MP3_FRAME;
	}
	m->st.errors++;
	m->st.last_err = err;
	if (err == ERR_MP3_MAINDATA_UNDERFLOW || (err <= ERR_MP3_INVALID_SCALEFACT &&
						  err >= ERR_MP3_INVALID_SUBBAND)) {
		/* the frame was consumed and its output zeroed: one frame of silence */
		m->pcm_len = h.samples;
		m->pcm_pos = 0;
		memset(m->pcm, 0, h.samples * h.channels * sizeof(int16_t));
		mp3_in_skip(&m->in, h.len);
		trim(m);
		return MP3_FRAME;
	}
	mp3_in_skip(&m->in, 1);			/* header or side info: resync */
	m->synced = 0;
	return MP3_AGAIN;
}

void mp3_close(struct mp3_src *m)
{
	if (m->dec)
		MP3FreeDecoder(m->dec);
	m->dec = 0;
	mem_free(m->mem);
	m->mem = 0;
	m->pcm = 0;
	if (!m->st.end)
		m->st.end = "closed";
}

int mp3_open(struct mp3_src *m)
{
	struct mp3_hdr h;
	uint32_t n = MP3_IN_BYTES + MP3_PCM_MAX * sizeof(int16_t);
	int r;

	memset(&m->st, 0, sizeof(m->st));
	m->synced = m->ended = m->decodes = 0;
	m->pcm_pos = m->pcm_len = 0;
	m->tag_len = m->skip = m->total = 0;
	m->pdec = m->ppos = m->pvis = m->wrap = 0;
	acct = &m->st;
	m->dec = MP3InitDecoder();
	m->mem = m->dec ? mp3_malloc(n) : 0;
	acct = 0;
	if (!m->mem) {
		m->st.end = "no-memory";
		mp3_close(m);
		return -1;
	}
	m->pcm = (int16_t *)(void *)(m->mem + MP3_IN_BYTES);
	mp3_in_init(&m->in, m->in.rd, m->addr, m->size, m->mem, MP3_IN_BYTES);
	if (m->loop) {
		if (top_up(m)) {
			mp3_close(m);
			return -1;
		}
		m->tag_len = mp3_tag_parse(m->in.buf, m->in.len, &m->skip, &m->total);
		if (!m->tag_len)
			m->loop = 0;	/* no tag: ends as before, the caller starts it again */
		mp3_in_skip(&m->in, m->tag_len);
	}
	while ((r = sync_step(m)) == 0)
		;
	if (r < 0 || mp3_hdr_parse(m->in.buf + m->in.off, &h)) {
		mp3_close(m);
		return -1;
	}
	if (h.channels > MAX_NCHAN) {	/* plan 18 R1: never decoded (Helix's buffers) */
		m->st.end = "stereo";
		mp3_close(m);
		return -1;
	}
	m->src.rate = h.rate;
	m->src.channels = h.channels;
	m->st.kbps_first = h.kbps;
	return 0;
}

/* ---- audio_source glue ---------------------------------------------------------------- */

static int src_open(struct audio_source *s)
{
	return mp3_open(s->ctx);
}

/* At most one frame is decoded per call (a few ms on the target), so the
 * main loop stays responsive; if its PCM runs out before the request is
 * met, the call returns fewer frames ("nothing more right now") and the
 * player asks again on the next block completion or its 2 ms timer. */
static int32_t src_fill(struct audio_source *s, int16_t *buf, uint32_t frames)
{
	struct mp3_src *m = s->ctx;
	uint32_t got = 0, n, tries = 0, decoded = 0, ch = s->channels;
	int r;

	while (got < frames) {
		if (m->pcm_pos == m->pcm_len) {
			if (decoded || tries >= MP3_TRIES || m->ended)
				break;
			tries++;
			r = mp3_decode(m);
			if (r == MP3_FRAME)
				decoded = 1;
			else if (r == MP3_END)
				break;
			continue;
		}
		n = m->pcm_len - m->pcm_pos;
		if (n > frames - got)
			n = frames - got;
		memcpy(buf + got * ch, m->pcm + m->pcm_pos * ch, n * ch * sizeof(int16_t));
		got += n;
		m->pcm_pos += n;
	}
	m->st.samples += got;
	if (!got && m->ended)
		return AUDIO_FILL_END;
	return (int32_t)got;
}

static void src_close(struct audio_source *s)
{
	mp3_close(s->ctx);
}

void mp3_src_init(struct mp3_src *m, const char *name, mp3_read_fn rd, uint32_t addr,
		  uint32_t size)
{
	memset(m, 0, sizeof(*m));
	m->src.name = name;
	m->src.rate = 0;
	m->src.channels = 0;
	m->src.open = src_open;
	m->src.fill = src_fill;
	m->src.close = src_close;
	m->src.ctx = m;
	m->in.rd = rd;
	m->addr = addr;
	m->size = size;
}
