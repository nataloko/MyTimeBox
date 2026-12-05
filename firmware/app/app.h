/* app.h: the timebox clock application. */
#ifndef APP_H
#define APP_H

#include "platform.h"

#define EV_FRAME     (EV_APP_FIRST + 0)	/* display timer fired, arg = uptime ms */
#define EV_SELFTEST  (EV_APP_FIRST + 1)	/* posted by the tick ISR in a self test */
#define EV_KEY       (EV_APP_FIRST + 2)	/* keys.c: aux = code | type << 8 */
#define EV_POWER     (EV_APP_FIRST + 3)	/* commands.c: POWER after its delay, aux 1 restart, 0 off */

/* display.c: the boot page (uptime seconds and the self test row) */
#define DISPLAY_COLOURS 5
extern const uint8_t display_palette[DISPLAY_COLOURS][3];
void display_render(uint8_t *pix, uint32_t seconds, uint32_t quarter,
		    uint32_t ok, int32_t build);

/* clockface.c: clock and status pictures (pure, host tested) */
#define FACE_COLOURS 4
/* t = NULL: no valid time ("--" "--"); sec drives the seconds bar */
uint32_t face_clock(uint8_t *pix, uint8_t (*pal)[3], const struct caltime *t,
		    uint32_t sec);
/* pct > 100: not known */
uint32_t face_status(uint8_t *pix, uint8_t (*pal)[3], uint32_t pct,
		     uint32_t charger, uint32_t charging);

/* clock.c: the app (pages, keys, brightness, software clock, power off) */
void clock_boot(void);			/* drivers: observe only dumps, RTC */
void clock_start(uint32_t tests_ok);	/* after the display is on */
uint32_t clock_now(struct caltime *t);	/* 1 if the time is known */
/* after the RTC was set to t, the time at uptime at_us (taken before the
 * write): the software clock from then on */
void clock_set_time(const struct caltime *t, uint64_t at_us);
const char *clock_page_name(void);
void clock_settings_changed(void);	/* after SETTINGS RESET: brightness, mode */
uint32_t clock_bright_pct(void);
/* commands.c: the POWER command is done (power off with the charger in returns); a new one is
 * accepted again */
void power_cmd_done(void);
/* as the keys do, saved in the settings (host commands BRIGHT, HOUR12,
 * COLOUR, FONT; plan 13, 16): brightness level 1..15; the new settings
 * with the 12 h flag, colours and font changed (the caller edits a copy of
 * settings_get()) */
void clock_set_bright(uint32_t level, const char *why);
struct settings;
void clock_set_face(const struct settings *s, const char *why);
void clock_heartbeat(void);
/* alarm.c: a ring on the charge-off page switches the display on (1) and
 * off again (0); on other pages only a redraw */
void clock_alarm_screen(uint32_t on);
uint32_t clock_display_off(void);	/* the charge page: the display is dark (effects.c) */

/* clockface.c: the clock picture with the clock options (12 h: hours
 * 1..12; hrgb, mrgb: the RGB of the hour and the minute digits, NULL: the
 * hour colour by the hour (plan 16 D2); font 0..FACE_FONTS - 1, D8) */
#define FACE_CLOCK_COLOURS 6		/* the presets of the key menu, settings_preset_rgb */
#define FACE_FONTS 5
uint32_t face_clock_opts(uint8_t *pix, uint8_t (*pal)[3], const struct caltime *t,
			 uint32_t sec, uint32_t hour12, const uint8_t *hrgb,
			 const uint8_t *mrgb, uint32_t font);
const char *face_font_name(uint32_t font);
/* plan 21: the clock face 0..FACES - 1 (face_now()), as face_clock_opts for face 0 and for
 * no time; pal has FACE_MAXCOL entries, the return is how many the picture uses; colour
 * index 3 is the colour of the alarm and Bluetooth dots clock.c lays over it */
#define FACE_MAXCOL 16
uint32_t face_draw(uint8_t *pix, uint8_t (*pal)[3], uint32_t face, const struct caltime *t,
		   uint32_t sec, uint32_t hour12, const uint8_t *hrgb, const uint8_t *mrgb,
		   uint32_t font);
/* the 3x5 digit font for alarm.c: digits, 10 '-', 11 '%'; pixel index c */
void face_put3x5(uint8_t *pix, uint32_t x0, uint32_t y0, uint32_t g, uint8_t c);
/* the volume overlay (Bluetooth stage 5, D5): vol 0..100, the bar in the
 * hour colour of the options (hrgb NULL: by the hour of t) */
uint32_t face_volume(uint8_t *pix, uint8_t (*pal)[3], uint32_t vol,
		     const struct caltime *t, const uint8_t *hrgb);
/* plan 21 (the visualiser): the hour colour into rgb: hrgb, or the colour of the
 * hour of t (hrgb NULL), white without either */
void face_hour_rgb(uint8_t *rgb, const struct caltime *t, const uint8_t *hrgb);

/* ---- assets.c: file table, animation streams, Divoom frames (pure) ------ */

