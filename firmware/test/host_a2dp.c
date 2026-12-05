/*
 * host_a2dp.c: Bluetooth stage 3 end to end on the host, on virtual time
 * (test/check_a2dp_sim.py drives it with tools/tbx.py).
 *
 *   host_a2dp <events.txt>
 *
 * Runs the firmware's own code: drivers/audio.c (the player), audiologic.c,
 * audio_src.c, drivers/a2dp.c (the sink), sbcdec.c with the Bluedroid
 * decoder, app/sbcplay.c (the fake media channel, SBCBENCH, SBCPLAY,
 * SCREENSLICE, LOOPGAP), drivers/screen.c (the sliced display send),
 * platform/loopgap.c, cmdline.c, swtimer.c, heap.c, and the canned clips
 * (app/sbcclips.S assembled for the host). Time is virtual, so ten minutes
 * of stream take a few seconds; it advances only through what costs time
 * on the unit, modelled here:
 *   - the main loop: like platform_loop_once, one pass runs the due
 *     software timers (noticed at the next 1 ms tick) or one event or one
 *     command line; an idle loop sleeps until the next tick, DMA
 *     completion or timer; every pass that did work is timed into
 *     loop_gap (as the firmware does)
 *   - the L2 DMA: a block of 128 frames lasts 128 / rate; at its end the
 *     ISR (audio_dma_done) runs at that exact time, also in the middle of
 *     a long pass (an IRQ); the played samples are checked for steps
 *   - UART2 (screen.c): hw_uart_write waits until the UART is idle before
 *     each chunk of 128 bytes and returns once the last one is started, at
 *     43.4 us per byte; the wire stream is parsed as the GD32 does and
 *     every packet must start 15 ms or more after the previous one ended
 *   - UART0 (log lines and replies, also on the pseudo terminal): the same
 *     chunk rule at 86.8 us per byte; lines of audio.c and screen.c are
 *     costed by the length of their format string
 *   - the SBC decode: SIM_DECODE_US per frame (the unit's figure comes from
 *     SBCBENCH; the default is a pessimistic 1000 us at 120 MHz); a read
 *     of the uptime 1 us
 *   - a display producer like the animation player: a frame of
 *     SIM_DISPLAY_COLOURS colours (255: 1028 bytes, a 1064 byte packet,
 *     about 67 ms of wire and gap) every SIM_DISPLAY_MS, waiting for queue
 *     room as media.c does
 * Lines "@@SIM ..." steer it: "@@SIM DECODE <us>", "@@SIM DISPLAY <ms>
 * <colours>" (0 ms: off), "@@SIM END" (prints the counters on stdout and
 * exits). A pseudo terminal stands in for UART0 ("PTY <path>" on stdout).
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

/* ---- stage 1 and registers for screen.c ----------------------------------------------- */

#define STAGE1_H
static uint32_t fake_reg_v;
#define REG32(a)      (*(volatile uint32_t *)((void)(a), &fake_reg_v))
#define R_PINMUX1     0
#define R_UART2_CFG   0
#define R_GPIO_OUT    0

static uint32_t s1_hw_uart_write(uint32_t n, const void *buf, uint32_t len);
static uint32_t s1_hw_uart_open(uint32_t n, uint32_t baud) { (void)n; (void)baud; return 1; }
static void s1_hw_gpio_set_dir(uint32_t pin, uint32_t out) { (void)pin; (void)out; }
static void s1_hw_gpio_pull(uint32_t pin, uint32_t x) { (void)pin; (void)x; }
static void s1_hw_gpio_write(uint32_t pin, uint32_t level) { (void)pin; (void)level; }

#include "platform.h"
#include "drivers.h"
#include "app.h"
#include "audio.h"
#include "a2dp.h"
#include "sbcdec.h"

#define UART2_PS_PER_BYTE 43403U	/* 10 bits at 230400 baud */
#define UART0_PS_PER_BYTE 86806U	/* 10 bits at 115200 baud */
#define L2_CHUNK          128U

static uint64_t vt;			/* virtual uptime, us */
static uint32_t cpsr_i, in_isr;
static int pty;
static FILE *evf;
static uint32_t decode_us = 1000, disp_ms = 100, disp_colours = 255;

