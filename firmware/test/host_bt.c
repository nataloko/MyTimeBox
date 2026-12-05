/*
 * host_bt.c: Bluetooth stage 2 on the host (analysis/bt/07-stage2-plan.md
 * section 3.11): the real BTstack v1.8.3 (third_party/btstack, unmodified)
 * with the firmware's own bt/bt_port.c, bt/bt_host.c, bt/bt_hci.c and
 * platform/flash.c, built as the shipped firmware is (CTRL_HCI, CTRL_OWN:
 * BTstack on our own controller), against the fake of our controller's
 * HCI layer in test/host_hcictl.c (ctrl_hci.c's commands and answers, the
 * ring, the bt_hw_* bring up) and a scripted peer: a phone (classic) and an
 * LE central, with made up addresses and keys. Until plan 20 M8.4 the
 * controller was a fake BBLib2 (test/host_bblib.c with bt/bt_hw.c); the
 * cases moved with every check of the shared code, and only the checks of
 * BBLib2 itself went (its Reset time, the IRQ 9 mask test, its private heap,
 * its held command slots and refused scan changes). Nothing here is
 * hardware: time is a counter, the flash a 16 MiB array behind the stage 1
 * routines, the heaps the firmware's own heap.c.
 *
 *   host_bt [-v]         runs the cases below and prints one "ok" / "FAIL"
 *                        line per check, "NUM name value" figures, "INFO"
 *                        lines, the @@BT reply lines of the command link
 *                        and the HCI commands BTstack sent ("SEEN");
 *                        -v adds the firmware's log of every boot
 *
 *   1  start up: working state, the commands the controller received, no
 *      Reset resend, no shim answer, every command one the controller knows,
 *      the time
 *   2  classic Just Works pairing from a phone, the key in the key region
 *   3  a power cycle on the same flash: Link_Key_Request answered with the
 *      stored key, a negative reply for an unknown peer
 *   4  ACL credits with and without Number_Of_Completed_Packets
 *   5  key bank migration with a link up after the erase ahead: no erase
 *   6  bt off / bt on 20 times: no leak in either private heap or the
 *      global heap
 *   7  shutdown with two links: Disconnect sent, stop within 500 ms
 *   8  LE: connect, ATT read of the device name, Security Manager Just
 *      Works, bond stored, reconnect with the stored key after a power cycle
 *   9  addresses: generated once, kept over restart and BT FORGET, new after
 *      BT NEWADDR, never reserved, two units differ
 *   10..14  more of the device: start failures and their clean up, the
 *      boot start, pairing mode, the second link (BT IRQMASK refused: no IRQ
 *      mask test on our controller),
 *      the capacity of the key store, erase ahead at the boot start, the 32
 *      bit clock wrap, idle links
 *   15  a damaged key region: entry lengths that would make BTstack's TLV
 *      iterator loop for ever (0xFFFFFFF5..0xFFFFFFF8) or jump back, in the
 *      bank it opens (no hang, radio off, step=keys, BT ERASEKEYS, a clean
 *      start with new addresses) and in the other bank only; a failed read
 *      while opening; a key write that fails its read back while running;
 *      the setting bt off: the region is not touched
 *   16  BT OFF before the boot start, the erase ahead held back while a
 *      sound plays, ACL refusals give the credit back, BT CONNECT to the
 *      stored phone (stored key, encryption, echo keep alive, 120 s,
 *      BT DISCONNECT, a peer that does not answer, no stored phone)
 *   17..24  Bluetooth stage 4b, the A2DP sink (analysis/bt/09-stage4-plan.md
 *      3.3): the phone also plays an AVDTP source (L2CAP on PSM 0x19, Discover,
 *      capabilities, Set_Configuration, Open, media channel, Start, media
 *      packets of 370 bytes from the canned stage 3 clip, Suspend, Close,
 *      Abort) against BTstack's AVDTP code, bt_host.c's handlers and the real
 *      pipeline (drivers/a2dp.c, sbcdec.c); the player is a model that pulls
 *      blocks on virtual time
 *      17  a full session: replies, BT STATUS, the log, the player, the
 *          display hold, the delay report, link loss
 *      18  the configuration validator: refusals and their codes, 48 kHz
 *      19  PCM out bit exact with the stage 3 decode of the clip
 *      20  a 60 ms main loop gap against the 4 KiB receive ring
 *      21  every stop path (suspend, close, abort, signalling released,
 *          link down, BT OFF, power off): audio_stop, the sink closed, the
 *          hold released after BT_A2DP_HOLD_MS, the heaps back
 *      22  20 streams in one session and 20 over reconnects: heaps level,
 *          BTstack's heap peak
 *      23  TONE and BEEP while streaming (app/audiocmd.c linked)
 *      24  a stream and an LE link at once
 *      25  BT HOLD OFF during a stream, a Start while BT OFF runs, Reconfigure
 *          of an unplayable configuration, flushes, the two line summary
 *      26  the Pixel 8a's media packets (step 4.3, 2026-11-13): the unit offers
 *          MTU 672 on the media channel; 5 frames of bitpool 53 in one
 *          608 byte packet arrive whole (none refused, none lost)
 *   27..35  Bluetooth stage 5, AVRCP (connect, volume, keys, D1, glare, restart)
 *   36..40  stage 5 D7, the reconnect at power on: the phone answers the page
 *      (the unit opens A2DP, AVRCP by D1, D9, a stream), the phone is away
 *      (30 s of pages, BT RECONNECT, BT PAIR stops it), the phone connects
 *      first (the page cancelled), BT OFF / ON, no stored key and the last
 *      phone used; 41 its corners (another device or the phone connecting
 *      during a page that goes on, a refused page, an answer after the stop,
 *      the link down before encryption, BT FORGET while paging)
 *   42..48  plan 11, the update link (bt/bt_upd.c, platform/updstep.c, app/slot.c, platform/flash.c): the PC
 *      is a scripted classic peer that speaks RFCOMM by hand (L2CAP PSM 3, SABM/UA, PN with credit based flow
 *      control, MSC, UIH with FCS and credit bytes) and the TBXF frames of the updater, against the real slot logic
 *      on the 16 MiB flash array with a file table as our install leaves it (build/timebox-ownhost.bin is the image)
 *      42  the PC, bonded and encrypted, opens channel 7: READY v2 names the inactive slot (slot A or B running),
 *          BT STATUS upd=link, then upd=writing after a change
 *      43  a whole image into slot B in 667 byte packets, never more packets in flight than credits, ring drops 0
 *          and peak below 4 KiB, whole slot CRC, SWITCH: ACK, power_soft_reset after about 300 ms (the sound stopped
 *          and the settings saved first, 2026-11-20: a once alarm that rang during the link stays off), the table and
 *          the trial record
 *      44  a link lost mid transfer, a new link resumes by the CRC compare
 *      45  refusals: a bonded device whose key is gone, an unbonded one, a second session, SWITCH without a CRC
 *          or with a wrong one, a REBOOT frame
 *      46  the PC never becomes the last phone (LPHN)   47  a tone playing is stopped when the link opens
 *      48  the reboot after SWITCH: the host closes the channel at once; a new link before the reset has no slot
 *          (noslot); a SWITCH that fails at the table step, then a WRITE writes a new change note
 *      47 also: a ringing alarm (plan 12, app/alarm.c, its beep: the radio stays on) ends when the link opens
 *   50..55  plan 11 R8, the update host (the peer of the last update link, tag UHST): its AVDTP and AVCTP channels
 *      refused (PSM not supported), never the last phone, never paged by D7
 *      50  the PC's A2DP and AVRCP after its update link: refused, the link and the session stay, D7 pages the phone
 *      51  the PC opened A2DP before its update link: closed then, the last phone back to the phone before (LPH2),
 *          or none without one (D7 pages nobody)
 *      52  5 A2DP retries: each refused, no key store write, one log line (rate limited)
 *      53  the phone with an update host stored: A2DP, AVRCP, the last phone as before
 *      54  BT FORGET deletes the update host: the PC's A2DP accepted again
 *      55  power cuts at every key region program of the learning: the store opens, the PC never the last phone,
 *          the next update link ends right
 *      74  BT FORGET <addr>: one peer's bond (the PC with the update host, the phone with the last phone, the LE central
 *          with its CCCD and BTV tags); the others stay; refused with that peer's link up; 0/0 for an unknown peer
 *   56  plan 12 D3, plan 18 R2: an alarm rings (app/alarm.c linked, its tune a stand in for the VOICE prompt that
 *      takes MP3_SRC_HEAP of heap like the mono MP3 decoder and is refused only by memory, as voice.c does) while
 *      the phone streams: our sink stops at once, the phone gets an AVRCP PAUSE, suspends, and the tune plays with
 *      the radio on; a stream start during the ring is refused (no sink) and the phone paused again; the ring
 *      stops, the radio never stopped, no PLAY (R5); a second ring with a phone that ignores the pause: A2DP
 *      closed after 1 s (the link and AVRCP stay), then the tune with the radio on; the heap consistent
 *   57..60  plan 13 step 13.0, the app link over LE (bt_host.c's GATT service, timebox.gatt): the LE central plays an
 *      ATT client (discovery, writes, MTU exchange, Prepare and Execute Write, the reply notifications put together)
 *      57  the scan response with the service UUID; the database (Service Changed, our service, command and reply
 *          with their properties and CCCDs); writes refused with "insufficient encryption" before pairing; Just
 *          Works with bonding; PING and LESTAT by notification at MTU 23, 64 and 517, each piece at most MTU - 3;
 *          unknown and too long lines, a long write; "@@TBX BT LE" gives the LESTAT line; the log lines
 *      58  a power cycle, then the stored LE key twice: encrypted without pairing, the reply CCCD back with the bond
 *      59  the same beside a classic A2DP stream with AVRCP up: advertising stays on, pairing, notifications, the
 *          stream clean, BTstack's heap peak (8,200 bytes: BT_HOST_HEAP_BYTES 9,500 since plan 13), the stored key
 *          again while the stream plays
 *      60  LE pairing beside a classic link alone: the stall after the first LE_Rand noted in case 24 was the fake
 *          phone's (see the comment before case 57)
 *   61..65  plan 13 step 13.1 (app/commands.c linked, with a made up unit behind it): 61 every command of the allow
 *      list (plan 18: ALARM SNOOZE too) and bad arguments of them over the serial link (cmd_handle) and over LE,
 *      the replies compared, the
 *      pieces against the MTU; 62 the refused lines change nothing, @@ERR busy, INFO, a settings change, a long
 *      write; 63 the pairing mode gate (D5): LE and classic pairing refused outside pairing mode (one log line per
 *      peer per 10 s), accepted in it; 64 stored keys and bonds without pairing mode; 65 Service Changed over six
 *      boots with the database version raised (bt_gatt_db_version): stored at the bond, quiet, sent, unconfirmed,
 *      confirmed, indications off, BT FORGET; a refused att_server_indicate retried, a re-encryption while the
 *      indication waits; 63 also: pairing mode over between the IO capabilities and the confirmation
 *   66  a STATUS reply longer than BT_LE_OUT: whole lines, then @@ERR full; lines with control bytes refused
 *   68  plan 23, auto connect (the setting auto_connect, README "D7 reconnect"): off at the start: no D7 page,
 *      BT RECONNECT refused; turned off while D7 pages: stopped; the search after the phone's link timed out
 *      (08: a page every 30 s for 10 minutes, then none; 22 the same; 13 and 15: none); the search stopped by
 *      another device connecting, by pairing mode, by AUTOCONN OFF; the phone connecting itself during the
 *      search, a second search after its next timeout; the phone answering a page of the search
 *   Since plan 13 step 13.1 every case that makes a new bond puts the unit in pairing mode first (pair_mode: BT PAIR
 *   1, over a second later)
 *
 * Every "boot" (a power cycle: BTstack's and our statics start fresh, the
 * flash stays) is a forked child of the test driver, which itself never
 * starts BTstack; the flash lives in shared memory so the next boot sees
 * what the last one wrote. Cases that do not power cycle (bt off / bt on)
 * run in one child: BTstack's own statics are not zeroed between them as
 * the firmware does at every start (bt_port.c reset_statics, linker
 * sections of the target); a leak or stale state in BTstack itself would
 * still show in the heaps.
 *
 * The peer follows the Bluetooth Core order of HCI events (Vol 2 Part E
 * and F, Vol 3 Part C and H) and BTstack's own handling (hci.c, sm.c).
 * check_bt_host.py runs this program and checks its output.
 *
 * Expected failures of the firmware under test (bugs these tests found,
 * not fixed here) are marked XFAIL(...): they print "XFAIL" and do not
 * fail the run; two are marked (BTstack's AVDTP acceptor after a refused
 * Set_Configuration, and the rate controller with on time packets).
 */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#define STAGE1_H			/* flash.c without stage 1 (as host_store_units.c) */
#define FLASH_HOST
#define S1_THUNK_LIT 0x008011C4U
#define R_IRQ_MASK   0x00401000U
#define IRQ_BT       9U

static uint32_t fake_irq_mask = 0x00180000U, fake_thunk = 0x00805011U, fake_other;
static volatile uint32_t *fake_reg(uint32_t a)
{
	if (a == R_IRQ_MASK)
		return &fake_irq_mask;
	if (a == S1_THUNK_LIT)
		return &fake_thunk;
	return &fake_other;
}
#define REG32(a) (*fake_reg(a))

#include "platform.h"
#include "drivers.h"
#include "app.h"
#include "audio.h"
#include "bt.h"
#include "bt_host.h"
#include "vis.h"
#include "a2dp.h"
#include "mp3src.h"
#include "sbcdec.h"
#include "hci_link.h"
#include "ctrl.h"
#include "host_hcictl.h"

#include "btstack_config.h"
#include "hci.h"
#include "hci_cmd.h"
#include "bluetooth.h"
#include "btstack_util.h"
#include "btstack_tlv.h"
#include "l2cap.h"
#include "gap.h"
#include "ble/att_db.h"
#include "ble/sm.h"
#include "ble/att_server.h"
#include "host_bt_aes.h"
#include "updproto.h"
#include "classic/sdp_server.h"
#include "classic/sdp_util.h"

#define UL(x) ((unsigned long)(x))
#define NELEM(a) (sizeof(a) / sizeof((a)[0]))

/* ---- the shared world: flash and results ---------------------------------------------------- */

#define CHIP_BYTES 0x1000000U
#define BOARD_AT   0x002DF000U

struct shared {
	uint32_t checks, failures, xfails, xpass;
	uint8_t chip[CHIP_BYTES];
	/* figures one boot hands to the next, and to the report */
	uint8_t bd[6], le[6];
	uint32_t n_a, n_b, n_c;
	uint8_t blob[64];
	uint8_t keys_snap[FLASH_KEYS_SIZE];	/* case 55: the key region before the cuts */
};
static struct shared *sh;
static uint32_t boot_failed;

/* the unit's name (plan 14 D3): BT_NAME and the last two bytes of the
 * stored classic address, "MyTimeBox-2110" for 02:00:00:01:21:10 */
static const char *unit_name(void)
{
	static char n[24];
	uint8_t bd[6], le[6];

	if (!bt_port_get_addrs(bd, le))
		return "(no stored address)";
	snprintf(n, sizeof(n), BT_NAME "-%02X%02X", bd[1], bd[0]);
	return n;
}		/* a check failed in this boot: its log is printed */

static void check_(int ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void check_(int ok, const char *fmt, ...)
{
	va_list ap;

	sh->checks++;
	if (!ok) {
		sh->failures++;
		boot_failed = 1;
	}
	printf(ok ? "ok   " : "FAIL ");
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
	fflush(stdout);
}
#define CHECK(cond, ...) check_(!!(cond), __VA_ARGS__)

/* a check that currently fails because of a firmware bug: it must still
 * be written as the firmware should behave; the run does not fail, but
 * check_bt_host.py lists the bug. If it starts to pass, that shows too. */
static void xfail_(int ok, const char *bug, const char *fmt, ...)
	__attribute__((format(printf, 3, 4), unused));
static void xfail_(int ok, const char *bug, const char *fmt, ...)
{
	va_list ap;

	sh->checks++;
	if (ok)
		sh->xpass++;
	else
		sh->xfails++;
	printf(ok ? "XPASS " : "XFAIL ");
	printf("[%s] ", bug);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
	fflush(stdout);
}
#define XFAIL(cond, bug, ...) xfail_(!!(cond), bug, __VA_ARGS__)

static void num(const char *name, unsigned long v)
{
	printf("NUM %s %lu\n", name, v);
	fflush(stdout);
}

/* ---- time, critical sections, interrupts, heap, timers ------------------------------------------ */

static uint64_t now_us = 1000000;
static uint64_t t_start_us = 1000000;	/* a boot starts at this uptime (test 14 starts near the 32 bit millisecond wrap) */
static uint32_t cpsr_i;

uint64_t uptime_us(void) { return now_us; }
uint32_t uptime_ms(void) { return (uint32_t)(now_us / 1000U); }
void delay_us(uint32_t us) { now_us += us; }
void delay_ms(uint32_t ms) { now_us += (uint64_t)ms * 1000U; }
void wdt_feed(void) { }

uint32_t crit_enter(void)
{
	uint32_t old = cpsr_i ? CPSR_I : 0;

	cpsr_i = 1;
	return old;
}

void crit_exit(uint32_t saved)
{
	cpsr_i = saved & CPSR_I ? 1 : 0;
}

/* BT PEEK (bt_hci.c) is not driven here (test/check_bt_sim.py tests it): every read aborts */
uint32_t probe_read32(uint32_t addr, uint32_t *val) { (void)addr; (void)val; return 0; }
uint32_t probe_read16(uint32_t addr, uint32_t *val) { (void)addr; (void)val; return 0; }

static void (*irq_fn[32])(void);
static uint32_t irq_mask;
void irq_attach(uint32_t line, void (*fn)(void)) { irq_fn[line & 31] = fn; }
void irq_line_enable(uint32_t line) { irq_mask |= 1U << line; }
void irq_line_disable(uint32_t line) { irq_mask &= ~(1U << line); }

#define HOST_HEAP 57840U		/* the firmware's heap: the CTRL=own HOST=1 build after plan 20 M8.4
				 * (build.sh's heap: line, 2026-12-05; 67,312 for BBLib2's stage 4b
				 * build until then) */
static struct heap gheap;
static uint64_t gheap_mem[HOST_HEAP / 8];
void *mem_alloc(uint32_t n) { return heap_alloc(&gheap, n); }
void mem_free(void *p) { heap_free(&gheap, p); }

static struct swt_set timers;
int timer_start(uint32_t delay_us_, uint32_t period_us, swt_cb cb, void *arg)
{
	return swt_start(&timers, uptime_us(), delay_us_, period_us, cb, arg);
}
void timer_stop(int id) { swt_stop(&timers, id); }

uint32_t stack_irq_used(void) { return 168; }
uint32_t stack_irq_size(void) { return 876; }
enum tick_mode tick_get_mode(void) { return TICK_IRQ; }

static void (*loop_hook)(void);
void platform_set_loop_hook(void (*fn)(void)) { loop_hook = fn; }

/* the registers the fake controller's bring up writes (host_hcictl.c: 0x4000C8, 0x400010): a plain memory */
static uint32_t regs_addr[32], regs_val[32], regs_n;
uint32_t host_bt_rd(uint32_t a)
{
	uint32_t i;

	for (i = 0; i < regs_n; i++)
		if (regs_addr[i] == a)
			return regs_val[i];
	return a ^ 0x5A5A0000U;
}
void host_bt_wr(uint32_t a, uint32_t v)
{
	uint32_t i;

	for (i = 0; i < regs_n; i++)
		if (regs_addr[i] == a) {
			regs_val[i] = v;
			return;
		}
	if (regs_n < NELEM(regs_addr)) {
		regs_addr[regs_n] = a;
		regs_val[regs_n++] = v;
	}
}

uint32_t ana_set_wait_limit(uint32_t us) { (void)us; return 0; }
uint32_t ana_read(uint32_t reg, uint32_t *val) { (void)reg; *val = 0x0319; return 1; }
uint32_t ana_write(uint32_t reg, uint32_t data) { (void)reg; (void)data; return 1; }

/* ---- the unit: settings, audio, RTC and ADC noise ------------------------------------------------- */

static struct settings cur_settings = {
	.bright = 8, .volume = 30, .bt = 1, .hour_auto = 1, .minute_rgb = { 255, 255, 255 },
	.night_bright = 1, .night_from = NIGHT_FROM_DEFAULT, .night_to = NIGHT_TO_DEFAULT,
	.auto_connect = 1,		/* plan 23: the default; D7 and the search page */
	/* plan 24: alarms 1 and 2 in use with the default snooze (3..10 free) */
	.alarm = { { .use = ALARM_USED, .snooze = ALARM_SNOOZE_DEFAULT },
		   { .use = ALARM_USED, .snooze = ALARM_SNOOZE_DEFAULT } },
};
/* bt_host.h: timebox.gatt's version as this build sees it (case 64 raises it between boots) */
uint32_t bt_gatt_db_version = 1;
static uint32_t settings_updates, settings_loud;
const struct settings *settings_get(void) { return &cur_settings; }
void settings_update(const struct settings *s, const char *why)
{
	if (why)			/* a loud update: the real settings.c logs its long line */
		settings_loud++;
	cur_settings = *s;
	settings_updates++;
}
uint32_t audio_busy_flag(void);
/* plan 12 (app/alarm.c, cases 47 and 56): no valid time (no alarm rings by itself), no display */
uint32_t clock_now(struct caltime *t) { (void)t; return 0; }
void clock_set_time(const struct caltime *t, uint64_t at_us) { (void)t; (void)at_us; }
void clock_alarm_screen(uint32_t on) { (void)on; }
uint32_t clock_display_off(void) { return 0; }
uint32_t rtc_write(const struct caltime *t) { (void)t; return 0; }
/* clock.c's frame timer drives the alarms */
static void alarm_timer(int id, void *arg)
{
	(void)id;
	(void)arg;
	alarm_tick();
}

/* Bluetooth stage 4b: the player and the display hold as far as bt_host.c's
 * A2DP sink uses them. The player is a small model of audio.c: it takes
 * the 8 KiB ring from the heap, pulls one block of 128 frames from the
 * source every 128 / rate seconds of virtual time (from the simulated main
 * loop, after BTstack's pass), keeps at most 16 blocks of lateness (the
 * ring: more is a gap, counted as late blocks and skipped), collects what
 * the source gives, and closes the source when it says AUDIO_FILL_END. The
 * amplifier's wake up lead in (about 250 ms on the unit) is pl.lead_us,
 * default 0 */
static struct audio_source *audio_src;
static struct {
	uint64_t last_us, acc;		/* acc: frames x 1e6 owed to the DAC */
	uint32_t lead_us;		/* silence before the first block is pulled */
	uint32_t plays, refused, stop_calls, stops, ends, blocks, late, short_fills, fill_calls;
	uint32_t fail_next;		/* audio_play_source refuses the next call */
	void *ring;			/* the DMA ring (heap) */
	int16_t *rec;			/* what the source gave */
	uint64_t rec_n, rec_max;	/* frames */
	uint32_t media_hold_on, media_hold_off, media_hold_calls;
	uint32_t media_hold_alarm;	/* plan 18: the alarm holds the animations */
	/* plan 21: app/vis.c's entries (the visualiser itself: test/host_vis.c) */
	const struct audio_source *vis_src;
	uint32_t vis_starts, vis_stops, vis_updates;
} pl;
#define PL_RING_BYTES (AUDIO_RING_BLOCKS * AUDIO_BLOCK_BYTES)

static void pl_close(void)
{
	struct audio_source *s = audio_src;

	audio_src = 0;
	if (pl.ring) {
		mem_free(pl.ring);
		pl.ring = 0;
	}
	if (s && s->close)
		s->close(s);
}

int audio_play_source(struct audio_source *s)
{
	if (pl.fail_next) {
		pl.fail_next = 0;
		pl.refused++;
		return -1;
	}
	if (audio_src)
		pl_close();
	pl.ring = mem_alloc(PL_RING_BYTES);
	if (!pl.ring || (s->open && s->open(s))) {
		if (pl.ring)
			mem_free(pl.ring);
		pl.ring = 0;
		pl.refused++;
		return -1;
	}
	audio_src = s;
	pl.plays++;
	pl.last_us = now_us;
	pl.acc = 0;
	return 0;
}
void audio_stop(void)
{
	pl.stop_calls++;
	if (audio_src) {
		pl.stops++;
		pl_close();
	}
}
/* plan 18: as audio_stop here (this player has no hold) */
void audio_release(void)
{
	audio_stop();
}
static void pl_pump(void)
{
	static const uint64_t BLOCK = (uint64_t)AUDIO_BLOCK_FRAMES * 1000000U;
	uint64_t dt = now_us - pl.last_us, due;
	int16_t blk[2 * AUDIO_BLOCK_FRAMES];
	int32_t n;

	pl.last_us = now_us;
	if (!audio_src)
		return;
	if (pl.lead_us) {
		if (dt <= pl.lead_us) {
			pl.lead_us -= (uint32_t)dt;
			return;
		}
		dt -= pl.lead_us;
		pl.lead_us = 0;
	}
	pl.acc += dt * audio_src->rate;
	due = pl.acc / BLOCK;
	if (due > AUDIO_RING_BLOCKS) {		/* the ring ran dry: those blocks played silence */
		pl.late += (uint32_t)(due - AUDIO_RING_BLOCKS);
		pl.acc -= (due - AUDIO_RING_BLOCKS) * BLOCK;
	}
	while (audio_src && pl.acc >= BLOCK) {
		pl.acc -= BLOCK;
		pl.fill_calls++;
		n = audio_src->fill(audio_src, blk, AUDIO_BLOCK_FRAMES);
		if (n == AUDIO_FILL_END) {
			pl.ends++;
			pl_close();
			break;
		}
		if (n < (int32_t)AUDIO_BLOCK_FRAMES)
			pl.short_fills++;
		if (pl.rec && n > 0 && pl.rec_n + (uint32_t)n <= pl.rec_max)
			memcpy(pl.rec + 2 * pl.rec_n, blk, (size_t)n * 4U);
		if (n > 0)
			pl.rec_n += (uint32_t)n;
		pl.blocks++;
	}
}
void audio_get_status(struct audio_status *st) { memset(st, 0, sizeof(*st)); }
void media_hold(uint32_t on)
{
	pl.media_hold_calls++;
	if (on)
		pl.media_hold_on++;
	else
		pl.media_hold_off++;
}
void media_hold_alarm(uint32_t on)
{
	pl.media_hold_alarm = on;	/* plan 18 R2 (app/alarm.c) */
}
void vis_stream(const struct audio_source *s)
{
	if (s)
		pl.vis_starts++;
	else
		pl.vis_stops++;
	pl.vis_src = s;
}
void vis_update(void) { pl.vis_updates++; }
void mem_stats(struct heap_stats *st) { heap_get_stats(&gheap, st); }
uint32_t audio_busy(void) { return audio_busy_flag() || audio_src != 0; }

static uint32_t unit_rtc_s = 1000, unit_adc_seed = 1, adc_state;

uint32_t rtc_read(struct caltime *t, uint32_t raw[3])
{
	cal_from_seconds(unit_rtc_s + (uint32_t)(now_us / 1000000U), t);
	raw[0] = (uint32_t)(t->sec | t->min << 6);
	raw[1] = (uint32_t)(t->hour | t->day << 5 | t->wday << 10);
	raw[2] = (uint32_t)(t->month | (t->year - 2000) << 4);
	return 1;
}

/* an ADC conversion: a noisy value and 20 to 51 us of conversion time */
static uint32_t adc_noise(uint32_t *raw, uint32_t base)
{
	adc_state = adc_state * 1664525U + 1013904223U + unit_adc_seed;
	now_us += 20 + (adc_state >> 27);
	*raw = base + (adc_state >> 22 & 7);
	return *raw * 5;
}
uint32_t adc_ain_read(uint32_t *raw) { return adc_noise(raw, 1020); }
uint32_t adc_vbat_read(uint32_t *raw) { return adc_noise(raw, 680); }

/* plan 11: a SWITCH (bt_upd.c) resets the unit; cases 42 and up record the call (reset_ok), in every
 * other case it is a failure. power_soft_reset never returns on the unit: here it jumps back to the
 * CATCH_RESET around the main loop hook (or the command), and the simulated unit goes on, so the test
 * can look at what a unit that has not reset yet does */
static uint32_t reset_ok, reset_calls;
static uint64_t reset_us;
static jmp_buf reset_jb;
static int reset_in;
#define CATCH_RESET(stmt) do { \
	jmp_buf sv_; \
	memcpy(sv_, reset_jb, sizeof(sv_)); \
	reset_in++; \
	if (!setjmp(reset_jb)) { stmt; } \
	reset_in--; \
	memcpy(reset_jb, sv_, sizeof(sv_)); \
} while (0)
void power_soft_reset(void)
{
	if (reset_ok && reset_in) {
		reset_calls++;
		reset_us = now_us;
		longjmp(reset_jb, 1);
	}
	printf("FAIL power_soft_reset called\n");
	fflush(stdout);
	_exit(3);
}

/* 2026-11-20: the update link's reboot saves the pending settings first (a once alarm that rang during the
 * link must stay off); records the calls, the resets and audio_stop calls before it (case 43) */
static uint32_t flush_calls, flush_resets, flush_stops;
void settings_flush(void)
{
	flush_calls++;
	flush_resets = reset_calls;
	flush_stops = pl.stop_calls;
}

/* plan 11: the UART updater's hardware (platform/updproto.c is linked for the
 * update link's receiver; update mode never runs here), the running slot
 * (platform/updater.c), the boot key reading and a loop pass (app/slot.c) */
static void upd_uart_called(const char *fn)
{
	printf("FAIL %s called (UART update mode)\n", fn);
	fflush(stdout);
	_exit(3);
}
uint32_t upd_hal_rx(uint8_t *b, uint32_t m) { (void)b; (void)m; upd_uart_called("upd_hal_rx"); return 0; }
void upd_hal_tx_line(const char *l) { (void)l; upd_uart_called("upd_hal_tx_line"); }
uint32_t upd_hal_now_us(void) { return (uint32_t)now_us; }
void upd_hal_idle(void) { }
uint32_t upd_hal_flash_read(uint32_t a, void *b, uint32_t n)
{
	(void)a; (void)b; (void)n;
	upd_uart_called("upd_hal_flash_read");
	return 0;
}
uint32_t upd_hal_flash_write(uint32_t a, const void *b, uint32_t n)
{
	(void)a; (void)b; (void)n;
	upd_uart_called("upd_hal_flash_write");
	return 0;
}
uint32_t upd_hal_flash_erase(uint32_t a, uint32_t n)
{
	(void)a; (void)n;
	upd_uart_called("upd_hal_flash_erase");
	return 0;
}
void upd_hal_reboot(void)
{
	upd_uart_called("upd_hal_reboot");
	_exit(3);
}
static uint32_t host_running_slot = 0x007A0000U;	/* slot A */
static uint32_t host_xip_slot = 0x007A0000U;		/* what stage 1 mapped (updater.c) */
uint32_t upd_running_slot(void) { return host_running_slot; }
uint32_t upd_xip_slot(void) { return host_xip_slot; }
uint32_t keys_held_now(uint32_t *mv) { *mv = 0; return KEY_NONE; }

/* ---- log capture ------------------------------------------------------------------------------------ */

static char logbuf[1 << 20];
static uint32_t log_len;
static uint32_t verbose;

/* the formatted line (with its \n) is returned, also when logbuf is full */
static const char *vlog(int stamp, const char *fmt, va_list ap)
{
	static char b[400];
	int n = 0;
	uint32_t ms = uptime_ms();

	if (stamp)
		n = snprintf(b, sizeof(b), "[%5u.%03u] ", ms / 1000, ms % 1000);
	vsnprintf(b + n, sizeof(b) - (size_t)n - 1, fmt, ap);
	strcat(b, "\n");
	if (log_len + strlen(b) < sizeof(logbuf)) {
		memcpy(logbuf + log_len, b, strlen(b));
		log_len += (uint32_t)strlen(b);
	}
	if (verbose)
		fputs(b, stdout);
	return b;
}

void log_printf(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(1, fmt, ap);
	va_end(ap);
}

/* log.c's reply capture (plan 13): every log_bare line also to the hook while one is set */
static void (*log_capture)(const char *s, uint32_t n);
void log_set_capture(void (*fn)(const char *s, uint32_t n)) { log_capture = fn; }

void log_bare(const char *fmt, ...)
{
	va_list ap;
	const char *b;

	va_start(ap, fmt);
	b = vlog(0, fmt, ap);
	va_end(ap);
	if (log_capture)		/* as log.c: every line, also once logbuf is full (case 61 fills it) */
		log_capture(b, (uint32_t)strlen(b));
}

static uint32_t log_flushes;
void log_flush(void) { log_flushes++; }

void log_raw(const char *s, uint32_t n)
{
	if (log_len + n < sizeof(logbuf)) {
		memcpy(logbuf + log_len, s, n);
		log_len += n;
	}
	if (verbose)
		fwrite(s, 1, n, stdout);
}

/* the first line at or after byte offset from that contains needle; its
 * start offset, or -1 */
static long log_find(const char *needle, uint32_t from)
{
	const char *p;

	logbuf[log_len] = 0;
	p = strstr(logbuf + from, needle);
	return p ? (long)(p - logbuf) : -1;
}

static void log_line(long at, char *out, size_t n)
{
	const char *e = strchr(logbuf + at, '\n');
	size_t k = e ? (size_t)(e - (logbuf + at)) : strlen(logbuf + at);

	if (k >= n)
		k = n - 1;
	memcpy(out, logbuf + at, k);
	out[k] = 0;
}

static void log_dump(uint32_t from)
{
	logbuf[log_len] = 0;
	printf("     | log from %u:\n", from);
	fputs(logbuf + from, stdout);
	fflush(stdout);
}

/* ---- the flash: stage 1 replaced by the 16 MiB array in shared memory ---------------------------------- */

static uint32_t s1_erases, s1_writes, s1_erases_link;
static uint32_t s1_model_time;		/* plan 11 cases: the measured times of an erase and a page program (F2) */
static uint32_t (*link_probe)(void);	/* number of links the fake sees up */
/* faults (case 15): a read of this page fails (0: none); writes into the
 * key region leave the flash as it is (the read back then fails); reads of
 * the key region counted */
static uint32_t s1_read_fail_page, s1_key_write_fail, s1_key_reads;
/* case 48: this many page programs into the file table sector leave the flash as it is */
static uint32_t s1_table_write_fail;
/* case 55: page programs into the key region; a power cut: 1 + the programs still done, then none (0: no cut) */
static uint32_t s1_key_writes, s1_key_cut;

static int in_keys(uint32_t page, uint32_t n)
{
	return page * 256U < FLASH_KEYS_START + FLASH_KEYS_SIZE &&
	       (page + n) * 256U > FLASH_KEYS_START;
}

static uint32_t s1_hw_flash_read_pages(uint32_t page, void *buf, uint32_t n)
{
	if (((uintptr_t)buf & 3) || page > 0xFFFF || page * 256U + n * 256U > CHIP_BYTES)
		return 0;
	if (in_keys(page, n))
		s1_key_reads++;
	if (s1_read_fail_page && s1_read_fail_page >= page && s1_read_fail_page < page + n)
		return 0;
	memcpy(buf, sh->chip + page * 256U, n * 256U);
	return 1;
}

static uint32_t s1_hw_flash_write_pages(uint32_t page, const void *buf, uint32_t n)
{
	const uint8_t *b = buf;
	uint32_t i;

	s1_writes++;
	if (s1_model_time)
		now_us += 800U * n;
	if ((uintptr_t)buf & 3)
		return 0;
	if (s1_key_write_fail && in_keys(page, n))
		return 1;		/* "done", but nothing changed */
	if (in_keys(page, n)) {
		s1_key_writes++;
		if (s1_key_cut == 1)
			return 1;	/* the power is gone */
		if (s1_key_cut)
			s1_key_cut--;
	}
	if (s1_table_write_fail && page * 256U >= FLASH_TABLE && page * 256U < FLASH_TABLE + FLASH_SECTOR) {
		s1_table_write_fail--;
		return 1;
	}
	for (i = 0; i < n * 256U; i++)
		sh->chip[page * 256U + i] &= b[i];	/* programming only clears bits */
	return 1;
}

static uint32_t s1_hw_flash_erase_4k(uint32_t sector)
{
	s1_erases++;
	if (s1_model_time)
		now_us += 36000U;
	if (link_probe && link_probe())
		s1_erases_link++;
	memset(sh->chip + sector * 4096U, 0xFF, 4096);
	return 1;
}

const struct irq_patch upd_thunk_patch = { S1_THUNK_LIT, 0x00209E19U, 0x00805011U };

static uint32_t flash_events;
void ev_register(uint16_t type, ev_handler fn) { (void)type; (void)fn; }
int ev_post(uint16_t type, uint16_t aux, uint32_t arg)
{
	(void)aux;
	(void)arg;
	if (type == EV_FLASH)
		flash_events++;
	return 0;
}

#include "../platform/flash.c"

/* the BOARD file: the directory of 05_BOARD.bin and its bt record's trim
 * and role bytes, in the simulated flash (as host_cmd.c) */
static struct as_table board_table;
static uint8_t board_file[0x340];
const struct as_table *media_table(void) { return &board_table; }

static void board_install(void)
{
	static const struct { const char *name; uint32_t off; } dir[6] = {
		{ "bt", 0x50 }, { "sys", 0xB4 }, { "gpio", 0xC6 }, { "key", 0xD0 },
		{ "led", 0x14C }, { "pinlist", 0x2D0 },
	};
	uint32_t i, o;

	memset(board_file, 0, sizeof(board_file));
	for (i = 0; i < 6; i++) {
		memcpy(board_file + 12 * i, dir[i].name, strlen(dir[i].name));
		o = BOARD_RELOC + dir[i].off;
		memcpy(board_file + 12 * i + 8, &o, 4);
	}
	board_file[0x50 + BOARD_BT_TRIM] = 0x55;
	board_file[0x50 + BOARD_BT_ROLE] = 0x00;
	memcpy(sh->chip + BOARD_AT, board_file, sizeof(board_file));
	board_table.n = 1;
	memcpy(board_table.f[0].name, "BOARD", 6);
	board_table.f[0].off = BOARD_AT;
	board_table.f[0].used = sizeof(board_file);
}

static void flash_blank(void)
{
	memset(sh->chip, 0xFF, CHIP_BYTES);
	board_install();
}

/* ---- plan 13: the serial link's command code (app/commands.c), which the app link's bridge runs ---------------
 *
 * The bridge (bt_host.c le_bridge) hands a line to cmd_handle as the serial link does (upd_poll); cases 61 and up
 * send each allowed command both ways and compare the replies. The unit behind the commands is made up: fixed
 * battery and key figures, the stage 0 figures as two @@IRQ lines and a @@DIAG line (diagcmd.c is tested by
 * host_cmd.c), the display modes and brightness as small models on the settings fake above, 3 animations */
static const char *const mode_names[] = { "clock", "anim", "text" };
static uint32_t unit_mode, unit_anim, unit_bright_steps;
static uint32_t unit_irq_lines = 2;	/* @@IRQ lines of STATUS (case 66: many, a reply longer than BT_LE_OUT) */
static struct store unit_store;
static struct save_sched unit_sched;
static struct media_counts unit_counts = { .n = 3, .count = { 0, 3 } };

void bat_get(struct bat_state *s)
{
	memset(s, 0, sizeof(*s));
	s->mv = 3987;
	s->pct = 80;
	s->level9 = 7;
	s->charger = 1;
}
void keys_get(struct keys_state *s)
{
	memset(s, 0, sizeof(*s));
	s->code = KEY_NONE;
}
void keys_learn(uint32_t seconds) { (void)seconds; }
const char *clock_page_name(void) { return mode_names[unit_mode]; }
uint32_t clock_bright_pct(void) { return cur_settings.bright * 6U; }
void diag_cmd_status(void)
{
	uint32_t i;

	log_bare("@@IRQ 9 count=135155 max=416us");
	log_bare("@@IRQ 20 count=693085 max=45us");
	for (i = 2; i < unit_irq_lines; i++)
		log_bare("@@IRQ %u count=%u max=%uus", 9 + i, 1000 + i, i);
	log_bare("@@DIAG svcstk=2216/7352 irqstk=168/876 canaries=ok critmax=812us critat=00203457 flashmax=1046us "
		 "irqoffmax=1046us isrmax=416us isrline=9 entrymax=11us bt=ok");
}
void diag_cmd_btdump(void) { log_bare("@@BTDUMP regs=0"); }
const struct media_counts *media_counts(void) { return &unit_counts; }
const struct as_anim *media_anim(uint32_t sel) { (void)sel; return 0; }
uint32_t media_table_crc(void) { return 0x3779be99U; }
int media_play(uint32_t file, uint32_t n) { (void)file; (void)n; return -1; }
const char *media_mode_name(uint32_t m) { return m < 3 ? mode_names[m] : "?"; }
int media_mode_by_name(const char *name)
{
	int i;

	for (i = 0; i < 3; i++)
		if (!strcmp(name, mode_names[i]))
			return i;
	return -1;
}
uint32_t media_mode(void) { return unit_mode; }
void media_set_mode(uint32_t m, const char *why)
{
	struct settings n = cur_settings;

	unit_mode = m;
	n.mode = (uint8_t)m;
	settings_update(&n, why);
}
void media_anim_step(int dir)		/* the MOVIE file's 3 animations, as media.c */
{
	struct settings n = cur_settings;

	if (unit_mode == 1)
		unit_anim = (unit_anim + (dir > 0 ? 1U : 2U)) % 3U;
	unit_mode = 1;
	n.mode = 1;
	n.anim_file = 1;
	n.anim = (uint16_t)unit_anim;
	settings_update(&n, dir > 0 ? "key: next animation" : "key: previous animation");
}
void clock_set_bright(uint32_t level, const char *why)
{
	struct settings n = cur_settings;

	unit_bright_steps++;
	n.bright = (uint8_t)level;
	settings_update(&n, why);
}
void clock_set_face(const struct settings *s, const char *why)
{
	settings_update(s, why);
}
const struct store *settings_store(void) { return &unit_store; }
const struct save_sched *settings_sched(void) { return &unit_sched; }
uint32_t settings_stored_version(void) { return SETTINGS_VERSION; }
void settings_reset(void) { cur_settings.bright = 8; }
void clock_settings_changed(void) { }
void screen_flush(void) { }
void sbc_cmd(const struct cmd *c) { (void)c; }
void cpuclk_measure(struct cpuclk_meas *m) { memset(m, 0, sizeof(*m)); }
enum cpuclk_result cpuclk_set_240(uint32_t *step) { *step = 0; return CLK_ALREADY; }
uint32_t cpuclk_pll(void) { return 0; }
uint32_t cpuclk_switched(void) { return 0; }

#include "../app/commands.c"

/* ---- the simulated main loop ----------------------------------------------------------------------------- */

static uint32_t isr_every = 2;		/* ms between IRQ 9 runs (the fake controller's handler only counts them) */

static void mp_pump(void);
static void cp_tick(void);

static void tick_ms(void)
{
	now_us += 1000;
	mp_pump();
	cp_tick();
	if (isr_every && (now_us / 1000U) % isr_every == 0 && (irq_mask & 1U << IRQ_BT) &&
	    irq_fn[IRQ_BT]) {
		uint32_t save = cpsr_i;

		cpsr_i = 1;
		irq_fn[IRQ_BT]();
		cpsr_i = save;
	}
	swt_run(&timers, uptime_us());
	if (loop_hook)
		CATCH_RESET(loop_hook());
	pl_pump();
}

static void run_ms(uint32_t ms)
{
	while (ms--)
		tick_ms();
}

void platform_loop_once(void) { tick_ms(); }

/* run until cond() or ms passed; the ms it took, or -1 */
static long run_until(int (*cond)(void), uint32_t ms)
{
	uint32_t i;

	for (i = 0; i < ms; i++) {
		if (cond())
			return (long)i;
		tick_ms();
	}
	return cond() ? (long)ms : -1;
}

/* ---- fake controller glue ------------------------------------------------------------------------------------ */

static uint32_t links_up(void) { return bt_port_links(); }

static void world_reset(void)
{
	now_us = t_start_us;
	cpsr_i = 0;
	memset(irq_fn, 0, sizeof(irq_fn));
	irq_mask = 0;
	regs_n = 0;
	heap_init(&gheap, gheap_mem, sizeof(gheap_mem));
	swt_init(&timers);
	log_len = 0;
	loop_hook = 0;
	host_hcictl_entropy = adc_vbat_read;	/* the random generator's seed at boot */
	host_hcictl_nocp = 1;
	host_hcictl_reset_log();
	link_probe = links_up;
	s1_read_fail_page = s1_key_write_fail = s1_key_reads = 0;
	cur_settings.bt = 1;
	adc_state = 0;
	memset(&pl, 0, sizeof(pl));
	audio_src = 0;
}

/* ---- helpers on the BTstack side ----------------------------------------------------------------------------------- */

static const char *bt_status_line(void)
{
	static char line[600];
	long at;

	at = (long)log_len;
	bt_cmd("STATUS");
	logbuf[log_len] = 0;
	at = log_find("@@BTSTATUS", (uint32_t)at);
	if (at < 0)
		return "";
	log_line(at, line, sizeof(line));
	return line;
}

static unsigned long st_field(const char *line, const char *name, int base)
{
	char key[40];
	const char *p;

	snprintf(key, sizeof(key), " %s=", name);
	p = strstr(line, key);
	return p ? strtoul(p + strlen(key), 0, base) : (unsigned long)-1;
}

static int is_working(void) { return bt_host_state() == BT_ST_ON; }


/* what a boot leaves for check_bt_host.py: the reply lines of the command link and the HCI commands BTstack sent */
static void report_boot(void)
{
	uint32_t i, j;
	char *p, *e;

	logbuf[log_len] = 0;
	if (boot_failed) {			/* the end of the log of a boot with a failure */
		p = log_len > 6000 ? logbuf + log_len - 6000 : logbuf;
		printf("     | the end of this boot's log:\n%s", p);
	}
	for (p = logbuf; *p; p = e ? e + 1 : p + strlen(p)) {
		e = strchr(p, '\n');
		if (!strncmp(p, "@@BT", 4))
			printf("REPLY %.*s\n", (int)(e ? e - p : (long)strlen(p)), p);
		if (!e)
			break;
	}
	for (i = 0; i < host_hcictl_ncmd; i++) {
		for (j = 0; j < i && host_hcictl_cmdlog[j].op != host_hcictl_cmdlog[i].op; j++)
			;
		if (j == i)
			printf("SEEN %04x\n", host_hcictl_cmdlog[i].op);
	}
	for (i = 0; i < host_hcictl_unknown && i < NELEM(host_hcictl_unknown_op); i++)
		printf("UNKNOWN %04x\n", host_hcictl_unknown_op[i]);	/* a command our controller does not know */
}

/* one power cycle: a forked child, the flash shared */
static int boot(void (*fn)(void *), void *arg)
{
	pid_t pid;
	int st = 0;

	fflush(stdout);
	pid = fork();
	if (pid == 0) {
		alarm(120);		/* a hang (an endless loop in the key store) ends the boot */
		fn(arg);
		report_boot();
		fflush(stdout);
		_exit(0);
	}
	waitpid(pid, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);
}

static int failed_boots;

static void run_boot(const char *name, void (*fn)(void *), void *arg)
{
	int rc = boot(fn, arg);

	if (rc) {
		failed_boots++;
		sh->checks++;
		sh->failures++;
		printf("FAIL %s: the boot ended with status %d\n", name, rc);
		fflush(stdout);
	}
}

/* ---- the scripted peers ---------------------------------------------------------------------------------------------
 *
 * A phone (classic) and an LE central, each with a made up address and made
 * up keys, played through the fake controller: the test calls cp_* / lp_*
 * to start an exchange, and peer_on_cmd / peer_on_acl (called by the fake
 * after it answered each command, and for each ACL packet BTstack sent)
 * continue it in the order the Core specification gives for the events of
 * the local controller.
 */

static const uint8_t PHONE_ADDR[6] = { 0x5e, 0xd3, 0x05, 0x00, 0x00, 0x02 };	/* 02:00:00:05:d3:5e */
static const uint8_t PHONE2_ADDR[6] = { 0x11, 0x32, 0x0b, 0x00, 0x00, 0x02 };	/* 02:00:00:0b:32:11 */
static const uint8_t PHONE_KEY[16] = {	/* the made up link key (LSB first on HCI) */
	0x13, 0x77, 0xa0, 0x5c, 0xe1, 0x08, 0x9d, 0x42, 0x6b, 0xf3, 0x2e, 0xc7, 0x50, 0x84, 0x19, 0xda,
};
/* the LE central: a static random address (top two bits 11) */
static const uint8_t CENTRAL_ADDR[6] = { 0x27, 0x9c, 0x08, 0x00, 0x00, 0xc2 };	/* c2:00:00:08:9c:27 */

static void ev(uint8_t code, const uint8_t *p, uint32_t n)
{
	uint8_t b[260];

	b[0] = code;
	b[1] = (uint8_t)n;
	memcpy(b + 2, p, n);
	host_hcictl_emit(HCI_LINK_UP_EVENT, b, n + 2);
}

static void ev_le(uint8_t sub, const uint8_t *p, uint32_t n)
{
	uint8_t b[64];

	b[0] = sub;
	memcpy(b + 1, p, n);
	ev(0x3E, b, n + 1);
}

/* an ACL packet from the peer to BTstack: handle, L2CAP channel, payload */
static void acl_up(uint32_t handle, uint32_t cid, const uint8_t *pl, uint32_t n)
{
	uint8_t b[4 + 4 + 260];

	b[0] = (uint8_t)handle;
	b[1] = (uint8_t)(handle >> 8 | 0x20);		/* start of an L2CAP PDU, flushable */
	b[2] = (uint8_t)(n + 4);
	b[3] = (uint8_t)((n + 4) >> 8);
	b[4] = (uint8_t)n;
	b[5] = (uint8_t)(n >> 8);
	b[6] = (uint8_t)cid;
	b[7] = (uint8_t)(cid >> 8);
	memcpy(b + 8, pl, n);
	host_hcictl_emit(HCI_LINK_UP_ACL, b, n + 8);
}

static void rev16(uint8_t *d, const uint8_t *s)
{
	int i;

	for (i = 0; i < 16; i++)
		d[i] = s[15 - i];
}

/* ---- classic: a phone ---- */

static struct {
	uint8_t addr[6];
	uint32_t handle;
	uint8_t key[16];		/* the key the phone hands out in Link_Key_Notification */
	uint8_t key_type;
	uint32_t auth_on_key_reply;	/* a stored key is used: answer Authentication_Complete */
	/* what BTstack did */
	uint32_t accepted, accept_role, io_reply, confirm_reply, key_reply, key_neg, disc_cmds;
	uint32_t io_neg;		/* IO_Capability_Request_Negative_Reply (plan 13 D5) */
	uint8_t io_neg_reason;
	uint32_t confirm_delay_ms;	/* the User_Confirmation_Request comes this late after our IO capabilities
					 * (case 63: pairing mode ends in between) */
	uint64_t confirm_due_us;
	uint8_t io_cap, io_oob, io_auth, key_reply_key[16], disc_reason, accept_addr[6];
	uint32_t up, ssp_done;
	uint32_t seq;			/* events the peer sent, for checks of order */
	uint32_t enc, enc_cmds;
	uint32_t fail_status;		/* nonzero: the exchange ends with this failure */
	uint32_t creates, auth_req, no_answer;	/* BT CONNECT: the unit connects to the phone */
	uint8_t create_status;
	/* pages (Create_Connection) from the unit (stage 5 D7): answer 0: the phone is away, the controller
	 * reports a page timeout (04) after the page timeout the unit wrote; answer 1: the phone answers after
	 * page_ms (0: at once, as BT CONNECT's cases expect); no_answer: no event at all */
	uint32_t answer, page_ms, page_to, cancels;
	uint32_t page_goes_on;		/* the phone connects in during a page: the page does not end at its Accept */
	uint32_t ignore_cancel;		/* a cancel leaves the page running (it ends with its own result) */
	uint64_t page_due_us;		/* a page's Connection Complete is due then (0: none) */
	uint8_t page_status, page_addr[6];	/* its status, the address paged */
	uint32_t auth_silent;		/* Authentication_Requested left unanswered this many times (its Bluetooth
					 * still starting, unit 1 step 5.3); 0xFFFFFFFF: always. The controller then ends
					 * it with Authentication_Complete 22 (LMP response timeout) after 30 s
					 * (the Core's LMP response timeout) */
	uint64_t auth_due_us;		/* that Authentication_Complete is due then (0: none) */
	uint8_t auth_fail;		/* nonzero: a stored key is answered with Authentication_Complete of this status */
	uint64_t up_us, auth_us;	/* a page's Connection Complete, the first Authentication_Requested after it
					 * (finding 5, case 36) */
} cp;

static void cp_reset(void)
{
	memset(&cp, 0, sizeof(cp));
	memcpy(cp.addr, PHONE_ADDR, 6);
	memcpy(cp.key, PHONE_KEY, 16);
	cp.key_type = 4;		/* unauthenticated combination key from P-192 */
	cp.handle = 0x002A;
	cp.page_to = 0x2000;
}

/* the Connection Complete of a page (a failure names the address paged, which the test may have changed since) */
static void cp_page_result(uint8_t status)
{
	uint8_t e[11];

	e[0] = status;
	e[1] = (uint8_t)cp.handle;
	e[2] = (uint8_t)(cp.handle >> 8);
	memcpy(e + 3, status ? cp.page_addr : cp.addr, 6);
	e[9] = 1;
	e[10] = 0;
	if (!status) {
		host_hcictl_handle_add(cp.handle);
		cp.up = 1;
		cp.up_us = now_us;
		cp.auth_us = 0;
	}
	ev(0x03, e, 11);
}

/* from the time loop: a page's result once it is due; a stalled authentication's end */
static void cp_tick(void)
{
	if (cp.confirm_due_us && now_us >= cp.confirm_due_us) {
		uint8_t c[10];

		cp.confirm_due_us = 0;
		memcpy(c, cp.addr, 6);
		c[6] = 0x56;		/* 123478, as without the delay */
		c[7] = 0xE2;
		c[8] = 0x01;
		c[9] = 0;
		if (cp.up && host_hcictl_initialised())
			ev(0x33, c, 10);
	}
	if (cp.auth_due_us && now_us >= cp.auth_due_us) {
		uint8_t e[3] = { 0x22, (uint8_t)cp.handle, (uint8_t)(cp.handle >> 8) };

		cp.auth_due_us = 0;
		if (cp.up && host_hcictl_initialised())
			ev(0x06, e, 3);
	}
	if (!cp.page_due_us || now_us < cp.page_due_us)
		return;
	cp.page_due_us = 0;
	if (host_hcictl_initialised())
		cp_page_result(cp.page_status);
}

/* Connection_Request: addr, class of device, link type ACL */
static void cp_connect(void)
{
	uint8_t e[10];

	memcpy(e, cp.addr, 6);
	e[6] = 0x0C;			/* a phone: 0x5A020C */
	e[7] = 0x02;
	e[8] = 0x5A;
	e[9] = 1;
	ev(0x04, e, sizeof(e));
}

/* the phone starts authentication: the controller asks for a link key */
static void cp_authenticate(void)
{
	ev(0x17, cp.addr, 6);
}

static void cp_disconnect(uint8_t reason)
{
	uint8_t e[4] = { 0, (uint8_t)cp.handle, (uint8_t)(cp.handle >> 8), reason };

	if (!cp.up)
		return;
	cp.up = 0;
	cp.auth_due_us = 0;
	host_hcictl_handle_del(cp.handle);
	ev(0x05, e, sizeof(e));
}

static void cp_on_cmd(uint32_t op, const uint8_t *p, uint32_t n)
{
	uint8_t e[32];
	const uint8_t *a = p + 3;

	(void)n;
	switch (op) {
	case 0x0409:			/* Accept_Connection_Request: addr, role */
		cp.accepted++;
		cp.accept_role = a[6];
		memcpy(cp.accept_addr, a, 6);
		if (a[6] == 0) {	/* role switch: Role_Change first */
			e[0] = 0;
			memcpy(e + 1, cp.addr, 6);
			e[7] = 0;
			ev(0x12, e, 8);
		}
		e[0] = 0;
		e[1] = (uint8_t)cp.handle;
		e[2] = (uint8_t)(cp.handle >> 8);
		memcpy(e + 3, cp.addr, 6);
		e[9] = 1;		/* ACL */
		e[10] = 0;		/* not encrypted */
		host_hcictl_handle_add(cp.handle);
		cp.up = 1;
		ev(0x03, e, 11);
		if (cp.page_due_us && !cp.page_goes_on && !memcmp(cp.page_addr, cp.addr, 6)) {
					/* a page to this phone ends with the phone's own link *(inferred)* */
			cp.page_due_us = 0;
			cp_page_result(0x0B);
		}
		break;
	case 0x0405:			/* Create_Connection from the unit (BT CONNECT, D7): addr, ... */
		cp.creates++;
		if (memcmp(a, cp.addr, 6) || cp.no_answer)
			break;
		memcpy(cp.page_addr, a, 6);
		if (!cp.answer) {	/* away: page timeout (if the phone connects meanwhile, the page ends at its
					 * Accept with 0x0B, which BTstack drops after the collision) */
			cp.page_status = 0x04;
			cp.page_due_us = now_us + (uint64_t)cp.page_to * 625U;
		} else if (cp.page_ms) {
			cp.page_status = cp.create_status;
			cp.page_due_us = now_us + (uint64_t)cp.page_ms * 1000U;
		} else {
			cp_page_result(cp.create_status);
		}
		break;
	case 0x0408:			/* Create_Connection_Cancel: a page under way ends with 02 (as the stock's, its log
					 * 59.36 to 59.57) */
		cp.cancels++;
		if (cp.page_due_us && !cp.ignore_cancel && !memcmp(a, cp.page_addr, 6)) {
			cp.page_due_us = 0;
			cp_page_result(0x02);
		}
		break;
	case 0x0C18:			/* Write_Page_Timeout */
		cp.page_to = (uint32_t)(a[0] | a[1] << 8);
		break;
	case 0x0C03:			/* Reset: nothing of an old page comes any more */
		cp.page_due_us = 0;
		break;
	/* no 0x041B: our controller answers Read_Remote_Supported_Features itself
	 * (the fake: Command Status, then the Complete event with the phone's
	 * features, host_hcictl_remote_feat) */
	case 0x0411:			/* Authentication_Requested: handle; the controller asks for the key */
		cp.auth_req++;
		if (!cp.auth_us)
			cp.auth_us = now_us;
		if (cp.auth_silent) {
			if (cp.auth_silent != 0xFFFFFFFFU)
				cp.auth_silent--;
			cp.auth_due_us = now_us + 30000000U;
			break;
		}
		ev(0x17, cp.addr, 6);
		break;
	case 0x0413:			/* Set_Connection_Encryption: handle, on */
		cp.enc_cmds++;
		if (cp.enc) {		/* already on (the phone turned it on): the controller still answers with
					 * the event (BBLib2 would have held the command in its slot for good) */
			e[0] = 0;
			e[1] = (uint8_t)cp.handle;
			e[2] = (uint8_t)(cp.handle >> 8);
			e[3] = 1;
			ev(0x08, e, 4);
			break;
		}
		e[0] = 0;
		e[1] = (uint8_t)cp.handle;
		e[2] = (uint8_t)(cp.handle >> 8);
		e[3] = 1;
		cp.enc++;
		ev(0x08, e, 4);
		break;
	case 0x040C:			/* Link_Key_Request_Negative_Reply: no key: SSP (responder side) */
		cp.key_neg++;
		if (cp.fail_status == 0x06) {	/* a phone that insists on the old key: no pairing */
			e[0] = 0x06;
			e[1] = (uint8_t)cp.handle;
			e[2] = (uint8_t)(cp.handle >> 8);
			ev(0x06, e, 3);
			break;
		}
		/* the responder sees the phone's IO capabilities first (Vol 2 Part F 4.2.3):
		 * IO_Capability_Response (DisplayYesNo, no OOB, general bonding), then the
		 * request for our own */
		memcpy(e, cp.addr, 6);
		e[6] = 1;
		e[7] = 0;
		e[8] = 0x04;
		ev(0x32, e, 9);
		ev(0x31, cp.addr, 6);
		break;
	case 0x042B:			/* IO_Capability_Request_Reply: addr, io, oob, auth */
		cp.io_reply++;
		cp.io_cap = a[6];
		cp.io_oob = a[7];
		cp.io_auth = a[8];
		if (cp.confirm_delay_ms) {
			cp.confirm_due_us = now_us + (uint64_t)cp.confirm_delay_ms * 1000U;
			break;
		}
		memcpy(e, cp.addr, 6);
		e[6] = 0x56;		/* the six digit value 123478 */
		e[7] = 0xE2;
		e[8] = 0x01;
		e[9] = 0;
		ev(0x33, e, 10);
		break;
	case 0x042C:			/* User_Confirmation_Request_Reply: the number matches */
		cp.confirm_reply++;
		e[0] = 0;
		memcpy(e + 1, cp.addr, 6);
		ev(0x36, e, 7);		/* Simple_Pairing_Complete */
		memcpy(e, cp.addr, 6);
		memcpy(e + 6, cp.key, 16);
		e[22] = cp.key_type;
		ev(0x18, e, 23);	/* Link_Key_Notification */
		cp.ssp_done = 1;
		e[0] = 0;
		e[1] = (uint8_t)cp.handle;
		e[2] = (uint8_t)(cp.handle >> 8);
		ev(0x06, e, 3);		/* Authentication_Complete */
		e[3] = 1;		/* then the phone's Set_Connection_Encryption: */
		cp.enc++;
		ev(0x08, e, 4);		/* Encryption_Change on */
		break;
	case 0x0434:			/* IO_Capability_Request_Negative_Reply: addr, reason (BTstack does not send
					 * it: bt_host.c drops the link instead, chosen when BBLib2 did not know it) */
		cp.io_neg++;
		cp.io_neg_reason = a[6];
		break;
	case 0x042D:			/* negative reply: pairing fails */
		memcpy(e + 1, cp.addr, 6);
		e[0] = 0x05;
		ev(0x36, e, 7);
		break;
	case 0x040B:			/* Link_Key_Request_Reply: addr, key (stored key found) */
		cp.key_reply++;
		memcpy(cp.key_reply_key, a + 6, 16);
		e[0] = cp.auth_fail;	/* the phone forgot the bond: the key fails */
		e[1] = (uint8_t)cp.handle;
		e[2] = (uint8_t)(cp.handle >> 8);
		ev(0x06, e, 3);		/* Authentication_Complete */
		if (cp.auth_fail)
			break;
		if (cp.auth_req)	/* our side asked: it turns encryption on itself */
			break;
		e[3] = 1;
		cp.enc++;
		ev(0x08, e, 4);		/* Encryption_Change on */
		break;
	case 0x0406:			/* Disconnect: handle, reason (BTstack's own request) */
		if ((uint32_t)(a[0] | a[1] << 8) == cp.handle && cp.up) {
			cp.disc_cmds++;
			cp.disc_reason = a[2];
			cp.up = 0;
			cp.auth_due_us = 0;
			host_hcictl_handle_del(cp.handle);
			e[0] = 0;
			e[1] = (uint8_t)cp.handle;
			e[2] = (uint8_t)(cp.handle >> 8);
			e[3] = 0x16;	/* terminated by the local host */
			ev(0x05, e, 4);
		}
		break;
	default:
		break;
	}
}

/* ---- the LE central ---- */

static struct {
	uint8_t addr[6];
	uint32_t handle, up;
	/* ATT */
	uint8_t att[64];
	uint32_t att_len, att_got;
	/* SMP central */
	uint8_t preq[7], pres[7];
	uint8_t mrand[16], mconfirm[16], srand[16], sconfirm[16];	/* big endian values */
	uint8_t stk[16];
	uint32_t smp_state;		/* 0 idle, 1 request sent .. 5 encrypted */
	uint32_t confirm_ok;		/* BTstack's Sconfirm matched our computation */
	uint8_t ltk[16], rand[8];	/* distributed by BTstack, as on the air (LSB first) */
	uint16_t ediv;
	uint32_t got_ltk, got_master_id, got_irk, got_addr, got_sign;
	uint32_t pairing_failed, fail_reason;
	uint32_t ltk_reply, ltk_neg;
	uint8_t ltk_reply_key[16];	/* HCI byte order */
	uint32_t enc, disc_cmds;
	uint8_t disc_reason;
	uint32_t smp_pdus[16];		/* PDUs BTstack sent per SMP code */
	uint8_t adv_enable_seen;
} lp;

static void lp_reset(void)
{
	memset(&lp, 0, sizeof(lp));
	memcpy(lp.addr, CENTRAL_ADDR, 6);
	lp.handle = 0x0040;
}

/* LE Connection Complete: we are the peripheral */
static void lp_connect(void)
{
	uint8_t e[18];

	e[0] = 0;
	e[1] = (uint8_t)lp.handle;
	e[2] = (uint8_t)(lp.handle >> 8);
	e[3] = 1;			/* our role: peripheral (slave) */
	e[4] = 1;			/* the peer's address type: random */
	memcpy(e + 5, lp.addr, 6);
	e[11] = 0x18;			/* interval 24 * 1.25 ms */
	e[12] = 0;
	e[13] = 0;			/* latency 0 */
	e[14] = 0;
	e[15] = 0x48;			/* supervision timeout 0x0048 */
	e[16] = 0;
	e[17] = 0;			/* master clock accuracy */
	lp.up = 1;
	host_hcictl_adv_on = 0;		/* a connectable advertiser stops on a connection */
	host_hcictl_handle_add(lp.handle);
	ev_le(0x01, e, sizeof(e));
}

static void lp_disconnect(uint8_t reason)
{
	uint8_t e[4] = { 0, (uint8_t)lp.handle, (uint8_t)(lp.handle >> 8), reason };

	if (!lp.up)
		return;
	lp.up = 0;
	lp.smp_state = 0;
	host_hcictl_handle_del(lp.handle);
	ev(0x05, e, sizeof(e));
}

/* ATT: Read By Type for the device name (0x2A00) and Read Request */
static void lp_att_read_by_type_name(void)
{
	static const uint8_t pdu[] = { 0x08, 0x01, 0x00, 0xFF, 0xFF, 0x00, 0x2A };

	acl_up(lp.handle, 4, pdu, sizeof(pdu));
}

static void lp_att_read(uint32_t h)
{
	uint8_t pdu[3] = { 0x0A, (uint8_t)h, (uint8_t)(h >> 8) };

	acl_up(lp.handle, 4, pdu, sizeof(pdu));
}

/* Security Manager functions c1 and s1 (Vol 3 Part H 2.2.3, 2.2.4); every
 * value big endian (as the AES) */
static void sm_c1(const uint8_t k[16], const uint8_t r[16], const uint8_t preq_w[7],
		  const uint8_t pres_w[7], uint8_t iat, uint8_t rat, const uint8_t ia_be[6],
		  const uint8_t ra_be[6], uint8_t out[16])
{
	uint8_t p1[16], p2[16], t[16];
	int i;

	for (i = 0; i < 7; i++) {
		p1[i] = pres_w[6 - i];		/* pres || preq || rat' || iat' */
		p1[7 + i] = preq_w[6 - i];
	}
	p1[14] = rat;
	p1[15] = iat;
	for (i = 0; i < 16; i++)
		t[i] = (uint8_t)(r[i] ^ p1[i]);
	aes128(k, t, t);
	memset(p2, 0, 16);			/* padding || ia || ra */
	memcpy(p2 + 4, ia_be, 6);
	memcpy(p2 + 10, ra_be, 6);
	for (i = 0; i < 16; i++)
		t[i] = (uint8_t)(t[i] ^ p2[i]);
	aes128(k, t, out);
}

static void sm_s1(const uint8_t k[16], const uint8_t r1[16], const uint8_t r2[16], uint8_t out[16])
{
	uint8_t rp[16];

	memcpy(rp, r1 + 8, 8);
	memcpy(rp + 8, r2 + 8, 8);
	aes128(k, rp, out);
}

static uint8_t smp_ra[6];	/* our (responder) LE address, most significant byte first */
static uint8_t smp_rat = 0;	/* the responder's address type in c1: public (decision A: the unit
				 * advertises with its public BD_ADDR, no random address) */

static void lp_smp_send(const uint8_t *pdu, uint32_t n)
{
	acl_up(lp.handle, 6, pdu, n);
}

/* the pairing request: no input, no output, bonding, 16 byte keys; the
 * responder is to give us its encryption key, we give none */
static void lp_pair(void)
{
	static const uint8_t req[7] = { 0x01, 0x03, 0x00, 0x01, 0x10, 0x00, 0x01 };
	static const uint8_t mr[16] = {	/* made up Mrand, big endian */
		0x9a, 0x17, 0x4c, 0xe0, 0x3b, 0x82, 0x65, 0xd1, 0x0f, 0xa8, 0x73, 0x2e, 0xb6, 0x59, 0xc4, 0x1d,
	};

	memcpy(lp.preq, req, 7);
	memcpy(lp.mrand, mr, 16);
	lp.smp_state = 1;
	lp_smp_send(req, 7);
}

static void lp_on_smp(const uint8_t *pl, uint32_t n)
{
	uint8_t k0[16] = { 0 }, ia[6], out[16], pdu[17];
	int i;

	if (!n)
		return;
	if (pl[0] < 16)
		lp.smp_pdus[pl[0]]++;
	for (i = 0; i < 6; i++)
		ia[i] = lp.addr[5 - i];
	switch (pl[0]) {
	case 0x02:			/* Pairing Response */
		if (n < 7 || lp.smp_state != 1)
			break;
		memcpy(lp.pres, pl, 7);
		sm_c1(k0, lp.mrand, lp.preq, lp.pres, 1, smp_rat, ia, smp_ra, lp.mconfirm);
		pdu[0] = 0x03;		/* Pairing Confirm, least significant byte first */
		rev16(pdu + 1, lp.mconfirm);
		lp.smp_state = 2;
		lp_smp_send(pdu, 17);
		break;
	case 0x03:			/* Pairing Confirm from BTstack */
		if (n < 17 || lp.smp_state != 2)
			break;
		rev16(lp.sconfirm, pl + 1);
		pdu[0] = 0x04;		/* Pairing Random */
		rev16(pdu + 1, lp.mrand);
		lp.smp_state = 3;
		lp_smp_send(pdu, 17);
		break;
	case 0x04:			/* Pairing Random from BTstack: check its confirm, make the STK */
		if (n < 17 || lp.smp_state != 3)
			break;
		rev16(lp.srand, pl + 1);
		sm_c1(k0, lp.srand, lp.preq, lp.pres, 1, smp_rat, ia, smp_ra, out);
		lp.confirm_ok = !memcmp(out, lp.sconfirm, 16);
		sm_s1(k0, lp.srand, lp.mrand, lp.stk);
		lp.smp_state = 4;
		if (lp.confirm_ok) {
			/* the central starts encryption with the STK: our controller asks for the
			 * key (LE Long Term Key Request: handle, random 0, ediv 0) */
			uint8_t e[12] = { (uint8_t)lp.handle, (uint8_t)(lp.handle >> 8) };

			memset(e + 2, 0, 10);
			ev_le(0x05, e, 12);
		}
		break;
	case 0x05:			/* Pairing Failed */
		lp.pairing_failed = 1;
		lp.fail_reason = n > 1 ? pl[1] : 0;
		break;
	case 0x06:			/* Encryption Information: the LTK */
		if (n >= 17) {
			memcpy(lp.ltk, pl + 1, 16);
			lp.got_ltk = 1;
		}
		break;
	case 0x07:			/* Master Identification: EDIV, Rand */
		if (n >= 11) {
			lp.ediv = (uint16_t)(pl[1] | pl[2] << 8);
			memcpy(lp.rand, pl + 3, 8);
			lp.got_master_id = 1;
		}
		break;
	case 0x08:
		lp.got_irk = 1;
		break;
	case 0x09:
		lp.got_addr = 1;
		break;
	case 0x0A:
		lp.got_sign = 1;
		break;
	default:
		break;
	}
}

/* the central starts encryption with a stored key: the controller asks for it */
static void lp_start_encryption_stored(void)
{
	uint8_t e[12];

	e[0] = (uint8_t)lp.handle;
	e[1] = (uint8_t)(lp.handle >> 8);
	memcpy(e + 2, lp.rand, 8);
	e[10] = (uint8_t)lp.ediv;
	e[11] = (uint8_t)(lp.ediv >> 8);
	ev_le(0x05, e, 12);
}

static void lp_on_cmd(uint32_t op, const uint8_t *p)
{
	uint8_t e[8];
	const uint8_t *a = p + 3;

	switch (op) {
	case 0x201A:			/* LE_Long_Term_Key_Request_Reply: handle, key */
		lp.ltk_reply++;
		memcpy(lp.ltk_reply_key, a + 2, 16);
		e[0] = 0;
		e[1] = (uint8_t)lp.handle;
		e[2] = (uint8_t)(lp.handle >> 8);
		e[3] = 1;
		lp.enc++;
		ev(0x08, e, 4);		/* Encryption_Change on */
		break;
	case 0x201B:			/* ... Negative_Reply */
		lp.ltk_neg++;
		break;
	case 0x0406:
		if ((uint32_t)(a[0] | a[1] << 8) == lp.handle && lp.up) {
			lp.disc_cmds++;
			lp.disc_reason = a[2];
			lp.up = 0;
			host_hcictl_handle_del(lp.handle);
			e[0] = 0;
			e[1] = (uint8_t)lp.handle;
			e[2] = (uint8_t)(lp.handle >> 8);
			e[3] = 0x16;
			ev(0x05, e, 4);
		}
		break;
	case 0x200A:
		lp.adv_enable_seen = a[0];
		break;
	default:
		break;
	}
}

/* ---- classic: the phone as an A2DP source (Bluetooth stage 4b) ----------------------------------------------
 *
 * L2CAP and AVDTP as a phone plays them towards a sink, in BTstack's own message formats (l2cap.c,
 * l2cap_signaling.c, avdtp_util.c, avdtp_acceptor.c): the phone opens the signalling channel on PSM 0x19 and
 * sends the AVDTP commands (pa_call waits for the reply), then opens the media channel and sends media
 * packets (mp_*) from the simulated main loop. ph.* keeps what BTstack answered.
 */
#define PSM_AVDTP    0x19U
#define PSM_AVCTP    0x17U
#define AVDTP_SBC_MTU 672U

extern const uint8_t sbc_clip_a441j53[], sbc_clip_a441j53_end[];
#define CLIP_FRAMES 320U		/* the stage 3 clip a441j53: 44.1 kHz joint stereo bitpool 53 */
#define CLIP_FLEN   119U

static uint32_t le16(const uint8_t *p) { return (uint32_t)(p[0] | p[1] << 8); }

/* an ACL packet from the peer, any size up to the buffer of the port (media packets are 370 bytes) */
static void acl_up_big(uint32_t handle, uint32_t cid, const uint8_t *pl, uint32_t n)
{
	uint8_t b[8 + 700];

	b[0] = (uint8_t)handle;
	b[1] = (uint8_t)(handle >> 8 | 0x20);
	b[2] = (uint8_t)(n + 4);
	b[3] = (uint8_t)((n + 4) >> 8);
	b[4] = (uint8_t)n;
	b[5] = (uint8_t)(n >> 8);
	b[6] = (uint8_t)cid;
	b[7] = (uint8_t)(cid >> 8);
	memcpy(b + 8, pl, n);
	host_hcictl_emit(HCI_LINK_UP_ACL, b, n + 8);
}

struct pa_ch {
	uint16_t mine, theirs;		/* the phone's CID, BTstack's CID */
	uint16_t unit_mtu;		/* the MTU option of BTstack's Configuration_Request, 0: none */
	uint8_t asked, connected, got_req, rsp_sent, got_rsp, open;
};
enum { CH_SIG, CH_MEDIA, CH_AVCTP_P, CH_AVCTP_U, CH_SDP, CH_RFCOMM, PA_NCH };	/* AVDTP signalling and media; AVCTP the phone opened
					 * and AVCTP the unit opened (stage 5); the unit's SDP query */
struct pa_rsp {				/* one AVDTP packet BTstack sent on the signalling channel */
	uint8_t msg, label, sig, ptype, n;	/* msg: 0 command, 1 general reject, 2 accept, 3 reject */
	uint8_t p[60];
};
static struct {
	struct pa_ch ch[PA_NCH];	/* see the enum above */
	uint8_t sid, label;		/* L2CAP signalling identifier, AVDTP transaction label */
	struct pa_rsp rsp[24];
	uint32_t nrsp;
	uint32_t cmds_in;		/* AVDTP commands BTstack sent (the delay report) */
	uint32_t delay, delay_n;	/* the last delay report (0.1 ms) and how many came */
	uint32_t info_reqs, unit_disc, rejects, media_in, refused_conn;
	uint32_t refused_result;	/* the result of the last refused Connection_Response */
	uint32_t bad_refusals;		/* refusals not in the Core spec form (dcid 0, scid ours) */
	uint32_t unit_l2_reqs;		/* Connection_Requests from BTstack */
	uint32_t seid;			/* the unit's endpoint (from Discover, or the unit's Set_Configuration) */
	/* the unit opens A2DP (stage 5 D7): the phone serves its A2DP source record and accepts the unit's AVDTP
	 * channels; as acceptor it answers Discover (one SBC source, seid 1), the capabilities (SBC 16..48 kHz,
	 * every mode, bitpool 2..53, delay reporting), Set_Configuration, Open */
	uint32_t accept_av, sdp_a2dp, unit_av_conns;
	uint32_t unit_cmds[16];		/* AVDTP commands the unit sent, by signal */
	uint8_t cfg[4];			/* the SBC configuration the unit set */
} ph;

/* ---- the phone's AVRCP (Bluetooth stage 5, analysis/bt/10-stage5-plan.md 3.8) ----
 *
 * AVCTP on PSM 0x17 (single packets: label << 4 | packet type 0 << 2 | C/R << 1 | IPID, then PID 0x110E),
 * AV/C frames (ctype or response, subunit 0x48, opcode 0x7C pass through or 0x00 vendor dependent with company
 * 00 19 58, PDU id, packet type 0, 16 bit length), and for the unit's own connect an SDP server answering with
 * an AVRCP target record. Two roles, as a phone has both:
 *   controller: ar_call sends GetCapabilities, RegisterNotification, SetAbsoluteVolume, GetPlayStatus and waits
 *               for the response with the same label and PDU id; every response is also kept in ar.rx
 *   target:     answers the unit's GetCapabilities, RegisterNotification of the playback status (INTERIM, and
 *               CHANGED from ar_set_play) and pass through (ACCEPTED, or withheld)
 * Every response of the unit is checked against the label of the command it answers (ar.stray counts those that
 * answer nothing: a CHANGED must carry the label of the volume registration, any other response the label of an
 * open command). */
struct ar_msg {
	uint8_t label, ctype, opcode, pdu, n, event;
	uint8_t p[24];
};
static struct {
	/* behaviour switches (ar_reset: all off, rereg on) */
	uint32_t accept_unit;		/* serve the unit's SDP query and accept its AVCTP channel (else: PSM not supported) */
	uint32_t glare;			/* 1: open our own AVCTP just as the unit's request arrives; 2: and refuse the unit's once */
	uint32_t glare_done;
	uint32_t hold_press;		/* no response to the press of a pass through */
	uint32_t reject_release;	/* the release is answered REJECTED */
	uint32_t rereg;			/* register for volume changes again after each CHANGED (as Android does) */
	uint32_t play;			/* the playback status we report (0 stopped, 1 playing, 2 paused) */
	/* protocol state */
	uint8_t label;			/* the next command's label */
	uint8_t out_pdu[16], out_open[16];	/* commands waiting for their response, by label */
	uint8_t vol_label;		/* label of the volume registration */
	uint32_t vol_reg, play_reg;	/* registered for volume changes, for the playback status */
	uint8_t play_label;
	/* what the unit did */
	uint32_t unit_conns[PA_NCH], unit_disc[PA_NCH];	/* its L2CAP connects and disconnects per channel */
	uint32_t sdp_reqs, caps_asked, play_regs, stray, disc_ms;
	uint32_t vi_n, vc_n, vi_val, vc_val, vc_ms;	/* volume INTERIM and CHANGED seen, last values */
	uint32_t seen_val;		/* the last volume the phone learned, from either */
	uint32_t pt_n;
	struct { uint8_t label, op, ctype; uint32_t ms; } pt[32];
	struct ar_msg rx[64];
	uint32_t nrx;
} ar;

static void ar_reset(void)
{
	memset(&ar, 0, sizeof(ar));
	ar.rereg = 1;
	ar.play = 1;
}

/* a new link: the protocol state starts again, the switches stay */
static void ar_link_reset(void)
{
	memset(ar.out_open, 0, sizeof(ar.out_open));
	ar.vol_reg = ar.play_reg = 0;
	ar.label = 0;
}

static void pa_reset(void)
{
	uint32_t i;

	memset(&ph, 0, sizeof(ph));
	for (i = 0; i < PA_NCH; i++)
		ph.ch[i].mine = (uint16_t)(0x0240 + i);
	ph.sid = 1;
	ph.label = 1;
}

static void pa_l2_send(uint8_t code, uint8_t id, const uint8_t *d, uint32_t n)
{
	uint8_t b[64];

	b[0] = code;
	b[1] = id;
	b[2] = (uint8_t)n;
	b[3] = (uint8_t)(n >> 8);
	memcpy(b + 4, d, n);
	acl_up_big(cp.handle, 1, b, n + 4);
}

/* the phone opens a channel to a PSM: Connection_Request (psm, source cid) */
static void pa_connect_psm(uint32_t i, uint32_t psm)
{
	uint8_t d[4] = { (uint8_t)psm, (uint8_t)(psm >> 8), (uint8_t)ph.ch[i].mine, (uint8_t)(ph.ch[i].mine >> 8) };

	ph.ch[i].asked = 1;
	pa_l2_send(0x02, ph.sid++, d, 4);
}

static void pa_connect(uint32_t i) { pa_connect_psm(i, PSM_AVDTP); }

/* our Configuration_Request: destination cid, flags 0, option MTU */
static void pa_send_config(const struct pa_ch *c)
{
	uint8_t r[8];

	r[0] = (uint8_t)c->theirs;
	r[1] = (uint8_t)(c->theirs >> 8);
	r[2] = r[3] = 0;
	r[4] = 1;
	r[5] = 2;
	r[6] = (uint8_t)AVDTP_SBC_MTU;
	r[7] = (uint8_t)(AVDTP_SBC_MTU >> 8);
	pa_l2_send(0x04, ph.sid++, r, 8);
}

/* the phone closes a channel: Disconnection_Request (destination cid = BTstack's, source cid = ours) */
static void pa_disconnect(uint32_t i)
{
	uint8_t d[4] = { (uint8_t)ph.ch[i].theirs, (uint8_t)(ph.ch[i].theirs >> 8), (uint8_t)ph.ch[i].mine,
			 (uint8_t)(ph.ch[i].mine >> 8) };

	pa_l2_send(0x06, ph.sid++, d, 4);
}

static struct pa_ch *pa_by_mine(uint32_t cid)
{
	uint32_t i;

	for (i = 0; i < PA_NCH; i++)
		if (cid == ph.ch[i].mine)
			return &ph.ch[i];
	return 0;
}

static void pa_check_open(struct pa_ch *c)
{
	if (c->got_rsp && c->rsp_sent)
		c->open = 1;
}

/* signalling commands BTstack sent on L2CAP channel 1; 1: handled here (an echo request is not) */
static int pa_on_sig(const uint8_t *p, uint32_t n)
{
	const uint8_t *d = p + 4;
	uint8_t id = p[1], r[16];
	struct pa_ch *c;

	if (n < 4)
		return 1;
	switch (p[0]) {
	case 0x01:			/* command reject */
		ph.rejects++;
		return 1;
	case 0x02:			/* Connection_Request from BTstack (stage 5: SDP and AVCTP of its own AVRCP
					 * connect, D1): psm, scid. Refused ("PSM not supported") unless ar.accept_unit */
		ph.unit_l2_reqs++;
		c = 0;
		if ((ar.accept_unit || ph.accept_av) && le16(d) == 0x0001U)	/* SDP */
			c = &ph.ch[CH_SDP];
		else if (ph.accept_av && le16(d) == PSM_AVDTP) {	/* signalling first, then media */
			c = ph.ch[CH_SIG].connected ? &ph.ch[CH_MEDIA] : &ph.ch[CH_SIG];
			ph.unit_av_conns++;
		}
		else if (ar.accept_unit && le16(d) == PSM_AVCTP)
			c = &ph.ch[CH_AVCTP_U];
		if (c && c == &ph.ch[CH_AVCTP_U] && ar.glare && !ar.glare_done) {
			ar.glare_done = 1;
			pa_connect_psm(CH_AVCTP_P, PSM_AVCTP);	/* our own request, just before the answer */
			if (ar.glare == 2) {			/* and the unit's is refused: "no resources" */
				r[0] = r[1] = 0;
				r[2] = d[2];
				r[3] = d[3];
				r[4] = 4;
				r[5] = r[6] = r[7] = 0;
				pa_l2_send(0x03, id, r, 8);
				return 1;
			}
		}
		if (!c) {
			r[0] = r[1] = 0;
			r[2] = d[2];
			r[3] = d[3];
			r[4] = 2;
			r[5] = r[6] = r[7] = 0;
			pa_l2_send(0x03, id, r, 8);
			return 1;
		}
		ar.unit_conns[c - ph.ch]++;
		c->theirs = (uint16_t)le16(d + 2);
		c->connected = 1;
		c->got_req = c->got_rsp = c->rsp_sent = c->open = 0;
		r[0] = (uint8_t)c->mine;
		r[1] = (uint8_t)(c->mine >> 8);
		r[2] = d[2];
		r[3] = d[3];
		r[4] = r[5] = r[6] = r[7] = 0;
		pa_l2_send(0x03, id, r, 8);
		pa_send_config(c);
		return 1;
	case 0x03:			/* Connection_Response: dcid (BTstack's), scid (ours), result, status */
		c = pa_by_mine(le16(d + 2));
		/* a refusal must carry dcid 0 and our cid as scid (Core spec; BTstack v1.8.3 swapped them in
		 * l2cap.c:2057, corrected locally 2026-11-14, tools/patches/btstack-l2cap-refusal-cids.patch):
		 * one with scid 0 is counted and not taken */
		if (le16(d + 4) > 1 && (le16(d) != 0 || !c))
			ph.bad_refusals++;
		if (!c)
			return 1;
		if (le16(d + 4) == 0) {
			c->theirs = (uint16_t)le16(d);
			c->connected = 1;
			pa_send_config(c);
		} else if (le16(d + 4) != 1) {
			ph.refused_conn++;
			ph.refused_result = le16(d + 4);
		}
		return 1;
	case 0x04:			/* Configuration_Request from BTstack: destination cid (ours), flags, options */
		c = pa_by_mine(le16(d));
		if (!c)
			return 1;
		c->got_req = 1;
		{
			uint32_t len = le16(p + 2), o;

			for (o = 4; o + 2 <= len && 4 + o + 2 <= n; o += 2U + d[o + 1])
				if ((d[o] & 0x7F) == 1 && d[o + 1] == 2 && 4 + o + 4 <= n)
					c->unit_mtu = (uint16_t)le16(d + o + 2);
		}
		r[0] = (uint8_t)c->theirs;	/* the response names the peer's channel, as BTstack's own does */
		r[1] = (uint8_t)(c->theirs >> 8);
		r[2] = r[3] = 0;		/* flags */
		r[4] = r[5] = 0;		/* result: success */
		pa_l2_send(0x05, id, r, 6);
		c->rsp_sent = 1;
		pa_check_open(c);
		return 1;
	case 0x05:			/* Configuration_Response to ours: the cid is ours (BTstack names the peer's channel) */
		for (c = ph.ch; c < ph.ch + PA_NCH; c++)
			if (c->connected && c->mine == le16(d) && le16(d + 4) == 0) {
				c->got_rsp = 1;
				pa_check_open(c);
			}
		return 1;
	case 0x06:			/* Disconnection_Request from BTstack: dcid (ours), scid (BTstack's) */
		c = pa_by_mine(le16(d));
		if (c) {
			c->open = c->connected = c->got_req = c->got_rsp = c->rsp_sent = c->asked = 0;
			if (c < ph.ch + 2)
				ph.unit_disc++;
			else {
				ar.unit_disc[c - ph.ch]++;
				ar.disc_ms = uptime_ms();
			}
		}
		memcpy(r, d, 4);
		pa_l2_send(0x07, id, r, 4);
		return 1;
	case 0x07:			/* Disconnection_Response to ours: dcid, scid (as we sent them) */
		c = pa_by_mine(le16(d + 2));
		if (c)
			c->open = c->connected = c->got_req = c->got_rsp = c->rsp_sent = c->asked = 0;
		return 1;
	case 0x0A:			/* Information_Request: extended features (no fixed channels), the rest not supported */
		ph.info_reqs++;
		r[0] = d[0];
		r[1] = d[1];
		if (le16(d) == 2) {
			memset(r + 2, 0, 6);
			pa_l2_send(0x0B, id, r, 8);
		} else {
			r[2] = 1;
			r[3] = 0;
			pa_l2_send(0x0B, id, r, 4);
		}
		return 1;
	default:
		return 0;
	}
}

/* AVDTP packets from BTstack on the signalling channel: replies are kept, its own commands (the delay report)
 * are accepted */
static void pa_on_avdtp(const uint8_t *pl, uint32_t n)
{
	struct pa_rsp *r;
	uint8_t a[16];

	if (n < 2)
		return;
	r = &ph.rsp[ph.nrsp % (sizeof(ph.rsp) / sizeof(ph.rsp[0]))];
	memset(r, 0, sizeof(*r));
	r->msg = pl[0] & 3;
	r->ptype = (pl[0] >> 2) & 3;
	r->label = pl[0] >> 4;
	r->sig = pl[1] & 0x3F;
	r->n = (uint8_t)(n - 2 < sizeof(r->p) ? n - 2 : sizeof(r->p));
	memcpy(r->p, pl + 2, r->n);
	ph.nrsp++;
	if (r->msg == 0) {
		static const uint8_t caps[] = { 0x01, 0x00, 0x07, 0x06, 0x00, 0x00, 0xFF, 0xFF, 0x02, 0x35, 0x08, 0x00 };
		uint32_t k = 2, o;

		ph.cmds_in++;
		ph.unit_cmds[r->sig & 15]++;
		if (r->sig == 0x0D && n >= 5) {		/* Delay_Report: seid, delay (big endian, 0.1 ms) */
			ph.delay = (uint32_t)(pl[3] << 8 | pl[4]);
			ph.delay_n++;
		}
		a[0] = (uint8_t)(r->label << 4 | 2);
		a[1] = r->sig;
		if (!ph.accept_av) {
			;			/* accepted without parameters (BTstack's own Discover of an idle
						 * incoming channel finds nothing) */
		} else if (r->sig == 0x01) {		/* Discover: seid 1 not in use, audio source */
			a[k++] = 1 << 2;
			a[k++] = 0x00;
		} else if (r->sig == 0x02 || r->sig == 0x0C) {
			memcpy(a + k, caps, sizeof(caps));
			k += sizeof(caps) - (r->sig == 0x02 ? 2U : 0U);	/* delay reporting in Get_All only */
		} else if (r->sig == 0x03 && n >= 4) {	/* acp seid, int seid (the unit's), service capabilities */
			ph.seid = pl[3] >> 2;
			for (o = 4; o + 2 <= n; o += 2U + pl[o + 1])
				if (pl[o] == 0x07 && pl[o + 1] == 6 && o + 8 <= n)
					memcpy(ph.cfg, pl + o + 4, 4);
		}
		acl_up_big(cp.handle, ph.ch[0].theirs, a, k);
	}
}

/* ---- the phone's AVRCP: frames ---- */

#define AVC_CONTROL     0x00
#define AVC_STATUS      0x01
#define AVC_NOTIFY      0x03
#define AVC_NOT_IMPL    0x08
#define AVC_ACCEPTED    0x09
#define AVC_REJECTED    0x0A
#define AVC_STABLE      0x0C
#define AVC_CHANGED     0x0D
#define AVC_INTERIM     0x0F

/* the open AVCTP channel (the phone's own or the unit's) */
static struct pa_ch *ar_ch(void)
{
	if (ph.ch[CH_AVCTP_P].open)
		return &ph.ch[CH_AVCTP_P];
	if (ph.ch[CH_AVCTP_U].open)
		return &ph.ch[CH_AVCTP_U];
	return 0;
}

static void ar_frame(const struct pa_ch *c, uint8_t label, uint8_t cr, uint8_t ctype, uint8_t opcode,
		     const uint8_t *body, uint32_t n)
{
	uint8_t b[48];

	b[0] = (uint8_t)(label << 4 | cr << 1);
	b[1] = 0x11;
	b[2] = 0x0E;
	b[3] = ctype;
	b[4] = 0x48;
	b[5] = opcode;
	memcpy(b + 6, body, n);
	acl_up_big(cp.handle, c->theirs, b, 6 + n);
}

static void ar_vd(const struct pa_ch *c, uint8_t label, uint8_t cr, uint8_t ctype, uint8_t pdu,
		  const uint8_t *prm, uint32_t n)
{
	uint8_t body[32] = { 0x00, 0x19, 0x58, pdu, 0, (uint8_t)(n >> 8), (uint8_t)n };

	memcpy(body + 7, prm, n);
	ar_frame(c, label, cr, ctype, 0x00, body, 7 + n);
}

/* a command to the unit (the phone as controller): its label, or -1 with no AVCTP channel */
static int ar_send(uint8_t ctype, uint8_t pdu, const uint8_t *prm, uint32_t n)
{
	struct pa_ch *c = ar_ch();
	uint8_t label = (uint8_t)(ar.label++ & 15);

	if (!c)
		return -1;
	if (pdu == 0x31 && n >= 1 && prm[0] == 0x0D) {
		ar.vol_label = label;
		ar.vol_reg = 1;
	} else {
		ar.out_pdu[label] = pdu;
		ar.out_open[label] = 1;
	}
	ar_vd(c, label, 0, ctype, pdu, prm, n);
	return label;
}

/* a command and its response (the same label and PDU id; 0 after 300 ms) */
static const struct ar_msg *ar_call(uint8_t ctype, uint8_t pdu, const uint8_t *prm, uint32_t n)
{
	uint32_t before = ar.nrx, i, k;
	int label = ar_send(ctype, pdu, prm, n);
	const struct ar_msg *m;

	if (label < 0)
		return 0;
	for (i = 0; i < 300; i++) {
		for (k = before; k < ar.nrx; k++) {
			m = &ar.rx[k % NELEM(ar.rx)];
			if (m->label == label && m->pdu == pdu && !m->opcode)
				return m;
		}
		tick_ms();
	}
	return 0;
}

/* RegisterNotification of the volume: the INTERIM value, or -1 */
static int ar_register_vol(void)
{
	static const uint8_t prm[5] = { 0x0D };
	const struct ar_msg *m = ar_call(AVC_NOTIFY, 0x31, prm, 5);

	return m && m->ctype == AVC_INTERIM && m->n >= 2 ? m->p[1] : -1;
}

/* SetAbsoluteVolume: the value in the ACCEPTED, or -1 */
static int ar_set_vol(uint32_t v)
{
	uint8_t prm[1] = { (uint8_t)v };
	const struct ar_msg *m = ar_call(AVC_CONTROL, 0x50, prm, 1);

	return m && m->ctype == AVC_ACCEPTED && m->n >= 1 ? m->p[0] : -1;
}

/* SetAbsoluteVolume without waiting (a burst) */
static void ar_set_vol_nowait(uint32_t v)
{
	uint8_t prm[1] = { (uint8_t)v };

	ar_send(AVC_CONTROL, 0x50, prm, 1);
}

/* GetPlayStatus: the status byte, or -1 */
static int ar_play_status(void)
{
	const struct ar_msg *m = ar_call(AVC_STATUS, 0x30, 0, 0);

	return m && m->ctype == AVC_STABLE && m->n >= 9 ? m->p[8] : -1;
}

/* the playback status changes on the phone: CHANGED if the unit registered */
static void ar_set_play(uint32_t st)
{
	uint8_t prm[2] = { 0x01, (uint8_t)st };
	struct pa_ch *c = ar_ch();

	ar.play = st;
	if (ar.play_reg && c) {
		ar.play_reg = 0;
		ar_vd(c, ar.play_label, 1, AVC_CHANGED, 0x31, prm, 2);
	}
}

/* the unit's commands (it is the controller): the phone answers as a target */
static void ar_on_command(struct pa_ch *c, const uint8_t *p, uint32_t n)
{
	uint8_t label = (uint8_t)(p[0] >> 4), pdu, op;

	if (p[5] == 0x7C && n >= 8) {			/* pass through: operation id (bit 7: release), data length */
		op = p[6];
		ar.pt[ar.pt_n % NELEM(ar.pt)].label = label;
		ar.pt[ar.pt_n % NELEM(ar.pt)].op = op;
		ar.pt[ar.pt_n % NELEM(ar.pt)].ctype = p[3];
		ar.pt[ar.pt_n % NELEM(ar.pt)].ms = uptime_ms();
		ar.pt_n++;
		if (!(op & 0x80) && ar.hold_press)
			return;
		{
			uint8_t body[2] = { op, 0 };

			ar_frame(c, label, 1, (op & 0x80) && ar.reject_release ? AVC_REJECTED : AVC_ACCEPTED, 0x7C, body, 2);
		}
		return;
	}
	if (p[5] != 0x00 || n < 14)
		return;
	pdu = p[9];
	if (pdu == 0x10 && p[13] == 0x03) {		/* GetCapabilities, events */
		static const uint8_t caps[] = { 0x03, 9, 0x01, 0x02, 0x05, 0x06, 0x08, 0x09, 0x0A, 0x0B, 0x0C };

		ar.caps_asked++;
		ar_vd(c, label, 1, AVC_STABLE, 0x10, caps, sizeof(caps));
	} else if (pdu == 0x31) {			/* RegisterNotification: event, interval */
		uint8_t prm[2] = { p[13], 0 };

		if (p[13] == 0x01) {
			ar.play_reg = 1;
			ar.play_label = label;
			ar.play_regs++;
			prm[1] = (uint8_t)ar.play;
			ar_vd(c, label, 1, AVC_INTERIM, 0x31, prm, 2);
		} else {
			ar_vd(c, label, 1, AVC_NOT_IMPL, 0x31, prm, 1);
		}
	}
}

/* the unit's responses (it is the target): kept, checked against the labels, counted */
static void ar_on_response(const uint8_t *p, uint32_t n)
{
	uint8_t label = (uint8_t)(p[0] >> 4);
	struct ar_msg *m = &ar.rx[ar.nrx % NELEM(ar.rx)];
	uint32_t len = 0;

	memset(m, 0, sizeof(*m));
	m->label = label;
	m->ctype = p[3];
	m->opcode = p[5];
	ar.nrx++;
	if (p[5] != 0x00 || n < 13)
		return;
	m->pdu = p[9];
	len = (uint32_t)(p[11] << 8 | p[12]);
	if (len > n - 13)
		len = n - 13;
	m->n = (uint8_t)(len < sizeof(m->p) ? len : sizeof(m->p));
	memcpy(m->p, p + 13, m->n);
	if (m->pdu == 0x31 && m->n >= 1)
		m->event = m->p[0];
	if (m->pdu == 0x31 && m->event == 0x0D) {
		if (label != ar.vol_label)
			ar.stray++;
		if (m->ctype == AVC_INTERIM && m->n >= 2) {
			ar.vi_n++;
			ar.vi_val = ar.seen_val = m->p[1];
		} else if (m->ctype == AVC_CHANGED && m->n >= 2) {
			ar.vc_n++;
			ar.vc_val = ar.seen_val = m->p[1];
			ar.vc_ms = uptime_ms();
			ar.vol_reg = 0;
			if (ar.rereg) {			/* as Android does: register again at once */
				static const uint8_t prm[5] = { 0x0D };

				ar_send(AVC_NOTIFY, 0x31, prm, 5);
			}
		}
	} else if (m->pdu != 0x31) {
		if (!ar.out_open[label] || ar.out_pdu[label] != m->pdu)
			ar.stray++;
		else
			ar.out_open[label] = 0;
	}
}

static void ar_on_avctp(struct pa_ch *c, const uint8_t *p, uint32_t n)
{
	if (n < 6 || ((p[0] >> 2) & 3) || p[1] != 0x11 || p[2] != 0x0E)
		return;
	if ((p[0] >> 1) & 1)
		ar_on_response(p, n);
	else
		ar_on_command(c, p, n);
}

/* the SDP record of an AVRCP target: service class 0x110C, L2CAP PSM 0x17, AVCTP 1.4, profile 0x110E 1.6, features 1 */
static const uint8_t ar_sdp_rec[] = {
	0x35, 0x32, 0x35, 0x30,
	0x09, 0x00, 0x01, 0x35, 0x03, 0x19, 0x11, 0x0C,
	0x09, 0x00, 0x04, 0x35, 0x10, 0x35, 0x06, 0x19, 0x01, 0x00, 0x09, 0x00, 0x17,
	0x35, 0x06, 0x19, 0x00, 0x17, 0x09, 0x01, 0x04,
	0x09, 0x00, 0x09, 0x35, 0x08, 0x35, 0x06, 0x19, 0x11, 0x0E, 0x09, 0x01, 0x06,
	0x09, 0x03, 0x11, 0x09, 0x00, 0x01,
};

static int find_bytes(const uint8_t *hay, uint32_t n, const uint8_t *pat, uint32_t m);

/* the SDP record of an A2DP source (stage 5 D7: the unit opens A2DP): service class 0x110A, L2CAP PSM 0x19,
 * AVDTP 1.3, profile 0x110D 1.3 */
static const uint8_t pa_sdp_rec[] = {
	0x35, 0x2C, 0x35, 0x2A,
	0x09, 0x00, 0x01, 0x35, 0x03, 0x19, 0x11, 0x0A,
	0x09, 0x00, 0x04, 0x35, 0x10, 0x35, 0x06, 0x19, 0x01, 0x00, 0x09, 0x00, 0x19,
	0x35, 0x06, 0x19, 0x00, 0x19, 0x09, 0x01, 0x03,
	0x09, 0x00, 0x09, 0x35, 0x08, 0x35, 0x06, 0x19, 0x11, 0x0D, 0x09, 0x01, 0x03,
};

/* ServiceSearchAttributeRequest (0x06) from the unit's SDP client: the answer with the record (A2DP source when
 * the pattern asks for 0x110A, else AVRCP target), no continuation */
static void ar_on_sdp(const uint8_t *p, uint32_t n)
{
	static const uint8_t src[3] = { 0x19, 0x11, 0x0A };
	uint8_t b[96];
	const uint8_t *rec = ar_sdp_rec;
	uint32_t k = sizeof(ar_sdp_rec), plen;

	if (n < 5 || p[0] != 0x06)
		return;
	if (find_bytes(p, n, src, 3)) {
		rec = pa_sdp_rec;
		k = sizeof(pa_sdp_rec);
		ph.sdp_a2dp++;
	} else {
		ar.sdp_reqs++;
	}
	plen = 2 + k + 1;
	b[0] = 0x07;
	b[1] = p[1];
	b[2] = p[2];
	b[3] = (uint8_t)(plen >> 8);
	b[4] = (uint8_t)plen;
	b[5] = (uint8_t)(k >> 8);
	b[6] = (uint8_t)k;
	memcpy(b + 7, rec, k);
	b[7 + k] = 0;
	acl_up_big(cp.handle, ph.ch[CH_SDP].theirs, b, 8 + k);
}

static int ar_on_acl(uint32_t cid, const uint8_t *pl, uint32_t n)
{
	if (cid == ph.ch[CH_AVCTP_P].mine) {
		ar_on_avctp(&ph.ch[CH_AVCTP_P], pl, n);
		return 1;
	}
	if (cid == ph.ch[CH_AVCTP_U].mine) {
		ar_on_avctp(&ph.ch[CH_AVCTP_U], pl, n);
		return 1;
	}
	if (cid == ph.ch[CH_SDP].mine) {
		ar_on_sdp(pl, n);
		return 1;
	}
	return 0;
}

static void rf_on_data(const uint8_t *p, uint32_t n);

/* 1: the packet was for the phone's channels */
static int pa_on_acl(uint32_t cid, const uint8_t *pl, uint32_t n)
{
	if (cid == 1)
		return n >= 4 && pa_on_sig(pl, n);
	if (ar_on_acl(cid, pl, n))
		return 1;
	if (cid && cid == ph.ch[CH_RFCOMM].mine) {
		rf_on_data(pl, n);
		return 1;
	}
	if (cid && cid == ph.ch[0].mine) {
		pa_on_avdtp(pl, n);
		return 1;
	}
	if (cid && cid == ph.ch[1].mine) {
		ph.media_in++;
		return 1;
	}
	return 0;
}

static int cond_pa_sig_open(void) { return ph.ch[0].open; }
static int cond_pa_media_open(void) { return ph.ch[1].open; }
static int cond_pa_sig_closed(void) { return !ph.ch[0].connected; }
static int cond_pa_media_closed(void) { return !ph.ch[1].connected; }

/* an AVDTP command on the signalling channel; the reply (or 0 after 300 ms) */
static const struct pa_rsp *pa_call(uint8_t sig, const uint8_t *prm, uint32_t n)
{
	uint8_t b[64], label = (uint8_t)(ph.label++ & 15);
	uint32_t i, k, before = ph.nrsp;
	const struct pa_rsp *r;

	b[0] = (uint8_t)(label << 4);
	b[1] = sig;
	memcpy(b + 2, prm, n);
	acl_up_big(cp.handle, ph.ch[0].theirs, b, n + 2);
	for (i = 0; i < 300; i++) {
		for (k = before; k < ph.nrsp; k++) {
			r = &ph.rsp[k % (sizeof(ph.rsp) / sizeof(ph.rsp[0]))];
			if (r->msg && r->label == label && r->sig == sig)
				return r;
		}
		tick_ms();
	}
	return 0;
}

/* SBC configuration bytes: 44.1 kHz 0x20, 48 kHz 0x10, 32 kHz 0x40, 16 kHz 0x80 | channel mode (joint 1,
 * stereo 2, dual 4, mono 8); block length 16 (0x10), 8 subbands (0x04), loudness (1) */
#define SBC_44K_JOINT 0x21
#define SBC_48K_JOINT 0x11
#define SBC_32K_JOINT 0x41
#define SBC_16K_JOINT 0x81
#define SBC_B16_S8_L  0x15

static const struct pa_rsp *pa_set_config(uint8_t c0, uint8_t minbp, uint8_t maxbp)
{
	uint8_t b[16] = { (uint8_t)(ph.seid << 2), (uint8_t)(1 << 2), 0x01, 0x00, 0x07, 0x06, 0x00, 0x00, c0,
			  SBC_B16_S8_L, minbp, maxbp, 0x08, 0x00 };

	return pa_call(0x03, b, 14);
}

static const struct pa_rsp *pa_seid_call(uint8_t sig)
{
	uint8_t b[1] = { (uint8_t)(ph.seid << 2) };

	return pa_call(sig, b, 1);
}

/* the signalling channel and the discovery: 1 when the unit answered with its endpoint */
static int pa_signalling(void)
{
	const struct pa_rsp *r;

	pa_connect(0);
	run_until(cond_pa_sig_open, 500);
	if (!ph.ch[0].open)
		return 0;
	r = pa_call(0x01, 0, 0);			/* Discover */
	if (!r || r->msg != 2 || r->n < 2)
		return 0;
	ph.seid = r->p[0] >> 2;
	return 1;
}

/* the media channel after Open: 1 once both configurations went through */
static int pa_media_channel(void)
{
	pa_connect(1);
	run_until(cond_pa_media_open, 500);
	return ph.ch[1].open;
}

/* ---- media packets: the canned clip, 3 frames of 119 bytes a packet (370 bytes; mp_fpp 5: 608 bytes as
 * the Pixel 8a's offload encoder sends), RTP sequence from 0xFFF0 so it wraps ---- */

static uint32_t mp_fpp = 3;		/* frames per packet of the next mp_start */

static struct {
	uint32_t on, k, first, seq0, rate;	/* packets sent; frame index of the first frame */
	uint32_t fpp;			/* frames per packet */
	uint64_t t0;			/* virtual time of packet 0 */
	uint32_t sent;
	uint32_t skip_from, skip_n;	/* packets k in [skip_from, skip_from + skip_n) are not sent (lost in the air) */
} mp;

static uint32_t mp_build(uint8_t *b, uint32_t k)
{
	uint32_t seq = (mp.seq0 + k) & 0xFFFFU, ts = 0x10000U + k * 128U * mp.fpp, j, f;

	b[0] = 0x80;
	b[1] = 0x60;
	b[2] = (uint8_t)(seq >> 8);
	b[3] = (uint8_t)seq;
	b[4] = (uint8_t)(ts >> 24);
	b[5] = (uint8_t)(ts >> 16);
	b[6] = (uint8_t)(ts >> 8);
	b[7] = (uint8_t)ts;
	b[8] = 0x12;
	b[9] = 0x34;
	b[10] = 0x56;
	b[11] = 0x78;
	b[12] = (uint8_t)mp.fpp;	/* SBC media header: the frame count, not fragmented */
	for (j = 0; j < mp.fpp; j++) {
		f = (mp.first + mp.fpp * k + j) % CLIP_FRAMES;
		memcpy(b + 13 + j * CLIP_FLEN, sbc_clip_a441j53 + f * CLIP_FLEN, CLIP_FLEN);
	}
	return 13 + mp.fpp * CLIP_FLEN;
}

/* start sending at the current virtual time (rate: the stream's) */
static void mp_start(uint32_t first, uint32_t rate)
{
	mp.first = first;
	mp.fpp = mp_fpp;
	mp.k = 0;
	mp.seq0 = 0xFFF0U;
	mp.rate = rate;
	mp.t0 = now_us;
	mp.sent = 0;
	mp.on = 1;
}

static void mp_pump(void)
{
	uint8_t b[700];
	uint32_t n;

	while (mp.on && now_us >= mp.t0 + (uint64_t)mp.k * 128000000ULL * mp.fpp / mp.rate) {
		if (cp.up && ph.ch[1].open && !(mp.k >= mp.skip_from && mp.k < mp.skip_from + mp.skip_n)) {
			n = mp_build(b, mp.k);
			acl_up_big(cp.handle, ph.ch[1].theirs, b, n);
			mp.sent++;
		}
		mp.k++;
	}
}

/* virtual time passes with the radio still delivering but no main loop, no IRQ, no timer, no player: what the
 * ring has to hold while the main loop is busy */
static void gap_ms(uint32_t ms)
{
	uint64_t end = now_us + (uint64_t)ms * 1000U;

	while (now_us < end) {
		now_us += 100;
		mp_pump();
	}
}

/* the LE central's ATT client (plan 13, cases 57 to 60): every ATT PDU BTstack sends it, the responses one at
 * a time, the notifications of the reply characteristic (handle 0x000e) put together in order */
static struct {
	uint8_t rsp[256];		/* the last response (any PDU but a notification or indication) */
	uint32_t rsp_len, rsp_got, mark;
	char ntf[4096];			/* the reply characteristic's notification values, in order */
	uint32_t ntf_len, ntf_n, ntf_max, ntf_other, ind;	/* bytes, notifications, the longest value;
								 * notifications of another handle, indications */
	uint8_t ind_val[8];		/* the last indication: handle, value (Service Changed: 4 bytes) */
	uint32_t ind_len, confirms;
} la;
static uint32_t la_no_confirm;		/* plan 13: the central leaves indications unconfirmed */

static void la_on_att(const uint8_t *pl, uint32_t n)
{
	uint32_t k;

	if (pl[0] == 0x1B && n >= 3) {			/* Handle Value Notification: handle, value */
		if (le16(pl + 1) != 0x000E) {
			la.ntf_other++;
			return;
		}
		k = n - 3;
		if (la.ntf_len + k < sizeof(la.ntf)) {
			memcpy(la.ntf + la.ntf_len, pl + 3, k);
			la.ntf_len += k;
			la.ntf[la.ntf_len] = 0;
		}
		la.ntf_n++;
		if (k > la.ntf_max)
			la.ntf_max = k;
		return;
	}
	if (pl[0] == 0x1D) {				/* Handle Value Indication: confirmed (0x1e) */
		static const uint8_t cf[1] = { 0x1E };

		la.ind++;
		la.ind_len = n - 1 < sizeof(la.ind_val) ? n - 1 : (uint32_t)sizeof(la.ind_val);
		memcpy(la.ind_val, pl + 1, la.ind_len);
		if (!la_no_confirm) {
			la.confirms++;
			acl_up(lp.handle, 4, cf, 1);
		}
		return;
	}
	k = n < sizeof(la.rsp) ? n : (uint32_t)sizeof(la.rsp);
	memcpy(la.rsp, pl, k);
	la.rsp_len = k;
	la.rsp_got++;
}

/* ACL data BTstack sent: ATT responses (channel 4), Security Manager (6) */
static uint32_t acl_seen, acl_echo_req, peer_echo;
static void peer_on_acl(const uint8_t *p, uint32_t n)
{
	/* L2CAP reassembly as a real central does: BTstack splits a PDU longer than the
	 * controller's ACL buffer (our controller: 339 bytes classic, 251 bytes LE) into a
	 * first packet and continuations (packet boundary flag 01); a long notification
	 * comes so (plan 15: the sound list) */
	static uint8_t frag[8 + 2048];
	static uint32_t frag_n, frag_want;
	uint32_t cid, len, alen;
	const uint8_t *pl;

	acl_seen++;
	if (n >= 4 && ((p[1] >> 4) & 3) == 1) {		/* a continuation */
		alen = (uint32_t)(p[2] | p[3] << 8);
		if (!frag_want || alen + 4 > n || frag_n + alen > sizeof(frag)) {
			frag_want = 0;
			return;
		}
		memcpy(frag + frag_n, p + 4, alen);
		frag_n += alen;
		if (frag_n < frag_want)
			return;
		frag_want = 0;
		p = frag;
		n = frag_n;
	} else if (n >= 8 && (uint32_t)(p[4] | p[5] << 8) + 8 > n && n <= sizeof(frag)) {
		memcpy(frag, p, n);			/* the first of several */
		frag_n = n;
		frag_want = (uint32_t)(p[4] | p[5] << 8) + 8;
		return;
	}
	if (n < 8)
		return;
	len = (uint32_t)(p[4] | p[5] << 8);
	cid = (uint32_t)(p[6] | p[7] << 8);
	pl = p + 8;
	if (len + 8 > n)
		return;
	if (cid == 4 && len)
		la_on_att(pl, len);
	if (cid == 4 && len && (pl[0] == 0x09 || pl[0] == 0x0B)) {	/* Read By Type / Read response */
		memcpy(lp.att, pl, len < sizeof(lp.att) ? len : sizeof(lp.att));
		lp.att_len = len;
		lp.att_got++;
	} else if (cid == 6) {
		lp_on_smp(pl, len);
	} else if (pa_on_acl(cid, pl, len)) {
		;				/* the A2DP phone's L2CAP and AVDTP (stage 4b) */
	} else if (cid == 1 && len >= 4 && pl[0] == 0x08) {		/* L2CAP echo request */
		acl_echo_req++;
		if (peer_echo && cp.up) {			/* the phone answers: echo response, same data */
			uint8_t r[700];
			uint32_t k = len < sizeof(r) ? len : (uint32_t)sizeof(r);

			memcpy(r, pl, k);
			r[0] = 0x09;
			acl_up_big(cp.handle, 1, r, k);
		}
	}
}

static void peer_on_cmd(uint32_t op, const uint8_t *p, uint32_t n)
{
	cp_on_cmd(op, p, n);
	lp_on_cmd(op, p);
}

static void peers_reset(void)
{
	cp_reset();
	lp_reset();
	memset(&la, 0, sizeof(la));
	pa_reset();
	ar_reset();
	memset(&mp, 0, sizeof(mp));
	acl_seen = acl_echo_req = peer_echo = 0;
	host_hcictl_on_cmd = peer_on_cmd;
	host_hcictl_on_acl = peer_on_acl;
}
/* ---- common steps ---------------------------------------------------------------------------------------------------------- */

#define KEYS_START FLASH_KEYS_START
#define KEYS_SIZE  FLASH_KEYS_SIZE

static uint32_t mark_cmds(void) { return host_hcictl_ncmd; }

/* index of the first command with that opcode at or after from, or -1 */
static int cmd_find(uint32_t op, uint32_t from)
{
	uint32_t i;

	for (i = from; i < host_hcictl_ncmd; i++)
		if (host_hcictl_cmdlog[i].op == op)
			return (int)i;
	return -1;
}

static uint32_t cmd_count(uint32_t op, uint32_t from)
{
	uint32_t i, n = 0;

	for (i = from; i < host_hcictl_ncmd; i++)
		n += host_hcictl_cmdlog[i].op == op;
	return n;
}

/* a power on: fake world, peers, the unit's identity, bt_host_boot */
static void unit_boot(uint32_t rtc, uint32_t seed)
{
	world_reset();
	unit_rtc_s = rtc;
	unit_adc_seed = seed;
	peers_reset();
	bt_host_boot();
}

static void reverse_n(uint8_t *d, const uint8_t *s, uint32_t n);

static int radio_on(uint32_t *ms)
{
	uint32_t t0 = uptime_ms();
	long r;

	bt_cmd("ON");
	run_ms(1);
	r = run_until(is_working, 4000);
	if (ms)
		*ms = uptime_ms() - t0;
	bt_port_get_addrs(sh->bd, sh->le);
	reverse_n(smp_ra, sh->bd, 6);	/* decision A: the public address */
	return r >= 0;
}

/* plan 13 D5: a new bond only in pairing mode; 1 s of it (BT PAIR 1, as tools/tbx.py bt pair), so that it is over
 * again soon after the bond (discoverability, D7) */
static void pair_mode(void)
{
	bt_cmd("PAIR 1");
}

static uint32_t radio_off(void)
{
	uint32_t t0 = uptime_ms();

	bt_cmd("OFF");
	return uptime_ms() - t0;
}

static int link_of_le_up(void);
static int cond_cp_up(void) { return cp.up && bt_host_links() >= 1; }
static int cond_cp_down(void) { return !cp.up && bt_host_links() == 0; }
static int cond_ssp_done(void) { return cp.ssp_done && cp.enc; }
static int cond_cp_authed(void) { return cp.key_reply && cp.enc; }
static int cond_lp_up(void) { return lp.up && link_of_le_up(); }
static int cond_two_links(void) { return cp.up && lp.up && bt_port_links() == 2; }

static int link_of_le_up(void)
{
	uint32_t i;
	const struct bt_link *l;

	for (i = 0; i < BT_PORT_LINKS; i++)
		if ((l = bt_port_link(i)) != 0 && l->le)
			return 1;
	return 0;
}

static const struct bt_link *link_of(uint32_t le)
{
	const struct bt_link *l;
	uint32_t i;

	for (i = 0; i < BT_PORT_LINKS; i++)
		if ((l = bt_port_link(i)) != 0 && l->le == le)
			return l;
	return 0;
}

static int find_bytes(const uint8_t *hay, uint32_t n, const uint8_t *pat, uint32_t m)
{
	uint32_t i;

	for (i = 0; i + m <= n; i++)
		if (!memcmp(hay + i, pat, m))
			return 1;
	return 0;
}

static void reverse_n(uint8_t *d, const uint8_t *s, uint32_t n)
{
	uint32_t i;

	for (i = 0; i < n; i++)
		d[i] = s[n - 1 - i];
}

static struct bt_key_stats keystats(void)
{
	struct bt_key_stats k;

	bt_port_key_stats(&k);
	return k;
}

static void hex(char *out, const uint8_t *p, uint32_t n)
{
	uint32_t i;

	for (i = 0; i < n; i++)
		sprintf(out + 2 * i, "%02x", p[i]);
}

/* the address text of the BT STATUS line (most significant byte first) */
static void addr_text_(char *out, const uint8_t a[6])
{
	sprintf(out, "%02x:%02x:%02x:%02x:%02x:%02x", a[5], a[4], a[3], a[2], a[1], a[0]);
}

/* ---- the crypto self check (the AES the fake controller and the LE peer share) -------------------------------------- */

static void t_crypto(void)
{
	static const uint8_t zero[16], aes0[16] = {
		0x66, 0xe9, 0x4b, 0xd4, 0xef, 0x8a, 0x2c, 0x3b, 0x88, 0x4c, 0xfa, 0x59, 0xca, 0x34, 0x2b, 0x2e,
	};
	uint8_t out[16];

	aes128(zero, zero, out);
	CHECK(!memcmp(out, aes0, 16), "test helper: AES-128 of zero with key zero is 66e94bd4ef8a2c3b884cfa59ca342b2e");
}

/* ---- test 1: start up ------------------------------------------------------------------------------------------------------ */

struct cmdspec {
	uint16_t op;
	uint8_t len;
};

/* what BTstack sends to the controller at the first start, in order
 * (observed: the log of the first run on our controller's HCI layer, plan
 * 20 M8.4, then checked against the plan's start up: Reset first, then
 * BTstack's init list as far as our controller's supported commands bitmap
 * (0x1002, ctrl_hci.c) lets it go; no 0x1004: the features have no
 * extended page) */
static const struct cmdspec expect_start[] = {
	{ 0x0c03, 0 },		/* Reset */
	{ 0x1001, 0 },		/* Read_Local_Version_Information */
	{ 0x0c14, 0 },		/* Read_Local_Name */
	{ 0x1002, 0 },		/* Read_Local_Supported_Commands */
	{ 0x1009, 0 },		/* Read_BD_ADDR */
	{ 0x1005, 0 },		/* Read_Buffer_Size */
	{ 0x1003, 0 },		/* Read_Local_Supported_Features */
	{ 0x0c01, 8 },		/* Set_Event_Mask */
	{ 0x0c56, 1 },		/* Write_Simple_Pairing_Mode */
	{ 0x0c45, 1 },		/* Write_Inquiry_Mode */
	{ 0x2002, 0 },		/* LE_Read_Buffer_Size */
	{ 0x0c6d, 2 },		/* Write_LE_Host_Supported */
	{ 0x2001, 8 },		/* LE_Set_Event_Mask */
	{ 0x0c24, 3 },		/* Write_Class_Of_Device */
	{ 0x0c13, 248 },	/* Write_Local_Name */
	{ 0x0c52, 241 },	/* Write_Extended_Inquiry_Response */
	{ 0x080f, 2 },		/* Write_Default_Link_Policy_Settings */
	{ 0x0c18, 2 },		/* Write_Page_Timeout */
	{ 0x0c1a, 1 },		/* Write_Scan_Enable */
};

static void t_startup(void *arg)
{
	struct bt_port_stats ps;
	struct bt_stats hs;
	uint32_t i, n, ms, ok = 1, first_diff = 0;
	uint8_t a[6], want[6];
	int k;
	char b1[64], b2[64];

	(void)arg;
	unit_boot(1000, 1);
	ok = radio_on(&ms);
	CHECK(ok, "1 start up: BTstack reaches its working state (state %u)", (unsigned)bt_host_state());
	ok = 1;
	num("startup_ms", ms);
	CHECK(ms <= 1500, "1 start up: working %u ms of fake time after bt on (plan 2a: within 1500 ms)", ms);
	n = mark_cmds();
	run_ms(1500);			/* the LE advertising set up and BTstack's random numbers */
	CHECK(host_hcictl_resets == 1 && cmd_count(0x0c03, 0) == 1,
	      "1 start up: HCI Reset sent once (%u), no resend", host_hcictl_resets);
	CHECK(host_hcictl_cmdlog[0].op == 0x0c03, "1 start up: the first command is Reset (0x%04x)",
	      host_hcictl_cmdlog[0].op);
	CHECK(host_hcictl_nrefused == 0, "1 start up: the controller refused no send (%u)", host_hcictl_nrefused);
	/* the commands up to the end of the init list */
	for (i = 0; i < NELEM(expect_start); i++)
		if (i >= n || host_hcictl_cmdlog[i].op != expect_start[i].op ||
		    host_hcictl_cmdlog[i].len != expect_start[i].len) {
			ok = 0;
			first_diff = i;
			break;
		}
	CHECK(ok && n >= NELEM(expect_start),
	      "1 start up: the init commands are the %zu expected ones (first difference at %u: got "
	      "%04x/%u, want %04x/%u)", NELEM(expect_start), first_diff,
	      first_diff < n ? host_hcictl_cmdlog[first_diff].op : 0,
	      first_diff < n ? host_hcictl_cmdlog[first_diff].len : 0,
	      expect_start[first_diff % NELEM(expect_start)].op,
	      expect_start[first_diff % NELEM(expect_start)].len);
	CHECK(cmd_count(0x1002, 0) == 1 && cmd_count(0x1003, 0) == 1 && cmd_count(0x1004, 0) == 0,
	      "1 start up: 0x1002 and 0x1003 go to the controller once each (it answers them itself), no 0x1004");
	bt_port_get_stats(&ps);
	CHECK(ps.shim == 0, "1 start up: no shim answer on our controller (%lu)", UL(ps.shim));
	CHECK(ps.nz == 0, "1 start up: no non-zero status (%lu: %04x/%02x)", UL(ps.nz), ps.nz_op[0], ps.nz_status[0]);
	CHECK(ps.refused == 0 && ps.cmds == host_hcictl_ncmd,
	      "1 start up: %lu commands sent to the controller, %lu refused", UL(ps.cmds), UL(ps.refused));
	CHECK(host_hcictl_unknown == 0, "1 start up: the controller knows every command BTstack sent (%u unknown, "
	      "the first %04x)", host_hcictl_unknown, host_hcictl_unknown_op[0]);

	/* what the commands carry */
	k = cmd_find(0x0c24, 0);
	CHECK(k >= 0 && !memcmp(host_hcictl_cmdlog[k].p, "\x14\x04\x24", 3),
	      "1 start up: class of device 0x240414");
	k = cmd_find(0x0c13, 0);
	CHECK(k >= 0 && !strcmp((const char *)host_hcictl_cmdlog[k].p, unit_name()),
	      "1 start up: local name %s (plan 14 D3: from the unit's address)", unit_name());
	k = cmd_find(0x0c52, 0);
	CHECK(k >= 0 && host_hcictl_cmdlog[k].p[0] == 0 && host_hcictl_cmdlog[k].p[1] == (int)(1 + strlen(unit_name())) &&
	      host_hcictl_cmdlog[k].p[2] == 0x09 &&
	      !memcmp(host_hcictl_cmdlog[k].p + 3, unit_name(), strlen(unit_name())),
	      "1 start up: extended inquiry response with the complete local name");
	k = cmd_find(0x0c1a, 0);
	CHECK(k >= 0 && host_hcictl_cmdlog[k].p[0] == 3,
	      "1 start up: scan enable 3 (inquiry and page): discoverable while no key is stored (%d)",
	      k >= 0 ? host_hcictl_cmdlog[k].p[0] : -1);
	k = cmd_find(0x0c56, 0);
	CHECK(k >= 0 && host_hcictl_cmdlog[k].p[0] == 1, "1 start up: Secure Simple Pairing mode on");
	k = cmd_find(0x2005, 0);
	printf("INFO 2005 params: ");
	if (k >= 0) {
		hex(b1, host_hcictl_cmdlog[k].p, 6);
		addr_text_(b2, sh->le);
		printf("%s (stored LE address %s)\n", b1, b2);
	} else {
		printf("not sent\n");
	}
	k = cmd_find(0x2006, 0);
	printf("INFO 2006 params: ");
	if (k >= 0) {
		hex(b1, host_hcictl_cmdlog[k].p, 15);
		printf("%s\n", b1);
	} else {
		printf("not sent\n");
	}
	k = cmd_find(0x2008, 0);
	if (k >= 0) {
		hex(b1, host_hcictl_cmdlog[k].p, 20);
		printf("INFO 2008 params: %s\n", b1);
	}
	CHECK(k >= 0 && host_hcictl_cmdlog[k].p[0] == (int)(5 + strlen(unit_name())) && host_hcictl_cmdlog[k].p[1] == 2 &&
	      host_hcictl_cmdlog[k].p[4] == (int)(1 + strlen(unit_name())) &&
	      !memcmp(host_hcictl_cmdlog[k].p + 6, unit_name(), strlen(unit_name())),
	      "1 start up: advertising data: flags and the complete local name");
	/* decision A (2026-11-13): one dual mode device: flags 1A (BR/EDR
	 * supported), the public address (no random address, own address type 0) */
	CHECK(k >= 0 && host_hcictl_cmdlog[k].p[3] == 0x1A, "1 start up: advertising flags 1A (dual mode)");
	CHECK(cmd_find(0x2005, 0) < 0, "1 start up: no LE random address set");
	k = cmd_find(0x2006, 0);
	CHECK(k >= 0 && host_hcictl_cmdlog[k].p[5] == 0, "1 start up: advertising with the public address");
	k = cmd_find(0x200a, 0);
	CHECK(k >= 0 && host_hcictl_cmdlog[k].p[0] == 1 && host_hcictl_adv_on, "1 start up: advertising enabled");

	/* BTstack read the address the init block carried back with Read_BD_ADDR */
	gap_local_bd_addr(a);
	reverse_n(want, sh->bd, 6);
	CHECK(!memcmp(a, want, 6), "1 start up: BTstack's local address is the one generated and stored");
	bt_get_stats(&hs);
	num("heap_bb_peak", hs.heap_peak);
	num("heap_bt_peak", ps.heap_peak);
	num("ring_peak", hs.ring_peak);
	CHECK(hs.ring_drops == 0 && hs.crit_errors == 0, "1 start up: no ring drops (%lu), no critical section errors (%lu)",
	      UL(hs.ring_drops), UL(hs.crit_errors));
	CHECK(log_find("bt: start failed", 0) < 0 && log_find("refused", 0) < 0 && log_find("BTstack abort", 0) < 0,
	      "1 start up: no failure line in the log");
	if (verbose)
		log_dump(0);
}

/* ---- test 2 and 3: classic pairing, then a power cycle ------------------------------------------------------------------ */

static int cond_pair_over(void) { return log_find("bt: pairing mode over", 0) >= 0; }

static void t_classic_pair(void *arg)
{
	struct bt_key_stats k0, k1;
	struct bt_port_stats ps;
	struct bt_stats hs;
	uint32_t m, ms, c, l, i;
	const struct bt_link *lk;
	uint8_t kr[16], pk[16];
	int a_acc, a_neg, a_io, a_conf;
	const char *st;
	long at;
	char line[200];

	(void)arg;
	unit_boot(1000, 1);
	if (!radio_on(&ms)) {
		CHECK(0, "2 pairing: the radio did not start");
		return;
	}
	run_ms(1500);
	k0 = keystats();
	m = mark_cmds();
	cp_connect();
	run_until(cond_cp_up, 500);
	CHECK(cp.up && cp.accepted == 1 && !memcmp(cp.accept_addr, cp.addr, 6),
	      "2 pairing: Connection_Request answered by Accept_Connection_Request for the phone (role %u)",
	      cp.accept_role);
	CHECK(bt_host_links() == 1 && (lk = link_of(0)) != 0 && lk->handle == cp.handle &&
	      !memcmp(lk->peer, cp.addr, 6), "2 pairing: the port follows one classic link");
	pair_mode();
	cp_authenticate();
	run_until(cond_ssp_done, 1500);
	run_ms(300);
	run_until(cond_pair_over, 1500);	/* discoverable stays on until pairing mode is over (D5) */
	a_acc = cmd_find(0x0409, m);
	a_neg = cmd_find(0x040c, m);
	a_io = cmd_find(0x042b, m);
	a_conf = cmd_find(0x042c, m);
	CHECK(a_acc >= 0 && a_neg > a_acc && a_io > a_neg && a_conf > a_io,
	      "2 pairing: BTstack sent Accept, Link_Key_Request_Negative_Reply, IO_Capability_Request_Reply "
	      "and User_Confirmation_Request_Reply in this order (%d %d %d %d)", a_acc, a_neg, a_io, a_conf);
	CHECK(cp.io_reply == 1 && cp.io_cap == 3 && cp.io_oob == 0 && cp.io_auth == 0x04,
	      "2 pairing: IO capability NoInputNoOutput (%u), no OOB (%u), general bonding without MITM 0x%02x",
	      cp.io_cap, cp.io_oob, cp.io_auth);
	CHECK(cp.confirm_reply == 1, "2 pairing: the user confirmation was accepted automatically (%u)",
	      cp.confirm_reply);
	CHECK(cmd_count(0x042d, m) == 0 && cmd_count(0x040b, m) == 0,
	      "2 pairing: no negative confirmation, no key reply for a new peer");
	CHECK(log_find("Just Works confirmation", 0) >= 0 && log_find("pairing with", 0) >= 0,
	      "2 pairing: the log shows the confirmation and the pairing result");
	at = log_find("link key (type", 0);
	if (at >= 0)
		log_line(at, line, sizeof(line));
	else
		line[0] = 0;
	CHECK(at >= 0 && strstr(line, "keys 1/0") != 0, "2 pairing: link key stored, keys 1/0 (%s)", line);
	lk = link_of(0);
	CHECK(lk && lk->enc == 1, "2 pairing: the link is encrypted (the port saw Encryption_Change)");
	CHECK(lk && gap_security_level(lk->handle) >= LEVEL_2,
	      "2 pairing: BTstack's security level of the link is %d (authenticated and encrypted)",
	      lk ? (int)gap_security_level(lk->handle) : -1);
	/* the key in the simulated key region */
	memcpy(pk, PHONE_KEY, 16);
	reverse_n(kr, pk, 16);
	CHECK(find_bytes(sh->chip + KEYS_START, KEYS_SIZE, pk, 16) ||
	      find_bytes(sh->chip + KEYS_START, KEYS_SIZE, kr, 16),
	      "2 pairing: the link key is in the key region 0xC18000..0xC1BFFF of the simulated flash");
	reverse_n(kr, PHONE_ADDR, 6);
	CHECK(find_bytes(sh->chip + KEYS_START, KEYS_SIZE, PHONE_ADDR, 6) ||
	      find_bytes(sh->chip + KEYS_START, KEYS_SIZE, kr, 6),
	      "2 pairing: the phone's address is stored with it");
	k1 = keystats();
	num("keyregion_bytes_per_classic_pairing", k1.used - k0.used);
	num("keyregion_writes_per_classic_pairing", (unsigned long)(k1.writes - k0.writes));
	CHECK(k1.erases == 0 && k1.errors == 0, "2 pairing: no erase (%lu) and no flash error (%lu) during the pairing",
	      UL(k1.erases), UL(k1.errors));
	/* visibility: a key is stored, so the unit stops being discoverable */
	i = (uint32_t)cmd_find(0x0c1a, m);
	CHECK((int)i >= 0 && host_hcictl_cmdlog[i].p[0] == 2,
	      "2 pairing: once a key is stored Write_Scan_Enable drops to 2 (page scan only): %d",
	      (int)i >= 0 ? host_hcictl_cmdlog[i].p[0] : -1);
	st = bt_status_line();
	printf("STATUSLINE %s\n", st);
	CHECK(st_field(st, "keys", 10) == 1 && strstr(st, "keys=1/0") != 0 && strstr(st, "disc=0") != 0,
	      "2 pairing: BT STATUS reports keys=1/0 and disc=0");
	bt_port_get_stats(&ps);
	bt_get_stats(&hs);
	num("heap_bb_peak_link", hs.heap_peak);
	num("heap_bt_peak_link", ps.heap_peak);
	bt_port_key_counts(&c, &l);
	CHECK(c == 1 && l == 0, "2 pairing: key counts %lu/%lu", UL(c), UL(l));
	/* the second phone is refused while a classic link is up */
	cp_disconnect(0x13);
	run_until(cond_cp_down, 500);
	CHECK(bt_host_links() == 0, "2 pairing: the link goes down on the phone's disconnect");
	/* the controller refused the scan change (3 -> 2) while the link was
	 * up (0x0D, measured 2026-11-13); after the link the unit must be
	 * connectable again (page scan on) */
	run_ms(600);
	CHECK(host_hcictl_scan_enable == 2,
	      "2 pairing: after the link the controller has page scan only (accepted scan enable %u)",
	      host_hcictl_scan_enable);
	if (verbose)
		log_dump(0);
}

static void t_classic_restart(void *arg)
{
	uint32_t m, ms, c, l;
	uint8_t pk[16];
	int k;
	const struct bt_link *lk;
	const char *st;

	(void)arg;
	unit_boot(1000, 1);			/* a new boot, the flash as the last one left it */
	c = radio_on(&ms);
	CHECK(c, "3 restart: BTstack works again after the power cycle (%u ms)", ms);
	bt_port_key_counts(&c, &l);
	CHECK(c == 1 && l == 0, "3 restart: the key survived: %lu/%lu", UL(c), UL(l));
	run_ms(1500);
	k = cmd_find(0x0c1a, 0);
	CHECK(k >= 0 && host_hcictl_cmdlog[k].p[0] == 2,
	      "3 restart: with a key stored the unit starts connectable only (scan enable 2): %d",
	      k >= 0 ? host_hcictl_cmdlog[k].p[0] : -1);
	m = mark_cmds();
	cp_connect();
	run_until(cond_cp_up, 500);
	cp_authenticate();
	run_until(cond_cp_authed, 1500);
	run_ms(200);
	memcpy(pk, PHONE_KEY, 16);
	CHECK(cp.key_reply == 1 && !memcmp(cp.key_reply_key, pk, 16),
	      "3 restart: Link_Key_Request answered with the stored key (%u reply, key %s)", cp.key_reply,
	      !memcmp(cp.key_reply_key, pk, 16) ? "equal" : "DIFFERENT");
	CHECK(cmd_count(0x040c, m) == 0 && cmd_count(0x042b, m) == 0,
	      "3 restart: no negative reply, no pairing dialog (no IO capability exchange)");
	lk = link_of(0);
	CHECK(lk && lk->enc == 1 && gap_security_level(lk->handle) >= LEVEL_2,
	      "3 restart: authenticated and encrypted again (level %d)",
	      lk ? (int)gap_security_level(lk->handle) : -1);
	/* a peer BTstack does not know: a negative reply, and no key invented */
	cp_disconnect(0x13);
	run_until(cond_cp_down, 500);
	run_ms(100);
	memcpy(cp.addr, PHONE2_ADDR, 6);
	cp.handle = 0x002B;
	cp.fail_status = 0x06;
	cp.key_reply = 0;
	m = mark_cmds();
	cp_connect();
	run_until(cond_cp_up, 500);
	cp_authenticate();
	run_ms(500);
	k = cmd_find(0x040c, m);
	CHECK(k >= 0 && !memcmp(host_hcictl_cmdlog[k].p, PHONE2_ADDR, 6),
	      "3 restart: Link_Key_Request_Negative_Reply for the unknown peer");
	CHECK(cmd_count(0x040b, m) == 0, "3 restart: no key reply for the unknown peer");
	bt_port_key_counts(&c, &l);
	CHECK(c == 1, "3 restart: still one key (%lu)", UL(c));
	st = bt_status_line();
	CHECK(strstr(st, "state=on") != 0, "3 restart: BT STATUS state=on");
	if (verbose)
		log_dump(0);
}


/* ---- test 4: ACL credits ------------------------------------------------------------------------------------------------------- */

/* send n L2CAP echo requests; each waits up to wait_ms for BTstack to have a credit; the number accepted */
static uint32_t send_echoes(uint32_t handle, uint32_t n, uint32_t wait_ms)
{
	uint8_t data[4] = { 'T', 'B', 'X', 0 };
	uint32_t i, w, ok = 0;

	for (i = 0; i < n; i++) {
		for (w = 0; w <= wait_ms; w++) {
			if (l2cap_send_echo_request((hci_con_handle_t)handle, data, sizeof(data)) == 0) {
				ok++;
				break;
			}
			tick_ms();
		}
		if (w > wait_ms)
			break;
	}
	return ok;
}

static void t_acl_credits(void *arg)
{
	struct bt_port_stats ps;
	uint32_t ms, n, k, sent0, nocp0;
	const struct bt_link *lk;
	uint8_t e[5];
	uint8_t d[8] = { 0 };
	int r;

	(void)arg;
	unit_boot(1000, 1);
	if (!radio_on(&ms)) {
		CHECK(0, "4 ACL credits: the radio did not start");
		return;
	}
	cp_connect();
	run_until(cond_cp_up, 500);
	lk = link_of(0);
	if (!lk) {
		CHECK(0, "4 ACL credits: no classic link");
		return;
	}
	run_ms(100);

	/* with Number_Of_Completed_Packets from the controller: 20 packets go */
	host_hcictl_nocp = 1;
	sent0 = host_hcictl_acl_sent;
	nocp0 = host_hcictl_nocp_sent;
	n = send_echoes(lk->handle, 20, 200);
	run_ms(100);
	bt_port_get_stats(&ps);
	CHECK(n == 20 && host_hcictl_acl_sent - sent0 == 20,
	      "4 ACL credits: with Number_Of_Completed_Packets 20 of 20 packets are sent (%u queued by BTstack, "
	      "%u accepted by the controller)", n, host_hcictl_acl_sent - sent0);
	CHECK(host_hcictl_nocp_sent - nocp0 == 20 && ps.nocp == host_hcictl_nocp_sent,
	      "4 ACL credits: the controller reported %u completed packets, the port counted %lu",
	      host_hcictl_nocp_sent - nocp0, UL(ps.nocp));
	CHECK(host_hcictl_acl_refused == 0 && ps.aclrefused == 0 && host_hcictl_acl_inuse == 0,
	      "4 ACL credits: no refused packet (%u), all buffers free again (%u in use)",
	      host_hcictl_acl_refused, host_hcictl_acl_inuse);
	CHECK(acl_echo_req == 20 && ps.acltx == 20, "4 ACL credits: the peer received 20 echo requests (%u), acltx=%lu",
	      acl_echo_req, UL(ps.acltx));

	/* without them: BTstack stops after CTRL_CL_ACL_N (the credits from Read_Buffer_Size: our controller's 3) */
	host_hcictl_nocp = 0;
	sent0 = host_hcictl_acl_sent;
	n = send_echoes(lk->handle, 20, 150);
	run_ms(300);
	bt_port_get_stats(&ps);
	CHECK(n == CTRL_CL_ACL_N && host_hcictl_acl_sent - sent0 == CTRL_CL_ACL_N,
	      "4 ACL credits: without Number_Of_Completed_Packets the sender stalls after %u packets "
	      "(%u accepted by BTstack, %u by the controller)", CTRL_CL_ACL_N, n, host_hcictl_acl_sent - sent0);
	CHECK(host_hcictl_acl_refused == 0 && host_hcictl_acl_inuse == CTRL_CL_ACL_N,
	      "4 ACL credits: BTstack holds back by itself, the controller refused none (%u), %u buffers in use (%u)",
	      host_hcictl_acl_refused, CTRL_CL_ACL_N, host_hcictl_acl_inuse);
	CHECK(l2cap_send_echo_request(lk->handle, d, 4) != 0, "4 ACL credits: the next send is refused: the stall");
	/* the credits come back: it goes on */
	e[0] = 1;
	e[1] = (uint8_t)lk->handle;
	e[2] = (uint8_t)(lk->handle >> 8);
	e[3] = CTRL_CL_ACL_N;
	e[4] = 0;
	host_hcictl_acl_inuse = 0;
	ev(0x13, e, 5);
	run_ms(20);
	sent0 = host_hcictl_acl_sent;
	host_hcictl_nocp = 1;
	n = send_echoes(lk->handle, 4, 100);
	CHECK(n == 4, "4 ACL credits: after %u completed packets arrive the sender goes on (%u of 4)", CTRL_CL_ACL_N, n);
	run_ms(100);

	/* the controller's own limits (7 when the classic link's buffers are in use, 0x0C for a handle without a link) */
	host_hcictl_nocp = 0;
	host_hcictl_acl_inuse = 0;
	{
		uint8_t pkt[8] = { (uint8_t)lk->handle, (uint8_t)(lk->handle >> 8), 4, 0, 0, 0, 0, 0 };
		uint8_t bad[8] = { 0x77, 0x07, 4, 0, 0, 0, 0, 0 };

		for (k = r = 0; k < CTRL_CL_ACL_N; k++)
			r |= ctrl_hci_acl(pkt, 8);
		CHECK(r == 0 && ctrl_hci_acl(pkt, 8) == 7, "4 ACL credits: fake controller: %u buffers accepted, the next gives 7",
		      CTRL_CL_ACL_N);
		CHECK(ctrl_hci_acl(bad, 8) == 0x0C, "4 ACL credits: fake controller: unknown handle gives 0x0C");
	}
	if (verbose)
		log_dump(0);
}

/* ---- test 5: bank migration without an erase while a link is up ------------------------------------------------------------- */

static void link_key_notification(const uint8_t key[16])
{
	uint8_t e[23];

	memcpy(e, cp.addr, 6);
	memcpy(e + 6, key, 16);
	e[22] = 0;		/* a combination key: BTstack stores it without an IO capability exchange */
	ev(0x18, e, sizeof(e));
}

static void t_bank_migration(void *arg)
{
	struct bt_key_stats k0, k1;
	uint32_t round, i, flips, er0, key_ok;
	uint8_t key[16], got[16], addr_be[6];
	link_key_type_t type;
	uint32_t ms;

	(void)arg;
	unit_boot(1000, 1);
	reverse_n(addr_be, PHONE_ADDR, 6);
	for (round = 0; round < 3; round++) {
		if (!radio_on(&ms)) {
			CHECK(0, "5 bank migration: the radio did not start (round %u)", round);
			return;
		}
		cp_reset();
		cp_connect();
		run_until(cond_cp_up, 500);
		k0 = keystats();
		er0 = s1_erases;
		flips = 0;
		for (i = 0; i < 600 && flips < 1; i++) {
			memset(key, (int)(0x20 + i), sizeof(key));
			key[0] = (uint8_t)(round + 1);
			key[1] = (uint8_t)(i >> 8);
			link_key_notification(key);
			run_ms(4);
			k1 = keystats();
			if (k1.bank != k0.bank && k1.bank >= 0) {
				flips++;
				k0 = k1;
			}
		}
		k1 = keystats();
		CHECK(flips == 1, "5 bank migration: round %u: the key region migrated to the other bank after %u key "
		      "writes (bank %ld)", round, i, (long)k1.bank);
		num(round ? "migration_writes_later" : "migration_writes_first", i);
		CHECK(s1_erases == er0 && s1_erases_link == 0 && k1.erasel == 0,
		      "5 bank migration: round %u: no erase while the link was up (flash erases %u, with a link %u, "
		      "port erasel %lu)", round, s1_erases - er0, s1_erases_link, UL(k1.erasel));
		CHECK(k1.errors == 0, "5 bank migration: round %u: no flash error (%lu)", round, UL(k1.errors));
		key_ok = gap_get_link_key_for_bd_addr(addr_be, got, &type) && !memcmp(got, key, 16);
		CHECK(key_ok, "5 bank migration: round %u: the newest key survived the migration", round);
		/* the link drops, the radio stops: now the old bank is erased ahead */
		er0 = s1_erases;
		cp_disconnect(0x13);
		run_until(cond_cp_down, 500);
		radio_off();
		k1 = keystats();
		CHECK(s1_erases - er0 == 2 && k1.ahead == round + 1 && k1.erasel == 0,
		      "5 bank migration: round %u: bt off erased the old bank ahead (%u sector erases, ahead %lu, "
		      "with a link %lu)", round, s1_erases - er0, UL(k1.ahead), UL(k1.erasel));
		run_ms(50);
	}
	/* control: without the erase ahead the migration has to erase, with the link up, and says so */
	radio_on(&ms);
	cp_reset();
	cp_connect();
	run_until(cond_cp_up, 500);
	k0 = keystats();
	sh->chip[KEYS_START + (k0.bank ? 0 : 0x2000) + 0x40] = 0x00;	/* the other bank is not blank */
	er0 = s1_erases;
	for (i = 0; i < 600 && keystats().bank == k0.bank; i++) {
		memset(key, (int)(0x20 + i), sizeof(key));
		key[0] = 0x77;
		link_key_notification(key);
		run_ms(4);
	}
	k1 = keystats();
	CHECK(k1.bank != k0.bank && s1_erases - er0 == 2 && s1_erases_link == 2 && k1.erasel == 1,
	      "5 bank migration: control: the other bank not blank, the migration erases with the link up and counts it "
	      "(erases %u, with a link %u, erasel %lu)", s1_erases - er0, s1_erases_link, UL(k1.erasel));
	cp_disconnect(0x13);
	run_until(cond_cp_down, 500);
	radio_off();
	if (verbose)
		log_dump(0);
}

/* ---- test 6: bt off / bt on twenty times --------------------------------------------------------------------------------------- */

static void t_cycles(void *arg)
{
	struct heap_stats g0, g;
	struct bt_stats hs;
	struct bt_port_stats ps;
	uint32_t i, ms, bad_state = 0, bt_leak = 0, g_leak = 0, links_cycles = 0;
	uint32_t bb_peak_max = 0, bt_peak_max = 0, max_start = 0, upd0 = settings_updates;
	uint32_t g_used_after_first = 0, g_growth = 0, fails = 0;
	long t_off;

	(void)arg;
	unit_boot(1000, 1);
	heap_get_stats(&gheap, &g0);
	for (i = 0; i < 20; i++) {
		peers_reset();
		if (!radio_on(&ms)) {
			CHECK(0, "6 bt off/on: cycle %u: the radio did not start", i);
			fails++;
			break;
		}
		if (ms > max_start)
			max_start = ms;
		if (i & 1) {			/* a classic and an LE link up at bt off */
			cp_connect();
			run_until(cond_cp_up, 500);
			lp_connect();
			run_until(cond_two_links, 500);
			if (bt_port_links() == 2)
				links_cycles++;
		}
		run_ms(i & 1 ? 300 : 700);
		bt_get_stats(&hs);
		bt_port_get_stats(&ps);
		if (hs.heap_peak > bb_peak_max)
			bb_peak_max = hs.heap_peak;
		if (ps.heap_peak > bt_peak_max)
			bt_peak_max = ps.heap_peak;
		t_off = (long)radio_off();
		if (bt_host_state() != BT_ST_OFF || bt_radio_on() || bt_port_links())
			bad_state++;
		bt_get_stats(&hs);
		bt_port_get_stats(&ps);
		if (ps.heap_used)
			bt_leak++;
		heap_get_stats(&gheap, &g);
		if (g.used != g0.used || g.used_blocks != g0.used_blocks)
			g_leak++;
		if (i == 0)
			g_used_after_first = g.used;
		else if (g.used > g_used_after_first)
			g_growth++;
		(void)t_off;
		run_ms(20);
	}
	CHECK(!fails && !bad_state, "6 bt off/on: 20 cycles, every one reached working and ended with the radio off, no link (%u bad)",
	      bad_state);
	CHECK(links_cycles == 10, "6 bt off/on: 10 of the 20 cycles stopped with a classic and an LE link up (%u)", links_cycles);
	CHECK(bt_leak == 0, "6 bt off/on: BTstack's private heap was empty at every stop (cycles with bytes left: %u)", bt_leak);
	CHECK(g_leak == 0 && g_growth == 0, "6 bt off/on: the global heap is back to its start after every cycle "
	      "(%u cycles differ, %u grew); %u bytes in %u blocks", g_leak, g_growth, g0.used, g0.used_blocks);
	heap_get_stats(&gheap, &g);
	CHECK(g.used == g0.used && g.free == g0.free && gheap.bad_frees == 0,
	      "6 bt off/on: global heap used %u (start %u), free %u (start %u), bad frees %u", g.used, g0.used,
	      g.free, g0.free, gheap.bad_frees);
	CHECK(settings_updates - upd0 == 40, "6 bt off/on: the bt setting was saved 40 times (on and off): %u",
	      settings_updates - upd0);
	num("cycles_heap_bb_peak_max", bb_peak_max);
	num("cycles_heap_bt_peak_max", bt_peak_max);
	num("cycles_start_ms_max", max_start);
	if (verbose)
		log_dump(0);
}

/* ---- test 7: shutdown with links ------------------------------------------------------------------------------------------------ */

static void t_shutdown(void *arg)
{
	struct heap_stats g0, g;
	struct bt_stats hs;
	struct bt_port_stats ps;
	uint32_t ms, m, t0, d1, d2;
	int a, b;
	const char *st;

	(void)arg;
	unit_boot(1000, 1);
	heap_get_stats(&gheap, &g0);
	if (!radio_on(&ms)) {
		CHECK(0, "7 shutdown: the radio did not start");
		return;
	}
	cp_connect();
	run_until(cond_cp_up, 500);
	lp_connect();
	run_until(cond_two_links, 500);
	run_ms(100);
	CHECK(bt_port_links() == 2, "7 shutdown: a classic and an LE link are up (%lu)", UL(bt_port_links()));
	st = bt_status_line();
	CHECK(strstr(st, "links=2") != 0, "7 shutdown: BT STATUS links=2");
	m = mark_cmds();
	t0 = uptime_ms();
	bt_cmd("OFF");
	ms = uptime_ms() - t0;
	a = cmd_find(0x0406, m);
	b = a >= 0 ? cmd_find(0x0406, (uint32_t)a + 1) : -1;
	CHECK(a >= 0 && b >= 0, "7 shutdown: a Disconnect for each link was sent (%d, %d)", a, b);
	CHECK(a >= 0 && host_hcictl_cmdlog[a].p[2] == 0x13 && b >= 0 && host_hcictl_cmdlog[b].p[2] == 0x13,
	      "7 shutdown: both with the reason 0x13 (remote user terminated)");
	CHECK(cp.disc_cmds == 1 && lp.disc_cmds == 1, "7 shutdown: the Disconnect commands reached the right peers (%u, %u)",
	      cp.disc_cmds, lp.disc_cmds);
	CHECK(ms <= 500, "7 shutdown: stopped within %u ms of fake time (limit 500)", ms);
	num("shutdown_ms_two_links", ms);
	CHECK(bt_host_state() == BT_ST_OFF && !bt_radio_on() && bt_port_links() == 0,
	      "7 shutdown: radio off, no link left");
	CHECK(log_find("link(s) disconnected", 0) >= 0 && log_find("without Disconnection Complete", 0) < 0,
	      "7 shutdown: both Disconnection Complete events arrived");

	/* the same with a controller that never reports the disconnection: the stop is bounded */
	unit_boot(1000, 1);
	radio_on(&d1);
	cp_connect();
	run_until(cond_cp_up, 500);
	run_ms(100);
	host_hcictl_hold[0] = 0x0406;
	t0 = uptime_ms();
	bt_cmd("OFF");
	d2 = uptime_ms() - t0;
	CHECK(d2 <= 520, "7 shutdown: no Disconnection Complete: still stopped within %u ms (limit 500 plus one pass)", d2);
	CHECK(bt_host_state() == BT_ST_OFF && !bt_radio_on(), "7 shutdown: radio off after the timeout");
	CHECK(log_find("without Disconnection Complete", 0) >= 0, "7 shutdown: the log says so");
	bt_get_stats(&hs);
	bt_port_get_stats(&ps);
	heap_get_stats(&gheap, &g);
	CHECK(hs.heap_used == 0 && ps.heap_used == 0 && g.used == g0.used && g.used_blocks == g0.used_blocks,
	      "7 shutdown: with a link left open nothing leaks (BB heap %lu, BTstack heap %lu, global heap %u bytes more than before)",
	      UL(hs.heap_used), UL(ps.heap_used), g.used - g0.used);
	num("shutdown_ms_no_answer", d2);
	host_hcictl_hold[0] = 0;
	if (verbose)
		log_dump(0);
}

/* ---- test 8: LE ------------------------------------------------------------------------------------------------------------------- */

static int cond_att(void) { return lp.att_got >= 1; }
static int cond_pairing_done(void) { return lp.got_ltk && lp.got_master_id && log_find("LE pairing:", 0) >= 0; }
static int cond_ltk_reply(void) { return lp.ltk_reply >= 1 || lp.ltk_neg >= 1; }

static void t_le_pair(void *arg)
{
	struct bt_key_stats k0, k1;
	uint32_t ms, c, l;
	const struct bt_link *lk;
	uint8_t stk_hci[16];
	char line[200], hx[64];
	long at;
	const char *st;

	(void)arg;
	unit_boot(1000, 1);
	if (!radio_on(&ms)) {
		CHECK(0, "8 LE: the radio did not start");
		return;
	}
	run_ms(1000);
	CHECK(host_hcictl_adv_on, "8 LE: connectable advertising is on before the central comes");
	k0 = keystats();
	lp_connect();
	run_until(cond_lp_up, 500);
	lk = link_of(1);
	CHECK(lk && lk->handle == lp.handle && lk->le && !lk->central && !memcmp(lk->peer, lp.addr, 6),
	      "8 LE: the port follows an LE link, we are the peripheral");
	run_ms(100);
	/* ATT: read the device name */
	lp_att_read_by_type_name();
	run_until(cond_att, 500);
	CHECK(lp.att_got >= 1 && lp.att[0] == 0x09 && lp.att[1] == (int)(2 + strlen(unit_name())) && lp.att[2] == 3 &&
	      lp.att[3] == 0 && !memcmp(lp.att + 4, unit_name(), strlen(unit_name())),
	      "8 LE: Read By Type of the device name (0x2A00): handle 3, value %s (dynamic)", unit_name());
	lp.att_got = 0;
	lp_att_read(3);
	run_until(cond_att, 500);
	CHECK(lp.att_got >= 1 && lp.att[0] == 0x0B && lp.att_len == 1 + strlen(unit_name()) &&
	      !memcmp(lp.att + 1, unit_name(), strlen(unit_name())),
	      "8 LE: Read Request of handle 3 returns %s", unit_name());
	/* Security Manager, Just Works (the unit is responder at its public address, decision A) */
	smp_rat = 0;
	pair_mode();
	lp_pair();
	run_until(cond_ltk_reply, 1500);
	CHECK(lp.smp_pdus[2] == 1 && lp.smp_pdus[3] == 1 && lp.smp_pdus[4] == 1,
	      "8 LE: BTstack sent Pairing Response, Confirm and Random (%u %u %u)", lp.smp_pdus[2], lp.smp_pdus[3],
	      lp.smp_pdus[4]);
	CHECK(lp.confirm_ok, "8 LE: BTstack's confirm value is the one the central computes (c1 with the TK 0)");
	CHECK(lp.pres[1] == 3 && lp.pres[2] == 0 && lp.pres[4] == 16,
	      "8 LE: Pairing Response: NoInputNoOutput (%u), no OOB (%u), key size %u", lp.pres[1], lp.pres[2], lp.pres[4]);
	CHECK(lp.ltk_reply == 1 && lp.ltk_neg == 0, "8 LE: LE_Long_Term_Key_Request answered with the key (%u reply, %u negative)",
	      lp.ltk_reply, lp.ltk_neg);
	reverse_n(stk_hci, lp.stk, 16);
	CHECK(!memcmp(stk_hci, lp.ltk_reply_key, 16),
	      "8 LE: the key BTstack gave the controller is the STK s1(TK, Srand, Mrand)");
	run_until(cond_pairing_done, 1500);
	run_ms(300);
	CHECK(lp.got_ltk && lp.got_master_id,
	      "8 LE: BTstack distributed its LTK and EDIV/Rand (%u %u); IRK %u, identity address %u, signing %u",
	      lp.got_ltk, lp.got_master_id, lp.got_irk, lp.got_addr, lp.got_sign);
	CHECK(!lp.pairing_failed, "8 LE: no Pairing Failed (reason %u)", lp.fail_reason);
	at = log_find("LE pairing:", 0);
	if (at >= 0)
		log_line(at, line, sizeof(line));
	else
		line[0] = 0;
	CHECK(at >= 0 && strstr(line, "status 00") != 0 && strstr(line, "keys 0/1") != 0,
	      "8 LE: pairing complete, status 00 and one bond stored: %s", line);
	CHECK(log_find("LE Just Works request, accepted", 0) >= 0, "8 LE: the Just Works request was accepted automatically");
	bt_port_key_counts(&c, &l);
	CHECK(c == 0 && l == 1, "8 LE: key counts %lu/%lu", UL(c), UL(l));
	k1 = keystats();
	num("keyregion_bytes_per_le_pairing", k1.used - k0.used);
	num("keyregion_writes_per_le_pairing", (unsigned long)(k1.writes - k0.writes));
	CHECK(k1.erases == 0 && k1.errors == 0, "8 LE: no erase, no flash error");
	{
		uint8_t pa[6];

		reverse_n(pa, lp.addr, 6);
		CHECK(find_bytes(sh->chip + KEYS_START, KEYS_SIZE, lp.addr, 6) ||
		      find_bytes(sh->chip + KEYS_START, KEYS_SIZE, pa, 6),
		      "8 LE: the bond (peer address) is in the key region");
	}
	st = bt_status_line();
	CHECK(strstr(st, "keys=0/1") != 0 && strstr(st, "links=1") != 0, "8 LE: BT STATUS keys=0/1 links=1");
	(void)hx;
	/* keep the bond for the next boot */
	memcpy(sh->blob, lp.ltk, 16);
	memcpy(sh->blob + 16, lp.rand, 8);
	sh->blob[24] = (uint8_t)lp.ediv;
	sh->blob[25] = (uint8_t)(lp.ediv >> 8);
	sh->blob[26] = 1;
	/* the central goes away: advertising starts again */
	lp_disconnect(0x13);
	run_ms(500);
	CHECK(host_hcictl_adv_on && bt_host_links() == 0, "8 LE: after the disconnect BTstack advertises again");
	CHECK(cmd_count(0x2016, 0) == 0, "8 LE: LE_Read_Remote_Features (accepted and never answered by the controller) is never sent");
	if (verbose)
		log_dump(0);
}

static void t_le_reconnect(void *arg)
{
	uint32_t ms, c, l, m;
	uint8_t ltk_hci[16];

	(void)arg;
	unit_boot(1000, 1);
	if (!radio_on(&ms)) {
		CHECK(0, "8 LE: the radio did not start after the power cycle");
		return;
	}
	bt_port_key_counts(&c, &l);
	CHECK(c == 0 && l == 1, "8 LE: after the power cycle the bond is there: %lu/%lu", UL(c), UL(l));
	run_ms(1000);
	m = mark_cmds();
	memcpy(lp.ltk, sh->blob, 16);
	memcpy(lp.rand, sh->blob + 16, 8);
	lp.ediv = (uint16_t)(sh->blob[24] | sh->blob[25] << 8);
	lp_connect();
	run_until(cond_lp_up, 500);
	run_ms(100);
	lp_start_encryption_stored();
	run_until(cond_ltk_reply, 1500);
	run_ms(200);
	memcpy(ltk_hci, lp.ltk, 16);	/* as on the air: least significant byte first, the HCI order */
	CHECK(lp.ltk_reply == 1 && lp.ltk_neg == 0,
	      "8 LE: reconnect: the Long Term Key Request is answered with a key, not refused (%u, %u)", lp.ltk_reply,
	      lp.ltk_neg);
	CHECK(!memcmp(lp.ltk_reply_key, ltk_hci, 16), "8 LE: reconnect: the key is the LTK distributed at pairing");
	CHECK(lp.enc == 1 && cmd_count(0x201a, m) == 1, "8 LE: reconnect: the link is encrypted again");
	CHECK(lp.smp_pdus[2] == 0 && lp.smp_pdus[3] == 0, "8 LE: reconnect: no pairing took place");
	CHECK(cmd_count(0x2016, 0) == 0, "8 LE: LE_Read_Remote_Features (accepted and never answered by the controller) is never sent");
	{
		/* LE Connection Update Complete is 12 bytes; bt_host.c read LE meta events
		 * only from 13 bytes on until 2026-11-16 and so never logged an update */
		uint8_t u[9] = { 0, (uint8_t)lp.handle, (uint8_t)(lp.handle >> 8), 0x28, 0, 0, 0, 0x48, 0 };

		ev_le(0x03, u, sizeof(u));
		run_ms(50);
		CHECK(log_find("bt: le: connection update: status 00, interval 40, latency 0, timeout 72", 0) >= 0,
		      "8 LE: LE Connection Update Complete (12 bytes) is logged with the new interval");
	}
	/* a central BTstack does not know gets no key */
	lp_disconnect(0x13);
	run_ms(300);
	lp_reset();
	lp.addr[0] ^= 0x55;
	lp_connect();
	run_until(cond_lp_up, 500);
	run_ms(100);
	lp_start_encryption_stored();
	run_until(cond_ltk_reply, 1500);
	CHECK(lp.ltk_neg == 1 && lp.ltk_reply == 0, "8 LE: a central with another address and the same EDIV/Rand gets a negative reply (%u/%u)",
	      lp.ltk_neg, lp.ltk_reply);
	if (verbose)
		log_dump(0);
}

/* ---- test 9: addresses ------------------------------------------------------------------------------------------------------------ */

/* an independent check of what the generator must never give (plan 3.4, F17) */
static int bd_bad(const uint8_t a[6])
{
	uint32_t lap = (uint32_t)a[0] | (uint32_t)a[1] << 8 | (uint32_t)a[2] << 16, i;
	int zero = 1, ones = 1;

	for (i = 0; i < 6; i++) {
		zero &= a[i] == 0;
		ones &= a[i] == 0xFF;
	}
	return (lap >= 0x9E8B00U && lap <= 0x9E8B3FU) || (a[5] == 0x11 && a[4] == 0x75 && a[3] == 0x58) || zero || ones;
}

static int le_bad(const uint8_t a[6])
{
	uint32_t i;
	int zero = (a[5] & 0x3F) == 0, ones = (a[5] & 0x3F) == 0x3F;

	for (i = 0; i < 5; i++) {
		zero &= a[i] == 0;
		ones &= a[i] == 0xFF;
	}
	return (a[5] & 0xC0) != 0xC0 || zero || ones;
}

#define GOLDEN64 0x9E3779B97F4A7C15ULL

static void t_draws(void)
{
	uint8_t bd[6], le[6];
	uint64_t s, st;
	uint32_t i, bad_bd = 0, bad_le = 0, bad_pred = 0, lap_hits = 0, prefix_hits = 0;
	uint64_t seed_lap = 0, seed_prefix = 0, probe;
	int have_lap = 0, have_prefix = 0;

	/* 100,000 draws from one running state */
	st = bt_mix64(0x1234567ULL);
	for (i = 0; i < 100000; i++) {
		bt_addr_draw(&st, bd, le);
		bad_bd += bd_bad(bd);
		bad_le += le_bad(le);
		bad_pred += !bt_bd_addr_ok(bd) || !bt_le_addr_ok(le);
	}
	CHECK(bad_bd == 0 && bad_le == 0 && bad_pred == 0,
	      "9 addresses: 100,000 draws: no LAP in 0x9E8B00..0x9E8B3F, no 11:75:58 prefix, no all 0 or all 1 address "
	      "(%u), every LE address has its top two bits set (%u bad), the generator's own check agrees (%u)",
	      bad_bd, bad_le, bad_pred);
	/* 100,000 draws from consecutive seeds */
	bad_bd = bad_le = 0;
	for (s = 0; s < 100000; s++) {
		st = s;
		bt_addr_draw(&st, bd, le);
		bad_bd += bd_bad(bd);
		bad_le += le_bad(le);
	}
	CHECK(bad_bd == 0 && bad_le == 0, "9 addresses: 100,000 draws from consecutive seeds: none bad (%u, %u)", bad_bd, bad_le);

	/* the retry itself: find states whose first draw is a reserved address, and see them rejected */
	for (probe = 1; probe < 400000000ULL && !(have_lap && have_prefix); probe++) {
		uint64_t x = bt_mix64(probe + GOLDEN64);
		uint32_t lap = (uint32_t)(x & 0xFFFFFFU);

		if (!have_lap && lap >= 0x9E8B00U && lap <= 0x9E8B3FU) {
			seed_lap = probe;
			have_lap = 1;
		}
		if (!have_prefix && ((x >> 24) & 0xFFFFFFU) == 0x117558U >> 0 && 0) {
			seed_prefix = probe;
			have_prefix = 1;
		}
		if (!have_prefix && (uint32_t)((x >> 24) & 0xFFU) == 0x58U && (uint32_t)((x >> 32) & 0xFFFFU) == 0x1175U) {
			seed_prefix = probe;
			have_prefix = 1;
		}
	}
	if (have_lap) {
		st = seed_lap;
		bt_addr_draw(&st, bd, le);
		lap_hits = bd_bad(bd) == 0 && !bt_bd_addr_ok((uint8_t[6]){ (uint8_t)(0x9E8B10U), 0x8B, 0x9E, 0, 0, 0 }) &&
			   st != seed_lap + GOLDEN64;
	}
	if (have_prefix) {
		st = seed_prefix;
		bt_addr_draw(&st, bd, le);
		prefix_hits = bd_bad(bd) == 0 && st != seed_prefix + GOLDEN64;
	}
	CHECK(have_lap && lap_hits, "9 addresses: a state whose first draw has a LAP in 0x9E8B00..0x9E8B3F (found: %s) is "
	      "redrawn and gives a good address", have_lap ? "yes" : "no");
	CHECK(have_prefix && prefix_hits, "9 addresses: a state whose first draw has the stock prefix 11:75:58 (found: %s) is "
	      "redrawn and gives a good address", have_prefix ? "yes" : "no");
}

/* a fresh unit from a blank flash: its addresses after the first bt on */
static void t_gen_a(void *arg)		/* arg: struct { rtc, seed } */
{
	const uint32_t *u = arg;
	uint32_t ms;
	const char *st;
	char a[32], b[32];

	unit_boot(u[0], u[1]);
	radio_on(&ms);
	CHECK(bt_port_get_addrs(sh->bd, sh->le), "9 addresses: the first start on a blank key region stored addresses");
	st = bt_status_line();
	addr_text_(a, sh->bd);
	addr_text_(b, sh->le);
	CHECK(strstr(st, a) != 0 && strstr(st, b) != 0, "9 addresses: BT STATUS shows %s and %s", a, b);
	CHECK(log_find("new addresses", 0) >= 0, "9 addresses: the log says new addresses were stored");
	sh->n_a = !bd_bad(sh->bd) && !le_bad(sh->le);
	CHECK(sh->n_a, "9 addresses: the generated addresses pass the checks");
	num("addr_bd_first", (unsigned long)(sh->bd[0] | sh->bd[1] << 8 | sh->bd[2] << 16));
	st = bt_status_line();
	bt_cmd("NEWADDR");
	CHECK(log_find("@@ERR bt on", 0) >= 0, "9 addresses: BT NEWADDR with the radio on is refused");
	radio_off();
}

static uint8_t seen_bd[6], seen_le[6];

static void t_gen_same(void *arg)	/* restart: the same addresses although the unit's RTC and noise differ */
{
	uint32_t ms;
	uint8_t bd[6], le[6];
	const char *st;
	char a[32];

	(void)arg;
	unit_boot(7777, 99);
	radio_on(&ms);
	bt_port_get_addrs(bd, le);
	CHECK(!memcmp(bd, sh->bd, 6) && !memcmp(le, sh->le, 6), "9 addresses: the same after a restart");
	CHECK(log_find("new addresses", 0) < 0, "9 addresses: nothing was generated at the restart");
	bt_cmd("FORGET");
	bt_port_get_addrs(bd, le);
	CHECK(!memcmp(bd, sh->bd, 6) && !memcmp(le, sh->le, 6), "9 addresses: the same after BT FORGET (radio on)");
	st = bt_status_line();
	addr_text_(a, sh->bd);
	CHECK(strstr(st, a) != 0, "9 addresses: BT STATUS still shows the address after BT FORGET");
	radio_off();
	bt_cmd("FORGET");
	bt_port_get_addrs(bd, le);
	CHECK(!memcmp(bd, sh->bd, 6) && !memcmp(le, sh->le, 6), "9 addresses: the same after BT FORGET (radio off)");
}

static void t_gen_forget_restart(void *arg)
{
	uint32_t ms;
	uint8_t bd[6], le[6];

	(void)arg;
	unit_boot(1000, 1);
	radio_on(&ms);
	bt_port_get_addrs(bd, le);
	CHECK(!memcmp(bd, sh->bd, 6) && !memcmp(le, sh->le, 6), "9 addresses: the same after restart that followed BT FORGET");
	run_ms(500);
	/* pair a phone, then BT NEWADDR with the radio off deletes its key */
	cp_connect();
	run_until(cond_cp_up, 500);
	pair_mode();
	cp_authenticate();
	run_until(cond_ssp_done, 1500);
	run_ms(200);
	cp_disconnect(0x13);
	run_until(cond_cp_down, 500);
	radio_off();
	{
		long at = (long)log_len;
		char line[200];

		bt_cmd("NEWADDR");
		at = log_find("@@BT newaddr", (uint32_t)at);
		if (at >= 0)
			log_line(at, line, sizeof(line));
		else
			line[0] = 0;
		CHECK(at >= 0 && strstr(line, "keys=1/0") != 0, "9 addresses: BT NEWADDR: %s", line);
	}
	bt_port_get_addrs(seen_bd, seen_le);
	CHECK(memcmp(seen_bd, sh->bd, 6) != 0 && memcmp(seen_le, sh->le, 6) != 0,
	      "9 addresses: new after BT NEWADDR (both the BD_ADDR and the LE address)");
	CHECK(!bd_bad(seen_bd) && !le_bad(seen_le), "9 addresses: the new addresses pass the checks");
	{
		uint32_t c, l;

		bt_port_key_counts(&c, &l);
		CHECK(c == 0 && l == 0, "9 addresses: the keys of the old addresses are gone (%lu/%lu)", UL(c), UL(l));
	}
	memcpy(sh->bd, seen_bd, 6);
	memcpy(sh->le, seen_le, 6);
}

static void t_gen_after_newaddr(void *arg)
{
	uint32_t ms;
	uint8_t bd[6], le[6];

	(void)arg;
	unit_boot(1000, 1);
	radio_on(&ms);
	bt_port_get_addrs(bd, le);
	CHECK(!memcmp(bd, sh->bd, 6) && !memcmp(le, sh->le, 6), "9 addresses: the new addresses are kept after a restart");
	gap_local_bd_addr(bd);
	{
		uint8_t want[6];

		reverse_n(want, sh->bd, 6);
		CHECK(!memcmp(bd, want, 6), "9 addresses: and BTstack's controller reports the new BD_ADDR");
	}
}

static void t_gen_unit(void *arg)	/* a second unit: other RTC and ADC noise, blank flash */
{
	const uint32_t *u = arg;
	uint32_t ms;
	uint8_t bd[6], le[6];

	unit_boot(u[0], u[1]);
	radio_on(&ms);
	bt_port_get_addrs(bd, le);
	memcpy(seen_bd, bd, 6);
	memcpy(seen_le, le, 6);
	memcpy(sh->blob, bd, 6);
	memcpy(sh->blob + 6, le, 6);
}

static void gen_unit_cmp(const char *what, uint32_t rtc, uint32_t seed, const uint8_t bd0[6], const uint8_t le0[6],
			 int expect_different)
{
	uint32_t u[2] = { rtc, seed };
	char a[32], b[32];

	flash_blank();
	run_boot(what, t_gen_unit, u);
	addr_text_(a, sh->blob);
	addr_text_(b, sh->blob + 6);
	if (expect_different) {
		CHECK(memcmp(sh->blob, bd0, 6) != 0 && memcmp(sh->blob + 6, le0, 6) != 0,
		      "9 addresses: %s: other addresses %s / %s", what, a, b);
	} else {
		CHECK(!memcmp(sh->blob, bd0, 6) && !memcmp(sh->blob + 6, le0, 6),
		      "9 addresses: %s: the same inputs give the same addresses (the generator is deterministic)", what);
	}
}

static void t_addresses(void)
{
	uint32_t ua[2] = { 1000, 1 };
	uint8_t bd0[6], le0[6];

	t_draws();
	flash_blank();
	run_boot("9 first start", t_gen_a, ua);
	memcpy(bd0, sh->bd, 6);
	memcpy(le0, sh->le, 6);
	run_boot("9 restart, BT FORGET", t_gen_same, 0);
	run_boot("9 pair, BT NEWADDR", t_gen_forget_restart, 0);
	run_boot("9 after NEWADDR", t_gen_after_newaddr, 0);
	/* two units: different RTC time and different ADC noise; then each alone */
	gen_unit_cmp("a second unit with other RTC time and ADC noise", 424242, 77, bd0, le0, 1);
	/* on our controller the addresses come from its random generator (seeded from the battery ADC here): the RTC
	 * is no input */
	gen_unit_cmp("a second unit with another RTC time only (no input on our controller)", 424242, 1, bd0, le0, 0);
	gen_unit_cmp("a second unit with other ADC noise only", 1000, 77, bd0, le0, 1);
	gen_unit_cmp("a unit with the same RTC time and ADC noise", 1000, 1, bd0, le0, 0);
}

/* ---- more of the device (plan 3.4, 3.10, 4): start failures, boot start, pairing mode, the second link ---------------------- */

static uint32_t audio_flag;		/* audio_busy() for the start refusal */

static int cond_off(void) { return bt_host_state() == BT_ST_OFF; }

static void t_start_failures(void *arg)
{
	struct heap_stats g0, g;
	void *hog;
	uint32_t ms, h1, h2;
	long at;

	(void)arg;
	unit_boot(1000, 1);
	heap_get_stats(&gheap, &g0);
	/* hogs sized by what is free (HOST_HEAP follows the firmware's heap): the first leaves BTstack's
	 * heap and 1,000 bytes, too little for the controller's blocks (ring 4,096, ACL queue 1,024,
	 * classic link 2,656 and more), the second leaves 1,000 bytes */
	h1 = (g0.largest - (BT_HOST_HEAP_BYTES + 8U) - 1000U) & ~7U;
	h2 = (g0.largest - 1000U) & ~7U;

	host_hcictl_fail_init = 1;
	bt_cmd("ON");
	run_ms(50);
	host_hcictl_fail_init = 0;
	CHECK(log_find("@@BT on rc=0 step=init", 0) >= 0 && bt_host_state() == BT_ST_OFF && !bt_radio_on(),
	      "10 start failures: the controller's bring up failing: @@BT on rc=0 step=init, radio and state off");
	heap_get_stats(&gheap, &g);
	CHECK(g.used == g0.used, "10 start failures: the failed bring up leaves no heap in use (%u, was %u)", g.used, g0.used);

	hog = mem_alloc(h1);		/* BTstack's heap fits, the controller's blocks (ring, ACL queue, classic link) do not */
	at = (long)log_len;
	bt_cmd("ON");
	CHECK(log_find("step=heap", (uint32_t)at) >= 0 && bt_host_state() == BT_ST_OFF,
	      "10 start failures: no room for the controller's ring and buffers: step=heap");
	heap_get_stats(&gheap, &g);
	CHECK(hog && g.used == g0.used + h1 + 8U,
	      "10 start failures: only the test's %u bytes stay in use (%u)", h1, g.used);
	mem_free(hog);
	hog = mem_alloc(h2);		/* not even BTstack's heap fits */
	at = (long)log_len;
	bt_cmd("ON");
	CHECK(log_find("step=heap", (uint32_t)at) >= 0 && bt_host_state() == BT_ST_OFF,
	      "10 start failures: no room for BTstack's heap: step=heap");
	mem_free(hog);
	heap_get_stats(&gheap, &g);
	CHECK(g.used == g0.used && g.used_blocks == g0.used_blocks, "10 start failures: the global heap is back to its start");

	audio_flag = 1;
	at = (long)log_len;
	bt_cmd("ON");
	CHECK(log_find("step=audio", (uint32_t)at) >= 0 && bt_host_state() == BT_ST_OFF,
	      "10 start failures: audio playing: bt on is refused, step=audio");
	audio_flag = 0;

	/* BTstack never gets its Reset answered: the start gives up after 3 s and cleans up */
	host_hcictl_hold[0] = 0x0C03;
	at = (long)log_len;
	bt_cmd("ON");
	{
		long took = run_until(cond_off, 6000);

		CHECK(took >= 2900 && took <= 3500,
		      "10 start failures: no answer to Reset: the start ends after %ld ms (limit 3000 plus a 250 ms tick)", took);
	}
	CHECK(log_find("step=host", (uint32_t)at) >= 0 && log_find("not working after", (uint32_t)at) >= 0,
	      "10 start failures: the reply says step=host and the log says why");
	CHECK(!bt_radio_on(), "10 start failures: the radio is off after the start timeout");
	heap_get_stats(&gheap, &g);
	CHECK(g.used == g0.used && g.used_blocks == g0.used_blocks,
	      "10 start failures: nothing left in the global heap after the timeout (%u bytes, %u blocks)", g.used, g.used_blocks);
	host_hcictl_hold[0] = 0;
	ms = (uint32_t)radio_on(&ms);
	CHECK(ms, "10 start failures: and bt on works afterwards");

	/* BT INIT and the raw commands are refused while the host runs */
	at = (long)log_len;
	bt_cmd("INIT");
	bt_cmd("CMD 030c00");
	CHECK(log_find("@@ERR bt host", (uint32_t)at) >= 0, "10 start failures: raw BT INIT / BT CMD are refused while the host runs");
	bt_cmd("ON");
	CHECK(log_find("@@ERR bt on", (uint32_t)at) >= 0, "10 start failures: BT ON while on: @@ERR bt on");
}

uint32_t audio_busy_flag(void) { return audio_flag; }

static void t_boot_start(void *arg)
{
	uint32_t i;
	int on;

	(void)arg;
	cur_settings.bt = 1;
	world_reset();
	unit_rtc_s = 1000;
	unit_adc_seed = 1;
	peers_reset();
	bt_host_boot();
	audio_flag = 1;			/* a sound is playing at boot: the radio waits (plan 3.4: the Reset pass blocks the loop) */
	run_ms(4800);
	CHECK(bt_host_state() == BT_ST_OFF && !bt_radio_on(), "11 boot: the radio starts only after the boot page (not yet at 4.8 s)");
	run_ms(1500);
	CHECK(bt_host_state() == BT_ST_OFF && !bt_radio_on(), "11 boot: and not while audio is playing (6.3 s, state %u)",
	      (unsigned)bt_host_state());
	audio_flag = 0;
	run_ms(1500);
	on = bt_host_state() == BT_ST_ON;
	CHECK(on, "11 boot: with the setting bt on the radio is working about 5 s after boot (state %u)", (unsigned)bt_host_state());
	/* pixel patterns (plan 3.10) */
	{
		uint32_t flash = 0, dark = 0;

		for (i = 0; i < 4000; i += 50) {
			if (bt_host_pixel(i))
				flash++;
			else
				dark++;
		}
		CHECK(flash == 5 && dark == 75, "11 boot: no link: a short flash every 4 s (%u of 80 samples lit)", flash);
	}
	/* a link: steady */
	cp_connect();
	run_until(cond_cp_up, 500);
	CHECK(bt_host_pixel(100) && bt_host_pixel(1900) && bt_host_pixel(3900), "11 boot: a link up: the pixel is steady");
	cp_disconnect(0x13);
	run_until(cond_cp_down, 500);
	/* the heartbeat line */
	{
		long at = (long)log_len;

		bt_host_heartbeat();
		CHECK(log_find("hb: bt on, links 0", (uint32_t)at) >= 0, "11 boot: heartbeat line: hb: bt on, links 0 ...");
	}
	bt_cmd("OFF");
	CHECK(bt_host_pixel(0) == 0 && cur_settings.bt == 0, "11 boot: bt off: pixel dark, setting bt now 0");

	cur_settings.bt = 0;
	world_reset();
	cur_settings.bt = 0;
	peers_reset();
	bt_host_boot();
	run_ms(8000);
	CHECK(bt_host_state() == BT_ST_OFF && !bt_radio_on(), "11 boot: with the setting bt off the radio stays off");
}

static void t_pair_mode(void *arg)
{
	uint32_t ms, m;
	int k;
	const char *st;
	long at;
	uint32_t pair_s = 0;

	(void)arg;
	unit_boot(1000, 1);
	at = (long)log_len;
	bt_cmd("PAIR");
	CHECK(log_find("@@ERR bt off", (uint32_t)at) >= 0, "11 pairing mode: BT PAIR with the radio off: @@ERR bt off");
	radio_on(&ms);
	run_ms(1000);
	/* pair a phone, so that a key is stored and the unit is no longer discoverable */
	cp_connect();
	run_until(cond_cp_up, 500);
	pair_mode();
	cp_authenticate();
	run_until(cond_ssp_done, 1500);
	run_ms(300);
	cp_disconnect(0x13);
	run_until(cond_cp_down, 500);
	run_ms(200);
	run_until(cond_pair_over, 1500);	/* the second of pairing mode for that bond (D5) */
	run_ms(300);
	k = cmd_find(0x0c1a, 0);
	CHECK(k >= 0, "11 pairing mode: (scan enable seen)");
	m = mark_cmds();
	at = (long)log_len;
	bt_cmd("PAIR 30");
	run_ms(300);
	CHECK(log_find("@@BT pair s=30", (uint32_t)at) >= 0, "11 pairing mode: BT PAIR 30: @@BT pair s=30");
	k = cmd_find(0x0c1a, m);
	CHECK(k >= 0 && host_hcictl_cmdlog[k].p[0] == 3, "11 pairing mode: the unit becomes discoverable (scan enable 3)");
	st = bt_status_line();
	pair_s = (uint32_t)st_field(st, "pair", 10);
	CHECK(strstr(st, "disc=1") != 0 && pair_s > 0 && pair_s <= 30, "11 pairing mode: BT STATUS disc=1 pair=%u", pair_s);
	CHECK(bt_host_pixel(100) != bt_host_pixel(600), "11 pairing mode: the pixel blinks at 1 Hz");
	m = mark_cmds();
	run_ms(31000);
	k = cmd_find(0x0c1a, m);
	CHECK(k >= 0 && host_hcictl_cmdlog[k].p[0] == 2, "11 pairing mode: after the 30 s it is connectable only again (scan enable 2)");
	st = bt_status_line();
	CHECK(strstr(st, "disc=0") != 0 && strstr(st, "pair=0") != 0, "11 pairing mode: BT STATUS disc=0 pair=0");
	at = (long)log_len;
	bt_cmd("PAIR 0");
	bt_cmd("PAIR 99999");
	bt_cmd("PAIR x");
	CHECK(log_find("@@ERR args BT", (uint32_t)at) >= 0, "11 pairing mode: bad times are refused");
}

static void t_second_link(void *arg)
{
	uint32_t ms, m;
	uint8_t e[10];
	int k;
	long at;
	const char *st;

	(void)arg;
	unit_boot(1000, 1);
	radio_on(&ms);
	run_ms(500);
	cp_connect();
	run_until(cond_cp_up, 500);
	/* another phone while one classic link is up: rejected (plan 3.4) */
	m = mark_cmds();
	memcpy(e, PHONE2_ADDR, 6);
	e[6] = 0x0C;
	e[7] = 0x02;
	e[8] = 0x5A;
	e[9] = 1;
	ev(0x04, e, sizeof(e));
	run_ms(300);
	k = cmd_find(0x040a, m);
	CHECK(k >= 0 && !memcmp(host_hcictl_cmdlog[k].p, PHONE2_ADDR, 6) && cmd_count(0x0409, m) == 0,
	      "11 second link: a second classic connection request gets Reject_Connection_Request (reason 0x%02x), no Accept",
	      k >= 0 ? host_hcictl_cmdlog[k].p[6] : 0);
	/* an SCO request from the first phone: refused */
	m = mark_cmds();
	memcpy(e, PHONE_ADDR, 6);
	e[9] = 0;			/* SCO */
	ev(0x04, e, sizeof(e));
	run_ms(300);
	CHECK(cmd_find(0x040a, m) >= 0 && cmd_count(0x0409, m) == 0, "11 second link: an SCO request is rejected");
	/* the IRQ 9 mask test is a BBLib2 probe: on our controller BT IRQMASK is an unknown word */
	at = (long)log_len;
	bt_cmd("IRQMASK 20");
	run_ms(300);
	CHECK(log_find("@@ERR args BT", (uint32_t)at) >= 0 && log_find("@@BT irqmask", (uint32_t)at) < 0,
	      "11 second link: BT IRQMASK 20: @@ERR args BT (no IRQ 9 mask test on our controller)");
	/* BT FORGET is refused while a link is up and deletes nothing */
	at = (long)log_len;
	bt_cmd("FORGET");
	CHECK(log_find("@@ERR bt link", (uint32_t)at) >= 0 && log_find("@@BT forget", (uint32_t)at) < 0,
	      "11 second link: BT FORGET with a link up: @@ERR bt link");
	/* BT DISCONNECT and BT TRACE */
	bt_cmd("TRACE ON");
	m = mark_cmds();
	at = (long)log_len;
	bt_cmd("DISCONNECT");
	run_ms(200);
	CHECK(log_find("@@BT disconnect n=1", (uint32_t)at) >= 0 && cmd_find(0x0406, m) >= 0 && bt_host_links() == 0,
	      "11 second link: BT DISCONNECT disconnects the link");
	CHECK(log_find("bt: tx cmd 0406", (uint32_t)at) >= 0 && log_find("bt: rx ev", (uint32_t)at) >= 0,
	      "11 second link: BT TRACE ON logs the packets");
	bt_cmd("TRACE OFF");
	st = bt_status_line();
	CHECK(strstr(st, "links=0") != 0, "11 second link: BT STATUS links=0");
	/* power off with a link up: bt_stop, and the setting stays */
	cp_reset();
	cp_connect();
	run_until(cond_cp_up, 500);
	cur_settings.bt = 1;
	m = mark_cmds();
	bt_stop("power off");
	CHECK(bt_host_state() == BT_ST_OFF && cmd_find(0x0406, m) >= 0 && cp.disc_cmds == 1,
	      "11 second link: bt_stop (power off) disconnects the link and stops the radio");
	CHECK(cur_settings.bt == 1, "11 second link: and leaves the bt setting on (the radio starts again at the next boot)");
}

/* ---- the key store's capacity: 4 classic keys and 4 LE bonds, the oldest replaced (plan 3.5) ------------------------------------ */

static void t_capacity(void *arg)
{
	uint32_t ms, i, c, l, ok_new = 0, got_old;
	uint8_t a[6], key[16];
	link_key_type_t type;
	uint32_t fails_le = 0;

	(void)arg;
	unit_boot(1000, 1);
	radio_on(&ms);
	run_ms(500);
	for (i = 0; i < 5; i++) {
		cp_reset();
		cp.addr[0] = (uint8_t)(0x10 + i);
		cp.handle = 0x0030 + i;
		memset(cp.key, (int)(0x40 + i), 16);
		cp_connect();
		run_until(cond_cp_up, 500);
		pair_mode();
		cp_authenticate();
		run_until(cond_ssp_done, 1500);
		run_ms(100);
		cp_disconnect(0x13);
		run_until(cond_cp_down, 500);
		run_ms(50);
	}
	bt_port_key_counts(&c, &l);
	CHECK(c == 4, "12 capacity: five phones paired: 4 link keys stored (the oldest replaced): %lu", UL(c));
	memcpy(a, PHONE_ADDR, 6);
	for (i = 0; i < 5; i++) {
		uint8_t be[6];

		memcpy(a, PHONE_ADDR, 6);
		a[0] = (uint8_t)(0x10 + i);
		reverse_n(be, a, 6);
		if (gap_get_link_key_for_bd_addr(be, key, &type))
			ok_new += i > 0;
	}
	{
		uint8_t be[6];

		memcpy(a, PHONE_ADDR, 6);
		a[0] = 0x10;
		reverse_n(be, a, 6);
		got_old = gap_get_link_key_for_bd_addr(be, key, &type);
	}
	CHECK(ok_new == 4 && !got_old, "12 capacity: it is the first phone's key that was dropped (the other 4 kept: %u, first kept: %u)",
	      ok_new, got_old);
	/* LE: five centrals */
	for (i = 0; i < 5; i++) {
		lp_reset();
		lp.addr[0] = (uint8_t)(0x30 + i);
		lp.handle = 0x0050 + i;
		lp_connect();
		run_until(cond_lp_up, 500);
		run_ms(100);
		smp_rat = 0;
		pair_mode();
		lp_pair();
		run_until(cond_ltk_reply, 1500);
		run_ms(600);
		if (lp.pairing_failed || !lp.got_ltk)
			fails_le++;

		lp_disconnect(0x13);
		run_ms(300);
	}
	bt_port_key_counts(&c, &l);
	CHECK(fails_le == 0, "12 capacity: all five LE bondings completed (%u failed)", fails_le);
	CHECK(l == 4, "12 capacity: 4 LE bonds stored, the oldest replaced: %lu", UL(l));
	{
		struct bt_port_stats ps;
		struct bt_stats hs;

		bt_port_get_stats(&ps);
		bt_get_stats(&hs);
		num("heap_bt_peak_busiest", ps.heap_peak);
		num("heap_bb_peak_busiest", hs.heap_peak);
		CHECK(ps.heap_fails == 0 && ps.heap_peak < BT_HOST_HEAP_BYTES, "12 capacity: BTstack's heap never ran out (peak %lu of %u, %lu failed allocations)",
		      UL(ps.heap_peak), BT_HOST_HEAP_BYTES, UL(ps.heap_fails));
	}
}

/* erase ahead at boot: the inactive bank not blank (a migration that was cut short, or a bank left from an old run) */
static void t_erase_boot_a(void *arg)
{
	struct bt_key_stats k;
	uint32_t ms;

	(void)arg;
	unit_boot(1000, 1);
	radio_on(&ms);
	radio_off();
	k = keystats();
	CHECK(k.bank == 0 && k.erases == 0, "13 erase ahead: a first start writes bank 0 without an erase (bank %ld, erases %lu)",
	      (long)k.bank, UL(k.erases));
	/* the inactive bank (bank 1, 0xC1A000) now holds a stale entry */
	sh->chip[KEYS_START + KEYS_SIZE / 2 + 0x80] = 0x12;
}

static void t_erase_boot_b(void *arg)
{
	struct bt_key_stats k;
	uint32_t i, blank = 1;
	long at;

	(void)arg;
	unit_boot(1000, 1);
	run_ms(4000);			/* nothing touches the key region before the start */
	CHECK(s1_key_reads == 0 && s1_erases == 0, "13 erase ahead: no key region access in the first 4 s "
	      "(reads %u, erases %u)", s1_key_reads, s1_erases);
	run_until(is_working, 4000);
	k = keystats();
	for (i = 0; i < KEYS_SIZE / 2; i++)
		blank &= sh->chip[KEYS_START + KEYS_SIZE / 2 + i] == 0xFF;
	at = log_find("erased ahead", 0);
	CHECK(blank && k.ahead == 1 && k.erases == 1 && at >= 0 && s1_erases == 2 && s1_erases_link == 0,
	      "13 erase ahead: at the boot start the stale inactive bank is erased ahead (blank %u, ahead %lu, bank erases %lu, sector erases %u)",
	      blank, UL(k.ahead), UL(k.erases), s1_erases);
	CHECK(k.bank == 0, "13 erase ahead: the keys stay in bank 0 (%ld)", (long)k.bank);
}

static void t_erase_boot_c(void *arg)
{
	struct bt_key_stats k;

	(void)arg;
	unit_boot(1000, 1);
	run_until(is_working, 8000);
	k = keystats();
	CHECK(k.ahead == 0 && k.erases == 0 && s1_erases == 0, "13 erase ahead: the next boot erases nothing (%lu)", UL(k.erases));
}

/* ---- test 14: the 32 bit millisecond clock wraps during a session; an idle link ---------------------------------------------------- */

static void t_wrap(void *arg)
{
	uint32_t ms, c, l, m;
	long at;
	const char *st;

	(void)arg;
	t_start_us = (0x100000000ULL - 1000ULL) * 1000ULL;	/* the millisecond counter wraps 1 s after the start */
	unit_boot(1000, 1);
	CHECK(radio_on(&ms), "14 clock wrap: BTstack starts just before the wrap of the 32 bit millisecond clock (at %u ms)",
	      uptime_ms());
	run_ms(1500);
	CHECK(uptime_ms() < 5000, "14 clock wrap: the clock has wrapped (now %u ms)", uptime_ms());
	m = mark_cmds();
	cp_connect();
	run_until(cond_cp_up, 500);
	pair_mode();
	cp_authenticate();
	run_until(cond_ssp_done, 1500);
	run_ms(300);
	CHECK(cp.ssp_done && bt_host_links() == 1, "14 clock wrap: classic pairing works after the wrap");
	at = (long)log_len;
	bt_cmd("PAIR 6");
	run_ms(500);
	st = bt_status_line();
	CHECK(st_field(st, "pair", 10) >= 4 && st_field(st, "pair", 10) <= 6, "14 clock wrap: BT PAIR 6 counts down (pair=%lu)",
	      st_field(st, "pair", 10));
	run_ms(6000);
	st = bt_status_line();
	CHECK(st_field(st, "pair", 10) == 0 && strstr(st, "disc=0") != 0, "14 clock wrap: pairing mode ends (%s)",
	      st_field(st, "pair", 10) == 0 ? "pair=0" : "still on");
	(void)at;
	(void)m;
	bt_port_key_counts(&c, &l);
	CHECK(c == 1, "14 clock wrap: the key is stored (%lu)", UL(c));
	t_start_us = 1000000;
}

/* BTstack drops a classic link with no L2CAP channel after 10 s (HCI_CONNECTION_TIMEOUT_MS): this documents it, no check */
static void t_idle(void *arg)
{
	uint32_t ms, m;
	long took;

	(void)arg;
	unit_boot(1000, 1);
	radio_on(&ms);
	run_ms(500);
	m = mark_cmds();
	cp_connect();
	run_until(cond_cp_up, 500);
	took = run_until(cond_cp_down, 30000);
	printf("INFO an idle classic link (no L2CAP channel) is %s by BTstack after %ld ms (Disconnect sent: %u)\n",
	       took >= 0 ? "disconnected" : "kept", took, cmd_count(0x0406, m));
	lp_connect();
	run_until(cond_lp_up, 500);
	m = mark_cmds();
	run_ms(30000);
	printf("INFO an idle LE link: Disconnect sent by BTstack within 30 s: %u\n", cmd_count(0x0406, m));
}


/* ---- test 15: a damaged key region, flash faults, recovery ------------------------------------------------------------ */

static int cond_off_state(void) { return bt_host_state() == BT_ST_OFF && !bt_radio_on(); }

/* a first start on a blank region: bank 0 with the addresses; sh->n_a = its write offset */
static void t_dmg_setup(void *arg)
{
	struct bt_key_stats k;
	uint32_t ms;

	(void)arg;
	unit_boot(1000, 1);
	CHECK(radio_on(&ms), "15 damage: setup: a first start writes bank 0 (addresses)");
	radio_off();
	k = keystats();
	sh->n_a = k.used;
}

/* an entry header as a power cut while programming it may leave it: tag, then a length */
static void put_entry(uint32_t at, uint32_t tag, uint32_t len)
{
	uint8_t *p = sh->chip + at;

	p[0] = (uint8_t)(tag >> 24); p[1] = (uint8_t)(tag >> 16); p[2] = (uint8_t)(tag >> 8); p[3] = (uint8_t)tag;
	p[4] = (uint8_t)(len >> 24); p[5] = (uint8_t)(len >> 16); p[6] = (uint8_t)(len >> 8); p[7] = (uint8_t)len;
}

/* the boot after the damage: no hang, radio off, BT ON step=keys, BT ERASEKEYS, a clean start */
static void t_dmg_boot(void *arg)
{
	uint32_t len = *(uint32_t *)arg, ms;
	uint8_t bd0[6], le0[6];
	long at;
	int on;

	memcpy(bd0, sh->bd, 6);
	memcpy(le0, sh->le, 6);
	unit_boot(1000, 1);
	run_ms(8000);			/* the boot start comes and goes */
	CHECK(cond_off_state() && log_find("key region not used", 0) >= 0,
	      "15 damage 0x%08x: the boot ends, the boot start refuses the region, radio off", len);
	at = (long)log_len;
	bt_cmd("ON");
	run_ms(10);
	CHECK(log_find("@@BT on rc=0 step=keys", (uint32_t)at) >= 0 && cond_off_state(),
	      "15 damage 0x%08x: BT ON: @@BT on rc=0 step=keys", len);
	at = (long)log_len;
	bt_cmd("STATUS");
	CHECK(log_find("@@BTSTATUS state=off", (uint32_t)at) >= 0, "15 damage 0x%08x: BT STATUS still answers", len);
	at = (long)log_len;
	bt_cmd("ERASEKEYS");
	CHECK(log_find("@@BT erasekeys ok=4", (uint32_t)at) >= 0, "15 damage 0x%08x: BT ERASEKEYS: ok=4", len);
	{
		uint32_t i, blank = 1;

		for (i = 0; i < KEYS_SIZE; i++)
			blank &= sh->chip[KEYS_START + i] == 0xFF;
		CHECK(blank, "15 damage 0x%08x: the whole key region is erased", len);
	}
	on = radio_on(&ms);
	CHECK(on && (memcmp(bd0, sh->bd, 6) || memcmp(le0, sh->le, 6)),
	      "15 damage 0x%08x: then a clean start with new addresses", len);
}

/* the same damage in the inactive bank only (bank 1, an older epoch): harmless, erased ahead */
static void t_dmg_other(void *arg)
{
	uint8_t bd0[6];
	uint32_t i, blank = 1;

	(void)arg;
	memcpy(bd0, sh->bd, 6);
	unit_boot(1000, 1);
	run_until(is_working, 8000);
	CHECK(is_working(), "15 damage in the other bank only: the boot start works");
	bt_port_get_addrs(sh->bd, sh->le);
	CHECK(!memcmp(bd0, sh->bd, 6), "15 damage in the other bank only: the addresses are kept");
	for (i = 0; i < KEYS_SIZE / 2; i++)
		blank &= sh->chip[KEYS_START + KEYS_SIZE / 2 + i] == 0xFF;
	CHECK(blank, "15 damage in the other bank only: bank 1 erased ahead");
}

/* a failed flash read while the store opens: refused, nothing written or erased; a later BT ON works */
/* arg: the failing page of the key region (0 the header page; 1 past it,
 * read only by BTstack's own open: before the second review's fix it took
 * the zeros as "not erased" and migrated, writing and erasing) */
static void t_dmg_read(void *arg)
{
	uint8_t before[KEYS_SIZE], bd0[6];
	uint32_t ms, pg = arg ? *(const uint32_t *)arg : 0;
	long at;

	memcpy(bd0, sh->bd, 6);
	memcpy(before, sh->chip + KEYS_START, KEYS_SIZE);
	cur_settings.bt = 0;
	world_reset();
	cur_settings.bt = 0;
	unit_rtc_s = 1000;
	unit_adc_seed = 1;
	peers_reset();
	bt_host_boot();
	run_ms(6000);
	CHECK(s1_key_reads == 0 && cond_off_state(), "15 bt=0: the key region is not touched at boot (%u reads)",
	      s1_key_reads);
	s1_read_fail_page = KEYS_START / 256U + pg;
	at = (long)log_len;
	bt_cmd("ON");
	run_ms(10);
	CHECK(log_find("@@BT on rc=0 step=keys", (uint32_t)at) >= 0 && cond_off_state(),
	      "15 read failure while opening (page %u): BT ON: step=keys", pg);
	CHECK(!memcmp(before, sh->chip + KEYS_START, KEYS_SIZE),
	      "15 read failure while opening (page %u): the key region is unchanged (no erase, no migration)", pg);
	s1_read_fail_page = 0;
	CHECK(radio_on(&ms) && !memcmp(bd0, sh->bd, 6),
	      "15 read failure while opening (page %u): the next BT ON works, the same addresses", pg);
	cur_settings.bt = 1;
}

/* a key write that fails its read back while the host runs: stopped, step=keys until BT ERASEKEYS */
static void t_dmg_write(void *arg)
{
	uint32_t ms;
	long at, took;

	(void)arg;
	unit_boot(1000, 1);
	radio_on(&ms);
	run_ms(500);
	s1_key_write_fail = 1;
	cp_connect();
	run_until(cond_cp_up, 500);
	pair_mode();
	cp_authenticate();
	run_until(cond_ssp_done, 1500);
	took = run_until(cond_off_state, 2000);
	CHECK(took >= 0 && log_find("key region write failed", 0) >= 0 && log_find("key store failed", 0) >= 0,
	      "15 write failure while running: the store is marked broken, the host stopped from the timer "
	      "(%ld ms)", took);
	CHECK(!cp.up, "15 write failure while running: the phone saw the disconnect");
	s1_key_write_fail = 0;
	at = (long)log_len;
	bt_cmd("ON");
	run_ms(10);
	CHECK(log_find("@@BT on rc=0 step=keys", (uint32_t)at) >= 0, "15 write failure: BT ON then: step=keys");
	bt_cmd("ERASEKEYS");
	CHECK(radio_on(&ms), "15 write failure: after BT ERASEKEYS the radio starts again");
}

/* ---- test 16: BT OFF before the boot start, erase ahead and audio, ACL refusals, BT CONNECT --------------------------- */

static void t_off_early(void *arg)
{
	long at;
	uint32_t i, blank = 1;

	(void)arg;
	unit_boot(1000, 1);
	run_ms(2000);
	at = (long)log_len;
	bt_cmd("OFF");
	CHECK(log_find("@@BT off ms=0 links=0", (uint32_t)at) >= 0 && cur_settings.bt == 0,
	      "16 BT OFF before the boot start: @@BT off ms=0 links=0, setting bt saved as 0");
	run_ms(8000);
	for (i = 0; i < KEYS_SIZE; i++)
		blank &= sh->chip[KEYS_START + i] == 0xFF;
	CHECK(cond_off_state() && s1_key_reads == 0 && blank,
	      "16 BT OFF before the boot start: no start, the key region untouched");
}

static void t_ahead_audio(void *arg)
{
	uint32_t ms, er0, i, blank;
	long at;

	(void)arg;
	unit_boot(1000, 1);
	radio_on(&ms);
	sh->chip[KEYS_START + KEYS_SIZE / 2 + 0x40] = 0x00;	/* the inactive bank is not blank */
	audio_flag = 1;
	er0 = s1_erases;
	at = (long)log_len;
	radio_off();
	CHECK(s1_erases == er0 && log_find("erase ahead held back", (uint32_t)at) >= 0,
	      "16 erase ahead: held back at bt off while a sound plays");
	audio_flag = 0;
	radio_on(&ms);
	for (i = 0, blank = 1; i < KEYS_SIZE / 2; i++)
		blank &= sh->chip[KEYS_START + KEYS_SIZE / 2 + i] == 0xFF;
	CHECK(blank && s1_erases == er0 + 2, "16 erase ahead: done at the next start (%u sector erases)",
	      s1_erases - er0);
}

static void t_acl_refused(void *arg)
{
	const struct bt_link *lk;
	uint32_t ms, n, ref0, sent0, nocp0;
	struct bt_port_stats ps;

	(void)arg;
	unit_boot(1000, 1);
	radio_on(&ms);
	run_ms(500);
	cp_connect();
	run_until(cond_cp_up, 500);
	lk = link_of(0);
	if (!lk) {
		CHECK(0, "16 ACL refusals: no link");
		return;
	}
	host_hcictl_nocp = 0;		/* the controller gives no credit back itself */
	host_hcictl_handle_del(cp.handle);	/* the controller no longer takes the handle: every ACL send refused */
	ref0 = host_hcictl_acl_refused;
	bt_port_get_stats(&ps);
	nocp0 = ps.nocp;
	for (n = 0; n < 10; n++) {	/* BTstack reports each as failed (the transport returned 1) */
		uint8_t d[4] = { 1, 2, 3, 4 };

		l2cap_send_echo_request(lk->handle, d, sizeof(d));
		run_ms(20);
	}
	bt_port_get_stats(&ps);
	CHECK(host_hcictl_acl_refused - ref0 == 10 && ps.nocp - nocp0 == 10,
	      "16 ACL refusals: 10 sends refused by the controller (more than BTstack's %u credits), each credit "
	      "given back (refused %u, credits back %lu)", CTRL_CL_ACL_N, host_hcictl_acl_refused - ref0,
	      UL(ps.nocp - nocp0));
	host_hcictl_handle_add(cp.handle);
	sent0 = host_hcictl_acl_sent;
	n = send_echoes(lk->handle, CTRL_CL_ACL_N, 100);
	CHECK(n == CTRL_CL_ACL_N && host_hcictl_acl_sent - sent0 == CTRL_CL_ACL_N,
	      "16 ACL refusals: BTstack still has its %u credits afterwards (%u sent)", CTRL_CL_ACL_N,
	      host_hcictl_acl_sent - sent0);
	host_hcictl_nocp = 1;
}

static int cond_connect_reply(void) { return log_find("@@BT connect ", 0) >= 0; }
static int cond_echo_done(void) { return log_find("@@BT echo ", 0) >= 0; }
static int cond_sink_open(void) { return ph.ch[CH_RFCOMM].open; }

/* a channel of the phone free for a new Connection_Request (its CIDs kept) */
static void pa_ch_clear(uint32_t i)
{
	struct pa_ch *c = &ph.ch[i];

	c->asked = c->connected = c->got_req = c->rsp_sent = c->got_rsp = c->open = 0;
}

/* the phone sends n SDUs of 608 bytes (the Pixel's A2DP media size) on its channel i, sequence numbers from 0,
 * skipping skip (none: n or more) */
static void sink_send(uint32_t i, uint32_t n, uint32_t skip)
{
	uint8_t f[608];
	uint32_t k;

	memset(f, 0x5A, sizeof(f));
	for (k = 0; k < n; k++) {
		if (k == skip)
			continue;
		f[0] = (uint8_t)k;
		f[1] = (uint8_t)(k >> 8);
		f[2] = f[3] = 0;
		acl_up_big(cp.handle, ph.ch[i].theirs, f, sizeof(f));
		run_ms(5);
	}
}

/* a phone paired in the previous boot; the unit connects to it */
static void t_connect(void *arg)
{
	uint32_t ms, m, e0;
	long at, took;
	char line[160];

	(void)arg;
	unit_boot(1000, 1);
	at = (long)log_len;
	bt_cmd("CONNECT");
	CHECK(log_find("@@ERR bt off", (uint32_t)at) >= 0, "16 BT CONNECT with the radio off: @@ERR bt off");
	radio_on(&ms);
	run_ms(500);
	/* D7: the start pages the stored phone for 30 s (away here: page timeouts); BT CONNECT waits for it */
	at = (long)log_len;
	bt_cmd("CONNECT");
	CHECK(log_find("@@ERR bt busy", (uint32_t)at) >= 0, "16 BT CONNECT while the reconnect pages: @@ERR bt busy");
	run_ms(31000);
	cp.answer = 1;
	m = mark_cmds();
	peer_echo = 1;
	log_len = 0;
	bt_cmd("CONNECT");
	took = run_until(cond_connect_reply, 3000);
	at = log_find("@@BT connect ", 0);
	if (at >= 0)
		log_line(at, line, sizeof(line));
	else
		line[0] = 0;
	CHECK(took >= 0 && strstr(line, "rc=00 peer=02:00:00:05:d3:5e enc=1") != 0,
	      "16 BT CONNECT to the stored phone: encrypted (%s)", line);
	CHECK(cmd_find(0x0405, m) >= 0 && cmd_find(0x0411, m) > cmd_find(0x0405, m) && cp.key_reply == 1 &&
	      !memcmp(cp.key_reply_key, PHONE_KEY, 16),
	      "16 BT CONNECT: Create_Connection, Authentication_Requested, the stored key in Link_Key_Request_Reply");
	CHECK(cmd_find(0x041B, m) > cmd_find(0x0405, m),
	      "16 BT CONNECT: Read_Remote_Supported_Features goes to the controller (no shim: it answers with the phone's "
	      "features)");
	CHECK(cmd_find(0x0405, m) >= 0 && host_hcictl_cmdlog[cmd_find(0x0405, m)].p[12] == 1,
	      "16 BT CONNECT: Create_Connection allows a role switch");
	{
		/* H1 (2026-11-13): scans and advertising off before Create_Connection,
		 * as the stock host does; back on (page scan only: a key is stored)
		 * once the connect has its result (BTstack sends those from its run) */
		int cc, ws0, ad0, ws1, ad1;

		run_ms(100);
		cc = cmd_find(0x0405, m);
		ws0 = cmd_find(0x0C1A, m);
		ad0 = cmd_find(0x200A, m);
		ws1 = cc >= 0 ? cmd_find(0x0C1A, (uint32_t)cc) : -1;
		ad1 = cc >= 0 ? cmd_find(0x200A, (uint32_t)cc) : -1;

		CHECK(ws0 >= 0 && ws0 < cc && host_hcictl_cmdlog[ws0].p[0] == 0,
		      "16 BT CONNECT: Write_Scan_Enable(0) before Create_Connection");
		CHECK(ad0 >= 0 && ad0 < cc && host_hcictl_cmdlog[ad0].p[0] == 0,
		      "16 BT CONNECT: LE advertising off before Create_Connection");
		CHECK(ws1 > cc && host_hcictl_cmdlog[ws1].p[0] == 2 && ad1 > cc && host_hcictl_cmdlog[ad1].p[0] == 1,
		      "16 BT CONNECT: page scan and advertising back on after the result");
	}
	{
		/* H3 (2026-11-13): BBLib2 reported 0 free command slots while
		 * Authentication_Requested was held and the port then told BTstack
		 * 1 was free; our controller reports 1 free slot in every answer,
		 * so the port never steps in and Set_Connection_Encryption follows */
		struct bt_port_stats ps;
		int ac = cmd_find(0x0411, m), se = cmd_find(0x0413, m);

		bt_port_get_stats(&ps);
		CHECK(ps.nops == 0 && ac >= 0 && se > ac,
		      "16 BT CONNECT: Authentication_Requested, then Set_Connection_Encryption; the port's held command "
		      "bookkeeping never steps in (%u)", ps.nops);
	}
	e0 = acl_echo_req;
	run_ms(30000);
	CHECK(cp.up && bt_host_links() == 1 && acl_echo_req - e0 >= 5,
	      "16 BT CONNECT: the link stays up 30 s with an echo every 5 s (%u echoes)", acl_echo_req - e0);
	at = (long)log_len;
	bt_cmd("CONNECT");
	CHECK(log_find("@@ERR bt link", (uint32_t)at) >= 0, "16 BT CONNECT with a classic link up: @@ERR bt link");
	run_ms(92000);			/* 122 s after the connect */
	CHECK(!cp.up && cp.disc_cmds == 1 && bt_host_links() == 0,
	      "16 BT CONNECT: the unit disconnects after 120 s (%u Disconnect)", cp.disc_cmds);
	CHECK(host_hcictl_scan_enable == 2,
	      "16 BT CONNECT: page scan on again after the link (accepted scan enable %u)", host_hcictl_scan_enable);
	/* again, ended by BT DISCONNECT */
	cp.key_reply = cp.auth_req = cp.enc = 0;
	log_len = 0;
	bt_cmd("CONNECT 02:00:00:05:d3:5e");
	run_until(cond_connect_reply, 3000);
	CHECK(log_find("rc=00", 0) >= 0 && cp.up, "16 BT CONNECT with the address: encrypted");
	bt_cmd("DISCONNECT");
	run_ms(500);
	e0 = acl_echo_req;
	run_ms(15000);
	CHECK(!cp.up && acl_echo_req == e0, "16 BT CONNECT: BT DISCONNECT ends the link and the echoes");
	CHECK(host_hcictl_scan_enable == 2,
	      "16 BT CONNECT: page scan on again after BT DISCONNECT (accepted scan enable %u)", host_hcictl_scan_enable);
	/* plan 20 M6.4: NOSWITCH, HOLD and the echo flood */
	at = (long)log_len;
	bt_cmd("ECHO 10 600");
	CHECK(log_find("@@ERR bt nolink", (uint32_t)at) >= 0, "16 BT ECHO without a BT CONNECT link: @@ERR bt nolink");
	at = (long)log_len;
	m = mark_cmds();
	bt_cmd("CONNECT 02:00:00:05:d3:5e NOSWITCH x");
	bt_cmd("CONNECT 02:00:00:05:d3:5eNOSWITCH");
	CHECK(log_find("@@ERR args BT", (uint32_t)at) >= 0 && log_find("@@ERR args BT", (uint32_t)log_find("@@ERR args BT", (uint32_t)at) + 1U) >= 0 &&
	      cmd_find(0x0405, m) < 0,
	      "16 BT CONNECT with a bad option or none between the address and NOSWITCH: @@ERR args BT, no page");
	cp.key_reply = cp.auth_req = cp.enc = 0;
	ar.accept_unit = 1;			/* the phone takes the unit's SDP channel */
	m = mark_cmds();
	log_len = 0;
	bt_cmd("CONNECT 02:00:00:05:d3:5e noswitch HOLD");
	run_until(cond_connect_reply, 3000);
	run_ms(200);
	CHECK(log_find("rc=00", 0) >= 0 && cp.up && cmd_find(0x0405, m) >= 0 &&
	      host_hcictl_cmdlog[cmd_find(0x0405, m)].p[12] == 0,
	      "16 BT CONNECT NOSWITCH HOLD: encrypted, Create_Connection allows no role switch");
	CHECK(log_find("the unit is central", 0) >= 0 && log_find("SDP channel to hold the link: status 00", 0) >= 0 &&
	      ar.unit_conns[CH_SDP] >= 1,
	      "16 BT CONNECT HOLD: the unit central, an SDP channel open to the phone (%u)", ar.unit_conns[CH_SDP]);
	at = (long)log_len;
	bt_cmd("ECHO 10 669");
	bt_cmd("ECHO 10 600 5");
	bt_cmd("ECHO 0 600");
	CHECK(log_find("@@ERR args BT", (uint32_t)at) >= 0 && !(log_find("@@BT echo ", (uint32_t)at) >= 0),
	      "16 BT ECHO: 669 bytes, 5 at once or none: @@ERR args BT");
	e0 = acl_echo_req;
	log_len = 0;
	bt_cmd("ECHO 50 600 2");
	at = (long)log_len;
	bt_cmd("ECHO 5 10");
	CHECK(log_find("@@ERR bt busy", (uint32_t)at) >= 0, "16 BT ECHO while one runs: @@ERR bt busy");
	took = run_until(cond_echo_done, 10000);
	at = log_find("@@BT echo ", 0);
	if (at >= 0)
		log_line(at, line, sizeof(line));
	else
		line[0] = 0;
	CHECK(took >= 0 && strstr(line, "n=50 sent=50 ok=50 lost=0 size=600 win=2 ") && strstr(line, "end=done") &&
	      acl_echo_req - e0 == 50, "16 BT ECHO 50 600 2: 50 sent and answered, 600 bytes (%s)", line);
	/* a peer that stops answering: lost after 5 s each, the link kept */
	peer_echo = 0;
	log_len = 0;
	bt_cmd("ECHO 3 100");
	took = run_until(cond_echo_done, 20000);
	at = log_find("@@BT echo ", 0);
	if (at >= 0)
		log_line(at, line, sizeof(line));
	else
		line[0] = 0;
	CHECK(took >= 14000 && strstr(line, "sent=3 ok=0 lost=3 ") && cp.up,
	      "16 BT ECHO without answers: 3 lost after 5 s each, the link stays (%ld ms, %s)", took, line);
	peer_echo = 1;
	/* BT DISCONNECT during a flood ends it */
	log_len = 0;
	bt_cmd("ECHO 100000 600");
	run_ms(300);
	bt_cmd("DISCONNECT");
	run_until(cond_echo_done, 3000);
	run_ms(1000);
	CHECK(log_find("end=link", 0) >= 0 && log_find("SDP channel closed", 0) >= 0 && !cp.up,
	      "16 BT ECHO: BT DISCONNECT ends the flood (end=link), the SDP channel and the link");
	/* SINK: the peer's channel on PSM 0x1001, its SDUs counted and dropped */
	cp.key_reply = cp.auth_req = cp.enc = 0;
	log_len = 0;
	bt_cmd("CONNECT 02:00:00:05:d3:5e NOSWITCH SINK");
	run_until(cond_connect_reply, 3000);
	run_ms(200);
	pa_ch_clear(CH_RFCOMM);
	pa_connect_psm(CH_RFCOMM, BT_SINK_PSM);
	run_until(cond_sink_open, 2000);
	CHECK(log_find("rc=00", 0) >= 0 && ph.ch[CH_RFCOMM].open && log_find("bt: sink: channel open", 0) >= 0,
	      "16 BT CONNECT SINK: the peer's channel on PSM 0x1001 opens");
	sink_send(CH_RFCOMM, 40, 20);
	{
		uint32_t r0 = ph.refused_conn;

		pa_ch_clear(CH_SDP);
		pa_connect_psm(CH_SDP, BT_SINK_PSM);
		run_ms(200);
		CHECK(ph.refused_conn == r0 + 1 && !ph.ch[CH_SDP].connected && log_find("bt: sink: channel refused", 0) >= 0,
		      "16 BT CONNECT SINK: a second channel to the sink is refused while one is open");
	}
	pa_disconnect(CH_RFCOMM);
	run_ms(500);
	CHECK(log_find("@@BT sink sdus=39 bytes=23712 missing=1 ", 0) >= 0 && log_find("end=closed", 0) >= 0,
	      "16 BT CONNECT SINK: 39 SDUs of 608 bytes counted, the one left out missing, at the close");
	bt_cmd("DISCONNECT");
	run_ms(1000);
	/* without SINK the registered sink refuses the channel */
	cp.key_reply = cp.auth_req = cp.enc = 0;
	log_len = 0;
	bt_cmd("CONNECT 02:00:00:05:d3:5e");
	run_until(cond_connect_reply, 3000);
	run_ms(200);
	{
		uint32_t r0 = ph.refused_conn;

		pa_ch_clear(CH_RFCOMM);
		pa_connect_psm(CH_RFCOMM, BT_SINK_PSM);
		run_ms(200);
		CHECK(log_find("rc=00", 0) >= 0 && ph.refused_conn == r0 + 1 && !ph.ch[CH_RFCOMM].connected,
		      "16 BT CONNECT without SINK: a channel to PSM 0x1001 is refused");
	}
	bt_cmd("DISCONNECT");
	run_ms(1000);
	/* QUIET: page scan and advertising stay off until the link ends */
	cp.key_reply = cp.auth_req = cp.enc = 0;
	m = mark_cmds();
	log_len = 0;
	bt_cmd("CONNECT 02:00:00:05:d3:5e QUIET");
	run_until(cond_connect_reply, 3000);
	run_ms(500);
	{
		int cc = cmd_find(0x0405, m), ad1, ws1;

		ad1 = cc >= 0 ? cmd_find(0x200A, (uint32_t)cc) : -1;
		ws1 = cc >= 0 ? cmd_find(0x0C1A, (uint32_t)cc) : -1;
		CHECK(log_find("rc=00", 0) >= 0 && cc >= 0 && ad1 < 0 && ws1 < 0 && log_find("until the link ends", 0) >= 0,
		      "16 BT CONNECT QUIET: page scan and advertising stay off after the result");
		m = mark_cmds();
		bt_cmd("DISCONNECT");
		run_ms(1000);
		ad1 = cmd_find(0x200A, m);
		ws1 = cmd_find(0x0C1A, m);
		CHECK(!cp.up && ad1 >= 0 && host_hcictl_cmdlog[ad1].p[0] == 1 && ws1 >= 0 && host_hcictl_cmdlog[ws1].p[0] == 2,
		      "16 BT CONNECT QUIET: both back on with BT DISCONNECT");
	}
	ar.accept_unit = 0;
	/* a peer that does not answer the page */
	cp.no_answer = 1;
	log_len = 0;
	bt_cmd("CONNECT 02:00:00:0b:32:11");
	took = run_until(cond_connect_reply, 25000);
	CHECK(took >= 19000 && log_find("@@BT connect rc=ff peer=02:00:00:0b:32:11 enc=0", 0) >= 0,
	      "16 BT CONNECT to a peer that does not answer: rc=ff after 20 s (%ld ms)", took);
	cp.no_answer = 0;
	peer_echo = 0;
	/* no stored key */
	bt_cmd("FORGET");
	at = (long)log_len;
	bt_cmd("CONNECT");
	CHECK(log_find("@@ERR bt nokey", (uint32_t)at) >= 0, "16 BT CONNECT without a stored phone: @@ERR bt nokey");
}

/* ---- tests 17 to 23: Bluetooth stage 4b, the A2DP sink (analysis/bt/09-stage4-plan.md 3.3) ------------------------
 *
 * The phone plays an AVDTP source (pa_*, mp_*) into BTstack's AVDTP and A2DP code and bt_host.c's handlers;
 * the pipeline behind them is the real one (drivers/a2dp.c, sbcdec.c with the Bluedroid decoder); the player
 * is the model pl_* above, which pulls blocks of 128 frames at the stream's rate on virtual time and keeps
 * what the source gave. The canned clip a441j53 is the payload (3 frames of 119 bytes a packet, 370 bytes
 * with the RTP and media headers, 114.8 packets a second).
 */

struct snap {
	struct heap_stats g;
	unsigned long bb_peak, bts_peak;
	struct bt_port_stats ps;
	struct bt_stats hs;
};

static void snap_take(struct snap *s)
{
	heap_get_stats(&gheap, &s->g);
	bt_port_get_stats(&s->ps);
	bt_get_stats(&s->hs);
}

/* a classic link with a bonded phone (a boot, the radio on, Just Works pairing): 1 ok. The snapshots (any may be 0)
 * are taken after the boot (radio off), with the radio on and no link, and with the link up */
static int a2dp_boot_link(struct snap *pre, struct snap *idle, struct snap *link)
{
	uint32_t ms;

	unit_boot(1000, 1);
	if (pre)
		snap_take(pre);
	if (!radio_on(&ms))
		return 0;
	run_ms(1500);
	if (idle)
		snap_take(idle);
	cp_connect();
	run_until(cond_cp_up, 500);
	pair_mode();
	cp_authenticate();
	run_until(cond_ssp_done, 1500);
	run_ms(300);
	if (link)
		snap_take(link);
	return cp.up && cp.enc;
}

/* the phone connects again with the stored key (after cp_disconnect or a link loss) */
static int a2dp_reconnect(void)
{
	cp.enc = 0;
	cp.key_reply = 0;
	pa_reset();
	ar_link_reset();
	memset(&mp, 0, sizeof(mp));
	cp_connect();
	run_until(cond_cp_up, 500);
	cp_authenticate();
	run_until(cond_cp_authed, 1500);
	run_ms(300);
	return cp.up && cp.enc;
}

/* BT STATUS: a2dp=<state> */
static const char *av_state(void)
{
	static char s[16];
	const char *st = bt_status_line(), *p = strstr(st, " a2dp=");
	uint32_t i;

	if (!p)
		return "?";
	p += 6;
	for (i = 0; i < sizeof(s) - 1 && p[i] && p[i] != ' '; i++)
		s[i] = p[i];
	s[i] = 0;
	return s;
}

/* the two heap peaks of BT STATUS ("heap=<controller>/<BTstack>"; our controller has no private heap: 0) */
static void status_peaks(unsigned long *bb, unsigned long *bts)
{
	const char *p = strstr(bt_status_line(), " heap=");

	*bb = *bts = (unsigned long)-1;
	if (p) {
		*bb = strtoul(p + 6, (char **)&p, 10);
		if (*p == '/')
			*bts = strtoul(p + 1, 0, 10);
	}
}

/* the "@@A2DP" line of the AUDIO reply (the sink, current or last) */
static const char *a2dp_line(void)
{
	static char line[400];
	long at = (long)log_len;

	bt_host_a2dp_reply();
	logbuf[log_len] = 0;
	at = log_find("@@A2DP", (uint32_t)at);
	if (at < 0)
		return "";
	log_line(at, line, sizeof(line));
	return line;
}

static unsigned long a2dp_field(const char *name) { return st_field(a2dp_line(), name, 10); }

static int log_has(const char *needle) { return log_find(needle, 0) >= 0; }
static int log_after(const char *needle, uint32_t from) { return log_find(needle, from) >= 0; }

/* configure (44.1 kHz joint, bitpool 2..53), open, media channel: 1 when the stream is open */
static int pa_open_stream(uint8_t c0, uint8_t minbp, uint8_t maxbp)
{
	const struct pa_rsp *r = pa_set_config(c0, minbp, maxbp);

	if (!r || r->msg != 2)
		return 0;
	r = pa_seid_call(0x06);			/* Open */
	if (!r || r->msg != 2)
		return 0;
	return pa_media_channel();
}

/* Start accepted and the media running at the rate (the player model starts with the event) */
static int pa_start(uint32_t rate, uint32_t first_frame)
{
	const struct pa_rsp *r = pa_seid_call(0x07);

	if (!r || r->msg != 2)
		return 0;
	mp_start(first_frame, rate);
	return 1;
}

static int cond_pl_ended(void) { return pl.ends > 0; }
static int cond_sink_closed(void) { return !bt_host_streaming(); }

/* ---- test 17: a full A2DP session from the phone ---- */

/* what BTstack answers is checked against avdtp_acceptor.c / avdtp_util.c: Discover lists the one endpoint (seid <<
 * 2 | in use << 1; media type << 4 | sink << 3), the capabilities are media transport, media codec SBC {0x3F,
 * 0xFF, 2, 53} and delay reporting, an accepted command comes back with no parameters */
static void t_a2dp_session(void *arg)
{
	static const uint8_t caps[] = { 0x07, 0x06, 0x00, 0x00, 0x3F, 0xFF, 0x02, 0x35 };
	const struct pa_rsp *r;
	const char *st;
	struct snap s0, s1;
	struct bt_port_stats ps;
	uint32_t m_hold, k, stops0;
	unsigned long nosink0;
	unsigned long bb, bts, pk, lost, bad;
	static int16_t rec[2 * 44100 * 6];
	long t;
	uint32_t mark;

	(void)arg;
	if (!a2dp_boot_link(0, 0, &s0)) {
		CHECK(0, "17 session: no classic link");
		return;
	}
	pl.rec = rec;
	pl.rec_max = sizeof(rec) / 4U;
	CHECK(!strcmp(av_state(), "off"), "17 session: BT STATUS a2dp=off before the phone opens AVDTP (%s)", av_state());
	mark = log_len;

	/* L2CAP signalling channel on PSM 0x19, then Discover */
	CHECK(pa_signalling(), "17 session: the phone opens the AVDTP signalling channel (PSM 0x19) and Discover is answered");
	CHECK(ph.ch[0].open && ph.ch[0].theirs && ph.ch[0].connected,
	      "17 session: L2CAP channel up: phone cid 0x%04x, BTstack cid 0x%04x", ph.ch[0].mine, ph.ch[0].theirs);
	r = &ph.rsp[(ph.nrsp - 1) % 24];
	CHECK(r->sig == 0x01 && r->msg == 2 && r->n == 2 && !(r->p[0] & 2) && r->p[1] == 0x08 && ph.seid >= 1,
	      "17 session: Discover accepted: one endpoint seid %u, not in use, audio sink (%02x %02x, %u bytes)",
	      ph.seid, r->p[0], r->p[1], r->n);
	CHECK(!strcmp(av_state(), "connected") && log_after("bt: a2dp: signalling connected", mark),
	      "17 session: BT STATUS a2dp=connected, the log says signalling connected (%s)", av_state());

	/* commands that must be refused: Open and Start before a configuration (bad state 0x31), an endpoint that does
	 * not exist (bad ACP SEID 0x12) */
	r = pa_seid_call(0x06);
	CHECK(r && r->msg == 3 && r->n == 1 && r->p[0] == 0x31, "17 session: Open before Set_Configuration is rejected, bad state 0x31 (%s %02x)",
	      r ? (r->msg == 3 ? "reject" : "accept") : "none", r && r->n ? r->p[r->n - 1] : 0);
	r = pa_seid_call(0x07);
	CHECK(r && r->msg == 3 && r->n == 2 && r->p[0] == (uint8_t)(ph.seid << 2) && r->p[1] == 0x31,
	      "17 session: Start before Open is rejected with the endpoint and bad state 0x31 (%s %02x)",
	      r ? (r->msg == 3 ? "reject" : "accept") : "none", r && r->n ? r->p[r->n - 1] : 0);
	{
		uint8_t other[1] = { (uint8_t)(9 << 2) };

		r = pa_call(0x02, other, 1);
		CHECK(r && r->msg == 3 && r->n == 1 && r->p[0] == 0x12, "17 session: Get_Capabilities for endpoint 9 is rejected, bad ACP SEID 0x12 (%02x)",
		      r && r->n ? r->p[r->n - 1] : 0);
	}
	CHECK(!strcmp(av_state(), "connected") && pl.plays == 0, "17 session: the refusals changed nothing");

	/* capabilities */
	r = pa_seid_call(0x0C);			/* Get_All_Capabilities */
	CHECK(r && r->msg == 2 && find_bytes(r->p, r->n, caps, sizeof(caps)),
	      "17 session: Get_All_Capabilities accepted, SBC 3F FF 02 35 (44.1 and 48 kHz, every mode, bitpool 2..53)");
	CHECK(r && r->n >= 12 && r->p[0] == 0x01 && r->p[1] == 0x00 && r->p[r->n - 2] == 0x08 && r->p[r->n - 1] == 0x00,
	      "17 session: media transport first, delay reporting last (%u bytes)", r ? r->n : 0);
	r = pa_seid_call(0x02);			/* Get_Capabilities */
	CHECK(r && r->msg == 2 && find_bytes(r->p, r->n, caps, sizeof(caps)), "17 session: Get_Capabilities accepted too");

	/* configuration: 44.1 kHz joint stereo, block length 16, 8 subbands, loudness, bitpool 2..53 */
	r = pa_set_config(SBC_44K_JOINT, 2, 53);
	CHECK(r && r->msg == 2 && r->n == 0, "17 session: Set_Configuration accepted (no parameters)");
	st = bt_status_line();
	CHECK(strstr(st, " a2dp=connected ") && st_field(st, "rate", 10) == 44100 && st_field(st, "bitpool", 10) == 53,
	      "17 session: BT STATUS a2dp=connected rate=44100 bitpool=53");
	CHECK(log_after("bt: a2dp: SBC configuration: 44100 Hz, joint, block length 16, subbands 8, allocation 1, bitpool 2..53",
			mark), "17 session: the log shows the configuration");
	r = pa_seid_call(0x04);			/* Get_Configuration */
	CHECK(r && r->msg == 2 && find_bytes(r->p, r->n, (const uint8_t *)"\x07\x06\x00\x00\x21\x15\x02\x35", 8),
	      "17 session: Get_Configuration returns what was set");
	r = pa_set_config(SBC_44K_JOINT, 2, 53);
	CHECK(r && r->msg == 3 && r->n >= 1 && r->p[r->n - 1] == 0x13,
	      "17 session: a second Set_Configuration is rejected, SEP in use (0x13): %s",
	      r && r->msg == 3 ? "reject" : "other");

	/* Open, then the media channel */
	r = pa_seid_call(0x06);
	CHECK(r && r->msg == 2 && r->n == 0, "17 session: Open accepted");
	k = (uint32_t)pa_media_channel();
	CHECK(k && ph.ch[1].theirs && ph.ch[1].theirs != ph.ch[0].theirs,
	      "17 session: media channel up on PSM 0x19: BTstack cid 0x%04x", ph.ch[1].theirs);
	run_ms(100);
	CHECK(!strcmp(av_state(), "open") && log_after("bt: a2dp: stream open", mark),
	      "17 session: BT STATUS a2dp=open, the log says stream open (%s)", av_state());
	CHECK(pl.plays == 0 && !bt_host_streaming(), "17 session: nothing plays before Start");

	/* media on an open stream that was not started: no sink, the packets are counted and dropped */
	mp_start(0, 44100);
	run_ms(40);
	mp.on = 0;
	run_ms(20);
	nosink0 = a2dp_field("nosink");
	CHECK(mp.sent >= 4 && nosink0 == mp.sent && a2dp_field("packets") == 0,
	      "17 session: %u media packets before Start reach the handler and are counted as nosink (%lu), none accepted", mp.sent,
	      nosink0);

	/* Start: player open, display held, delay report sent */
	m_hold = pl.media_hold_on;
	CHECK(pa_start(44100, 0), "17 session: Start accepted");
	run_ms(20);
	CHECK(!strcmp(av_state(), "streaming") && bt_host_streaming() && pl.plays == 1 && audio_src && audio_src->rate == 44100 &&
	      audio_src->channels == 2, "17 session: a2dp=streaming, the player has the source at 44100 Hz stereo (plays %u)", pl.plays);
	CHECK(pl.media_hold_on == m_hold + 1 && pl.media_hold_off == 0, "17 session: the display is held (media_hold(1) once, %u)",
	      pl.media_hold_on - m_hold);
	CHECK(ph.delay_n == 1 && ph.delay == 1164, "17 session: one delay report came, 1164 (116.4 ms) in 0.1 ms: %u of %u",
	      ph.delay, ph.delay_n);
	CHECK(log_after("bt: a2dp: stream 1 started: 44100 Hz, joint, bitpool 53; delay report 116.4 ms sent (00)", mark),
	      "17 session: the log shows stream 1 started with the delay report");
	snap_take(&s1);
	num("a2dp_heap_free_streaming", s1.g.free);
	num("a2dp_heap_sink_and_ring_bytes", s1.g.used - s0.g.used);

	/* media: 2 s on time. The player pulls the sink; its output is the decode of the clip (checked in test 19) */
	run_ms(2000);
	run_ms(30);
	pk = a2dp_field("packets");
	lost = a2dp_field("lost");
	bad = a2dp_field("bad");
	st = a2dp_line();
	printf("INFO 17 session: %s\n", st);
	CHECK(mp.sent > 220 && pk == mp.sent && lost == 0 && bad == 0 && a2dp_field("frag") == 0 && a2dp_field("badin") == 0,
	      "17 session: %lu media packets sent (370 bytes, sequence from 0xFFF0 wrapping), %lu accepted, lost %lu bad %lu frag %lu badin %lu",
	      (unsigned long)mp.sent, pk, lost, bad, a2dp_field("frag"), a2dp_field("badin"));
	CHECK(a2dp_field("underruns") == 0 && a2dp_field("overruns") == 0 && a2dp_field("nosink") == nosink0 && a2dp_field("refused") == 0,
	      "17 session: no sink underrun, overrun, packet without a sink (after the %lu before Start) or refused configuration", nosink0);
	CHECK(strstr(st, " sink=playing ") != 0 && strstr(st, " a2dp=streaming ") != 0, "17 session: @@A2DP says streaming and playing");
	bt_port_get_stats(&ps);
	CHECK(ps.rx_long == 0 && pl.late == 0, "17 session: no packet too long for the port (%lu), player never late (%u)", UL(ps.rx_long), pl.late);

	/* Suspend: the queue plays out, the source ends by itself (no audio_stop) */
	mp.on = 0;
	stops0 = pl.stop_calls;
	r = pa_seid_call(0x09);
	CHECK(r && r->msg == 2 && r->n == 0, "17 session: Suspend accepted");
	CHECK(!strcmp(av_state(), "open") && log_has("bt: a2dp: stream suspended"), "17 session: a2dp=open, the log says stream suspended");
	t = run_until(cond_pl_ended, 1500);
	CHECK(t >= 0 && pl.ends == 1 && pl.stop_calls == stops0 && !audio_src,
	      "17 session: the queue plays out and the source ends by itself after %ld ms, audio_stop not called", t);
	CHECK(!bt_host_streaming() && log_has("bt: a2dp: stream over (end-of-stream)"),
	      "17 session: the sink is closed, the log says stream over (end-of-stream)");
	run_ms(100);
	snap_take(&s1);
	CHECK(s1.g.used == s0.g.used && s1.g.used_blocks == s0.g.used_blocks,
	      "17 session: the global heap is back to its value before the stream (%u, was %u)", s1.g.used, s0.g.used);
	CHECK(pl.media_hold_off == 0, "17 session: the display hold is still on right after the stream");
	/* Start again 2 s later: the hold stays, one hold only */
	run_ms(2000);
	CHECK(pl.media_hold_off == 0, "17 session: 2 s after the suspend the hold is still on");
	CHECK(pa_start(44100, 0), "17 session: Start accepted again");
	run_ms(20);
	CHECK(!strcmp(av_state(), "streaming") && pl.plays == 2 && pl.media_hold_on == m_hold + 1,
	      "17 session: a2dp=streaming, stream 2 started (plays %u), no second media_hold(1) (%u)", pl.plays,
	      pl.media_hold_on - m_hold);
	run_ms(6000);
	CHECK(pl.media_hold_off == 0 && bt_host_streaming(), "17 session: 6 s into stream 2 the hold is not released (%u)", pl.media_hold_off);
	CHECK(a2dp_field("lost") == 0 && a2dp_field("bad") == 0 && a2dp_field("underruns") == 0,
	      "17 session: stream 2 is clean: lost %lu bad %lu underruns %lu", a2dp_field("lost"), a2dp_field("bad"), a2dp_field("underruns"));

	/* Close, then the phone drops the media channel */
	mp.on = 0;
	r = pa_seid_call(0x08);
	CHECK(r && r->msg == 2 && r->n == 0, "17 session: Close accepted");
	run_ms(20);
	CHECK(!strcmp(av_state(), "connected") && log_has("bt: a2dp: stream stopped"),
	      "17 session: a2dp=connected, the log says stream stopped (%s)", av_state());
	pa_disconnect(1);
	run_until(cond_pa_media_closed, 300);
	t = run_until(cond_sink_closed, 1500);
	CHECK(t >= 0 && pl.ends == 2 && pl.stop_calls == stops0,
	      "17 session: the queue played out and the source ended (ends %u, audio_stop calls %u)", pl.ends, pl.stop_calls - stops0);
	run_ms(5300);
	CHECK(pl.media_hold_off == 1, "17 session: the display hold was released after the last stream closed (media_hold(0) %u)",
	      pl.media_hold_off);

	/* a new stream on the same signalling channel: Set_Configuration, Open, media channel, Start, then Abort */
	CHECK(pa_open_stream(SBC_44K_JOINT, 2, 53), "17 session: a new stream on the same signalling channel opens");
	CHECK(!strcmp(av_state(), "open"), "17 session: a2dp=open again (%s)", av_state());
	CHECK(pa_start(44100, 0), "17 session: Start accepted (stream 3)");
	run_ms(500);
	CHECK(!strcmp(av_state(), "streaming") && pl.plays == 3 && pl.media_hold_on == m_hold + 2,
	      "17 session: stream 3 plays, the display is held again (%u)", pl.media_hold_on - m_hold);
	mp.on = 0;
	r = pa_seid_call(0x0A);			/* Abort */
	CHECK(r && r->msg == 2 && r->n == 0, "17 session: Abort accepted");
	pa_disconnect(1);
	run_until(cond_sink_closed, 1500);
	run_ms(20);
	CHECK(!strcmp(av_state(), "connected") && !bt_host_streaming(), "17 session: after Abort a2dp=connected, the sink is closed (%s)", av_state());
	CHECK(log_has("bt: a2dp: stream stopped"), "17 session: the log says stream stopped");

	/* stream 4: the link goes down while streaming */
	CHECK(pa_open_stream(SBC_44K_JOINT, 2, 53) && pa_start(44100, 0), "17 session: stream 4 is up");
	run_ms(500);
	CHECK(bt_host_streaming() && pl.plays == 4, "17 session: stream 4 plays (plays %u)", pl.plays);
	stops0 = pl.stop_calls;
	k = pl.stops;
	cp_disconnect(0x08);			/* connection timeout: the phone walked away */
	run_ms(20);
	CHECK(pl.stops == k + 1 && !audio_src && !bt_host_streaming(),
	      "17 session: link loss while streaming: audio_stop stopped the stream (calls %u), the sink is closed", pl.stop_calls - stops0);
	/* BTstack's own events (signalling released) reach bt_host.c before the Disconnection Complete event does:
	 * either log line names this path */
	CHECK(!strcmp(av_state(), "off") &&
	      (log_has("bt: a2dp: stream stopped (link down)") || log_has("bt: a2dp: stream stopped (signalling released)")),
	      "17 session: a2dp=off, the log says the stream stopped (%s)", av_state());
	mp.on = 0;
	run_ms(5500);
	CHECK(pl.media_hold_off == 2, "17 session: the hold was released 5 s later (media_hold(0) %u)", pl.media_hold_off);
	snap_take(&s1);
	CHECK(s1.g.used == s0.g.used && s1.g.used_blocks == s0.g.used_blocks && gheap.bad_frees == 0,
	      "17 session: the global heap is back to its start value (%u, was %u), bad frees %u", s1.g.used, s0.g.used, gheap.bad_frees);
	status_peaks(&bb, &bts);
	num("a2dp_session_btstack_heap_peak", bts);
	num("a2dp_session_bb_heap_peak", bb);
	if (verbose)
		log_dump(0);
}

/* ---- test 18: the configuration validator ---- */

/* Set_Configuration with other parameters: BTstack's own checks run first (rate, mode, subbands and allocation against
 * the capabilities {0x3F, 0xFF, 2, 53}: avdtp_util.c:1139), then bt_host.c's a2dp_validate. A refusal comes back as
 * reject: service category 0x07 (media codec) and the error code */
/* a Set_Configuration on a signalling channel of its own: BTstack v1.8.3 leaves the connection in the "remote
 * initiated" state after a refusal (avdtp_acceptor.c:388-392) and answers every later one with BAD_STATE (0x31), so
 * each refusal is tried on a new channel */
static const struct pa_rsp *pa_fresh_config(uint8_t c0, uint8_t minbp, uint8_t maxbp)
{
	if (ph.ch[0].connected) {
		pa_disconnect(0);
		run_until(cond_pa_sig_closed, 300);
		run_ms(50);
	}
	if (!pa_signalling())
		return 0;
	return pa_set_config(c0, minbp, maxbp);
}

static int refused_with(const struct pa_rsp *r, uint8_t code)
{
	return r && r->msg == 3 && r->n == 2 && r->p[0] == 0x07 && r->p[1] == code;
}

static void t_a2dp_validator(void *arg)
{
	const struct pa_rsp *r;
	const char *st;
	uint32_t mark;
	unsigned long refused0;

	(void)arg;
	if (!a2dp_boot_link(0, 0, 0) || !pa_signalling()) {
		CHECK(0, "18 validator: no AVDTP signalling");
		return;
	}
	mark = log_len;
	refused0 = a2dp_field("refused");
	/* BTstack's own checks: a rate outside the capabilities (32 and 16 kHz), two rates at once, a bitpool range that is
	 * not one (minimum 1, minimum above the maximum), a maximum above 250 */
	r = pa_fresh_config(SBC_32K_JOINT, 2, 53);
	CHECK(refused_with(r, 0xC4), "18 validator: 32 kHz refused with 0xC4 (not supported sampling frequency): %02x",
	      r && r->n == 2 ? r->p[1] : 0);
	r = pa_fresh_config(SBC_16K_JOINT, 2, 53);
	CHECK(refused_with(r, 0xC4), "18 validator: 16 kHz refused with 0xC4: %02x", r && r->n == 2 ? r->p[1] : 0);
	r = pa_fresh_config(0x31, 2, 53);
	CHECK(refused_with(r, 0xC3), "18 validator: 44.1 and 48 kHz both set refused with 0xC3 (invalid sampling frequency): %02x",
	      r && r->n == 2 ? r->p[1] : 0);
	r = pa_fresh_config(SBC_44K_JOINT, 1, 53);
	CHECK(refused_with(r, 0xCB), "18 validator: minimum bitpool 1 refused with 0xCB (invalid minimum bitpool): %02x",
	      r && r->n == 2 ? r->p[1] : 0);
	r = pa_fresh_config(SBC_44K_JOINT, 40, 30);
	CHECK(refused_with(r, 0xCB), "18 validator: minimum above maximum (40 > 30) refused with 0xCB: %02x",
	      r && r->n == 2 ? r->p[1] : 0);
	r = pa_fresh_config(SBC_44K_JOINT, 2, 251);
	CHECK(refused_with(r, 0xCD), "18 validator: maximum bitpool 251 refused with 0xCD (invalid maximum bitpool): %02x",
	      r && r->n == 2 ? r->p[1] : 0);
	CHECK(a2dp_field("refused") == refused0 && !log_after("bt: a2dp: configuration refused", mark),
	      "18 validator: those never reached a2dp_validate (BTstack's checks come first): refused stays %lu", a2dp_field("refused"));
	/* a2dp_validate: the maximum bitpool above the 53 of the capabilities */
	r = pa_fresh_config(SBC_44K_JOINT, 2, 64);
	CHECK(refused_with(r, 0xCE), "18 validator: maximum bitpool 64 refused with 0xCE (not supported maximum bitpool): %02x",
	      r && r->n == 2 ? r->p[1] : 0);
	r = pa_fresh_config(SBC_44K_JOINT, 2, 54);
	CHECK(refused_with(r, 0xCE), "18 validator: maximum bitpool 54 refused with 0xCE: %02x", r && r->n == 2 ? r->p[1] : 0);
	r = pa_fresh_config(SBC_48K_JOINT, 20, 200);
	CHECK(refused_with(r, 0xCE), "18 validator: bitpool 20..200 refused with 0xCE: %02x", r && r->n == 2 ? r->p[1] : 0);
	CHECK(a2dp_field("refused") == refused0 + 3 && log_after("bt: a2dp: configuration refused: bitpool 2..64", mark),
	      "18 validator: the three reached a2dp_validate: refused %lu, the log says why", a2dp_field("refused"));
	st = bt_status_line();
	CHECK(strstr(st, " a2dp=connected ") && st_field(st, "rate", 10) == 0 && st_field(st, "bitpool", 10) == 0,
	      "18 validator: no refused configuration was kept: a2dp=connected rate=0 bitpool=0");
	/* after a refusal a corrected configuration on the same channel should be accepted; BTstack answers 0x31 */
	r = pa_fresh_config(SBC_32K_JOINT, 2, 53);
	CHECK(refused_with(r, 0xC4), "18 validator: 32 kHz refused again on a new channel");
	r = pa_set_config(SBC_48K_JOINT, 2, 53);
	XFAIL(r && r->msg == 2, "BTstack avdtp_acceptor.c:388: no retry after a refusal",
	      "18 validator: a corrected Set_Configuration (48 kHz) on the same channel after a refusal is accepted (reply %s %02x)",
	      r ? (r->msg == 2 ? "accept" : "reject") : "none", r && r->n ? r->p[r->n - 1] : 0);
	/* 48 kHz joint stereo bitpool 2..53: accepted (on a channel with no refusal before it) */
	r = pa_fresh_config(SBC_48K_JOINT, 2, 53);
	CHECK(r && r->msg == 2 && r->n == 0, "18 validator: 48 kHz joint stereo bitpool 2..53 accepted");
	st = bt_status_line();
	CHECK(strstr(st, " a2dp=connected ") && st_field(st, "rate", 10) == 48000 && st_field(st, "bitpool", 10) == 53,
	      "18 validator: BT STATUS rate=48000 bitpool=53");
	CHECK(log_after("bt: a2dp: SBC configuration: 48000 Hz, joint, block length 16, subbands 8, allocation 1, bitpool 2..53", mark),
	      "18 validator: the log shows the 48 kHz configuration");
	/* the stream at 48 kHz: the player opens at 48000 Hz and the delay report says 1126 (112.6 ms) */
	r = pa_seid_call(0x06);
	CHECK(r && r->msg == 2 && pa_media_channel(), "18 validator: Open and the media channel at 48 kHz");
	CHECK(pa_start(48000, 0), "18 validator: Start accepted at 48 kHz");
	mp.on = 0;
	run_ms(50);
	CHECK(audio_src && audio_src->rate == 48000 && bt_host_streaming() && ph.delay_n == 1 && ph.delay == 1126,
	      "18 validator: the player has the source at 48000 Hz, the delay report says %u (1126 expected)", ph.delay);
	if (verbose)
		log_dump(0);
}

/* ---- test 19: the PCM out is bit exact with the stage 3 decode of the same clip ---- */

/* the reference: the clip decoded frame by frame, looping, as test/host_sbc.c does */
#define REF_FRAMES 1500U		/* 128 PCM frames each */
static int16_t ref_pcm[2 * 128 * REF_FRAMES];

static void ref_decode(uint32_t frames)
{
	struct sbc_dec *d = malloc(sbc_dec_size());
	uint32_t i, nf;

	sbc_dec_init(d);
	for (i = 0; i < frames; i++)
		sbc_decode(d, sbc_clip_a441j53 + (i % CLIP_FRAMES) * CLIP_FLEN, CLIP_FLEN, ref_pcm + 2 * 128 * i, &nf);
	free(d);
}

static int16_t rec_pcm[2 * 44100 * 6];

/* arg: the player's lead in (us): 0, or 250000 (the amplifier's wake up) */
static void t_a2dp_exact(void *arg)
{
	uint32_t lead_us = *(uint32_t *)arg, lead = 0, zlead = 0, i, k, w, cmp = 0, whole, ops;
	uint32_t d_ms = 0, d_tenth = 0, held = 0;
	const char *st;
	char what[64], line[160];
	long at;

	snprintf(what, sizeof(what), "19 exact (lead in %u ms)", lead_us / 1000U);
	if (!a2dp_boot_link(0, 0, 0) || !pa_signalling() || !pa_open_stream(SBC_44K_JOINT, 2, 53)) {
		CHECK(0, "%s: no stream", what);
		return;
	}
	pl.rec = rec_pcm;
	pl.rec_max = sizeof(rec_pcm) / 4U;
	pl.lead_us = lead_us;
	CHECK(pa_start(44100, 0), "%s: Start accepted", what);
	run_ms(3500);
	mp.on = 0;
	st = a2dp_line();
	ops = (uint32_t)(st_field(st, "inserts", 10) + st_field(st, "drops", 10));
	printf("INFO %s: %s\n", what, st);
	ref_decode(REF_FRAMES);
	/* the sink wrote silence while it buffered, then the first decoded frame, faded in; the clip starts with a few
	 * zero samples (zlead), so the first sample that is not zero comes zlead frames into that frame */
	while (lead < pl.rec_n && !rec_pcm[2 * lead] && !rec_pcm[2 * lead + 1])
		lead++;
	while (zlead < 128 && !ref_pcm[2 * zlead] && !ref_pcm[2 * zlead + 1])
		zlead++;
	CHECK(pl.rec_n > 100000 && lead < pl.rec_n,
	      "%s: the player collected %lu frames, the first sample that is not silence is frame %u", what, UL(pl.rec_n), lead);
	CHECK(st_field(st, "packets", 10) == mp.sent && st_field(st, "lost", 10) == 0 && st_field(st, "underruns", 10) == 0,
	      "%s: %u packets in, none lost, no sink underrun", what, mp.sent);
	/* with packets exactly on time (a clock without drift) the rate controller should have nothing to do */
	if (lead_us)
		CHECK(ops == 0, "%s: the rate controller inserted and dropped nothing in 3.5 s (ppm %ld..%ld)", what,
		      (long)st_field(st, "ppmmin", 10), (long)st_field(st, "ppmmax", 10));
	else
		XFAIL(ops == 0, "rate controller: ppm is not 0 with on time packets",
		      "%s: the rate controller inserted and dropped nothing in 3.5 s: inserts+drops %u, ppm %ld..%ld "
		      "(stage 3's own limit: 20 ops in 60 s, 30 ppm)", what, ops, (long)st_field(st, "ppmmin", 10),
		      (long)st_field(st, "ppmmax", 10));
	/* the delay report follows the level held (plan 20 M5.4): the target's at the start; the lead in leaves more
	 * queued at the first pull, that level is held and a second report gives it (DAC ring 464 in 0.1 ms) */
	at = log_find("bt: a2dp: delay report ", 0);
	if (at >= 0) {
		log_line(at, line, sizeof(line));
		if (sscanf(line, "bt: a2dp: delay report %u.%u ms sent (00): level held %u us", &d_ms, &d_tenth, &held) != 3)
			held = 0;
	}
	if (lead_us)
		CHECK(ph.delay_n == 2 && held > A2DP_TARGET_MS * 1000U + 1000U && held <= A2DP_HOLD_MAX_MS * 1000U &&
		      ph.delay == held / 100U + AUDIO_RING_BLOCKS * AUDIO_BLOCK_FRAMES * 10000U / 44100U &&
		      d_ms * 10U + d_tenth == ph.delay && log_find("bt: a2dp: delay report ", (uint32_t)at + 1U) < 0,
		      "%s: two delay reports, the second %u (0.1 ms) for the level held, %u us (log: %s)", what, ph.delay, held,
		      at >= 0 ? line : "none");
	else
		CHECK(ph.delay_n == 1 && ph.delay == 1164 && at < 0,
		      "%s: one delay report, 1164 (the target held: %u reports, last %u)", what, ph.delay_n, ph.delay);
	/* the output against the reference. Anchor: the 128 frames from the fourth frame on (past the fade in), found
	 * anywhere in the reference (with a lead in the oldest frames were trimmed from the queue before the first
	 * pull, so the stream starts later in the clip); then the run of equal frames from there */
	w = lead + 384;
	k = (uint32_t)-1;
	if (w + 128 < pl.rec_n)
		for (i = 0; i + 128 <= REF_FRAMES * 128U; i++)
			if (!memcmp(rec_pcm + 2 * w, ref_pcm + 2 * i, 128 * 4)) {
				k = i;
				break;
			}
	if (k != (uint32_t)-1) {
		cmp = 0;
		while (w + cmp < pl.rec_n && k + cmp < REF_FRAMES * 128U &&
		       !memcmp(rec_pcm + 2 * (w + cmp), ref_pcm + 2 * (k + cmp), 4))
			cmp++;
	}
	CHECK(k != (uint32_t)-1, "%s: the output is found in the reference decode of the clip (output frame %u = reference frame %u)",
	      what, w, k);
	whole = (uint32_t)pl.rec_n - w;
	if (whole > REF_FRAMES * 128U - k)
		whole = REF_FRAMES * 128U - k;
	if (!ops)
		CHECK(k != (uint32_t)-1 && cmp == whole && cmp > 100000,
		      "%s: PCM out equals the stage 3 decode of the clip sample for sample: %u frames (%u.%03u s), to the end of the run",
		      what, cmp, cmp / 44100U, cmp % 44100U * 1000U / 44100U);
	else
		CHECK(k != (uint32_t)-1 && cmp > 44100 && cmp < whole,
		      "%s: PCM out equals the stage 3 decode sample for sample for %u frames (%u.%03u s of %u), up to the controller's first "
		      "inserted sample", what, cmp, cmp / 44100U, cmp % 44100U * 1000U / 44100U, whole);
	if (!lead_us)
		CHECK(k == zlead + 384U, "%s: the output starts with the first frame of the stream (anchor at reference frame %u, %u expected)",
		      what, k, zlead + 384U);
	if (verbose)
		log_dump(0);
}

/* ---- test 20: no packet lost over a 60 ms main loop gap (4 KiB receive ring) ---- */

static void t_a2dp_gap(void *arg)
{
	const char *st;
	unsigned long peak, drops, lost0;
	uint32_t sent;

	(void)arg;
	if (!a2dp_boot_link(0, 0, 0) || !pa_signalling() || !pa_open_stream(SBC_44K_JOINT, 2, 53) || !pa_start(44100, 0)) {
		CHECK(0, "20 gap: no stream");
		return;
	}
	run_ms(1500);
	st = bt_status_line();
	CHECK(st_field(st, "drops", 10) == 0 && a2dp_field("lost") == 0, "20 gap: a clean stream before the gap (ring drops %lu, lost %lu)",
	      st_field(st, "drops", 10), a2dp_field("lost"));
	/* 60 ms: the phone keeps sending, nothing runs on the unit (no main loop, no BTstack pass, no IRQ, no timers) */
	sent = mp.sent;
	gap_ms(60);
	st = bt_status_line();
	peak = st_field(st, "ring", 10);
	printf("INFO 20 gap: %u packets arrived during the gap, ring peak %lu of %u\n", mp.sent - sent, peak, BT_RING_BYTES);
	CHECK(mp.sent - sent >= 6 && mp.sent - sent <= 8, "20 gap: the phone sent %u packets in 60 ms", mp.sent - sent);
	run_ms(500);
	st = bt_status_line();
	peak = st_field(st, "ring", 10);
	drops = st_field(st, "drops", 10);
	CHECK(drops == 0 && peak >= 6U * 374U && peak <= BT_RING_BYTES,
	      "20 gap: the ring took the burst: peak %lu of %u bytes, drops %lu", peak, BT_RING_BYTES, drops);
	CHECK(a2dp_field("lost") == 0 && a2dp_field("bad") == 0 && a2dp_field("packets") == mp.sent,
	      "20 gap: lost %lu, bad %lu, every packet (%u) reached the sink (%lu)", a2dp_field("lost"), a2dp_field("bad"), mp.sent,
	      a2dp_field("packets"));
	CHECK(a2dp_field("underruns") == 0 && a2dp_field("overruns") == 0,
	      "20 gap: the sink did not run dry (underruns %lu) or overflow (%lu)", a2dp_field("underruns"), a2dp_field("overruns"));
	num("a2dp_gap60_ring_peak", peak);
	/* where the 4 KiB ring ends: 80 ms still fits, 120 ms does not, and what the ring drops shows as lost packets by RTP
	 * sequence number */
	gap_ms(80);
	run_ms(300);
	st = bt_status_line();
	CHECK(st_field(st, "drops", 10) == 0 && a2dp_field("lost") == 0, "20 gap: an 80 ms gap still fits (ring peak %lu, drops %lu, lost %lu)",
	      st_field(st, "ring", 10), st_field(st, "drops", 10), a2dp_field("lost"));
	lost0 = a2dp_field("lost");
	gap_ms(120);
	run_ms(300);
	st = bt_status_line();
	drops = st_field(st, "drops", 10);
	printf("INFO 20 gap: a 120 ms gap: ring drops %lu, lost by sequence %lu\n", drops, a2dp_field("lost"));
	num("a2dp_gap120_ring_drops", drops);
	CHECK(drops > 0 && a2dp_field("lost") - lost0 == drops,
	      "20 gap: a 120 ms gap overflows the ring (drops %lu) and the sink counts every one as lost (%lu)", drops, a2dp_field("lost") - lost0);
	if (verbose)
		log_dump(0);
}

/* ---- test 21: every way a stream can stop ---- */

enum stop_path { SP_SUSPEND, SP_CLOSE, SP_ABORT, SP_SIGNALLING, SP_LINK, SP_BT_OFF, SP_POWER_OFF };
static const char *const stop_names[] = { "suspend", "close", "abort", "signalling released", "link down", "BT OFF",
					  "power off" };

static int cond_hold_off(void) { return pl.media_hold_off > 0; }

/* arg: enum stop_path. Each path in a boot of its own: a stream plays, it stops that way, and then what must be freed is
 * freed: audio_stop called when it must be (paths that end the source by themselves must not call it), the sink
 * closed, the player's ring freed, the display hold released BT_A2DP_HOLD_MS after the sink closed, the heaps
 * back to what they were before the stream */
static void t_a2dp_stop(void *arg)
{
	enum stop_path sp = *(enum stop_path *)arg;
	const char *n = stop_names[sp];
	struct snap pre, idle, link, mid, post;
	const struct pa_rsp *r;
	uint32_t t_closed, t_hold, mark_stops, radio_off_path = sp == SP_BT_OFF || sp == SP_POWER_OFF;
	long t;

	if (!a2dp_boot_link(&pre, &idle, &link) || !pa_signalling()) {
		CHECK(0, "21 stop (%s): no AVDTP signalling", n);
		return;
	}
	if (!pa_open_stream(SBC_44K_JOINT, 2, 53) || !pa_start(44100, 0)) {
		CHECK(0, "21 stop (%s): no stream", n);
		return;
	}
	run_ms(1500);
	snap_take(&mid);
	CHECK(bt_host_streaming() && audio_src && pl.ring && pl.media_hold_on == 1,
	      "21 stop (%s): a stream plays, the display is held, the player has its ring", n);
	CHECK(mid.g.used > link.g.used + 20000, "21 stop (%s): the sink and the ring are on the heap (%u bytes more)", n,
	      mid.g.used - link.g.used);
	num("a2dp_bts_heap_used_streaming", mid.ps.heap_used);
	mark_stops = pl.stop_calls;
	switch (sp) {
	case SP_SUSPEND:
		mp.on = 0;
		r = pa_seid_call(0x09);
		CHECK(r && r->msg == 2, "21 stop (%s): Suspend accepted", n);
		t = run_until(cond_pl_ended, 1500);
		CHECK(t >= 0, "21 stop (%s): the source ended by itself (%ld ms)", n, t);
		break;
	case SP_CLOSE:
		mp.on = 0;
		r = pa_seid_call(0x08);
		CHECK(r && r->msg == 2, "21 stop (%s): Close accepted", n);
		pa_disconnect(1);
		t = run_until(cond_pl_ended, 1500);
		CHECK(t >= 0, "21 stop (%s): the source ended by itself (%ld ms)", n, t);
		break;
	case SP_ABORT:
		mp.on = 0;
		r = pa_seid_call(0x0A);
		CHECK(r && r->msg == 2, "21 stop (%s): Abort accepted", n);
		pa_disconnect(1);
		t = run_until(cond_pl_ended, 1500);
		CHECK(t >= 0, "21 stop (%s): the source ended by itself (%ld ms)", n, t);
		break;
	case SP_SIGNALLING:
		pa_disconnect(0);			/* the phone drops the signalling channel, the media channel stays */
		run_ms(50);
		break;
	case SP_LINK:
		cp_disconnect(0x13);
		run_ms(50);
		break;
	case SP_BT_OFF:
		bt_cmd("OFF");
		break;
	case SP_POWER_OFF:
		bt_stop("power off");
		break;
	}
	mp.on = 0;
	CHECK(!bt_host_streaming() && !audio_src && !pl.ring, "21 stop (%s): the sink is closed, the player stopped, its ring freed", n);
	t_closed = uptime_ms();
	if (sp <= SP_ABORT)
		CHECK(pl.stop_calls == mark_stops && pl.ends == 1,
		      "21 stop (%s): the source ended itself, audio_stop not called (%u calls)", n, pl.stop_calls - mark_stops);
	else
		CHECK(pl.stop_calls == mark_stops + 1 && pl.stops == 1 && pl.ends == 0,
		      "21 stop (%s): audio_stop called once and it stopped the stream (calls %u)", n, pl.stop_calls - mark_stops);
	CHECK(log_has("bt: a2dp: stream over"), "21 stop (%s): the log says stream over", n);
	CHECK(!radio_off_path ? strcmp(av_state(), "streaming") != 0 : bt_host_state() == BT_ST_OFF,
	      "21 stop (%s): not streaming any more (%s)", n, radio_off_path ? "radio off" : av_state());
	/* the display hold: released BT_A2DP_HOLD_MS after the sink closed, not before */
	run_ms(4000);
	CHECK(pl.media_hold_off == 0, "21 stop (%s): 4 s after the sink closed the hold is still on", n);
	t = run_until(cond_hold_off, 2000);
	t_hold = uptime_ms() - t_closed;
	CHECK(t >= 0 && pl.media_hold_off == 1 && pl.media_hold_on == 1 && t_hold >= BT_A2DP_HOLD_MS && t_hold <= BT_A2DP_HOLD_MS + 300,
	      "21 stop (%s): the hold was released (media_hold(0) once) %u ms after the sink closed (BT_A2DP_HOLD_MS %u)", n,
	      t_hold, BT_A2DP_HOLD_MS);
	/* the heaps */
	if (!radio_off_path && sp != SP_LINK)
		cp_disconnect(0x13);			/* then the link goes too: everything back to the idle radio */
	run_ms(500);
	snap_take(&post);
	if (radio_off_path) {
		CHECK(post.g.used == pre.g.used && post.g.used_blocks == pre.g.used_blocks && post.hs.heap_used == 0 && post.ps.heap_used == 0,
		      "21 stop (%s): radio off: global heap %u (before the radio %u), controller heap %lu, BTstack heap %lu",
		      n, post.g.used, pre.g.used, UL(post.hs.heap_used), UL(post.ps.heap_used));
	} else {
		CHECK(post.g.used == idle.g.used && post.g.used_blocks == idle.g.used_blocks,
		      "21 stop (%s): the global heap is back to its value with the radio on and no link (%u, was %u)", n, post.g.used, idle.g.used);
		CHECK(post.ps.heap_used == idle.ps.heap_used,
		      "21 stop (%s): BTstack's heap is back to its value with no link (%lu, was %lu)", n, UL(post.ps.heap_used), UL(idle.ps.heap_used));
		CHECK(!strcmp(av_state(), "off"), "21 stop (%s): a2dp=off after the link is gone (%s)", n, av_state());
	}
	CHECK(gheap.bad_frees == 0 && heap_check(&gheap) == 0, "21 stop (%s): the heap is consistent, no bad free", n);
	if (verbose)
		log_dump(0);
}

/* ---- test 22: 20 streams in one session, then 20 over reconnects: the heaps stay level ---- */

static void t_a2dp_streams(void *arg)
{
	struct snap pre, idle, link, sig, now;
	struct bt_port_stats ps;
	uint32_t i, bad_g = 0, bad_b = 0, bad_ok = 0, ms, played = 0, g_max = 0, closed = 0;
	const struct pa_rsp *r;
	unsigned long bb, bts, last_packets = 0, lost = 0, bad = 0;
	uint32_t mark_streams;

	(void)arg;
	if (!a2dp_boot_link(&pre, &idle, &link) || !pa_signalling()) {
		CHECK(0, "22 streams: no AVDTP signalling");
		return;
	}
	snap_take(&sig);
	/* A: 20 streams on one signalling channel; even ones end with Suspend (the queue plays out) then Close, odd ones with Close */
	for (i = 0; i < 20; i++) {
		if (!pa_open_stream(SBC_44K_JOINT, 2, 53) || !pa_start(44100, i * 7U)) {
			bad_ok++;
			break;
		}
		run_ms(300 + 37U * (i % 5U));
		played += bt_host_streaming() && audio_src ? 1 : 0;
		last_packets = a2dp_field("packets");
		lost += a2dp_field("lost");
		bad += a2dp_field("bad");
		mp.on = 0;
		if (!(i & 1)) {
			r = pa_seid_call(0x09);
			bad_ok += !(r && r->msg == 2);
			run_until(cond_sink_closed, 1500);
			closed += !bt_host_streaming();
		}
		r = pa_seid_call(0x08);
		bad_ok += !(r && r->msg == 2);
		pa_disconnect(1);
		run_until(cond_pa_media_closed, 300);
		run_until(cond_sink_closed, 1500);
		closed += !bt_host_streaming();
		run_ms(50);
		snap_take(&now);
		if (now.g.used != sig.g.used || now.g.used_blocks != sig.g.used_blocks)
			bad_g++;
		if (now.ps.heap_used != sig.ps.heap_used)
			bad_b++;
		if (now.g.used > g_max)
			g_max = now.g.used;
	}
	CHECK(!bad_ok && played == 20, "22 streams: 20 streams on one signalling channel all opened, played and closed cleanly (%u problems, %u played)",
	      bad_ok, played);
	CHECK(bad_g == 0 && bad_b == 0 && closed == 30,
	      "22 streams: after every stream the global heap (%u times off) and BTstack's heap (%u off) are back to the value before the first stream; sinks closed %u of 30",
	      bad_g, bad_b, closed);
	CHECK(pl.plays == 20 && pl.media_hold_on == 1 && lost == 0 && bad == 0,
	      "22 streams: 20 players opened (%u), one display hold throughout (%u), lost %lu, bad %lu (last stream: %lu packets)",
	      pl.plays, pl.media_hold_on, lost, bad, last_packets);
	run_ms(5300);
	CHECK(pl.media_hold_off == 1, "22 streams: the hold went 5 s after the last one (%u)", pl.media_hold_off);
	CHECK(a2dp_field("streams") == 20, "22 streams: @@A2DP counts 20 streams (%lu)", a2dp_field("streams"));

	/* B: 20 streams over reconnects: the link drops mid stream (even) or after a Close (odd), the phone comes back with the stored key */
	mark_streams = pl.plays;
	bad_g = bad_b = bad_ok = 0;
	for (i = 0; i < 20; i++) {
		mp.on = 0;
		if (cp.up)
			cp_disconnect(0x13);
		run_ms(200);
		if (!a2dp_reconnect() || !pa_signalling() || !pa_open_stream(SBC_44K_JOINT, 2, 53) || !pa_start(44100, 0)) {
			bad_ok++;
			break;
		}
		run_ms(250);
		if (i & 1) {
			mp.on = 0;
			pa_seid_call(0x08);
			pa_disconnect(1);
			run_until(cond_sink_closed, 1500);
		} else {
			cp_disconnect(i % 4 ? 0x13 : 0x08);
			mp.on = 0;
			run_ms(50);
		}
		bad_ok += bt_host_streaming();
		if (!cp.up)
			run_ms(200);
		else {
			cp_disconnect(0x13);
			run_ms(200);
		}
		snap_take(&now);
		if (now.g.used != idle.g.used || now.g.used_blocks != idle.g.used_blocks)
			bad_g++;
		if (now.ps.heap_used != idle.ps.heap_used)
			bad_b++;
	}
	CHECK(!bad_ok && pl.plays - mark_streams == 20, "22 streams: 20 streams over reconnects (%u players opened, %u problems)",
	      pl.plays - mark_streams, bad_ok);
	CHECK(bad_g == 0 && bad_b == 0,
	      "22 streams: after every reconnect cycle the global heap (%u off) and BTstack's heap (%u off) are back to the value with no link", bad_g, bad_b);
	status_peaks(&bb, &bts);
	bt_port_get_stats(&ps);
	ms = ps.heap_size;
	printf("INFO 22 streams: BTstack heap peak %lu of %u bytes; controller heap peak %lu; global heap used peak between streams %u\n", bts, ms, bb,
	       g_max);
	num("a2dp_20streams_bts_heap_peak", bts);
	num("a2dp_20streams_bts_heap_size", ms);
	num("a2dp_20streams_bb_heap_peak", bb);
	CHECK(bts < ms, "22 streams: BTstack's private heap (%u bytes) never ran out: peak %lu", ms, bts);
	CHECK(ps.heap_fails == 0 && gheap.bad_frees == 0 && gheap.fails == 0,
	      "22 streams: no allocation failure in BTstack's heap (%lu) or the global heap (%u), no bad free", UL(ps.heap_fails), gheap.fails);
	if (verbose)
		log_dump(0);
}

/* ---- test 23: tones and beeps while streaming (stage 4 D6) ----
 *
 * app/audiocmd.c itself is linked (the command words TONE, BEEP and AUDIO); the player calls it would make are
 * counted by stand ins. Not linked: app/commands.c, so "@@PLAY err streaming" and "@@SBCPLAY err busy" (same
 * guard, bt_host_streaming) are not tested here */

static uint32_t tone_calls, beep_calls, beep_last, beep_fx;
int audio_tone(uint32_t hz, uint32_t ms, uint32_t rate, uint32_t amp)
{
	(void)hz;
	(void)ms;
	(void)rate;
	(void)amp;
	tone_calls++;
	return -1;
}
int audio_beep(uint32_t n)
{
	beep_last = n;
	beep_calls++;
	if (n >= 8) {			/* the sound effects (plan 16 D7) play; the others stay "failed" */
		beep_fx++;
		return 0;
	}
	return -1;
}
uint32_t audio_volume(void) { return 10; }
void audio_set_volume(uint32_t v) { (void)v; }
void audio_set_pa_pin(uint32_t p) { (void)p; }
void audio_dump(const char *why) { (void)why; }
const char *audio_state_name(uint32_t s) { (void)s; return "idle"; }
void voice_boot(void) { }
const struct voice_index *voice_index(void) { static struct voice_index vi; return &vi; }
uint32_t voice_addr(uint32_t n) { (void)n; return 0; }
const char *voice_sum_state(void) { return "none"; }
/* plan 15: the stock sound list (voicefmt.c is linked) */
const struct voice_sounds *voice_sounds(void)
{
	static struct voice_sounds sl;

	if (!sl.n)
		voicefmt_stock(&sl);
	return &sl;
}
uint32_t voice_entry_size(uint32_t e) { (void)e; return 0; }
int voice_sound_name(uint32_t n, char *out) { snprintf(out, 16, "stock %u", (unsigned)n); return 0; }	/* as voice.c's stock names */
/* plan 12 (case 56): a stand in for a VOICE prompt: 22,050 Hz mono silence for about 30 s, MP3_SRC_HEAP of heap
 * while it plays (the mono MP3 decoder, plan 18), refused only by memory (voice.c since plan 18); off unless
 * voice_ok */
static uint32_t voice_ok, voice_calls, voice_last;
static struct {
	struct audio_source src;
	void *dec;
	uint32_t left;
} fv;
static int fv_open(struct audio_source *s)
{
	(void)s;
	fv.dec = mem_alloc(MP3_SRC_HEAP - 8U);
	fv.left = 22050U * 30U;
	return fv.dec ? 0 : -1;
}
static int32_t fv_fill(struct audio_source *s, int16_t *buf, uint32_t frames)
{
	(void)s;
	if (!fv.left)
		return AUDIO_FILL_END;
	if (frames > fv.left)
		frames = fv.left;
	memset(buf, 0, frames * 2U);
	fv.left -= frames;
	return (int32_t)frames;
}
static void fv_close(struct audio_source *s)
{
	(void)s;
	mem_free(fv.dec);
	fv.dec = 0;
}
int voice_play(uint32_t n)
{
	voice_calls++;
	voice_last = n;
	if (!voice_ok)
		return -1;
	fv.src.name = "voice";
	fv.src.rate = 22050;
	fv.src.channels = 1;
	fv.src.open = fv_open;
	fv.src.fill = fv_fill;
	fv.src.close = fv_close;
	return audio_play_source(&fv.src) ? -3 : 0;
}
int voice_ring(uint32_t n)
{
	return voice_play(n);
}
int voice_bench(uint32_t n, uint32_t f) { (void)n; (void)f; return -1; }
const struct mp3_src *voice_source(void) { return 0; }
const struct mp3_src *voice_bench_result(void) { return 0; }

static void t_a2dp_tones(void *arg)
{
	struct cmd c;
	uint32_t m;
	long at;

	(void)arg;
	if (!a2dp_boot_link(0, 0, 0) || !pa_signalling() || !pa_open_stream(SBC_44K_JOINT, 2, 53)) {
		CHECK(0, "23 tones: no stream");
		return;
	}
	/* not streaming yet (a2dp=open): the commands go through to the player */
	memset(&c, 0, sizeof(c));
	c.type = CMD_TONE;
	c.value = 440;
	c.value2 = 100;
	m = log_len;
	audio_cmd(&c);
	CHECK(tone_calls == 1 && log_after("@@TONE err start", m), "23 tones: a stream that is open but not started: TONE reaches the player (calls %u)", tone_calls);
	CHECK(pa_start(44100, 0), "23 tones: Start accepted");
	run_ms(300);
	CHECK(bt_host_streaming(), "23 tones: streaming");
	m = log_len;
	audio_cmd(&c);
	logbuf[log_len] = 0;
	CHECK(log_after("@@TONE err streaming\n", m) && tone_calls == 1,
	      "23 tones: while streaming TONE answers @@TONE err streaming and does not reach the player (calls %u)", tone_calls);
	memset(&c, 0, sizeof(c));
	c.type = CMD_BEEP;
	c.value = 3;
	m = log_len;
	audio_cmd(&c);
	logbuf[log_len] = 0;
	CHECK(log_after("@@BEEP err streaming n=3\n", m) && beep_calls == 0,
	      "23 tones: while streaming BEEP 3 answers @@BEEP err streaming n=3 and does not reach the player (calls %u)", beep_calls);
	c.value = 99;
	m = log_len;
	audio_cmd(&c);
	logbuf[log_len] = 0;
	CHECK(log_after("@@BEEP err n=99 count=12\n", m), "23 tones: a bad beep number is still reported as such while streaming");
	CHECK(bt_host_streaming() && audio_src && pl.stops == 0, "23 tones: the stream was not cut");
	/* AUDIO: the @@A2DP line comes before the @@AUDIO line */
	memset(&c, 0, sizeof(c));
	c.type = CMD_AUDIO;
	m = log_len;
	audio_cmd(&c);
	logbuf[log_len] = 0;
	at = log_find("@@A2DP a2dp=streaming", m);
	CHECK(at >= 0 && log_find("@@AUDIO ", m) > at && log_find("@@MP3 ", m) < at,
	      "23 tones: @@TBX AUDIO prints @@MP3, @@A2DP a2dp=streaming and @@AUDIO in that order");
	/* after the stream: they work again */
	mp.on = 0;
	pa_seid_call(0x09);
	run_until(cond_pl_ended, 1500);
	run_ms(100);
	memset(&c, 0, sizeof(c));
	c.type = CMD_BEEP;
	c.value = 1;
	m = log_len;
	audio_cmd(&c);
	CHECK(beep_calls == 1 && log_after("@@BEEP err start n=1", m), "23 tones: after the stream BEEP reaches the player again (calls %u)", beep_calls);
	if (verbose)
		log_dump(0);
}

/* ---- test 24: a stream and an LE link (nRF Connect on the phone, say) at the same time ---- */

static void t_a2dp_le(void *arg)
{
	struct bt_port_stats ps;
	const char *st;
	unsigned long bb, bts;

	(void)arg;
	if (!a2dp_boot_link(0, 0, 0) || !pa_signalling() || !pa_open_stream(SBC_44K_JOINT, 2, 53) || !pa_start(44100, 0)) {
		CHECK(0, "24 LE: no stream");
		return;
	}
	run_ms(500);
	lp_connect();
	run_until(cond_lp_up, 500);
	run_ms(100);
	lp_att_read_by_type_name();
	run_until(cond_att, 500);
	/* (LE pairing with the stream up: case 59; the stall after the first LE_Rand noted here before was the fake
	 * phone's, see case 60) */
	run_ms(1500);
	st = bt_status_line();
	CHECK(bt_port_links() == 2 && bt_host_streaming() && strstr(st, " a2dp=streaming "),
	      "24 LE: a classic stream and an LE link (connected, ATT read) at once: %lu links, a2dp %s", UL(bt_port_links()), av_state());
	CHECK(lp.att_got >= 1 && lp.att[0] == 0x09, "24 LE: the LE link reads the device name while the stream plays (ATT answers %u)",
	      lp.att_got);
	CHECK(a2dp_field("lost") == 0 && a2dp_field("bad") == 0 && a2dp_field("underruns") == 0 && a2dp_field("packets") == mp.sent,
	      "24 LE: the stream is clean (lost %lu, bad %lu, underruns %lu, %lu of %u packets)", a2dp_field("lost"), a2dp_field("bad"),
	      a2dp_field("underruns"), a2dp_field("packets"), mp.sent);
	bt_port_get_stats(&ps);
	status_peaks(&bb, &bts);
	CHECK(ps.heap_fails == 0 && st_field(st, "drops", 10) == 0,
	      "24 LE: BTstack's heap peak %lu of %u bytes, no failed allocation (%lu), no ring drop", bts, ps.heap_size, UL(ps.heap_fails));
	num("a2dp_with_le_bts_heap_peak", bts);
	num("a2dp_with_le_bb_heap_peak", bb);
	if (verbose)
		log_dump(0);
}

/* ---- test 26: the Pixel 8a's media packets (step 4.3, 2026-11-13) ---- */

/* The phone's A2DP offload encoder always put 5 frames of bitpool 53 (608 bytes) in a media packet and cut
 * it at the unit's MTU: with 380 (HCI_ACL_PAYLOAD_SIZE 384) two frames of every five were refused as "bad
 * frames in". The unit now offers 672 as the stock firmware does (bt/btstack_config.h). */
static void t_a2dp_pixel(void *arg)
{
	const char *st;

	(void)arg;
	if (!a2dp_boot_link(0, 0, 0) || !pa_signalling() || !pa_open_stream(SBC_44K_JOINT, 2, 53)) {
		CHECK(0, "26 pixel: no stream");
		return;
	}
	CHECK(ph.ch[1].unit_mtu >= 13U + 5U * CLIP_FLEN,
	      "26 pixel: the unit offers MTU %u on the media channel, room for 5 frames of 119 bytes (608)", ph.ch[1].unit_mtu);
	CHECK(ph.ch[1].unit_mtu == 672U, "26 pixel: the media channel MTU is the stock firmware's 672 (%u)", ph.ch[1].unit_mtu);
	mp_fpp = 5;
	CHECK(pa_start(44100, 0), "26 pixel: Start accepted");
	mp_fpp = 3;
	run_ms(3000);
	mp.on = 0;
	st = a2dp_line();
	printf("INFO 26 pixel: %s\n", st);
	CHECK(mp.sent > 200 && st_field(st, "packets", 10) == mp.sent,
	      "26 pixel: %u packets of 608 bytes sent, all reached the sink (%ld)", mp.sent, (long)st_field(st, "packets", 10));
	CHECK(st_field(st, "badin", 10) == 0 && st_field(st, "bad", 10) == 0 && st_field(st, "frag", 10) == 0 &&
	      st_field(st, "lost", 10) == 0,
	      "26 pixel: no frame refused, no bad or lost packet (badin %ld bad %ld lost %ld)", (long)st_field(st, "badin", 10),
	      (long)st_field(st, "bad", 10), (long)st_field(st, "lost", 10));
	CHECK(st_field(st, "underruns", 10) == 0, "26 pixel: no sink underrun (%ld)", (long)st_field(st, "underruns", 10));
	if (verbose)
		log_dump(0);
}

/* ---- test 25: the review changes of bt_host.c (BT HOLD OFF, a start while stopping, Reconfigure, flushes) ---- */

static const struct pa_rsp *pa_reconfig(uint8_t c0, uint8_t minbp, uint8_t maxbp)
{
	uint8_t b[10] = { (uint8_t)(ph.seid << 2), 0x07, 0x06, 0x00, 0x00, c0, SBC_B16_S8_L, minbp, maxbp };

	return pa_call(0x05, b, 9);
}

static void t_a2dp_review(void *arg)
{
	const struct pa_rsp *r;
	uint32_t m, f0, on0, s0;
	long at;
	const char *st;

	(void)arg;
	CHECK(cur_settings.music_anim == 0, "25 review: the default is the clock face (music_anim 0)");
	if (!a2dp_boot_link(0, 0, 0) || !pa_signalling() || !pa_open_stream(SBC_44K_JOINT, 2, 53) || !pa_start(44100, 0)) {
		CHECK(0, "25 review: no stream");
		return;
	}
	run_ms(500);
	/* BT HOLD OFF during a stream: the reply is the same, the hold stays until 5 s after the sink closed */
	m = log_len;
	s0 = settings_updates;
	bt_cmd("HOLD OFF");
	CHECK(cur_settings.music_anim == 1 && settings_updates == s0 + 1,
	      "25 review: BT HOLD OFF is a saved setting (music_anim %u, %u updates)", cur_settings.music_anim,
	      settings_updates - s0);
	CHECK(log_after("@@BT hold off", m) && pl.media_hold_off == 0 && bt_host_streaming(),
	      "25 review: BT HOLD OFF during a stream answers @@BT hold off and does not end the hold (media_hold(0) %u)", pl.media_hold_off);
	mp.on = 0;
	pa_seid_call(0x09);
	run_until(cond_sink_closed, 1500);
	run_ms(4000);
	CHECK(pl.media_hold_off == 0, "25 review: 4 s after that stream the hold is still on");
	run_ms(1300);
	CHECK(pl.media_hold_off == 1, "25 review: 5 s after the sink closed the hold ended (%u)", pl.media_hold_off);
	on0 = pl.media_hold_on;
	CHECK(pa_start(44100, 0), "25 review: the next Start is accepted");
	run_ms(300);
	CHECK(bt_host_streaming() && pl.media_hold_on == on0, "25 review: with BT HOLD OFF the next stream leaves the display alone (media_hold(1) %u more)",
	      pl.media_hold_on - on0);
	/* BT HOLD ON during a stream holds the display at once (it only frees memory) */
	m = log_len;
	bt_cmd("HOLD ON");
	CHECK(cur_settings.music_anim == 0 && log_after("@@BT hold on", m) && pl.media_hold_on == on0 + 1 &&
	      pl.media_hold_off == 1, "25 review: BT HOLD ON during a stream holds at once and is saved (%u more)",
	      pl.media_hold_on - on0);
	mp.on = 0;
	pa_seid_call(0x09);
	run_until(cond_sink_closed, 1500);
	/* BT HOLD ON, a stream, the sink closes, then BT HOLD OFF without a stream ends the hold at once */
	bt_cmd("HOLD ON");
	CHECK(pa_start(44100, 0), "25 review: Start accepted (hold on again)");
	run_ms(300);
	CHECK(pl.media_hold_on == on0 + 1, "25 review: BT HOLD ON: the stream holds the display again (%u)", pl.media_hold_on - on0);
	mp.on = 0;
	pa_seid_call(0x09);
	run_until(cond_sink_closed, 1500);
	run_ms(100);
	f0 = pl.media_hold_off;
	bt_cmd("HOLD OFF");
	CHECK(pl.media_hold_off == f0 + 1, "25 review: BT HOLD OFF with no stream ends the hold at once (%u)", pl.media_hold_off - f0);
	bt_cmd("HOLD ON");

	/* plan 21: MUSICDISP VIS (music_anim 2) holds the display like the clock face choice; the stream's
	 * start hands the sink's source to the visualiser (app/vis.c, which looks at the setting), its end
	 * takes it back; MUSICDISP asks the visualiser to look at the setting again; ANIM and BT HOLD OFF
	 * still let the mode run */
	on0 = pl.media_hold_on;
	m = log_len;
	f0 = pl.vis_updates;
	cmd_handle("@@TBX MUSICDISP VIS");
	CHECK(cur_settings.music_anim == MUSIC_VIS && log_after("@@MUSICDISP vis", m) && pl.vis_updates == f0 + 1,
	      "25 plan 21: MUSICDISP VIS is saved as 2, the visualiser told (%u)", pl.vis_updates - f0);
	s0 = pl.vis_starts;
	CHECK(pa_start(44100, 0), "25 plan 21: Start accepted with VIS chosen");
	run_ms(300);
	CHECK(pl.media_hold_on == on0 + 1 && pl.vis_starts == s0 + 1 && pl.vis_src == audio_src &&
	      audio_src && audio_src->rate == 44100, "25 plan 21: VIS holds the display (%u more), the stream's source goes to the "
	      "visualiser (%u)", pl.media_hold_on - on0, pl.vis_starts - s0);
	CHECK(!log_after("not built yet", m), "25 plan 21: no placeholder notice");
	f0 = pl.vis_stops;
	mp.on = 0;
	pa_seid_call(0x09);
	run_until(cond_sink_closed, 1500);
	CHECK(pl.vis_stops == f0 + 1 && !pl.vis_src, "25 plan 21: the stream closed: the visualiser stopped");
	run_ms(100);
	CHECK(pa_start(44100, 0), "25 plan 21: the next Start");
	run_ms(300);
	CHECK(pl.vis_starts == s0 + 2 && pl.vis_src == audio_src, "25 plan 21: the next stream starts it again");
	m = log_len;
	bt_cmd("HOLD ON");
	CHECK(cur_settings.music_anim == MUSIC_CLOCK && log_after("@@BT hold on", m),
	      "25 plan 21: BT HOLD ON after VIS: the clock face choice, answers on");
	cmd_handle("@@TBX MUSICDISP VIS");
	m = log_len;
	bt_cmd("HOLD OFF");
	CHECK(cur_settings.music_anim == MUSIC_ANIM && log_after("@@BT hold off", m),
	      "25 plan 21: BT HOLD OFF after VIS: the mode keeps running, answers off");
	bt_cmd("HOLD ON");
	mp.on = 0;
	pa_seid_call(0x09);
	run_until(cond_sink_closed, 1500);
	run_ms(100);
	f0 = pl.media_hold_off;
	cmd_handle("@@TBX MUSICDISP ANIM");
	CHECK(cur_settings.music_anim == MUSIC_ANIM && pl.media_hold_off == f0 + 1, "25 plan 21: MUSICDISP ANIM with no stream ends the hold at once");
	cmd_handle("@@TBX MUSICDISP CLOCK");
	CHECK(cur_settings.music_anim == MUSIC_CLOCK, "25 plan 21: MUSICDISP CLOCK");

	/* Reconfigure: checked in a2dp_event, BTstack does not run the validator for it */
	r = pa_reconfig(SBC_48K_JOINT, 2, 53);
	st = bt_status_line();
	CHECK(r && r->msg == 2 && st_field(st, "rate", 10) == 48000 && log_has("SBC configuration (again): 48000 Hz"),
	      "25 review: Reconfigure to 48 kHz accepted and logged (again), rate=%lu", st_field(st, "rate", 10));
	f0 = (uint32_t)a2dp_field("refused");
	m = log_len;
	r = pa_reconfig(SBC_44K_JOINT, 2, 64);
	st = bt_status_line();
	CHECK(r && r->msg == 2 && a2dp_field("refused") == f0 + 1 && st_field(st, "rate", 10) == 0 &&
	      log_after("bt: a2dp: configuration not playable: a start will be refused", m),
	      "25 review: Reconfigure with maximum bitpool 64: accepted by BTstack, not playable here: refused %lu, rate=%lu, logged",
	      a2dp_field("refused"), st_field(st, "rate", 10));
	m = log_len;
	on0 = pl.plays;
	r = pa_seid_call(0x07);
	run_ms(100);
	CHECK(r && r->msg == 2 && pl.plays == on0 && !bt_host_streaming() && log_after("bt: a2dp: stream started without a configuration", m),
	      "25 review: a Start after it is refused here (no sink, no player: plays %u), logged", pl.plays - on0);
	pa_seid_call(0x08);			/* Close; the phone drops the media channel */
	pa_disconnect(1);
	run_ms(200);
	r = pa_fresh_config(SBC_44K_JOINT, 2, 53);
	CHECK(r && r->msg == 2 && st_field(bt_status_line(), "rate", 10) == 44100, "25 review: a new configuration on a new channel plays again (rate 44100)");
	pa_disconnect(0);
	run_until(cond_pa_sig_closed, 300);
	run_ms(100);
	st = bt_status_line();
	CHECK(st_field(st, "rate", 10) == 0 && strstr(st, " a2dp=off "), "25 review: signalling released clears the rate (rate=%lu)", st_field(st, "rate", 10));

	/* flushes: the @@A2DP line makes none; BT STATUS none while streaming, one at least otherwise */
	CHECK(pa_signalling() && pa_open_stream(SBC_44K_JOINT, 2, 53) && pa_start(44100, 0), "25 review: a stream again");
	run_ms(300);
	f0 = log_flushes;
	a2dp_line();
	CHECK(log_flushes == f0, "25 review: bt_host_a2dp_reply does not flush (%u)", log_flushes - f0);
	f0 = log_flushes;
	bt_status_line();
	CHECK(log_flushes == f0 && bt_host_streaming(), "25 review: BT STATUS does not flush while streaming (%u)", log_flushes - f0);
	/* the speaker mode summary: two lines */
	m = log_len;
	bt_host_stream_line();
	logbuf[log_len] = 0;
	at = log_find("a2dp: streaming 44100 Hz bp 53, pkts", m);
	CHECK(at >= 0 && log_find("a2dp: radio ring peak", m) > at && log_find("host heap ", m) > at &&
	      log_find(" fails ", m) > at, "25 review: the speaker mode summary is two lines: the sink, then the radio (ring, host heap, fails)");
	mp.on = 0;
	pa_seid_call(0x09);
	run_until(cond_sink_closed, 1500);
	f0 = log_flushes;
	bt_status_line();
	CHECK(log_flushes > f0, "25 review: BT STATUS flushes when no stream plays (%u)", log_flushes - f0);

	/* a Start that arrives while BT OFF is running (the phone sends it as the Disconnect command arrives) */
	run_ms(6000);				/* the hold of that stream is over */
	on0 = pl.plays;
	f0 = pl.media_hold_on;
	{	/* the Start waits in the controller and comes up in the first pass of BT OFF's loop; the Disconnect is never answered */
		uint8_t a[1 + 8 + 3] = { 0xFF, (uint8_t)cp.handle, (uint8_t)(cp.handle >> 8 | 0x20), 7, 0, 3, 0,
					 (uint8_t)ph.ch[0].theirs, (uint8_t)(ph.ch[0].theirs >> 8), 0x90, 0x07,
					 (uint8_t)(ph.seid << 2) };

		host_hcictl_hold[0] = 0x0406;
		host_hcictl_inject(a, sizeof(a));
	}
	m = log_len;
	bt_cmd("OFF");
	host_hcictl_hold[0] = 0;
	CHECK(log_after("bt: a2dp: stream start ignored, the host is stopping", m) && !bt_host_streaming() && !audio_src && !pl.ring &&
	      pl.plays == on0 && bt_host_state() == BT_ST_OFF,
	      "25 review: a Start during BT OFF is ignored: no sink open, no player, the radio off (plays %u more)", pl.plays - on0);
	CHECK(pl.media_hold_on == f0, "25 review: and no display hold was taken for it (%u)", pl.media_hold_on - f0);
	if (verbose)
		log_dump(0);
}

/* ---- tests 27 to 35: Bluetooth stage 5, AVRCP (analysis/bt/10-stage5-plan.md 3.8) ----
 *
 * The phone's AVRCP peer (ar_*, above) against BTstack's AVRCP target and controller and bt_host.c's rc_* glue,
 * app/volume.c and app/audiocmd.c (VOLUME). The unit's volume is cur_settings.volume (0..100), the phone's
 * 0..127: a = (vol * 127 + 50) / 100 and vol = (v * 100 + 63) / 127 (drivers/a2dp.c).
 *   27  the phone connects: GetCapabilities lists 0x0D only, INTERIM carries our volume, BT STATUS and @@AVRCP
 *   28  the phone's volume: the guard at connect (D9), the mapping over 0..127, the quiet path, a burst of 50
 *       while a stream plays
 *   29  the echo guard, our changes told to the phone (registered or not, a burst), the phone's first change
 *       after a fine volume to the key step next to it
 *   30  pass through: PLAY, PAUSE, NEXT, PREV, a busy controller, REJECTED release, AVRCP down (rc=0c)
 *   31  a press without a response: AVRCP dropped after 1 s and reopened once, both when the phone and when the
 *       unit opened it
 *   32  the unit opens AVRCP 3 s after A2DP signalling (D1), once per A2DP connection; glare
 *   33  the phone's play status, GetPlayStatus while the sink plays and not
 *   34  BT OFF / ON three times: the phone's AVRCP is accepted every time (F9)
 *   35  20 AVRCP connect / disconnect cycles: the heaps come back; heap peaks with a stream and AVRCP up
 */

#define AVRCP_OF(v) (((v) * 127U + 50U) / 100U)
#define VOL_OF(v)   (((v) * 100U + 63U) / 127U)

static const char *avrcp_line(void)
{
	static char line[300];
	long at = (long)log_len;

	bt_host_a2dp_reply();
	logbuf[log_len] = 0;
	at = log_find("@@AVRCP", (uint32_t)at);
	if (at < 0)
		return "";
	log_line(at, line, sizeof(line));
	return line;
}

static unsigned long rc_field(const char *name) { return st_field(avrcp_line(), name, 10); }

/* the text after name= up to the next space */
static const char *line_word(const char *line, const char *name)
{
	static char w[24];
	char key[32];
	const char *p;
	uint32_t i;

	snprintf(key, sizeof(key), " %s=", name);
	p = strstr(line, key);
	w[0] = 0;
	if (p) {
		p += strlen(key);
		for (i = 0; i < sizeof(w) - 1 && p[i] && p[i] != ' '; i++)
			w[i] = p[i];
		w[i] = 0;
	}
	return w;
}

static uint32_t log_count(const char *needle, uint32_t from)
{
	const char *p;
	uint32_t n = 0;

	logbuf[log_len] = 0;
	for (p = logbuf + from; (p = strstr(p, needle)) != 0; p += strlen(needle))
		n++;
	return n;
}

static int cond_ar_p_open(void) { return ph.ch[CH_AVCTP_P].open; }
static int cond_ar_up(void) { return bt_host_avrcp_up(); }
static int cond_ar_down(void) { return !bt_host_avrcp_up(); }

/* the phone opens AVCTP; 1 when AVRCP is up and the first exchange (GetCapabilities, the playback status
 * registration) had time */
static int ar_phone_connect(void)
{
	ar_link_reset();
	pa_connect_psm(CH_AVCTP_P, PSM_AVCTP);
	run_until(cond_ar_p_open, 500);
	run_until(cond_ar_up, 500);
	run_ms(100);
	return bt_host_avrcp_up();
}

/* the phone closes the AVCTP channel that is open */
static void ar_drop(void)
{
	pa_disconnect(ph.ch[CH_AVCTP_P].open ? CH_AVCTP_P : CH_AVCTP_U);
	run_until(cond_ar_down, 500);
	run_ms(50);
}

static void host_volume(uint32_t v)
{
	struct cmd c;

	memset(&c, 0, sizeof(c));
	c.type = CMD_VOLUME;
	c.value = v;
	audio_cmd(&c);
}

static const char *ar_status_word(const char *name) { return line_word(bt_status_line(), name); }

/* ---- test 27: the phone connects AVRCP ---- */

static void t_avrcp_connect(void *arg)
{
	static const uint32_t vols[] = { 77, 100, 0, 1 };
	const struct ar_msg *m;
	uint32_t i, mark, a;
	int v;

	(void)arg;
	if (!a2dp_boot_link(0, 0, 0)) {
		CHECK(0, "27 avrcp: no classic link");
		return;
	}
	CHECK(!strcmp(ar_status_word("avrcp"), "off") && st_field(bt_status_line(), "vol", 10) == AVRCP_OF(cur_settings.volume),
	      "27 avrcp: before the phone connects BT STATUS says avrcp=off vol=%u (ours mapped: %s)", AVRCP_OF(cur_settings.volume),
	      ar_status_word("vol"));
	for (i = 0; i < NELEM(vols); i++) {
		cur_settings.volume = (uint8_t)vols[i];
		a = AVRCP_OF(vols[i]);
		mark = log_len;
		CHECK(ar_phone_connect(), "27 avrcp: volume %u: the phone opens AVCTP (PSM 0x17) and AVRCP is up", vols[i]);
		CHECK(!strcmp(ar_status_word("avrcp"), "up") && st_field(bt_status_line(), "vol", 10) == a,
		      "27 avrcp: volume %u: BT STATUS says avrcp=up vol=%u (%s)", vols[i], a, ar_status_word("vol"));
		CHECK(rc_field("conns") == i + 1 && log_after("bt: avrcp: connected (cid", mark) && log_after("by the phone", mark),
		      "27 avrcp: volume %u: @@AVRCP counts %lu connections; the log says connected by the phone", vols[i], rc_field("conns"));
		CHECK(ar.caps_asked == 1 + i && ar.play_regs == 1 + i,
		      "27 avrcp: volume %u: the unit asked for our capabilities (%u) and registered the playback status (%u)", vols[i],
		      ar.caps_asked, ar.play_regs);
		/* GetCapabilities (events): the volume change only */
		{
			static const uint8_t prm[1] = { 0x03 };

			m = ar_call(AVC_STATUS, 0x10, prm, 1);
		}
		CHECK(m && m->ctype == AVC_STABLE && m->n == 3 && m->p[0] == 0x03 && m->p[1] == 1 && m->p[2] == 0x0D,
		      "27 avrcp: volume %u: GetCapabilities lists one event, 0x0D (%s, %u bytes: %02x %02x %02x)", vols[i],
		      m ? "answered" : "no answer", m ? m->n : 0, m ? m->p[0] : 0, m ? m->p[1] : 0, m ? m->p[2] : 0);
		v = ar_register_vol();
		CHECK(v == (int)a, "27 avrcp: volume %u: the INTERIM of the volume registration carries ours mapped, %u (got %d)", vols[i], a, v);
		CHECK(ar.vi_n == 1 && ar.stray == 0, "27 avrcp: volume %u: one INTERIM, every response had the label of its command (%u stray)",
		      vols[i], ar.stray);
		ar.vi_n = 0;
		ar_drop();
		CHECK(!strcmp(ar_status_word("avrcp"), "off"), "27 avrcp: volume %u: the phone closes AVCTP, avrcp=off", vols[i]);
	}
	CHECK(gheap.bad_frees == 0 && heap_check(&gheap) == 0, "27 avrcp: the heap is consistent");
	if (verbose)
		log_dump(0);
}

/* ---- test 28: the phone's volume ---- */

static void t_avrcp_volume(void *arg)
{
	uint32_t i, bad = 0, bad_acc = 0, mark, t0, t1, n_lines, vc0, loud0, flush0, accepted = 0, k;
	unsigned long under0;
	int v;
	char want[40];
	long at;

	(void)arg;
	if (!a2dp_boot_link(0, 0, 0)) {
		CHECK(0, "28 volume: no classic link");
		return;
	}
	/* A: D9: the phone, registered, sets its own level within 2 s of the connect */
	CHECK(ar_phone_connect() && ar_register_vol() == (int)AVRCP_OF(30), "28 volume: connected, registered, INTERIM %u", AVRCP_OF(30));
	mark = log_len;
	t0 = uptime_ms();
	v = ar_set_vol(61);
	CHECK(v == (int)AVRCP_OF(30), "28 volume: D9: the first SetAbsoluteVolume (61) within 2 s of the connect is answered ACCEPTED with ours, %u (got %d)",
	      AVRCP_OF(30), v);
	CHECK(cur_settings.volume == 30 && rc_field("guard") == 1 && rc_field("sets") == 1,
	      "28 volume: D9: the unit's volume stays %u, guard counter %lu, sets %lu", cur_settings.volume, rc_field("guard"), rc_field("sets"));
	run_ms(400);
	CHECK(ar.vc_n == 1 && ar.vc_val == AVRCP_OF(30) && ar.vc_ms - t0 <= 320,
	      "28 volume: D9: a CHANGED with ours (%u) reached the phone %u ms later (CHANGED seen %u, value %u; limit about 300 ms)",
	      AVRCP_OF(30), ar.vc_ms - t0, ar.vc_n, ar.vc_val);
	CHECK(ar.stray == 0, "28 volume: D9: the ACCEPTED carried the SetAbsoluteVolume's label, the CHANGED the registration's (%u stray)", ar.stray);
	CHECK(log_after("at connect not applied", mark), "28 volume: D9: the log says the phone's volume at connect was not applied");
	CHECK(ar.vi_n == 2, "28 volume: the phone registered again after the CHANGED (INTERIM %u)", ar.vi_n);
	/* B: not registered: ACCEPTED with ours, no CHANGED */
	ar_drop();
	vc0 = ar.vc_n;
	CHECK(ar_phone_connect(), "28 volume: reconnected");
	v = ar_set_vol(61);
	run_ms(400);
	CHECK(v == (int)AVRCP_OF(30) && cur_settings.volume == 30 && ar.vc_n == vc0 && rc_field("guard") == 2,
	      "28 volume: D9, phone not registered: ACCEPTED with ours (%d), volume %u, no CHANGED (%u), guard %lu", v, cur_settings.volume,
	      ar.vc_n - vc0, rc_field("guard"));
	/* C: the first SetAbsoluteVolume later than 2 s after the connect is applied */
	ar_drop();
	CHECK(ar_phone_connect() && ar_register_vol() == (int)AVRCP_OF(30), "28 volume: reconnected and registered");
	run_ms(2100);
	vc0 = ar.vc_n;
	v = ar_set_vol(61);
	run_ms(400);
	CHECK(v == 61 && cur_settings.volume == VOL_OF(61) && rc_field("guard") == 2 && ar.vc_n == vc0,
	      "28 volume: a first SetAbsoluteVolume 2.1 s after the connect is applied: ACCEPTED 61 (%d), volume %u (want %u), guard %lu, no CHANGED",
	      v, cur_settings.volume, VOL_OF(61), rc_field("guard"));
	/* D: the whole range, the quiet path */
	loud0 = settings_loud;
	flush0 = log_flushes;
	mark = log_len;
	t0 = uptime_ms();
	for (i = 0; i < 128; i++) {
		v = ar_set_vol(i);
		bad_acc += v != (int)i;
		bad += cur_settings.volume != VOL_OF(i);
	}
	t1 = uptime_ms();
	CHECK(bad_acc == 0, "28 volume: SetAbsoluteVolume 0..127: every ACCEPTED carries the phone's own value (%u wrong)", bad_acc);
	CHECK(bad == 0, "28 volume: SetAbsoluteVolume 0..127: the unit's volume is (v * 100 + 63) / 127 every time (%u wrong)", bad);
	CHECK(ar.vc_n == vc0 && ar.stray == 0, "28 volume: no CHANGED went back to the phone (%u), no stray label (%u)", ar.vc_n - vc0, ar.stray);
	run_ms(700);
	n_lines = log_count("volume: ", mark);
	snprintf(want, sizeof(want), "volume: %u (phone)", VOL_OF(127));
	logbuf[log_len] = 0;
	CHECK(settings_loud == loud0 && log_find("settings", mark) < 0,
	      "28 volume: the quiet path: no loud settings update (%u), no settings line in the log", settings_loud - loud0);
	CHECK(n_lines >= 1 && n_lines <= (t1 - t0) / 500 + 2 && log_flushes == flush0,
	      "28 volume: %u short volume lines for %u updates in %u ms (at most one per 500 ms plus the last), no log flush (%u)", n_lines, 128U,
	      t1 - t0, log_flushes - flush0);
	at = log_find("volume: ", mark);
	for (k = 0; k + 1 < n_lines; k++)
		at = log_find("volume: ", (uint32_t)at + 8);
	{
		char line[80];

		if (at >= 0)
			log_line(at, line, sizeof(line));
		else
			line[0] = 0;
		CHECK(at >= 0 && strstr(line, want), "28 volume: the last value is always logged (%s)", line);
	}
	/* E: a burst of 50 while the sink plays */
	if (!pa_signalling() || !pa_open_stream(SBC_44K_JOINT, 2, 53) || !pa_start(44100, 0)) {
		CHECK(0, "28 volume: no stream for the burst");
		return;
	}
	run_ms(500);
	under0 = a2dp_field("underruns");
	flush0 = log_flushes;
	k = ar.nrx;
	vc0 = pl.late;
	mark = log_len;
	for (i = 0; i < 50; i++) {
		ar_set_vol_nowait((i * 37U + 5U) % 128U);
		run_ms(10);
	}
	run_ms(700);
	for (i = k; i < ar.nrx; i++)
		accepted += ar.rx[i % NELEM(ar.rx)].pdu == 0x50 && ar.rx[i % NELEM(ar.rx)].ctype == AVC_ACCEPTED;
	CHECK(accepted == 50 && ar.stray == 0, "28 volume: a burst of 50 updates at 100 a second: all 50 answered ACCEPTED (%u), no stray label (%u)", accepted, ar.stray);
	CHECK(cur_settings.volume == VOL_OF((49U * 37U + 5U) % 128U), "28 volume: the burst ended with the last value (%u, want %u)", cur_settings.volume,
	      VOL_OF((49U * 37U + 5U) % 128U));
	CHECK(bt_host_streaming() && a2dp_field("underruns") == under0 && pl.late == vc0 && log_flushes == flush0,
	      "28 volume: no player underrun (sink %lu, player late blocks %u) and no log flush (%u) during the burst",
	      a2dp_field("underruns") - under0, pl.late - vc0, log_flushes - flush0);
	CHECK(a2dp_field("lost") == 0 && a2dp_field("bad") == 0, "28 volume: the stream is clean (lost %lu, bad %lu)", a2dp_field("lost"), a2dp_field("bad"));
	CHECK(log_count("volume: ", mark) <= 4, "28 volume: the burst wrote few volume lines (%u)", log_count("volume: ", mark));
	if (verbose)
		log_dump(0);
}

/* ---- test 29: the echo guard and our changes told to the phone ---- */

static void t_avrcp_ours(void *arg)
{
	uint32_t vc0, e0, vi0, mark;
	int v;

	(void)arg;
	if (!a2dp_boot_link(0, 0, 0)) {
		CHECK(0, "29 ours: no classic link");
		return;
	}
	/* A: the echo guard */
	CHECK(ar_phone_connect() && ar_register_vol() == (int)AVRCP_OF(30), "29 ours: connected and registered");
	run_ms(2100);
	vc0 = ar.vc_n;
	host_volume(40);
	run_ms(100);
	CHECK(cur_settings.volume == 40 && ar.vc_n == vc0 + 1 && ar.vc_val == AVRCP_OF(40),
	      "29 ours: @@TBX VOLUME 40: the phone, registered, gets a CHANGED with %u (CHANGED %u, value %u)", AVRCP_OF(40), ar.vc_n - vc0, ar.vc_val);
	CHECK(ar.vi_n == 2, "29 ours: and registers again (INTERIM %u)", ar.vi_n);
	e0 = (uint32_t)rc_field("echo");
	v = ar_set_vol(AVRCP_OF(40));
	CHECK(v == (int)AVRCP_OF(40) && cur_settings.volume == 40 && rc_field("echo") == e0 + 1,
	      "29 ours: the phone echoes %u at once: ignored, ACCEPTED with ours (%d), volume %u, echo counter %lu", AVRCP_OF(40), v,
	      cur_settings.volume, rc_field("echo"));
	v = ar_set_vol(AVRCP_OF(40) + 1);
	CHECK(v == (int)AVRCP_OF(40) && cur_settings.volume == 40 && rc_field("echo") == e0 + 2,
	      "29 ours: %u (within 1 of what we told) is ignored too (ACCEPTED %d, volume %u, echo %lu)", AVRCP_OF(40) + 1, v, cur_settings.volume,
	      rc_field("echo"));
	v = ar_set_vol(AVRCP_OF(40) + 3);
	CHECK(v == (int)AVRCP_OF(40) + 3 && cur_settings.volume == VOL_OF(AVRCP_OF(40) + 3) && rc_field("echo") == e0 + 2,
	      "29 ours: %u (further away) applies: ACCEPTED %d, volume %u (want %u)", AVRCP_OF(40) + 3, v, cur_settings.volume, VOL_OF(AVRCP_OF(40) + 3));
	host_volume(60);
	run_ms(1100);
	e0 = (uint32_t)rc_field("echo");
	v = ar_set_vol(AVRCP_OF(60) + 1);
	CHECK(v == (int)AVRCP_OF(60) + 1 && cur_settings.volume == VOL_OF(AVRCP_OF(60) + 1) && rc_field("echo") == e0,
	      "29 ours: 1.1 s after our change the same value applies: ACCEPTED %d, volume %u (want %u), echo counter unchanged (%lu)", v,
	      cur_settings.volume, VOL_OF(AVRCP_OF(60) + 1), rc_field("echo"));
	CHECK(ar.stray == 0, "29 ours: no stray label (%u)", ar.stray);
	/* B: the phone has not registered: no CHANGED; it reads the value at its next registration */
	ar_drop();
	CHECK(ar_phone_connect(), "29 ours: reconnected, the phone does not register");
	vi0 = ar.vi_n;
	vc0 = ar.vc_n;
	host_volume(50);
	run_ms(400);
	CHECK(ar.vc_n == vc0 && ar.vi_n == vi0 && st_field(bt_status_line(), "vol", 10) == AVRCP_OF(50),
	      "29 ours: @@TBX VOLUME 50 with no registration sends no CHANGED (%u); BT STATUS vol=%s", ar.vc_n - vc0, ar_status_word("vol"));
	v = ar_register_vol();
	CHECK(v == (int)AVRCP_OF(50), "29 ours: its registration then reads %u (got %d)", AVRCP_OF(50), v);
	/* C: a burst while registered: the phone ends with the last value */
	vc0 = ar.vc_n;
	host_volume(10);
	host_volume(20);
	host_volume(30);
	host_volume(70);
	run_ms(500);
	CHECK(ar.vc_n > vc0 && ar.seen_val == AVRCP_OF(70) && st_field(bt_status_line(), "vol", 10) == AVRCP_OF(70),
	      "29 ours: four changes in a row: the phone ends knowing the last (%u: CHANGED %u times, then the INTERIM of its next registration; it knows %u)",
	      AVRCP_OF(70), ar.vc_n - vc0, ar.seen_val);
	/* D: the phone does not register again after a CHANGED (rereg off): changes only stored, read at the next registration */
	ar.rereg = 0;
	host_volume(50);
	run_ms(300);
	vc0 = ar.vc_n;
	host_volume(60);
	host_volume(70);
	host_volume(80);
	run_ms(500);
	CHECK(ar.vc_n == vc0 && st_field(bt_status_line(), "vol", 10) == AVRCP_OF(80),
	      "29 ours: the phone has not registered again: three changes send nothing (%u), BTstack holds %s", ar.vc_n - vc0, ar_status_word("vol"));
	v = ar_register_vol();
	CHECK(v == (int)AVRCP_OF(80), "29 ours: its next registration reads the last value %u (got %d)", AVRCP_OF(80), v);
	CHECK(ar.stray == 0, "29 ours: no stray label (%u)", ar.stray);
	/* E: a fine volume from the app, then the phone's key: to the key step next to it. The Pixel (25 steps) rounds 41
	 * to its step 40 and its minus key sends 46 of 127 (36): the unit takes 40 and tells the phone */
	ar.rereg = 1;
	host_volume(41);
	run_ms(1100);
	vc0 = ar.vc_n;
	mark = log_len;
	v = ar_set_vol(46);
	run_ms(400);
	CHECK(v == (int)AVRCP_OF(40) && cur_settings.volume == 40 && ar.vc_n == vc0 + 1 && ar.vc_val == AVRCP_OF(40),
	      "29 ours: after VOLUME 41 the phone's 46 (36) goes to the key step 40: ACCEPTED %d, volume %u, CHANGED %u with %u (want %u)", v,
	      cur_settings.volume, ar.vc_n - vc0, ar.vc_val, AVRCP_OF(40));
	CHECK(log_after("volume: the phone's 36 after the fine 41 goes to the key step 40", mark), "29 ours: the log says so");
	v = ar_set_vol(46);
	run_ms(400);
	CHECK(v == 46 && cur_settings.volume == VOL_OF(46) && ar.vc_n == vc0 + 1,
	      "29 ours: the phone's next change applies as it is: ACCEPTED %d, volume %u (want %u), no CHANGED (%u)", v, cur_settings.volume,
	      VOL_OF(46), ar.vc_n - vc0 - 1);
	/* up: after 43 the Pixel's plus key sends 61 (48): 44 */
	host_volume(43);
	run_ms(1100);
	vc0 = ar.vc_n;
	v = ar_set_vol(61);
	run_ms(400);
	CHECK(v == (int)AVRCP_OF(44) && cur_settings.volume == 44 && ar.vc_n == vc0 + 1 && ar.vc_val == AVRCP_OF(44),
	      "29 ours: after VOLUME 43 the phone's 61 (48) goes to 44: ACCEPTED %d, volume %u, CHANGED %u with %u", v, cur_settings.volume,
	      ar.vc_n - vc0, ar.vc_val);
	/* a jump of the phone's slider is kept; a key step from the app is no fine volume */
	host_volume(41);
	run_ms(1100);
	vc0 = ar.vc_n;
	v = ar_set_vol(102);
	run_ms(400);
	CHECK(v == 102 && cur_settings.volume == VOL_OF(102) && ar.vc_n == vc0,
	      "29 ours: after VOLUME 41 the phone's jump to 102 (%u) applies: ACCEPTED %d, volume %u, no CHANGED (%u)", VOL_OF(102), v,
	      cur_settings.volume, ar.vc_n - vc0);
	host_volume(40);
	run_ms(1100);
	vc0 = ar.vc_n;
	v = ar_set_vol(46);
	run_ms(400);
	CHECK(v == 46 && cur_settings.volume == VOL_OF(46) && ar.vc_n == vc0,
	      "29 ours: after VOLUME 40 (a key step) the phone's 46 applies (ACCEPTED %d, volume %u, no CHANGED %u)", v, cur_settings.volume,
	      ar.vc_n - vc0);
	CHECK(ar.stray == 0, "29 ours: no stray label after the key steps (%u)", ar.stray);
	if (verbose)
		log_dump(0);
}

/* ---- test 30: pass through to the phone ---- */

static const struct { const char *word; uint8_t op; } pt_ops[] = {
	{ "PLAY", 0x44 }, { "PAUSE", 0x46 }, { "NEXT", 0x4B }, { "PREV", 0x4C },
};

static int pt_cmd(const char *word, uint32_t *rc)
{
	char cmd[24];
	long at;
	uint32_t m = log_len;

	snprintf(cmd, sizeof(cmd), "AVRCP %s", word);
	bt_cmd(cmd);
	logbuf[log_len] = 0;
	at = log_find("@@BT avrcp ", m);
	if (at < 0)
		return 0;
	*rc = (uint32_t)strtoul(strstr(logbuf + at, "rc=") + 3, 0, 16);
	return 1;
}

static void t_avrcp_keys(void *arg)
{
	uint32_t i, rc = 99, n0, ok0, sent0, m;

	(void)arg;
	if (!a2dp_boot_link(0, 0, 0)) {
		CHECK(0, "30 keys: no classic link");
		return;
	}
	CHECK(pt_cmd("PLAY", &rc) && rc == 0x0C, "30 keys: BT AVRCP PLAY with AVRCP down answers rc=0c (%02x)", rc);
	CHECK(ar_phone_connect(), "30 keys: connected");
	for (i = 0; i < NELEM(pt_ops); i++) {
		n0 = ar.pt_n;
		ok0 = (uint32_t)rc_field("ptok");
		sent0 = (uint32_t)rc_field("ptsent");
		rc = 99;
		CHECK(pt_cmd(pt_ops[i].word, &rc) && rc == 0, "30 keys: BT AVRCP %s: rc=00 (%02x)", pt_ops[i].word, rc);
		run_ms(300);
		CHECK(ar.pt_n == n0 + 2 && ar.pt[n0 % NELEM(ar.pt)].op == pt_ops[i].op && ar.pt[(n0 + 1) % NELEM(ar.pt)].op == (pt_ops[i].op | 0x80) &&
		      ar.pt[n0 % NELEM(ar.pt)].ctype == AVC_CONTROL && ar.pt[(n0 + 1) % NELEM(ar.pt)].ctype == AVC_CONTROL &&
		      ar.pt[n0 % NELEM(ar.pt)].label != ar.pt[(n0 + 1) % NELEM(ar.pt)].label,
		      "30 keys: %s: the phone got press %02x then release %02x (%u frames, labels %u and %u)", pt_ops[i].word, pt_ops[i].op,
		      pt_ops[i].op | 0x80, ar.pt_n - n0, ar.pt[n0 % NELEM(ar.pt)].label, ar.pt[(n0 + 1) % NELEM(ar.pt)].label);
		CHECK(rc_field("ptsent") == sent0 + 1 && rc_field("ptok") == ok0 + 1 && rc_field("ptfail") == 0,
		      "30 keys: %s: counters ptsent %lu ptok %lu ptfail %lu", pt_ops[i].word, rc_field("ptsent"), rc_field("ptok"), rc_field("ptfail"));
	}
	/* a busy controller: the second to fourth commands queue, the latest wins */
	n0 = ar.pt_n;
	sent0 = (uint32_t)rc_field("ptsent");
	rc = 99;
	CHECK(pt_cmd("PLAY", &rc) && rc == 0, "30 keys: PLAY sent");
	CHECK(pt_cmd("PAUSE", &rc) && rc == 0 && pt_cmd("NEXT", &rc) && rc == 0 && pt_cmd("PREV", &rc) && rc == 0,
	      "30 keys: PAUSE, NEXT and PREV while PLAY is busy are accepted (queued, rc=00)");
	run_ms(500);
	CHECK(ar.pt_n == n0 + 4 && ar.pt[n0 % NELEM(ar.pt)].op == 0x44 && ar.pt[(n0 + 1) % NELEM(ar.pt)].op == 0xC4 &&
	      ar.pt[(n0 + 2) % NELEM(ar.pt)].op == 0x4C && ar.pt[(n0 + 3) % NELEM(ar.pt)].op == 0xCC,
	      "30 keys: the phone got PLAY, then only the latest queued one, PREV (%u frames: %02x %02x %02x %02x)", ar.pt_n - n0,
	      ar.pt[n0 % NELEM(ar.pt)].op, ar.pt[(n0 + 1) % NELEM(ar.pt)].op, ar.pt[(n0 + 2) % NELEM(ar.pt)].op, ar.pt[(n0 + 3) % NELEM(ar.pt)].op);
	CHECK(rc_field("ptsent") == sent0 + 2 && rc_field("ptfail") == 0, "30 keys: two sent (%lu more), none failed (%lu)",
	      rc_field("ptsent") - sent0, rc_field("ptfail"));
	/* a release answered REJECTED counts as failed, and the next key still works */
	ar.reject_release = 1;
	m = log_len;
	pt_cmd("PLAY", &rc);
	run_ms(300);
	CHECK(rc_field("ptfail") == 1 && log_after("bt: avrcp: play answered 0a", m),
	      "30 keys: a REJECTED release counts as a failure (ptfail %lu) and is logged", rc_field("ptfail"));
	ar.reject_release = 0;
	ok0 = (uint32_t)rc_field("ptok");
	pt_cmd("PAUSE", &rc);
	run_ms(300);
	CHECK(rc_field("ptok") == ok0 + 1, "30 keys: the next key works (ptok %lu)", rc_field("ptok"));
	/* AVRCP down again: rc=0c */
	ar_drop();
	CHECK(pt_cmd("NEXT", &rc) && rc == 0x0C, "30 keys: after the phone closed AVRCP, BT AVRCP NEXT answers rc=0c (%02x)", rc);
	CHECK(ar.stray == 0, "30 keys: no stray label (%u)", ar.stray);
	if (verbose)
		log_dump(0);
}

/* ---- test 31: a press without a response ---- */

/* arg: 0 the phone opened AVRCP, 1 the unit did (D1) */
static void t_avrcp_press_timeout(void *arg)
{
	uint32_t unit_opened = *(uint32_t *)arg, mark, conns0, t_press, t_drop, ch = unit_opened ? CH_AVCTP_U : CH_AVCTP_P, rc = 99;
	const char *n = unit_opened ? "unit opened" : "phone opened";

	if (!a2dp_boot_link(0, 0, 0) || !pa_signalling()) {
		CHECK(0, "31 timeout (%s): no AVDTP signalling", n);
		return;
	}
	ar.accept_unit = 1;
	if (unit_opened) {
		run_until(cond_ar_up, 4000);
		run_ms(200);
	} else {
		ar_phone_connect();
	}
	CHECK(bt_host_avrcp_up() && rc_field("conns") == 1, "31 timeout (%s): AVRCP up (%lu connections)", n, rc_field("conns"));
	conns0 = (uint32_t)rc_field("conns");
	mark = log_len;
	ar.hold_press = 1;
	pt_cmd("PLAY", &rc);
	t_press = uptime_ms();
	run_ms(900);
	CHECK(bt_host_avrcp_up() && ar.unit_disc[ch] == 0, "31 timeout (%s): 0.9 s after the press AVRCP is still up", n);
	run_ms(400);
	t_drop = ar.disc_ms;
	CHECK(ar.unit_disc[ch] == 1 && t_drop - t_press >= 1000 && t_drop - t_press <= 1300,
	      "31 timeout (%s): the unit closed the AVCTP channel %u ms after the press (1000 to 1300; closes %u)", n, t_drop - t_press, ar.unit_disc[ch]);
	CHECK(log_after("play without an answer for 1000 ms: AVRCP dropped, reopening", mark), "31 timeout (%s): the log says AVRCP dropped, reopening", n);
	run_ms(3000);
	CHECK(bt_host_avrcp_up() && rc_field("conns") == conns0 + 1 && log_count("the unit connects (reopen)", mark) == 1,
	      "31 timeout (%s): reopened: a new connection is up (connections %lu, was %u), the log says reopen once", n, rc_field("conns"), conns0);
	CHECK(rc_field("pttime") == 1 && ph.ch[CH_AVCTP_U].open && ar.unit_conns[CH_AVCTP_U] == (unit_opened ? 2U : 1U),
	      "31 timeout (%s): pttime=%lu; the new channel is the unit's (opened by it %u times)", n, rc_field("pttime"), ar.unit_conns[CH_AVCTP_U]);
	/* the reopened AVRCP works: the phone answers now */
	ar.hold_press = 0;
	pt_cmd("PAUSE", &rc);
	run_ms(300);
	CHECK(rc_field("ptok") >= 1 && ar_register_vol() == (int)AVRCP_OF(30), "31 timeout (%s): the reopened AVRCP works (ptok %lu, volume registration answered)",
	      n, rc_field("ptok"));
	/* the second timeout: dropped again, no second reopen */
	conns0 = (uint32_t)rc_field("conns");
	mark = log_len;
	ar.hold_press = 1;
	pt_cmd("PLAY", &rc);
	run_ms(1400);
	CHECK(!bt_host_avrcp_up() && rc_field("pttime") == 2 && log_after("AVRCP dropped\n", mark) && !log_after("(reopen)", mark),
	      "31 timeout (%s): a second timeout drops AVRCP, with no second reopen (avrcp %s, pttime %lu)", n, bt_host_avrcp_up() ? "up" : "off", rc_field("pttime"));
	run_ms(5000);
	CHECK(rc_field("conns") == conns0 && log_count("the unit connects (reopen)", 0) == 1,
	      "31 timeout (%s): and nothing reopens it within 5 s (connections %lu)", n, rc_field("conns"));
	CHECK(ar.stray == 0 && gheap.bad_frees == 0, "31 timeout (%s): no stray label (%u)", n, ar.stray);
	if (verbose)
		log_dump(0);
}

/* ---- test 32: the unit opens AVRCP (D1), glare ---- */

static void t_avrcp_d1(void *arg)
{
	uint32_t mark, t0, c0;

	(void)arg;
	if (!a2dp_boot_link(0, 0, 0)) {
		CHECK(0, "32 D1: no classic link");
		return;
	}
	/* A: a phone with no AVRCP record (the default peer refuses its channels): one try, a logged failure */
	mark = log_len;
	CHECK(pa_signalling(), "32 D1: A2DP signalling up");
	t0 = uptime_ms();
	run_ms(2800);
	CHECK(!log_after("bt: avrcp: the unit connects", mark), "32 D1: 2.8 s after A2DP signalling the unit has not tried yet");
	run_ms(500);
	CHECK(log_count("bt: avrcp: the unit connects (no AVRCP from the phone)", mark) == 1,
	      "32 D1: 3.3 s after A2DP signalling the unit opens AVRCP (%u times)", log_count("bt: avrcp: the unit connects (no AVRCP from the phone)", mark));
	run_ms(6000);
	CHECK(log_count("bt: avrcp: the unit connects", mark) == 1 && log_count("bt: avrcp: connect failed", mark) == 1 && !bt_host_avrcp_up(),
	      "32 D1: the phone refused it: one failure logged, no retry within 9 s (tries %u)", log_count("bt: avrcp: the unit connects", mark));
	CHECK(gheap.bad_frees == 0 && heap_check(&gheap) == 0, "32 D1: the heap is consistent");
	/* B: a phone with the record: SDP, then AVCTP; once per A2DP connection */
	ar.accept_unit = 1;
	pa_disconnect(CH_SIG);
	run_until(cond_pa_sig_closed, 500);
	run_ms(300);
	mark = log_len;
	CHECK(pa_signalling(), "32 D1: A2DP signalling up again");
	t0 = uptime_ms();
	run_ms(2800);
	CHECK(ar.unit_conns[CH_SDP] == 0 && !bt_host_avrcp_up(), "32 D1: 2.8 s after signalling no SDP query yet (%u)", ar.unit_conns[CH_SDP]);
	run_until(cond_ar_up, 1500);
	run_ms(200);
	CHECK(bt_host_avrcp_up() && uptime_ms() - t0 >= 3000, "32 D1: AVRCP is up %u ms after signalling (not before 3000)", uptime_ms() - t0);
	CHECK(ar.unit_conns[CH_SDP] == 1 && ar.sdp_reqs == 1 && ar.unit_conns[CH_AVCTP_U] == 1 && rc_field("conns") == 1 &&
	      log_after("connected (cid", mark) && log_after("by the unit", mark),
	      "32 D1: one SDP query (%u requests), one AVCTP channel opened by the unit, the log says by the unit (connections %lu)", ar.sdp_reqs,
	      rc_field("conns"));
	CHECK(ar.caps_asked == 1 && ar.play_regs == 1 && ar_register_vol() == (int)AVRCP_OF(30),
	      "32 D1: the exchange works: the unit asked our capabilities (%u), registered the playback status (%u), the phone registered the volume",
	      ar.caps_asked, ar.play_regs);
	/* the phone closes it: the unit does not open it again within this A2DP connection */
	ar_drop();
	c0 = ar.unit_conns[CH_AVCTP_U];
	run_ms(6000);
	CHECK(!bt_host_avrcp_up() && ar.unit_conns[CH_AVCTP_U] == c0 && ar.unit_conns[CH_SDP] == 1,
	      "32 D1: the phone closed AVRCP: the unit does not connect again within the same A2DP connection (%u)", ar.unit_conns[CH_AVCTP_U]);
	/* a new A2DP connection: once more */
	pa_disconnect(CH_SIG);
	run_until(cond_pa_sig_closed, 500);
	run_ms(300);
	CHECK(pa_signalling(), "32 D1: A2DP signalling up for the third time");
	run_ms(3500);
	CHECK(bt_host_avrcp_up() && rc_field("conns") == 2 && ar.unit_conns[CH_SDP] == 2,
	      "32 D1: a new A2DP connection: the unit opens AVRCP again (connections %lu, SDP queries %u)", rc_field("conns"), ar.unit_conns[CH_SDP]);
	CHECK(ar.stray == 0, "32 D1: no stray label (%u)", ar.stray);
	if (verbose)
		log_dump(0);
}

/* arg: 1 the phone also opens at the unit's request and the unit's is accepted, 2 the unit's is refused once */
static void t_avrcp_glare(void *arg)
{
	uint32_t g = *(uint32_t *)arg, mark;
	int open_p, open_u;

	if (!a2dp_boot_link(0, 0, 0) || !pa_signalling()) {
		CHECK(0, "32 glare %u: no AVDTP signalling", g);
		return;
	}
	ar.accept_unit = 1;
	ar.glare = g;
	mark = log_len;
	run_ms(3000);
	run_until(cond_ar_up, 3000);
	run_ms(1500);
	open_p = ph.ch[CH_AVCTP_P].open;
	open_u = ph.ch[CH_AVCTP_U].open;
	CHECK(ar.glare_done == 1, "32 glare %u: the phone opened its own channel just as the unit's request arrived", g);
	CHECK(bt_host_avrcp_up() && rc_field("conns") == 1 && open_p + open_u == 1,
	      "32 glare %u: one working connection (AVRCP %s, %lu connections, the phone's channel %s, the unit's %s)", g,
	      bt_host_avrcp_up() ? "up" : "off", rc_field("conns"), open_p ? "open" : "closed", open_u ? "open" : "closed");
	CHECK(ar.unit_conns[CH_AVCTP_U] == 1 && log_count("connected (cid", mark) == 1,
	      "32 glare %u: the unit's connection was accepted once (%u), AVRCP established once", g, ar.unit_conns[CH_AVCTP_U]);
	CHECK(ar.caps_asked == 1 && ar.play_regs == 1 && ar_register_vol() == (int)AVRCP_OF(30) && ar_set_vol(100) >= 0,
	      "32 glare %u: the connection works: capabilities asked (%u), playback status registered (%u), the phone's volume commands answered", g,
	      ar.caps_asked, ar.play_regs);
	{
		uint32_t rc = 99, n0 = ar.pt_n;

		pt_cmd("PLAY", &rc);
		run_ms(300);
		CHECK(rc == 0 && ar.pt_n == n0 + 2 && rc_field("ptok") == 1, "32 glare %u: and a pass through goes through (ptok %lu)", g, rc_field("ptok"));
	}
	CHECK(ar.stray == 0 && gheap.bad_frees == 0 && heap_check(&gheap) == 0, "32 glare %u: no stray label (%u), the heap is consistent", g, ar.stray);
	if (verbose)
		log_dump(0);
}

/* ---- test 33: the phone's play status and GetPlayStatus ---- */

static void t_avrcp_play(void *arg)
{
	static const struct { uint32_t st; const char *name; } sts[] = {
		{ 2, "paused" }, { 0, "stopped" }, { 3, "fwdseek" }, { 4, "revseek" }, { 1, "playing" },
	};
	uint32_t i, q0;
	int v;
	char line[80];

	(void)arg;
	if (!a2dp_boot_link(0, 0, 0)) {
		CHECK(0, "33 play: no classic link");
		return;
	}
	ar.play = 1;
	CHECK(ar_phone_connect(), "33 play: connected");
	CHECK(!strcmp(line_word(avrcp_line(), "play"), "playing") && ar.play_regs == 1,
	      "33 play: the INTERIM of the playback registration is reflected: play=%s", line_word(avrcp_line(), "play"));
	for (i = 0; i < NELEM(sts); i++) {
		ar_set_play(sts[i].st);
		run_ms(100);
		snprintf(line, sizeof(line), "%s", line_word(avrcp_line(), "play"));
		CHECK(!strcmp(line, sts[i].name) && ar.play_regs == 2 + i,
		      "33 play: CHANGED %u is reflected: play=%s (want %s); the unit registered again (%u registrations)", sts[i].st, line, sts[i].name,
		      ar.play_regs);
	}
	/* a reconnect while the phone is paused: the INTERIM says so */
	ar_set_play(2);
	run_ms(100);
	ar_drop();
	CHECK(ar_phone_connect() && !strcmp(line_word(avrcp_line(), "play"), "paused"),
	      "33 play: after a reconnect with the phone paused the INTERIM says play=%s", line_word(avrcp_line(), "play"));
	/* GetPlayStatus */
	q0 = (uint32_t)rc_field("queries");
	v = ar_play_status();
	CHECK(v == 2 && rc_field("queries") == q0 + 1, "33 play: GetPlayStatus while no sink is open: paused, 2 (got %d)", v);
	if (!pa_signalling() || !pa_open_stream(SBC_44K_JOINT, 2, 53) || !pa_start(44100, 0)) {
		CHECK(0, "33 play: no stream");
		return;
	}
	run_ms(400);
	v = ar_play_status();
	CHECK(bt_host_streaming() && v == 1, "33 play: GetPlayStatus while the sink plays: playing, 1 (got %d)", v);
	mp.on = 0;
	pa_seid_call(0x09);
	run_until(cond_sink_closed, 1500);
	run_ms(100);
	v = ar_play_status();
	CHECK(!bt_host_streaming() && v == 2 && rc_field("queries") == q0 + 3, "33 play: after Suspend: paused, 2 (got %d); three queries answered (%lu)", v,
	      rc_field("queries") - q0);
	CHECK(ar.stray == 0, "33 play: no stray label (%u)", ar.stray);
	if (verbose)
		log_dump(0);
}

/* ---- test 34: BT OFF / ON three times ---- */

static void t_avrcp_restart(void *arg)
{
	uint32_t r;
	int v;

	(void)arg;
	if (!a2dp_boot_link(0, 0, 0)) {
		CHECK(0, "34 restart: no classic link");
		return;
	}
	CHECK(ar_phone_connect() && ar_register_vol() == (int)AVRCP_OF(30), "34 restart: round 0: the phone's AVRCP is accepted");
	ar.caps_asked = ar.play_regs = 0;
	for (r = 1; r <= 3; r++) {
		radio_off();
		CHECK(!bt_host_avrcp_up() && !strcmp(ar_status_word("avrcp"), "off"), "34 restart: round %u: BT OFF: AVRCP is down", r);
		cp.up = 0;
		cp.enc = 0;
		CHECK(radio_on(0), "34 restart: round %u: BT ON", r);
		run_ms(300);
		CHECK(a2dp_reconnect(), "34 restart: round %u: the phone reconnects", r);
		CHECK(ar_phone_connect(), "34 restart: round %u: the phone's AVRCP (PSM 0x17) is accepted again (refused channels %u)", r, ph.refused_conn);
		v = ar_register_vol();
		CHECK(v == (int)AVRCP_OF(30) && ar.caps_asked == 1 && ar.play_regs == 1 && !strcmp(ar_status_word("avrcp"), "up"),
		      "34 restart: round %u: it works: INTERIM %d, the unit asked our capabilities (%u) and registered the playback status (%u)", r, v,
		      ar.caps_asked, ar.play_regs);
		run_ms(2100);
		CHECK(ar_set_vol(127) >= 0 && cur_settings.volume == 100, "34 restart: round %u: SetAbsoluteVolume applies (%u)", r, cur_settings.volume);
		cur_settings.volume = 30;
		ar.caps_asked = ar.play_regs = 0;
	}
	CHECK(ar.stray == 0 && gheap.bad_frees == 0 && heap_check(&gheap) == 0, "34 restart: no stray label (%u), the heap is consistent", ar.stray);
	if (verbose)
		log_dump(0);
}

/* ---- test 35: 20 connect / disconnect cycles, heap peaks ---- */

static void t_avrcp_cycles(void *arg)
{
	struct snap base, now, pre, idle, link;
	struct bt_port_stats ps;
	uint32_t i, bad_g = 0, bad_b = 0, bad_ok = 0, g_max = 0;
	unsigned long bb, bts;
	int v;

	(void)arg;
	if (!a2dp_boot_link(&pre, &idle, &link) || !pa_signalling()) {
		CHECK(0, "35 cycles: no AVDTP signalling");
		return;
	}
	ar.accept_unit = 1;
	run_ms(300);
	snap_take(&base);
	/* even cycles: the phone opens AVRCP; odd: the unit does (D1, after a fresh A2DP signalling); every fifth: the link drops */
	for (i = 0; i < 20; i++) {
		if (i % 5 == 4) {
			cp_disconnect(0x13);
			run_ms(300);
			if (!a2dp_reconnect() || !pa_signalling() || !ar_phone_connect()) {
				bad_ok++;
				break;
			}
			ar_register_vol();
			cp_disconnect(0x13);
			run_ms(300);
			if (!a2dp_reconnect() || !pa_signalling()) {
				bad_ok++;
				break;
			}
		} else if (i & 1) {
			pa_disconnect(CH_SIG);
			run_until(cond_pa_sig_closed, 500);
			run_ms(100);
			if (!pa_signalling()) {
				bad_ok++;
				break;
			}
			run_until(cond_ar_up, 4500);
			run_ms(200);
			if (!bt_host_avrcp_up()) {
				bad_ok++;
				break;
			}
			ar_register_vol();
			ar_set_vol(i * 6U);
			ar_drop();
		} else {
			if (!ar_phone_connect()) {
				bad_ok++;
				break;
			}
			v = ar_register_vol();
			ar_set_vol(i * 6U);
			bad_ok += v < 0 || ar_play_status() < 0;
			ar_drop();
		}
		run_ms(300);
		snap_take(&now);
		bad_g += now.g.used != base.g.used || now.g.used_blocks != base.g.used_blocks;
		bad_b += now.ps.heap_used != base.ps.heap_used;
		if (now.g.used > g_max)
			g_max = now.g.used;
	}
	CHECK(!bad_ok && rc_field("conns") >= 20, "35 cycles: 20 AVRCP connect / disconnect cycles (phone opened, unit opened, link dropped) ran (%u problems, %lu connections)",
	      bad_ok, rc_field("conns"));
	CHECK(bad_g == 0 && bad_b == 0,
	      "35 cycles: after every cycle the global heap (%u times off) and BTstack's heap (%u times off) are back to the value before the first", bad_g, bad_b);
	status_peaks(&bb, &bts);
	bt_port_get_stats(&ps);
	printf("INFO 35 cycles: after 20 cycles BTstack heap peak %lu of %u bytes, controller heap peak %lu, global heap peak between cycles %u\n", bts, ps.heap_size, bb, g_max);
	num("avrcp_cycles_bts_heap_peak", bts);
	num("avrcp_cycles_bb_heap_peak", bb);
	CHECK(ps.heap_fails == 0 && gheap.bad_frees == 0 && gheap.fails == 0, "35 cycles: no allocation failure (%lu), no bad free", UL(ps.heap_fails));
	/* a stream and AVRCP together */
	if (!ar_phone_connect() || !pa_open_stream(SBC_44K_JOINT, 2, 53) || !pa_start(44100, 0)) {
		CHECK(0, "35 cycles: no stream with AVRCP up");
		return;
	}
	ar_register_vol();
	for (i = 0; i < 40; i++) {
		ar_set_vol(i * 3U);
		if (i % 8 == 0) {
			uint32_t rc;

			pt_cmd(pt_ops[(i / 8) % NELEM(pt_ops)].word, &rc);
		}
		if (i % 10 == 9)
			host_volume(20U + i);
		run_ms(40);
	}
	run_ms(500);
	status_peaks(&bb, &bts);
	bt_port_get_stats(&ps);
	printf("INFO 35 cycles: streaming with AVRCP up: BTstack heap peak %lu of %u bytes, controller heap peak %lu, underruns %lu\n", bts, ps.heap_size, bb,
	       a2dp_field("underruns"));
	num("avrcp_stream_bts_heap_peak", bts);
	num("avrcp_stream_bb_heap_peak", bb);
	CHECK(bts + 1000 <= ps.heap_size, "35 cycles: streaming with AVRCP up, BTstack's heap peak %lu stays 1000 bytes or more below its %u", bts, ps.heap_size);
	CHECK(bt_host_streaming() && a2dp_field("underruns") == 0 && a2dp_field("lost") == 0 && ar.stray == 0 && ps.heap_fails == 0,
	      "35 cycles: the stream stayed clean (underruns %lu, lost %lu), no stray label (%u), no allocation failure", a2dp_field("underruns"),
	      a2dp_field("lost"), ar.stray);
	if (verbose)
		log_dump(0);
}

/* ---- tests 36 to 40: reconnect at power on (stage 5 D7, README "D7 reconnect") ------------------------------------
 *
 * Each case boots on a flash where the phone was paired in the boot before (t_classic_pair). The phone either
 * answers the unit's pages (cp.answer, after cp.page_ms) or is away (the controller reports a page timeout after
 * the 5.12 s the unit wrote); with ph.accept_av it also plays an A2DP source that accepts the unit's AVDTP.
 */

static int cond_cp_enc(void) { return cp.up && cp.enc; }
static int cond_cp_created(void) { return cp.creates > 0; }
static const char *recon_word(void) { return ar_status_word("recon"); }

/* the last Write_Scan_Enable value in the command log between from and to (-1: none) */
static int scan_value_before(uint32_t from, uint32_t to)
{
	int v = -1;
	uint32_t i;

	for (i = from; i < to && i < host_hcictl_ncmd; i++)
		if (host_hcictl_cmdlog[i].op == 0x0C1A)
			v = host_hcictl_cmdlog[i].p[0];
	return v;
}

static void recon_reply(char *line, size_t n)
{
	long at = log_find("@@BT reconnect ", 0);

	line[0] = 0;
	if (at >= 0)
		log_line(at, line, n);
}

/* 36: the phone answers the page; it opens no A2DP, so the unit does; AVRCP by D1, D9, a stream from the phone */
static void t_recon_answer(void *arg)
{
	static int16_t rec[2 * 44100 * 2];
	uint32_t m, t_work, t_cc, t_enc, mark;
	int k, ws, au;

	(void)arg;
	unit_boot(1000, 1);
	pl.rec = rec;
	pl.rec_max = sizeof(rec) / 4U;
	cp.answer = 1;
	cp.page_ms = 600;
	ph.accept_av = 1;
	ar.accept_unit = 1;
	m = mark_cmds();
	CHECK(radio_on(0), "36 reconnect: the radio starts with the phone's key stored");
	t_work = uptime_ms();
	CHECK(!strcmp(recon_word(), "paging") && log_has("bt: reconnect: paging 02:00:00:05:d3:5e for 30 s (radio start)"),
	      "36 reconnect: BT STATUS recon=paging, the log names the stored phone (%s)", recon_word());
	k = cmd_find(0x0C18, m);
	CHECK(k >= 0 && host_hcictl_cmdlog[k].p[0] == 0x00 && host_hcictl_cmdlog[k].p[1] == 0x20,
	      "36 reconnect: page timeout 0x2000 (5.12 s) written at the start");
	run_until(cond_cp_up, 3000);
	t_cc = uptime_ms() - t_work;
	k = cmd_find(0x0405, m);
	CHECK(cp.up && cp.creates == 1 && k >= 0 && !memcmp(host_hcictl_cmdlog[k].p, PHONE_ADDR, 6) && t_cc >= 1000 && t_cc < 2000,
	      "36 reconnect: one Create_Connection to the phone %u ms after the start (first page after 1 s, answered in 0.6 s)", t_cc);
	CHECK(k >= 0 && scan_value_before(m, (uint32_t)k) == 2,
	      "36 reconnect: page scan left on while paging (last scan enable before the page: %d)", k >= 0 ? scan_value_before(m, (uint32_t)k) : -9);
	run_until(cond_cp_enc, 2000);
	t_enc = uptime_ms();
	CHECK(cp.enc && cp.key_reply == 1 && !memcmp(cp.key_reply_key, PHONE_KEY, 16) && cmd_count(0x042b, m) == 0,
	      "36 reconnect: Authentication_Requested answered with the stored key, encrypted, no pairing");
	ws = k >= 0 ? cmd_find(0x0C1A, (uint32_t)k) : -1;
	au = k >= 0 ? cmd_find(0x0411, (uint32_t)k) : -1;
	CHECK(ws > k && au > ws && host_hcictl_cmdlog[ws].p[0] == 0,
	      "36 reconnect: Write_Scan_Enable(0) after Connection Complete and before Authentication_Requested (the stock's single connect)");
	/* finding 5 (2026-11-20): a phone whose own secure RFCOMM connect is under way asks for security about
	 * 140 ms after the link is up; BBLib2 then leaves its Set_Connection_Encryption unanswered for 30 s.
	 * The unit asks first: on the main loop pass after the Connection Complete (behind Write_Scan_Enable's
	 * round trip), not on the next 250 ms tick (150 ms here before the fix). Bound: half the 139 ms the 8a
	 * took on hardware */
	CHECK(cp.auth_us >= cp.up_us && cp.auth_us - cp.up_us < 70000U,
	      "36 reconnect: Authentication_Requested %lu ms after the page's Connection Complete (under 70 ms: the unit "
	      "asks before a phone that secures the link itself, finding 5)", UL((cp.auth_us - cp.up_us) / 1000U));
	{
		/* BBLib2 refused a scan change while a classic link was up (0x0D); our controller keeps the value
		 * during the link and runs the scans again after it */
		struct bt_port_stats ps;
		uint32_t i, refused = 0;

		bt_port_get_stats(&ps);
		for (i = 0; i < ps.nz_kept; i++)
			refused |= ps.nz_op[i] == 0x0C1A;
		CHECK(!refused && (int)host_hcictl_scan_enable == scan_value_before(m, host_hcictl_ncmd),
		      "36 reconnect: that Write_Scan_Enable(0) is accepted during the link (scan enable %u)",
		      host_hcictl_scan_enable);
	}
	CHECK(!strcmp(recon_word(), "done") && log_has("bt: reconnect: page 1 answered") && log_has("bt: reconnect: link encrypted"),
	      "36 reconnect: recon=done, the log says page 1 answered and encrypted (%s)", recon_word());
	mark = log_len;
	run_ms(1800);
	CHECK(ph.sdp_a2dp == 0 && ph.unit_av_conns == 0 && !strcmp(av_state(), "off"),
	      "36 reconnect: 1.8 s after encryption the unit waits for the phone's A2DP");
	run_ms(1500);
	CHECK(ph.sdp_a2dp == 1 && ph.unit_av_conns == 2 && ph.ch[CH_SIG].open && ph.ch[CH_MEDIA].open,
	      "36 reconnect: then the unit opens A2DP: SDP query for the source (%u), signalling and media channels (%u)", ph.sdp_a2dp,
	      ph.unit_av_conns);
	CHECK(ph.unit_cmds[0x01] == 1 && ph.unit_cmds[0x0C] + ph.unit_cmds[0x02] == 1 && ph.unit_cmds[0x03] == 1 && ph.unit_cmds[0x06] == 1 &&
	      ph.unit_cmds[0x07] == 0,
	      "36 reconnect: the unit sent Discover, the capabilities, Set_Configuration and Open, no Start (%u %u %u %u %u)", ph.unit_cmds[1],
	      ph.unit_cmds[0x0C] + ph.unit_cmds[2], ph.unit_cmds[3], ph.unit_cmds[6], ph.unit_cmds[7]);
	CHECK((ph.cfg[0] & 0xF0) == 0x20 && ph.cfg[2] >= 2 && ph.cfg[3] == 53 && st_field(bt_status_line(), "rate", 10) == 44100,
	      "36 reconnect: the unit configured SBC 44.1 kHz, bitpool %u..%u (config %02x %02x)", ph.cfg[2], ph.cfg[3], ph.cfg[0], ph.cfg[1]);
	CHECK(!strcmp(av_state(), "open") && log_after("no A2DP from the phone in 2000 ms, the unit opens it (00)", mark) && pl.plays == 0,
	      "36 reconnect: a2dp=open (%s), the log says the unit opened it, no audio started (%u)", av_state(), pl.plays);
	run_until(cond_ar_up, 3500);
	CHECK(bt_host_avrcp_up() && log_has("by the unit"), "36 reconnect: AVRCP up by the unit (D1)");
	CHECK(ar_set_vol(127) >= 0 && cur_settings.volume == 30 && rc_field("guard") == 1,
	      "36 reconnect: D9: the phone's first volume at connect is not applied (volume %u, guard %lu)", cur_settings.volume,
	      rc_field("guard"));
	CHECK(pa_start(44100, 0), "36 reconnect: the phone starts the stream");
	run_ms(1500);
	CHECK(bt_host_streaming() && a2dp_field("packets") > 100 && a2dp_field("lost") == 0 && a2dp_field("underruns") == 0 &&
	      ph.delay_n >= 1,
	      "36 reconnect: the stream plays (packets %lu, lost %lu, underruns %lu), delay report sent (%u)", a2dp_field("packets"),
	      a2dp_field("lost"), a2dp_field("underruns"), ph.delay_n);
	CHECK(cp.creates == 1 && bt_host_links() == 1 && ar.stray == 0 && gheap.bad_frees == 0 && heap_check(&gheap) == 0,
	      "36 reconnect: one page, one link, no stray label, the heap is consistent");
	/* plan 20 M6.1's pages after a lost link gave way to plan 23's search (case 68) at the merge of main */
	(void)t_enc;
	if (verbose)
		log_dump(0);
}

/* 37: the phone is away: 30 s of pages, then nothing more; page scan still answers it; BT RECONNECT, BT PAIR */
static void t_recon_away(void *arg)
{
	uint32_t m, t_work, at[8], np = 0, last = 0, i, gaps_ok = 1, c0;
	char line[80];

	(void)arg;
	unit_boot(1000, 1);
	ph.accept_av = 1;
	m = mark_cmds();
	radio_on(0);
	t_work = uptime_ms();
	for (i = 0; i < 640; i++) {		/* 32 s in 50 ms steps: when each page goes out */
		run_ms(50);
		if (cp.creates != last && np < NELEM(at))
			at[np++] = uptime_ms() - t_work;
		last = cp.creates;
	}
	for (i = 1; i < np; i++)
		gaps_ok &= at[i] - at[i - 1] >= 5120 + 2500 && at[i] - at[i - 1] <= 5120 + 2500 + 300;
	CHECK(np == 4 && at[0] >= 1000 && at[0] <= 1300 && gaps_ok && at[np - 1] + 5120 <= 30000,
	      "37 away: 4 pages (%u) at %u, %u, %u, %u ms: 5.12 s each, 2.5 s of page scan between, the last ends within 30 s", np,
	      at[0], np > 1 ? at[1] : 0, np > 2 ? at[2] : 0, np > 3 ? at[3] : 0);
	CHECK(log_count("bt: reconnect: page ", 0) == 4 && log_has("page 4: no answer (04)") &&
	      log_has("bt: reconnect: no answer in 30 s (4 pages); the phone can still connect") && !strcmp(recon_word(), "failed"),
	      "37 away: each page logged with its page timeout, the give up logged, recon=failed (%s)", recon_word());
	CHECK(cmd_count(0x0408, m) == 0 && host_hcictl_scan_enable == 2 && scan_value_before(m, host_hcictl_ncmd) == 2,
	      "37 away: no cancel needed, page scan stayed on (scan enable %u)", host_hcictl_scan_enable);
	c0 = cp.creates;
	run_ms(30000);
	CHECK(cp.creates == c0, "37 away: no page in the 30 s after (%u)", cp.creates - c0);
	/* the phone comes back and connects itself: the unit leaves A2DP to it */
	cp_connect();
	run_until(cond_cp_up, 500);
	cp_authenticate();
	run_until(cond_cp_authed, 1500);
	CHECK(cp.up && cp.enc && bt_host_links() == 1, "37 away: page scan answers: the phone connects later and is encrypted");
	run_ms(3500);
	CHECK(ph.sdp_a2dp == 0 && ph.unit_av_conns == 0 && !strcmp(recon_word(), "failed"),
	      "37 away: the phone's own link: the unit opens no A2DP itself");
	/* BT RECONNECT: refused with a link up; started without one */
	log_len = 0;
	bt_cmd("RECONNECT");
	recon_reply(line, sizeof(line));
	CHECK(!strcmp(line, "@@BT reconnect rc=0c"), "37 away: BT RECONNECT with a link up: %s", line);
	cp_disconnect(0x13);
	run_until(cond_cp_down, 500);
	run_ms(500);
	c0 = cp.creates;
	log_len = 0;
	bt_cmd("RECONNECT");
	recon_reply(line, sizeof(line));
	run_ms(1300);
	CHECK(!strcmp(line, "@@BT reconnect rc=00") && cp.creates == c0 + 1 && !strcmp(recon_word(), "paging") &&
	      log_has("(host command)"),
	      "37 away: BT RECONNECT starts it again: %s, a page after 1 s (%u), recon=%s", line, cp.creates - c0, recon_word());
	log_len = 0;
	bt_cmd("RECONNECT");
	recon_reply(line, sizeof(line));
	CHECK(!strcmp(line, "@@BT reconnect rc=0c"), "37 away: BT RECONNECT while paging: %s", line);
	/* pairing mode stops it. The page under way is cancelled at once (our controller reports a free command
	 * slot in every answer) and ends with 02, logged as the page's "no answer (02)"; no page timeout follows */
	m = mark_cmds();
	bt_cmd("PAIR 30");
	run_ms(600);
	CHECK(!strcmp(recon_word(), "off") && log_has("bt: reconnect: stopped (pairing mode)"),
	      "37 away: BT PAIR stops the reconnect, recon=%s", recon_word());
	c0 = cp.creates;
	run_ms(20000);
	CHECK(cp.creates == c0 && cmd_count(0x0408, m) == 1 && log_count("page 1: no answer", 0) == 1 &&
	      log_has("page 1: no answer (02)"),
	      "37 away: no page after the stop; the page under way ended once, by its cancel (cancel %u, ends %u)",
	      cmd_count(0x0408, m), log_count("page 1: no answer", 0));
	CHECK(gheap.bad_frees == 0 && heap_check(&gheap) == 0, "37 away: the heap is consistent");
	if (verbose)
		log_dump(0);
}

/* 38: the phone connects to the unit while a page is under way: the page is cancelled, one link */
static void t_recon_first(void *arg)
{
	uint32_t m, c0;

	(void)arg;
	unit_boot(1000, 1);
	m = mark_cmds();
	radio_on(0);
	run_until(cond_cp_created, 2000);
	run_ms(300);
	CHECK(cp.creates == 1 && cp.page_due_us, "38 first: a page is under way");
	cp_connect();
	run_until(cond_cp_up, 500);
	cp_authenticate();
	run_until(cond_cp_authed, 1500);
	CHECK(cp.up && cp.enc && cp.accepted == 1 && bt_host_links() == 1,
	      "38 first: the phone's connection is accepted during the page, authenticated, one link");
	CHECK(pa_signalling(), "38 first: the phone opens A2DP itself");
	run_ms(500);
	CHECK(cmd_count(0x0408, m) == 1 && !strcmp(recon_word(), "done") &&
	      log_has("bt: reconnect: the phone connected first, paging stopped"),
	      "38 first: Create_Connection_Cancel sent, recon=done, the log says the phone connected first (%s)", recon_word());
	c0 = cp.creates;
	run_ms(35000);
	CHECK(cp.creates == c0 && bt_host_links() == 1 && cp.up && ph.sdp_a2dp == 0 && ph.unit_av_conns == 0,
	      "38 first: no more pages in 35 s, the link stays, the unit opened no A2DP of its own");
	CHECK(gheap.bad_frees == 0 && heap_check(&gheap) == 0, "38 first: the heap is consistent");
	if (verbose)
		log_dump(0);
}

/* 39: BT OFF / ON: the reconnect runs at every start; BT OFF while paging */
static void t_recon_restart(void *arg)
{
	uint32_t r, c0;
	struct heap_stats h0, h1;

	(void)arg;
	unit_boot(1000, 1);
	heap_get_stats(&gheap, &h0);
	cp.answer = 1;
	cp.page_ms = 600;
	for (r = 1; r <= 3; r++) {
		cp.key_reply = cp.auth_req = cp.enc = 0;
		CHECK(radio_on(0), "39 restart: round %u: BT ON", r);
		run_until(cond_cp_enc, 4000);
		CHECK(cp.up && cp.enc && cp.creates == r && !strcmp(recon_word(), "done"),
		      "39 restart: round %u: the unit pages and reconnects the phone (pages %u, recon=%s)", r, cp.creates, recon_word());
		run_ms(500);
		radio_off();
		cp.up = 0;
		CHECK(!strcmp(recon_word(), "off"), "39 restart: round %u: BT OFF: recon=off", r);
	}
	/* BT OFF while a page is under way, then BT ON: it pages again */
	cp.answer = 0;
	radio_on(0);
	run_ms(1500);
	c0 = cp.creates;
	CHECK(cp.page_due_us != 0 && !strcmp(recon_word(), "paging"), "39 restart: paging (an away phone)");
	radio_off();
	run_ms(200);
	radio_on(0);
	run_ms(1500);
	CHECK(cp.creates == c0 + 1 && !strcmp(recon_word(), "paging"), "39 restart: BT OFF while paging, BT ON: paging again (%u)",
	      cp.creates - c0);
	radio_off();
	run_ms(200);
	heap_get_stats(&gheap, &h1);
	CHECK(h1.used == h0.used && gheap.bad_frees == 0 && heap_check(&gheap) == 0,
	      "39 restart: the global heap is back to %u bytes used (%u)", h0.used, h1.used);
	if (verbose)
		log_dump(0);
}

/* 40: no stored key: no paging; the last phone is the last one used (A2DP signalling opened), not the last one
 * paired */
static void t_recon_nokey(void *arg)
{
	char line[80];
	uint32_t k;

	(void)arg;
	unit_boot(1000, 1);
	log_len = 0;
	bt_cmd("RECONNECT");
	recon_reply(line, sizeof(line));
	CHECK(!strcmp(line, "@@BT reconnect rc=0c"), "40 no key: BT RECONNECT with the radio off: %s", line);
	radio_on(0);
	run_ms(35000);
	CHECK(cp.creates == 0 && !strcmp(recon_word(), "off") && !log_has("bt: reconnect:"),
	      "40 no key: no page in 35 s, recon=off, nothing logged");
	log_len = 0;
	bt_cmd("RECONNECT");
	recon_reply(line, sizeof(line));
	CHECK(!strcmp(line, "@@BT reconnect rc=02"), "40 no key: BT RECONNECT without a stored phone: %s", line);
	/* phone A pairs, then phone B (stored last), then A connects again: A is the last phone */
	for (k = 0; k < 2; k++) {
		cp_reset();
		if (k) {
			memcpy(cp.addr, PHONE2_ADDR, 6);
			cp.handle = 0x002B;
			memset(cp.key, 0x5A, 16);
		}
		cp_connect();
		run_until(cond_cp_up, 500);
		pair_mode();
		cp_authenticate();
		run_until(cond_ssp_done, 1500);
		run_ms(100);
		cp_disconnect(0x13);
		run_until(cond_cp_down, 500);
		run_ms(50);
	}
	cp_reset();
	cp.handle = 0x002C;
	cp_connect();
	run_until(cond_cp_up, 500);
	cp_authenticate();
	run_until(cond_cp_authed, 1500);
	run_ms(100);
	/* it opens A2DP signalling: that makes it the last phone (plan 11 F14: not the encryption) */
	pa_reset();
	pa_signalling();
	run_ms(100);
	CHECK(cp.key_reply == 1 && cp.enc, "40 no key: two phones paired, the first one connects again with its key");
	cp_disconnect(0x13);
	run_until(cond_cp_down, 500);
	radio_off();
	if (verbose)
		log_dump(0);
}

static void t_recon_last(void *arg)
{
	(void)arg;
	unit_boot(1000, 1);
	radio_on(0);
	CHECK(log_has("bt: reconnect: paging 02:00:00:05:d3:5e for 30 s"),
	      "40 last phone: the reconnect pages the phone used last (..:d3:5e), not the one paired last (..:32:11)");
	radio_off();
	if (verbose)
		log_dump(0);
}

/* 41: corners of the reconnect (review 2026-11-14); arg: the corner. A page goes on after an Accept and ends
 * later with its own result: BTstack must keep sending commands. With BBLib2 the port gave BTstack the command
 * slot of a held Create_Connection back (only on a Connection Complete of the paged address that is not the
 * Accept's); our controller reports a free slot in every answer, so the port never has to (nops 0) */
enum { RC_OTHER, RC_SAME_CANCEL, RC_SAME_TIMEOUT, RC_REFUSED, RC_LATE, RC_DOWN, RC_FORGET };

/* BTstack still sends commands: BT DISCONNECT puts a Disconnect out */
static int recon_cmds_flow(void)
{
	uint32_t m = mark_cmds();

	bt_cmd("DISCONNECT");
	run_ms(300);
	return cmd_count(0x0406, m) >= 1;
}

static void t_recon_corner(void *arg)
{
	uint32_t c = *(uint32_t *)arg, c0, t0;
	struct bt_port_stats ps;
	char line[80];

	unit_boot(1000, 1);
	switch (c) {
	case RC_OTHER:			/* another device connects during a page to an away phone; the page times out */
		cp.ignore_cancel = 1;
		radio_on(0);
		run_until(cond_cp_created, 2000);
		run_ms(300);
		memcpy(cp.addr, PHONE2_ADDR, 6);
		cp.handle = 0x002B;
		cp_connect();
		run_until(cond_cp_up, 500);
		run_ms(500);
		CHECK(cp.up && cp.cancels == 1 && !strcmp(recon_word(), "off") &&
		      log_has("bt: reconnect: 02:00:00:0b:32:11 connected first, paging stopped"),
		      "41 other: a second device connects during the page: accepted, paging stopped, the page cancelled (%u), recon=%s",
		      cp.cancels, recon_word());
		run_ms(5500);
		bt_port_get_stats(&ps);
		CHECK(log_has("page 1: no answer (04)") && ps.nops == 0,
		      "41 other: the page ends with its page timeout later; the port's slot bookkeeping never steps in (%u)",
		      ps.nops);
		CHECK(recon_cmds_flow(), "41 other: BTstack sends commands again (Disconnect)");
		break;
	case RC_SAME_CANCEL:		/* the phone connects during our page; the page ends only at our cancel */
	case RC_SAME_TIMEOUT:		/* ... or, the cancel ignored, at its page timeout */
		cp.page_goes_on = 1;
		cp.ignore_cancel = c == RC_SAME_TIMEOUT;
		radio_on(0);
		run_until(cond_cp_created, 2000);
		run_ms(300);
		t0 = uptime_ms();
		cp_connect();
		run_until(cond_cp_up, 500);
		run_ms(400);
		CHECK(cp.up && cp.cancels == 1 && !strcmp(recon_word(), "done"),
		      "41 %s: the phone connects during the page, the page is cancelled (%u)", c == RC_SAME_CANCEL ? "cancel" : "timeout",
		      cp.cancels);
		cp_authenticate();
		run_until(cond_cp_authed, 8000);
		CHECK(cp.enc && cp.key_reply == 1, "41 %s: the phone's link is authenticated and encrypted after %u ms",
		      c == RC_SAME_CANCEL ? "cancel" : "timeout", uptime_ms() - t0);
		bt_port_get_stats(&ps);
		CHECK(ps.nops == 0, "41 %s: the port's slot bookkeeping never steps in (%u)",
		      c == RC_SAME_CANCEL ? "cancel" : "timeout", ps.nops);
		CHECK(recon_cmds_flow(), "41 %s: BTstack sends commands again (Disconnect)", c == RC_SAME_CANCEL ? "cancel" : "timeout");
		break;
	case RC_REFUSED:		/* the first page refused in its Command Status: the next one after 2.5 s */
		host_hcictl_cs_fail_op = 0x0405;
		host_hcictl_cs_fail_status = 0x0C;
		radio_on(0);
		run_ms(1300);
		t0 = uptime_ms();
		CHECK(log_has("bt: reconnect: page 1 refused (0c)") && cp.creates == 0 && !strcmp(recon_word(), "paging"),
		      "41 refused: page 1 refused in its Command Status, logged, still paging");
		run_ms(2200);
		c0 = cp.creates;
		run_ms(600);
		CHECK(c0 == 0 && cp.creates == 1, "41 refused: page 2 goes out 2.5 s later (%u before, %u after)", c0, cp.creates);
		break;
	case RC_LATE:			/* a page answered after BT PAIR stopped the reconnect */
		cp.answer = 1;
		cp.page_ms = 2000;
		cp.ignore_cancel = 1;
		radio_on(0);
		run_until(cond_cp_created, 2000);
		run_ms(300);
		bt_cmd("PAIR 30");
		run_ms(2500);
		CHECK(log_has("bt: reconnect: page 1 answered after the stop, link dropped") && !cp.up && cp.disc_cmds == 1 &&
		      !strcmp(recon_word(), "off") && bt_host_links() == 0,
		      "41 late: the answer after the stop is not adopted: the link dropped (%u Disconnect), recon=%s", cp.disc_cmds,
		      recon_word());
		break;
	case RC_DOWN:			/* our link drops before it is encrypted */
		cp.answer = 1;
		cp.page_ms = 600;
		radio_on(0);
		run_until(cond_cp_up, 3000);
		cp_disconnect(0x13);
		run_ms(500);
		CHECK(!strcmp(recon_word(), "paging") && log_has("bt: reconnect: link down before encryption (13)") &&
		      log_has("bt: reconnect: trying again for 30 s (link down before encryption)"),
		      "41 down: the link drops before encryption (13, not the key): paging again, recon=%s", recon_word());
		run_until(cond_cp_enc, 5000);
		CHECK(cp.creates == 2 && cp.enc && !strcmp(recon_word(), "done"),
		      "41 down: the second page is answered and encrypted (%u pages), recon=%s", cp.creates, recon_word());
		break;
	case RC_FORGET:			/* BT FORGET while paging: no more pages */
		radio_on(0);
		run_until(cond_cp_created, 2000);
		run_ms(300);
		log_len = 0;
		bt_cmd("FORGET");
		run_ms(500);
		line[0] = 0;
		if (log_find("@@BT forget ", 0) >= 0)
			log_line(log_find("@@BT forget ", 0), line, sizeof(line));
		c0 = cp.creates;
		run_ms(30000);
		CHECK(!strcmp(line, "@@BT forget keys=1/0") && log_has("bt: reconnect: stopped (BT FORGET)") && cp.creates == c0 &&
		      !strcmp(recon_word(), "off"),
		      "41 forget: BT FORGET during the page (%s): stopped, no page in 30 s, recon=%s", line, recon_word());
		break;
	}
	CHECK(gheap.bad_frees == 0 && heap_check(&gheap) == 0, "41 corner %u: the heap is consistent", c);
	if (verbose)
		log_dump(0);
}

/* 68: plan 23, auto connect. Each case boots on a flash where the phone was paired (t_classic_pair). ac_link: the
 * radio starts, the phone connects itself before D7's first page (D7 stops: "connected first") and is encrypted
 * with its stored key; ac_drop then ends that link with a reason, as the controller reports a supervision
 * timeout (08) or an LMP response timeout (22) */
enum { AC_START_OFF, AC_D7_OFF, AC_DROP_08, AC_DROP_22, AC_DROP_OTHER, AC_OTHER, AC_PAIR, AC_SETTING_OFF, AC_SELF,
       AC_ANSWER };

static int ac_link(void)
{
	cp.key_reply = cp.enc = 0;
	if (!cp.up) {
		cp_connect();
		run_until(cond_cp_up, 500);
	}
	cp_authenticate();
	run_until(cond_cp_authed, 1500);
	return cp.up && cp.enc && cp.key_reply == 1;
}

/* the link drops with reason r; the time it went (ms) */
static uint32_t ac_drop(uint8_t r)
{
	cp_disconnect(r);
	run_until(cond_cp_down, 500);
	return uptime_ms();
}

/* run ms in 50 ms steps; the times (ms after t0) the pages went out into at[], how many */
static uint32_t ac_pages(uint32_t t0, uint32_t ms, uint32_t *at, uint32_t max)
{
	uint32_t i, n = 0, last = cp.creates;

	for (i = 0; i < ms / 50U; i++) {
		run_ms(50);
		if (cp.creates != last && n < max)
			at[n++] = uptime_ms() - t0;
		last = cp.creates;
	}
	return n;
}

static void t_autoconn(void *arg)
{
	static const char *const nm[] = { "start off", "D7 off", "drop 08", "drop 22", "drop 13 15", "other", "pair",
					  "setting off", "self", "answer" };
	uint32_t c = *(uint32_t *)arg, at[32], n, i, t0, c0, gaps_ok = 1;
	char line[80];

	unit_boot(1000, 1);
	switch (c) {
	case AC_START_OFF:		/* off at the start: no D7, BT RECONNECT refused; the phone still connects */
		cur_settings.auto_connect = 0;
		radio_on(0);
		run_ms(35000);
		CHECK(cp.creates == 0 && !strcmp(recon_word(), "off") && !log_has("bt: reconnect:"),
		      "68 %s: no page in 35 s after the start, recon=off, nothing logged (%u pages)", nm[c], cp.creates);
		log_len = 0;
		bt_cmd("RECONNECT");
		recon_reply(line, sizeof(line));
		CHECK(!strcmp(line, "@@BT reconnect rc=0c"), "68 %s: BT RECONNECT refused: %s", nm[c], line);
		CHECK(ac_link(), "68 %s: the phone connects itself and is encrypted with its key", nm[c]);
		t0 = ac_drop(0x08);
		run_ms(60000);
		CHECK(cp.creates == 0 && !log_has("out of range"), "68 %s: its link times out (08): no search (%u pages in 60 s)",
		      nm[c], cp.creates);
		break;
	case AC_D7_OFF:			/* on at the start: D7 pages; AUTOCONN OFF stops it */
		radio_on(0);
		run_until(cond_cp_created, 2000);
		CHECK(!strcmp(recon_word(), "paging") && cp.creates == 1, "68 %s: D7 pages with the setting on (recon=%s)", nm[c],
		      recon_word());
		run_ms(6000);
		cmd_handle("@@TBX AUTOCONN OFF");
		run_ms(400);			/* the next 250 ms tick */
		CHECK(cur_settings.auto_connect == 0 && log_has("@@AUTOCONN off") &&
		      log_has("bt: reconnect: stopped (auto connect off)") && !strcmp(recon_word(), "off"),
		      "68 %s: AUTOCONN OFF while D7 pages: stopped, recon=%s", nm[c], recon_word());
		c0 = cp.creates;
		run_ms(30000);
		CHECK(cp.creates == c0, "68 %s: no page after (%u)", nm[c], cp.creates - c0);
		break;
	case AC_DROP_08:		/* the search: a page 5 s after the drop, then every 30 s for 10 minutes */
	case AC_DROP_22:
		CHECK(radio_on(0) && ac_link() && log_has("bt: reconnect: the phone connected first, paging stopped"),
		      "68 %s: the phone connected first (D7 stopped), encrypted", nm[c]);
		c0 = cp.creates;
		t0 = ac_drop(c == AC_DROP_08 ? 0x08 : 0x22);
		CHECK(log_has(c == AC_DROP_08 ? "bt: reconnect: 02:00:00:05:d3:5e out of range (08): one page every 30 s for 10 min" :
			      "bt: reconnect: 02:00:00:05:d3:5e out of range (22): one page every 30 s for 10 min") &&
		      !strcmp(recon_word(), "search"), "68 %s: the search starts, recon=%s", nm[c], recon_word());
		if (c == AC_DROP_22) {
			n = ac_pages(t0, 70000, at, NELEM(at));
			CHECK(n == 3 && at[0] >= 5000 && at[0] <= 5300 && at[1] - at[0] >= 30000 && at[1] - at[0] <= 30300 &&
			      at[2] - at[1] >= 30000 && at[2] - at[1] <= 30300,
			      "68 %s: pages at %u, %u, %u ms after the drop (5 s, then every 30 s)", nm[c], at[0], n > 1 ? at[1] : 0,
			      n > 2 ? at[2] : 0);
			radio_off();
			CHECK(!strcmp(recon_word(), "off"), "68 %s: BT OFF ends the search, recon=%s", nm[c], recon_word());
			break;
		}
		n = ac_pages(t0, 602000, at, NELEM(at));
		for (i = 1; i < n; i++)
			gaps_ok &= at[i] - at[i - 1] >= 30000 && at[i] - at[i - 1] <= 30300;
		CHECK(n == 20 && cp.creates - c0 == 20 && at[0] >= 5000 && at[0] <= 5300 && gaps_ok &&
		      at[n - 1] + 5120 <= 600000,
		      "68 %s: 20 pages (%u): the first %u ms after the drop, then every 30 s, the last (%u ms) ends within 10 min",
		      nm[c], n, n ? at[0] : 0, n ? at[n - 1] : 0);
		CHECK(log_has("page 20: no answer (04)") &&
		      log_has("bt: reconnect: no answer in 600 s (20 pages); the phone can still connect") &&
		      !strcmp(recon_word(), "failed"), "68 %s: the end logged, recon=%s", nm[c], recon_word());
		CHECK(host_hcictl_scan_enable == 2, "68 %s: page scan stayed on (scan enable %u)", nm[c], host_hcictl_scan_enable);
		c0 = cp.creates;
		run_ms(120000);
		CHECK(cp.creates == c0, "68 %s: no page in the 2 minutes after (%u)", nm[c], cp.creates - c0);
		CHECK(ac_link(), "68 %s: the phone comes back later and connects itself", nm[c]);
		break;
	case AC_DROP_OTHER:		/* ended on purpose (13 the phone, 15 its power off): no search */
		radio_on(0);
		for (i = 0; i < 2; i++) {
			CHECK(ac_link(), "68 %s: the phone is connected (%u)", nm[c], i);
			c0 = cp.creates;
			ac_drop(i ? 0x15 : 0x13);
			run_ms(60000);
			CHECK(cp.creates == c0 && !log_has("out of range") && strcmp(recon_word(), "search"),
			      "68 %s: reason %02x: no search, no page in 60 s (%u), recon=%s", nm[c], i ? 0x15 : 0x13,
			      cp.creates - c0, recon_word());
		}
		break;
	case AC_OTHER:			/* another device connects during the search: stopped; its own timeout: no search */
	case AC_PAIR:			/* pairing mode stops it */
	case AC_SETTING_OFF:		/* AUTOCONN OFF stops it */
	case AC_SELF:			/* the phone connects itself during the search: accepted, the search over */
		radio_on(0);
		ac_link();
		t0 = ac_drop(0x08);
		n = ac_pages(t0, 12000, at, NELEM(at));
		CHECK(n == 1 && !cp.page_due_us && !strcmp(recon_word(), "search"),
		      "68 %s: the first page of the search went and timed out (%u), recon=%s", nm[c], n, recon_word());
		if (c == AC_OTHER) {
			memcpy(cp.addr, PHONE2_ADDR, 6);
			cp.handle = 0x002B;
			cp_connect();
			run_until(cond_cp_up, 500);
			run_ms(200);
			CHECK(cp.up && bt_host_links() == 1 && !strcmp(recon_word(), "off") &&
			      log_has("bt: reconnect: 02:00:00:0b:32:11 connected first, paging stopped"),
			      "68 %s: a second device connects: accepted, the search stopped, recon=%s", nm[c], recon_word());
			cp_disconnect(0x08);
			run_until(cond_cp_down, 500);
			CHECK(log_count("out of range", 0) == 1, "68 %s: its link times out: no search (not the last phone, never encrypted)", nm[c]);
		} else if (c == AC_PAIR) {
			bt_cmd("PAIR 30");
			run_ms(200);
			CHECK(log_has("bt: reconnect: stopped (pairing mode)") && !strcmp(recon_word(), "off"),
			      "68 %s: BT PAIR stops the search, recon=%s", nm[c], recon_word());
		} else if (c == AC_SETTING_OFF) {
			cmd_handle("@@TBX AUTOCONN OFF");
			run_ms(400);
			CHECK(log_has("@@AUTOCONN off") && log_has("bt: reconnect: stopped (auto connect off)") &&
			      !strcmp(recon_word(), "off"), "68 %s: AUTOCONN OFF stops the search, recon=%s", nm[c], recon_word());
		} else {
			cp.key_reply = cp.enc = 0;
			cp_connect();
			run_until(cond_cp_up, 500);
			cp_authenticate();
			run_until(cond_cp_authed, 1500);
			CHECK(cp.up && cp.enc && cp.key_reply == 1 && cp.accepted >= 2 && !strcmp(recon_word(), "done") &&
			      log_has("bt: reconnect: the phone connected first, paging stopped"),
			      "68 %s: the phone connects itself during the search: accepted, encrypted, recon=%s", nm[c],
			      recon_word());
		}
		c0 = cp.creates;
		run_ms(70000);
		CHECK(cp.creates == c0, "68 %s: no page in the 70 s after (%u)", nm[c], cp.creates - c0);
		if (c == AC_SELF) {	/* its next timeout: a new search */
			t0 = ac_drop(0x22);
			n = ac_pages(t0, 6000, at, NELEM(at));
			CHECK(n == 1 && log_count("out of range", 0) == 2 && !strcmp(recon_word(), "search"),
			      "68 %s: its next timeout starts a new search, a page 5 s later (%u), recon=%s", nm[c], n, recon_word());
		}
		break;
	case AC_ANSWER:			/* back in range: a page of the search is answered, encrypted with the key */
		radio_on(0);
		ac_link();
		t0 = ac_drop(0x08);
		run_ms(20000);
		cp.answer = 1;
		cp.page_ms = 600;
		cp.key_reply = cp.enc = 0;
		run_until(cond_cp_enc, 20000);
		CHECK(cp.up && cp.enc && cp.key_reply == 1 && cp.creates == 2 && !strcmp(recon_word(), "done") &&
		      log_has("bt: reconnect: page 2 answered") && uptime_ms() - t0 >= 35000 && uptime_ms() - t0 <= 36500,
		      "68 %s: the second page (35 s after the drop) is answered, the link encrypted after %u ms, recon=%s", nm[c],
		      uptime_ms() - t0, recon_word());
		c0 = cp.creates;
		run_ms(40000);
		CHECK(cp.creates == c0 && cp.up && bt_host_links() == 1, "68 %s: no more pages, the link stays", nm[c]);
		break;
	}
	CHECK(gheap.bad_frees == 0 && heap_check(&gheap) == 0, "68 %s: the heap is consistent", nm[c]);
	if (verbose)
		log_dump(0);
}

/* 49: the retry of D7 (unit 1, plan 11 step 5.3: the phone's Bluetooth was still starting, our page was answered
 * but the link was not encrypted within 20 s, and D7 gave up). A link our page made that fails before encryption
 * for a reason other than the key starts one more 30 s window of pages, once per start; a failed key does not.
 * The phone leaves Authentication_Requested unanswered (cp.auth_silent). D7 decides the drop after 20 s and its
 * Disconnect goes out at once: our controller reports a free command slot in every answer (BBLib2 kept the
 * authentication in its slot queue, so there the Disconnect waited until the controller ended it with
 * Authentication_Complete 22 after 30 s); then the link goes down and the second window pages. BTstack drops a link without an L2CAP channel itself 10 s after it came up unless ACL data came
 * meanwhile (l2cap_check_classic_timeout, one check): the link of step 5.3 lasted 20 s, so that phone sent
 * something; here one L2CAP Echo Request 1 s into the first link. The second link of "never" gets none: BTstack
 * drops it at 10 s (link down before encryption, 16), the other path to the same rule. */
enum { RR_LATE, RR_NEVER, RR_DOWN_KEY, RR_KEY };

static void t_recon_retry(void *arg)
{
	uint32_t c = *(uint32_t *)arg, t_up, t_drop, c0;
	static const char *const nm[] = { "late", "never", "down 05", "key" };

	unit_boot(1000, 1);
	cp.answer = 1;
	cp.page_ms = 600;
	ph.accept_av = 1;
	switch (c) {
	case RR_LATE:			/* the first link is never encrypted, the second is */
	case RR_NEVER:			/* no link is ever encrypted */
		cp.auth_silent = c == RR_LATE ? 1U : 0xFFFFFFFFU;
		radio_on(0);
		run_until(cond_cp_up, 3000);
		t_up = uptime_ms();
		run_ms(1000);
		{
			static const uint8_t echo[] = { 0x08, 0x31, 0x00, 0x00 };	/* Echo Request, no data */

			acl_up(cp.handle, 1, echo, sizeof(echo));
		}
		run_ms(18500);
		CHECK(cp.up && cp.creates == 1 && cp.auth_req == 1 && !strcmp(recon_word(), "done") &&
		      !log_has("not encrypted in time"), "49 %s: link up, not encrypted, still held 19.5 s later", nm[c]);
		run_ms(800);
		CHECK(log_has("bt: reconnect: not encrypted in time (ff), link dropped") &&
		      log_has("bt: reconnect: trying again for 30 s (not encrypted in time)") && !strcmp(recon_word(), "paging") &&
		      cp.creates == 1, "49 %s: after 20 s (BT_CONNECT_WAIT_MS) the link is given up, paging again, recon=%s", nm[c],
		      recon_word());
		run_until(cond_cp_down, 12000);
		t_drop = uptime_ms() - t_up;
		CHECK(!cp.up && cp.disc_cmds == 1 && t_drop >= 19500 && t_drop <= 21500 && cp.creates == 1,
		      "49 %s: the Disconnect goes out at once (no command slot held): link down %u ms after it came up, no "
		      "page while it was up", nm[c], t_drop);
		run_until(cond_cp_up, 4000);
		CHECK(cp.up && cp.creates == 2 && uptime_ms() - t_up - t_drop >= 600,
		      "49 %s: page 2 once the old link is gone (2.5 s after the decision passed), answered %u ms after the drop",
		      nm[c], uptime_ms() - t_up - t_drop);
		if (c == RR_LATE) {
			run_until(cond_cp_enc, 2000);
			CHECK(cp.enc && cp.key_reply == 1 && !strcmp(recon_word(), "done") && log_has("bt: reconnect: link encrypted"),
			      "49 late: the second link is encrypted with the stored key, recon=%s", recon_word());
			run_ms(3300);
			CHECK(!strcmp(av_state(), "open") && log_has("the unit opens it (00)"),
			      "49 late: A2DP opened by the unit (%s)", av_state());
		} else {
			t_up = uptime_ms();
			run_until(cond_cp_down, 35000);
			CHECK(!cp.up && cp.disc_cmds == 2 && uptime_ms() - t_up >= 9500 && uptime_ms() - t_up <= 10600 &&
			      !strcmp(recon_word(), "failed") && log_count("bt: reconnect: not encrypted in time", 0) == 1 &&
			      log_has("bt: reconnect: link down before encryption (16)"),
			      "49 never: the second link (no data from the phone) dropped by BTstack after %u ms, no second retry, "
			      "recon=%s", uptime_ms() - t_up, recon_word());
		}
		c0 = cp.creates;
		run_ms(60000);
		CHECK(cp.creates == c0 && log_count("trying again", 0) == 1,
		      "49 %s: exactly one retry: no page in the next 60 s (%u), %u retry lines", nm[c], cp.creates - c0,
		      log_count("trying again", 0));
		break;
	case RR_DOWN_KEY:		/* the link drops before encryption with Authentication Failure: no retry */
		cp.auth_silent = 0xFFFFFFFFU;
		radio_on(0);
		run_until(cond_cp_up, 3000);
		run_ms(300);
		cp_disconnect(0x05);
		run_ms(40000);
		CHECK(cp.creates == 1 && !strcmp(recon_word(), "failed") && log_has("link down before encryption (05)") &&
		      !log_has("trying again"), "49 down 05: the link down with Authentication Failure: no retry (%u pages), recon=%s",
		      cp.creates, recon_word());
		break;
	case RR_KEY:			/* Authentication Complete with an error: the stored key failed, no retry */
		cp.auth_fail = 0x05;
		radio_on(0);
		run_until(cond_cp_up, 3000);
		run_ms(2000);
		CHECK(cp.key_reply == 1 && !cp.enc && log_has("bt: reconnect: the stored key failed (05), link dropped") &&
		      !strcmp(recon_word(), "failed"), "49 key: the stored key failed: link dropped, recon=%s", recon_word());
		run_ms(40000);
		CHECK(cp.creates == 1 && !log_has("trying again"), "49 key: no retry (%u pages)", cp.creates);
		break;
	}
	CHECK(gheap.bad_frees == 0 && heap_check(&gheap) == 0, "49 %s: the heap is consistent", nm[c]);
	if (verbose)
		log_dump(0);
}

/* ---- the driver ---- */

/* ---- plan 11: the update link (bt/bt_upd.c, platform/updstep.c, app/slot.c, platform/flash.c) ----------------
 *
 * The PC is a second classic peer (the cp peer with its own address, key and handle) that speaks RFCOMM
 * by hand over an L2CAP channel on PSM 3 (the channel CH_RFCOMM of the phone's table; its signalling is the
 * phone's pa_on_sig): SABM and UA on DLCI 0, a PN with credit based flow control (CL 0xF0, the credits the PC gives
 * the unit), SABM on DLCI 14 (server channel 7), the MSC exchange, then UIH frames. Frames carry the FCS (CRC-8 of
 * GSM 07.10: over address and control, plus the length for SABM, UA, DISC), the credit byte rides in a UIH with P/F
 * set. The PC gives one credit back for every data packet of the unit; the unit's credits for the PC are counted
 * (rf.credits) and the PC never sends without one (rf.overrun counts the times it had none and sent anyway).
 *
 * On top of it the TBXF frames of the updater (tf_call): stop and wait, every frame in packets of 667 bytes at
 * most, a burst as long as credits last (the receive ring sees what a PC sends). The firmware's real slot.c runs on
 * the real flash code (the 16 MiB array behind stage 1) with a file table as our install leaves it. */

static const uint8_t PC_ADDR[6] = { 0x31, 0x6a, 0x06, 0x00, 0x00, 0x02 };	/* 02:00:00:06:6A:31 */

static uint32_t rf_dlci = 14U;		/* server channel 7; plan 25 (cases 69 to 71): 16, channel 8 */
#define RF_DLCI rf_dlci
#define RF_PSM  3U

static struct {
	uint32_t mux_up, dlc_up, dm, disc_rx, bad_fcs, ua;
	uint32_t pn_seen, pn_mtu, pn_credits, pn_flow;
	uint32_t msc_cmd, msc_rsp;
	int32_t credits, max_credits;	/* the credits the PC holds for sending to the unit */
	uint32_t overrun, packets, bytes_out, packets_in;
	uint32_t grants_in;		/* credits the unit gave the PC in all */
	char rx[4096];
	uint32_t nrx;
	char ready[200];
} rf;

static void rf_reset(void) { memset(&rf, 0, sizeof(rf)); }

static uint8_t rf_fcs(const uint8_t *p, uint32_t n)
{
	uint8_t c = 0xFF;
	uint32_t i, k;

	for (i = 0; i < n; i++) {
		c ^= p[i];
		for (k = 0; k < 8; k++)
			c = (uint8_t)(c & 1 ? (c >> 1) ^ 0xE0 : c >> 1);
	}
	return (uint8_t)(0xFF - c);
}

/* one RFCOMM frame to the unit: dlci, control (with P/F as it goes on the air), the payload, the credit byte if
 * with_credit (UIH with P/F set) */
static void rf_tx(uint32_t dlci, uint8_t ctl, const uint8_t *d, uint32_t n, int with_credit, uint8_t credit)
{
	uint8_t f[8 + 700];
	uint32_t k = 0, body = n;		/* the length field does not count the credit byte */

	f[k++] = (uint8_t)(dlci << 2 | 3);		/* EA, C/R = 1: the PC is the initiator */
	f[k++] = ctl;
	if (body < 128) {
		f[k++] = (uint8_t)(body << 1 | 1);
	} else {
		f[k++] = (uint8_t)((body & 0x7F) << 1);
		f[k++] = (uint8_t)(body >> 7);
	}
	if (with_credit)
		f[k++] = credit;
	if (n)
		memcpy(f + k, d, n);
	k += n;
	/* SABM, UA, DISC: address, control and length; UIH: address and control */
	f[k] = (ctl & 0xEF) == 0xEF ? rf_fcs(f, 2) : rf_fcs(f, body < 128 ? 3U : 4U);
	k++;
	acl_up_big(cp.handle, ph.ch[CH_RFCOMM].theirs, f, k);
}

static void rf_credit(uint8_t n)
{
	rf_tx(RF_DLCI, 0xFF, 0, 0, 1, n);
}

/* a frame from the unit on the RFCOMM channel */
static void rf_on_data(const uint8_t *p, uint32_t n)
{
	uint32_t dlci, hdr, len, ctl, fcs_n, cb;
	const uint8_t *d;

	if (n < 4)
		return;
	dlci = p[0] >> 2;
	ctl = p[1];
	if (p[2] & 1) {
		len = p[2] >> 1;
		hdr = 3;
	} else {
		len = (uint32_t)(p[2] >> 1) | (uint32_t)p[3] << 7;
		hdr = 4;
	}
	cb = (ctl & 0xEF) == 0xEF && dlci != 0 && (ctl & 0x10) ? 1U : 0U;	/* the credit byte before the data */
	if (hdr + cb + len + 1 > n)
		return;
	fcs_n = (ctl & 0xEF) == 0xEF ? 2U : hdr;
	if (rf_fcs(p, fcs_n) != p[hdr + cb + len]) {
		rf.bad_fcs++;
		if (verbose)
			printf("     badfcs: %02x %02x %02x %02x n %u\n", p[0], p[1], p[2], p[3], n);
	}
	d = p + hdr;
	switch (ctl & 0xEF) {
	case 0x63:			/* UA */
		rf.ua++;
		if (dlci == 0)
			rf.mux_up = 1;
		else if (dlci == RF_DLCI)
			rf.dlc_up = 1;
		return;
	case 0x0F:			/* DM */
		rf.dm++;
		return;
	case 0x43:			/* DISC */
		rf.disc_rx++;
		rf_tx(dlci, 0x73, 0, 0, 0, 0);
		return;
	case 0xEF:			/* UIH */
		break;
	default:
		return;
	}
	if (dlci == 0) {		/* multiplexer message: type, length, data */
		uint8_t type = d[0] >> 2, cr = d[0] >> 1 & 1, ml = d[1] >> 1, m[16];

		if (len < 2U + ml || ml > 12)
			return;
		if (type == 0x20) {	/* PN */
			rf.pn_seen++;
			rf.pn_flow = d[3];
			rf.pn_mtu = (uint32_t)(d[6] | d[7] << 8);
			rf.pn_credits = d[9];
		} else if (type == 0x38 && cr) {	/* MSC command: answer with the same signals */
			rf.msc_cmd++;
			m[0] = (uint8_t)(0x38 << 2 | 1);	/* MSC response: C/R 0 */
			m[1] = d[1];
			memcpy(m + 2, d + 2, ml);
			rf_tx(0, 0xEF, m, 2U + ml, 0, 0);
		} else if (type == 0x38) {
			rf.msc_rsp++;
		}
		return;
	}
	if (dlci != RF_DLCI)
		return;
	if (cb) {			/* P/F: the first byte is a credit grant */
		rf.credits += d[0];
		rf.grants_in += d[0];
		if (rf.credits > rf.max_credits)
			rf.max_credits = rf.credits;
		d++;
	}
	if (len) {
		rf.packets_in++;
		if (rf.nrx + len < sizeof(rf.rx)) {
			memcpy(rf.rx + rf.nrx, d, len);
			rf.nrx += len;
		}
		rf_credit(1);		/* every packet of the unit is paid for with a credit back */
	}
}

static void rf_text(char *out, size_t n)
{
	char *nl;

	out[0] = 0;
	rf.rx[rf.nrx] = 0;
	nl = memchr(rf.rx, '\n', rf.nrx);
	if (!nl)
		return;
	if ((size_t)(nl - rf.rx) >= n)
		return;
	memcpy(out, rf.rx, (size_t)(nl - rf.rx));
	out[nl - rf.rx] = 0;
	rf.nrx -= (uint32_t)(nl - rf.rx) + 1U;
	memmove(rf.rx, nl + 1, rf.nrx);
}

static int cond_rf_ready(void)
{
	char l[200];

	if (!rf.ready[0]) {
		rf_text(l, sizeof(l));
		if (!strncmp(l, "@@READY", 7))
			strcpy(rf.ready, l);
	}
	return rf.ready[0] != 0;
}
static int cond_rf_l2_open(void) { return ph.ch[CH_RFCOMM].open; }
static int cond_rf_mux(void) { return rf.mux_up; }
static int cond_rf_pn(void) { return rf.pn_seen; }
static int cond_rf_dlc(void) { return rf.dlc_up || rf.dm; }
static int cond_rf_msc(void) { return rf.msc_cmd && rf.msc_rsp; }

/* the PC sends data on the channel in RFCOMM frames of at most 667 bytes, as long as it has credits; with none it
 * lets the unit run (virtual time) until a credit comes back */
static void rf_send_data(const uint8_t *d, uint32_t n)
{
	uint32_t t0, chunk;

	while (n) {
		chunk = n < BT_UPD_FRAME ? n : BT_UPD_FRAME;
		t0 = uptime_ms();
		while (rf.credits <= 0 && uptime_ms() - t0 < 3000)
			tick_ms();
		if (rf.credits <= 0)
			rf.overrun++;
		rf.credits--;
		rf.packets++;
		rf.bytes_out += chunk;
		rf_tx(RF_DLCI, 0xEF, d, chunk, 0, 0);
		d += chunk;
		n -= chunk;
	}
}

/* L2CAP channel, multiplexer, PN, the data link connection on server channel 7, the MSC exchange, then READY.
 * 1 when the unit sent READY */
static int rf_open(void)
{
	const uint8_t pn[10] = { 0x83, 0x11, (uint8_t)RF_DLCI, 0xF0, 0, 0, (uint8_t)BT_UPD_FRAME, (uint8_t)(BT_UPD_FRAME >> 8),
				 0, 7 };
	const uint8_t msc[6] = { 0xE3, 0x05, (uint8_t)(RF_DLCI << 2 | 3), 0x8D, 0, 0 };

	pa_connect_psm(CH_RFCOMM, RF_PSM);
	run_until(cond_rf_l2_open, 500);
	if (!ph.ch[CH_RFCOMM].open)
		return 0;
	rf_tx(0, 0x3F, 0, 0, 0, 0);
	run_until(cond_rf_mux, 300);
	if (!rf.mux_up)
		return 0;
	rf_tx(0, 0xEF, pn, sizeof(pn), 0, 0);
	run_until(cond_rf_pn, 300);
	if (!rf.pn_seen)
		return 0;
	rf_tx(RF_DLCI, 0x3F, 0, 0, 0, 0);
	run_until(cond_rf_dlc, 500);
	if (!rf.dlc_up)
		return 0;
	rf_tx(0, 0xEF, msc, 5, 0, 0);
	run_until(cond_rf_msc, 500);
	run_until(cond_rf_ready, 500);
	return rf.ready[0] != 0;
}

/* ---- the TBXF frames of the updater, over the channel ---- */

static uint32_t tf_seq;
static char tf_reply[200];

static uint32_t tf_crc(uint32_t at)
{
	return (uint32_t)strtoul(tf_reply + at, 0, 16);
}

/* 1: @@ACK or @@CRC for this frame; 0: @@NAK or nothing within wait_ms (tf_reply says which) */
static int tf_call(uint32_t type, uint32_t off, uint32_t len, uint32_t arg, const uint8_t *pl, uint32_t plen,
		   uint32_t wait_ms)
{
	uint8_t f[UPD_FRAME_MAX];
	char want[8], line[200];
	uint32_t t0, crc;

	tf_seq = (tf_seq + 1U) & 0xFFFFU ? (tf_seq + 1U) & 0xFFFFU : 1U;
	memcpy(f, "TBXF", 4);
	f[4] = (uint8_t)type;
	f[5] = 0;
	f[6] = (uint8_t)tf_seq;
	f[7] = (uint8_t)(tf_seq >> 8);
	memcpy(f + 8, &off, 4);
	memcpy(f + 12, &len, 4);
	memcpy(f + 16, &arg, 4);
	if (plen)
		memcpy(f + 20, pl, plen);
	crc = upd_crc32(0, f, 20U + plen);
	memcpy(f + 20 + plen, &crc, 4);
	snprintf(want, sizeof(want), " %04x", tf_seq);
	strcpy(tf_reply, "timeout");
	rf_send_data(f, 24U + plen);
	t0 = uptime_ms();
	while (uptime_ms() - t0 < wait_ms) {
		rf_text(line, sizeof(line));
		if (line[0] && (!strncmp(line, "@@ACK", 5) || !strncmp(line, "@@NAK", 5) || !strncmp(line, "@@CRC", 5)) &&
		    !strncmp(line + 5, want, 5)) {
			snprintf(tf_reply, sizeof(tf_reply), "%s", line);
			return strncmp(line, "@@NAK", 5) != 0;
		}
		tick_ms();
	}
	return 0;
}

static uint8_t upd_pad[UPD_SLOT_SIZE];	/* the image padded with 0xFF to the slot */
static uint32_t upd_image_len, upd_image_crc;
static const char *upd_image_path = "build/timebox-ownhost.bin";
static uint32_t upd_image_real;

static void upd_load_image(void)
{
	FILE *f = fopen(upd_image_path, "rb");
	uint32_t i, x = 12345;

	memset(upd_pad, 0xFF, sizeof(upd_pad));
	if (f) {
		upd_image_len = (uint32_t)fread(upd_pad, 1, sizeof(upd_pad), f);
		fclose(f);
		upd_image_real = upd_image_len > SLOT_HEADER_LEN && !memcmp(upd_pad, SLOT_HEADER, SLOT_HEADER_LEN);
	}
	if (!upd_image_real) {		/* no build in sight: a made up image of the same shape */
		memset(upd_pad, 0xFF, sizeof(upd_pad));
		memcpy(upd_pad, SLOT_HEADER "stand-in", SLOT_HEADER_LEN + 9U);
		upd_image_len = 0xA0000;
		for (i = 0x1000; i < upd_image_len; i++) {
			x = x * 1664525U + 1013904223U;
			upd_pad[i] = (i & 0xFFF) < 0x800 ? (uint8_t)(x >> 24) : 0xFF;
		}
	}
	upd_crc_init();
	upd_image_crc = upd_crc32(0, upd_pad, UPD_SLOT_SIZE);
}

static uint32_t tf_slot_crc(void)
{
	return tf_call(UPD_CRC, 0, UPD_SLOT_SIZE, 0, 0, 0, 30000) ? tf_crc(10) : 0;
}

/* the sectors first..last-1 of slot B or A (base): one ERASE frame each, then the WRITE of the non blank ones;
 * the WRITE frames sent, or -1 on a refusal */
static int tx_sectors(uint32_t first, uint32_t last, uint32_t erase)
{
	uint32_t s;
	int w = 0;

	for (s = first; s < last; s++) {
		const uint8_t *d = upd_pad + s * UPD_SECTOR;
		uint32_t blank = 1, i;

		if (erase && !tf_call(UPD_ERASE, s * UPD_SECTOR, UPD_SECTOR, 0, 0, 0, 5000))
			return -1;
		for (i = 0; i < UPD_SECTOR && blank; i++)
			blank = d[i] == 0xFF;
		if (blank)
			continue;
		if (!tf_call(UPD_WRITE, s * UPD_SECTOR, UPD_SECTOR, 0, d, UPD_SECTOR, 5000))
			return -1;
		w++;
	}
	return w;
}

/* ---- the unit: flash as our install leaves it, boot, the PC ---- */

/* the first 452 bytes of the golden file table (host_store_units.c): 14 entries */
static const uint8_t upd_golden_table[452] = {
	0x0e, 0x00, 0x00, 0x00, 0x01, 0x01, 0x42, 0x49, 0x4f, 0x53, 0x31, 0x00, 0x18, 0x00, 0x00, 0x00,
	0x00, 0x80, 0x00, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x00, 0x01, 0x00, 0x00, 0x01, 0x01, 0x47, 0x49, 0x46, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00,
	0x00, 0xe0, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x00, 0x02, 0x00, 0x00, 0x01, 0x01, 0x46, 0x4f, 0x4e, 0x54, 0x00, 0x00, 0x50, 0x04, 0x00, 0x00,
	0x00, 0x60, 0x01, 0x00, 0x60, 0x30, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x03, 0x00, 0x00, 0x01, 0x00, 0x56, 0x4f, 0x49, 0x43, 0x45, 0x00, 0x58, 0x16, 0x00, 0x00,
	0x00, 0xa0, 0x12, 0x00, 0x00, 0x67, 0x58, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x00, 0x04, 0x00, 0x00, 0x01, 0x01, 0x50, 0x52, 0x4f, 0x47, 0x00, 0x00, 0x7c, 0x03, 0x00, 0x00,
	0x00, 0x00, 0x6c, 0x00, 0xb0, 0x26, 0x0d, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x00, 0x05, 0x00, 0x00, 0x01, 0x01, 0x42, 0x4f, 0x41, 0x52, 0x44, 0x00, 0x04, 0x00, 0x00, 0x00,
	0x00, 0xf0, 0x79, 0x00, 0x40, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x06, 0x00, 0x00, 0x01, 0x01, 0x50, 0x52, 0x4f, 0x47, 0x31, 0x00, 0x7c, 0x03, 0x00, 0x00,
	0x00, 0x00, 0x7a, 0x00, 0xb0, 0x26, 0x0d, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x00, 0x07, 0x00, 0x00, 0x01, 0x01, 0x42, 0x4f, 0x41, 0x52, 0x31, 0x00, 0x04, 0x00, 0x00, 0x00,
	0x00, 0xf0, 0x87, 0x00, 0x40, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x08, 0x00, 0x00, 0x01, 0x01, 0x50, 0x46, 0x49, 0x4c, 0x45, 0x00, 0x40, 0x01, 0x00, 0x00,
	0x00, 0x00, 0x88, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x09, 0x00, 0x00, 0x01, 0x01, 0x4c, 0x45, 0x41, 0x56, 0x45, 0x00, 0xc0, 0x07, 0x00, 0x00,
	0x00, 0x00, 0x8d, 0x00, 0x00, 0xf0, 0x1e, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x0a, 0x00, 0x00, 0x01, 0x01, 0x4d, 0x4f, 0x56, 0x49, 0x45, 0x00, 0x80, 0x05, 0x00, 0x00,
	0x00, 0x00, 0xac, 0x00, 0x00, 0x00, 0x16, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x0b, 0x00, 0x00, 0x01, 0x01, 0x50, 0x49, 0x43, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
	0x00, 0x00, 0xc2, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x0c, 0x00, 0x00, 0x01, 0x01, 0x41, 0x4c, 0x41, 0x52, 0x4d, 0x00, 0x00, 0x0c, 0x00, 0x00,
	0x00, 0x00, 0xc6, 0x00, 0x00, 0x00, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x0d, 0x00, 0x00, 0x01, 0x01, 0x44, 0x49, 0x56, 0x4d, 0x00, 0x00, 0x80, 0x02, 0x00, 0x00,
	0x00, 0x00, 0xf6, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
	0x01, 0x0e, 0x00, 0x00,
};

static void upd_set_name(uint8_t *t, uint32_t i, const char *n)
{
	uint32_t k, end = 0;

	for (k = 0; k < 6; k++) {
		if (!n[k])
			end = 1;
		t[4 + 32 * i + 2 + k] = end ? 0 : (uint8_t)n[k];
	}
}

/* what is in slot B at the start: 0 blank, 1 an older image (header, other build id), 2 the new image */
enum { SB_BLANK, SB_OLD, SB_NEW };

/* the flash of an installed unit: the 14 entry table (PROG = slot A, PROG1 = the stock program), the stock
 * program's id, an older build in slot A, slot B as asked */
static void upd_flash_install(uint32_t slot_b)
{
	uint8_t *t = sh->chip + FLASH_TABLE;
	uint8_t old[0x2000];

	flash_blank();
	memset(t, 0xFF, FLASH_TABLE_BYTES);
	memcpy(t, upd_golden_table, sizeof(upd_golden_table));
	upd_set_name(t, 4, "PROG1");
	upd_set_name(t, 5, "BOAR1");
	upd_set_name(t, 6, "PROG");
	upd_set_name(t, 7, "BOARD");
	memcpy(sh->chip + SLOT_STOCK, SLOT_STOCK_ID, sizeof(SLOT_STOCK_ID) - 1);
	memcpy(old, upd_pad, sizeof(old));
	memcpy(old + SLOT_HEADER_LEN, "old-build", 9);
	memcpy(sh->chip + SLOT_A, old, sizeof(old));
	if (slot_b == SB_OLD)
		memcpy(sh->chip + SLOT_B, old, sizeof(old));
	else if (slot_b == SB_NEW)
		memcpy(sh->chip + SLOT_B, upd_pad, UPD_SLOT_SIZE);
}

/* a power cycle with a prepared flash: slot_boot as main() would call it, the reset recorded, the measured flash
 * times */
static void upd_unit(uint32_t run_b)
{
	unit_boot(1000, 1);
	host_running_slot = host_xip_slot = run_b ? SLOT_B : SLOT_A;
	reset_ok = 1;
	reset_calls = 0;
	s1_model_time = 1;
	rf_reset();
	tf_seq = 0;
	slot_boot();
}

/* the first boot after the install: SLOT SETUP (PROGB, LEAVE shortened), and for slot B running the swap by hand */
static void t_upd_prep(void *arg)
{
	uint32_t run_b = *(uint32_t *)arg;

	world_reset();
	host_running_slot = host_xip_slot = SLOT_A;
	reset_ok = 1;
	slot_boot();
	slot_cmd(CMD_SLOT_SETUP);
	CHECK(log_has("@@SLOT setup ok") && slot_table_find(sh->chip + FLASH_TABLE, "PROGB") == SLOT_B,
	      "prep: SLOT SETUP gave the file table slot B (PROGB at 0x9E0000)");
	if (run_b) {
		CATCH_RESET(slot_cmd(CMD_SLOT_SWAP));
		CHECK(log_has("@@SLOT swap ok") && reset_calls == 1 &&
		      slot_table_find(sh->chip + FLASH_TABLE, "PROG") == SLOT_B &&
		      slot_table_find(sh->chip + FLASH_TABLE, "PROGB") == SLOT_A,
		      "prep: SLOT SWAP by hand: PROG is slot B now, the reset was called");
		{
			struct slot_trial t;

			/* the swap by hand put slot B on trial (TBXM); the build there confirms itself after
			 * 60 s of running, written here as slot.c's timer would (an update during the trial is
			 * refused: the way back is kept) */
			slot_trial_parse(sh->chip + FLASH_TRIAL_START, &t);
			CHECK(t.state == SLOT_TRIAL_OPEN && t.slot == SLOT_B && t.hand,
			      "prep: the swap by hand opened a trial of slot B (TBXM)");
			memset(sh->chip + FLASH_TRIAL_START + SLOT_TRIAL_CONF_AT, 0, 4);
		}
	}
}

/* the PC connects (new_bond: for the first time, pairing; else with the stored key) */
static int pc_up(int new_bond)
{
	cp_reset();
	memcpy(cp.addr, PC_ADDR, 6);
	memset(cp.key, 0xA7, 16);
	cp.handle = 0x002D;
	pa_reset();
	rf_reset();
	cp_connect();
	run_until(cond_cp_up, 500);
	pair_mode();
	cp_authenticate();
	run_until(new_bond ? cond_ssp_done : cond_cp_authed, 1500);
	run_ms(100);
	return cp.up && cp.enc;
}

static void pc_down(void)
{
	cp_disconnect(0x13);
	run_until(cond_cp_down, 500);
	run_ms(50);
}

static uint32_t upd_note_count(void)
{
	return slot_notes_used(sh->chip + FLASH_TRIAL_START + SLOT_NOTES_AT);
}

static const char *upd_status(void) { return bt_status_line(); }

/* 42: the PC, bonded and encrypted, opens channel 7; READY v2 names the inactive slot; BT STATUS upd=link, then
 * upd=writing after a change. arg: 0 slot A runs, 1 slot B runs */
static void t_upd_open(void *arg)
{
	uint32_t run_b = *(uint32_t *)arg;
	char exp[200];
	const char *st;

	upd_unit(run_b);
	CHECK(log_has("Bluetooth updates go there"), "42 open: slot_boot gave flash.c the inactive slot");
	CHECK(radio_on(0), "42 open: the radio starts");
	CHECK(!strcmp(bt_upd_state_name(), "off") && !strstr(upd_status(), "upd=link"), "42 open: upd=off before a link");
	CHECK(pc_up(1), "42 open: the PC paired (Just Works, key stored) and the link is encrypted");
	CHECK(rf_open(), "42 open: L2CAP PSM 3, mux, PN, server channel 7, MSC: the unit sent READY");
	snprintf(exp, sizeof(exp), "@@READY v2 slot=%08x running=%08x size=000df000 page=4096 build=%s",
		 run_b ? SLOT_A : SLOT_B, run_b ? SLOT_B : SLOT_A, BUILD_ID);
	CHECK(!strcmp(rf.ready, exp), "42 open: READY v2 names the inactive slot %c (%s)", run_b ? 'A' : 'B', rf.ready);
	CHECK(rf.pn_flow == 0xE0 && rf.pn_mtu == BT_UPD_FRAME && rf.grants_in == BT_UPD_CREDITS,
	      "42 open: the unit's PN answer: credit based flow control (0x%02lx), frames of %lu; its initial grant is %lu credits",
	      UL(rf.pn_flow), UL(rf.pn_mtu), UL(rf.grants_in));
	CHECK(rf.bad_fcs == 0 && rf.dm == 0, "42 open: every frame of the unit has a good FCS (%lu bad), no DM (%lu)",
	      UL(rf.bad_fcs), UL(rf.dm));
	CHECK(log_has("bt: update link open from 02:00:00:06:6A:31"), "42 open: the log names the PC");
	st = upd_status();
	CHECK(strstr(st, " upd=link") != 0 && !strcmp(bt_upd_state_name(), "link"), "42 open: BT STATUS upd=link");
	CHECK(tf_call(UPD_PING, 0, 0, 0, 0, 0, 2000) && !strncmp(tf_reply, "@@ACK ", 6), "42 open: PING answered (%s)", tf_reply);
	CHECK(upd_note_count() == 0, "42 open: no change note yet");
	CHECK(tf_call(UPD_ERASE, 0, UPD_SECTOR, 0, 0, 0, 5000), "42 open: ERASE of the first sector of the inactive slot (%s)", tf_reply);
	CHECK(strstr(upd_status(), " upd=writing") != 0 && !strcmp(bt_upd_state_name(), "writing"),
	      "42 open: BT STATUS upd=writing after the change");
	CHECK(upd_note_count() == 1 && log_has("changed over Bluetooth (note 0)"), "42 open: the change was noted before the erase (%u)",
	      upd_note_count());
	CHECK(log_has("update link open") && gheap.bad_frees == 0 && heap_check(&gheap) == 0, "42 open: the heap is consistent");
	if (verbose)
		log_dump(0);
}

/* 43: a whole image into the inactive slot (slot B, slot A runs) with stop and wait frames in 667 byte packets,
 * the credits as the only limit; whole slot CRC; SWITCH: ACK, power_soft_reset about 300 ms later; the table
 * names slot B PROG, the trial record starts at generation 1 */
static void t_upd_full(void *arg)
{
	uint32_t crc, ack_ms, i, bad = 0, mark, stops, nhog;
	int w;
	const char *st;
	void *hog[1200];
	uint8_t trec[SLOT_TRIAL_BYTES];
	struct slot_trial t;
	uint8_t a0[4096];

	(void)arg;
	upd_unit(0);
	memcpy(a0, sh->chip + SLOT_A, sizeof(a0));
	radio_on(0);
	pc_up(1);
	CHECK(rf_open(), "43 full: the update link is open");
	for (i = 0; i < UPD_SLOT_SIZE; i += UPD_BLOCK) {
		uint32_t n = UPD_SLOT_SIZE - i < UPD_BLOCK ? UPD_SLOT_SIZE - i : UPD_BLOCK;

		bad += !tf_call(UPD_ERASE, i, n, 0, 0, 0, 20000);
	}
	CHECK(bad == 0, "43 full: the whole slot erased in 14 frames (64 KiB each is 16 sector passes), %u refused", bad);
	w = tx_sectors(0, UPD_SLOT_SIZE / UPD_SECTOR, 0);
	CHECK(w > 0, "43 full: %d WRITE frames of 4 KiB sent and acknowledged (an image of %u bytes)", w, upd_image_len);
	crc = tf_slot_crc();
	CHECK(crc == upd_image_crc, "43 full: the whole slot CRC %08x equals the image's %08x", crc, upd_image_crc);
	CHECK(!memcmp(sh->chip + SLOT_B, upd_pad, UPD_SLOT_SIZE), "43 full: slot B in the flash equals the padded image");
	CHECK(!memcmp(sh->chip + SLOT_A, a0, sizeof(a0)), "43 full: slot A (the running one) untouched");
	run_ms(50);
	CHECK(rf.overrun == 0 && rf.max_credits <= (int32_t)BT_UPD_CREDITS && rf.credits == (int32_t)BT_UPD_CREDITS,
	      "43 full: never more than %u packets in flight: the PC held at most %ld credits, never sent without one (%lu), "
	      "%ld back at the end", BT_UPD_CREDITS, (long)rf.max_credits, UL(rf.overrun), (long)rf.credits);
	CHECK(rf.packets >= (uint32_t)w * 7U && rf.bytes_out > (uint32_t)w * UPD_SECTOR, "43 full: %lu RFCOMM packets, %lu bytes sent",
	      UL(rf.packets), UL(rf.bytes_out));
	st = upd_status();
	CHECK(st_field(st, "drops", 10) == 0 && st_field(st, "ring", 10) < 4096,
	      "43 full: the radio ring dropped nothing (drops %lu) and peaked at %lu bytes of 4096", st_field(st, "drops", 10),
	      st_field(st, "ring", 10));
	num("upd_ring_peak_bytes", st_field(st, "ring", 10));
	num("upd_rfcomm_packets", rf.packets);
	CHECK(rf.bad_fcs == 0 && rf.dm == 0 && gheap.bad_frees == 0, "43 full: no bad FCS, no DM, no bad free");
	/* SWITCH, with the heap full (plan 25 finding 11: an A2DP stream held it while an update with
	 * nothing to write switched, and the table check's 1 KiB allocation failed: "table") */
	CHECK(reset_calls == 0, "43 full: no reset before the SWITCH");
	{
		struct heap_stats hs;

		for (nhog = 0; nhog < sizeof(hog) / sizeof(hog[0]) && (hog[nhog] = mem_alloc(64)); nhog++)
			;
		mem_stats(&hs);
		CHECK(hs.largest < 2 * FLASH_TABLE_BYTES,
		      "43 full: the heap held full for the SWITCH (largest free block %lu bytes, %lu blocks of 64 taken)",
		      UL(hs.largest), UL(nhog));
	}
	mark = log_len;
	CHECK(tf_call(UPD_SWITCH, 0, 0, crc, 0, 0, 5000) && !strncmp(tf_reply, "@@ACK ", 6),
	      "43 full: SWITCH with the CRC and the heap full: ACK (%s; the table check uses the frame buffer, finding 11)",
	      tf_reply);
	while (nhog)
		mem_free(hog[--nhog]);
	ack_ms = uptime_ms();
	CHECK(reset_calls == 0, "43 full: the ACK came before the reset");
	flush_calls = 0;
	stops = pl.stop_calls;
	for (i = 0; i < 1000 && !reset_calls; i++)
		tick_ms();
	CHECK(reset_calls == 1 && (uint32_t)(reset_us / 1000U) - ack_ms >= 250 && (uint32_t)(reset_us / 1000U) - ack_ms <= 400,
	      "43 full: power_soft_reset called once, %lu ms after the ACK (about 300)", UL((uint32_t)(reset_us / 1000U) - ack_ms));
	CHECK(flush_calls == 1 && flush_resets == 0 && flush_stops > stops,
	      "43 full: the sound stopped and the settings saved before the reset (a once alarm that rang stays off): "
	      "settings_flush %lu call(s), %lu reset(s) before it, audio_stop before it %lu",
	      UL(flush_calls), UL(flush_resets), UL(flush_stops - stops));
	num("upd_switch_reset_ms", (uint32_t)(reset_us / 1000U) - ack_ms);
	CHECK(log_after("update link: switched, rebooting into the new build", mark), "43 full: the log says it reboots");
	CHECK(slot_table_find(sh->chip + FLASH_TABLE, "PROG") == SLOT_B && slot_table_find(sh->chip + FLASH_TABLE, "PROGB") == SLOT_A,
	      "43 full: the fake flash's file table names slot B PROG, slot A PROGB");
	memcpy(trec, sh->chip + FLASH_TRIAL_START, sizeof(trec));
	slot_trial_parse(trec, &t);
	CHECK(t.state == SLOT_TRIAL_OPEN && t.slot == SLOT_B && t.gen == 1,
	      "43 full: the trial record: open, slot %08lx, generation %lu", UL(t.slot), UL(t.gen));
	CHECK(slot_table_find(sh->chip + FLASH_TABLE, "PROG1") == SLOT_STOCK, "43 full: the stock program's entry is as it was");
	if (verbose)
		log_dump(0);
}

/* 44: a link lost mid transfer, then a new connection resumes by the CRC compare */
static void t_upd_resume(void *arg)
{
	uint32_t s, todo = 0, early = 0, first = 40, wrote2 = 0, crc;
	int w;
	uint8_t before[UPD_SLOT_SIZE];

	(void)arg;
	upd_unit(0);
	radio_on(0);
	pc_up(1);
	CHECK(rf_open(), "44 resume: the update link is open");
	w = tx_sectors(0, first, 1);
	CHECK(w > 0, "44 resume: the first %u sectors erased and written (%d WRITE frames)", first, w);
	/* the link breaks: supervision timeout */
	cp_disconnect(0x08);
	run_until(cond_cp_down, 500);
	run_ms(100);
	CHECK(!strcmp(bt_upd_state_name(), "off") && log_has("update link closed (by the host or link loss)"),
	      "44 resume: the session is gone (upd=%s), the log says the link closed", bt_upd_state_name());
	CHECK(gheap.bad_frees == 0 && heap_check(&gheap) == 0, "44 resume: the session's buffers were freed, the heap is consistent");
	memcpy(before, sh->chip + SLOT_B, sizeof(before));
	CHECK(pc_up(0), "44 resume: the PC connects again with its stored key");
	CHECK(rf_open(), "44 resume: READY on the new link");
	/* the compare: CRC32 of every 4 KiB sector against the image */
	for (s = 0; s < UPD_SLOT_SIZE / UPD_SECTOR; s++) {
		uint32_t want = upd_crc32(0, upd_pad + s * UPD_SECTOR, UPD_SECTOR);

		if (tf_call(UPD_CRC, s * UPD_SECTOR, UPD_SECTOR, 0, 0, 0, 5000) && tf_crc(10) == want)
			continue;
		todo++;
		early += s < first;
	}
	CHECK(early == 0, "44 resume: every sector of the first run matches the image (%u differ)", early);
	CHECK(todo > 0 && todo < UPD_SLOT_SIZE / UPD_SECTOR, "44 resume: the compare found %u sectors still to do of %u", todo,
	      UPD_SLOT_SIZE / UPD_SECTOR);
	for (s = 0; s < first; s++)
		wrote2 += memcmp(sh->chip + SLOT_B + s * UPD_SECTOR, before + s * UPD_SECTOR, UPD_SECTOR) != 0;
	CHECK(wrote2 == 0, "44 resume: the sectors of the first run were not touched (%u changed)", wrote2);
	w = tx_sectors(first, UPD_SLOT_SIZE / UPD_SECTOR, 1);
	CHECK(w > 0, "44 resume: the rest erased and written (%d WRITE frames)", w);
	crc = tf_slot_crc();
	CHECK(crc == upd_image_crc && !memcmp(sh->chip + SLOT_B, upd_pad, UPD_SLOT_SIZE),
	      "44 resume: the whole slot CRC %08x equals the image, slot B equals the padded image", crc);
	CHECK(upd_note_count() == 1, "44 resume: the second link changed the slot that was noted already: still one change note (%u)",
	      upd_note_count());
	CHECK(rf.overrun == 0 && rf.max_credits <= (int32_t)BT_UPD_CREDITS, "44 resume: credits kept");
	if (verbose)
		log_dump(0);
}

/* 45: refusals. arg: 0 a bonded device whose key was dropped, 1 an unbonded device that cannot authenticate,
 * 2 a second session on the open link, 3 SWITCH without a CRC, with a wrong one, a REBOOT frame */
static void t_upd_refuse(void *arg)
{
	uint32_t which = *(uint32_t *)arg, crc;
	uint8_t a[6];

	upd_unit(0);
	radio_on(0);
	if (which == 0) {
		CHECK(pc_up(1), "45 refuse (dropped key): the PC paired and encrypted");
		reverse_n(a, PC_ADDR, 6);
		gap_drop_link_key_for_bd_addr(a);
		rf_open();
		CHECK(!rf.ready[0] && (rf.dm >= 1 || !rf.dlc_up), "45 refuse (dropped key): no READY, the channel was declined (DM %lu)",
		      UL(rf.dm));
		CHECK(log_has("update link from 02:00:00:06:6A:31 refused (not an encrypted link of a bonded device)"),
		      "45 refuse (dropped key): the log says an unbonded link was refused");
		CHECK(!strcmp(bt_upd_state_name(), "off") && !log_has("update link open"), "45 refuse (dropped key): upd=off, no session");
	} else if (which == 1) {
		cp_reset();
		memcpy(cp.addr, PC_ADDR, 6);
		cp.handle = 0x002D;
		cp.fail_status = 0x06;		/* the key it would use is missing: no pairing, no encryption */
		pa_reset();
		rf_reset();
		cp_connect();
		run_until(cond_cp_up, 500);
		cp_authenticate();
		run_ms(500);
		rf_open();
		CHECK(!cp.enc && !rf.ready[0] && !rf.mux_up, "45 refuse (unencrypted): an unbonded, unencrypted link gets no RFCOMM channel");
		CHECK(!strcmp(bt_upd_state_name(), "off") && !log_has("update link open"), "45 refuse (unencrypted): upd=off, no session");
		CHECK(ph.refused_conn >= 1 || !ph.ch[CH_RFCOMM].open,
		      "45 refuse (unencrypted): L2CAP did not open PSM 3 (refused %u)", ph.refused_conn);
	} else if (which == 2) {
		const uint8_t pn2[10] = { 0x83, 0x11, (uint8_t)RF_DLCI, 0xF0, 0, 0, (uint8_t)BT_UPD_FRAME,
					  (uint8_t)(BT_UPD_FRAME >> 8), 0, 7 };
		uint32_t m;

		pc_up(1);
		CHECK(rf_open(), "45 refuse (second session): the first session is open");
		m = log_len;
		rf.dm = 0;
		rf_tx(0, 0xEF, pn2, sizeof(pn2), 0, 0);
		rf_tx(RF_DLCI, 0x3F, 0, 0, 0, 0);
		rf_tx(16, 0x3F, 0, 0, 0, 0);		/* and server channel 8 (plan 25: the app's, one session in all) */
		run_ms(500);
		CHECK(rf.dm >= 1, "45 refuse (second session): a second SABM (DLCI %u) and a SABM for channel 8 get no new session (DM %lu)",
		      (unsigned)RF_DLCI, UL(rf.dm));
		CHECK(!log_after("update link open from", m), "45 refuse (second session): no second session opened");
		CHECK(tf_call(UPD_PING, 0, 0, 0, 0, 0, 3000), "45 refuse (second session): the first session still answers (%s)", tf_reply);
	} else {
		pc_up(1);
		CHECK(rf_open(), "45 refuse (SWITCH): the link is open");
		CHECK(!tf_call(UPD_SWITCH, 0, 0, 0, 0, 0, 3000) && strstr(tf_reply, " nocrc") != 0,
		      "45 refuse (SWITCH): SWITCH without a whole slot CRC: NAK nocrc (%s)", tf_reply);
		crc = tf_slot_crc();
		CHECK(crc != 0, "45 refuse (SWITCH): the whole slot CRC of the blank slot %08x", crc);
		CHECK(!tf_call(UPD_SWITCH, 0, 0, crc ^ 1, 0, 0, 3000) && strstr(tf_reply, " badcrc") != 0,
		      "45 refuse (SWITCH): SWITCH with a wrong CRC: NAK badcrc (%s)", tf_reply);
		CHECK(!tf_call(UPD_SWITCH, 0, 0, crc, 0, 0, 3000) && strstr(tf_reply, " image") != 0,
		      "45 refuse (SWITCH): SWITCH of a slot without an image header: NAK image (%s)", tf_reply);
		CHECK(!tf_call(UPD_REBOOT, 0, 0, crc, 0, 0, 3000) && strstr(tf_reply, " type") != 0,
		      "45 refuse (SWITCH): a REBOOT frame is refused: NAK type (%s)", tf_reply);
		CHECK(reset_calls == 0, "45 refuse (SWITCH): no reset after any of them");
		CHECK(slot_table_find(sh->chip + FLASH_TABLE, "PROG") == SLOT_A, "45 refuse (SWITCH): the file table still names slot A PROG");
	}
	CHECK(gheap.bad_frees == 0 && heap_check(&gheap) == 0, "45 refuse %u: the heap is consistent", which);
	if (verbose)
		log_dump(0);
}

/* 46: the PC never becomes the last phone (LPHN): the phone that opened A2DP is paged after a radio restart even
 * though the PC bonded, connected and updated since */
static void t_upd_lphn(void *arg)
{
	uint8_t last[6], exp[6];

	(void)arg;
	upd_unit(0);
	radio_on(0);
	/* a phone pairs and opens A2DP signalling: the last phone */
	cp_connect();
	run_until(cond_cp_up, 500);
	pair_mode();
	cp_authenticate();
	run_until(cond_ssp_done, 1500);
	pa_reset();
	CHECK(pa_signalling(), "46 last phone: the phone opened A2DP signalling");
	run_ms(100);
	cp_disconnect(0x13);
	run_until(cond_cp_down, 500);
	run_ms(200);
	CHECK(bt_port_last_peer(last) && !memcmp(last, PHONE_ADDR, 6), "46 last phone: the stored last phone is the phone");
	/* the PC pairs (bond, encryption) and updates */
	CHECK(pc_up(1) && rf_open(), "46 last phone: the PC bonded, encrypted, update link open");
	CHECK(tf_call(UPD_ERASE, 0, UPD_SECTOR, 0, 0, 0, 5000) && tf_call(UPD_WRITE, 0, UPD_SECTOR, 0, upd_pad, UPD_SECTOR, 5000),
	      "46 last phone: the PC changed the inactive slot (ERASE, WRITE)");
	memcpy(exp, PHONE_ADDR, 6);
	CHECK(bt_port_last_peer(last) && !memcmp(last, exp, 6),
	      "46 last phone: the PC paired, encrypted and updating: the stored last phone is still the phone");
	pc_down();
	CHECK(bt_port_last_peer(last) && !memcmp(last, exp, 6), "46 last phone: after the PC left: the last phone is still the phone");
	radio_off();
	cp_reset();
	radio_on(0);
	CHECK(log_has("bt: reconnect: paging 02:00:00:05:d3:5e for 30 s (radio start)"),
	      "46 last phone: the next radio start pages the phone (..:d3:5e), not the PC (..:6a:31)");
	CHECK(!log_has("paging 02:00:00:06:6A:31"), "46 last phone: the PC is never paged");
	if (verbose)
		log_dump(0);
}

/* 47: a tone playing when the update link opens is stopped */
static int32_t tone_fill(struct audio_source *s, int16_t *buf, uint32_t frames)
{
	uint32_t i;

	(void)s;
	for (i = 0; i < 2 * frames; i++)
		buf[i] = (int16_t)((i & 8) ? 3000 : -3000);
	return (int32_t)frames;
}

static void t_upd_tone(void *arg)
{
	static struct audio_source tone = { "test tone", 22050, 2, 0, tone_fill, 0, 0 };
	uint32_t stops;

	(void)arg;
	upd_unit(0);
	radio_on(0);
	pc_up(1);
	CHECK(audio_play_source(&tone) == 0 && audio_busy(), "47 tone: a tone is playing");
	run_ms(100);
	stops = pl.stops;
	CHECK(rf_open(), "47 tone: the update link opens");
	CHECK(!audio_busy() && pl.stops == stops + 1 && log_has("update link: the sound playing was stopped"),
	      "47 tone: the tone was stopped when the link opened (stops %u -> %u)", stops, pl.stops);
	if (verbose)
		log_dump(0);
}

/* 47 also, plan 12: an alarm rings with its beep (sound 0: the radio stays on, no stream); the PC opens the update
 * link: the ring ends (the user is at the PC), the radio is not touched */
static void t_upd_ring(void *arg)
{
	static const struct alarm_rec beep_alarm = { 1, 7, 0, 0x7F, 0, 15, ALARM_USED, ALARM_SNOOZE_DEFAULT };

	(void)arg;
	upd_unit(0);
	radio_on(0);
	pc_up(1);
	cur_settings.alarm[0] = beep_alarm;
	timer_start(250000, 250000, alarm_timer, 0);
	alarm_cmd("RING 1");
	run_ms(600);
	CHECK(alarm_ringing() && bt_host_state() == BT_ST_ON && beep_calls >= 1 && log_has("alarm: 1 rings (host command)"),
	      "47 ring: alarm 1 rings with the beep (%u beeps), the radio stays on", beep_calls);
	CHECK(rf_open(), "47 ring: the update link opens");
	CHECK(!alarm_ringing() && log_has("alarm: 1 over (update link)") && bt_host_state() == BT_ST_ON &&
	      !log_has("bt: start (alarm over)"),
	      "47 ring: the ring ended when the link opened, the radio untouched");
	run_ms(1000);
	CHECK(!alarm_ringing(), "47 ring: and it stays over");
	/* review 2026-11-14: an alarm with a tune due while the update link is up rings with the beep and
	 * leaves the radio on (the tune would stop it and break the update) */
	cur_settings.alarm[0].sound = 8;
	voice_ok = 1;
	alarm_cmd("RING 1");
	run_ms(2000);
	CHECK(alarm_ringing() && bt_host_state() == BT_ST_ON && bt_upd_state() != BT_UPD_OFF && voice_calls == 0 &&
	      log_has("alarm: an update link is up: the beep, the radio stays on"),
	      "47 ring: a tune due during the update link: the beep, the radio and the link stay (voice calls %u)",
	      voice_calls);
	alarm_stop("test");
	CHECK(bt_host_state() == BT_ST_ON && bt_upd_state() != BT_UPD_OFF && !log_has("bt: start (alarm over)"),
	      "47 ring: stopped: the link is still up, no radio restart");
	if (verbose)
		log_dump(0);
}

/* 48: the reboot after a SWITCH (review 2026-11-14). arg 0: the PC closes the channel (DISC) right after reading
 * the ACK: the reset is still called, 300 ms after the ACK (the timer that started when the ACK left; the close
 * starts it only if the ACK never left); then, with the stub returning (the unit has not
 * reset), a new link: READY slot=00000000 and ERASE, WRITE refused (noslot), the slot untouched. arg 1: a SWITCH
 * that fails at the table step, then a WRITE on the same link writes a new change note */
static void t_upd_review(void *arg)
{
	uint32_t which = *(uint32_t *)arg, crc, ack_ms, i;
	int w;
	uint8_t slotb[UPD_SLOT_SIZE];

	upd_unit(0);
	radio_on(0);
	pc_up(1);
	CHECK(rf_open(), "48 review %u: the link is open (slot B holds the image)", which);
	if (which == 0) {
		crc = tf_slot_crc();
		CHECK(crc == upd_image_crc, "48 review: the whole slot CRC equals the image");
		CHECK(tf_call(UPD_SWITCH, 0, 0, crc, 0, 0, 5000), "48 review: SWITCH: ACK (%s)", tf_reply);
		ack_ms = uptime_ms();
		/* the PC closes the data link at once */
		rf_tx(RF_DLCI, 0x53, 0, 0, 0, 0);
		for (i = 0; i < 5 && !reset_calls; i++)
			tick_ms();
		CHECK(!strcmp(bt_upd_state_name(), "off"), "48 review: the session is closed by the DISC (upd=%s)", bt_upd_state_name());
		for (i = 0; i < 1000 && !reset_calls; i++)
			tick_ms();
		CHECK(reset_calls == 1 && (uint32_t)(reset_us / 1000U) - ack_ms <= 400,
		      "48 review: DISC right after the ACK: power_soft_reset called once, %lu ms after the ACK (not lost)",
		      UL((uint32_t)(reset_us / 1000U) - ack_ms));
		run_ms(400);
		CHECK(reset_calls == 1, "48 review: the reset is called once only (%lu)", UL(reset_calls));
		/* the unit did not really reset: a new link */
		memcpy(slotb, sh->chip + SLOT_B, sizeof(slotb));
		pc_down();
		CHECK(pc_up(0) && rf_open(), "48 review: the PC connects again; READY comes");
		CHECK(!strncmp(rf.ready, "@@READY v2 slot=00000000 running=", 33),
		      "48 review: READY names no slot after the switch (%s)", rf.ready);
		CHECK(!tf_call(UPD_ERASE, 0, UPD_SECTOR, 0, 0, 0, 3000) && strstr(tf_reply, " noslot") != 0,
		      "48 review: ERASE refused: noslot (%s)", tf_reply);
		CHECK(!tf_call(UPD_WRITE, 0, UPD_SECTOR, 0, upd_pad, UPD_SECTOR, 3000) && strstr(tf_reply, " noslot") != 0,
		      "48 review: WRITE refused: noslot (%s)", tf_reply);
		CHECK(!memcmp(sh->chip + SLOT_B, slotb, sizeof(slotb)) && !memcmp(sh->chip + SLOT_B, upd_pad, UPD_SLOT_SIZE),
		      "48 review: the fake flash slot is untouched");
	} else {
		/* a change first: ERASE and WRITE of one sector (its note), then the whole slot CRC */
		w = tx_sectors(1, 2, 1);
		CHECK(w == 1 && upd_note_count() == 1, "48 review: a sector erased and written back (%d WRITE frame): one change note (%u)", w,
		      upd_note_count());
		crc = tf_slot_crc();
		CHECK(crc == upd_image_crc, "48 review: the whole slot CRC equals the image");
		/* the table's page programs fail 3 times (the 3 tries of flash_table_rewrite) after the trial record
		 * was written; the 4th program, the old table written back, works */
		memcpy(slotb, sh->chip + FLASH_TABLE, FLASH_TABLE_BYTES);
		s1_table_write_fail = 3;
		CHECK(!tf_call(UPD_SWITCH, 0, 0, crc, 0, 0, 5000) && strstr(tf_reply, " table") != 0,
		      "48 review: SWITCH fails at the table step: NAK table (%s)", tf_reply);
		CHECK(s1_table_write_fail == 0 && !memcmp(sh->chip + FLASH_TABLE, slotb, FLASH_TABLE_BYTES),
		      "48 review: the old table written back after 3 failed tries");
		s1_table_write_fail = 0;
		CHECK(reset_calls == 0 && upd_note_count() == 0, "48 review: no reset; the switch erased the change notes (%u)",
		      upd_note_count());
		w = tx_sectors(1, 2, 1);
		CHECK(w == 1, "48 review: the same sector erased and written again on the same link (%d)", w);
		CHECK(upd_note_count() == 1 && log_has("changed over Bluetooth (note 0)"),
		      "48 review: a new change note was written before the erase (%u)", upd_note_count());
		CHECK(!memcmp(sh->chip + SLOT_B, upd_pad, UPD_SLOT_SIZE), "48 review: slot B still equals the image");
	}
	if (verbose)
		log_dump(0);
}

/* ---- tests 50 to 55: the update host (plan 11 R8: the PC's audio stack opens A2DP and AVRCP after every update
 * link; the unit remembers the device that sends updates, never takes it for the last phone and refuses its audio:
 * its AVDTP and AVCTP Connection_Requests are answered "PSM not supported") ---- */

static const char *uhost_word(void) { return ar_status_word("uhost"); }

/* a phone (PHONE_ADDR) connects, pairs or uses its key, opens A2DP signalling; it stays up */
static int phone_a2dp(int new_bond)
{
	cp_reset();
	pa_reset();
	cp_connect();
	run_until(cond_cp_up, 500);
	pair_mode();
	cp_authenticate();
	run_until(new_bond ? cond_ssp_done : cond_cp_authed, 1500);
	run_ms(100);
	return cp.up && cp.enc && pa_signalling() && (run_ms(100), 1);
}

static void peer_down(void)
{
	cp_disconnect(0x13);
	run_until(cond_cp_down, 500);
	run_ms(200);
}

/* the peer asks for an L2CAP channel on psm (channel i of its table): 1 refused with "PSM not supported" */
static int l2_refused(uint32_t i, uint32_t psm)
{
	uint32_t r0 = ph.refused_conn;

	pa_connect_psm(i, psm);
	run_ms(200);
	return ph.refused_conn == r0 + 1 && ph.refused_result == 2 && !ph.ch[i].connected && !ph.bad_refusals;
}

static int last_is(const uint8_t a[6])
{
	uint8_t l[6];

	return bt_port_last_peer(l) && !memcmp(l, a, 6);
}

/* the update link still works: a PING and a CRC frame of one sector answered */
static int upd_link_works(void)
{
	return tf_call(UPD_PING, 0, 0, 0, 0, 0, 2000) && !strncmp(tf_reply, "@@ACK ", 6) &&
	       tf_call(UPD_CRC, 0, UPD_SECTOR, 0, 0, 0, 5000) && !strncmp(tf_reply, "@@CRC ", 6);
}

/* a radio restart with the phone away: the D7 page names the phone (1), or nobody pages (0) */
static void d7_after_restart(const char *what, int phone)
{
	radio_off();
	cp_reset();
	log_len = 0;
	radio_on(0);
	if (phone)
		CHECK(log_has("bt: reconnect: paging 02:00:00:05:d3:5e for 30 s (radio start)") &&
		      !log_has("paging 02:00:00:06:6a:31"), "%s: after a radio restart D7 pages the phone, not the PC", what);
	else
		CHECK(!log_has("bt: reconnect: paging") && !strcmp(recon_word(), "off"),
		      "%s: after a radio restart D7 pages nobody (recon=off)", what);
}

/* 50: the PC opens the update link, then A2DP signalling and AVRCP as BlueZ does: both refused, nothing configured,
 * the link and the update session stay; the last phone stays the phone; D7 pages the phone */
static void t_uhost_refuse(void *arg)
{
	struct bt_key_stats k0, k1;
	uint32_t m;

	(void)arg;
	upd_unit(0);
	radio_on(0);
	CHECK(phone_a2dp(1), "50 refuse: the phone paired and opened A2DP signalling");
	peer_down();
	CHECK(last_is(PHONE_ADDR) && !strcmp(uhost_word(), "none"), "50 refuse: the last phone is the phone, uhost=none");
	CHECK(pc_up(1), "50 refuse: the PC bonded, encrypted");
	k0 = keystats();
	CHECK(rf_open(), "50 refuse: the PC's update link open");
	run_ms(100);
	k1 = keystats();
	CHECK(log_has("bt: update host 02:00:00:06:6a:31 stored") && !strcmp(uhost_word(), "02:00:00:06:6a:31"),
	      "50 refuse: the update host is the PC (logged, BT STATUS uhost=02:00:00:06:6a:31)");
	CHECK(k1.used - k0.used == 16, "50 refuse: one key store entry written for it (%lu bytes)", UL(k1.used - k0.used));
	m = mark_cmds();
	CHECK(l2_refused(CH_SIG, PSM_AVDTP), "50 refuse: the PC's AVDTP channel (PSM 0x19): PSM not supported (%lu)",
	      UL(ph.refused_result));
	CHECK(log_has("bt: a2dp: refused from the update host 02:00:00:06:6a:31"), "50 refuse: logged (a2dp)");
	CHECK(l2_refused(CH_AVCTP_P, PSM_AVCTP), "50 refuse: the PC's AVCTP channel (PSM 0x17): PSM not supported");
	CHECK(log_has("bt: avrcp: refused from the update host 02:00:00:06:6a:31"), "50 refuse: logged (avrcp)");
	run_ms(BT_AVRCP_OPEN_MS + 500);
	CHECK(log_count("a2dp: signalling connected", 0) == 1, "50 refuse: no A2DP signalling from the PC (only the phone's)");
	CHECK(!bt_host_avrcp_up() && !strcmp(ar_status_word("a2dp"), "off") && !bt_host_streaming() &&
	      ph.unit_l2_reqs == 0, "50 refuse: a2dp=off, AVRCP down, no sink; the unit asked the PC for no channel (D1)");
	CHECK(cmd_count(0x0406, m) == 0 && cp.up && bt_port_links() == 1, "50 refuse: the ACL stays up (no Disconnect)");
	CHECK(upd_link_works(), "50 refuse: the update link still answers a PING and a CRC frame (%s)", tf_reply);
	CHECK(last_is(PHONE_ADDR), "50 refuse: the last phone is still the phone");
	k0 = keystats();
	bt_port_set_last_peer(PC_ADDR);	/* as if its A2DP had got through */
	k1 = keystats();
	CHECK(last_is(PHONE_ADDR) && k1.writes == k0.writes,
	      "50 refuse: bt_port_set_last_peer ignores the update host (no key store write: %lu)", UL(k1.writes - k0.writes));
	pc_down();
	d7_after_restart("50 refuse", 1);
	CHECK(!strcmp(uhost_word(), "02:00:00:06:6a:31"), "50 refuse: the update host is still stored after the restart");
	if (verbose)
		log_dump(0);
}

/* 51: the PC opens A2DP (and AVRCP) before any update link: it becomes the last phone (the old rule); then its update
 * link: the update host learned, its A2DP and AVRCP closed, the last phone back to the phone before (arg 0; a second
 * phone paired after it without A2DP holds the newest key, so only LPH2 names the phone), or cleared without one
 * (arg 1: D7 then pages nobody) */
static void t_uhost_first(void *arg)
{
	uint32_t alone = *(uint32_t *)arg;
	const char *w = alone ? "51 first, no phone" : "51 first";

	upd_unit(0);
	radio_on(0);
	if (!alone) {
		CHECK(phone_a2dp(1), "%s: the phone paired and opened A2DP signalling", w);
		peer_down();
		cp_reset();
		memcpy(cp.addr, PHONE2_ADDR, 6);
		cp.handle = 0x002B;
		memset(cp.key, 0x5A, 16);
		cp_connect();
		run_until(cond_cp_up, 500);
		pair_mode();
		cp_authenticate();
		run_until(cond_ssp_done, 1500);
		CHECK(cp.enc, "%s: a second phone paired (its key the newest), no A2DP", w);
		peer_down();
	}
	CHECK(pc_up(1), "%s: the PC bonded, encrypted", w);
	CHECK(pa_signalling() && ar_phone_connect(), "%s: the PC opened A2DP signalling and AVRCP (no update host yet)", w);
	CHECK(last_is(PC_ADDR), "%s: the PC is the last phone now (the old rule)", w);
	CHECK(rf_open(), "%s: the PC's update link open", w);
	run_until(cond_ar_down, 500);
	run_until(cond_pa_sig_closed, 500);
	run_ms(100);
	CHECK(!strcmp(uhost_word(), "02:00:00:06:6a:31"), "%s: the update host is the PC", w);
	CHECK(log_has("bt: a2dp: closed, the update host's") && log_has("bt: avrcp: closed, the update host's") &&
	      !strcmp(ar_status_word("a2dp"), "off") && !bt_host_avrcp_up() && !ph.ch[CH_SIG].connected,
	      "%s: its A2DP signalling and AVRCP were closed", w);
	CHECK(cp.up && upd_link_works(), "%s: the ACL and the update link stay (%s)", w, tf_reply);
	if (alone) {
		uint8_t l[6];

		CHECK(!bt_port_last_peer(l), "%s: no last phone (LPHN cleared; the PC, the only key, is never one)", w);
	} else {
		CHECK(last_is(PHONE_ADDR), "%s: the last phone is the phone stored before (LPH2)", w);
	}
	CHECK(l2_refused(CH_SIG, PSM_AVDTP), "%s: the PC's next A2DP is refused", w);
	pc_down();
	d7_after_restart(w, !alone);
	if (verbose)
		log_dump(0);
}

/* 52: BlueZ retries: 5 A2DP connects from the PC, each refused; no key store write, one log line; a sixth after
 * the rate limit window logs again with the count; the next update link writes nothing */
static void t_uhost_retry(void *arg)
{
	struct bt_key_stats k0, k1;
	uint32_t i, ok = 0, used0;

	(void)arg;
	upd_unit(0);
	radio_on(0);
	CHECK(pc_up(1), "52 retry: the PC bonded, encrypted");
	used0 = keystats().used;
	CHECK(rf_open(), "52 retry: the PC's update link open");
	run_ms(100);
	k0 = keystats();
	for (i = 0; i < 5; i++) {
		ok += (uint32_t)l2_refused(CH_SIG, PSM_AVDTP);
		run_ms(400);
	}
	k1 = keystats();
	CHECK(ok == 5, "52 retry: 5 A2DP connects from the PC, %lu refused", UL(ok));
	CHECK(k1.writes == k0.writes && k1.used == k0.used && k1.used - used0 == 16,
	      "52 retry: no key store write for them (%lu, %lu bytes); one entry in all since the link opened (%lu bytes)",
	      UL(k1.writes - k0.writes), UL(k1.used - k0.used), UL(k1.used - used0));
	CHECK(log_count("bt: a2dp: refused from the update host", 0) == 1,
	      "52 retry: one log line for the 5 refusals (%lu)", UL(log_count("bt: a2dp: refused from the update host", 0)));
	run_ms(10000);
	CHECK(l2_refused(CH_SIG, PSM_AVDTP) && log_count("bt: a2dp: refused from the update host", 0) == 2 &&
	      log_has("refused from the update host 02:00:00:06:6a:31 (6 so far)"),
	      "52 retry: a sixth 10 s later is logged again, with the count");
	CHECK(cp.up && upd_link_works(), "52 retry: the update link still works (%s)", tf_reply);
	pc_down();
	k0 = keystats();
	CHECK(pc_up(0) && rf_open(), "52 retry: the PC's next update link");
	run_ms(100);
	k1 = keystats();
	CHECK(k1.writes == k0.writes && !strcmp(uhost_word(), "02:00:00:06:6a:31"),
	      "52 retry: the same update host again: no key store write (%lu)", UL(k1.writes - k0.writes));
	if (verbose)
		log_dump(0);
}

/* 53: with an update host stored the phone works as before: A2DP, AVRCP, the last phone */
static void t_uhost_phone(void *arg)
{
	(void)arg;
	upd_unit(0);
	radio_on(0);
	CHECK(pc_up(1) && rf_open(), "53 phone: the PC bonded, update link open");
	pc_down();
	CHECK(!strcmp(uhost_word(), "02:00:00:06:6a:31") && !bt_port_last_peer((uint8_t[6]){ 0 }),
	      "53 phone: the PC is the update host; no last phone yet");
	CHECK(phone_a2dp(1), "53 phone: the phone paired and opened A2DP signalling");
	CHECK(ar_phone_connect(), "53 phone: the phone's AVRCP is up");
	CHECK(!strcmp(ar_status_word("a2dp"), "connected") && !log_has("refused from the update host"),
	      "53 phone: a2dp=connected, nothing refused");
	CHECK(last_is(PHONE_ADDR), "53 phone: the phone is the last phone");
	peer_down();
	d7_after_restart("53 phone", 1);
	if (verbose)
		log_dump(0);
}

/* 54: BT FORGET deletes the update host with the keys; the PC's A2DP is then accepted again (the old behaviour) */
static void t_uhost_forget(void *arg)
{
	(void)arg;
	upd_unit(0);
	radio_on(0);
	CHECK(pc_up(1) && rf_open(), "54 forget: the PC bonded, update link open");
	pc_down();
	CHECK(!strcmp(uhost_word(), "02:00:00:06:6a:31"), "54 forget: the PC is the update host");
	bt_cmd("FORGET");
	run_ms(50);
	CHECK(log_has("@@BT forget keys=1/0") && !strcmp(uhost_word(), "none") && !bt_port_update_host((uint8_t[6]){ 0 }),
	      "54 forget: BT FORGET: the key and the update host gone (uhost=none)");
	CHECK(pc_up(1), "54 forget: the PC pairs again");
	CHECK(pa_signalling(), "54 forget: the PC's A2DP signalling accepted again");
	CHECK(last_is(PC_ADDR) && !log_has("refused from the update host"), "54 forget: the PC is the last phone (old rule)");
	pc_down();
	if (verbose)
		log_dump(0);
}

/* 55: power cuts while the update host is learned. The setup (arg 0): the phone, then the PC opened A2DP (LPHN the PC,
 * LPH2 the phone); the key region kept. Then for every key region page program of the learning (arg 1 counts them)
 * a boot where the power goes before that program (arg 2) and a boot after it (arg 3): the store opens, the PC is
 * never the last phone, and the next update link ends with the update host the PC and the last phone the phone */
static void t_uhost_cut(void *arg)
{
	uint32_t step = *(uint32_t *)arg, w0;
	char w[48];

	snprintf(w, sizeof(w), "55 cut %lu", UL(sh->n_c));
	if (step == 0) {
		upd_unit(0);
		radio_on(0);
		CHECK(phone_a2dp(1), "55 cut: setup: the phone paired and opened A2DP");
		peer_down();
		CHECK(pc_up(1) && pa_signalling(), "55 cut: setup: the PC paired and opened A2DP");
		CHECK(last_is(PC_ADDR), "55 cut: setup: the PC is the last phone (LPHN), the phone is LPH2");
		peer_down();
		radio_off();
		memcpy(sh->keys_snap, sh->chip + KEYS_START, KEYS_SIZE);
		return;
	}
	if (step < 3)
		memcpy(sh->chip + KEYS_START, sh->keys_snap, KEYS_SIZE);
	upd_unit(0);
	radio_on(0);
	if (step == 1) {
		CHECK(pc_up(0), "55 cut: the PC connects with its key");
		w0 = s1_key_writes;
		CHECK(rf_open(), "55 cut: update link open");
		run_ms(100);
		sh->n_a = s1_key_writes - w0;
		CHECK(sh->n_a >= 2 && last_is(PHONE_ADDR) && !strcmp(uhost_word(), "02:00:00:06:6a:31"),
		      "55 cut: without a cut: %lu key region programs, the last phone is the phone, uhost the PC", UL(sh->n_a));
		return;
	}
	if (step == 2) {
		pc_up(0);
		s1_key_cut = sh->n_c + 1;
		rf_open();
		run_ms(300);
		CHECK(s1_key_cut == 1, "%s: the power went at key region program %lu", w, UL(sh->n_c));
		return;
	}
	CHECK(!log_has("key region not used") && !bt_port_keys_broken(), "%s: the store opens after the cut", w);
	if (bt_port_update_host((uint8_t[6]){ 0 }))
		CHECK(last_is(PHONE_ADDR), "%s: the update host was stored: the last phone is the phone", w);
	else
		CHECK(last_is(PC_ADDR) || last_is(PHONE_ADDR),
		      "%s: no update host stored yet: the last phone is the PC (as before the link) or the phone", w);
	CHECK(pc_up(0) && rf_open(), "%s: the PC's next update link", w);
	run_ms(100);
	CHECK(last_is(PHONE_ADDR) && !strcmp(uhost_word(), "02:00:00:06:6a:31"),
	      "%s: then the update host is the PC and the last phone the phone", w);
	pc_down();
	d7_after_restart(w, 1);
}

/* ---- test 56: plan 12 D3 and plan 18 R2, an alarm rings while the phone streams ------------------------------- */

static int cond_av_open(void) { return !strcmp(av_state(), "open"); }
static int cond_rc_up(void) { return (int)bt_host_avrcp_up(); }

/* pass throughs the phone saw with operation op (press) */
static uint32_t pt_count(uint8_t op)
{
	uint32_t i, n = 0;

	for (i = 0; i < ar.pt_n && i < NELEM(ar.pt); i++)
		n += ar.pt[i].op == op;
	return n;
}

static void t_alarm_stream(void *arg)
{
	static const struct alarm_rec tune = { 1, 7, 0, 0x7F, 8, 15, ALARM_USED, ALARM_SNOOZE_DEFAULT };
	const struct pa_rsp *r;
	struct snap pre, enc1, rng;
	uint32_t creates, pauses, plays;
	unsigned long nosink;

	(void)arg;
	unit_boot(1000, 1);
	snap_take(&pre);
	cp.answer = 1;
	cp.page_ms = 600;
	ph.accept_av = 1;
	ar.accept_unit = 1;
	cur_settings.alarm[0] = tune;
	voice_ok = 1;
	timer_start(250000, 250000, alarm_timer, 0);
	CHECK(radio_on(0), "56 alarm: the radio starts, D7 pages the phone");
	run_until(cond_cp_enc, 4000);
	run_until(cond_av_open, 5000);
	run_until(cond_rc_up, 5000);
	snap_take(&enc1);
	CHECK(cp.enc && !strcmp(av_state(), "open") && bt_host_avrcp_up(),
	      "56 alarm: the phone is back (encrypted), A2DP open, AVRCP up (%s)", av_state());
	CHECK(pa_start(44100, 0), "56 alarm: the phone starts a stream");
	run_ms(1500);
	CHECK(bt_host_streaming() && a2dp_field("packets") > 100, "56 alarm: the stream plays (packets %lu)",
	      a2dp_field("packets"));
	creates = cp.creates;
	pauses = pt_count(0x46);
	plays = pt_count(0x44);
	log_len = 0;			/* room in the log (the STATUS lines of av_state) */
	alarm_cmd("RING 1");
	CHECK(alarm_ringing() && bt_host_state() == BT_ST_ON && bt_radio_on() && bt_host_links() && !bt_host_streaming() &&
	      pl.media_hold_alarm && voice_calls == 1 && voice_last == 39 && fv.dec &&
	      log_has("alarm: ring with the radio on (largest free "),
	      "56 alarm: the ring stopped our sink (its buffers freed), the radio and the link stay, the tune of "
	      "sound 8 (VOICE 39) at once");
	run_ms(400);
	CHECK(pt_count(0x46) == pauses + 1 && log_has("bt: a2dp: an alarm rings: the phone paused (00)") &&
	      audio_src == &fv.src, "56 alarm: the phone was paused (AVRCP PAUSE), the tune plays");
	mp.on = 0;
	r = pa_seid_call(0x09);
	CHECK(r && r->msg == 2 && audio_src == &fv.src, "56 alarm: the phone suspends its stream, the tune plays on");
	/* the phone starts again during the ring: refused, no sink, the phone paused again */
	CHECK(pa_start(44100, 0), "56 alarm: the phone starts a stream during the ring");
	run_ms(500);
	CHECK(log_has("bt: a2dp: start refused: an alarm rings") && audio_src == &fv.src && !bt_host_streaming() &&
	      pt_count(0x46) == pauses + 2, "56 alarm: refused (the tune plays on, no sink), the phone paused again");
	mp.on = 0;
	pa_seid_call(0x09);
	run_ms(3000);
	snap_take(&rng);
	CHECK(rng.ps.heap_used == enc1.ps.heap_used && cp.creates == creates && cp.up && !gheap.fails,
	      "56 alarm: while it rings the radio keeps the phone (BTstack heap %lu, was %lu), no page, no failed "
	      "allocation", UL(rng.ps.heap_used), UL(enc1.ps.heap_used));
	CHECK(alarm_stop("test") && !alarm_ringing() && !audio_src && !fv.dec && !pl.media_hold_alarm,
	      "56 alarm: the ring stops: the tune and its heap gone, the animations no longer held");
	run_ms(3000);
	CHECK(!log_has("bt: off (alarm)") && !log_has("bt: start (alarm over)") && cp.creates == creates && cp.up &&
	      bt_host_avrcp_up() && cur_settings.bt == 1 && pt_count(0x44) == plays,
	      "56 alarm: the radio never stopped, the phone still connected, no PLAY sent (R5)");
	/* a second ring: the phone ignores the pause and streams on: the tune at once all the same, the packets
	 * dropped (no sink), A2DP and AVRCP stay */
	CHECK(pa_start(44100, 0), "56 alarm: the phone streams again");
	run_ms(1500);
	log_len = 0;
	nosink = a2dp_field("nosink");
	alarm_cmd("RING 1");
	run_ms(3000);
	CHECK(voice_calls == 2 && audio_src == &fv.src && bt_radio_on() && !log_has("radio paused for the ring") &&
	      !strcmp(av_state(), "streaming") && a2dp_field("nosink") > nosink + 50 && cp.up &&
	      bt_host_avrcp_up(), "56 alarm: a phone that ignores the pause: the tune with the radio on, its packets "
	      "dropped (%lu), A2DP and AVRCP stay", a2dp_field("nosink") - nosink);
	mp.on = 0;
	alarm_stop("test");
	run_ms(3000);
	CHECK(gheap.bad_frees == 0 && gheap.fails == 0 && heap_check(&gheap) == 0,
	      "56 alarm: the heap is consistent, no failed allocation or bad free (before the radio %u bytes used)", pre.g.used);
	if (verbose)
		log_dump(0);
}

/* ---- tests 57 to 60: plan 13 (Bluetooth stage 6), the app link over LE, step 13.0 --------------------------------
 *
 * The LE central reads the database, is refused while its link is not encrypted, pairs (Just Works) and bonds,
 * turns the reply notifications on and writes the experiment lines; the replies are put together from the
 * notifications and each piece is checked against the ATT MTU (23, 64, 517). 58: a power cycle, then the stored
 * key twice (the CCCD comes back with the bond). 59: the same beside a classic A2DP stream, with the heap figures.
 * 60: LE pairing beside a classic link alone: the stall after the first LE_Rand that case 24 noted came from the
 * fake phone (no Encryption Change for BTstack's Set_Connection_Encryption on a link the phone had encrypted
 * already, so the strict fake kept that command in a slot for good and LE_Rand's Command Complete said 0 free
 * slots), not from the firmware; the fake answers since stage 5 D7.
 */

#define LE_H_SC_CCC    0x0009
#define LE_H_CMD       0x000C
#define LE_H_REPLY     0x000E
#define LE_H_REPLY_CCC 0x000F

static const uint8_t LE_UUID[3][16] = {		/* service, command, reply; least significant byte first */
	{ 0xeb, 0x4a, 0xfc, 0x21, 0x2a, 0xbc, 0x6d, 0xba, 0x8c, 0x42, 0xef, 0x3f, 0x00, 0xd1, 0x64, 0x94 },
	{ 0xeb, 0x4a, 0xfc, 0x21, 0x2a, 0xbc, 0x6d, 0xba, 0x8c, 0x42, 0xef, 0x3f, 0x01, 0xd1, 0x64, 0x94 },
	{ 0xeb, 0x4a, 0xfc, 0x21, 0x2a, 0xbc, 0x6d, 0xba, 0x8c, 0x42, 0xef, 0x3f, 0x02, 0xd1, 0x64, 0x94 },
};

struct le_svc { uint32_t start, end, ulen; uint8_t uuid[16]; };
struct le_chr { uint32_t decl, props, value, ulen; uint8_t uuid[16]; };

static int cond_la_rsp(void) { return la.rsp_got > la.mark; }
static int cond_la_line(void) { return la.ntf_len && la.ntf[la.ntf_len - 1] == '\n'; }

/* one ATT request: its response (la.rsp), or NULL after 500 ms */
static const uint8_t *att_call(const uint8_t *pdu, uint32_t n)
{
	la.mark = la.rsp_got;
	acl_up(lp.handle, 4, pdu, n);
	run_until(cond_la_rsp, 500);
	return la.rsp_got > la.mark ? la.rsp : 0;
}

/* Write Request (rsp 1: its response) or Write Command (rsp 0) of n bytes to handle h */
static const uint8_t *att_write(uint32_t h, const void *v, uint32_t n, int rsp)
{
	uint8_t pdu[600];

	pdu[0] = rsp ? 0x12 : 0x52;
	pdu[1] = (uint8_t)h;
	pdu[2] = (uint8_t)(h >> 8);
	memcpy(pdu + 3, v, n);
	if (rsp)
		return att_call(pdu, n + 3);
	acl_up(lp.handle, 4, pdu, n + 3);
	return 0;
}

static int att_error(const uint8_t *r, uint8_t op, uint32_t h, uint8_t code)
{
	return r && r[0] == 0x01 && r[1] == op && le16(r + 2) == h && r[4] == code;
}

static uint32_t att_read16(uint32_t h)		/* a two byte value, 0xFFFFFFFF on an error */
{
	uint8_t pdu[3] = { 0x0A, (uint8_t)h, (uint8_t)(h >> 8) };
	const uint8_t *r = att_call(pdu, 3);

	return r && r[0] == 0x0B && la.rsp_len == 3 ? le16(r + 1) : 0xFFFFFFFFU;
}

static uint32_t att_mtu(uint32_t mtu)		/* the server's answer to an MTU exchange, 0 none */
{
	uint8_t pdu[3] = { 0x02, (uint8_t)mtu, (uint8_t)(mtu >> 8) };
	const uint8_t *r = att_call(pdu, 3);

	return r && r[0] == 0x03 ? le16(r + 1) : 0;
}

/* Read By Group Type (primary services) until the end of the database */
static uint32_t le_services(struct le_svc *s, uint32_t max)
{
	uint32_t start = 1, k = 0, i, e;
	const uint8_t *r;

	while (start <= 0xFFFF && k < max) {
		uint8_t pdu[7] = { 0x10, (uint8_t)start, (uint8_t)(start >> 8), 0xFF, 0xFF, 0x00, 0x28 };

		r = att_call(pdu, sizeof(pdu));
		if (!r || r[0] != 0x11 || la.rsp_len < 2 || r[1] < 6 || r[1] > 20)
			break;
		e = r[1];
		for (i = 2; i + e <= la.rsp_len && k < max; i += e, k++) {
			s[k].start = le16(r + i);
			s[k].end = le16(r + i + 2);
			s[k].ulen = e - 4;
			memcpy(s[k].uuid, r + i + 4, e - 4);
			start = s[k].end + 1;
		}
	}
	return k;
}

/* Read By Type of the characteristic declarations (0x2803) until the end of the database */
static uint32_t le_chars(struct le_chr *c, uint32_t max)
{
	uint32_t start = 1, k = 0, i, e;
	const uint8_t *r;

	while (start <= 0xFFFF && k < max) {
		uint8_t pdu[7] = { 0x08, (uint8_t)start, (uint8_t)(start >> 8), 0xFF, 0xFF, 0x03, 0x28 };

		r = att_call(pdu, sizeof(pdu));
		if (!r || r[0] != 0x09 || la.rsp_len < 2 || r[1] < 7 || r[1] > 21)
			break;
		e = r[1];
		for (i = 2; i + e <= la.rsp_len && k < max; i += e, k++) {
			c[k].decl = le16(r + i);
			c[k].props = r[i + 2];
			c[k].value = le16(r + i + 3);
			c[k].ulen = e - 5;
			memcpy(c[k].uuid, r + i + 5, e - 5);
			start = c[k].decl + 1;
		}
	}
	return k;
}

static uint32_t le_descriptor(uint32_t h)	/* the 16 bit type of handle h (Find Information), 0 none */
{
	uint8_t pdu[5] = { 0x04, (uint8_t)h, (uint8_t)(h >> 8), (uint8_t)h, (uint8_t)(h >> 8) };
	const uint8_t *r = att_call(pdu, 5);

	return r && r[0] == 0x05 && r[1] == 1 && la.rsp_len >= 6 && le16(r + 2) == h ? le16(r + 4) : 0;
}

/* one command line to the command characteristic: the reply put together from the notifications (empty if
 * none came within 1 s); la.ntf_n pieces, the longest la.ntf_max bytes */
static const char *le_line(const char *cmd, uint32_t n, int rsp)
{
	la.ntf_len = la.ntf_n = la.ntf_max = 0;
	la.ntf[0] = 0;
	att_write(LE_H_CMD, cmd, n, rsp);
	run_until(cond_la_line, 1000);
	run_ms(50);
	return la.ntf;
}

static const char *le_cmd(const char *cmd) { return le_line(cmd, (uint32_t)strlen(cmd), 1); }

/* the "@@BTLE" line of "@@TBX BT LE" (the serial link) */
static const char *btle_uart(void)
{
	static char line[400];
	long at = (long)log_len;

	bt_cmd("LE");
	at = log_find("@@BTLE ", (uint32_t)at);
	line[0] = 0;
	if (at >= 0)
		log_line(at, line, sizeof(line));
	return line;
}

/* Just Works with bonding, as case 8: 1 encrypted with the STK and the keys distributed */
static int le_pair(void)
{
	smp_rat = 0;
	pair_mode();
	lp_pair();
	run_until(cond_ltk_reply, 1500);
	run_until(cond_pairing_done, 1500);
	run_ms(300);
	return lp.confirm_ok && lp.ltk_reply == 1 && lp.enc == 1 && lp.got_ltk && lp.got_master_id &&
	       !lp.pairing_failed;
}

static void (*le_before_enc)(void);	/* case 65: something the test does once the link is up, before encryption */

/* the central connects with the bond of case 57 and starts encryption with it: 1 encrypted, no pairing */
static int le_reconnect(void)
{
	uint8_t ltk_hci[16];
	uint32_t m = mark_cmds();

	lp_reset();
	memset(&la, 0, sizeof(la));
	memcpy(lp.ltk, sh->blob, 16);
	memcpy(lp.rand, sh->blob + 16, 8);
	lp.ediv = (uint16_t)(sh->blob[24] | sh->blob[25] << 8);
	memcpy(ltk_hci, lp.ltk, 16);
	lp_connect();
	run_until(cond_lp_up, 500);
	run_ms(100);
	if (le_before_enc)
		le_before_enc();
	lp_start_encryption_stored();
	run_until(cond_ltk_reply, 1500);
	run_ms(300);
	return lp.ltk_reply == 1 && lp.ltk_neg == 0 && !memcmp(lp.ltk_reply_key, ltk_hci, 16) && lp.enc == 1 &&
	       cmd_count(0x201a, m) == 1 && lp.smp_pdus[2] == 0 && lp.smp_pdus[3] == 0;
}

/* a reply of len bytes came in pieces of at most mtu - 3 (and at most BT_LE_NOTE_MAX, 512: Android
 * discards a longer notification), all full but the last */
static int pieces_ok(uint32_t len, uint32_t mtu)
{
	uint32_t p = mtu - 3 > BT_LE_NOTE_MAX ? BT_LE_NOTE_MAX : mtu - 3;

	return la.ntf_len == len && la.ntf_max == (len < p ? len : p) && la.ntf_n == (len + p - 1) / p;
}

/* ---- test 57: discovery, encryption required, pairing, the experiment lines ---- */

static void t_le_app(void *arg)
{
	static const uint8_t scan[18] = { 17, 0x07, 0xeb, 0x4a, 0xfc, 0x21, 0x2a, 0xbc, 0x6d, 0xba, 0x8c, 0x42, 0xef,
					  0x3f, 0x00, 0xd1, 0x64, 0x94 };
	/* then the name (plan 14 D3); its AD length byte (index 3) is 1 + the name's length */
	uint8_t adv[5] = { 2, 0x01, 0x1A, 0, 0x09 };
	struct le_svc sv[8];
	struct le_chr ch[12];
	struct bt_port_stats ps;
	static const char want[] = "@@BTLE link=up handle=0040 peer=c2:00:00:08:9c:27 ptype=random enc=1 bonded=1 "
				   "keysize=16 mtu=23 interval=24 latency=0 timeout=72 dlen=none sub=1 adv=off bts=";
	uint32_t ms, ns, nc, up0, up1, len;
	unsigned long pong;
	const uint8_t *r;
	const char *t;
	char line[400], uart[400], big[400], exp[80];
	int k;

	(void)arg;
	unit_boot(1000, 1);
	if (!radio_on(&ms)) {
		CHECK(0, "57 app link: the radio did not start");
		return;
	}
	run_ms(1000);
	k = cmd_find(0x2009, 0);
	CHECK(k >= 0 && host_hcictl_cmdlog[k].p[0] == 18 && !memcmp(host_hcictl_cmdlog[k].p + 1, scan, 18),
	      "57 app link: the scan response carries the 128 bit service UUID 9464d100-3fef-428c-ba6d-bc2a21fc4aeb");
	k = cmd_find(0x2008, 0);
	adv[3] = (uint8_t)(1 + strlen(unit_name()));
	CHECK(k >= 0 && host_hcictl_cmdlog[k].p[0] == (int)(5 + strlen(unit_name())) &&
	      !memcmp(host_hcictl_cmdlog[k].p + 1, adv, 5) &&
	      !memcmp(host_hcictl_cmdlog[k].p + 6, unit_name(), strlen(unit_name())),
	      "57 app link: the advertising data are as before (flags 1a, the name %s)", unit_name());
	CHECK(host_hcictl_adv_on && log_has("bt: le: advertising on (no LE link); classic links 0, a2dp off"),
	      "57 app link: advertising on, logged with the reason");
	lp_connect();
	run_until(cond_lp_up, 500);
	run_ms(100);
	CHECK(log_has("bt: le: connected, handle 0040, random address c2:00:00:08:9c:27, we are peripheral; interval 24 "
		      "(x1.25 ms), latency 0, timeout 72 (x10 ms); classic links 0, a2dp off") &&
	      log_has("bt: le: advertising off (LE link up)"), "57 app link: the connection logged (interval, latency, "
	      "timeout, role, address type), advertising off");
	/* the database */
	ns = le_services(sv, NELEM(sv));
	CHECK(ns == 3 && sv[0].start == 1 && sv[0].end == 5 && sv[0].ulen == 2 && le16(sv[0].uuid) == 0x1800 &&
	      sv[1].start == 6 && sv[1].end == 9 && sv[1].ulen == 2 && le16(sv[1].uuid) == 0x1801 && sv[2].start == 10 &&
	      sv[2].end == 15 && sv[2].ulen == 16 && !memcmp(sv[2].uuid, LE_UUID[0], 16),
	      "57 app link: three services: GAP 1..5, GATT 6..9, ours 10..15 (128 bit UUID) (%lu found)", UL(ns));
	nc = le_chars(ch, NELEM(ch));
	CHECK(nc == 5 && ch[2].decl == 7 && ch[2].props == 0x20 && ch[2].value == 8 && ch[2].ulen == 2 &&
	      le16(ch[2].uuid) == 0x2A05, "57 app link: Service Changed (0x2a05) at handle 8, indicate only (%lu "
	      "characteristics)", UL(nc));
	CHECK(nc == 5 && ch[3].decl == 11 && ch[3].props == 0x0C && ch[3].value == LE_H_CMD && ch[3].ulen == 16 &&
	      !memcmp(ch[3].uuid, LE_UUID[1], 16),
	      "57 app link: command 9464d101-... at handle 12: write and write without response (props %02lx)",
	      UL(nc == 5 ? ch[3].props : 0));
	CHECK(nc == 5 && ch[4].decl == 13 && ch[4].props == 0x10 && ch[4].value == LE_H_REPLY && ch[4].ulen == 16 &&
	      !memcmp(ch[4].uuid, LE_UUID[2], 16),
	      "57 app link: reply 9464d102-... at handle 14: notify only (props %02lx)", UL(nc == 5 ? ch[4].props : 0));
	CHECK(le_descriptor(LE_H_SC_CCC) == 0x2902 && le_descriptor(LE_H_REPLY_CCC) == 0x2902,
	      "57 app link: a CCCD after Service Changed (9) and after the reply (15)");
	/* not encrypted: refused */
	r = att_write(LE_H_CMD, "PING", 4, 1);
	CHECK(att_error(r, 0x12, LE_H_CMD, 0x0F),
	      "57 app link: a write to command on a link without encryption: error 0f, insufficient encryption");
	r = att_write(LE_H_REPLY_CCC, "\x01\x00", 2, 1);
	CHECK(att_error(r, 0x12, LE_H_REPLY_CCC, 0x0F),
	      "57 app link: turning the reply notifications on without encryption: error 0f");
	att_write(LE_H_CMD, "PING", 4, 0);
	run_ms(300);
	CHECK(la.ntf_n == 0 && !log_has("bt: le: command"), "57 app link: a write command without encryption is dropped");
	r = att_write(LE_H_SC_CCC, "\x02\x00", 2, 1);
	CHECK(r && r[0] == 0x13 && att_read16(LE_H_SC_CCC) == 2 && log_has("bt: le: Service Changed indications on"),
	      "57 app link: the Service Changed CCCD is open to anybody (indications on)");
	CHECK(att_read16(LE_H_REPLY_CCC) == 0, "57 app link: the reply CCCD reads 0");
	/* pairing */
	CHECK(le_pair(), "57 app link: Just Works pairing with bonding (confirm %u, LTK reply %u, encrypted %u)",
	      lp.confirm_ok, lp.ltk_reply, lp.enc);
	CHECK(log_has("bt: LE pairing started by c2:00:00:08:9c:27 (random address); classic links 0, a2dp off") &&
	      log_has("bt: LE Just Works request, accepted") && log_has("bt: le: encryption on (status 00), key size 16") &&
	      log_has("bt: LE pairing: status 00 reason 00; keys 0/1, bonded 1"),
	      "57 app link: logged: pairing started, Just Works, encryption on with key size 16, pairing complete and bonded");
	r = att_write(LE_H_REPLY_CCC, "\x01\x00", 2, 1);
	CHECK(r && r[0] == 0x13 && att_read16(LE_H_REPLY_CCC) == 1 && log_has("bt: le: reply notifications on (CCCD 0001)"),
	      "57 app link: encrypted, the reply notifications go on");
	/* PING (write request) */
	up0 = uptime_ms();
	t = le_cmd("PING");
	up1 = uptime_ms();
	pong = strncmp(t, "@@PONG ", 7) ? 0 : strtoul(t + 7, 0, 10);
	CHECK(la.rsp[0] == 0x13 && pong >= up0 && pong <= up1 && t[strlen(t) - 1] == '\n' && la.ntf_n == 1,
	      "57 app link: PING: write response, then one notification \"@@PONG %lu\" (uptime %lu..%lu)", pong, UL(up0),
	      UL(up1));
	/* LESTAT (write command), MTU 23: pieces of 20 */
	t = le_line("LESTAT", 6, 0);
	snprintf(line, sizeof(line), "%s", t);
	len = (uint32_t)strlen(line);
	CHECK(!strncmp(line, want, strlen(want)) &&
	      strstr(line, " classic=0 a2dp=off pairs=1 reenc=0 notes=") && line[len - 1] == '\n',
	      "57 app link: LESTAT: %.*s", (int)(len ? len - 1 : 0), line);
	CHECK(pieces_ok(len, 23), "57 app link: LESTAT (%lu bytes) came in %lu notifications of at most 20 bytes "
	      "(longest %lu)", UL(len), UL(la.ntf_n), UL(la.ntf_max));
	snprintf(uart, sizeof(uart), "%s", btle_uart());
	CHECK(!strncmp(uart, line, (size_t)(strstr(line, " bts=") - line)) &&
	      st_field(uart, "notes", 10) > st_field(line, "notes", 10),
	      "57 app link: \"@@TBX BT LE\" gives the same line over the serial link: %s", uart);
	/* MTU 64: pieces of 61 */
	CHECK(att_mtu(64) == 64 && log_has("bt: le: ATT MTU 64 (replies in pieces of 61 bytes)"),
	      "57 app link: MTU exchange 64, logged");
	t = le_cmd("LESTAT");
	len = (uint32_t)strlen(t);
	CHECK(strstr(t, " mtu=64 ") && pieces_ok(len, 64),
	      "57 app link: at MTU 64 LESTAT (%lu bytes) came in %lu notifications of at most 61 (longest %lu)", UL(len),
	      UL(la.ntf_n), UL(la.ntf_max));
	t = le_cmd("HELLO");
	CHECK(!strcmp(t, "@@ERR not over BLE\n"), "57 app link: an unknown line: @@ERR not over BLE");
	t = le_cmd("ping\r\n");
	CHECK(!strncmp(t, "@@PONG ", 7), "57 app link: \"ping\" with CR LF: @@PONG");
	/* MTU 517 (the Pixel's): one piece; a line too long; a long write */
	CHECK(att_mtu(517) == 517, "57 app link: MTU exchange 517 (the phone's): 517");
	t = le_cmd("LESTAT");
	len = (uint32_t)strlen(t);
	CHECK(strstr(t, " mtu=517 ") && la.ntf_n == 1 && la.ntf_max == len,
	      "57 app link: at MTU 517 LESTAT (%lu bytes) is one notification", UL(len));
	memset(big, 'A', sizeof(big));
	t = le_line(big, BT_LE_LINE + 1, 1);
	snprintf(exp, sizeof(exp), "bt: le: command of %u bytes refused (at most %u)", BT_LE_LINE + 1, BT_LE_LINE);
	CHECK(!strcmp(t, "@@ERR long\n") && log_has(exp),
	      "57 app link: a line of %u bytes: @@ERR long", BT_LE_LINE + 1);
	t = le_line(big, BT_LE_LINE, 1);
	CHECK(!strcmp(t, "@@ERR not over BLE\n"),
	      "57 app link: a line of %u bytes is taken (an unknown one: not over BLE)", BT_LE_LINE);
	{
		static const uint8_t p1[] = { 0x16, LE_H_CMD, 0, 0, 0, 'P', 'I' }, p2[] = { 0x16, LE_H_CMD, 0, 2, 0, 'N', 'G' };
		static const uint8_t ex[] = { 0x18, 0x01 };
		const uint8_t *r1, *r2, *r3;

		la.ntf_len = la.ntf_n = la.ntf_max = 0;
		r1 = att_call(p1, sizeof(p1));
		r1 = r1 && r1[0] == 0x17 ? r1 : 0;
		r2 = att_call(p2, sizeof(p2));
		r2 = r2 && r2[0] == 0x17 ? r2 : 0;
		r3 = att_call(ex, sizeof(ex));
		run_until(cond_la_line, 1000);
		CHECK(r1 && r2 && r3 && r3[0] == 0x19 && !strncmp(la.ntf, "@@PONG ", 7),
		      "57 app link: a long write (Prepare Write \"PI\", \"NG\", Execute): @@PONG");
	}
	CHECK(la.ind == 0 && la.ntf_other == 0, "57 app link: no indication (a new bond saw this database: case 65), no "
	      "other notification");
	bt_port_get_stats(&ps);
	CHECK(ps.heap_fails == 0, "57 app link: BTstack's heap: peak %lu of %u bytes, now %lu, no failed allocation",
	      UL(ps.heap_peak), BT_HOST_HEAP_BYTES, UL(ps.heap_used));
	num("le_app_bts_heap_peak", ps.heap_peak);
	num("le_app_bts_heap_link", ps.heap_used);
	/* keep the bond for case 58 */
	memcpy(sh->blob, lp.ltk, 16);
	memcpy(sh->blob + 16, lp.rand, 8);
	sh->blob[24] = (uint8_t)lp.ediv;
	sh->blob[25] = (uint8_t)(lp.ediv >> 8);
	/* our controller answers each command at once, so the steps above come closer together than they did
	 * through BBLib2's 10 ms process passes: one second for the LE log limit (BT_LE_LOG_PER_S) to pass */
	run_ms(1000);
	lp_disconnect(0x13);
	run_ms(500);
	CHECK(host_hcictl_adv_on && log_has("bt: le: disconnected, reason 13") && st_field(btle_uart(), "pairs", 10) == 1 &&
	      !strcmp(line_word(btle_uart(), "link"), "none") && !strcmp(line_word(btle_uart(), "adv"), "on"),
	      "57 app link: disconnect logged, advertising on again, LESTAT link=none adv=on");
	if (verbose)
		log_dump(0);
}

/* ---- test 58: a power cycle, then the stored LE key (twice) ---- */

static void t_le_app_again(void *arg)
{
	uint32_t ms, i;
	const char *t;
	char w[48];

	(void)arg;
	unit_boot(1000, 1);
	if (!radio_on(&ms)) {
		CHECK(0, "58 app link again: the radio did not start");
		return;
	}
	run_ms(1000);
	for (i = 0; i < 2; i++) {
		snprintf(w, sizeof(w), "58 app link again (%s)", i ? "second link" : "after the power cycle");
		CHECK(le_reconnect(), "%s: encrypted with the stored key, no pairing (LTK reply %u, negative %u)", w,
		      lp.ltk_reply, lp.ltk_neg);
		CHECK(log_count("bt: LE re-encryption with the stored key: status 00", 0) == i + 1,
		      "%s: the re-encryption logged", w);
		t = le_cmd("PING");
		CHECK(!strncmp(t, "@@PONG ", 7), "%s: PING answered at once: the reply CCCD came back with the bond", w);
		t = btle_uart();
		CHECK(st_field(t, "enc", 10) == 1 && st_field(t, "bonded", 10) == 1 && st_field(t, "keysize", 10) == 16 &&
		      st_field(t, "sub", 10) == 1 && st_field(t, "reenc", 10) == i + 1 && st_field(t, "pairs", 10) == 0,
		      "%s: %s", w, t);
		lp_disconnect(0x13);
		run_ms(500);
		CHECK(host_hcictl_adv_on && bt_port_links() == 0, "%s: disconnected, advertising again", w);
	}
	if (verbose)
		log_dump(0);
}

/* ---- test 59: the app link beside a classic A2DP stream ---- */

static void t_le_app_stream(void *arg)
{
	struct bt_port_stats ps;
	unsigned long bb, bts;
	uint32_t len;
	const char *t;
	const uint8_t *r;
	struct heap_stats g;

	(void)arg;
	/* as in daily use: the phone opens A2DP and AVRCP, then streams */
	if (!a2dp_boot_link(0, 0, 0) || !pa_signalling() || !ar_phone_connect() || !pa_open_stream(SBC_44K_JOINT, 2, 53) ||
	    !pa_start(44100, 0)) {
		CHECK(0, "59 app link and stream: no stream with AVRCP up");
		return;
	}
	ar_register_vol();
	run_ms(500);
	t = btle_uart();
	CHECK(host_hcictl_adv_on && !strcmp(line_word(t, "adv"), "on") && st_field(t, "classic", 10) == 1 &&
	      !strcmp(line_word(t, "a2dp"), "streaming"),
	      "59 app link and stream: advertising stays on with a classic link and a stream up: %s", t);
	lp_connect();
	run_until(cond_lp_up, 500);
	run_ms(100);
	CHECK(log_has("bt: le: connected, handle 0040") && log_has("classic links 1, a2dp streaming"),
	      "59 app link and stream: the LE link up beside the stream (logged with the classic link and A2DP state)");
	r = att_write(LE_H_CMD, "PING", 4, 1);
	CHECK(att_error(r, 0x12, LE_H_CMD, 0x0F), "59 app link and stream: not encrypted: error 0f");
	CHECK(le_pair(), "59 app link and stream: Just Works pairing with a stream playing (confirm %u, LTK reply %u, "
	      "encrypted %u, failed %u)", lp.confirm_ok, lp.ltk_reply, lp.enc, lp.pairing_failed);
	CHECK(log_has("bt: LE pairing started by c2:00:00:08:9c:27 (random address); classic links 1, a2dp streaming") &&
	      log_has("bt: LE pairing: status 00 reason 00; keys 1/1, bonded 1"),
	      "59 app link and stream: pairing logged with the stream up, bonded");
	r = att_write(LE_H_REPLY_CCC, "\x01\x00", 2, 1);
	CHECK(r && r[0] == 0x13, "59 app link and stream: reply notifications on");
	t = le_cmd("LESTAT");
	len = (uint32_t)strlen(t);
	CHECK(strstr(t, " classic=1 a2dp=streaming ") && pieces_ok(len, 23),
	      "59 app link and stream: LESTAT at MTU 23 in %lu notifications while the stream plays: %.*s", UL(la.ntf_n),
	      (int)(len ? len - 1 : 0), t);
	CHECK(att_mtu(517) == 517, "59 app link and stream: MTU 517");
	for (len = 0; len < 20; len++) {
		t = le_cmd(len & 1 ? "PING" : "LESTAT");
		if (strncmp(t, len & 1 ? "@@PONG " : "@@BTLE ", 7))
			break;
	}
	CHECK(len == 20, "59 app link and stream: 20 more lines answered (%lu)", UL(len));
	run_ms(1500);
	CHECK(bt_host_streaming() && a2dp_field("lost") == 0 && a2dp_field("bad") == 0 && a2dp_field("underruns") == 0 &&
	      a2dp_field("packets") == mp.sent, "59 app link and stream: the stream is clean (lost %lu, bad %lu, underruns "
	      "%lu, %lu of %u packets)", a2dp_field("lost"), a2dp_field("bad"), a2dp_field("underruns"),
	      a2dp_field("packets"), mp.sent);
	bt_port_get_stats(&ps);
	status_peaks(&bb, &bts);
	heap_get_stats(&gheap, &g);
	CHECK(ps.heap_fails == 0 && bt_host_avrcp_up() && st_field(bt_status_line(), "drops", 10) == 0,
	      "59 app link and stream: AVRCP still up, no failed allocation in BTstack's heap (%lu), no ring drop",
	      UL(ps.heap_fails));
	CHECK(bts + 1000 <= BT_HOST_HEAP_BYTES, "59 app link and stream: BTstack's heap peak %lu (now %lu) stays 1000 "
	      "bytes or more below its %u (stream, AVRCP, the LE link, pairing, notifications)", bts, UL(ps.heap_used),
	      BT_HOST_HEAP_BYTES);
	num("le_app_stream_bts_heap_peak", bts);
	num("le_app_stream_bts_heap_now", ps.heap_used);
	num("le_app_stream_bb_heap_peak", bb);
	num("le_app_stream_global_heap_free", g.free);
	/* the LE link goes and comes back with the stored key while the stream plays */
	memcpy(sh->blob, lp.ltk, 16);
	memcpy(sh->blob + 16, lp.rand, 8);
	sh->blob[24] = (uint8_t)lp.ediv;
	sh->blob[25] = (uint8_t)(lp.ediv >> 8);
	lp_disconnect(0x13);
	run_ms(500);
	CHECK(host_hcictl_adv_on && log_has("bt: le: advertising on (no LE link); classic links 1, a2dp streaming"),
	      "59 app link and stream: after the LE disconnect advertising is on again with the stream up");
	CHECK(le_reconnect(), "59 app link and stream: the stored key again, while the stream plays");
	t = le_cmd("PING");
	CHECK(!strncmp(t, "@@PONG ", 7), "59 app link and stream: PING answered (the CCCD came back with the bond)");
	run_ms(500);
	CHECK(bt_host_streaming() && a2dp_field("lost") == 0 && a2dp_field("underruns") == 0 && a2dp_field("packets") == mp.sent,
	      "59 app link and stream: the stream still clean (%lu of %u packets)", a2dp_field("packets"), mp.sent);
	status_peaks(&bb, &bts);
	num("le_app_stream_bts_heap_peak_reconnect", bts);
	if (verbose)
		log_dump(0);
}

/* ---- test 60: LE pairing beside a classic link alone (the fake's old stall) ---- */

static void t_le_app_classic(void *arg)
{
	const char *t;

	(void)arg;
	if (!a2dp_boot_link(0, 0, 0)) {
		CHECK(0, "60 app link and a classic link: no classic link");
		return;
	}
	CHECK(cp.enc_cmds >= 1, "60 app link and a classic link: BTstack sent Set_Connection_Encryption on the phone's "
	      "encrypted link (%u), the phone answered with an Encryption Change", cp.enc_cmds);
	lp_connect();
	run_until(cond_lp_up, 500);
	run_ms(100);
	CHECK(le_pair(), "60 app link and a classic link: Just Works pairing completes (Pairing Response, Confirm, "
	      "Random %u %u %u; LE_Rand %lu)", lp.smp_pdus[2], lp.smp_pdus[3], lp.smp_pdus[4],
	      UL(cmd_count(0x2018, 0)));
	att_write(LE_H_REPLY_CCC, "\x01\x00", 2, 1);
	t = le_cmd("PING");
	CHECK(!strncmp(t, "@@PONG ", 7), "60 app link and a classic link: PING answered");
	if (verbose)
		log_dump(0);
}

/* ---- tests 61 to 65: plan 13 step 13.1, the bridge, the allow list, the pairing mode gate, Service Changed ----------
 *
 * 61: every command the app may send, once over the serial link (cmd_handle, as upd_poll runs it) and once over LE,
 *     the "@@" lines compared (values that move with the time masked: STATUS, GETTIME), each LE reply in pieces of at
 *     most MTU - 3 (MTU 23); a state the serial line changed is put back first where the LE line would else differ.
 * 62: the lines that are refused over BLE, and that they change nothing; "@@ERR busy" for a second line in the same
 *     main loop pass; the INFO fields; a settings change over LE goes through settings_update as from the keys; a
 *     long write of an allowed line; the log lines that are not replies stay out of the reply.
 * 63: the pairing mode gate (D5) on a blank key region: an LE Pairing Request and a classic pairing outside pairing
 *     mode refused (Pairing Failed 03, IO_Capability_Request_Negative_Reply 18), one log line per peer per 10 s,
 *     nothing stored; then both accepted in pairing mode. 64: a power cycle: the stored key and the LE bond work
 *     outside pairing mode (no pairing).
 * 65: Service Changed: the new bond stores the database version (no indication), the same version reconnects
 *     quietly, a raised version (bt_gatt_db_version, a new build) sends the indication for 0001..ffff; unconfirmed
 *     it is sent again at the next link, confirmed the version is stored and the next link is quiet; with the
 *     central's indications off nothing is sent and the version is stored; BT FORGET deletes the versions. */

static const char *serial_reply(const char *cmd)	/* the "@@" lines of the serial link's reply, each with \n */
{
	static char out[2048];
	char line[160];
	uint32_t at = log_len, n = 0;
	const char *p, *e;

	snprintf(line, sizeof(line), "@@TBX %s", cmd);
	cmd_handle(line);
	logbuf[log_len] = 0;
	out[0] = 0;
	for (p = logbuf + at; (e = strchr(p, '\n')) != 0; p = e + 1)
		if (!strncmp(p, "@@", 2) && n + (uint32_t)(e - p) + 2 < sizeof(out)) {
			memcpy(out + n, p, (size_t)(e - p) + 1);
			n += (uint32_t)(e - p) + 1;
			out[n] = 0;
		}
	return out;
}

static uint32_t lines_in(const char *t)
{
	uint32_t n = 0;

	while ((t = strchr(t, '\n')) != 0) {
		n++;
		t++;
	}
	return n;
}

static uint32_t la_want;
static int cond_la_lines(void) { return lines_in(la.ntf) >= la_want; }

/* one line over LE, the reply put together until it has want lines (or 2 s) */
static const char *le_lines(const char *cmd, uint32_t want)
{
	la.ntf_len = la.ntf_n = la.ntf_max = 0;
	la.ntf[0] = 0;
	la_want = want;
	att_write(LE_H_CMD, cmd, (uint32_t)strlen(cmd), 1);
	run_until(cond_la_lines, 2000);
	run_ms(50);
	return la.ntf;
}

static void masked(char *d, const char *s, size_t n)	/* digits as # (values that move with the time) */
{
	size_t i;

	for (i = 0; s[i] && i + 1 < n; i++)
		d[i] = s[i] >= '0' && s[i] <= '9' ? '#' : s[i];
	d[i] = 0;
}

/* boot, radio, the central connects, pairs (pairing mode) and turns the reply notifications on */
static int le_app_up(const char *w)
{
	uint32_t ms;
	const uint8_t *r;

	unit_boot(1000, 1);
	if (!radio_on(&ms)) {
		CHECK(0, "%s: the radio did not start", w);
		return 0;
	}
	run_ms(1000);
	lp_connect();
	run_until(cond_lp_up, 500);
	run_ms(100);
	if (!le_pair()) {
		CHECK(0, "%s: no LE pairing", w);
		return 0;
	}
	r = att_write(LE_H_REPLY_CCC, "\x01\x00", 2, 1);
	return r && r[0] == 0x13;
}

/* ---- test 74: BT FORGET <addr> ---- */

#define TAG_BTC 0x42544300U	/* the CCCD values of att_server.c, 'BTC' + k (bt_port.c TAG_CCC) */
#define TAG_BTV 0x42545600U	/* the database versions, 'BTV' + index (bt_port.c TAG_GATT) */

static uint32_t tags_stored(uint32_t base, uint32_t n)
{
	const btstack_tlv_t *t = bt_port_tlv();
	uint32_t i, k = 0;

	for (i = 0; t && i < n; i++)
		if (t->get_tag(bt_port_tlv_context(), base | i, 0, 0) > 0)
			k++;
	return k;
}

/* the reply line of a BT command ("" if none) */
static const char *forget_reply(const char *cmd)
{
	static char line[160];
	long at = (long)log_len;

	bt_cmd(cmd);
	run_ms(50);
	at = log_find("@@", (uint32_t)at);
	line[0] = 0;
	if (at >= 0)
		log_line(at, line, sizeof(line));
	return line;
}

static void t_forget_peer(void *arg)
{
	uint32_t c, l;
	uint32_t ccc, btv;
	const char *t;

	(void)arg;
	upd_unit(0);
	radio_on(0);
	CHECK(pc_up(1) && rf_open(), "74 forget peer: the PC bonded, update link open");
	pc_down();
	CHECK(phone_a2dp(1) && last_is(PHONE_ADDR), "74 forget peer: the phone bonded, the last phone");
	lp_connect();
	run_until(cond_lp_up, 500);
	run_ms(100);
	CHECK(le_pair(), "74 forget peer: the LE central bonded");
	att_write(LE_H_REPLY_CCC, "\x01\x00", 2, 1);
	run_ms(100);
	bt_port_key_counts(&c, &l);
	ccc = tags_stored(TAG_BTC, 20);
	btv = tags_stored(TAG_BTV, NVM_NUM_DEVICE_DB_ENTRIES);
	CHECK(c == 2 && l == 1 && ccc >= 1, "74 forget peer: 2 classic keys, 1 LE bond, %lu CCCD tags, %lu BTV tags",
	      UL(ccc), UL(btv));
	CHECK(!strcmp(uhost_word(), "02:00:00:06:6a:31"), "74 forget peer: the PC is the update host");

	t = forget_reply("FORGET 02:00:00:06:6a:31");
	CHECK(!strcmp(t, "@@BT forget peer=02:00:00:06:6a:31 keys=1/0"), "74 forget peer: the PC: '%s'", t);
	bt_port_key_counts(&c, &l);
	CHECK(c == 1 && l == 1 && !strcmp(uhost_word(), "none") && !bt_port_update_host((uint8_t[6]){ 0 }) &&
	      last_is(PHONE_ADDR) && tags_stored(TAG_BTC, 20) == ccc && tags_stored(TAG_BTV, NVM_NUM_DEVICE_DB_ENTRIES) == btv,
	      "74 forget peer: the PC's key and the update host gone; the phone's key, the last phone and the LE bond kept "
	      "(%lu/%lu)", UL(c), UL(l));

	t = forget_reply("FORGET 02:00:00:05:d3:5e");
	CHECK(!strcmp(t, "@@ERR bt link"), "74 forget peer: the phone's link is up: '%s'", t);
	peer_down();
	t = forget_reply("FORGET 02:00:00:05:d3:5e");
	CHECK(!strcmp(t, "@@BT forget peer=02:00:00:05:d3:5e keys=1/0"), "74 forget peer: the phone, link down: '%s'", t);
	bt_port_key_counts(&c, &l);
	CHECK(c == 0 && l == 1 && !bt_port_last_peer((uint8_t[6]){ 0 }), "74 forget peer: no classic key, no last phone (%lu/%lu)",
	      UL(c), UL(l));

	t = forget_reply("FORGET c2:00:00:08:9c:27");
	CHECK(!strcmp(t, "@@ERR bt link"), "74 forget peer: the central's link is up: '%s'", t);
	lp_disconnect(0x13);
	run_ms(300);
	t = forget_reply("FORGET C2:00:00:08:9C:27");
	CHECK(!strcmp(t, "@@BT forget peer=c2:00:00:08:9c:27 keys=0/1"), "74 forget peer: the central: '%s'", t);
	bt_port_key_counts(&c, &l);
	CHECK(c == 0 && l == 0 && tags_stored(TAG_BTC, 20) == 0 && tags_stored(TAG_BTV, NVM_NUM_DEVICE_DB_ENTRIES) == 0,
	      "74 forget peer: the LE bond, its CCCD (was %lu) and BTV (was %lu) tags gone", UL(ccc), UL(btv));

	t = forget_reply("FORGET 01:02:03:04:05:06");
	CHECK(!strcmp(t, "@@BT forget peer=01:02:03:04:05:06 keys=0/0"), "74 forget peer: an unknown address: '%s'", t);
	t = forget_reply("FORGET 12:34");
	CHECK(!strcmp(t, "@@ERR args BT"), "74 forget peer: a short address: '%s'", t);
	t = forget_reply("FORGET 01:02:03:04:05:06 x");
	CHECK(!strcmp(t, "@@ERR args BT"), "74 forget peer: something after the address: '%s'", t);

	CHECK(pc_up(1), "74 forget peer: the PC bonds again");
	pc_down();
	t = forget_reply("FORGET");
	CHECK(!strcmp(t, "@@BT forget keys=1/0"), "74 forget peer: the bare BT FORGET still deletes all: '%s'", t);
	if (verbose)
		log_dump(0);
}

/* ---- test 61: every allowed command, both links ---- */

static void t_le_bridge(void *arg)
{
	static const struct { const char *cmd, *undo; int vary; } cmds[] = {
		{ "TIME 2026-11-14 18:00:00", 0, 0 }, { "GETTIME", 0, 1 }, { "STATUS", 0, 1 }, { "INFO", 0, 0 },
		{ "ALARM", 0, 0 }, { "ALARM SET 1 07:00 31 0 20", 0, 0 }, { "ALARM", 0, 0 },
		{ "ALARM RING 1", "ALARM STOP", 0 }, { "ALARM", 0, 0 }, { "ALARM STOP", "ALARM RING 1", 0 },
		{ "ALARM STOP", 0, 0 },
		/* plan 18 R4: SNOOZE (nothing rings; a ringing alarm snoozed; the snoozed one stopped) */
		{ "ALARM SNOOZE", 0, 0 }, { "ALARM RING 1", 0, 0 }, { "ALARM SNOOZE", "ALARM RING 1", 0 }, { "ALARM", 0, 0 },
		{ "ALARM STOP", "ALARM RING 1", 0 },
		{ "ALARM OFF 1", 0, 0 }, { "VOLUME 40", 0, 0 }, { "BRIGHT 12", 0, 0 },
		{ "HOUR12 1", 0, 0 }, { "COLOUR 3", 0, 0 }, { "COLOUR", 0, 0 }, { "COLOUR HOUR 112233", 0, 0 },
		{ "COLOUR MINUTE AUTO", 0, 0 }, { "FONT", 0, 0 }, { "FONT 3", 0, 0 },
		{ "MODE text", 0, 0 }, { "MODE clock", 0, 0 },
		{ "ANIM NEXT", "ANIM PREV", 0 }, { "ANIM PREV", "ANIM NEXT", 0 }, { "SETTINGS", 0, 0 }, { "INFO", 0, 0 },
		/* bad arguments of allowed commands: the serial link's replies */
		{ "VOLUME 300", 0, 0 }, { "BRIGHT 0", 0, 0 }, { "COLOUR 7", 0, 0 }, { "COLOUR HOUR 12", 0, 0 },
		{ "FONT 5", 0, 0 }, { "HOUR12", 0, 0 },
		{ "ANIM UP", 0, 0 }, { "ALARM FOO", 0, 0 }, { "MODE bogus", 0, 0 }, { "SETTINGS NOW", 0, 0 },
		{ "GETTIME now", 0, 0 }, { "TIME 2026-02-30 00:00:00", 0, 0 }, { "INFO X", 0, 0 },
		{ "POWER", 0, 0 }, { "POWER NOW", 0, 0 }, { "POWER OFF 1", 0, 0 },
		/* plan 21: the holiday, the music display, the visualiser, the face, loudness, the settings backup */
		{ "ALARM HOLIDAY", 0, 0 }, { "ALARM HOLIDAY 2026-12-24 2027-01-03", 0, 0 }, { "ALARM HOLIDAY", 0, 0 },
		{ "ALARM HOLIDAY 2026-12-24 2026-12-30 2", 0, 0 }, { "ALARM", 0, 0 }, { "ALARM HOLIDAY OFF", 0, 0 },
		{ "MUSICDISP", 0, 0 }, { "MUSICDISP VIS", 0, 0 }, { "MUSICDISP ANIM", 0, 0 }, { "MUSICDISP CLOCK", 0, 0 },
		{ "VIS", 0, 0 }, { "VIS 3", 0, 0 }, { "VIS RAINBOW", 0, 0 }, { "VIS 5 CLOCK", 0, 0 },
		{ "FACE", 0, 0 }, { "FACE 2", 0, 0 }, { "FACE NIGHT ON", 0, 0 }, { "FACE NIGHT OFF", 0, 0 },
		{ "LOUDNESS", 0, 0 }, { "LOUDNESS ON", 0, 0 }, { "LOUDNESS OFF", 0, 0 }, { "SETTINGS DUMP", 0, 0 },
		{ "ALARM HOLIDAY 2026-02-30 2026-03-01", 0, 0 }, { "ALARM HOLIDAY 2027-01-03 2026-12-24", 0, 0 },
		{ "ALARM HOLIDAY 2026-11-01 2026-11-02 3", 0, 0 }, { "VIS 12", 0, 0 }, { "FACE 6", 0, 0 },
		{ "LOUDNESS X", 0, 0 }, { "MUSICDISP BARS", 0, 0 }, { "SETTINGS LOAD", 0, 0 }, { "SETTINGS LOAD ZZ", 0, 0 },
		{ "SETTINGS LOAD 0A", 0, 0 },
	};
	char ser[2048], ble[2048], a[2048], b[2048];
	uint32_t i, len, ok = 0, pieces = 0;
	const char *t;

	(void)arg;
	if (!le_app_up("61 bridge"))
		return;
	for (i = 0; i < NELEM(cmds); i++) {
		snprintf(ser, sizeof(ser), "%s", serial_reply(cmds[i].cmd));
		if (cmds[i].undo)
			serial_reply(cmds[i].undo);
		t = le_lines(cmds[i].cmd, lines_in(ser));
		snprintf(ble, sizeof(ble), "%s", t);
		len = (uint32_t)strlen(ble);
		masked(a, ser, sizeof(a));
		masked(b, ble, sizeof(b));
		CHECK(ser[0] && !strcmp(cmds[i].vary ? a : ser, cmds[i].vary ? b : ble),
		      "61 bridge: \"%s\": over LE the serial link's %lu line(s)%s, the first: %.*s", cmds[i].cmd,
		      UL(lines_in(ser)), cmds[i].vary ? " (time values masked)" : "", (int)strcspn(ble, "\n"), ble);
		if (strcmp(cmds[i].vary ? a : ser, cmds[i].vary ? b : ble))
			printf("INFO serial: %.*s\n", (int)strcspn(ser, "\n"), ser);
		ok += pieces_ok(len, 23);
		pieces += la.ntf_n;
	}
	/* POWER (allowed over LE): the reply at once; the action is a later EV_POWER, which this harness
	 * does not run (ev_post is a stub, no soft reset here), so only the replies are checked */
	t = le_lines("POWER OFF", 1);
	CHECK(!strcmp(t, "@@POWER off\n"), "61 bridge: POWER OFF over LE: '%s'", t);
	t = le_lines("POWER RESTART", 1);
	CHECK(!strcmp(t, "@@ERR busy POWER\n"), "61 bridge: a second POWER while one is pending: '%s'", t);
	CHECK(ok == NELEM(cmds), "61 bridge: every reply came in notifications of at most 20 bytes, all full but the last "
	      "(%lu of %lu; %lu notifications)", UL(ok), UL(NELEM(cmds)), UL(pieces));
	t = le_lines("STATUS", 4);
	len = (uint32_t)strlen(t);
	CHECK(lines_in(t) == 4 && len > 300 && pieces_ok(len, 23) && !strncmp(t, "@@IRQ 9 ", 8) &&
	      strstr(t, "\n@@STATUS up="), "61 bridge: STATUS over LE: 4 lines, %lu bytes in %lu notifications (MTU 23)",
	      UL(len), UL(la.ntf_n));
	CHECK(att_mtu(517) == 517, "61 bridge: MTU 517");
	t = le_lines("STATUS", 4);
	len = (uint32_t)strlen(t);
	CHECK(lines_in(t) == 4 && la.ntf_n == 1 && la.ntf_max == len,
	      "61 bridge: STATUS at MTU 517: one notification of %lu bytes", UL(len));
	t = le_lines("ALARM SOUNDS", 13);
	len = (uint32_t)strlen(t);
	CHECK(lines_in(t) == 13 && len > BT_LE_NOTE_MAX && pieces_ok(len, 517) && la.ntf_max == BT_LE_NOTE_MAX &&
	      !strncmp(t, "@@SOUNDS count=12 ", 18),
	      "61 bridge: ALARM SOUNDS at MTU 517 (%lu bytes): %lu notifications, the largest %lu bytes, never more "
	      "than 512 (Android discards a longer one)", UL(len), UL(la.ntf_n), UL(la.ntf_max));
	CHECK(st_field(btle_uart(), "drops", 10) == 0 && la.ntf_other == 0 && la.ind == 0,
	      "61 bridge: no reply dropped, nothing on another handle, no indication");
	if (verbose)
		log_dump(0);
}

/* ---- test 62: refusals, busy, INFO, a settings change, a long write ---- */

static void t_le_bridge_rules(void *arg)
{
	static const char *const refused[] = {
		"UPDATE", "BT FORGET", "BT OFF", "BT PAIR", "BT LE", "SLOT", "SLOT SWAP", "SLOT SETUP", "SETTINGS RESET",
		"TONE 440 100", "BEEP 1", "AUDIO", "AUDIO STOP", "KEYCLICK 1", "PLAY MOVIE 1", "FILES", "KEYLOG 5",
		"MP3BENCH 1", "BTDUMP", "CLOCK", "CLOCK 240", "SBCBENCH", "SBCPLAY", "SCREENSLICE 0", "LOOPGAP", "info",
		"Info", "HELLO", "@@TBX INFO", "ALARM RTC", "ALARM RTC 07:00", "ALARM RTC OFF",
	};
	static const uint8_t p1[] = { 0x16, LE_H_CMD, 0, 0, 0, 'I', 'N', 'F' }, p2[] = { 0x16, LE_H_CMD, 0, 3, 0, 'O' };
	static const uint8_t ex[] = { 0x18, 0x01 };
	struct settings before;
	uint32_t i, ok = 0, keys_c0, keys_l0, loud0, upd0;
	char info_tail[400];
	long at;
	const char *t;
	char w[400];

	(void)arg;
	if (!le_app_up("62 rules"))
		return;
	bt_port_key_counts(&keys_c0, &keys_l0);
	before = cur_settings;
	upd0 = settings_updates;
	at = (long)log_len;
	for (i = 0; i < NELEM(refused); i++) {
		t = le_lines(refused[i], 1);
		if (!strcmp(t, "@@ERR not over BLE\n"))
			ok++;
		else
			printf("INFO 62 \"%s\": %s\n", refused[i], t);
	}
	bt_port_key_counts(&i, &loud0);
	CHECK(ok == NELEM(refused), "62 rules: %lu of %lu lines refused with @@ERR not over BLE (UPDATE, BT ..., SLOT ..., "
	      "SETTINGS RESET, sounds, tests, flash, lower case, unknown)", UL(ok), UL(NELEM(refused)));
	CHECK(i == keys_c0 && loud0 == keys_l0 && !memcmp(&before, &cur_settings, sizeof(before)) &&
	      settings_updates == upd0 && bt_host_state() == BT_ST_ON && lp.up && lp.enc,
	      "62 rules: nothing happened: keys and bonds kept (%lu/%lu), settings unchanged, the radio and the link up",
	      UL(i), UL(loud0));
	CHECK(log_find("bt: le: \"BT FORGET\" refused: not over BLE", (uint32_t)at) >= 0 &&
	      log_find("cmd: \"@@TBX BT FORGET\"", (uint32_t)at) < 0,
	      "62 rules: a refusal is logged, the command never reached cmd_handle");
	/* busy: two writes in one main loop pass */
	la.ntf_len = la.ntf_n = 0;
	la.ntf[0] = 0;
	la_want = 2;
	att_write(LE_H_CMD, "INFO", 4, 0);
	att_write(LE_H_CMD, "PING", 4, 0);
	run_until(cond_la_lines, 2000);
	run_ms(50);
	CHECK(!strncmp(la.ntf, "@@ERR busy\n@@INFO build=", 24) && lines_in(la.ntf) == 2,
	      "62 rules: a second line while one waits: @@ERR busy, then the first line's reply (@@INFO)");
	t = le_cmd("PING");
	CHECK(!strncmp(t, "@@PONG ", 7), "62 rules: afterwards the next line is taken");
	/* INFO (plan 25: bd=, the classic address upper case, most significant byte first, before name=) */
	cur_settings.alarm[1].on = 1;
	t = le_lines("INFO", 1);
	snprintf(w, sizeof(w), "%s", t);
	{
		uint8_t bda[6], lea[6];

		bt_port_get_addrs(bda, lea);
		snprintf(info_tail, sizeof(info_tail), " bat=3987 pct=80 chg=1 charging=0 vol=30 bright=8 hour12=0 colour=0 "
			 "mode=clock time=none alarms=0100000000 hourc=auto minc=FFFFFF font=0 bauto=0 bnight=1 bfrom=2200 "
			 "bto=0700 autoconn=1 bd=%02X:%02X:%02X:%02X:%02X:%02X name=", bda[5], bda[4], bda[3], bda[2], bda[1],
			 bda[0]);
	}
	CHECK(!strncmp(w, "@@INFO build=", 13) && strstr(w, " slot=") && strstr(w, " trial=") &&
	      strstr(w, info_tail) &&
	      strstr(w, unit_name()) &&
	      !strcmp(strstr(w, " name=") + 6 + strlen(unit_name()), "\n"),
	      "62 rules: INFO (the unit's own name last): %.*s", (int)strlen(w) - 1, w);
	cur_settings.alarm[1].on = 0;
	/* a settings change: the normal settings path (settings.c saves it by its rules) */
	loud0 = settings_loud;
	upd0 = settings_updates;
	t = le_lines("BRIGHT 13", 1);
	CHECK(!strcmp(t, "@@BRIGHT ok 13\n") && cur_settings.bright == 13 && settings_updates == upd0 + 1 &&
	      settings_loud == loud0 + 1 && unit_bright_steps == 1,
	      "62 rules: BRIGHT 13 over LE: clock_set_bright, one settings_update with its log line (saved by "
	      "settings.c's rules)");
	t = le_lines("SETTINGS", 1);
	CHECK(strstr(t, " bright=13 ") != 0, "62 rules: SETTINGS over LE shows it");
	/* plan 21: the backup over LE: DUMP, a change, the longest LOAD (plan 24: 254 of the 280 bytes) back */
	cur_settings.face = 2;
	cur_settings.vis_style = 4;
	t = le_lines("SETTINGS DUMP", 1);
	snprintf(w, sizeof(w), "SETTINGS LOAD %.*s", (int)strcspn(strstr(t, "dump=") ? strstr(t, "dump=") + 5 : "", "\n"),
		 strstr(t, "dump=") ? strstr(t, "dump=") + 5 : "");
	CHECK(strlen(w) == 14 + 240 && !strncmp(w + 14, "0C", 2), "62 rules: SETTINGS DUMP over LE: 240 hex digits, version 12 (%zu)",
	      strlen(w));
	cur_settings.face = 4;
	cur_settings.vis_style = 0;
	upd0 = settings_updates;
	t = le_lines(w, 1);
	CHECK(!strcmp(t, "@@SETTINGS ok loaded version 12\n") && cur_settings.face == 2 && cur_settings.vis_style == 4 &&
	      settings_updates == upd0 + 1, "62 rules: SETTINGS LOAD over LE (254 bytes): applied through settings_update: %s", t);
	/* plan 24: the same line as a long write in pieces of 18 bytes (Prepare Write at MTU 23, then Execute), as a
	 * phone without a larger MTU sends it */
	cur_settings.face = 4;
	upd0 = settings_updates;
	{
		uint8_t pw[32];
		uint32_t at, k, oks = 0, len = (uint32_t)strlen(w);
		const uint8_t *r;

		la.ntf_len = la.ntf_n = 0;
		la.ntf[0] = 0;
		la_want = 1;
		for (at = 0; at < len; at += k) {
			k = len - at < 18 ? len - at : 18;
			pw[0] = 0x16;
			pw[1] = LE_H_CMD;
			pw[2] = 0;
			pw[3] = (uint8_t)at;
			pw[4] = (uint8_t)(at >> 8);
			memcpy(pw + 5, w + at, k);
			r = att_call(pw, 5 + k);
			oks += r && r[0] == 0x17;
		}
		r = att_call(ex, sizeof(ex));
		run_until(cond_la_lines, 1000);
		CHECK(oks == (len + 17) / 18 && r && r[0] == 0x19 && !strcmp(la.ntf, "@@SETTINGS ok loaded version 12\n") &&
		      cur_settings.face == 2 && settings_updates == upd0 + 1,
		      "62 rules: SETTINGS LOAD of the version 12 record as a long write (%lu pieces): %s", UL(oks), la.ntf);
	}
	/* plan 24: the whole alarm list over LE, 10 alarms in use with long fields (about 900 bytes, more than the
	 * 640 of the reply buffer before plan 24), alarm 10 paused: as over the serial link, nothing cut */
	{
		char ser[2048];
		uint32_t i, len;

		for (i = 0; i < ALARMS; i++)
			cur_settings.alarm[i] = (struct alarm_rec){ 1, 23, 59, 0x7F, 12, 100, 15 << 4 | ALARM_USED, 60 };
		serial_reply("ALARM RING 10");
		serial_reply("ALARM SNOOZE");
		snprintf(ser, sizeof(ser), "%s", serial_reply("ALARM"));
		t = le_lines("ALARM", 11);
		len = (uint32_t)strlen(t);
		CHECK(len > 640 && lines_in(t) == 11 && !strcmp(t, ser) && !strstr(t, "@@ERR full") &&
		      strstr(t, "@@ALARM n=10 on=1 time=23:59 days=127 sound=12 vol=100 snooze=60 times=15 set=1\n") &&
		      strstr(t, "@@ALARM state=paused 10 until --:-- next=none snoozed=1\n"),
		      "62 rules: the alarm list of 10 alarms over LE whole (%lu bytes, as the serial link)", UL(len));
		serial_reply("ALARM STOP");
		for (i = 0; i < ALARMS; i++)
			settings_alarm_default(&cur_settings.alarm[i], i);
	}
	cur_settings.face = 0;
	cur_settings.vis_style = 0;
	t = le_lines("SETTINGS LOAD 0A00", 1);
	CHECK(!strcmp(t, "@@SETTINGS err record\n"), "62 rules: SETTINGS LOAD of a short record over LE: %s", t);
	t = le_lines("BRIGHT TIMES 2300 0630", 1);
	CHECK(!strcmp(t, "@@BRIGHT auto=0 day=13 night=1 from=2300 to=0630 now=13\n"),
	      "62 rules: BRIGHT TIMES over LE (plan 16 D9): %s", t);
	t = le_lines("BRIGHT AUTO ON", 1);
	CHECK(!strncmp(t, "@@BRIGHT auto=1 day=13 night=1 ", 31), "62 rules: BRIGHT AUTO ON over LE: %s", t);
	t = le_lines("BRIGHT AUTO MAYBE", 1);
	CHECK(!strcmp(t, "@@ERR args BRIGHT\n"), "62 rules: BRIGHT AUTO MAYBE over LE: the serial link's error");
	le_lines("BRIGHT AUTO OFF", 1);
	/* a long write of an allowed line */
	la.ntf_len = la.ntf_n = 0;
	la.ntf[0] = 0;
	la_want = 1;
	t = (const char *)att_call(p1, sizeof(p1));
	t = (const char *)att_call(p2, sizeof(p2));
	att_call(ex, sizeof(ex));
	run_until(cond_la_lines, 1000);
	CHECK(!strncmp(la.ntf, "@@INFO build=", 13), "62 rules: a long write (\"INF\", \"O\", Execute): the INFO line");
	/* log lines are not replies */
	at = (long)log_len;
	t = le_lines("MODE text", 1);
	CHECK(!strcmp(t, "@@MODE ok text\n") && log_find("cmd: \"@@TBX MODE text\"", (uint32_t)at) >= 0,
	      "62 rules: the command's own log line (cmd: ...) stays in the log, only @@MODE comes over LE");
	CHECK(st_field(btle_uart(), "drops", 10) == 0, "62 rules: no reply dropped");
	if (verbose)
		log_dump(0);
}

/* ---- tests 63 and 64: the pairing mode gate (D5) ---- */

static void t_pair_gate(void *arg)
{
	uint32_t ms, m, c, l;
	long at;

	(void)arg;
	unit_boot(1000, 1);
	if (!radio_on(&ms)) {
		CHECK(0, "63 gate: the radio did not start");
		return;
	}
	run_ms(1000);
	/* LE outside pairing mode */
	lp_connect();
	run_until(cond_lp_up, 500);
	run_ms(100);
	at = (long)log_len;
	smp_rat = 0;
	lp_pair();
	run_ms(500);
	bt_port_key_counts(&c, &l);
	CHECK(lp.pairing_failed && lp.fail_reason == 0x03 && lp.smp_pdus[2] == 0 && !lp.got_ltk && lp.enc == 0 && l == 0,
	      "63 gate: an LE Pairing Request outside pairing mode: Pairing Failed (reason %02lx), no Pairing Response, no "
	      "key, no bond (%lu)", UL(lp.fail_reason), UL(l));
	CHECK(log_count("bt: LE pairing from c2:00:00:08:9c:27 refused: not in pairing mode", (uint32_t)at) == 1 &&
	      log_find("bt: LE pairing started", (uint32_t)at) < 0 && log_find("bt: LE pairing: status", (uint32_t)at) < 0,
	      "63 gate: logged once as a refusal (no started / status lines)");
	lp.pairing_failed = 0;
	lp.smp_state = 0;
	lp_pair();
	run_ms(500);
	lp.pairing_failed = 0;
	lp.smp_state = 0;
	lp_pair();
	run_ms(500);
	CHECK(log_count("bt: LE pairing from c2:00:00:08:9c:27 refused", (uint32_t)at) == 1 && lp.smp_pdus[5] == 3 &&
	      lp.smp_pdus[2] == 0, "63 gate: two more requests within 10 s refused (Pairing Failed %lu times in all) "
	      "without another log line", UL(lp.smp_pdus[5]));
	run_ms(10000);
	lp.pairing_failed = 0;
	lp.smp_state = 0;
	lp_pair();
	run_ms(500);
	CHECK(log_count("bt: LE pairing from c2:00:00:08:9c:27 refused", (uint32_t)at) == 2 && lp.pairing_failed,
	      "63 gate: after 10 s the next refusal is logged again");
	/* inside pairing mode on the same link: accepted */
	lp.pairing_failed = 0;
	lp.smp_state = 0;
	CHECK(le_pair() && log_has("bt: LE Just Works request, accepted"), "63 gate: in pairing mode the LE pairing works");
	memcpy(sh->blob, lp.ltk, 16);
	memcpy(sh->blob + 16, lp.rand, 8);
	sh->blob[24] = (uint8_t)lp.ediv;
	sh->blob[25] = (uint8_t)(lp.ediv >> 8);
	lp_disconnect(0x13);
	run_ms(1500);			/* the second of pairing mode is over */
	CHECK(log_has("bt: pairing mode over"), "63 gate: pairing mode over");
	/* classic outside pairing mode */
	m = mark_cmds();
	at = (long)log_len;
	cp_connect();
	run_until(cond_cp_up, 500);
	cp_authenticate();
	run_ms(500);
	bt_port_key_counts(&c, &l);
	CHECK(cmd_count(0x040c, m) == 1 && cmd_count(0x0406, m) == 1 && cp.disc_reason == 0x13 && !cp.up &&
	      bt_host_links() == 0 && cmd_count(0x0434, m) == 0 && cp.io_reply == 0 && cp.confirm_reply == 0 &&
	      !cp.ssp_done && c == 0,
	      "63 gate: a classic pairing outside pairing mode: the link is dropped at once (Disconnect, reason %02x; "
	      "no IO_Capability_Request_Negative_Reply, chosen when BBLib2 did not know it), no IO capabilities, no "
	      "confirmation, no key (%lu)", cp.disc_reason, UL(c));
	CHECK(log_count("bt: classic pairing from 02:00:00:05:d3:5e refused: not in pairing mode", (uint32_t)at) == 1 &&
	      log_find("bt: pairing with", (uint32_t)at) < 0, "63 gate: logged once as a refusal");
	cp_connect();
	run_until(cond_cp_up, 500);
	cp_authenticate();
	run_ms(500);
	CHECK(cmd_count(0x0406, m) == 2 && !cp.up && cp.io_neg == 0 &&
	      log_count("bt: classic pairing from 02:00:00:05:d3:5e refused", (uint32_t)at) == 1,
	      "63 gate: again within 10 s: dropped again (%lu Disconnects), not logged again", UL(cmd_count(0x0406, m)));
	/* inside pairing mode: accepted */
	pair_mode();
	cp_connect();
	run_until(cond_cp_up, 500);
	cp_authenticate();
	run_until(cond_ssp_done, 1500);
	run_ms(300);
	bt_port_key_counts(&c, &l);
	CHECK(cp.ssp_done && cp.io_reply == 1 && cp.confirm_reply == 1 && c == 1 && l == 1,
	      "63 gate: in pairing mode the classic pairing works: keys %lu/%lu", UL(c), UL(l));
	/* pairing mode ends between a second phone's IO capabilities and its confirmation request */
	cp_disconnect(0x13);
	run_until(cond_cp_down, 500);
	run_ms(1500);
	memcpy(cp.addr, PHONE2_ADDR, 6);
	cp.handle = 0x002B;
	cp.ssp_done = cp.io_reply = cp.confirm_reply = 0;
	cp.confirm_delay_ms = 1500;
	m = mark_cmds();
	at = (long)log_len;
	pair_mode();
	cp_connect();
	run_until(cond_cp_up, 500);
	cp_authenticate();
	run_ms(2500);
	bt_port_key_counts(&c, &l);
	CHECK(cmd_count(0x042b, m) == 1 && cmd_count(0x042d, m) == 1 && cmd_count(0x042c, m) == 0 && !cp.ssp_done &&
	      c == 1 && log_find("bt: pairing mode over", (uint32_t)at) >= 0,
	      "63 gate: pairing mode over before the confirmation: BTstack declines it (User_Confirmation_Request_"
	      "Negative_Reply), no key (%lu)", UL(c));
	CHECK(log_count("bt: classic pairing from 02:00:00:0b:32:11 refused: not in pairing mode", (uint32_t)at) == 1 &&
	      log_find("Just Works confirmation from 02:00:00:0b:32:11", (uint32_t)at) < 0,
	      "63 gate: that refusal is logged once (at Simple_Pairing_Complete)");
	if (verbose)
		log_dump(0);
}

static void t_pair_gate_keys(void *arg)
{
	uint32_t ms, m, c, l;
	long at;

	(void)arg;
	unit_boot(1000, 1);
	if (!radio_on(&ms)) {
		CHECK(0, "64 gate, stored keys: the radio did not start");
		return;
	}
	run_ms(1500);
	at = (long)log_len;
	m = mark_cmds();
	cp_connect();
	run_until(cond_cp_up, 500);
	cp_authenticate();
	run_until(cond_cp_authed, 1500);
	run_ms(200);
	CHECK(cp.key_reply == 1 && cp.enc && cp.io_neg == 0 && cmd_count(0x0434, m) == 0,
	      "64 gate, stored keys: the phone's stored key works outside pairing mode (Link_Key_Request_Reply, encrypted)");
	CHECK(le_reconnect(), "64 gate, stored keys: the LE bond re-encrypts outside pairing mode (no pairing)");
	bt_port_key_counts(&c, &l);
	CHECK(c == 1 && l == 1 && log_find("refused: not in pairing mode", (uint32_t)at) < 0 &&
	      !strcmp(line_word(bt_status_line(), "pair"), "0"),
	      "64 gate, stored keys: keys %lu/%lu, no refusal, pairing mode off", UL(c), UL(l));
	if (verbose)
		log_dump(0);
}

/* ---- test 65: Service Changed ---- */

static void sc_hold_slot(void)		/* step 6: an indication (not ours) left unconfirmed by the central */
{
	static const uint8_t v[2] = { 0x03, 0x00 };

	att_server_indicate((hci_con_handle_t)lp.handle, 0x0003, v, sizeof(v));
	run_ms(50);
}

static void t_le_sc(void *arg)
{
	static const uint8_t range[6] = { 0x08, 0x00, 0x01, 0x00, 0xFF, 0xFF };	/* handle 8, 0001..ffff */
	uint32_t step = *(uint32_t *)arg, ms;
	const uint8_t *r;
	const char *t;
	char w[64];
	int i;

	snprintf(w, sizeof(w), "65 Service Changed (version %u, step %lu)", bt_gatt_db_version, UL(step));
	if (step == 0) {		/* the new bond: the central turns the indications on */
		if (!le_app_up(w))
			return;
		r = att_write(LE_H_SC_CCC, "\x02\x00", 2, 1);
		run_ms(300);
		i = sm_le_device_index(lp.handle);
		CHECK(r && r[0] == 0x13 && la.ind == 0 && i >= 0 && bt_port_gatt_version((uint32_t)i) == 1,
		      "%s: a new bond: no indication, version 1 stored for its bond (index %d)", w, i);
		memcpy(sh->blob, lp.ltk, 16);
		memcpy(sh->blob + 16, lp.rand, 8);
		sh->blob[24] = (uint8_t)lp.ediv;
		sh->blob[25] = (uint8_t)(lp.ediv >> 8);
		lp_disconnect(0x13);
		run_ms(300);
		return;
	}
	unit_boot(1000, 1);
	if (!radio_on(&ms)) {
		CHECK(0, "%s: the radio did not start", w);
		return;
	}
	run_ms(1000);
	la_no_confirm = step == 2 || step == 6 || step == 7;
	le_before_enc = step == 6 ? sc_hold_slot : 0;
	if (!le_reconnect()) {
		CHECK(0, "%s: no re-encryption", w);
		return;
	}
	run_ms(300);
	i = sm_le_device_index(lp.handle);
	if (step == 1 || step == 4) {	/* the same version: quiet */
		CHECK(la.ind == 0 && i >= 0 && bt_port_gatt_version((uint32_t)i) == bt_gatt_db_version &&
		      log_find("Service Changed sent", 0) < 0, "%s: the version the central saw: no indication", w);
	} else if (step == 2) {		/* raised; the central does not confirm */
		CHECK(la.ind == 1 && la.ind_len == 6 && !memcmp(la.ind_val, range, 6) && la.confirms == 0 &&
		      log_has("bt: le: database version 2, the central saw 1: Service Changed sent"),
		      "%s: a raised version: the indication for 0001..ffff on handle 8, logged", w);
		CHECK(i >= 0 && bt_port_gatt_version((uint32_t)i) == 1, "%s: not confirmed: the version stays 1", w);
	} else if (step == 3) {		/* again, confirmed */
		CHECK(la.ind == 1 && la.confirms == 1 && i >= 0 && bt_port_gatt_version((uint32_t)i) == 2 &&
		      log_has("bt: le: Service Changed confirmed, version stored (status 00)"),
		      "%s: sent again at the next link, confirmed, version 2 stored", w);
	} else if (step == 6) {		/* raised to 3; an indication of the test's own holds BTstack's one slot */
		CHECK(la.ind == 1 && la.ind_val[0] == 0x03 && i >= 0 && bt_port_gatt_version((uint32_t)i) == 2 &&
		      log_has("bt: le: database version 3, the central saw 2: Service Changed sent"),
		      "%s: Service Changed due while another indication waits: att_server_indicate refused, only "
		      "that one reached the central", w);
		la_no_confirm = 0;
		acl_up(lp.handle, 4, (const uint8_t *)"\x1e", 1);	/* the central confirms the other one */
		run_ms(300);
		CHECK(la.ind == 2 && la.ind_len == 6 && !memcmp(la.ind_val, range, 6) && la.confirms == 1 &&
		      bt_port_gatt_version((uint32_t)i) == 3 &&
		      log_has("bt: le: Service Changed confirmed, version stored (status 00)"),
		      "%s: retried at the next send slot once the slot was free: sent, confirmed, version 3 stored", w);
	} else if (step == 7) {		/* raised to 4; a re-encryption while the indication waits for its confirmation */
		CHECK(la.ind == 1 && la.confirms == 0 && log_count("Service Changed sent", 0) == 1,
		      "%s: the indication sent, not confirmed yet", w);
		lp.ltk_reply = 0;
		lp_start_encryption_stored();
		run_ms(500);
		CHECK(log_count("bt: LE re-encryption with the stored key: status 00", 0) == 2 && la.ind == 1 &&
		      log_count("Service Changed sent", 0) == 1 && bt_port_gatt_version((uint32_t)i) == 3,
		      "%s: a second re-encryption meanwhile does not start it again (one indication, one log line)", w);
		la_no_confirm = 0;
		acl_up(lp.handle, 4, (const uint8_t *)"\x1e", 1);
		run_ms(300);
		CHECK(bt_port_gatt_version((uint32_t)i) == 4 &&
		      log_has("bt: le: Service Changed confirmed, version stored (status 00)"),
		      "%s: the late confirmation stores version 4", w);
		r = att_write(LE_H_SC_CCC, "\x00\x00", 2, 1);	/* the central turns the indications off */
		run_ms(100);
		CHECK(r && r[0] == 0x13, "%s: the central turns the Service Changed indications off", w);
	} else if (step == 5) {		/* raised to 5, indications off */
		CHECK(la.ind == 0 && i >= 0 && bt_port_gatt_version((uint32_t)i) == 5 &&
		      log_has("bt: le: database version 5, the central saw 4; Service Changed indications off: not sent"),
		      "%s: indications off: nothing sent, version 5 stored", w);
		lp_disconnect(0x13);
		run_ms(300);
		bt_cmd("FORGET");
		CHECK(bt_port_gatt_version((uint32_t)i) == 0, "%s: BT FORGET deletes the stored versions", w);
		if (verbose)
			log_dump(0);
		return;
	}
	t = le_cmd("PING");
	CHECK(!strncmp(t, "@@PONG ", 7), "%s: PING answered", w);
	lp_disconnect(0x13);
	run_ms(300);
	if (verbose)
		log_dump(0);
}

/* ---- test 66: a reply longer than the buffer; control bytes in a line ---- */

static void t_le_bridge_limits(void *arg)
{
	static const struct { const char *b; uint32_t n; const char *what; } bad[] = {
		{ "x\n@@BRIGHT ok 3", 15, "an LF in the middle" }, { "BRIGHT\t3", 8, "a TAB" },
		{ "BRIGHT 3\x7f", 9, "DEL" }, { "BRI\0GHT 3", 9, "a NUL in the middle" }, { "\x1b[2J", 4, "ESC" },
	};
	char ser[4096], ble[4096];
	uint32_t i, len, drops0, ok = 0;
	long at;
	const char *t, *e;

	(void)arg;
	if (!le_app_up("66 limits"))
		return;
	unit_irq_lines = 44;		/* about 1,700 bytes: more than BT_LE_OUT (1152 since plan 24) */
	snprintf(ser, sizeof(ser), "%s", serial_reply("STATUS"));
	drops0 = (uint32_t)st_field(btle_uart(), "drops", 10);
	t = le_lines("STATUS", 100);
	snprintf(ble, sizeof(ble), "%s", t);
	len = (uint32_t)strlen(ble);
	e = len > 11 ? ble + len - 11 : ble;
	CHECK(strlen(ser) > BT_LE_OUT && len < BT_LE_OUT && !strcmp(e, "@@ERR full\n") &&
	      !strncmp(ser, ble, (size_t)(e - ble)) && (e == ble || e[-1] == '\n') && lines_in(ble) > 10,
	      "66 limits: STATUS with %lu @@IRQ lines (%lu bytes over the serial link): over LE %lu whole lines, then "
	      "@@ERR full (%lu bytes)", UL(unit_irq_lines), UL(strlen(ser)), UL(lines_in(ble) - 1), UL(len));
	snprintf(ser, sizeof(ser), "bt: le: reply longer than %u bytes: ended with @@ERR full", BT_LE_OUT);
	CHECK(st_field(btle_uart(), "drops", 10) == drops0 + 1 && log_has(ser),
	      "66 limits: counted once as a drop, logged");
	unit_irq_lines = 2;
	t = le_lines("STATUS", 4);
	CHECK(lines_in(t) == 4 && !strstr(t, "@@ERR full"), "66 limits: the next STATUS is whole again");
	for (i = 0; i < NELEM(bad); i++) {
		at = (long)log_len;
		la.ntf_len = la.ntf_n = 0;
		la.ntf[0] = 0;
		la_want = 1;
		att_write(LE_H_CMD, bad[i].b, bad[i].n, 1);
		run_until(cond_la_lines, 1000);
		run_ms(50);
		if (!strcmp(la.ntf, "@@ERR bad bytes\n") && log_find("bt: le: command \"", (uint32_t)at) < 0 &&
		    log_find("cmd: ", (uint32_t)at) < 0 && log_find("refused: byte ", (uint32_t)at) >= 0)
			ok++;
		else
			printf("INFO 66 %s: %s", bad[i].what, la.ntf);
	}
	CHECK(ok == NELEM(bad) && cur_settings.bright == 8,
	      "66 limits: lines with an LF in the middle, a TAB, DEL, a NUL in the middle, ESC: @@ERR bad bytes, "
	      "not logged as a command, not parsed (brightness still 8)");
	t = le_cmd("BRIGHT 3\r\n");
	CHECK(!strcmp(t, "@@BRIGHT ok 3\n"), "66 limits: CR LF at the end are still taken off: @@BRIGHT ok 3");
	if (verbose)
		log_dump(0);
}

/* ---- test 67: the sound effects of the phone's classic link (plan 16 D7, bt_host.c fx_link, app/effects.c).
 * audio_beep is the counting stand in (beep_fx, beep_last: 10 connect, 11 disconnect); the gate is the real one ---- */

/* a phone (PHONE_ADDR) connects and encrypts (new_bond: pairing, else its stored key) */
static int phone_up(int new_bond)
{
	cp_reset();
	pa_reset();
	cp_connect();
	run_until(cond_cp_up, 500);
	pair_mode();
	cp_authenticate();
	run_until(new_bond ? cond_ssp_done : cond_cp_authed, 1500);
	run_ms(300);
	return cp.up && cp.enc;
}

static int fx_log(const char *s, uint32_t m)
{
	return log_after(s, m);
}

static void t_fx(void *arg)
{
	uint32_t b0, m, ms;
	uint8_t e[4];
	struct cmd c;

	(void)arg;
	upd_unit(0);
	CHECK(radio_on(&ms), "67 effects: the radio starts");
	run_ms(500);
	/* the key click setting is the switch: off, a phone's link makes no sound (and says why) */
	cur_settings.keyclick = 0;
	b0 = beep_fx;
	m = log_len;
	CHECK(phone_up(1), "67 effects: the phone paired and its link is encrypted (key click off)");
	CHECK(beep_fx == b0 && fx_log("fx: connect skipped (keyclick off)", m),
	      "67 effects: key click off: connected is silent (calls %u)", beep_fx - b0);
	m = log_len;
	peer_down();
	CHECK(beep_fx == b0 && fx_log("fx: disconnect skipped (keyclick off)", m),
	      "67 effects: key click off: disconnected is silent");
	/* on: connected when the link is encrypted, once per link; disconnected when it goes down */
	cur_settings.keyclick = 1;
	m = log_len;
	CHECK(phone_up(0), "67 effects: the phone is back with its stored key (key click on)");
	CHECK(beep_fx == b0 + 1 && beep_last == AUDIO_FX_BEEP + AUDIO_FX_CONNECT && fx_log("fx: connect", m),
	      "67 effects: connected after the encryption: beep %u, once (calls %u)", beep_last, beep_fx - b0);
	e[0] = 0;
	e[1] = (uint8_t)cp.handle;
	e[2] = (uint8_t)(cp.handle >> 8);
	e[3] = 1;
	ev(0x08, e, 4);			/* the same encryption again (a key refresh) */
	run_ms(100);
	CHECK(beep_fx == b0 + 1, "67 effects: a second Encryption_Change of the same link makes no second sound");
	m = log_len;
	peer_down();
	CHECK(beep_fx == b0 + 2 && beep_last == AUDIO_FX_BEEP + AUDIO_FX_DISCONNECT && fx_log("fx: disconnect", m),
	      "67 effects: disconnected when the link goes down: beep %u (calls %u)", beep_last, beep_fx - b0);
	m = log_len;
	run_ms(300);
	CHECK(beep_fx == b0 + 2, "67 effects: and no second sound for the same link");
	/* the player busy (any source): skipped, not queued */
	b0 = beep_fx;
	audio_flag = 1;
	m = log_len;
	CHECK(phone_up(0), "67 effects: the phone again, the player busy");
	CHECK(beep_fx == b0 && fx_log("fx: connect skipped (busy)", m), "67 effects: the player is busy: skipped");
	audio_flag = 0;
	run_ms(500);
	CHECK(beep_fx == b0, "67 effects: and not queued: nothing plays when the player is free again");
	peer_down();
	/* an alarm rings: skipped */
	cur_settings.alarm[0] = (struct alarm_rec){ 1, 7, 0, 0x7F, 0, 15, ALARM_USED, ALARM_SNOOZE_DEFAULT };
	timer_start(250000, 250000, alarm_timer, 0);
	alarm_cmd("RING 1");
	run_ms(600);
	b0 = beep_fx;
	m = log_len;
	CHECK(alarm_ringing() && bt_host_state() == BT_ST_ON, "67 effects: an alarm rings, the radio stays on");
	CHECK(phone_up(0), "67 effects: the phone connects during the ring");
	CHECK(beep_fx == b0 && fx_log("fx: connect skipped (alarm ring)", m),
	      "67 effects: during an alarm ring: skipped (calls %u)", beep_fx - b0);
	peer_down();
	CHECK(alarm_stop("test") && !alarm_ringing(), "67 effects: the alarm stopped");
	/* the app's LE link: silent, also with an encryption event */
	b0 = beep_fx;
	m = log_len;
	lp_reset();
	lp_connect();
	run_ms(300);
	e[0] = 0;
	e[1] = (uint8_t)lp.handle;
	e[2] = (uint8_t)(lp.handle >> 8);
	e[3] = 1;
	ev(0x08, e, 4);
	run_ms(100);
	lp_disconnect(0x13);
	run_ms(300);
	CHECK(beep_fx == b0 && !fx_log("fx: ", m), "67 effects: the app's LE link makes no sound (calls %u)",
	      beep_fx - b0);
	/* BT OFF with a link up: the radio goes off on purpose, no disconnected sound */
	CHECK(phone_up(0), "67 effects: the phone connects (before BT OFF)");
	b0 = beep_fx;
	m = log_len;
	radio_off();
	CHECK(bt_host_state() == BT_ST_OFF && beep_fx == b0 && !fx_log("fx: disconnect", m),
	      "67 effects: BT OFF with the link up: silent (calls %u)", beep_fx - b0);
	CHECK(radio_on(0), "67 effects: the radio starts again");
	run_ms(500);
	/* a stream plays: the command, which uses the same gate, says so; the link dropping later is heard */
	CHECK(phone_up(0) && pa_signalling() && pa_open_stream(SBC_44K_JOINT, 2, 53) && pa_start(44100, 0),
	      "67 effects: the phone opens a stream");
	run_ms(500);
	b0 = beep_fx;
	memset(&c, 0, sizeof(c));
	c.type = CMD_EFFECT;
	c.value = AUDIO_FX_CONNECT;
	m = log_len;
	audio_cmd(&c);
	CHECK(bt_host_streaming() && beep_fx == b0 && fx_log("@@EFFECT err streaming", m),
	      "67 effects: while the phone streams: @@EFFECT err streaming, nothing played");
	c.value = AUDIO_FX_N;
	m = log_len;
	audio_cmd(&c);
	CHECK(fx_log("@@EFFECT err bad effect", m), "67 effects: no such effect: refused");
	c.value = AUDIO_FX_ON;
	mp.on = 0;
	b0 = beep_fx;
	peer_down();
	run_ms(200);
	CHECK(!bt_host_streaming() && beep_fx == b0 + 1 && beep_last == AUDIO_FX_BEEP + AUDIO_FX_DISCONNECT,
	      "67 effects: the link goes down under the stream: the stream stops first, then the falling notes (calls %u)",
	      beep_fx - b0);
	m = log_len;
	audio_cmd(&c);
	CHECK(!bt_host_streaming() && fx_log("@@EFFECT ok on", m) && beep_last == AUDIO_FX_BEEP + AUDIO_FX_ON,
	      "67 effects: the stream is over (link down): the command plays the effect (beep %u)", beep_last);
	if (verbose)
		log_dump(0);
}

/* the update host (plan 11 R8): the PC's first link, before the unit knows it, is an ordinary phone's; once it
 * opened the update link it is the update host: its disconnection and every later link are silent */
static void t_fx_uhost(void *arg)
{
	uint32_t b0, m;

	(void)arg;
	upd_unit(0);
	radio_on(0);
	cur_settings.keyclick = 1;
	b0 = beep_fx;
	CHECK(pc_up(1) && rf_open(), "67 update host: the PC paired and the update link is open");
	CHECK(beep_fx == b0 + 1 && beep_last == AUDIO_FX_BEEP + AUDIO_FX_CONNECT,
	      "67 update host: the first link of an unknown device is heard once (calls %u)", beep_fx - b0);
	m = log_len;
	pc_down();
	CHECK(!strcmp(uhost_word(), "02:00:00:06:6a:31") && beep_fx == b0 + 1 && fx_log("fx: ", m) == 0,
	      "67 update host: the PC is the update host by now: its disconnection is silent (calls %u)",
	      beep_fx - b0);
	b0 = beep_fx;
	m = log_len;
	CHECK(pc_up(0), "67 update host: the PC connects again with its stored key");
	pc_down();
	CHECK(beep_fx == b0 && fx_log("fx: ", m) == 0,
	      "67 update host: later links of the update host are silent both ways (calls %u)", beep_fx - b0);
	if (verbose)
		log_dump(0);
}

/* ---- tests 69 to 71: plan 25, the phone app's update channel (BT_UPD_APP_CHANNEL, analysis/app/25-phone-update-plan.md
 * 3.1) ----------------------------------------------------------------------------------------------------------------
 *
 * The phone (PHONE_ADDR), bonded, streaming with AVRCP up, speaks RFCOMM by hand as the PC does (rf_*, server channel 8:
 * DLCI 16) on the same ACL link as its music. Its session does not make it the update host; its stream is paused at
 * the first ERASE or WRITE (AVRCP pause, no sink, a start refused) and may play again when the session ends without a
 * SWITCH. */

static const uint8_t APP_UUID[16] = {	/* b3e56df9-61f8-4b34-87b9-88932955813f, big endian as on the air */
	0xb3, 0xe5, 0x6d, 0xf9, 0x61, 0xf8, 0x4b, 0x34, 0x87, 0xb9, 0x88, 0x93, 0x29, 0x55, 0x81, 0x3f,
};

static int bytes_in(const uint8_t *p, uint32_t n, const void *w, uint32_t wn)
{
	uint32_t i;

	for (i = 0; i + wn <= n; i++)
		if (!memcmp(p + i, w, wn))
			return 1;
	return 0;
}

/* the SDP server's records that a ServiceSearchRequest for a 128 bit UUID (uuid as the request carries it) finds:
 * the server's own match (sdp_record_matches_service_search_pattern, as sdp_handle_service_search_request uses it)
 * over every registered record handle; their number, their handles (at most 4) */
static uint32_t sdp_search128(const uint8_t uuid[16], uint32_t *handles)
{
	uint8_t pat[19];
	uint8_t *rec;
	uint32_t h, n = 0;

	pat[0] = 0x35;			/* a sequence of one UUID128 */
	pat[1] = 17;
	pat[2] = 0x1C;
	memcpy(pat + 3, uuid, 16);
	for (h = 0x10000U; h < 0x10040U; h++) {
		rec = sdp_get_record_for_handle(h);
		if (rec && sdp_record_matches_service_search_pattern(rec, pat)) {
			if (n < 4)
				handles[n] = h;
			n++;
		}
	}
	return n;
}

/* the phone pairs, opens A2DP and AVRCP and streams: 1 playing */
static int app_phone_streams(void)
{
	if (!phone_a2dp(1) || !ar_phone_connect() || !pa_open_stream(SBC_44K_JOINT, 2, 53) || !pa_start(44100, 0))
		return 0;
	run_ms(1500);
	return bt_host_streaming() && a2dp_field("packets") > 100;
}

/* the phone opens server channel 8: 1 when the unit sent READY */
static int app_open(void)
{
	rf_reset();
	rf_dlci = 16U;
	return rf_open();
}

/* the phone suspends its stream (as a phone does after the AVRCP pause) */
static void app_suspend(void)
{
	mp.on = 0;
	pa_seid_call(0x09);
	run_ms(200);
}

/* 69: the app's channel. arg: 0 the SDP record and a dry run (PING, CRC, ABORT: the music untouched), 1 a full
 * install (paused at the first ERASE, a start refused, SWITCH; the phone stays the last phone, not the update host),
 * 2 after that SWITCH's restart: D7 pages the phone, its A2DP is accepted */
static void t_app_upd(void *arg)
{
	uint32_t which = *(uint32_t *)arg, h[4], n, len, p0, plays0, crc, i, bad = 0, ack_ms, m;
	unsigned long nosink, bb, bts;
	uint8_t *rec, want[17], rev[16], sb[6];
	static const uint8_t rfc8[5] = { 0x19, 0x00, 0x03, 0x08, BT_UPD_APP_CHANNEL };
	int w;

	if (which == 2) {
		upd_unit(1);		/* slot B runs: the image the SWITCH named */
		cp.answer = 1;
		cp.page_ms = 600;
		ph.accept_av = 1;
		CHECK(radio_on(0) && log_has("bt: reconnect: paging 02:00:00:05:d3:5e for 30 s (radio start)"),
		      "69 after the restart: D7 pages the phone that updated");
		run_until(cond_cp_enc, 4000);
		CHECK(cp.enc, "69 after the restart: the phone answered with its key, encrypted");
		pa_reset();
		CHECK(pa_signalling() && !strcmp(av_state(), "connected") && !log_has("refused from the update host"),
		      "69 after the restart: the phone's A2DP signalling is accepted (a2dp=%s)", av_state());
		CHECK(last_is(PHONE_ADDR) && !strcmp(uhost_word(), "none"),
		      "69 after the restart: the phone is the last phone, no update host (uhost=%s)", uhost_word());
		if (verbose)
			log_dump(0);
		return;
	}
	upd_unit(0);
	CHECK(radio_on(0), "69 app %u: the radio starts", which);
	if (which == 0) {
		n = sdp_search128(APP_UUID, h);
		rec = n == 1 ? sdp_get_record_for_handle(h[0]) : 0;
		len = rec ? de_get_len(rec) : 0;
		CHECK(rec != 0, "69 app SDP: a ServiceSearch for b3e56df9-61f8-4b34-87b9-88932955813f (big endian, as Android "
		      "sends it) finds one record (%lu)", UL(n));
		want[0] = 0x1C;		/* UUID, 16 bytes */
		memcpy(want + 1, APP_UUID, 16);
		CHECK(rec && bytes_in(rec, len, want, 17) && bytes_in(rec, len, rfc8, 5) &&
		      bytes_in(rec, len, BT_UPD_APP_NAME, sizeof(BT_UPD_APP_NAME) - 1),
		      "69 app SDP: the record holds the UUID in that byte order, RFCOMM channel 8 and \"%s\" (%lu bytes)",
		      BT_UPD_APP_NAME, UL(len));
		num("upd_app_sdp_bytes", len);
		for (i = 0; i < 16; i++)
			rev[i] = APP_UUID[15 - i];
		CHECK(sdp_search128(rev, h) == 0, "69 app SDP: the UUID with its bytes reversed finds nothing");
	}
	CHECK(app_phone_streams(), "69 app %u: the phone paired, opened A2DP and AVRCP and streams", which);
	p0 = pt_count(0x46);
	plays0 = pt_count(0x44);
	CHECK(app_open(), "69 app %u: the phone opens channel 8: READY (%s)", which, rf.ready);
	CHECK(log_has("bt: update link open from 02:00:00:05:D3:5E (channel 8,"),
	      "69 app %u: the log names the phone and channel 8", which);
	run_ms(BT_AVRCP_OPEN_MS);
	CHECK(!strcmp(uhost_word(), "none") && !log_has("bt: update host") && last_is(PHONE_ADDR),
	      "69 app %u: not stored as the update host (uhost=%s), the phone stays the last phone", which, uhost_word());
	CHECK(bt_host_streaming() && bt_host_avrcp_up() && !strcmp(av_state(), "streaming") && !log_has("closed, the update host's"),
	      "69 app %u: its stream plays on, A2DP and AVRCP stay", which);
	if (which == 0) {
		nosink = a2dp_field("nosink");
		CHECK(tf_call(UPD_PING, 0, 0, 0, 0, 0, 2000), "69 app dry run: PING (%s)", tf_reply);
		CHECK(tf_call(UPD_CRC, 0, UPD_SLOT_SIZE, 0, 0, 0, 30000) && !strncmp(tf_reply, "@@CRC ", 6),
		      "69 app dry run: the whole slot CRC (%s)", tf_reply);
		CHECK(tf_call(UPD_ABORT, 0, 0, 0, 0, 0, 2000), "69 app dry run: ABORT (%s)", tf_reply);
		run_ms(500);
		CHECK(bt_host_streaming() && pt_count(0x46) == p0 && a2dp_field("nosink") == nosink &&
		      !log_has("an update writes"), "69 app dry run: the music untouched (no pause sent, no packet dropped)");
		rf_tx(RF_DLCI, 0x53, 0, 0, 0, 0);	/* the app closes the channel */
		run_ms(300);
		CHECK(!strcmp(bt_upd_state_name(), "off") && bt_host_streaming() && !log_has("plays again") &&
		      pt_count(0x44) == plays0, "69 app dry run: the session closed, the stream still plays, nothing sent");
		CHECK(gheap.bad_frees == 0 && gheap.fails == 0 && heap_check(&gheap) == 0,
		      "69 app dry run: the heap is consistent, no failed allocation");
		if (verbose)
			log_dump(0);
		return;
	}
	/* a full install, slot B blank */
	CHECK(tf_call(UPD_ERASE, 0, UPD_BLOCK, 0, 0, 0, 20000), "69 app install: the first ERASE (%s)", tf_reply);
	CHECK(pt_count(0x46) == p0 + 1 && log_has("bt: a2dp: an update writes: the phone paused (00)") && !bt_host_streaming(),
	      "69 app install: the first ERASE paused the phone (AVRCP PAUSE) and closed our sink");
	CHECK(log_find("an update writes: the phone paused", 0) >= 0 &&
	      log_find("an update writes: the phone paused", 0) < log_find("changed over Bluetooth", 0),
	      "69 app install: the pause came before the flash changed (the change note of the first erase)");
	nosink = a2dp_field("nosink");
	run_ms(300);
	CHECK(a2dp_field("nosink") > nosink, "69 app install: its media packets are dropped meanwhile (%lu)",
	      a2dp_field("nosink") - nosink);
	app_suspend();
	CHECK(pa_start(44100, 0), "69 app install: the phone starts again during the update");
	run_ms(300);
	CHECK(log_has("bt: a2dp: start refused: an update writes") && !bt_host_streaming() && pt_count(0x46) == p0 + 2,
	      "69 app install: refused (no sink), the phone paused again");
	app_suspend();
	for (i = UPD_BLOCK; i < UPD_SLOT_SIZE; i += UPD_BLOCK)
		bad += !tf_call(UPD_ERASE, i, UPD_SLOT_SIZE - i < UPD_BLOCK ? UPD_SLOT_SIZE - i : UPD_BLOCK, 0, 0, 0, 20000);
	w = tx_sectors(0, UPD_SLOT_SIZE / UPD_SECTOR, 0);
	crc = tf_slot_crc();
	CHECK(bad == 0 && w > 0 && crc == upd_image_crc && !memcmp(sh->chip + SLOT_B, upd_pad, UPD_SLOT_SIZE),
	      "69 app install: the whole image written (%d WRITE frames), CRC %08lx", w, UL(crc));
	CHECK(pt_count(0x46) == p0 + 2 && pt_count(0x44) == plays0, "69 app install: one pause for the whole install, no play");
	status_peaks(&bb, &bts);
	CHECK(bts + 1000UL <= BT_HOST_HEAP_BYTES && gheap.fails == 0,
	      "69 app install: BTstack's heap peak %lu (A2DP, AVRCP, RFCOMM on channel 8, both update services) stays 1000 "
	      "bytes or more below its %u; no failed allocation", bts, BT_HOST_HEAP_BYTES);
	num("upd_app_bts_peak", bts);
	m = log_len;
	CHECK(tf_call(UPD_SWITCH, 0, 0, crc, 0, 0, 5000) && !strncmp(tf_reply, "@@ACK ", 6), "69 app install: SWITCH: ACK (%s)",
	      tf_reply);
	ack_ms = uptime_ms();
	for (i = 0; i < 1000 && !reset_calls; i++)
		tick_ms();
	CHECK(reset_calls == 1 && (uint32_t)(reset_us / 1000U) - ack_ms <= 400 &&
	      slot_table_find(sh->chip + FLASH_TABLE, "PROG") == SLOT_B,
	      "69 app install: the reset about 300 ms after the ACK, the table names slot B PROG");
	CHECK(!log_after("plays again", m), "69 app install: after the SWITCH no sink again before the restart");
	CHECK(last_is(PHONE_ADDR) && !strcmp(uhost_word(), "none") && bt_port_update_host(sb) == 0,
	      "69 app install: still the last phone, no update host stored");
	if (verbose)
		log_dump(0);
}

/* 70: refusals on the app's channel. arg: 0 channel 8 while a channel 7 session is open, 1 channel 7 while a
 * channel 8 session is open, 2 a bonded device whose key was dropped (encrypted, not bonded), 3 an unencrypted link */
static void t_app_refuse(void *arg)
{
	uint32_t which = *(uint32_t *)arg, m;
	uint8_t a[6], pn2[10] = { 0x83, 0x11, 0, 0xF0, 0, 0, (uint8_t)BT_UPD_FRAME, (uint8_t)(BT_UPD_FRAME >> 8), 0, 7 };

	upd_unit(0);
	radio_on(0);
	if (which <= 1) {
		CHECK(pc_up(1), "70 refuse %u: a bonded, encrypted peer", which);
		rf_reset();
		rf_dlci = which ? 16U : 14U;
		CHECK(rf_open(), "70 refuse %u: a session on channel %u", which, which ? 8U : 7U);
		m = log_len;
		rf.dm = 0;
		pn2[2] = which ? 14U : 16U;
		rf_tx(0, 0xEF, pn2, sizeof(pn2), 0, 0);
		rf_tx(pn2[2], 0x3F, 0, 0, 0, 0);
		run_ms(500);
		CHECK(rf.dm >= 1 && log_after("refused (one is open)", m) && !log_after("update link open from", m),
		      "70 refuse %u: a SABM for channel %u gets DM, no second session (DM %lu)", which, which ? 7U : 8U,
		      UL(rf.dm));
		CHECK(tf_call(UPD_PING, 0, 0, 0, 0, 0, 3000), "70 refuse %u: the first session still answers (%s)", which,
		      tf_reply);
	} else if (which == 2) {
		CHECK(pc_up(1), "70 refuse (dropped key): paired and encrypted");
		reverse_n(a, PC_ADDR, 6);
		gap_drop_link_key_for_bd_addr(a);
		rf_reset();
		rf_dlci = 16U;
		rf_open();
		CHECK(!rf.ready[0] && (rf.dm >= 1 || !rf.dlc_up) &&
		      log_has("update link from 02:00:00:06:6A:31 refused (not an encrypted link of a bonded device)"),
		      "70 refuse (dropped key): channel 8 declined (DM %lu), logged", UL(rf.dm));
	} else {
		cp_reset();
		memcpy(cp.addr, PC_ADDR, 6);
		cp.handle = 0x002D;
		cp.fail_status = 0x06;
		pa_reset();
		rf_reset();
		cp_connect();
		run_until(cond_cp_up, 500);
		cp_authenticate();
		run_ms(500);
		rf_dlci = 16U;
		rf_open();
		CHECK(!cp.enc && !rf.ready[0] && !rf.mux_up, "70 refuse (unencrypted): an unencrypted link gets no channel 8");
	}
	if (which >= 2)
		CHECK(!strcmp(bt_upd_state_name(), "off") && !log_has("update link open"), "70 refuse %u: upd=off, no session",
		      which);
	CHECK(gheap.bad_frees == 0 && heap_check(&gheap) == 0, "70 refuse %u: the heap is consistent", which);
	if (verbose)
		log_dump(0);
}

/* 71: a session on the app's channel that ends without a SWITCH, after its first ERASE paused the phone. arg: 0 the
 * phone suspended: its next start is accepted; 1 the phone ignored the pause and kept sending: our sink is back for its
 * packets (no PLAY sent); 2 an alarm rings (the beep) and ends during the session: the update's pause stays, until the
 * session ends; 3 the phone ignored the pause, then the link is lost: no sink for a link that is gone */
static void t_app_cancel(void *arg)
{
	static const struct alarm_rec beep_alarm = { 1, 7, 0, 0x7F, 0, 15, ALARM_USED, ALARM_SNOOZE_DEFAULT };
	uint32_t which = *(uint32_t *)arg, plays0, p0;
	unsigned long nosink;

	upd_unit(0);
	radio_on(0);
	CHECK(app_phone_streams() && app_open(), "71 cancel %u: the phone streams and opened channel 8", which);
	plays0 = pt_count(0x44);
	p0 = pt_count(0x46);
	CHECK(tf_call(UPD_ERASE, 0, UPD_SECTOR, 0, 0, 0, 5000) && pt_count(0x46) == p0 + 1 && !bt_host_streaming(),
	      "71 cancel %u: the first ERASE paused the phone", which);
	if (which != 1 && which != 3)
		app_suspend();
	if (which == 2) {
		cur_settings.alarm[0] = beep_alarm;
		timer_start(250000, 250000, alarm_timer, 0);
		alarm_cmd("RING 1");
		run_ms(600);
		CHECK(alarm_ringing() && beep_calls >= 1 && bt_host_state() == BT_ST_ON && bt_upd_state() != BT_UPD_OFF,
		      "71 cancel alarm: alarm 1 rings with the beep during the session, the radio on");
		alarm_stop("test");
		run_ms(300);
		CHECK(!alarm_ringing() && bt_upd_state() != BT_UPD_OFF, "71 cancel alarm: the ring is over, the session open");
		CHECK(pa_start(44100, 0), "71 cancel alarm: the phone starts again");
		run_ms(300);
		CHECK(log_has("bt: a2dp: start refused: an update writes") && !bt_host_streaming(),
		      "71 cancel alarm: the update's pause is still in place (start refused, no sink)");
		app_suspend();
	}
	nosink = a2dp_field("nosink");
	if (which == 3) {
		cp_disconnect(0x08);	/* supervision timeout */
		run_until(cond_cp_down, 500);
		run_ms(300);
		CHECK(!strcmp(bt_upd_state_name(), "off") && !bt_host_streaming() && !log_has("plays again") &&
		      !log_has("a2dp: stream 2 started"), "71 cancel link loss: the session closed, no sink for the lost link");
		CHECK(gheap.bad_frees == 0 && gheap.fails == 0 && heap_check(&gheap) == 0,
		      "71 cancel link loss: the heap is consistent, no failed allocation");
		if (verbose)
			log_dump(0);
		return;
	}
	if (which == 1) {
		run_ms(300);
		CHECK(a2dp_field("nosink") > nosink, "71 cancel ignored: the phone sends on, its packets dropped (%lu)",
		      a2dp_field("nosink") - nosink);
	}
	rf_tx(RF_DLCI, 0x53, 0, 0, 0, 0);	/* the app cancels: it closes the channel */
	run_ms(300);
	CHECK(!strcmp(bt_upd_state_name(), "off") && log_has("update link closed"), "71 cancel %u: the session closed", which);
	if (which == 1) {
		nosink = a2dp_field("nosink");
		run_ms(500);
		CHECK(bt_host_streaming() && log_has("bt: a2dp: the update is over: the phone's stream plays again") &&
		      a2dp_field("nosink") == nosink && a2dp_field("packets") > 20,
		      "71 cancel ignored: our sink is back, its packets play again (%lu)", a2dp_field("packets"));
	} else {
		CHECK(!log_has("plays again"), "71 cancel %u: no stream to take back", which);
		CHECK(pa_start(44100, 0), "71 cancel %u: the user presses play: the phone starts", which);
		run_ms(500);
		CHECK(bt_host_streaming() && a2dp_field("packets") > 20, "71 cancel %u: the stream is accepted and plays",
		      which);
	}
	CHECK(pt_count(0x44) == plays0, "71 cancel %u: no PLAY sent by the unit", which);
	CHECK(gheap.bad_frees == 0 && gheap.fails == 0 && heap_check(&gheap) == 0,
	      "71 cancel %u: the heap is consistent, no failed allocation", which);
	if (verbose)
		log_dump(0);
}

/* 72: plan 25 finding 7 (device 2, 2026-11-17: after the tablet's app update the restart paged the Pixel 8a, the
 * stored last phone). An app update from a bonded device that is not the last phone: a tablet, the PC's address
 * here (it never opens channel 7, so it is no update host). arg: 0 the phone pairs and opens A2DP (the last phone)
 * and goes; the tablet opens channel 8; slot B already holds the image: CRC, SWITCH; the tablet is the last phone
 * now. 1 after that restart: D7 pages the tablet, not the phone */
static void t_app_sender(void *arg)
{
	uint32_t which = *(uint32_t *)arg, crc, i, m;
	uint8_t sb[6];

	if (which == 1) {
		upd_unit(1);		/* slot B runs: the image the SWITCH named */
		cp_reset();
		memcpy(cp.addr, PC_ADDR, 6);
		memset(cp.key, 0xA7, 16);
		cp.handle = 0x002D;
		cp.answer = 1;
		cp.page_ms = 600;
		CHECK(radio_on(0) && log_has("bt: reconnect: paging 02:00:00:06:6a:31 for 30 s (radio start)") &&
		      !log_has("bt: reconnect: paging 02:00:00:05:d3:5e"),
		      "72 after the restart: D7 pages the tablet that sent the update, not the phone");
		run_until(cond_cp_enc, 4000);
		CHECK(cp.enc, "72 after the restart: the tablet answered with its key, encrypted");
		if (verbose)
			log_dump(0);
		return;
	}
	upd_unit(0);
	CHECK(radio_on(0), "72 sender: the radio starts");
	CHECK(phone_a2dp(1) && last_is(PHONE_ADDR), "72 sender: the phone paired and opened A2DP: the last phone");
	peer_down();
	CHECK(pc_up(1), "72 sender: the tablet paired, the link encrypted");
	CHECK(app_open(), "72 sender: the tablet opens channel 8: READY (%s)", rf.ready);
	run_ms(BT_AVRCP_OPEN_MS);
	CHECK(last_is(PHONE_ADDR) && !strcmp(uhost_word(), "none"),
	      "72 sender: before the SWITCH the phone is still the last phone, no update host (uhost=%s)", uhost_word());
	crc = tf_slot_crc();
	CHECK(crc == upd_image_crc, "72 sender: slot B holds the image already (CRC %08lx)", UL(crc));
	m = log_len;
	CHECK(tf_call(UPD_SWITCH, 0, 0, crc, 0, 0, 5000) && !strncmp(tf_reply, "@@ACK ", 6), "72 sender: SWITCH: ACK (%s)",
	      tf_reply);
	for (i = 0; i < 1000 && !reset_calls; i++)
		tick_ms();
	CHECK(reset_calls == 1 && slot_table_find(sh->chip + FLASH_TABLE, "PROG") == SLOT_B,
	      "72 sender: the reset, the table names slot B PROG");
	CHECK(last_is(PC_ADDR) && log_after("bt: app update from 02:00:00:06:6a:31: the last phone, paged after the restart", m),
	      "72 sender: the tablet is the last phone now, logged");
	CHECK(!strcmp(uhost_word(), "none") && bt_port_update_host(sb) == 0, "72 sender: still no update host");
	if (verbose)
		log_dump(0);
}

/* 73: plan 25 finding 10 (device 1, 2026-11-20): after an app update restart the phone's update link check reached
 * the unit before D7's page: D7 stopped ("connected first"), the check closed, the phone dropped the idle link (13)
 * and nobody opened A2DP. arg 0: that sequence: D7 pages the phone again, encrypted, then the unit opens A2DP.
 * arg 1: the same link without an update link (a phone that connects first and ends its own link, plan 23): no
 * page */
static void t_first_upd(void *arg)
{
	uint32_t with_upd = *(uint32_t *)arg == 0, c0, m;
	const char *nm = with_upd ? "update link" : "no update link";

	upd_unit(0);
	CHECK(radio_on(0), "73 %s: the radio starts", nm);
	CHECK(phone_a2dp(1) && last_is(PHONE_ADDR), "73 %s: the phone paired and opened A2DP: the last phone", nm);
	peer_down();
	bt_cmd("OFF");
	run_ms(500);
	cp_reset();
	pa_reset();
	rf_reset();
	ph.accept_av = 1;
	m = log_len;
	CHECK(radio_on(0) && log_after("bt: reconnect: paging 02:00:00:05:d3:5e for 30 s (radio start)", m),
	      "73 %s: BT OFF and ON: D7 pages the phone", nm);
	run_until(cond_cp_created, 2000);
	run_ms(300);
	m = log_len;
	cp_connect();
	run_until(cond_cp_up, 500);
	cp_authenticate();
	run_until(cond_cp_authed, 1500);
	CHECK(cp.up && cp.enc && log_after("bt: reconnect: the phone connected first, paging stopped", m),
	      "73 %s: the phone connected first during the page, encrypted, D7 stopped", nm);
	if (with_upd) {
		CHECK(app_open(), "73 %s: the phone opens channel 8: READY (%s)", nm, rf.ready);
		rf_tx(RF_DLCI, 0x53, 0, 0, 0, 0);	/* DISC: the check is over */
		run_ms(300);
		CHECK(!strcmp(bt_upd_state_name(), "off"), "73 %s: the check closed (upd=%s)", nm, bt_upd_state_name());
	}
	run_ms(4000);
	c0 = cp.creates;
	cp.answer = 1;
	cp.page_ms = 600;
	m = log_len;
	peer_down();			/* the phone drops the idle link: 13 */
	pa_reset();
	ph.accept_av = 1;
	if (with_upd) {
		CHECK(log_after("bt: reconnect: the link that came first went down without A2DP (13)", m) &&
		      log_after("bt: reconnect: paging 02:00:00:05:d3:5e for 30 s (again)", m),
		      "73 %s: the link went down without A2DP: D7 pages the phone again (recon=%s)", nm, recon_word());
		run_until(cond_cp_enc, 4000);
		CHECK(cp.enc && cp.creates == c0 + 1 && log_after("bt: reconnect: page 1 answered", m),
		      "73 %s: the page is answered, encrypted with the stored key (%u page)", nm, cp.creates - c0);
		run_ms(2500);
		CHECK(log_after("bt: reconnect: no A2DP from the phone in 2000 ms, the unit opens it (00)", m),
		      "73 %s: no A2DP from the phone in 2 s: the unit opens it", nm);
	} else {
		run_ms(35000);
		CHECK(cp.creates == c0 && !log_after("went down without A2DP", m) && !log_after("(again)", m),
		      "73 %s: the phone ended its own link: no page in 35 s (plan 23; %u pages)", nm, cp.creates - c0);
	}
	CHECK(gheap.bad_frees == 0 && heap_check(&gheap) == 0, "73 %s: the heap is consistent", nm);
	if (verbose)
		log_dump(0);
}

int main(int argc, char **argv)
{
	setvbuf(stdout, 0, _IOFBF, 1 << 16);
	int a;

	for (a = 1; a < argc; a++) {
		if (!strcmp(argv[a], "-v"))
			verbose = 1;
		else if (!strcmp(argv[a], "--image") && a + 1 < argc)
			upd_image_path = argv[++a];
	}
	sh = mmap(0, sizeof(*sh), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (sh == MAP_FAILED) {
		perror("host_bt: mmap");
		return 2;
	}
	t_crypto();
	flash_blank();
	run_boot("1 start up", t_startup, 0);
	flash_blank();
	run_boot("2 pairing", t_classic_pair, 0);
	run_boot("3 restart", t_classic_restart, 0);
	flash_blank();
	run_boot("4 ACL credits", t_acl_credits, 0);
	flash_blank();
	run_boot("5 bank migration", t_bank_migration, 0);
	flash_blank();
	run_boot("6 bt off and on", t_cycles, 0);
	flash_blank();
	run_boot("7 shutdown", t_shutdown, 0);
	flash_blank();
	run_boot("8 LE pairing", t_le_pair, 0);
	run_boot("8 LE reconnect", t_le_reconnect, 0);
	t_addresses();
	flash_blank();
	run_boot("10 start failures", t_start_failures, 0);
	flash_blank();
	run_boot("11 boot start", t_boot_start, 0);
	flash_blank();
	run_boot("11 pairing mode", t_pair_mode, 0);
	flash_blank();
	run_boot("11 second link", t_second_link, 0);
	flash_blank();
	run_boot("12 capacity", t_capacity, 0);
	flash_blank();
	run_boot("13 erase ahead, first start", t_erase_boot_a, 0);
	run_boot("13 erase ahead, stale bank", t_erase_boot_b, 0);
	run_boot("13 erase ahead, clean boot", t_erase_boot_c, 0);
	flash_blank();
	run_boot("14 clock wrap", t_wrap, 0);
	flash_blank();
	run_boot("14 idle links", t_idle, 0);
	{
		/* 0: a length whose step goes back to the first entry (offset 8),
		 * so BTstack's iterator cycles through the bank for ever */
		static uint32_t lens[] = { 0xFFFFFFF5U, 0xFFFFFFF6U, 0xFFFFFFF7U, 0xFFFFFFF8U, 0 };
		uint32_t i;
		char name[64];

		for (i = 0; i < NELEM(lens); i++) {
			flash_blank();
			run_boot("15 damage setup", t_dmg_setup, 0);
			if (!lens[i])
				lens[i] = 0U - sh->n_a;	/* align4(8 + len) = 8 - n_a */
			put_entry(KEYS_START + sh->n_a, 0x42544C00U, lens[i]);
			snprintf(name, sizeof(name), "15 damaged length 0x%08x", lens[i]);
			run_boot(name, t_dmg_boot, &lens[i]);
		}
		flash_blank();
		run_boot("15 damage setup", t_dmg_setup, 0);
		memcpy(sh->chip + KEYS_START + KEYS_SIZE / 2, "BTstack\003", 8);	/* epoch 3: older than bank 0's 0 */
		put_entry(KEYS_START + KEYS_SIZE / 2 + 8, 0x42544C00U, 0xFFFFFFF6U);
		run_boot("15 damage in the other bank", t_dmg_other, 0);
		{
			static uint32_t pg[] = { 0, 1 };

			run_boot("15 read failure, header page", t_dmg_read, &pg[0]);
			run_boot("15 read failure, page 1", t_dmg_read, &pg[1]);
		}
		flash_blank();
		run_boot("15 write failure", t_dmg_write, 0);
	}
	flash_blank();
	run_boot("16 BT OFF early", t_off_early, 0);
	flash_blank();
	run_boot("16 erase ahead and audio", t_ahead_audio, 0);
	flash_blank();
	run_boot("16 ACL refusals", t_acl_refused, 0);
	flash_blank();
	run_boot("16 pairing for BT CONNECT", t_classic_pair, 0);
	run_boot("16 BT CONNECT", t_connect, 0);
	flash_blank();
	run_boot("17 A2DP session", t_a2dp_session, 0);
	flash_blank();
	run_boot("18 A2DP validator", t_a2dp_validator, 0);
	{
		static uint32_t leads[] = { 0, 250000 };

		flash_blank();
		run_boot("19 A2DP exact", t_a2dp_exact, &leads[0]);
		flash_blank();
		run_boot("19 A2DP exact, amplifier lead in", t_a2dp_exact, &leads[1]);
	}
	flash_blank();
	run_boot("20 A2DP gap", t_a2dp_gap, 0);
	{
		static enum stop_path paths[] = { SP_SUSPEND, SP_CLOSE, SP_ABORT, SP_SIGNALLING, SP_LINK, SP_BT_OFF, SP_POWER_OFF };
		uint32_t i;

		for (i = 0; i < NELEM(paths); i++) {
			flash_blank();
			run_boot("21 A2DP stop", t_a2dp_stop, &paths[i]);
		}
	}
	flash_blank();
	run_boot("22 A2DP streams", t_a2dp_streams, 0);
	flash_blank();
	run_boot("23 A2DP tones", t_a2dp_tones, 0);
	flash_blank();
	run_boot("24 A2DP and LE", t_a2dp_le, 0);
	flash_blank();
	run_boot("25 A2DP review changes", t_a2dp_review, 0);
	flash_blank();
	run_boot("26 A2DP Pixel 8a packets", t_a2dp_pixel, 0);
	flash_blank();
	run_boot("27 AVRCP connect", t_avrcp_connect, 0);
	flash_blank();
	run_boot("28 AVRCP volume", t_avrcp_volume, 0);
	flash_blank();
	run_boot("29 AVRCP ours", t_avrcp_ours, 0);
	flash_blank();
	run_boot("30 AVRCP keys", t_avrcp_keys, 0);
	{
		static uint32_t who[] = { 0, 1 };
		static uint32_t glare[] = { 1, 2 };

		flash_blank();
		run_boot("31 AVRCP press timeout, phone opened", t_avrcp_press_timeout, &who[0]);
		flash_blank();
		run_boot("31 AVRCP press timeout, unit opened", t_avrcp_press_timeout, &who[1]);
		flash_blank();
		run_boot("32 AVRCP D1", t_avrcp_d1, 0);
		flash_blank();
		run_boot("32 AVRCP glare, unit's accepted", t_avrcp_glare, &glare[0]);
		flash_blank();
		run_boot("32 AVRCP glare, unit's refused once", t_avrcp_glare, &glare[1]);
	}
	flash_blank();
	run_boot("33 AVRCP play status", t_avrcp_play, 0);
	flash_blank();
	run_boot("34 AVRCP restart", t_avrcp_restart, 0);
	flash_blank();
	run_boot("35 AVRCP cycles", t_avrcp_cycles, 0);
	flash_blank();
	run_boot("36 pairing for D7", t_classic_pair, 0);
	run_boot("36 D7 the phone answers", t_recon_answer, 0);
	run_boot("37 D7 the phone is away", t_recon_away, 0);
	run_boot("38 D7 the phone connects first", t_recon_first, 0);
	run_boot("39 D7 BT OFF and ON", t_recon_restart, 0);
	{
		static uint32_t corner[] = { RC_OTHER, RC_SAME_CANCEL, RC_SAME_TIMEOUT, RC_REFUSED, RC_LATE, RC_DOWN, RC_FORGET };
		uint32_t i;

		for (i = 0; i < NELEM(corner); i++)
			run_boot("41 D7 corners", t_recon_corner, &corner[i]);
	}
	flash_blank();				/* 41 forget took the key: paired again */
	run_boot("49 pairing for D7", t_classic_pair, 0);
	{
		static uint32_t retry[] = { RR_LATE, RR_NEVER, RR_DOWN_KEY, RR_KEY };
		uint32_t i;

		for (i = 0; i < NELEM(retry); i++)
			run_boot("49 D7 retry", t_recon_retry, &retry[i]);
	}
	flash_blank();
	run_boot("68 pairing for auto connect", t_classic_pair, 0);
	{
		static uint32_t ac[] = { AC_START_OFF, AC_D7_OFF, AC_DROP_08, AC_DROP_22, AC_DROP_OTHER, AC_OTHER, AC_PAIR,
					 AC_SETTING_OFF, AC_SELF, AC_ANSWER };
		uint32_t i;

		for (i = 0; i < NELEM(ac); i++)
			run_boot("68 auto connect", t_autoconn, &ac[i]);
	}
	flash_blank();
	run_boot("40 D7 no stored key", t_recon_nokey, 0);
	run_boot("40 D7 the last phone", t_recon_last, 0);
	upd_load_image();
	printf("INFO update image %s: %u bytes, %s, CRC32 of the padded slot %08x\n", upd_image_path, upd_image_len,
	       upd_image_real ? "the real build" : "a made up stand in (no build found)", upd_image_crc);
	{
		static uint32_t cfg[] = { 0, 1 };
		uint32_t i;

		for (i = 0; i < NELEM(cfg); i++) {
			upd_flash_install(SB_OLD);
			run_boot("42 prep", t_upd_prep, &cfg[i]);
			run_boot("42 update link opens", t_upd_open, &cfg[i]);
		}
		upd_flash_install(SB_BLANK);
		run_boot("43 prep", t_upd_prep, &cfg[0]);
		run_boot("43 full transfer", t_upd_full, 0);
		upd_flash_install(SB_BLANK);
		run_boot("44 prep", t_upd_prep, &cfg[0]);
		run_boot("44 lost link, resume", t_upd_resume, 0);
		for (i = 0; i < 4; i++) {
			static uint32_t which[] = { 0, 1, 2, 3 };

			upd_flash_install(SB_BLANK);
			run_boot("45 prep", t_upd_prep, &cfg[0]);
			run_boot("45 refusals", t_upd_refuse, &which[i]);
		}
		upd_flash_install(SB_BLANK);
		run_boot("46 prep", t_upd_prep, &cfg[0]);
		run_boot("46 last phone", t_upd_lphn, 0);
		upd_flash_install(SB_BLANK);
		run_boot("47 prep", t_upd_prep, &cfg[0]);
		run_boot("47 tone", t_upd_tone, 0);
		upd_flash_install(SB_BLANK);
		run_boot("47 prep", t_upd_prep, &cfg[0]);
		run_boot("47 ring", t_upd_ring, 0);
		for (i = 0; i < 2; i++) {
			upd_flash_install(SB_NEW);
			run_boot("48 prep", t_upd_prep, &cfg[0]);
			run_boot("48 reboot rules", t_upd_review, &cfg[i]);
		}
	}
	{
		static uint32_t one[] = { 0, 1 }, steps[] = { 0, 1, 2, 3 };
		uint32_t i, n;

		upd_flash_install(SB_BLANK);
		run_boot("50 prep", t_upd_prep, &one[0]);
		run_boot("50 update host refused", t_uhost_refuse, 0);
		for (i = 0; i < 2; i++) {
			upd_flash_install(SB_BLANK);
			run_boot("51 prep", t_upd_prep, &one[0]);
			run_boot("51 the PC opened A2DP first", t_uhost_first, &one[i]);
		}
		upd_flash_install(SB_BLANK);
		run_boot("52 prep", t_upd_prep, &one[0]);
		run_boot("52 A2DP retries", t_uhost_retry, 0);
		upd_flash_install(SB_BLANK);
		run_boot("53 prep", t_upd_prep, &one[0]);
		run_boot("53 the phone", t_uhost_phone, 0);
		upd_flash_install(SB_BLANK);
		run_boot("54 prep", t_upd_prep, &one[0]);
		run_boot("54 forget", t_uhost_forget, 0);
		upd_flash_install(SB_BLANK);
		run_boot("74 prep", t_upd_prep, &one[0]);
		run_boot("74 forget peer", t_forget_peer, 0);
		upd_flash_install(SB_BLANK);
		run_boot("55 prep", t_upd_prep, &one[0]);
		run_boot("55 cut setup", t_uhost_cut, &steps[0]);
		run_boot("55 cut count", t_uhost_cut, &steps[1]);
		n = sh->n_a;
		for (i = 0; i < n; i++) {
			sh->n_c = i;
			run_boot("55 cut", t_uhost_cut, &steps[2]);
			run_boot("55 after the cut", t_uhost_cut, &steps[3]);
		}
	}
	flash_blank();
	run_boot("56 pairing for the alarm", t_classic_pair, 0);
	run_boot("56 alarm while streaming", t_alarm_stream, 0);
	flash_blank();
	run_boot("57 app link", t_le_app, 0);
	run_boot("58 app link again", t_le_app_again, 0);
	flash_blank();
	run_boot("59 app link and stream", t_le_app_stream, 0);
	flash_blank();
	run_boot("60 app link and a classic link", t_le_app_classic, 0);
	flash_blank();
	run_boot("61 bridge", t_le_bridge, 0);
	flash_blank();
	run_boot("62 bridge rules", t_le_bridge_rules, 0);
	flash_blank();
	run_boot("63 pairing mode gate", t_pair_gate, 0);
	run_boot("64 pairing mode gate, stored keys", t_pair_gate_keys, 0);
	upd_flash_install(SB_BLANK);
	run_boot("67 prep", t_upd_prep, &(uint32_t){ 0 });
	run_boot("67 sound effects", t_fx, 0);
	upd_flash_install(SB_BLANK);
	run_boot("67 prep", t_upd_prep, &(uint32_t){ 0 });
	run_boot("67 sound effects, update host", t_fx_uhost, 0);
	{
		static uint32_t app[] = { 0, 1, 2, 3 };
		uint32_t i;

		upd_flash_install(SB_BLANK);
		run_boot("69 prep", t_upd_prep, &app[0]);
		run_boot("69 app SDP record, dry run", t_app_upd, &app[0]);
		upd_flash_install(SB_BLANK);
		run_boot("69 prep", t_upd_prep, &app[0]);
		run_boot("69 app install", t_app_upd, &app[1]);
		run_boot("69 app after the restart", t_app_upd, &app[2]);
		for (i = 0; i < 4; i++) {
			upd_flash_install(SB_BLANK);
			run_boot("70 prep", t_upd_prep, &app[0]);
			run_boot("70 app refusals", t_app_refuse, &app[i]);
		}
		for (i = 0; i < 4; i++) {
			upd_flash_install(SB_BLANK);
			run_boot("71 prep", t_upd_prep, &app[0]);
			run_boot("71 app cancel", t_app_cancel, &app[i]);
		}
		upd_flash_install(SB_NEW);
		run_boot("72 prep", t_upd_prep, &app[0]);
		run_boot("72 app update from another device", t_app_sender, &app[0]);
		run_boot("72 app after the restart", t_app_sender, &app[1]);
		for (i = 0; i < 2; i++) {
			upd_flash_install(SB_BLANK);
			run_boot("73 prep", t_upd_prep, &app[0]);
			run_boot("73 first link", t_first_upd, &app[i]);
		}
	}
	flash_blank();
	run_boot("66 bridge limits", t_le_bridge_limits, 0);
	{
		static uint32_t steps[] = { 0, 1, 2, 3, 4, 6, 7, 5 }, versions[] = { 1, 1, 2, 2, 2, 3, 4, 5 };
		uint32_t i;

		flash_blank();
		for (i = 0; i < NELEM(steps); i++) {
			bt_gatt_db_version = versions[i];
			run_boot("65 Service Changed", t_le_sc, &steps[i]);
		}
		bt_gatt_db_version = 1;
	}
	printf("SUMMARY checks=%u failures=%u xfail=%u xpass=%u boots_failed=%d\n", sh->checks,
	       sh->failures, sh->xfails, sh->xpass, failed_boots);
	return sh->failures ? 1 : 0;
}
