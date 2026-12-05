/*
 * ctrl_scan.c: the passive LE scanner of our own controller (plan 20 M3,
 * analysis/bt/ctrl/m3-plan.md section 2). Clean room: written from
 * m3-scan-trace.md (sections 2 to 5: what BBLib2 wrote and read in the
 * emulator), m3-scan-unit.md (what unit 1 showed while it scanned), the
 * M0 notes and the Bluetooth Core Specification (Vol 6, Part B, 2.3: the
 * advertising PDU header), never from the vendor code.
 *
 *   setup     m3-scan-trace.md section 2 rows 1 to 13 in their order: D1..D5
 *             of data slot 1 as advertising (ctrl_slot_setup), 0x4F0A0E and
 *             0x4F0A04 read and written 0 (passive: no SCAN_REQ), 0x4F0A05 = 1,
 *             ScanA at 0x4F101E (the random static address of OWN START,
 *             unused while passive), 0x4F0124 bit 1 (the only receive enable;
 *             bits 5 and 6, the scan response, stay off), 0x4F0A82 = 0x37. No
 *             0x4F0A60, no TX header, no RF register. Timer 2 and the ring:
 *             ctrl_ring_start_scan (ctrl_ring.c, row 14)
 *   receive   0x4F0164 bit 1, from ctrl_isr after it wrote the status back
 *             (section 4): the enable 0x4F0124 bit 1 cleared (one packet per
 *             arming), the header byte 0x4F0A08, the length byte 0x4F0A09,
 *             AdvA at 0x4F103C, the data at 0x4F1090 (length - 6 bytes) and
 *             the low byte of 0x4F0A2A (RSSI) copied into a ring of
 *             CTRL_RX_N packets; then re armed at once: 0x4F0A0E bits 0..1
 *             cleared, the enable set again (the vendor's order; it re arms
 *             from its process pass 0.1 to 10 ms later). A length outside
 *             6..37 is counted as bad and not copied; a full ring counts a
 *             drop. Nothing transmitted, nothing logged, no wait
 *
 * The hardware holds only the last packet (one set of receive registers,
 * m3-scan-unit.md), so it is copied in the handler; the main loop takes
 * the packets with ctrl_scan_pop (ctrl_cmd.c reports them). The ring comes
 * from the heap while a scan runs (ctrl_scan_take before the setup,
 * ctrl_scan_end after the stop and its last pop).
 */
#include "platform.h"
#include "ctrl.h"

#if CTRL_OWN
#include "ctrl_reg.h"

static struct {
	uint32_t on;			/* the setup ran and the packet ring is held */
	uint64_t t0;			/* time of the setup */
	uint32_t w, r;			/* packets written (handler), taken (main) */
	struct ctrl_rx_stats st;	/* kept after the scan for OWN STATUS and STOP */
} rx;

/* CTRL_RX_N packets (768 bytes), from the heap from ctrl_scan_take to
 * ctrl_scan_end only: static RAM is short (plan 20 M8.2, the merge of plans
 * 23 to 25), and only OWN SCAN uses it */
static struct ctrl_rx *pk;

void ctrl_scan_end(void)
{
	uint32_t s = crit_enter();
	struct ctrl_rx *p = pk;

	rx.on = 0;
	pk = 0;
	rx.w = rx.r = 0;
	crit_exit(s);
	mem_free(p);
}

void ctrl_scan_init(void)
{
	uint32_t s;

	ctrl_scan_end();
	s = crit_enter();
	memset(&rx, 0, sizeof(rx));
	crit_exit(s);
}

uint32_t ctrl_scan_take(void)
{
	if (!pk)
		pk = mem_alloc(CTRL_RX_N * sizeof(*pk));
	return pk != 0;
}

uint32_t ctrl_scan_on(void)
{
	return rx.on;
}