static void ev(const char *fmt, ...)
{
	va_list ap;

	fprintf(evf, "%llu ", (unsigned long long)vt);
	va_start(ap, fmt);
	vfprintf(evf, fmt, ap);
	va_end(ap);
	fputc('\n', evf);
}

/* ---- the DMA and the passage of time ----------------------------------------------------- */

static uint32_t dac_open, dac_rate, amp_level, line0_on, busy, n_done, model_errors;
static uint64_t busy_until, run_t0, run_frames;	/* back to back blocks: exact times */
static uint8_t fly[AUDIO_BLOCK_BYTES];
static int16_t last_l, last_r;
static uint32_t max_step, max_step_at_s, blocks_played, have_last;

static void dma_complete(void)
{
	const int16_t *p = (const int16_t *)(const void *)fly;
	uint32_t i, d;

	for (i = 0; i < AUDIO_BLOCK_FRAMES; i++) {
		if (have_last) {
			d = (uint32_t)abs(p[2 * i] - last_l);
			if ((uint32_t)abs(p[2 * i + 1] - last_r) > d)
				d = (uint32_t)abs(p[2 * i + 1] - last_r);
			if (d > max_step) {
				max_step = d;
				max_step_at_s = (uint32_t)(vt / 1000000U);
			}
		}
		last_l = p[2 * i];
		last_r = p[2 * i + 1];
		have_last = 1;
	}
	blocks_played++;
	busy = 0;
	n_done++;
	if (line0_on) {
		in_isr = 1;
		audio_dma_done();
		in_isr = 0;
	}
}

/* Let us of virtual time pass; the DMA completions in it run as IRQs. */
static void spend(uint64_t us)
{
	uint64_t end = vt + us;

	while (busy && busy_until <= end && !cpsr_i && !in_isr) {
		vt = busy_until;
		dma_complete();
	}
	vt = end;
}

static void advance_to(uint64_t t)
{
	if (t > vt)
		spend(t - vt);
}

/* ---- platform fakes ------------------------------------------------------------------------ */

static struct heap heap;
static uint8_t heap_mem[65536] __attribute__((aligned(8)));
struct swt_set platform_timers;

/* a timer read costs 1 us outside the ISR (timer A and the 64 bit sum on
 * the unit); it also lets the firmware's busy waits on the uptime end
 * (audio.c halt) */
uint64_t uptime_us(void)
{
	if (!in_isr)
		spend(1);
	return vt;
}

uint32_t uptime_ms(void) { return (uint32_t)(uptime_us() / 1000U); }
void delay_us(uint32_t us) { spend(us); }
void delay_ms(uint32_t ms) { spend((uint64_t)ms * 1000U); }
void wdt_feed(void) { }
void pinmux_release(uint32_t pin) { (void)pin; }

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

void *mem_alloc(uint32_t n) { return heap_alloc(&heap, n); }
void mem_free(void *p) { heap_free(&heap, p); }

int timer_start(uint32_t delay, uint32_t period, swt_cb cb, void *arg)
{
	return swt_start(&platform_timers, vt, delay, period, cb, arg);
}

void timer_stop(int id) { swt_stop(&platform_timers, id); }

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

const uint8_t board_gpio[BOARD_GPIO_LEN] = { 0xFF, 0x24, 0xFF, 0x11, 0xFF, 0xFF, 0xFF, 0xFF,
					     0xFF, 0xFF };

uint32_t adc_aux_read(uint32_t *raw)
{
	*raw = 819;
	return 4798;
}

/* ---- UART0: log lines, replies -------------------------------------------------------------- */

static uint64_t tx0_free_ps;		/* picoseconds of virtual time: chunk ends */
static uint32_t log_lines;

/* hw_uart_write's timing: each chunk waits for the previous one to leave */
static void uart_time(uint64_t *free_ps, uint32_t len, uint32_t ps_per_byte)
{
	uint32_t n;

	while (len) {
		n = len < L2_CHUNK ? len : L2_CHUNK;
		if (vt * 1000000U < *free_ps)
			advance_to((*free_ps + 999999U) / 1000000U);
		*free_ps = vt * 1000000U + (uint64_t)n * ps_per_byte;
		len -= n;
	}
}

