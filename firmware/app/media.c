/*
 * media.c: the vendor's stored resources on the matrix. At boot the file
 * table and an index of every animation (assets.c) are read through the
 * flash access layer (flash.c); then the display modes of the main page:
 *
 *   clock  the clock face (drawn by clock.c, which asks media_draws)
 *   anim   the animation player: the frames of one animation from flash,
 *          one after the other with their stored display times, looping
 *   text   the date and time scrolling in the FONT file's glyphs (font.c)
 *
 * Player: each frame is read (at most AS_FRAME_MAX bytes) and checked
 * with as_frame_decode before anything is sent. A frame that does not
 * parse is logged and skipped (and the palette is not trusted until the
 * next flag 0 frame). A good frame goes to the GD32 unchanged when the
 * model of the GD32 decoder palette (as_gd_accept) says it decodes it the
 * same way; otherwise (an append beyond the GD32's palette capacity, or
 * after a skipped frame) the frame is sent as a flag 0 frame of the whole
 * palette and the indices (as_frame_encode, at most 1031 bytes). In the
 * golden dump every frame goes unchanged (test/host_assets.c).
 * Timing: a one shot software timer per frame, due at the previous due
 * time plus the frame's display time, so sending (up to about 50 ms for
 * the longest frame) does not stretch the animation.
 *
 * clock.c calls media_activate(1) when the main page shows and (0) for
 * the boot, status and charge-off pages. Mode and animation changes go to
 * the settings (settings.c), which saves them later.
 *
 * RAM: the index (struct as_index, 6,980 bytes) lives on the heap and only
 * while the animation mode is selected (stage 4 decision D1): built at
 * boot (its counts kept in cnt), freed unless the mode is anim, built again
 * (about 240 ms of flash reads) when the mode changes to anim. Without
 * room for it the player does not start and the clock face shows.
 *
 * Pause (Bluetooth stage 5, D5): while clock.c shows the volume overlay
 * the player and the text send nothing; the animation then goes on from
 * where it was with a whole frame (the overlay frame replaced the GD32's
 * palette).
 *
 * Hold (Bluetooth stage 4 decision D3, bt/bt_host.c): while the phone
 * streams audio, animations and the scrolling text pause and the clock face
 * shows (no flash reads, the index's heap back); mode and animation changes
 * meanwhile go to the settings and take effect when the hold ends, which
 * builds the index again (about 240 ms of flash reads) in the anim mode.
 * Plan 18 R2: an alarm ring holds the same way (media_hold_alarm, the
 * index's 6,980 bytes for the MP3 decoder beside the radio); the hold ends
 * when neither holds.
 */
#include "app.h"
#include "drivers.h"

#define UL(x) ((unsigned long)(x))

#define TEXT_STEP_US   100000		/* one column per 100 ms */
#define BAD_LOG_MAX    8		/* bad frames logged per animation start */
#define RETRY_MS       500U		/* after a read error */
#define TX_RETRY_US    5000U		/* the display queue is still busy with a frame */
#define PAUSE_POLL_US  50000U		/* the player while paused (volume overlay) */

static const char *const mode_names[MODE_COUNT] = { "clock", "anim", "text" };

static struct as_table table;
static struct as_index *idx;		/* heap, only while the mode is anim; NULL otherwise */
static struct media_counts cnt;		/* from the last index build */
static uint32_t table_ok, table_crc;

static uint32_t mode, active, drawing, held, paused;

static uint32_t name_eq(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}
static int timer_id1;		/* timer id + 1 of the renderer, 0 = none (no .data) */

static struct {
	uint32_t sel, pos, playing, bad_logged;
	uint64_t due_us;
	struct as_pal pal;
	struct as_gd gd;
	uint32_t raw, encoded, bad, loops;
} pl;
static uint8_t fbuf[AS_FRAME_MAX], ebuf[AS_FRAME_MAX], pix[256];

static struct text_strip strip;
static uint32_t text_x;

/* ---- the index on the heap ------------------------------------------------------------ */

