/*
 * selftest.c: boot self tests of the platform, one PASS or FAIL line each.
 *
 * They run after platform_irq_init with the main loop idle, before the
 * display starts, and take about 3.6 s (the GD32 boots meanwhile). Waits
 * use platform_loop_once (events dispatched, watchdog fed, WFI) or a busy
 * loop that feeds the watchdog; nothing logs while a timing test runs.
 * Tolerances: the tick is 1 ms, so a timer is noticed up to 1 ms after its
 * deadline, plus the IRQ and dispatch latency; 3 ms is allowed.
 */
#include "app.h"
#include "stage1.h"

#define TOL_US 3000UL

static uint32_t passed, failed;

static void report(int ok, const char *name, const char *detail)
{
	if (ok)
		passed++;
	else
		failed++;
	log_printf("%s %s: %s", ok ? "PASS" : "FAIL", name, detail);
}

/* ---- IRQ redirect -------------------------------------------------------- */

static void test_irq_redirect(enum tick_mode mode)
{
	char d[150];
	uint32_t i, intact = 1;

	for (i = 0; i < 4; i++)
		if (REG32(irq_patch_table[i].addr) != irq_patch_table[i].new)
			intact = 0;
	fmt_snprintf(d, sizeof(d), "0x800018=%08lx 0x800014=%08lx (irq_entry "
		     "%p), %lu IRQ entries, tick mode %s", REG32(S1_VEC_IRQ),
		     REG32(S1_VEC_RESERVED), (void *)irq_entry, irq_entries(),
		     mode == TICK_IRQ ? "irq" : "polled");
	report(intact && mode == TICK_IRQ && irq_entries() > 0, "irq-redirect", d);
}

/* ---- tick rate against timer A ------------------------------------------ */

static void test_tick_rate(void)
{
	char d[150];
	uint64_t t0, t1;
	uint32_t k0, n, us, mhz;

	k0 = tick_count();
	t0 = uptime_us();
	do {
		t1 = uptime_us();
		wdt_feed();
	} while (t1 - t0 < 1000000);
	n = tick_count() - k0;
	us = (uint32_t)(t1 - t0);
	mhz = (uint32_t)((uint64_t)n * 1000000000ULL / us);	/* milli Hz */
	fmt_snprintf(d, sizeof(d), "%lu ticks in %lu us of timer A = %lu.%03lu Hz "
		     "(expected %lu +-1%%), reload %lu", n, us, mhz / 1000,
		     mhz % 1000, TICK_HZ_EXPECTED, tick_reload());
	report(mhz >= TICK_HZ_EXPECTED * 990 && mhz <= TICK_HZ_EXPECTED * 1010,
	       "tick-rate", d);
}

/* ---- uptime across a timer A wrap ---------------------------------------- */

static void test_uptime_wrap(enum tick_mode mode)
{
	char d[180];
	uint64_t start, prev, now, step, max_step = 0;
	uint32_t c, c_prev, raw_wraps = 0, back = 0, samples = 0;
	uint32_t w0 = timer_a_wraps(), k0 = tick_count(), w, k, el, start_ms;
	int ok;

	start_ms = uptime_ms();
	start = prev = uptime_us();
	c_prev = timer_a_count();
	do {
		now = uptime_us();
		c = timer_a_count();
		if (now < prev)
			back++;
		step = now - prev;
		if (now >= prev && step > max_step)
			max_step = step;
		if (c > c_prev)
			raw_wraps++;	/* down counter went up: reloaded */
		c_prev = c;
		prev = now;
		samples++;
		wdt_feed();
		/* 2.1 s, counted in ms: a literal 2100000 would sit in the PROG
		 * address range, where check.py flags stray pointers */
	} while (uptime_ms() - start_ms < 2100);
	w = timer_a_wraps() - w0;
	k = tick_count() - k0;
	el = (uint32_t)(now - start);
	ok = !back && raw_wraps >= 1 && max_step < 10000;
	if (mode == TICK_IRQ)	/* independent clock: ticks agree within 1 % */
		ok = ok && w >= 1 && (uint64_t)k * 1010 >= el &&
		     (uint64_t)k * 990 <= el;
	fmt_snprintf(d, sizeof(d), "%lu samples over %lu us, %lu counter reloads, "
		     "%lu wrap IRQs, %lu ticks, 0 expected backwards: %lu, largest "
		     "step %lu us", samples, el, raw_wraps, w, k, back,
		     (uint32_t)max_step);
	report(ok, "uptime-wrap", d);
}