#define AS_TABLE_ADDR   0x6000U		/* file table sector (stage 1 reads 2 pages) */
#define AS_TABLE_BYTES  0x200U
#define AS_MAX_FILES    15U		/* 32 byte entries from +4 inside 0x200 bytes */
#define AS_FRAME_MAX    1100U		/* GD32 type 0 payload limit (G2-link.md 4.2) */
#define AS_MAX_ANIMS    384U
#define AS_MAX_STREAMS  32U
#define AS_PROBE_STEP   0x10000U	/* streams start on 64 KiB boundaries of a file */

typedef uint32_t (*as_read_fn)(uint32_t addr, void *dst, uint32_t len);	/* 1 ok */

struct as_file {
	char name[7];
	uint8_t flag, attr0, attr1;
	uint32_t off, resv, used;	/* flash offset, reserved and used bytes */
};

struct as_table {
	uint32_t n;
	struct as_file f[AS_MAX_FILES];
};

/* raw = AS_TABLE_BYTES from AS_TABLE_ADDR; 0 ok, negative = first bad check */
int as_table_parse(const uint8_t *raw, struct as_table *t);
const struct as_file *as_table_find(const struct as_table *t, const char *name);

/* files that can hold Divoom frame streams, in this order */
enum { AS_GIF, AS_MOVIE, AS_ALARM, AS_PIC, AS_DIVM, AS_NFILES };
extern const char *const as_file_names[AS_NFILES];

struct as_anim {
	uint32_t start;			/* flash address of the first frame (flag 0) */
	uint32_t end;			/* flash address after the last frame */
	uint16_t frames;
	uint16_t time_ms;		/* display time of the first frame */
	uint8_t file;			/* AS_GIF .. AS_DIVM */
	uint8_t stream;			/* index in as_index.s */
};

enum as_stream_status { AS_STREAM_OK, AS_STREAM_TRUNCATED, AS_STREAM_FULL };

struct as_stream {
	uint32_t hdr, first, end;	/* header page, first frame, end (flash addresses) */
	uint32_t stop;			/* where the walk stopped (== end if whole) */
	uint16_t frames, anims;
	uint16_t skipped;		/* frames before the first flag 0 frame */
	uint8_t file, status;
};

struct as_index {
	uint32_t n;			/* animations */
	struct as_anim a[AS_MAX_ANIMS];
	uint32_t first[AS_NFILES], count[AS_NFILES];	/* animations per file */
	uint32_t ns;			/* streams */
	struct as_stream s[AS_MAX_STREAMS];
	uint32_t frames, max_frame;	/* frames indexed, longest frame */
	uint32_t probes, read_errors, dropped;	/* dropped: index full */
};

/* Probe every AS_PROBE_STEP of each animation file in the table for a
 * frame stream (header flavours of movie_open_from_page 0x23D084), walk
 * every frame of every stream found and split it into animations: one
 * starts at the first flag 0 frame and at every flag 0 frame whose
 * display time differs from the previous frame's (inferred, README). */
void as_index_build(struct as_index *x, const struct as_table *t, as_read_fn rd);
uint32_t as_bpp(uint32_t palette_size);	/* bits per index, GD32 / vendor rule */

/* Decoding state of a frame stream (the persistent palette). */
struct as_pal {
	uint32_t n, valid;
	uint8_t rgb[256][3];
};

enum as_err { AS_OK, AS_E_HDR, AS_E_LEN, AS_E_NOBASE, AS_E_PAL, AS_E_INDEX };

/* Parse and check one frame (len = its bytes, at most AS_FRAME_MAX);
 * updates the palette and fills idx[256]. On an error the palette is
 * marked invalid until the next flag 0 frame. */
enum as_err as_frame_decode(const uint8_t *f, uint32_t len, struct as_pal *p,
			    uint8_t *idx);
const char *as_err_name(uint32_t e);
uint32_t as_frame_time(const uint8_t *f);	/* ms, 0 means 500 (0x22D950) */

/* Model of the GD32 decoder palette (pix_decode_divoom_frame 0x08000E10):
 * capacity 2n after a flag 0 frame of n colours (64 if 2n < 32, at most
 * 256); an append beyond it, or before any flag 0 frame, is dropped. */
struct as_gd {
	uint32_t valid, count, cap;
};
uint32_t as_gd_cap(uint32_t n);
/* 1: the GD32 decodes this checked frame as we did (the model is
 * updated); 0: it would not, send as_frame_encode's frame instead. */
uint32_t as_gd_accept(struct as_gd *g, const uint8_t *f, uint32_t pal_before);
void as_gd_set(struct as_gd *g, uint32_t n);	/* after a flag 0 frame of n colours */
/* flag 0 frame of the whole palette and the indices; returns its length
 * (at most 7 + 768 + 256 = 1031) */
uint32_t as_frame_encode(const struct as_pal *p, const uint8_t *idx, uint32_t time_ms,
			 uint8_t *out);

/* ---- font.c: FONT glyphs and a column strip for scrolling text (pure) ---- */

#define FONT_GLYPHS      35203U		/* 0x113060 / 32 */
#define FONT_GLYPH_BYTES 32U
#define TEXT_COLS        384U

