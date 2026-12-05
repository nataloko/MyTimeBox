/*
 * host_audio.c: the audio player on the host, for the end to end test of
 * tools/tbx.py and of the player's order and timing (test/check_audio.py).
 *
 *   host_audio <events.txt> <pcm.bin> [flash image]
 *
 * Runs the firmware's own code: drivers/audio.c (the player), audiologic.c,
 * audio_src.c, app/audiocmd.c (the commands and their replies),
 * platform/cmdline.c, swtimer.c, fmt.c; block 7: app/voice.c,
 * drivers/mp3src.c with the Helix decoder, app/assets.c (file table) and
 * platform/flash.c with stage 1 replaced by a simulated 16 MiB flash
 * loaded from the image (IRQs checked off in every stage 1 call; without
 * an image the flash is erased and there are no prompts: "@@PLAY err
 * novoice"). Behind the aud_hal_* functions
 * sits a model of the hardware:
 *   - the DAC: open / rate / close calls are logged with the register
 *     values the rate would program; a rate call while closed is an error
 *   - the L2 DMA transmit: a block started with aud_hal_dma_start is
 *     "busy" for 128 frames at the DAC rate of real time; at its end its
 *     512 bytes go to <pcm.bin> (record: u32 time in us, u32 rate, u32
 *     sequence, then the block) and, with line 0 enabled, the ISR entry
 *     audio_dma_done runs: from the loop and from every uptime read of
 *     the player outside a critical section (an IRQ can come at any
 *     time, but not with CPSR I set: crit_enter / crit_exit are
 *     modelled); a start while busy is refused
 *   - the amplifier pin: every change logged
 *   - "dma_run 1" at the first DMA start after a stop and "dma_stop" when
 *     the player stops the DMA (after the last block); a warm start must
 *     show neither
 * Every model event goes to <events.txt> as "<us> <what> <args>".
 * A pseudo terminal stands in for UART0 (path printed as "PTY <path>").
 * Commands handled: the audio ones, PLAY VOICE and MP3BENCH (block 7).
 * Lines "@@SIM ..." steer the model: "@@SIM BLOCK <ms>" keeps the main
 * loop from running (events, timers, commands) for that long while the
 * DMA and its ISR go on (underruns); "@@SIM NOIRQ <0|1>" makes line 0
 * never fire (the player must poll); "@@SIM RING|PAUSE|DISPLAYOFF <0|1>"
 * set what the sound effects (app/effects.c, plan 16 D7) see of the alarm and
 * the display; "@@SIM FXOFF <quiet>" runs effect_off and prints "FXOFF
 * quiet= ms= busy="; "@@SIM VRING <n>" plays VOICE entry n as an alarm ring
 * does (voice_ring, plan 16 D6: a tagged entry loops gapless; event "ring <n>
 * <result>"); "@@SIM END" prints the counters on stdout and exits 0.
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

/* ---- platform/flash.c with stage 1 replaced (block 7) ------------------------------- */

#define STAGE1_H
#define FLASH_HOST
#define S1_THUNK_LIT 0x008011C4U
#define R_IRQ_MASK   0x00401000U

static uint32_t fake_irq_mask = 0x00180000U, fake_thunk = 0x00805011U, fake_other;
static uint32_t cpsr_i, in_isr;
static uint8_t *chip;
static uint32_t s1_reads, s1_bad_irq;

static volatile uint32_t *fake_reg(uint32_t a)
{
	if (a == R_IRQ_MASK)
		return &fake_irq_mask;
	if (a == S1_THUNK_LIT)
		return &fake_thunk;
	return &fake_other;
}
#define REG32(a) (*fake_reg(a))

static uint32_t s1_hw_flash_read_pages(uint32_t page, void *buf, uint32_t n)
{
	if (!cpsr_i || fake_irq_mask != 0)
		s1_bad_irq++;
	s1_reads++;
	if (((uintptr_t)buf & 3) || page > 0xFFFF || page * 256U + n * 256U > 0x1000000U)
		return 0;
	memcpy(buf, chip + page * 256U, n * 256U);
	return 1;
}

static uint32_t s1_hw_flash_write_pages(uint32_t page, const void *buf, uint32_t n)
{
	(void)page;
	(void)buf;
	(void)n;
	return 0;
}

static uint32_t s1_hw_flash_erase_4k(uint32_t sector)
{
	(void)sector;
	return 0;
}

#include "platform.h"
#include "drivers.h"
#include "app.h"
#include "audio.h"

const struct irq_patch upd_thunk_patch = { S1_THUNK_LIT, 0x00209E19U, 0x00805011U };

static int pty;
static uint64_t t0_us;
static FILE *evf, *pcmf;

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

