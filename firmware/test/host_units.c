/*
 * host_units.c: unit tests of the pure platform modules on the build host:
 * fmt.c (against the C library's snprintf and fixed strings), uptime.c
 * (wraps, 32 bit carry), swtimer.c (one shot, periodic phase, resync,
 * callbacks that start and stop timers), evq.c (FIFO order, full ring,
 * index wrap) and heap.c (fixed patterns and a random stress test against
 * a shadow model, heap_check after every step).
 *
 * crit_enter/crit_exit are stubs that count nesting, so an unbalanced
 * section in a module fails the test. Exit code 0 when everything passes.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

static int depth, max_depth, failures, checks;

uint32_t crit_enter(void)
{
	if (++depth > max_depth)
		max_depth = depth;
	return 0;
}

void crit_exit(uint32_t saved)
{
	(void)saved;
	if (--depth < 0) {
		printf("FAIL crit_exit without crit_enter\n");
		exit(1);
	}
}

#define CHECK(cond, ...) do {						\
	checks++;							\
	if (!(cond)) {							\
		failures++;						\
		printf("FAIL %s:%d: ", __FILE__, __LINE__);		\
		printf(__VA_ARGS__);					\
		printf("\n");						\
	}								\
} while (0)

/* ---- fmt ----------------------------------------------------------------- */

static void fmt_same(const char *fmt, ...)
{
	char a[128], b[128];
	va_list ap, aq;

	va_start(ap, fmt);
	va_copy(aq, ap);
	fmt_vsnprintf(a, sizeof(a), fmt, ap);
	vsnprintf(b, sizeof(b), fmt, aq);
	va_end(aq);
	va_end(ap);
	CHECK(!strcmp(a, b), "fmt \"%s\": got \"%s\", libc \"%s\"", fmt, a, b);
}

static void fmt_is(const char *want, const char *fmt, ...)
{
	char a[128];
	va_list ap;

	va_start(ap, fmt);
	fmt_vsnprintf(a, sizeof(a), fmt, ap);
	va_end(ap);
	CHECK(!strcmp(a, want), "fmt \"%s\": got \"%s\", want \"%s\"", fmt, a, want);
}

static void test_fmt(void)
{
	static const int iv[] = { 0, 1, -1, 42, -42, 2147483647, -2147483647 - 1, 1000, 9 };
	static const char *ifmt[] = { "%d", "%5d", "%-5d|", "%05d", "%i", "%12d", "%-12d|", "%012d" };
	static const unsigned uv[] = { 0, 1, 9, 10, 255, 0xDEADBEEF, 0xFFFFFFFF, 0x0BADF00C };
	static const char *ufmt[] = { "%u", "%x", "%X", "%08x", "%8x", "%-8x|", "%02x", "%3u", "%010u" };
	static const unsigned long long lv[] = { 0, 1, 4294967296ULL, 1000000000000ULL, 0xFFFFFFFFFFFFFFFFULL };
	char buf[8];
	size_t i, k;
	int n;

	for (i = 0; i < sizeof(iv) / sizeof(iv[0]); i++)
		for (k = 0; k < sizeof(ifmt) / sizeof(ifmt[0]); k++)
			fmt_same(ifmt[k], iv[i]);
	for (i = 0; i < sizeof(uv) / sizeof(uv[0]); i++)
		for (k = 0; k < sizeof(ufmt) / sizeof(ufmt[0]); k++)
			fmt_same(ufmt[k], uv[i]);
	for (i = 0; i < sizeof(lv) / sizeof(lv[0]); i++) {
		fmt_same("%llu", lv[i]);
		fmt_same("%llx", lv[i]);
		fmt_same("%020llu", lv[i]);
		fmt_same("%lld", (long long)lv[i]);
	}
	fmt_same("%lu %lx %ld", 4000000000UL, 0xABCDUL, -5L);
	fmt_same("%c%c%c", 'a', 'B', '0');
	fmt_same("[%3c][%-3c]", 'x', 'y');
	fmt_same("%s|%8s|%-8s|", "abc", "abc", "abc");
	fmt_same("100%% %s", "done");
	fmt_same("[%5u.%03u] x", 12u, 7u);
	fmt_is("(null)", "%s", (char *)0);
	fmt_is(sizeof(void *) == 8 ? "0x00000000deadbeef" : "0xdeadbeef", "%p",
	       (void *)(uintptr_t)0xDEADBEEF);
	fmt_is("%q", "%q");
	fmt_is("end", "end%");
	/* truncation: always NUL terminated, returns what was stored */
	n = fmt_snprintf(buf, sizeof(buf), "%s", "0123456789");
	CHECK(n == 7 && !strcmp(buf, "0123456"), "truncate: %d \"%s\"", n, buf);
	n = fmt_snprintf(buf, 1, "%d", 12345);
	CHECK(n == 0 && buf[0] == 0, "size 1: %d", n);
	buf[0] = 'z';
	n = fmt_snprintf(buf, 0, "%d", 12345);
	CHECK(n == 0 && buf[0] == 'z', "size 0 wrote");
}

