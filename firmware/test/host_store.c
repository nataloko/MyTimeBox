/*
 * host_store.c: the asset reader, the display modes and the settings store
 * on the host, for the end to end test of tools/tbx.py
 * (firmware/test/check_store.py).
 *
 *   host_store <flash image in> <flash image out> <UART2 stream out>
 *
 * Runs the firmware's own code: platform/flash.c (stage 1 flash routines
 * replaced by a simulated 16 MiB NOR flash loaded from the image: program
 * only clears bits, erase sets a 4 KiB sector to 0xFF; each call checks
 * that IRQs are off at the CPU and in 0x401000), app/assets.c, font.c,
 * store.c, settings.c, media.c, app/commands.c with platform/cmdline.c,
 * drivers/screen.c (its UART2 bytes go to the stream file), and the
 * software timers of platform/swtimer.c on the host clock. The erase path
 * thunk literal reads as patched. RTC, battery, keys and the clock page
 * are fakes; the software clock reads 2026-11-10 12:34:56 at start.
 * A pseudo terminal stands in for UART0 ("PTY <path>" on stdout); log
 * lines get a time stamp, replies do not, a heartbeat line comes every
 * second. The line "@@SIM END" writes the flash image and the stream,
 * prints "SIM ..." counters on stdout and exits 0.
 * Built with short save rules (-DSAVE_QUIET_MS=500 -DSAVE_MIN_GAP_MS=2000)
 * so the test does not wait 30 s per save.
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

/* ---- stage 1 and registers --------------------------------------------------------- */

#define STAGE1_H
#define FLASH_HOST
#define S1_THUNK_LIT 0x008011C4U
#define R_IRQ_MASK   0x00401000U
#define R_PINMUX1    0x00400074U
#define R_UART2_CFG  0x00432000U
#define R_GPIO_OUT   0x00401028U

static uint32_t fake_irq_mask = 0x00180000U, fake_thunk = 0x00805011U, fake_other;
static uint32_t cpsr_i;

static volatile uint32_t *fake_reg(uint32_t a)
{
	if (a == R_IRQ_MASK)
		return &fake_irq_mask;
	if (a == S1_THUNK_LIT)
		return &fake_thunk;
	return &fake_other;
}
#define REG32(a) (*fake_reg(a))

static uint8_t *chip;
static uint32_t s1_reads, s1_writes, s1_erases, s1_bad_irq, s1_bad_args;
static uint8_t *wire;
static size_t wire_n;

static void s1_check(void)
{
	if (!cpsr_i || fake_irq_mask != 0)
		s1_bad_irq++;
}

static uint32_t s1_hw_flash_read_pages(uint32_t page, void *buf, uint32_t n)
{
	s1_check();
	s1_reads++;
	if (((uintptr_t)buf & 3) || !n || page > 0xFFFF || page * 256U + n * 256U > 0x1000000U) {
		s1_bad_args++;
		return 0;
	}
	memcpy(buf, chip + page * 256U, n * 256U);
	return 1;
}

static uint32_t s1_hw_flash_write_pages(uint32_t page, const void *buf, uint32_t n)
{
	const uint8_t *b = buf;
	uint32_t i;

	s1_check();
	s1_writes++;
	if (((uintptr_t)buf & 3) || page > 0xFFFF) {
		s1_bad_args++;
		return 0;
	}
	for (i = 0; i < n * 256U; i++)
		chip[page * 256U + i] &= b[i];
	return 1;
}

static uint32_t s1_hw_flash_erase_4k(uint32_t sector)
{
	s1_check();
	s1_erases++;
	if (sector > 0xFFF) {
		s1_bad_args++;
		return 0;
	}
	memset(chip + sector * 4096U, 0xFF, 4096);
	return 1;
}

static uint32_t s1_hw_uart_write(uint32_t n, const void *buf, uint32_t len)
{
	if (n != 2 || wire_n + len > (64U << 20)) {
		fprintf(stderr, "host_store: bad UART write n=%u len=%u\n", n, len);
		exit(2);
	}
	memcpy(wire + wire_n, buf, len);
	wire_n += len;
	return len;
}

static uint32_t s1_hw_uart_open(uint32_t n, uint32_t baud) { (void)n; (void)baud; return 1; }
static void s1_hw_gpio_set_dir(uint32_t pin, uint32_t out) { (void)pin; (void)out; }
static void s1_hw_gpio_pull(uint32_t pin, uint32_t x) { (void)pin; (void)x; }
static void s1_hw_gpio_write(uint32_t pin, uint32_t level) { (void)pin; (void)level; }

#include "platform.h"
#include "drivers.h"
#include "app.h"

const struct irq_patch upd_thunk_patch = { S1_THUNK_LIT, 0x00209E19U, 0x00805011U };

/* ---- platform fakes ------------------------------------------------------------------ */

static int pty;
static uint64_t t0_us;

static uint64_t mono_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000U + (uint64_t)ts.tv_nsec / 1000U;
}

uint64_t uptime_us(void) { return mono_us() - t0_us; }
uint32_t uptime_ms(void) { return (uint32_t)(uptime_us() / 1000U); }
void delay_us(uint32_t us) { (void)us; }
void delay_ms(uint32_t ms) { (void)ms; }
void wdt_feed(void) { }