/* Build the index on the heap unless it is there; 1 if it is there. */
static uint32_t index_load(const char *why)
{
	struct heap_stats h;
	uint64_t t0;
	uint32_t i;

	if (idx)
		return 1;
	if (!table_ok || held)
		return 0;
	idx = mem_alloc(sizeof(*idx));
	if (!idx) {
		mem_stats(&h);
		log_printf("media: no room for the animation index (%lu bytes, largest free "
			   "%lu): no animation (%s)", UL(sizeof(*idx)), UL(h.largest), why);
		return 0;
	}
	t0 = uptime_us();
	as_index_build(idx, &table, flash_read);
	if (cnt.n && (idx->n != cnt.n || idx->frames != cnt.frames))
		log_printf("media: animation index differs from the last build: %lu "
			   "animations %lu frames (was %lu, %lu), read errors %lu",
			   UL(idx->n), UL(idx->frames), UL(cnt.n), UL(cnt.frames),
			   UL(idx->read_errors));
	cnt.n = idx->n;
	cnt.frames = idx->frames;
	cnt.ns = idx->ns;
	cnt.max_frame = idx->max_frame;
	for (i = 0; i < AS_NFILES; i++) {
		cnt.first[i] = idx->first[i];
		cnt.count[i] = idx->count[i];
	}
	log_printf("media: animation index on the heap (%lu bytes, %lu animations) in %lu "
		   "ms (%s)", UL(sizeof(*idx)), UL(idx->n), UL((uptime_us() - t0) / 1000), why);
	return 1;
}

static void index_free(const char *why)
{
	if (!idx)
		return;
	mem_free(idx);
	idx = 0;
	log_printf("media: animation index freed (%s)", why);
}

/* ---- boot ----------------------------------------------------------------------------- */

void media_boot(void)
{
	uint8_t raw[AS_TABLE_BYTES], b[FLASH_PAGE];
	uint32_t a, i, k, crc = 0, crc512 = 0, ok = 1;
	uint64_t t0 = uptime_us();
	const struct as_file *f;
	const struct as_stream *s;
	int r;

	mode = settings_get()->mode;
	for (a = AS_TABLE_ADDR; a < AS_TABLE_ADDR + FLASH_SECTOR; a += FLASH_PAGE) {
		if (!flash_read(a, b, FLASH_PAGE)) {
			ok = 0;
			break;
		}
		if (a < AS_TABLE_ADDR + AS_TABLE_BYTES)
			for (i = 0; i < FLASH_PAGE; i++)
				raw[a - AS_TABLE_ADDR + i] = b[i];
		crc = store_crc32(crc, b, FLASH_PAGE);
	}
	if (!ok) {
		log_printf("media: file table read FAILED: no assets");
		return;
	}
	table_crc = crc;
	crc512 = store_crc32(0, raw, AS_TABLE_BYTES);
	r = as_table_parse(raw, &table);
	log_printf("media: file table 0x6000: CRC32 %08lx (4 KiB sector), %08lx (first "
		   "512 bytes), %u entries, parse %s (%d)", UL(crc), UL(crc512), raw[0],
		   r ? "FAILED" : "ok", r);
	if (r)
		return;
	table_ok = 1;
	for (i = 0; i < table.n; i++) {
		f = &table.f[i];
		log_printf("media: file %2lu %-6s flag %u attr %u,%u offset %08lx reserved "
			   "%08lx used %08lx", UL(i), f->name, f->flag, f->attr0, f->attr1,
			   UL(f->off), UL(f->resv), UL(f->used));
	}
	if (!index_load("boot"))
		return;
	for (k = 0; k < idx->ns; k++) {
		s = &idx->s[k];
		log_printf("media: stream %s +%06lx: frames %06lx..%06lx, %u frames, %u "
			   "animations, %u skipped, %s", as_file_names[s->file],
			   UL(s->hdr - as_table_find(&table, as_file_names[s->file])->off),
			   UL(s->first), UL(s->end), s->frames, s->anims, s->skipped,
			   s->status == AS_STREAM_OK ? "whole" :
			   s->status == AS_STREAM_FULL ? "index full" : "TRUNCATED");
		if (s->status == AS_STREAM_TRUNCATED)
			log_printf("media: stream %s: frame at %08lx does not parse; the rest "
				   "(%lu bytes) is not used", as_file_names[s->file],
				   UL(s->stop), UL(s->end - s->stop));
	}
	log_printf("media: %lu animations (GIF %lu, MOVIE %lu, ALARM %lu, PIC %lu, DIVM "
		   "%lu), %lu frames, longest %lu bytes, %lu probes, read errors %lu, "
		   "dropped %lu, in %lu ms", UL(idx->n), UL(idx->count[AS_GIF]),
		   UL(idx->count[AS_MOVIE]), UL(idx->count[AS_ALARM]), UL(idx->count[AS_PIC]),
		   UL(idx->count[AS_DIVM]), UL(idx->frames), UL(idx->max_frame),
		   UL(idx->probes), UL(idx->read_errors), UL(idx->dropped),
		   UL((uptime_us() - t0) / 1000));
	if (mode != MODE_ANIM)
		index_free("boot: mode is not anim");
}