static void pty_put(const char *s)
{
	size_t n = strlen(s);
	int tries = 0;

	while (n && tries < 200) {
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

	if (stamp)
		n = snprintf(b, sizeof(b), "[%5u.%03u] ", (unsigned)(vt / 1000000U),
			     (unsigned)(vt / 1000U % 1000U));
	vsnprintf(b + n, sizeof(b) - (size_t)n - 1, fmt, ap);
	strcat(b, "\n");
	uart_time(&tx0_free_ps, (uint32_t)strlen(b), UART0_PS_PER_BYTE);
	log_lines++;
	pty_put(b);
}

void log_bare(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(0, fmt, ap);
	va_end(ap);
}

void log_printf(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(1, fmt, ap);
	va_end(ap);
}

/* audio.c and screen.c format uint32_t with %lu (unsigned long on the
 * target): not formatted here, the time is costed by the format's length */
static void quiet_log(const char *fmt, ...)
{
	uart_time(&tx0_free_ps, (uint32_t)strlen(fmt) + 12U, UART0_PS_PER_BYTE);
	log_lines++;
}

/* ---- UART2: the screen link and a GD32 parser ------------------------------------------------- */

static uint64_t tx2_free_ps, pkt_end_ps;
static uint32_t u2_writes, u2_waits, u2_max_write, u2_bytes, pkt_left, pkt_ok, pkt_bad;
static uint32_t gap_short;
static uint8_t pk[1200];
static uint32_t pk_n;

static uint32_t s1_hw_uart_write(uint32_t n, const void *buf, uint32_t len)
{
	const uint8_t *b = buf;
	uint32_t i, plen;

	if (n != 2 || !len) {
		model_errors++;
		return 0;
	}
	if (vt * 1000000U < tx2_free_ps)
		u2_waits++;			/* the UART was still busy: the call waits */
	if (!pkt_left) {
		if (b[0] != 0xAA || len < 4) {
			pkt_bad++;
			return len;
		}
		if (pkt_end_ps && vt * 1000000U < pkt_end_ps + 15000000000ULL)
			gap_short++;
		plen = (uint32_t)b[1] | (uint32_t)b[2] << 8;
		pkt_left = 4 + plen + 1 + (b[3] == 0 ? 31 : 32);
		pk_n = 0;
	}
	if (len > pkt_left) {
		pkt_bad++;
		pkt_left = len;
	}
	uart_time(&tx2_free_ps, len, UART2_PS_PER_BYTE);
	for (i = 0; i < len; i++)
		if (pk_n < sizeof(pk))
			pk[pk_n++] = b[i];
	pkt_left -= len;
	u2_writes++;
	u2_bytes += len;
	if (len > u2_max_write)
		u2_max_write = len;
	if (!pkt_left) {
		pkt_end_ps = tx2_free_ps;
		plen = (uint32_t)pk[1] | (uint32_t)pk[2] << 8;
		if (pk[0] == 0xAA && pk[4 + plen] == 0xBB && pk_n == 4 + plen + 1 +
		    (pk[3] == 0 ? 31U : 32U))
			pkt_ok++;
		else
			pkt_bad++;
	}
	return len;
}

/* ---- the audio hardware model ------------------------------------------------------------------ */

uint32_t aud_hal_asic_hz(void) { return aud_asic_hz(0x0802000FU); }

int aud_hal_dac_open(void)
{
	if (dac_open)
		model_errors++;
	dac_open = 1;
	ev("dac_open");
	return 0;
}

int aud_hal_dac_rate(const struct aud_sr *r)
{
	if (!dac_open || busy)
		model_errors++;
	dac_rate = r->rate;
	ev("dac_rate %u", r->rate);
	return 0;
}

void aud_hal_dac_close(void)
{
	if (!dac_open || busy || amp_level)
		model_errors++;
	dac_open = 0;
	ev("dac_close");
}

void aud_hal_amp(uint32_t pin, uint32_t on)
{
	if (on && (!dac_open || !busy))
		model_errors++;
	amp_level = on;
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
	if (busy)
		return 0;
	if (!dac_open || !dac_rate || len != AUDIO_BLOCK_BYTES)
		model_errors++;
	memcpy(fly, buf, AUDIO_BLOCK_BYTES);
	busy = 1;
	/* a block started as the last one ended continues the run: block ends
	 * at exact sample times (a whole microsecond per block would make the
	 * DAC 170 ppm fast at 44.1 kHz) */
	if (!in_isr || vt != busy_until) {	/* not chained from the completion */
		run_t0 = vt;
		run_frames = 0;
	}
	run_frames += AUDIO_BLOCK_FRAMES;
	busy_until = run_t0 + run_frames * 1000000U / (dac_rate ? dac_rate : 22050);
	return 1;
}

uint32_t aud_hal_dma_busy(void) { return busy; }
uint32_t aud_hal_dma_poll(void) { return 0; }
int aud_hal_dma_wait_idle(uint32_t timeout_us) { (void)timeout_us; return busy ? -1 : 0; }

void aud_hal_irq(uint32_t on)
{
	line0_on = on;
}

void aud_hal_stats(uint32_t *irqs, uint32_t *other, uint32_t *polled)
{
	*irqs = n_done;
	*other = 0;
	*polled = 0;
}

void aud_hal_observe(const char *why) { (void)why; }

#define log_printf quiet_log
#include "../drivers/audio.c"
#include "../drivers/screen.c"
#undef log_printf

/* ---- the SBC decode costs SIM_DECODE_US ------------------------------------------------------- */

static uint32_t decodes;

static enum sbc_err sim_sbc_decode(struct sbc_dec *d, const uint8_t *f, uint32_t n,
				   int16_t *pcm, uint32_t *frames)
{
	decodes++;
	spend(decode_us);
	return sbc_decode(d, f, n, pcm, frames);
}

#define sbc_decode sim_sbc_decode
#include "../drivers/a2dp.c"
#include "../app/sbcplay.c"
#undef sbc_decode

/* ---- display producer (as media.c's animation player) ------------------------------------------ */

static int disp_id;
static uint32_t disp_frames, disp_retries;

static void disp_tick(int id, void *arg)
{
	static uint8_t pal[255][3];
	uint8_t pix[256];
	uint32_t i;

	(void)id;
	(void)arg;
	disp_id = 0;
	if (!disp_ms)
		return;
	if (screen_tx_room() < SCREEN_PKT_MAX) {
		disp_retries++;
		disp_id = timer_start(5000, 0, disp_tick, 0) + 1;
		return;
	}
	for (i = 0; i < 255; i++) {
		pal[i][0] = (uint8_t)(i + disp_frames);
		pal[i][1] = (uint8_t)(i * 3);
		pal[i][2] = (uint8_t)(255 - i);
	}
	for (i = 0; i < 256; i++)
		pix[i] = (uint8_t)((i + disp_frames) % disp_colours);
	screen_send_frame(pix, (const uint8_t (*)[3])pal, disp_colours);
	disp_frames++;
	disp_id = timer_start(disp_ms * 1000U, 0, disp_tick, 0) + 1;
}

static void display(uint32_t ms, uint32_t colours)
{
	disp_ms = ms;
	disp_colours = colours < 2 ? 2 : colours > 255 ? 255 : colours;
	if (disp_id)
		timer_stop(disp_id - 1);
	disp_id = ms ? timer_start(0, 0, disp_tick, 0) + 1 : 0;
	ev("display %u ms %u colours", ms, disp_colours);
}

/* ---- main loop ---------------------------------------------------------------------------------- */

static void handle(const char *line)
{
	struct cmd c;

	cmd_parse(line, &c);
	ev("cmd %s", line);
	if (c.type >= CMD_SBCBENCH && c.type <= CMD_LOOPGAP_RESET)
		sbc_cmd(&c);
	else if (c.type == CMD_BADARGS)
		log_bare("@@ERR args %s", c.name);
	else
		log_bare("@@ERR unknown %s", c.name);
}

static void sim_cmd(const char *s)
{
	if (!strncmp(s, "DECODE ", 7)) {
		decode_us = (uint32_t)atoi(s + 7);
		ev("decode %u us", decode_us);
	} else if (!strncmp(s, "DISPLAY ", 8)) {
		const char *p = strchr(s + 8, ' ');

		display((uint32_t)atoi(s + 8), p ? (uint32_t)atoi(p + 1) : 255);
	} else if (!strcmp(s, "END")) {
		struct audio_status st;

		audio_get_status(&st);
		printf("SIM vt_s=%llu blocks=%u max_step=%u max_step_at_s=%u errors=%u ev_drops=%u "
		       "u2_writes=%u u2_waits=%u u2_max_write=%u u2_bytes=%u packets_ok=%u "
		       "packets_bad=%u gap_short=%u disp_frames=%u disp_retries=%u decodes=%u "
		       "log_lines=%u dac=%u amp=%u heap_used=%u\n",
		       (unsigned long long)(vt / 1000000U), blocks_played, max_step, max_step_at_s,
		       model_errors, ev_drops, u2_writes, u2_waits, u2_max_write, u2_bytes, pkt_ok,
		       pkt_bad, gap_short, disp_frames, disp_retries, decodes, log_lines, dac_open,
		       amp_level, heap.used);
		exit(0);
	}
}

static uint64_t mono_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000U + (uint64_t)ts.tv_nsec / 1000U;
}

