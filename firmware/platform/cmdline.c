/*
 * cmdline.c: host command lines on UART0 RX, pure code (no hardware),
 * unit tested on the host (test/host_clock.c) and run end to end against
 * tools/tbx.py (test/host_cmd.c, test/check_tbx.py).
 *
 * updater.c feeds every received byte to cmd_line_feed next to its magic
 * line matcher; the line "@@TBX UPDATE" never reaches a command handler
 * because the matcher enters update mode on its newline first. Every
 * other line that starts with "@@TBX " is handed to the handler the app
 * registered (upd_set_cmd_handler), which parses it with cmd_parse:
 *
 *   @@TBX TIME YYYY-MM-DD HH:MM:SS   set the RTC (local time of the host)
 *   @@TBX GETTIME                    read the RTC
 *   @@TBX KEYLOG <seconds>           key learning log for that long (0 = off)
 *   @@TBX STATUS                     one line of battery, charger, keys, RTC
 *                                    (after IRQ, stack and IRQ off figures)
 *   @@TBX FILES                      the file table as read, animations
 *   @@TBX PLAY <file> <n>            play animation n of a file (GIF, MOVIE, ..),
 *                                    or voice prompt n (file VOICE)
 *   @@TBX MODE <name>                display mode: clock, anim, text
 *   @@TBX SETTINGS [RESET]           the settings; RESET: back to the defaults
 *   @@TBX SETTINGS DUMP              the settings record as hex (plan 21)
 *   @@TBX SETTINGS LOAD <hex>        load such a record (app/commands.c parses the hex)
 *   @@TBX MUSICDISP [CLOCK|ANIM|VIS] the display while Bluetooth music plays (saved)
 *   @@TBX VIS [<0..11>] [RAINBOW|CLOCK] visualiser style and colour mode (saved)
 *   @@TBX FACE [<0..5>]              clock face (saved); alone: show
 *   @@TBX FACE NIGHT ON|OFF          the night face at night (saved)
 *   @@TBX LOUDNESS [ON|OFF]          loudness compensation (saved)
 *   @@TBX AUTOCONN [ON|OFF]          page the last phone (plan 23, saved)
 *   @@TBX TONE <hz> <ms> [rate]      sine tone (20..20000 Hz, 1..60000 ms)
 *   @@TBX BEEP <n>                   one of the built in beeps
 *   @@TBX VOLUME <0..100>            audio volume (saved in the settings)
 *   @@TBX AUDIO [STOP|DUMP|PA <pin>] audio status; stop; register dump;
 *                                    amplifier pin 17 or 24
 *   @@TBX KEYCLICK <0|1>             key click beep off / on (saved)
 *   @@TBX EFFECT ON|OFF|CONNECT|DISCONNECT   a sound effect (plan 16 D7)
 *   @@TBX MP3BENCH <n> [frames]      decode voice prompt n without output,
 *                                    timed (frames 1..3000, default 100)
 *   @@TBX BTDUMP                     read only dump of the Bluetooth clock,
 *                                    reset, PMU, IRQ and BB / RF registers
 *   @@TBX BT <words>                 BT=1 builds: Bluetooth stage 1 (bt/bt_hci.c
 *                                    parses the words)
 *   @@TBX CLOCK [240|120|BOOT <n>]   clock registers and measured speeds; switch
 *                                    to the stock 240 MHz point (120: refused);
 *                                    BOOT 240 or 120: the clock set at boot
 *   @@TBX ALARM [<words>]            the alarms (plan 12; app/alarm.c parses the
 *                                    words: SET, OFF, RING, STOP, SNOOZE (plan
 *                                    18), SOUNDS, RTC, HOLIDAY (plan 21), CLEAR
 *                                    (plan 24))
 *   @@TBX INFO                       one line for the app (plan 13): build, slot,
 *                                    battery, settings, time, alarms
 *   @@TBX BRIGHT <1..15>             display brightness level (saved); with the
 *                                    automatic brightness on, that of the current
 *                                    period (night or day)
 *   @@TBX BRIGHT AUTO [ON|OFF]       automatic brightness by the time of day
 *                                    (saved, plan 16 D9); alone: show
 *   @@TBX BRIGHT NIGHT <1..15>       the night level (saved)
 *   @@TBX BRIGHT TIMES <HHMM> <HHMM> night from (inclusive) to (exclusive)
 *   @@TBX HOUR12 <0|1>               24 h / 12 h clock (saved)
 *   @@TBX COLOUR [<0..6>]            hour colour preset, 0 by the hour (saved);
 *                                    alone: show the colours
 *   @@TBX COLOUR HOUR|MINUTE AUTO|<RRGGBB>
 *                                    hour or minute colour (saved)
 *   @@TBX FONT [<0..4>]              clock digit font (saved); alone: show
 *   @@TBX ANIM NEXT|PREV             next / previous animation, as the sun key
 *   @@TBX POWER RESTART|OFF          restart or power off, 500 ms after the reply
 *
 * Lines end with LF; CR is ignored. Bytes outside "@@TBX " lines and lines
 * longer than CMD_LINE_MAX are dropped (counted).
 */