const struct as_table *media_table(void)
{
	return &table;
}

const struct media_counts *media_counts(void)
{
	return &cnt;
}

uint32_t media_table_crc(void)
{
	return table_crc;
}

/* ---- the shared renderer timer --------------------------------------------------------- */

static void stop_timer(void)
{
	if (timer_id1)
		timer_stop(timer_id1 - 1);
	timer_id1 = 0;
}

/* ---- animation player ---------------------------------------------------------------- */

static void player_tick(int id, void *arg);

static void player_next_in(uint32_t ms)
{
	uint64_t now = uptime_us();

	pl.due_us += (uint64_t)ms * 1000;
	if (pl.due_us < now)
		pl.due_us = now;	/* behind (a slow send): no catch up burst */
	timer_id1 = timer_start((uint32_t)(pl.due_us - now), 0, player_tick, 0) + 1;
	if (!timer_id1)
		log_printf("media: no free software timer, the player stops");
}

static void player_restart(void)
{
	pl.pos = idx->a[pl.sel].start;
	pl.pal.valid = 0;
	pl.gd.valid = 0;
}

static void player_tick(int id, void *arg)
{
	const struct as_anim *a;
	uint32_t len, before, n, t;
	enum as_err e;

	(void)id;
	(void)arg;
	timer_id1 = 0;
	if (!pl.playing || !idx)
		return;
	if (paused) {
		timer_id1 = timer_start(PAUSE_POLL_US, 0, player_tick, 0) + 1;
		if (!timer_id1)
			log_printf("media: no free software timer, the player stops");
		return;
	}
	a = &idx->a[pl.sel];
	if (screen_tx_room() < SCREEN_PKT_MAX) {
		/* the last frame is still going out in slices (screen.c): no
		 * frame waits in the queue, the animation runs at the wire's
		 * pace as with the blocking send */
		timer_id1 = timer_start(TX_RETRY_US, 0, player_tick, 0) + 1;
		if (!timer_id1)
			log_printf("media: no free software timer, the player stops");
		return;
	}
	if (pl.pos >= a->end) {
		pl.loops++;
		player_restart();
	}
	if (!flash_read(pl.pos, fbuf, 3)) {
		player_restart();
		player_next_in(RETRY_MS);
		return;
	}
	len = (uint32_t)fbuf[1] | (uint32_t)fbuf[2] << 8;
	if (fbuf[0] != 0xAA || len < 7 || len > AS_FRAME_MAX || len > a->end - pl.pos ||
	    !flash_read(pl.pos, fbuf, len)) {
		pl.bad++;
		if (pl.bad_logged++ < BAD_LOG_MAX)
			log_printf("media: frame at %08lx: bad header (AA %02x, length %lu): "
				   "back to the start", UL(pl.pos), fbuf[0], UL(len));
		player_restart();
		player_next_in(RETRY_MS);
		return;
	}
	t = as_frame_time(fbuf);
	before = pl.pal.valid ? pl.pal.n : 0;
	e = as_frame_decode(fbuf, len, &pl.pal, pix);
	if (e != AS_OK) {
		pl.bad++;
		if (pl.bad_logged++ < BAD_LOG_MAX)
			log_printf("media: frame at %08lx (%lu bytes) skipped: %s", UL(pl.pos),
				   UL(len), as_err_name(e));
	} else if (as_gd_accept(&pl.gd, fbuf, before)) {
		screen_send_raw(fbuf, len);
		pl.raw++;
	} else {
		n = as_frame_encode(&pl.pal, pix, t, ebuf);
		screen_send_raw(ebuf, n);
		as_gd_set(&pl.gd, pl.pal.n);
		pl.encoded++;
	}
	pl.pos += len;
	player_next_in(t);
}

static void player_start(void)
{
	const struct as_anim *a;

	if (!idx || pl.sel >= idx->n)
		return;		/* no index: the clock face shows (media_draws 0) */
	a = &idx->a[pl.sel];
	player_restart();
	pl.playing = 1;
	pl.bad_logged = 0;
	pl.due_us = uptime_us();
	drawing = 1;
	log_printf("media: playing %s animation %lu (index %lu): %u frames from %08lx, "
		   "first frame %u ms", as_file_names[a->file], UL(pl.sel - idx->first[a->file]),
		   UL(pl.sel), a->frames, UL(a->start), a->time_ms);
	player_next_in(0);
}