int main(int argc, char **argv)
{
	struct cmd_line line;
	struct termios t;
	struct event e;
	char *name, raw[CMD_LINE_MAX];
	uint32_t rn = 0, did;
	uint64_t pass0, next, real0 = mono_us(), last_poll = 0;
	uint8_t c;
	int slave;

	if (argc != 2) {
		fprintf(stderr, "usage: host_a2dp <events.txt>\n");
		return 2;
	}
	evf = fopen(argv[1], "w");
	if (!evf)
		return 2;
	heap_init(&heap, heap_mem, sizeof(heap_mem));
	swt_init(&platform_timers);
	memset(&line, 0, sizeof(line));
	pty = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (pty < 0 || grantpt(pty) || unlockpt(pty) || !(name = ptsname(pty))) {
		perror("host_a2dp: pty");
		return 2;
	}
	slave = open(name, O_RDWR | O_NOCTTY);
	if (slave < 0 || tcgetattr(slave, &t)) {
		perror("host_a2dp: pty slave");
		return 2;
	}
	cfmakeraw(&t);
	tcsetattr(slave, TCSANOW, &t);
	audio_boot();
	audio_set_volume(100);
	display(disp_ms, disp_colours);
	printf("PTY %s\n", name);
	fflush(stdout);

	for (;;) {
		if (mono_us() - real0 > 300000000U) {
			fprintf(stderr, "host_a2dp: no @@SIM END in 300 s\n");
			return 3;
		}
		/* the pseudo terminal: every pass while idle, else every 2 ms of
		 * virtual time (UART0 RX is polled once per pass on the unit) */
		did = 0;
		pass0 = vt;
		if (!sbcplay_busy() || vt - last_poll >= 2000) {
			last_poll = vt;
			while (read(pty, &c, 1) == 1) {
				if (c == '\n') {
					raw[rn] = 0;
					if (!strncmp(raw, "@@SIM ", 6))
						sim_cmd(raw + 6);
					rn = 0;
				} else if (c != '\r' && rn + 1 < sizeof(raw)) {
					raw[rn++] = (char)c;
				}
				if (cmd_line_feed(&line, c)) {
					handle(line.buf);
					did = 1;
					break;
				}
			}
		}
		if (!did && swt_next_due(&platform_timers) <= vt) {
			swt_run(&platform_timers, vt);
			did = 1;
		} else if (!did && ev_tail != ev_head) {
			e = evs[ev_tail % 64];
			ev_tail++;
			if (e.type < EV_TYPES && handlers[e.type])
				handlers[e.type](&e);
			did = 1;
		}
		if (did) {
			loop_gap_note((uint32_t)(vt - pass0));
			continue;
		}
		/* idle: WFI until the next IRQ: a DMA completion, or the tick
		 * that notices a due timer (1 ms ticks) */
		next = (vt / 1000U + 1U) * 1000U;
		if (busy && busy_until < next)
			next = busy_until;
		advance_to(next);
		if (!sbcplay_busy())
			usleep(next % 1000U ? 0 : 1000);	/* commands come in real time */
	}
}