/* ---- platform fakes --------------------------------------------------------------- */

static void dma_step(void);

/* An "IRQ" may come at every time read outside a critical section. */
uint64_t uptime_us(void)
{
	if (!cpsr_i && !in_isr)
		dma_step();
	return mono_us() - t0_us;
}

uint32_t uptime_ms(void) { return (uint32_t)(uptime_us() / 1000U); }

uint32_t crit_enter(void)
{
	uint32_t s = cpsr_i;

	cpsr_i = 1;
	return s;
}

void crit_exit(uint32_t s)
{
	cpsr_i = s;
}
void *mem_alloc(uint32_t n) { return malloc(n); }
void mem_free(void *p) { free(p); }
void wdt_feed(void) { }

struct swt_set platform_timers;

int timer_start(uint32_t delay_us, uint32_t period_us, swt_cb cb, void *arg)
{
	return swt_start(&platform_timers, uptime_us(), delay_us, period_us, cb, arg);
}

void timer_stop(int id)
{
	swt_stop(&platform_timers, id);
}

static ev_handler handlers[EV_TYPES];
static struct event evs[64];
static uint32_t ev_head, ev_tail, ev_drops;

void ev_register(uint16_t type, ev_handler fn)
{
	if (type < EV_TYPES)
		handlers[type] = fn;
}