/* ---- uptime ---------------------------------------------------------------- */

static void test_uptime(void)
{
	struct uptime u;
	uint64_t true_us = 0, got = 0;
	uint32_t count, step, i, back = 0;

	/* hello's first read before the reload: 0x3FFFFE is clamped */
	uptime_reset(&u, 0x3FFFFE);
	CHECK(u.last == TIMER_A_RELOAD, "reset clamp");
	CHECK(uptime_advance(&u, TIMER_A_RELOAD - 5) == 5, "first step");

	srand(1);
	count = 1234567;
	uptime_reset(&u, count);
	/* 3000 steps of up to 1.99 s: about 50 min, many wraps */
	for (i = 0; i < 3000; i++) {
		step = (uint32_t)rand() % 1990000;
		true_us += step;
		count = count >= step ? count - step : count + TIMER_A_RELOAD - step;
		uint64_t v = uptime_advance(&u, count);
		if (v < got)
			back++;
		got = v;
	}
	CHECK(got == true_us && !back, "random walk: got %llu want %llu back %u",
	      (unsigned long long)got, (unsigned long long)true_us, back);

	/* past 2^32 us (71.6 min): 1.5 s steps */
	uptime_reset(&u, 0);
	true_us = 0;
	count = 0;
	for (i = 0; i < 3000; i++) {
		step = 1500000;
		true_us += step;
		count = count >= step ? count - step : count + TIMER_A_RELOAD - step;
		got = uptime_advance(&u, count);
	}
	CHECK(got == true_us && got > 0xFFFFFFFFULL, "carry past 2^32: %llu",
	      (unsigned long long)got);
	/* same count again: no time passes */
	CHECK(uptime_advance(&u, count) == got, "no step");
}

/* ---- swtimer --------------------------------------------------------------- */

static uint64_t vnow;
static struct swt_set ts;
static uint64_t fire_at[64];
static int fire_id[64], nfire;
static int restart_id = -1;

static void rec_cb(int id, void *arg)
{
	(void)arg;
	if (nfire < 64) {
		fire_at[nfire] = vnow;
		fire_id[nfire] = id;
	}
	nfire++;
}

static void self_stop_cb(int id, void *arg)
{
	rec_cb(id, arg);
	swt_stop(&ts, id);
}

static void restart_cb(int id, void *arg)
{
	rec_cb(id, arg);
	restart_id = swt_start(&ts, vnow, 500, 0, rec_cb, 0);
}

/* advance virtual time in 1 ms ticks, running what is due like the tick
 * ISR and the main loop do */
static void run_until(uint64_t end)
{
	while (vnow < end) {
		vnow += 1000;
		if (vnow >= swt_next_due(&ts))
			swt_run(&ts, vnow);
	}
}

