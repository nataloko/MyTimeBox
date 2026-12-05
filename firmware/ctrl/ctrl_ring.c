/*
 * ctrl_ring.c: the slot ring and our IRQ 9 handler (plan 20 M2; recipe
 * m2-recipe.md 1e, rows E1..E7, and section 5).
 *
 * The hardware walks the 40 entry ring at 0x4F1100 one entry per tick of
 * the clock 0x4F0808 (1.25 ms). An advertising event is four consecutive
 * entries: a lead entry 0x2801 (kind 1, idle) and one entry per channel,
 * 0x2582, 0x2682, 0x2782 (kind 0x82 with the channel 37, 38, 39 in bits
 * 8..14); the second halfword holds the data slot k in bits 13..15
 * (0x2000). The channels are only these constants.
 *
 *   start (E1)   timer 2 fires one tick after ctrl_ring_start (D13): under
 *                the ring lock read index 0, write index 4, lead 2; then
 *                the refill interrupt enable 0x4F011C bit 0
 *   refill (E2)  on 0x4F015C bit 0: enable off, the indexes read until two
 *                reads agree, four entries written at the write index,
 *                write index + 4 (modulo 40), lead 3 on the first refill
 *                and 4 after it (E5), enable on. No ring lock (section 5
 *                item 8): only entries the hardware has passed are written
 *   entries (E3, E4)  an entry of a planned event gets both halfwords; any
 *                other entry only its first halfword, made idle (kind 1)
 *                with its bits 4..6 and 8..15 kept: 0x2801, 0x2501, 0x2601,
 *                0x2701, and 0x6001 for an entry never used
 *   events (E6)  the entry at write index plays (write index minus read
 *                index) ticks later, so the entries count ticks: events are
 *                placed by that count, the interval apart plus the
 *                advertising delay of the Core spec (Vol 6, Part B, 4.4.2.2:
 *                0..10 ms, here 0..8 ticks), the first one at the first
 *                refill (as the vendor)
 *
 * Scanning (plan 20 M3, m3-scan-trace.md section 3): the same start and
 * refill, but every entry of a scan window is 0x2583, 0x2683 or 0x2783 (kind
 * 0x83, channel 37, 38, 39 in bits 8..14, the only channel values) with
 * 0x2001 (data slot 1, low bits 1) in the second halfword; a window is
 * win_ticks entries on one channel, windows start interval_ticks apart and
 * take the channels in turn, the entries between windows are padded as E4.
 * The first window starts at the first refill. Never a kind 0x82 entry.
 *
 * The link (plan 20 M4.1, ctrl_link.c): at a CONNECT_IND the handler
 * switches the ring to the link (ctrl_ring_set_link): the entries already
 * given to the hardware that are not idle (the advertising event's 38 and
 * 39) get their first halfword made idle (one halfword write each, kind 1),
 * and from then on every refill reads the clock 0x4F0808 with the read
 * index (two equal clock reads around it): the entry at the write index
 * runs in count clock + 1 + (write index - read index) modulo 40 (the read
 * index names the entry of the next count, m4-conn-trace.md 4.1), and
 * ctrl_link_entry gives each of the four entries by its count (a lead
 * 0x2B01 and kind 0x85 entries on the data channel, both halfwords) or
 * nothing (padded as E4); after the batch ctrl_link_refill_done. When the
 * link ends the pending entries are made idle again and every entry is
 * padded until the next OWN ADV (which reuses the running ring).
 *
 * Classic (plan 20 M5.1, ctrl_classic.c, m5-ring.md): with ctrl_ring_classic
 * on, every entry that is neither an advertising event's nor the LE link's
 * gets ctrl_cl_entry's entry for its count (entries since the ring start:
 * page scan `6003 4001`, inquiry scan `600A 4002`, the link `60L3 4001`),
 * else padding: LE advertising takes its counts and classic the rest, as
 * BBLib2 shares the ring on the unit (m5-classic-trace.md 39.2), except
 * that an advertising event planned into a page scan window waits until
 * just after it (ctrl_cl_ps_clear, plan 20 m8-plan 11.5). Classic on
 * with no advertising starts the ring itself (every other entry padded).
 * At a page scan hit the entries already handed to the hardware that are
 * not LE get the link's entry at once (ctrl_ring_cl_now). Off: the classic
 * entries already handed over made idle. After each refill
 * ctrl_cl_refill_done. The handler also reads 0x4F0162 (scan and FHS
 * events) while classic scans or holds a link, data slot 1 (0x4F0142) and
 * the piconet 1 clock event (0x4F016A) while its link is up. With a host
 * (CTRL_HCI, M5.2) the classic link has data slot 3, whose status 0x4F0146
 * is read apart from the LE link's 0x4F0142, so both links run at once:
 * the LE link's events take their counts, classic the rest. While the
 * classic link is master (M6.4), its entries in the CTRL_LE_GUARD counts
 * before an advertising event's lead (ring.ev) or the LE link's next lead
 * (ctrl_link_soon) are padded instead (ctrl_cl_guard): an LE entry inside
 * the slave's multi slot reply loses it (m6-plan.md 11.1). M5.4's role
 * switch arms timer 3 (0x4F0120 bit 3, compare 0x4F1302 in half counts,
 * as timer 2) for two counts before its instant; the handler turns the
 * enable off when it ran out and calls ctrl_cl_timer.
 *
 * Every interrupt: 0x4F0178 first (bit 0, the sequencer end, blocks the
 * rest: line 9 is masked and the poll of ctrl_cmd.c stops the radio and
 * logs it; never enabled by us), then the timers, the ring, and the LE
 * statuses 0x4F0164 and 0x4F0154 + 2 i, which are written back with the
 * value read whenever they show bits (recipe risk 7); while scanning,
 * 0x4F0164 bit 1 then takes the received packet (ctrl_scan_rx), and more
 * than CTRL_RX_RUN_MAX of them between two refills mask the line and turn
 * the receive enable off (a status that never clears). Counters per source;
 * CTRL_NONE_MAX runs in a row with no status we serve mask the line (a
 * source we do not know would otherwise run the handler back to back);
 * the handler logs nothing and calls nothing that blocks.
 */