/* ---- scrolling text ---------------------------------------------------------------------- */

static const char *const wdays[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };

static void text_build(void)
{
	struct caltime t;
	char s[40];
	uint8_t raw[FONT_GLYPH_BYTES];
	uint16_t col[16];
	const struct as_file *font = table_ok ? as_table_find(&table, "FONT") : 0;
	const struct settings *st = settings_get();
	uint32_t i, gi, h;

	if (clock_now(&t)) {
		h = t.hour;
		if (st->hour12)
			h = h % 12 ? h % 12 : 12;
		fmt_snprintf(s, sizeof(s), "%s %04u-%02u-%02u %u:%02u%s", wdays[t.wday % 7],
			     t.year, t.month, t.day, (unsigned)h, t.min,
			     st->hour12 ? (t.hour < 12 ? "am" : "pm") : "");
	} else {
		fmt_snprintf(s, sizeof(s), "--:-- no time set");
	}
	text_clear(&strip);
	for (i = 0; s[i]; i++) {
		if (font && font_index((uint8_t)s[i], &gi) && gi < font->used / FONT_GLYPH_BYTES &&
		    flash_read(font->off + gi * FONT_GLYPH_BYTES, raw, sizeof(raw))) {
			font_glyph_cols(raw, col);
			text_add_glyph(&strip, col);
		} else {
			text_add_space(&strip, 3);
		}
	}
}

static void text_tick(int id, void *arg)
{
	static const uint8_t pal[2][3] = { { 0, 0, 0 }, { 255, 255, 255 } };

	(void)id;
	(void)arg;
	if (paused)
		return;
	if (!text_x)
		text_build();
	/* 16 blank columns first, so the text enters from the right */
	text_render(&strip, (int32_t)text_x - 16, pix, 1);
	screen_send_frame(pix, pal, 2);
	text_x = text_x + 1 >= strip.n + 16 ? 0 : text_x + 1;
}

static void text_start(void)
{
	text_x = 0;
	drawing = 1;
	timer_id1 = timer_start(0, TEXT_STEP_US, text_tick, 0) + 1;
}

/* ---- modes ---------------------------------------------------------------------------------- */

static void renderer_stop(void)
{
	stop_timer();
	pl.playing = 0;
	drawing = 0;
}

static void renderer_start(void)
{
	if (held)
		return;
	if (mode == MODE_ANIM)
		player_start();
	else if (mode == MODE_TEXT)
		text_start();
}

const char *media_mode_name(uint32_t m)
{
	return m < MODE_COUNT ? mode_names[m] : "?";
}

int media_mode_by_name(const char *name)
{
	uint32_t i;

	for (i = 0; i < MODE_COUNT; i++)
		if (name_eq(name, mode_names[i]))
			return (int)i;
	return -1;
}

uint32_t media_mode(void)
{
	return mode;
}

/* the selected animation from the settings, or the first one */
static uint32_t settings_sel(void)
{
	const struct settings *s = settings_get();

	if (s->anim_file < AS_NFILES && s->anim < cnt.count[s->anim_file])
		return cnt.first[s->anim_file] + s->anim;
	return 0;
}

void media_set_mode(uint32_t m, const char *why)
{
	struct settings s = *settings_get();

	if (m >= MODE_COUNT)
		return;
	renderer_stop();
	mode = m;
	log_printf("media: mode %s (%s)", mode_names[m], why);
	s.mode = (uint8_t)m;
	settings_update(&s, why);
	if (m == MODE_ANIM)
		index_load(why);
	else
		index_free(why);
	pl.sel = settings_sel();
	if (active)
		renderer_start();
}

static void select_anim(uint32_t sel, const char *why)
{
	struct settings s = *settings_get();
	uint32_t file;

	for (file = 0; file + 1 < AS_NFILES && sel >= cnt.first[file] + cnt.count[file]; file++)
		;
	s.anim_file = (uint8_t)file;
	s.anim = (uint16_t)(sel - cnt.first[file]);
	s.mode = MODE_ANIM;
	settings_update(&s, why);
	renderer_stop();
	pl.sel = sel;
	mode = MODE_ANIM;
	index_load(why);
	if (active)
		renderer_start();
}