extern const uint16_t font_ranges[26];	/* copy of PROG 0x2C28E4 */
uint32_t font_index(uint32_t cp, uint32_t *idx);	/* 1 if FONT has cp */
void font_glyph_cols(const uint8_t *raw, uint16_t col[16]);	/* LE word per column */
uint32_t font_glyph_width(const uint16_t col[16]);

struct text_strip {
	uint32_t n;
	uint16_t col[TEXT_COLS];	/* bit y = row y, top row bit 0 */
};

void text_clear(struct text_strip *s);
void text_add_glyph(struct text_strip *s, const uint16_t col[16]);	/* width + 1 blank */
void text_add_space(struct text_strip *s, uint32_t w);
/* 16 columns from strip column x (may be negative; blank outside the
 * strip) into pix[256] as indices fg / 0 */
void text_render(const struct text_strip *s, int32_t x, uint8_t *pix, uint8_t fg);

/* ---- store.c: power fail safe record store and the settings (pure) ------- */

#define STORE_MAGIC       0x31534254U	/* "TBS1" */
#define STORE_HDR         12U
#define STORE_PAYLOAD_MAX (FLASH_PAGE - STORE_HDR - 4U)
#ifndef SAVE_QUIET_MS
#define SAVE_QUIET_MS     5000U		/* write 5 s after the last change */
#endif
#ifndef SAVE_MIN_GAP_MS
#define SAVE_MIN_GAP_MS   30000U	/* and never more often than every 30 s */
#endif

struct store_hal {
	uint32_t (*read)(uint32_t addr, void *dst, uint32_t len);	/* 1 ok */
	uint32_t (*erase)(uint32_t addr);	/* one 4 KiB sector; 0 ok */
	uint32_t (*write)(uint32_t addr, const void *page);	/* one page; 0 ok */
};

struct store {
	const struct store_hal *hal;
	uint32_t base, size;
	uint32_t seq;			/* newest valid record, 0 = none */
	uint32_t at;			/* its page */
	uint32_t next;			/* page to try next */
	uint32_t valid, invalid, blank;	/* pages seen by the last scan */
	uint32_t writes, erases, skipped, failures;
};

uint32_t store_crc32(uint32_t crc, const void *p, uint32_t n);	/* zlib */
/* Scan the region; the newest valid payload goes to payload (at most max
 * bytes). Returns its length, 0 if there is none. */
uint32_t store_open(struct store *s, const struct store_hal *hal, uint32_t base,
		    uint32_t size, uint8_t *payload, uint32_t max);
/* Append a record after the newest one; 0 ok, -1 failed (the newest
 * valid record is never erased, so the old one stays readable). */
int store_append(struct store *s, const uint8_t *payload, uint32_t len);
/* plan 24: the newest valid record that ok() takes (1), read again from the region of an
 * opened store (nothing changes in it): its payload to payload (at most max bytes), its
 * sequence number to *seq; its length, 0 if there is none */
uint32_t store_find(const struct store *s, uint32_t (*ok)(const uint8_t *payload, uint32_t len),
		    uint8_t *payload, uint32_t max, uint32_t *seq);

#define SETTINGS_VERSION 12U		/* 2: + volume, key click (block 6); 3: + bt (BT stage 2);
					 * 4: + clock (BT stage 4a); 5: + music_anim (stage 4b);
					 * 6: + the alarms (plan 12); 7: + hour and minute colours
					 * and the font (plan 16 D2, D8); 8: + the automatic
					 * brightness (plan 16 D9); 9: the volumes on the 0.5 dB
					 * curve, no new fields (plan 17); 10: the holiday,
					 * the visualiser, the face and loudness (plan 21);
					 * 11: + auto connect (plan 23); 12: alarms 3 to 10, the
					 * snooze per alarm, the holiday's alarm bits 8 and 9 (plan 24) */
/* fixed numbers since plan 24: the older records held 2 alarms whatever ALARMS is now */
#define SETTINGS_V6_BYTES 29U		/* version 6 records still load (2 alarms at 13..28) */
#define SETTINGS_V7_BYTES 38U		/* version 7 records still load */
#define SETTINGS_V9_BYTES 44U		/* versions 9 and 8 */
#define SETTINGS_V10_BYTES 54U		/* version 10 (plan 21): bytes 44..53 */
#define SETTINGS_V11_BYTES 55U		/* version 11 (plan 23): byte 54 */
#define SETTINGS_OLD_ALARMS 2U		/* alarms in the records of versions 6 to 11 */
#define SETTINGS_ALARMS_AT 55U		/* version 12 (plan 24): alarms 3..10 from here */
#define SETTINGS_HOLIDAY_HI (SETTINGS_ALARMS_AT + (ALARMS - SETTINGS_OLD_ALARMS) * ALARM_BYTES)
					/* the holiday's alarm bits 8..15 (byte 119) */
