/*
 * host_cmd.c: the host command link on the host, for the end to end test
 * of tools/tbx.py (firmware/test/check_tbx.py).
 *
 *   host_cmd
 *
 * Runs the firmware's own command code: platform/cmdline.c (line
 * collection and parser), app/commands.c (the commands and their
 * replies), drivers/rtc.c and drivers/anabus.c (RTC and analog bus
 * frames, CRC4 from drivers/hwlogic.c), platform/caltime.c. Behind the
 * bus registers 0x400068 / 0x40006C sits an emulated analog die:
 *   - a write to 0x400068 with bits 25 and 23 set is a frame (bit 22:
 *     read); the frame fields read back as 0 and bit 31 (idle) reads 1;
 *     a frame without bit 24 (bus enable) or with a bad CRC4 (checked by
 *     an independent copy of the vendor routine) is counted as an error
 *     and sets reg 0xD bit 13 like the vendor's error check expects
 *   - RTC: writes to regs 0..2 are held until reg 0xD bit 3 (apply)
 *     starts the clock from them; reg 0xD bit 4 (latch) copies the
 *     running time into regs 0..2; the calendar is done with the C
 *     library (timegm / gmtime), not with caltime.c. The RTC starts with
 *     all registers 0 (month 0: not a valid time), as a never set RTC.
 * Battery, keys, the software clock's page and brightness are fixed
 * fakes; the asset, mode and settings commands (FILES, PLAY, MODE,
 * SETTINGS) only link here, test/host_store.c runs them; the audio commands
 * (TONE, BEEP, VOLUME, AUDIO, KEYCLICK) go to a stub, test/host_audio.c
 * runs them. Plan 12: app/alarm.c (ALARM, its 250 ms tick) runs on these
 * fakes with the player, the voice prompts, the radio pause and the
 * display stubbed (test/host_alarm.c tests those); ALARM RTC writes and
 * reads registers 3..5 of the emulated die. app/diagcmd.c (the STATUS figures and BTDUMP of Bluetooth
 * stage 0) runs on fixed diag.c figures and a probe_read32 model in which
 * the BB and RF blocks abort, as with their clock gated, and read the
 * values the fake controller was given once its clock is on; its analog
 * register read goes to the emulated die.
 * Bluetooth stage 1 (built with BT=1, BT_HOST and, as the shipped firmware,
 * CTRL_HCI and CTRL_OWN): bt/bt_hci.c against the fake of our own
 * controller's HCI layer in test/host_hcictl.c (ctrl_hci.c's commands and
 * answers, its bt_hw_* bring up and ring; until plan 20 M8.4 a fake BBLib2
 * with bt/bt_hw.c), with 0x4000C8 and 0x400010 emulated, a BOARD file (the
 * directory and bt record of 05_BOARD.bin) behind flash_read, the platform
 * heap of the real size (65,632 bytes) behind mem_alloc and software timers
 * run from the main loop. Test lines (each answered by one "@@SIMOK ..."
 * line):
 *   "@@SIM TRACE"          the fake's and the emulator's call trace since
 *                          the last TRACE, then cleared
 *   "@@SIM HEAP"           global heap used and blocks
 *   "@@SIM FAILINIT <0|1>" the controller's bring up fails at its last step
 *   "@@SIM HOLD <op hex> [<op hex>]"  opcodes never answered (0: none)
 *   "@@SIM HOG <bytes>"    hold that much of the global heap (0: free it)
 *   "@@SIM NOBOARD <0|1>"  no BOARD file in the table
 *   "@@SIM EVENT <hex>"    an event the fake passes up at its next process
 *                          call (first byte ff: an ACL packet)
 *   "@@SIM IRQ <n>"        run the IRQ 9 handler n times
 *   "@@SIM REGS"           0x4000C8, 0x400010, 0x400068 and IRQ line 9
 * A pseudo terminal stands in
 * for UART0 (its path is printed as "PTY <path>"); log lines get a time stamp, replies do not, a heartbeat
 * line comes every second, and while a key learning log runs a "keys:
 * learn" line every 300 ms. The line "@@SIM END" prints the emulator's
 * counters ("SIM ...") on stdout and exits 0.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "platform.h"
#include "drivers.h"
#include "app.h"
#include "audio.h"
#include "stage1.h"
#include "bt.h"
#include "host_hcictl.h"

static int pty;
static uint64_t t0_us;

static uint64_t mono_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000U + (uint64_t)ts.tv_nsec / 1000U;
}

static void put(const char *s)
{
	size_t n = strlen(s);
	int tries = 0;

	while (n && tries < 20) {
		struct pollfd p = { .fd = pty, .events = POLLOUT };
		ssize_t w = write(pty, s, n);

		if (w <= 0) {
			tries++;
			poll(&p, 1, 10);
			continue;
		}
		s += w;
		n -= (size_t)w;
	}
}

/* ---- platform and driver fakes ----------------------------------------------------- */