#include "platform.h"
#include "stage1.h"
#include "ctrl.h"

#if CTRL_OWN
#include "ctrl_reg.h"

#define UL(x) ((unsigned long)(x))	/* the same source runs on the host */
#define TIMER2          0x0004U		/* 0x4F0120 / 0x4F0160 bit 2 */
#define H1_SLOT         (CTRL_SLOT << 13)	/* second halfword of the slot's entries */

/* first halfwords of one event: lead, channels 37, 38, 39 */
static const uint16_t ev_h0[4] = { 0x2801, 0x2582, 0x2682, 0x2782 };
/* first halfwords of a scan window on channel 37, 38, 39 */
static const uint16_t scan_h0[3] = { 0x2583, 0x2683, 0x2783 };

static struct {
	uint32_t armed;			/* timer 2 started (D13) */
	uint32_t started;		/* E1 done: the ring runs */
	uint32_t w;			/* write index, 0..36 in steps of 4 */
	uint32_t abs_w;			/* entries since the ring start at the write index */
	uint32_t ev;			/* that count at the next event's lead entry */
	uint32_t interval;		/* ticks between events, before the delay; between
					 * scan windows */
	uint32_t scan;			/* the ring plans scan windows, not events */
	uint32_t link;			/* the ring plans the link's events (M4.1) */
	uint32_t idle;			/* after a link: every entry padded */
	uint32_t cl;			/* classic entries (M5.1) where nothing else is planned */
	uint32_t win;			/* scan window, entries */
	uint32_t pos;			/* entry of the scan interval at the write index */
	uint32_t ch;			/* channel of that window, 0..2 for 37..39 */
	uint32_t lead_next;
	uint32_t rnd;
	uint16_t h0[CTRL_RING_N];	/* first halfwords as last written */
} ring;

