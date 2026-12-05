/*
 * host_rtcedge.c: unit tests on the build host of app/rtcedge.c, the search
 * for the RTC's tick, against a simulated RTC that behaves as unit 1's does
 * (firmware/README.md "RTC"): a read started in the half second before a
 * tick waits for it and ends 1.2 to 1.8 ms after it with the new second; any
 * other read takes 2.1 ms. Reads start late (a timer noticed on the next
 * 1 ms tick, a busy main loop) and an interrupt may stretch one by up to
 * 2.6 ms. Cases: good and bad guesses, no guess from any phase, an RTC whole
 * seconds away from the guess, a stopped RTC; the found tick, the number of
 * reads and the longest wait (the main loop waits with the read).
 * Exit code 0 when everything passes.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../app/rtcedge.h"

static int failures, checks;

#define CHECK(cond, ...) do {						\
	checks++;							\
	if (!(cond)) {							\
		failures++;						\
		printf("FAIL %s:%d: ", __FILE__, __LINE__);		\
		printf(__VA_ARGS__);					\
		printf("\n");						\
	}								\
} while (0)

#define S0 848000000U
static uint64_t tick0;		/* second S0 starts here, S0 + n at tick0 + n s */
static uint32_t stopped;

static uint32_t rnd(uint32_t n)
{
	return (uint32_t)(rand() % (int)n);
}

static uint32_t second_at(uint64_t t)
{
	if (stopped)
		return S0;
	return t < tick0 ? S0 - 1 - (uint32_t)((tick0 - t - 1) / 1000000U)
			 : S0 + (uint32_t)((t - tick0) / 1000000U);
}

/* the next tick at or after t */
static uint64_t next_tick(uint64_t t)
{
	uint64_t k;

	if (t <= tick0)
		return tick0 - ((tick0 - t) / 1000000U) * 1000000U;
	k = (t - tick0 + 999999U) / 1000000U;
	return tick0 + k * 1000000U;
}

/* one simulated read starting at t: *t1 its end, returns the second shown */
static uint32_t sim_read(uint64_t t, uint64_t *t1)
{
	uint64_t n = next_tick(t);
	uint32_t irq = rnd(5) == 0 ? rnd(2600) : 0;

	if (!stopped && n != t && n - t <= 500000U) {
		*t1 = n + 1200 + rnd(600) + irq;	/* waited for the tick */
		return second_at(n);
	}
	*t1 = t + 2100 + irq;
	return second_at(t + 400);			/* latched early in the read */
}

struct result {
	uint32_t r, reads, second;
	uint64_t tick;
	uint64_t worst_wait, first_wait;
};

/* runs a search; guess 0: without one, the first read at start */
static struct result run(uint64_t start, uint64_t guess, uint32_t s_guess, uint32_t late_max)
{
	struct rtc_edge e;
	struct result res = { 0 };
	uint64_t at, t0, t1, now = start;

	if (guess)
		at = rtc_edge_guess(&e, guess, s_guess);
	else {
		rtc_edge_full(&e);
		at = start;
	}
	for (;;) {
		uint32_t s;

		t0 = (at > now ? at : now) + (late_max ? rnd(late_max) : 0);
		s = sim_read(t0, &t1);
		now = t1;
		if (t1 - t0 > 2100 + 2600) {
			if (!res.reads)
				res.first_wait = t1 - t0;
			else if (t1 - t0 > res.worst_wait)
				res.worst_wait = t1 - t0;
		}
		res.r = rtc_edge_read(&e, s, t0, t1, &at, &res.second);
		res.reads = e.reads;
		if (res.r != RTC_EDGE_MORE) {
			res.tick = at;
			return res;
		}
	}
}

static int64_t err_us(const struct result *r)
{
	/* the true tick nearest to the one found */
	int64_t d = (int64_t)r->tick - (int64_t)tick0 + 10500000;
	int64_t n = d / 1000000 - 10;

	return (int64_t)r->tick - ((int64_t)tick0 + n * 1000000);
}

static void check_found(const struct result *r, const char *what)
{
	int64_t e = err_us(r);

	CHECK(r->r == RTC_EDGE_FOUND, "%s: result %u after %u reads", what, r->r, r->reads);
	if (r->r != RTC_EDGE_FOUND)
		return;
	/* the end of the wait less RTC_EDGE_POST_US: the simulated 1.2..1.8 ms
	 * plus an interrupt's 2.6 ms */
	CHECK(e >= -400 && e <= 2900, "%s: tick off by %lld us", what, (long long)e);
	CHECK(r->second == second_at(r->tick + 100000), "%s: second %u, the RTC shows %u", what,
	      r->second, second_at(r->tick + 100000));
}