static void test_swtimer(void)
{
	int id, ids[SWT_MAX], i;

	swt_init(&ts);
	vnow = 0;
	CHECK(swt_next_due(&ts) == 0xFFFFFFFFFFFFFFFFULL, "empty next_due");

	/* one shot 50 ms: fires once, at the first tick at or after 50 ms */
	nfire = 0;
	id = swt_start(&ts, vnow, 50000, 0, rec_cb, 0);
	CHECK(id >= 0 && swt_next_due(&ts) == 50000, "one shot start");
	run_until(200000);
	CHECK(nfire == 1 && fire_at[0] == 50000, "one shot: %d firings, at %llu",
	      nfire, (unsigned long long)fire_at[0]);
	CHECK(swt_next_due(&ts) == 0xFFFFFFFFFFFFFFFFULL, "one shot gone");

	/* periodic 20 ms keeps its phase even with 1 ms ticks of 1.3 ms */
	nfire = 0;
	vnow = 1000000;
	id = swt_start(&ts, vnow, 20000, 20000, rec_cb, 0);
	while (nfire < 10) {
		vnow += 1300;
		if (vnow >= swt_next_due(&ts))
			swt_run(&ts, vnow);
	}
	swt_stop(&ts, id);
	for (i = 0; i < 10; i++)
		CHECK(fire_at[i] >= 1000000 + 20000ULL * (i + 1) &&
		      fire_at[i] < 1000000 + 20000ULL * (i + 1) + 1300,
		      "periodic %d at %llu", i, (unsigned long long)fire_at[i]);
	CHECK(ts.resynced == 0, "no resync");

	/* a late main loop: the timer restarts one period from now, no burst */
	nfire = 0;
	vnow = 2000000;
	id = swt_start(&ts, vnow, 10000, 10000, rec_cb, 0);
	vnow += 55000;
	CHECK(swt_run(&ts, vnow) == 1 && nfire == 1, "late: one firing");
	CHECK(ts.resynced == 1 && swt_next_due(&ts) == vnow + 10000, "late: resync");
	swt_stop(&ts, id);

	/* callbacks that stop themselves or start another timer */
	nfire = 0;
	vnow = 3000000;
	swt_start(&ts, vnow, 1000, 1000, self_stop_cb, 0);
	swt_start(&ts, vnow, 2000, 0, restart_cb, 0);
	run_until(3010000);
	CHECK(nfire == 3, "self stop + restart: %d firings", nfire);
	CHECK(restart_id >= 0 && fire_id[2] == restart_id && fire_at[2] == 3003000,
	      "restarted timer fired at %llu", (unsigned long long)fire_at[2]);

	/* table full */
	swt_init(&ts);
	for (i = 0; i < SWT_MAX; i++)
		ids[i] = swt_start(&ts, 0, 1000 + i, 0, rec_cb, 0);
	CHECK(ids[SWT_MAX - 1] == SWT_MAX - 1 && swt_start(&ts, 0, 1, 0, rec_cb, 0) == -1,
	      "full table");
	CHECK(swt_next_due(&ts) == 1000, "next_due is the earliest");
	swt_stop(&ts, 0);
	CHECK(swt_next_due(&ts) == 1001, "next_due after stop");
	swt_stop(&ts, -1);
	swt_stop(&ts, SWT_MAX);
	CHECK(depth == 0, "crit balanced");
}

/* ---- evq ------------------------------------------------------------------ */

static void test_evq(void)
{
	struct evq q;
	struct event e;
	uint32_t i, next = 0, got = 0;
	int ok = 1;

	evq_init(&q);
	CHECK(!evq_get(&q, &e), "empty get");
	for (i = 0; i < EVQ_SIZE; i++)
		CHECK(evq_post(&q, (uint16_t)i, (uint16_t)(i + 1), i * 3) == 0, "post %u", i);
	CHECK(evq_post(&q, 99, 0, 0) == -1 && q.dropped == 1, "full ring drops");
	CHECK(evq_depth(&q) == EVQ_SIZE && q.max_depth == EVQ_SIZE, "depth");
	for (i = 0; i < EVQ_SIZE; i++) {
		CHECK(evq_get(&q, &e) && e.type == i && e.aux == i + 1 && e.arg == i * 3,
		      "fifo %u", i);
	}
	CHECK(!evq_get(&q, &e), "drained");
	/* index wrap: many cycles of varying fill */
	for (i = 0; i < 100000; i++) {
		if (rand() % 3) {
			if (evq_post(&q, 1, 0, next) == 0)
				next++;
		} else if (evq_get(&q, &e)) {
			if (e.arg != got)
				ok = 0;
			got++;
		}
	}
	while (evq_get(&q, &e)) {
		if (e.arg != got)
			ok = 0;
		got++;
	}
	CHECK(ok && got == next, "wrap order: %u of %u", got, next);
	CHECK(depth == 0, "crit balanced");
}

/* ---- heap ----------------------------------------------------------------- */

static uint8_t arena[96 * 1024 + 4] __attribute__((aligned(8)));

