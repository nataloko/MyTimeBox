/*
 * log.c: log lines on UART0 at 115200 through stage 1 boot_print.
 *
 * Why boot_print and not the UART registers: UART TX on this chip goes
 * through an L2 buffer and a DMA start (0x8023B8: wait for TX idle, reg+4
 * bit 19, copy into the L2 buffer, start), no polled data register is
 * known (03-hwdrv.md 5.1), and boot_print is proven on the unit (stage 1
 * INIT line, hello). It blocks until the last chunk is started, which is
 * fine in main context. ISRs must not block, so a call in any mode but SVC
 * drops the line and counts it (the ISRs here only count things; the main
 * loop reports). boot_print prints its value argument only when non zero,
 * so numbers are formatted here (fmt.c) and the value is always 0.
 *
 * BT=1 builds: log_set_capture hands every log_bare line to the app link
 * over LE too while one of its commands runs (plan 13, bt_host.c).
 *
 * Lines carry "[seconds.millis] " of uptime once log_init has run. The
 * line buffer is on the stack; log_early uses no .bss at all, for the
 * hooks that stage 1 calls before app_entry.
 */
#include "platform.h"
#include "stage1.h"

#define LOG_LINE 352			/* INFO with the D9 fields and autoconn is 284 characters at its longest, 292 with
					 * the 10 alarm digits of plan 24, 314 with plan 25's bd= and a 30 character build
					 * id (test builds such as -dirty-ownhost are 38: 322); the settings lines of plan
					 * 24 about 285. On the SVC stack only (ISRs never log) */
#define LOG_CHUNK 64U			/* per hw_uart_write: started at once on an idle UART */
#define UART0_TX_IDLE (1U << 19)	/* 0x430004 bit 19, 0x8023F2 */

static uint32_t stamped;
static uint32_t dropped;
#if BT
static void (*capture)(const char *s, uint32_t n);	/* log_set_capture */
#endif
/* the ring itself is in logring.c (linked after the updater) */
#define ring    log_ring
#define r_head  log_ring_head
#define r_tail  log_ring_tail
#define waits   log_ring_waits

void log_init(void)
{
	stamped = 1;
}

static uint32_t tx_idle(void)
{
	return REG32(R_UART0_ST) & UART0_TX_IDLE;
}

/* One chunk if UART0 is idle; never waits. 1 if a chunk was started. */
static uint32_t pump_once(void)
{
	char c[LOG_CHUNK];
	uint32_t n = 0;

	if (r_head == r_tail || !tx_idle())
		return 0;
	while (n < LOG_CHUNK && r_tail != r_head)
		c[n++] = ring[r_tail++ % LOG_RING];
	s1_hw_uart_write(0, c, n);
	return 1;
}

void log_pump(void)
{
	pump_once();
}

void log_flush(void)
{
	while (r_head != r_tail)
		pump_once();
	while (!tx_idle())
		;
}

static void put(const char *b, uint32_t n)
{
	uint32_t i;

	if (LOG_RING - (r_head - r_tail) < n) {
		waits++;
		while (LOG_RING - (r_head - r_tail) < n)
			pump_once();
	}
	for (i = 0; i < n; i++)
		ring[r_head++ % LOG_RING] = b[i];
	pump_once();
}

static void emit(uint32_t stamp, uint32_t bare, const char *fmt, va_list ap)
{
	char b[LOG_LINE];
	uint32_t n = 0, ms;

	if (stamp) {
		ms = uptime_ms();
		n = (uint32_t)fmt_snprintf(b, sizeof(b), "[%5lu.%03lu] ",
					   ms / 1000, ms % 1000);
	}
	fmt_vsnprintf(b + n, sizeof(b) - n - 1, fmt, ap);	/* room for the newline */
	n = 0;
	while (b[n])
		n++;
	b[n++] = '\n';			/* as boot_print(..., newline 1) */
	put(b, n);
#if BT
	if (bare && capture)
		capture(b, n);
#else
	(void)bare;
#endif
}

void log_printf(const char *fmt, ...)
{
	va_list ap;

	if ((cpu_get_cpsr() & CPSR_MODE_MASK) != CPSR_MODE_SVC) {
		dropped++;
		return;
	}
	va_start(ap, fmt);
	emit(stamped, 0, fmt, ap);
	va_end(ap);
}

void log_bare(const char *fmt, ...)
{
	va_list ap;

	if ((cpu_get_cpsr() & CPSR_MODE_MASK) != CPSR_MODE_SVC) {
		dropped++;
		return;
	}
	va_start(ap, fmt);
	emit(0, 1, fmt, ap);
	va_end(ap);
}

#if BT
void log_raw(const char *s, uint32_t n)
{
	if ((cpu_get_cpsr() & CPSR_MODE_MASK) != CPSR_MODE_SVC) {
		dropped++;
		return;
	}
	while (n) {
		uint32_t k = n < LOG_RING / 2 ? n : LOG_RING / 2;

		put(s, k);
		s += k;
		n -= k;
	}
}

void log_set_capture(void (*fn)(const char *s, uint32_t n))
{
	capture = fn;
}
#endif

void log_early(const char *fmt, ...)
{
	char b[LOG_LINE];
	va_list ap;

	va_start(ap, fmt);
	fmt_vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	s1_boot_print(b, 0, 1);
}

uint32_t log_dropped(void)
{
	return dropped;
}

uint32_t log_waits(void)
{
	return waits;
}