static void test_guess(void)
{
	uint32_t k, worst_reads = 0;
	uint64_t worst_wait = 0, guess;
	int32_t off;
	struct result r;

	srand(1);
	/* the guess within 20 ms either side of the tick (the drift of a
	 * minute is a few ms), reads up to 6 ms late */
	for (k = 0; k < 20000; k++) {
		tick0 = 5000000U + rnd(1000000);
		off = (int32_t)rnd(40001) - 20000;
		guess = (uint64_t)((int64_t)tick0 + 60000000 + off);
		r = run(guess - 900000U, guess, S0 + 60, 6000);
		check_found(&r, "guess +-20 ms");
		if (r.reads > worst_reads)
			worst_reads = r.reads;
		if (r.first_wait > worst_wait)
			worst_wait = r.first_wait;
		if (r.worst_wait > worst_wait)
			worst_wait = r.worst_wait;
	}
	printf("guess within 20 ms, 20000 searches: at most %u reads, the longest wait %llu us\n",
	       worst_reads, (unsigned long long)worst_wait);
	CHECK(worst_reads <= 3, "a close guess took %u reads", worst_reads);
	/* the longest: a read too late, then one RTC_EDGE_LEAD_US * 4 early */
	CHECK(worst_wait <= 4 * RTC_EDGE_LEAD_US + 2600 + 1800, "a close guess waited %llu us",
	      (unsigned long long)worst_wait);
}

static void test_bad_guess(void)
{
	uint32_t k, worst_reads = 0;
	uint64_t worst_wait = 0, guess;
	struct result r;

	srand(2);
	/* the tick up to 0.45 s before the guess: the reads come after it, then
	 * the search without a guess; it never waits more than a step */
	for (k = 0; k < 20000; k++) {
		tick0 = 5000000U + rnd(1000000);
		guess = tick0 + 60000000U + 30000U + rnd(420000);
		r = run(guess - 900000U, guess, S0 + 60, 6000);
		check_found(&r, "guess late");
		if (r.reads > worst_reads)
			worst_reads = r.reads;
		if (r.first_wait > worst_wait)
			worst_wait = r.first_wait;
		if (r.worst_wait > worst_wait)
			worst_wait = r.worst_wait;
	}
	printf("guess 30..450 ms late, 20000 searches: at most %u reads, the longest wait %llu us\n",
	       worst_reads, (unsigned long long)worst_wait);
	/* a step, plus a short wait taken for a free read (up to RTC_EDGE_BLOCK_US),
	 * plus the end of the read and an interrupt */
	CHECK(worst_wait <= RTC_EDGE_STEP_US + RTC_EDGE_BLOCK_US + 2600 + 1800, "a late guess waited %llu us",
	      (unsigned long long)worst_wait);
	/* the tick after the guess: the first read waits for it (as long as the
	 * guess is early, at most half a second) */
	tick0 = 5300000U;
	r = run(64000000U, 65000000U, S0 + 60, 0);
	check_found(&r, "guess 300 ms early");
	CHECK(r.reads == 1, "early guess: %u reads", r.reads);
	/* the RTC 5 s away from the software clock: found, with its own second */
	tick0 = 5000000U;
	r = run(64000000U, 65000000U, S0 + 55, 2000);
	check_found(&r, "5 s off");
	CHECK(r.second == S0 + 60, "5 s off: second %u", r.second);
}

static void test_full(void)
{
	uint32_t k, worst_reads = 0;
	uint64_t worst_wait = 0, worst_first = 0;
	struct result r;

	srand(3);
	for (k = 0; k < 20000; k++) {
		tick0 = 5000000U + rnd(1000000);
		r = run(7000000U + rnd(1000000), 0, 0, k % 2 ? 6000 : 0);
		check_found(&r, "no guess");
		if (r.reads > worst_reads)
			worst_reads = r.reads;
		if (r.first_wait > worst_first)
			worst_first = r.first_wait;
		if (r.worst_wait > worst_wait)
			worst_wait = r.worst_wait;
	}
	printf("no guess, 20000 searches: at most %u reads, the first read waited up to %llu us, "
	       "the later ones %llu us\n", worst_reads, (unsigned long long)worst_first,
	       (unsigned long long)worst_wait);
	CHECK(worst_reads <= 11, "%u reads", worst_reads);
	CHECK(worst_wait <= RTC_EDGE_STEP_US + RTC_EDGE_BLOCK_US + 2600 + 1800, "a later read waited %llu us",
	      (unsigned long long)worst_wait);
	/* a stopped RTC: never a wait, gives up */
	stopped = 1;
	r = run(7000000U, 0, 0, 0);
	CHECK(r.r == RTC_EDGE_BAD && r.reads == RTC_EDGE_MAX_READS, "stopped: %u after %u reads",
	      r.r, r.reads);
	r = run(7000000U, 8000000U, S0 + 1, 0);
	CHECK(r.r == RTC_EDGE_BAD, "stopped, guessed: %u", r.r);
	stopped = 0;
}

int main(void)
{
	test_guess();
	test_bad_guess();
	test_full();
	printf("%d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