#define SETTINGS_BYTES   (SETTINGS_HOLIDAY_HI + 1U)	/* version 12: 120 */
#define SETTINGS_V5_BYTES 13U		/* version 5, 4, 3, 2 and 1 records still load */
#define SETTINGS_V4_BYTES 12U
#define SETTINGS_V3_BYTES 11U
#define SETTINGS_V2_BYTES 10U
#define SETTINGS_V1_BYTES 8U
#define SETTINGS_VOLUME_DEFAULT 55U	/* plan 17: the old default 30 on the 0.5 dB curve */
#define NIGHT_FROM_DEFAULT 1320U	/* 22:00 and 07:00, minutes of the day (D9) */
#define NIGHT_TO_DEFAULT   420U
#define SETTINGS_CLOCK_DEFAULT 240U	/* the stock 240 MHz point from boot (decision D2,
					 * after step 4.1 passed on 2026-11-13) */

enum app_mode { MODE_CLOCK, MODE_ANIM, MODE_TEXT, MODE_COUNT };

/* plan 21: music display choices (music_anim), visualiser styles, clock faces */
enum { MUSIC_CLOCK, MUSIC_ANIM, MUSIC_VIS, MUSIC_COUNT };
#define VIS_STYLES   12U		/* bars, mirror, meter, waterfall, pulse, wave, sunburst,
					 * fire, sparks, ripples, scope, equaliser */
#define FACES        6U			/* digits, seconds, date, analogue, binary, night */
#define FACE_NIGHT   5U			/* the dim red face the night flag switches to */
#define HOLIDAY_ALL  0x3FFU		/* holiday_mask: bit i alarm i + 1 (plan 24: 10 bits) */

/* plan 12 (alarm.c): ALARMS records of ALARM_BYTES in the settings */
#define ALARMS       10U		/* plan 24 (plan 12 D1: 2) */
#define ALARM_BYTES  8U
#define ALARM_USED   1U			/* alarm_rec.use bit 0: in use (the app lists it) */
#define ALARM_SNOOZE_DEFAULT 9U		/* minutes (plan 12 D5), no limit on the times */
#define ALARM_SNOOZE_MAX     60U
#define ALARM_TIMES_MAX      15U
#define ALARM_SOUNDS_MAX 32U		/* the settings range check; the sound list's own count
					 * (voice_sounds, plan 15) limits what plays; 0: beep 3 */
#define ALARM_SOUND_DEFAULT 8U		/* stock list: VOICE 39, the user's choice at step 12.0 */
#define ALARM_VOL_DEFAULT   39U		/* D8: the user's test level is low (15 before plan 17) */

struct alarm_rec {
	uint8_t on;			/* 1: rings */
	uint8_t hour, min;		/* 0..23, 0..59 */
	uint8_t days;			/* bit 0 Monday .. bit 6 Sunday; 0: once (D2) */
	uint8_t sound;			/* 0..ALARM_SOUNDS_MAX */
	uint8_t vol;			/* 0..100, its own volume (D8) */
	uint8_t use;			/* plan 24, byte 6: bit 0 ALARM_USED, bits 4..7 the snooze
					 * times (0 no limit, 1..15); bits 1..3 0 */
	uint8_t snooze;			/* plan 24, byte 7: snooze minutes, 0 off, 1..60 */
};
/* plan 24: alarm a is in use; the snoozes it allows in one ring sequence (0: no limit) */
static inline uint32_t alarm_used(const struct alarm_rec *a)
{
	return a->use & ALARM_USED;
}
static inline uint32_t alarm_times(const struct alarm_rec *a)
{
	return (uint32_t)a->use >> 4;
}

struct settings {
	uint8_t bright;			/* GD32 level 1..15 */
	uint8_t mode;			/* enum app_mode */
	uint8_t hour12;			/* 0: 24 h, 1: 12 h */
	uint8_t hour_auto;		/* 1: the hour digits take the colour of the hour (D2) */
	uint8_t hour_rgb[3];		/* else this colour (0 0 0 while auto) */
	uint8_t minute_auto;		/* 1: the minute digits take the colour of the hour */
	uint8_t minute_rgb[3];		/* else this colour (default white) */
	uint8_t font;			/* clock digit font 0..FACE_FONTS - 1 (D8) */
	uint8_t anim_file;		/* AS_GIF .. AS_DIVM */
	uint16_t anim;			/* animation number in that file */
	uint8_t volume;			/* audio volume 0..100 */
	uint8_t keyclick;		/* 1: a click beep on every key press */
	uint8_t bt;			/* 1: radio on at boot (BT=1 builds; decision D5) */
	uint8_t clock;			/* 120: boot clock kept, 240: the stock 240 MHz point at
					 * boot (platform/cpuclk.c, BT stage 4a); default 240 */
	uint8_t music_anim;		/* display while Bluetooth music streams: 0: the clock face
					 * (the hold, default), 1: the current mode keeps running,
					 * 2: the visualiser (version 10, app/vis.c) */
	struct alarm_rec alarm[ALARMS];	/* version 6: default off, 07:00 Monday to Friday
					 * and 09:00 Saturday and Sunday; version 12: 10 alarms,
					 * 1 and 2 in use, 3..10 free (off, 07:00 Monday to Friday) */
	uint8_t bright_auto;		/* 1: the night level from night_from to night_to (D9);
					 * bright is then the day level */
	uint8_t night_bright;		/* 1..15, default 1 */
	uint16_t night_from, night_to;	/* minutes of the day 0..1439, from inclusive, to
					 * exclusive; may span midnight; equal: no night */
	/* version 10 (plan 21) */
	uint16_t holiday_from, holiday_to;	/* days since 2000-01-01, both included; 0: no holiday */
	uint16_t holiday_mask;		/* the alarms it pauses: bit i alarm i + 1 (1..HOLIDAY_ALL) */
	uint8_t vis_style;		/* visualiser style 0..VIS_STYLES - 1 */
	uint8_t vis_rainbow;		/* 1: rainbow colours, 0: the clock colour */
	uint8_t face;			/* clock face 0..FACES - 1 */
	uint8_t night_face;		/* 1: the night face at night (automatic brightness on) */
	uint8_t loudness;		/* 1: loudness compensation */
	/* version 11 (plan 23) */
	uint8_t auto_connect;		/* 1: page the last phone after a radio start and after it
					 * went out of range (bt_host.c, README "Auto connect (plan 23)") */
};