uint64_t uptime_us(void) { return mono_us() - t0_us; }
uint32_t uptime_ms(void) { return (uint32_t)(uptime_us() / 1000U); }
void delay_us(uint32_t us) { (void)us; }
void delay_ms(uint32_t ms) { (void)ms; }
void wdt_feed(void) { }

/* Bluetooth stage 1 platform fakes: critical sections, IRQ lines, heap,
 * software timers, the IRQ stack figures */
static uint32_t crit_nest;
uint32_t crit_enter(void) { return crit_nest++ ? CPSR_I : 0; }
void crit_exit(uint32_t saved) { if (crit_nest) crit_nest--; (void)saved; }

static void (*irq_fn[32])(void);
static uint32_t irq_mask;
void irq_attach(uint32_t line, void (*fn)(void)) { irq_fn[line & 31] = fn; }
void irq_line_enable(uint32_t line) { irq_mask |= 1U << line; }
void irq_line_disable(uint32_t line) { irq_mask &= ~(1U << line); }

#define HOST_HEAP 65632U		/* the firmware's heap, BT=1 build */
static struct heap gheap;
static uint64_t gheap_mem[HOST_HEAP / 8];
void *mem_alloc(uint32_t n) { return heap_alloc(&gheap, n); }
void mem_free(void *p) { heap_free(&gheap, p); }

static struct swt_set timers;
int timer_start(uint32_t delay_us, uint32_t period_us, swt_cb cb, void *arg)
{
	return swt_start(&timers, uptime_us(), delay_us, period_us, cb, arg);
}
void timer_stop(int id) { swt_stop(&timers, id); }

/* events: a small ring; only EV_POWER is posted (commands.c POWER); the main loop below stands
 * in for clock.c's handler: it reports the call as "@@SIMOK power ..." */
static struct event ev_ring[8];
static uint32_t ev_head, ev_tail;
void ev_register(uint16_t type, ev_handler fn) { (void)type; (void)fn; }
int ev_post(uint16_t type, uint16_t aux, uint32_t arg)
{
	if (ev_head - ev_tail >= 8)
		return -1;
	ev_ring[ev_head % 8].type = type;
	ev_ring[ev_head % 8].aux = aux;
	ev_ring[ev_head % 8].arg = arg;
	ev_head++;
	return 0;
}

uint32_t stack_irq_used(void) { return 168; }
enum tick_mode tick_get_mode(void) { return TICK_IRQ; }	/* the IRQ redirect is ours */
uint32_t stack_irq_size(void) { return 876; }

static void vlog(int stamp, const char *fmt, va_list ap)
{
	char b[300];
	int n = 0;
	uint32_t ms = uptime_ms();

	if (stamp)
		n = snprintf(b, sizeof(b), "[%5u.%03u] ", ms / 1000, ms % 1000);
	vsnprintf(b + n, sizeof(b) - (size_t)n - 1, fmt, ap);
	strcat(b, "\n");
	put(b);
}

static void host_log(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(1, fmt, ap);
	va_end(ap);
}

static void host_log_quiet(const char *fmt, ...)
{
	(void)fmt;
}

void log_bare(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(0, fmt, ap);
	va_end(ap);
}

/* the host log writes straight to the pseudo terminal: nothing to flush */
void log_flush(void)
{
}

void log_raw(const char *s, uint32_t n)
{
	char b[1100];

	if (n >= sizeof(b))
		n = sizeof(b) - 1;
	memcpy(b, s, n);
	b[n] = 0;
	put(b);
}

void log_printf(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(1, fmt, ap);
	va_end(ap);
}

static uint32_t learn_until_ms, learn_next_ms;

void keys_learn(uint32_t seconds)
{
	learn_until_ms = uptime_ms() + seconds * 1000U;
	learn_next_ms = uptime_ms();
}

void keys_get(struct keys_state *s)
{
	memset(s, 0, sizeof(*s));
	s->mv = 3290;
	s->raw = 1021;
	s->code = KEY_NONE;
	s->events = 3;
}

