/*
 * maint.c: the app of the maintenance helper (MAINT=1 builds only, plan 14,
 * analysis/bt/14-unit2-plan.md 4.2, README "Maintenance helper"). It takes
 * the place of clock.c, commands.c, media.c, voice.c, font.c, alarm.c,
 * audiocmd.c and sbcplay.c, which the helper does not link: nothing here
 * or in what the helper links reads the asset regions (GIF, FONT, VOICE,
 * MOVIE, PIC, ALARM, DIVM; flash.c also refuses such reads in this build),
 * so a later helper can rewrite them while it runs.
 *
 * Screen (16 x 16, a built in 3 x 5 font, no FONT):
 *   rows 1..5   "MNT" (yellow) and the slot it runs from: A, B, S (the
 *               stock slot 0x6C0000, after the stock updater put it there)
 *               or ? (white)
 *   rows 8..12  the last update link operation (bt_upd_last): its letter
 *               (L layout, S setup, T target, K stock check, R relocate,
 *               B back to stock, U switch, W erase / write, P the others;
 *               a PING, CRC, LAYOUT or ABORT only when refused) and its
 *               result, 00 (green) or the NAK reason number of updproto.h
 *               (red); "--" before the first one; at the right
 *               the link: blue open, orange the link has written
 *   row 14      a dot that moves every 250 ms: green radio working, red not
 * Keys (key_action of hwlogic.c, as clock.c): the power key held 2 s powers
 * off, or with the charger plugged the display goes off and the unit stays
 * on (the offline charge of clock.c: a power key press resets, the charger
 * unplugged powers off); the clock key held 6 s is the pairing mode; plus
 * and minus the brightness (not saved). Plus held at power on is slot.c's.
 *
 * Host commands (the UART line, platform/cmdline.c): STATUS, BTDUMP,
 * KEYLOG, BT ..., SLOT, SLOT SWAP, SLOT SETUP as in commands.c (STATUS with
 * page=maint); every other known command "@@ERR maint <word>".
 *
 * The functions of the modules left out that the linked ones still name:
 * media_table (ctrl_hw.c on our own controller in the CTRL=own
 * HOST=1 MAINT=1 build, reads the RF trim from BOARD: the file table, read
 * here at boot), media_hold and media_mode_name (bt_host.c's A2DP, which
 * the helper never starts; settings.c's log), alarm_off (bt_upd.c),
 * alarm_ringing (bt_host.c's A2DP, plan 18), and
 * cmd_handle (the LE bridge of bt_host.c, never reached without LE
 * advertising).
 */
#include "app.h"
#include "drivers.h"
#include "audio.h"
#include "updproto.h"
#include "bt.h"
#include "bt_host.h"

#if MAINT
#define UL(x) ((unsigned long)(x))
#define FRAME_PERIOD_US 250000
#define BAT_PERIOD_US   2000000
#define RESEND_MS       5000U

enum { C_BLACK, C_YELLOW, C_WHITE, C_GREEN, C_RED, C_GREY, C_BLUE, C_ORANGE, C_COUNT };
static const uint8_t pal[C_COUNT][3] = {
	{ 0, 0, 0 }, { 255, 200, 0 }, { 255, 255, 255 }, { 0, 255, 0 }, { 255, 0, 0 },
	{ 40, 40, 40 }, { 0, 64, 255 }, { 255, 100, 0 },
};
static const uint8_t bright_pct[15] = {
	6, 13, 20, 26, 33, 40, 46, 53, 60, 66, 73, 80, 86, 93, 100,
};

/* 3 x 5, bit 2 = left column, top row first */
static const char glyph_chars[] = "0123456789MNTABS?-LKRUWPV";
static const uint8_t glyphs[][5] = {
	{ 7, 5, 5, 5, 7 }, { 2, 6, 2, 2, 7 }, { 7, 1, 7, 4, 7 }, { 7, 1, 7, 1, 7 }, { 5, 5, 7, 1, 1 },
	{ 7, 4, 7, 1, 7 }, { 7, 4, 7, 5, 7 }, { 7, 1, 1, 1, 1 }, { 7, 5, 7, 5, 7 }, { 7, 5, 7, 1, 7 },
	{ 5, 7, 7, 5, 5 }, { 6, 5, 5, 5, 5 }, { 7, 2, 2, 2, 2 }, { 2, 5, 7, 5, 5 }, { 6, 5, 6, 5, 6 },
	{ 3, 4, 2, 1, 6 }, { 6, 1, 2, 0, 2 }, { 0, 0, 7, 0, 0 }, { 4, 4, 4, 4, 7 }, { 5, 5, 6, 5, 5 },
	{ 6, 5, 6, 5, 5 }, { 5, 5, 5, 5, 7 }, { 5, 5, 7, 7, 5 }, { 6, 5, 6, 4, 4 },
	{ 5, 5, 5, 5, 2 },
};
_Static_assert(sizeof(glyph_chars) - 1 == sizeof(glyphs) / sizeof(glyphs[0]), "glyph table");

