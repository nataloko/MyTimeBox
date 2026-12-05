/*
 * commands.c: the host commands (platform/cmdline.c parses them), run in
 * main context from upd_poll. Replies are single log lines without a
 * time stamp that start with "@@" (tools/tbx.py waits for them):
 *
 *   @@TBX TIME YYYY-MM-DD HH:MM:SS
 *       writes the RTC (rtc_write), reads it back:
 *       "@@TIME ok <read back>", or "@@TIME err bus <time>" /
 *       "@@TIME err readback <read back> raw=<r0>,<r1>,<r2>"
 *   @@TBX GETTIME
 *       "@@GETTIME <rtc time> rtc=ok|invalid|bus raw=<r0>,<r1>,<r2>
 *        clock=<software clock>|none"
 *   @@TBX KEYLOG <seconds>
 *       "@@KEYLOG on <s> s" or "@@KEYLOG off" (0)
 *   @@TBX STATUS
 *       the "@@IRQ" and "@@DIAG" lines of diagcmd.c first, then
 *       "@@STATUS up=<s.ms> build=<id> bat=<mV>mV pct=<n> lvl=<0..9>
 *        charger=<0|1> charging=<0|1> aux=<mV>mV adc=<mV>mV key=<code|->
 *        onoff=<0|1> keyev=<n> time=<YYYY-MM-DDTHH:MM:SS|none>
 *        page=<name> bright=<pct>"
 *   @@TBX BTDUMP: diagcmd.c
 *   @@TBX FILES
 *       one "@@FILE <i> <name> off=<hex> resv=<hex> used=<hex> flag=<n>
 *       anims=<n>" line per file table entry as read, then "@@FILES n=<n>
 *       crc=<CRC32 of the 4 KiB table sector> anims=<n> frames=<n>
 *       streams=<n> longest=<bytes>" (n=0 err=table if it did not parse)
 *   @@TBX PLAY <file> <n>
 *       animation n (from 0) of GIF, MOVIE, ALARM, PIC or DIVM, display
 *       mode anim: "@@PLAY ok <file> <n> index=<i> frames=<n> time=<ms>
 *       addr=<hex>", "@@PLAY err nofile <file>", "@@PLAY err noanim <file>
 *       <n> count=<animations in the file>", "@@PLAY err noroom <file> <n>"
 *       (no heap for the animation index: the clock face shows), "@@PLAY
 *       err streaming <file> <n>" (Bluetooth audio plays: nothing
 *       changed, media_hold); file VOICE: voice prompt n
 *       (audiocmd.c)
 *   @@TBX MODE <clock|anim|text>
 *       "@@MODE ok <name>", "@@MODE err unknown <name>"
 *   @@TBX SETTINGS
 *       "@@SETTINGS bright=<1..15> mode=<name> hour12=<0|1> colour=<0..6>
 *        anim=<file>:<n> volume=<0..100> keyclick=<0|1> bt=<0|1> version=<v> (the
 *        stored record's: as loaded at the boot, 0 none, the current one after a save)
 *        seq=<newest record> at=<hex>
 *        saved=<yes|no> writes=<n> erases=<n> failures=<n>"
 *   @@TBX SETTINGS RESET
 *       defaults now (saved later, as any change), then the SETTINGS line
 *       with "@@SETTINGS reset" in front of the fields
 *   @@TBX TONE, BEEP, VOLUME, AUDIO, KEYCLICK, MP3BENCH: audiocmd.c
 *   @@TBX SBCBENCH, SBCPLAY, SCREENSLICE, LOOPGAP: sbcplay.c (Bluetooth
 *       stage 3)
 *   @@TBX BT ...: bt/bt_hci.c (Bluetooth stage 1, BT=1 builds only), the
 *       stage 2 words through it in bt/bt_host.c; in a CTRL=own build only
 *       BT PEEK (bt/bt_peek.c)
 *   @@TBX OWN ...: ctrl/ctrl_cmd.c (plan 20 M2, CTRL=own builds only)
 *   @@TBX CLOCK (Bluetooth stage 4a, platform/cpuclk.c)
 *       "@@CLOCK pll=<0x400004> flash=<0x400018> u0=<UART0 divisor>
 *        u2=<UART2 divisor> cpu=<MHz, loop from RAM> xip=<MHz, loop from
 *        flash> tick=<Hz> boot=<120|240>" (hex8, decimal)
 *   @@TBX CLOCK 240
 *       the stock 240 MHz sequence, then the CLOCK line (also when the
 *       unit is there already: nothing is changed); "@@ERR clock busy
 *       step=<n> pll=<hex8>" if a busy bit never cleared, "@@ERR clock
 *       state pll=<hex8>" from a state the stock path does not start from,
 *       "@@ERR clock audio" while a sound plays (the DAC clock moves
 *       during the ramp), "@@ERR clock radio" while the radio is on (BT=1
 *       builds; step 4.1 ran with it off)
 *   @@TBX CLOCK 120
 *       "@@ERR clock 120": stock has no way back (a power cycle returns
 *       to the boot clock)
 *   @@TBX SLOT, SLOT SWAP, SLOT SETUP: slot.c (plan 11)
 *   @@TBX ALARM ...: alarm.c (plan 12; SNOOZE since plan 18; 10 alarms, CLEAR and the
 *       snooze per alarm since plan 24)
 *   @@TBX CLOCK BOOT 240|120
 *       the clock set at boot (settings, saved later): "@@CLOCK boot=<n>";
 *       240 only after the step worked since this boot (CLOCK 240, or the
 *       boot step), else "@@ERR clock boot"
 *   @@TBX INFO (plan 13, the app's status line)
 *       "@@INFO build=<id> slot=<A|B|?> trial=<none|<n>/3|confirmed|closed|
 *        damaged> bat=<mV> pct=<0..100> chg=<charger 0|1> charging=<0|1>
 *        vol=<0..100> bright=<1..15> hour12=<0|1> colour=<0..6>
 *        mode=<clock|anim|text> time=<YYYY-MM-DDTHH:MM:SS|none>
 *        alarms=<alarm 1 on>..<alarm 10 on> hourc=<auto|RRGGBB>
 *        minc=<auto|RRGGBB> font=<0..4> bauto=<0|1> bnight=<1..15>
 *        bfrom=<HHMM> bto=<HHMM> autoconn=<0|1> [bd=<XX:XX:XX:XX:XX:XX>] name=<unit name>"
 *        (alarms: one digit 0 or 1 per alarm, its length the count: 10 since plan 24, 2 before;
 *        colour: the hour colour as a preset number, 0 for auto or a custom colour; autoconn:
 *        plan 23; bd: plan 25, the classic address, upper case, most significant byte first,
 *        in BT=1 builds once the radio ran)
 *   @@TBX BRIGHT <1..15>, HOUR12 <0|1> (plan 13)
 *       as the keys (clock.c), saved later as any change: "@@BRIGHT ok <n>" (the level of the
 *       current period when the automatic brightness is on),
 *       "@@HOUR12 ok <n>"
 *   @@TBX BRIGHT AUTO [ON|OFF], BRIGHT NIGHT <1..15>, BRIGHT TIMES <HHMM> <HHMM>
 *       (plan 16 D9, automatic brightness by the time of day; saved later),
 *       every form answers "@@BRIGHT auto=<0|1> day=<n> night=<n> from=<HHMM>
 *       to=<HHMM> now=<n>" (now: the level the display heads for)
 *   @@TBX COLOUR [<0..6> | HOUR|MINUTE AUTO|<RRGGBB>] (plan 16 D3)
 *       the preset sets the hour colour (0: auto), the others one of the
 *       two, alone: no change; saved later; every form answers
 *       "@@COLOUR ok hour=<auto|RRGGBB> minute=<auto|RRGGBB>" (hex upper case)
 *   @@TBX FONT [<0..4>] (plan 16 D8)
 *       the clock digit font, alone: no change; "@@FONT font=<n>
 *       name=<classic|bold|slim|rounded|segment> count=5"
 *   @@TBX ALARM HOLIDAY [<YYYY-MM-DD> <YYYY-MM-DD> [<n>[,<n>...]|all] | OFF] (plan 21,
 *       alarm.c; plan 24: the alarms 1..10 as a list, none or all: every one, the old
 *       word 12: alarms 1 and 2) "@@HOLIDAY from=<date> to=<date> alarms=<n>[,<n>...]"
 *       (ascending) or "@@HOLIDAY off"; errors "@@ALARM err args|date|order|past"
 *   @@TBX MUSICDISP [CLOCK|ANIM|VIS] (plan 21; BT HOLD ON|OFF is CLOCK|ANIM)
 *       the display while Bluetooth music plays, saved: "@@MUSICDISP clock|anim|vis"
 *   @@TBX VIS [<0..11>] [RAINBOW|CLOCK] (plan 21)
 *       "@@VIS style=<n> name=<bars|mirror|..|equaliser> count=12
 *       colour=<rainbow|clock>" (saved; app/vis.c takes it at its next frame)
 *   @@TBX FACE [<0..5>] | FACE NIGHT ON|OFF (plan 21)
 *       "@@FACE face=<n> name=<digits|seconds|date|analogue|binary|night> count=6
 *       night=<0|1>" (saved)
 *   @@TBX LOUDNESS [ON|OFF] (plan 21): "@@LOUDNESS on|off" (saved)
 *   @@TBX AUTOCONN [ON|OFF] (plan 23): "@@AUTOCONN on|off" (saved; bt/bt_host.c pages the
 *       last phone only while it is on)
 *   @@TBX SETTINGS DUMP (plan 21): "@@SETTINGS dump=<hex of the record, version first>"
 *   @@TBX SETTINGS LOAD <hex> (plan 21)
 *       one line (plan 24: 240 hex digits for the 120 byte record of version 12; the
 *       line limits CMD_LINE_MAX and BT_LE_LINE take it);
 *       decoded as a stored record (older versions convert), applied like the host
 *       commands do: "@@SETTINGS ok loaded version <n>", "@@SETTINGS err hex|length|record"
 *   @@TBX ANIM NEXT|PREV (plan 13)
 *       the next or previous animation, as the sun key (display mode anim):
 *       "@@ANIM ok <file>:<n>" (the animation now chosen), "@@ANIM err
 *       noanim" without animations
 *   anything else: "@@ERR unknown <word>", bad arguments "@@ERR args <word>"
 *
 * Arguments of %lu are cast to unsigned long: the same source runs on the
 * host in the tbx.py simulation (test/host_cmd.c), where uint32_t is not
 * unsigned long.
 */