static void test_heap_fixed(void)
{
	struct heap h;
	struct heap_stats s0, s;
	uint8_t *a, *b, *c, *d;

	heap_init(&h, arena + 4, 64 * 1024);	/* 4 off: base gets aligned */
	CHECK(((uintptr_t)h.base & 7) == 0 && h.size == 64 * 1024 - 8, "init align");
	heap_get_stats(&h, &s0);
	CHECK(s0.free == h.size && s0.largest == h.size - HEAP_HDR && s0.free_blocks == 1,
	      "init stats");
	CHECK(heap_alloc(&h, 0) == 0 && h.fails == 0, "alloc 0");
	a = heap_alloc(&h, 100);
	b = heap_alloc(&h, 200);
	c = heap_alloc(&h, 300);
	CHECK(a && b && c && b == a + 104 + 8 && c == b + 200 + 8, "adjacent blocks");
	CHECK(((uintptr_t)a & 7) == 0 && ((uintptr_t)b & 7) == 0, "aligned payloads");
	heap_free(&h, b);
	d = heap_alloc(&h, 150);
	CHECK(d == b, "first fit takes the hole");
	heap_free(&h, b);		/* d == b, so this frees d */
	heap_free(&h, b);		/* double free */
	heap_free(&h, a + 1);		/* not a payload */
	heap_free(&h, arena);		/* outside */
	CHECK(h.bad_frees == 3, "bad frees %u", h.bad_frees);
	heap_free(&h, a);		/* merges with the free hole after it */
	heap_get_stats(&h, &s);
	CHECK(s.free_blocks == 2 && s.used_blocks == 1, "a+hole merged: %u free blocks",
	      s.free_blocks);
	heap_free(&h, c);		/* merges both sides */
	heap_get_stats(&h, &s);
	CHECK(s.free == s0.free && s.largest == s0.largest && s.free_blocks == 1 &&
	      h.used == 0 && heap_check(&h) == 0, "all merged");
	CHECK(heap_alloc(&h, h.size) == 0 && h.fails == 1, "too big");
	CHECK(heap_alloc(&h, h.size - HEAP_HDR) != 0, "exactly all");
	CHECK(heap_alloc(&h, 1) == 0, "nothing left");
	heap_init(&h, arena, 8);
	CHECK(h.size == 0 && heap_alloc(&h, 1) == 0, "tiny heap");
}

#define SLOTS 64

static void test_heap_random(void)
{
	struct heap h;
	struct heap_stats s;
	uint8_t *p[SLOTS] = { 0 };
	uint32_t sz[SLOTS] = { 0 }, i, k, j, bad = 0, chk = 0, ovl = 0;

	heap_init(&h, arena, sizeof(arena));
	srand(7);
	for (i = 0; i < 200000; i++) {
		k = (uint32_t)rand() % SLOTS;
		if (p[k]) {
			for (j = 0; j < sz[k]; j++)
				if (p[k][j] != (uint8_t)(k * 7 + j))
					bad++;
			heap_free(&h, p[k]);
			p[k] = 0;
		} else {
			sz[k] = 1 + (uint32_t)rand() % (rand() % 8 ? 300 : 6000);
			p[k] = heap_alloc(&h, sz[k]);
			if (p[k]) {
				for (j = 0; j < SLOTS; j++)
					if (j != k && p[j] && p[k] < p[j] + sz[j] &&
					    p[j] < p[k] + sz[k])
						ovl++;
				for (j = 0; j < sz[k]; j++)
					p[k][j] = (uint8_t)(k * 7 + j);
			}
		}
		if (heap_check(&h))
			chk++;
	}
	for (k = 0; k < SLOTS; k++)
		heap_free(&h, p[k]);
	heap_get_stats(&h, &s);
	CHECK(!bad && !chk && !ovl, "stress: %u corrupt bytes, %u check failures, %u overlaps",
	      bad, chk, ovl);
	CHECK(s.free_blocks == 1 && s.used == 0 && s.free == h.size && h.bad_frees == 0,
	      "stress: everything merged back (%u free blocks)", s.free_blocks);
	printf("heap stress: 200000 operations, peak %u of %u bytes, %u failed allocations\n",
	       h.peak, h.size, h.fails);
}

int main(void)
{
	test_fmt();
	test_uptime();
	test_swtimer();
	test_evq();
	test_heap_fixed();
	test_heap_random();
	CHECK(depth == 0, "crit balanced at the end (max depth %d)", max_depth);
	printf("host unit tests: %d checks, %d failed (fmt, uptime, swtimer, evq, heap)\n",
	       checks, failures);
	return failures ? 1 : 0;
}