static struct as_table table;		/* the file table (media_table) */
static uint8_t pix[256], last_pix[256];
static uint32_t off_page, bright, sent, last_send_ms;

static void put(char ch, uint32_t x0, uint32_t y0, uint8_t c)
{
	uint32_t g, r, k;

	for (g = 0; glyph_chars[g] && glyph_chars[g] != ch; g++)
		;
	if (!glyph_chars[g])
		return;
	for (r = 0; r < 5; r++)
		for (k = 0; k < 3; k++)
			if (glyphs[g][r] >> (2 - k) & 1)
				pix[(y0 + r) * 16 + x0 + k] = c;
}

/* the letter of the last update link frame (updproto.h types) */
static char op_letter(uint32_t type)
{
	static const char letters[] = "?PWWWPPULSTKRBV";	/* types 0..14 (14: VOICE, plan 15) */

	return type < sizeof(letters) - 1 ? letters[type] : 'P';
}

static void draw(uint32_t ms)
{
	uint32_t xip = slot_xip(), type, r, n, st;

	memset(pix, C_BLACK, sizeof(pix));
	put('M', 0, 1, C_YELLOW);
	put('N', 4, 1, C_YELLOW);
	put('T', 8, 1, C_YELLOW);
	put(xip == SLOT_A ? 'A' : xip == SLOT_B ? 'B' : xip == SLOT_STOCK ? 'S' : '?', 13, 1, C_WHITE);
	n = bt_upd_last(&type, &r);
	if (!n) {
		put('-', 0, 8, C_GREY);
		put('-', 5, 8, C_GREY);
		put('-', 9, 8, C_GREY);
	} else {
		put(op_letter(type), 0, 8, C_WHITE);
		put((char)('0' + r / 10 % 10), 5, 8, r ? C_RED : C_GREEN);
		put((char)('0' + r % 10), 9, 8, r ? C_RED : C_GREEN);
	}
	st = bt_upd_state();
	if (st != BT_UPD_OFF) {
		pix[9 * 16 + 14] = pix[9 * 16 + 15] = pix[10 * 16 + 14] = pix[10 * 16 + 15] =
			st == BT_UPD_WRITING ? C_ORANGE : C_BLUE;
	}
	pix[14 * 16 + ms / 250 % 16] = bt_host_state() == BT_ST_ON ? C_GREEN : C_RED;
}

static void frame_timer(int id, void *arg)
{
	(void)id;
	(void)arg;
	ev_post(EV_FRAME, 0, uptime_ms());
}

static void on_frame(const struct event *e)
{
	uint32_t ms = e->arg;

	if (off_page)
		return;
	draw(ms);
	if (sent && !memcmp(pix, last_pix, sizeof(pix)) && ms - last_send_ms < RESEND_MS)
		return;
	screen_send_frame(pix, pal, C_COUNT);
	memcpy(last_pix, pix, sizeof(pix));
	last_send_ms = ms;
	sent = 1;
}

uint32_t maint_bright_pct(void)
{
	return bright_pct[bright - 1];
}

/* as clock.c's power_off, without the app's sounds, media and alarms */
static void power_off(const char *why)
{
	struct bat_state b;

	bat_sample();
	bat_get(&b);
	log_printf("power: off (%s): battery %lu mV %lu %%, charger %lu, charging %lu", why,
		   UL(b.mv), UL(b.pct), UL(b.charger), UL(b.charging));
	audio_stop();
	settings_flush();
	if (b.charger) {
		log_printf("power: charger plugged: display off, the unit stays on (power key: "
			   "reset, charger unplugged: power off)");
		screen_power_down(100);
		screen_supply_off();
		off_page = 1;
		return;
	}
	screen_power_down(50);
	power_off_now();
}

static void on_key(const struct event *e)
{
	uint32_t code = e->aux & 0xFF, type = e->aux >> EV_KEY_TYPE_SHIFT, a;
	static uint8_t pair_sent;
	struct key_ctx c = { 0, 0, 0, 0, 0, 0, 0, 0 };

	if (type == KEY_PRESS)
		pair_sent = 0;
	c.off = (uint8_t)off_page;
	c.pair_sent = pair_sent;
	a = key_action(code, type, e->arg & 0xFFFF, &c);
	if (a == KA_RESET) {
		log_printf("power: power key with the display off: reset");
		settings_flush();
		power_soft_reset();
	} else if (a == KA_POWER_OFF) {
		power_off("power key held 2 s");
	} else if (a == KA_PAIR) {
		pair_sent = 1;
		if (!bt_host_pair(BT_PAIR_S, "clock key held 6 s"))
			log_printf("maint: clock key held 6 s: no pairing mode, the radio is off");
	} else if ((a == KA_BRIGHT_UP && bright < 15) || (a == KA_BRIGHT_DOWN && bright > 1)) {
		bright = a == KA_BRIGHT_UP ? bright + 1 : bright - 1;
		screen_cmd(1, maint_bright_pct());
	}
}