void bat_get(struct bat_state *s)
{
	memset(s, 0, sizeof(*s));
	s->mv = 3987;
	s->raw = 680;
	s->pct = bat_percent(3987, 3300, 4150);
	s->level9 = bat_level9(3987, 3300, 4150);
	s->charger = 1;
	s->charging = 1;
	s->aux_mv = 4790;
	s->samples = 9;
}

static uint32_t sw_valid, sw_base_s;
static uint64_t sw_base_us;

uint32_t clock_now(struct caltime *t)
{
	if (!sw_valid)
		return 0;
	cal_from_seconds(sw_base_s + (uint32_t)((uptime_us() - sw_base_us) / 1000000U), t);
	return 1;
}

void clock_set_time(const struct caltime *t, uint64_t at_us)
{
	sw_base_s = cal_to_seconds(t);
	sw_base_us = at_us;
	sw_valid = 1;
}

const char *clock_page_name(void) { return "clock"; }
uint32_t clock_bright_pct(void) { return 40; }

/* the asset, display mode and settings commands are tested by
 * test/host_store.c; here they only have to link */
static struct as_table no_table;
static struct media_counts no_counts;
static struct settings no_settings = {
	.clock = SETTINGS_CLOCK_DEFAULT, .hour_auto = 1, .minute_rgb = { 255, 255, 255 },
	.night_bright = 1, .night_from = NIGHT_FROM_DEFAULT, .night_to = NIGHT_TO_DEFAULT,
	.holiday_mask = HOLIDAY_ALL, .auto_connect = 1,
	/* plan 24: alarms 1 and 2 in use with the default snooze (3..10 free) */
	.alarm = { { .use = ALARM_USED, .snooze = ALARM_SNOOZE_DEFAULT },
		   { .use = ALARM_USED, .snooze = ALARM_SNOOZE_DEFAULT } },
};
static struct store no_store;
static struct save_sched no_sched;
const struct as_table *media_table(void) { return &no_table; }

/* the BOARD file: the directory of 05_BOARD.bin (6 entries, offsets
 * linked at 0x380000) and its bt record's trim and role bytes */
#define BOARD_AT 0x002DF000U
static uint8_t board_file[0x340];
static int no_board;

static void board_setup(void)
{
	static const struct { const char *name; uint32_t off; } dir[6] = {
		{ "bt", 0x50 }, { "sys", 0xB4 }, { "gpio", 0xC6 }, { "key", 0xD0 },
		{ "led", 0x14C }, { "pinlist", 0x2D0 },
	};
	uint32_t i, o;

	for (i = 0; i < 6; i++) {
		memcpy(board_file + 12 * i, dir[i].name, strlen(dir[i].name));
		o = BOARD_RELOC + dir[i].off;
		memcpy(board_file + 12 * i + 8, &o, 4);
	}
	board_file[0x50 + BOARD_BT_TRIM] = 0x55;
	board_file[0x50 + BOARD_BT_ROLE] = 0x00;
	no_table.n = no_board ? 0 : 1;
	memcpy(no_table.f[0].name, "BOARD", 6);
	no_table.f[0].off = BOARD_AT;
	no_table.f[0].used = sizeof(board_file);
}

uint32_t flash_read(uint32_t addr, void *dst, uint32_t len)
{
	if (addr < BOARD_AT || addr - BOARD_AT + len > sizeof(board_file))
		return 0;
	memcpy(dst, board_file + addr - BOARD_AT, len);
	return 1;
}
const struct media_counts *media_counts(void) { return &no_counts; }
const struct as_anim *media_anim(uint32_t sel) { (void)sel; return 0; }
uint32_t media_table_crc(void) { return 0; }
int media_play(uint32_t file, uint32_t n) { (void)file; (void)n; return -1; }
int media_mode_by_name(const char *name) { (void)name; return -1; }
void media_set_mode(uint32_t mode, const char *why) { (void)mode; (void)why; }
const char *media_mode_name(uint32_t mode) { (void)mode; return "clock"; }
uint32_t media_mode(void) { return 0; }
const struct settings *settings_get(void) { return &no_settings; }
void settings_reset(void) { }
const struct store *settings_store(void) { return &no_store; }
uint32_t settings_stored_version(void) { return SETTINGS_VERSION; }
const struct save_sched *settings_sched(void) { return &no_sched; }
void clock_settings_changed(void) { }
void settings_update(const struct settings *s, const char *why) { (void)why; no_settings = *s; }
/* plan 13: BRIGHT, HOUR12, COLOUR, ANIM as clock.c and media.c do them, on the settings above; no
 * animations here (test/host_store.c has them) */