#include "app.h"
#include "drivers.h"
#include "bt.h"
#include "audio.h"
#if BT
#include "bt_host.h"
#endif
#if CTRL_OWN
#include "ctrl.h"
#endif

#define UL(x) ((unsigned long)(x))

_Static_assert(CMD_COLOUR_MAX == FACE_CLOCK_COLOURS, "COLOUR range and the clock colours differ");
_Static_assert(CMD_FONT_MAX == FACE_FONTS - 1, "FONT range and the clock fonts differ");

static const char *const vis_names[VIS_STYLES] = {
	"bars", "mirror", "meter", "waterfall", "pulse", "wave", "sunburst", "fire", "sparks",
	"ripples", "scope", "equaliser",
};
static const char *const face_names[FACES] = {
	"digits", "seconds", "date", "analogue", "binary", "night",
};
static const char *const music_names[MUSIC_COUNT] = { "clock", "anim", "vis" };

_Static_assert(CMD_VIS_MAX == VIS_STYLES - 1, "VIS range and the visualiser styles differ");
_Static_assert(CMD_FACE_MAX == FACES - 1, "FACE range and the clock faces differ");

static uint32_t sdiff(uint32_t a, uint32_t b)
{
	return a > b ? a - b : b - a;
}

static void do_time(const struct caltime *want)
{
	struct caltime got;
	uint32_t raw[3], ok;
	uint64_t at = uptime_us();	/* the time sent is the time now, before the write */
	char w[24], g[24];

	cal_format(w, sizeof(w), want);
	log_printf("cmd: TIME %s weekday %u: writing the RTC", w, (unsigned)want->wday);
	if (!rtc_write(want)) {
		log_bare("@@TIME err bus %s", w);
		return;
	}
	ok = rtc_read(&got, raw);
	cal_format(g, sizeof(g), &got);
	if (!ok || !cal_valid(&got) ||
	    sdiff(cal_to_seconds(&got), cal_to_seconds(want)) > 2) {
		log_bare("@@TIME err readback %s raw=%04lx,%04lx,%04lx", g, UL(raw[0]),
			 UL(raw[1]), UL(raw[2]));
		return;
	}
	clock_set_time(want, at);
	log_bare("@@TIME ok %s", g);
}