static struct ctrl_stats st;
static struct ctrl_storm storm;

/* the status registers of the storm snapshot, offsets from 0x4F0140: those
 * BBLib2's handler reads (ctrl.h) */
static const uint8_t storm_regs[] = {
	0x00, 0x02, 0x04, 0x06, 0x08, 0x0A, 0x0C,	/* data slots 0..6 */
	0x14, 0x16, 0x18, 0x1A,				/* LE connection words */
	0x1C, 0x20, 0x22, 0x24,				/* ring, timers, classic, LE */
	0x28, 0x2A, 0x2C,				/* piconets 0..2 */
	0x30, 0x32, 0x38				/* voice, the sequencer end */
};

void ctrl_ring_init(void)
{
	uint32_t s = crit_enter(), i;

	memset(&ring, 0, sizeof(ring));
	memset(&st, 0, sizeof(st));
	memset(&storm, 0, sizeof(storm));
	for (i = 0; i < CTRL_RING_N; i++)
		ring.h0[i] = 0x6001;	/* M8 left every entry so */
	crit_exit(s);
	ctrl_scan_init();
	ctrl_link_init();
}

static void ring_start(void);

/* D13: timer 2 with compare 2 (one tick); both writes before the handler
 * can look at the timer (called in a critical section). Skipped (ablation):
 * E1 at once, as the recipe's M25 allows. */
static void timer2_start(void)
{
	ring.lead_next = 3;
	ring.armed = 1;
	if (CTRL_SKIPPED(SK_D13)) {
		ring_start();
		return;
	}
	WR16(BB_EN_TIMER, RD16(BB_EN_TIMER) | TIMER2);
	WR16(EB_TIMER2, 0x0002);
	(void)RD16(EB_TIMER2);
}

void ctrl_ring_start(uint32_t interval_ticks, uint32_t seed)
{
	uint32_t s = crit_enter();

	ring.interval = interval_ticks;
	ring.rnd = seed ? seed : 0x2545F491U;
	if (ring.armed) {		/* advertising again after a link: the ring runs */
		ring.link = ring.idle = 0;
		ring.ev = ring.abs_w;
	} else {
		timer2_start();
	}
	crit_exit(s);
}

void ctrl_ring_start_scan(uint32_t win_ticks, uint32_t interval_ticks)
{
	uint32_t s = crit_enter();

	ring.scan = 1;
	ring.win = win_ticks;
	ring.interval = interval_ticks;
	ring.pos = 0;
	ring.ch = 0;
	if (ring.armed)			/* scanning after a link: the ring runs */
		ring.link = ring.idle = 0;
	else
		timer2_start();
	crit_exit(s);
}

void ctrl_ring_set_link(uint32_t on)
{
	uint32_t rd = RD8(BB_RING_RD), a, h;

	ring.link = on;
	ring.idle = !on;
	ring.scan = 0;
	for (a = rd; ring.started && a != ring.w; a = a + 1U == CTRL_RING_N ? 0 : a + 1U) {
		if ((ring.h0[a] & 0x8FU) == 0x01U)
			continue;
		h = (ring.h0[a] & ~0x8FU) | 0x01U;
		WR16(EB_RING + 4U * a, h);
		ring.h0[a] = (uint16_t)h;
	}
}

uint32_t ctrl_ring_running(void)
{
	return ring.armed;
}

uint32_t ctrl_ring_count(void)
{
	return ring.abs_w;
}

/* a classic entry (or never used): 0x60 in bits 8..14, not an LE one */
static uint32_t not_le(uint32_t h0)
{
	return ((h0 >> 8) & 0x7FU) >= 0x60U;
}

