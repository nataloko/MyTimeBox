/*
 * screen.c: LED matrix through the stock GD32 matrix board controller.
 *
 * Bring up copies the vendor disp_screen_init 0x229ABE (04-display.md 5.1),
 * except the wait: GD32 boots deaf for about 0.35 to 0.42 s
 * (G2-link.md 5.1), the stock 100 ms is too short, the firmware waits at
 * least 1000 ms between GPIO15 and the first packet (as hello, which works
 * on the unit, notes 3.6.2). screen_power_on does the sequence and notes
 * the time; screen_wait_ready waits for whatever is left of the 1000 ms,
 * so other work (the self tests) can run in between.
 *
 * Link (G2-link.md 4.2 and 5.2): UART2 TX at 230400 8N1, one way, no ACK.
 *   packet = AA lenL lenH type payload[len] BB, then zero padding:
 *   31 zero bytes after a frame (type 0), 32 after a command, as the
 *   vendor sends (04-display.md 4.2), so the GD32 DMA, which delivers only
 *   whole 32 byte chunks, always flushes the packet end. Limits: type 0
 *   len <= 0x44C, other types len <= 0x40. Type 5 is only sent by
 *   screen_power_down, right before the unit powers off, as the vendor.
 * Frame (type 0 payload, G4-pipeline.md 4.2, 04-display.md 4.3):
 *   AA, u16 frame length (incl. header), u16 time ms, u8 flag (0 = new
 *   palette), u8 count (0 = 256), count x RGB, then 256 indices of bpp bits
 *   packed LSB first, pixel n = y*16 + x, bpp from the palette size:
 *   1 -> 0, power of two -> log2, otherwise floor(log2)+1, 256 -> 8.
 *   Every frame here is flag 0, so a lost packet cannot corrupt later ones.
 *   Orientation 0 shows pixel (x, y) at x to the right, y down (confirmed
 *   on the unit, notes 3.6.2).
 * Sending (Bluetooth stage 3, README "Bluetooth stage 3"): a whole frame
 *   packet is up to 1136 bytes, 50 ms on the wire, and the GD32 wants an
 *   idle gap after each packet; written in one call and waited for, it
 *   blocked the main loop up to about 70 ms (the audio ring holds 46 ms at
 *   44.1 kHz). Packets are now copied into a queue (TXQ_BYTES: the longest
 *   packet and room for small ones) and written in slices of at most
 *   SCREEN_CHUNK bytes, one L2 buffer, which hw_uart_write starts at once
 *   when the UART is idle; a one shot software timer writes the next slice
 *   when the previous one is on the wire, and the next packet after the
 *   GAP_US idle gap. Slices never span two packets, so the bytes on the
 *   wire and the gap after every packet are exactly as before; inside a
 *   packet the GD32 only sees pauses of up to about 1 ms (its parser has
 *   no inter byte timeout below 2 s, G2-link.md 4.3). A send to a full
 *   queue waits for room (counted); the animation player checks
 *   screen_tx_room first. screen_set_sliced(0) writes each packet in one
 *   call and waits for its wire time and gap, as before (for comparing the
 *   main loop gaps on the unit).
 */
#include "platform.h"
#include "drivers.h"
#include "stage1.h"

#define GPIO_SCREEN_EN   13	/* JTAG TDI pad; high at screen init (0x229AF2..0x229B04) */
#define GPIO_SCREEN_2    15	/* high after UART2 open (0x229B14..0x229B1E) */
#define SCREEN_UART      2
#define SCREEN_BAUD      230400	/* 0x2312D2: 225 << 10 */
#define GD32_BOOT_WAIT_US 1000000
#define FRAME_TIME_MS    1000	/* inner time field, ignored by the GD32 */
#define GAP_US           20000	/* idle after each packet (>= 15 ms rule) */
#define US_PER_BYTE      44	/* 10 bits at 230400 baud = 43.4 us */