int media_play(uint32_t file, uint32_t n)
{
	if (file >= AS_NFILES || !table_ok || !as_table_find(&table, as_file_names[file]))
		return -1;
	if (n >= cnt.count[file])
		return -2;
	if (held)
		return -4;
	select_anim(cnt.first[file] + n, "host command");
	return idx ? 0 : -3;
}

const struct as_anim *media_anim(uint32_t sel)
{
	return idx && sel < idx->n ? &idx->a[sel] : 0;
}

void media_anim_step(int dir)
{
	uint32_t sel = mode == MODE_ANIM ? pl.sel : settings_sel();

	if (!cnt.n)
		return;
	if (mode == MODE_ANIM)
		sel = dir > 0 ? (sel + 1) % cnt.n : (sel + cnt.n - 1) % cnt.n;
	select_anim(sel, dir > 0 ? "key: next animation" : "key: previous animation");
}

void media_activate(uint32_t on)
{
	if (on == active)
		return;
	active = on;
	if (on) {
		pl.sel = settings_sel();
		renderer_start();
	} else {
		renderer_stop();
	}
}

/* held: bit 0 Bluetooth audio, bit 1 an alarm ring; over when both are off */
static void hold(uint32_t bit, uint32_t on)
{
	uint32_t was = held;

	held = on ? held | bit : held & ~bit;
	if (!was == !held)
		return;
	if (held) {
		renderer_stop();
		index_free(bit == 1 ? "hold: Bluetooth audio" : "hold: an alarm rings");
		log_printf("media: held (%s): the clock face shows",
			   bit == 1 ? "Bluetooth audio" : "an alarm rings");
		return;
	}
	log_printf("media: hold over, mode %s", mode_names[mode]);
	if (mode == MODE_ANIM)
		index_load("hold over");
	if (active) {
		pl.sel = settings_sel();
		renderer_start();
	}
}

void media_hold(uint32_t on)
{
	hold(1, on);
}

void media_hold_alarm(uint32_t on)
{
	hold(2, on);
}

uint32_t media_draws(void)
{
	return active && drawing;
}

/* plan 21: the visualiser (vis.c) draws while the main page shows and no
 * overlay (alarm, menu, volume) pauses the page */
uint32_t media_free(void)
{
	return active && !paused;
}

void media_pause(uint32_t on)
{
	uint32_t was = paused;

	paused = on != 0;
	/* the overlay frame replaced the GD32's palette: the next frame of the
	 * animation goes out whole (as_frame_encode) */
	pl.gd.valid = 0;
	/* resumed: the next frame now, not when the tick planned before the
	 * pause comes (a frame can last seconds; the overlay would stay) */
	if (was && !paused && pl.playing && idx) {
		stop_timer();
		pl.due_us = uptime_us();
		player_next_in(0);
	}
}

void media_get_stats(struct media_stats *s)
{
	s->sel = pl.sel;
	s->playing = pl.playing;
	s->frames_raw = pl.raw;
	s->frames_encoded = pl.encoded;
	s->frames_bad = pl.bad;
	s->loops = pl.loops;
}

void media_heartbeat(void)
{
	struct flash_stats f;
	const struct store *st = settings_store();
	const struct save_sched *q = settings_sched();

	flash_get_stats(&f);
	log_printf("hb: flash reads %lu (%lu bytes) erases %lu writes %lu retries %lu "
		   "refused %lu errors %lu, IRQs off max read %lu erase %lu write %lu us",
		   UL(f.calls[FLASH_OP_READ]), UL(f.bytes_read), UL(f.calls[FLASH_OP_ERASE]),
		   UL(f.calls[FLASH_OP_WRITE]), UL(f.retries), UL(f.refused), UL(f.errors),
		   UL(f.max_off_us[FLASH_OP_READ]), UL(f.max_off_us[FLASH_OP_ERASE]),
		   UL(f.max_off_us[FLASH_OP_WRITE]));
	log_printf("hb: mode %s, anim %lu %s, frames raw %lu encoded %lu bad %lu loops "
		   "%lu, index %s%s; settings seq %lu %s", mode_names[mode], UL(pl.sel),
		   pl.playing ? "playing" : "stopped", UL(pl.raw), UL(pl.encoded), UL(pl.bad),
		   UL(pl.loops), idx ? "on heap" : "none", held ? ", held" : "", UL(st->seq),
		   q->dirty ? "unsaved changes" : "saved");
}