/* ---- event posted from the tick ISR -------------------------------------- */

static volatile uint32_t ev_seen, ev_arg, ev_aux, ev_mode, ev_post_tick;
static volatile uint64_t ev_post_at, ev_seen_at;

static void post_from_isr(uint32_t tick)
{
	ev_post_tick = tick;
	ev_post_at = uptime_us();
	ev_post(EV_SELFTEST, (uint16_t)(cpu_get_cpsr() & CPSR_MODE_MASK), tick);
}

static void on_selftest_event(const struct event *e)
{
	ev_seen_at = uptime_us();
	ev_arg = e->arg;
	ev_aux = e->aux;
	ev_mode = cpu_get_cpsr() & CPSR_MODE_MASK;
	ev_seen = 1;
}

static void test_evq_isr(void)
{
	char d[150];
	uint64_t t0;

	ev_register(EV_SELFTEST, on_selftest_event);
	tick_call_once(post_from_isr);
	t0 = uptime_us();
	while (!ev_seen && uptime_us() - t0 < 100000)
		platform_loop_once();
	tick_call_once(0);
	fmt_snprintf(d, sizeof(d), "posted in mode %02lx at tick %lu, dispatched "
		     "in mode %02lx with arg %lu after %lu us", ev_aux, ev_post_tick,
		     ev_mode, ev_arg,
		     ev_seen ? (uint32_t)(ev_seen_at - ev_post_at) : 0);
	report(ev_seen && ev_aux == CPSR_MODE_IRQ && ev_mode == CPSR_MODE_SVC &&
	       ev_arg == ev_post_tick, "evq-isr-post", d);
}

/* ---- software timers ------------------------------------------------------ */

static volatile uint64_t one_at;
static volatile uint32_t one_mode;
static uint64_t per_at[10];
static volatile uint32_t per_n, per_mode;

static void one_cb(int id, void *arg)
{
	(void)id;
	(void)arg;
	one_at = uptime_us();
	one_mode = cpu_get_cpsr() & CPSR_MODE_MASK;
}

static void per_cb(int id, void *arg)
{
	(void)arg;
	if (per_n < 10)
		per_at[per_n++] = uptime_us();
	per_mode |= 1U << (cpu_get_cpsr() & CPSR_MODE_MASK);
	if (per_n == 10)
		timer_stop(id);
}

static void test_timer_oneshot(void)
{
	char d[150];
	uint64_t t0;
	uint32_t late;

	t0 = uptime_us();
	timer_start(50000, 0, one_cb, 0);
	while (!one_at && uptime_us() - t0 < 200000)
		platform_loop_once();
	late = one_at >= t0 + 50000 ? (uint32_t)(one_at - t0 - 50000) : 0;
	fmt_snprintf(d, sizeof(d), "50000 us requested, fired after %lu us "
		     "(allowed +0..%lu), callback in mode %02lx",
		     one_at ? (uint32_t)(one_at - t0) : 0, TOL_US, one_mode);
	report(one_at >= t0 + 50000 && late <= TOL_US &&
	       one_mode == CPSR_MODE_SVC, "timer-oneshot", d);
}

static void test_timer_periodic(void)
{
	char d[180];
	uint64_t t0, prev;
	uint32_t i, iv, iv_min = 0xFFFFFFFFU, iv_max = 0, total = 0, ok;

	t0 = uptime_us();
	timer_start(20000, 20000, per_cb, 0);
	while (per_n < 10 && uptime_us() - t0 < 400000)
		platform_loop_once();
	prev = t0;
	for (i = 0; i < per_n; i++) {
		iv = (uint32_t)(per_at[i] - prev);
		if (iv < iv_min)
			iv_min = iv;
		if (iv > iv_max)
			iv_max = iv;
		prev = per_at[i];
	}
	if (per_n)
		total = (uint32_t)(per_at[per_n - 1] - t0);
	ok = per_n == 10 && iv_min + TOL_US >= 20000 && iv_max <= 20000 + TOL_US &&
	     total >= 200000 && total <= 200000 + TOL_US &&
	     per_mode == 1U << CPSR_MODE_SVC;
	fmt_snprintf(d, sizeof(d), "%lu of 10 firings every 20000 us, intervals "
		     "%lu..%lu us, last after %lu us (allowed 200000 +0..%lu), "
		     "callbacks in SVC mode only: %s", per_n, iv_min, iv_max,
		     total, TOL_US, per_mode == 1U << CPSR_MODE_SVC ? "yes" : "no");
	report(ok, "timer-periodic", d);
}