void clock_set_bright(uint32_t level, const char *why)	/* the level of the current period (D9) */
{
	struct caltime t = { 0 };
	uint32_t known = clock_now(&t);

	bright_set_level(&no_settings, known, t.hour * 60U + t.min, level);
	(void)why;
}
void clock_set_face(const struct settings *s, const char *why)
{
	no_settings = *s;
	(void)why;
}
void media_anim_step(int dir) { (void)dir; }
uint32_t audio_busy(void) { return 0; }
void screen_flush(void) { }

/* plan 12: what app/alarm.c needs besides the above */
static uint32_t sim_sounds;
void audio_stop(void) { }
void audio_release(void) { }
void audio_set_volume(uint32_t v) { (void)v; }
/* idle at once: the radio start after a ring (alarm.c resume_radio) does not wait here */
void audio_get_status(struct audio_status *st) { memset(st, 0, sizeof(*st)); st->state = AUDIO_IDLE; }
int audio_beep(uint32_t n) { (void)n; sim_sounds++; return 0; }
int voice_play(uint32_t n) { (void)n; sim_sounds++; return 0; }
int voice_ring(uint32_t n) { return voice_play(n); }
const char *voice_sum_state(void) { return "ok"; }	/* alarm.c: VOICE's checksum */
/* plan 15: the sound list behind ALARM SOUNDS: the stock list (voicefmt.c), or "@@SIM LIST": three sounds,
 * a name with spaces and a full length one, the default 2 (voice.c's parsing is tested in host_voice.c) */
static struct voice_sounds sim_list;
static const char *const sim_names[3] = { "Kalimba", "Morning joy ok", "123456789012345" };
const struct voice_sounds *voice_sounds(void)
{
	if (!sim_list.n)
		voicefmt_stock(&sim_list);
	return &sim_list;
}
uint32_t voice_entry_size(uint32_t e) { return 1000U + e; }
int voice_sound_name(uint32_t n, char *out)
{
	const struct voice_sounds *l = voice_sounds();

	if (n < 1 || n > l->n)
		return -1;
	if (l->listed)
		snprintf(out, VOICE_LIST_NAME + 1, "%s", sim_names[n - 1]);
	else
		snprintf(out, VOICE_LIST_NAME + 1, "stock %u", n);
	return 0;
}
void clock_alarm_screen(uint32_t on) { (void)on; }
uint32_t bt_host_pause(const char *why) { (void)why; return 0; }
void bt_host_resume(const char *why) { (void)why; }
uint32_t bt_host_streaming(void) { return 0; }
void bt_host_music_display(uint32_t v, const char *why) { no_settings.music_anim = (uint8_t)v; (void)why; }
uint32_t bt_host_ring_stream(uint32_t op) { (void)op; return 0; }	/* plan 18: no phone */
void media_hold_alarm(uint32_t on) { (void)on; }
void mem_stats(struct heap_stats *st) { heap_get_stats(&gheap, st); }
uint32_t bt_upd_state(void) { return 0; }
const char *bt_host_name(void) { return "TimeBox-Dev-1234"; }	/* INFO name= */
uint32_t bt_host_bd_addr(uint8_t a[6])		/* INFO bd= (plan 25): 02:00:00:01:12:34 */
{
	static const uint8_t bd[6] = { 0x34, 0x12, 0x01, 0x00, 0x00, 0x02 };

	memcpy(a, bd, 6);
	return 1;
}
/* clock.c's frame timer drives the alarms */
static void alarm_timer(int id, void *arg)
{
	(void)id;
	(void)arg;
	alarm_tick();
}

/* the clock step (Bluetooth stage 4a, platform/cpuclk.c) is tested by
 * test/host_cpuclk.c; here a model of its results: the boot state, then
 * the 240 MHz point after "CLOCK 240" */
static uint32_t sim_pll = 0x0802000FU;

void cpuclk_measure(struct cpuclk_meas *m)
{
	uint32_t at240 = sim_pll == 0x0800804FU;

	memset(m, 0, sizeof(*m));
	m->pll = sim_pll;
	m->flash = at240 ? 0x00030002U : 0x00000002U;
	m->u0 = at240 ? 1040 : 519;
	m->u2 = at240 ? 519 : 259;
	m->periph_hz = at240 ? 120000000U : 60000000U;
	m->cpu_mhz = m->xip_mhz = at240 ? 240 : 120;
	m->tick_hz = 1000;
}