static void do_gettime(void)
{
	struct caltime t, c;
	uint32_t raw[3], ok, have;
	char r[24], s[24];

	ok = rtc_read(&t, raw);
	cal_format(r, sizeof(r), &t);
	have = clock_now(&c);
	if (have)
		cal_format(s, sizeof(s), &c);
	log_bare("@@GETTIME %s rtc=%s raw=%04lx,%04lx,%04lx clock=%s", r,
		 !ok ? "bus" : cal_valid(&t) ? "ok" : "invalid", UL(raw[0]), UL(raw[1]),
		 UL(raw[2]), have ? s : "none");
}

static void do_status(void)
{
	struct bat_state b;
	struct keys_state k;
	struct caltime c;
	uint32_t ms = uptime_ms(), have;
	char s[24], key[8];

	bat_get(&b);
	keys_get(&k);
	have = clock_now(&c);
	if (have) {
		cal_format(s, sizeof(s), &c);
		s[10] = 'T';
	}
	if (k.code == KEY_NONE)
		fmt_snprintf(key, sizeof(key), "-");
	else
		fmt_snprintf(key, sizeof(key), "%u", (unsigned)k.code);
	log_bare("@@STATUS up=%lu.%03lu build=%s bat=%lumV pct=%lu lvl=%lu charger=%lu "
		 "charging=%lu aux=%lumV adc=%lumV key=%s onoff=%lu keyev=%lu time=%s "
		 "page=%s bright=%lu", UL(ms / 1000), UL(ms % 1000), BUILD_ID, UL(b.mv),
		 UL(b.pct), UL(b.level9), UL(b.charger), UL(b.charging), UL(b.aux_mv),
		 UL(k.mv), key, UL(k.onoff), UL(k.events), have ? s : "none",
		 clock_page_name(), UL(clock_bright_pct()));
}