#include "platform.h"

static const char prefix[] = "@@TBX ";
#define PREFIX_LEN 6U

uint32_t cmd_line_feed(struct cmd_line *l, uint8_t c)
{
	if (c == '\r')
		return 0;
	if (c == '\n') {
		uint32_t ok = !l->overflow && l->n > PREFIX_LEN;

		if (l->overflow || (l->n && l->n <= PREFIX_LEN))
			l->dropped++;
		l->buf[l->n] = 0;
		l->n = 0;
		l->overflow = 0;
		if (ok)
			l->lines++;
		return ok;
	}
	if (l->overflow)
		return 0;
	if (l->n < PREFIX_LEN && c != (uint8_t)prefix[l->n]) {
		/* not a command line: drop it up to its newline */
		l->overflow = 1;
		return 0;
	}
	if (l->n + 1 >= CMD_LINE_MAX) {
		l->overflow = 1;
		return 0;
	}
	l->buf[l->n++] = (char)c;
	return 0;
}

static int word_is(const char *s, const char *w, const char **rest)
{
	while (*w && *s == *w) {
		s++;
		w++;
	}
	if (*w || (*s && *s != ' '))
		return 0;
	while (*s == ' ')
		s++;
	*rest = s;
	return 1;
}

/* decimal, at most 5 digits, nothing after it */
static int parse_uint(const char *s, uint32_t *v)
{
	uint32_t n = 0;

	*v = 0;
	while (*s >= '0' && *s <= '9' && n < 6) {
		*v = *v * 10 + (uint32_t)(*s++ - '0');
		n++;
	}
	return n && n <= 5 && !*s;
}

/* one word of 1..15 printable characters into w; rest after it */
static int parse_word(const char *s, char *w, const char **rest)
{
	uint32_t n = 0;

	while (*s > ' ' && *s < 0x7F && n < 15)
		w[n++] = *s++;
	w[n] = 0;
	if (!n || (*s && *s != ' '))
		return 0;
	while (*s == ' ')
		s++;
	*rest = s;
	return 1;
}

/* the next word as an unsigned or signed (-, + allowed) number */
static int next_uint(const char **s, uint32_t *v)
{
	char w[16];

	return parse_word(*s, w, s) && parse_uint(w, v);
}

static int next_int(const char **s, int32_t *v)
{
	char w[16];
	const char *p = w;
	uint32_t u;

	if (!parse_word(*s, w, s))
		return 0;
	if (*p == '-' || *p == '+')
		p++;
	if (!parse_uint(p, &u))
		return 0;
	*v = w[0] == '-' ? -(int32_t)u : (int32_t)u;
	return 1;
}

/* SBCPLAY [seconds [ppm [jitter_ms [clip]]]] */
static enum cmd_type parse_sbcplay(const char *rest, struct cmd *c)
{
	c->value = CMD_SBCPLAY_S;
	c->value2 = CMD_SBCPLAY_JITTER;
	if (*rest && (!next_uint(&rest, &c->value) || c->value < 1 ||
		      c->value > CMD_SBCPLAY_MAX_S))
		return CMD_BADARGS;
	if (*rest && (!next_int(&rest, &c->ivalue) || c->ivalue < -CMD_SBCPLAY_PPM_MAX ||
		      c->ivalue > CMD_SBCPLAY_PPM_MAX))
		return CMD_BADARGS;
	if (*rest && (!next_uint(&rest, &c->value2) || c->value2 > CMD_SBCPLAY_JITTER_MAX))
		return CMD_BADARGS;
	if (*rest && (!next_uint(&rest, &c->value3) || *rest))
		return CMD_BADARGS;
	return CMD_SBCPLAY;
}

