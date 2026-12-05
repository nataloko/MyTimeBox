/*
 * platform.c: RAM and stacks, platform bring up, events and the main loop.
 *
 * RAM (timebox.ld): the updater's RAM code and data from 0x805000 (copied
 * from flash here), then .bss, the RAM code of the flash access layer
 * (flash.c, copied here too), the clock step's RAM code (cpuclk.c, copied
 * here too), BTstack's initialised data (Bluetooth stage 2, copied here
 * too), the heap from there to 0x81D000.
 * There is no ordinary .data (the linker script asserts it). The code
 * keeps running on the stage 1 SVC stack (top 0x81ED00) it was entered on;
 * IRQs use the stage 1 IRQ stack (top 0x820000). The free part of both is
 * filled with STACK_FILL at boot so the high water marks can be measured. The fill word has its low two
 * bits clear: the IRQ stack shares its page with unused entries of the L2
 * page table at 0x81FC00 (stage1.h), and such a word is a fault entry.
 *
 * Main loop (platform_loop_once): feed the watchdog, poll UART0 RX for the
 * updater's magic line (updater.c), call the loop hook (Bluetooth stage 2:
 * one pass of BTstack's run loop), take one event and call its handler,
 * or, with the queue empty, sleep with WFI until the next interrupt (the
 * vendor main loop idles the same way, 0x28EBC8). The
 * queue is checked with CPSR I set and WFI runs with I still set, so an
 * event posted between the check and the WFI cannot be slept through: the
 * pending IRQ ends the WFI and is taken when I is restored. In polled tick
 * mode (no working IRQ) the loop never sleeps and does the tick's work
 * itself.
 */
#include "platform.h"
#include "stage1.h"

#define STACK_FILL   0x0BADF00CU
#define SVC_FILL_LO  (S1_SVC_CANARY + 4)
#define IRQ_FILL_LO  (S1_IRQ_CANARY + 4)
#define FILL_MARGIN  64		/* bytes left alone below the current sp */

extern uint32_t __bss_start[], __bss_end[];
extern uint8_t __heap_start[], __heap_end[];
extern uint32_t __ramcode_load[], __ramcode_start[], __ramcode_end[];
extern uint32_t __ramdata_load[], __ramdata_start[], __ramdata_end[];
extern uint32_t __flashram_load[], __flashram_start[], __flashram_end[];
extern uint32_t __clockram_load[], __clockram_start[], __clockram_end[];
extern uint32_t __btdata_load[], __btdata_start[], __btdata_end[];

struct evq platform_evq;
struct swt_set platform_timers;

static ev_handler ev_handlers[EV_TYPES];
static struct heap heap;
static struct platform_stats stats;
static void (*loop_hook)(void);

void *memset(void *d, int c, __SIZE_TYPE__ n)
{
	uint8_t *p = d;

	while (n--)
		*p++ = (uint8_t)c;
	return d;
}

void *memcpy(void *d, const void *s, __SIZE_TYPE__ n)
{
	uint8_t *p = d;
	const uint8_t *q = s;

	while (n--)
		*p++ = *q++;
	return d;
}

/* the MP3 decoder's bit reservoir and input buffer (block 7) */
void *memmove(void *d, const void *s, __SIZE_TYPE__ n)
{
	uint8_t *p = d;
	const uint8_t *q = s;

	if (p <= q || p >= q + n)
		return memcpy(d, s, n);
	while (n--)
		p[n] = q[n];
	return d;
}

/* BTstack (Bluetooth stage 2): the TLV header and key compares, names */
int memcmp(const void *a, const void *b, __SIZE_TYPE__ n)
{
	const uint8_t *p = a, *q = b;

	for (; n; n--, p++, q++)
		if (*p != *q)
			return *p < *q ? -1 : 1;
	return 0;
}

__SIZE_TYPE__ strlen(const char *s)
{
	const char *p = s;

	while (*p)
		p++;
	return (__SIZE_TYPE__)(p - s);
}