int ev_post(uint16_t type, uint16_t aux, uint32_t arg)
{
	if (ev_head - ev_tail >= 64) {
		ev_drops++;
		return -1;
	}
	evs[ev_head % 64] = (struct event){ type, aux, arg };
	ev_head++;
	return 0;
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

void log_bare(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(0, fmt, ap);
	va_end(ap);
}

/* flash.c and voice.c cast their arguments (block 7) */
void log_printf(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(1, fmt, ap);
	va_end(ap);
}

/* audio.c logs with %lu and uint32_t (unsigned long on the target): not
 * formatted here */
static void host_log_quiet(const char *fmt, ...)
{
	(void)fmt;
}

/* ---- driver and app fakes ------------------------------------------------------------ */

const uint8_t board_gpio[BOARD_GPIO_LEN] = { 0xFF, 0x24, 0xFF, 0x11, 0xFF, 0xFF, 0xFF, 0xFF,
					     0xFF, 0xFF };

uint32_t adc_aux_read(uint32_t *raw)
{
	*raw = 819;
	return 4798;			/* as the stock log's "vol:t" */
}

static struct settings cur;
static uint32_t settings_updates;
static struct as_table table;

const struct as_table *media_table(void)
{
	return &table;
}

const struct settings *settings_get(void)
{
	return &cur;
}

void settings_update(const struct settings *s, const char *why)
{
	(void)why;
	cur = *s;
	settings_updates++;
}

/* plan 16 D7: what app/effects.c asks the rest of the unit; "@@SIM RING|PAUSE|DISPLAYOFF <0|1>" */
static uint32_t fx_ring, fx_pause, fx_display_off;

uint32_t alarm_ringing(void) { return fx_ring; }
uint32_t alarm_paused(void) { return fx_pause; }
uint32_t clock_display_off(void) { return fx_display_off; }

/* ---- hardware model ---------------------------------------------------------------- */

static uint32_t dac_open, dac_rate, amp_level, line0_on, noirq, busy, done_flag, seq, dma_run;
static uint64_t busy_until;
static uint8_t fly[AUDIO_BLOCK_BYTES];
static uint32_t n_open, n_close, n_rate, n_starts, n_refused, n_done, n_isr, n_amp;
static uint32_t errors;

static void ev(const char *fmt, ...)
{
	va_list ap;

	fprintf(evf, "%llu ", (unsigned long long)(mono_us() - t0_us));
	va_start(ap, fmt);
	vfprintf(evf, fmt, ap);
	va_end(ap);
	fputc('\n', evf);
	fflush(evf);
}

uint32_t aud_hal_asic_hz(void)
{
	return aud_asic_hz(0x0802000FU);
}

int aud_hal_dac_open(void)
{
	if (dac_open)
		errors++;
	dac_open = 1;
	n_open++;
	ev("dac_open");
	return 0;
}

int aud_hal_dac_rate(const struct aud_sr *r)
{
	if (!dac_open || busy)
		errors++;
	dac_rate = r->rate;
	n_rate++;
	ev("dac_rate %u set_sr %u r28 %08x r2c_lo %04x idx %u src %u", r->rate, r->set_sr,
	   r->r28, r->r2c_lo, r->idx, r->src_div);
	return 0;
}

void aud_hal_dac_close(void)
{
	if (!dac_open || busy || amp_level)
		errors++;
	dac_open = 0;
	n_close++;
	ev("dac_close");
}

void aud_hal_amp(uint32_t pin, uint32_t on)
{
	if (on && (!dac_open || !busy))
		errors++;		/* never on without a running DMA */
	amp_level = on;
	n_amp++;
	ev("amp %u %u", pin, on);
}

void aud_hal_l2_info(uint32_t *slot, uint32_t *addr, uint32_t *size)
{
	*slot = dac_open ? 1 : 0x1F;
	*addr = dac_open ? 0x81F200 : 0;
	*size = dac_open ? 0x200 : 0;
}

uint32_t aud_hal_dma_start(const void *buf, uint32_t len)
{
	if (busy) {
		n_refused++;
		return 0;
	}
	if (!dac_open || !dac_rate || len != AUDIO_BLOCK_BYTES || ((uintptr_t)buf & 3))
		errors++;
	memcpy(fly, buf, AUDIO_BLOCK_BYTES);
	busy = 1;
	busy_until = mono_us() - t0_us + (uint64_t)AUDIO_BLOCK_FRAMES * 1000000U / (dac_rate ? dac_rate : 22050);
	n_starts++;
	if (!dma_run) {
		dma_run = 1;
		ev("dma_run 1");	/* first start after the DMA was stopped */
	}
	return 1;
}

uint32_t aud_hal_dma_busy(void)
{
	return busy;
}

uint32_t aud_hal_dma_poll(void)
{
	if (!done_flag)
		return 0;
	done_flag = 0;
	return 1;
}

int aud_hal_dma_wait_idle(uint32_t timeout_us)
{
	(void)timeout_us;
	done_flag = 0;
	if (dma_run && !busy) {
		dma_run = 0;
		ev("dma_stop");		/* the player stopped the DMA (ring drained or halted) */
	}
	return busy ? -1 : 0;
}

void aud_hal_irq(uint32_t on)
{
	if (on != line0_on)
		ev("irq %u", on);
	line0_on = on;
}

void aud_hal_stats(uint32_t *irqs, uint32_t *other, uint32_t *polled)
{
	*irqs = n_isr;
	*other = 0;
	*polled = 0;
}

void aud_hal_observe(const char *why)
{
	ev("observe %s", why);
}

/* the DMA engine: a block ends, its bytes are "played" */
static void dma_step(void)
{
	uint32_t t, r = dac_rate;
	uint64_t now = mono_us() - t0_us;

	if (!busy || now < busy_until || in_isr)
		return;
	t = (uint32_t)now;
	fwrite(&t, 4, 1, pcmf);
	fwrite(&r, 4, 1, pcmf);
	fwrite(&seq, 4, 1, pcmf);
	fwrite(fly, AUDIO_BLOCK_BYTES, 1, pcmf);
	fflush(pcmf);
	seq++;
	busy = 0;
	n_done++;
	if (line0_on && !noirq) {
		n_isr++;
		in_isr = 1;
		audio_dma_done();
		in_isr = 0;
	} else {
		done_flag = 1;
	}
}

#define log_printf host_log_quiet
#include "../drivers/audio.c"
#undef log_printf
#include "../platform/flash.c"

/* ---- main loop ---------------------------------------------------------------------- */

static void main_step(void)
{
	struct event e;

	swt_run(&platform_timers, uptime_us());
	while (ev_tail != ev_head) {
		e = evs[ev_tail % 64];
		ev_tail++;
		if (e.type < EV_TYPES && handlers[e.type])
			handlers[e.type](&e);
	}
}

static uint64_t block_until;

/* effect_off pumps the main loop while its sound plays (the ring is refilled from events) */
void platform_loop_once(void)
{
	dma_step();
	main_step();
	usleep(200);
}

static void sim_cmd(const char *s)
{
	if (!strncmp(s, "BLOCK ", 6)) {
		block_until = uptime_us() + (uint64_t)atoi(s + 6) * 1000U;
		ev("block %d", atoi(s + 6));
	} else if (!strncmp(s, "NOIRQ ", 6)) {
		noirq = (uint32_t)atoi(s + 6);
		ev("noirq %u", noirq);
	} else if (!strncmp(s, "RING ", 5)) {
		fx_ring = (uint32_t)atoi(s + 5);
	} else if (!strncmp(s, "PAUSE ", 6)) {
		fx_pause = (uint32_t)atoi(s + 6);
	} else if (!strncmp(s, "DISPLAYOFF ", 11)) {
		fx_display_off = (uint32_t)atoi(s + 11);
	} else if (!strncmp(s, "FXOFF ", 6)) {
		/* effect_off(quiet): how long it waits, and whether the sound is over */
		uint32_t q = (uint32_t)atoi(s + 6), t0 = uptime_ms();

		effect_off(q);
		printf("FXOFF quiet=%u ms=%u busy=%u\n", q, uptime_ms() - t0, audio_busy());
		fflush(stdout);
	} else if (!strncmp(s, "VRING ", 6)) {
		ev("ring %d %d", atoi(s + 6), voice_ring((uint32_t)atoi(s + 6)));
	} else if (!strcmp(s, "END")) {
		printf("SIM opens=%u closes=%u rates=%u starts=%u refused=%u done=%u isr=%u "
		       "amp_changes=%u errors=%u ev_drops=%u settings_updates=%u volume=%u "
		       "keyclick=%u dac=%u amp=%u s1_reads=%u s1_bad_irq=%u\n", n_open, n_close,
		       n_rate, n_starts, n_refused, n_done, n_isr, n_amp, errors, ev_drops,
		       settings_updates, cur.volume, cur.keyclick, dac_open, amp_level, s1_reads,
		       s1_bad_irq);
		exit(0);
	}
}

static void handle(const char *line)
{
	struct cmd c;

	cmd_parse(line, &c);
	if ((c.type >= CMD_TONE && c.type <= CMD_MP3BENCH) ||
	    (c.type == CMD_PLAY && !strcmp(c.arg, "VOICE")))
		audio_cmd(&c);
	else if (c.type == CMD_BADARGS)
		log_bare("@@ERR args %s", c.name);
	else
		log_bare("@@ERR unknown %s", c.name);
}

int main(int argc, char **argv)
{
	struct cmd_line line;
	struct termios t;
	char *name, msg[160];
	uint32_t last_hb = 0, now, rn = 0;
	char raw[CMD_LINE_MAX];
	uint8_t c;
	int slave;

	if (argc != 3 && argc != 4) {
		fprintf(stderr, "usage: host_audio <events.txt> <pcm.bin> [flash image]\n");
		return 2;
	}
	chip = malloc(FLASH_SIZE);
	if (!chip) {
		perror("host_audio: flash");
		return 2;
	}
	memset(chip, 0xFF, FLASH_SIZE);
	if (argc == 4) {
		FILE *f = fopen(argv[3], "rb");

		if (!f || fread(chip, 1, FLASH_SIZE, f) != FLASH_SIZE) {
			perror(argv[3]);
			return 2;
		}
		fclose(f);
	}
	evf = fopen(argv[1], "w");
	pcmf = fopen(argv[2], "wb");
	if (!evf || !pcmf) {
		perror("host_audio: output");
		return 2;
	}
	t0_us = mono_us();
	memset(&line, 0, sizeof(line));
	swt_init(&platform_timers);
	settings_default(&cur);
	pty = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (pty < 0 || grantpt(pty) || unlockpt(pty) || !(name = ptsname(pty))) {
		perror("host_audio: pty");
		return 2;
	}
	slave = open(name, O_RDWR | O_NOCTTY);
	if (slave < 0 || tcgetattr(slave, &t)) {
		perror("host_audio: pty slave");
		return 2;
	}
	cfmakeraw(&t);
	tcsetattr(slave, TCSANOW, &t);
	audio_boot();
	audio_set_volume(cur.volume);
	if (as_table_parse(chip + AS_TABLE_ADDR, &table))
		table.n = 0;
	voice_boot();
	printf("PTY %s\n", name);
	fflush(stdout);

	for (;;) {
		struct pollfd p = { .fd = pty, .events = POLLIN };

		dma_step();
		now = uptime_ms();
		if (now > 180000) {
			fprintf(stderr, "host_audio: no @@SIM END in 180 s\n");
			return 3;
		}
		if (uptime_us() < block_until) {
			usleep(200);
			continue;
		}
		main_step();
		if (now - last_hb >= 1000) {
			last_hb = now;
			snprintf(msg, sizeof(msg), "[%5u.%03u] hb: sim up, cmds %u\n", now / 1000,
				 now % 1000, line.lines);
			put(msg);
		}
		if (poll(&p, 1, 1) <= 0 || !(p.revents & POLLIN) || read(pty, &c, 1) != 1)
			continue;
		/* "@@SIM ..." lines are dropped by cmdline.c (not "@@TBX "): own buffer */
		if (c == '\n') {
			raw[rn] = 0;
			if (!strncmp(raw, "@@SIM ", 6))
				sim_cmd(raw + 6);
			rn = 0;
		} else if (c != '\r' && rn + 1 < sizeof(raw)) {
			raw[rn++] = (char)c;
		}
		if (!cmd_line_feed(&line, c))
			continue;
		ev("cmd %s", line.buf);
		handle(line.buf);
	}
}