/* ---- heap ------------------------------------------------------------------ */

static int filled(const uint8_t *p, uint32_t n, uint8_t v)
{
	while (n--)
		if (*p++ != v)
			return 0;
	return 1;
}

static void test_heap(void)
{
	char d[200];
	struct heap_stats s0, s1;
	uint8_t *a, *b, *c, *e;
	void *big;
	int ok;

	mem_stats(&s0);
	a = mem_alloc(100);
	b = mem_alloc(200);
	c = mem_alloc(300);
	ok = a && b && c && a < b && b < c;
	if (ok) {
		memset(a, 0xA1, 100);
		memset(b, 0xB2, 200);
		memset(c, 0xC3, 300);
	}
	mem_free(b);
	e = mem_alloc(150);	/* first fit: the hole left by b */
	if (e)
		memset(e, 0xE4, 150);
	ok = ok && e == b && filled(a, 100, 0xA1) && filled(c, 300, 0xC3);
	big = mem_alloc(s0.total);	/* cannot fit: headers need room */
	mem_free(a);
	mem_free(c);
	mem_free(e);
	mem_free(a);			/* double free: refused and counted */
	mem_stats(&s1);
	/* compared with the heap as the test found it, not with an empty one:
	 * the VOICE checksum (voice_boot, block 7) holds a 1 KiB buffer while
	 * the self tests run (notes 3.6.8) */
	ok = ok && !big && s1.free == s0.free && s1.largest == s0.largest &&
	     s1.free_blocks == s0.free_blocks && s1.used_blocks == s0.used_blocks &&
	     s1.fails == s0.fails + 1 && s1.bad_frees == s0.bad_frees + 1 &&
	     mem_check() == 0;
	fmt_snprintf(d, sizeof(d), "first fit reused the freed hole: %s, all "
		     "merged back: free %lu largest %lu in %lu block(s), %lu in use (as "
		     "found), total %lu, peak %lu, oversize refused, double free refused, "
		     "check %d", e == b ? "yes" : "no", s1.free, s1.largest, s1.free_blocks,
		     s1.used_blocks, s1.total, s1.peak, mem_check());
	report(ok, "heap", d);
}

/* ---- watchdog ---------------------------------------------------------- */

static void test_watchdog(void)
{
	char d[200];
	uint32_t r0, r1, r2;
	uint64_t t0;

	wdt_feeding(0);
	r0 = wdt_read();
	t0 = uptime_us();
	while (uptime_us() - t0 < 5000)
		;
	r1 = wdt_read();
	wdt_feeding(1);
	wdt_feed();
	r2 = wdt_read();
	fmt_snprintf(d, sizeof(d), "0x400048 %08lx, 5 ms later without feed "
		     "%08lx (counter %d), after a feed %08lx, %lu feeds so far",
		     r0, r1, (int)((r1 & 0x3FFFFF) - (r0 & 0x3FFFFF)), r2,
		     wdt_feeds());
	report((r0 & 0x40000000U) && (r2 & 0x40000000U) && wdt_feeds() > 0,
	       "watchdog", d);
}

uint32_t selftest_run(enum tick_mode mode)
{
	log_printf("selftest: start");
	test_irq_redirect(mode);
	test_tick_rate();
	test_uptime_wrap(mode);
	test_evq_isr();
	test_timer_oneshot();
	test_timer_periodic();
	test_heap();
	test_watchdog();
	log_printf("selftest: %lu of %lu passed%s", passed, passed + failed,
		   failed ? ", FAILURES above" : "");
	return failed;
}