/* exactly 6 hex digits (either case) */
static int parse_rgb(const char *s, uint32_t *v)
{
	uint32_t n;

	*v = 0;
	for (n = 0; n < 6; n++, s++) {
		if (*s >= '0' && *s <= '9')
			*v = *v << 4 | (uint32_t)(*s - '0');
		else if (*s >= 'A' && *s <= 'F')
			*v = *v << 4 | (uint32_t)(*s - 'A' + 10);
		else if (*s >= 'a' && *s <= 'f')
			*v = *v << 4 | (uint32_t)(*s - 'a' + 10);
		else
			return 0;
	}
	return !*s;
}

/* COLOUR | COLOUR <0..6> | COLOUR HOUR|MINUTE AUTO|<RRGGBB> (plan 16 D3):
 * value2 CMD_COLOUR_SHOW, _PRESET (value), _HOUR or _MINUTE (value3 1: auto,
 * else value = 0xRRGGBB) */
static int parse_colour(const char *rest, struct cmd *c)
{
	char w[16];
	const char *p = rest, *q;

	if (!*rest) {
		c->value2 = CMD_COLOUR_SHOW;
		return 1;
	}
	if (parse_uint(rest, &c->value)) {
		c->value2 = CMD_COLOUR_PRESET;
		return c->value <= CMD_COLOUR_MAX;
	}
	if (!parse_word(p, w, &p))
		return 0;
	if (word_is(w, "HOUR", &q))
		c->value2 = CMD_COLOUR_HOUR;
	else if (word_is(w, "MINUTE", &q))
		c->value2 = CMD_COLOUR_MINUTE;
	else
		return 0;
	if (!parse_word(p, w, &p) || *p)
		return 0;
	c->value3 = word_is(w, "AUTO", &q);
	return c->value3 || parse_rgb(w, &c->value);
}

/* HHMM: exactly four digits, a time of day; the minute of the day */
static int parse_hhmm(const char *s, uint32_t *m)
{
	uint32_t i, v = 0;

	for (i = 0; i < 4; i++) {
		if (s[i] < '0' || s[i] > '9')
			return 0;
		v = v * 10 + (uint32_t)(s[i] - '0');
	}
	if (s[4] || v / 100 > 23 || v % 100 > 59)
		return 0;
	*m = v / 100 * 60 + v % 100;
	return 1;
}

/* BRIGHT <1..15>, or CMD_BRIGHTX: AUTO [ON|OFF], NIGHT <1..15>, TIMES <HHMM> <HHMM> */
static void parse_bright(const char *rest, struct cmd *c)
{
	char w[16];

	c->type = CMD_BADARGS;
	if (parse_uint(rest, &c->value)) {
		if (c->value >= 1 && c->value <= CMD_BRIGHT_MAX)
			c->type = CMD_BRIGHT;
	} else if (word_is(rest, "AUTO", &rest)) {
		c->value2 = CMD_BRIGHTX_SHOW;
		if (*rest) {
			c->value2 = CMD_BRIGHTX_AUTO;
			c->value = word_is(rest, "ON", &rest);
			if (!c->value && !word_is(rest, "OFF", &rest))
				return;
		}
		if (!*rest)
			c->type = CMD_BRIGHTX;
	} else if (word_is(rest, "NIGHT", &rest)) {
		c->value2 = CMD_BRIGHTX_NIGHT;
		if (parse_uint(rest, &c->value) && c->value >= 1 && c->value <= CMD_BRIGHT_MAX)
			c->type = CMD_BRIGHTX;
	} else if (word_is(rest, "TIMES", &rest)) {
		c->value2 = CMD_BRIGHTX_TIMES;
		if (parse_word(rest, w, &rest) && parse_hhmm(w, &c->value) && parse_hhmm(rest, &c->value3))
			c->type = CMD_BRIGHTX;
	}
}

