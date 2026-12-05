/*
 * host_ctrl.c: our own controller (plan 20 M2, the ctrl/ sources) on the
 * host, against a recording register layer (ctrl_rd, ctrl_wr of
 * ctrl/ctrl_reg.h) and a small model of the hardware, on virtual time.
 *
 *   host_ctrl test <ctrl-expected.txt>   the checks below; exit code 0 if all pass
 *   host_ctrl pty                        a simulator for tools/tbx.py over a pseudo
 *                                        terminal (test/check_tbx_own.py)
 *
 * The model (analysis/bt/ctrl/m1-emulator.md section 3 and m2-recipe.md):
 *   - every access costs 1 us; the baseband and its shared RAM and RF
 *     registers answer only with the clock on (0x400010 bits 8, 9) and the
 *     reset released (bits 24, 25): any other access is counted as a bus
 *     hang; the reset clears 0x4F0000..0x4F0FFF
 *   - the clock 0x4F0808 counts from 0 at the reset release, one count per
 *     1250 us (or stands still: FREEZE); timer 2 (EBRAM 0x4F1300) counts
 *     down one per half count, its status 0x4F0160 bit 2 is level (counter
 *     0 with its enable set)
 *   - the ring: one entry per count, the read index 0x4F0005 advances and
 *     wraps at 40; the refill status 0x4F015C bit 0 is latched (enable
 *     set) on the step after which (write index minus read index) modulo 40
 *     equals the lead count 0x4F0002
 *   - statuses: pending = status AND enable; clearing an enable clears its
 *     latched status; 0x4F0164 and 0x4F0154.. are write one to clear
 *   - RF 0x66: after 0x3604 bit 2 reads set for ADPLL reads, then clear;
 *     RF 0x3C0..0x3D4 answer the values measured on unit 1
 *   - IRQ 9 is taken at any access of main code outside a critical section
 *     (optionally after a random delay, or held back for a while)
 *   - the air (plan 20 M3, as the emulator's air model, m3-scan-trace.md
 *     section 7): advertisers of a chosen PDU header, address, data, length
 *     byte and RSSI, each due once per period and heard in the first entry
 *     of kind 0x83 after that (any channel); heard with the enable 0x4F0124
 *     bit 1 set, a packet fills 0x4F0A08, 0x4F0A09, AdvA at 0x4F103C, the
 *     data at 0x4F1090 (zero padded to 32 bytes), 0x4F0A2A (low byte) and
 *     sets 0x4F0A0E bit 0 and the status 0x4F0164 bit 1; with the enable
 *     clear it is lost; a packet over one not yet taken overwrites it
 *
 * Checks (test): the bring up against the emulator trace of BBLib2
 * (ctrl-expected.txt: every write of ours appears there for the same
 * phase with the same value; exceptions: RamBase, AdvA, the advertising
 * data and the type value, checked against our own values), the steps of
 * the minimum recipe in order with their waits, no RF access after M19, no
 * access with the clock gated, a stopped clock or an ADPLL that never
 * locks ends in a reported error with the radio off; the stop sequence;
 * the refusals; the sequencer end, LE status write back and interrupt
 * storm stops; BT PEEK; then four sessions of 15 minutes (an hour) with a
 * jittered IRQ delay: refills never behind, events only on 37, 38, 39 as
 * lead plus three entries, spaced by the interval plus 0..8 ticks, padding
 * as recipe E4, the automatic stop at 15 minutes, the handler short and
 * silent, about 200 interrupts per second; and a 60 ms IRQ blackout the
 * ring recovers from.
 *
 * Scanning (M3): the setup writes in the trace's order and against
 * BBLib2's scan trace (phases scan and scanring of ctrl-expected.txt;
 * ScanA checked against our address), the ring (kind 0x83 only, never
 * 0x82, channels 37, 38, 39 in turn, window / 1.25 ms entries each, the
 * windows the interval apart, padding as E4), the receive copy and the re
 * arm order in the handler, the report lines and both filters, bad
 * lengths, a full packet ring, a packet over one not yet taken, a receive
 * storm, scanning and advertising refusing each other, 15 minutes of
 * scanning ending by the automatic stop, the handler short and silent.
 *
 * Plan 20 M4.2: the model also has the AES engine (0x4F0D02 bit 12: AES-128
 * of 0x4F1780 under the key at 0x4F1790, both read and the result written
 * least significant byte first, done and OK set, m1-emulator.md 3.6), data
 * PDUs of up to 251 bytes both ways, a hook for the central's data PDUs
 * (cen_data_hook: test/host_ownhost.c's GATT client includes this file with
 * HOST_CTRL_LIB, which leaves out main and flash_read) and the script items
 * enc:<Rand 16 hex><EDIV 4 hex> and skip:N (the central silent for N events,
 * then on as before).
 *
 * Plan 20 M4.2 part B: the model encrypts. The crypto context of data slot 1
 * (0x4F13E0: control word bit 0 RX decryption, bit 1 TX encryption, the
 * session key at +4 and the IV at +0x14 as least significant byte first
 * memory, the 6 byte TX and RX packet counters at +0x1C and +0x22, which the
 * model keeps counting) drives AES-CCM as the Core spec's Vol 6, Part E
 * defines it (le_ccm, checked against the spec's sample data by
 * test/host_ownhost.c): a received PDU is decrypted and its MIC checked, the
 * buffer gets the length byte with the MIC and the payload without it (the
 * trace's reading, m4-conn-trace.md 5.4); a bad MIC stores nothing,
 * acknowledges nothing and latches 0x4F0154 bit 4 (the MIC failure as
 * ctrl_link.c reads it, inferred). A PDU sent while the TX bit is set goes
 * out encrypted with the TX counter, which counts on at its acknowledgement.
 * The central does its half of the encryption start and pause (Core spec
 * 5.1.3) with its own copy of the keys (cen.cr: the LTK the test gives it),
 * checks every encrypted PDU of the peripheral and counts the bad ones;
 * script items enc[:<Rand><EDIV>[:<SKDm 16 hex><IVm 8 hex>]], pause (LL_PAUSE_ENC_REQ),
 * badmic (an LL_PING_REQ with a wrong MIC). Writes to the crypto context, and
 * 0x4F0114 writes that change bit 4, are logged (crlog).
 *
 * Plan 20 M5.1 (classic without a host, ctrl_classic.c, ctrl_l2cap.c; CTRL=own
 * only, left out with CTRL_HCI): the model gets a scripted classic master (cp,
 * see its comment) written from m5-classic-trace.md and the Core spec, not
 * from our code: inquiry responses with the EIR, the page scan hit with the
 * FHS block as the unit holds it, one exchange per count in the link's ring
 * entries, the no receive counter, the piconet clock event; and the heap
 * (mem_alloc, mem_free, counted). Checks: the test's own sync words against
 * the notes' three values; the classic prep and scan setup in the trace's
 * order and against ctrl-expected.txt phase classic; the scan windows and
 * inquiry responses; the hit and the slave's setup in one handler run in the
 * trace's order; every LMP and L2CAP answer, the loopback, a held RX buffer,
 * supervision three ways, the au_rand guard (never 0x06; CTRL_KEY_MISSING
 * 1: LMP_not_accepted 0x06, the link stays, and only this part runs), our
 * detach, the stops; LE advertising on time with the link up; the shift
 * commands; the refusals; the handler's limits as for the LE link.
 *
 * Plan 20 M5.2 (classic with a host, test/host_clhci.c includes this file
 * with CTRL_HCI): the classic master also authenticates and encrypts (Core
 * spec Vol 2 Part C 4.2.1 and 4.2.5; m5-classic-trace.md 15 to 22): its own
 * challenge with SRES checked against E1 under its key, answers to the
 * slave's challenge, the encryption mode, key size and start or stop as
 * master (its own or after the slave's mode request, the transaction ID
 * carried through), the crypto context of the classic data slot checked at
 * the slave's LMP_accepted against E3 with the ACO of the last
 * authentication either way and the key reduction (ctrl_crypto.c: proven
 * apart against the Core spec sample data), every write to that context
 * logged; data both ways only with the context on (E0 is hardware: payloads
 * in clear in the model); multi slot packets: after the slave's
 * LMP_max_slot it sends DH3 (183 bytes) or DH5 (339), heard only when the
 * ring entries of all the counts the packet and the answer take are the
 * link's, stored only when the RX descriptor's armed size takes it.
 *
 * Plan 20 M5.3: the master also pairs by Secure Simple Pairing with P-192
 * as a phone does it (Core spec Vol 2 Part C 4.2.7, Part H 7;
 * m5-classic-trace.md L23 to L30), with ctrl_crypto.h's functions and a
 * made up private key: as initiator (script item pair: TID 0, IO
 * capability DisplayYesNo, MITM general bonding; its public key first, its
 * nonce after the slave's commitment, which it checks, its Ea, the slave's
 * Eb checked; then its challenge under the new key, waiting for the
 * slave's challenge) and as responder to the slave's
 * LMP_IO_capability_req (its key after the slave's, its commitment, its
 * nonce, the slave's Ea checked, its Eb, then after the slave's challenge
 * its own, TID 0); g() kept for the test, the link key as HCI carries it;
 * the faults cp.sp_fault (a wrong commitment, a wrong check value, a public
 * key off the curve, its user saying no) and cp.sp_refuse.
 *
 * Plan 20 M5.4: the same phone also page scans and answers our page, then
 * runs the link as slave with our hardware as the master (cp.slave; the
 * comment above cs_tid): the page command and the page slots, its checks of
 * the access codes, repetition mode and piconet before it answers, our FHS
 * as it takes it, 0x4F0162 bit 6; the master hardware's exchange (our TX
 * buffer or POLL, its packet or NULL, DH3 and DH5 over the link's or its
 * idle entries, acknowledgement in the same exchange, the no receive
 * counter); LMP as a slave answers the pager (version, timing, the host
 * connection then its setup complete), our encryption as master checked at
 * the start request (receive on with E3's key) and at our 0x0003, the TID
 * of every PDU of ours; its own requests with TID 1. The role switch
 * (m5-classic-trace.md 43, its air model decisions L44 to L51; the comment
 * above cs_switch): the phone asks for it (at our host connection request,
 * or as a script item), the hardware's part at the instant (timer 3 of the
 * model counts down as timer 2 does; 0x4F0162 bit 2 clears when read), and
 * after the switch the same phone as the master of piconet 1.
 *
 * Ablation (ctrl.h, README "Finding the needed steps"): for each of the
 * skippable rows, a session with only that row skipped (START skip=ID,
 * ADV, STOP; START, SCAN, STOP) writes exactly the baseline's writes less
 * those of the row, in the bring up, in the ADV command and in the SCAN
 * command (D13: the ring start at once, the timer never written), the three
 * tick waits are shorter by their length, the replies, log lines, STATUS
 * and the ring and window checks still pass, the set is gone after STOP;
 * all rows together; IDs that are unknown or not skippable (the RF power
 * block, M7, M8, M9, M2, the RF list, rows the code does not have) refused
 * with no register access; STEPS.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "platform.h"
#include "drivers.h"
#include "app.h"
#include "stage1.h"
#include "bt.h"
#include "ctrl.h"
#include "ctrl_reg.h"
#include "host_bt_aes.h"
#include "ctrl_crypto.h"

#define BB_LO           0x004F0000U
#define BB_N            0x2400U
#define RING_LO         0x004F1100U
#define RING_HI         0x004F11A0U
#define STEP_US         125U

static const uint16_t unit_tab[CTRL_ADPLL_TAB] = {	/* m1-emulator.md section 10 */
	0x03E7, 0x03F2, 0x03EA, 0x03CC, 0x03D5, 0x03CD, 0x03E1, 0x03BD, 0x03BA, 0x03D3, 0x03C3,
};

static int failures, verbose, pty_mode;
static int pty = -1;

static void check(int ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void check(int ok, const char *fmt, ...)
{
	va_list ap;

	printf("%s", ok ? "ok   " : "FAIL ");
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
	if (!ok)
		failures++;
}

/* ---- the model ------------------------------------------------------------------------------ */

static uint64_t now_us;
static uint8_t mem[BB_N];
static uint32_t clk2, c8, anabus;
static uint64_t clk_start, half_done;
static int frozen, freeze_on_adpll;
static uint32_t adpll_busy_reads, adpll_reads;
static int radio_clk_set;		/* 0x4F08BE bit 15 written (C30) */
static int force_any, force_storm;	/* any nonzero status is pending; always pending */
static uint64_t irq_hold_until, irq_due;
static uint32_t irq_jitter_us, rnd = 12345;
static uint32_t cur_h0;			/* the ring entry being run */
static int rx_stuck;			/* 0x4F0164 bit 1 latches again whenever its enable is set */

#define AIR_N           6U
static struct air_src {			/* an advertiser of the air model (M3) */
	int on;
	uint8_t hdr, len;		/* header byte 0, length byte (6 + data unless bad) */
	uint8_t addr[6];		/* least significant byte first */
	uint8_t data[32];
	int8_t rssi;
	uint64_t period, next;
	uint32_t heard, lost;		/* delivered; due in a scan entry with the enable off */
} air[AIR_N];
static struct {
	uint32_t delivered, lost, overwritten;
	uint32_t taken[16], taken_bad;	/* per PDU type (good length), bad length: delivered
					 * less those overwritten before the handler took them */
	int last;			/* source of the last packet delivered, -1 none */
} airst;

static int air_bad(const struct air_src *a)
{
	return a->len < 6 || a->len > 37;
}

static struct {				/* model findings */
	uint32_t gated, rf_after, status_writes, isr_logs, unknown;
	uint32_t isr_runs, isr_acc, isr_acc_max;
	uint32_t rf_reads;
	uint32_t dcache;		/* ctrl_dcache calls */
	uint32_t aes;			/* AES engine runs (M4.2) */
} mdl;

/* IRQ line 9 and the critical sections */
static void (*irq9)(void);
static int line9, in_isr;
static uint32_t crit_nest;

static uint32_t m16(uint32_t a)
{
	return (uint32_t)mem[a - BB_LO] | (uint32_t)mem[a - BB_LO + 1] << 8;
}

static void s16(uint32_t a, uint32_t v)
{
	mem[a - BB_LO] = (uint8_t)v;
	mem[a - BB_LO + 1] = (uint8_t)(v >> 8);
}

static int bb_ok(void)
{
	return (clk2 & CLK2_BB_CLOCK) == CLK2_BB_CLOCK &&
	       (clk2 & (CLK2_BB_RESET1 | CLK2_BB_RESET2)) == (CLK2_BB_RESET1 | CLK2_BB_RESET2);
}

static uint32_t ticks(void)
{
	return (uint32_t)(half_done / 2U);
}

/* ---- the ring checker (fed by the model) ----------------------------------------------------- */

static struct {
	int on;				/* E1 seen (read index set to 0) */
	uint64_t start_us;
	uint64_t last_write[CTRL_RING_N], last_run[CTRL_RING_N];
	uint32_t last_h0[CTRL_RING_N];
	uint32_t prev_run_h0;
	int ev_state;			/* next channel expected - 37, -1 none */
	uint32_t ev_tick;		/* start tick of the event being run */
	int64_t last_ev;
	uint32_t interval;		/* expected ticks, 0: spacing not checked */
	uint32_t events, bad_kind, bad_ch, bad_seq, stale, bad_pad, bad_h1, h1_writes;
	uint32_t spacing_bad, dmin, dmax, runs;
	uint32_t ev_moved;		/* events moved past a page scan window (m8-plan 11.5) */
	int h1_ok_entry;		/* the entry whose event h0 was just written, -1 none */
	/* scanning (M3): windows of kind 0x83 entries */
	int scan;
	uint32_t win;			/* expected entries per window; interval: between starts */
	uint32_t wrun, wch, wstart;	/* the window being run: entries so far, channel, tick */
	uint32_t wstarted, windows, bad_win;	/* windows begun, ended, of the wrong length */
	uint32_t w82, w83;		/* first halfwords written of kind 0x82, 0x83 */
	/* the link (M4.1): any first halfword that is not the padding of the entry is an
	 * event entry and must be followed by its second halfword (0x2001, or 0x2000 when
	 * advertising again) */
	int link, need_h1, last_h0_e;
	/* classic (M5.1): kind 3 and 0x0A entries with 0x60 in bits 8..14 allowed too; their
	 * second halfword 4001 (page scan, the link) or 4002 (inquiry scan); runs counted */
	int cl;
	uint32_t cl_kind, cl_run, cl_start;	/* the run being run: h0, entries, tick */
	uint32_t cl_ps, cl_is, cl_link;		/* page scan and inquiry scan windows, link entries */
	uint32_t cl_ps_bad, cl_is_bad, cl_gap_bad, cl_h1_bad, cl_is_off_bad;
	int64_t cl_ps_last, cl_is_last;
} chk;

static int is_cl_h0(uint32_t v)
{
	/* M6.2: the link's entries (kind 3) may carry bit 12 (AFH), 0x70 */
	return (((v >> 8) & 0x7FU) == 0x60U && ((v & 0x8FU) == 0x03U || (v & 0x8FU) == 0x0AU)) ||
	       (((v >> 8) & 0x7FU) == 0x70U && (v & 0x8FU) == 0x03U);
}

/* the end of a classic run: a page scan or inquiry scan window of 9 entries,
 * 1024 or 2048 counts after the one before; inquiry 512 after a page scan's */
static void chk_cl_end(void)
{
	int64_t d;

	if (!chk.cl_run)
		return;
	if (chk.cl_kind == 0x6003U) {
		chk.cl_ps++;
		chk.cl_ps_bad += chk.cl_run != 9U;
		d = chk.cl_ps_last >= 0 ? (int64_t)chk.cl_start - chk.cl_ps_last : 1024;
		chk.cl_gap_bad += d != 1024;
		chk.cl_ps_last = chk.cl_start;
	} else if (chk.cl_kind == 0x600AU) {
		chk.cl_is++;
		chk.cl_is_bad += chk.cl_run != 9U;
		d = chk.cl_is_last >= 0 ? (int64_t)chk.cl_start - chk.cl_is_last : 2048;
		chk.cl_gap_bad += d != 2048;
		chk.cl_is_off_bad += chk.cl_ps_last < 0 || (int64_t)chk.cl_start - chk.cl_ps_last != 512;
		chk.cl_is_last = chk.cl_start;
	} else {
		chk.cl_link += chk.cl_run;
	}
	chk.cl_run = 0;
}

static void chk_cl_run(uint32_t h0, uint32_t h1, uint32_t t)
{
	uint32_t kind = h0 & 0x8FU;

	if (!is_cl_h0(h0)) {
		chk_cl_end();
		return;
	}
	if (h1 != (CTRL_CL_P << 14 | (kind == 0x0AU ? CTRL_CL_EIR_SLOT : CTRL_CL_SLOT)) ||
	    (kind == 0x0AU && (h0 & 0x70U)))
		chk.cl_h1_bad++;
	if (chk.cl_run && h0 == chk.cl_kind) {
		chk.cl_run++;
		return;
	}
	chk_cl_end();
	chk.cl_kind = h0;
	chk.cl_run = 1;
	chk.cl_start = t;
}

static void cen_on_run(uint32_t n, uint32_t h0, uint32_t h1);
static void cen_step(void);
static void cen_sto_load(uint32_t v);
static void cp_on_run(uint32_t n, uint32_t h0, uint32_t h1);
static void cp_step(void);
static uint32_t cp_read(uint32_t a, uint32_t w, int *hit);
static void cp_write(uint32_t a, uint32_t w, uint32_t v);

static void chk_reset(uint32_t interval)
{
	uint32_t i;

	memset(&chk, 0, sizeof(chk));
	for (i = 0; i < CTRL_RING_N; i++)
		chk.last_h0[i] = 0x6001;	/* M8 */
	chk.ev_state = -1;
	chk.last_ev = -1;
	chk.interval = interval;
	chk.dmin = 0xFFFFFFFFU;
	chk.h1_ok_entry = -1;
	chk.need_h1 = chk.last_h0_e = -1;
}

/* scanning: windows of win ticks, interval ticks apart */
static void chk_reset_scan(uint32_t win, uint32_t interval)
{
	chk_reset(interval);
	chk.scan = 1;
	chk.win = win;
}

static int is_event_h0(uint32_t v)
{
	return chk.scan ? v == 0x2583 || v == 0x2683 || v == 0x2783 :
	       v == 0x2801 || v == 0x2582 || v == 0x2682 || v == 0x2782;
}

static void chk_window_end(void)
{
	if (chk.wrun != chk.win)
		chk.bad_win++;
	chk.windows++;
	chk.wrun = 0;
}

/* a run of the scan ring: kind 0x83 on 37..39 with 2001, or kind 1 */
static void chk_run_scan(uint32_t kind, uint32_t ch, uint32_t h1, uint32_t t)
{
	if (kind != 0x01 && kind != 0x83)
		chk.bad_kind++;
	if (kind != 0x83) {
		if (chk.wrun)
			chk_window_end();
		return;
	}
	if ((ch != 37 && ch != 38 && ch != 39) || h1 != ((CTRL_SLOT << 13) | 1U))
		chk.bad_ch++;
	if (chk.wrun && ch == chk.wch) {
		chk.wrun++;
		return;
	}
	if (chk.wrun)
		chk_window_end();
	if (chk.wstarted && (ch != (chk.wch == 39 ? 37U : chk.wch + 1U)))
		chk.bad_seq++;
	if (chk.wstarted && t - chk.wstart != chk.interval)
		chk.spacing_bad++;
	chk.wch = ch;
	chk.wstart = t;
	chk.wrun = 1;
	chk.wstarted++;
}

static void chk_write(uint32_t a, uint32_t v)
{
	uint32_t e = (a - RING_LO) / 4U;

	if (chk.link) {
		if ((a - RING_LO) % 4U == 0) {
			if (chk.need_h1 >= 0)
				chk.bad_h1++;	/* an event entry without its second halfword */
			chk.need_h1 = v == ((chk.last_h0[e] & ~0x8FU) | 0x01U) ? -1 : (int)e;
			chk.last_h0_e = (int)e;
			chk.w82 += (v & 0x8FU) == 0x82U;
			chk.last_h0[e] = v;
			chk.last_write[e] = now_us;
		} else {
			chk.h1_writes++;
			if (chk.last_h0_e != (int)e || (v != 0x2001U && v != 0x2000U))
				chk.bad_h1++;
			chk.need_h1 = chk.last_h0_e = -1;
		}
		return;
	}
	if ((a - RING_LO) % 4U == 0) {
		chk.w82 += (v & 0x8FU) == 0x82U;
		chk.w83 += (v & 0x8FU) == 0x83U;
		if (is_event_h0(v) || (chk.cl && is_cl_h0(v))) {
			chk.h1_ok_entry = (int)e;
		} else {
			chk.h1_ok_entry = -1;
		}
		if (chk.on && !is_event_h0(v) && !(chk.cl && is_cl_h0(v)) &&
		    v != ((chk.last_h0[e] & ~0x8FU) | 0x01U))
			chk.bad_pad++;
		chk.last_h0[e] = v;
		chk.last_write[e] = now_us;
	} else {
		chk.h1_writes++;
		if (chk.cl && chk.h1_ok_entry == (int)e && is_cl_h0(chk.last_h0[e]))
			chk.cl_h1_bad += v != ((chk.last_h0[e] & 0x8FU) == 0x0AU ? 0x4002U : 0x4001U);
		else if (v != ((CTRL_SLOT << 13) | (chk.scan ? 1U : 0)) || chk.h1_ok_entry != (int)e)
			chk.bad_h1++;
		chk.h1_ok_entry = -1;
	}
}

static void chk_run(uint32_t pos, uint32_t h0, uint32_t h1, uint64_t at)
{
	uint32_t kind = h0 & 0x8FU, ch = (h0 >> 8) & 0x7FU, t = ticks();
	int64_t d;

	if (chk.on) {
		chk.runs++;
		if (at > chk.start_us + 4U * CTRL_TICK_US + CTRL_TICK_US / 2U &&
		    chk.last_write[pos] <= chk.last_run[pos])
			chk.stale++;
		if (chk.cl)
			chk_cl_run(h0, h1, t);
		if (chk.scan)
			chk_run_scan(kind, ch, h1, t);
		else if (kind != 0x01 && kind != 0x82 && !(chk.cl && is_cl_h0(h0)))
			chk.bad_kind++;
		if (!chk.scan && kind == 0x82 &&
		    ((ch != 37 && ch != 38 && ch != 39) || h1 != (CTRL_SLOT << 13)))
			chk.bad_ch++;
		if (!chk.scan && kind == 0x82) {
			if (ch == 37 && chk.ev_state == -1 && chk.prev_run_h0 == 0x2801) {
				chk.ev_state = 1;
				chk.ev_tick = t - 1;
			} else if (chk.ev_state >= 1 && ch == 37U + (uint32_t)chk.ev_state) {
				if (++chk.ev_state == 3) {
					chk.events++;
					if (chk.last_ev >= 0) {
						d = (int64_t)chk.ev_tick - chk.last_ev;
						/* later than the delay allows only when its lead
						 * comes right after a page scan window (9 entries)
						 * it would have cut: m8-plan 11.5 */
						if (chk.interval && chk.cl && d > chk.interval + CTRL_DELAY_MAX &&
						    d <= chk.interval + CTRL_DELAY_MAX + 9 + 3 &&
						    chk.cl_ps_last >= 0 && (int64_t)chk.ev_tick == chk.cl_ps_last + 9)
							chk.ev_moved++;
						else {
							if (chk.interval && (d < chk.interval ||
									     d > chk.interval + CTRL_DELAY_MAX))
								chk.spacing_bad++;
							if ((uint64_t)(d - chk.interval) < chk.dmin)
								chk.dmin = (uint32_t)(d - chk.interval);
							if ((uint64_t)(d - chk.interval) > chk.dmax && d >= chk.interval)
								chk.dmax = (uint32_t)(d - chk.interval);
						}
					}
					chk.last_ev = chk.ev_tick;
					chk.ev_state = -1;
				}
			} else {
				chk.bad_seq++;
				chk.ev_state = -1;
			}
		} else if (chk.ev_state != -1) {
			chk.bad_seq++;
			chk.ev_state = -1;
		}
	}
	chk.prev_run_h0 = h0;
	chk.last_run[pos] = at;
}

static void ring_step(uint64_t at)
{
	uint32_t size = mem[BB_RING_SIZE - BB_LO] ? mem[BB_RING_SIZE - BB_LO] : CTRL_RING_N;
	uint32_t r = mem[BB_RING_RD - BB_LO] % size, w, lead;

	cur_h0 = m16(RING_LO + 4U * r);
	chk_run(r, cur_h0, m16(RING_LO + 4U * r + 2U), at);
	cen_on_run(ticks(), cur_h0, m16(RING_LO + 4U * r + 2U));
	cp_on_run(ticks(), cur_h0, m16(RING_LO + 4U * r + 2U));
	r = (r + 1U) % size;
	mem[BB_RING_RD - BB_LO] = (uint8_t)r;
	w = mem[BB_RING_WR - BB_LO];
	lead = mem[BB_RING_LEAD - BB_LO];
	if ((m16(BB_EN_RING) & 1U) && (w + CTRL_RING_N - r) % CTRL_RING_N == lead)
		s16(BB_ST_RING, m16(BB_ST_RING) | 1U);
}

static void air_deliver(uint32_t k)
{
	struct air_src *a = &air[k];
	uint32_t i;

	if ((m16(BB_ST_LE) & LE_RX) && airst.last >= 0) {
		airst.overwritten++;
		if (air_bad(&air[airst.last]))
			airst.taken_bad--;
		else
			airst.taken[air[airst.last].hdr & 0xFU]--;
	}
	mem[BB_LE_RXHDR - BB_LO] = a->hdr;
	mem[BB_LE_RXLEN - BB_LO] = a->len;
	for (i = 0; i < 6; i++)
		mem[EB_RX_ADVA - BB_LO + i] = a->addr[i];
	for (i = 0; i < 32; i++)
		mem[EB_RX_DATA - BB_LO + i] = a->data[i];
	s16(BB_LE_RSSI, (uint8_t)a->rssi);
	mem[BB_LE_DONE - BB_LO] |= 1U;
	s16(BB_ST_LE, m16(BB_ST_LE) | LE_RX);
	a->heard++;
	airst.delivered++;
	if (air_bad(a))
		airst.taken_bad++;
	else
		airst.taken[a->hdr & 0xFU]++;
	airst.last = (int)k;
}

/* each advertiser due: heard in a kind 0x83 entry (D1), latched only with the
 * enable set (D2) */
static void air_step(void)
{
	uint32_t k;

	if ((cur_h0 & 0x8FU) != 0x83U)
		return;
	for (k = 0; k < AIR_N; k++) {
		struct air_src *a = &air[k];

		if (!a->on || now_us < a->next)
			continue;
		if (m16(BB_EN_LE) & LE_RX)
			air_deliver(k);
		else {
			a->lost++;
			airst.lost++;
		}
		do
			a->next += a->period;
		while (a->next <= now_us);
	}
}

static void model_sync(void)
{
	uint64_t h, at;
	uint32_t t2;

	if (!bb_ok() || frozen)
		return;
	h = (now_us - clk_start) / (CTRL_TICK_US / 2U);
	while (half_done < h) {
		half_done++;
		at = clk_start + half_done * (CTRL_TICK_US / 2U);
		t2 = m16(EB_TIMER2);
		if (t2)
			s16(EB_TIMER2, t2 - 1U);
		t2 = m16(EB_TIMER3);	/* M5.4: timer 3 the same way */
		if (t2)
			s16(EB_TIMER3, t2 - 1U);
		if (!(half_done & 1U))
			ring_step(at);
	}
	air_step();
	cen_step();
	cp_step();
}

static uint32_t timer_level(void)
{
	return ((m16(BB_EN_TIMER) & 4U) && !m16(EB_TIMER2) ? 4U : 0) |
	       ((m16(BB_EN_TIMER) & TIMER3) && !m16(EB_TIMER3) ? TIMER3 : 0);
}

static uint32_t status_rd(uint32_t a)
{
	return a == BB_ST_TIMER ? timer_level() : m16(a);
}

static int pending(void)
{
	uint32_t o;

	if (!bb_ok())
		return force_storm;
	for (o = 0; o <= 0x3AU; o += 2) {
		uint32_t st = status_rd(0x004F0140U + o);

		if (st & m16(0x004F0100U + o))
			return 1;
		/* plan 20 M8.2 S3, device 1: data slot 1's status held line 9 with its
		 * enable cleared (0x4F0142 = 0x0040, 0x4F0102 = 0, after the link had
		 * ended in the same handler run) */
		if (o == 2U * CTRL_SLOT && st)
			return 1;
		if (force_any && st)
			return 1;
	}
	return force_storm;
}

static void record(char rw, uint32_t a, uint32_t w, uint32_t v);

static void maybe_irq(void)
{
	uint32_t acc0;

	if (in_isr || crit_nest || !line9 || !irq9)
		return;
	if (!pending()) {
		irq_due = 0;
		return;
	}
	if (!irq_due) {
		rnd ^= rnd << 13;
		rnd ^= rnd >> 17;
		rnd ^= rnd << 5;
		irq_due = now_us + 1U + (irq_jitter_us ? rnd % irq_jitter_us : 0);
	}
	if (now_us < irq_due || now_us < irq_hold_until)
		return;
	irq_due = 0;
	record('E', 0, 0, 0);
	in_isr = 1;
	acc0 = mdl.isr_acc;
	irq9();
	in_isr = 0;
	record('X', 0, 0, 0);
	mdl.isr_runs++;
	if (mdl.isr_acc - acc0 > mdl.isr_acc_max)
		mdl.isr_acc_max = mdl.isr_acc - acc0;
}

static void advance_to(uint64_t t)
{
	uint64_t end;

	while (now_us < t) {
		now_us = now_us + STEP_US < t ? now_us + STEP_US : t;
		model_sync();
		maybe_irq();
		/* a status still pending takes the handler again as soon as it is due,
		 * not only at the next step (back to back, as the line stays up); for
		 * at most one more step */
		end = now_us + STEP_US;
		while (now_us < end && line9 && irq9 && !crit_nest && now_us >= irq_hold_until &&
		       pending()) {
			now_us++;
			model_sync();
			maybe_irq();
		}
	}
}

/* ---- the central (plan 20 M4.1) ------------------------------------------------------------- */

/*
 * A scripted LE central like the emulator's (tools/bbemu/conn.py, m4-conn-trace.md
 * section 8), with the hardware's part of the peripheral. It connects after the
 * adv_event-th entry of kind 0x82 on channel 37 (with 0x4F0124 bit 8 set: the header
 * 0x4F0A0C, InitA 0x4F1036, the LLData 0x4F10E6, the capture pair at the end of the
 * CONNECT_IND 758 us into that count, status 0x4F0164 bit 8), then sends one packet
 * per event at its own anchors (the transmit window start plus anchor_off, then every
 * interval, with a drift), hops with its own channel selection algorithm 1 (t_csa1,
 * written apart from ctrl_link.c's) and keeps SN and NESN. The packet is heard only if
 * the ring runs a kind 0x85 entry with 0x2001 on the central's channel in the anchor's
 * count; then the capture pair, 0x4F0154 bits 1, 2 (and 0 the first time), the
 * acknowledgement of the peripheral's TX buffer (+6 = 0, flag 1, 0x4F020E = the buffer,
 * 0x4F0142 bit 6 + b), the store into RamBase + the RX offset (with the RX flag 0 only;
 * empty PDUs not stored; +6 grows, the flag set, 0x4F0142 bit 1), the answer from the
 * TX buffer whose flag is 0, and bit 5 at the end of the exchange. The supervision
 * count is loaded by writes to 0x4F0A8E and at every heard event, one count per
 * sto_unit_us; running out latches bit 3. Script items: idle:N, version,
 * feature[:byte 0 hex], length, ping, mtu, data:<hex> (LLID 2), cont:<hex> (LLID 1),
 * update[:interval[:offset[:size]]], chmap[:map hex], enc, unknownop, badlen (a
 * version PDU 3 bytes long), terminate, silence.
 */
#define CEN_EVN         20000U
#define CEN_RXN         128U
#define CEN_REQN        64U

static char phase;
static uint32_t recording;

struct cpdu {
	int llid, len;
	uint8_t b[CTRL_LL_MAX + 1];
	char tag[12];
};

struct cev {				/* one event of the central */
	uint32_t evt, n, ch, heard;
	uint32_t h0, h1, a84, a88;	/* the entry run in the anchor's count, the pair then */
	int first;			/* count of the first 0x85 entry on its channel, from the
					 * anchor's count (0 or below; 1: none in the anchor's) */
	uint64_t t;
	int c_llid, c_len, c_op;
};

struct crx {				/* a PDU of the peripheral, new to the central */
	uint32_t evt;
	int llid, len, enc;		/* enc: it went out encrypted */
	uint8_t b[CTRL_LL_MAX + 1];
	uint32_t type, flags, off, buf;
};

struct creq {				/* a control PDU of the central, stored by the hardware */
	uint32_t evt;
	uint8_t op;
};

static struct central {
	int armed, adv_event, adv_seen, tweak;
	uint8_t inita[6];
	uint32_t aa, crc, win_size, win_off, interval, latency, timeout, hop, sca;
	uint8_t map[5], feat;
	uint32_t anchor_off, sto_unit_us;
	int drift_ppm;
	char script[600];
	uint32_t sp;
	int connected, stopped, stop_after_ack;
	uint64_t ci_due, ci_t, anchor, closed_due, sto_deadline;
	uint32_t interval_us, evt, last_unm, leave_after;
	int c_sn, c_nesn, p_sn, p_nesn;
	int have_tx;
	struct cpdu c_tx, q[24];
	int qn;
	uint32_t idle_left, skip_left;
	struct { int on; uint32_t instant, interval, off, size; } upd;
	struct { int on; uint32_t instant; uint8_t map[5]; } chm;
	int p_tx, p_buf, tx_next;
	struct crx p_pdu;
	int established, sent_version;
	uint32_t upd_instant, chm_instant;	/* of the PDUs sent */
	uint32_t a84_in_event;		/* 0x4F0A84 written between an anchor and its window closed */
	/* results */
	uint32_t nev, heard, missed, sto_fired, bad_dma, rx_stored, rx_lost, cis, q_full;
	uint32_t runs82_after, bad85;	/* after the connect: kind 0x82 entries run; 0x85 entries
					 * run off the data channels or with another second halfword */
	struct cev ev[CEN_EVN];
	struct crx rx[CEN_RXN];
	uint32_t nrx;
	struct creq req[CEN_REQN];
	uint32_t nreq;
	uint32_t run_n[64], run_h0[64], run_h1[64];
	uint32_t run85[9], run_len, run_ch;	/* runs of 0x85 entries on one channel, by length */
	struct {			/* the encryption (M4.2 part B) */
		int tx, rx;		/* the central encrypts, decrypts */
		int wrong;		/* its LTK differs from the one it is given */
		int corrupt;		/* the next encrypted PDU gets a wrong MIC */
		uint8_t ltk[16];	/* least significant byte first (HCI order) */
		uint8_t key[16];	/* SK in AES byte order (most significant byte first) */
		uint8_t iv[8];		/* IVm || IVs, least significant byte first */
		uint8_t skdm[8], ivm[4], skds[8], ivs[4];
		uint64_t txc, rxc;	/* the central's packet counters */
		uint32_t enc_rsp, starts, pauses, encs;	/* LL_ENC_RSP, LL_START_ENC_RSP and
							 * LL_PAUSE_ENC_RSP received; LL_ENC_REQ sent */
		uint32_t dec_ok, mic_bad;	/* the peripheral's encrypted PDUs: good, bad */
		uint32_t hw_dec, hw_mic;	/* the hardware's: decrypted, MIC failures */
		uint32_t air_max;	/* the longest length byte the hardware received */
		uint8_t p_air[CTRL_LL_MAX + 4];	/* the peripheral's PDU as sent (MIC after it) */
		uint8_t first_c[5], first_p[5];	/* the first encrypted PDU each way (payload 1) */
		int have_c, have_p;
	} cr;
} cen;

#define M_CRYPTO        (EB_CRYPTO + 0x28U * CTRL_SLOT)	/* 0x4F13E0 */
#define M_TXCNT         0x1CU
#define M_RXCNT         0x22U

static struct {				/* writes to the crypto context, bit 4 of 0x4F0114 */
	uint32_t a, v;
} crlog[512];
static uint32_t crlog_n;

/* the CCM nonce (Core spec Vol 6, Part E, 2.1): the 39 bit packet counter,
 * the direction bit (1: sent by the central), the IV */
static void le_nonce(uint8_t n[13], uint64_t ctr, int dir, const uint8_t iv[8])
{
	uint32_t i;

	for (i = 0; i < 5; i++)
		n[i] = (uint8_t)(ctr >> (8U * i));
	n[4] = (uint8_t)((n[4] & 0x7FU) | (dir ? 0x80U : 0));
	memcpy(n + 5, iv, 8);
}

static void ccm_block(const uint8_t key[16], uint8_t flags, const uint8_t n[13], uint32_t x,
		      uint8_t out[16])
{
	uint8_t b[16];

	b[0] = flags;
	memcpy(b + 1, n, 13);
	b[14] = (uint8_t)(x >> 8);
	b[15] = (uint8_t)x;
	aes128(key, b, out);
}

/* AES-CCM of LE (Vol 6, Part E, 2): a 4 byte MIC, length field 2 bytes, the
 * header byte with NESN, SN and MD masked (0xE3) as the one byte of
 * additional data; p (len bytes) encrypted or decrypted in place, the MIC
 * computed over the plaintext */
static void le_ccm(const uint8_t key[16], const uint8_t n[13], uint32_t hdr, uint8_t *p, uint32_t len,
		   int dec, uint8_t mic[4])
{
	uint8_t x[16], b[16], st[16];
	uint32_t i, k;

	if (dec)
		for (i = 0; i < len; i += 16) {
			ccm_block(key, 0x01, n, i / 16U + 1U, st);
			for (k = 0; k < 16 && i + k < len; k++)
				p[i + k] ^= st[k];
		}
	ccm_block(key, 0x49, n, len, x);
	memset(b, 0, 16);
	b[1] = 1;
	b[2] = (uint8_t)(hdr & 0xE3U);
	for (k = 0; k < 16; k++)
		x[k] ^= b[k];
	aes128(key, x, x);
	for (i = 0; i < len; i += 16) {
		for (k = 0; k < 16 && i + k < len; k++)
			x[k] ^= p[i + k];
		aes128(key, x, x);
	}
	ccm_block(key, 0x01, n, 0, st);
	for (k = 0; k < 4; k++)
		mic[k] = (uint8_t)(x[k] ^ st[k]);
	if (!dec)
		for (i = 0; i < len; i += 16) {
			ccm_block(key, 0x01, n, i / 16U + 1U, st);
			for (k = 0; k < 16 && i + k < len; k++)
				p[i + k] ^= st[k];
		}
}

static uint64_t ctx_ctr(uint32_t off)
{
	uint64_t v = 0;
	uint32_t i;

	for (i = 0; i < 6; i++)
		v |= (uint64_t)mem[M_CRYPTO - BB_LO + off + i] << (8U * i);
	return v;
}

static void ctx_ctr_set(uint32_t off, uint64_t v)
{
	uint32_t i;

	for (i = 0; i < 6; i++)
		mem[M_CRYPTO - BB_LO + off + i] = (uint8_t)(v >> (8U * i));
}

/* the context's key in AES byte order and its IV */
static void ctx_keys(uint8_t key[16], uint8_t iv[8])
{
	uint32_t i;

	for (i = 0; i < 16; i++)
		key[i] = mem[M_CRYPTO - BB_LO + 4U + 15U - i];
	memcpy(iv, mem + (M_CRYPTO - BB_LO + 0x14U), 8);
}

/* the central's session key: SK = e(LTK, SKDm || SKDs), IV = IVm || IVs */
static void cen_sk(void)
{
	uint8_t k[16], d[16];
	uint32_t i;

	for (i = 0; i < 16; i++)
		k[i] = cen.cr.ltk[15U - i];
	if (cen.cr.wrong)
		k[0] ^= 0x5A;
	for (i = 0; i < 8; i++) {
		d[15U - i] = cen.cr.skdm[i];
		d[7U - i] = cen.cr.skds[i];
	}
	aes128(k, d, cen.cr.key);
	memcpy(cen.cr.iv, cen.cr.ivm, 4);
	memcpy(cen.cr.iv + 4, cen.cr.ivs, 4);
}

/* the central's PDU as it goes on air: encrypted (MIC after it) when its TX
 * encryption is on and the PDU is not empty; the length byte */
static uint32_t cen_air(const struct cpdu *pdu, int enc, uint8_t *air)
{
	uint8_t n[13], mic[4];
	uint32_t len = (uint32_t)pdu->len;

	memcpy(air, pdu->b, len);
	if (!enc)
		return len;
	le_nonce(n, cen.cr.txc, 1, cen.cr.iv);
	le_ccm(cen.cr.key, n, (uint32_t)pdu->llid, air, len, 0, mic);
	if (cen.cr.corrupt) {
		mic[0] ^= 0x01;
		cen.cr.corrupt = 0;
	}
	memcpy(air + len, mic, 4);
	if (!cen.cr.have_c && len == 1) {
		memcpy(cen.cr.first_c, air, 5);
		cen.cr.have_c = 1;
	}
	return len + 4U;
}

/* the hardware receives alen bytes: with RX decryption on, decrypted in place
 * with the context's RX counter and the MIC checked; 0 a MIC failure, else
 * *sn the bytes it stores */
static int hw_rx(uint32_t llid, uint8_t *air, uint32_t alen, uint32_t *sn)
{
	uint8_t key[16], iv[8], n[13], mic[4];

	*sn = alen;
	if (!(m16(M_CRYPTO) & 1U) || !alen)
		return 1;
	if (alen < 5)
		return 0;
	ctx_keys(key, iv);
	le_nonce(n, ctx_ctr(M_RXCNT), 1, iv);
	le_ccm(key, n, llid, air, alen - 4U, 1, mic);
	if (memcmp(mic, air + alen - 4U, 4))
		return 0;
	ctx_ctr_set(M_RXCNT, ctx_ctr(M_RXCNT) + 1U);
	cen.cr.hw_dec++;
	*sn = alen - 4U;
	return 1;
}

/* the hardware sends cen.p_pdu: encrypted with the context's TX counter when
 * the TX bit is set (the counter moves on at the acknowledgement) */
static void hw_tx(void)
{
	uint8_t key[16], iv[8], n[13];
	uint32_t len = (uint32_t)cen.p_pdu.len;

	memcpy(cen.cr.p_air, cen.p_pdu.b, len);
	cen.p_pdu.enc = (m16(M_CRYPTO) & 2U) && len;
	if (!cen.p_pdu.enc)
		return;
	ctx_keys(key, iv);
	le_nonce(n, ctx_ctr(M_TXCNT), 0, iv);
	le_ccm(key, n, (uint32_t)cen.p_pdu.llid, cen.cr.p_air, len, 0, cen.cr.p_air + len);
	if (!cen.cr.have_p && len == 1) {
		memcpy(cen.cr.first_p, cen.cr.p_air, 5);
		cen.cr.have_p = 1;
	}
}

/* the central receives the peripheral's PDU (not empty): an encrypted one is
 * decrypted and checked; plain while it expects encrypted, or the other way
 * round, is a MIC failure for it */
static void cen_rx_dec(void)
{
	uint8_t n[13], mic[4], b[CTRL_LL_MAX + 4];
	uint32_t len = (uint32_t)cen.p_pdu.len;

	if (!cen.p_pdu.enc && !cen.cr.rx)
		return;
	if (!cen.p_pdu.enc || !cen.cr.rx) {
		cen.cr.mic_bad++;
		return;
	}
	memcpy(b, cen.cr.p_air, len);
	le_nonce(n, cen.cr.rxc, 0, cen.cr.iv);
	le_ccm(cen.cr.key, n, (uint32_t)cen.p_pdu.llid, b, len, 1, mic);
	if (memcmp(mic, cen.cr.p_air + len, 4) || memcmp(b, cen.p_pdu.b, len)) {
		cen.cr.mic_bad++;
		return;
	}
	cen.cr.rxc++;
	cen.cr.dec_ok++;
}

static void cen_latch(uint32_t a, uint32_t bits)
{
	s16(a, m16(a) | (bits & m16(a - 0x40U)));
}

/* channel selection algorithm 1, written apart (Core spec Vol 6, Part B, 4.5.8.2) */
static uint32_t t_csa1(uint32_t *last, uint32_t hop, const uint8_t *map)
{
	uint32_t used[37], n = 0, c, u = (*last + hop) % 37U;

	for (c = 0; c < 37; c++)
		if (map[c / 8] & (1U << (c % 8)))
			used[n++] = c;
	*last = u;
	return (map[u / 8] & (1U << (u % 8))) ? u : used[u % n];
}

static void cen_default(const char *script)
{
	static const uint8_t ia[6] = { 0xBC, 0x9A, 0x78, 0x56, 0x34, 0x12 };

	memset(&cen, 0, sizeof(cen));
	cen.armed = 1;
	cen.adv_event = 2;
	memcpy(cen.inita, ia, 6);
	cen.aa = 0x5A3C96E1U;
	cen.crc = 0x2C1B5AU;
	cen.win_size = 2;
	cen.win_off = 12;
	cen.interval = 24;
	cen.timeout = 200;
	cen.hop = 7;
	cen.sca = 5;
	memset(cen.map, 0xFF, 4);
	cen.map[4] = 0x1F;
	cen.feat = 0x21;
	cen.anchor_off = 300;
	cen.sto_unit_us = 10000;
	snprintf(cen.script, sizeof(cen.script), "%s", script ? script :
		 "idle:3,version,idle:2,feature,idle:2,length,idle:2,mtu,idle:4,update,idle:16,"
		 "terminate");
}

static void cen_on_run(uint32_t n, uint32_t h0, uint32_t h1)
{
	uint32_t kind = h0 & 0x8FU, ch = (h0 >> 8) & 0x7FU;

	cen.run_n[n % 64] = n;
	cen.run_h0[n % 64] = h0;
	cen.run_h1[n % 64] = h1;
	if (cen.run_len && (kind != 0x85U || ch != cen.run_ch)) {
		cen.run85[cen.run_len < 8 ? cen.run_len : 8]++;
		cen.run_len = 0;
	}
	if (kind == 0x85U) {
		cen.run_len++;
		cen.run_ch = ch;
	}
	if (cen.connected) {
		cen.runs82_after += kind == 0x82U;
		cen.bad85 += kind == 0x85U && (ch > 36 || h1 != ((CTRL_SLOT << 13) | 1U));
	}
	if (cen.armed && !cen.connected && !cen.ci_due && kind == 0x82U && ch == 37 &&
	    ++cen.adv_seen == cen.adv_event)
		cen.ci_due = clk_start + (uint64_t)n * CTRL_TICK_US + 758U;
}

static void cen_sto_load(uint32_t v)
{
	cen.sto_deadline = v ? now_us + (uint64_t)v * cen.sto_unit_us : 0;
}

static void cen_capture(uint64_t t)
{
	uint64_t el = t - clk_start;
	uint32_t n = (uint32_t)(el / CTRL_TICK_US), f = (uint32_t)(el % CTRL_TICK_US);
	uint32_t c4 = 4U * n + f * 4U / CTRL_TICK_US, i;

	for (i = 0; i < 4; i++)
		mem[BB_LE_CAP_CLK - BB_LO + i] = (uint8_t)(c4 >> (8U * i));
	s16(BB_LE_CAP_US, f * 4U);
}

static void cen_deliver(void)
{
	uint64_t t = cen.ci_due;
	uint8_t ll[22];
	uint32_t i, win = cen.win_size, ivl = cen.interval, hop = cen.hop, to = cen.timeout;
	uint8_t map[5];

	cen.ci_due = 0;
	if (!(m16(BB_EN_LE) & LE_CONNECT)) {	/* not armed: the next advertising event */
		cen.adv_seen--;
		return;
	}
	memcpy(map, cen.map, 5);
	if (cen.tweak == 1)
		hop = 4;
	else if (cen.tweak == 2)
		ivl = 5;
	else if (cen.tweak == 3)
		memcpy(map, "\x01\x00\x00\x00\x00", 5);
	else if (cen.tweak == 4)
		to = ivl / 4U;
	else if (cen.tweak == 5)
		win = 0;
	ll[0] = (uint8_t)cen.aa;
	ll[1] = (uint8_t)(cen.aa >> 8);
	ll[2] = (uint8_t)(cen.aa >> 16);
	ll[3] = (uint8_t)(cen.aa >> 24);
	ll[4] = (uint8_t)cen.crc;
	ll[5] = (uint8_t)(cen.crc >> 8);
	ll[6] = (uint8_t)(cen.crc >> 16);
	ll[7] = (uint8_t)win;
	ll[8] = (uint8_t)cen.win_off;
	ll[9] = (uint8_t)(cen.win_off >> 8);
	ll[10] = (uint8_t)ivl;
	ll[11] = (uint8_t)(ivl >> 8);
	ll[12] = (uint8_t)cen.latency;
	ll[13] = (uint8_t)(cen.latency >> 8);
	ll[14] = (uint8_t)to;
	ll[15] = (uint8_t)(to >> 8);
	memcpy(ll + 16, map, 5);
	ll[21] = (uint8_t)((hop & 0x1FU) | cen.sca << 5);
	mem[BB_LE_CIHDR - BB_LO] = 0x85;	/* CONNECT_IND, TxAdd 0 (public InitA), RxAdd 1 */
	mem[BB_LE_CIHDR - BB_LO + 1U] = 34;
	for (i = 0; i < 6; i++)
		mem[EB_RX_INITA - BB_LO + i] = cen.inita[i];
	for (i = 0; i < 22; i++)
		mem[EB_RX_LLDATA - BB_LO + i] = ll[i];
	cen_capture(t);
	cen_latch(BB_ST_LE, LE_CONNECT);
	cen.cis++;
	if (cen.tweak) {		/* refused: a good one after the next advertising event */
		cen.tweak = 0;
		cen.adv_seen = 0;
		cen.adv_event = 1;
		return;
	}
	if (recording && phase == 'r')
		phase = 'l';
	chk.link = 1;
	cen.connected = 1;
	cen.ci_t = t;
	cen.interval_us = cen.interval * CTRL_TICK_US;
	cen.anchor = cen.ci_t + CTRL_TICK_US + (uint64_t)cen.win_off * CTRL_TICK_US + cen.anchor_off;
}

static uint32_t hexto(const char *h, uint8_t *b, uint32_t max)
{
	uint32_t n = 0;
	unsigned v;

	while (h[0] && h[1] && h[0] != ',' && n < max && sscanf(h, "%2x", &v) == 1) {
		b[n++] = (uint8_t)v;
		h += 2;
	}
	return n;
}

static void cen_set(struct cpdu *p, int llid, const uint8_t *b, int len, const char *tag)
{
	p->llid = llid;
	p->len = len;
	if (len)
		memcpy(p->b, b, (size_t)len);
	snprintf(p->tag, sizeof(p->tag), "%s", tag);
}

/* the next script item as a PDU in cen.c_tx; 0 silence */
static int cen_script(void)
{
	static const uint8_t ver[6] = { 0x0C, 0x09, 0xFF, 0xFF, 0x34, 0x12 };
	static const uint8_t len[9] = { 0x14, 251, 0, 0x48, 0x08, 251, 0, 0x48, 0x08 };
	static const uint8_t mtu[7] = { 0x03, 0x00, 0x04, 0x00, 0x02, 0xF7, 0x00 };
	uint8_t b[CTRL_LL_MAX + 1];
	char tok[600], *arg;
	uint32_t n, a2, a3, inst;
	unsigned x;

	while (cen.script[cen.sp]) {
		n = (uint32_t)strcspn(cen.script + cen.sp, ",");
		snprintf(tok, sizeof(tok), "%.*s", (int)n, cen.script + cen.sp);
		cen.sp += n + (cen.script[cen.sp + n] == ',');
		arg = strchr(tok, ':');
		if (arg)
			*arg++ = 0;
		inst = (cen.evt + 8U) & 0xFFFFU;
		if (!strcmp(tok, "skip")) {	/* silent for N events, the link goes on */
			cen.skip_left = arg ? (uint32_t)atoi(arg) : 1U;
			continue;
		} else if (!strcmp(tok, "idle")) {
			cen.idle_left = (arg ? (uint32_t)atoi(arg) : 1U) - 1U;
			cen_set(&cen.c_tx, 1, 0, 0, "empty");
		} else if (!strcmp(tok, "silence")) {
			cen.stopped = 1;
			return 0;
		} else if (!strcmp(tok, "version")) {
			cen.sent_version = 1;
			cen_set(&cen.c_tx, 3, ver, 6, tok);
		} else if (!strcmp(tok, "badlen")) {
			cen_set(&cen.c_tx, 3, ver, 3, tok);
		} else if (!strcmp(tok, "feature")) {
			memset(b, 0, 9);
			b[0] = 0x08;
			b[1] = cen.feat;
			if (arg && sscanf(arg, "%x", &x) == 1)
				b[1] = (uint8_t)x;
			cen_set(&cen.c_tx, 3, b, 9, tok);
		} else if (!strcmp(tok, "length")) {
			cen_set(&cen.c_tx, 3, len, 9, tok);
		} else if (!strcmp(tok, "ping")) {
			b[0] = 0x12;
			cen_set(&cen.c_tx, 3, b, 1, tok);
		} else if (!strcmp(tok, "unknownop")) {
			b[0] = 0x1F;
			b[1] = 0;
			cen_set(&cen.c_tx, 3, b, 2, tok);
		} else if (!strcmp(tok, "enc")) {
			memset(b, 0, 23);
			b[0] = 0x03;
			if (arg)		/* Rand, EDIV (least significant byte first) */
				hexto(arg, b + 1, 10);
			for (n = 0; n < 8; n++)	/* SKDm: new for every request */
				b[11 + n] = (uint8_t)(0x10U + n + 0x20U * cen.cr.encs);
			memcpy(b + 19, "\x24\xAB\xDC\xBA", 4);	/* IVm of the spec's sample data */
			if (arg && strchr(arg, ':'))	/* SKDm, IVm (least significant byte first) */
				hexto(strchr(arg, ':') + 1, b + 11, 12);
			memcpy(cen.cr.skdm, b + 11, 8);
			memcpy(cen.cr.ivm, b + 19, 4);
			cen.cr.encs++;
			cen_set(&cen.c_tx, 3, b, 23, tok);
		} else if (!strcmp(tok, "pause")) {
			b[0] = 0x0A;
			cen_set(&cen.c_tx, 3, b, 1, tok);
		} else if (!strcmp(tok, "badmic")) {
			b[0] = 0x12;
			cen.cr.corrupt = 1;
			cen_set(&cen.c_tx, 3, b, 1, tok);
		} else if (!strcmp(tok, "terminate")) {
			b[0] = 0x02;
			b[1] = 0x13;
			cen_set(&cen.c_tx, 3, b, 2, tok);
		} else if (!strcmp(tok, "mtu")) {
			cen_set(&cen.c_tx, 2, mtu, 7, tok);
		} else if (!strcmp(tok, "data") || !strcmp(tok, "cont")) {
			n = arg ? hexto(arg, b, sizeof(b)) : 0;
			cen_set(&cen.c_tx, tok[0] == 'd' ? 2 : 1, b, (int)n, tok);
		} else if (!strcmp(tok, "update")) {
			n = 40;
			a2 = 0;
			a3 = 1;
			if (arg)
				sscanf(arg, "%u:%u:%u", &n, &a2, &a3);
			b[0] = 0x00;
			b[1] = (uint8_t)a3;
			b[2] = (uint8_t)a2;
			b[3] = (uint8_t)(a2 >> 8);
			b[4] = (uint8_t)n;
			b[5] = (uint8_t)(n >> 8);
			b[6] = 0;
			b[7] = 0;
			b[8] = (uint8_t)cen.timeout;
			b[9] = (uint8_t)(cen.timeout >> 8);
			b[10] = (uint8_t)inst;
			b[11] = (uint8_t)(inst >> 8);
			cen.upd.on = 1;
			cen.upd.instant = inst;
			cen.upd.interval = n;
			cen.upd.off = a2;
			cen.upd.size = a3;
			cen.upd_instant = inst;
			cen_set(&cen.c_tx, 3, b, 12, tok);
		} else if (!strcmp(tok, "chmap")) {
			b[0] = 0x01;
			if (!arg || hexto(arg, b + 1, 5) != 5)
				memcpy(b + 1, "\x00\xFC\xFF\xFF\x1F", 5);
			b[6] = (uint8_t)inst;
			b[7] = (uint8_t)(inst >> 8);
			cen.chm.on = 1;
			cen.chm.instant = inst;
			memcpy(cen.chm.map, b + 1, 5);
			cen.chm_instant = inst;
			cen_set(&cen.c_tx, 3, b, 8, tok);
		} else {
			printf("FAIL central script item %s\n", tok);
			failures++;
			continue;
		}
		cen.have_tx = 1;
		return 1;
	}
	cen_set(&cen.c_tx, 1, 0, 0, "empty");
	cen.have_tx = 1;
	return 1;
}

/* the central's PDU of this event; 0 silence */
static struct cpdu *cen_next(void)
{
	if (cen.skip_left) {
		cen.skip_left--;
		return 0;
	}
	if (cen.have_tx)
		return &cen.c_tx;
	if (cen.qn) {
		cen.c_tx = cen.q[0];
		memmove(cen.q, cen.q + 1, sizeof(cen.q[0]) * (size_t)(--cen.qn));
		cen.have_tx = 1;
		return &cen.c_tx;
	}
	if (cen.idle_left || cen.leave_after) {
		if (cen.idle_left)
			cen.idle_left--;
		cen_set(&cen.c_tx, 1, 0, 0, "empty");
		cen.have_tx = 1;
		return &cen.c_tx;
	}
	return cen_script() ? &cen.c_tx : 0;
}

static void cen_queue(int llid, const uint8_t *b, int len, const char *tag)
{
	if (cen.qn < (int)(sizeof(cen.q) / sizeof(cen.q[0])))
		cen_set(&cen.q[cen.qn++], llid, b, len, tag);
	else
		cen.q_full++;
}

/* M4.2: the peripheral's data PDUs (LLID 1, 2) to a GATT client */
static void (*cen_data_hook)(const struct crx *r);

/* the central's answers to the peripheral's control PDUs (as conn.py's) */
static void cen_react(const struct crx *r)
{
	static const uint8_t ver[6] = { 0x0C, 0x09, 0xFF, 0xFF, 0x34, 0x12 };
	uint8_t b[9];
	int op;

	if (r->llid != 3 && r->len && cen_data_hook)
		cen_data_hook(r);
	if (r->llid != 3 || !r->len)
		return;
	op = r->b[0];
	if (op == 0x0C && !cen.sent_version) {
		cen.sent_version = 1;
		cen_queue(3, ver, 6, "version");
	} else if (op == 0x12) {
		b[0] = 0x13;
		cen_queue(3, b, 1, "pingrsp");
	} else if (op == 0x02) {
		cen.leave_after = cen.evt + 1U;	/* acknowledge it in the next event, then leave */
	} else if (op == 0x04 && r->len == 13) {	/* LL_ENC_RSP: SKDs, IVs */
		memcpy(cen.cr.skds, r->b + 1, 8);
		memcpy(cen.cr.ivs, r->b + 9, 4);
		cen.cr.enc_rsp++;
	} else if (op == 0x05) {	/* LL_START_ENC_REQ: both ways encrypted from now */
		cen_sk();
		cen.cr.tx = cen.cr.rx = 1;
		cen.cr.txc = cen.cr.rxc = 0;
		b[0] = 0x06;
		cen_queue(3, b, 1, "startrsp");
	} else if (op == 0x06) {	/* LL_START_ENC_RSP: the start is done */
		cen.cr.starts++;
	} else if (op == 0x0B) {	/* LL_PAUSE_ENC_RSP: ours goes out plain */
		cen.cr.tx = cen.cr.rx = 0;
		cen.cr.pauses++;
		b[0] = 0x0B;
		cen_queue(3, b, 1, "pausersp");
	}
}

static void cen_event(void)
{
	struct cev *e = cen.nev < CEN_EVN ? &cen.ev[cen.nev] : 0;
	struct cev dummy;
	struct cpdu *pdu;
	uint64_t t = cen.anchor;
	uint32_t n, ch, h0, h1, k, c_hdr, p_hdr, b, d, off, old, more, pl, alen, sn;
	int new_data, acked, first, c_new, c_acked, heard, c_enc;
	uint8_t *pool = ctrl_pool(), air[CTRL_LL_MAX + 4];

	if (cen.upd.on && cen.evt == cen.upd.instant) {
		cen.anchor += (uint64_t)cen.upd.off * CTRL_TICK_US;
		cen.interval_us = cen.upd.interval * CTRL_TICK_US;
		cen.upd.on = 0;
		if (cen.anchor > now_us)
			return;		/* the window offset moved it on */
		t = cen.anchor;
	}
	if (cen.chm.on && cen.evt == cen.chm.instant) {
		memcpy(cen.map, cen.chm.map, 5);
		cen.chm.on = 0;
	}
	if (!e)
		e = &dummy;
	memset(e, 0, sizeof(*e));
	ch = t_csa1(&cen.last_unm, cen.hop, cen.map);
	n = (uint32_t)((t - clk_start) / CTRL_TICK_US);
	h0 = cen.run_n[n % 64] == n ? cen.run_h0[n % 64] : 0;
	h1 = cen.run_n[n % 64] == n ? cen.run_h1[n % 64] : 0;
	e->evt = cen.evt;
	e->n = n;
	e->ch = ch;
	e->t = t;
	e->h0 = h0;
	e->h1 = h1;
	e->a84 = m16(BB_LE_LINK0 + 4U);
	e->a88 = m16(BB_LE_LINK0 + 8U);
	for (k = 0; k < 8U && k <= n; k++) {
		uint32_t m = n - k;

		if (cen.run_n[m % 64] != m || (cen.run_h0[m % 64] & 0x8FU) != 0x85U ||
		    ((cen.run_h0[m % 64] >> 8) & 0x7FU) != ch)
			break;
	}
	e->first = k ? 1 - (int)k : 1;
	e->c_llid = e->c_len = e->c_op = -1;
	cen.nev++;
	pdu = cen_next();
	heard = pdu && (h0 & 0x8FU) == 0x85U && ((h0 >> 8) & 0x7FU) == ch &&
		h1 == ((CTRL_SLOT << 13) | 1U);
	if (pdu) {
		e->c_llid = pdu->llid;
		e->c_len = pdu->len;
		e->c_op = pdu->llid == 3 && pdu->len ? pdu->b[0] : -1;
	}
	if (!heard) {
		if (pdu)
			cen.missed++;
		goto advance;
	}
	e->heard = 1;
	cen.heard++;
	c_enc = cen.cr.tx && pdu->len;
	c_hdr = (uint32_t)pdu->llid | (uint32_t)cen.c_nesn << 2 | (uint32_t)cen.c_sn << 3;
	new_data = ((c_hdr >> 3) & 1U) == (uint32_t)cen.p_nesn;
	acked = ((c_hdr >> 2) & 1U) != (uint32_t)cen.p_sn;
	first = !cen.established;
	cen.established = 1;
	cen_capture(t);
	if (m16(BB_LE_LINK0 + 0xEU))
		cen.sto_deadline = t + (uint64_t)m16(BB_LE_LINK0 + 0xEU) * cen.sto_unit_us;
	cen_latch(BB_ST_LEC, 0x0006U | (first ? 1U : 0));
	if (acked && cen.p_tx) {
		b = (uint32_t)cen.p_buf;
		s16(EB_TXDESC + 0x10U * CTRL_SLOT + 8U * b + 6U, 0);
		s16(BB_TX_FLAGS + 8U * CTRL_SLOT + 2U * b, 1);
		s16(BB_TX_FLAGS + 8U * CTRL_SLOT + 6U, b);
		cen_latch(BB_ST_SLOT + 2U * CTRL_SLOT, 0x40U << b);
		cen.p_tx = 0;
		cen.tx_next = 1 - (int)b;
		if (cen.p_pdu.enc)
			ctx_ctr_set(M_TXCNT, ctx_ctr(M_TXCNT) + 1U);
	}
	if (acked)
		cen.p_sn ^= 1;
	if (new_data) {
		d = EB_RXDESC + 0xCU * CTRL_SLOT;
		if (pdu->llid == 1 && !pdu->len) {
			cen.p_nesn ^= 1;
		} else if (m16(BB_RX_FLAGS + 4U * CTRL_SLOT)) {
			cen.rx_lost++;	/* no buffer armed: not acknowledged */
		} else {
			off = m16(d);
			old = m16(d + 6U);
			alen = cen_air(pdu, c_enc, air);
			if (alen > cen.cr.air_max)
				cen.cr.air_max = alen;
			if (!hw_rx((uint32_t)pdu->llid, air, alen, &sn)) {
				cen.cr.hw_mic++;	/* nothing stored, nothing acknowledged */
				cen_latch(BB_ST_LEC, 0x0010U);
			} else if (off + old + 2U + sn > CTRL_POOL_SIZE) {
				cen.bad_dma++;
			} else {
				pool[off + old] = (uint8_t)c_hdr;
				pool[off + old + 1U] = (uint8_t)alen;	/* the MIC counted, not stored */
				memcpy(pool + off + old + 2U, air, sn);
				s16(d + 6U, old + 2U + sn);
				s16(d + 8U, 0);
				s16(d + 0xAU, (uint32_t)pdu->llid | (uint32_t)pdu->len << 3);
				s16(BB_RX_FLAGS + 4U * CTRL_SLOT, 1);
				cen_latch(BB_ST_SLOT + 2U * CTRL_SLOT, 0x0002U);
				cen.p_nesn ^= 1;
				cen.rx_stored++;
				if (pdu->llid == 3 && cen.nreq < CEN_REQN) {
					cen.req[cen.nreq].evt = cen.evt;
					cen.req[cen.nreq++].op = pdu->b[0];
				}
			}
		}
	}
	/* the peripheral's answer: the buffer not yet acknowledged, else a new one */
	if (!cen.p_tx)
		for (k = 0; k < 2; k++) {
			b = (uint32_t)(k ? 1 - cen.tx_next : cen.tx_next);
			if (m16(BB_TX_FLAGS + 8U * CTRL_SLOT + 2U * b))
				continue;
			d = EB_TXDESC + 0x10U * CTRL_SLOT + 8U * b;
			memset(&cen.p_pdu, 0, sizeof(cen.p_pdu));
			cen.p_pdu.type = m16(d);
			cen.p_pdu.flags = m16(d + 2U);
			cen.p_pdu.off = m16(d + 4U);
			cen.p_pdu.len = (int)m16(d + 6U);
			cen.p_pdu.buf = b;
			cen.p_pdu.llid = (int)(cen.p_pdu.flags & 3U);
			if (cen.p_pdu.off + (uint32_t)cen.p_pdu.len > CTRL_POOL_SIZE ||
			    cen.p_pdu.len > (int)CTRL_LL_MAX) {
				cen.bad_dma++;
				cen.p_pdu.len = 0;
			} else {
				memcpy(cen.p_pdu.b, pool + cen.p_pdu.off, (size_t)cen.p_pdu.len);
			}
			hw_tx();
			cen.p_tx = 1;
			cen.p_buf = (int)b;
			break;
		}
	more = cen.p_tx && !m16(BB_TX_FLAGS + 8U * CTRL_SLOT + 2U * (uint32_t)(1 - cen.p_buf));
	pl = cen.p_tx ? (uint32_t)cen.p_pdu.len : 0;
	p_hdr = (cen.p_tx ? (uint32_t)cen.p_pdu.llid : 1U) | (uint32_t)cen.p_nesn << 2 |
		(uint32_t)cen.p_sn << 3 | (more ? 0x10U : 0);
	/* the central receives it */
	c_new = ((p_hdr >> 3) & 1U) == (uint32_t)cen.c_nesn;
	c_acked = ((p_hdr >> 2) & 1U) != (uint32_t)cen.c_sn;
	if (c_acked) {
		cen.c_sn ^= 1;
		if (c_enc)
			cen.cr.txc++;
		if (!strcmp(cen.c_tx.tag, "terminate"))
			cen.stop_after_ack = 1;
		cen.have_tx = 0;
	}
	if (c_new) {
		cen.c_nesn ^= 1;
		if (cen.p_tx && (cen.p_pdu.llid != 1 || cen.p_pdu.len)) {
			cen_rx_dec();
			cen.p_pdu.evt = cen.evt;
			if (cen.nrx < CEN_RXN)
				cen.rx[cen.nrx++] = cen.p_pdu;
			cen_react(&cen.p_pdu);
		}
	}
	cen.closed_due = t + (uint64_t)((10U + (uint32_t)pdu->len) * 8U + 150U + (10U + pl) * 8U);
	if (cen.stop_after_ack || (cen.leave_after && cen.evt >= cen.leave_after))
		cen.stopped = 1;
advance:
	cen.evt = (cen.evt + 1U) & 0xFFFFU;
	if (cen.stopped) {
		cen.anchor = 0;
		return;
	}
	cen.anchor += cen.interval_us + (uint64_t)((int64_t)cen.interval_us * cen.drift_ppm / 1000000);
}

static void cen_step(void)
{
	if (!cen.armed)
		return;
	if (cen.ci_due && now_us >= cen.ci_due)
		cen_deliver();
	if (!cen.connected)
		return;
	if (cen.closed_due && now_us >= cen.closed_due) {
		cen_latch(BB_ST_LEC, 0x0020U);
		cen.closed_due = 0;
	}
	if (cen.sto_deadline && now_us >= cen.sto_deadline) {
		cen_latch(BB_ST_LEC, 0x0008U);
		cen.sto_fired++;
		cen.sto_deadline = 0;
	}
	if (!cen.stopped && cen.anchor && now_us >= cen.anchor &&
	    ticks() >= (uint32_t)((cen.anchor - clk_start) / CTRL_TICK_US))
		cen_event();
}

/* ---- the classic peer (plan 20 M5.1) ------------------------------------------------------- */

/*
 * A scripted classic master like the emulator's (tools/bbemu/classic.py and
 * clink.py), written from the notes and the Core spec, not from
 * ctrl_classic.c: m5-classic-trace.md 4.1 and 6 (the page scan hit), 11 and
 * 13 (one exchange per count, the status bits, the no receive counter), 39
 * (the unit's corrections: the master's clock at 0x4F12C4, the flags'
 * reserved bits 01, the clock offset ours minus the master's, the hardware
 * writes the RX descriptor for a POLL), m5-ring.md (the entries).
 *
 *   inquiry  in a kind 0x0A entry, once per window while it inquires: the
 *            hardware answers only if the GIAC entry 0x4F1290 is the Core
 *            spec's sync word of 0x9E8B33 and our entry 0x4F1280 that of our
 *            address; its FHS from 0x4F1280, 0x4F128C and 0x4F0910; the EIR
 *            (0x4F0910 bit 0) from TX buffer 0 of the entry's data slot,
 *            which must be handed over (flag 0); 0x4F0162 bit 0 latched with
 *            its enable set, else the response is not seen (lost)
 *   page     in a page scan entry (kind 3, LT_ADDR 0, the piconet of the
 *            page scan command 0x2000 | P << 11 in bits 14..15) once the page
 *            is due: four slots (2.5 ms) later, if our entry 0x4F1280 is the
 *            sync word of the paged address and 0x4F0910 bits 2..3 say R1,
 *            the FHS block: 0x4F12B4 and 0x4F12CC + 0xC P the master's entry,
 *            0x4F12C0 its class of device, 0x4F12C4 its clock, 0x4F12C8 the
 *            flags (page scan mode 0, LT_ADDR, SR, reserved 01, EIR 0),
 *            0x4F12CA our clock minus its (15 bits); 0x4F0162 bit 7 latched
 *            with its enable set. From then on clock entry P (0x4F0800 +
 *            0x20 P + 8) reads the master's clock
 *   link     the master polls every count until it is first heard, then
 *            every CP_TPOLL counts when idle and in the next count while
 *            either side has data; heard only in a count whose entry is the
 *            link's (kind 3, the LT_ADDR in bits 4..6, 0x60 in bits 8..14, P
 *            and data slot 1 in the second halfword). An exchange: the no
 *            receive counter cleared, 0x4F0142 bit 0; the slave's packet
 *            acknowledged (+6 = 0, flag 1, 0x4F020E, bit 6 + b); the
 *            master's payload stored while 0x4F0404 is 0 (+6, +8 type, +0xA
 *            LLID | flow << 2 | length << 3, the flag 1, bit 1), else not
 *            acknowledged and sent again; a POLL writes +8 = 1 and +0xA = 1
 *            only (poll_bit1: and latches bit 1); the slave's answer is the
 *            handed over buffer (flag 0, +6 not 0) after the one last
 *            acknowledged, checked (DM1 up to 17 bytes, DH1 up to 27, LMP
 *            only as DM1 with 0x0707, data 0x0504 | LLID), else NULL
 *   counter  while 0x4F0102 bit 5 is set the counter 0x4F1318 counts one per
 *            count; at its limit 0x4F131A it goes back to 0 (unit, m6-plan.md
 *            9.1) and bit 5 latches in the next count that runs the link's
 *            entry (kind 3, data slot k; no_bit5: never)
 *   piconet  0x4F016A clears when read (the model's choice, as the slot
 *            statuses); pico() latches its bit 0 with the fine counter
 *            0x4F082E set
 *
 * The master (Core spec Vol 2 Part C, Vol 3 Part A) runs a script; each
 * request waits for its answer (LMP: the slave's next PDU with TID 0; L2CAP:
 * the response with the request's identifier; data: the echo; at most 3 s):
 * features, featext:P, version, name, hostconn, setup, timing, clkofs,
 * maxslot:N, maxnote:N, supto:SLOTS, qos:T, aurand, inrand, enc, switch,
 * sniff, unknown:OP, ext:OP, slotofs, l2info:T, l2echo:HEX, l2conn:PSM,
 * l2cfg, data:LEN, l2disc, l2bad, idle:N, detach:R, silence; with a host
 * also auth[:N], encrypt:SIZE, stopenc, acl:LEN, wait:MS, iocap, hold, pair
 * (M5.3, above). It answers the
 * slave's Configuration Request (success) and leaves after the slave's
 * LMP_detach is acknowledged.
 */
#define CP_Q            128U
#define CP_LMPN         200U
#define CP_FRN          96U
#define CP_TPOLL        20U
#define CP_WAIT_US      3000000U
#define CP_P            CTRL_CL_P
#define CP_CNT          (EB_SLOT_CNT + 0xCU * CTRL_CL_SLOT)	/* 0x4F1318 */
#define CP_CTX          (EB_CRYPTO + 0x28U * CTRL_CL_SLOT)	/* the classic slot's crypto context */
#define CP_PKT          339U		/* DH5 */

struct cpkt {
	int llid, len;
	uint8_t b[CP_PKT];
};

struct clpdu {				/* a slave's LMP PDU or L2CAP frame as the master got it */
	uint32_t n;			/* the count */
	int len;
	uint8_t b[CTRL_CL_FRAME + 8];
};

enum { CW_NONE, CW_LMP, CW_L2, CW_ECHO, CW_DETACH, CW_ENC, CW_AUTH, CW_SSP, CW_SW };

/* M5.4: the role switch the phone (slave) asks for: asked, our LMP_accepted
 * in, the instant passed (its FHS due), the FHS sent (its first POLL due),
 * the switch done (it is master), failed (it stays slave) */
enum { SWM_NONE, SWM_ASKED, SWM_AGREED, SWM_AT, SWM_FHS, SWM_DONE, SWM_FAILED };
/* what the hardware's part does at the instant: all of it, no FHS (bit 9 at
 * newconnectionTO), the FHS but no POLL (bit 9 after it), nothing at all */
enum { SWA_ON, SWA_NOFHS, SWA_NOPOLL, SWA_SILENT };

/* M5.3: the master's Secure Simple Pairing (Core spec Vol 2 Part C 4.2.7) */
enum { CS_NONE, CS_IO, CS_KEYS, CS_NONCES, CS_CHECK };
enum { SPX_NONE, SPX_COMMIT, SPX_CHECK, SPX_PUBKEY, SPX_USER };	/* the master's faults */

/* the master's encryption procedure (Core spec Vol 2 Part C 4.2.5); M5.4, the
 * phone as slave also waits for our context: on (0x0003), off (0) */
enum { CE_NONE, CE_MODE, CE_SIZE, CE_START, CE_STOP, CE_ON, CE_OFF };

static struct cpeer {
	int on, inquire;
	uint8_t target[6], bd[6];
	uint32_t cod, lt, sr, clk_ofs, pscmd, scanmode;
	uint64_t page_at, inq_next, hit_due;
	uint32_t hit_n;
	int hit, connected, stopped, leaving, poll_bit1, no_bit5, heard_once, latched5, pend5;
	uint32_t page_runs, inq_resp, inq_lost, inq_bad, hit_lost, hit_bad;
	uint8_t eir[32];
	uint32_t eir_n, eir_type, eir_flags, eir_slot;
	uint32_t due_n, last_n;
	struct cpkt q[CP_Q];
	uint32_t qr, qw;
	int s_tx, s_buf, tx_next;
	char script[1600];
	uint32_t sp;
	int wait;
	uint32_t wait_id;
	uint64_t wait_since;
	uint8_t wait_data[CTRL_CL_FRAME];
	uint32_t wait_len, idle_until;
	uint8_t next_id;
	uint16_t mcid, scid;		/* the master's CID; the slave's from its response */
	uint32_t ex, heard, missed, missed_le, nak, polls, nulls, s_pkts, s_bad, timeouts, data_ok, data_bad;
	uint32_t lmp_n, fr_n, setup_rx, detach_rx, detach_reason, cnt_max, cfg_rsp, m_lmp, lt0;
	struct clpdu lmp[CP_LMPN];
	struct clpdu fr[CP_FRN];
	uint8_t ra[CTRL_CL_FRAME + 8];
	uint32_t ra_n;
	uint32_t cmds[64], ncmd;	/* 0x4F08A0 writes seen (from CLASSIC on) */
	uint32_t pico_fine;
	/* M5.2: security and multi slot packets */
	uint8_t key[16];		/* the master's link key */
	int has_key;
	uint8_t aco[12];		/* of the last authentication either way */
	int have_aco;
	uint8_t au_rand[16], sres[4];	/* the master's challenge and the SRES it expects */
	uint32_t auth_ok, auth_bad, auth_refused, auth_reason, sl_auth, sl_auth_nokey;
	int auth_detach_bad;		/* detach on a wrong SRES (0x05) */
	int enc_st, enc_tid, enc_mode, enc;	/* CE_*, the transaction, the mode asked, E0 on */
	uint32_t ks, ks_used, ks_refused, ks_reason, ks_prop;	/* key size: offered, agreed, refused
							 * (reason), the slave's proposals */
	uint8_t en_rand[16];
	uint32_t enc_starts, enc_stops, enc_refused, enc_reason, ctx_ok, ctx_bad, plain_bad;
	uint32_t s_max;			/* slots the slave allows us (its LMP_max_slot) */
	uint32_t multi_tx, multi_lost, too_big;
	uint32_t multi_cut;		/* the slave's multi slot replies an LE entry cut: acknowledged, lost */
	uint8_t kc[16];			/* the key the context must hold */
	struct { uint32_t a, v, w; } crlog[256];	/* writes to the classic slot's context */
	uint32_t crlog_n;
	uint32_t l2_data;		/* data frames (CID >= 0x40) to the master */
	uint32_t ks_hist[8], ks_n;	/* the key sizes of the starts done */
	/* M5.3: Secure Simple Pairing; values most significant byte first (ctrl_crypto.h) */
	int ssp, sp_init, sp_tid;	/* CS_*; the master is the initiator; the initiator's TID */
	int sp_fault, sp_refuse;	/* SPX_*; refuse the slave's IO capability request (reason) */
	int sp_mut, sp_back;		/* mutual authentication after the pairing: 1 our SRES
					 * awaited, 2 the slave's challenge; challenge back (responder) */
	uint8_t sp_io[3], sp_sio[3];	/* the master's IO capability, OOB, auth; the slave's */
	uint8_t m_priv[24], m_pub[48], s_pub[48], s_raw[48], dh[24];
	uint8_t m_n[16], s_n[16], s_c[16];
	uint8_t lk[16];			/* the link key of the last pairing, as HCI carries it */
	uint32_t s_rx, m_tx, sp_dh_ok, value;	/* value: g() mod 10^6 */
	uint32_t sp_runs, sp_ok, sp_fail, sp_reason, sp_peer_failed;
	uint32_t sp_cb_ok, sp_cb_bad, sp_e_ok, sp_e_bad;	/* the slave's commitment and check value */
	uint32_t sp_hdr_bad, sp_tid_bad;	/* its encapsulated header; its PDUs' TID */
	int auth_tid;			/* the TID of the master's last challenge */
	/* M5.4: the phone answering our page and running the link as slave (cs_*) */
	int slave;			/* it answered our page: our controller is the master */
	uint64_t ans_at, ans_due;	/* it answers our page from this time on (0 never); the answer */
	uint32_t ans_n, pg_cmd, pg_cmd_n, pg_entries, pg_first_n, pg_bad, pg_lost;
	uint32_t pg_scan;		/* scan entries run while our page train is on */
	uint32_t lp, lslot;		/* the link's piconet and data slot (the page's) */
	uint32_t m_tpoll;		/* our hardware's poll interval in counts (model, L38) */
	uint32_t fhs_ok, fhs_cod, fhs_sr, fhs_eir, fhs_clk;	/* our FHS as it took it */
	int sl_refuse;			/* its host refuses our host connection (reason) */
	int sl_setup;			/* host connection accepted, its setup complete queued */
	uint32_t sl_supto, tid_bad, ctx_rx_ok, ctx_rx_bad, s_polls;
	/* M5.4: the role switch it asks for (cs_switch) */
	int sw_st, sw_air;		/* SWM_*, SWA_* */
	int sw_hc;			/* it asks at our LMP_host_connection_req (L51) */
	int sw_hc_tid;			/* then accepts it after the switch: that TID + 1, 0 none */
	int sw_clk;			/* clock entry P runs on its clock (from its FHS on) */
	int sw_deaf;			/* it hears nothing from our hardware once agreed (a test) */
	uint32_t sw_lead, sw_lt;	/* its instant this many counts ahead; its FHS's LT_ADDR */
	uint32_t sw_inst;		/* the instant: count of the old master's clock (ours) */
	uint32_t sw_cmd, sw_cmd_n;	/* the switch command since the agreement (L45), its count */
	uint32_t sw_fhs_n, sw_end_n;	/* counts of its FHS and of the end */
	uint32_t sw_done, sw_failed, sw_refused, sw_reason, sw_late, sw_cmd_bad;
	uint32_t sw_ring_bad, sw_entry_bad, sw_prep_bad, sw_acl_bad, sw_bit2, sw_bit8, sw_bit9, sw_lost;
	/* M6.2: AFH, the master's LMP_set_AFH and our slave's side as the unit shows it (cp_afh_run) */
	uint32_t afh_sent, afh_inst[8];	/* maps sent; their instants (the master's counts) */
	uint32_t afh_takes, afh_take_n[16], afh_take_s[16];	/* the hardware took set s in native count n */
	uint32_t afh_edges, afh_edge_n[16], afh_edge_v[16];	/* bit 12 of the link's entries changed
							 * in native count n to v */
	uint32_t afh_bit, afh_runs;	/* bit 12 of the last link entry run; link entries run */
} cp;

/* the Core spec's sync word (Vol 2 Part B 6.3.3.1), written apart from ours:
 * the information bits times D^34 divided by the generator, as a polynomial
 * division over the whole 64 bit word */
static uint64_t t_sync(uint32_t lap)
{
	const uint64_t pn = 0x83848D96BBCC54FCULL;
	uint64_t g = 0260534236651ULL, info, w;
	int i;

	info = (uint64_t)(lap & 0xFFFFFFU) | (uint64_t)(((lap >> 23) & 1U) ? 0x13U : 0x2CU) << 24;
	info ^= pn >> 34;
	w = info << 34;
	for (i = 63; i >= 34; i--)
		if ((w >> i) & 1U)
			w ^= g << (i - 34);
	return (w | info << 34) ^ pn;
}

static void t_entry(const uint8_t bd[6], uint8_t e[12])
{
	uint64_t s = t_sync((uint32_t)bd[0] | (uint32_t)bd[1] << 8 | (uint32_t)bd[2] << 16);
	int i;

	for (i = 0; i < 8; i++)
		e[i] = (uint8_t)(s >> (8 * i));
	e[8] = bd[3];
	e[9] = bd[4];
	e[10] = bd[5];
	e[11] = 0;
}

static int mem_eq(uint32_t a, const uint8_t *b, uint32_t n)
{
	return !memcmp(mem + (a - BB_LO), b, n);
}

static void mem_put(uint32_t a, const uint8_t *b, uint32_t n)
{
	memcpy(mem + (a - BB_LO), b, n);
}

static void cp_default(const char *script)
{
	static const uint8_t bd[6] = { 0xBC, 0x9A, 0x78, 0x56, 0x34, 0x12 };

	memset(&cp, 0, sizeof(cp));
	cp.on = 1;
	memcpy(cp.bd, bd, 6);
	cp.cod = 0x5A020C;
	cp.lt = 1;
	cp.sr = 1;
	cp.clk_ofs = 0x1234;
	cp.mcid = 0x0041;
	cp.next_id = 1;
	cp.s_max = 1;
	cp.ks = 16;
	cp.sp_io[0] = 1;		/* a phone: DisplayYesNo, no OOB data, MITM general bonding */
	cp.sp_io[2] = 5;
	cp.m_tpoll = CP_TPOLL;
	cp.sw_lead = 100;
	cp.sw_lt = 1;
	snprintf(cp.script, sizeof(cp.script), "%s", script ? script :
		 "features,featext:1,version,name,hostconn,setup,idle:4,detach:19");
}

static void cp_queue(int llid, const uint8_t *b, int len)
{
	struct cpkt *p;

	if (cp.qw - cp.qr >= CP_Q)
		return;
	p = &cp.q[cp.qw++ % CP_Q];
	p->llid = llid;
	p->len = len;
	memcpy(p->b, b, (size_t)len);
}

static void cp_lmp_t(int op, int tid, const uint8_t *par, int n)
{
	uint8_t b[17];

	b[0] = (uint8_t)(op << 1 | (tid & 1));
	memcpy(b + 1, par, (size_t)n);
	cp_queue(3, b, n + 1);
	cp.m_lmp++;
}

static void cp_lmp(int op, const uint8_t *par, int n)
{
	cp_lmp_t(op, cp.slave, par, n);	/* its own transaction: TID 0 as master, 1 as slave */
}

/* an L2CAP frame cut into the largest pieces the slave allows (LLID 2, then
 * 1): DH1 (27 bytes), after LMP_max_slot 3 DH3 (183), after 5 DH5 (339) */
static void cp_frame(uint32_t cid, const uint8_t *d, uint32_t n)
{
	uint8_t f[CTRL_CL_FRAME + 1024];
	uint32_t at, k, max = cp.s_max >= 5 ? 339U : cp.s_max >= 3 ? 183U : 27U;

	f[0] = (uint8_t)n;
	f[1] = (uint8_t)(n >> 8);
	f[2] = (uint8_t)cid;
	f[3] = (uint8_t)(cid >> 8);
	memcpy(f + 4, d, n);
	for (at = 0; at < n + 4U; at += k) {
		k = n + 4U - at < max ? n + 4U - at : max;
		cp_queue(at ? 1 : 2, f + at, (int)k);
	}
}

/* the master's encryption: mode request (TID tid) */
static void cp_enc_mode(int mode, int tid)
{
	uint8_t p[1] = { (uint8_t)mode };

	cp.enc_st = CE_MODE;
	cp.enc_tid = tid;
	cp.enc_mode = mode;
	cp_lmp_t(15, tid, p, 1);
}

static void cp_enc_size(void)
{
	uint8_t p[1] = { (uint8_t)cp.ks };

	cp.enc_st = CE_SIZE;
	cp_lmp_t(16, cp.enc_tid, p, 1);
}

/* the start (4.2.5.3): EN_RAND, and the key the slave's context must hold:
 * E3(link key, EN_RAND, ACO) reduced to the agreed size (Part H 4.5) */
static void cp_enc_start(uint32_t size)
{
	uint8_t k[16];
	uint32_t i;

	cp.ks_used = size;
	for (i = 0; i < 16; i++)
		cp.en_rand[i] = (uint8_t)(0xC3U + 0x11U * i + cp.enc_starts);
	cr_e3(cp.key, cp.en_rand, cp.aco, k);
	cr_reduce(k, size, cp.kc);
	cp.enc_st = CE_START;
	cp_lmp_t(17, cp.enc_tid, cp.en_rand, 16);
}

static void cp_enc_end(void)
{
	cp.enc_st = CE_NONE;
	if (cp.wait == CW_ENC)
		cp.wait = CW_NONE;
}

/* the context as the slave left it before its LMP_accepted for the start
 * (control 0x0003, the key at +4 least significant byte first) */
static void cp_ctx_check(int on)
{
	uint32_t i, ok = m16(CP_CTX) == (on ? 3U : 0U);

	for (i = 0; on && i < 16; i++)
		ok &= mem[CP_CTX + 4U + i - BB_LO] == cp.kc[i];
	if (ok)
		cp.ctx_ok++;
	else
		cp.ctx_bad++;
}

/* the slave's PDUs in the master's encryption procedure; 1 taken */
static int cp_enc_rx(uint32_t op, const uint8_t *b, uint32_t n)
{
	uint32_t ref = n >= 2 ? b[1] : 0;
	uint8_t p[1] = { 0 };

	if (cp.enc_st == CE_NONE)
		return 0;
	if (op == 3 && ref == 15 && cp.enc_st == CE_MODE) {
		if (cp.enc_mode)
			cp_enc_size();
		else {
			cp.enc_st = CE_STOP;
			cp_lmp_t(18, cp.enc_tid, p, 0);
		}
		return 1;
	}
	if (op == 3 && ref == 16 && cp.enc_st == CE_SIZE) {
		cp_enc_start(cp.ks);
		return 1;
	}
	if (op == 16 && cp.enc_st == CE_SIZE && n >= 2) {
		/* the slave's own proposal: accepted when we can (we take 1..16) */
		cp.ks_prop++;
		p[0] = 16;
		cp_lmp_t(3, cp.enc_tid, p, 1);
		cp_enc_start(b[1]);
		return 1;
	}
	if (op == 3 && ref == 17 && cp.enc_st == CE_START) {
		cp_ctx_check(1);
		if (cp.ks_n < 8)
			cp.ks_hist[cp.ks_n++] = cp.ks_used;
		cp.enc = 1;
		cp.enc_starts++;
		cp_enc_end();
		return 1;
	}
	if (op == 3 && ref == 18 && cp.enc_st == CE_STOP) {
		cp_ctx_check(0);
		cp.enc = 0;
		cp.enc_stops++;
		cp_enc_end();
		return 1;
	}
	if (op == 4 && n >= 3 && (ref == 15 || ref == 16 || ref == 17 || ref == 18)) {
		if (ref == 16) {
			cp.ks_refused++;
			cp.ks_reason = b[2];
		}
		cp.enc_refused++;
		cp.enc_reason = b[2];
		cp_enc_end();
		return 1;
	}
	return 0;
}

static void cp_wait(int kind, uint32_t id);

/* ---- M5.3: Secure Simple Pairing, the master's side, as a phone does it
 * (Core spec Vol 2 Part C 4.2.7, Part H 7; m5-classic-trace.md L23 to L30).
 * The crypto is ctrl_crypto.h's (proven apart against the Core spec sample
 * data, test/host_crypto.c); on the air every value least significant byte
 * first, the public key X then Y */

static void cp_rev(uint8_t *d, const uint8_t *s, uint32_t n)
{
	uint32_t i;

	for (i = 0; i < n; i++)
		d[i] = s[n - 1U - i];
}

static void cp_sp16(int op, const uint8_t v[16])
{
	uint8_t p[16];

	cp_rev(p, v, 16);
	cp_lmp_t(op, cp.sp_tid, p, 16);
}

static void cp_sp_begin(int init, int tid)
{
	/* a made up private key (m5-classic-trace.md 24: --cls-ssp-key) */
	static const uint8_t priv[24] = { 0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6, 0xab, 0xf7, 0x15, 0x88,
					  0x09, 0xcf, 0x4f, 0x3c, 0x76, 0x2e, 0x71, 0x60, 0xf3, 0x8b, 0x4d, 0xa5 };
	uint32_t i;

	cp.ssp = CS_IO;
	cp.sp_init = init;
	cp.sp_tid = tid;
	cp.sp_runs++;
	cp.s_rx = cp.m_tx = cp.sp_dh_ok = 0;
	cp.sp_mut = cp.sp_back = 0;
	memcpy(cp.m_priv, priv, 24);
	(void)cr_p192_public(cp.m_priv, cp.m_pub);
	for (i = 0; i < 16; i++)
		cp.m_n[i] = (uint8_t)(0x0F + 0x1E * i + cp.sp_runs);
}

static void cp_sp_fail(uint32_t reason)
{
	cp.ssp = CS_NONE;
	cp.sp_fail++;
	cp.sp_reason = reason;
	if (cp.wait == CW_SSP)
		cp.wait = CW_NONE;
}

/* the master's public key: the header, then three payloads (SPX_PUBKEY: Y
 * with bit 0 flipped, a point off the curve) */
static void cp_sp_key_next(void)
{
	uint8_t k[48], t[48], p[3] = { 1, 1, 48 };

	if (!cp.m_tx) {
		cp_lmp_t(61, cp.sp_tid, p, 3);
	} else {
		memcpy(k, cp.m_pub, 48);
		if (cp.sp_fault == SPX_PUBKEY)
			k[47] ^= 1U;
		cp_rev(t, k, 24);
		cp_rev(t + 24, k + 24, 24);
		cp_lmp_t(62, cp.sp_tid, t + 16U * (cp.m_tx - 1U), 16);
	}
	cp.m_tx++;
}

/* E = f3(DHKey, N_self, N_other, 0, IOcap_self, A_self, A_other) of the
 * master (own) or the slave */
static void cp_sp_check(int own, uint8_t e[16])
{
	const uint8_t *si = own ? cp.sp_io : cp.sp_sio;
	uint8_t io[3], r[16], a1[6], a2[6];

	memset(r, 0, sizeof(r));
	io[0] = si[2];
	io[1] = si[1];
	io[2] = si[0];
	cp_rev(a1, own ? cp.bd : cp.target, 6);
	cp_rev(a2, own ? cp.target : cp.bd, 6);
	cr_f3(cp.dh, own ? cp.m_n : cp.s_n, own ? cp.s_n : cp.m_n, r, io, a1, a2, e);
}

/* both checks passed: LK = f2(DHKey, N_master, N_slave, "btlk", master,
 * slave); the initiator starts the mutual authentication and waits for the
 * slave's challenge (L24), the responder challenges back after the
 * slave's (L25) */
static void cp_sp_done(void)
{
	uint8_t m[6], s[6], lk[16];
	uint32_t i;

	cp_rev(m, cp.slave ? cp.target : cp.bd, 6);
	cp_rev(s, cp.slave ? cp.bd : cp.target, 6);
	cr_f2(cp.dh, cp.slave ? cp.s_n : cp.m_n, cp.slave ? cp.m_n : cp.s_n, m, s, lk);
	cp_rev(cp.lk, lk, 16);
	memcpy(cp.key, cp.lk, 16);
	cp.has_key = 1;
	cp.ssp = CS_NONE;
	cp.sp_ok++;
	if (!cp.sp_init) {
		cp.sp_back = 1;
		return;
	}
	for (i = 0; i < 16; i++)
		cp.au_rand[i] = (uint8_t)(0x31 + 0x07 * i + cp.sp_runs);
	cr_e1(cp.key, cp.au_rand, cp.target, cp.sres, cp.aco);
	cp.sp_mut = 1;
	cp_lmp_t(11, cp.sp_tid, cp.au_rand, 16);
}

/* the slave's pairing PDUs; 1 taken */
static int cp_ssp_rx(uint32_t op, const uint8_t *b, uint32_t n)
{
	uint32_t ref = n >= 2 ? b[1] : 0;
	int tid = (int)(b[0] & 1U);
	uint8_t v[16], w[16], p[4];

	if (op == 127 && n >= 5 && ref == 25) {	/* the slave initiates */
		if (cp.sp_refuse) {
			p[0] = 2;
			p[1] = 127;
			p[2] = 25;
			p[3] = (uint8_t)cp.sp_refuse;
			cp_lmp_t(127, tid, p, 4);
			return 1;
		}
		cp_sp_begin(0, tid);
		memcpy(cp.sp_sio, b + 2, 3);
		p[0] = 26;
		memcpy(p + 1, cp.sp_io, 3);
		cp_lmp_t(127, tid, p, 4);
		cp.ssp = CS_KEYS;
		return 1;
	}
	if (cp.ssp == CS_NONE && cp.sp_mut != 1)
		return 0;
	if (cp.ssp != CS_NONE && tid != cp.sp_tid &&
	    ((op >= 61 && op <= 65) || (op == 127 && ref >= 25 && ref <= 30) ||
	     ((op == 3 || op == 4) && ref >= 61 && ref <= 65)))
		cp.sp_tid_bad++;	/* every PDU of a pairing: the initiator's TID (L26) */
	if (op == 127 && n >= 5 && ref == 26 && cp.ssp == CS_IO && cp.sp_init) {
		memcpy(cp.sp_sio, b + 2, 3);
		cp.ssp = CS_KEYS;
		cp_sp_key_next();
		return 1;
	}
	if (op == 127 && n >= 5 && ref == 2 && b[3] == 25) {
		if (b[4] == 0x23 && cp.ssp != CS_NONE && !cp.sp_init)
			return 1;	/* both started, ours lost: now the responder (Part C 2.5.1) */
		cp_sp_fail(b[4]);	/* the slave refused our IO capability request */
		return 1;
	}
	if (op == 127 && ref >= 27 && ref <= 29) {
		cp.sp_peer_failed = ref;	/* numeric comparison, passkey, OOB failed */
		cp_sp_fail(0x05);
		return 1;
	}
	if (op == 3 && (ref == 61 || ref == 62) && cp.ssp == CS_KEYS) {
		if (cp.m_tx < 4) {
			cp_sp_key_next();
		} else if (!cp.sp_init) {
			/* the responder commits: Cb = f1(PKbx, PKax, Nb, 0) */
			cr_f1(cp.m_pub, cp.s_pub, cp.m_n, 0, v);
			if (cp.sp_fault == SPX_COMMIT)
				v[15] ^= 1U;
			cp.ssp = CS_NONCES;
			cp_sp16(63, v);
		}
		return 1;
	}
	if (op == 4 && n >= 3 && ref >= 61 && ref <= 65) {
		cp_sp_fail(b[2]);
		return 1;
	}
	if (op == 61 && cp.ssp == CS_KEYS) {
		if (n < 4 || b[1] != 1 || b[2] != 1 || b[3] != 48)
			cp.sp_hdr_bad++;
		cp.s_rx = 0;
		p[0] = 61;
		cp_lmp_t(3, tid, p, 1);
		return 1;
	}
	if (op == 62 && cp.ssp == CS_KEYS && n >= 17 && cp.s_rx < 48) {
		memcpy(cp.s_raw + cp.s_rx, b + 1, 16);
		cp.s_rx += 16;
		p[0] = 62;
		cp_lmp_t(3, tid, p, 1);
		if (cp.s_rx == 48) {
			cp_rev(cp.s_pub, cp.s_raw, 24);
			cp_rev(cp.s_pub + 24, cp.s_raw + 24, 24);
			cp.sp_dh_ok = (uint32_t)cr_p192_dhkey(cp.s_pub, cp.m_priv, cp.dh);
			if (cp.sp_init)
				cp.ssp = CS_NONCES;	/* the responder commits next */
			else
				cp_sp_key_next();	/* the responder's key after the initiator's */
		}
		return 1;
	}
	if (op == 63 && n >= 17 && cp.ssp == CS_NONCES && cp.sp_init) {
		cp_rev(cp.s_c, b + 1, 16);
		cp_sp16(64, cp.m_n);
		return 1;
	}
	if (op == 64 && n >= 17 && cp.ssp == CS_NONCES) {
		cp_rev(cp.s_n, b + 1, 16);
		p[0] = 64;
		if (!cp.sp_init) {
			cp_lmp_t(3, tid, p, 1);
			cp_sp16(64, cp.m_n);
			cp.value = cr_g(cp.s_pub, cp.m_pub, cp.s_n, cp.m_n) % 1000000U;
			cp.ssp = CS_CHECK;
			return 1;
		}
		cr_f1(cp.s_pub, cp.m_pub, cp.s_n, 0, v);
		if (memcmp(v, cp.s_c, 16)) {
			cp.sp_cb_bad++;
			p[1] = 0x05;
			cp_lmp_t(4, tid, p, 2);
			cp_sp_fail(0x05);
			return 1;
		}
		cp.sp_cb_ok++;
		cp_lmp_t(3, tid, p, 1);
		cp.value = cr_g(cp.m_pub, cp.s_pub, cp.m_n, cp.s_n) % 1000000U;
		cp.ssp = CS_CHECK;
		if (cp.sp_fault == SPX_USER) {	/* the phone's user says no */
			p[0] = 27;
			cp_lmp_t(127, tid, p, 1);
			cp_sp_fail(0x05);
			return 1;
		}
		cp_sp_check(1, v);
		if (cp.sp_fault == SPX_CHECK)
			v[15] ^= 1U;
		cp_sp16(65, v);
		return 1;
	}
	if (op == 3 && ref == 64)
		return 1;
	if (op == 65 && n >= 17 && cp.ssp == CS_CHECK) {
		cp_rev(w, b + 1, 16);
		cp_sp_check(0, v);
		if (!cp.sp_dh_ok || memcmp(v, w, 16)) {
			cp.sp_e_bad++;
			p[0] = 65;
			p[1] = 0x05;
			cp_lmp_t(4, tid, p, 2);
			cp_sp_fail(0x05);
			return 1;
		}
		cp.sp_e_ok++;
		p[0] = 65;
		cp_lmp_t(3, tid, p, 1);
		if (cp.sp_init) {
			cp_sp_done();
			return 1;
		}
		cp_sp_check(1, v);
		if (cp.sp_fault == SPX_CHECK)
			v[15] ^= 1U;
		cp_sp16(65, v);
		return 1;
	}
	if (op == 3 && ref == 65) {
		if (cp.ssp == CS_CHECK && !cp.sp_init)
			cp_sp_done();	/* the slave took our Eb */
		return 1;
	}
	if (op == 12 && cp.sp_mut == 1 && n >= 5) {
		/* the slave's answer to our challenge under the new key */
		if (!memcmp(b + 1, cp.sres, 4))
			cp.auth_ok++;
		else
			cp.auth_bad++;
		cp.sp_mut = 2;
		return 1;
	}
	return 0;
}

/* the slave's own requests (TID 1) the master answers (Core spec Vol 2 Part C) */
static int cp_answer(uint32_t op, const uint8_t *b, uint32_t n)
{
	static const uint8_t f[8] = { 0x8F, 0x02, 0x00, 0x18, 0x08, 0x02, 0x19, 0x81 };
	uint8_t p[16], aco[12];
	uint32_t k;

	switch (op) {
	case 39:			/* LMP_features_req */
		cp_lmp_t(40, (int)(b[0] & 1U), f, 8);
		return 1;
	case 11:			/* LMP_au_rand: the slave verifies us (its TID: after a
					 * pairing the master started, the master's) */
		cp.sl_auth++;
		if (!cp.has_key) {
			cp.sl_auth_nokey++;
			p[0] = 11;
			p[1] = 0x06;	/* key missing (the master may say it) */
			cp_lmp_t(4, (int)(b[0] & 1U), p, 2);
			return 1;
		}
		cr_e1(cp.key, b + 1, cp.bd, p, aco);
		memcpy(cp.aco, aco, 12);
		cp.have_aco = 1;
		cp_lmp_t(12, (int)(b[0] & 1U), p, 4);
		if (cp.sp_mut) {	/* the slave's half of the mutual authentication: done */
			cp.sp_mut = 0;
			if (cp.wait == CW_SSP)
				cp.wait = CW_NONE;
		}
		if (cp.sp_back) {
			/* the responder challenges back under the new key (L25) */
			cp.sp_back = 0;
			for (k = 0; k < 16; k++)
				cp.au_rand[k] = (uint8_t)(0x71 + 0x0B * k + cp.sp_runs);
			cr_e1(cp.key, cp.au_rand, cp.target, cp.sres, cp.aco);
			cp.auth_tid = 0;
			cp_lmp_t(11, 0, cp.au_rand, 16);
			cp_wait(CW_AUTH, 0);
		}
		return 1;
	case 15:			/* LMP_encryption_mode_req: accepted, then we go on */
		if (n < 2)
			return 1;
		p[0] = 15;
		cp_lmp_t(3, 1, p, 1);
		cp.enc_tid = 1;
		cp.enc_mode = b[1];
		if (b[1]) {
			cp_enc_size();
		} else {
			cp.enc_st = CE_STOP;
			cp_lmp_t(18, 1, p, 0);
		}
		return 1;
	case 45:			/* LMP_max_slot: what we may send */
		if (n >= 2)
			cp.s_max = b[1];
		return 1;
	case 127:
		if (n >= 3 && b[1] == 3) {	/* LMP_features_req_ext: page 1 SSP host */
			memset(p, 0, sizeof(p));
			p[0] = 4;
			p[1] = b[2];
			p[2] = 1;
			p[3] = b[2] == 1 ? 1 : b[2] == 0 ? f[0] : 0;
			if (b[2] == 0)
				memcpy(p + 3, f, 8);
			cp_lmp_t(127, (int)(b[0] & 1U), p, 11);
			return 1;
		}
		return 0;
	default:
		return 0;
	}
}

/* ---- M5.4: the phone as slave, answering our page and our polls ------------------------------
 *
 * Written from the notes and the Core spec, not from ctrl_classic.c:
 * m5-classic-trace.md 31 to 38 (BBLib2 paging the emulator's phone and its
 * air model decisions L33 to L43), 39 (the unit while paging), 42, and the
 * Core spec (Vol 2 Part B 8.3, 8.4 page and page response; Part C with the
 * phone as slave). The same cp, with cp.slave set once it answered our page.
 *
 *   page     the page command is a write of 0x4F08A0 with bits 13..15 zero and
 *            an LT_ADDR in bits 8..10, the piconet P in bits 11..12 (L33);
 *            from then on a ring entry of kind 3 with that LT_ADDR and
 *            piconet and 0x60 in bits 8..14, run while 0x4F0122 bit 6 is set,
 *            is a page slot (ID packets with the access code of 0x4F12A8).
 *            The phone page scans from ans_at on and answers the first page
 *            slot if 0x4F12A8 is the Core spec's sync word entry of its
 *            address (L34), 0x4F0910 bits 2..3 and 0x4F0912 bits 0..4 give
 *            its repetition mode (R1: 1 and 5; 42), piconet P's access code
 *            (0x4F12CC + 0xC P) is our own entry and clock entry P has mode
 *            0 (L37); else it never hears us (pg_bad). Four slots later (its
 *            ID, our FHS, its ID) it takes our FHS (built by the hardware from
 *            0x4F1280, 0x4F128C, 0x4F0910, the page command's LT_ADDR and our
 *            native clock: L35, L37) and 0x4F0162 bit 6 latches if enabled
 *            (else lost: it answers a later page slot)
 *   link     our hardware is the master (L38, a model decision): in a count
 *            whose entry is the link's (kind 3, the LT_ADDR, 0x60, the
 *            piconet and the page's data slot) it sends the next handed over
 *            TX buffer of that slot (checked as the slave's of cp_exchange),
 *            else POLL once m_tpoll counts have passed or right after an
 *            exchange that carried data either way. The phone answers in the
 *            slave slot with its next queued packet (cut by cp_frame into the
 *            largest our LMP_max_slot allows) or NULL, chosen before it reads
 *            ours (L40); a DH3 or DH5 is heard only when the entries of every
 *            count it takes are the link's or its idle padding (kind 1, the
 *            rest the same; 42), else the exchange is lost whole. An exchange
 *            heard: the no receive counter cleared and bit 0 latched if
 *            enabled (never for a master, L39); our buffer acknowledged in
 *            the same exchange (+6 = 0, flag 1, 0x4F020E, bit 6 + b); the
 *            phone's packet stored as cp_exchange stores the master's (bit
 *            1), else not acknowledged and sent again
 *   LMP      as a phone in the slave role (Part C, L40): its own transactions
 *            TID 1; it answers features, extended features, version and
 *            timing; accepts the host connection and then sends
 *            LMP_setup_complete (or refuses with sl_refuse); answers our
 *            challenge with E1 under its key; accepts the encryption mode,
 *            our key size up to its ks (above: its own key size request with
 *            ks, Part C 4.2.5.2), the start (our context must already receive
 *            with E3's key: 34.6) and the stop (transmit already off), and
 *            checks the context when we write 0x0003 (or 0) after its
 *            LMP_accepted; it counts our PDUs whose TID is not the one the
 *            Core spec gives them (tid_bad, Part C 2.5.1). Its script runs
 *            once the setup is complete both ways
 */

/* the TID of one of our PDUs (us the master): what we start TID 0, an answer
 * the TID of what it answers; pairing PDUs are checked by cp_ssp_rx */
static void cs_tid(const uint8_t *b, uint32_t n)
{
	uint32_t op = b[0] >> 1, tid = b[0] & 1U, ref = n >= 2 ? b[1] : 0;
	int want = -1;

	if (op == 39 || op == 37 || op == 51 || op == 49 || op == 7 || op == 45 || op == 15 ||
	    (op == 127 && ref == 3))
		want = 0;
	else if (op == 40 || op == 38 || op == 48 || (op == 127 && ref == 4))
		want = 1;
	else if (op == 16 || op == 17 || op == 18 || ((op == 3 || op == 4) && ref >= 16 && ref <= 18))
		want = cp.enc_tid;
	else if ((op == 3 || op == 4) && ref && ref != 11 && (ref < 61 || ref > 65))
		want = 1;
	if (want >= 0 && (int)tid != want)
		cp.tid_bad++;
}

/* our encryption procedure as master, the phone's side (Part C 4.2.5); 1 taken */
static int cs_enc_rx(uint32_t op, const uint8_t *b, uint32_t n)
{
	uint32_t ref = n >= 2 ? b[1] : 0, i, ok;
	uint8_t p[1], k[16];

	if (op == 15 && n >= 2) {	/* our mode request: accepted, we go on */
		p[0] = 15;
		cp_lmp_t(3, (int)(b[0] & 1U), p, 1);
		cp.enc_tid = (int)(b[0] & 1U);
		cp.enc_mode = b[1];
		cp.enc_st = b[1] ? CE_SIZE : CE_STOP;
		return 1;
	}
	if ((op == 3 || op == 4) && ref == 15 && cp.enc_st == CE_MODE) {
		if (op == 3) {		/* ours accepted: we go on */
			cp.enc_st = cp.enc_mode ? CE_SIZE : CE_STOP;
		} else {
			cp.enc_refused++;
			cp.enc_reason = n >= 3 ? b[2] : 0;
			cp_enc_end();
		}
		return 1;
	}
	if (op == 16 && n >= 2 && cp.enc_st == CE_SIZE) {
		if (b[1] <= cp.ks) {
			p[0] = 16;
			cp_lmp_t(3, cp.enc_tid, p, 1);
			cp.ks_used = b[1];
			cp.enc_st = CE_START;
		} else {		/* its own proposal (4.2.5.2) */
			cp.ks_prop++;
			p[0] = (uint8_t)cp.ks;
			cp_lmp_t(16, cp.enc_tid, p, 1);
		}
		return 1;
	}
	if ((op == 3 || op == 4) && ref == 16 && cp.enc_st == CE_SIZE) {
		if (op == 3) {
			cp.ks_used = cp.ks;
			cp.enc_st = CE_START;
		} else {
			cp.ks_refused++;
			cp.ks_reason = n >= 3 ? b[2] : 0;
			cp.enc_refused++;
			cp.enc_reason = cp.ks_reason;
			cp_enc_end();
		}
		return 1;
	}
	if (op == 17 && n >= 17 && cp.enc_st == CE_START) {
		/* the start (4.2.5.3): our context must receive with Kc' already */
		memcpy(cp.en_rand, b + 1, 16);
		cr_e3(cp.key, cp.en_rand, cp.aco, k);
		cr_reduce(k, cp.ks_used, cp.kc);
		ok = m16(CP_CTX) == 1U;
		for (i = 0; ok && i < 16; i++)
			ok = mem[CP_CTX + 4U + i - BB_LO] == cp.kc[i];
		if (ok)
			cp.ctx_rx_ok++;
		else
			cp.ctx_rx_bad++;
		p[0] = 17;
		cp_lmp_t(3, cp.enc_tid, p, 1);
		cp.enc_st = CE_ON;	/* cp_write: our 0x0003 */
		return 1;
	}
	if (op == 18 && cp.enc_st == CE_STOP) {
		/* 4.2.5.4 step 1: the central still transmits encrypted (this request)
		 * and receives plain: 0x0002 */
		if (m16(CP_CTX) == 2U)
			cp.ctx_rx_ok++;
		else
			cp.ctx_rx_bad++;
		p[0] = 18;
		cp_lmp_t(3, cp.enc_tid, p, 1);
		cp.enc_st = CE_OFF;	/* cp_write: our 0 */
		return 1;
	}
	return 0;
}

/*
 * The role switch the phone asks for as slave (m5-classic-trace.md 43, air
 * model decisions L44 to L51; the Core spec Vol 2 Part C 4.4.2, Part B
 * 8.6.5), written from the notes, not from ctrl_classic.c:
 *
 *   ask      LMP_slot_offset (625 us and its BD_ADDR, made up as the
 *            emulator's) and LMP_switch_req (TID 1) with the instant sw_lead
 *            counts ahead (slots of our clock, even); at our
 *            LMP_host_connection_req when sw_hc (L51: it accepts the host
 *            connection after the switch), or the script item swreq[:N].
 *            Our LMP_accepted agrees, LMP_not_accepted ends it (sw_reason)
 *   ring     from 5 counts before the instant every count must run the
 *            link's entry (sw_ring_bad: BBLib2's timer 5); at the instant the
 *            switch command (0x4F08A0 bits 14..15 = 11, low bits 3, the old
 *            air slot and LT_ADDR, the new air slot 1 and the same LT_ADDR:
 *            L45) must have come since the agreement, else nothing happens on
 *            the air (sw_cmd_bad counts a wrong one); the arming as BBLib2
 *            leaves it is checked (sw_prep_bad: clock entries 0 and 1, the
 *            enables 2, 8, 9, RX flag B, no TX buffer handed over)
 *   air      from the instant's count no link exchange (L44); the FHS in the
 *            first count whose entry is the old link's (L46: clock entry 1 on
 *            its clock, the sync entry of air slot 1, entry 1 + 0x1C its
 *            LT_ADDR, the FHS block; 0x4F0162 bit 2 if enabled, L47); its
 *            first POLL in the next such count: bit 8 (L48), and from then
 *            on it is the master of piconet 1 (L49: its FHS's LT_ADDR, TID 0,
 *            ARQ afresh, its polls every m_tpoll... as cp_exchange); no FHS
 *            or no POLL by newconnectionTO (16 counts): bit 9 and it stays
 *            slave (L50); SWA_SILENT: nothing latches at all (our deadline);
 *            sw_deaf: from the agreement to the instant it hears nothing
 *            from our hardware (a buffer of ours stays handed over)
 */
static void cs_sw_ask(uint32_t lead)
{
	uint8_t p[8];
	uint32_t slots;

	p[0] = 0x71;			/* 625 us */
	p[1] = 0x02;
	memcpy(p + 2, cp.bd, 6);
	cp_lmp_t(52, 1, p, 8);
	cp.sw_inst = (ticks() + lead) & CTRL_CLK_MASK;
	slots = cp.sw_inst << 1;
	p[0] = (uint8_t)slots;
	p[1] = (uint8_t)(slots >> 8);
	p[2] = (uint8_t)(slots >> 16);
	p[3] = (uint8_t)(slots >> 24);
	cp_lmp_t(19, 1, p, 4);
	cp.sw_st = SWM_ASKED;
	cp.sw_cmd = cp.sw_cmd_n = 0;
}

/* the end of its switch request: done (it is master) or not; the host
 * connection waiting for it accepted (L51) */
static void cs_sw_end(int done)
{
	uint8_t p[1] = { 51 };

	cp.sw_st = done ? SWM_DONE : SWM_FAILED;
	cp.sw_end_n = ticks();
	if (cp.wait == CW_SW)
		cp.wait = CW_NONE;
	if (cp.sw_hc_tid) {
		cp_lmp_t(3, cp.sw_hc_tid - 1, p, 1);
		cp_lmp_t(49, cp.slave, p, 0);	/* its own setup complete, in its role now */
		cp.sl_setup = 1;
		cp.sw_hc_tid = 0;
	}
}

/* our answer to its LMP_switch_req (also one too late for its instant, and
 * to the script item switch after a switch); 1 taken */
static int cs_sw_rx(uint32_t op, const uint8_t *b, uint32_t n)
{
	if ((op != 3 && op != 4) || n < 2 || b[1] != 19 || cp.sw_st == SWM_NONE)
		return 0;
	if (op == 4) {
		cp.sw_refused++;
		cp.sw_reason = n >= 3 ? b[2] : 0;
	}
	if (cp.sw_st == SWM_ASKED) {
		if (op == 3)
			cp.sw_st = SWM_AGREED;
		else
			cs_sw_end(0);
	}
	if (cp.wait == CW_LMP)
		cp.wait = CW_NONE;
	return 1;
}

/* its FHS in the new piconet's timing (L46, L47) */
static void cs_sw_fhs(void)
{
	uint8_t e[12], b[4];
	uint32_t mclk = (ticks() + cp.clk_ofs) & CTRL_CLK_MASK;

	t_entry(cp.bd, e);
	mem_put(EB_SYNC_SLOT + 0xCU * CP_P, e, 12);
	s16(BB_CLK_ENT + 0x20U * CP_P + 0x1CU, cp.sw_lt);
	b[0] = (uint8_t)cp.cod;
	b[1] = (uint8_t)(cp.cod >> 8);
	b[2] = (uint8_t)(cp.cod >> 16);
	b[3] = 0;
	mem_put(EB_FHS_COD, b, 4);
	s16(EB_FHS_CLK, mclk & 0xFFFFU);
	s16(EB_FHS_CLK + 2U, mclk >> 16);
	s16(EB_FHS_FLAGS, cp.sw_lt << 3 | cp.sr << 6 | 1U << 8);
	s16(EB_FHS_CLKOFS, (0U - cp.clk_ofs) & 0x7FFFU);
	cp.sw_clk = 1;
	if (m16(BB_EN_CL) & 0x0004U)
		cp.sw_bit2++;
	else
		cp.sw_lost++;
	cen_latch(BB_ST_CL, 0x0004U);
}

/* the arming as BBLib2 leaves it at the instant (43.4) */
static void cs_sw_prep(void)
{
	const uint32_t e0 = BB_CLK_ENT + 0x20U * cp.lp, e1 = BB_CLK_ENT + 0x20U * CP_P, k = cp.lslot;
	int ok;

	ok = m16(e1) == 1U && m16(e1 + 2U) == 1U && m16(e1 + 0x1CU) == cp.lt && m16(e1 + 0xEU) == 0x09C4U &&
	     (m16(e1 + 4U) & 0xFF80U) == 0x0200U && m16(e0) == 1U && m16(e0 + 2U) == 1U &&
	     m16(e0 + 0x1CU) == cp.lt && (m16(BB_EN_CL) & 0x0304U) == 0x0304U &&
	     m16(BB_RX_FLAGS + 4U * k + 2U) == 1U && m16(BB_TX_FLAGS + 8U * k) == 1U &&
	     m16(BB_TX_FLAGS + 8U * k + 2U) == 1U;
	if (!ok)
		cp.sw_prep_bad++;
}

/* bit 8 or 9 latched if enabled, else lost */
static void cs_sw_latch(uint32_t bit)
{
	if (m16(BB_EN_CL) & bit) {
		cen_latch(BB_ST_CL, bit);
		if (bit == 0x0100U)
			cp.sw_bit8++;
		else
			cp.sw_bit9++;
	} else {
		cp.sw_lost++;
	}
}

/* count n of the switch (the comment above cs_sw_ask); 1: no exchange in it */
static int cs_switch(uint32_t n, uint32_t h0, uint32_t h1)
{
	int32_t d = (int32_t)(((n - cp.sw_inst) & CTRL_CLK_MASK) << 6) >> 6;
	int link = (h0 & 0x8FU) == 0x03U && ((h0 >> 4) & 7U) == cp.lt && ((h0 >> 8) & 0x7FU) == 0x60U &&
		   h1 == (cp.lp << 14 | cp.lslot);

	if (cp.sw_st == SWM_ASKED || cp.sw_st == SWM_AGREED) {
		if (d < 0) {
			if (cp.sw_st == SWM_AGREED && d >= -5 && !link)
				cp.sw_ring_bad++;
			return 0;
		}
		if (cp.sw_st == SWM_ASKED) {	/* our answer never came in time */
			cp.sw_late++;
			cs_sw_end(0);
			return 0;
		}
		cp.sw_st = SWM_AT;	/* L44: no link exchange from here to the end */
		cs_sw_prep();
	}
	if (cp.sw_st != SWM_AT && cp.sw_st != SWM_FHS)
		return 0;
	if (d >= 16) {			/* newconnectionTO (L50): back as slave */
		if (cp.sw_air != SWA_SILENT && cp.sw_cmd)
			cs_sw_latch(0x0200U);
		cp.sw_failed++;
		cp.sw_clk = 0;
		cp.due_n = n;
		cs_sw_end(0);
		return 1;
	}
	if (!link) {
		cp.sw_entry_bad++;	/* the hardware does not run the old link here: nothing heard */
		return 1;
	}
	if (cp.sw_st == SWM_AT) {
		if (cp.sw_air == SWA_NOFHS || cp.sw_air == SWA_SILENT || !cp.sw_cmd)
			return 1;
		cs_sw_fhs();
		cp.sw_st = SWM_FHS;
		cp.sw_fhs_n = n;
		return 1;
	}
	if (cp.sw_air == SWA_NOPOLL)
		return 1;
	/* its first POLL, our NULL (L48): the switch done, it is the master (L49) */
	cs_sw_latch(0x0100U);
	cp.sw_done++;
	cp.slave = 0;
	cp.lt = cp.sw_lt;
	cp.s_tx = 0;
	cp.tx_next = 0;
	cp.due_n = n + 1U;
	cs_sw_end(1);
	return 1;
}

/* our requests as master the phone answers (Part C as slave); 1 taken */
static int cs_answer(uint32_t op, const uint8_t *b, uint32_t n)
{
	int tid = (int)(b[0] & 1U);
	uint8_t p[16];

	memset(p, 0, sizeof(p));
	switch (op) {
	case 37:			/* LMP_version_req */
		p[0] = 12;
		p[1] = 0xFF;
		p[2] = 0xFF;
		p[3] = 0x34;
		p[4] = 0x12;
		cp_lmp_t(38, tid, p, 5);
		return 1;
	case 47:			/* LMP_timing_accuracy_req */
		p[0] = 20;
		p[1] = 2;
		cp_lmp_t(48, tid, p, 2);
		return 1;
	case 51:			/* LMP_host_connection_req: its host accepts (or not) */
		p[0] = 51;
		if (cp.sl_refuse) {
			p[1] = (uint8_t)cp.sl_refuse;
			cp_lmp_t(4, tid, p, 2);
			return 1;
		}
		if (cp.sw_hc) {		/* L51: its answer is the switch, its accept after it */
			cp.sw_hc = 0;
			cp.sw_hc_tid = tid + 1;
			cs_sw_ask(cp.sw_lead);
			return 1;
		}
		cp_lmp_t(3, tid, p, 1);
		cp_lmp_t(49, 1, p, 0);	/* then its own LMP_setup_complete (L40) */
		cp.sl_setup = 1;
		return 1;
	case 46:			/* LMP_max_slot_req */
		p[0] = 46;
		cp_lmp_t(3, tid, p, 1);
		return 1;
	case 55:			/* LMP_supervision_timeout */
		cp.sl_supto = n >= 3 ? (uint32_t)b[1] | (uint32_t)b[2] << 8 : 0;
		return 1;
	case 49:			/* LMP_setup_complete (counted by cp_rx) */
	case 60:			/* LMP_set_AFH: no answer (4.1.4) */
		return 1;
	default:
		return 0;
	}
}

static void cp_sig(uint32_t code, uint32_t id, const uint8_t *d, uint32_t n)
{
	uint8_t b[64];

	b[0] = (uint8_t)code;
	b[1] = (uint8_t)id;
	b[2] = (uint8_t)n;
	b[3] = (uint8_t)(n >> 8);
	memcpy(b + 4, d, n);
	cp_frame(1, b, n + 4U);
}

static void cp_wait(int kind, uint32_t id)
{
	cp.wait = kind;
	cp.wait_id = id;
	cp.wait_since = now_us;
}

static uint32_t cp_hexto(const char *h, uint8_t *b, uint32_t max)
{
	uint32_t n = 0;
	unsigned v;

	while (n < max && h[0] && h[1] && h[0] != ',' && sscanf(h, "%2x", &v) == 1) {
		b[n++] = (uint8_t)v;
		h += 2;
	}
	return n;
}

/* the next script item (when nothing is awaited) */
static void cp_script(void)
{
	char item[64];
	const char *s = cp.script + cp.sp, *arg;
	uint8_t p[16], d[CTRL_CL_FRAME + 1024];	/* acl:LEN up to 1704 bytes */
	uint32_t n = 0, v, i;

	if (!*s || cp.wait || cp.stopped || cp.leaving || ticks() < cp.idle_until ||
	    ((cp.slave || cp.sw_done) && (!cp.sl_setup || !cp.setup_rx)))
		return;
	while (s[n] && s[n] != ',' && n < sizeof(item) - 1U) {
		item[n] = s[n];
		n++;
	}
	item[n] = 0;
	cp.sp += n + (s[n] == ',');
	arg = strchr(item, ':');
	v = arg ? (uint32_t)strtoul(arg + 1, 0, 0) : 0;
	memset(p, 0, sizeof(p));
	if (!strcmp(item, "features")) {
		static const uint8_t f[8] = { 0x8F, 0x02, 0x00, 0x18, 0x08, 0x02, 0x19, 0x81 };

		cp_lmp(39, f, 8);
		cp_wait(CW_LMP, 0);
	} else if (!strncmp(item, "featext", 7)) {
		p[0] = 3;
		p[1] = (uint8_t)v;
		p[2] = 1;
		p[3] = 1;		/* page 1: SSP host */
		cp_lmp(127, p, 11);
		cp_wait(CW_LMP, 0);
	} else if (!strcmp(item, "version")) {
		p[0] = 12;
		p[1] = 0xFF;
		p[2] = 0xFF;
		p[3] = 0x34;
		p[4] = 0x12;
		cp_lmp(37, p, 5);
		cp_wait(CW_LMP, 0);
	} else if (!strcmp(item, "name")) {
		cp_lmp(1, p, 1);
		cp_wait(CW_LMP, 0);
	} else if (!strcmp(item, "hostconn")) {
		cp_lmp(51, p, 0);
		cp_wait(CW_LMP, 0);
	} else if (!strcmp(item, "setup")) {
		cp_lmp(49, p, 0);
	} else if (!strcmp(item, "timing")) {
		cp_lmp(47, p, 0);
		cp_wait(CW_LMP, 0);
	} else if (!strcmp(item, "clkofs")) {
		cp_lmp(5, p, 0);
		cp_wait(CW_LMP, 0);
	} else if (!strncmp(item, "maxslot:", 8)) {
		p[0] = (uint8_t)v;
		cp_lmp(46, p, 1);
		cp_wait(CW_LMP, 0);
	} else if (!strncmp(item, "maxnote:", 8)) {
		p[0] = (uint8_t)v;
		cp_lmp(45, p, 1);
	} else if (!strncmp(item, "supto:", 6)) {
		p[0] = (uint8_t)v;
		p[1] = (uint8_t)(v >> 8);
		cp_lmp(55, p, 2);
	} else if (!strncmp(item, "qos:", 4)) {
		p[0] = (uint8_t)v;
		p[1] = (uint8_t)(v >> 8);
		p[2] = 1;
		cp_lmp(41, p, 3);
	} else if (!strncmp(item, "auth", 4) && (!item[4] || item[4] == ':')) {
		/* our challenge (4.2.1): SRES = E1(key, AU_RAND, the slave's BD_ADDR) */
		for (i = 0; i < 16; i++)
			cp.au_rand[i] = (uint8_t)(0x5A + 0x13 * i + v);
		cr_e1(cp.key, cp.au_rand, cp.target, cp.sres, cp.aco + 0);
		cp.auth_tid = cp.slave;
		cp_lmp(11, cp.au_rand, 16);
		cp_wait(CW_AUTH, 0);
	} else if (!strncmp(item, "encrypt:", 8)) {
		cp.ks = v;
		cp_enc_mode(1, cp.slave);
		cp_wait(CW_ENC, 0);
	} else if (!strcmp(item, "stopenc")) {
		cp_enc_mode(0, cp.slave);
		cp_wait(CW_ENC, 0);
	} else if (!strncmp(item, "acl:", 4)) {
		/* a data frame of v bytes to the slave's host (CID 0x0040) */
		for (i = 0; i < v && i < sizeof(d); i++)
			d[i] = (uint8_t)(i * 13U + v);
		cp_frame(0x0040, d, v);
	} else if (!strncmp(item, "wait:", 5)) {
		cp.idle_until = ticks() + v * 4U / 5U;	/* v ms */
	} else if (!strcmp(item, "iocap")) {
		p[0] = 25;
		p[1] = 1;		/* DisplayYesNo, no OOB, MITM general bonding */
		p[2] = 0;
		p[3] = 5;
		cp_lmp(127, p, 4);
		cp_wait(CW_LMP, 0);
	} else if (!strcmp(item, "pair")) {
		/* M5.3: the master pairs as the initiator (TID 0) and waits until it
		 * fails, or its mutual authentication is through both ways */
		cp_sp_begin(1, cp.slave);
		p[0] = 25;
		memcpy(p + 1, cp.sp_io, 3);
		cp_lmp(127, p, 4);
		cp_wait(CW_SSP, 0);
	} else if (!strcmp(item, "hold")) {
		cp_lmp(20, p, 6);
		cp_wait(CW_LMP, 0);
	} else if (!strcmp(item, "aurand")) {
		for (i = 0; i < 16; i++)
			p[i] = (uint8_t)(0xA0 + i);
		cp_lmp(11, p, 16);
		cp_wait(CTRL_KEY_MISSING ? CW_LMP : CW_DETACH, 0);	/* the answer */
	} else if (!strcmp(item, "inrand")) {
		cp_lmp(8, p, 16);
		cp_wait(CW_LMP, 0);
	} else if (!strcmp(item, "enc")) {
		p[0] = 1;
		cp_lmp(15, p, 1);
		cp_wait(CW_LMP, 0);
	} else if (!strcmp(item, "switch")) {
		cp_lmp(19, p, 4);
		cp_wait(CW_LMP, 0);
	} else if (!strncmp(item, "swreq", 5)) {
		/* M5.4, as slave: the role switch, v (else sw_lead) counts ahead */
		cs_sw_ask(v ? v : cp.sw_lead);
		cp_wait(CW_SW, 0);
	} else if (!strcmp(item, "sniff")) {
		cp_lmp(23, p, 9);
		cp_wait(CW_LMP, 0);
	} else if (!strncmp(item, "unknown:", 8)) {
		cp_lmp((int)v, p, 1);
		cp_wait(CW_LMP, 0);
	} else if (!strncmp(item, "ext:", 4)) {
		p[0] = (uint8_t)v;
		cp_lmp(127, p, 3);
		cp_wait(CW_LMP, 0);
	} else if (!strcmp(item, "slotofs")) {
		p[0] = 0x10;
		cp_lmp(52, p, 8);
	} else if (!strncmp(item, "l2info:", 7)) {
		p[0] = (uint8_t)v;
		cp_sig(0x0A, cp.next_id, p, 2);
		cp_wait(CW_L2, cp.next_id++);
	} else if (!strncmp(item, "l2echo:", 7)) {
		n = cp_hexto(arg + 1, d, 40);
		cp_sig(0x08, cp.next_id, d, n);
		cp_wait(CW_L2, cp.next_id++);
	} else if (!strncmp(item, "l2conn:", 7)) {
		p[0] = (uint8_t)v;
		p[1] = (uint8_t)(v >> 8);
		p[2] = (uint8_t)cp.mcid;
		p[3] = (uint8_t)(cp.mcid >> 8);
		cp_sig(0x02, cp.next_id, p, 4);
		cp_wait(CW_L2, cp.next_id++);
	} else if (!strcmp(item, "l2cfg")) {
		p[0] = (uint8_t)cp.scid;
		p[1] = (uint8_t)(cp.scid >> 8);
		p[4] = 0x01;		/* MTU 672 */
		p[5] = 2;
		p[6] = 0xA0;
		p[7] = 0x02;
		cp_sig(0x04, cp.next_id, p, 8);
		cp_wait(CW_L2, cp.next_id++);
	} else if (!strncmp(item, "data:", 5)) {
		for (i = 0; i < v && i < sizeof(d); i++)
			d[i] = (uint8_t)(i * 7U + v);
		memcpy(cp.wait_data, d, v);
		cp.wait_len = v;
		cp_frame(cp.scid, d, v);
		cp_wait(CW_ECHO, 0);
	} else if (!strcmp(item, "l2disc")) {
		p[0] = (uint8_t)cp.scid;
		p[1] = (uint8_t)(cp.scid >> 8);
		p[2] = (uint8_t)cp.mcid;
		p[3] = (uint8_t)(cp.mcid >> 8);
		cp_sig(0x06, cp.next_id, p, 4);
		cp_wait(CW_L2, cp.next_id++);
	} else if (!strcmp(item, "l2bad")) {
		cp_sig(0x55, cp.next_id, p, 2);
		cp_wait(CW_L2, cp.next_id++);
	} else if (!strncmp(item, "afh", 3) && (!item[3] || item[3] == ':' || !strncmp(item, "afhoff", 6))) {
		/* M6.2: LMP_set_AFH, afh[:map[:counts]] mode 1 (default map: channels
		 * 20..39 unused), afhoff[:map[:counts]] mode 0 (default all zero); the
		 * map as 20 hex digits in PDU order, the instant the master's clock
		 * plus counts (default 128, may be negative: passed), in slots */
		const char *r = item + (item[3] == 'o' ? 6 : 3);
		uint32_t mode = item[3] != 'o', ic;
		long ahead = 128;

		if (!mode)
			memset(p + 5, 0, 10);
		else
			cp_hexto("ffff0f0000ffffffff7f", p + 5, 10);
		if (*r == ':') {
			r++;
			if (*r && *r != ':')
				cp_hexto(r, p + 5, 10);
			r = strchr(r, ':');
			if (r)
				ahead = strtol(r + 1, 0, 0);
		}
		ic = (ticks() + cp.clk_ofs + (uint32_t)ahead) & CTRL_CLK_MASK;
		cp.afh_inst[cp.afh_sent++ % 8U] = ic;
		ic <<= 1;
		p[0] = (uint8_t)ic;
		p[1] = (uint8_t)(ic >> 8);
		p[2] = (uint8_t)(ic >> 16);
		p[3] = (uint8_t)(ic >> 24);
		p[4] = (uint8_t)mode;
		cp_lmp(60, p, 15);
	} else if (!strncmp(item, "idle:", 5)) {
		cp.idle_until = ticks() + v * CP_TPOLL;
	} else if (!strncmp(item, "detach:", 7)) {
		p[0] = (uint8_t)v;
		cp_lmp(7, p, 1);
		cp.leaving = 1;		/* gone once it is acknowledged */
	} else if (!strcmp(item, "silence")) {
		cp.stopped = 1;
	}
}

/* the master got a whole L2CAP frame from the slave */
static void cp_l2(const uint8_t *f, uint32_t n)
{
	uint32_t cid = (uint32_t)f[2] | (uint32_t)f[3] << 8, p, len, code, id;
	uint8_t r[8];

	if (cp.fr_n < CP_FRN) {
		cp.fr[cp.fr_n].n = ticks();
		cp.fr[cp.fr_n].len = (int)n;
		memcpy(cp.fr[cp.fr_n].b, f, n);
		cp.fr_n++;
	}
	if (cid == cp.mcid && cp.wait == CW_ECHO) {
		if (n - 4U == cp.wait_len && !memcmp(f + 4, cp.wait_data, cp.wait_len))
			cp.data_ok++;
		else
			cp.data_bad++;
		cp.wait = CW_NONE;
		return;
	}
	if (cid != 1) {
		cp.l2_data += cid >= 0x40;
		return;
	}
	for (p = 4; p + 4U <= n; p += 4U + len) {
		code = f[p];
		id = f[p + 1];
		len = (uint32_t)f[p + 2] | (uint32_t)f[p + 3] << 8;
		if (code == 0x03 && len >= 8)	/* connection response: the slave's CID */
			cp.scid = (uint16_t)(f[p + 4] | f[p + 5] << 8);
		if (code == 0x04) {	/* the slave's configuration request: success */
			r[0] = (uint8_t)cp.scid;
			r[1] = (uint8_t)(cp.scid >> 8);
			memset(r + 2, 0, 4);
			cp_sig(0x05, id, r, 6);
			cp.cfg_rsp++;
			continue;
		}
		if (cp.wait == CW_L2 && id == cp.wait_id && code != 0x04)
			cp.wait = CW_NONE;
	}
}

/* the master got a packet from the slave */
static void cp_rx(uint32_t llid, const uint8_t *b, uint32_t n)
{
	uint32_t want;

	cp.s_pkts++;
	if (llid == 3) {
		uint32_t op = b[0] >> 1u;

		if (cp.lmp_n < CP_LMPN) {
			cp.lmp[cp.lmp_n].n = ticks();
			cp.lmp[cp.lmp_n].len = (int)n;
			memcpy(cp.lmp[cp.lmp_n].b, b, n);
			cp.lmp_n++;
		}
		if (cp.slave)
			cs_tid(b, n);
		if (op == 49)
			cp.setup_rx++;
		if (op == 7) {
			cp.detach_rx++;
			cp.detach_reason = b[1];
			cp.leaving = 1;
			if (cp.wait == CW_DETACH || cp.wait == CW_AUTH || cp.wait == CW_ENC ||
			    cp.wait == CW_SSP)
				cp.wait = CW_NONE;
		}
		if (cs_sw_rx(op, b, n) || (cp.slave ? cs_enc_rx(op, b, n) : cp_enc_rx(op, b, n)) ||
		    cp_ssp_rx(op, b, n))
			return;
		if (cp.wait == CW_AUTH && (int)(b[0] & 1U) == cp.auth_tid &&
		    (op == 12 || (op == 4 && n >= 3 && b[1] == 11))) {
			if (op == 12 && n >= 5 && !memcmp(b + 1, cp.sres, 4)) {
				cp.auth_ok++;
				cp.have_aco = 1;
			} else if (op == 12) {
				/* a wrong SRES: the verifier ends the link (4.2.1.1) */
				uint8_t r = 0x05;

				cp.auth_bad++;
				cp_lmp(7, &r, 1);
				cp.leaving = 1;
			} else {
				cp.auth_refused++;
				cp.auth_reason = b[2];
			}
			cp.wait = CW_NONE;
			return;
		}
		if (cp.slave && cs_answer(op, b, n))
			return;
		if (((int)(b[0] & 1U) != cp.slave || op == 11) && cp_answer(op, b, n))
			return;
		if (cp.wait == CW_LMP && (int)(b[0] & 1U) == cp.slave)
			cp.wait = CW_NONE;
		return;
	}
	if (cp.sw_st == SWM_AGREED || cp.sw_st == SWM_AT || cp.sw_st == SWM_FHS)
		cp.sw_acl_bad++;	/* our ACL data while the switch runs */
	if (llid == 2)
		cp.ra_n = 0;
	else if (!cp.ra_n) {
		cp.s_bad++;
		return;
	}
	memcpy(cp.ra + cp.ra_n, b, n);
	cp.ra_n += n;
	want = cp.ra_n >= 4 ? 4U + ((uint32_t)cp.ra[0] | (uint32_t)cp.ra[1] << 8) : 0xFFFFU;
	if (cp.ra_n >= want) {
		cp_l2(cp.ra, want);
		cp.ra_n = 0;
	}
}

/* one exchange in count n (the master sends in this count) */
static void cp_exchange(uint32_t n, uint32_t h0, uint32_t h1)
{
	const uint32_t k = CTRL_CL_SLOT, rxd = EB_RXDESC + 0xCU * k, rxf = BB_RX_FLAGS + 4U * k;
	uint8_t *pool = ctrl_pool();
	struct cpkt *m = cp.qr != cp.qw ? &cp.q[cp.qr % CP_Q] : 0;
	uint32_t b, i, d, type, flags, off, len, data = 0, counts = 1, r, j, e0, e1;

	cp.ex++;
	if ((h0 & 0x8FU) != 0x03U || ((h0 >> 4) & 7U) != cp.lt || ((h0 >> 8) & 0x6FU) != 0x60U ||
	    h1 != ((CP_P << 14) | k)) {
		cp.missed++;		/* not the link's entry: the slave does not listen */
		cp.missed_le += ((h0 >> 8) & 0x7FU) < 0x60U;	/* an LE entry */
		cp.due_n = n + 1U;
		return;
	}
	if (m && m->len > 27) {
		/* a DH3 or DH5 with the answer takes 4 or 6 slots: the slave hears it
		 * only if the entries of those counts are all the link's */
		counts = m->len > 183 ? 3U : 2U;
		r = mem[BB_RING_RD - BB_LO] % CTRL_RING_N;
		for (j = 1; j < counts; j++) {
			e0 = m16(RING_LO + 4U * ((r + j) % CTRL_RING_N));
			e1 = m16(RING_LO + 4U * ((r + j) % CTRL_RING_N) + 2U);
			if (e0 != h0 || e1 != h1) {
				cp.multi_lost++;
				cp.due_n = n + 1U;
				return;
			}
		}
		cp.multi_tx++;
	}
	if (m && m->llid != 3 && cp.enc_st == CE_NONE && m16(CP_CTX) != (cp.enc ? 3U : 0U))
		cp.plain_bad++;		/* data while the slave's E0 does not match the master's */
	cp.heard++;
	cp.heard_once = 1;
	s16(CP_CNT, 0);
	cp.latched5 = 0;
	cen_latch(BB_ST_SLOT + 2U * k, 0x0001U);
	if (cp.s_tx) {			/* ARQN 1: the slave's packet acknowledged */
		b = (uint32_t)cp.s_buf;
		s16(EB_TXDESC + 0x10U * k + 8U * b + 6U, 0);
		s16(BB_TX_FLAGS + 8U * k + 2U * b, 1);
		s16(BB_TX_FLAGS + 8U * k + 6U, b);
		cen_latch(BB_ST_SLOT + 2U * k, 0x40U << b);
		cp.s_tx = 0;
		cp.tx_next = 1 - (int)b;
		if (cp.leaving && cp.detach_rx) {
			cp.stopped = 1;	/* the slave's detach acknowledged: gone */
			return;
		}
	}
	if (!m) {
		cp.polls++;
		if (!m16(rxf)) {	/* POLL: the hardware writes type and status (39.1) */
			s16(rxd + 8U, 1);
			s16(rxd + 0xAU, 1);
			if (cp.poll_bit1)
				cen_latch(BB_ST_SLOT + 2U * k, 0x0002U);
		}
	} else if (m16(rxf)) {
		cp.nak++;		/* no buffer: not acknowledged, sent again */
	} else {
		off = m16(rxd);
		if (off + (uint32_t)m->len > CTRL_POOL_SIZE || (m16(rxd + 2U) & 0x1FFFU) < (uint32_t)m->len) {
			cp.s_bad++;	/* beyond the block, or more than the armed buffer takes */
			cp.too_big += (m16(rxd + 2U) & 0x1FFFU) < (uint32_t)m->len;
		} else {
			memcpy(pool + off, m->b, (size_t)m->len);
			s16(rxd + 6U, (uint32_t)m->len);
			/* DM1 3, DH1 4, DH3 0xB, DH5 0xF (Vol 2 Part B 6.5) */
			s16(rxd + 8U, m->len > 183 ? 0xFU : m->len > 27 ? 0xBU : m->len > 17 ? 4U : 3U);
			s16(rxd + 0xAU, (uint32_t)m->llid | 4U | (uint32_t)m->len << 3);
			s16(rxf, 1);
			cen_latch(BB_ST_SLOT + 2U * k, 0x0002U);
		}
		cp.qr++;
		data = 1;
		if (cp.leaving && !cp.detach_rx && m->llid == 3 && m->b[0] >> 1 == 7) {
			cp.stopped = 1;	/* our detach acknowledged: gone */
			return;
		}
	}
	/* the slave's answer: the handed over buffer after the one last acknowledged */
	for (i = 0; i < 2; i++) {
		b = (uint32_t)(i ? 1 - cp.tx_next : cp.tx_next);
		d = EB_TXDESC + 0x10U * k + 8U * b;
		if (m16(BB_TX_FLAGS + 8U * k + 2U * b) || !m16(d + 6U))
			continue;
		type = m16(d);
		flags = m16(d + 2U);
		off = m16(d + 4U);
		len = m16(d + 6U);
		if ((type != 3 && type != 4) || (type == 3 && len > 17) || len > 27)
			cp.s_bad++;
		if ((flags & 3U) == 3U ? flags != 0x0707U || type != 3 :
		    flags != (0x0504U | (flags & 3U)) || !(flags & 3U))
			cp.s_bad++;
		if (off + len > CTRL_POOL_SIZE)
			cp.s_bad++;
		else
			cp_rx(flags & 3U, pool + off, len);
		cp.s_tx = 1;
		cp.s_buf = (int)b;
		data = 1;
		break;
	}
	if (i == 2)
		cp.nulls++;
	cp.due_n = n + (data || cp.qr != cp.qw ? counts : CP_TPOLL);
}

/* a page slot of ours (the comment above cs_tid): counted; the phone answers
 * the first one from ans_at on if it can hear it */
static void cs_page(uint32_t n, uint32_t h0, uint32_t h1)
{
	uint32_t p = (cp.pg_cmd >> 11) & 3U, lt = (cp.pg_cmd >> 8) & 7U, sr;
	uint8_t e[12];

	if (cp.pg_cmd && (m16(BB_EN_CL) & 0x0040U) && ((h0 >> 8) & 0x7FU) == 0x60U &&
	    ((h0 & 0x8FU) == 0x0AU || ((h0 & 0x8FU) == 0x03U && !(h0 & 0x70U))))
		cp.pg_scan++;		/* (34.2: none while BBLib2 pages) */
	if (!cp.pg_cmd || (h0 & 0x8FU) != 0x03U || ((h0 >> 4) & 7U) != lt || ((h0 >> 8) & 0x7FU) != 0x60U ||
	    h1 >> 14 != p || !(m16(BB_EN_CL) & 0x0040U))
		return;
	if (!cp.pg_entries++)
		cp.pg_first_n = n;
	if (!cp.ans_at || now_us < cp.ans_at)
		return;
	t_entry(cp.bd, e);
	sr = cp.sr == 1U ? 5U : cp.sr == 2U ? 6U : 0;
	if (!mem_eq(EB_SYNC_PAGED, e, 12) || ((m16(BB_SCANMODE) >> 2) & 3U) != cp.sr ||
	    (m16(BB_PAGE_SR) & 0x1FU) != sr) {
		cp.pg_bad++;		/* not its access code, or a train for another scan mode */
		return;
	}
	t_entry(cp.target, e);
	if (!mem_eq(EB_SYNC_SLOT + 0xCU * p, e, 12) || m16(BB_CLK_ENT + 0x20U * p)) {
		cp.pg_bad++;		/* the piconet is not ours, or not on our clock */
		return;
	}
	cp.ans_due = clk_start + (uint64_t)n * CTRL_TICK_US + 2500U;
	cp.ans_n = n;
	cp.lt = lt;
	cp.lp = p;
	cp.lslot = h1 & 7U;
}

/* four slots after the page slot: it took our FHS */
static void cs_deliver(void)
{
	uint8_t e[12];

	cp.ans_due = 0;
	t_entry(cp.target, e);
	cp.fhs_ok = mem_eq(EB_SYNC_OWN, e, 12);
	cp.fhs_cod = m16(EB_COD) | m16(EB_COD + 2U) << 16;
	cp.fhs_sr = (m16(BB_SCANMODE) >> 2) & 3U;
	cp.fhs_eir = m16(BB_SCANMODE) & 1U;
	cp.fhs_clk = ticks() & CTRL_CLK_MASK;
	if (!(m16(BB_EN_CL) & 0x0040U)) {
		cp.pg_lost++;
		return;
	}
	cen_latch(BB_ST_CL, 0x0040U);
	cp.slave = cp.connected = cp.hit = 1;
	cp.due_n = cp.ans_n + 3U;	/* newconnectionTO: our first POLL soon */
	cp.tx_next = 0;
}

/* M6.4 (m6-plan.md 11.1, the unit): ring entry i cuts a classic reply running
 * over it when it is an LE entry that runs (kind not 1) or an LE event's lead
 * (kind 1, the next entry an LE one that runs); idle entries otherwise do not */
static int le_cuts(uint32_t i)
{
	uint32_t e = m16(RING_LO + 4U * (i % CTRL_RING_N)), x = m16(RING_LO + 4U * ((i + 1U) % CTRL_RING_N));

	if (((e >> 8) & 0x7FU) >= 0x60U)
		return 0;
	if ((e & 0x8FU) != 0x01U)
		return 1;
	return ((x >> 8) & 0x7FU) < 0x60U && (x & 0x8FU) != 0x01U;
}

/* one exchange with our hardware as the master in count n (see above) */
static void cs_exchange(uint32_t n, uint32_t h0, uint32_t h1)
{
	const uint32_t k = cp.lslot, rxd = EB_RXDESC + 0xCU * k, rxf = BB_RX_FLAGS + 4U * k;
	uint8_t *pool = ctrl_pool();
	struct cpkt *s = cp.qr != cp.qw ? &cp.q[cp.qr % CP_Q] : 0;
	uint32_t b = 0, i, d, type, flags, off, len, r, j, e0, e1, counts = 1, data = 0, cut = 0;
	int found = -1;

	if ((h0 & 0x8FU) != 0x03U || ((h0 >> 4) & 7U) != cp.lt || ((h0 >> 8) & 0x7FU) != 0x60U ||
	    h1 != (cp.lp << 14 | k))
		return;			/* not the link's entry: our hardware sends nothing in it */
	if (cp.sw_deaf && cp.sw_st == SWM_AGREED)
		return;			/* (a test: our TX buffer stays handed over to the arming) */
	for (i = 0; i < 2 && found < 0; i++) {
		b = (uint32_t)(i ? 1 - cp.tx_next : cp.tx_next);
		if (!m16(BB_TX_FLAGS + 8U * k + 2U * b) && m16(EB_TXDESC + 0x10U * k + 8U * b + 6U))
			found = (int)b;
	}
	if (found < 0 && n < cp.due_n)
		return;			/* nothing to send, the poll not due */
	cp.ex++;
	cp.due_n = n + cp.m_tpoll;
	if (cp.stopped) {
		cp.missed++;		/* nobody answers */
		return;
	}
	if (s && s->len > 27) {
		counts = s->len > 183 ? 3U : 2U;
		r = mem[BB_RING_RD - BB_LO] % CTRL_RING_N;
		for (j = 1; j < counts; j++) {
			e0 = m16(RING_LO + 4U * ((r + j) % CTRL_RING_N));
			e1 = m16(RING_LO + 4U * ((r + j) % CTRL_RING_N) + 2U);
			if ((e0 != h0 && e0 != ((h0 & ~0x8FU) | 0x01U)) || e1 != h1) {
				if (le_cuts(r + j)) {
					cut = 1;	/* our poll heard, its reply cut */
					break;
				}
				cp.multi_lost++;	/* lost whole: sent again */
				cp.missed_le += ((e0 >> 8) & 0x7FU) < 0x60U;
				cp.due_n = n + 1U;
				return;
			}
		}
		if (!cut)
			cp.multi_tx++;
	}
	cp.heard++;
	cp.heard_once = 1;
	s16(CP_CNT, 0);
	cp.latched5 = 0;
	cen_latch(BB_ST_SLOT + 2U * k, 0x0001U);
	if (found >= 0) {
		b = (uint32_t)found;
		d = EB_TXDESC + 0x10U * k + 8U * b;
		type = m16(d);
		flags = m16(d + 2U);
		off = m16(d + 4U);
		len = m16(d + 6U);
		if ((type != 3 && type != 4) || (type == 3 && len > 17) || len > 27)
			cp.s_bad++;
		if ((flags & 3U) == 3U ? flags != 0x0707U || type != 3 :
		    flags != (0x0504U | (flags & 3U)) || !(flags & 3U))
			cp.s_bad++;
		if ((flags & 3U) != 3U && cp.enc_st == CE_NONE && m16(CP_CTX) != (cp.enc ? 3U : 0U))
			cp.plain_bad++;
		if (off + len > CTRL_POOL_SIZE)
			cp.s_bad++;
		else
			cp_rx(flags & 3U, pool + off, len);
		s16(d + 6U, 0);
		s16(BB_TX_FLAGS + 8U * k + 2U * b, 1);
		s16(BB_TX_FLAGS + 8U * k + 6U, b);
		cen_latch(BB_ST_SLOT + 2U * k, 0x40U << b);
		cp.tx_next = 1 - (int)b;
		data = 1;
	} else {
		cp.s_polls++;
	}
	if (s) {
		if (s->llid != 3 && cp.enc_st == CE_NONE && m16(CP_CTX) != (cp.enc ? 3U : 0U))
			cp.plain_bad++;
		if (cut) {
			cp.multi_cut++;	/* cut by an LE entry, yet acknowledged by our next packet: lost */
			cp.qr++;
		} else if (m16(rxf)) {
			cp.nak++;	/* no buffer: not acknowledged, sent again */
		} else {
			off = m16(rxd);
			if (off + (uint32_t)s->len > CTRL_POOL_SIZE ||
			    (m16(rxd + 2U) & 0x1FFFU) < (uint32_t)s->len) {
				cp.s_bad++;
				cp.too_big += (m16(rxd + 2U) & 0x1FFFU) < (uint32_t)s->len;
			} else {
				memcpy(pool + off, s->b, (size_t)s->len);
				s16(rxd + 6U, (uint32_t)s->len);
				s16(rxd + 8U, s->len > 183 ? 0xFU : s->len > 27 ? 0xBU : s->len > 17 ? 4U : 3U);
				s16(rxd + 0xAU, (uint32_t)s->llid | 4U | (uint32_t)s->len << 3);
				s16(rxf, 1);
				cen_latch(BB_ST_SLOT + 2U * k, 0x0002U);
			}
			if (s->llid == 3 && s->b[0] >> 1 == 7)
				cp.stopped = 1;	/* its detach heard: it leaves */
			cp.qr++;
		}
		data = 1;
	} else {
		cp.nulls++;
	}
	if (cp.leaving && cp.detach_rx)
		cp.stopped = 1;		/* our detach taken: it leaves the piconet */
	if (data)
		cp.due_n = n + counts;
}

/* M6.2: the AFH block of piconet P as the unit shows it (m6-afh.md 10): when
 * the piconet clock reaches the instant of a set whose control word has
 * bit 15, the hardware takes it: + 0 bits 12..13 = s + 1, bit 15 cleared.
 * And the link's entries as run: bit 12 changes recorded */
static void cp_afh_run(uint32_t n, uint32_t h0, uint32_t h1)
{
	const uint32_t blk = BB_AFH + 0x10U * CP_P;
	uint32_t s, ctl, inst, pclk = (n + cp.clk_ofs) & CTRL_CLK_MASK, bit;

	if (!cp.connected || cp.slave)
		return;
	for (s = 0; s < 2; s++) {
		ctl = m16(blk + 2U + 8U * s);
		inst = m16(blk + 4U + 8U * s) | m16(blk + 6U + 8U * s) << 16;
		if (!(ctl & 0x8000U) || (int32_t)(((pclk - inst) & CTRL_CLK_MASK) << 6) < 0)
			continue;
		s16(blk, (m16(blk) & ~0x3000U) | (s + 1U) << 12);
		s16(blk + 2U + 8U * s, ctl & 0x7FFFU);
		if (cp.afh_takes < 16) {
			cp.afh_take_n[cp.afh_takes] = n & CTRL_CLK_MASK;
			cp.afh_take_s[cp.afh_takes] = s;
		}
		cp.afh_takes++;
	}
	if ((h0 & 0x8FU) != 0x03U || ((h0 >> 4) & 7U) != cp.lt || h1 != ((CP_P << 14) | CTRL_CL_SLOT))
		return;
	cp.afh_runs++;
	bit = (h0 >> 12) & 1U;
	if (bit != cp.afh_bit) {
		if (cp.afh_edges < 16) {
			cp.afh_edge_n[cp.afh_edges] = n & CTRL_CLK_MASK;
			cp.afh_edge_v[cp.afh_edges] = bit;
		}
		cp.afh_edges++;
		cp.afh_bit = bit;
	}
}

static void cp_on_run(uint32_t n, uint32_t h0, uint32_t h1)
{
	const uint32_t k = CTRL_CL_SLOT;
	uint32_t c, lim, kind = h0 & 0x8FU, d, slot;
	uint8_t e[12], g[12];
	static const uint8_t giac[6] = { 0x33, 0x8B, 0x9E, 0, 0, 0 };

	if (!cp.on)
		return;
	/* the no receive counter of data slot 1 */
	if (m16(BB_EN_FIRST + 2U * k) & 0x20U) {
		c = m16(CP_CNT) + 1U;
		lim = m16(CP_CNT + 2U);
		if (c > cp.cnt_max)
			cp.cnt_max = c;
		if (lim && c >= lim) {
			c = 0;		/* back to 0 at the limit; bit 5 waits for a link count */
			cp.pend5 = !cp.no_bit5;
		}
		s16(CP_CNT, c);
	}
	if (cp.pend5 && !cp.latched5 && kind == 0x03U && (h1 & 7U) == k) {
		cen_latch(BB_ST_SLOT + 2U * k, 0x0020U);
		cp.latched5 = 1;
		cp.pend5 = 0;
	}
	if (!cp.connected && kind == 0x0AU && cp.inquire && now_us >= cp.inq_next &&
	    ((h0 >> 8) & 0x7FU) == 0x60U) {
		cp.inq_next = now_us + 100000U;
		t_entry(cp.target, e);
		t_entry(giac, g);
		if (!mem_eq(EB_SYNC_OWN, e, 12) || !mem_eq(EB_SYNC_GIAC, g, 12) ||
		    (m16(EB_COD) | m16(EB_COD + 2U) << 16) != CTRL_CL_COD) {
			cp.inq_bad++;
			return;
		}
		slot = h1 & 7U;
		d = EB_TXDESC + 0x10U * slot;
		if (m16(BB_SCANMODE) & 1U) {	/* the EIR after the FHS */
			if (m16(BB_TX_FLAGS + 8U * slot)) {
				cp.inq_bad++;	/* not handed over */
			} else {
				cp.eir_slot = slot;
				cp.eir_type = m16(d);
				cp.eir_flags = m16(d + 2U);
				cp.eir_n = m16(d + 6U) < 32U ? m16(d + 6U) : 32U;
				memcpy(cp.eir, ctrl_pool() + m16(d + 4U), cp.eir_n);
			}
		}
		if (m16(BB_EN_CL) & 0x0001U) {
			cen_latch(BB_ST_CL, 0x0001U);
			cp.inq_resp++;
		} else {
			cp.inq_lost++;
		}
		return;
	}
	if (!cp.hit && !cp.hit_due && kind == 0x03U && !(h0 & 0x70U) && cp.page_at &&
	    now_us >= cp.page_at && ((h0 >> 8) & 0x7FU) == 0x60U) {
		cp.page_runs++;
		if (cp.pscmd != (0x2000U | (h1 >> 14) << 11) || (h1 & 7U) != k) {
			cp.hit_bad++;
			return;
		}
		cp.hit_due = clk_start + (uint64_t)n * CTRL_TICK_US + 2500U;
		cp.hit_n = n;
		return;
	}
	cp_afh_run(n, h0, h1);
	if (cp.connected && cp.sw_st && cs_switch(n, h0, h1))
		return;
	if (!cp.connected && !cp.hit_due && !cp.ans_due)
		cs_page(n, h0, h1);
	if (cp.connected && cp.slave)
		cs_exchange(n, h0, h1);
	else if (cp.connected && !cp.stopped && n >= cp.due_n)
		cp_exchange(n, h0, h1);
}

static void cp_deliver(void)
{
	uint8_t e[12], m[12], b[4];
	uint32_t mclk, fl, ofs;

	cp.hit_due = 0;
	t_entry(cp.target, e);
	if (!mem_eq(EB_SYNC_OWN, e, 12) || ((m16(BB_SCANMODE) >> 2) & 3U) != 1U) {
		cp.hit_bad++;		/* our access code or R1 wrong: no page response */
		return;
	}
	t_entry(cp.bd, m);
	mclk = (ticks() + cp.clk_ofs) & CTRL_CLK_MASK;
	fl = cp.lt << 3 | cp.sr << 6 | 1U << 8;	/* reserved bits 8..9 = 01 (39.1) */
	ofs = (0U - cp.clk_ofs) & 0x7FFFU;		/* ours minus the master's (39.1) */
	mem_put(EB_FHS, m, 12);
	b[0] = (uint8_t)cp.cod;
	b[1] = (uint8_t)(cp.cod >> 8);
	b[2] = (uint8_t)(cp.cod >> 16);
	b[3] = 0;
	mem_put(EB_FHS_COD, b, 4);
	s16(EB_FHS_CLK, mclk & 0xFFFFU);
	s16(EB_FHS_CLK + 2U, mclk >> 16);
	s16(EB_FHS_FLAGS, fl);
	s16(EB_FHS_CLKOFS, ofs);
	mem_put(EB_SYNC_SLOT + 0xCU * CP_P, m, 12);
	if (!(m16(BB_EN_CL) & 0x0080U)) {
		cp.hit_lost++;
		return;
	}
	cen_latch(BB_ST_CL, 0x0080U);
	if (!cp.lt) {			/* LT_ADDR 0 (a test): no link; a good page later */
		cp.lt0++;
		cp.lt = 1;
		cp.page_at = now_us + 500000U;
		return;
	}
	cp.hit = cp.connected = 1;
	cp.due_n = cp.hit_n + 3U;
	cp.tx_next = 0;
}

static void cp_step(void)
{
	if (!cp.on)
		return;
	if (cp.hit_due && now_us >= cp.hit_due)
		cp_deliver();
	if (cp.ans_due && now_us >= cp.ans_due)
		cs_deliver();
	if (cp.wait && now_us - cp.wait_since > CP_WAIT_US) {
		cp.timeouts++;
		cp.wait = CW_NONE;
	}
	if (cp.connected)
		cp_script();
}

static uint32_t cp_read(uint32_t a, uint32_t w, int *hit)
{
	uint32_t v;

	if (a == BB_CLK_ENT + 0x20U * CP_P + 8U && w == 4 && cp.connected && (!cp.slave || cp.sw_clk)) {
		*hit = 1;		/* clock entry P runs on the master's clock (L1, 39.1) */
		return (ticks() + cp.clk_ofs) & CTRL_CLK_MASK;
	}
	if (a >= BB_ST_PICO && a < BB_ST_PICO + 6U && w == 2) {
		*hit = 1;		/* clears when read (the model's choice) */
		v = m16(a);
		s16(a, 0);
		return v;
	}
	return 0;
}

static void cp_write(uint32_t a, uint32_t w, uint32_t v)
{
	if (a >= CP_CTX && a < CP_CTX + 0x28U && cp.crlog_n < 256) {
		cp.crlog[cp.crlog_n].a = a;
		cp.crlog[cp.crlog_n].w = w;
		cp.crlog[cp.crlog_n++].v = v;
	}
	if (a == BB_CMD && w == 2) {
		if (cp.ncmd < 64)
			cp.cmds[cp.ncmd++] = v;
		if ((v & 0xE7FFU) == 0x2000U)
			cp.pscmd = v;	/* the page scan command names its air slot */
		if (!(v & 0xE0FFU) && (v & 0x0700U)) {
			cp.pg_cmd = v;	/* M5.4: the page command (L33) */
			cp.pg_cmd_n = ticks();
		}
		if ((v & 0xC000U) == 0xC000U && cp.sw_st == SWM_AGREED) {
			/* M5.4: the switch command (L45): the old air slot and LT_ADDR,
			 * the new air slot 1 with the same LT_ADDR, we become slave */
			if (v == (0xC000U | cp.lp << 11 | cp.lt << 8 | CP_P << 6 | cp.lt << 3 | 3U)) {
				cp.sw_cmd = v;
				cp.sw_cmd_n = ticks();
			} else {
				cp.sw_cmd_bad++;
			}
		}
	}
	/* M5.4: our context after the phone's LMP_accepted for the start or the
	 * stop: on with the key it computed, or off */
	if (a == CP_CTX && w == 2 && cp.slave && cp.enc_st == CE_ON && v == 3U) {
		uint32_t i, ok = 1;

		for (i = 0; i < 16; i++)
			ok &= mem[CP_CTX + 4U + i - BB_LO] == cp.kc[i];
		if (ok)
			cp.ctx_ok++;
		else
			cp.ctx_bad++;
		if (cp.ks_n < 8)
			cp.ks_hist[cp.ks_n++] = cp.ks_used;
		cp.enc = 1;
		cp.enc_starts++;
		cp_enc_end();
	} else if (a == CP_CTX && w == 2 && cp.slave && cp.enc_st == CE_OFF && v == 0) {
		cp.ctx_ok++;
		cp.enc = 0;
		cp.enc_stops++;
		cp_enc_end();
	}
}

/* the piconet clock event with the fine counter at f */
static void cp_pico(uint32_t f)
{
	s16(BB_CLK_ENT + 0x20U * CP_P + 0xEU, f);
	cen_latch(BB_ST_PICO + 2U * CP_P, 0x0001U);
}

static void model_reset(void)
{
	memset(mem, 0, sizeof(mem));
	memset(&mdl, 0, sizeof(mdl));
	clk2 = 0x5A1A0010U;		/* the unit's 0x400010 (test/check_tbx.py) */
	c8 = 0x2F87404CU;
	anabus = 0;
	frozen = freeze_on_adpll = 0;
	adpll_busy_reads = 0;
	radio_clk_set = 0;
	force_any = force_storm = 0;
	irq_hold_until = irq_due = 0;
	irq_jitter_us = 0;
	half_done = 0;
	cur_h0 = 0;
	rx_stuck = 0;
	memset(air, 0, sizeof(air));
	memset(&airst, 0, sizeof(airst));
	airst.last = -1;
	memset(&cen, 0, sizeof(cen));
	memset(&cp, 0, sizeof(cp));
}

/* ---- the recording register layer -------------------------------------------------------------- */

struct acc {
	uint64_t t;
	uint32_t tick, a, w, v;
	char rw, phase;			/* 'R' 'W' 'I' (IRQ 9 handler attached), 'E' 'X' (a run of
					 * the handler begins, ends); phase s a r p, scanning c n,
					 * the link l (from the CONNECT_IND on, handler included),
					 * classic k (M5.1, handler included) */
};

static struct acc *rec;
static uint32_t rec_n, rec_cap, recording;
static char phase = 's';

static void record(char rw, uint32_t a, uint32_t w, uint32_t v)
{
	if (!recording)
		return;
	if (rec_n == rec_cap) {
		rec_cap = rec_cap ? rec_cap * 2U : 4096U;
		rec = realloc(rec, rec_cap * sizeof(*rec));
		if (!rec)
			exit(2);
	}
	rec[rec_n++] = (struct acc){ now_us, ticks(), a, w, v, rw,
				     !in_isr || phase == 'l' || phase == 'k' ? phase :
				     phase == 'c' || phase == 'n' ? 'n' : 'r' };
}

static uint32_t bb_read(uint32_t a, uint32_t w)
{
	uint32_t v = 0, i;
	int hit = 0;

	if (a == BB_CLOCK && w == 4)
		return ticks() & CTRL_CLK_MASK;
	v = cp_read(a, w, &hit);	/* the classic peer's registers (M5.1) */
	if (hit)
		return v;
	if (a >= BB_ST_SLOT && a < BB_ST_SLOT + 0x10U && w == 2) {
		v = m16(a);		/* data slot status: clears when read (m4-conn-trace.md D7) */
		s16(a, 0);
		return v;
	}
	if (a == BB_ST_CL && w == 2) {
		v = m16(a);		/* bit 2 (a role switch's FHS) clears when read (L47) */
		s16(a, v & ~0x0004U);
		return v;
	}
	if (a >= 0x004F0140U && a < 0x004F0180U && w == 2)
		return status_rd(a);
	if (a == RF(RF_ADPLL) && w == 2) {
		adpll_reads++;
		return adpll_reads <= adpll_busy_reads ? (m16(a) | RF_ADPLL_BUSY) :
		       (m16(a) & ~RF_ADPLL_BUSY);
	}
	if (a >= RF(RF_ADPLL_TAB) && a < RF(RF_ADPLL_TAB + 2U * CTRL_ADPLL_TAB) && w == 2)
		return unit_tab[(a - RF(RF_ADPLL_TAB)) / 2U];
	for (i = 0; i < w; i++)
		v |= (uint32_t)mem[a - BB_LO + i] << (8U * i);
	return v;
}

static void bb_write(uint32_t a, uint32_t w, uint32_t v)
{
	uint32_t i, old;

	if (((a >= M_CRYPTO && a < M_CRYPTO + 0x28U) ||
	     (a == BB_EN_LEC && w == 2 && ((m16(a) ^ v) & 0x0010U))) && crlog_n < 512) {
		crlog[crlog_n].a = a;
		crlog[crlog_n++].v = v;
	}
	if (a >= BB_EN_FIRST && a <= BB_EN_LAST && w == 2) {
		old = m16(a);
		s16(a, v);
		/* a cleared enable clears its status; not data slot 1's (plan 20 M8.2
		 * S3, device 1: 0x4F0142 = 0x0040 with 0x4F0102 = 0 after the link's
		 * end, holding line 9, see pending) */
		if (a != BB_EN_FIRST + 2U * CTRL_SLOT)
			s16(a + 0x40U, m16(a + 0x40U) & (v | ~old));
		if (a == BB_EN_LE && rx_stuck && (v & LE_RX))
			s16(BB_ST_LE, m16(BB_ST_LE) | LE_RX);
		return;
	}
	if (a >= 0x004F0140U && a < 0x004F0180U) {
		if ((a == BB_ST_LE || (a >= BB_ST_LEC && a < BB_ST_LEC + 8U)) && w == 2)
			s16(a, m16(a) & ~v);
		else
			mdl.status_writes++;
		return;
	}
	if (a == 0x004F08BEU && (v & 0x8000U))
		radio_clk_set = 1;
	if (a == 0x004F0D02U && w == 2 && (v & 0x1000U)) {	/* the AES engine (M4.2) */
		uint8_t k[16], d[16], o[16];

		for (i = 0; i < 16; i++) {
			k[i] = mem[0x004F1790U - BB_LO + 15U - i];
			d[i] = mem[0x004F1780U - BB_LO + 15U - i];
		}
		aes128(k, d, o);
		for (i = 0; i < 16; i++)
			mem[0x004F1780U - BB_LO + 15U - i] = o[i];
		v = (v & 0x0FFFU) | 0xC000U;
		mdl.aes++;
	}
	if (a == BB_LE_LINK0 + 0xEU && w == 2)
		cen_sto_load(v);
	cp_write(a, w, v);
	if (a == BB_LE_LINK0 + 4U && cen.closed_due)
		cen.a84_in_event++;
	if (a == RF(RF_ADPLL)) {
		adpll_reads = 0;
		if (freeze_on_adpll)
			frozen = 1;
	}
	if (a >= RING_LO && a < RING_HI && w == 2)
		chk_write(a, v);
	if (a == BB_RING_RD && w == 1 && v == 0) {
		chk.on = 1;
		chk.start_us = now_us;
	}
	for (i = 0; i < w; i++)
		mem[a - BB_LO + i] = (uint8_t)(v >> (8U * i));
}

static void sys_clk2(uint32_t v)
{
	int was = bb_ok();

	clk2 = v;
	if (!was && bb_ok()) {		/* reset released: registers cleared, the clock from 0 */
		memset(mem, 0, 0x1000);
		clk_start = now_us;
		half_done = 0;
		cur_h0 = 0;
	}
	if (was && !bb_ok())
		radio_clk_set = 0;
}

static void tick_cost(void)
{
	if (in_isr)
		mdl.isr_acc++;
	now_us++;
	model_sync();
	maybe_irq();
}

uint32_t ctrl_rd(uint32_t a, uint32_t w)
{
	uint32_t v = 0;

	if (a >= BB_LO && a < BB_LO + BB_N) {
		if (!bb_ok())
			mdl.gated++;
		else
			v = bb_read(a, w);
		if (a >= RF(0) && radio_clk_set)
			mdl.rf_after++;
		if (a >= RF(0))
			mdl.rf_reads++;
	} else if (a == R_CLK_GATE2) {
		v = clk2;
	} else if (a == R_ANA_C8) {
		v = c8;
	} else if (a == R_ANA_BUS) {
		v = anabus;
	} else {
		mdl.unknown++;
	}
	record('R', a, w, v);
	tick_cost();
	return v;
}

void ctrl_wr(uint32_t a, uint32_t w, uint32_t v)
{
	if (w < 4)
		v &= (1U << (8U * w)) - 1U;
	if (a >= BB_LO && a < BB_LO + BB_N) {
		if (!bb_ok())
			mdl.gated++;
		else
			bb_write(a, w, v);
		if (a >= RF(0) && radio_clk_set)
			mdl.rf_after++;
	} else if (a == R_CLK_GATE2) {
		sys_clk2(v);
	} else if (a == R_ANA_C8) {
		c8 = v;
	} else if (a == R_ANA_BUS) {
		anabus = v;
	} else {
		mdl.unknown++;
	}
	record('W', a, w, v);
	tick_cost();
}

/* ---- platform fakes ------------------------------------------------------------------------------ */

static struct swt_set timers;

uint64_t uptime_us(void)
{
	now_us++;
	model_sync();
	return now_us;
}

uint32_t uptime_ms(void)
{
	return (uint32_t)(now_us / 1000U);
}

void delay_us(uint32_t us)
{
	advance_to(now_us + us);
}

void delay_ms(uint32_t ms)
{
	advance_to(now_us + (uint64_t)ms * 1000U);
}

void wdt_feed(void)
{
}

void ctrl_dcache(void)
{
	mdl.dcache++;
}

uint32_t crit_enter(void)
{
	return crit_nest++ ? CPSR_I : 0;
}

void crit_exit(uint32_t saved)
{
	(void)saved;
	if (crit_nest)
		crit_nest--;
}

void irq_attach(uint32_t line, void (*fn)(void))
{
	if (line == IRQ_BT)
		irq9 = fn;
	record('I', line, 0, fn != 0);
}

void irq_line_enable(uint32_t line)
{
	if (line == IRQ_BT)
		line9 = 1;
}

void irq_line_disable(uint32_t line)
{
	if (line == IRQ_BT)
		line9 = 0;
}

static enum tick_mode tick_mode = TICK_IRQ;
enum tick_mode tick_get_mode(void)
{
	return tick_mode;
}

int timer_start(uint32_t delay_us, uint32_t period_us, swt_cb cb, void *arg)
{
	return swt_start(&timers, now_us, delay_us, period_us, cb, arg);
}

void timer_stop(int id)
{
	swt_stop(&timers, id);
}

uint32_t stack_irq_used(void)
{
	return 200;
}

uint32_t stack_irq_size(void)
{
	return 876;
}

#if !CTRL_HCI
/* the heap (classic's state, M5.1): blocks counted, a failure on request
 * (test/host_ownhost.c has its own, for BTstack) */
static int heap_fail, heap_live;

void *mem_alloc(uint32_t n)
{
	void *p;

	if (heap_fail)
		return 0;
	p = calloc(1, n);
	heap_live += p != 0;
	return p;
}

void mem_free(void *p)
{
	heap_live -= p != 0;
	free(p);
}
#endif

/* the log: lines kept for the checks, written to the pseudo terminal in pty mode */
static char logbuf[1 << 16];
static uint32_t log_n;
static char reply[1024];

static void put(const char *s)
{
	size_t n = strlen(s);
	int tries = 0;

	while (pty >= 0 && n && tries < 50) {
		struct pollfd p = { .fd = pty, .events = POLLOUT };
		ssize_t w = write(pty, s, n);

		if (w <= 0) {
			tries++;
			poll(&p, 1, 10);
			continue;
		}
		s += w;
		n -= (size_t)w;
	}
}

static void vlog(int stamp, const char *fmt, va_list ap)
{
	char b[600], line[700];

	if (in_isr)
		mdl.isr_logs++;
	vsnprintf(b, sizeof(b), fmt, ap);
	if (stamp)
		snprintf(line, sizeof(line), "[%5lu.%03lu] %s\n", (unsigned long)(now_us / 1000000U),
			 (unsigned long)(now_us / 1000U % 1000U), b);
	else
		snprintf(line, sizeof(line), "%s\n", b);
	if (!stamp)
		snprintf(reply, sizeof(reply), "%s", b);
	if (log_n + strlen(line) + 1 < sizeof(logbuf)) {
		memcpy(logbuf + log_n, line, strlen(line) + 1);
		log_n += (uint32_t)strlen(line);
	}
	if (pty_mode)
		put(line);
	else if (verbose)
		printf("     | %s", line);
}

void log_printf(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(1, fmt, ap);
	va_end(ap);
}

void log_bare(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(0, fmt, ap);
	va_end(ap);
}

void log_flush(void)
{
}

static void log_clear(void)
{
	log_n = 0;
	logbuf[0] = 0;
	reply[0] = 0;
}

/* analog bus: register 0xF only */
static uint32_t ana_f = 0x0319U, ana_fail;
uint32_t ana_set_wait_limit(uint32_t us)
{
	(void)us;
	return 0;
}

uint32_t ana_read(uint32_t reg, uint32_t *val)
{
	*val = reg == 0xFU ? ana_f : 0;
	return !ana_fail;
}

uint32_t ana_write(uint32_t reg, uint32_t data)
{
	if (reg == 0xFU)
		ana_f = data | 0x0100U;
	return !ana_fail;
}

/* BOARD: a file whose bt record (at 0x40) holds trim 0x55 and role 0 */
static struct as_table fake_table;
static struct as_file board_file = { "BOARD", 0, 0, 0, 0x10000U, 0, 0x100U };
static int no_board;

const struct as_table *media_table(void)
{
	return &fake_table;
}

const struct as_file *as_table_find(const struct as_table *t, const char *name)
{
	(void)t;
	return !no_board && !strcmp(name, "BOARD") ? &board_file : 0;
}

#ifndef HOST_CTRL_LIB
uint32_t flash_read(uint32_t addr, void *dst, uint32_t len)
{
	uint8_t *d = dst;
	uint32_t i;

	for (i = 0; i < len; i++) {
		uint32_t o = addr + i - board_file.off;

		d[i] = o == 0x40U + BOARD_BT_TRIM ? 0x55 : 0;
	}
	return 1;
}
#endif

int board_find_section(const uint8_t *dir, const char *name, uint32_t *off)
{
	(void)dir;
	if (strcmp(name, "bt"))
		return -1;
	*off = 0x40;
	return 0;
}

/* BT PEEK's reads: the model without the access cost; a gated or RF read
 * from 0x4F2060 up would hang the unit (counted) */
static uint32_t peek_rf_hi;
uint32_t probe_read32(uint32_t addr, uint32_t *val)
{
	if (addr < BB_LO || addr >= BB_LO + BB_N || !bb_ok()) {
		mdl.gated++;
		return 0;
	}
	if (addr >= RF(0x60))
		peek_rf_hi++;
	*val = bb_read(addr, 4);
	return 1;
}

uint32_t probe_read16(uint32_t addr, uint32_t *val)
{
	if (addr < BB_LO || addr >= BB_LO + BB_N || !bb_ok()) {
		mdl.gated++;
		return 0;
	}
	if (addr >= RF(0x60))
		peek_rf_hi++;
	*val = bb_read(addr, 2);
	return 1;
}

/* ---- helpers of the checks ----------------------------------------------------------------------- */

/* main context: run for a while (timers, the model, IRQs) */
static void run_for(uint64_t us)
{
	uint64_t end = now_us + us;

	while (now_us < end) {
		advance_to(now_us + STEP_US < end ? now_us + STEP_US : end);
		swt_run(&timers, now_us);
	}
}

static void cmd(const char *args)
{
	reply[0] = 0;
	own_cmd(args);
}

#ifndef HOST_OWN_ADC
/* the ADC as the unit shows it idle (OWN ENTROPY, M8.0): the key ladder at
 * 1023 with no key held, VBAT near 706 with its low bits moving, aux 0 on
 * battery */
uint32_t adc_ain_read(uint32_t *raw)
{
	*raw = 1023;
	return 3296;
}

uint32_t adc_vbat_read(uint32_t *raw)
{
	*raw = 705U + (uint32_t)(now_us / 1000U % 3U);
	return 4150;
}

uint32_t adc_aux_read(uint32_t *raw)
{
	*raw = 0;
	return 0;
}
#endif

/* the microphone (OWN ENTROPY MIC, M8.0; drivers/mic.c has its own test,
 * test/host_mic.c): a block ends 32 ms after its start, sample i of block b
 * is b x 1000 - 5000 + i; busy refuses the open, fail_at = b makes block b
 * end in a timeout */
static struct {
	uint32_t open, running, busy, fail_at, blocks, gain, closes;
	uint64_t t0;
	int16_t *buf;
} fmic;

int mic_open(uint32_t gain)
{
	if (gain > 10U)
		return MIC_EARGS;
	if (fmic.open)
		return MIC_EOPEN;
	if (fmic.busy)
		return MIC_EBUSY;
	fmic.open = 1;
	fmic.gain = gain;
	fmic.blocks = 0;
	return 0;
}

int mic_start_block(void *buf)
{
	if (!fmic.open)
		return MIC_ECLOSED;
	if (fmic.running)
		return MIC_EDMA;
	if ((uintptr_t)buf & 3U)
		return MIC_EBUF;
	fmic.buf = buf;
	fmic.running = 1;
	fmic.t0 = now_us;
	return 0;
}

int mic_block_done(void)
{
	uint32_t i;

	if (!fmic.running)
		return MIC_ECLOSED;
	if (now_us - fmic.t0 < 32000U)
		return 0;
	if (fmic.fail_at && fmic.blocks + 1U == fmic.fail_at)
		return MIC_ETIME;
	for (i = 0; i < MIC_BLOCK / 2U; i++)
		fmic.buf[i] = (int16_t)((int32_t)fmic.blocks * 1000 - 5000 + (int32_t)i);
	fmic.blocks++;
	fmic.running = 0;
	return 1;
}

void mic_close(void)
{
	if (fmic.open)
		fmic.closes++;
	fmic.open = fmic.running = 0;
}

const char *mic_strerror(int e)
{
	return e == MIC_ETIME ? "timeout" : e == MIC_EBUSY ? "busy" : "?";
}

static const char *field(const char *line, const char *key)
{
	static char v[128];
	char k[40];
	const char *p;
	size_t n;

	snprintf(k, sizeof(k), " %s=", key);
	p = strstr(line, k);
	if (!p)
		return "";
	p += strlen(k);
	n = strcspn(p, " ");
	if (n >= sizeof(v))
		n = sizeof(v) - 1;
	memcpy(v, p, n);
	v[n] = 0;
	return v;
}

static unsigned long ufield(const char *line, const char *key)
{
	return strtoul(field(line, key), 0, 0);
}

static void status(char *out, size_t n)
{
	cmd("STATUS");
	snprintf(out, n, "%s", reply);
}

static int radio_off(void)
{
	return !(clk2 & CLK2_BB_CLOCK) && !line9 && !irq9;
}

/* ---- the expected writes (ctrl-expected.txt) -------------------------------------------------------- */

struct exp {
	char phase;			/* s a r, scanning c n */
	int ring;			/* -1, or 0 / 1: the ring entry halfword */
	uint32_t lo, hi, w, v;
};
static struct exp exps[1000];
static uint32_t exp_n;

static int load_expected(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[200], ph[16], where[64];
	unsigned w, v;

	if (!f)
		return 0;
	while (fgets(line, sizeof(line), f)) {
		struct exp *e = &exps[exp_n];
		char *dots;

		if (line[0] == '#' || sscanf(line, "%15s %63s %u %x", ph, where, &w, &v) != 4)
			continue;
		if (exp_n == sizeof(exps) / sizeof(exps[0]))
			break;
		e->phase = !strcmp(ph, "start") ? 's' : !strcmp(ph, "adv") ? 'a' :
			   !strcmp(ph, "scan") ? 'c' : !strcmp(ph, "scanring") ? 'n' :
			   !strcmp(ph, "link") ? 'l' : !strcmp(ph, "classic") ? 'k' : 'r';
		e->w = w;
		e->v = v;
		e->ring = -1;
		if (!strncmp(where, "ring", 4)) {
			e->ring = where[4] - '0';
		} else {
			e->lo = (uint32_t)strtoul(where, &dots, 16);
			e->hi = !strncmp(dots, "..", 2) ? (uint32_t)strtoul(dots + 2, 0, 16) : e->lo;
		}
		exp_n++;
	}
	fclose(f);
	return exp_n > 100;
}

static int expected(char ph, uint32_t a, uint32_t w, uint32_t v)
{
	uint32_t i;

	for (i = 0; i < exp_n; i++) {
		const struct exp *e = &exps[i];

		if (e->phase != ph || e->w != w || e->v != v)
			continue;
		if (e->ring >= 0) {
			if (a >= RING_LO && a < RING_HI && (int)((a - RING_LO) / 2U % 2U) == e->ring)
				return 1;
		} else if (a >= e->lo && a <= e->hi && (a - e->lo) % w == 0) {
			return 1;
		}
	}
	return 0;
}

/* every BB, shared RAM and RF write of the recording in phases s, a, r against the list;
 * exceptions checked apart: RamBase, AdvA, the advertising data, the type value */
static void check_expected(uint32_t type)
{
	const uint8_t *adva = ctrl_adv_addr();
	uint32_t i, bad = 0, n = 0, own_ok = 1;
	char ph;

	for (i = 0; i < rec_n; i++) {
		const struct acc *r = &rec[i];

		if (r->rw != 'W' || r->a < BB_LO || r->a >= BB_LO + BB_N)
			continue;
		ph = r->phase == 'r' ? 'r' : r->phase;
		if (ph != 's' && ph != 'a' && ph != 'r')
			continue;
		n++;
		if (r->a == BB_RAMBASE)
			continue;
		if (r->a >= EB_ADVA && r->a < EB_ADVA + 6U && ph == 'a') {
			uint32_t k, o = r->a - EB_ADVA;

			for (k = 0; k < r->w; k++)
				own_ok &= ((r->v >> (8U * k)) & 0xFFU) == adva[o + k];
			continue;
		}
		if (r->a >= EB_ADV_DATA && r->a < EB_ADV_DATA + 32U && ph == 'a') {
			uint32_t k, o = r->a - EB_ADV_DATA;

			for (k = 0; k < r->w; k++)
				own_ok &= o + k < CTRL_ADV_DATA_LEN &&
					  ((r->v >> (8U * k)) & 0xFFU) == ctrl_adv_data[o + k];
			continue;
		}
		if (r->a == BB_LE_TYPE && ph == 'a') {
			own_ok &= r->v == type;
			continue;
		}
		if (!expected(ph, r->a, r->w, r->v)) {
			if (bad++ < 8)
				printf("     write %c %#08x/%u = %#x is not in the trace for that phase\n",
				       ph, r->a, r->w, r->v);
		}
	}
	check(!bad && n > 1000, "%u writes of ours each found in BBLib2's trace for the same phase "
	      "(%u not found)", n, bad);
	check(own_ok, "AdvA, advertising data and type value (not in the trace) are ours: the "
	      "logged address, Flags + \"TimeBox-Own\", type %u", type);
}

/* the minimum recipe's writes in order (a subsequence of the recording) */
struct want {
	uint32_t a, w, v;
	const char *step;
};
static struct want wants[400];
static uint32_t want_n;

static void want(uint32_t a, uint32_t w, uint32_t v, const char *step)
{
	wants[want_n++] = (struct want){ a, w, v, step };
}

static void build_wants(uint32_t trim)
{
	static const uint32_t rf[18][2] = {
		{ 0x3C, 0 }, { 0x0C, 0xA83F }, { 0x0E, 0xFF1A }, { 0x22, 0x03FE }, { 0x28, 0x8586 },
		{ 0x60, 0x0011 }, { 0x24, 0x008B }, { 0x26, 0x6346 }, { 0x2C, 0xE950 },
		{ 0x34, 0x047A }, { 0x0A, 0x1010 }, { 0x18, 0x0331 }, { 0x10, 0x4E37 },
		{ 0x1C, 0x0060 }, { 0x1A, 0x0F01 }, { 0x1E, 0x0A76 }, { 0x16, 0x4522 },
		{ 0x14, 0xF0C2 },
	};
	static const uint32_t ramp[13] = {
		0x002F, 0x0088, 0x00D7, 0x0117, 0x0147, 0x0167, 0x017C, 0x0188, 0x018E, 0x0191,
		0x0192, 0x0193, 0x0193,
	};
	uint32_t shape[64], i, k = 0, a;

	want_n = 0;
	want(R_CLK_GATE2, 4, CLK2_BB_CLOCK, "M2 clock on");
	want(R_CLK_GATE2, 4, CLK2_BB_CLOCK | CLK2_BB_RESET1 | CLK2_BB_RESET2, "M2 reset released");
	want(EB_FIRST + 0xBFCU, 4, 0, "M3 first word");
	want(EB_FIRST, 4, 0, "M3 last word");
	want(0x004F0D02U, 2, 0x0780, "M4");
	want(0x004F0000U, 2, 0x0100, "M4");
	want(0x004F0290U, 2, 0x01A0, "M4");
	want(0x004F044CU, 2, 0x0220, "M4");
	want(0x004F08D0U, 2, 0x0280, "M4");
	want(0x004F08D4U, 2, 0x0300, "M4");
	want(0x004F08D6U, 2, 0x0308, "M4");
	want(0x004F08CEU, 2, 0x0368, "M4");
	want(0x004F0D00U, 2, 0x03B8, "M4");
	want(0x004F0D00U, 2, 0x13B8, "M4");
	want(0x004F0D00U, 2, 0x33B8, "M4");
	want(0x004F0A30U, 2, 0x0000, "M4");
	want(0x004F0A34U, 2, 0x0714, "M4");
	want(0x004F0A32U, 2, 0x0720, "M4");
	want(0x004F0A44U, 2, 0x0078, "M5");
	want(0x004F0A22U, 2, 0x0200, "M5");
	want(0x004F0A20U, 2, 0x0280, "M5");
	for (a = 0x004F0A86U; a <= 0x004F0AB6U; a += 0x10)
		want(a, 2, 8, "M5");
	for (a = BB_EN_LAST + 2U; a > BB_EN_FIRST; a -= 2)
		want(a - 2, 2, 0, "M7");
	want(BB_RING_LOCK, 1, 1, "M8");
	for (i = 0; i < CTRL_RING_N; i++)
		want(RING_LO + 4U * i, 2, 0x6001, "M8");
	want(BB_RING_SIZE, 1, 0x28, "M8");
	want(BB_RING_WR, 1, 0, "M8");
	want(BB_RING_LOCK, 1, 0, "M8");
	want(IRQ_BT, 0, 1, "M9 handler");
	want(BB_EN_SEQ, 2, 0, "M10");
	want(BB_SLEEP, 2, 0, "M10");
	for (i = 0; i < 8; i++)
		want(BB_CMD, 2, 0x7000U + 0x100U * i, "M11");
	want(0x004F08C6U, 2, 0x0011, "M12");
	want(0x004F08C8U, 2, 0x002B, "M12");
	want(0x004F08F2U, 2, 0x1004, "M12");
	want(0x004F08F4U, 2, 0x0008, "M12");
	want(0x004F0906U, 2, 0x0001, "M12");
	want(0x004F090CU, 2, 0x0000, "M12");
	want(0x004F0916U, 2, 0x1200, "M12");
	want(0x004F0918U, 2, 0x1200, "M12");
	want(0x004F08F6U, 2, 0x0000, "M12");
	want(0x004F0800U, 2, 0x0000, "M12");
	want(0x004F080EU, 2, 0x0000, "M12");
	want(0x004F0802U, 2, 0x0000, "M12");
	want(0x004F0804U, 2, 0x000A, "M12");
	want(0x004F08C0U, 2, 0x0000, "M12");
	for (i = 0; i < 18; i++)
		want(RF(rf[i][0]), 2, i ? rf[i][1] : trim, "M14 RF list");
	want(RF(RF_ADPLL), 2, 0x3604, "M14 ADPLL start");
	want(RF(0x64), 2, 0x1A5D, "M16");
	want(RF(0x0C), 2, 0xA947, "M16");
	want(RF(RF_SHAPE_WIN), 2, 0x2000, "M17 window");
	for (i = 0; i < 13; i++)
		shape[k++] = 0x0193;
	for (i = 0; i < 3; i++)
		shape[k++] = 0;
	for (i = 0; i < 13; i++)
		shape[k++] = ramp[i];
	for (i = 0; i < 3; i++)
		shape[k++] = 0;
	shape[k++] = 0x0042;
	shape[k++] = 0x00BF;
	for (i = 0; i < 9; i++)
		shape[k++] = 0x0193;
	shape[k++] = 0x00BF;
	shape[k++] = 0x0042;
	for (i = 0; i < 3; i++)
		shape[k++] = 0;
	for (i = 0; i < 13; i++)
		shape[k++] = ramp[12 - i];
	for (i = 0; i < 3; i++)
		shape[k++] = 0;
	for (i = 0; i < 64; i++)
		want(RF(RF_SHAPE + 2U * i), 2, shape[i], "M17 shaping table");
	want(RF(RF_SHAPE_WIN), 2, 0, "M17 window closed");
	want(0x004F08BEU, 2, 0x200F, "M19");
	want(0x004F08C2U, 2, 0x0300, "M19");
	want(0x004F0C34U, 2, 0x262B, "M19");
	want(0x004F0C0CU, 1, 0x39, "M19");
	want(0x004F08DEU, 2, 0xCB64, "M19");
	want(0x004F0C12U, 2, 0x079E, "M19");
	want(0x004F0C16U, 2, 0x0000, "M19");
	want(0x004F08BCU, 2, 0x1A02, "M19");
	want(0x004F08BEU, 2, 0x200F, "M19");
	want(0x004F08BEU, 2, 0xA00F, "M19 radio clock");
	want(0x004F0C1AU, 2, 0x002B, "M19");
	want(0x004F0C2AU, 2, 0x0000, "M19");
	want(0x004F0C1CU, 2, 0x2090, "M19");
	want(BB_LINK_MASK, 2, 0, "M20");
	want(BB_LINK_MASK2, 2, 0, "M20");
	want(EB_ACCESS_ADDR + 0U, 1, 0xD6, "M21");
	want(EB_ACCESS_ADDR + 1U, 1, 0xBE, "M21");
	want(EB_ACCESS_ADDR + 2U, 1, 0x89, "M21");
	want(EB_ACCESS_ADDR + 3U, 1, 0x8E, "M21");
	want(EB_ACCESS_ADDR + 4U, 1, 0x29, "M21");
	want(EB_ACCESS_ADDR + 5U, 1, 0x41, "M21");
	want(EB_ACCESS_ADDR + 6U, 1, 0x76, "M21");
	want(EB_ACCESS_ADDR + 7U, 1, 0x71, "M21");
	want(BB_TXPOWER, 2, 0x0037, "M22");
	for (i = 0; i < 8; i++) {
		want(EB_SLOT_CNT + 0xCU * i, 2, 0, "M23");
		want(EB_SLOT_CNT + 0xCU * i + 2U, 2, 0x3E81, "M23");
	}
	want(BB_LE_ACCEPT_N, 2, 0, "M23");
}

static void build_wants_adv(uint32_t type)
{
	uint32_t a;

	want_n = 0;
	for (a = EB_CRYPTO + 0x28U; a < EB_CRYPTO + 0x50U; a += 4)
		want(a, 4, 0, "D1");
	want(0x004F0208U, 2, 1, "D2");
	want(0x004F020AU, 2, 1, "D2");
	want(0x004F11B6U, 2, 0, "D2");
	want(0x004F11BEU, 2, 0, "D2");
	want(0x004F0404U, 2, 1, "D3");
	want(0x004F0406U, 2, 1, "D3");
	want(0x004F1230U, 2, 0, "D3");
	want(0x004F1232U, 2, 0, "D3");
	want(BB_LINK_MASK, 2, 0x0002, "D4");
	want(BB_CMD, 2, 0x7100, "D5");
	want(BB_LE_SELECT, 2, 0x0040, "D6");
	want(BB_LE_DONE, 1, 0, "D6");
	want(EB_ADV_DATA, 4, 0x0C060102U, "D7");
	want(EB_ADV_DATA + 4U, 4, 0x6D695409U, "D7");
	want(EB_ADV_DATA + 8U, 4, 0x786F4265U, "D7");
	want(EB_ADV_DATA + 12U, 4, 0x6E774F2DU, "D7");
	want(BB_LE_TYPE, 1, type, "D8 type");
	want(BB_LE_HDR0, 1, 0x56, "D8 header");
	want(BB_LE_SCANLEN, 1, 0x06, "D8");
	want(BB_LE_TYPE, 1, type, "D8 type again");
	want(BB_LE_ADDRTYPE, 2, 0, "D9");
	want(0x004F0A84U, 2, 0x0096, "D10");
	want(BB_EN_LE, 2, 0x0100, "D11");
	want(0x004F0A82U, 2, 0x0037, "D12");
	want(BB_EN_TIMER, 2, 0x0004, "D13 timer 2 on");
	want(EB_TIMER2, 2, 0x0002, "D13 compare");
}

/* index of each want in the recording (writes, or 'I' for the handler), in order; 0 if one is
 * missing; 0x400010 wants are bits that must be set */
static int find_wants(uint32_t *at, uint32_t from)
{
	uint32_t i = from, k;

	for (k = 0; k < want_n; k++) {
		const struct want *x = &wants[k];

		for (; i < rec_n; i++) {
			const struct acc *r = &rec[i];

			if (x->w == 0 ? (r->rw == 'I' && r->a == x->a && r->v == x->v) :
			    (r->rw == 'W' && r->a == x->a && r->w == x->w &&
			     (x->a == R_CLK_GATE2 ? (r->v & x->v) == x->v : r->v == x->v)))
				break;
		}
		if (i == rec_n) {
			printf("     missing in order: %s (%#x/%u = %#x)\n", x->step, x->a, x->w, x->v);
			return 0;
		}
		at[k] = i++;
	}
	return 1;
}

static uint32_t rec_find(uint32_t from, char rw, uint32_t a)
{
	for (; from < rec_n; from++)
		if (rec[from].rw == rw && rec[from].a == a)
			return from;
	return rec_n;
}

static uint32_t rec_last(uint32_t to, char rw, uint32_t a)
{
	while (to-- > 0)
		if (rec[to].rw == rw && rec[to].a == a)
			return to;
	return rec_n;
}

/* ---- the checks ------------------------------------------------------------------------------------- */

static void session_reset(void)
{
	own_stop("test");
	model_reset();
	chk_reset(0);
	rec_n = 0;
	log_clear();
	adpll_busy_reads = 0;
	no_board = 0;
	ana_fail = 0;
	tick_mode = TICK_IRQ;
}

static void t_bringup_and_adv(void)
{
	static uint32_t at[400];
	char st[1024];
	uint32_t i, j, k, ok, ticks_w, prev;

	printf("== bring up (M1..M23) against the recipe and BBLib2's trace\n");
	session_reset();
	recording = 1;
	phase = 's';
	cmd("START");
	check(!strncmp(reply, "@@OWN start rc=1 ", 17), "START: %s", reply);
	check(!strcmp(field(reply, "trim"), "7655") && !strcmp(field(reply, "adpll"), "3600") &&
	      ufield(reply, "tries") == 1 &&
	      !strcmp(field(reply, "tab"), "03e7,03f2,03ea,03cc,03d5,03cd,03e1,03bd,03ba,03d3,03c3") &&
	      !strcmp(field(reply, "anaf"), "0319->2100"),
	      "START reply: trim 7655, ADPLL clear at the first poll, the 11 table values, reg 0xF");
	check(strstr(logbuf, "own: M1 BOARD trim 0x55, role 0") && strstr(logbuf, "own: M2..M9 ") &&
	      strstr(logbuf, "own: M10..M13 ") && strstr(logbuf, "own: M14..M15 RF list, ADPLL bit 2 "
	      "clear at the first poll (RF 0x66 3600), locked after 1 poll(s)") &&
	      strstr(logbuf, "own: ADPLL table 03e7 03f2 03ea 03cc 03d5 03cd 03e1 03bd 03ba 03d3 03c3") &&
	      strstr(logbuf, "own: M16..M23 ") && strstr(logbuf, "own: AdvA "),
	      "one log line per phase, the ADPLL bit and the 11 table values, the address");
	{
		const uint8_t *a = ctrl_adv_addr();
		static const uint8_t bd[6] = { 0x77, 0xF3, 0x0A, 0x00, 0x00, 0x02 };
		static const uint8_t le[6] = { 0x9C, 0xC9, 0x0C, 0x00, 0x00, 0xC2 };

		check((a[5] & 0xC0) == 0xC0 && memcmp(a, bd, 6) && memcmp(a, le, 6),
		      "AdvA %s: random static (top bits 11), not the unit's addresses",
		      field(reply, "addr"));
	}
	build_wants(0x7655);
	ok = find_wants(at, 0);
	check(ok, "the %u writes of M2..M23 (and the handler) in the recipe's order", want_n);
	check(!mdl.gated && !mdl.unknown && !mdl.status_writes,
	      "no access with the clock gated (%u), no unknown address (%u), no status write (%u)",
	      mdl.gated, mdl.unknown, mdl.status_writes);
	if (ok) {
		/* the first baseband access comes after the reset release */
		for (i = 0; i < rec_n && (rec[i].a < BB_LO || rec[i].a >= BB_LO + BB_N); i++)
			;
		j = rec_last(i, 'W', R_CLK_GATE2);
		check(j < rec_n && (rec[j].v & 0x03000300U) == 0x03000300U,
		      "first baseband access after clock on and reset released (0x400010 %08x)",
		      j < rec_n ? rec[j].v : 0);
		/* the handler goes in after the enables are zero */
		k = rec_find(0, 'I', IRQ_BT);
		check(k < rec_n && k > rec_last(k, 'W', BB_EN_FIRST), "M9 handler after M7");
		/* W2: command writes two ticks apart at least */
		prev = 0;
		ok = 1;
		for (i = 0, j = 0; i < rec_n; i++)
			if (rec[i].rw == 'W' && rec[i].a == BB_CMD) {
				ok &= !j || rec[i].tick >= prev + 2U;
				prev = rec[i].tick;
				j++;
			}
		check(ok && j == 8, "%u command writes, each at least two ticks after the last", j);
		/* the waits: M13 6, M15 100, M16 100, M18 8 ticks */
		i = rec_last(rec_n, 'W', 0x004F08C0U);
		j = rec_find(0, 'W', RF(RF_TRIM));
		check(i < j && rec[j].tick - rec[i].tick >= 6U, "M13: %u ticks before the RF list",
		      rec[j].tick - rec[i].tick);
		i = rec_find(0, 'W', RF(RF_ADPLL));
		j = rec_find(i, 'R', RF(RF_ADPLL));
		check(j < rec_n && rec[j].tick - rec[i].tick >= 100U, "M15: %u ticks before the poll",
		      rec[j].tick - rec[i].tick);
		k = rec_find(j, 'W', RF(0x64));
		check(k < rec_n && rec[k].tick - rec[j].tick >= 100U, "M16: %u ticks after the poll",
		      rec[k].tick - rec[j].tick);
		i = rec_last(rec_n, 'W', RF(RF_SHAPE_WIN));
		j = rec_find(i, 'W', 0x004F08BEU);
		check(j < rec_n && rec[j].tick - rec[i].tick >= 8U, "M18: %u ticks before M19",
		      rec[j].tick - rec[i].tick);
		ticks_w = rec[rec_n - 1].tick;
		check(ticks_w > 0, "bring up took %u ticks (%lu ms of virtual time)", ticks_w,
		      ufield(reply, "ms"));
	}

	printf("== advertising setup (M24, D13) and the ring\n");
	phase = 'a';
	k = rec_n;
	cmd("ADV 200");
	check(!strncmp(reply, "@@OWN adv rc=1 interval=200 ticks=160 type=3 addr=", 50), "ADV 200: %s",
	      reply);
	build_wants_adv(3);
	ok = find_wants(at, k);
	check(ok, "the %u writes of D1..D13 in the recipe's order", want_n);
	phase = 'r';
	run_for(2000000U);
	check_expected(3);
	check(!mdl.rf_after && !mdl.gated, "no RF register access after M19 (%u), none gated (%u)",
	      mdl.rf_after, mdl.gated);
	check(chk.on && chk.events >= 9 && !chk.bad_kind && !chk.bad_ch && !chk.bad_seq &&
	      !chk.stale && !chk.bad_pad && !chk.bad_h1,
	      "2 s: %u events (lead + 37, 38, 39), no other kind or channel, padding as E4, no stale "
	      "entry", chk.events);
	status(st, sizeof(st));
	check(ufield(st, "on") == 1 && ufield(st, "adv") == 1 && ufield(st, "late") == 0 &&
	      ufield(st, "timer") == 1 && ufield(st, "ring") >= 395 && ufield(st, "ring") <= 405 &&
	      !strcmp(field(st, "lead"), "4") && ufield(st, "seq") == 0 && ufield(st, "none") == 0,
	      "STATUS after 2 s: %s", st);

	printf("== stop\n");
	phase = 'p';
	k = rec_n;
	cmd("STOP");
	check(!strncmp(reply, "@@OWN stop ms=", 14), "STOP: %s", reply);
	for (i = k, j = 0, ok = 1; i < rec_n && j < 30; i++)
		if (rec[i].rw == 'W' && rec[i].a >= BB_EN_FIRST && rec[i].a <= BB_EN_LAST) {
			ok &= rec[i].a == BB_EN_LAST - 2U * j && rec[i].v == 0;
			j++;
		}
	check(ok && j == 30, "stop: the 30 enables zero, descending");
	i = rec_find(k, 'I', IRQ_BT);
	j = rec_last(rec_n, 'W', BB_EN_FIRST);
	check(i < rec_n && i > j && rec[i].v == 0, "stop: handler removed after the enables");
	for (k = i, j = 0, ok = 1; k < rec_n; k++)
		if (rec[k].rw == 'W' && rec[k].a == R_CLK_GATE2) {
			static const uint32_t seq[4] = { 0x02000300U, 0x01000300U, 0x03000300U, 0x03000000U };

			ok &= j < 4 && (rec[k].v & 0x03000300U) == seq[j];
			j++;
		}
	check(ok && j == 4, "stop: reset pulse (bit 24 low, 24 high 25 low, 25 high), then clock gate "
	      "off");
	check(radio_off() && !own_radio_on(), "radio fully off, line 9 masked");
	k = rec_n;
	run_for(500000U);
	check(rec_n == k && !mdl.gated, "no register access after the stop");
	status(st, sizeof(st));
	check(ufield(st, "on") == 0 && !strcmp(field(st, "stop"), "cmd") && !strcmp(field(st, "clk"), "-"),
	      "STATUS after STOP: on=0 stop=cmd clk=-");
	recording = 0;
}

static void t_failures(void)
{
	char st[1024];
	uint64_t t0;

	printf("== a stopped clock, an ADPLL that never locks, missing BOARD, IRQs not ours\n");
	session_reset();
	frozen = 1;
	t0 = now_us;
	cmd("START");
	check(!strncmp(reply, "@@OWN start rc=0 ", 17) && !strcmp(field(reply, "step"), "clock") &&
	      now_us - t0 < 1000000U && radio_off(),
	      "clock stopped from the start: %s, %lu ms, radio off", reply,
	      (unsigned long)((now_us - t0) / 1000U));
	session_reset();
	freeze_on_adpll = 1;
	t0 = now_us;
	cmd("START");
	check(!strcmp(field(reply, "step"), "clock") && radio_off() && now_us - t0 < 1000000U,
	      "clock stops in the ADPLL wait: %s, radio off", reply);
	session_reset();
	adpll_busy_reads = 1;
	cmd("START");
	check(!strncmp(reply, "@@OWN start rc=1 ", 17) && ufield(reply, "tries") == 2 &&
	      !strcmp(field(reply, "adpll"), "3604"), "ADPLL locked at the second poll: %s", reply);
	cmd("STOP");
	session_reset();
	adpll_busy_reads = 1000;
	t0 = now_us;
	cmd("START");
	check(!strcmp(field(reply, "step"), "adpll") && radio_off() &&
	      strstr(logbuf, "NO LOCK after 10 poll(s)") && now_us - t0 > 1250000U &&
	      now_us - t0 < 1700000U, "no lock in 10 polls: %s after %lu ms, radio off", reply,
	      (unsigned long)((now_us - t0) / 1000U));
	status(st, sizeof(st));
	check(!strcmp(field(st, "stop"), "error") && ufield(st, "on") == 0, "STATUS: stop=error");
	session_reset();
	no_board = 1;
	cmd("START");
	check(!strcmp(field(reply, "step"), "board") && !(clk2 & CLK2_BB_CLOCK) && !mdl.gated,
	      "no BOARD: %s, baseband never touched", reply);
	session_reset();
	ana_fail = 1;
	cmd("START");
	check(!strcmp(field(reply, "step"), "ana") && !(clk2 & CLK2_BB_CLOCK) && !mdl.gated,
	      "analog bus timeout: %s, baseband never touched", reply);
	session_reset();
	tick_mode = TICK_POLLED;
	cmd("START");
	check(!strcmp(field(reply, "step"), "irq") && !(clk2 & CLK2_BB_CLOCK),
	      "IRQs not ours: %s", reply);
	session_reset();
}

static void t_refusals(void)
{
	static const char *const bad[] = {
		"ADV", "ADV 99", "ADV 10001", "ADV 200 4", "ADV abc", "ADV 200 3 3", "ADV 200x",
		"ADV  ", "START now", "STOP 1", "STATUS x", "FOO", "",
	};
	uint32_t i, ok = 1;

	printf("== command refusals\n");
	session_reset();
	cmd("ADV 200");
	check(!strcmp(reply, "@@ERR own off"), "ADV before START: %s", reply);
	cmd("STOP");
	check(!strcmp(reply, "@@ERR own off"), "STOP while off: %s", reply);
	for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		cmd(bad[i]);
		if (strcmp(reply, "@@ERR args OWN")) {
			printf("     \"%s\" -> %s\n", bad[i], reply);
			ok = 0;
		}
	}
	check(ok, "%u malformed lines answered @@ERR args OWN", (unsigned)i);
	cmd("START");
	cmd("START");
	check(!strcmp(reply, "@@ERR own on"), "START twice: %s", reply);
	cmd("ADV 10000 2");
	check(!strncmp(reply, "@@OWN adv rc=1 interval=10000 ticks=8000 type=2", 47) &&
	      mem[BB_LE_TYPE - BB_LO] == 2, "ADV 10000 2: %s; 0x4F0A01 = 2", reply);
	cmd("ADV 100");
	check(!strcmp(reply, "@@ERR own adv"), "ADV while advertising: %s", reply);
	cmd("STOP");
	cmd("START");
	cmd("ADV 100");
	check(!strncmp(reply, "@@OWN adv rc=1 interval=100 ticks=80 type=3", 43), "ADV 100: %s", reply);
	session_reset();
}

static void t_isr_cases(void)
{
	char st[1024];

	printf("== the handler: sequencer end, LE statuses, a storm, an outside stop\n");
	session_reset();
	cmd("START");
	cmd("ADV 100");
	run_for(500000U);
	s16(BB_ST_SEQ, 1);
	force_any = 1;
	run_for(300000U);
	status(st, sizeof(st));
	check(strstr(logbuf, "own: radio off (sequencer end status 0x0001)") && radio_off() &&
	      ufield(st, "seq") == 1 && !strcmp(field(st, "stop"), "seq") &&
	      !strcmp(field(st, "st178"), "0001"), "0x4F0178 bit 0: logged, radio off; %s", st);

	session_reset();
	cmd("START");
	cmd("ADV 100");
	run_for(500000U);
	s16(BB_ST_LE, 0x0100);		/* its enable (D11) is set */
	run_for(10000U);
	check(m16(BB_ST_LE) == 0, "0x4F0164 written back (cleared by the write)");
	force_any = 1;
	s16(BB_ST_LEC + 2U, 0x0004);
	run_for(10000U);
	force_any = 0;
	status(st, sizeof(st));
	check(m16(BB_ST_LEC + 2U) == 0 && ufield(st, "le") == 1 && ufield(st, "lec") == 1 &&
	      !strcmp(field(st, "st164"), "0100") && !strcmp(field(st, "st154"), "0004") &&
	      ufield(st, "on") == 1, "0x4F0156 written back; counted, radio still on: %s", st);
	run_for(500000U);
	status(st, sizeof(st));
	check(ufield(st, "late") == 0 && ufield(st, "on") == 1, "advertising goes on (late=%lu)",
	      ufield(st, "late"));

	session_reset();
	cmd("START");
	cmd("ADV 100");
	run_for(300000U);
	force_storm = 1;
	run_for(300000U);
	force_storm = 0;
	status(st, sizeof(st));
	check(strstr(logbuf, "interrupt storm") && radio_off() && !strcmp(field(st, "stop"), "storm"),
	      "a source that never clears: stopped as a storm (none=%lu)", ufield(st, "none"));

	/* back to back: no refills in between to reset the run (radio up, not
	 * advertising), so the handler masks line 9 itself before any poll */
	session_reset();
	cmd("START");
	run_for(10000U);
	log_clear();
	force_storm = 1;
	run_for(200000U);
	force_storm = 0;
	status(st, sizeof(st));
	check(strstr(logbuf, "in a row, no known status") && radio_off() &&
	      !strcmp(field(st, "stop"), "storm") && ufield(st, "none") <= CTRL_NONE_MAX + 1U,
	      "back to back runs with no known status: the handler masked line 9 after %u (none=%lu)",
	      CTRL_NONE_MAX, ufield(st, "none"));
	check(strstr(logbuf, "own: storm statuses (address=status/enable):") != 0,
	      "the storm's statuses logged");

	/* plan 20 M8.2 S3: a real source we never serve (data slot 2, its enable
	 * set) runs the handler back to back; the stop names it */
	session_reset();
	cmd("START");
	run_for(10000U);
	log_clear();
	s16(BB_EN_FIRST + 4U, 0x0040);
	s16(BB_ST_SLOT + 4U, 0x0040);
	run_for(200000U);
	status(st, sizeof(st));
	check(radio_off() && !strcmp(field(st, "stop"), "storm") &&
	      strstr(logbuf, "own: storm statuses (address=status/enable):") &&
	      strstr(logbuf, " 4f0144=0040/0040"),
	      "data slot 2 pending with its enable: stopped as a storm, its status and enable logged");
	s16(BB_ST_SLOT + 4U, 0);
	s16(BB_EN_FIRST + 4U, 0);

	session_reset();
	cmd("START");
	cmd("ADV 100");
	run_for(300000U);
	own_stop("update mode");
	status(st, sizeof(st));
	check(radio_off() && strstr(logbuf, "own: radio off (update mode)") &&
	      !strcmp(field(st, "stop"), "ext"), "own_stop (update mode, power off): radio off, logged");
	session_reset();
}

static void t_peek(void)
{
	uint32_t n;

	printf("== BT PEEK in the own build\n");
	session_reset();
	reply[0] = 0;
	check(bt_peek_cmd("PEEK 4F1100 16") && !strcmp(reply, "@@ERR bt off"),
	      "PEEK with the radio off: %s", reply);
	check(!bt_peek_cmd("INIT"), "other BT words are not PEEK's");
	cmd("START");
	cmd("ADV 100");
	run_for(100000U);
	log_clear();
	bt_peek_cmd("PEEK 4F1100 16");
	check(strstr(logbuf, "@@BTPEEK 4f1100 ") && strstr(logbuf, "@@BTPEEKEND addr=4f1100 n=16 w=2") &&
	      !mdl.gated, "PEEK of the ring while advertising");
	n = peek_rf_hi;
	log_clear();
	bt_peek_cmd("PEEK 4F2050 32");
	check(peek_rf_hi == n && strstr(logbuf, "skips=8"), "PEEK skips the RF registers from 0x4F2060");
	session_reset();
}

static void t_hour(void)
{
	static const struct {
		uint32_t ms, type, jitter;
	} ses[4] = { { 100, 3, 1500 }, { 200, 2, 700 }, { 1000, 3, 1500 }, { 10000, 3, 300 } };
	char st[1024], line[32];
	uint32_t s, ok_all = 1, irq, ring;
	uint64_t t_adv;

	printf("== an hour: four sessions of 15 minutes, each ending by the automatic stop\n");
	for (s = 0; s < 4; s++) {
		session_reset();
		irq_jitter_us = ses[s].jitter;
		cmd("START");
		snprintf(line, sizeof(line), "ADV %u %u", ses[s].ms, ses[s].type);
		chk_reset((ses[s].ms * 4U + 2U) / 5U);
		cmd(line);
		t_adv = now_us;
		run_for(15ULL * 60U * 1000000U - 500000U);
		status(st, sizeof(st));
		irq = (uint32_t)ufield(st, "irq");
		ring = (uint32_t)ufield(st, "ring");
		check(ufield(st, "on") == 1 && ufield(st, "late") == 0 && ufield(st, "left") <= 1 &&
		      ring > 179000U && ring < 181000U && irq - ring == ufield(st, "timer") &&
		      ufield(st, "none") == 0, "%s: 14.99 min: %lu refills (%lu per s), late %lu, "
		      "irqmax %lu us, irq %lu, timer %lu, none %lu", line, ufield(st, "refills"),
		      ufield(st, "refills") / 899U, ufield(st, "late"), ufield(st, "irqmax"),
		      ufield(st, "irq"), ufield(st, "timer"), ufield(st, "none"));
		run_for(700000U);
		status(st, sizeof(st));
		check(radio_off() && !strcmp(field(st, "stop"), "auto") &&
		      strstr(logbuf, "15 minutes of advertising"),
		      "%s: stopped by itself at 15 minutes (after %lu ms)", line,
		      (unsigned long)((now_us - t_adv) / 1000U));
		check(!chk.bad_kind && !chk.bad_ch && !chk.bad_seq && !chk.stale && !chk.bad_pad &&
		      !chk.bad_h1 && !chk.spacing_bad && chk.events + 2U >= ufield(st, "events") &&
		      chk.events >= 900000U / ses[s].ms * 9U / 10U && chk.h1_writes >= 4U * chk.events &&
		      chk.h1_writes <= 4U * (chk.events + 2U),
		      "%s: %u events on 37, 38, 39 only, as lead + 3; spacing interval + %u..%u ticks "
		      "(allowed 0..8); %u entries run, none stale; padding as E4", line, chk.events,
		      chk.dmin, chk.dmax, chk.runs);
		if (ses[s].ms <= 200)
			check(chk.dmin == 0 && chk.dmax == CTRL_DELAY_MAX,
			      "%s: the random delay takes every value 0..8", line);
		ok_all &= !mdl.isr_logs && mdl.isr_acc_max <= 40U && !mdl.gated && !mdl.rf_after;
	}
	check(ok_all, "the handler: never logs, at most %u register accesses per run (limit 40); no "
	      "gated or RF access", mdl.isr_acc_max);
}

static void t_blackout(void)
{
	char st[1024];
	uint32_t r0;

	printf("== a 60 ms IRQ blackout (a long critical section)\n");
	session_reset();
	cmd("START");
	cmd("ADV 100");
	run_for(2000000U);
	irq_hold_until = now_us + 60000U;
	run_for(1000000U);
	status(st, sizeof(st));
	r0 = (uint32_t)ufield(st, "ring");
	run_for(2000000U);
	status(st, sizeof(st));
	check(ufield(st, "on") == 1 && ufield(st, "late") >= 1 && ufield(st, "ring") - r0 >= 395 &&
	      ufield(st, "ring") - r0 <= 405 && !chk.bad_kind && !chk.bad_ch,
	      "the ring recovers: late %lu, %lu refills in the 2 s after, only 37..39",
	      ufield(st, "late"), ufield(st, "ring") - r0);
	cmd("STOP");
	session_reset();
}

/* ---- scanning (M3) ---------------------------------------------------------------------------- */

static uint32_t hex_bytes(const char *h, uint8_t *b, uint32_t max)
{
	uint32_t n = 0;
	unsigned v;

	while (h[0] && h[1] && n < max && sscanf(h, "%2x", &v) == 1) {
		b[n++] = (uint8_t)v;
		h += 2;
	}
	return n;
}

/* an advertiser: header byte, address as text (most significant byte first),
 * RSSI, data as hex, length byte (-1: 6 + data), period and first time due
 * from now; its index */
static uint32_t air_add(uint32_t hdr, const char *addr, int rssi, const char *hex, int len,
			uint32_t period_us, uint32_t first_us)
{
	struct air_src *a;
	unsigned b[6];
	uint32_t k, i, n;

	for (k = 0; k < AIR_N && air[k].on; k++)
		;
	if (k == AIR_N)
		return 0;
	a = &air[k];
	memset(a, 0, sizeof(*a));
	sscanf(addr, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]);
	for (i = 0; i < 6; i++)
		a->addr[5 - i] = (uint8_t)b[i];
	n = hex_bytes(hex, a->data, 32);
	a->hdr = (uint8_t)hdr;
	a->len = (uint8_t)(len >= 0 ? (uint32_t)len : 6U + n);
	a->rssi = (int8_t)rssi;
	a->period = period_us;
	a->next = now_us + first_us;
	a->on = 1;
	return k;
}

static void air_text(uint32_t k, char *addr, char *data)
{
	const struct air_src *a = &air[k];
	uint32_t i, n = a->len - 6U;

	snprintf(addr, 18, "%02x:%02x:%02x:%02x:%02x:%02x", a->addr[5], a->addr[4], a->addr[3],
		 a->addr[2], a->addr[1], a->addr[0]);
	for (i = 0; i < n && i < 31; i++)
		sprintf(data + 2 * i, "%02x", a->data[i]);
	data[2 * i] = 0;
}

/* the "@@OWNRX" lines of the log */
struct rxline {
	unsigned long t, type, at;
	char addr[18], data[64];
	long rssi;
};
static struct rxline rxl[600];

static uint32_t rx_lines(void)
{
	const char *p = logbuf;
	char line[300];
	uint32_t n = 0;
	size_t k;

	while ((p = strstr(p, "@@OWNRX ")) != 0 && n < sizeof(rxl) / sizeof(rxl[0])) {
		k = strcspn(p, "\n");
		if (k >= sizeof(line))
			k = sizeof(line) - 1;
		memcpy(line, p, k);
		line[k] = 0;
		rxl[n].t = ufield(line, "t");
		rxl[n].type = ufield(line, "type");
		rxl[n].at = ufield(line, "at");
		rxl[n].rssi = strtol(field(line, "rssi"), 0, 10);
		snprintf(rxl[n].addr, sizeof(rxl[n].addr), "%s", field(line, "addr"));
		snprintf(rxl[n].data, sizeof(rxl[n].data), "%s", field(line, "data"));
		n++;
		p += k;
	}
	return n;
}

/* every line of source k: right type, address type, data and RSSI; their
 * count; *gap: smallest spacing of two of them (ms) */
static uint32_t rx_of(uint32_t n, uint32_t k, int *ok, unsigned long *gap)
{
	char addr[18], data[64];
	uint32_t i, c = 0;
	unsigned long last = 0;

	air_text(k, addr, data);
	*gap = 0xFFFFFFFFUL;
	for (i = 0; i < n; i++) {
		if (strcmp(rxl[i].addr, addr))
			continue;
		*ok &= rxl[i].type == (air[k].hdr & 0xFU) && rxl[i].at == ((air[k].hdr >> 6) & 1U) &&
		       rxl[i].rssi == air[k].rssi && !strcmp(rxl[i].data, data);
		if (c && rxl[i].t - last < *gap)
			*gap = rxl[i].t - last;
		last = rxl[i].t;
		c++;
	}
	return c;
}

/* the last line of the log starting with prefix */
static const char *last_line(const char *prefix)
{
	static char line[700];
	const char *p = logbuf, *q = 0;
	size_t k;

	while ((p = strstr(p, prefix)) != 0)
		q = p++;
	if (!q)
		return "";
	k = strcspn(q, "\n");
	if (k >= sizeof(line))
		k = sizeof(line) - 1;
	memcpy(line, q, k);
	line[k] = 0;
	return line;
}

static void addr_of_ours(char *b)
{
	const uint8_t *a = ctrl_adv_addr();

	snprintf(b, 18, "%02x:%02x:%02x:%02x:%02x:%02x", a[5], a[4], a[3], a[2], a[1], a[0]);
}

/* m3-scan-trace.md section 2, rows 1 to 14 in order (row 11 with our address) */
static void build_wants_scan(void)
{
	const uint8_t *a = ctrl_adv_addr();
	uint32_t x;

	want_n = 0;
	for (x = EB_CRYPTO + 0x28U; x < EB_CRYPTO + 0x50U; x += 4)
		want(x, 4, 0, "row 1 crypto context");
	want(0x004F0208U, 2, 1, "row 2");
	want(0x004F020AU, 2, 1, "row 2");
	want(0x004F11B6U, 2, 0, "row 3");
	want(0x004F11BEU, 2, 0, "row 3");
	want(0x004F0404U, 2, 1, "row 4");
	want(0x004F0406U, 2, 1, "row 4");
	want(0x004F1230U, 2, 0, "row 5");
	want(0x004F1232U, 2, 0, "row 5");
	want(BB_LINK_MASK, 2, 0x0002, "row 6");
	want(BB_CMD, 2, 0x7100, "row 7");
	want(BB_LE_DONE, 1, 0, "row 8");
	want(BB_LE_SCANCFG, 1, 0, "row 9 passive");
	want(BB_LE_BACKOFF, 1, 1, "row 10");
	want(EB_SCANA, 1, a[0], "row 11 ScanA");
	want(EB_SCANA + 1U, 1, a[1], "row 11 ScanA");
	want(EB_SCANA + 2U, 4, (uint32_t)a[2] | (uint32_t)a[3] << 8 | (uint32_t)a[4] << 16 |
	     (uint32_t)a[5] << 24, "row 11 ScanA");
	want(BB_EN_LE, 2, 0x0002, "row 12 receive enable");
	want(0x004F0A82U, 2, 0x0037, "row 13");
	want(BB_EN_TIMER, 2, 0x0004, "row 14 timer 2 on");
	want(EB_TIMER2, 2, 0x0002, "row 14 compare");
}

/* every write of phases c and n against the scan phases of the trace; ScanA apart */
static void check_expected_scan(void)
{
	const uint8_t *a = ctrl_adv_addr();
	uint32_t i, k, bad = 0, n = 0, ok = 1;

	for (i = 0; i < rec_n; i++) {
		const struct acc *r = &rec[i];

		if (r->rw != 'W' || r->a < BB_LO || r->a >= BB_LO + BB_N ||
		    (r->phase != 'c' && r->phase != 'n'))
			continue;
		n++;
		if (r->phase == 'c' && r->a >= EB_SCANA && r->a < EB_SCANA + 6U) {
			for (k = 0; k < r->w; k++)
				ok &= ((r->v >> (8U * k)) & 0xFFU) == a[r->a - EB_SCANA + k];
			continue;
		}
		if (!expected(r->phase, r->a, r->w, r->v) && bad++ < 8)
			printf("     write %c %#08x/%u = %#x is not in the scan trace for that phase\n",
			       r->phase, r->a, r->w, r->v);
	}
	check(!bad && n > 1000, "%u writes of the scan each found in BBLib2's scan trace for the "
	      "same phase (%u not found)", n, bad);
	check(ok, "ScanA (not in the committed list) is our address of OWN START");
}

/* the handler runs that took 0x4F0164 bit 1: the receive copy and the re arm in
 * the vendor's order (m3-scan-trace.md section 4), as one letter per access */
static void check_rx_order(uint32_t from, uint32_t *runs)
{
	char sig[64];
	uint32_t i, j, n, ok = 1, bad_w = 0, good = 0, badlen = 0;
	int in = 0, rx = 0;
	uint32_t st = 0;

	*runs = 0;
	for (i = from; i < rec_n; i++) {
		const struct acc *r = &rec[i];
		char c = 0;

		if (r->rw == 'E') {
			in = 1;
			rx = 0;
			n = 0;
			continue;
		}
		if (r->rw == 'X') {
			if (rx) {
				sig[n] = 0;
				(*runs)++;
				if (!strcmp(sig, "SechlabdroOes") || !strcmp(sig, "SechlabroOes"))
					good++;
				else if (!strcmp(sig, "SechloOes"))
					badlen++;
				else {
					if (ok)
						printf("     handler run with the receive status: %s\n", sig);
					ok = 0;
				}
			}
			in = 0;
			continue;
		}
		if (!in)
			continue;
		if (r->rw == 'R' && r->a == BB_ST_LE && (r->v & LE_RX)) {
			rx = 1;
			st = r->v;
			n = 0;
			continue;
		}
		if (!rx)
			continue;
		if (r->rw == 'W' && r->a == BB_ST_LE)
			c = r->v == st ? 'S' : '?';
		else if (r->a == BB_EN_LE)
			c = r->rw == 'R' ? 'e' : (r->v & LE_RX) ? 's' : 'c';
		else if (r->rw == 'R' && r->a == BB_LE_RXHDR)
			c = 'h';
		else if (r->rw == 'R' && r->a == BB_LE_RXLEN)
			c = 'l';
		else if (r->rw == 'R' && r->a == EB_RX_ADVA && r->w == 4)
			c = 'a';
		else if (r->rw == 'R' && r->a == EB_RX_ADVA + 4U && r->w == 2)
			c = 'b';
		else if (r->rw == 'R' && r->a >= EB_RX_DATA && r->a < EB_RX_DATA + 32U)
			c = n && sig[n - 1] == 'd' ? 0 : 'd';
		else if (r->rw == 'R' && r->a == BB_LE_RSSI)
			c = 'r';
		else if (r->a == BB_LE_DONE)
			c = r->rw == 'R' ? 'o' : (r->v & 3U) ? '?' : 'O';
		else if (r->rw == 'W' && ((r->a >= 0x004F0A00U && r->a < 0x004F0A40U) ||
					  (r->a >= EB_FIRST && r->a < 0x004F1100U)))
			bad_w++;
		if (c && n < sizeof(sig) - 1)
			sig[n++] = c;
	}
	j = *runs;
	check(ok && !bad_w && j > 0, "%u handler runs took a packet (%u good, %u bad length): status "
	      "written back, enable cleared, header, length, AdvA, data, RSSI read, 0x4F0A0E bits "
	      "0..1 cleared, enable set again; nothing else written to the receive area", j, good,
	      badlen);
}

static void t_scan_setup(void)
{
	static uint32_t at[400];
	char want_reply[160], ours[18], sc[700], st[1024], addr[18], data[64];
	uint32_t k, i, n, ok, runs, src;
	int fine = 1;
	unsigned long gap;

	printf("== scanning (M3): the setup against the trace, BBLib2's scan trace, the receive path\n");
	session_reset();
	recording = 1;
	phase = 's';
	cmd("START");
	addr_of_ours(ours);
	phase = 'c';
	chk_reset_scan(8, 8);
	k = rec_n;
	cmd("SCAN 10 10");
	snprintf(want_reply, sizeof(want_reply), "@@OWN scan rc=1 window=10 interval=10 wticks=8 "
		 "iticks=8 addr=%s filter=-", ours);
	check(!strcmp(reply, want_reply), "SCAN 10 10: %s", reply);
	build_wants_scan();
	ok = find_wants(at, k);
	for (i = k, n = 0; i < rec_n; i++)
		n += rec[i].rw == 'W' && rec[i].phase == 'c';
	check(ok && n == want_n, "the %u writes of the scan setup in the trace's order (rows 1 to 14), "
	      "no other write (%u)", want_n, n);
	check(strstr(logbuf, "own: M3 passive scanner in data slot 1") != 0, "one log line for the "
	      "setup");
	phase = 'n';
	/* the emulator's packet (m3-scan-trace.md section 5) */
	src = air_add(0x42, "c0:11:22:33:44:55", -60, "0201060709456d75416476", -1, 100000U, 30000U);
	run_for(2000000U);
	check_expected_scan();
	check_rx_order(k, &runs);
	check(!mdl.rf_after && !mdl.gated && !mdl.isr_logs, "no RF access after M19 (%u), none gated "
	      "(%u), no log from the handler (%u)", mdl.rf_after, mdl.gated, mdl.isr_logs);
	check(chk.on && chk.windows >= 190 && !chk.bad_win && !chk.bad_kind && !chk.bad_ch &&
	      !chk.bad_seq && !chk.spacing_bad && !chk.stale && !chk.bad_pad && !chk.bad_h1 &&
	      !chk.w82 && chk.w83 > 700, "2 s: %u windows of 8 entries of kind 0x83 on 37, 38, 39 in "
	      "turn, back to back; no kind 0x82 written, no stale entry", chk.windows);
	n = rx_lines();
	i = rx_of(n, src, &fine, &gap);
	air_text(src, addr, data);
	check(n == 2 && i == 2 && fine && gap >= 1000 && rxl[0].t >= 28 && rxl[0].t <= 34,
	      "reports: %u lines \"type=2 at=1 addr=%s rssi=-60 data=%s\", the first at t=%lu ms "
	      "(due 30 ms after the setup), then one per second (filtered otherwise)", n, addr, data,
	      n ? rxl[0].t : 0);
	status(st, sizeof(st));
	snprintf(sc, sizeof(sc), "%s", last_line("@@OWNSCAN "));
	check(ufield(sc, "scan") == 1 && ufield(sc, "window") == 10 && ufield(sc, "interval") == 10 &&
	      !strcmp(field(sc, "filter"), "-") && ufield(sc, "received") == air[src].heard &&
	      ufield(sc, "bad") == 0 && ufield(sc, "dropped") == 0 && ufield(sc, "reported") == 2 &&
	      ufield(sc, "filtered") == air[src].heard - 2U && airst.overwritten == 0 &&
	      runs == air[src].heard, "%s (the air sent %u)", sc, air[src].heard);
	snprintf(want_reply, sizeof(want_reply), "0,0,%u,0,0,0,0,0,0", air[src].heard);
	check(!strcmp(field(sc, "types"), want_reply), "counts per PDU type: %s",
	      field(sc, "types"));
	check(ufield(st, "on") == 1 && ufield(st, "adv") == 0 && ufield(st, "late") == 0 &&
	      ufield(st, "none") == 0 && ufield(st, "le") == air[src].heard &&
	      !strcmp(field(st, "st164"), "0002"), "STATUS while scanning: le=%lu st164=%s late=%lu",
	      ufield(st, "le"), field(st, "st164"), ufield(st, "late"));
	phase = 'p';
	cmd("STOP");
	check(!strncmp(reply, "@@OWN stop ", 11) && ufield(reply, "received") == air[src].heard &&
	      ufield(reply, "reported") == 2 && radio_off(), "STOP: %s", reply);
	k = rec_n;
	run_for(300000U);
	check(rec_n == k, "no register access after the stop");
	recording = 0;
	session_reset();
}

static void t_scan_ring(void)
{
	static const struct {
		uint32_t w, i, ms;
	} ses[] = {
		{ 10, 10, 2000 }, { 10, 40, 2000 }, { 25, 30, 2000 }, { 30, 100, 3000 },
		{ 1000, 1000, 4000 }, { 10, 10000, 21000 },
	};
	char line[48], st[1024];
	uint32_t k, wt, it, min;

	printf("== the scan ring: windows, channels, padding\n");
	for (k = 0; k < sizeof(ses) / sizeof(ses[0]); k++) {
		session_reset();
		cmd("START");
		wt = (ses[k].w * 4U + 2U) / 5U;
		it = (ses[k].i * 4U + 2U) / 5U;
		chk_reset_scan(wt, it);
		snprintf(line, sizeof(line), "SCAN %u %u", ses[k].w, ses[k].i);
		cmd(line);
		run_for((uint64_t)ses[k].ms * 1000U);
		status(st, sizeof(st));
		min = ses[k].ms / ses[k].i - 1U;
		check(chk.windows >= min && !chk.bad_win && !chk.bad_kind && !chk.bad_ch &&
		      !chk.bad_seq && !chk.spacing_bad && !chk.stale && !chk.bad_pad && !chk.bad_h1 &&
		      !chk.w82 && ufield(st, "late") == 0 && ufield(st, "events") >= min,
		      "%s: %u windows of %u entries (kind 0x83, 2001) %u ticks apart on 37, 38, 39 in "
		      "turn, %s; never kind 0x82; late %lu", line, chk.windows, wt, it,
		      wt == it ? "back to back" : "padding as E4 between", ufield(st, "late"));
		cmd("STOP");
	}
	session_reset();
}

static void t_scan_rx(void)
{
	static const char name_a[] = "02011a" "110954696d65426f782d4465762d36413239";
	char sc[700], addr[18], data[64];
	uint32_t a, b, c, d, e, f, n, na, nb, nc, nd, ne, nf, i, ok, x, y, k;
	int fine = 1;
	unsigned long gap, ga, gb, gc, ge, gf;
	char want_types[64];

	printf("== receiving: PDU types, address types, lengths, RSSI, the filters\n");
	session_reset();
	cmd("START");
	cmd("SCAN 10 10");
	/* made up advertisers */
	a = air_add(0x00, "12:34:56:78:9a:bc", -55, name_a, -1, 30000U, 1000U);	/* ADV_IND */
	b = air_add(0x46, "d2:00:00:00:00:01", -90, "0201060408546278", -1, 70000U, 2000U);
	c = air_add(0x81, "02:00:00:00:00:02", -70, "112233445566", -1, 150000U, 3000U);	/* DIRECT */
	d = air_add(0x02, "02:00:00:00:00:03", -60, "0201", 40, 200000U, 4000U);	/* bad length */
	e = air_add(0x42, "c2:00:00:00:00:04", -40, "", -1, 110000U, 5000U);	/* no data */
	f = air_add(0x42, "c2:00:00:00:00:05", -77,
		    "1eff00112233445566778899aabbccddeeff00112233445566778899aabbcc", -1, 90000U, 6000U);
	run_for(3000000U);
	n = rx_lines();
	na = rx_of(n, a, &fine, &ga);
	nb = rx_of(n, b, &fine, &gb);
	nc = rx_of(n, c, &fine, &gc);
	nd = rx_of(n, d, &fine, &gap);
	ne = rx_of(n, e, &fine, &ge);
	nf = rx_of(n, f, &fine, &gf);
	check(fine && na >= 2 && nb >= 2 && nc >= 2 && ne >= 2 && nf >= 2 && !nd &&
	      ga >= 1000 && gb >= 1000 && gc >= 1000 && ge >= 1000 && gf >= 1000 &&
	      na + nb + nc + ne + nf == n,
	      "3 s, five advertisers: each line with its type (0, 6, 1, 2, 2), address type (TxAdd "
	      "only: header 0x81 gives at=0), data (31 bytes, none) and RSSI; each address once "
	      "per second at most (%u %u %u %u %u lines); the bad length never", na, nb, nc, ne, nf);
	cmd("STATUS");
	snprintf(sc, sizeof(sc), "%s", last_line("@@OWNSCAN "));
	k = 0;
	for (i = 0; i < 8; i++)
		k += (uint32_t)snprintf(want_types + k, sizeof(want_types) - k, "%u,", airst.taken[i]);
	snprintf(want_types + k, sizeof(want_types) - k, "0");
	check(ufield(sc, "bad") == airst.taken_bad && airst.taken_bad >= 10 &&
	      ufield(sc, "received") + ufield(sc, "bad") == airst.delivered - airst.overwritten &&
	      ufield(sc, "dropped") == 0 && !strcmp(field(sc, "types"), want_types) &&
	      ufield(sc, "reported") == n && ufield(sc, "filtered") == ufield(sc, "received") - n,
	      "counters: %s (the air: %u delivered, %u overwritten before taken, bad %u; types %s)",
	      sc, airst.delivered, airst.overwritten, airst.taken_bad, want_types);
	cmd("STOP");

	session_reset();
	cmd("START");
	cmd("SCAN 10 10 addr=12:34:56:78:9A:BC");
	check(!strcmp(field(reply, "filter"), "addr=12:34:56:78:9a:bc"), "SCAN 10 10 addr=...: %s",
	      reply);
	a = air_add(0x00, "12:34:56:78:9a:bc", -55, name_a, -1, 30000U, 1000U);
	b = air_add(0x46, "d2:00:00:00:00:01", -90, "0201060408546278", -1, 70000U, 2000U);
	run_for(2000000U);
	n = rx_lines();
	fine = 1;
	na = rx_of(n, a, &fine, &ga);
	cmd("STATUS");
	snprintf(sc, sizeof(sc), "%s", last_line("@@OWNSCAN "));
	check(fine && na == n && na >= 55 && ufield(sc, "reported") == n &&
	      ufield(sc, "filtered") + n == ufield(sc, "received"),
	      "addr filter: every packet of that address (%u lines in 2 s, 30 ms apart), the other "
	      "filtered (%lu)", na, ufield(sc, "filtered"));
	cmd("STOP");

	{
		static const struct {
			const char *f;
			int want;	/* 0: A, 1: B, -1: none */
		} nf_[] = { { "name=TimeBox", 0 }, { "name=TimeBox-Dev-6A29", 0 }, { "name=Tbx", 1 },
			    { "name=T", 2 }, { "name=TimeBox-Dev-6A29X", -1 }, { "name=tbx", -1 } };
		char line[64], filt[64];

		for (k = 0; k < sizeof(nf_) / sizeof(nf_[0]); k++) {
			session_reset();
			cmd("START");
			snprintf(line, sizeof(line), "SCAN 10 10 %s", nf_[k].f);
			cmd(line);
			snprintf(filt, sizeof(filt), "%s", field(reply, "filter"));
			a = air_add(0x00, "12:34:56:78:9a:bc", -55, name_a, -1, 30000U, 1000U);
			b = air_add(0x46, "d2:00:00:00:00:01", -90, "0201060408546278", -1, 70000U, 2000U);
			e = air_add(0x42, "c2:00:00:00:00:04", -40, "", -1, 110000U, 5000U);
			run_for(1000000U);
			n = rx_lines();
			fine = 1;
			na = rx_of(n, a, &fine, &ga);
			nb = rx_of(n, b, &fine, &gb);
			ok = nf_[k].want == 0 ? na >= 25 && na == n : nf_[k].want == 1 ?
			     nb >= 10 && nb == n : nf_[k].want == 2 ? na >= 25 && nb >= 10 && na + nb == n :
			     n == 0;
			check(fine && ok && !strcmp(filt, nf_[k].f),
			      "%s: %u lines of the ADV_IND with the Complete Local Name \"TimeBox-Dev-6A29\", "
			      "%u of the one with the Shortened Local Name \"Tbx\", none without a name",
			      nf_[k].f, na, nb);
			cmd("STOP");
		}
	}

	/* a packet over one the handler has not taken yet: only the second is seen */
	session_reset();
	cmd("START");
	cmd("SCAN 10 10");
	run_for(100000U);
	x = air_add(0x02, "c2:00:00:00:00:0a", -50, "020106", -1, 1500000U, 1000U);
	y = air_add(0x02, "c2:00:00:00:00:0b", -51, "020106", -1, 1500000U, 1300U);
	irq_hold_until = now_us + 3000U;
	run_for(50000U);
	n = rx_lines();
	fine = 1;
	nb = rx_of(n, x, &fine, &gap);
	nc = rx_of(n, y, &fine, &gap);
	check(fine && airst.overwritten == 1 && !nb && nc == 1, "a packet over one not yet taken "
	      "(the IRQ held back 3 ms): only the second reported (%u, %u), %u overwritten", nb, nc,
	      airst.overwritten);
	run_for(1500000U);
	n = rx_lines();
	nb = rx_of(n, x, &fine, &gap);
	nc = rx_of(n, y, &fine, &gap);
	check(fine && nb == 1 && nc == 2 && airst.overwritten == 1,
	      "re armed after it: both heard 1.5 s later, 300 us apart (%u, %u lines)", nb, nc);
	cmd("STOP");

	/* the main loop late: the packet ring full */
	session_reset();
	cmd("START");
	cmd("SCAN 10 10 addr=c2:00:00:00:00:0c");
	run_for(50000U);
	air_add(0x02, "c2:00:00:00:00:0c", -50, "020106", -1, 4000U, 1000U);
	advance_to(now_us + 200000U);	/* no timers: nothing drains */
	run_for(100000U);
	air[0].on = 0;
	cmd("STOP");
	n = rx_lines();
	for (i = 1, ok = 1; i < n; i++)
		ok &= rxl[i].t > rxl[i - 1].t;
	check(ufield(reply, "received") >= 70 && ok, "200 ms without the main loop, a packet every "
	      "4 ms: %lu received, %u reported in order", ufield(reply, "received"), n);
	cmd("STATUS");
	snprintf(sc, sizeof(sc), "%s", last_line("@@OWNSCAN "));
	check(ufield(sc, "dropped") >= 30 && ufield(sc, "dropped") + n == ufield(sc, "received") &&
	      ufield(sc, "reported") == n && ufield(sc, "filtered") == 0,
	      "the ring of %u held, the rest counted as dropped: %s", CTRL_RX_N, sc);

	/* a receive storm: the status latches again at every re arm */
	session_reset();
	cmd("START");
	cmd("SCAN 10 10");
	run_for(50000U);
	rx_stuck = 1;
	s16(BB_ST_LE, m16(BB_ST_LE) | LE_RX);
	run_for(300000U);
	cmd("STATUS");
	check(radio_off() && !strcmp(field(reply, "stop"), "storm") &&
	      strstr(logbuf, "receive storm: over 40 packets in 5 ms") != 0 &&
	      !(m16(BB_EN_LE) & LE_RX) && ufield(reply, "le") <= 2U * (CTRL_RX_RUN_MAX + 1U),
	      "a receive status that latches at every re arm: the handler turns the enable off and "
	      "masks the line after 41 runs since a refill, the poll stops the radio (le=%lu)",
	      ufield(reply, "le"));
	(void)d;
	(void)c;
	(void)f;
	(void)addr;
	(void)data;
	session_reset();
}

static void t_scan_refusals(void)
{
	static const char *const bad[] = {
		"SCAN", "SCAN 10", "SCAN 9 10", "SCAN 10 9", "SCAN 1001 2000", "SCAN 10 10001",
		"SCAN 10 10 foo=1", "SCAN 10 10 addr=zz", "SCAN 10 10 addr=12:34:56:78:9a",
		"SCAN 10 10 addr=12:34:56:78:9a:bc:de", "SCAN 10 10 name=",
		"SCAN 10 10 name=123456789012345678901234567890", "SCAN 10 10 name=a b",
		"SCAN 10x 10", "SCAN 10 10 addr=12:34:56:78:9a:bc name=x",
	};
	uint32_t i, ok = 1;

	printf("== scanning: refusals, scanning and advertising exclude each other\n");
	session_reset();
	cmd("SCAN 10 10");
	check(!strcmp(reply, "@@ERR own off"), "SCAN before START: %s", reply);
	for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		cmd(bad[i]);
		if (strcmp(reply, "@@ERR args OWN")) {
			printf("     \"%s\" -> %s\n", bad[i], reply);
			ok = 0;
		}
	}
	check(ok, "%u malformed SCAN lines answered @@ERR args OWN", (unsigned)i);
	cmd("START");
	cmd("ADV 100");
	cmd("SCAN 10 10");
	check(!strcmp(reply, "@@ERR own adv"), "SCAN while advertising: %s", reply);
	cmd("STOP");
	cmd("START");
	cmd("SCAN 1000 10000 name=a");
	check(!strncmp(reply, "@@OWN scan rc=1 window=1000 interval=10000 wticks=800 iticks=8000 ", 66) &&
	      !strcmp(field(reply, "filter"), "name=a"), "SCAN 1000 10000 name=a: %s", reply);
	cmd("ADV 100");
	check(!strcmp(reply, "@@ERR own scan"), "ADV while scanning: %s", reply);
	cmd("SCAN 10 10");
	check(!strcmp(reply, "@@ERR own scan"), "SCAN while scanning: %s", reply);
	cmd("STOP");
	check(radio_off(), "STOP ends the scan: radio off");
	session_reset();
}

static void t_scan_15min(void)
{
	char st[1024], sc[700];
	uint32_t m, ok_all;
	uint64_t t_scan;

	printf("== 15 minutes of scanning (window 30 ms, interval 100 ms), ending by the automatic "
	       "stop\n");
	session_reset();
	irq_jitter_us = 1500;
	cmd("START");
	chk_reset_scan(24, 80);
	cmd("SCAN 30 100");
	t_scan = now_us;
	air_add(0x00, "12:34:56:78:9a:bc", -55, "02011a", -1, 100000U, 1000U);
	air_add(0x46, "d2:00:00:00:00:01", -90, "0201060408546278", -1, 250000U, 2000U);
	air_add(0x42, "c2:00:00:00:00:04", -40, "", -1, 1000000U, 5000U);
	air_add(0x02, "02:00:00:00:00:03", -60, "0201", 40, 3000000U, 4000U);
	for (m = 0; m < 14; m++) {
		run_for(60000000U);
		log_clear();
	}
	run_for(60000000U - 500000U);
	status(st, sizeof(st));
	snprintf(sc, sizeof(sc), "%s", last_line("@@OWNSCAN "));
	check(ufield(st, "on") == 1 && ufield(st, "late") == 0 && ufield(st, "none") == 0 &&
	      ufield(st, "left") <= 1 && ufield(sc, "dropped") == 0 &&
	      ufield(sc, "received") + ufield(sc, "bad") == airst.delivered - airst.overwritten &&
	      ufield(sc, "bad") == airst.taken_bad && ufield(sc, "received") > 8000U,
	      "14.99 min: %s; refills %lu, late %lu, irqmax %lu us; the air: %u delivered, %u "
	      "overwritten before taken", sc, ufield(st, "refills"), ufield(st, "late"),
	      ufield(st, "irqmax"), airst.delivered, airst.overwritten);
	run_for(700000U);
	status(st, sizeof(st));
	check(radio_off() && !strcmp(field(st, "stop"), "auto") &&
	      strstr(logbuf, "15 minutes of scanning") != 0,
	      "stopped by itself at 15 minutes (after %lu ms)",
	      (unsigned long)((now_us - t_scan) / 1000U));
	snprintf(sc, sizeof(sc), "%s", last_line("@@OWNSCAN "));
	check(ufield(sc, "reported") + ufield(sc, "filtered") == ufield(sc, "received") &&
	      ufield(sc, "reported") >= 2U * 895U, "after the stop every packet taken was reported or "
	      "filtered: %s", sc);
	check(chk.windows >= 8990 && !chk.bad_win && !chk.bad_kind && !chk.bad_ch && !chk.bad_seq &&
	      !chk.spacing_bad && !chk.stale && !chk.bad_pad && !chk.bad_h1 && !chk.w82,
	      "%u windows of 24 entries on 37, 38, 39 in turn, 80 ticks apart, padding as E4; never "
	      "kind 0x82", chk.windows);
	ok_all = !mdl.isr_logs && mdl.isr_acc_max <= 48U && !mdl.gated && !mdl.rf_after;
	check(ok_all, "the handler: never logs, at most %u register accesses per run (limit 48: a "
	      "refill and a packet); no gated or RF access", mdl.isr_acc_max);
	session_reset();
}

/* ---- ablation: the skippable rows (ctrl.h, README "Finding the needed steps") ------------------ */

#define W_ANY   0xFFFFFFFFU		/* a write whose value is not checked */
#define SW_MAX  1800U
#define ST_UP   0U			/* stage: the bring up (phase s) */
#define ST_ADV  1U			/* the ADV command's own writes (phase a) */
#define ST_SCAN 2U			/* the SCAN command's own writes (phase c) */

struct wr {
	uint32_t a, w, v;
};

struct run {				/* one session pair: START, ADV, STOP; START, SCAN, STOP */
	struct wr w[3][SW_MAX];
	uint32_t n[3], over;
	uint32_t tick_up;		/* the clock tick of the last write of the bring up */
	uint32_t ok;			/* every reply rc=1 */
	uint32_t logged, st_ok, st_off;	/* the log lines, STATUS skip= while on and after STOP */
	uint32_t events, windows, bad;	/* ring checker findings of the two sessions */
	uint32_t model;			/* gated, unknown, status writes, RF after M19 */
	uint32_t timer_w;		/* writes of 0x4F0120 / the timer 2 compare after START */
};

static struct run base_run, one_run, all_run;

/* the writes of the main context in one phase since record k */
static void grab(struct run *r, uint32_t stage, char ph, uint32_t k)
{
	uint32_t i;

	for (i = k; i < rec_n; i++) {
		if (rec[i].phase != ph || (rec[i].rw != 'W' && rec[i].rw != 'I'))
			continue;
		if (r->n[stage] == SW_MAX) {
			r->over++;
			return;
		}
		r->w[stage][r->n[stage]++] = rec[i].rw == 'I' ?
			(struct wr){ IRQ_BT, 0, rec[i].v } :
			(struct wr){ rec[i].a, rec[i].w,
				     /* a new random address at every START: AdvA, ScanA */
				     (rec[i].a >= EB_ADVA && rec[i].a < EB_ADVA + 6U) ||
				     (rec[i].a >= EB_SCANA && rec[i].a < EB_SCANA + 6U) ? W_ANY :
				     rec[i].v };
	}
}

static uint32_t timer_writes(uint32_t k)
{
	uint32_t i, n = 0;

	for (i = k; i < rec_n; i++)
		n += rec[i].rw == 'W' && (rec[i].a == EB_TIMER2 || rec[i].a == BB_EN_TIMER);
	return n;
}

static uint32_t model_bad(void)
{
	return mdl.gated + mdl.unknown + mdl.status_writes + mdl.rf_after;
}

/* skip: the list for START (NULL: none); id: what the log and STATUS must show (NULL: none) */
static void run_one(const char *skip, struct run *r)
{
	char line[300], st[1024], want[300];
	uint32_t k;

	memset(r, 0, sizeof(*r));
	r->ok = 1;
	snprintf(line, sizeof(line), skip ? "START skip=%s" : "START", skip);
	/* ADV */
	session_reset();
	recording = 1;
	phase = 's';
	cmd(line);
	r->ok &= !strncmp(reply, "@@OWN start rc=1 ", 17);
	snprintf(want, sizeof(want), "%s", skip ? skip : "-");
	r->logged = !strcmp(field(reply, "skip"), want);
	grab(r, ST_UP, 's', 0);
	r->tick_up = rec[rec_n - 1].tick;
	phase = 'a';
	k = rec_n;
	cmd("ADV 200");
	r->ok &= !strncmp(reply, "@@OWN adv rc=1 ", 15);
	r->logged &= !skip || strstr(logbuf, "own: skip set in force: ") != 0;
	grab(r, ST_ADV, 'a', k);
	phase = 'r';
	run_for(1000000U);
	r->timer_w = timer_writes(k);
	r->events = chk.events;
	r->bad = chk.bad_kind + chk.bad_ch + chk.bad_seq + chk.stale + chk.bad_pad + chk.bad_h1;
	r->model = model_bad();
	status(st, sizeof(st));
	r->st_ok = !strcmp(field(st, "skip"), want) && ufield(st, "late") == 0 && ufield(st, "none") == 0;
	phase = 'p';
	cmd("STOP");
	status(st, sizeof(st));
	r->st_off = !strcmp(field(st, "skip"), "-") && ctrl_skip_bits == 0 && radio_off();
	/* SCAN */
	session_reset();
	recording = 1;
	phase = 's';
	cmd(line);
	r->ok &= !strncmp(reply, "@@OWN start rc=1 ", 17);
	phase = 'c';
	chk_reset_scan(8, 8);
	k = rec_n;
	cmd("SCAN 10 10");
	r->ok &= !strncmp(reply, "@@OWN scan rc=1 ", 16);
	grab(r, ST_SCAN, 'c', k);
	phase = 'n';
	run_for(500000U);
	r->timer_w += timer_writes(k);
	r->windows = chk.windows;
	r->bad += chk.bad_win + chk.bad_kind + chk.bad_ch + chk.bad_seq + chk.stale + chk.bad_pad +
		  chk.bad_h1 + chk.w82;
	r->model += model_bad();
	phase = 'p';
	cmd("STOP");
	recording = 0;
	r->ok &= !r->over;
}

#define OM_MAX  32U

struct want_diff {
	struct wr om[OM_MAX], add[8];	/* omitted (in the baseline's order), appended at the end */
	uint32_t no, na;
};

static void om_add(struct want_diff *d, uint32_t a, uint32_t w, uint32_t v)
{
	d->om[d->no++] = (struct wr){ a, w, v };
}

/* what a skipped row omits in one stage, as the recipe lists its writes */
static void row_expect(uint32_t k, uint32_t stage, struct want_diff *d)
{
	uint32_t i, a;

	memset(d, 0, sizeof(*d));
	switch (k) {
	case SK_B4:  if (stage == ST_UP) om_add(d, 0x004F0D02U, 2, 0x0780); break;
	case SK_B6:
		if (stage == ST_UP) {
			om_add(d, 0x004F0290U, 2, 0x01A0);
			om_add(d, 0x004F044CU, 2, 0x0220);
		}
		break;
	case SK_B8A: if (stage == ST_UP) om_add(d, 0x004F08D0U, 2, 0x0280); break;
	case SK_B8B: if (stage == ST_UP) om_add(d, 0x004F08D6U, 2, 0x0308); break;
	case SK_B8C: if (stage == ST_UP) om_add(d, 0x004F08CEU, 2, 0x0368); break;
	case SK_B9:
		if (stage == ST_UP) {
			om_add(d, BB_CRYPTO_BASE, 2, 0x03B8);
			om_add(d, BB_CRYPTO_BASE, 2, 0x13B8);
			om_add(d, BB_CRYPTO_BASE, 2, 0x33B8);
		}
		break;
	case SK_B13:
		for (a = 0x004F0A86U; stage == ST_UP && a <= 0x004F0AB6U; a += 0x10U)
			om_add(d, a, 2, 8);
		break;
	case SK_B19:
		if (stage == ST_UP) {
			om_add(d, BB_EN_SEQ, 2, 0);
			om_add(d, BB_SLEEP, 2, 0);
		}
		break;
	case SK_B20: if (stage == ST_UP) om_add(d, BB_RAMBASE, 4, W_ANY); break;
	case SK_C8:
		for (i = 0; stage == ST_UP && i < 8; i++) {
			om_add(d, EB_SLOT_CNT + 0xCU * i, 2, 0);
			om_add(d, EB_SLOT_CNT + 0xCU * i + 2U, 2, 0x3E81);
		}
		break;
	case SK_C11:
		for (i = 0; stage == ST_UP && i < 8; i++)
			om_add(d, BB_CMD, 2, 0x7000U + 0x100U * i);
		break;
	case SK_C14:
		if (stage == ST_UP) {
			om_add(d, 0x004F08C6U, 2, 0x0011);
			om_add(d, 0x004F08C8U, 2, 0x002B);
			om_add(d, 0x004F08F2U, 2, 0x1004);
			om_add(d, 0x004F08F4U, 2, 0x0008);
			om_add(d, 0x004F0906U, 2, 0x0001);
			om_add(d, 0x004F090CU, 2, 0x0000);
			om_add(d, 0x004F0916U, 2, 0x1200);
			om_add(d, 0x004F0918U, 2, 0x1200);
			om_add(d, 0x004F08F6U, 2, 0x0000);
		}
		break;
	case SK_C15:
		if (stage == ST_UP) {
			om_add(d, 0x004F0800U, 2, 0);
			om_add(d, 0x004F080EU, 2, 0);
			om_add(d, 0x004F0802U, 2, 0);
			om_add(d, 0x004F0804U, 2, 0x000A);
		}
		break;
	case SK_C16: if (stage == ST_UP) om_add(d, 0x004F08C0U, 2, 0); break;
	case SK_C32:
		if (stage == ST_UP) {
			om_add(d, BB_LINK_MASK, 2, 0);
			om_add(d, BB_LINK_MASK2, 2, 0);
		}
		break;
	case SK_C38: if (stage == ST_UP) om_add(d, BB_LE_ACCEPT_N, 2, 0); break;
	case SK_D1:
		for (a = EB_CRYPTO + 0x28U; stage != ST_UP && a < EB_CRYPTO + 0x50U; a += 4)
			om_add(d, a, 4, 0);
		break;
	case SK_D2:
		if (stage != ST_UP) {
			om_add(d, 0x004F0208U, 2, 1);
			om_add(d, 0x004F020AU, 2, 1);
			om_add(d, 0x004F11B6U, 2, 0);
			om_add(d, 0x004F11BEU, 2, 0);
		}
		break;
	case SK_D3:
		if (stage != ST_UP) {
			om_add(d, 0x004F0404U, 2, 1);
			om_add(d, 0x004F0406U, 2, 1);
			om_add(d, 0x004F1230U, 2, 0);
			om_add(d, 0x004F1232U, 2, 0);
		}
		break;
	case SK_D5: if (stage != ST_UP) om_add(d, BB_CMD, 2, 0x7100); break;
	case SK_D9: if (stage == ST_ADV) om_add(d, BB_LE_ADDRTYPE, 2, 0); break;
	case SK_D10: if (stage == ST_ADV) om_add(d, 0x004F0A84U, 2, 0x0096); break;
	case SK_D11: if (stage == ST_ADV) om_add(d, BB_EN_LE, 2, 0x0100); break;
	case SK_D13:
		if (stage != ST_UP) {		/* E1 at once, in the command's own context */
			om_add(d, BB_EN_TIMER, 2, 0x0004);
			om_add(d, EB_TIMER2, 2, 0x0002);
			d->add[d->na++] = (struct wr){ BB_RING_LOCK, 1, 1 };
			d->add[d->na++] = (struct wr){ BB_RING_RD, 1, 0 };
			d->add[d->na++] = (struct wr){ BB_RING_WR, 1, 4 };
			d->add[d->na++] = (struct wr){ BB_RING_LEAD, 1, 2 };
			d->add[d->na++] = (struct wr){ BB_RING_LOCK, 1, 0 };
			d->add[d->na++] = (struct wr){ BB_EN_RING, 2, 1 };
		}
		break;
	default:
		break;
	}
}

static int wr_eq(const struct wr *x, const struct wr *y)
{
	return x->a == y->a && x->w == y->w && (x->v == W_ANY || y->v == W_ANY || x->v == y->v);
}

/* the skipped run's writes are the baseline's less the omitted ones (in order), then the added
 * ones: 1 if so; else why */
static int diff_writes(const struct run *b, const struct run *s, uint32_t stage,
		       const struct want_diff *d, char *why, size_t nwhy)
{
	uint32_t i, j = 0, u = 0, x;

	for (i = 0; i < b->n[stage]; i++) {
		if (j < s->n[stage] && wr_eq(&b->w[stage][i], &s->w[stage][j])) {
			j++;
			continue;
		}
		if (u < d->no && wr_eq(&b->w[stage][i], &d->om[u])) {
			u++;
			continue;
		}
		snprintf(why, nwhy, "baseline write %u (%#x/%u = %#x) %s", i, b->w[stage][i].a,
			 b->w[stage][i].w, b->w[stage][i].v, j < s->n[stage] ? "differs" : "is missing");
		return 0;
	}
	for (x = 0; x < d->na; x++, j++)
		if (j >= s->n[stage] || !wr_eq(&d->add[x], &s->w[stage][j])) {
			snprintf(why, nwhy, "added write %u (%#x/%u) not found", x, d->add[x].a,
				 d->add[x].w);
			return 0;
		}
	if (u != d->no || j != s->n[stage]) {
		snprintf(why, nwhy, "%u of %u omitted writes seen, %u extra writes in the run", u, d->no,
			 s->n[stage] - j);
		return 0;
	}
	return 1;
}

static void t_skip_rows(void)
{
	static const struct {
		uint32_t row, min, max;
	} waits[] = { { SK_C17, 6, 8 }, { SK_C22, 100, 102 }, { SK_C25, 8, 10 }, { SK_C11, 14, 18 } };
	char why[200], all[200];
	struct want_diff d;
	uint32_t k, s, i, ok, n_om;
	int good;

	printf("== ablation: each skippable row left out alone, then all together\n");
	check(SK_N == 27, "%u skippable rows in the table", (unsigned)SK_N);
	for (k = 0, good = 1; k < SK_N; k++) {
		for (i = 0; i < k; i++)
			good &= strcmp(ctrl_skip_tab[i].id, ctrl_skip_tab[k].id) != 0;
		good &= ctrl_skip_tab[k].id && ctrl_skip_tab[k].step && ctrl_skip_tab[k].what &&
			strlen(ctrl_skip_tab[k].what) > 8;
	}
	check(good, "every row has a unique ID, a step and a text");
	run_one(0, &base_run);
	check(base_run.ok && base_run.logged && base_run.st_ok && base_run.st_off && !base_run.model &&
	      base_run.events >= 3 && base_run.windows >= 40 && !base_run.bad && base_run.timer_w >= 4,
	      "baseline: replies, %u events, %u windows, STATUS skip=-, model clean; %u writes of the "
	      "bring up, %u of ADV, %u of SCAN", base_run.events, base_run.windows, base_run.n[ST_UP],
	      base_run.n[ST_ADV], base_run.n[ST_SCAN]);
	for (k = 0; k < SK_N; k++) {
		run_one(ctrl_skip_tab[k].id, &one_run);
		ok = 1;
		why[0] = 0;
		for (s = 0; s < 3 && ok; s++) {
			row_expect(k, s, &d);
			n_om = d.no;
			ok = diff_writes(&base_run, &one_run, s, &d, why, sizeof(why));
			if (!ok)
				snprintf(why + strlen(why), sizeof(why) - strlen(why), " (stage %u, %u omitted)",
					 s, n_om);
		}
		check(ok, "%s skipped (%s): exactly its writes omitted in the bring up, ADV and SCAN%s%s",
		      ctrl_skip_tab[k].id, ctrl_skip_tab[k].step, why[0] ? ": " : "", why);
		check(one_run.ok && one_run.logged && one_run.st_ok && one_run.st_off && !one_run.model &&
		      one_run.events >= 3 && one_run.windows >= 40 && !one_run.bad,
		      "%s skipped: replies rc=1 with skip=%s, log line, STATUS, %u events, %u windows, "
		      "model clean, the set gone after STOP", ctrl_skip_tab[k].id, ctrl_skip_tab[k].id,
		      one_run.events, one_run.windows);
		if (k == SK_D13)
			check(one_run.timer_w == 0, "D13 skipped: no write of timer 2 or its compare "
			      "register (%u)", one_run.timer_w);
		for (i = 0; i < sizeof(waits) / sizeof(waits[0]); i++)
			if (waits[i].row == k)
				check(base_run.tick_up - one_run.tick_up >= waits[i].min &&
				      base_run.tick_up - one_run.tick_up <= waits[i].max,
				      "%s skipped: the bring up is %u ticks shorter (expected %u..%u)",
				      ctrl_skip_tab[k].id, base_run.tick_up - one_run.tick_up,
				      waits[i].min, waits[i].max);
	}
	/* all of them at once */
	for (k = 0, all[0] = 0; k < SK_N; k++) {
		snprintf(all + strlen(all), sizeof(all) - strlen(all), "%s%s", k ? "," : "",
			 ctrl_skip_tab[k].id);
	}
	run_one(all, &all_run);
	check(all_run.ok && all_run.logged && all_run.st_ok && all_run.st_off && !all_run.model &&
	      all_run.events >= 3 && all_run.windows >= 40 && !all_run.bad && all_run.timer_w == 0 &&
	      all_run.n[ST_UP] + 50U < base_run.n[ST_UP],
	      "all %u rows skipped together: replies, %u events, %u windows, model clean; %u writes "
	      "in the bring up instead of %u", (unsigned)SK_N, all_run.events, all_run.windows,
	      all_run.n[ST_UP], base_run.n[ST_UP]);
	session_reset();
	cmd("START skip=d13,b4,C11");
	check(!strncmp(reply, "@@OWN start rc=1 ", 17) && !strcmp(field(reply, "skip"), "B4,C11,D13"),
	      "lower case IDs, any order: the set is shown in table order: %s", field(reply, "skip"));
	cmd("START skip=C8");
	check(!strcmp(reply, "@@ERR own on") && ctrl_skip_bits == (1U << SK_B4 | 1U << SK_C11 | 1U << SK_D13),
	      "START while on: refused, the set in force unchanged");
	cmd("STOP");
	check(ctrl_skip_bits == 0, "STOP clears the set");
	session_reset();
}

static void t_skip_refusals(void)
{
	/* never skippable: RF power block C26..C31, M7 enables off, M8 ring, M9 handler, M2 clock and
	 * reset pulse, the RF list, the N rows of every table, rows the code does not have */
	static const char *const bad[] = {
		"C26", "C27", "C28", "C29", "C30", "C31", "M7", "M8", "M9", "M2", "M19", "B1", "B2",
		"B3", "B5", "B7", "B10", "B11", "B12", "B14", "B21", "B0", "C1", "C2", "C4", "C5",
		"C6", "C7", "C9", "C12", "C18", "C19", "C20", "C21", "C23", "C24", "C34", "C35",
		"C37", "D4", "D6", "D7", "D8", "D12", "E1", "E2", "A1", "FOO", "B4X", "B", "4", "BBBBBBBBB",
	};
	char line[100], want[40];
	uint32_t i, ok = 1, k;
	const char *p;

	printf("== ablation: IDs that are unknown or not skippable are refused before any hardware access\n");
	session_reset();
	recording = 1;
	for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		snprintf(line, sizeof(line), "START skip=%s", bad[i]);
		snprintf(want, sizeof(want), "@@ERR own skip %.7s", bad[i]);
		cmd(line);
		if (strcmp(reply, want) || rec_n || (clk2 & CLK2_BB_CLOCK) || ctrl_skip_bits) {
			printf("     \"%s\" -> %s (%u accesses)\n", line, reply, rec_n);
			ok = 0;
		}
	}
	check(ok, "%u IDs refused with @@ERR own skip <ID>: no register access, no state change",
	      (unsigned)i);
	cmd("START skip=B4,C26");
	check(!strcmp(reply, "@@ERR own skip C26") && !rec_n && radio_off(),
	      "a good ID before a bad one: the whole line refused: %s", reply);
	cmd("START skip=");
	check(!strcmp(reply, "@@ERR args OWN") && !rec_n, "START skip= (empty): %s", reply);
	cmd("START skip=B4,");
	check(!strcmp(reply, "@@ERR own skip -") && !rec_n, "an empty ID at the end: %s", reply);
	cmd("START skip=,B4");
	check(!strcmp(reply, "@@ERR own skip -") && !rec_n, "an empty ID at the start: %s", reply);
	cmd("START skip=B4,,C8");
	check(!strcmp(reply, "@@ERR own skip -") && !rec_n, "an empty ID in the middle: %s", reply);
	cmd("START skip=B4 C8");
	check(!strcmp(reply, "@@ERR own skip B4 C8") && !rec_n, "a space in the list: %s", reply);
	cmd("START B4");
	check(!strcmp(reply, "@@ERR args OWN") && !rec_n, "START B4 (no skip=): %s", reply);
	cmd("START skip");
	check(!strcmp(reply, "@@ERR args OWN") && !rec_n, "START skip (no =): %s", reply);
	recording = 0;
	/* STEPS */
	session_reset();
	cmd("STEPS");
	check(!strcmp(reply, "@@OWN steps n=27"), "STEPS: %s", reply);
	for (k = 0, ok = 1, p = logbuf; k < SK_N; k++) {
		snprintf(line, sizeof(line), "@@OWNSTEP id=%s step=%s what=%s\n", ctrl_skip_tab[k].id,
			 ctrl_skip_tab[k].step, ctrl_skip_tab[k].what);
		p = strstr(p, line);
		if (!p) {
			printf("     missing or out of order: %s", line);
			ok = 0;
			break;
		}
		p += strlen(line);
	}
	check(ok, "STEPS: one line per skippable row, in table order, with its step and text");
	cmd("STEPS x");
	check(!strcmp(reply, "@@ERR args OWN"), "STEPS x: %s", reply);
	check(!own_radio_on() && radio_off(), "STEPS touches no hardware");
	session_reset();
}

/* ---- the link (plan 20 M4.1) ------------------------------------------------------------------ */

static uint32_t count_lines(const char *prefix)
{
	const char *p = logbuf;
	uint32_t n = 0;

	while ((p = strstr(p, prefix)) != 0) {
		n++;
		p++;
	}
	return n;
}

/* the n-th PDU (from 0) the central received with this LL control opcode, or 0 */
static const struct crx *cen_rx_op(int op, uint32_t nth)
{
	uint32_t i;

	for (i = 0; i < cen.nrx; i++)
		if (cen.rx[i].llid == 3 && cen.rx[i].len && cen.rx[i].b[0] == op && !nth--)
			return &cen.rx[i];
	return 0;
}

/* the event in which the hardware stored the central's control PDU op, -1 none */
static long cen_req_evt(int op)
{
	uint32_t i;

	for (i = 0; i < cen.nreq; i++)
		if (cen.req[i].op == op)
			return (long)cen.req[i].evt;
	return -1;
}

static void hex_of(const struct crx *r, char *b)
{
	int i;

	b[0] = 0;
	for (i = 0; r && i < r->len && i < 32; i++)
		sprintf(b + 2 * i, "%02x", r->b[i]);
}

/* the request's answer (the nth with that opcode) came in the event after the one that
 * carried the request */
static int answered_nth(int req_op, int rsp_op, uint32_t nth, const char *want_hex)
{
	const struct crx *r = cen_rx_op(rsp_op, nth);
	long e = cen_req_evt(req_op);
	char h[80];

	hex_of(r, h);
	if (!r || e < 0 || (long)r->evt != e + 1 || strcmp(h, want_hex)) {
		printf("     request 0x%02x stored in event %ld; answer 0x%02x %s in event %ld (want %s)\n",
		       req_op, e, rsp_op, r ? h : "none", r ? (long)r->evt : -1L, want_hex);
		return 0;
	}
	return 1;
}

static int answered(int req_op, int rsp_op, const char *want_hex)
{
	return answered_nth(req_op, rsp_op, 0, want_hex);
}

/* heard events whose ring entry is not on the channel of the test's own CSA #1 (the
 * central's) or not a data channel */
static uint32_t bad_channels(void)
{
	uint32_t i, bad = 0;

	for (i = 0; i < cen.nev && i < CEN_EVN; i++) {
		const struct cev *e = &cen.ev[i];

		if (e->heard && (((e->h0 >> 8) & 0x7FU) != e->ch || e->ch > 36))
			bad++;
	}
	return bad;
}

static void build_wants_link(void)
{
	want_n = 0;
	want(BB_ST_LE, 2, 0x0100, "0x4F0164 written back");
	want(BB_EN_LE, 2, 0x0000, "0x4F0124 bit 8 cleared");
	want(EB_CONN_AA, 4, 0x5A3C96E1U, "3.3 row 6 access address");
	want(EB_CONN_CRC, 1, 0x5A, "3.3 row 7 CRC init");
	want(EB_CONN_CRC + 1U, 1, 0x1B, "CRC init");
	want(EB_CONN_CRC + 2U, 1, 0x2C, "CRC init");
	want(BB_EN_LEC, 2, 0x0004, "3.4 step 2 anchor enable");
	want(BB_LE_LINK0, 2, 0x0001, "0x4F0A80 = 1");
	want(BB_LE_LINK0 + 0xEU, 2, 0x0014, "0x4F0A8E = 20");
	want(BB_LE_LINK0 + 6U, 2, 0x0064, "0x4F0A86 = 100");
	want(BB_EN_LEC, 2, 0x000C, "bit 3");
	want(BB_EN_LEC, 2, 0x000D, "bit 0");
	want(BB_EN_LEC, 2, 0x000F, "bit 1");
	want(BB_EN_LEC, 2, 0x002F, "bit 5");
	want(0x004F0208U, 2, 1, "3.4 step 3 TX flags");
	want(0x004F020AU, 2, 1, "TX flags");
	want(0x004F11B6U, 2, 0, "TX lengths");
	want(0x004F11BEU, 2, 0, "TX lengths");
	want(0x004F0404U, 2, 1, "RX flags");
	want(0x004F0406U, 2, 1, "RX flags");
	want(0x004F1230U, 2, 0, "RX descriptor +4");
	want(0x004F1232U, 2, 0, "RX descriptor +6");
	want(0x004F020CU, 2, 0, "TX command");
	want(0x004F020EU, 2, 1, "next buffer");
	want(0x004F122CU, 2, CTRL_POOL_RX, "RX buffer offset");
	want(0x004F122EU, 2, 0x90FF, "RX descriptor +2");
	want(0x004F1230U, 2, 1, "RX descriptor +4");
	want(0x004F0404U, 2, 0, "RX armed");
	want(0x004F0406U, 2, 0, "RX armed");
	want(0x004F0102U, 2, 0x00C0, "3.4 step 4");
	want(0x004F0102U, 2, 0x00D6, "slot enables");
	want(0x004F0A82U, 2, 0x0037, "3.4 step 5 TX power");
}

/* every write of phase l against the link phase of BBLib2's connection trace; RamBase
 * offsets and the padding of the ring apart (checked against our own values and the
 * padding rule) */
static void check_expected_link(void)
{
	uint32_t i, bad = 0, n = 0, own_ok = 1, pads = 0, leads = 0;

	for (i = 0; i < rec_n; i++) {
		const struct acc *r = &rec[i];

		if (r->rw != 'W' || r->a < BB_LO || r->a >= BB_LO + BB_N || r->phase != 'l')
			continue;
		n++;
		if (r->a == 0x004F122CU) {
			own_ok &= r->v == CTRL_POOL_RX;
			continue;
		}
		if (r->a == 0x004F11B4U || r->a == 0x004F11BCU) {
			own_ok &= r->v == CTRL_POOL_TX + (r->a == 0x004F11BCU ? CTRL_POOL_TX_N : 0);
			continue;
		}
		if (r->a >= RING_LO && r->a < RING_HI && !((r->a - RING_LO) % 4U) &&
		    (r->v & 0x8FU) == 0x01U && r->v != 0x2B01U && r->v != 0x0701U) {
			pads++;
			continue;
		}
		leads += r->a >= RING_LO && r->a < RING_HI && r->v == 0x2B01U;
		if (!expected('l', r->a, r->w, r->v) && bad++ < 8)
			printf("     write l %#08x/%u = %#x is not in the connection trace\n", r->a, r->w,
			       r->v);
	}
	check(!bad && n > 400 && leads > 10, "%u writes of the link each found in BBLib2's connection "
	      "trace (%u not found; %u padding entries left to the rule)", n, bad, pads);
	check(own_ok, "the RX buffer offset and the TX buffer offsets (RamBase relative, not in the "
	      "list) are our buffers");
}

static void t_link_csa(void)
{
	uint8_t map[5];
	uint32_t i, k, hop, a, b, la, lb, ok = 1, n = 0;

	printf("== channel selection algorithm 1: ctrl_csa1 against the test's own\n");
	for (i = 0; i < 2000; i++) {
		rnd ^= rnd << 13;
		rnd ^= rnd >> 17;
		rnd ^= rnd << 5;
		for (k = 0; k < 5; k++)
			map[k] = (uint8_t)(rnd >> (5 * k));
		map[4] &= 0x1F;
		map[i % 5] |= 0x81;	/* at least two channels */
		hop = 5U + i % 12U;
		la = lb = 0;
		for (k = 0; k < 80; k++) {
			a = ctrl_csa1(&la, hop, map);
			b = t_csa1(&lb, hop, map);
			ok &= a == b && la == lb && a <= 36 && (map[a / 8] & (1U << (a % 8)));
			n++;
		}
	}
	la = 0;
	memset(map, 0xFF, 4);
	map[4] = 0x1F;
	a = ctrl_csa1(&la, 7, map);
	check(ok && a == 7, "%u channels for 2000 maps and hops 5..16 equal and used; first channel "
	      "with hop 7 is 7 (as the trace)", n);
}

static void t_link_main(void)
{
	static uint32_t at[400];
	char st[1024], lk[1024];
	uint32_t k, i, inst, bad_ch, ok, e0;
	const struct crx *r;

	printf("== the link (M4.1): BBLib2's emulator scenario (version, feature, length, ATT, update, "
	       "terminate)\n");
	session_reset();
	cen_default(0);
	recording = 1;
	phase = 's';
	cmd("START");
	phase = 'a';
	k = rec_n;
	cmd("ADV 200 conn");
	check(!strncmp(reply, "@@OWN adv rc=1 interval=200 ticks=160 type=0 addr=", 50) &&
	      ufield(reply, "conn") == 1 && mem[BB_LE_TYPE - BB_LO] == 0,
	      "ADV 200 conn: %s; 0x4F0A01 = 0 (ADV_IND)", reply);
	build_wants_adv(0);
	check(find_wants(at, k), "the %u writes of D1..D13 in the recipe's order, type 0", want_n);
	phase = 'r';
	run_for(3000000U);
	check(cen.connected && cen.cis == 1, "the central connected after the second advertising event "
	      "on 37");
	for (k = 0; k < rec_n && rec[k].phase != 'l'; k++)
		;
	build_wants_link();
	check(find_wants(at, k), "the %u writes of the connect path and the link setup in the trace's "
	      "order (3.3, 3.4)", want_n);
	ok = 1;
	for (i = k; i < at[want_n - 1]; i++)
		ok &= rec[i].phase == 'l';
	for (i = at[0]; i <= at[want_n - 1]; i++)
		if (rec[i].rw == 'X')
			ok = 0;		/* all in one handler run */
	check(ok, "the whole setup in the handler run that took the CONNECT_IND");
	check_expected_link();
	check(cen.nev >= 35 && cen.heard == cen.nev && !cen.missed && !cen.bad_dma &&
	      !cen.rx_lost && !cen.runs82_after && !cen.bad85,
	      "%u central events, %u heard, none missed; no advertising entry after the connect, every "
	      "0x85 entry on a data channel with 2001; no buffer outside our block", cen.nev,
	      cen.heard);
	check(cen.ev[0].h0 == 0x0785 && cen.ev[0].a84 == 0x0AED && cen.ev[0].a88 == 0x9800 &&
	      cen.ev[1].a84 == 0x0AAE && cen.ev[1].a88 == 0x9800 && cen.ev[2].a84 == 0x0BD3 &&
	      cen.ev[2].a88 == 0x9000 && cen.ev[0].ch == 7,
	      "event 0 on channel 7 (entry %04x), 0x4F0A84/0x4F0A88 as the trace: event 0 %04x %04x, "
	      "1 %04x %04x, 2 %04x %04x", cen.ev[0].h0, cen.ev[0].a84, cen.ev[0].a88, cen.ev[1].a84,
	      cen.ev[1].a88, cen.ev[2].a84, cen.ev[2].a88);
	inst = cen.upd_instant;
	check(inst > 3 && inst + 2U < cen.nev && cen.ev[inst].a84 == 0x0BD3 &&
	      cen.ev[inst + 1U].a84 == 0x0BC8 && cen.ev[inst + 2U].a84 == 0x0BBD &&
	      cen.ev[inst + 1U].n - cen.ev[inst].n == 40 && cen.ev[inst].n - cen.ev[inst - 1U].n == 24 &&
	      cen.ev[inst].heard && cen.ev[inst + 1U].heard,
	      "the update at its instant %u: the instant event heard 24 counts after the one before, "
	      "the next 40 after it; 0x4F0A84 %04x, %04x, %04x as the trace", inst, cen.ev[inst].a84,
	      cen.ev[inst + 1U].a84, cen.ev[inst + 2U].a84);
	bad_ch = bad_channels();
	check(!bad_ch, "every heard event: the ring's entry on the channel of the test's own CSA #1 "
	      "(%u wrong)", bad_ch);
	for (i = 1, ok = 1; i < cen.nev && i < 40; i++)
		ok &= cen.ev[i].n - cen.ev[i - 1U].n == (i == inst + 1U ? 40U : i > inst ? 40U : 24U);
	check(ok, "events 24 counts apart, 40 after the instant");
	check(answered(0x0C, 0x0C, "0c08ffff4120") && answered(0x08, 0x09, "092000000000000000") &&
	      answered(0x14, 0x15, "15fb004808fb004808"),
	      "answers in the event after the request: LL_VERSION_IND 08 ffff 2041, LL_FEATURE_RSP "
	      "(0x21 & ours 0x24), LL_LENGTH_RSP 251/2120/251/2120");
	r = cen_rx_op(0x0C, 0);
	check(r && r->type == 0 && r->flags == 0x1B0F && r->len == 6 &&
	      (r->off == CTRL_POOL_TX || r->off == CTRL_POOL_TX + CTRL_POOL_TX_N) && r->buf == 0,
	      "the first TX descriptor: type 0, flags 0x1B0F, our buffer, length 6, buffer 0 (after the "
	      "one 0x4F020E names)");
	r = cen_rx_op(0x09, 0);
	check(r && r->buf == 1 && cen_rx_op(0x15, 0) && cen_rx_op(0x15, 0)->buf == 0 &&
	      cen_rx_op(0x15, 0)->flags == 0x1B0F,
	      "buffers alternate 0, 1, 0; LL_LENGTH_RSP still with 27 (in force after its "
	      "acknowledgement)");
	check(!cen_rx_op(0x07, 0) && !cen_rx_op(0x02, 0), "no LL_UNKNOWN_RSP, no LL_TERMINATE_IND of ours");
	status(st, sizeof(st));
	snprintf(lk, sizeof(lk), "%s", last_line("@@OWNLINK "));
	check(ufield(lk, "up") == 0 && ufield(lk, "links") == 1 && !strcmp(field(lk, "reason"), "13") &&
	      !strcmp(field(lk, "why"), "peer") && ufield(lk, "anchors") == cen.heard &&
	      ufield(lk, "missed") == 0 && ufield(lk, "skipped") == 0 && ufield(lk, "trunc") == 0 &&
	      ufield(lk, "stray") == 0 && ufield(lk, "rxdata") == 1 && ufield(lk, "procs") == 4 &&
	      ufield(lk, "tx") == 3 && ufield(lk, "maxtx") == 251 && ufield(lk, "maxrx") == 251 &&
	      ufield(lk, "interval") == 40 && !strcmp(field(lk, "peer"), "12:34:56:78:9a:bc") &&
	      ufield(lk, "pt") == 0 && ufield(lk, "rxbad") == 0 && ufield(lk, "lost") == 0,
	      "%s", lk);
	check(strstr(logbuf, "@@OWNCONN up t=") && strstr(logbuf, " peer=12:34:56:78:9a:bc pt=0 "
	      "interval=24 latency=0 timeout=200 win=2 offset=12 hop=7 sca=5 chans=37") &&
	      strstr(logbuf, "@@OWNCONN down t=") && strstr(logbuf, " reason=13 why=peer ") &&
	      strstr(logbuf, "own: link up with 12:34:56:78:9a:bc (public)") &&
	      strstr(logbuf, "own: link down, reason 0x13 (peer)"),
	      "the up and down reports and log lines");
	check(strstr(logbuf, "@@OWNDATA ") && strstr(logbuf, " llid=2 len=7 data=0300040002f700") &&
	      strstr(logbuf, "dir=rx pdu=0c09ffff3412") && strstr(logbuf, "dir=tx pdu=0c08ffff4120") &&
	      strstr(logbuf, "dir=rx pdu=00"), "@@OWNDATA (the ATT request) and @@OWNLL both ways");
	e0 = (uint32_t)cen_req_evt(0x00);
	check(e0 + 8U == inst, "the update PDU stored in event %u, instant %u", e0, inst);
	check(ufield(st, "on") == 1 && ufield(st, "adv") == 0 && ufield(st, "late") == 0 &&
	      ufield(st, "none") == 0 && ufield(st, "slot") > 0 && ufield(st, "lec") > 60,
	      "STATUS after the link: radio on, not advertising, late %lu, slot %lu, lec %lu",
	      ufield(st, "late"), ufield(st, "slot"), ufield(st, "lec"));
	check(!mdl.gated && !mdl.rf_after && !mdl.isr_logs && !mdl.status_writes && !mdl.unknown &&
	      mdl.dcache > 3 && !chk.stale && !chk.bad_h1,
	      "no gated or RF access, the handler silent, no status write but the LE ones, the D cache "
	      "kept (%u), no stale ring entry, every event entry with its second halfword",
	      mdl.dcache);
	check(mdl.isr_acc_max <= 120U && ufield(st, "irqmax") < 400,
	      "the handler: at most %u register accesses per run (the connect, limit 120), irqmax %lu "
	      "us in the model", mdl.isr_acc_max, ufield(st, "irqmax"));
	cmd("STOP");
	recording = 0;
	session_reset();
}

static void t_link_procs(void)
{
	char lk[1024], h[80];
	uint32_t i, inst, ok, bad_ch;
	const struct crx *r;

	printf("== LL control: channel map at its instant, ping, an unknown opcode, a wrong length\n");
	session_reset();
	cen_default("idle:3,chmap:00fcffff1f,idle:14,ping,idle:3,unknownop,idle:3,badlen,idle:3,"
		    "terminate");
	cmd("START");
	cmd("ADV 100 conn");
	run_for(2500000U);
	inst = cen.chm_instant;
	for (i = inst, ok = 1; i < cen.nev; i++)
		ok &= cen.ev[i].ch >= 10;
	bad_ch = bad_channels();
	check(cen.heard == cen.nev && cen.nev > 25 && !bad_ch && ok && inst == 11 &&
	      cen.ev[inst - 1U].heard && cen.ev[inst].heard,
	      "%u events all heard; the map 00fcffff1f from instant %u: every channel 10..36 and as "
	      "the test's CSA #1", cen.nev, inst);
	check(answered(0x12, 0x13, "13") && answered(0x1F, 0x07, "071f") &&
	      answered_nth(0x0C, 0x07, 1, "070c"), "LL_PING_RSP, LL_UNKNOWN_RSP 1f, LL_UNKNOWN_RSP 0c for a "
	      "version PDU 3 bytes long; each in the event after");
	status(lk, sizeof(lk));
	snprintf(lk, sizeof(lk), "%s", last_line("@@OWNLINK "));
	check(!strcmp(field(lk, "reason"), "13") && ufield(lk, "procs") == 2 && ufield(lk, "chans") == 27,
	      "%s", lk);
	cmd("STOP");

	printf("== two connection updates, the second received in the first one's instant event\n");
	session_reset();
	cen_default("idle:3,update:40:3:2,idle:7,update:16,idle:30,terminate");
	cmd("START");
	cmd("ADV 100 conn");
	run_for(3500000U);
	for (i = 1, ok = 1; i < cen.nev; i++)
		ok &= cen.ev[i].n - cen.ev[i - 1U].n == (i < 11U ? 24U : i == 11U ? 27U : i < 20U ? 40U : 16U) ||
		      (i == 11U && cen.ev[i].n - cen.ev[i - 1U].n == 28U);
	status(lk, sizeof(lk));
	snprintf(lk, sizeof(lk), "%s", last_line("@@OWNLINK "));
	check(cen.heard == cen.nev && cen.nev > 40 && ok && cen_req_evt(0x00) == 3 &&
	      !strcmp(field(lk, "reason"), "13") && ufield(lk, "interval") == 16 && ufield(lk, "procs") == 2,
	      "%u events all heard: 24 counts apart, the first instant (event 11) after the window "
	      "offset 3, 40 to the second instant (event 19), then 16; %s", cen.nev, lk);
	cmd("STOP");

	printf("== LL_ENC_REQ refused: LL_REJECT_EXT_IND or LL_REJECT_IND, Unsupported Remote Feature\n");
	session_reset();
	cen_default("idle:3,feature:25,idle:2,enc,idle:4,terminate");
	cmd("START");
	cmd("ADV 100 conn");
	run_for(1500000U);
	hex_of(cen_rx_op(0x09, 0), h);
	check(answered(0x03, 0x11, "11031a") && !strcmp(h, "092400000000000000"),
	      "the central has Extended Reject Indication (0x25): LL_FEATURE_RSP 24, then "
	      "LL_REJECT_EXT_IND 03 1a in the event after the LL_ENC_REQ");
	cmd("STOP");
	session_reset();
	cen_default("idle:3,feature,idle:2,enc,idle:4,terminate");
	cmd("START");
	cmd("ADV 100 conn");
	run_for(1500000U);
	check(answered(0x03, 0x0D, "0d1a"), "without it (0x21): LL_REJECT_IND 1a");
	cmd("STOP");
	session_reset();
	cen_default("idle:3,enc,idle:4,terminate");
	cmd("START");
	cmd("ADV 100 conn");
	run_for(1500000U);
	check(answered(0x03, 0x0D, "0d1a") && !cen.missed, "no feature exchange first: LL_REJECT_IND 1a");
	cmd("STOP");

	printf("== data length: 251 both ways, then 0xFB0F and three entries per event; data PDUs\n");
	session_reset();
	cen_default("idle:3,length,idle:3,ping,idle:2,mtu,idle:1,data:0b0004000a0300,cont:01020304,"
		    "idle:3,terminate");
	cmd("START");
	cmd("ADV 100 conn");
	run_for(2000000U);
	r = cen_rx_op(0x13, 0);
	check(r && r->flags == 0xFB0F && cen_rx_op(0x15, 0) && cen_rx_op(0x15, 0)->flags == 0x1B0F,
	      "LL_LENGTH_RSP with 0x1B0F, the LL_PING_RSP after it with 0xFB0F");
	status(lk, sizeof(lk));
	snprintf(lk, sizeof(lk), "%s", last_line("@@OWNLINK "));
	check(cen.heard == cen.nev && cen.run85[3] > 4 && cen.run85[2] > 2 && !cen.run85[1] &&
	      ufield(lk, "maxtx") == 251 && ufield(lk, "maxrx") == 251 && ufield(lk, "rxdata") == 3,
	      "every event heard; runs of 0x85 entries: %u of 2 (before), %u of 3 (after the length "
	      "update); %s", cen.run85[2], cen.run85[3], lk);
	check(count_lines("@@OWNDATA ") == 3 && strstr(logbuf, " llid=2 len=7 data=0300040002f700") &&
	      strstr(logbuf, " llid=2 len=7 data=0b0004000a0300") &&
	      strstr(logbuf, " llid=1 len=4 data=01020304"),
	      "three data PDUs reported: LLID 2, 2, 1 with their bytes");
	cmd("STOP");
	session_reset();
}

static void t_link_supervision(void)
{
	char lk[1024];
	uint64_t t_last;
	uint32_t i;

	printf("== supervision: a silent central\n");
	session_reset();
	cen_default("idle:3,version,idle:3,silence");
	cmd("START");
	cmd("ADV 100 conn");
	run_for(4000000U);
	for (i = cen.nev, t_last = 0; i-- > 0;)
		if (cen.ev[i].heard) {
			t_last = cen.ev[i].t;
			break;
		}
	status(lk, sizeof(lk));
	snprintf(lk, sizeof(lk), "%s", last_line("@@OWNLINK "));
	check(!strcmp(field(lk, "reason"), "08") && !strcmp(field(lk, "why"), "sup_sw") &&
	      ufield(lk, "up") == 0 && !cen.sto_fired,
	      "the hardware count at 10 ms per unit (8 s): our own timeout ends it, reason 08 why sup_sw");
	check(strstr(logbuf, "@@OWNCONN down") && t_last, "the last heard event at %lu ms",
	      (unsigned long)(t_last / 1000U));
	cmd("STOP");

	session_reset();
	cen_default("idle:3,version,idle:3,silence");
	cen.sto_unit_us = 1250;
	cmd("START");
	cmd("ADV 100 conn");
	run_for(2500000U);
	status(lk, sizeof(lk));
	snprintf(lk, sizeof(lk), "%s", last_line("@@OWNLINK "));
	check(!strcmp(field(lk, "reason"), "08") && !strcmp(field(lk, "why"), "sup_hw") &&
	      cen.sto_fired == 1, "at 1.25 ms per unit (1 s): 0x4F0154 bit 3 ends it, reason 08 why sup_hw");
	cmd("STOP");

	session_reset();
	cen_default("silence");
	cmd("START");
	cmd("ADV 100 conn");
	run_for(1500000U);
	status(lk, sizeof(lk));
	snprintf(lk, sizeof(lk), "%s", last_line("@@OWNLINK "));
	check(!strcmp(field(lk, "reason"), "3e") && ufield(lk, "anchors") == 0 && ufield(lk, "up") == 0,
	      "a central that never sends: not established, reason 3e (%s)", field(lk, "why"));
	cmd("STOP");
	session_reset();
}

static void t_link_cycles(void)
{
	char st[1024], lk[1024];
	uint32_t c, ok = 1;

	printf("== OWN DISCONNECT, then connectable advertising again: three links in a row\n");
	session_reset();
	cmd("START");
	cmd("DISCONNECT");
	check(!strcmp(reply, "@@ERR own nolink"), "DISCONNECT without a link: %s", reply);
	for (c = 0; c < 3; c++) {
		cen_default("idle:1000");
		cen.adv_event = 1;
		cmd("ADV 200 conn");
		ok &= !strncmp(reply, "@@OWN adv rc=1 ", 15);
		run_for(800000U);
		ok &= ctrl_link_state() == CTRL_LINK_UP;
		cmd("ADV 200 conn");
		ok &= !strcmp(reply, "@@ERR own link");
		cmd("SCAN 10 10");
		ok &= !strcmp(reply, "@@ERR own link");
		cmd("DISCONNECT");
		ok &= !strcmp(reply, "@@OWN disconnect rc=1");
		run_for(300000U);
		status(st, sizeof(st));
		snprintf(lk, sizeof(lk), "%s", last_line("@@OWNLINK "));
		ok &= ufield(lk, "up") == 0 && !strcmp(field(lk, "reason"), "16") &&
		      !strcmp(field(lk, "why"), "local") && ufield(lk, "links") == c + 1U && cen.stopped &&
		      cen_rx_op(0x02, 0) && cen_rx_op(0x02, 0)->b[1] == 0x13 && ufield(st, "adv") == 0;
		if (!ok)
			printf("     cycle %u: %s\n", c, lk);
	}
	check(ok, "three times: link up, ADV and SCAN refused while it is up, DISCONNECT sends "
	      "LL_TERMINATE_IND 13, acknowledged, link down reason 16 why local");
	cmd("DISCONNECT");
	check(!strcmp(reply, "@@ERR own nolink"), "DISCONNECT after it: %s", reply);
	cmd("ADV 200 conn x");
	check(!strcmp(reply, "@@ERR args OWN"), "ADV 200 conn x: %s", reply);
	cmd("ADV 200 connx");
	check(!strcmp(reply, "@@ERR args OWN"), "ADV 200 connx: %s", reply);
	cmd("STOP");
	cmd("DISCONNECT");
	check(!strcmp(reply, "@@ERR own off"), "DISCONNECT while off: %s", reply);
	session_reset();
	cen_default("idle:1000");
	cmd("START");
	cmd("ADV 200 conn");
	run_for(800000U);
	ok = ctrl_link_state() == CTRL_LINK_UP;
	cmd("STOP");
	status(st, sizeof(st));
	snprintf(lk, sizeof(lk), "%s", last_line("@@OWNLINK "));
	check(ok && radio_off() && ufield(lk, "up") == 0 && !strcmp(field(lk, "why"), "stop") &&
	      ufield(lk, "anchors") > 10, "STOP while the link is up: radio off, %s", lk);
	session_reset();
	cen_default("idle:1000");
	cmd("START");
	cmd("ADV 200 conn");
	run_for(800000U);
	own_stop("update mode");
	check(radio_off() && ctrl_link_state() == CTRL_LINK_OFF && strstr(logbuf, "own: radio off (update "
	      "mode)"), "own_stop (update mode) while the link is up: radio off, the link gone");
	session_reset();
}

static void t_link_refused(void)
{
	static const char *const what[] = { "", "hop", "interval", "map", "timeout", "window" };
	char lk[1024];
	uint32_t t, ok = 1;

	printf("== CONNECT_IND out of range: refused silently, advertising goes on\n");
	for (t = 1; t <= 5; t++) {
		session_reset();
		cen_default("idle:3,version,idle:3,terminate");
		cen.tweak = (int)t;
		cmd("START");
		cmd("ADV 100 conn");
		run_for(1500000U);
		status(lk, sizeof(lk));
		snprintf(lk, sizeof(lk), "%s", last_line("@@OWNLINK "));
		ok &= strstr(logbuf, "@@OWNCONN refused t=") && !strcmp(field(last_line("@@OWNCONN refused"), "field"), what[t]) &&
		      cen.cis == 2 && ufield(lk, "refused") == 1 && ufield(lk, "links") == 1 &&
		      !strcmp(field(lk, "reason"), "13") && cen.heard > 5;
		if (!ok)
			printf("     %s: %s\n", what[t], lk);
		cmd("STOP");
	}
	check(ok, "hop 4, interval 5, one channel, timeout too short, window 0: each refused with its "
	      "field, the next CONNECT_IND taken");
	session_reset();
}

static void t_link_timing(void)
{
	static const struct {
		uint32_t interval, off, size, anchor;
		int drift;
		uint32_t s;
	} ses[] = {
		{ 24, 12, 2, 300, -150, 30 }, { 24, 12, 2, 1000, 150, 30 }, { 6, 4, 1, 100, -100, 20 },
		{ 6, 0, 1, 200, 50, 10 }, { 40, 2, 3, 2000, 40, 20 }, { 800, 100, 8, 5000, -20, 20 },
	};
	char lk[1024];
	uint32_t k;

	printf("== timing: drift, short and long intervals, small window offsets\n");
	for (k = 0; k < sizeof(ses) / sizeof(ses[0]); k++) {
		session_reset();
		cen_default("idle:60000");
		cen.interval = ses[k].interval;
		cen.win_off = ses[k].off;
		cen.win_size = ses[k].size;
		cen.anchor_off = ses[k].anchor;
		cen.drift_ppm = ses[k].drift;
		cen.timeout = ses[k].interval * 8U > 3200 ? 3200 : ses[k].interval * 8U < 100 ? 100 :
			      ses[k].interval * 8U;
		irq_jitter_us = 300;
		cmd("START");
		cmd("ADV 100 conn");
		run_for((uint64_t)ses[k].s * 1000000U);
		status(lk, sizeof(lk));
		snprintf(lk, sizeof(lk), "%s", last_line("@@OWNLINK "));
		check(ufield(lk, "up") == 1 && cen.nev > 5 && cen.heard + 3U >= cen.nev &&
		      cen.heard == ufield(lk, "anchors") && !cen.bad85 && !cen.a84_in_event &&
		      !chk.stale && ufield(lk, "stray") == 0 && !mdl.gated && !mdl.isr_logs,
		      "interval %u, offset %u, window %u, anchor %u us into it, drift %d ppm, %u s: %u "
		      "events, %u heard; missed %lu skipped %lu trunc %lu; 0x4F0A84 never written in an "
		      "exchange", ses[k].interval, ses[k].off, ses[k].size, ses[k].anchor, ses[k].drift,
		      ses[k].s, cen.nev, cen.heard, ufield(lk, "missed"), ufield(lk, "skipped"),
		      ufield(lk, "trunc"));
		cmd("STOP");
	}
	session_reset();
}

/* BBLib2's receive window per event (test/ctrl-window.txt, made by
 * test/ctrl_window.py from the emulator): every anchor place in a count,
 * intervals 10 to 80, five clock accuracies, missed events; our planner must
 * write the same 0x4F0A84 and 0x4F0A88 and start the 0x85 entries in the
 * same count (m4-plan.md 9.2) */
static void t_link_window(const char *exp_path)
{
	static struct { uint32_t ev, a84, a88; int first; } row[128];
	char path[600], line[200], script[160], bad[400];
	const char *sl = strrchr(exp_path, '/');
	unsigned iv, sca, an, wo, ev, a84, a88;
	int first, more = 1;
	uint32_t nrow = 0, ncase = 0, nbad = 0, nev = 0, i, last;
	FILE *f;

	printf("== the receive window of each event as BBLib2 places it (ctrl-window.txt)\n");
	snprintf(path, sizeof(path), "%.*sctrl-window.txt", sl ? (int)(sl - exp_path + 1) : 0, exp_path);
	f = fopen(path, "r");
	check(f != 0, "read %s", path);
	if (!f)
		return;
	bad[0] = 0;
	iv = sca = an = wo = 0;
	while (more) {
		more = fgets(line, sizeof(line), f) != 0;
		if (more && line[0] == '#')
			continue;
		if (more && sscanf(line, "%u 0x%x 0x%x %d", &ev, &a84, &a88, &first) == 4 &&
		    strncmp(line, "case", 4)) {
			if (nrow < sizeof(row) / sizeof(row[0])) {
				row[nrow].ev = ev;
				row[nrow].a84 = a84;
				row[nrow].a88 = a88;
				row[nrow].first = first;
				nrow++;
			}
			continue;
		}
		if (nrow) {		/* run the case read so far */
			last = row[nrow - 1U].ev;
			session_reset();
			cen_default(script);
			cen.interval = iv;
			cen.sca = sca;
			cen.anchor_off = an;
			cen.win_off = wo;
			cen.timeout = 600;
			cmd("START");
			cmd("ADV 100 conn");
			run_for(400000U + (uint64_t)(last + 3U + cen.win_off) * iv * CTRL_TICK_US);
			cmd("STOP");
			ncase++;
			for (i = 0; i < nrow; i++) {
				const struct cev *e = row[i].ev < CEN_EVN ? &cen.ev[row[i].ev] : 0;

				nev++;
				if (e && row[i].ev < cen.nev && e->a84 == row[i].a84 && e->a88 == row[i].a88 &&
				    e->first == row[i].first)
					continue;
				if (!nbad++)
					snprintf(bad, sizeof(bad), "interval %u, sca %u, anchor %u, %s: event %u "
						 "ours %04x %04x %d, BBLib2's %04x %04x %d", iv, sca, an, script,
						 row[i].ev, e ? e->a84 : 0U, e ? e->a88 : 0U, e ? e->first : 9,
						 row[i].a84, row[i].a88, row[i].first);
				if (verbose)
					printf("     differs: interval %u sca %u anchor %u %s event %u: ours %04x "
					       "%04x %d, BBLib2's %04x %04x %d\n", iv, sca, an, script, row[i].ev,
					       e ? e->a84 : 0U, e ? e->a88 : 0U, e ? e->first : 9, row[i].a84,
					       row[i].a88, row[i].first);
			}
			nrow = 0;
		}
		if (more && sscanf(line, "case %u %u %u %u %159s", &iv, &sca, &an, &wo, script) != 5)
			more = 0;
	}
	fclose(f);
	check(ncase >= 100 && nev >= 1000 && !nbad, "%u cases, %u events: 0x4F0A84, 0x4F0A88 and the "
	      "first 0x85 count as BBLib2's in every one (%u differ%s%s)", ncase, nev, nbad,
	      nbad ? "; first: " : "", bad);
	session_reset();
}

static void t_link_15min(void)
{
	char st[1024];
	uint32_t m;
	uint64_t t_end;

	printf("== a link counts as activity: 16 minutes up, the automatic stop 15 minutes after it "
	       "ends\n");
	session_reset();
	cen_default("idle:19200,terminate");
	cen.interval = 40;
	cmd("START");
	cmd("ADV 1000 conn");
	for (m = 0; m < 16; m++) {
		run_for(60000000U);
		log_clear();
	}
	status(st, sizeof(st));
	check(ufield(st, "on") == 1 && ctrl_link_state() == CTRL_LINK_UP && cen.heard == cen.nev,
	      "after 16 minutes: the radio on, the link up, %u of %u events heard", cen.heard,
	      cen.nev);
	for (m = 0; m < 100 && ctrl_link_state() == CTRL_LINK_UP; m++)
		run_for(100000U);
	check(ctrl_link_state() != CTRL_LINK_UP && cen.stopped, "the central terminated");
	t_end = now_us;
	run_for(15ULL * 60U * 1000000U - 1000000U);
	check(!radio_off(), "still on just before 15 minutes after the link");
	run_for(2000000U);
	status(st, sizeof(st));
	check(radio_off() && !strcmp(field(st, "stop"), "auto") &&
	      strstr(logbuf, "15 minutes after the link") != 0, "stopped %lu s after the link ended",
	      (unsigned long)((now_us - t_end) / 1000000U));
	check(!mdl.isr_logs && !mdl.gated && !mdl.rf_after && mdl.isr_acc_max <= 120U,
	      "the handler silent, at most %u accesses per run", mdl.isr_acc_max);
	session_reset();
}

/* ---- classic (plan 20 M5.1) --------------------------------------------------------------------- */

#if !CTRL_HCI
#include "bt_addr.h"

/* "aa:bb:cc:dd:ee:ff" of a reply field into least significant byte first */
static int cl_addr_of(const char *line, const char *key, uint8_t bd[6])
{
	unsigned v[6];

	if (sscanf(field(line, key), "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6)
		return 0;
	for (int i = 0; i < 6; i++)
		bd[i] = (uint8_t)v[5 - i];
	return 1;
}

/* the nth slave LMP PDU with this opcode (and extended opcode for 127) */
static const struct clpdu *cp_pdu(uint32_t op, uint32_t ext, uint32_t nth)
{
	uint32_t i;

	for (i = 0; i < cp.lmp_n; i++) {
		const struct clpdu *p = &cp.lmp[i];

		if ((uint32_t)(p->b[0] >> 1) == op && (op != 127 || (p->len > 1 && p->b[1] == ext)) &&
		    !nth--)
			return p;
	}
	return 0;
}

/* a slave PDU equal to hex (TID included) */
static int cp_has(const char *hex)
{
	uint8_t b[20];
	uint32_t n = cp_hexto(hex, b, sizeof(b)), i;

	for (i = 0; i < cp.lmp_n; i++)
		if ((uint32_t)cp.lmp[i].len == n && !memcmp(cp.lmp[i].b, b, n))
			return 1;
	return 0;
}

/* the slave's signalling frame with this code and identifier, NULL none */
static const struct clpdu *cp_sigrsp(uint32_t code, uint32_t id)
{
	uint32_t i;

	for (i = 0; i < cp.fr_n; i++) {
		const struct clpdu *f = &cp.fr[i];

		if (f->len >= 8 && f->b[2] == 1 && f->b[3] == 0 && f->b[4] == code && f->b[5] == id)
			return f;
	}
	return 0;
}

static uint32_t cp_sigdata(const struct clpdu *f, char *hex)
{
	uint32_t n = (uint32_t)f->b[6] | (uint32_t)f->b[7] << 8, i;

	for (i = 0; i < n && i < 32; i++)
		sprintf(hex + 2 * i, "%02x", f->b[8 + i]);
	hex[2 * (n < 32 ? n : 32)] = 0;
	return n;
}

/* a session with classic on and the ring checker for it; the master pages
 * the address of the reply at once (page != 0) */
static int cl_session(const char *args, const char *script, int page, int adv_first)
{
	char line[64];
	uint8_t bd[6];

	session_reset();
	chk_reset(adv_first ? 80 : 0);
	chk.cl = 1;
	chk.cl_ps_last = chk.cl_is_last = -1;
	cmd("START");
	if (adv_first)
		cmd("ADV 100");
	cp_default(script);
	snprintf(line, sizeof(line), "CLASSIC %s", args);
	cmd(line);
	if (strncmp(reply, "@@OWN classic rc=1 ", 19) || !cl_addr_of(reply, "addr", bd))
		return 0;
	memcpy(cp.target, bd, 6);
	if (page)
		cp.page_at = now_us + 1;
	return 1;
}

static uint32_t cl_lines(const char *prefix)
{
	return count_lines(prefix);
}

static void t_cl_sync(void)
{
	static const uint8_t giac[6] = { 0x33, 0x8B, 0x9E, 0, 0, 0 };
	static const uint8_t bb_bd[6] = { 0x77, 0xF3, 0x0A, 0x00, 0x00, 0x02 };
	static const uint8_t ms_bd[6] = { 0xBC, 0x9A, 0x78, 0x56, 0x34, 0x12 };
	uint8_t e[12];
	char h[3][25];
	int i, k;

	printf("== classic (M5.1): the test's own sync words against the Core spec values of the notes\n");
	t_entry(giac, e);
	for (k = 0; k < 3; k++) {
		t_entry(k == 0 ? giac : k == 1 ? bb_bd : ms_bd, e);
		for (i = 0; i < 12; i++)
			sprintf(h[k] + 2 * i, "%02x", e[i]);
	}
	/* the unit's address (bt_addr.h) is a stand in since the trace: its value comes from a separate sync
	 * word generator (Core spec BCH code) that gives the trace's values for the other two */
	check(!strcmp(h[0], "e23a1a33ce2c7a4e00000000") && !strcmp(h[1], "82b609cadccd2bb000000200") &&
	      !strcmp(h[2], "81d8e1a7f16ae2b156341200"),
	      "GIAC %s, BBLib2's own %s, the emulator's master %s (m5-classic-trace.md 1, 4.1)", h[0],
	      h[1], h[2]);
}

/* the scan setup in the trace's order (m5-classic-trace.md 3.1), with the
 * classic prep of the bring up rows before it */
static void build_wants_cl(int disc)
{
	want_n = 0;
	want(BB_AFH + 0x12U, 2, 0x3200, "B16 AFH map 0 count");
	want(BB_AFH + 0x1AU, 2, 0x3200, "B16 AFH map 1 count");
	want(BB_AFH + 0x10U, 2, 0x4000, "B16 AFH reset flag");
	want(BB_CMD, 2, 0x60A0, "C10 piconet 1 command");
	want(BB_CLK_ENT + 0x2EU, 2, 0, "C10 fine counter 1");
	want(EB_COD, 2, CTRL_CL_COD & 0xFFFFU, "B15 class of device");
	want(EB_COD + 2U, 2, CTRL_CL_COD >> 16, "B15 class of device, high half");
	want(EB_SYNC_GIAC, 2, 0x3AE2, "C33 GIAC sync word");
	want(EB_SYNC_GIAC + 6U, 2, 0x4E7A, "C33 GIAC sync word end");
	want(BB_SCANMODE, 2, 0x0000, "C14 scan mode clear");
	want(BB_SCANMODE, 2, 0x0004, "C14 scan mode bit 2");
	want(BB_SCANMODE, 2, 0x0024, "C14 scan mode bit 5");
	want(0x004F0208U, 2, 1, "slot 1 TX buffer 0 free");
	want(0x004F020AU, 2, 1, "slot 1 TX buffer 1 free");
	want(0x004F0404U, 2, 1, "slot 1 RX flags");
	want(0x004F0406U, 2, 1, "slot 1 RX flags B");
	want(BB_CMD, 2, 0x7100, "slot 1 command");
	if (disc) {
		want(BB_SCAN_F4, 2, 0x0010, "inquiry scan 0x4F08F4");
		want(BB_SCAN_16 + 2U, 2, 0x2400, "inquiry scan 0x4F0918");
		want(BB_SCAN_16, 2, 0x2400, "inquiry scan 0x4F0916");
		want(BB_SCAN_F6, 2, 0, "0x4F08F6");
		want(BB_PAGE_090A, 2, 0, "0x4F090A");
		want(BB_CLK_ENT + 0x20U, 2, 1, "clock entry 1 mode");
		want(BB_CLK_ENT + 0x22U, 2, 0, "clock entry 1 flags");
		want(BB_CLK_ENT + 0x24U, 2, 0x14, "clock entry 1 + 4");
		want(BB_SCANMODE, 2, 0x0024, "EIR off while slot 2 is set up");
		want(0x004F0210U, 2, 1, "slot 2 TX buffer 0 free");
		want(0x004F0014U, 2, 0x0006, "slots 1 and 2 active");
		want(BB_CMD, 2, 0x7200, "slot 2 command");
		want(BB_SCANMODE, 2, 0x0025, "EIR on");
		want(BB_CLK_ENT + 0x22U, 2, 2, "clock entry 1 flags bit 1 (EIR)");
		want(0x004F0214U, 2, 0, "slot 2 TX command");
		want(0x004F0216U, 2, 1, "slot 2 next buffer");
		want(0x004F11C0U, 2, 4, "EIR descriptor: DH1");
		want(0x004F11C2U, 2, 2, "EIR descriptor: flags");
		want(0x004F11C6U, 2, 13, "EIR descriptor: 13 bytes");
		want(0x004F0210U, 2, 0, "EIR handed over");
		want(BB_EN_CL, 2, 0x2000, "0x4F0122 bit 13");
	}
	want(BB_CLK_ENT + 0x20U, 2, 1, "page scan: clock entry 1 mode");
	want(BB_CLK_ENT + 0x22U, 2, disc ? 3U : 1U, "page scan: clock entry 1 flags bit 0");
	want(BB_CLK_ENT + 0x24U, 2, 0x14, "page scan: clock entry 1 + 4");
	want(BB_SCANMODE, 2, disc ? 0x0021U : 0x0020U, "page scan mode cleared");
	want(BB_SCANMODE, 2, disc ? 0x0025U : 0x0024U, "page scan R1");
	want(BB_EN_CL, 2, disc ? 0x2080U : 0x0080U, "0x4F0122 bit 7 (FHS)");
	want(BB_CMD, 2, 0x2800, "page scan command, air slot 1");
	want(BB_SCAN_1A, 2, 0x1000, "0x4F091A");
}

/* the hit and the slave's setup in the trace's order (4.2, 4.3) */
static void build_wants_cl_hit(int disc)
{
	want_n = 0;
	want(BB_EN_CL, 2, disc ? 0x2000U : 0, "4.2 bit 7 cleared");
	want(BB_EN_CL, 2, 0x0000, "4.2 bit 13 cleared");
	want(0x004F0406U, 2, 1, "4.2 RX flag B");
	want(BB_CLK_ENT + 0x22U, 2, 0, "4.2 clock entry 1 flags");
	want(BB_CLK_ENT + 0x3CU, 2, 1, "4.2 LT_ADDR");
	want(BB_EN_PICO + 2U, 2, 1, "4.2 piconet 1 clock event");
	want(BB_EN_FIRST + 2U, 2, 0, "4.2 slot 1 bit 5 off");
	want(CP_CNT, 2, 0, "4.2 no receive counter");
	want(CP_CNT + 2U, 2, 800, "4.2 limit 800");
	want(BB_EN_FIRST + 2U, 2, 0x20, "4.2 bit 5 on");
	want(BB_CLK_ENT + 0x20U, 2, 1, "4.3 clock entry 1 mode 1");
	want(BB_CLK_ENT + 0x22U, 2, 0, "4.3 flags");
	want(BB_CLK_ENT + 0x24U, 2, 0x000A, "4.3 + 4");
	want(BB_EN_PICO + 2U, 2, 1, "4.3 piconet event again");
	want(BB_DEVSTATE, 1, 0, "4.3 device state slot");
	want(BB_DEVSTATE, 1, 5, "4.3 device state 5");
	want(BB_DEVSTATE + 0xAU, 2, 0x8000, "4.3 armed");
	want(BB_DEVSTATE + 8U, 2, 0x3E80, "4.3 its timeout");
	want(0x004F0208U, 2, 1, "4.3 TX buffer 0 free");
	want(0x004F020AU, 2, 1, "4.3 TX buffer 1 free");
	want(0x004F11B6U, 2, 0, "4.3 TX length 0");
	want(0x004F11BEU, 2, 0, "4.3 TX length 1");
	want(0x004F0404U, 2, 1, "4.3 RX flag A");
	want(0x004F0406U, 2, 1, "4.3 RX flag B");
	want(0x004F1230U, 2, 0, "4.3 RX + 4");
	want(0x004F1232U, 2, 0, "4.3 RX + 6");
	want(0x004F020CU, 2, 0, "4.3 TX command");
	want(0x004F020EU, 2, 1, "4.3 next buffer");
	want(0x004F122CU, 2, CTRL_POOL_RX, "4.3 RX buffer (ours)");
	want(0x004F1230U, 2, 1, "4.3 RX armed");
	want(0x004F0404U, 2, 0, "4.3 RX flag A 0");
	want(0x004F0406U, 2, 0, "4.3 RX flag B 0");
	want(BB_DEVSTATE + 0xCU, 2, 0x37, "4.3 TX power");
	want(BB_CLK_ENT + 0x24U, 2, 0x010A, "4.3 + 4 looking for the master");
	want(BB_EN_FIRST + 2U, 2, 0x21, "4.3 enables 0x21");
	want(BB_EN_FIRST + 2U, 2, 0xE1, "4.3 enables 0xE1");
	want(BB_EN_FIRST + 2U, 2, 0xF7, "4.3 enables 0xF7");
	want(CP_CNT - 4U, 2, 0x0E00, "4.3 0x4F1314");
	want(CP_CNT, 2, 0, "4.3 counter 0");
	want(BB_EN_FIRST + 2U, 2, 0xF7, "4.3 enables again");
}

/* every write of phase k from 'from' to 'to' in BBLib2's trace (phases classic
 * or start); our own values apart: the sync entry, the class of device, the
 * RX buffer, its size field, the EIR offset, the page scan only mode word,
 * the ring (checked by chk) */
static void check_expected_cl(uint32_t from, uint32_t to)
{
	uint32_t i, bad = 0, n = 0;

	for (i = from; i < to && i < rec_n; i++) {
		const struct acc *r = &rec[i];

		if (r->rw != 'W' || r->a < BB_LO || r->a >= BB_LO + BB_N || r->phase != 'k')
			continue;
		n++;
		if ((r->a >= RING_LO && r->a < RING_HI) || (r->a >= EB_SYNC_OWN && r->a < EB_SYNC_OWN + 12U) ||
		    (r->a == EB_COD && r->v == (CTRL_CL_COD & 0xFFFFU)) ||
		    (r->a == EB_COD + 2U && r->v == CTRL_CL_COD >> 16) || (r->a == 0x004F122CU && r->v == CTRL_POOL_RX) ||
		    (r->a == 0x004F122EU && r->v == (0x6000U | CTRL_POOL_RX_N)) || r->a == 0x004F11C4U ||
		    (r->a == BB_SCANMODE && r->v == 0x0020U) || (r->a == BB_CLK_ENT + 0x22U && r->v == 1U) ||
		    (r->a == BB_EN_CL && r->v == 0x0080U))
			continue;	/* the page scan alone: the unit's 0x4F0122 = 0x0080 (39.1) */
		if (!expected('k', r->a, r->w, r->v) && !expected('s', r->a, r->w, r->v) &&
		    bad++ < 8)
			printf("     write %#08x/%u = %#x is not in the classic or start trace\n", r->a, r->w,
			       r->v);
	}
	check(!bad && n > 60, "%u classic writes of ours (setup, hit, link setup) each found in "
	      "BBLib2's page scan or start trace (%u not found)", n, bad);
}

static void t_cl_scan(void)
{
	static uint32_t at[200];
	char st[2048];
	uint8_t bd[6], e[12];
	uint32_t k, lap, n0, i, ok;

	printf("== classic (M5.1): CLASSIC 6 disc: the setup against the notes and BBLib2's trace, "
	       "inquiry responses with the EIR, the windows, the end\n");
	session_reset();
	recording = 1;
	phase = 's';
	chk_reset(0);
	chk.cl = 1;
	chk.cl_ps_last = chk.cl_is_last = -1;
	cmd("START");
	cp_default(0);
	cp.inquire = 1;
	phase = 'k';
	k = rec_n;
	cmd("CLASSIC 6 disc");
	ok = !strncmp(reply, "@@OWN classic rc=1 seconds=6 disc=1 addr=", 41) &&
	     !strcmp(field(reply, "name"), "TimeBox-Own") && !strcmp(field(reply, "cod"), "240414") &&
	     cl_addr_of(reply, "addr", bd);
	check(ok, "%s", reply);
	memcpy(cp.target, bd, 6);
	lap = (uint32_t)bd[0] | (uint32_t)bd[1] << 8 | (uint32_t)bd[2] << 16;
	{
		static const uint8_t own_b[6] = { BT_BD_ADDR_LSB_FIRST }, own_l[6] = { BT_LE_ADDR_LSB_FIRST };

		check((lap < 0x9E8B00U || lap > 0x9E8B3FU) && memcmp(bd, own_b, 6) && memcmp(bd, own_l, 6) &&
		      memcmp(bd, ctrl_adv_addr(), 6),
		      "the classic test address: LAP %06x outside 0x9E8B00..3F, not the unit's own "
		      "addresses, not the LE one", lap);
	}
	t_entry(bd, e);
	check(mem_eq(EB_SYNC_OWN, e, 12) && m16(EB_COD) == 0x0414 && m16(EB_COD + 2U) == 0x0024,
	      "0x4F1280 = the Core spec's sync word of our LAP, UAP, NAP; 0x4F128C = 0x240414");
	build_wants_cl(1);
	check(find_wants(at, k), "the %u writes of the classic prep and the scan setup in the "
	      "trace's order (3.1)", want_n);
	run_for(5500000U);
	chk_cl_end();
	check(cp.inq_resp >= 2 && !cp.inq_lost && !cp.inq_bad && cl_lines("@@OWNCL inq ") == cp.inq_resp,
	      "%u inquiry responses (0x4F0122 bits 0, 1 set before each window, %u lost), as many "
	      "@@OWNCL inq lines", cp.inq_resp, cp.inq_lost);
	check(cp.eir_slot == 2 && cp.eir_type == 4 && cp.eir_flags == 0x0002 && cp.eir_n == 13 &&
	      !memcmp(cp.eir, "\x0c\x09TimeBox-Own", 13),
	      "the EIR: data slot 2 buffer 0, DH1, flags 0x0002, 13 bytes, Complete Local Name "
	      "\"TimeBox-Own\"");
	check(chk.cl_ps >= 4 && chk.cl_is >= 2 && !chk.cl_ps_bad && !chk.cl_is_bad && !chk.cl_gap_bad &&
	      !chk.cl_is_off_bad && !chk.cl_h1_bad && !chk.bad_kind && !chk.bad_pad && !chk.stale &&
	      !chk.bad_h1 && !chk.cl_link,
	      "%u page scan windows (9 x 6003 4001, 1024 counts apart) and %u inquiry scan windows (9 x "
	      "600A 4002, 2048 apart, 512 after a page scan's); padding as E4, no stale entry",
	      chk.cl_ps, chk.cl_is);
	n0 = chk.cl_ps;
	run_for(3000000U);
	chk_cl_end();
	check(strstr(logbuf, "@@OWNCL end t=") && !strcmp(field(last_line("@@OWNCL end "), "why"), "time") &&
	      ctrl_cl_state() == CTRL_CL_OFF && !heap_live && chk.cl_ps <= n0 + 1U &&
	      !(m16(BB_EN_CL) & 0x2083U),
	      "after 6 s: @@OWNCL end why=time, the state freed, no more scan windows, 0x4F0122 bits "
	      "off");
	check_expected_cl(k, rec_n);
	status(st, sizeof(st));
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCLASSIC "));
	check(!strcmp(field(st, "state"), "off") && ufield(st, "inq") == cp.inq_resp &&
	      ufield(st, "links") == 0 && ufield(st, "disc") == 1, "%s", st);
	check(!mdl.gated && !mdl.isr_logs && !mdl.status_writes && !mdl.unknown,
	      "no gated access, the handler silent, no status write");
	cmd("STOP");
	recording = 0;

	printf("== classic: CLASSIC 2 (page scan only)\n");
	session_reset();
	recording = 1;
	phase = 's';
	chk_reset(0);
	chk.cl = 1;
	chk.cl_ps_last = chk.cl_is_last = -1;
	cmd("START");
	cp_default(0);
	cp.inquire = 1;
	phase = 'k';
	k = rec_n;
	cmd("CLASSIC 2");
	build_wants_cl(0);
	check(!strncmp(reply, "@@OWN classic rc=1 seconds=2 disc=0 ", 36) && find_wants(at, k) &&
	      m16(BB_EN_CL) == 0x0080 && m16(BB_SCANMODE) == 0x0024 && !(m16(0x004F0014U) & 4U),
	      "the page scan setup alone: 0x4F0122 = 0x0080, 0x4F0910 = 0x0024, data slot 2 unused");
	run_for(2500000U);
	chk_cl_end();
	for (i = ok = 0; i < rec_n; i++)
		ok |= rec[i].rw == 'W' && rec[i].a >= EB_SYNC_GIAC && rec[i].a < EB_SYNC_GIAC + 12U &&
		      i > at[want_n - 1];
	check(!cp.inq_resp && !chk.cl_is && chk.cl_ps >= 2 && !chk.cl_ps_bad && !chk.cl_gap_bad &&
	      !chk.bad_kind && strstr(logbuf, "why=time") && !heap_live,
	      "no inquiry scan entry, no response; %u page scan windows; ended after 2 s", chk.cl_ps);
	cmd("STOP");
	recording = 0;
	session_reset();
}

static void t_cl_link(int poll_bit1, int disc)
{
	static uint32_t at[200];
	const char *script =
		"features,featext:1,featext:2,version,name,timing,clkofs,maxslot:1,maxslot:5,maxnote:1,"
		"qos:40,slotofs,hostconn,setup,supto:16000,idle:2,l2info:2,l2info:3,l2info:1,"
		"l2echo:70696e67,l2conn:3,l2conn:4097,l2cfg,data:10,data:27,data:28,data:100,data:300,"
		"data:600,data:672,l2bad,l2disc,unknown:90,ext:11,ext:99,enc,switch,sniff,inrand,idle:4,"
		"detach:19";
	const struct clpdu *f;
	char st[2048], up[512], hex[80];
	uint32_t k, i, ok, n6;

	printf("== classic (M5.1): a page from the master, the link, LMP and L2CAP%s%s\n",
	       disc ? " (inquiry scan on too)" : "", poll_bit1 ? " (a POLL latches 0x4F0142 bit 1 too)" : "");
	session_reset();
	recording = 1;
	phase = 's';
	chk_reset(0);
	chk.cl = 1;
	chk.cl_ps_last = chk.cl_is_last = -1;
	cmd("START");
	phase = 'k';
	cp_default(script);
	cp.poll_bit1 = poll_bit1;
	cmd(disc ? "CLASSIC 60 disc" : "CLASSIC 60");
	check(cl_addr_of(reply, "addr", cp.target), "%s", reply);
	cp.page_at = now_us + 1;
	k = rec_n;
	run_for(1500000U);
	check(cp.hit && cp.connected && !cp.hit_bad && !cp.hit_lost && ctrl_cl_state() == CTRL_CL_UP,
	      "the page scan hit in the first page scan window (count %u)", cp.hit_n);
	snprintf(up, sizeof(up), "%s", last_line("@@OWNCL up "));
	check(!strcmp(field(up, "peer"), "12:34:56:78:9a:bc") && ufield(up, "lt") == 1 &&
	      ufield(up, "p") == 1 && ufield(up, "sr") == 1 && !strcmp(field(up, "cod"), "5a020c") &&
	      !strcmp(field(up, "clkofs"), "6dcc") && !strcmp(field(up, "flags"), "0148"),
	      "%s", up);
	build_wants_cl_hit(disc);
	ok = find_wants(at, k);
	check(ok, "the %u writes of the hit and the slave's setup in the trace's order (4.2, 4.3)",
	      want_n);
	for (i = at[0]; ok && i <= at[want_n - 1]; i++)
		ok &= rec[i].rw != 'X';
	check(ok, "the hit and the setup in one handler run");
	check_expected_cl(0, ok ? at[want_n - 1] + 1U : 0);
	run_for(30000000U);
	chk_cl_end();
	check(!cp.missed && cp.heard == cp.ex && cp.heard > 100 && !cp.s_bad && !cp.timeouts,
	      "%u exchanges, every one heard (the entries handed over rewritten at the hit), %u NAKs "
	      "(the RX buffer held), %u POLLs, %u NULLs, no bad descriptor, no wait timed out", cp.ex,
	      cp.nak, cp.polls, cp.nulls);
	check(chk.cl_link > 1000 && !chk.cl_h1_bad && !chk.bad_kind && !chk.bad_pad && !chk.stale,
	      "%u link entries run (6013 4001), padding as E4", chk.cl_link);
	/* LMP: every answer, TID 0 */
	check(cp_has("501000000008000180") && cp_has("fe0401010000000000000000") &&
	      cp_has("fe0402010000000000000000") && cp_has("4c08ffff4120") &&
	      cp_has("04000b54696d65426f782d4f776e000000") && cp_has("60fa0a"),
	      "features_res (timing accuracy, AFH capable slave, EIR, extended features), "
	      "features_res_ext pages 1 and "
	      "2 (max page 1, no host bits), version_res 8/ffff/2041, name_res \"TimeBox-Own\", "
	      "timing_accuracy_res 250 ppm 10 us");
	f = cp_pdu(6, 0, 0);
	check(f && f->len == 3 && ((uint32_t)f->b[1] | (uint32_t)f->b[2] << 8) == ((0U - cp.clk_ofs) & 0x7FFFU) && !(f->b[0] & 1),
	      "clkoffset_res %02x%02x: our clock minus the master's, bits 16..2", f ? f->b[2] : 0,
	      f ? f->b[1] : 0);
	check(cp_has("062e") && cp_has("082e1a") && cp_has("0633") && cp_has("63") &&
	      cp_pdu(3, 0, 1) && cp_pdu(3, 0, 2) == 0,
	      "max_slot_req 1 accepted, 5 not accepted 0x1A; host_connection_req accepted, our "
	      "setup_complete TID 1; nothing answers max_slot, quality_of_service, slot_offset");
	check(cp_has("085a19") && cp_has("fe027f0b1a") && cp_has("fe027f6319") && cp_has("080f1a") &&
	      cp_has("08131a") && cp_has("08171a") && cp_has("080818"),
	      "not accepted: unknown 90 (0x19), ext 11 (0x1A), ext 99 (0x19), encryption, role switch, "
	      "sniff (0x1A), in_rand (0x18)");
	for (i = ok = 0; i < cp.lmp_n; i++)
		ok |= cp.lmp[i].b[0] >> 1 == 4 && cp.lmp[i].len >= 3 && cp.lmp[i].b[2] == 0x06;
	check(!ok, "never LMP_not_accepted 0x06");
	check(cp.setup_rx == 1 && strstr(logbuf, "@@OWNCL setup t=") &&
	      ufield(last_line("@@OWNCL setup "), "limit") == 16000 &&
	      ufield(last_line("@@OWNCL supto "), "limit") == 8000 && m16(CP_CNT + 2U) == 8000,
	      "setup complete both ways: the no receive limit 16000 (0x7D00 slots halved), then 8000 "
	      "after LMP_supervision_timeout 16000");
	/* L2CAP */
	f = cp_sigrsp(0x0B, 1);
	check(f && cp_sigdata(f, hex) == 8 && !strcmp(hex, "0200000000000000"),
	      "Information Response, extended features: none (%s)", f ? hex : "-");
	f = cp_sigrsp(0x0B, 2);
	check(f && cp_sigdata(f, hex) == 12 && !strcmp(hex, "030000000200000000000000"),
	      "fixed channels: signalling only (%s)", f ? hex : "-");
	f = cp_sigrsp(0x0B, 3);
	check(f && cp_sigdata(f, hex) == 4 && !strcmp(hex, "01000100"), "type 1: not supported");
	f = cp_sigrsp(0x09, 4);
	check(f && cp_sigdata(f, hex) == 4 && !strcmp(hex, "70696e67"), "Echo Response \"ping\"");
	f = cp_sigrsp(0x03, 5);
	check(f && cp_sigdata(f, hex) == 8 && !strcmp(hex, "0000410002000000"),
	      "PSM 3 refused: PSM not supported (%s)", f ? hex : "-");
	f = cp_sigrsp(0x03, 6);
	check(f && cp_sigdata(f, hex) == 8 && !strcmp(hex, "4000410000000000") && cp.cfg_rsp == 1 &&
	      cp_sigrsp(0x04, 1) && cp_sigdata(cp_sigrsp(0x04, 1), hex) == 8 &&
	      !strcmp(hex, "410000000102a002"),
	      "PSM 0x1001 accepted on CID 0x0040; our Configuration Request (MTU 672) answered");
	f = cp_sigrsp(0x05, 7);
	check(f && cp_sigdata(f, hex) == 6 && !strcmp(hex, "410000000000") &&
	      strstr(logbuf, "@@OWNCL chan t=") && !strcmp(field(last_line("@@OWNCL chan "), "state"),
							      "closed"),
	      "the master's configuration accepted; the channel opened and closed");
	check(cp.data_ok == 7 && !cp.data_bad, "loopback: 10, 27, 28, 100, 300, 600 and 672 bytes "
	      "echoed equal (%u), none wrong", cp.data_ok);
	check(cp_sigrsp(0x01, 8) && cp_sigrsp(0x07, 9), "a bad code: Command Reject; the "
	      "disconnection answered");
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCL down "));
	check(!strcmp(field(st, "reason"), "13") && !strcmp(field(st, "why"), "peer") &&
	      ufield(st, "echoed") == 7 && strstr(logbuf, "@@OWNCL end t=") &&
	      !strcmp(field(last_line("@@OWNCL end "), "why"), "link") && !heap_live &&
	      ctrl_cl_state() == CTRL_CL_OFF,
	      "the master's LMP_detach 0x13: %s; classic over (why=link), the state freed", st);
	n6 = cl_lines("@@OWNCL lmp ");
	check(n6 == cp.lmp_n + cp.m_lmp && cl_lines("@@OWNCL l2 ") == 20,
	      "@@OWNCL lmp lines both ways (%u), @@OWNCL l2 lines", n6);
	status(st, sizeof(st));
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCLASSIC "));
	check(ufield(st, "links") == 1 && !strcmp(field(st, "why"), "peer") && ufield(st, "rxbad") == 0 &&
	      ufield(st, "rxlong") == 0 && ufield(st, "lmpbad") == 0 && ufield(st, "rabad") == 0 &&
	      ufield(st, "drop") == 0 && ufield(st, "evlost") == 0 &&
	      (poll_bit1 ? ufield(st, "rxempty") > 10 : 1), "%s", st);
	check(!mdl.gated && !mdl.rf_after && !mdl.isr_logs && !mdl.status_writes && !mdl.unknown &&
	      mdl.isr_acc_max <= 120U && ufield(last_line("@@OWNSTATUS "), "irqmax") < 400,
	      "no gated or RF access, the handler silent, no status write; at most %u register "
	      "accesses per handler run (limit 120)", mdl.isr_acc_max);
	cmd("STOP");
	recording = 0;
	session_reset();
}

/* the main loop busy while a long frame comes in: the RX queue fills, the
 * buffer is held (the master not acknowledged, it sends again), and taken
 * once the main loop runs */
static void t_cl_hold(void)
{
	char st[1024];
	uint32_t i;

	printf("== classic: a busy main loop: the receive buffer held, nothing lost\n");
	check(cl_session("60", "features,hostconn,setup,l2conn:4097,l2cfg,idle:2,data:600,idle:2,"
			 "data:600,idle:10,detach:19", 1, 0), "%s", reply);
	for (i = 0; i < 400 && !(cp.wait == CW_ECHO && cp.qw - cp.qr > 20); i++)
		run_for(10000U);
	advance_to(now_us + 60000U);	/* no software timer runs: the main loop is busy */
	run_for(3000000U);
	status(st, sizeof(st));
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCLASSIC "));
	check(cp.nak > 0 && ufield(st, "held") > 0 && cp.data_ok == 2 && !cp.data_bad && !cp.s_bad &&
	      ufield(st, "rxbad") == 0 && !strcmp(field(st, "why"), "peer"),
	      "%u NAKs while held %lu times; both 600 byte frames echoed equal", cp.nak,
	      ufield(st, "held"));
	cmd("STOP");
	session_reset();
}

static void t_cl_refused(void)
{
	char st[1024];

	printf("== classic: an FHS with LT_ADDR 0 refused, the next page taken\n");
	check(cl_session("60", "features,hostconn,setup,idle:4,detach:19", 1, 0), "%s", reply);
	cp.lt = 0;
	run_for(5000000U);
	status(st, sizeof(st));
	check(cp.lt0 == 1 && strstr(logbuf, "@@OWNCL refused t=") && cp.hit && cp.setup_rx == 1 &&
	      !strcmp(field(last_line("@@OWNCL down "), "why"), "peer") &&
	      ufield(last_line("@@OWNCLASSIC "), "refused") == 1 && ufield(st, "none") == 0 &&
	      !strcmp(field(st, "stop"), "-") && ufield(st, "on") == 1,
	      "@@OWNCL refused, the event acknowledged (no storm, the radio on), the next page "
	      "gave the link");
	cmd("STOP");
	session_reset();
}

static void t_cl_supervision(void)
{
	char st[1024];

	printf("== classic: supervision, the bond safety guard, our detach, the stop\n");
	check(cl_session("60", "features,hostconn,setup,supto:1600,idle:2,silence", 1, 0), "%s", reply);
	run_for(4000000U);
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCL down "));
	check(!strcmp(field(st, "reason"), "08") && !strcmp(field(st, "why"), "sup_hw") &&
	      cp.cnt_max >= 800 && cp.cnt_max < 900,
	      "a silent master, supervision 1600 slots: bit 5 at the limit 800 ends it, reason 08 "
	      "sup_hw (%s)", st);
	cmd("STOP");

	check(cl_session("60", "features,hostconn,setup,supto:1600,idle:2,silence", 1, 0), "%s", reply);
	cp.no_bit5 = 1;
	run_for(4000000U);
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCL down "));
	check(!strcmp(field(st, "reason"), "08") && !strcmp(field(st, "why"), "sup_sw") &&
	      cp.cnt_max >= 800 && cp.cnt_max < 810,
	      "bit 5 never latched: our backstop sees the counter go back to 0 at the limit 800 "
	      "(%u), sup_sw", cp.cnt_max);
	cmd("STOP");

	check(cl_session("60", "silence", 1, 0), "%s", reply);
	run_for(3000000U);
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCL down "));
	check(cp.hit && !strcmp(field(st, "reason"), "08") && !strcmp(field(st, "why"), "est"),
	      "a master quiet after its FHS: the limit 800 of the hit ends it, why=est");
	cmd("STOP");

#if CTRL_KEY_MISSING
	check(cl_session("60", "features,hostconn,setup,idle:2,aurand,idle:1000", 1, 0), "%s", reply);
	run_for(3000000U);
	{
		const struct clpdu *f = cp_pdu(4, 0, 0);

		check(f && f->len == 3 && f->b[1] == 11 && f->b[2] == 0x06 && !(f->b[0] & 1) && !cp_pdu(4, 0, 1) &&
		      !cp.detach_rx && !strstr(logbuf, "@@OWNCL down ") && ctrl_cl_link_up(),
		      "LMP_au_rand (Core spec Vol 2 Part C 4.2.1.2): LMP_not_accepted (au_rand, 0x06) with the "
		      "master's TID, no detach, the link stays");
	}
#else
	check(cl_session("60", "features,hostconn,setup,idle:2,aurand", 1, 0), "%s", reply);
	run_for(3000000U);
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCL down "));
	check(cp.detach_rx == 1 && cp.detach_reason == 0x13 && !cp_pdu(4, 0, 0) &&
	      !strcmp(field(st, "reason"), "16") && !strcmp(field(st, "why"), "guard"),
	      "LMP_au_rand: our LMP_detach 0x13, no LMP_not_accepted at all, the link ended (%s)", st);
#endif
	cmd("STOP");

	check(cl_session("60", "features,hostconn,setup,idle:1000", 1, 0), "%s", reply);
	run_for(1500000U);
	cmd("DISCONNECT");
	check(!strcmp(reply, "@@OWN disconnect rc=1"), "DISCONNECT: %s", reply);
	run_for(500000U);
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCL down "));
	check(cp.detach_rx == 1 && cp.detach_reason == 0x13 && !strcmp(field(st, "reason"), "16") &&
	      !strcmp(field(st, "why"), "local") && !heap_live,
	      "LMP_detach 0x13 to the master; down when it is acknowledged, 16 local");
	cmd("DISCONNECT");
	check(!strcmp(reply, "@@ERR own nolink"), "DISCONNECT again: %s", reply);
	cmd("STOP");

	check(cl_session("60", "features,hostconn,setup,idle:1000", 1, 0), "%s", reply);
	run_for(1500000U);
	cmd("CLASSIC STOP");
	check(!strcmp(reply, "@@OWN classic stop rc=1 link=1"), "CLASSIC STOP with a link: %s", reply);
	run_for(500000U);
	check(cp.detach_rx == 1 && !strcmp(field(last_line("@@OWNCL down "), "why"), "local"),
	      "it detached as DISCONNECT");
	cmd("STOP");

	check(cl_session("60", "features,hostconn,setup,idle:1000", 1, 0), "%s", reply);
	run_for(1500000U);
	cmd("STOP");
	check(!strcmp(field(last_line("@@OWNCL down "), "why"), "stop") &&
	      !strcmp(field(last_line("@@OWNCL end "), "why"), "stop") && !heap_live && radio_off(),
	      "OWN STOP with the link up: down why=stop, end why=stop, the state freed, radio off");
	check(!mdl.gated && !mdl.isr_logs, "no gated access, the handler silent");
	session_reset();
}

/* OWN MUTE (plan 20 M6.1): the link's counts idle, so the master hears
 * nothing and our no receive counter runs; shorter than the supervision
 * timeout the link lasts and runs again, longer it ends with 0x08 */
/* M8.0: OWN ENTROPY's raw samples, one a millisecond, 24 to a line */
static void t_entropy(void)
{
	const char *p;
	uint32_t lines = 0, vals = 0;

	printf("== OWN ENTROPY: raw ADC and radio clock phase samples\n");
	session_reset();
	cmd("ENTROPY ADC 0");
	check(!strcmp(reply, "@@ERR args OWN"), "ENTROPY ADC 0: %s", reply);
	cmd("ENTROPY FOO 10");
	check(!strcmp(reply, "@@ERR args OWN"), "ENTROPY FOO: %s", reply);
	cmd("ENTROPY CLK 10");
	check(!strcmp(reply, "@@ERR own off"), "ENTROPY CLK with the radio off: %s", reply);
	cmd("ENTROPY ADC 50");
	check(!strcmp(reply, "@@OWN entropy src=adc n=50"), "ENTROPY ADC 50: %s", reply);
	cmd("ENTROPY ADC 5");
	check(!strcmp(reply, "@@ERR own busy"), "a second ENTROPY while one runs: %s", reply);
	run_for(80000U);
	for (p = logbuf; (p = strstr(p, "@@OWNENT a")) != 0; p++) {
		const char *e = strchr(p, '\n');

		lines++;
		for (const char *q = p + 10; q < e; q++)
			vals += *q == ' ';
	}
	check(lines == 3 && vals == 150 && strstr(logbuf, "@@OWNENT a 3ff 2c") &&
	      strstr(logbuf, "@@OWNENT end n=50 ") && ufield(last_line("@@OWNENT end"), "ms") >= 49U &&
	      ufield(last_line("@@OWNENT end"), "ms") <= 60U,
	      "50 ADC triples a millisecond apart in 3 lines (%u lines, %u values): %s", lines, vals,
	      last_line("@@OWNENT end"));
	cmd("START");
	cmd("ENTROPY CLK 30");
	run_for(10000U);
	cmd("ENTROPY STOP");
	check(strstr(logbuf, "@@OWN entropy src=clk n=30") && strstr(logbuf, "@@OWNENT c ") &&
	      strstr(last_line("@@OWNENT end"), "(stopped)") && ufield(last_line("@@OWNENT end"), "n") >= 8U &&
	      ufield(last_line("@@OWNENT end"), "n") <= 11U,
	      "ENTROPY CLK with the radio on, stopped early: %s", last_line("@@OWNENT end"));
	cmd("ENTROPY STOP");
	check(!strcmp(reply, "@@ERR args OWN"), "ENTROPY STOP with none running: %s", reply);
	cmd("STOP");

	/* MIC: blocks of 256, the first 4 thrown away, a line a tick */
	session_reset();
	memset(&fmic, 0, sizeof(fmic));
	cmd("ENTROPY MIC 0");
	check(!strcmp(reply, "@@ERR args OWN"), "ENTROPY MIC 0: %s", reply);
	cmd("ENTROPY MIC 10 11");
	check(!strcmp(reply, "@@ERR args OWN"), "ENTROPY MIC gain 11: %s", reply);
	cmd("ENTROPY MIC 10 x");
	check(!strcmp(reply, "@@ERR args OWN"), "ENTROPY MIC gain x: %s", reply);
	fmic.busy = 1;
	cmd("ENTROPY MIC 10");
	check(!strcmp(reply, "@@ERR own busy") && !fmic.open, "ENTROPY MIC while audio plays: %s",
	      reply);
	fmic.busy = 0;
	cmd("ENTROPY MIC 300 3");
	check(!strcmp(reply, "@@OWN entropy src=mic n=300 gain=3") && fmic.open && fmic.gain == 3,
	      "ENTROPY MIC 300 3: %s", reply);
	cmd("ENTROPY ADC 5");
	check(!strcmp(reply, "@@ERR own busy"), "ENTROPY ADC while MIC runs: %s", reply);
	run_for(400000U);
	lines = vals = 0;
	for (p = logbuf; (p = strstr(p, "@@OWNENT m")) != 0; p++) {
		const char *e = strchr(p, '\n');

		lines++;
		for (const char *q = p + 10; q < e; q++)
			if (*q == ' ') {
				vals++;
				if (!(q + 5 == e || q[5] == ' '))
					vals += 1000;	/* not 4 digits */
			}
	}
	check(lines == 13 && vals == 300 && strstr(logbuf, "@@OWNENT m fc18 fc19 fc1a") &&
	      strstr(logbuf, "\n@@OWNENT m 0000 0001 ") && !fmic.open && fmic.closes == 1 &&
	      fmic.blocks == 6 && strstr(last_line("@@OWNENT end"), " n=300 ") &&
	      strstr(last_line("@@OWNENT end"), " gain=3 blocks=6") &&
	      !strchr(last_line("@@OWNENT end"), '('),
	      "300 samples from blocks 5 and 6 (4 thrown away) in 13 lines of 4 digit two's complement "
	      "(%u lines, %u values), closed: %s", lines, vals, last_line("@@OWNENT end"));
	fmic.fail_at = 6;
	cmd("ENTROPY MIC 1000");
	check(!strcmp(reply, "@@OWN entropy src=mic n=1000 gain=5"), "ENTROPY MIC 1000: %s", reply);
	run_for(400000U);
	check(strstr(last_line("@@OWNENT end"), " n=256 ") &&
	      strstr(last_line("@@OWNENT end"), " gain=5 blocks=5 (mic timeout)") && !fmic.open &&
	      fmic.closes == 2, "a driver error stops it, closed: %s", last_line("@@OWNENT end"));
	fmic.fail_at = 0;
	cmd("ENTROPY MIC 1000 0");
	run_for(50000U);
	cmd("ENTROPY STOP");
	check(strstr(last_line("@@OWNENT end"), " gain=0 blocks=1 (stopped)") && !fmic.open &&
	      fmic.closes == 3, "ENTROPY STOP during MIC closes it: %s", last_line("@@OWNENT end"));
	session_reset();
}

/* M8.2: OWN SCAN's packet ring and OWN ENTROPY's state come from the heap
 * only while they run (static RAM is short since the merge of plans 23 to 25) */
static void t_cmd_heap(void)
{
	printf("== OWN SCAN and OWN ENTROPY: their buffers from the heap while they run\n");
	session_reset();
	cmd("START");
	heap_fail = 1;
	cmd("SCAN 10 10");
	check(!strcmp(reply, "@@ERR own nomem") && !heap_live && !ctrl_scan_on(),
	      "SCAN with no heap: %s", reply);
	cmd("ENTROPY ADC 5");
	check(!strcmp(reply, "@@ERR own nomem") && !heap_live, "ENTROPY with no heap: %s", reply);
	heap_fail = 0;
	cmd("SCAN 10 10");
	check(!strncmp(reply, "@@OWN scan rc=1 ", 16) && heap_live == 1 && ctrl_scan_on(),
	      "then SCAN holds one block: %s", reply);
	cmd("ENTROPY CLK 5");
	check(!strcmp(reply, "@@OWN entropy src=clk n=5") && heap_live == 2,
	      "and ENTROPY a second: %s", reply);
	run_for(20000U);
	check(strstr(last_line("@@OWNENT end"), " n=5 ") && heap_live == 1,
	      "ENTROPY's block back at its end: %s", last_line("@@OWNENT end"));
	cmd("ENTROPY ADC 1000");
	cmd("ENTROPY STOP");
	check(strstr(last_line("@@OWNENT end"), "(stopped)") && heap_live == 1,
	      "and at ENTROPY STOP: %s", last_line("@@OWNENT end"));
	cmd("STOP");
	check(!strncmp(reply, "@@OWN stop ", 11) && radio_off() && !heap_live && !ctrl_scan_on(),
	      "STOP gives the packet ring back: %s", reply);
	cmd("START");
	cmd("SCAN 10 10");
	session_reset();
	check(!heap_live && !ctrl_scan_on(), "so does a stop from outside (own_stop)");
}

static void t_cl_mute(void)
{
	char st[1024];
	uint32_t heard, missed, mutes;

	printf("== classic: OWN MUTE, a link loss without a detach (plan 20 M6.1)\n");
	session_reset();
	cmd("START");
	cmd("MUTE 2");
	check(!strcmp(reply, "@@ERR own nolink"), "MUTE without a classic link: %s", reply);
	cmd("STOP");

	check(cl_session("60", "features,hostconn,setup,supto:4000,idle:100000", 1, 0), "%s", reply);
	run_for(1000000U);
	cmd("MUTE 0");
	check(!strcmp(reply, "@@ERR args OWN"), "MUTE 0 refused: %s", reply);
	cmd("MUTE 61");
	check(!strcmp(reply, "@@ERR args OWN"), "MUTE 61 refused: %s", reply);
	heard = cp.heard;
	missed = cp.missed;
	cp.cnt_max = 0;
	cmd("MUTE 1");
	check(!strcmp(reply, "@@OWN mute s=1"), "MUTE 1: %s", reply);
	run_for(2000000U);
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCL mute "));
	check(ctrl_cl_link_up() && cp.missed - missed >= 770 && cp.heard > heard + 20 &&
	      cp.cnt_max >= 790 && cp.cnt_max < 900 && ufield(st, "limit") == 2000 &&
	      ufield(st, "cnt") >= 780 && ufield(st, "cnt") < 900,
	      "MUTE 1, supervision 4000 slots (limit 2000 counts): %u of 800 counts unheard (the "
	      "master's first try comes up to 20 counts in), the counter up "
	      "to %u, then the link runs again (%u exchanges heard after, an idle master polls every "
	      "20 counts; %s)", cp.missed - missed,
	      cp.cnt_max, cp.heard - heard, st);
	mutes = count_lines("@@OWNCL mute ");
	cp.cnt_max = 0;
	cmd("MUTE 3");
	run_for(4000000U);
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCL down "));
	check(!strcmp(field(st, "reason"), "08") && !strcmp(field(st, "why"), "sup_sw") &&
	      cp.cnt_max >= 2000 && cp.cnt_max < 2010 && count_lines("@@OWNCL mute ") == mutes &&
	      !ctrl_cl_link_up(),
	      "MUTE 3: the counter back to 0 at the limit 2000 (2.5 s) ends the link inside the mute "
	      "(sup_sw: bit 5 would wait for a link count, sup_hw), counter %u, no mute over line (%s)",
	      cp.cnt_max, st);
	cmd("STOP");
	session_reset();
}

/* ---- M6.2: AFH as slave --------------------------------------------------------------------------- */

#define AFH_DEF "ffff0f0000ffffffff7f"	/* channels 20..39 unused: 59 used */
#define AFH_MIN "ff030000000000e07f00"	/* 0..9 and 61..70: 20 used */
#define AFH_ALL "ffffffffffffffffff7f"	/* 79 */
#define AFH_OFF "00000000000000000000"

/* the test's own values, written apart from ctrl_classic.c's: the used
 * channels as the note lists them, E bit by bit, the control word from the
 * instant in slots (m6-afh.md 4) */
static uint32_t t_afh_tab(const uint8_t map[10], uint8_t tab[79])
{
	uint32_t ev[40], od[40], ne = 0, no = 0, i;

	for (i = 0; i < 79; i++) {
		if (!(map[i / 8] & (1U << (i % 8))))
			continue;
		if (i % 2)
			od[no++] = i;
		else
			ev[ne++] = i;
	}
	memset(tab, 0, 79);
	for (i = 0; i < ne; i++)
		tab[i] = (uint8_t)ev[i];
	for (i = 0; i < no; i++)
		tab[ne + i] = (uint8_t)od[i];
	if (ne + no)
		return ne + no;
	for (i = 0; i < 20; i++)
		tab[i] = (uint8_t)(i * 2);
	return 20;
}

static uint32_t t_afh_e(uint32_t lap)
{
	uint32_t e = 0, b;

	for (b = 1; b < 14; b += 2)
		if (lap & (1U << b))
			e |= 1U << (b / 2);
	return e;
}

static uint32_t t_afh_ctl(uint32_t n, uint32_t mode, uint32_t slots, uint32_t e)
{
	return n << 8 | mode << 7 | ((slots >> 6) * 16U + e) % n;
}

/* the channels lo..hi step 2, appended */
static uint32_t t_run(uint8_t *t, uint32_t at, uint32_t lo, uint32_t hi)
{
	for (; lo <= hi; lo += 2)
		t[at++] = (uint8_t)lo;
	return at;
}

static void t_afh_values(void)
{
	static const struct {
		const char *tag, *map;
		uint32_t mode, n, slots, ctl;
	} rows[] = {			/* m6-afh.md section 7, every row */
		{ "afh1", AFH_DEF, 1, 59, 0x2892, 0x3BBA },
		{ "afh-min", AFH_MIN, 1, 20, 0x2892, 0x148E },
		{ "afh-all", AFH_ALL, 1, 79, 0x2892, 0x4FAF },
		{ "afh-off", AFH_OFF, 0, 20, 0x2AA2, 0x1402 },
		{ "afh-late", AFH_DEF, 1, 59, 0x13D1U * 2U, 0x3BB5 },
		{ "afh-b2b", AFH_MIN, 1, 20, 0x2914, 0x1486 },
		{ "afh-two-hw 2", AFH_MIN, 1, 20, 0x2AA2, 0x1482 },
		{ "afh-two-hw 3", AFH_ALL, 1, 79, 0x2CD6, 0x4F83 },
		{ "afh-off-hw 3", AFH_MIN, 1, 20, 0x2CD6, 0x1486 },
	};
	/* m6-afh.md section 10: BBLib2 on the unit with the Pixel (E = 76) */
	static const uint32_t unit_ctl[7] = { 0x3D9A, 0x3D80, 0x3CB4, 0x3DBC, 0x3B8B, 0x3C9C, 0x4C84 };
	static const uint32_t unit_inst[7] = { 0x0FD6659, 0x0FD670C, 0x0FDB310, 0x0FDC4ED, 0x0FE110E,
					       0x0FE58D0, 0x0FEB656 };
	uint8_t map[10], tab[79], ref[79], want[79];
	uint32_t i, n, nr, k, bad = 0, ub = 0, u;

	printf("== classic AFH (M6.2): the table, E and the control word against m6-afh.md 7 and 10\n");
	check(ctrl_afh_e(0x789ABC) == 62 && t_afh_e(0x789ABC) == 62 && ctrl_afh_e(0) == 0 &&
	      ctrl_afh_e(0xFFFFFF) == 127 && ctrl_afh_e(0x2AAA) == 127 && ctrl_afh_e(0x1555) == 0,
	      "E of LAP 0x789ABC is 62 (A1, A3, .., A13); 0x2AAA 127, 0x1555 0");
	for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
		cp_hexto(rows[i].map, map, 10);
		n = ctrl_afh_table(map, tab);
		nr = t_afh_tab(map, ref);
		/* the lists of the note, from its ranges */
		memset(want, 0, sizeof(want));
		if (rows[i].n == 59)
			k = t_run(want, t_run(want, t_run(want, t_run(want, 0, 0, 18), 40, 78), 1, 19), 41, 77);
		else if (rows[i].n == 79)
			k = t_run(want, t_run(want, 0, 0, 78), 1, 77);
		else if (!rows[i].mode)
			k = t_run(want, 0, 0, 38);
		else
			k = t_run(want, t_run(want, t_run(want, t_run(want, 0, 0, 8), 62, 70), 1, 9), 61, 69);
		u = ctrl_afh_ctl(n, rows[i].mode, rows[i].slots >> 1, 62);
		if (n != rows[i].n || nr != n || k != n || memcmp(tab, want, 79) || memcmp(ref, want, 79) ||
		    u != rows[i].ctl || t_afh_ctl(n, rows[i].mode, rows[i].slots, 62) != rows[i].ctl) {
			bad++;
			printf("     %s: N %u (ref %u, note %u), control %04x (ref %04x, note %04x)\n",
			       rows[i].tag, n, nr, k, u, t_afh_ctl(n, rows[i].mode, rows[i].slots, 62),
			       rows[i].ctl);
		}
	}
	check(!bad, "the %u rows of m6-afh.md 7: N, the table (even channels up, then odd, zeros "
	      "after; the fallback 0..38 for the empty map) and the control word (E = 62)",
	      (unsigned)(sizeof(rows) / sizeof(rows[0])));
	for (i = 0; i < 7; i++) {
		n = (unit_ctl[i] >> 8) & 0x7FU;
		u = ctrl_afh_ctl(n, (unit_ctl[i] >> 7) & 1U, unit_inst[i], 76);
		if (u != unit_ctl[i] || t_afh_ctl(n, (unit_ctl[i] >> 7) & 1U, unit_inst[i] << 1, 76) != u) {
			ub++;
			printf("     unit %u: %04x, ours %04x\n", i, unit_ctl[i], u);
		}
	}
	check(!ub, "the 7 control words the unit read (m6-afh.md 10, E = 76, the instants from + 4 "
	      "and + 0xC) equal ours");
}

/* the k-th line (from 0) starting with prefix, "" none */
static const char *line_nth(const char *prefix, uint32_t k)
{
	static char line[700];
	const char *p = logbuf;
	size_t n;

	while ((p = strstr(p, prefix)) != 0 && k) {
		k--;
		p++;
	}
	if (!p)
		return "";
	n = strcspn(p, "\n");
	if (n >= sizeof(line))
		n = sizeof(line) - 1;
	memcpy(line, p, n);
	line[n] = 0;
	return line;
}

/* the writes of one map into the block of piconet P and the EBRAM area, from
 * record index *from (only writes there are looked at): + 0, the instant, the
 * map, the table, the control word twice (m6-afh.md 3); 1 when equal */
static int afh_seq(uint32_t *from, uint32_t s, uint32_t v0, uint32_t inst, const uint8_t map[10],
		   const uint8_t tab[79], uint32_t ctl)
{
	const uint32_t blk = BB_AFH + 0x10U * CTRL_CL_P, ar = EB_AFH + 0x5AU * s;
	uint32_t wa[100], ww[100], wv[100], k = 0, i, j;

	wa[k] = blk, ww[k] = 2, wv[k++] = v0;
	wa[k] = blk + 4U + 8U * s, ww[k] = 4, wv[k++] = inst;
	for (i = 0; i < 10; i++)
		wa[k] = ar + i, ww[k] = 1, wv[k++] = map[i];
	for (i = 0; i < 79; i++)
		wa[k] = ar + 10U + i, ww[k] = 1, wv[k++] = tab[i];
	wa[k] = blk + 2U + 8U * s, ww[k] = 2, wv[k++] = ctl;
	wa[k] = blk + 2U + 8U * s, ww[k] = 2, wv[k++] = ctl | 0x8000U;
	for (i = rec_find(*from, 'W', blk), j = 0; i < rec_n && j < k; i++) {
		const struct acc *r = &rec[i];

		if (r->rw != 'W' || !((r->a >= blk && r->a < blk + 0x10U) ||
				      (r->a >= EB_AFH && r->a < EB_AFH + 0xB4U)))
			continue;
		if (r->a != wa[j] || r->w != ww[j] || r->v != wv[j]) {
			printf("     write %u: %08x/%u=%x, expected %08x/%u=%x\n", j, r->a, r->w, r->v, wa[j],
			       ww[j], wv[j]);
			return 0;
		}
		j++;
	}
	*from = i;
	return j == k;
}

/* the AFH writes (block of piconet P, EBRAM areas) from record index from */
static uint32_t afh_writes_from(uint32_t from)
{
	uint32_t n = 0;

	for (; from < rec_n; from++)
		n += rec[from].rw == 'W' && ((rec[from].a >= BB_AFH + 0x10U * CTRL_CL_P &&
					      rec[from].a < BB_AFH + 0x10U * CTRL_CL_P + 0x10U) ||
					     (rec[from].a >= EB_AFH && rec[from].a < EB_AFH + 3U * 0xB4U));
	return n;
}

/* a map line of ours, its instant (piconet counts) and set */
static uint32_t afh_line(uint32_t k, uint32_t *set, uint32_t *n, char *src, const char *map)
{
	char ln[700];
	uint32_t inst;

	snprintf(ln, sizeof(ln), "%s", line_nth("@@OWNCL afh ", k));
	inst = (uint32_t)strtoul(field(ln, "inst"), 0, 16);
	*set = (uint32_t)ufield(ln, "set");
	*n = (uint32_t)ufield(ln, "n");
	snprintf(src, 8, "%s", field(ln, "src"));
	if (strcmp(field(ln, "map"), map))
		*n = 0xFFFFFFFFU;	/* the map logged is not the map sent */
	return inst;
}

/* the master's LMP_set_AFH to our slave (plan 20 M6.2, m6-afh.md): the
 * writes in BBLib2's order and values, the sets in turn as the unit's
 * hardware takes them, ring bit 12 from the instant's count exactly, a late
 * instant, mode 0, the link's end with AFH on, the clock's wrap, and a
 * link without a map as before */
static void t_cl_afh(void)
{
	static const char *const maps[4] = { AFH_DEF, AFH_MIN, AFH_ALL, AFH_OFF };
	static const uint32_t sets[4] = { 0, 1, 0, 1 }, v0s[4] = { 0x44F8, 0x54F8, 0x64F8, 0x54F8 };
	const uint32_t blk = BB_AFH + 0x10U * CTRL_CL_P, mask = CTRL_CLK_MASK;
	uint8_t map[10], tab[79];
	char st[2048], src[8];
	uint32_t up, i, k, ok, s, n, inst[4], seq_ok = 1, from, pend, nat;

	printf("== classic AFH as slave (M6.2): LMP_set_AFH, the sets in turn, ring bit 12, mode 0, the "
	       "end\n");
	/* four maps: 59, 20, 79 channels, then mode 0 with an empty map */
	check(cl_session("60", "features,hostconn,setup,idle:5,afh,idle:20,afh:" AFH_MIN ",idle:20,afh:" AFH_ALL
			 ",idle:20,afhoff,idle:20,detach:19", 1, 0), "%s", reply);
	recording = 1;
	phase = 'k';
	up = rec_n;			/* from here: the link's time (the prep's reset before) */
	run_for(8000000U);
	check(cp.afh_sent == 4 && count_lines("@@OWNCL afh ") == 4 && cp.missed == 0 && !cp.s_bad &&
	      cp_has("501000000008000180") && !cp_pdu(4, 0, 0),
	      "features_res offers AFH capable slave; four LMP_set_AFH taken, none answered (no "
	      "LMP_not_accepted at all); every exchange heard (%u), entries with bit 12 included", cp.ex);
	for (k = 0, from = up; k < 4; k++) {
		inst[k] = afh_line(k, &s, &n, src, maps[k]);
		cp_hexto(maps[k], map, 10);
		t_afh_tab(map, tab);
		ok = s == sets[k] && n == t_afh_tab(map, tab) && inst[k] == cp.afh_inst[k] &&
		     !strcmp(src, "peer") &&
		     afh_seq(&from, s, v0s[k], inst[k], map, tab,
			     t_afh_ctl(n, k < 3, inst[k] << 1, t_afh_e(0x789ABC)));
		if (!ok)
			printf("     map %u: %s\n", k, line_nth("@@OWNCL afh ", k));
		seq_ok &= ok;
	}
	check(seq_ok, "each map: set 0, 1, 0, 1 by + 0 bits 12..13 (0x44F8, 0x54F8, 0x64F8, 0x54F8), "
	      "its instant as sent, the map, the used channel table, the control word (E = 62) without "
	      "and with bit 15, in m6-afh.md 3's order");
	ok = cp.afh_takes == 4;
	for (k = 0; ok && k < 4; k++)
		ok = cp.afh_take_s[k] == sets[k] && cp.afh_take_n[k] == ((inst[k] - cp.clk_ofs) & mask);
	check(ok && (m16(blk) & 0x3000U) == 0x2000U && !(m16(blk + 2U) & 0x8000U) &&
	      !(m16(blk + 0xAU) & 0x8000U),
	      "the model's hardware took each set at its instant (%u takes), + 0 bits 12..13 = 2 at "
	      "the end, the valid bits cleared", cp.afh_takes);
	check(cp.afh_edges == 2 && cp.afh_edge_v[0] == 1 && cp.afh_edge_n[0] == ((inst[0] - cp.clk_ofs) & mask) &&
	      cp.afh_edge_v[1] == 0 && cp.afh_edge_n[1] == ((inst[3] - cp.clk_ofs) & mask) &&
	      cp.afh_runs > 1000,
	      "ring bit 12 on the link's entries from the first map's instant count exactly, off from "
	      "the mode 0 instant exactly (%u changes, %u entries run)", cp.afh_edges, cp.afh_runs);
	for (i = up, ok = 1; i < rec_n; i++)
		ok &= !(rec[i].rw == 'W' && (rec[i].a == blk + 2U || rec[i].a == blk + 0xAU) &&
			rec[i].v == 0x3200U);
	check(ok && !strcmp(field(last_line("@@OWNCL down "), "why"), "peer"),
	      "the master's detach after mode 0: no block reset (0x3200 never written)");
	check(strstr(logbuf, "own: AFH map 59 channels (mode 1) set 0, instant ") &&
	      strstr(logbuf, "own: AFH map 20 channels (mode 0) set 1, instant "),
	      "the own: lines for the first and the mode 0 map");
	status(st, sizeof(st));
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCLASSIC "));
	check(ufield(st, "afh") == 4 && ufield(st, "afhn") == 0 && ufield(st, "lmpbad") == 0,
	      "status: afh=4 afhn=0 (%lu, %lu)", ufield(st, "afh"), ufield(st, "afhn"));
	check(!mdl.gated && !mdl.isr_logs && !mdl.status_writes && !mdl.unknown && !chk.cl_h1_bad &&
	      !chk.bad_kind && !chk.bad_pad && !chk.stale,
	      "no gated access, the handler silent, the ring clean");
	cmd("STOP");

	/* a late instant (20 counts passed when sent) as the first map, then the end with AFH on */
	check(cl_session("60", "features,hostconn,setup,idle:5,afh::-20,idle:40,detach:19", 1, 0), "%s", reply);
	recording = 1;
	phase = 'k';
	up = rec_n;
	for (k = 0; k < 400 && !count_lines("@@OWNCL afh "); k++)
		run_for(10000U);
	run_for(200000U);
	snprintf(st, sizeof(st), "%s", line_nth("@@OWNCL afh ", 0));
	inst[0] = (uint32_t)strtoul(field(st, "inst"), 0, 16);
	nat = (inst[0] - cp.clk_ofs) & mask;
	check(ufield(st, "late") == 1 && ufield(st, "ahead") == 5 && ufield(st, "set") == 0 &&
	      ((inst[0] - cp.afh_inst[0]) & mask) > 20 && ((inst[0] - cp.afh_inst[0]) & mask) < 100,
	      "an instant passed: the piconet clock plus 5 instead, %07x for the master's %07x (%s)",
	      inst[0], cp.afh_inst[0], st);
	cp_hexto(AFH_DEF, map, 10);
	n = t_afh_tab(map, tab);
	from = up;
	check(afh_seq(&from, 0, 0x44F8, inst[0], map, tab, t_afh_ctl(n, 1, inst[0] << 1, 62)),
	      "its writes with that instant and its control word 0x%04x", t_afh_ctl(n, 1, inst[0] << 1, 62));
	check(cp.afh_edges == 1 && cp.afh_edge_v[0] == 1 && cp.afh_edge_n[0] == nat && cp.afh_takes == 1 &&
	      cp.afh_take_n[0] == nat,
	      "5 counts ahead met: bit 12 from that count exactly (entries handed over written again), "
	      "the set taken there");
	status(st, sizeof(st));
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCLASSIC "));
	check(ufield(st, "afh") == 1 && ufield(st, "afhn") == 59 && ctrl_cl_link_up(),
	      "status with AFH on: afh=1 afhn=59");
	pend = rec_n;
	run_for(1500000U);
	k = rec_find(pend, 'W', blk + 2U);
	check(!strcmp(field(last_line("@@OWNCL down "), "why"), "peer") && k < rec_n && rec[k].v == 0x3200U &&
	      rec_find(k, 'W', blk + 0xAU) < rec_n && rec[rec_find(k, 'W', blk + 0xAU)].v == 0x3200U &&
	      rec_find(k, 'W', blk) < rec_n && rec[rec_find(k, 'W', blk)].v == (0x1000U | 0x4000U | 0x4F8U),
	      "the detach with AFH on: the block reset, + 2 = + 0xA = 0x3200, + 0 with bit 14 (0x%04x)",
	      rec_find(k, 'W', blk) < rec_n ? rec[rec_find(k, 'W', blk)].v : 0);
	status(st, sizeof(st));
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCLASSIC "));
	check(ufield(st, "afh") == 1 && ufield(st, "afhn") == 0, "after it: afhn=0");
	cmd("STOP");

	/* mode 0 with AFH never on: ignored; the link as before */
	check(cl_session("60", "features,hostconn,setup,idle:5,afhoff,idle:40,detach:19", 1, 0), "%s", reply);
	recording = 1;
	phase = 'k';
	up = rec_n;
	run_for(3000000U);
	check(cp.afh_sent == 1 && !count_lines("@@OWNCL afh ") && !afh_writes_from(up) &&
	      !cp.afh_edges && cp.afh_runs > 100 && !cp.missed && !cp_pdu(4, 0, 0) &&
	      !strcmp(field(last_line("@@OWNCL down "), "why"), "peer"),
	      "mode 0 before any map: ignored (no line, no AFH write at all, no bit 12, no answer), "
	      "the link as before (%u entries run)", cp.afh_runs);
	status(st, sizeof(st));
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCLASSIC "));
	check(ufield(st, "afh") == 0 && ufield(st, "afhn") == 0, "status afh=0 afhn=0");
	cmd("STOP");

	/* the piconet clock wraps past 2^26 with AFH on (m6-afh.md 8): the map
	 * again into the other set, 5 counts ahead; the ring keeps bit 12 */
	check(cl_session("60", "features,hostconn,setup,idle:5,afh,idle:200,detach:19", 1, 0), "%s", reply);
	cp.clk_ofs = (0U - ticks() - 2400U) & mask;	/* the wrap 3 s from now */
	recording = 1;
	phase = 'k';
	up = rec_n;
	run_for(7000000U);
	inst[0] = afh_line(0, &s, &n, src, AFH_DEF);
	inst[1] = afh_line(1, &k, &i, src, AFH_DEF);
	cp_hexto(AFH_DEF, map, 10);
	t_afh_tab(map, tab);
	from = up;
	ok = afh_seq(&from, 0, 0x44F8, inst[0], map, tab, t_afh_ctl(59, 1, inst[0] << 1, 62)) &&
	     afh_seq(&from, 1, 0x54F8, inst[1], map, tab, t_afh_ctl(59, 1, inst[1] << 1, 62));
	check(count_lines("@@OWNCL afh ") == 2 && !strcmp(src, "wrap") && s == 0 && k == 1 && i == 59 &&
	      (inst[0] & 0x2000000U) && inst[1] >= 5 && inst[1] < 40 && ok &&
	      ufield(line_nth("@@OWNCL afh ", 1), "ahead") == 5,
	      "the clock's wrap: the map again into set 1, instant %07x (the clock plus 5; the first "
	      "%07x), its writes in order", inst[1], inst[0]);
	check(cp.afh_takes == 2 && cp.afh_take_s[1] == 1 && cp.afh_edges == 1 && cp.afh_edge_v[0] == 1 &&
	      strstr(logbuf, "again at the clock's wrap"),
	      "the hardware took set 1 after the wrap; bit 12 stays on (one change only)");
	status(st, sizeof(st));
	snprintf(st, sizeof(st), "%s", last_line("@@OWNCLASSIC "));
	check(ufield(st, "afh") == 1, "status afh=1: the wrap's write is no map of the master's");
	cmd("STOP");
	session_reset();
}

static void t_cl_adv(void)
{
	char st[1024];
	int order;

	for (order = 0; order < 2; order++) {
		printf("== classic: LE advertising every 100 ms %s CLASSIC, with the link up and loopback "
		       "data\n", order ? "after" : "before");
		check(cl_session("60",
				 "features,hostconn,setup,l2conn:4097,l2cfg,data:300,data:600,idle:300,"
				 "data:100,idle:300,detach:19", 1, !order), "%s", reply);
		if (order) {
			run_for(1500000U);
			cmd("ADV 100");
			check(!strncmp(reply, "@@OWN adv rc=1 ", 15) && cp.connected,
			      "ADV with the classic link up: %s", reply);
			chk.interval = 80;
			chk.last_ev = -1;
		}
		run_for(20000000U);
		check(chk.events > 150 && !chk.spacing_bad && !chk.bad_seq && !chk.bad_ch && !chk.bad_kind &&
		      !chk.bad_pad && !chk.stale && !chk.cl_h1_bad,
		      "%u advertising events on time (interval + 0..8 ticks) between the classic entries",
		      chk.events);
		check(cp.data_ok == 3 && !cp.data_bad && cp.heard > 300 && cp.missed == cp.missed_le &&
		      !cp.s_bad && !cp.timeouts,
		      "the link held: %u of %u exchanges heard, every other one fell on an advertising "
		      "entry and was sent again; loopback equal", cp.heard, cp.ex);
		snprintf(st, sizeof(st), "%s", last_line("@@OWNCL down "));
		check(!strcmp(field(st, "why"), "peer") && !mdl.isr_logs && !mdl.gated &&
		      mdl.isr_acc_max <= 120U, "the master's detach ended it; handler silent, at most %u "
		      "accesses per run", mdl.isr_acc_max);
		cmd("STOP");
	}
	session_reset();
}

/* plan 20 (the soak's slow phone reconnects, m8-plan 11.5): an advertising
 * event that falls in a page scan window took its counts (a cut window, a
 * page heard 1.28 s later); with the page scan alone the event waits until
 * just after the window instead, so every window keeps its 9 entries */
static void t_cl_adv_ps(void)
{
	printf("== classic: LE advertising every 100 ms beside the page scan alone: every page scan "
	       "window whole, events in a window's way moved to just after it\n");
	check(cl_session("120", 0, 0, 1), "%s", reply);
	run_for(110000000U);
	chk_cl_end();
	check(chk.cl_ps >= 80 && !chk.cl_ps_bad && !chk.cl_gap_bad && !chk.cl_is && !chk.bad_kind &&
	      !chk.cl_h1_bad, "%u page scan windows, each 9 entries, 1024 counts apart", chk.cl_ps);
	check(chk.events > 1000 && !chk.spacing_bad && !chk.bad_seq && !chk.bad_ch && !chk.bad_pad &&
	      !chk.stale && chk.ev_moved >= 3,
	      "%u advertising events on time (interval + 0..8 ticks), %u of them moved to just after "
	      "a page scan window", chk.events, chk.ev_moved);
	cmd("STOP");
	session_reset();
}

/* m8-plan 11.6, device 1: the only windows still cut were the first after a
 * page scan restart, by the advertising event planned before the new t0
 * existed. The scan started at 100 moments (every count of an advertising
 * interval and more): the first window stays whole every time */
static void t_cl_adv_ps_start(void)
{
	uint32_t k, bad = 0, moved = 0, wins = 0, ev = 0;

	printf("== classic: the page scan started beside advertising at 100 moments: its first window "
	       "whole every time\n");
	for (k = 0; k < 100; k++) {
		session_reset();
		chk_reset(80);
		chk.cl = 1;
		chk.cl_ps_last = chk.cl_is_last = -1;
		cmd("START");
		cmd("ADV 100");
		run_for(300000U + 1250U * k);
		cp_default(0);
		cmd("CLASSIC 2");
		if (strncmp(reply, "@@OWN classic rc=1 ", 19))
			bad++;
		run_for(1500000U);
		chk_cl_end();
		bad += chk.cl_ps_bad + chk.cl_gap_bad + chk.spacing_bad + chk.bad_seq + chk.stale;
		moved += chk.ev_moved;
		wins += chk.cl_ps;
		ev += chk.events;
		cmd("STOP");
	}
	session_reset();
	check(!bad && wins >= 200 && moved >= 1 && ev > 1000,
	      "%u page scan windows over 100 starts, none cut, %u advertising events on time; %u moved "
	      "past a window (%u faults)", wins, ev, moved, bad);
}

static void t_cl_pico(void)
{
	uint32_t n0;

	printf("== classic: the piconet clock event and the half count shift (m5-classic-trace.md 40)\n");
	check(cl_session("60", "features,hostconn,setup,idle:2000", 1, 0), "%s", reply);
	run_for(1500000U);
	n0 = cp.ncmd;
	cp_pico(0);
	run_for(100000U);
	check(cp.ncmd == n0 + 1U && cp.cmds[n0] == 0x4A00 && m16(BB_SHIFT_RELOAD) == 0x1386 &&
	      strstr(logbuf, "@@OWNCL shift t=") && ufield(last_line("@@OWNCL shift "), "rc") == 1,
	      "fine counter 0: 0x4F090E = 0x1386, command 0x4A00 (0x4200 | 1 << 11)");
	cp_pico(4999);
	run_for(100000U);
	cp_pico(17);
	run_for(100000U);
	check(cp.ncmd == n0 + 1U, "within 0x2000 counts no other shift; 17 never");
	run_for(10500000U);
	cp_pico(4999);
	run_for(100000U);
	check(cp.ncmd == n0 + 2U && cp.cmds[n0 + 1U] == 0x4800 && m16(BB_SHIFT_RELOAD) == 1 &&
	      ctrl_cl_link_up(), "after 0x2000 counts, 4999: 0x4F090E = 1, command 0x4800; the link "
	      "goes on");
	check(!mdl.gated && !mdl.isr_logs, "no gated access, the handler silent");
	cmd("STOP");
	session_reset();
}

static void t_cl_refusals(void)
{
	printf("== classic: refusals\n");
	session_reset();
	cmd("CLASSIC 5");
	check(!strcmp(reply, "@@ERR own off"), "before START: %s", reply);
	cmd("START");
	cmd("CLASSIC");
	check(!strcmp(reply, "@@ERR args OWN"), "no seconds: %s", reply);
	cmd("CLASSIC 0");
	check(!strcmp(reply, "@@ERR args OWN"), "0 s: %s", reply);
	cmd("CLASSIC 901");
	check(!strcmp(reply, "@@ERR args OWN"), "901 s: %s", reply);
	cmd("CLASSIC 5 dis");
	check(!strcmp(reply, "@@ERR args OWN"), "a wrong word: %s", reply);
	cmd("CLASSIC STOP");
	check(!strcmp(reply, "@@ERR own noclassic"), "CLASSIC STOP without classic: %s", reply);
	cmd("SCAN 10 10");
	cmd("CLASSIC 5");
	check(!strcmp(reply, "@@ERR own scan"), "while scanning: %s", reply);
	cmd("STOP");
	cmd("START");
	cmd("ADV 200 conn");
	cmd("CLASSIC 5");
	check(!strcmp(reply, "@@ERR own link"), "while connectable advertising runs: %s", reply);
	cmd("STOP");
	cmd("START");
	cmd("CLASSIC 5");
	check(!strncmp(reply, "@@OWN classic rc=1 ", 19), "%s", reply);
	cmd("CLASSIC 5");
	check(!strcmp(reply, "@@ERR own classic"), "twice: %s", reply);
	cmd("ADV 200 conn");
	check(!strcmp(reply, "@@ERR own classic"), "ADV conn while classic: %s", reply);
	cmd("SCAN 10 10");
	check(!strcmp(reply, "@@ERR own classic"), "SCAN while classic: %s", reply);
	cmd("CLASSIC STOP");
	check(!strcmp(reply, "@@OWN classic stop rc=1 link=0"), "CLASSIC STOP: %s", reply);
	run_for(100000U);
	check(!strcmp(field(last_line("@@OWNCL end "), "why"), "stop") && !heap_live,
	      "scans off, @@OWNCL end why=stop, the state freed");
	heap_fail = 1;
	cmd("CLASSIC 5");
	heap_fail = 0;
	check(!strcmp(reply, "@@ERR own nomem") && !heap_live, "no heap: %s", reply);
	cmd("CLASSIC 5");
	check(!strncmp(reply, "@@OWN classic rc=1 ", 19), "again afterwards: %s", reply);
	cmd("STOP");
	session_reset();
}
#endif

static int test_main(const char *exp_path)
{
	swt_init(&timers);
	if (!load_expected(exp_path)) {
		printf("FAIL cannot read %s\n", exp_path);
		return 1;
	}
	printf("ok   %u lines of %s\n", exp_n, exp_path);
#if CTRL_KEY_MISSING && !CTRL_HCI
	/* check.sh's second build: only what the switch changes */
	t_cl_supervision();
	printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "all own controller checks passed "
	       "(CTRL_KEY_MISSING 1)", failures);
	return failures ? 1 : 0;
#endif
	t_bringup_and_adv();
	t_failures();
	t_refusals();
	t_isr_cases();
	t_peek();
	t_blackout();
	t_scan_setup();
	t_scan_ring();
	t_scan_rx();
	t_scan_refusals();
	t_scan_15min();
	t_link_csa();
	t_link_main();
	t_link_procs();
	t_link_supervision();
	t_link_cycles();
	t_link_refused();
	t_link_timing();
	t_link_window(exp_path);
	t_skip_rows();
	t_skip_refusals();
#if !CTRL_HCI
	t_cl_sync();
	t_cl_scan();
	t_cl_link(0, 1);
	t_cl_link(1, 0);
	t_cl_hold();
	t_cl_refused();
	t_cl_supervision();
	t_cl_mute();
	t_afh_values();
	t_cl_afh();
	t_cl_adv();
	t_cl_adv_ps();
	t_cl_adv_ps_start();
	t_cl_pico();
	t_cl_refusals();
	t_entropy();
	t_cmd_heap();
#endif
	t_link_15min();
	t_hour();
	printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "all own controller checks passed",
	       failures);
	return failures ? 1 : 0;
}

/* ---- pty mode: a simulator for tools/tbx.py ----------------------------------------------------- */

static uint64_t mono_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000U + (uint64_t)ts.tv_nsec / 1000U;
}

/* "@@SIM FREEZE 0|1", "@@SIM ADPLL <n>", "@@SIM NOBOARD 0|1", "@@SIM SEQ", "@@SIM AIR
 * <period ms> <header hex> <length|-> <aa:bb:cc:dd:ee:ff> <rssi> <data hex|->" (an
 * advertiser, M3), "@@SIM AIROFF" (all of them gone), "@@SIM CENTRAL [<script>]" (the
 * central of M4.1 with the trace's parameters, armed: it connects at the second
 * connectable advertising event; the default script without one), "@@SIM CENTRALOFF",
 * "@@SIM MASTER [<script>]" (the classic master of M5.1: it takes inquiry responses and
 * pages our classic address at once; the default script without one), "@@SIM MASTEROFF" */
static void sim_line(const char *s)
{
	char len[8], addr[24], data[80];
	unsigned period, hdr;
	int rssi;

	if (!strncmp(s, "AIR ", 4) && sscanf(s + 4, "%u %x %7s %23s %d %79s", &period, &hdr, len, addr,
					     &rssi, data) == 6 && period) {
		air_add(hdr, addr, rssi, strcmp(data, "-") ? data : "", strcmp(len, "-") ? atoi(len) : -1,
			period * 1000U, period * 1000U);
	} else if (!strcmp(s, "AIROFF")) {
		memset(air, 0, sizeof(air));
	} else if (!strcmp(s, "CENTRAL") || !strncmp(s, "CENTRAL ", 8)) {
		cen_default(s[7] ? s + 8 : 0);
	} else if (!strcmp(s, "CENTRALOFF")) {
		memset(&cen, 0, sizeof(cen));
#if !CTRL_HCI
	} else if (!strcmp(s, "MASTER") || !strncmp(s, "MASTER ", 7)) {
		cp_default(s[6] ? s + 7 : 0);	/* pages our classic address at once (M5.1) */
		memcpy(cp.target, ctrl_cl_addr(), 6);
		cp.page_at = now_us + 1;
		cp.inquire = 1;
	} else if (!strcmp(s, "MASTEROFF")) {
		memset(&cp, 0, sizeof(cp));
#endif
	} else if (!strncmp(s, "FREEZE ", 7))
		frozen = atoi(s + 7);
	else if (!strncmp(s, "ADPLL ", 6))
		adpll_busy_reads = (uint32_t)atoi(s + 6);
	else if (!strncmp(s, "NOBOARD ", 8))
		no_board = atoi(s + 8);
	else if (!strcmp(s, "SEQ")) {
		s16(BB_ST_SEQ, 1);
		force_any = 1;
	} else {
		log_bare("@@SIMERR %s", s);
		return;
	}
	log_bare("@@SIMOK %s", s);
}

static int pty_main(void)
{
	static const char end_line[] = "@@SIM END";
	struct cmd_line line;
	struct termios t;
	struct cmd c;
	char *name, raw[200];
	uint32_t end_n = 0, raw_n = 0;
	uint64_t t0 = mono_us();
	uint8_t ch;
	int slave;

	pty_mode = 1;
	memset(&line, 0, sizeof(line));
	pty = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (pty < 0 || grantpt(pty) || unlockpt(pty) || !(name = ptsname(pty))) {
		perror("host_ctrl: pty");
		return 2;
	}
	slave = open(name, O_RDWR | O_NOCTTY);
	if (slave < 0 || tcgetattr(slave, &t)) {
		perror("host_ctrl: pty slave");
		return 2;
	}
	cfmakeraw(&t);
	tcsetattr(slave, TCSANOW, &t);
	printf("PTY %s\n", name);
	fflush(stdout);
	swt_init(&timers);
	model_reset();
	for (;;) {
		struct pollfd p = { .fd = pty, .events = POLLIN };
		uint64_t real = mono_us() - t0;

		if (real > 300000000U) {
			fprintf(stderr, "host_ctrl: no @@SIM END in 300 s\n");
			return 3;
		}
		if (now_us < real)
			run_for(real - now_us < 200000U ? real - now_us : 200000U);
		if (poll(&p, 1, 2) <= 0 || !(p.revents & POLLIN) || read(pty, &ch, 1) != 1)
			continue;
		if (ch == '\n') {
			raw[raw_n < sizeof(raw) ? raw_n : sizeof(raw) - 1] = 0;
			if (!strncmp(raw, "@@SIM ", 6) && strcmp(raw, end_line))
				sim_line(raw + 6);
			raw_n = 0;
		} else if (raw_n < sizeof(raw)) {
			raw[raw_n++] = (char)ch;
		}
		end_n = ch == (uint8_t)end_line[end_n] ? end_n + 1 : ch == '@';
		if (end_n == sizeof(end_line) - 1)
			break;
		if (!cmd_line_feed(&line, ch))
			continue;
		cmd_parse(line.buf, &c);
		if (c.type == CMD_OWN)
			own_cmd(line.buf + c.value);
		else if (c.type == CMD_BT) {
			if (!bt_peek_cmd(line.buf + c.value))
				log_bare("@@ERR args BT");
		} else if (c.type == CMD_BADARGS)
			log_bare("@@ERR args %s", c.name);
		else
			log_bare("@@ERR unknown %s", c.name);
	}
	printf("SIM gated=%u rf_after=%u isr_logs=%u isr_runs=%u isr_acc_max=%u lines=%u "
	       "central_events=%u central_heard=%u bad_dma=%u\n", mdl.gated, mdl.rf_after, mdl.isr_logs,
	       mdl.isr_runs, mdl.isr_acc_max, line.lines, cen.nev, cen.heard, cen.bad_dma);
	return 0;
}

#ifndef HOST_CTRL_LIB
int main(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "pty"))
		return pty_main();
	if (argc >= 3 && !strcmp(argv[1], "test")) {
		verbose = argc >= 4 && !strcmp(argv[3], "-v");
		return test_main(argv[2]);
	}
	fprintf(stderr, "usage: host_ctrl test <ctrl-expected.txt> [-v] | host_ctrl pty\n");
	return 2;
}
#endif