#define TYPE_FRAME       0
#define TYPE_OFF         5	/* GD32: UART and DMA off until reset (G2-link.md 5.3) */
#define MAX_FRAME_LEN    0x44C
#define TXQ_BYTES        1280U	/* the longest packet (1136 bytes) and small ones */
#define TXQ_PKTS         8U

static uint8_t txq[TXQ_BYTES];
static uint32_t q_in, q_out, q_used;	/* write and read offsets in txq, bytes queued */
static uint16_t pk_len[TXQ_PKTS];	/* lengths of the queued packets, oldest first */
static uint32_t pk_head, pk_tail;	/* free running (TXQ_PKTS is a power of two) */
static uint32_t pk_left;		/* bytes of the oldest packet not yet written */
static uint64_t wire_free_at;		/* uptime the next write may start */
static int pump_id;			/* timer id + 1, 0 = none */
static uint32_t blocking;		/* 0: sliced (default), 1: one write per packet */
static struct screen_tx_stats txs;
static uint8_t frame[MAX_FRAME_LEN];
static uint64_t gpio15_at;
static uint32_t frames_sent;

/* Write the next slice if the wire is free: at most max bytes, never past
 * the end of the packet or of the queue memory. 1 if one was written. */
static uint32_t pump_step(uint32_t max)
{
	uint64_t now = uptime_us();
	uint32_t n;

	if (!q_used || now < wire_free_at)
		return 0;
	if (!pk_left)
		pk_left = pk_len[pk_tail % TXQ_PKTS];
	n = pk_left < max ? pk_left : max;
	if (n > TXQ_BYTES - q_out)
		n = TXQ_BYTES - q_out;
	s1_hw_uart_write(SCREEN_UART, txq + q_out, n);
	txs.writes++;
	q_out = (q_out + n) % TXQ_BYTES;
	q_used -= n;
	pk_left -= n;
	/* hw_uart_write returns once the last chunk is started: the wire is
	 * busy for its time; after a packet the GD32 gets an idle gap to parse
	 * and render. */
	wire_free_at = now + n * US_PER_BYTE;
	if (!pk_left) {
		pk_tail++;
		wire_free_at += GAP_US;
	}
	return 1;
}

static void pump(void);

static void pump_timer(int id, void *arg)
{
	(void)id;
	(void)arg;
	pump_id = 0;
	pump();
}

/* Sliced: at most one slice per call, then a timer for the next one. */
static void pump(void)
{
	uint64_t now;

	pump_step(SCREEN_CHUNK);
	if (!q_used || pump_id)
		return;
	now = uptime_us();
	pump_id = timer_start(wire_free_at > now ? (uint32_t)(wire_free_at - now) : 0, 0,
			      pump_timer, 0) + 1;
	if (!pump_id) {
		txs.timer_fails++;
		screen_flush();
	}
}

void screen_flush(void)
{
	uint64_t now;

	for (;;) {
		now = uptime_us();
		if (now < wire_free_at)
			delay_us((uint32_t)(wire_free_at - now));
		else if (!pump_step(blocking ? TXQ_BYTES : SCREEN_CHUNK))
			return;
	}
}

static void txq_put(const uint8_t *b, uint32_t n)
{
	uint32_t k = TXQ_BYTES - q_in;

	if (k > n)
		k = n;
	memcpy(txq + q_in, b, k);
	memcpy(txq, b + k, n - k);
	q_in = (q_in + n) % TXQ_BYTES;
	q_used += n;
}

/* packet = AA lenL lenH type payload BB and the zero padding */
static void send_packet(uint32_t type, const uint8_t *payload, uint32_t len)
{
	static const uint8_t tail[33] = { 0xBB };
	uint8_t h[4] = { 0xAA, (uint8_t)len, (uint8_t)(len >> 8), (uint8_t)type };
	uint32_t pad = type == TYPE_FRAME ? 31 : 32, n = 4 + len + 1 + pad;

	while (TXQ_BYTES - q_used < n || pk_head - pk_tail >= TXQ_PKTS) {
		txs.waits++;
		screen_flush();
	}
	txq_put(h, 4);
	txq_put(payload, len);
	txq_put(tail, 1 + pad);
	pk_len[pk_head++ % TXQ_PKTS] = (uint16_t)n;
	txs.packets++;
	if (q_used > txs.max_queued)
		txs.max_queued = q_used;
	if (blocking)
		screen_flush();
	else
		pump();
}