void settings_default(struct settings *s);
/* alarm i's default record (plan 24: 1 and 2 in use, 3..10 free; 9 min snooze, no limit) */
void settings_alarm_default(struct alarm_rec *a, uint32_t i);
/* the key menu presets: n 1..FACE_CLOCK_COLOURS (white, red, green, blue,
 * yellow, cyan) -> its RGB; 0 or out of range: NULL */
const uint8_t *settings_preset_rgb(uint32_t n);
/* the hour colour as a preset number: 0 for auto and for a colour that is no preset */
uint32_t settings_hour_preset(const struct settings *s);
void settings_set_hour_preset(struct settings *s, uint32_t n);	/* 0: auto */
/* D9 (pure): 1 if the night level applies (auto on, time known, minute of the
 * day in the night); the level of that period (night_bright or bright); set the
 * level of that period; one level from cur towards target */
uint32_t bright_is_night(const struct settings *s, uint32_t known, uint32_t minute);
uint32_t bright_level(const struct settings *s, uint32_t known, uint32_t minute);
void bright_set_level(struct settings *s, uint32_t known, uint32_t minute, uint32_t level);
uint32_t bright_step_to(uint32_t cur, uint32_t target);
/* plan 21 (pure): the clock face to show: the chosen one, or FACE_NIGHT when the night
 * flag is on and bright_is_night() (automatic brightness on, time known, in the night).
 * The clock face code calls face_now() */
uint32_t face_show(const struct settings *s, uint32_t known, uint32_t minute);
/* loudness compensation on (for the audio code, plan 21 step 4) */
static inline uint32_t loudness_on(const struct settings *s)
{
	return s->loudness;
}
/* the level the display heads to now: the night level in the night, else the day
 * level (no known time: the day level) */
static inline uint32_t bright_now(const struct settings *s)
{
	struct caltime t = { 0 };
	uint32_t known = clock_now(&t);

	return bright_level(s, known, t.hour * 60U + t.min);
}
static inline uint32_t face_now(const struct settings *s)
{
	struct caltime t = { 0 };
	uint32_t known = clock_now(&t);

	return face_show(s, known, t.hour * 60U + t.min);
}
uint32_t settings_encode(const struct settings *s, uint8_t *b);	/* SETTINGS_BYTES */
/* -1: not a settings record of this version or of version 11, 10, 9, 8, 7, 6, 5, 4, 3, 2 or 1
 * (whose missing fields get their defaults; their volumes converted, aud_vol_from_v8); else the
 * number of fields that were out of range and set to their default */
int settings_decode(const uint8_t *b, uint32_t len, struct settings *s);

struct save_sched {
	uint32_t dirty, change_ms, write_ms, written;
};
void sched_change(struct save_sched *q, uint32_t now_ms);
uint32_t sched_due(const struct save_sched *q, uint32_t now_ms);
uint32_t sched_allowed(const struct save_sched *q, uint32_t now_ms);	/* rate limit only */
void sched_done(struct save_sched *q, uint32_t now_ms);

/* ---- settings.c: the settings in the store (FLASH_STORE_*) ------------- */

void settings_boot(void);		/* read the newest record or the defaults */
void settings_start(void);		/* the save timer (once a second) */
const struct settings *settings_get(void);
/* saved later; why NULL: a quiet update without the settings log line
 * (the volume from the phone's slider, volume.c) */
void settings_update(const struct settings *s, const char *why);
void settings_reset(void);
void settings_flush(void);		/* power off: save now if allowed by the rate */
const struct store *settings_store(void);
const struct save_sched *settings_sched(void);
/* plan 24 review: the version of the record in the store: the one loaded at the boot (0: none
 * was loaded), SETTINGS_VERSION after a save */
uint32_t settings_stored_version(void);

/* ---- media.c: assets at boot, animation player, text, display modes ----- */

