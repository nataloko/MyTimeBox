/*
 * host_screen.c: runs drivers/screen.c and app/display.c on the build host
 * with stage 1 replaced by stubs. Writes every byte the firmware would send
 * on UART2 to argv[1] and the list of rendered frames ("seconds quarter
 * ok" per line) to argv[2]. firmware/test/check_wire.py then parses the
 * stream the way the stock GD32 firmware does and compares each frame with
 * its own rendering of the same picture.
 *
 * It also checks the power off path here (those bytes are not written to
 * argv[1]): screen_cmd refuses type 5; screen_power_down sends an all
 * black frame and then exactly the vendor's command 5 bytes (AA 01 00 05
 * 00 BB and zeros, 0x26 bytes, disp_screen_cmd5 0x229A8E);
 * screen_supply_off drives GPIO13 low.
 *
 * Sending (Bluetooth stage 3): the first half of the frames goes out
 * sliced (the default): a send returns at once, a fake software timer
 * writes the slices; the second half with screen_set_sliced(0), one
 * blocking write per packet as before. For both, every UART2 write is
 * checked: none starts before the previous one is on the wire (43.4 us
 * per byte), sliced writes are at most SCREEN_CHUNK bytes and never span
 * two packets, and every packet starts at least 15 ms after the end of
 * the one before (the GD32's idle rule). The byte stream is the same in
 * both modes, so check_wire.py checks all frames alike.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* replace stage1.h */
#define STAGE1_H
static uint32_t fake_reg;
#define REG32(a)      (*(volatile uint32_t *)((void)(a), &fake_reg))
#define R_PINMUX1     0
#define R_UART2_CFG   0
#define R_GPIO_OUT    0

static uint8_t wire[1 << 20];
static size_t wire_n;
static uint64_t fake_us;

/* the UART2 writes: wire time, slice size, packet boundaries, idle gap */
static uint64_t write_end_us, pkt_end_us;
static uint32_t pkt_left, writes, max_write, slice_limit;

static uint32_t s1_hw_uart_write(uint32_t n, const void *buf, uint32_t len)
{
	const uint8_t *b = buf;
	uint32_t i, plen;

	if (n != 2 || wire_n + len > sizeof(wire) || !len) {
		fprintf(stderr, "bad uart write n=%u len=%u\n", n, len);
		exit(1);
	}
	if (fake_us < write_end_us) {
		fprintf(stderr, "write %u at %llu us: the previous one is on the wire until %llu\n",
			writes, (unsigned long long)fake_us, (unsigned long long)write_end_us);
		exit(1);
	}
	if (!pkt_left) {			/* a packet starts: AA, length, type */
		if (b[0] != 0xAA || len < 4 || (pkt_end_us && fake_us < pkt_end_us + 15000)) {
			fprintf(stderr, "write %u: packet start %02x at %llu us, previous packet "
				"ended %llu us\n", writes, b[0], (unsigned long long)fake_us,
				(unsigned long long)pkt_end_us);
			exit(1);
		}
		plen = (uint32_t)b[1] | (uint32_t)b[2] << 8;
		pkt_left = 4 + plen + 1 + (b[3] == 0 ? 31 : 32);
	}
	if (len > pkt_left || (slice_limit && len > slice_limit)) {
		fprintf(stderr, "write %u: %u bytes, packet has %u left, slice limit %u\n", writes,
			len, pkt_left, slice_limit);
		exit(1);
	}
	pkt_left -= len;
	write_end_us = fake_us + (uint64_t)len * 434 / 10;
	if (!pkt_left)
		pkt_end_us = write_end_us;
	writes++;
	if (len > max_write)
		max_write = len;
	for (i = 0; i < len; i++)
		wire[wire_n++] = b[i];
	return len;
}

static uint32_t s1_hw_uart_open(uint32_t n, uint32_t baud)
{
	printf("uart_open(%u, %u)\n", n, baud);
	return 1;
}

static void s1_hw_gpio_set_dir(uint32_t pin, uint32_t out)
{
	printf("gpio_set_dir(%u, %u)\n", pin, out);
}

static void s1_hw_gpio_pull(uint32_t pin, uint32_t x)
{
	printf("gpio_pull(%u, %u)\n", pin, x);
}

static uint32_t gpio13_level = 2;

static void s1_hw_gpio_write(uint32_t pin, uint32_t level)
{
	printf("gpio_write(%u, %u)\n", pin, level);
	if (pin == 13)
		gpio13_level = level;
}

#include "platform.h"
#include "drivers.h"
#include "app.h"

/* The target log uses %lu for uint32_t (unsigned long there), which does
 * not match the host's types; the lines are not needed here, only the
 * arguments are evaluated. */
static void host_log(const char *fmt, ...)
{
	(void)fmt;
}
#define log_printf host_log

uint64_t uptime_us(void) { return fake_us; }
void delay_us(uint32_t us) { fake_us += us; }
void delay_ms(uint32_t ms) { fake_us += ms * 1000ULL; }
void pinmux_release(uint32_t pin) { printf("pinmux_release(%u)\n", pin); }

/* one software timer is all screen.c uses */
static swt_cb timer_cb;
static uint64_t timer_due;

int timer_start(uint32_t delay_us, uint32_t period_us, swt_cb cb, void *arg)
{
	(void)arg;
	if (timer_cb || period_us) {
		fprintf(stderr, "screen.c started a second or a periodic timer\n");
		exit(1);
	}
	timer_cb = cb;
	timer_due = fake_us + delay_us;
	return 0;
}

void timer_stop(int id)
{
	(void)id;
	timer_cb = 0;
}