static void bat_timer(int id, void *arg)
{
	(void)id;
	(void)arg;
	bat_sample();
	if (off_page && !bat_charger()) {
		log_printf("power: charger unplugged with the display off: power off");
		bt_stop("charger unplugged");
		power_off_now();
	}
}

/* ---- host commands ------------------------------------------------------------------ */

static void do_status(void)
{
	struct bat_state b;
	struct keys_state k;
	uint32_t ms = uptime_ms();
	char key[8];

	bat_get(&b);
	keys_get(&k);
	if (k.code == KEY_NONE)
		fmt_snprintf(key, sizeof(key), "-");
	else
		fmt_snprintf(key, sizeof(key), "%u", (unsigned)k.code);
	log_bare("@@STATUS up=%lu.%03lu build=%s bat=%lumV pct=%lu lvl=%lu charger=%lu "
		 "charging=%lu aux=%lumV adc=%lumV key=%s onoff=%lu keyev=%lu time=none "
		 "page=maint bright=%lu", UL(ms / 1000), UL(ms % 1000), BUILD_ID, UL(b.mv),
		 UL(b.pct), UL(b.level9), UL(b.charger), UL(b.charging), UL(b.aux_mv),
		 UL(k.mv), key, UL(k.onoff), UL(k.events), UL(maint_bright_pct()));
}

void cmd_handle(const char *line)
{
	struct cmd c;

	cmd_parse(line, &c);
	log_printf("cmd: \"%s\"", line);
	if (c.type == CMD_STATUS) {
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
	} else if (c.type == CMD_BT) {
		bt_cmd(line + c.value);
	} else if (c.type >= CMD_SLOT && c.type <= CMD_SLOT_SETUP) {
		slot_cmd(c.type);
	} else if (c.type == CMD_BADARGS) {
		log_bare("@@ERR args %s", c.name);
	} else if (c.type == CMD_UNKNOWN || c.type == CMD_NONE) {
		log_bare("@@ERR unknown %s", c.name);
	} else if (c.type != CMD_UPDATE) {
		log_bare("@@ERR maint %s", c.name);	/* a command of the normal build */
	}
}

/* ---- the names the linked modules use ----------------------------------------------- */

const struct as_table *media_table(void)
{
	return &table;
}

void media_hold(uint32_t on)
{
	(void)on;			/* no animations in the helper */
}

const char *media_mode_name(uint32_t mode)
{
	(void)mode;
	return "maint";
}

void alarm_off(const char *why)
{
	(void)why;			/* no alarms in the helper */
}

uint32_t alarm_ringing(void)
{
	return 0;
}

/* ---- bring up ------------------------------------------------------------------------- */

void maint_boot(void)
{
	uint8_t raw[FLASH_TABLE_BYTES];

	bright = settings_get()->bright;
	if (bright < 1 || bright > 15)
		bright = 6;
	/* only the file table (BOARD's offset for the radio's RF trim), no
	 * animation index, no VOICE index */
	if (!flash_read(AS_TABLE_ADDR, raw, sizeof(raw)) || as_table_parse(raw, &table))
		log_printf("maint: file table not read: no BOARD for the radio");
	keys_init();
	bat_init();
}

void maint_start(uint32_t ok)
{
	ev_register(EV_FRAME, on_frame);
	ev_register(EV_KEY, on_key);
	keys_start(EV_KEY);
	timer_start(FRAME_PERIOD_US, FRAME_PERIOD_US, frame_timer, 0);
	timer_start(BAT_PERIOD_US, BAT_PERIOD_US, bat_timer, 0);
	upd_set_cmd_handler(cmd_handle);
	settings_start();
	log_printf("maint: maintenance helper %s, self tests %s; keys: power held 2 s off, clock "
		   "key held 6 s pairing, plus / minus brightness; host commands STATUS, BTDUMP, "
		   "KEYLOG, BT, SLOT", BUILD_ID, ok ? "passed" : "FAILED");
}

void maint_heartbeat(void)
{
	struct bat_state b;
	struct keys_state k;
	uint32_t type, r, n = bt_upd_last(&type, &r);

	bat_get(&b);
	keys_get(&k);
	log_printf("hb: maint: bat %lu mV %lu %%, charger %lu, charging %lu; keys events %lu; "
		   "display %s, bright %lu %%; update link %s, %lu frames done, last type %lu "
		   "result %lu", UL(b.mv), UL(b.pct), UL(b.charger), UL(b.charging), UL(k.events),
		   off_page ? "off" : "on", UL(maint_bright_pct()), bt_upd_state_name(), UL(n),
		   UL(type), UL(r));
}
#endif