void ctrl_ring_classic(uint32_t on)
{
	uint32_t s = crit_enter(), a, h;

	if (on) {
		ring.cl = 1;
		if (!ring.armed) {	/* nothing runs yet: classic alone, the rest padded */
			ring.idle = 1;
			timer2_start();
		} else if (ring.started && !ring.link && !ring.idle && !ring.scan &&
			   (int32_t)(ring.ev - ring.abs_w) >= 0) {
			/* a page scan (re)started with a new t0 (its callers set it just
			 * before): the advertising event planned before must not take
			 * its first window either (m8-plan 11.6: on device 1 the only
			 * windows still cut, 4 of 789, were the first after a restart).
			 * None of the event's entries are written yet; those already
			 * written end before the window, which starts T0_LEAD (8)
			 * counts after the next refill */
			ring.ev = ctrl_cl_ps_clear(ring.ev, 4);
		}
	} else if (ring.cl) {
		ring.cl = 0;
		for (a = RD8(BB_RING_RD); ring.started && a != ring.w;
		     a = a + 1U == CTRL_RING_N ? 0 : a + 1U) {
			if (!not_le(ring.h0[a]) || (ring.h0[a] & 0x8FU) == 0x01U)
				continue;
			h = (ring.h0[a] & ~0x8FU) | 0x01U;
			WR16(EB_RING + 4U * a, h);
			ring.h0[a] = (uint16_t)h;
		}
	}
	crit_exit(s);
}

void ctrl_ring_cl_now(void)
{
	uint32_t a, n, h, h1;

	for (a = RD8(BB_RING_RD); ring.started && a != ring.w; a = a + 1U == CTRL_RING_N ? 0 : a + 1U) {
		if (!not_le(ring.h0[a]))
			continue;
		n = ring.abs_w - (ring.w + CTRL_RING_N - a) % CTRL_RING_N;
		h = ctrl_cl_entry(n, &h1);
		if (!h)
			continue;
		WR16(EB_RING + 4U * a, h);
		WR16(EB_RING + 4U * a + 2U, h1);
		ring.h0[a] = (uint16_t)h;
	}
}

uint32_t ctrl_ring_count_at(uint32_t clk)
{
	uint32_t s = crit_enter(), c = 0, c2, rd = 0, i, n;

	for (i = 0; i < 4; i++) {	/* the clock with the read index (equal reads around it) */
		c = RD32(BB_CLOCK) & CTRL_CLK_MASK;
		rd = RD8(BB_RING_RD);
		c2 = RD32(BB_CLOCK) & CTRL_CLK_MASK;
		if (c == c2)
			break;
	}
	n = ring.abs_w - (ring.w + CTRL_RING_N - rd) % CTRL_RING_N;
	crit_exit(s);
	/* the entry at the read index runs in count c + 1; clk - (c + 1) signed in 26 bits */
	return n + (uint32_t)((int32_t)(((clk - c - 1U) & CTRL_CLK_MASK) << 6) >> 6);
}

/* the classic entry of count n, 0: none */
static uint32_t cl_entry(uint32_t n, uint32_t *h1)
{
	return ring.cl ? ctrl_cl_entry(n, h1) : 0;
}

/* M6.4: the classic entry of count n, left counts before an LE event's lead,
 * stays idle when the classic link is master (ctrl_cl_guard) */
static uint32_t cl_guarded(uint32_t left, uint32_t n)
{
	return left >= 1U && left <= CTRL_LE_GUARD && ctrl_cl_guard(n);
}

static uint32_t cl_up(void)
{
	return ctrl_cl_link_up();
}

void ctrl_get_stats(struct ctrl_stats *s)
{
	uint32_t c = crit_enter();

	*s = st;
	crit_exit(c);
}

/* ISR, once, as the storm stop starts: the snapshot of ctrl.h (reads may
 * clear events; the radio is stopped next anyway) */
static void storm_snap(void)
{
	uint32_t i, v;

	storm.n = storm.more = 0;
	for (i = 0; i < sizeof(storm_regs); i++) {
		v = RD16(BB_ST_SLOT + storm_regs[i]);
		if (!v)
			continue;
		if (storm.n < CTRL_STORM_KEEP) {
			storm.off[storm.n] = storm_regs[i];
			storm.st[storm.n] = (uint16_t)v;
			storm.en[storm.n] = (uint16_t)RD16(BB_EN_FIRST + storm_regs[i]);
			storm.n++;
		} else if (storm.more < 0xFFU) {
			storm.more++;
		}
	}
}