/* run the timer until the queue is empty: what the main loop does */
static void drain(void)
{
	swt_cb cb;

	while (timer_cb) {
		if (fake_us < timer_due)
			fake_us = timer_due;
		cb = timer_cb;
		timer_cb = 0;
		cb(0, 0);
	}
	if (screen_tx_busy()) {
		fprintf(stderr, "%u bytes queued, no timer\n", screen_tx_busy());
		exit(1);
	}
}

#include "../drivers/screen.c"
#include "../app/display.c"

/* uptime seconds, quarter, self tests ok, build number (-1: none) */
static const int32_t cases[][4] = {
	{ 0, 0, 1, 273 }, { 1, 1, 1, 0 }, { 9, 2, 1, -1 }, { 10, 3, 1, 7 }, { 1234, 0, 1, 42 },
	{ 5678, 1, 0, 1000 }, { 9999, 2, 0, 9999 }, { 10000, 3, 1, 12345 }, { 12345, 0, 1, 8 },
	{ 4021, 1, 1, 610 }, { 860, 2, 0, -1 }, { 7, 3, 1, 99 },
};

/* power off path; the stream written to argv[1] stays as before */
static int power_down_check(void)
{
	static const uint8_t cmd5[6] = { 0xAA, 0x01, 0x00, 0x05, 0x00, 0xBB };
	size_t n0 = wire_n, i, flen = 7 + 3 * 4 + 64;
	uint64_t t0;

	screen_cmd(5, 0);
	if (wire_n != n0) {
		fprintf(stderr, "screen_cmd(5) was sent\n");
		return 1;
	}
	t0 = fake_us;
	screen_power_down(50);
	/* black frame packet: AA len 00 frame BB + 31 zeros, then command 5 */
	if (wire_n - n0 != 4 + flen + 1 + 31 + 0x26 || wire[n0] != 0xAA ||
	    wire[n0 + 3] != 0 || wire[n0 + 4 + flen] != 0xBB) {
		fprintf(stderr, "power down: %zu bytes, not a frame and command 5\n",
			wire_n - n0);
		return 1;
	}
	for (i = 0; i < 12; i++)
		if (wire[n0 + 4 + 7 + i]) {
			fprintf(stderr, "power down frame: palette not black\n");
			return 1;
		}
	for (i = 0; i < 64; i++)
		if (wire[n0 + 4 + 7 + 12 + i]) {
			fprintf(stderr, "power down frame: a pixel is not index 0\n");
			return 1;
		}
	n0 += 4 + flen + 1 + 31;
	if (memcmp(wire + n0, cmd5, 6))
		return 1;
	for (i = 6; i < 0x26; i++)
		if (wire[n0 + i])
			return 1;
	if (fake_us - t0 < 100000) {
		fprintf(stderr, "power down took only %llu us\n",
			(unsigned long long)(fake_us - t0));
		return 1;
	}
	screen_supply_off();
	if (gpio13_level != 0)
		return 1;
	wire_n -= 4 + flen + 1 + 31 + 0x26;
	printf("power down: black frame, command 5 = vendor bytes, GPIO13 low\n");
	return 0;
}

int main(int argc, char **argv)
{
	uint8_t pix[256];
	FILE *f, *g;
	uint32_t i, len;
	uint64_t t0;

	if (argc != 3)
		return 2;
	g = fopen(argv[2], "w");
	if (!g)
		return 1;
	screen_power_on();
	t0 = fake_us;
	screen_wait_ready();
	if (fake_us - t0 < 1000000) {
		fprintf(stderr, "screen_wait_ready waited %llu us\n",
			(unsigned long long)(fake_us - t0));
		return 1;
	}
	screen_cmd(1, 40);
	screen_cmd(4, 0);
	screen_cmd(2, 1);
	drain();
	slice_limit = SCREEN_CHUNK;
	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		if (i == sizeof(cases) / sizeof(cases[0]) / 2) {
			screen_set_sliced(0);
			slice_limit = 0;
			printf("sliced: %u writes, the longest %u bytes\n", writes, max_write);
		}
		t0 = fake_us;
		display_render(pix, (uint32_t)cases[i][0], (uint32_t)cases[i][1], (uint32_t)cases[i][2],
			       cases[i][3]);
		len = screen_send_frame(pix, display_palette, DISPLAY_COLOURS);
		if (screen_sliced()) {
			/* returns at once; the timer sends it */
			if (fake_us != t0) {
				fprintf(stderr, "frame %u: the sliced send blocked %llu us\n", i,
					(unsigned long long)(fake_us - t0));
				return 1;
			}
			drain();
		} else if (fake_us - t0 < (4 + len + 1 + 31) * 43 + 15000) {
			/* blocking: wire time of the padded packet plus the 15 ms idle rule */
			fprintf(stderr, "frame %u: only %llu us of wire time and gap\n",
				i, (unsigned long long)(fake_us - t0));
			return 1;
		}
		fprintf(g, "%d %d %d %d\n", (int)cases[i][0], (int)cases[i][1], (int)cases[i][2],
			(int)cases[i][3]);
	}
	if (screen_frames() != sizeof(cases) / sizeof(cases[0]))
		return 1;
	printf("all: %u writes, the longest %u bytes, every write after the previous one's "
	       "wire time, every packet 15 ms after the last\n", writes, max_write);
	if (power_down_check())
		return 1;
	f = fopen(argv[1], "wb");
	if (!f || fwrite(wire, 1, wire_n, f) != wire_n || fclose(f) || fclose(g))
		return 1;
	return 0;
}