static void screen_send(uint32_t type, const uint8_t *payload, uint32_t len)
{
	if (len > (type == TYPE_FRAME ? MAX_FRAME_LEN : 0x40) || type == TYPE_OFF) {
		log_printf("screen: packet refused, type %lu len %lu", type, len);
		return;
	}
	send_packet(type, payload, len);
}

uint32_t screen_tx_room(void)
{
	return pk_head - pk_tail >= TXQ_PKTS ? 0 : TXQ_BYTES - q_used;
}

uint32_t screen_tx_busy(void)
{
	return q_used;
}

void screen_set_sliced(uint32_t on)
{
	screen_flush();
	blocking = !on;
}

uint32_t screen_sliced(void)
{
	return !blocking;
}

void screen_tx_get(struct screen_tx_stats *st)
{
	*st = txs;
}

void screen_cmd(uint32_t type, uint32_t value)
{
	uint8_t b = (uint8_t)value;

	screen_send(type, &b, 1);
	log_printf("screen: cmd type %lu value %lu", type, value);
}

static uint32_t bpp_for(uint32_t count)
{
	uint32_t n = count & 0xFF, b = 0;

	if (n == 0)
		return 8;
	if (n == 1)
		return 0;
	while ((1U << b) < n)
		b++;
	return b;	/* log2 for powers of two, floor(log2)+1 otherwise */
}

/* Encode pix[256] (palette indices) with an ncol colour palette
 * (1 <= ncol <= 255) as a flag 0 frame and send it. Returns the frame
 * length. */
uint32_t screen_send_frame(const uint8_t *pix, const uint8_t (*pal)[3],
			   uint32_t ncol)
{
	uint32_t bpp = bpp_for(ncol);
	uint32_t len = 7 + 3 * ncol + (256 * bpp + 7) / 8;
	uint32_t i, k, bit;

	memset(frame, 0, len);
	frame[0] = 0xAA;
	frame[1] = (uint8_t)len;
	frame[2] = (uint8_t)(len >> 8);
	frame[3] = (uint8_t)FRAME_TIME_MS;
	frame[4] = (uint8_t)(FRAME_TIME_MS >> 8);
	frame[5] = 0;			/* flag 0: replace palette */
	frame[6] = (uint8_t)ncol;
	for (i = 0; i < ncol; i++) {
		frame[7 + 3 * i] = pal[i][0];
		frame[8 + 3 * i] = pal[i][1];
		frame[9 + 3 * i] = pal[i][2];
	}
	for (i = 0; i < 256; i++) {
		for (k = 0; k < bpp; k++) {
			bit = i * bpp + k;
			if (pix[i] >> k & 1)
				frame[7 + 3 * ncol + (bit >> 3)] |= (uint8_t)(1U << (bit & 7));
		}
	}
	screen_send(TYPE_FRAME, frame, len);
	frames_sent++;
	return len;
}

/* Send a Divoom frame encoded elsewhere (app/media.c checks it first:
 * it parses, its indices are inside the palette, len <= 0x44C). */
uint32_t screen_send_raw(const uint8_t *frame, uint32_t len)
{
	screen_send(TYPE_FRAME, frame, len);
	frames_sent++;
	return len;
}

uint32_t screen_frames(void)
{
	return frames_sent;
}

/* Plan 12 (a ring on the charge-off page, clock.c): GPIO15 low again, as
 * after a reset, so that screen_power_on repeats the boot order (GPIO15
 * low while GPIO13 goes high, UART2, GPIO15 high, the wait); screen_power_down
 * and screen_supply_off leave it high. */