enum cpuclk_result cpuclk_set_240(uint32_t *step)
{
	*step = 0;
	if (sim_pll == 0x0800804FU)
		return CLK_ALREADY;
	sim_pll = 0x0800804FU;
	return CLK_DONE;
}

uint32_t cpuclk_pll(void) { return sim_pll; }
uint32_t cpuclk_switched(void) { return sim_pll == 0x0800804FU; }

/* ---- the emulated analog die ----------------------------------------------------------- */

static uint32_t bus_top, data_reg, regs[16], set_regs[3];
static uint32_t frames, reads, writes, crc_errors, no_enable, writes_per_reg[16];
static int rtc_running;
static time_t rtc_base;		/* unix seconds at rtc_base_us */
static uint64_t rtc_base_us;

/* the vendor routine 0x28A7A0 again, written independently of hwlogic.c */
static uint32_t crc4_ref(uint32_t v, uint32_t n)
{
	uint8_t s[8] = { 0 };

	while (n--) {
		s[0] = (uint8_t)((v >> n & 1) ^ s[7]);
		s[1] = s[4];
		s[2] = s[7] ^ s[5];
		s[3] = s[6];
		s[4] = s[0];
		s[5] = s[1];
		s[6] = s[2];
		s[7] = s[3];
	}
	return (uint32_t)(s[7] << 3 | s[6] << 2 | s[5] << 1 | s[4]);
}

static time_t rtc_now(void)
{
	return rtc_base + (time_t)((mono_us() - rtc_base_us) / 1000000U);
}

static void rtc_latch(void)
{
	struct tm tm;
	time_t x;

	if (!rtc_running)
		return;
	x = rtc_now();
	gmtime_r(&x, &tm);
	regs[0] = (uint32_t)(tm.tm_sec | tm.tm_min << 6);
	regs[1] = (uint32_t)(tm.tm_hour | tm.tm_mday << 5 | tm.tm_wday << 10);
	regs[2] = (uint32_t)((tm.tm_mon + 1) | (tm.tm_year + 1900 - 2000) << 4);
}

static void rtc_apply(void)
{
	struct tm tm = { 0 };

	tm.tm_sec = (int)(set_regs[0] & 0x3F);
	tm.tm_min = (int)(set_regs[0] >> 6 & 0x3F);
	tm.tm_hour = (int)(set_regs[1] & 0x1F);
	tm.tm_mday = (int)(set_regs[1] >> 5 & 0x1F);
	tm.tm_mon = (int)(set_regs[2] & 0xF) - 1;
	tm.tm_year = (int)(set_regs[2] >> 4 & 0x7F) + 100;
	rtc_base = timegm(&tm);
	rtc_base_us = mono_us();
	rtc_running = 1;
}

/* 0x4000C8 and 0x400010 (Bluetooth stage 1), starting at the values the
 * probe model gives every other register */
static uint32_t reg_c8 = R_ANA_C8 ^ 0x5A5A0000U, reg_clk2 = R_CLK_GATE2 ^ 0x5A5A0000U;

static void trace_reg(const char *what, uint32_t v)
{
	size_t n = strlen(host_hcictl_trace);

	if (n + 40 < sizeof(host_hcictl_trace))
		snprintf(host_hcictl_trace + n, sizeof(host_hcictl_trace) - n, "%s=%x ", what, v);
}

static void frame(uint32_t v)
{
	uint32_t reg = v >> 18 & 0xF, data = v >> 4 & 0x3FFF;

	frames++;
	if (!(bus_top & (1U << 24)))
		no_enable++;
	if (v & (1U << 22)) {
		reads++;
		data_reg = regs[reg];
		return;
	}
	writes++;
	if ((v & 0xF) != crc4_ref(v & 0x3FFFF0, 23)) {
		crc_errors++;
		regs[0xD] |= 1U << 13;
		return;
	}
	writes_per_reg[reg]++;
	if (reg == 0xF)
		trace_reg("anaf", data);
	if (reg <= 2) {
		set_regs[reg] = data;
	} else if (reg == 0xD) {
		/* bit 3 apply and bit 4 latch act at once and read back 0 */
		if (data & 8)
			rtc_apply();
		if (data & 0x10)
			rtc_latch();
		regs[0xD] = (regs[0xD] & (1U << 13)) | (data & ~0x18U & ~(1U << 13));
	} else if (reg == 0xF) {
		regs[0xF] = data & ~0x2000U;	/* sync bit clears at once */
	} else {
		regs[reg] = data;
	}
}