uint32_t ctrl_scan_setup(void)
{
	const uint8_t *a = ctrl_adv_addr();
	uint32_t s;

	if (!pk)			/* ctrl_scan_take first */
		return 0;
	s = crit_enter();
	memset(&rx, 0, sizeof(rx));
	crit_exit(s);
	/* rows 1 to 7: D1..D5 of data slot 1 */
	if (!ctrl_slot_setup())
		return 0;
	/* rows 8 to 10: event bits cleared, passive, backoff counter 1 */
	(void)RD8(BB_LE_DONE);
	WR8(BB_LE_DONE, 0);
	(void)RD8(BB_LE_SCANCFG);
	WR8(BB_LE_SCANCFG, 0);
	WR8(BB_LE_BACKOFF, 1);
	/* row 11: ScanA, least significant byte first (two bytes, then a word) */
	WR8(EB_SCANA, a[0]);
	WR8(EB_SCANA + 1U, a[1]);
	WR32(EB_SCANA + 2U, (uint32_t)a[2] | (uint32_t)a[3] << 8 | (uint32_t)a[4] << 16 |
	     (uint32_t)a[5] << 24);
	/* row 12: the receive enable; the handler takes packets from here on */
	s = crit_enter();
	rx.t0 = uptime_us();
	rx.on = 1;
	WR16(BB_EN_LE, RD16(BB_EN_LE) | LE_RX);
	crit_exit(s);
	/* row 13 */
	WR16(BB_LE_LINK0 + 2U, 0x0037);
	return 1;
}

void ctrl_scan_rx(uint64_t now)
{
	struct ctrl_rx *p;
	uint32_t hdr, len, i, v;

	WR16(BB_EN_LE, RD16(BB_EN_LE) & ~LE_RX);
	hdr = RD8(BB_LE_RXHDR);
	len = RD8(BB_LE_RXLEN);
	if (len < CTRL_RX_LEN_MIN || len > CTRL_RX_LEN_MAX) {
		rx.st.bad++;
	} else {
		rx.st.received++;
		rx.st.types[(hdr & 0x0FU) < CTRL_RX_TYPES - 1U ? hdr & 0x0FU : CTRL_RX_TYPES - 1U]++;
		if (rx.w - rx.r >= CTRL_RX_N) {
			rx.st.dropped++;
		} else {
			p = &pk[rx.w % CTRL_RX_N];
			p->us = (uint32_t)(now - rx.t0);
			p->hdr = (uint8_t)hdr;
			p->len = (uint8_t)len;
			v = RD32(EB_RX_ADVA);
			p->addr[0] = (uint8_t)v;
			p->addr[1] = (uint8_t)(v >> 8);
			p->addr[2] = (uint8_t)(v >> 16);
			p->addr[3] = (uint8_t)(v >> 24);
			v = RD16(EB_RX_ADVA + 4U);
			p->addr[4] = (uint8_t)v;
			p->addr[5] = (uint8_t)(v >> 8);
			for (i = 0; i < len - CTRL_RX_LEN_MIN; i += 4) {
				v = RD32(EB_RX_DATA + i);
				p->data[i] = (uint8_t)v;
				p->data[i + 1] = (uint8_t)(v >> 8);
				p->data[i + 2] = (uint8_t)(v >> 16);
				p->data[i + 3] = (uint8_t)(v >> 24);
			}
			p->rssi = (uint8_t)RD16(BB_LE_RSSI);
			rx.w++;
		}
	}
	/* re arm */
	WR8(BB_LE_DONE, RD8(BB_LE_DONE) & ~3U);
	WR16(BB_EN_LE, RD16(BB_EN_LE) | LE_RX);
}

void ctrl_scan_rx_off(void)
{
	WR16(BB_EN_LE, RD16(BB_EN_LE) & ~LE_RX);
}

uint32_t ctrl_scan_pop(struct ctrl_rx *p)
{
	uint32_t s = crit_enter(), ok = pk && rx.w != rx.r;

	if (ok)
		*p = pk[rx.r++ % CTRL_RX_N];
	crit_exit(s);
	return ok;
}

void ctrl_scan_stats(struct ctrl_rx_stats *s)
{
	uint32_t c = crit_enter();

	*s = rx.st;
	crit_exit(c);
}
#endif