void media_boot(void);			/* file table, its CRC, animation index */
const struct as_table *media_table(void);
/* Animation counts of the last index build (kept while the index itself,
 * on the heap, exists only in the anim mode) */
struct media_counts {
	uint32_t n, frames, ns, max_frame;
	uint32_t first[AS_NFILES], count[AS_NFILES];
};
const struct media_counts *media_counts(void);
const struct as_anim *media_anim(uint32_t sel);	/* NULL without the index */
uint32_t media_table_crc(void);		/* CRC32 of the 4 KiB table sector */
const char *media_mode_name(uint32_t mode);
int media_mode_by_name(const char *name);	/* -1 if unknown */
uint32_t media_mode(void);
void media_set_mode(uint32_t mode, const char *why);
/* Play animation n of file (AS_GIF ..); switches to MODE_ANIM. 0 ok,
 * -1 no such file, -2 no such animation, -3 no heap for the index (the
 * mode is anim, the clock face shows), -4 held (nothing changed). */
int media_play(uint32_t file, uint32_t n);
void media_anim_step(int dir);		/* next / previous animation */
void media_activate(uint32_t on);	/* clock.c: main page visible or not */
/* 1: animations and text pause, the index is freed, the clock face shows
 * (Bluetooth audio streams, stage 4 D3); 0: back as the mode says (the
 * index built again in the anim mode: about 240 ms of flash reads) */
void media_hold(uint32_t on);
/* the same for an alarm ring (plan 18 R2, app/alarm.c); held while either holds */
void media_hold_alarm(uint32_t on);
uint32_t media_draws(void);		/* a player or the text is on the matrix */
uint32_t media_free(void);		/* plan 21: the main page shows, no overlay pauses it */
/* 1: the player and the text send nothing (the volume overlay of clock.c
 * shows; the text stands still, the animation goes on from the frame it
 * reached with a whole frame); 0: they send again */
void media_pause(uint32_t on);
void media_heartbeat(void);

struct media_stats {
	uint32_t sel, playing, frames_raw, frames_encoded, frames_bad, loops;
};
void media_get_stats(struct media_stats *s);

/* ---- slot.c: our two program slots, trial boot, ways back (plan 11) ----- */

void slot_boot(void);			/* after flash_init: running slot, trial record (may reboot) */
void slot_key_boot(void);		/* after audio_boot: plus held 3 s swaps (may reboot) */
void slot_start(uint32_t tests_ok);	/* after clock_start: the trial's confirmation timer */
void slot_cmd(uint32_t type);		/* CMD_SLOT, CMD_SLOT_SWAP, CMD_SLOT_SETUP */
uint32_t slot_running(void);		/* the running slot if the table agrees, else 0 */
uint32_t slot_on_trial(void);		/* plan 24: this build's trial is open (not confirmed yet) */
/* INFO (plan 13): the running slot's letter (A, B or ?) and its trial as the
 * SLOT line words it (none, <n>/3, confirmed, closed, damaged) */
char slot_brief(char *trial, uint32_t size);
/* Bluetooth update (bt/bt_upd.c), UPD_R_* results: before the first change
 * of slot on a link (refused while this build is on trial); SWITCH after
 * the slot's CRC was verified (trial record, table swap; no reboot) */
uint32_t slot_note_change(uint32_t slot);
uint32_t slot_switch(uint8_t *work);	/* work: 2 * FLASH_TABLE_BYTES, NULL: the heap */
/* Plan 14 (bt/bt_upd.c's upds_hal_job, updproto.h): LAYOUT and SETUP in
 * every build; TARGET 1, STOCK, RELOCATE and BACK only in the helper
 * (MAINT), else UPD_R_MAINT. UPD_R_MORE: call again (first 0) */
uint32_t slot_job(uint32_t type, uint32_t arg, uint32_t first, char *text, uint32_t size);
/* the helper's screen (app/maint.c): the slot that runs as the XIP window
 * shows it (SLOT_STOCK, SLOT_A, SLOT_B or another) */
uint32_t slot_xip(void);

/* ---- maint.c: the maintenance helper's app (MAINT=1 builds, plan 14) ---- */

void maint_boot(void);			/* the file table (BOARD for the radio), keys, battery */
void maint_start(uint32_t tests_ok);	/* after the display is on: screen, keys, commands */
uint32_t maint_bright_pct(void);
void maint_heartbeat(void);

/* ---- volume.c: the one volume (Bluetooth stage 5, plan 3.3) -------------- */

enum vol_origin { VOL_PHONE, VOL_KEY, VOL_HOST, VOL_RESET };

/* The volume 0..100 from anywhere: the player's volume, a quiet settings
 * update, one short "volume: N (origin)" log line at most every
 * VOL_LOG_MS (the last value always logged; none for VOL_RESET, the
 * settings reset logs itself), in BT=1 builds the phone told (AVRCP volume
 * changed) unless the phone set it, and the overlay hook (not for
 * VOL_RESET). */
