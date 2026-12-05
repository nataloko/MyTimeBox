/*
 * rtcedge.c: find the moment the RTC's seconds change (its tick) from reads
 * timed around it (pure code, host tested in test/host_rtcedge.c).
 *
 * The RTC shows whole seconds only. The software clock (app/clock.c) counts
 * on from a second it copies from the RTC; copied at the tick, its seconds
 * start with the RTC's.
 *
 * What a read does (measured on unit 1, 2026-11-15, firmware/README.md
 * "RTC"): one started in the half second before a tick waits for the tick
 * and returns the new second about 1.5 ms after it; one started in the half
 * second after a tick takes about 2.1 ms. So a read that waited gives the
 * tick to about a millisecond, and the trick is to start it only a little
 * before the tick: the main loop waits with it.
 *
 * With a guess (the software clock's next second, after the first search):
 * a read RTC_EDGE_LEAD_US before it. If it did not wait, the tick came
 * earlier: the next second, a read 4 times earlier, up to RTC_EDGE_LEAD_MAX,
 * then a search without a guess from there.
 *
 * Without a guess: the first read at once (it may wait up to half a second:
 * at boot, where clock.c reads anyway). If it did not wait, it was in the
 * half second after a tick, so the next tick comes 0.5 to 1 s after it;
 * a read 1 s - RTC_EDGE_STEP_US after it is in the half second before that
 * tick (and waits at most RTC_EDGE_STEP_US) or just after it (and moves the
 * window): at most 0.5 s / RTC_EDGE_STEP_US + 1 reads, one a second.
 */
#include "rtcedge.h"

#define SECOND_US 1000000U
#define GAP_US    3000U		/* the next read at least this long after one */

uint64_t rtc_edge_guess(struct rtc_edge *e, uint64_t guess_us, uint32_t s)
{
	e->guess_us = guess_us;
	e->free_us = 0;
	e->s_new = s;
	e->lead_us = RTC_EDGE_LEAD_US;
	e->reads = 0;
	e->guessing = 1;
	return guess_us - e->lead_us;
}

void rtc_edge_full(struct rtc_edge *e)
{
	e->guess_us = e->free_us = 0;
	e->s_new = 0;
	e->lead_us = 0;
	e->reads = 0;
	e->guessing = 0;
}

/* t + whole seconds so that it comes after the read that ended at t1 */
static uint64_t later(uint64_t t, uint64_t t1)
{
	if (t < t1 + GAP_US)
		t += ((t1 + GAP_US - t) / SECOND_US + 1) * SECOND_US;
	return t;
}

uint32_t rtc_edge_read(struct rtc_edge *e, uint32_t s, uint64_t t0_us, uint64_t t1_us,
		       uint64_t *at_us, uint32_t *second)
{
	e->reads++;
	if (t1_us - t0_us > RTC_EDGE_BLOCK_US) {
		*at_us = t1_us - RTC_EDGE_POST_US;
		*second = s;
		return RTC_EDGE_FOUND;
	}
	if (e->reads >= RTC_EDGE_MAX_READS)
		return RTC_EDGE_BAD;
	if (e->guessing) {
		if (s == e->s_new && e->lead_us * 4 <= RTC_EDGE_LEAD_MAX) {
			/* the tick came before the read: earlier next time */
			e->lead_us *= 4;
			e->guess_us = later(e->guess_us, t1_us + e->lead_us);
			e->s_new = s + (uint32_t)((e->guess_us - t0_us + SECOND_US / 2) / SECOND_US);
			*at_us = e->guess_us - e->lead_us;
			return RTC_EDGE_MORE;
		}
		/* far off (the old second: the tick is over half a second away;
		 * or still too late): on without a guess, from this read */
		e->guessing = 0;
	}
	/* a free read: t0 is in the half second after a tick */
	e->free_us = t0_us;
	*at_us = later(t0_us + SECOND_US - RTC_EDGE_STEP_US, t1_us);
	return RTC_EDGE_MORE;
}