static uint32_t emu_rd(uint32_t a)
{
	if (a == R_ANA_BUS)
		return bus_top | 0x80000000U;
	if (a == R_ANA_DATA)
		return data_reg;
	if (a == R_ANA_C8)
		return reg_c8;
	if (a == R_CLK_GATE2)
		return reg_clk2;
	fprintf(stderr, "host_cmd: read of %#x\n", a);
	exit(2);
}

static void emu_wr(uint32_t a, uint32_t v)
{
	if (a == R_ANA_C8 || a == R_CLK_GATE2) {
		trace_reg(a == R_ANA_C8 ? "c8" : "clk2", v);
		*(a == R_ANA_C8 ? &reg_c8 : &reg_clk2) = v;
		return;
	}
	if (a != R_ANA_BUS) {
		fprintf(stderr, "host_cmd: write of %#x\n", a);
		exit(2);
	}
	bus_top = v & 0x7F000000U;
	if ((v & 0x2800000U) == 0x2800000U)
		frame(v & 0xFFFFFFU);
}

#define ANA_RD(a)       emu_rd(a)
#define ANA_WR(a, v)    emu_wr((a), (v))
#define log_printf host_log_quiet
#include "../drivers/anabus.c"
#include "../drivers/rtc.c"
#undef log_printf
#define log_printf host_log
#include "../app/commands.c"

void audio_cmd(const struct cmd *c)
{
	(void)c;
}

/* ---- Bluetooth stage 0: diagcmd.c on fixed figures and a register model ------------- */

void diag_get(struct diag *d)
{
	memset(d, 0, sizeof(*d));
	d->irq_count[19] = 12;
	d->isr_max_us[19] = 4;
	d->irq_count[20] = 24000;
	d->isr_max_us[20] = 9;
	d->isr_max_line = 20;
	d->entry_max_us = 11;
	d->crit_max_us = 812;
	d->crit_at = 0x00203457U;
	d->flash_max_us = 1046;
	d->irqoff_max_us = 1046;
	d->svc_used = 2216;
	d->svc_size = 7352;
	d->irq_used = 168;
	d->irq_size = 876;
	d->canaries_ok = 1;
}

/* the BB and RF blocks abort as with their clock gated; with the BB clock
 * on (0x400010 bits 8, 9) the RF registers hold what the fake controller's
 * bring up wrote (trim, TX values); the rest reads back a value made from
 * the address */

/* BT PEEK: the reads of the skipped units (interrupt status 0x4F0140..0x4F017F, command register
 * 0x4F08A0..0x4F08A3) must never happen: the simulator stops. 0x4F1234 aborts, as a faulting
 * read. Everything else with the BB clock on reads the pattern address ^ 0x5A5A0000 (little
 * endian halfwords of it), except 0x4F0000 (0). */
static int peek_hit(uint32_t addr, uint32_t w)
{
	if ((addr < 0x004F0180U && addr + w > 0x004F0140U) || (addr < 0x004F08A4U && addr + w > 0x004F08A0U)) {
		fprintf(stderr, "host_cmd: BT PEEK read of the skipped %#x\n", addr);
		_exit(97);
	}
	return addr >= 0x004F1234U && addr < 0x004F1238U;
}

static uint32_t peek_pattern(uint32_t addr)
{
	return addr == 0x004F0000U ? 0 : addr ^ 0x5A5A0000U;
}

uint32_t probe_read32(uint32_t addr, uint32_t *val)
{
	if (addr >= 0x004F0000U && addr < 0x004F2400U) {
		if ((reg_clk2 & CLK2_BB_CLOCK) != CLK2_BB_CLOCK || peek_hit(addr, 4))
			return 0;
		*val = addr == R_RF_TRIM ? host_hcictl_trim : addr == R_RF_10 ? host_hcictl_rf10 :
		       addr == R_RF_14 ? host_hcictl_rf14 : peek_pattern(addr);
		return 1;
	}
	if (addr == R_CLK_GATE2 || addr == R_ANA_C8) {
		*val = emu_rd(addr);
		return 1;
	}
	*val = addr ^ 0x5A5A0000U;
	return 1;
}