static void copy_words(uint32_t *d, const uint32_t *s, const uint32_t *end)
{
	while (d < end)
		*d++ = *s++;
}

static void fill_words(uint32_t lo, uint32_t hi)
{
	uint32_t *p;

	for (p = (uint32_t *)lo; p < (uint32_t *)hi; p++)
		*p = STACK_FILL;
}

/* bytes from the top down to the lowest word that no longer holds the fill */
static uint32_t used_bytes(uint32_t lo, uint32_t top)
{
	const uint32_t *p = (const uint32_t *)lo;

	while (p < (const uint32_t *)top && *p == STACK_FILL)
		p++;
	return top - (uint32_t)p;
}

uint32_t stack_svc_used(void)
{
	return used_bytes(SVC_FILL_LO, S1_SVC_STACK_TOP);
}

uint32_t stack_svc_size(void)
{
	return S1_SVC_STACK_TOP - SVC_FILL_LO;
}

uint32_t stack_irq_used(void)
{
	return used_bytes(IRQ_FILL_LO, S1_IRQ_STACK_TOP);
}

uint32_t stack_irq_size(void)
{
	return S1_IRQ_STACK_TOP - IRQ_FILL_LO;
}

uint32_t stack_canaries_ok(void)
{
	return REG32(S1_SVC_CANARY) == S1_STACK_CANARY_VALUE &&
	       REG32(S1_ABT_CANARY) == S1_STACK_CANARY_VALUE &&
	       REG32(S1_IRQ_CANARY) == S1_STACK_CANARY_VALUE;
}

void platform_early_init(void)
{
	uint32_t *p, sp;

	for (p = __bss_start; p < __bss_end; p++)
		*p = 0;
	/* Masks first: stage 1 left line 0 enabled with CPSR I clear. */
	irq_mask_all();
	/* updater code and data, the flash access layer's RAM code
	 * (flash.c) and the clock step's (cpuclk.c) to RAM, BTstack's
	 * initialised data (Bluetooth stage 2, empty in BT=0 builds), then
	 * make the I side see the code */
	copy_words(__ramcode_start, __ramcode_load, __ramcode_end);
	copy_words(__ramdata_start, __ramdata_load, __ramdata_end);
	copy_words(__flashram_start, __flashram_load, __flashram_end);
	copy_words(__clockram_start, __clockram_load, __clockram_end);
	copy_words(__btdata_start, __btdata_load, __btdata_end);
	cpu_code_patched();
	/* No IRQ can run now, so the whole IRQ stack is free; the SVC stack
	 * is free below the current sp. */
	sp = cpu_get_sp();
	fill_words(SVC_FILL_LO, sp - FILL_MARGIN);
	fill_words(IRQ_FILL_LO, S1_IRQ_STACK_TOP);
	time_init();
	log_init();
	evq_init(&platform_evq);
	swt_init(&platform_timers);
	heap_init(&heap, __heap_start, (uint32_t)(__heap_end - __heap_start));
}

/* Tick, vector probe, redirect, IRQs on. Logs every step; on any failure
 * the lines stay masked and the main loop polls (TICK_POLLED). */
enum tick_mode platform_irq_init(void)
{
	uint32_t rate, reload, n;
	uint64_t t0, t1;

	tick_timer_start(TICK_RELOAD);
	rate = tick_preflight(20000);
	if (rate && (rate > 5 * TICK_HZ_EXPECTED || rate < TICK_HZ_EXPECTED / 5)) {
		reload = (uint32_t)(((uint64_t)tick_reload() * rate +
				     TICK_HZ_EXPECTED / 2) / TICK_HZ_EXPECTED);
		if (reload < 1)
			reload = 1;
		if (reload > 0x3FFFFF)
			reload = 0x3FFFFF;
		log_printf("tick: WARNING %lu Hz is far from %lu Hz, reload %lu -> %lu",
			   rate, TICK_HZ_EXPECTED, tick_reload(), reload);
		tick_timer_start(reload);
		rate = tick_preflight(20000);
	}
	log_printf("tick: polled estimate %lu Hz (expected %lu)", rate,
		   TICK_HZ_EXPECTED);