#define VOL_LOG_MS 500U
void volume_set(uint32_t v, uint32_t origin);
/* The phone's volume v (AVRCP SetAbsoluteVolume, 0..100): applied as
 * volume_set(VOL_PHONE), except the first change after a volume the phone did
 * not set (the app, a host command, the settings, the boot) that lies between
 * two key steps: that one goes to the key step next to it (vol_phone_step).
 * Returns the volume applied; the caller tells the phone when it differs. */
uint32_t volume_from_phone(uint32_t v);
void volume_set_overlay(void (*fn)(uint32_t v));	/* clock.c's volume overlay */

/* ---- voice.c: the VOICE prompts, MP3 through drivers/mp3src.c (block 7) -- */

#define VOICE_ENTRIES     52U		/* fixed count, the container has no count field */
#define VOICE_SUM_AT      0x1A0U	/* u32 sum32 of the data bytes, u32 their length */
#define VOICE_INDEX_BYTES 0x1A8U
#define VOICE_DATA        0x400U	/* data start; entry offsets count from the file start */

struct voice_entry {
	uint32_t off, size;
};

struct voice_index {
	uint32_t n;			/* VOICE_ENTRIES when parsed, else 0 */
	struct voice_entry e[VOICE_ENTRIES];
	uint32_t sum, length;		/* stored sum32 and length of the data */
};

/* raw = VOICE_INDEX_BYTES from the file start, used = the file's used bytes
 * (file table); 0 ok, negative = the first check that failed */
int voice_index_parse(const uint8_t *raw, uint32_t used, struct voice_index *v);
uint32_t voice_sum32(uint32_t sum, const uint8_t *p, uint32_t n);	/* byte sum */

/* The sound list of plan 15 (voicefmt.c, pure: buffers only, no flash, no player;
 * the maintenance helper uses it too). The alarm sounds 1..n play entry[n - 1]. */
#define VOICE_LIST_AT      VOICE_INDEX_BYTES	/* "TBXS" */
#define VOICE_LIST_HEAD    8U		/* magic, version, count, default, spare */
#define VOICE_LIST_ENTRY   16U		/* u8 entry, char name[15] */
#define VOICE_LIST_NAME    15U
#define VOICE_LIST_MAX     32U
#define VOICE_STOCK_SOUNDS 12U
struct voice_sounds {
	uint8_t n;			/* 1..VOICE_LIST_MAX */
	uint8_t def;			/* 1..n: plays for a saved sound above n */
	uint8_t listed;			/* 1: from a TBXS list, 0: the stock list */
	uint8_t spare;
	uint8_t entry[VOICE_LIST_MAX];	/* VOICE entry (0..51) of sound i + 1 */
};
/* the stock list: 12 sounds, entries 34 35 33 36 32 37 38 39 41 40 43 42, default 8 */
void voicefmt_stock(struct voice_sounds *l);
/* raw = VOICE_DATA bytes from the file start. 1: no list (the 600 bytes from
 * +0x1A8 all zero), l = the stock list; 0: a good list in l; else l is not
 * valid: -1 magic, -2 version, -3 count not 1..32, -4 default not 1..count,
 * -5 entry >= 52, -6 name byte outside 0x20..0x7E (or text after the NUL),
 * -7 CRC32 */
int voicefmt_list_parse(const uint8_t *raw, struct voice_sounds *l);
/* the 15 character name of list sound i (0 based) plus a NUL, into out[16] */
void voicefmt_name(const uint8_t *raw, uint32_t i, char *out);
/* index and list in one call (raw = VOICE_DATA bytes, used = the file's used
 * bytes): 0 list ok, 1 no list, -1..-3 voice_index_parse, -11..-17 the list
 * (voicefmt_list_parse's code minus 10) */
int voicefmt_check(const uint8_t *raw, uint32_t used, struct voice_index *v, struct voice_sounds *l);

struct mp3_src;
/* the sounds the alarms play (the stock list until a list is found) */
const struct voice_sounds *voice_sounds(void);
uint32_t voice_entry_size(uint32_t entry);	/* bytes of a VOICE entry, 0 when none */
/* name of sound n (1..count) into out[16]: 0, or -1 no such sound, -2 read failed */
int voice_sound_name(uint32_t n, char *out);
void voice_boot(void);			/* after media_boot: index; checksum in the background */
const struct voice_index *voice_index(void);
uint32_t voice_addr(uint32_t n);	/* flash address of entry n */
const char *voice_sum_state(void);	/* none, pending, ok, BAD */
/* Play entry n (replaces a sound). 0 ok, -1 no index, -2 no such entry,
 * -3 the player refused it (no frame, no memory, rate, a stereo entry);
 * since plan 18 also with the radio on when the heap has room. */
int voice_play(uint32_t n);
/* The same for an alarm ring (plan 16 D6): an entry with a gapless tag
 * loops inside the player without a gap (mp3src.h, loop mode) until it is
 * stopped: 1; one without a tag plays once as voice_play: 0; errors as
 * voice_play. */
int voice_ring(uint32_t n);
/* Decode up to frames frames of entry n without output, timed; 0 ok, -1,
 * -2 as voice_play, -3 open failed, -4 a sound plays, -5 the radio is on. */