void ctrl_storm_get(struct ctrl_storm *s)
{
	uint32_t c = crit_enter();

	*s = storm;
	crit_exit(c);
}

uint32_t ctrl_storm_text(char *b, uint32_t size)
{
	struct ctrl_storm s;
	uint32_t i, k = 0;

	ctrl_storm_get(&s);
	if (!size)
		return 0;
	b[0] = 0;
	for (i = 0; i < s.n && k + 1U < size; i++)
		k += (uint32_t)fmt_snprintf(b + k, size - k, " %06lx=%04lx/%04lx",
					    UL(BB_ST_SLOT + s.off[i]), UL(s.st[i]), UL(s.en[i]));
	if (k + 1U < size && s.more)
		k += (uint32_t)fmt_snprintf(b + k, size - k, " and %lu more", UL(s.more));
	if (!s.n && k + 1U < size)
		k += (uint32_t)fmt_snprintf(b + k, size - k, " none");
	return k < size ? k : size - 1U;
}

/* E1 */
static void ring_start(void)
{
	WR8(BB_RING_LOCK, 1);
	WR8(BB_RING_RD, 0);
	WR8(BB_RING_WR, 4);
	WR8(BB_RING_LEAD, 2);
	WR8(BB_RING_LOCK, 0);
	ring.w = 4;
	ring.abs_w = 4;
	ring.ev = 4;
	ring.started = 1;
	WR16(BB_EN_RING, RD16(BB_EN_RING) | 1U);
}