uint32_t probe_read16(uint32_t addr, uint32_t *val)
{
	uint32_t w;

	if (addr < 0x004F0000U || addr >= 0x004F2400U) {
		fprintf(stderr, "host_cmd: halfword read of %#x\n", addr);
		_exit(98);
	}
	if ((reg_clk2 & CLK2_BB_CLOCK) != CLK2_BB_CLOCK || peek_hit(addr, 2))
		return 0;
	if (!probe_read32(addr & ~3U, &w))
		return 0;
	*val = (w >> ((addr & 2U) * 8U)) & 0xFFFFU;
	return 1;
}

/* the fake controller's bring up (test/host_hcictl.c) writes 0x4000C8 and 0x400010 here */
uint32_t host_bt_rd(uint32_t a)
{
	return emu_rd(a);
}

void host_bt_wr(uint32_t a, uint32_t v)
{
	emu_wr(a, v);
}

#include "../app/diagcmd.c"

/* Bluetooth stage 3 (app/sbcplay.c): test/host_a2dp.c runs it */
void sbc_cmd(const struct cmd *c)
{
	(void)c;
}

/* plan 11 (app/slot.c): test/host_store_units.c tests its parts; here canned replies, so that
 * tools/tbx.py slot can be tested (slot_cmds counts the commands that reached the firmware) */
static uint32_t slot_cmds;
char slot_brief(char *trial, uint32_t size)	/* INFO: as the canned SLOT line */
{
	snprintf(trial, size, "1/3");
	return 'B';
}
void slot_cmd(uint32_t type)
{
	slot_cmds++;
	if (type == CMD_SLOT)
		log_bare("@@SLOT running=B off=009e0000 other=007a0000 progb=yes trial=1/3 gen=2 "
			 "build=sim-1 by=hand");
	else if (type == CMD_SLOT_SETUP)
		log_bare("@@SLOT setup ok");
	else
		log_bare("@@SLOT swap ok");
}

/* ---- Bluetooth stage 1 test lines ("@@SIM ...") ---------------------------------------- */

static void sim_line(const char *l)
{
	static void *hog;
	struct heap_stats hs;
	uint8_t e[260];
	unsigned a = 0, b = 0;
	uint32_t n = 0, i;

	if (!strcmp(l, "TRACE")) {
		put("@@SIMOK trace ");
		put(host_hcictl_trace);
		put("\n");
		host_hcictl_trace[0] = 0;
	} else if (!strcmp(l, "HEAP")) {
		heap_get_stats(&gheap, &hs);
		log_bare("@@SIMOK heap used=%u blocks=%u free=%u", hs.used, hs.used_blocks, hs.free);
	} else if (!strcmp(l, "LIST") || !strcmp(l, "STOCK")) {
		memset(&sim_list, 0, sizeof(sim_list));
		if (l[0] == 'L') {
			sim_list = (struct voice_sounds){ .n = 3, .def = 2, .listed = 1, .entry = { 0, 1, 2 } };
		}
		log_bare("@@SIMOK %s", l[0] == 'L' ? "list" : "stock");
	} else if (sscanf(l, "FAILINIT %u", &a) == 1) {
		host_hcictl_fail_init = (int)a;
		log_bare("@@SIMOK failinit %u", a);
	} else if (sscanf(l, "HOLD %x %x", &a, &b) >= 1) {
		host_hcictl_hold[0] = a;
		host_hcictl_hold[1] = b;
		log_bare("@@SIMOK hold %04x %04x", a, b);
	} else if (sscanf(l, "HOG %u", &a) == 1) {
		mem_free(hog);
		hog = a ? mem_alloc(a) : 0;
		log_bare("@@SIMOK hog %u %s", a, hog || !a ? "ok" : "fail");
	} else if (sscanf(l, "NOBOARD %u", &a) == 1) {
		no_board = (int)a;
		board_setup();
		log_bare("@@SIMOK noboard %u", a);
	} else if (!strncmp(l, "EVENT ", 6)) {
		for (i = 6; l[i] && l[i + 1] && n < sizeof(e) && sscanf(l + i, "%2x", &a) == 1; i += 2)
			e[n++] = (uint8_t)a;
		host_hcictl_inject(e, n);
		log_bare("@@SIMOK event %u", n);
	} else if (sscanf(l, "IRQ %u", &a) == 1) {
		for (i = 0; i < a; i++)
			if ((irq_mask & 1U << IRQ_BT) && irq_fn[IRQ_BT]) {
				uint32_t nest = crit_nest;	/* the exception return restores CPSR */

				irq_fn[IRQ_BT]();
				crit_nest = nest;
			}
		log_bare("@@SIMOK irq %u", a);
	} else if (!strcmp(l, "REGS")) {
		log_bare("@@SIMOK regs c8=%08x clk2=%08x ana68=%08x line9=%u handler=%u", reg_c8,
			 reg_clk2, bus_top, irq_mask >> IRQ_BT & 1, irq_fn[IRQ_BT] != 0);
	} else {
		log_bare("@@SIMOK unknown %s", l);
	}
}