int voice_bench(uint32_t n, uint32_t frames);
const struct mp3_src *voice_source(void);	/* the current or last prompt */
const struct mp3_src *voice_bench_result(void);
void voice_heartbeat(void);

/* commands.c: "@@TBX ..." lines (upd_set_cmd_handler) */
void cmd_handle(const char *line);
/* audiocmd.c: TONE, BEEP, VOLUME, AUDIO, KEYCLICK, MP3BENCH and PLAY VOICE
 * (from cmd_handle) */
void audio_cmd(const struct cmd *c);
/* effects.c (plan 16 D7): NULL if the effect played, else why it was skipped
 * (aud_fx_gate); off waits for its sound, bounded (quiet: skip it) */
const char *effect_play(uint32_t fx);
void effect_off(uint32_t quiet);
/* diagcmd.c (Bluetooth stage 0, from cmd_handle): the @@IRQ and @@DIAG
 * lines before the STATUS reply, and BTDUMP */
void diag_cmd_status(void);
void diag_cmd_btdump(void);

/* ---- sbcplay.c: Bluetooth stage 3, the A2DP sink pipeline without the radio -- */

/* The canned SBC clips (sbcclips.S, made by tools/make-sbc-clips.py). */
struct sbc_clip {
	const char *name;
	const uint8_t *data, *end;
};

#define SBC_CLIPS 4U
extern const struct sbc_clip sbc_clips[SBC_CLIPS];

/* Play clip n through the A2DP sink (drivers/a2dp.c) as AVDTP media
 * packets at the clip's rate offset by ppm, each delivered up to jitter_ms
 * late, for seconds, looping. 0 ok, -1 busy, -2 no such clip, -3 the sink
 * or the player refused (memory, rate). The result comes as @@SBCPLAY done
 * when the stream has played out (or was stopped). */
int sbcplay_start(uint32_t seconds, int32_t ppm, uint32_t jitter_ms, uint32_t clip);
uint32_t sbcplay_busy(void);		/* a canned stream plays: the heartbeat is quiet */
/* SBCBENCH, SBCPLAY, SCREENSLICE, LOOPGAP (from cmd_handle) */
void sbc_cmd(const struct cmd *c);

/* ---- alarm.c: the alarms (plan 12), in the upper code region -------------- */

#define ALARM_RING_MS   (5U * 60000U)	/* D5: a ring lasts 5 min at most */
#define ALARM_RINGS     5U		/* plan 16 D1: unanswered rings in a row, then over; the
					 * pauses between them: alarm_pause_ms (5, 5, 10, 10 min) */
#define ALARM_RAMP_MS   60000U		/* D8: from 10 % to the alarm volume */
#define ALARM_MENU_MS   20000U		/* the menu closes after this long without a key */

void alarm_tick(void);			/* every 250 ms (clock.c's frame timer) */
uint32_t alarm_ringing(void);		/* a ring sounds now (keys, display) */
uint32_t alarm_paused(void);		/* a ring pauses (snooze, unanswered): keys, the dot */
uint32_t alarm_menu_open(void);
uint32_t alarm_armed(void);		/* an alarm is on and the holiday does not pause it today (the clock face dot) */
/* the picture over everything (the ring, else the menu); 0: none */
uint32_t alarm_draw(uint8_t *pix, uint8_t (*pal)[3], uint32_t ms);
void alarm_key(uint32_t action);	/* KA_MENU.., KA_SNOOZE, KA_ALARM_STOP, KA_PAIR */
/* the ring (or its pause) over, the radio started again if it was
 * stopped for it; 0: nothing rang */
uint32_t alarm_stop(const char *why);
/* power off, the update link: ring and menu over, no radio restart */
void alarm_off(const char *why);
void alarm_cmd(const char *args);	/* "@@TBX ALARM ..." (commands.c) */
/* pure, host tested: rec rings at t (minute and weekday); the volume
 * ms into a ring; the pause after the missed-th unanswered ring (0: over);
 * the next of the four day choices; the next alarm after now_s (index + 1,
 * 0 none) and its time */
uint32_t alarm_due(const struct alarm_rec *a, const struct caltime *t);
uint32_t alarm_ramp(uint32_t vol, uint32_t ms);
uint32_t alarm_pause_ms(uint32_t missed);
uint32_t alarm_days_step(uint32_t days, uint32_t up);
uint32_t alarm_next(const struct alarm_rec *a, uint32_t now_s, uint32_t *at_s);
/* plan 21, the holiday (pure): days since 2000-01-01 of a time; the holiday covers alarm i
 * (0 or 1) on that day; it is over before that day; alarm_next that skips the holiday days */
uint32_t holiday_day(const struct caltime *t);
uint32_t holiday_hits(const struct settings *s, uint32_t i, uint32_t day);
uint32_t holiday_over(const struct settings *s, uint32_t day);
uint32_t alarm_next_h(const struct settings *s, uint32_t now_s, uint32_t *at_s);
void alarm_settings_changed(void);	/* a loaded record turned alarms off (settings LOAD) */

/* selftest.c: returns the number of failed tests */
uint32_t selftest_run(enum tick_mode mode);

#endif