/* E2..E6 */
static void refill(void)
{
	uint32_t v, lead, rd, wr, rd2, wr2, i, n, d, a, h, h1, c = 0, c2, t = 0, hc, hc1 = 0, used;

	WR16(BB_EN_RING, RD16(BB_EN_RING) & ~1U);
	if (!ring.started)
		return;			/* not ours to serve: stays off */
	v = RD16(BB_RING_WR);		/* low byte write index, high byte read index */
	lead = RD8(BB_RING_LEAD);
	rd = (v >> 8) & 0xFFU;
	wr = v & 0xFFU;
	for (n = 0; n < 4; n++) {	/* coherent indexes */
		rd2 = RD8(BB_RING_RD);
		wr2 = RD8(BB_RING_WR);
		if (rd2 == rd && wr2 == wr)
			break;
		rd = rd2;
		wr = wr2;
	}
	/* the link: the clock with the read index (equal clock reads around it) */
	for (n = 0; ring.link && n < 4; n++) {
		c = RD32(BB_CLOCK) & CTRL_CLK_MASK;
		rd2 = RD8(BB_RING_RD);
		c2 = RD32(BB_CLOCK) & CTRL_CLK_MASK;
		if (c == c2) {
			rd = rd2;
			break;
		}
	}
	/* entries left 1..lead: in time (more than lead: the read index passed us) */
	if (wr != ring.w || (ring.w + CTRL_RING_N - rd) % CTRL_RING_N > lead)
		st.late++;
	t = c + 1U + (ring.w + CTRL_RING_N - rd) % CTRL_RING_N;
	for (i = 0; i < 4; i++) {
		a = ring.w + i;
		d = ring.abs_w + i - ring.ev;
		hc = cl_entry(ring.abs_w + i, &hc1);
		used = 0;
		if (ring.link || ring.idle) {
			h = ring.link ? ctrl_link_entry((t + i) & CTRL_CLK_MASK, &h1) : 0;
			if (!h && hc && !(ring.link && ctrl_link_soon((t + i) & CTRL_CLK_MASK) &&
					  ctrl_cl_guard(ring.abs_w + i))) {
				h = hc;
				h1 = hc1;
				used = 1;
			}
			if (h) {
				WR16(EB_RING + 4U * a, h);
				WR16(EB_RING + 4U * a + 2U, h1);
			} else {
				h = (ring.h0[a] & ~0x8FU) | 0x01U;
				WR16(EB_RING + 4U * a, h);
			}
		} else if (ring.scan) {
			if (ring.pos == 0)
				st.events++;	/* while scanning: windows */
			if (ring.pos < ring.win) {
				h = scan_h0[ring.ch];
				WR16(EB_RING + 4U * a, h);
				WR16(EB_RING + 4U * a + 2U, H1_SLOT | 1U);
			} else {
				h = (ring.h0[a] & ~0x8FU) | 0x01U;
				WR16(EB_RING + 4U * a, h);
			}
			if (++ring.pos == ring.interval) {
				ring.pos = 0;
				ring.ch = ring.ch == 2 ? 0 : ring.ch + 1U;
			}
		} else if (d < 4) {
			h = ev_h0[d];
			WR16(EB_RING + 4U * a, h);
			WR16(EB_RING + 4U * a + 2U, H1_SLOT);
			if (d == 0)
				st.events++;
			else if (d == 3) {
				ring.ev += ring.interval + ctrl_rand(&ring.rnd) % (CTRL_DELAY_MAX + 1U);
				if (ring.cl)	/* not into a page scan window (m8-plan 11.5) */
					ring.ev = ctrl_cl_ps_clear(ring.ev, 4);
			}
		} else if (hc && !cl_guarded(ring.ev - (ring.abs_w + i), ring.abs_w + i)) {
			/* between advertising events: classic */
			h = hc;
			WR16(EB_RING + 4U * a, h);
			WR16(EB_RING + 4U * a + 2U, hc1);
			used = 1;
		} else {
			h = (ring.h0[a] & ~0x8FU) | 0x01U;
			WR16(EB_RING + 4U * a, h);
		}
		ring.h0[a] = (uint16_t)h;
		if (hc && !used)
			ctrl_cl_taken(ring.abs_w + i);	/* the page scan counters */
	}
	ring.w = ring.w + 4U >= CTRL_RING_N ? 0 : ring.w + 4U;
	ring.abs_w += 4;
	WR8(BB_RING_WR, ring.w);
	WR8(BB_RING_LEAD, ring.lead_next);
	ring.lead_next = 4;
	st.refills++;
	st.rx_run = 0;
	WR16(BB_EN_RING, RD16(BB_EN_RING) | 1U);
	if (ring.link)
		ctrl_link_refill_done(c);
	if (ring.cl)
		ctrl_cl_refill_done(ring.abs_w);
}