static uint32_t same_name(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

static void do_files(void)
{
	const struct as_table *t = media_table();
	const struct media_counts *x = media_counts();
	const struct as_file *f;
	uint32_t i, k, n;

	for (i = 0; i < t->n; i++) {
		f = &t->f[i];
		n = 0;
		for (k = 0; k < AS_NFILES; k++)
			if (as_table_find(t, as_file_names[k]) == f)
				n = x->count[k];
		log_bare("@@FILE %lu %s off=%08lx resv=%08lx used=%08lx flag=%u anims=%lu",
			 UL(i), f->name, UL(f->off), UL(f->resv), UL(f->used), f->flag, UL(n));
	}
	log_bare("@@FILES n=%lu crc=%08lx anims=%lu frames=%lu streams=%lu longest=%lu%s",
		 UL(t->n), UL(media_table_crc()), UL(x->n), UL(x->frames), UL(x->ns),
		 UL(x->max_frame), t->n ? "" : " err=table");
}

static void do_play(const struct cmd *c)
{
	const struct media_counts *x = media_counts();
	const struct as_anim *a;
	uint32_t file;
	int r;

	if (same_name(c->arg, "VOICE")) {
		audio_cmd(c);
		return;
	}
	for (file = 0; file < AS_NFILES && !same_name(c->arg, as_file_names[file]); file++)
		;
	r = file < AS_NFILES ? media_play(file, c->value) : -1;
	if (r == -1) {
		log_bare("@@PLAY err nofile %s", c->arg);
	} else if (r == -2) {
		log_bare("@@PLAY err noanim %s %lu count=%lu", c->arg, UL(c->value),
			 UL(x->count[file]));
	} else if (r == -4) {
		log_bare("@@PLAY err streaming %s %lu", c->arg, UL(c->value));
	} else if (r == -3 || !(a = media_anim(x->first[file] + c->value))) {
		log_bare("@@PLAY err noroom %s %lu", c->arg, UL(c->value));
	} else {
		log_bare("@@PLAY ok %s %lu index=%lu frames=%u time=%u addr=%08lx",
			 as_file_names[file], UL(c->value), UL(x->first[file] + c->value),
			 a->frames, a->time_ms, UL(a->start));
	}
}

static void clock_line(void)
{
	struct cpuclk_meas m;

	cpuclk_measure(&m);
	log_bare("@@CLOCK pll=%08lx flash=%08lx u0=%lu u2=%lu cpu=%lu xip=%lu tick=%lu boot=%u",
		 UL(m.pll), UL(m.flash), UL(m.u0), UL(m.u2), UL(m.cpu_mhz), UL(m.xip_mhz),
		 UL(m.tick_hz), settings_get()->clock);
}

static void do_clock(const struct cmd *c)
{
	struct settings s;
	enum cpuclk_result r;
	uint32_t step;

	if (c->type == CMD_CLOCK) {
		clock_line();
	} else if (c->type == CMD_CLOCK_BOOT) {
		if (c->value == 240 && !cpuclk_switched()) {
			log_bare("@@ERR clock boot");
			return;
		}
		s = *settings_get();
		s.clock = (uint8_t)c->value;
		settings_update(&s, "host command");
		log_bare("@@CLOCK boot=%u", s.clock);
	} else if (c->value != 240) {
		log_bare("@@ERR clock 120");
	} else if (audio_busy()) {
		log_bare("@@ERR clock audio");
#if BT
	} else if (bt_radio_on()) {
		log_bare("@@ERR clock radio");
#endif
	} else {
		screen_flush();		/* no packet on the wire while the divisor changes */
		r = cpuclk_set_240(&step);
		if (r == CLK_BUSY)
			log_bare("@@ERR clock busy step=%lu pll=%08lx", UL(step),
				 UL(cpuclk_pll()));
		else if (r == CLK_STATE)
			log_bare("@@ERR clock state pll=%08lx", UL(cpuclk_pll()));
		else
			clock_line();
	}
}

static void do_settings(const char *what)
{
	const struct settings *s = settings_get();
	const struct store *st = settings_store();

	log_bare("@@SETTINGS %sbright=%u mode=%s hour12=%u colour=%u anim=%s:%u volume=%u "
		 "keyclick=%u bt=%u musicdisp=%s version=%u seq=%lu at=%08lx saved=%s writes=%lu erases=%lu "
		 "failures=%lu", what, s->bright, media_mode_name(s->mode), s->hour12,
		 (unsigned)settings_hour_preset(s), as_file_names[s->anim_file], s->anim, s->volume, s->keyclick,
		 s->bt, music_names[s->music_anim], (unsigned)settings_stored_version(),
		 UL(st->seq), UL(st->at), settings_sched()->dirty ? "no" : "yes",
		 UL(st->writes), UL(st->erases), UL(st->failures));
}

/* MUSICDISP, VIS, FACE, LOUDNESS (plan 21), AUTOCONN (plan 23): saved settings, the replies
 * show them */
static void do_features(const struct cmd *c)
{
	const struct settings *s = settings_get();
	struct settings n = *s;

	if (c->type == CMD_MUSICDISP) {
		if (c->value2) {
#if BT
			bt_host_music_display(c->value, "host command: musicdisp");
#else
			n.music_anim = (uint8_t)c->value;
			settings_update(&n, "host command: musicdisp");
#endif
		}
		log_bare("@@MUSICDISP %s", music_names[s->music_anim]);
	} else if (c->type == CMD_VIS) {
		if (c->value2 & CMD_VIS_STYLE)
			n.vis_style = (uint8_t)c->value;
		if (c->value2 & CMD_VIS_COLOUR)
			n.vis_rainbow = (uint8_t)c->value3;
		if (c->value2)
			settings_update(&n, "host command: visualiser");
		log_bare("@@VIS style=%u name=%s count=%u colour=%s", s->vis_style, vis_names[s->vis_style],
			 VIS_STYLES, s->vis_rainbow ? "rainbow" : "clock");
	} else if (c->type == CMD_FACE) {
		if (c->value2 == 1)
			n.face = (uint8_t)c->value;
		else if (c->value2 == 2)
			n.night_face = (uint8_t)c->value;
		if (c->value2)
			clock_set_face(&n, "host command");
		log_bare("@@FACE face=%u name=%s count=%u night=%u", s->face, face_names[s->face], FACES,
			 s->night_face);
	} else if (c->type == CMD_LOUDNESS) {
		if (c->value2) {
			n.loudness = (uint8_t)c->value;
			settings_update(&n, "host command: loudness");
		}
		log_bare("@@LOUDNESS %s", s->loudness ? "on" : "off");
	} else {
		if (c->value2) {
			n.auto_connect = (uint8_t)c->value;
			settings_update(&n, "host command: auto connect");
		}
		log_bare("@@AUTOCONN %s", s->auto_connect ? "on" : "off");
	}
}

static void do_settings_dump(void)
{
	static const char digit[] = "0123456789ABCDEF";
	uint8_t b[SETTINGS_BYTES];
	char hex[2 * SETTINGS_BYTES + 1];
	uint32_t i, n = settings_encode(settings_get(), b);

	for (i = 0; i < n; i++) {
		hex[2 * i] = digit[b[i] >> 4];
		hex[2 * i + 1] = digit[b[i] & 15];
	}
	hex[2 * n] = 0;
	log_bare("@@SETTINGS dump=%s", hex);
}

static int hex_digit(char ch)
{
	return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 :
	       ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1;
}

/* SETTINGS LOAD <hex>: the record as a stored one (settings_decode converts older versions,
 * fields out of range get their defaults), then as the other host commands apply settings:
 * display, volume and alarms at once, saved by the save rule. The boot clock of this unit
 * stays (the CLOCK BOOT rule: 240 only after the step worked since this boot). */
static void do_settings_load(const char *hex)
{
	uint8_t b[SETTINGS_BYTES];
	struct settings n;
	uint32_t len = 0, i;

	while (hex[len] && hex_digit(hex[len]) >= 0)
		len++;
	if (hex[len] || (len & 1U)) {
		log_bare("@@SETTINGS err hex");
		return;
	}
	if (!len || len / 2U > SETTINGS_BYTES) {
		log_bare("@@SETTINGS err length");
		return;
	}
	for (i = 0; i < len / 2U; i++)
		b[i] = (uint8_t)(hex_digit(hex[2 * i]) << 4 | hex_digit(hex[2 * i + 1]));
	if (settings_decode(b, len / 2U, &n) < 0) {
		log_bare("@@SETTINGS err record");
		return;
	}
	n.clock = settings_get()->clock;
	settings_update(&n, "host command: settings load");
	clock_settings_changed();
	alarm_settings_changed();
	log_bare("@@SETTINGS ok loaded version %u", b[0]);
}

/* "auto" or "RRGGBB" (upper case) */
static const char *colour_str(char *buf, uint32_t is_auto, const uint8_t *rgb)
{
	if (is_auto)
		return "auto";
	fmt_snprintf(buf, 8, "%02X%02X%02X", rgb[0], rgb[1], rgb[2]);
	return buf;
}

/* minutes of the day as HHMM (no separator) */
static unsigned hhmm(uint32_t m)
{
	return (unsigned)(m / 60 * 100 + m % 60);
}

/* plan 25: INFO's " bd=<classic address>" (as Android prints it), or nothing (BT=0, the radio never ran) */
static void info_bd(char *buf, uint32_t size)
{
#if BT
	uint8_t a[6];

	if (bt_host_bd_addr(a)) {
		fmt_snprintf(buf, size, " bd=%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
		return;
	}
#endif
	(void)size;
	buf[0] = 0;
}

/* INFO: one line for the app (plan 13) */
static void do_info(void)
{
	const struct settings *s = settings_get();
	struct bat_state b;
	struct caltime c;
	char trial[16], t[24], slot = slot_brief(trial, sizeof(trial)), hc[8], mc[8], al[ALARMS + 1];
	char bd[24];
	uint32_t i;

	/* one digit per alarm, on or off: its length is the count (plan 24: 10; 2 before) */
	for (i = 0; i < ALARMS; i++)
		al[i] = (char)('0' + settings_get()->alarm[i].on);
	al[ALARMS] = 0;
	bat_get(&b);
	if (clock_now(&c)) {
		cal_format(t, sizeof(t), &c);
		t[10] = 'T';
	} else {
		fmt_snprintf(t, sizeof(t), "none");
	}
	info_bd(bd, sizeof(bd));
	log_bare("@@INFO build=%s slot=%c trial=%s bat=%lu pct=%lu chg=%lu charging=%lu vol=%u "
		 "bright=%u hour12=%u colour=%u mode=%s time=%s alarms=%s hourc=%s minc=%s font=%u "
		 "bauto=%u bnight=%u bfrom=%04u bto=%04u autoconn=%u%s name=%s",
		 BUILD_ID, slot, trial, UL(b.mv), UL(b.pct), UL(b.charger), UL(b.charging), s->volume,
		 s->bright, s->hour12, (unsigned)settings_hour_preset(s), media_mode_name(s->mode), t,
		 al, colour_str(hc, s->hour_auto, s->hour_rgb),
		 colour_str(mc, s->minute_auto, s->minute_rgb), s->font, s->bright_auto, s->night_bright,
		 hhmm(s->night_from), hhmm(s->night_to), s->auto_connect, bd,
#if BT
		 bt_host_name());
#else
		 "MyTimeBox");		/* bt_host.h BT_NAME */
#endif
}

/* a fixed colour or auto into the hour or the minute fields (auto: RGB 0 0 0) */
static void set_colour(uint8_t *is_auto, uint8_t *rgb, const struct cmd *c)
{
	*is_auto = (uint8_t)c->value3;
	rgb[0] = c->value3 ? 0 : (uint8_t)(c->value >> 16);
	rgb[1] = c->value3 ? 0 : (uint8_t)(c->value >> 8);
	rgb[2] = c->value3 ? 0 : (uint8_t)c->value;
}

/* BRIGHT (also AUTO, NIGHT, TIMES), HOUR12, COLOUR, FONT, ANIM (plan 13, 16): as the keys do */
static void do_display(const struct cmd *c)
{
	const struct settings *s = settings_get();
	struct settings n = *s;
	char hc[8], mc[8];

	if (c->type == CMD_BRIGHT) {
		clock_set_bright(c->value, "host command");
		log_bare("@@BRIGHT ok %u", (unsigned)bright_now(s));
	} else if (c->type == CMD_BRIGHTX) {
		if (c->value2 == CMD_BRIGHTX_AUTO)
			n.bright_auto = (uint8_t)c->value;
		else if (c->value2 == CMD_BRIGHTX_NIGHT)
			n.night_bright = (uint8_t)c->value;
		else if (c->value2 == CMD_BRIGHTX_TIMES) {
			n.night_from = (uint16_t)c->value;
			n.night_to = (uint16_t)c->value3;
		}
		clock_set_face(&n, "host command");
		log_bare("@@BRIGHT auto=%u day=%u night=%u from=%04u to=%04u now=%u", s->bright_auto,
			 s->bright, s->night_bright, hhmm(s->night_from), hhmm(s->night_to),
			 (unsigned)bright_now(s));
	} else if (c->type == CMD_HOUR12) {
		n.hour12 = (uint8_t)c->value;
		clock_set_face(&n, "host command");
		log_bare("@@HOUR12 ok %u", s->hour12);
	} else if (c->type == CMD_COLOUR) {
		if (c->value2 == CMD_COLOUR_PRESET)
			settings_set_hour_preset(&n, c->value);
		else if (c->value2 == CMD_COLOUR_HOUR)
			set_colour(&n.hour_auto, n.hour_rgb, c);
		else if (c->value2 == CMD_COLOUR_MINUTE)
			set_colour(&n.minute_auto, n.minute_rgb, c);
		clock_set_face(&n, "host command");
		log_bare("@@COLOUR ok hour=%s minute=%s", colour_str(hc, s->hour_auto, s->hour_rgb),
			 colour_str(mc, s->minute_auto, s->minute_rgb));
	} else if (c->type == CMD_FONT) {
		if (c->value2) {
			n.font = (uint8_t)c->value;
			clock_set_face(&n, "host command");
		}
		log_bare("@@FONT font=%u name=%s count=%u", s->font, face_font_name(s->font),
			 FACE_FONTS);
	} else if (!media_counts()->n) {
		log_bare("@@ANIM err noanim");
	} else {
		media_anim_step(c->value ? 1 : -1);
		log_bare("@@ANIM ok %s:%u", as_file_names[s->anim_file], s->anim);
	}
}

/* POWER RESTART | OFF: the reply now, the action POWER_CMD_DELAY_MS later so the reply reaches
 * the app over LE before the link goes. The timer only posts EV_POWER: clock.c's handler runs
 * it at the top of the main loop, as a key press (power_off pumps the loop for its sound). */
#define POWER_CMD_DELAY_MS 500U

static uint32_t power_pending, power_restart;

static void power_timer(int id, void *arg)
{
	(void)id;
	(void)arg;
	if (ev_post(EV_POWER, (uint16_t)power_restart, 0) < 0)
		power_pending = 0;
}

void power_cmd_done(void)
{
	power_pending = 0;
}

static void do_power(const struct cmd *c)
{
	if (power_pending) {
		log_bare("@@ERR busy POWER");
		return;
	}
	power_restart = c->value;
	if (timer_start(POWER_CMD_DELAY_MS * 1000U, 0, power_timer, 0) < 0) {
		log_bare("@@ERR no timer POWER");
		return;
	}
	power_pending = 1;
	log_bare("@@POWER %s", power_restart ? "restart" : "off");
}

/* no case table: with the ALARM word (plan 12) GCC turned this chain into
 * a Thumb case table, data in the code that check.py's literal scan reads
 * as PROG window words (as bt_host.c, built with -fno-jump-tables) */
__attribute__((optimize("no-jump-tables")))
void cmd_handle(const char *line)
{
	struct cmd c;

	cmd_parse(line, &c);
	log_printf("cmd: \"%s\"", line);
	if (c.type == CMD_TIME) {
		do_time(&c.time);
	} else if (c.type == CMD_GETTIME) {
		do_gettime();
	} else if (c.type == CMD_STATUS) {
		diag_cmd_status();
		do_status();
	} else if (c.type == CMD_BTDUMP) {
		diag_cmd_btdump();
	} else if (c.type == CMD_KEYLOG) {
		keys_learn(c.value);
		if (c.value)
			log_bare("@@KEYLOG on %lu s", UL(c.value));
		else
			log_bare("@@KEYLOG off");
	} else if (c.type == CMD_FILES) {
		do_files();
	} else if (c.type == CMD_PLAY) {
		do_play(&c);
	} else if (c.type == CMD_MODE) {
		if (media_mode_by_name(c.arg) < 0) {
			log_bare("@@MODE err unknown %s", c.arg);
		} else {
			media_set_mode((uint32_t)media_mode_by_name(c.arg), "host command");
			log_bare("@@MODE ok %s", media_mode_name(media_mode()));
		}
	} else if (c.type == CMD_SETTINGS) {
		do_settings("");
	} else if ((c.type >= CMD_MUSICDISP && c.type <= CMD_LOUDNESS) || c.type == CMD_AUTOCONN) {
		do_features(&c);
	} else if (c.type == CMD_SETTINGS_DUMP) {
		do_settings_dump();
	} else if (c.type == CMD_SETTINGS_LOAD) {
		do_settings_load(line + c.value);
	} else if (c.type == CMD_SETTINGS_RESET) {
		settings_reset();
		clock_settings_changed();
		do_settings("reset ");
	} else if (c.type >= CMD_TONE && c.type <= CMD_MP3BENCH) {
		audio_cmd(&c);
	} else if (c.type >= CMD_SBCBENCH && c.type <= CMD_LOOPGAP_RESET) {
		sbc_cmd(&c);
#if BT
	} else if (c.type == CMD_BT) {
		bt_cmd(line + c.value);
#elif CTRL_OWN
	} else if (c.type == CMD_BT) {
		if (!bt_peek_cmd(line + c.value))
			log_bare("@@ERR args BT");
#endif
#if CTRL_OWN
	} else if (c.type == CMD_OWN) {	/* also with BTstack on it (CTRL=own HOST=1) */
		own_cmd(line + c.value);
#endif
	} else if (c.type >= CMD_CLOCK && c.type <= CMD_CLOCK_BOOT) {
		do_clock(&c);
	} else if (c.type >= CMD_SLOT && c.type <= CMD_SLOT_SETUP) {
		slot_cmd(c.type);
	} else if (c.type == CMD_ALARM) {
		alarm_cmd(line + c.value);
	} else if (c.type == CMD_INFO) {
		do_info();
	} else if (c.type == CMD_POWER) {
		do_power(&c);
	} else if (c.type >= CMD_BRIGHT && c.type <= CMD_BRIGHTX) {
		do_display(&c);
	} else if (c.type == CMD_BADARGS) {
		log_bare("@@ERR args %s", c.name);
	} else if (c.type != CMD_UPDATE) {
		log_bare("@@ERR unknown %s", c.name);
	}
}