/* LOUDNESS, AUTOCONN: alone show (value2 0), else ON or OFF (value2 1, value 1 or 0) */
static void parse_on_off(const char *rest, struct cmd *c, enum cmd_type type)
{
	c->type = type;
	if (*rest) {
		c->value2 = 1;
		c->value = word_is(rest, "ON", &rest);
		if (!c->value && !word_is(rest, "OFF", &rest))
			c->type = CMD_BADARGS;
		if (*rest)
			c->type = CMD_BADARGS;
	}
}

/* VIS [<0..11>] [RAINBOW|CLOCK] (plan 21) */
static int parse_vis(const char *rest, struct cmd *c)
{
	char w[16];
	const char *q;

	if (*rest && parse_word(rest, w, &q) && parse_uint(w, &c->value)) {
		if (c->value > CMD_VIS_MAX)
			return 0;
		c->value2 |= CMD_VIS_STYLE;
		rest = q;
	}
	if (*rest) {
		c->value2 |= CMD_VIS_COLOUR;
		c->value3 = word_is(rest, "RAINBOW", &rest);
		if (!c->value3 && !word_is(rest, "CLOCK", &rest))
			return 0;
	}
	return !*rest;
}

/* FACE [<0..5>] | FACE NIGHT ON|OFF (plan 21) */
static int parse_face(const char *rest, struct cmd *c)
{
	if (!*rest)
		return 1;
	if (word_is(rest, "NIGHT", &rest)) {
		c->value2 = 2;
		c->value = word_is(rest, "ON", &rest);
		return (c->value || word_is(rest, "OFF", &rest)) && !*rest;
	}
	c->value2 = 1;
	return parse_uint(rest, &c->value) && c->value <= CMD_FACE_MAX;
}