void ctrl_isr(void)
{
	uint64_t t0 = uptime_us();
	uint32_t s, i, us, served = 0;

	st.irq++;
	s = RD16(BB_ST_SEQ);
	if (s & 1U) {			/* blocks the rest: the poll stops the radio */
		st.seq++;
		st.st178 = s;
		st.stop_req = CTRL_REQ_SEQ;
		irq_line_disable(IRQ_BT);
		served = 1;
	} else {
		s = RD16(BB_ST_TIMER);
		if (s) {
			st.timer++;
			st.st160 |= s;
			served = 1;
			if ((s & TIMER2) && !RD16(EB_TIMER2)) {	/* 0: expired */
				WR16(BB_EN_TIMER, RD16(BB_EN_TIMER) & ~TIMER2);
				if (ring.armed && !ring.started)
					ring_start();
			}
#if CTRL_HCI
			if ((s & TIMER3) && !RD16(EB_TIMER3)) {	/* the role switch (M5.4) */
				WR16(BB_EN_TIMER, RD16(BB_EN_TIMER) & ~TIMER3);
				ctrl_cl_timer();
			}
#endif
		}
		if (RD16(BB_ST_RING) & 1U) {
			st.ring++;
			served = 1;
			refill();
		}
		/* classic scans and the page scan hit (M5.1): served by clearing their
		 * enables, as BBLib2 */
		if (ctrl_cl_on()) {
			s = RD16(BB_ST_CL);
			if (s) {
				st.cl++;
				st.st162 |= s;
				if (ctrl_cl_scan_irq(s))
					served = 1;
			}
		}
		s = RD16(BB_ST_LE);
		if (s) {
			st.le++;
			st.st164 |= s;
			served = 1;
			WR16(BB_ST_LE, s);
			if ((s & LE_CONNECT) && ctrl_link_state() == CTRL_LINK_ARMED)
				ctrl_link_connect(t0);
			if ((s & LE_RX) && ctrl_scan_on()) {
				st.rx++;
				if (++st.rx_run > CTRL_RX_RUN_MAX) {
					ctrl_scan_rx_off();
					irq_line_disable(IRQ_BT);
					st.stop_req |= CTRL_REQ_RXSTORM;
				} else {
					ctrl_scan_rx(t0);
				}
			}
		}
		for (i = 0; i < 4; i++) {
			s = RD16(BB_ST_LEC + 2U * i);
			if (s) {
				st.lec++;
				st.st154 |= s;
				served = 1;
				WR16(BB_ST_LEC + 2U * i, s);
				if (!i)
					ctrl_link_lec(s, t0);
			}
		}
		/* data slot 1: read only, it clears itself (m4-conn-trace.md 1, the
		 * emulator's model), read in every run as BBLib2 reads every link's
		 * status: plan 20 M8.2 S3 (device 1, m8-plan.md 10.7) showed its TX
		 * status (bit 6) arriving in the handler run that ended the LE link
		 * at once (a MIC failure) and holding line 9 with its enable cleared,
		 * so a read only while a link was up left it for the storm stop.
		 * With no link (LE, or classic without a host) up it is only cleared */
		s = RD16(BB_ST_SLOT + 2U * CTRL_SLOT);
		if (s) {
			st.slot++;
			st.st142 |= s;
			served = 1;
			if (ctrl_link_state() == CTRL_LINK_UP || (CTRL_CL_SLOT == CTRL_SLOT && cl_up())) {
				st.rx++;
				if (++st.rx_run > CTRL_RX_RUN_MAX) {
					irq_line_disable(IRQ_BT);
					st.stop_req |= CTRL_REQ_RXSTORM;
				} else if (ctrl_link_state() == CTRL_LINK_UP) {
					ctrl_link_slot(s, t0);
				} else {
					ctrl_cl_slot(s);
				}
			}
		}
		/* with a host the classic link has its own data slot (3, M5.2) */
		if (CTRL_CL_SLOT != CTRL_SLOT && cl_up()) {
			s = RD16(BB_ST_SLOT + 2U * CTRL_CL_SLOT);
			if (s) {
				st.slot++;
				st.st142 |= s;
				served = 1;
				st.rx++;
				if (++st.rx_run > CTRL_RX_RUN_MAX) {
					irq_line_disable(IRQ_BT);
					st.stop_req |= CTRL_REQ_RXSTORM;
				} else {
					ctrl_cl_slot(s);
				}
			}
		}
		/* the piconet clock event of the classic link (m5-classic-trace.md 40) */
		if (cl_up()) {
			s = RD16(BB_ST_PICO + 2U * CTRL_CL_P);
			if (s) {
				st.pico++;
				served = 1;
				ctrl_cl_pico(s);
			}
		}
	}
	if (!served) {
		st.none++;
		/* a source we do not serve keeps the line up: the handler would run
		 * back to back and starve the poll, so mask the line here and let the
		 * poll stop the radio */
		if (++st.none_run >= CTRL_NONE_MAX) {
			if (!(st.stop_req & CTRL_REQ_STORM))
				storm_snap();
			irq_line_disable(IRQ_BT);
			st.stop_req |= CTRL_REQ_STORM;
		}
	} else {
		st.none_run = 0;
	}
	us = (uint32_t)(uptime_us() - t0);
	if (us > st.irq_max_us)
		st.irq_max_us = us;
}
#endif