/* ---- main loop: the firmware's upd_poll for command lines ------------------------------- */

int main(void)
{
	static const char end_line[] = "@@SIM END";
	struct cmd_line line;
	struct termios t;
	char *name, msg[160], sim[32];
	uint32_t last_hb = 0, end_n = 0, now, i, raw_n = 0;
	char raw[200];
	uint8_t c;
	int slave;
	struct tm tm;
	time_t x;

	t0_us = mono_us();
	memset(&line, 0, sizeof(line));
	pty = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (pty < 0 || grantpt(pty) || unlockpt(pty) || !(name = ptsname(pty))) {
		perror("host_cmd: pty");
		return 2;
	}
	slave = open(name, O_RDWR | O_NOCTTY);
	if (slave < 0 || tcgetattr(slave, &t)) {
		perror("host_cmd: pty slave");
		return 2;
	}
	cfmakeraw(&t);
	tcsetattr(slave, TCSANOW, &t);
	printf("PTY %s\n", name);
	fflush(stdout);
	ana_enable();			/* as rtc_boot at boot */
	heap_init(&gheap, gheap_mem, sizeof(gheap_mem));
	swt_init(&timers);
	board_setup();
	timer_start(250000, 250000, alarm_timer, 0);

	for (;;) {
		struct pollfd p = { .fd = pty, .events = POLLIN };

		now = uptime_ms();
		if (now > 120000) {
			fprintf(stderr, "host_cmd: no @@SIM END in 120 s\n");
			return 3;
		}
		if (now - last_hb >= 1000) {
			last_hb = now;
			snprintf(msg, sizeof(msg), "[%5u.%03u] hb: sim up, cmds %u\n", now / 1000,
				 now % 1000, line.lines);
			put(msg);
		}
		if ((int32_t)(learn_until_ms - now) > 0 && (int32_t)(now - learn_next_ms) >= 0) {
			learn_next_ms = now + 300;
			host_log("keys: learn adc 3290 mV raw 1021 class -, onoff 0");
		}
		swt_run(&timers, uptime_us());
		while (ev_tail != ev_head) {	/* EV_POWER: what clock.c's on_power does, as calls on the host */
			struct event e = ev_ring[ev_tail++ % 8];

			log_bare("@@SIMOK power %s", e.aux ? "restart" : "off");
			if (!e.aux)
				power_cmd_done();	/* the charger plugged in: power_off returns */
		}
		if (poll(&p, 1, 2) <= 0 || !(p.revents & POLLIN) || read(pty, &c, 1) != 1)
			continue;
		if (c == '\n') {
			raw[raw_n < sizeof(raw) ? raw_n : sizeof(raw) - 1] = 0;
			if (!strncmp(raw, "@@SIM ", 6))
				sim_line(raw + 6);
			raw_n = 0;
		} else if (raw_n < sizeof(raw)) {
			raw[raw_n++] = (char)c;
		}
		end_n = c == (uint8_t)end_line[end_n] ? end_n + 1 : c == '@';
		if (end_n == sizeof(end_line) - 1)
			break;
		if (cmd_line_feed(&line, c))
			cmd_handle(line.buf);
	}
	x = rtc_now();
	gmtime_r(&x, &tm);
	strftime(sim, sizeof(sim), "%Y-%m-%d %H:%M:%S", &tm);
	printf("SIM frames=%u reads=%u writes=%u crc_errors=%u no_enable=%u lines=%u "
	       "dropped=%u slot_cmds=%u alarm_sounds=%u rtc_running=%d rtc=%s", frames, reads, writes,
	       crc_errors, no_enable, line.lines, line.dropped, slot_cmds, sim_sounds, rtc_running,
	       rtc_running ? sim : "none");
	for (i = 0; i < 16; i++)
		if (writes_per_reg[i])
			printf(" w%x=%u", i, writes_per_reg[i]);
	printf("\n");
	return 0;
}