void cmd_parse(const char *line, struct cmd *c)
{
	const char *s = line, *rest;
	uint32_t i;

	memset(c, 0, sizeof(*c));
	for (i = 0; i < PREFIX_LEN; i++)
		if (s[i] != prefix[i]) {
			c->type = CMD_UNKNOWN;
			return;
		}
	s += PREFIX_LEN;
	for (i = 0; i + 1 < sizeof(c->name) && s[i] && s[i] != ' '; i++)
		c->name[i] = s[i];
	c->name[i] = 0;
	if (word_is(s, "TIME", &rest)) {
		c->type = cal_parse(rest, &c->time) ? CMD_BADARGS : CMD_TIME;
	} else if (word_is(s, "GETTIME", &rest)) {
		c->type = *rest ? CMD_BADARGS : CMD_GETTIME;
	} else if (word_is(s, "STATUS", &rest)) {
		c->type = *rest ? CMD_BADARGS : CMD_STATUS;
	} else if (word_is(s, "KEYLOG", &rest)) {
		c->type = parse_uint(rest, &c->value) && c->value <= CMD_KEYLOG_MAX_S ?
			  CMD_KEYLOG : CMD_BADARGS;
	} else if (word_is(s, "UPDATE", &rest)) {
		c->type = CMD_UPDATE;
	} else if (word_is(s, "FILES", &rest)) {
		c->type = *rest ? CMD_BADARGS : CMD_FILES;
	} else if (word_is(s, "PLAY", &rest)) {
		c->type = parse_word(rest, c->arg, &rest) && parse_uint(rest, &c->value) ?
			  CMD_PLAY : CMD_BADARGS;
	} else if (word_is(s, "MODE", &rest)) {
		c->type = parse_word(rest, c->arg, &rest) && !*rest ? CMD_MODE : CMD_BADARGS;
	} else if (word_is(s, "TONE", &rest)) {
		c->type = CMD_BADARGS;
		if (parse_word(rest, c->arg, &rest) && parse_uint(c->arg, &c->value) &&
		    c->value >= 20 && c->value <= 20000) {
			if (parse_word(rest, c->arg, &rest) && parse_uint(c->arg, &c->value2) &&
			    c->value2 >= 1 && c->value2 <= CMD_TONE_MAX_MS) {
				if (!*rest)
					c->type = CMD_TONE;
				else if (parse_uint(rest, &c->value3) && c->value3 >= 4000 &&
					 c->value3 <= 48000)
					c->type = CMD_TONE;
			}
		}
		c->arg[0] = 0;
	} else if (word_is(s, "BEEP", &rest)) {
		c->type = parse_uint(rest, &c->value) ? CMD_BEEP : CMD_BADARGS;
	} else if (word_is(s, "VOLUME", &rest)) {
		c->type = parse_uint(rest, &c->value) && c->value <= 100 ?
			  CMD_VOLUME : CMD_BADARGS;
	} else if (word_is(s, "AUDIO", &rest)) {
		if (!*rest)
			c->type = CMD_AUDIO;
		else if (word_is(rest, "STOP", &rest) && !*rest)
			c->type = CMD_AUDIO_STOP;
		else if (word_is(rest, "DUMP", &rest) && !*rest)
			c->type = CMD_AUDIO_DUMP;
		else if (word_is(rest, "PA", &rest) && parse_uint(rest, &c->value) &&
			 (c->value == 17 || c->value == 24))
			c->type = CMD_AUDIO_PA;
		else
			c->type = CMD_BADARGS;
	} else if (word_is(s, "KEYCLICK", &rest)) {
		c->type = parse_uint(rest, &c->value) && c->value <= 1 ?
			  CMD_KEYCLICK : CMD_BADARGS;
	} else if (word_is(s, "EFFECT", &rest)) {
		c->type = CMD_BADARGS;
		if (parse_word(rest, c->arg, &rest) && !*rest) {
			if (word_is(c->arg, "ON", &rest) && !*rest)
				c->value = 0;
			else if (word_is(c->arg, "OFF", &rest) && !*rest)
				c->value = 1;
			else if (word_is(c->arg, "CONNECT", &rest) && !*rest)
				c->value = 2;
			else if (word_is(c->arg, "DISCONNECT", &rest) && !*rest)
				c->value = 3;
			else
				c->value = 4;
			if (c->value < 4)
				c->type = CMD_EFFECT;
		}
		c->arg[0] = 0;
	} else if (word_is(s, "MP3BENCH", &rest)) {
		c->type = CMD_BADARGS;
		if (parse_word(rest, c->arg, &rest) && parse_uint(c->arg, &c->value)) {
			if (!*rest) {
				c->value2 = CMD_MP3BENCH_FRAMES;
				c->type = CMD_MP3BENCH;
			} else if (parse_uint(rest, &c->value2) && c->value2 >= 1 &&
				   c->value2 <= CMD_MP3BENCH_MAX) {
				c->type = CMD_MP3BENCH;
			}
		}
		c->arg[0] = 0;
	} else if (word_is(s, "BTDUMP", &rest)) {
		c->type = *rest ? CMD_BADARGS : CMD_BTDUMP;
#if BT || CTRL_OWN
	} else if (word_is(s, "BT", &rest)) {
		c->type = CMD_BT;
		c->value = (uint32_t)(rest - line);
#endif
#if CTRL_OWN
	} else if (word_is(s, "OWN", &rest)) {
		c->type = CMD_OWN;
		c->value = (uint32_t)(rest - line);
#endif
	} else if (word_is(s, "ALARM", &rest)) {
		c->type = CMD_ALARM;
		c->value = (uint32_t)(rest - line);
	} else if (word_is(s, "SBCBENCH", &rest)) {
		c->value = CMD_SBCBENCH_FRAMES;
		c->type = !*rest || (next_uint(&rest, &c->value) && !*rest && c->value >= 1 &&
				     c->value <= CMD_SBCBENCH_MAX) ? CMD_SBCBENCH : CMD_BADARGS;
	} else if (word_is(s, "SBCPLAY", &rest)) {
		c->type = parse_sbcplay(rest, c);
	} else if (word_is(s, "SCREENSLICE", &rest)) {
		c->type = parse_uint(rest, &c->value) && c->value <= 1 ?
			  CMD_SCREENSLICE : CMD_BADARGS;
	} else if (word_is(s, "LOOPGAP", &rest)) {
		if (!*rest)
			c->type = CMD_LOOPGAP;
		else if (word_is(rest, "RESET", &rest) && !*rest)
			c->type = CMD_LOOPGAP_RESET;
		else
			c->type = CMD_BADARGS;
	} else if (word_is(s, "CLOCK", &rest)) {
		if (!*rest)
			c->type = CMD_CLOCK;
		else if (word_is(rest, "BOOT", &rest) && parse_uint(rest, &c->value) &&
			 (c->value == 120 || c->value == 240))
			c->type = CMD_CLOCK_BOOT;
		else if (parse_uint(rest, &c->value) && (c->value == 120 || c->value == 240))
			c->type = CMD_CLOCK_SET;
		else
			c->type = CMD_BADARGS;
	} else if (word_is(s, "SLOT", &rest)) {
		if (!*rest)
			c->type = CMD_SLOT;
		else if (word_is(rest, "SWAP", &rest) && !*rest)
			c->type = CMD_SLOT_SWAP;
		else if (word_is(rest, "SETUP", &rest) && !*rest)
			c->type = CMD_SLOT_SETUP;
		else
			c->type = CMD_BADARGS;
	} else if (word_is(s, "INFO", &rest)) {
		c->type = *rest ? CMD_BADARGS : CMD_INFO;
	} else if (word_is(s, "BRIGHT", &rest)) {
		parse_bright(rest, c);
	} else if (word_is(s, "HOUR12", &rest)) {
		c->type = parse_uint(rest, &c->value) && c->value <= 1 ? CMD_HOUR12 : CMD_BADARGS;
	} else if (word_is(s, "COLOUR", &rest)) {
		c->type = parse_colour(rest, c) ? CMD_COLOUR : CMD_BADARGS;
	} else if (word_is(s, "FONT", &rest)) {
		c->value2 = *rest != 0;
		c->type = (!*rest || (parse_uint(rest, &c->value) && c->value <= CMD_FONT_MAX)) ?
			  CMD_FONT : CMD_BADARGS;
	} else if (word_is(s, "ANIM", &rest)) {
		c->value = word_is(rest, "NEXT", &rest);
		c->type = (c->value || word_is(rest, "PREV", &rest)) && !*rest ? CMD_ANIM : CMD_BADARGS;
	} else if (word_is(s, "SETTINGS", &rest)) {
		if (!*rest)
			c->type = CMD_SETTINGS;
		else if (word_is(rest, "RESET", &rest) && !*rest)
			c->type = CMD_SETTINGS_RESET;
		else if (word_is(rest, "DUMP", &rest) && !*rest)
			c->type = CMD_SETTINGS_DUMP;
		else if (word_is(rest, "LOAD", &rest) && *rest) {
			c->type = CMD_SETTINGS_LOAD;
			c->value = (uint32_t)(rest - line);
		} else
			c->type = CMD_BADARGS;
	} else if (word_is(s, "MUSICDISP", &rest)) {
		c->type = CMD_MUSICDISP;
		if (*rest) {
			c->value2 = 1;
			if (word_is(rest, "CLOCK", &rest))
				c->value = 0;
			else if (word_is(rest, "ANIM", &rest))
				c->value = 1;
			else if (word_is(rest, "VIS", &rest))
				c->value = 2;
			else
				c->type = CMD_BADARGS;
			if (*rest)
				c->type = CMD_BADARGS;
		}
	} else if (word_is(s, "VIS", &rest)) {
		c->type = parse_vis(rest, c) ? CMD_VIS : CMD_BADARGS;
	} else if (word_is(s, "FACE", &rest)) {
		c->type = parse_face(rest, c) ? CMD_FACE : CMD_BADARGS;
	} else if (word_is(s, "LOUDNESS", &rest)) {
		parse_on_off(rest, c, CMD_LOUDNESS);
	} else if (word_is(s, "AUTOCONN", &rest)) {
		parse_on_off(rest, c, CMD_AUTOCONN);
	} else if (word_is(s, "POWER", &rest)) {
		c->value = word_is(rest, "RESTART", &rest);
		c->type = (c->value || word_is(rest, "OFF", &rest)) && !*rest ? CMD_POWER : CMD_BADARGS;
	} else {
		c->type = CMD_UNKNOWN;
	}
}