/* the platform heap (mem_alloc): malloc with counters; refuses everything
 * after the boot when HOST_STORE_HEAP_REFUSE is set (the no room path) */
static uint32_t heap_blocks, heap_allocs, heap_refused, heap_refuse;

void *mem_alloc(uint32_t n)
{
	void *p;

	if (heap_refuse || !n) {
		heap_refused++;
		return 0;
	}
	p = malloc(n);
	if (p) {
		heap_blocks++;
		heap_allocs++;
	}
	return p;
}

void mem_free(void *p)
{
	if (!p)
		return;
	heap_blocks--;
	free(p);
}

void mem_stats(struct heap_stats *st)
{
	memset(st, 0, sizeof(*st));
}
void pinmux_release(uint32_t pin) { (void)pin; }

uint32_t crit_enter(void)
{
	uint32_t old = cpsr_i ? CPSR_I : 0;

	cpsr_i = 1;
	return old;
}

void crit_exit(uint32_t saved)
{
	cpsr_i = saved & CPSR_I ? 1 : 0;
}

static void put(const char *s)
{
	size_t n = strlen(s);
	int tries = 0;

	while (n && tries < 50) {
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

static void vlog(int stamp, const char *fmt, va_list ap)
{
	char b[400];
	int n = 0;
	uint32_t ms = uptime_ms();

	if (stamp)
		n = snprintf(b, sizeof(b), "[%5u.%03u] ", ms / 1000, ms % 1000);
	vsnprintf(b + n, sizeof(b) - (size_t)n - 1, fmt, ap);
	strcat(b, "\n");
	put(b);
}

void log_printf(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(1, fmt, ap);
	va_end(ap);
}

void log_bare(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(0, fmt, ap);
	va_end(ap);
}

/* timers: platform/swtimer.c on the host clock; events: a small ring */
static struct swt_set timers;
static ev_handler handlers[EV_TYPES];
static struct event ring[64];
static uint32_t ring_head, ring_tail;

int timer_start(uint32_t delay_us, uint32_t period_us, swt_cb cb, void *arg)
{
	return swt_start(&timers, uptime_us(), delay_us, period_us, cb, arg);
}

void timer_stop(int id) { swt_stop(&timers, id); }
void ev_register(uint16_t type, ev_handler fn) { if (type < EV_TYPES) handlers[type] = fn; }

int ev_post(uint16_t type, uint16_t aux, uint32_t arg)
{
	if (ring_head - ring_tail >= 64)
		return -1;
	ring[ring_head % 64].type = type;
	ring[ring_head % 64].aux = aux;
	ring[ring_head % 64].arg = arg;
	ring_head++;
	return 0;
}

/* ---- driver and clock fakes ------------------------------------------------------------- */

static uint32_t sim_bright = 6;

uint32_t rtc_read(struct caltime *t, uint32_t raw[3])
{
	memset(t, 0, sizeof(*t));
	raw[0] = raw[1] = raw[2] = 0;
	return 0;
}

uint32_t rtc_write(const struct caltime *t) { (void)t; return 0; }
void keys_learn(uint32_t seconds) { (void)seconds; }

void keys_get(struct keys_state *s)
{
	memset(s, 0, sizeof(*s));
	s->code = KEY_NONE;
}

void bat_get(struct bat_state *s)
{
	memset(s, 0, sizeof(*s));
	s->mv = 3987;
}

uint32_t clock_now(struct caltime *t)
{
	cal_from_seconds(847629296U + uptime_ms() / 1000, t);	/* 2026-11-10 12:34:56 */
	return 1;
}

void clock_set_time(const struct caltime *t, uint64_t at_us) { (void)t; (void)at_us; }
const char *clock_page_name(void) { return media_mode_name(media_mode()); }
uint32_t clock_bright_pct(void) { return sim_bright; }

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

/* audio (block 6): test/host_audio.c runs it */
uint32_t audio_busy(void) { return 0; }
void audio_set_volume(uint32_t vol) { (void)vol; }
void audio_set_loudness(uint32_t on) { (void)on; }

void audio_cmd(const struct cmd *c)
{
	(void)c;
}

/* Bluetooth stage 0 (diagcmd.c): test/host_cmd.c runs it */
void diag_cmd_status(void) { }
void diag_cmd_btdump(void) { }
/* Bluetooth stage 3 (app/sbcplay.c): test/host_a2dp.c runs it */
void sbc_cmd(const struct cmd *c)
{
	(void)c;
}

/* plan 11 (app/slot.c): test/host_store_units.c tests its parts */
void slot_cmd(uint32_t type)
{
	(void)type;
}
uint32_t slot_on_trial(void) { return 0; }	/* plan 24 review: no trial here (host_alarm.c tests it) */
char slot_brief(char *trial, uint32_t size)
{
	snprintf(trial, size, "none");
	return 'A';
}

/* plan 12 (app/alarm.c): test/host_alarm.c and host_cmd.c run it */
void alarm_cmd(const char *args)
{
	(void)args;
}
void alarm_settings_changed(void) { }	/* plan 21: settings LOAD */

/* plan 13: BRIGHT, HOUR12, COLOUR as clock.c does them */
void clock_set_bright(uint32_t level, const char *why)
{
	struct settings n = *settings_get();

	sim_bright = level;
	bright_set_level(&n, 1, 12 * 60, level);	/* the clock stub: always noon, the day level */
	settings_update(&n, why);
}

void clock_set_face(const struct settings *s, const char *why)
{
	settings_update(s, why);
}

void clock_settings_changed(void)
{
	const struct settings *s = settings_get();

	sim_bright = s->bright;
	if (s->mode != media_mode())
		media_set_mode(s->mode, "settings reset");
}

/* screen.c logs uint32_t with %lu (unsigned long on the target): its
 * lines are not needed here */
static void screen_log_quiet(const char *fmt, ...)
{
	(void)fmt;
}

#include "../platform/flash.c"
#define log_printf screen_log_quiet
#include "../drivers/screen.c"
#undef log_printf
#include "../app/commands.c"

/* ---- main loop --------------------------------------------------------------------------- */

static void save(const char *path, const void *b, size_t n)
{
	FILE *f = fopen(path, "wb");

	if (!f || fwrite(b, 1, n, f) != n || fclose(f)) {
		perror(path);
		exit(2);
	}
}

int main(int argc, char **argv)
{
	static const char end_line[] = "@@SIM END";
	struct cmd_line line;
	struct termios t;
	struct event e;
	struct media_stats ms;
	struct flash_stats fs;
	char *name, msg[200];
	uint32_t last_hb = 0, end_n = 0, now;
	uint8_t c;
	int slave;
	FILE *f;

	if (argc != 4) {
		fprintf(stderr, "usage: host_store <image in> <image out> <uart2 out>\n");
		return 2;
	}
	chip = malloc(FLASH_SIZE);
	wire = malloc(64U << 20);
	f = fopen(argv[1], "rb");
	if (!chip || !wire || !f || fread(chip, 1, FLASH_SIZE, f) != FLASH_SIZE) {
		perror(argv[1]);
		return 2;
	}
	fclose(f);
	t0_us = mono_us();
	memset(&line, 0, sizeof(line));
	pty = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (pty < 0 || grantpt(pty) || unlockpt(pty) || !(name = ptsname(pty))) {
		perror("host_store: pty");
		return 2;
	}
	slave = open(name, O_RDWR | O_NOCTTY);
	if (slave < 0 || tcgetattr(slave, &t)) {
		perror("host_store: pty slave");
		return 2;
	}
	cfmakeraw(&t);
	tcsetattr(slave, TCSANOW, &t);
	printf("PTY %s\n", name);
	fflush(stdout);
	swt_init(&timers);

	/* the boot order of main.c */
	flash_init();
	settings_boot();
	media_boot();
	settings_start();
	media_activate(1);		/* the main page, as clock.c after the boot page */
	heap_refuse = getenv("HOST_STORE_HEAP_REFUSE") != 0;

	for (;;) {
		struct pollfd p = { .fd = pty, .events = POLLIN };

		now = uptime_ms();
		if (now > 180000) {
			fprintf(stderr, "host_store: no @@SIM END in 180 s\n");
			return 3;
		}
		if (now - last_hb >= 1000) {
			last_hb = now;
			snprintf(msg, sizeof(msg), "[%5u.%03u] hb: sim up, cmds %u\n", now / 1000,
				 now % 1000, line.lines);
			put(msg);
		}
		swt_run(&timers, uptime_us());
		while (ring_tail != ring_head) {
			e = ring[ring_tail++ % 64];
			if (e.type < EV_TYPES && handlers[e.type])
				handlers[e.type](&e);
		}
		if (poll(&p, 1, 2) <= 0 || !(p.revents & POLLIN) || read(pty, &c, 1) != 1)
			continue;
		end_n = c == (uint8_t)end_line[end_n] ? end_n + 1 : c == '@';
		if (end_n == sizeof(end_line) - 1)
			break;
		if (cmd_line_feed(&line, c))
			cmd_handle(line.buf);
	}
	screen_flush();			/* slices still queued (screen.c sends from a timer) */
	save(argv[2], chip, FLASH_SIZE);
	save(argv[3], wire, wire_n);
	media_get_stats(&ms);
	flash_get_stats(&fs);
	printf("SIM s1_reads=%u s1_writes=%u s1_erases=%u bad_irq=%u bad_args=%u "
	       "irq_mask=%08x cpsr_i=%u frames_raw=%u frames_encoded=%u frames_bad=%u "
	       "refused=%u errors=%u wire=%zu seq=%u heap_blocks=%u heap_allocs=%u "
	       "heap_refused=%u\n", s1_reads, s1_writes, s1_erases,
	       s1_bad_irq, s1_bad_args, fake_irq_mask, cpsr_i, ms.frames_raw, ms.frames_encoded,
	       ms.frames_bad, fs.refused, fs.errors, wire_n, settings_store()->seq,
	       heap_blocks, heap_allocs, heap_refused);
	return 0;
}