void screen_gpio15_low(void)
{
	pinmux_release(GPIO_SCREEN_2);
	s1_hw_gpio_set_dir(GPIO_SCREEN_2, 1);
	s1_hw_gpio_write(GPIO_SCREEN_2, 0);
	log_printf("screen: GPIO15 low (as after a reset), 0x401028=%08lx", REG32(R_GPIO_OUT));
}

/* disp_screen_init 0x229ABE, call by call (0x229AEA..0x229B24), up to the
 * wait. Must run outside critical sections (hw_uart_open, stage1.h). */
void screen_power_on(void)
{
	uint32_t ok;

	pinmux_release(GPIO_SCREEN_EN);			/* 0x229AEC bl 0x23E6CC */
	s1_hw_gpio_set_dir(GPIO_SCREEN_EN, 1);		/* 0x229AF4 */
	s1_hw_gpio_pull(GPIO_SCREEN_EN, 0);		/* 0x229AFC */
	s1_hw_gpio_write(GPIO_SCREEN_EN, 1);		/* 0x229B04 */
	log_printf("screen: GPIO13 high, 0x400074=%08lx", REG32(R_PINMUX1));
	ok = s1_hw_uart_open(SCREEN_UART, SCREEN_BAUD);	/* 0x229B08 -> 0x2312D2 */
	log_printf("screen: UART2 open 230400, result=%08lx", ok);
	log_printf("screen: UART2 0x432000=%08lx", REG32(R_UART2_CFG));
	log_printf("screen: pin mux 0x400074=%08lx", REG32(R_PINMUX1));
	pinmux_release(GPIO_SCREEN_2);			/* 0x229B0E */
	s1_hw_gpio_set_dir(GPIO_SCREEN_2, 1);		/* 0x229B16 */
	s1_hw_gpio_write(GPIO_SCREEN_2, 1);		/* 0x229B1E */
	gpio15_at = uptime_us();
	log_printf("screen: GPIO15 high, 0x401028=%08lx, GD32 booting", REG32(R_GPIO_OUT));
}

/* vendor: 100 ms (0x229B20); here at least 1000 ms after GPIO15 */
void screen_wait_ready(void)
{
	uint64_t ready = gpio15_at + GD32_BOOT_WAIT_US, now = uptime_us();

	if (now < ready)
		delay_us((uint32_t)(ready - now));
	log_printf("screen: GD32 had %lu ms since GPIO15",
		   (uint32_t)((uptime_us() - gpio15_at) / 1000));
}

/* Display off before power off. Vendor app_power_off 0x20D9B0..0x20D9C0:
 * disp_screen_clear 0x229CA6 (a black frame), 50 ms, disp_screen_cmd5
 * 0x229A8E (AA 01 00 05 00 BB and zeros, 0x26 bytes: the same bytes as a
 * command packet here), 50 ms; app_offline_charge 0x20D80A: black frame,
 * 100 ms, command 5, 50 ms. */
void screen_power_down(uint32_t wait_ms)
{
	static const uint8_t black[4][3];	/* the 4 colour format proven on the unit */
	uint8_t pix[256], zero = 0;

	memset(pix, 0, sizeof(pix));
	screen_send_frame(pix, black, 4);
	screen_flush();
	delay_ms(wait_ms);
	send_packet(TYPE_OFF, &zero, 1);
	screen_flush();
	delay_ms(50);
	log_printf("screen: black frame, GD32 command 5 (the GD32 stops listening)");
}

/* disp_screen_power_off 0x229E0C: hw_pinmux_release(13), GPIO13 output,
 * pull(13, 0), GPIO13 low, 100 ms (GPIO13 is the matrix board supply
 * enable, G2-link.md 7, inferred). Stage 1 routines without 0x800C58, so
 * it may run inside a critical section (power_off_now). */
void screen_supply_off(void)
{
	pinmux_release(GPIO_SCREEN_EN);
	s1_hw_gpio_set_dir(GPIO_SCREEN_EN, 1);
	s1_hw_gpio_pull(GPIO_SCREEN_EN, 0);
	s1_hw_gpio_write(GPIO_SCREEN_EN, 0);
	delay_ms(100);
}