	irq_probe_vectors();
	time_attach_irqs();
	if (irq_install() < 0) {
		log_printf("irq: no redirect, ticks are polled by the main loop");
		tick_set_mode(TICK_POLLED);
		return TICK_POLLED;
	}
	irq_line_enable(IRQ_TIMER_A);
	irq_line_enable(IRQ_TIMER_B);
	cpu_irq_enable();
	t0 = uptime_us();
	do
		t1 = uptime_us();
	while (t1 - t0 < 20000 && !irq_entries());
	n = irq_entries();
	if (!n || !tick_count()) {
		irq_line_disable(IRQ_TIMER_A);
		irq_line_disable(IRQ_TIMER_B);
		log_printf("irq: no tick IRQ reached irq_entry within 20 ms "
			   "(entries %lu, ticks %lu), 0x401008=%08lx: lines masked, "
			   "ticks are polled", n, tick_count(),
			   REG32(R_IRQ_STATUS));
		tick_set_mode(TICK_POLLED);
		return TICK_POLLED;
	}
	log_printf("irq: lines 19, 20 enabled, 0x401000=%08lx, first IRQ after "
		   "%lu us", REG32(R_IRQ_MASK), (uint32_t)(t1 - t0));
	tick_set_mode(TICK_IRQ);
	return TICK_IRQ;
}

void ev_register(uint16_t type, ev_handler fn)
{
	if (type < EV_TYPES)
		ev_handlers[type] = fn;
}

int ev_post(uint16_t type, uint16_t aux, uint32_t arg)
{
	return evq_post(&platform_evq, type, aux, arg);
}

int timer_start(uint32_t delay_us, uint32_t period_us, swt_cb cb, void *arg)
{
	return swt_start(&platform_timers, uptime_us(), delay_us, period_us,
			 cb, arg);
}

void timer_stop(int id)
{
	swt_stop(&platform_timers, id);
}

void *mem_alloc(uint32_t n)
{
	uint32_t s = crit_enter();
	void *p = heap_alloc(&heap, n);

	crit_exit(s);
	return p;
}

void mem_free(void *p)
{
	uint32_t s = crit_enter();

	heap_free(&heap, p);
	crit_exit(s);
}

void mem_stats(struct heap_stats *st)
{
	uint32_t s = crit_enter();

	heap_get_stats(&heap, st);
	crit_exit(s);
}

int mem_check(void)
{
	uint32_t s = crit_enter();
	int r = heap_check(&heap);

	crit_exit(s);
	return r;
}

void platform_loop_once(void)
{
	struct event e;
	uint64_t t0 = uptime_us();
	uint32_t s;

	stats.loops++;
	wdt_feed();
	upd_poll();
	log_pump();
	if (tick_get_mode() == TICK_POLLED)
		tick_poll();
	if (loop_hook)
		loop_hook();
	if (evq_get(&platform_evq, &e)) {
		if (e.type == EV_TIMERS) {
			time_run_timers();
		} else if (e.type < EV_TYPES && ev_handlers[e.type]) {
			ev_handlers[e.type](&e);
		} else {
			stats.unhandled++;
			loop_gap_note((uint32_t)(uptime_us() - t0));
			return;
		}
		stats.dispatched++;
		loop_gap_note((uint32_t)(uptime_us() - t0));
		return;
	}
	loop_gap_note((uint32_t)(uptime_us() - t0));
	if (tick_get_mode() != TICK_IRQ)
		return;
	s = crit_enter();
	if (!evq_depth(&platform_evq)) {
		stats.idles++;
		cpu_wfi();
	}
	crit_exit(s);
}

void platform_set_loop_hook(void (*fn)(void))
{
	loop_hook = fn;
}

void platform_run(void)
{
	for (;;)
		platform_loop_once();
}

void platform_get_stats(struct platform_stats *st)
{
	*st = stats;
}
