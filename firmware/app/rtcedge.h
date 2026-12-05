/*
 * rtcedge.h: find the moment the RTC's seconds change (its tick) from reads
 * timed around it; see rtcedge.c.
 */
#ifndef RTCEDGE_H
#define RTCEDGE_H

#include <stdint.h>

#define RTC_EDGE_BLOCK_US  6000U	/* a read longer than this waited for the tick (a free
					 * read takes about 2.1 ms, an interrupt may add 2.6; a
					 * shorter wait looks free and costs one more read) */
#define RTC_EDGE_POST_US   1500U	/* the read's work after the wait: the tick is this long
					 * before its end (inferred: 3 or 4 of its 5 bus frames) */
#define RTC_EDGE_LEAD_US   12000U	/* a guessed read starts this long before the guess (a
					 * timer may be 6 ms late: the wait still shows) */
#define RTC_EDGE_LEAD_MAX  50000U	/* .. 4 times longer when it came too late, to here */
#define RTC_EDGE_STEP_US   60000U	/* a search without a guess moves this far a second */
#define RTC_EDGE_MAX_READS 14U

enum { RTC_EDGE_MORE, RTC_EDGE_FOUND, RTC_EDGE_BAD };

struct rtc_edge {
	uint64_t guess_us;	/* with a guess: the tick expected then */
	uint64_t free_us;	/* without: a moment in the half second after a tick */
	uint32_t s_new;		/* with a guess: the second that starts at it */
	uint32_t lead_us;
	uint32_t reads;
	uint32_t guessing;
};

/* A search near guess_us, where the RTC's second s should start; returns
 * the moment of the first read (a few ms before). */
uint64_t rtc_edge_guess(struct rtc_edge *e, uint64_t guess_us, uint32_t s);

/* A search without a guess; the first read is now (it may wait up to half a
 * second for the tick). */
void rtc_edge_full(struct rtc_edge *e);

/* One read: it started at t0_us, ended at t1_us and showed second s.
 *   RTC_EDGE_MORE   read again at *at_us
 *   RTC_EDGE_FOUND  second *second started at *at_us (the read waited for it)
 *   RTC_EDGE_BAD    no tick within RTC_EDGE_MAX_READS reads (a stopped RTC) */
uint32_t rtc_edge_read(struct rtc_edge *e, uint32_t s, uint64_t t0_us, uint64_t t1_us,
		       uint64_t *at_us, uint32_t *second);

#endif
