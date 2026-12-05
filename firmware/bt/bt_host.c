/*
 * bt_host.c: the Bluetooth device of stage 2 (README "Bluetooth stage 2",
 * analysis/bt/07-stage2-plan.md sections 3.4, 3.5, 3.10 and 4): BTstack
 * on top of our own controller (bt_port.c, ctrl/ctrl_hci.c; BBLib2 until
 * plan 20 M8.4), started at boot when the setting says so.
 *
 * Start (bt_host_boot's timer at boot, or "@@TBX BT ON"), only while audio
 * is idle (with BBLib2 the HCI Reset pass blocked the main loop for about
 * 321 ms): the random generator's first seed waited for, the key region
 * opened, the addresses read or, the first time, generated and stored, the
 * random seed saved; the private BTstack heap; the stage 1 bring up (bt_hw_init) with
 * the port's hook on the process timer; then BTstack: memory, run loop,
 * hci_init on our transport, the TLV for link keys and LE bonds, l2cap,
 * sdp (no records), sm, att_server (timebox.gatt), the GAP settings below,
 * hci_power_control(HCI_POWER_ON). The start is done when BTstack reports
 * HCI_STATE_WORKING, or failed after BT_START_MS.
 *
 * Device (D5..D7, F14): name MyTimeBox (TimeBox-Dev until 2026-11-20), class of device 0x240414; SSP
 * Just Works (IO capability NoInputNoOutput, general bonding without
 * MITM, confirmations accepted), bondable, security level 2; the same for
 * LE (Security Manager Just Works with bonding, bonds in the TLV). Since
 * plan 13 step 13.1 (D5) a new pairing, classic or LE, only in pairing
 * mode (pair_gate); stored keys and bonds work at any time.
 * Always connectable; discoverable in pairing mode (BT_PAIR_S after a
 * long press of the clock key, or "BT PAIR") and while no classic key is
 * stored; LE connectable advertising (flags, name; the scan response
 * carries the app service's UUID, plan 13) whenever the radio is on and no
 * LE link is up (BTstack advertises again after a disconnect).
 *
 * The app link (plan 13, Bluetooth stage 6; README "Bluetooth stage 6"):
 * timebox.gatt's service with a command characteristic (writes need an
 * encrypted link) and a reply characteristic (notifications); PING and
 * LESTAT, and since step 13.1 the serial commands of an allow list through
 * cmd_handle (the bridge) and Service Changed after a database change;
 * every LE and Security Manager event logged (at most BT_LE_LOG_PER_S
 * lines a second); "@@TBX BT LE" gives the LESTAT line over the serial link.
 * At most one classic link: a second connection request is refused (and
 * every SCO request, there is no SCO).
 *
 * Addresses (D8, F17): generated per unit at the first start, stored in
 * the key region (tags BDAD, LEAD); "BT NEWADDR" (radio off) replaces them
 * and deletes the keys and bonds. Since plan 20 M8.0 from 8 bytes of our
 * controller's random generator (ctrl/ctrl_rng.c), mixed through bt_mix64
 * (until then from 64 ADC conversions and the RTC registers):
 * bt_host_boot starts the generator, the start waits for its first seed
 * (at most RNG_WAIT_MS, else "start failed: entropy"), then, once the key
 * region is open, draws 32 bytes with the stored seed (tag RSED) as
 * additional input and stores them as the new seed, and after the bring up
 * asks for a reseed (the microphone, else VBAT).
 *
 * Shutdown ("BT OFF", power off, the charge page, update mode, soft
 * reset: bt_stop): every link disconnected (BTstack sends reason 0x13),
 * up to BT_STOP_MS of a local loop of process passes and run loop passes
 * (delay_ms feeds the watchdog) until the Disconnection Complete events
 * are in, bt_hw_stop, BTstack's deinit functions, the private heap freed,
 * then erase ahead of the key region's inactive bank.
 *
 * A2DP sink (stage 4b, analysis/bt/09-stage4-plan.md 3.2, README
 * "Bluetooth stage 4b"): BTstack's a2dp_sink with one SBC endpoint (44.1
 * and 48 kHz, every mode, bitpool 2..53; a validator refuses any other
 * rate or a higher maximum bitpool) and its SDP record (audio sink,
 * speaker). The stream drives our pipeline (drivers/a2dp.c): stream
 * started -> a2dp_sink_setup, audio_play_source, one delay report; every
 * media packet straight from BTstack's callback into a2dp_sink_media (the
 * buffer is BTstack's, valid only during the call); suspended, stopped or
 * released -> a2dp_sink_end (the queue plays out); signalling released,
 * link down or the host going down -> audio_stop (the sink's memory is
 * freed at once). Speaker mode while the sink plays: animations and text
 * held (media_hold, back BT_A2DP_HOLD_MS after the stream), tones and
 * beeps refused (audiocmd.c), no heartbeat block but one summary line
 * every BT_A2DP_LINE_S (main.c).
 *
 * AVRCP (stage 5, analysis/bt/10-stage5-plan.md, README "Bluetooth stage
 * 5"): the stock firmware's target and controller records; the phone's
 * connection accepted, or ours BT_AVRCP_OPEN_MS after A2DP signalling
 * (once per A2DP connection); the phone's SetAbsoluteVolume into
 * app/volume.c (the first one at connect answered with ours, D9; echoes of
 * ours ignored); our volume changes told to the phone; the play status
 * registered; one queued pass through for the keys, dropped and reopened
 * once after a press without an answer; GetPlayStatus answered.
 *
 * Reconnect at power on (stage 5 D7, README "D7 reconnect"): after every
 * radio start with a classic key stored, the last phone is paged for
 * BT_RECON_MS (pages of 5.12 s with page scan alone between them); the
 * phone may connect to us meanwhile. A link our page made is
 * authenticated with the stored key (scans off until it is encrypted, as
 * the stock host does), and if the phone opens no A2DP signalling within
 * BT_RECON_A2DP_MS the unit opens it (BTstack configures the stream);
 * AVRCP follows by D1. No stream starts by itself. A link our page made
 * that fails before encryption for a reason other than the key (the phone's
 * Bluetooth still starting, plan 11 step 5.3) starts one more window of
 * pages, once per start.
 *
 * Auto connect (plan 23, README "Auto connect (plan 23)"): the setting
 * auto_connect (default on) gates D7. With it on, a classic link of the
 * last phone that was encrypted and went down because it timed out (reason
 * 08 connection timeout or 22 LMP response timeout: the phone went out of
 * range) starts the search: D7's pages with rp.search set, one every
 * BT_SEARCH_EVERY_MS for BT_SEARCH_MS, page scan on throughout. Other
 * reasons (13 the phone ended it, 15 its power off, 16 ours, ...) start
 * nothing. The search stops as D7 does (a classic link up, pairing mode,
 * the radio off, BT FORGET, the stored key refused) and when the setting
 * is turned off.
 *
 * The maintenance helper (MAINT builds, plan 14, README "Maintenance
 * helper"): the radio starts at boot whatever the setting bt; no A2DP and
 * no AVRCP (no endpoint, no SDP records: BTstack refuses their PSMs, and
 * bt_port.c rewrites them as for the update host), no D7 reconnect, no LE
 * advertising (so no app link); a new classic pairing is accepted in
 * pairing mode and, in the first BT_MAINT_PAIR_MS after the boot, while
 * no classic key is stored (pair_open).
 *
 * BTstack on our own controller (plan 20 M4.2 and M5.2; README "BTstack
 * on our controller", "Classic BTstack on our controller"): since M5.2 the
 * same host as with BBLib2, classic included, except the IRQ 9 mask test
 * (a BBLib2 probe: BT IRQMASK is an unknown word, @@ERR args BT). Since
 * plan 20 M8.4 (BBLib2 left the tree) every build has classic BTstack and
 * our controller: the LE only and BBLib2 variants of this file are gone.
 *
 * Arguments of %lu are cast to unsigned long: the same source builds for
 * the PC (BT_HOST).
 */
#include "platform.h"
#include "drivers.h"
#include "app.h"
#include "audio.h"
#include "a2dp.h"
#include "bt_host.h"
#include "vis.h"

#if BT
#include "btstack_config.h"
#include "btstack_event.h"
#include "btstack_tlv.h"
#include "bluetooth_psm.h"
#include "hci.h"
#include "gap.h"
#include "l2cap.h"
#include "ble/sm.h"
#include "ble/att_server.h"
#include "ble/le_device_db_tlv.h"
#include "classic/sdp_server.h"
#include "classic/btstack_link_key_db_tlv.h"
#include "classic/a2dp_sink.h"
#include "classic/avdtp.h"
#include "classic/sdp_client.h"
#include "classic/avrcp.h"
#include "classic/avrcp_controller.h"
#include "classic/avrcp_target.h"
#include "classic/rfcomm.h"
#include "btstack_memory.h"
#include "btstack_run_loop.h"
#include "btstack_crypto.h"
#include "timebox_gatt.h"
#include "ctrl.h"

#define UL(x) ((unsigned long)(x))
#define TICK_US      250000U		/* housekeeping: boot start, start timeout, pairing */
#define RNG_WAIT_MS  5000U		/* the random generator's first seed at most */
#define GOLDEN64     0x9E3779B97F4A7C15ULL

static uint32_t state;			/* enum bt_state of the host (BT_ST_RAW: never set) */
static uint32_t boot_start, boot_at_ms;
static uint32_t start_reply, start_until_ms;
static uint64_t start_t0, host_t0;
static uint32_t hw_ms;
static uint32_t pair_until_ms, pairing, disc, keys_c, keys_l;
static uint8_t bd[6], le[6];		/* least significant byte first */
static uint32_t have_addrs;
static btstack_packet_callback_registration_t hci_reg, sm_reg;
static bd_addr_t no_addr;
static uint32_t ahead_due;		/* an erase ahead held back while audio played */
static struct {				/* BT CONNECT */
	uint32_t active, replied, handle, have_handle, create_due;
	uint32_t create_ms;		/* Create_Connection not before this (scans off first) */
	uint32_t quiet;			/* page scan and LE advertising are off for this connect */
	uint32_t end_ms, echo_ms;	/* the keep alive window ends; the next echo */
	uint32_t noswitch;		/* M6.4: Create_Connection allows no role switch */
	uint32_t hold;			/* M6.4: an SDP channel to the peer once encrypted (a Linux
					 * peer drops a link without a channel after 2 s) */
	uint16_t hold_cid;
	uint32_t sink;			/* M6.4: the test sink takes a channel from this peer */
	uint32_t keep_quiet;		/* M6.4: scans and LE advertising stay off until the link ends */
	uint64_t t0;
	uint8_t addr[6];		/* least significant byte first */
} cn;
static struct {				/* BT ECHO (plan 20 M6.4) on BT CONNECT's link */
	uint32_t active, n, size, win;
	uint32_t sent, ok, lost, out, seen, first;	/* out: sent, not answered yet (oldest at first) */
	uint32_t rtt_min, rtt_max, over50, over100, log_ms;
	uint64_t t0, rtt_sum, sent_us[BT_ECHO_WIN];
} ef;
/* the echo data: zeros, so a continuation fragment never looks like an echo
 * response to the port's counter (bt_port_echoes) */
static const uint8_t echo_pad[BT_ECHO_MAX];
static struct {				/* BT CONNECT SINK (plan 20 M6.4) */
	uint32_t reg, open, sdus, bytes, missing, next, log_ms;
	uint16_t cid;
	uint64_t t0, t1;		/* the first and the last SDU */
} sk;
static uint32_t seen_downs;		/* bt_port_classic_downs at the last tick (rescan) */
static uint32_t maint_pair_over;	/* the helper's pairing window without a key is over */
static uint32_t rescan_due;		/* write the scan state again, once no classic link is up */

/* ---- A2DP sink (stage 4b) */
enum { AV_OFF, AV_CONNECTED, AV_OPEN, AV_STREAMING };
static const char *const av_names[] = { "off", "connected", "open", "streaming" };
static const char *const av_modes[] = { "?", "mono", "dual", "stereo", "joint" };	/* BTstack's 1..4 */
/* SBC capabilities: 44.1 and 48 kHz, every channel mode; every block length,
 * both subband counts, both allocations; bitpool 2..53 */
static const uint8_t sbc_caps[4] = { 0x3F, 0xFF, 2, BT_A2DP_BITPOOL_MAX };
static uint8_t sbc_conf[4];		/* BTstack keeps the configuration here */
static uint8_t sdp_a2dp[128];		/* the SDP record (89 bytes) */
static struct a2dp_sink sink;		/* the pipeline; its stats stay after a stream */
static avdtp_stream_endpoint_t *av_ep;	/* our endpoint (BTstack's heap; until the host stops) */
static struct {
	uint32_t state;			/* AV_* */
	uint16_t cid, handle;		/* signalling a2dp_cid, its ACL handle */
	uint8_t seid;			/* our endpoint */
	uint8_t upd_pause;		/* plan 25: an app update writes (bt_host_update_pause) */
	uint32_t rate, mode, bitpool;	/* the last configuration */
	uint32_t streams, refused, fails;	/* started, configurations refused, player refused */
	uint32_t nosink;		/* media packets while the sink was not open */
	uint32_t delay;			/* delay report sent (0.1 ms), 0: none */
	uint32_t delay_held;		/* the held level (us) the delay report last looked at */
	uint32_t hold, hold_ms;		/* media_hold on; released from the tick at hold_ms */
	uint32_t sig_ms;		/* signalling connected at (stage 5 D1) */
	uint32_t bad_logged;		/* the stream's first bad input frame was logged */
	bd_addr_t addr;			/* the phone (BTstack's order) */
} av;

/* ---- AVRCP (stage 5) */
static const char *const rc_ops[] = { "?", "play", "pause", "next", "prev" };
static const char *const rc_words[] = { "?", "PLAY", "PAUSE", "NEXT", "PREV" };	/* BT AVRCP <op> */
static uint8_t sdp_rc_target[128], sdp_rc_ctrl[128];	/* the SDP records (91, 98 bytes) */
static struct {
	uint32_t up;			/* the AVRCP connection is up */
	uint16_t cid, handle;
	uint32_t opening;		/* the unit's avrcp_connect runs */
	uint32_t tried, reopened;	/* per A2DP connection: our own connect (D1), our reopen */
	uint32_t reopen;		/* connect again from the tick once the connection is released
					 * (not from the release event: BTstack frees it after, F9 note) */
	uint32_t notify;		/* D9: a CHANGED with ours due, sent from the tick */
	uint32_t up_ms, guard;		/* connected at; the first volume from the phone not yet seen (D9) */
	uint32_t told, told_ms, have_told;	/* the volume (0..100) we told the phone last, when */
	uint32_t play;			/* the phone's play status (AVRCP_PLAYBACK_STATUS_*), 0xFF unknown */
	uint32_t q_op, busy, press_ms;	/* the queued pass through, the one sent (enum bt_rc_op) */
} rc;
static struct {				/* AVRCP counters since the boot */
	uint32_t conns;			/* connections up */
	uint32_t sets, guards, echoes;	/* SetAbsoluteVolume from the phone; of them not applied: D9, echoes */
	uint32_t keys, notes;		/* our changes told to the phone; CHANGED queued for them */
	uint32_t kicks, queries;	/* stranded CHANGED sent on; GetPlayStatus answered */
	uint32_t pt_sent, pt_ok, pt_fail, pt_timeout;	/* pass through to the phone */
} rcn;

/* ---- reconnect at power on (stage 5 D7) */
enum { RP_OFF, RP_PAGING, RP_DONE, RP_FAILED };
static const char *const rp_names[] = { "off", "paging", "done", "failed" };
static struct {
	uint32_t state;			/* RP_* */
	uint32_t pending;		/* our Create_Connection waits for its Connection Complete */
	uint32_t cancel_due, cancelled;	/* Create_Connection_Cancel to send, sent */
	uint32_t pages, t0_ms, until_ms, next_ms;
	uint32_t retried;		/* the one more window of pages was used (reset by recon_start) */
	uint32_t incoming;		/* an ACL Connection Request from in_addr came in */
	uint32_t handle, have_handle, enc, link_ms, sec_due;	/* the link our page made */
	uint32_t a2dp_ms;		/* the unit opens A2DP then, unless the phone has (0: no wait) */
	uint8_t addr[6], in_addr[6];	/* least significant byte first */
	uint16_t first_handle;		/* plan 25 finding 10: a classic link that came in first and */
	uint8_t first, first_upd;	/* stopped the pages; an update link was opened on it, */
	uint8_t first_av;		/* A2DP signalling came up on it */
	uint32_t search;		/* plan 23: the pages are the search after a drop, not D7 */
	uint32_t sent_ms;		/* the last page went out then (the search's period) */
	struct {			/* classic links up and their peers (plan 23: the port's table
					 * no longer has a link when its Disconnection Complete comes) */
		uint32_t used, handle, enc;
		uint8_t addr[6];
	} up[BT_PORT_LINKS];
} rp;

/* The unit's name (plan 14 D3): BT_NAME and the last two bytes of its own
 * classic address, "MyTimeBox-2110" on unit 1, so two units differ on the
 * phone; the classic name, the LE advertising and the GATT device name
 * (dynamic, le_read) all use it. Set by name_setup once the address is
 * known (gap_setup) */
static char bt_name[sizeof(BT_NAME) + 5];	/* zero filled: no .data in this firmware */

/* LE advertising data: flags 1A (LE general discoverable; LE and BR/EDR at
 * once, controller and host; BR/EDR supported), complete local name. With
 * the public address (no random address set) a phone sees one dual mode
 * device and pairs over BR/EDR (user decision A, 2026-11-13: with flags 06
 * and the static random address it listed two "TimeBox-Dev" entries and
 * paired over LE) */
static uint8_t adv_data[3 + 2 + sizeof(bt_name) - 1];
static uint32_t adv_len;

/* ---- addresses (pure) ------------------------------------------------------------------ */

uint64_t bt_mix64(uint64_t x)
{
	x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
	x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
	return x ^ (x >> 31);
}

uint32_t bt_bd_addr_ok(const uint8_t a[6])
{
	uint32_t lap = (uint32_t)a[0] | (uint32_t)a[1] << 8 | (uint32_t)a[2] << 16, i, or_ = 0;
	uint32_t and_ = 0xFF;

	for (i = 0; i < 6; i++) {
		or_ |= a[i];
		and_ &= a[i];
	}
	return !(lap >= 0x9E8B00U && lap <= 0x9E8B3FU) &&
	       !(a[5] == 0x11 && a[4] == 0x75 && a[3] == 0x58) && or_ && and_ != 0xFF;
}

uint32_t bt_le_addr_ok(const uint8_t a[6])
{
	uint32_t i, or_ = a[5] & 0x3FU, and_ = a[5] | 0xC0U;

	for (i = 0; i < 5; i++) {
		or_ |= a[i];
		and_ &= a[i];
	}
	return (a[5] & 0xC0U) == 0xC0U && or_ && and_ != 0xFF;
}

static void draw6(uint64_t *s, uint8_t a[6])
{
	uint64_t x;
	uint32_t i;

	*s += GOLDEN64;
	x = bt_mix64(*s);
	for (i = 0; i < 6; i++)
		a[i] = (uint8_t)(x >> (8 * i));
}

void bt_addr_draw(uint64_t *s, uint8_t b[6], uint8_t l[6])
{
	do
		draw6(s, b);
	while (!bt_bd_addr_ok(b));
	do {
		draw6(s, l);
		l[5] |= 0xC0;
	} while (!bt_le_addr_ok(l));
}

/* our own controller (plan 20 M8.0): 8 bytes of its random generator,
 * ready since host_start waited for it; 1 ok */
static uint32_t addr_generate(uint8_t b[6], uint8_t l[6])
{
	uint8_t r[8];
	uint64_t s = 0;
	uint32_t i;

	if (!ctrl_rng_generate(r, sizeof(r), 0, 0))
		return 0;
	for (i = 0; i < 8; i++)
		s |= (uint64_t)r[i] << (8U * i);
	bt_addr_draw(&s, b, l);
	return 1;
}

/* ---- helpers --------------------------------------------------------------------------- */

static const char *addr_text(char *b, const uint8_t *a, uint32_t valid)
{
	static const char hx[] = "0123456789abcdef";
	uint32_t i, k = 0;

	if (!valid)
		return "none";
	for (i = 0; i < 6; i++) {
		b[k++] = hx[a[5 - i] >> 4];
		b[k++] = hx[a[5 - i] & 15];
		b[k++] = i < 5 ? ':' : 0;
	}
	return b;
}

static uint32_t rd16le(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

static int hexval(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static void reverse6(uint8_t *d, const uint8_t *s)
{
	uint32_t i;

	for (i = 0; i < 6; i++)
		d[i] = s[5 - i];
}

static uint32_t ms_since(uint64_t t0)
{
	return (uint32_t)((uptime_us() - t0) / 1000U);
}

static uint32_t host_running(void)
{
	return state == BT_ST_STARTING || state == BT_ST_ON || state == BT_ST_STOPPING;
}

static void set_setting(uint32_t on, const char *why)
{
	struct settings s = *settings_get();

	if (MAINT)
		return;		/* plan 14: the helper's BT OFF / ON never changes the
				 * normal firmware's saved radio setting (a closed unit
				 * with the radio saved off could not be updated) */
	s.bt = (uint8_t)(on != 0);
	settings_update(&s, why);
}

static void count_keys(void)
{
	bt_port_key_counts(&keys_c, &keys_l);
}

static void pair_gate(void);

/* discoverable in pairing mode and while no classic key is stored */
static void visibility(void)
{
	uint32_t d = pairing || !keys_c;

	if (MAINT && host_running())
		pair_gate();		/* the helper's gate follows the stored keys */
	if (!host_running() || d == disc)
		return;
	disc = d;
	gap_discoverable_control((uint8_t)d);
	log_printf("bt: discoverable %s (%s)", d ? "on" : "off",
		   pairing ? "pairing mode" : keys_c ? "keys stored" : "no key stored");
}

/* ---- the app link over LE (plan 13, Bluetooth stage 6) -------------------------------------- */

/* The GATT service of timebox.gatt (README "Bluetooth stage 6"): a text line
 * written to the command characteristic (encrypted link only) is answered
 * by notifications of the reply characteristic, the reply split to the ATT
 * MTU minus 3. PING and LESTAT are answered at once; every other line is a
 * serial command without "@@TBX " (the bridge, step 13.1): BTstack's write
 * callback only keeps it, the main loop (host_loop) checks it against the
 * allow list and runs it through cmd_handle as the serial link does, with
 * every log_bare reply line copied into the reply buffer (log_set_capture).
 * One command at a time: a line while one waits or its reply is still
 * being sent gets "@@ERR busy". One LE link at a time (the controller
 * stops advertising while it is up).
 *
 * Service Changed (plan 3.1, R5): each bonded central's last seen
 * database version (BT_GATT_DB_VERSION) is kept in the key region (tag BTV,
 * bt_port.c); a new bond stores the current one; at a re-encryption with
 * an older one the indication for the whole range goes out (if the
 * central turned the indications on), and the version is stored once the
 * central confirms it. */
#define LE_CMD    ATT_CHARACTERISTIC_9464d101_3fef_428c_ba6d_bc2a21fc4aeb_01_VALUE_HANDLE
#define LE_REPLY  ATT_CHARACTERISTIC_9464d102_3fef_428c_ba6d_bc2a21fc4aeb_01_VALUE_HANDLE
#define LE_REPLY_CCC ATT_CHARACTERISTIC_9464d102_3fef_428c_ba6d_bc2a21fc4aeb_01_CLIENT_CONFIGURATION_HANDLE
#define LE_SC     ATT_CHARACTERISTIC_GATT_SERVICE_CHANGED_01_VALUE_HANDLE
#define LE_SC_CCC ATT_CHARACTERISTIC_GATT_SERVICE_CHANGED_01_CLIENT_CONFIGURATION_HANDLE
#define LE_PREFIX 6U			/* "@@TBX " in front of a bridged line */
#define LE_FULL   "@@ERR full\n"	/* ends a reply that did not fit (room kept for it) */
enum { SC_NONE, SC_NEW, SC_CHECK, SC_SEND, SC_WAIT };	/* lk.sc: Service Changed work */

/* scan response: the complete list of 128 bit service UUIDs, our service
 * (9464d100-3fef-428c-ba6d-bc2a21fc4aeb, least significant byte first), so
 * the app finds the unit by its service */
static const uint8_t scan_data[] = {
	17, 0x07, 0xeb, 0x4a, 0xfc, 0x21, 0x2a, 0xbc, 0x6d, 0xba, 0x8c, 0x42, 0xef, 0x3f, 0x00, 0xd1,
	0x64, 0x94,
};
static const char *const le_ptypes[] = { "public", "random", "publicid", "randomid" };

static struct {
	uint32_t up, enc, sub, sc_sub;	/* link up, encrypted, reply notifications and Service
					 * Changed indications on (the CCCDs) */
	uint16_t handle;
	uint8_t central, ptype;		/* the peer is central; its address type (BTstack's 0..3) */
	uint8_t peer[6];		/* least significant byte first */
	uint32_t interval, latency, timeout;	/* as reported: 1.25 ms, events, 10 ms */
	uint32_t dlen;			/* LE data length (octets we send), 0: not reported */
	uint32_t line_n, prep;		/* a long write (Prepare Write) being put together */
	char line[BT_LE_LINE + 1];
	uint32_t due;			/* cmd waits for the main loop (le_bridge) */
	char cmd[LE_PREFIX + BT_LE_LINE + 1];	/* "@@TBX " and the line */
	char out[BT_LE_OUT];		/* reply bytes; out_at of them notified */
	uint32_t out_n, out_at, asked;	/* asked: a can send now event is due */
	uint32_t sc, sc_index;		/* SC_*; the central's bond (le_device_db index) */
	uint32_t full;			/* the bridged command's reply ran out of room: no more lines */
} lk;
static struct {				/* since the boot */
	uint32_t pairs, reenc, cmds, notes, drops;	/* pairings ok, re-encryptions ok, command lines,
							 * notifications sent, reply lines dropped */
} lkn;
static uint32_t le_log_ms, le_log_n, le_log_lost, adv_shown;
static uint32_t le_holding;		/* a bridged command runs: its reply is sent once it is whole */

/* D5: pairings refused outside pairing mode, one log line per peer per BT_REFUSE_MS */
static struct {
	uint8_t a[6];			/* least significant byte first */
	uint32_t used, ms;
} refused[BT_REFUSE_PEERS];

static uint32_t classic_links(void);
static int word(const char **s, const char *w);

/* at most BT_LE_LOG_PER_S LE lines a second (a phone may write or change
 * the connection quickly); the rest counted, and said once later */
static uint32_t le_log_ok(void)
{
	uint32_t now = uptime_ms();

	if (now - le_log_ms >= 1000U) {
		if (le_log_lost)
			log_printf("bt: le: %lu log lines left out (more than %u a second)", UL(le_log_lost),
				   BT_LE_LOG_PER_S);
		le_log_ms = now;
		le_log_n = le_log_lost = 0;
	}
	if (le_log_n < BT_LE_LOG_PER_S) {
		le_log_n++;
		return 1;
	}
	le_log_lost++;
	return 0;
}

static void le_reset(void)
{
	memset(&lk, 0, sizeof(lk));
}

/* the next piece of the reply (or the Service Changed indication), once
 * BTstack can send it */
static void le_push(void)
{
	if (lk.up && !lk.asked && !le_holding && ((lk.sub && lk.out_at < lk.out_n) || lk.sc == SC_SEND)) {
		lk.asked = 1;
		att_server_request_can_send_now_event(lk.handle);
	}
}

static void le_send(void)
{
	static const uint8_t range[4] = { 0x01, 0x00, 0xFF, 0xFF };	/* handles 0001..ffff */
	uint32_t n = lk.out_n - lk.out_at, max = att_server_get_mtu(lk.handle) - 3U;

	if (max > BT_LE_NOTE_MAX)
		max = BT_LE_NOTE_MAX;	/* MTU 517 would allow 514: Android drops those */
	lk.asked = 0;
	if (lk.up && lk.sc == SC_SEND && !att_server_indicate(lk.handle, LE_SC, range, sizeof(range))) {
		lk.sc = SC_WAIT;
		le_push();		/* the reply, if any, at the next chance */
		return;
	}			/* refused (another indication in flight): le_sc asks again, the reply goes on */
	if (!lk.up || !lk.sub || !n)
		return;
	if (n > max)
		n = max;
	if (att_server_notify(lk.handle, LE_REPLY, (const uint8_t *)lk.out + lk.out_at, (uint16_t)n))
		return;			/* not now: the next can send now event (BTstack's or ours) */
	lkn.notes++;
	lk.out_at += n;
	if (lk.out_at == lk.out_n)
		lk.out_n = lk.out_at = 0;
	le_push();
}

/* one reply line of n bytes (ending with \n) was written at out + out_n */
static void le_queued(uint32_t n)
{
	if (!n || lk.out_n + n >= BT_LE_OUT || !lk.sub) {	/* no room (or cut short), or nobody listens */
		lkn.drops++;
		if (le_log_ok())
			log_printf("bt: le: reply dropped (%s)", lk.sub ? "reply buffer full" :
				   "reply notifications off");
		return;
	}
	lk.out_n += n;
	le_push();
}

/* the LE link state, one line (LESTAT over LE, "@@TBX BT LE" over the
 * serial link); its length, at most size - 1 (cut short when full) */
static uint32_t le_stat(char *b, uint32_t size)
{
	struct bt_port_stats ps;
	struct heap_stats h;
	char a[18], hd[8], dl[8];
	uint32_t on = lk.up && state == BT_ST_ON;

	bt_port_get_stats(&ps);
	mem_stats(&h);
	fmt_snprintf(hd, sizeof(hd), on ? "%04x" : "none", lk.handle);
	fmt_snprintf(dl, sizeof(dl), lk.dlen ? "%lu" : "none", UL(lk.dlen));
	return (uint32_t)fmt_snprintf(b, size, "@@BTLE link=%s handle=%s peer=%s ptype=%s enc=%lu "
				      "bonded=%lu keysize=%lu mtu=%lu interval=%lu latency=%lu timeout=%lu "
				      "dlen=%s sub=%lu adv=%s bts=%lu/%lu/%lu heap=%lu classic=%lu a2dp=%s "
				      "pairs=%lu reenc=%lu notes=%lu drops=%lu\n", on ? "up" : "none", hd,
				      addr_text(a, lk.peer, on), on ? le_ptypes[lk.ptype & 3] : "none",
				      UL(on && lk.enc), UL(on && gap_bonded(lk.handle)),
				      UL(on ? gap_encryption_key_size(lk.handle) : 0),
				      UL(on ? att_server_get_mtu(lk.handle) : 0), UL(on ? lk.interval : 0),
				      UL(on ? lk.latency : 0), UL(on ? lk.timeout : 0), dl, UL(on && lk.sub),
				      host_running() && ps.adv ? "on" : "off", UL(ps.heap_used),
				      UL(ps.heap_peak), UL(BT_HOST_HEAP_BYTES), UL(h.free),
				      UL(host_running() ? classic_links() : 0), av_names[av.state],
				      UL(lkn.pairs), UL(lkn.reenc), UL(lkn.notes), UL(lkn.drops));
}

/* a fixed reply line (with its newline) */
static void le_text(const char *t)
{
	le_queued((uint32_t)fmt_snprintf(lk.out + lk.out_n, BT_LE_OUT - lk.out_n, "%s", t));
}

/* log_bare while a bridged command runs: each reply line into the buffer;
 * the first line that does not fit (with room kept for LE_FULL) ends the
 * reply with LE_FULL, the rest of the command's lines are dropped (no line
 * is cut) */
static void le_capture(const char *t, uint32_t n)
{
	if (!lk.up || lk.full)
		return;			/* the link went down (BT OFF, a radio pause), or no room */
	if (lk.out_n + n + sizeof(LE_FULL) >= BT_LE_OUT) {	/* le_queued keeps one byte free */
		lk.full = 1;
		lkn.drops++;
		if (le_log_ok())
			log_printf("bt: le: reply longer than %u bytes: ended with @@ERR full", BT_LE_OUT);
		le_text(LE_FULL);
		return;
	}
	memcpy(lk.out + lk.out_n, t, n);
	le_queued(n);
}

/* one command line from the app (BTstack's write callback): PING and
 * LESTAT answered here, any other line kept for le_bridge */
static void le_command(const char *t, uint32_t n)
{
	char *w = lk.cmd + LE_PREFIX, *o = lk.out + lk.out_n;
	const char *s = w;
	uint32_t room = BT_LE_OUT - lk.out_n, i;

	while (n && (t[n - 1] == '\n' || t[n - 1] == '\r' || t[n - 1] == ' '))
		n--;
	lkn.cmds++;
	if (lk.due || lk.out_n) {	/* one command at a time, its reply sent first */
		if (le_log_ok())
			log_printf("bt: le: command of %lu bytes refused: the last one is not done", UL(n));
		le_text("@@ERR busy\n");
		return;
	}
	if (n > BT_LE_LINE) {
		if (le_log_ok())
			log_printf("bt: le: command of %lu bytes refused (at most %u)", UL(n), BT_LE_LINE);
		le_text("@@ERR long\n");
		return;
	}
	for (i = 0; i < n && (uint8_t)t[i] >= 0x20U && (uint8_t)t[i] != 0x7FU; i++)
		;
	if (i < n) {			/* a control byte (CR, LF, TAB, NUL, DEL, ...) inside the line */
		if (le_log_ok())
			log_printf("bt: le: command of %lu bytes refused: byte %02x at %lu", UL(n),
				   (uint8_t)t[i], UL(i));
		le_text("@@ERR bad bytes\n");
		return;
	}
	memcpy(lk.cmd, "@@TBX ", LE_PREFIX);
	memcpy(w, t, n);
	w[n] = 0;
	if (le_log_ok())
		log_printf("bt: le: command \"%s\"", w);
	if (word(&s, "PING") && !*s) {
		n = (uint32_t)fmt_snprintf(o, room, "@@PONG %lu\n", UL(uptime_ms()));
	} else if ((s = w, word(&s, "LESTAT")) && !*s) {
		n = le_stat(o, room);
	} else {
		lk.due = 1;
		return;
	}
	le_queued(n && o[n - 1] == '\n' ? n : 0);
}

/* the commands the app may send (plan 13 3.2); a bad argument of one of
 * them gets the same "@@ERR args" as over the serial link */
static uint32_t le_allowed(const struct cmd *c, const char *line)
{
	static const char *const names[] = { "TIME", "GETTIME", "STATUS", "INFO", "ALARM", "VOLUME",
					     "BRIGHT", "HOUR12", "COLOUR", "FONT", "MODE", "ANIM", "SETTINGS",
					     "MUSICDISP", "VIS", "FACE", "LOUDNESS", "AUTOCONN", "POWER" };
	const char *s;
	uint32_t i;

	switch (c->type) {
	case CMD_ALARM:			/* not ALARM RTC: the step 12.1 test of the RTC alarm registers */
		s = line + c->value;
		return !word(&s, "RTC");
	case CMD_TIME: case CMD_GETTIME: case CMD_STATUS: case CMD_INFO:
	case CMD_VOLUME: case CMD_BRIGHT: case CMD_HOUR12: case CMD_COLOUR: case CMD_FONT:
	case CMD_BRIGHTX: case CMD_MODE: case CMD_ANIM: case CMD_SETTINGS:
	case CMD_MUSICDISP: case CMD_VIS: case CMD_FACE: case CMD_LOUDNESS:	/* plan 21 */
	case CMD_SETTINGS_DUMP: case CMD_SETTINGS_LOAD:
	case CMD_AUTOCONN:		/* plan 23 */
	case CMD_POWER:
		return 1;
	case CMD_BADARGS:
		for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
			if ((s = c->name, word(&s, names[i])) && !*s)
				return 1;
		return 0;
	default:
		return 0;		/* UPDATE, BT ..., SLOT ..., SETTINGS RESET, tests, unknown words */
	}
}

/* main loop (host_loop, never inside BTstack): the kept line through the
 * serial link's parser and handlers, its replies captured */
static void le_bridge(void)
{
	char line[sizeof(lk.cmd)];	/* the command may take the link down (and lk with it) */
	struct cmd c;

	if (!lk.due)
		return;
	lk.due = 0;
	memcpy(line, lk.cmd, sizeof(line));
	cmd_parse(line, &c);
	if (!le_allowed(&c, line)) {
		if (le_log_ok())
			log_printf("bt: le: \"%s\" refused: not over BLE", line + LE_PREFIX);
		le_text("@@ERR not over BLE\n");
		return;
	}
	le_holding = 1;			/* BTstack may send at once: the reply in as few pieces as can be */
	lk.full = 0;
	log_set_capture(le_capture);
	cmd_handle(line);
	log_set_capture(0);
	le_holding = 0;
	le_push();
}

/* main loop: a bonded central's database version (Service Changed) */
static void le_sc(void)
{
	int i;
	uint32_t v;

	if (lk.sc == SC_SEND)
		le_push();		/* an indication refused by BTstack: again at the next send slot */
	if (lk.sc != SC_NEW && lk.sc != SC_CHECK)
		return;
	i = lk.up ? sm_le_device_index(lk.handle) : -1;
	if (i < 0) {
		lk.sc = SC_NONE;
		return;
	}
	v = bt_port_gatt_version((uint32_t)i);
	if (lk.sc == SC_NEW || v == BT_GATT_DB_VERSION || !lk.sc_sub) {
		/* a new bond read this database; or nothing to tell, or no way to */
		if (lk.sc == SC_CHECK && v != BT_GATT_DB_VERSION && le_log_ok())
			log_printf("bt: le: database version %u, the central saw %lu; Service Changed "
				   "indications off: not sent", BT_GATT_DB_VERSION, UL(v));
		bt_port_set_gatt_version((uint32_t)i, BT_GATT_DB_VERSION);
		lk.sc = SC_NONE;
		return;
	}
	if (le_log_ok())
		log_printf("bt: le: database version %u, the central saw %lu: Service Changed sent",
			   BT_GATT_DB_VERSION, UL(v));
	lk.sc = SC_SEND;
	lk.sc_index = (uint32_t)i;
	le_push();
}

/* ATT reads: the two CCCDs (the other values are constant or not readable) */
static uint16_t le_read(hci_con_handle_t h, uint16_t ah, uint16_t off, uint8_t *b, uint16_t n)
{
	(void)h;
	if (ah == LE_REPLY_CCC)
		return att_read_callback_handle_little_endian_16((uint16_t)lk.sub, off, b, n);
	if (ah == LE_SC_CCC)
		return att_read_callback_handle_little_endian_16((uint16_t)(lk.sc_sub << 1), off, b, n);
	if (ah == ATT_CHARACTERISTIC_GAP_DEVICE_NAME_01_VALUE_HANDLE)	/* plan 14 D3 */
		return att_read_callback_handle_blob((const uint8_t *)bt_name, (uint16_t)strlen(bt_name),
						     off, b, n);
	return 0;
}

/* ATT writes (BTstack has checked the encryption the database asks for):
 * the command line (in one write, or a long write put together), the CCCDs
 * (also when BTstack restores a bonded central's stored values) */
static int le_write(hci_con_handle_t h, uint16_t ah, uint16_t mode, uint16_t off, uint8_t *b,
		    uint16_t n)
{
	uint32_t v;

	if (mode == ATT_TRANSACTION_MODE_VALIDATE)
		return 0;
	if (mode == ATT_TRANSACTION_MODE_CANCEL || mode == ATT_TRANSACTION_MODE_EXECUTE) {
		if (mode == ATT_TRANSACTION_MODE_EXECUTE && lk.prep)
			le_command(lk.line, lk.line_n);
		lk.prep = lk.line_n = 0;
		return 0;
	}
	if (!lk.up || h != lk.handle)
		return 0;
	if (ah == LE_REPLY_CCC || ah == LE_SC_CCC) {
		if (off || n != 2)
			return ATT_ERROR_INVALID_ATTRIBUTE_VALUE_LENGTH;
		v = rd16le(b);
		if (ah == LE_REPLY_CCC)
			lk.sub = (v & 1U) != 0;
		else
			lk.sc_sub = (v & 2U) != 0;
		if (le_log_ok())
			log_printf("bt: le: %s %s (CCCD %04lx)", ah == LE_REPLY_CCC ? "reply notifications" :
				   "Service Changed indications", (ah == LE_REPLY_CCC ? lk.sub : lk.sc_sub) ?
				   "on" : "off", UL(v));
		le_push();
		return 0;
	}
	if (ah != LE_CMD)
		return 0;
	if (mode == ATT_TRANSACTION_MODE_ACTIVE) {	/* a Prepare Write part */
		if ((uint32_t)off + n > BT_LE_LINE)
			return ATT_ERROR_INVALID_ATTRIBUTE_VALUE_LENGTH;
		memcpy(lk.line + off, b, n);
		if ((uint32_t)off + n > lk.line_n)
			lk.line_n = (uint32_t)off + n;
		lk.prep = 1;
		return 0;
	}
	le_command((const char *)b, n);
	return 0;
}

static void le_att_event(uint8_t type, uint16_t channel, uint8_t *p, uint16_t n)
{
	(void)channel;
	if (type != HCI_EVENT_PACKET || n < 2)
		return;
	switch (hci_event_packet_get_type(p)) {
	case ATT_EVENT_MTU_EXCHANGE_COMPLETE:
		if (le_log_ok())
			log_printf("bt: le: ATT MTU %u (replies in pieces of %u bytes)",
				   att_event_mtu_exchange_complete_get_MTU(p),
				   att_event_mtu_exchange_complete_get_MTU(p) - 3U > BT_LE_NOTE_MAX ? BT_LE_NOTE_MAX :
				   att_event_mtu_exchange_complete_get_MTU(p) - 3U);
		break;
	case ATT_EVENT_CAN_SEND_NOW:
		le_send();
		break;
	case ATT_EVENT_HANDLE_VALUE_INDICATION_COMPLETE:	/* the central confirmed (or not) */
		if (lk.sc != SC_WAIT)
			break;
		lk.sc = SC_NONE;
		if (!att_event_handle_value_indication_complete_get_status(p))
			bt_port_set_gatt_version(lk.sc_index, BT_GATT_DB_VERSION);
		if (le_log_ok())
			log_printf("bt: le: Service Changed %s (status %02x)",
				   att_event_handle_value_indication_complete_get_status(p) ?
				   "not confirmed, sent again at the next link" : "confirmed, version stored",
				   att_event_handle_value_indication_complete_get_status(p));
		le_push();
		break;
	default:
		break;
	}
}

/* advertising on or off as the controller took it (bt_port.c follows the
 * enables), with the reason; an enable the controller refused (plan 13 R3:
 * BBLib2 with a classic link up?) */
static void le_adv_line(uint32_t status)
{
	struct bt_port_stats ps;

	bt_port_get_stats(&ps);
	if (status) {
		if (ps.adv_req && le_log_ok())
			log_printf("bt: le: advertising on refused (%02lx); classic links %lu, a2dp %s",
				   UL(status), UL(classic_links()), av_names[av.state]);
		return;
	}
	if (ps.adv == adv_shown)
		return;
	adv_shown = ps.adv;
	if (le_log_ok())
		log_printf("bt: le: advertising %s (%s); classic links %lu, a2dp %s", ps.adv ? "on" : "off",
			   lk.up ? "LE link up" : cn.quiet ? "quiet while the unit pages" :
			   ps.adv ? "no LE link" : "host", UL(classic_links()), av_names[av.state]);
}

/* the HCI events of the LE link */
static void le_hci(const uint8_t *p, uint32_t n)
{
	char a[18];
	bd_addr_t pa;

	switch (p[0]) {
	case HCI_EVENT_META_GAP:
		if (n < 3 || hci_event_gap_meta_get_subevent_code(p) != GAP_SUBEVENT_LE_CONNECTION_COMPLETE ||
		    gap_subevent_le_connection_complete_get_status(p))
			break;
		le_reset();
		lk.up = 1;
		lk.handle = gap_subevent_le_connection_complete_get_connection_handle(p);
		lk.central = gap_subevent_le_connection_complete_get_role(p) == HCI_ROLE_SLAVE;
		lk.ptype = gap_subevent_le_connection_complete_get_peer_address_type(p);
		gap_subevent_le_connection_complete_get_peer_address(p, pa);
		reverse6(lk.peer, pa);
		lk.interval = gap_subevent_le_connection_complete_get_conn_interval(p);
		lk.latency = gap_subevent_le_connection_complete_get_conn_latency(p);
		lk.timeout = gap_subevent_le_connection_complete_get_supervision_timeout(p);
		if (le_log_ok())
			log_printf("bt: le: connected, handle %04x, %s address %s, we are %s; interval %lu "
				   "(x1.25 ms), latency %lu, timeout %lu (x10 ms); classic links %lu, a2dp %s",
				   lk.handle, le_ptypes[lk.ptype & 3], addr_text(a, lk.peer, 1),
				   lk.central ? "peripheral" : "central", UL(lk.interval), UL(lk.latency),
				   UL(lk.timeout), UL(classic_links()), av_names[av.state]);
		le_adv_line(0);
		break;
	case HCI_EVENT_LE_META:		/* subevent, ... */
		if (!lk.up || n < 3)
			break;
		/* Connection Update Complete (12 bytes): status, handle, interval, latency, timeout.
		 * Each subevent checks its own length: a shared minimum of 13 (the Data Length
		 * Change) dropped this 12 byte event until 2026-11-16 */
		if (p[2] == HCI_SUBEVENT_LE_CONNECTION_UPDATE_COMPLETE && n >= 12 &&
		    (rd16le(p + 4) & 0xFFFU) == lk.handle) {
			if (!p[3]) {
				lk.interval = rd16le(p + 6);
				lk.latency = rd16le(p + 8);
				lk.timeout = rd16le(p + 10);
			}
			if (le_log_ok())
				log_printf("bt: le: connection update: status %02x, interval %lu, latency %lu, "
					   "timeout %lu", p[3], UL(lk.interval), UL(lk.latency), UL(lk.timeout));
		/* Data Length Change (13 bytes): handle, octets and time out, octets and time in */
		} else if (p[2] == HCI_SUBEVENT_LE_DATA_LENGTH_CHANGE && n >= 13 &&
			   (rd16le(p + 3) & 0xFFFU) == lk.handle) {
			lk.dlen = rd16le(p + 5);
			if (le_log_ok())
				log_printf("bt: le: data length %lu octets out, %lu in", UL(lk.dlen),
					   UL(rd16le(p + 9)));
		}
		break;
	case HCI_EVENT_ENCRYPTION_CHANGE:	/* status, handle, on */
		if (n < 6 || !lk.up || (rd16le(p + 3) & 0xFFFU) != lk.handle)
			break;
		if (!p[2])
			lk.enc = p[5] != 0;
		if (le_log_ok())
			log_printf("bt: le: encryption %s (status %02x), key size %u, bonded %u",
				   lk.enc ? "on" : "off", p[2], gap_encryption_key_size(lk.handle),
				   gap_bonded(lk.handle));
		break;
	case HCI_EVENT_DISCONNECTION_COMPLETE:	/* status, handle, reason */
		if (n < 6 || p[2] || !lk.up || (rd16le(p + 3) & 0xFFFU) != lk.handle)
			break;
		if (le_log_ok())
			log_printf("bt: le: disconnected, reason %02x; %lu notifications, %lu replies "
				   "dropped so far", p[5], UL(lkn.notes), UL(lkn.drops));
		le_reset();
		break;
	case HCI_EVENT_COMMAND_COMPLETE:	/* ncmd, opcode, status */
		if (n >= 6 && rd16le(p + 3) == 0x200AU)
			le_adv_line(p[5]);
		break;
	default:
		break;
	}
}

/* ---- the pairing mode gate (plan 13 D5) --------------------------------------------------- */

/* New bonds only in pairing mode, LE and classic: outside it a classic
 * IO Capability Request ends the link at once (refuse_link: BBLib2 does
 * not know IO_Capability_Request_Negative_Reply, which BTstack would send
 * for IO capability "unknown", and answers it with status 01, so the
 * peer's pairing would wait for its own timeout, about 31 s, unit 1
 * 2026-11-14); a User Confirmation Request after pairing mode ended gets
 * BTstack's own negative reply (hci.c, it never reaches on_hci), auto
 * accept is off,
 * and the Security Manager accepts no STK
 * method (a Pairing Request gets Pairing Failed, authentication
 * requirements). A stored key or LE bond still works: Link Key Request and
 * LE re-encryption do not pair. */
static uint32_t pair_open(void)
{
	/* the helper: also while no classic key is stored, in the first
	 * BT_MAINT_PAIR_MS after the boot (review 2026-11-14) */
	return pairing || (MAINT && !keys_c && !maint_pair_over && uptime_ms() < BT_MAINT_PAIR_MS);
}

static void pair_gate(void)
{
	uint32_t o = pair_open();

	gap_ssp_set_io_capability(o ? SSP_IO_CAPABILITY_NO_INPUT_NO_OUTPUT : SSP_IO_CAPABILITY_UNKNOWN);
	gap_ssp_set_auto_accept((int)o);
	sm_set_accepted_stk_generation_methods(o ? SM_STK_GENERATION_METHOD_JUST_WORKS : 0);
}

/* a pairing refused outside pairing mode: one line per peer (a least
 * significant byte first) per BT_REFUSE_MS */
static void refuse_line(const uint8_t a[6], const char *how)
{
	uint32_t i, k = 0, now = uptime_ms();
	char t[18];

	for (i = 0; i < BT_REFUSE_PEERS; i++) {
		if (refused[i].used && !memcmp(refused[i].a, a, 6))
			break;
		if (refused[k].used && (!refused[i].used || now - refused[i].ms > now - refused[k].ms))
			k = i;		/* a free entry, else the oldest */
	}
	if (i < BT_REFUSE_PEERS) {
		if (now - refused[i].ms < BT_REFUSE_MS)
			return;
		k = i;
	}
	refused[k].used = 1;
	refused[k].ms = now;
	memcpy(refused[k].a, a, 6);
	log_printf("bt: %s pairing from %s refused: not in pairing mode (clock key 6 s, or BT PAIR)",
		   how, addr_text(t, a, 1));
}

/* a classic pairing outside pairing mode: drop its link (D5). Called from
 * on_hci, before BTstack's own hci_run, so the Disconnect goes out first
 * and BTstack sends no IO_Capability_Request_Negative_Reply for a link
 * about to go (hci.c skips a link in SENT_DISCONNECT). gap_disconnect
 * gives reason 0x13: HCI_Disconnect allows no "pairing not allowed" */
static void refuse_link(const uint8_t a[6])
{
	const struct bt_link *l;
	uint32_t i;

	for (i = 0; i < BT_PORT_LINKS; i++)
		if ((l = bt_port_link(i)) != 0 && !l->le && !memcmp(l->peer, a, 6))
			gap_disconnect(l->handle);
}

/* ---- BTstack events --------------------------------------------------------------------- */

static void working(void);

static void connect_event(const uint8_t *p, uint32_t n);
static void connect_reply(uint32_t status, uint32_t enc);
static void stream_stop(const char *why);
static void rc_down(const char *why);
static void rc_line(const char *pre);
static void recon_event(const uint8_t *p, uint32_t n);
static uint8_t recon_start(const char *why);

/* a bonded classic phone opened A2DP signalling: the last phone (D7, see
 * bt_port.c). Not at encryption (plan 11 F14): the PC, bonded for the
 * update link, would become the phone D7 pages after the update's reboot.
 * Never the update host (bt_port_set_last_peer, R8): its A2DP is refused */
static void last_phone(uint32_t handle)
{
	const struct bt_link *l;
	uint32_t i;

	for (i = 0; i < BT_PORT_LINKS; i++)
		if ((l = bt_port_link(i)) != 0 && !l->le && l->handle == handle)
			bt_port_set_last_peer(l->peer);
}

#if !MAINT
/* Sound effects of a phone's classic link (plan 16 D7, app/effects.c): the
 * rising two notes when the link is encrypted (the first time per link: a
 * key refresh sends the event again), the falling two when it goes down
 * while the radio runs. Silent: the update host (bt_port_is_update_host,
 * plan 11 R8; its very first link, before the unit knows it, is heard on the way
 * in only), the app's LE link, and every link that ends because the
 * radio goes off (BT OFF, an alarm's radio pause, update mode, power off:
 * state is BT_ST_STOPPING by then, and fx_up is cleared). The gate (key
 * click setting, alarm, stream, busy player) is effect_play's. */
static uint16_t fx_handle;
static uint8_t fx_up, fx_peer[6];

static void fx_link(const uint8_t *p, uint32_t n)
{
	const struct bt_link *l;
	uint32_t i, h;

	if (n < 6 || p[2])
		return;
	h = rd16le(p + 3) & 0xFFFU;
	if (p[0] == HCI_EVENT_ENCRYPTION_CHANGE && p[5] && !fx_up && state == BT_ST_ON) {
		for (i = 0; i < BT_PORT_LINKS; i++) {
			l = bt_port_link(i);
			if (l && !l->le && l->handle == h && !bt_port_is_update_host(l->peer)) {
				fx_up = 1;
				fx_handle = (uint16_t)h;
				memcpy(fx_peer, l->peer, 6);
				effect_play(AUDIO_FX_CONNECT);
			}
		}
	} else if (p[0] == HCI_EVENT_DISCONNECTION_COMPLETE && fx_up && h == fx_handle) {
		fx_up = 0;
		/* a device that became the update host while connected (its first link,
		 * before the unit knew it) is silent when it goes */
		if (state == BT_ST_ON && !bt_port_is_update_host(fx_peer))
			effect_play(AUDIO_FX_DISCONNECT);
	}
}
#endif

static void on_hci(uint8_t type, uint16_t channel, uint8_t *p, uint16_t n)
{
	char a[18];
	uint8_t r[6];

	(void)channel;
	if (type != HCI_EVENT_PACKET || n < 2)
		return;
	connect_event(p, n);
	recon_event(p, n);
	le_hci(p, n);
	switch (hci_event_packet_get_type(p)) {
	case HCI_EVENT_DISCONNECTION_COMPLETE:	/* status, handle, reason */
		if (n >= 6 && !p[2] && av.state != AV_OFF && (rd16le(p + 3) & 0xFFFU) == av.handle) {
			av.state = AV_OFF;
			stream_stop("link down");
		}
		if (n >= 6 && !p[2] && rc.up && (rd16le(p + 3) & 0xFFFU) == rc.handle)
			rc_down("link down");
		break;
	case BTSTACK_EVENT_STATE:
		if (btstack_event_state_get_state(p) == HCI_STATE_WORKING && state == BT_ST_STARTING)
			working();
		break;
	case HCI_EVENT_LINK_KEY_NOTIFICATION:	/* addr, key, type: BTstack stored it */
		if (n >= 25) {
			count_keys();
			log_printf("bt: link key (type %u) stored for %s; keys %lu/%lu", p[24],
				   addr_text(a, p + 2, 1), UL(keys_c), UL(keys_l));
			visibility();
		}
		break;
	case HCI_EVENT_SIMPLE_PAIRING_COMPLETE:	/* status, addr */
		if (n >= 9 && (pair_open() || !p[2]))
			log_printf("bt: pairing with %s: status %02x", addr_text(a, p + 3, 1), p[2]);
		else if (n >= 9)	/* D5: refused at the IO capabilities (logged there, once per
					 * 10 s), or at the confirmation, which BTstack declines itself
					 * once pairing mode is over (IO capability unknown) */
			refuse_line(p + 3, "classic");
		break;
	case HCI_EVENT_IO_CAPABILITY_REQUEST:	/* addr: outside pairing mode the link goes (D5) */
		if (n >= 8 && !pair_open()) {
			refuse_line(p + 2, "classic");
			refuse_link(p + 2);
		}
		break;
	case HCI_EVENT_USER_CONFIRMATION_REQUEST:	/* addr, value; only in pairing mode (D5) */
		if (n >= 8) {
			memcpy(r, p + 2, 6);
			log_printf("bt: Just Works confirmation from %s, accepted", addr_text(a, r, 1));
		}
		break;
	default:
		break;
	}
#if !MAINT
	fx_link(p, n);		/* after stream_stop above: the stream is over when the gate looks */
#endif
}

static void on_sm(uint8_t type, uint16_t channel, uint8_t *p, uint16_t n)
{
	bd_addr_t pa;
	uint8_t r[6];
	char a[18];
	uint32_t st;

	(void)channel;
	if (type != HCI_EVENT_PACKET || n < 2)
		return;
	switch (hci_event_packet_get_type(p)) {
	case SM_EVENT_PAIRING_STARTED:	/* outside pairing mode BTstack refuses it next (D5) */
		sm_event_pairing_started_get_address(p, pa);
		reverse6(r, pa);
		if (!pairing) {
			refuse_line(r, "LE");
			break;
		}
		log_printf("bt: LE pairing started by %s (%s address); classic links %lu, a2dp %s",
			   addr_text(a, r, 1), le_ptypes[sm_event_pairing_started_get_addr_type(p) & 3],
			   UL(classic_links()), av_names[av.state]);
		break;
	case SM_EVENT_JUST_WORKS_REQUEST:
		if (pairing) {
			sm_just_works_confirm(sm_event_just_works_request_get_handle(p));
			log_printf("bt: LE Just Works request, accepted");
		} else {		/* pairing mode ended since the Pairing Request */
			sm_bonding_decline(sm_event_just_works_request_get_handle(p));
			log_printf("bt: LE Just Works request, declined: not in pairing mode");
		}
		break;
	case SM_EVENT_PAIRING_COMPLETE:
		count_keys();
		st = sm_event_pairing_complete_get_status(p);
		if (!st) {
			lkn.pairs++;
			if (lk.up && sm_event_pairing_complete_get_handle(p) == lk.handle)
				lk.sc = SC_NEW;		/* the new bond's database version (le_sc) */
		}
		if (st && !pairing)
			break;		/* the refusal was logged (D5) */
		log_printf("bt: LE pairing: status %02lx reason %02x; keys %lu/%lu, bonded %u", UL(st),
			   sm_event_pairing_complete_get_reason(p), UL(keys_c), UL(keys_l),
			   gap_bonded(sm_event_pairing_complete_get_handle(p)));
		break;
	case SM_EVENT_REENCRYPTION_STARTED:
		log_printf("bt: LE re-encryption with the stored key started");
		break;
	case SM_EVENT_REENCRYPTION_COMPLETE:
		st = sm_event_reencryption_complete_get_status(p);
		if (!st)
			lkn.reenc++;
		if (!st && lk.up && sm_event_reencryption_complete_get_handle(p) == lk.handle &&
		    lk.sc == SC_NONE)
			lk.sc = SC_CHECK;	/* Service Changed due? (le_sc; not again while one is under way) */
		log_printf("bt: LE re-encryption with the stored key: status %02lx%s", UL(st),
			   st == ERROR_CODE_PIN_OR_KEY_MISSING ? " (the central has no key: it may pair again)" :
			   "");
		break;
	default:
		break;
	}
}

/* ---- A2DP sink ------------------------------------------------------------------------------ */

static void stream_closed(struct a2dp_sink *s)
{
	const struct a2dp_stats *a = &s->st;

#if !MAINT
	vis_stream(0);		/* plan 21: the visualiser stops, the clock face again */
#endif
	log_printf("bt: a2dp: stream over (%s): packets %lu lost %lu bad %lu frag %lu badin %lu, "
		   "underruns %lu overruns %lu, queue min %lu max %lu us, ppm %ld..%ld, inserts %lu "
		   "drops %lu, decode avg %lu us", a->end ? a->end : "?", UL(a->packets), UL(a->lost),
		   UL(a->bad_packets), UL(a->fragmented), UL(a->bad_frames_in), UL(a->underruns),
		   UL(a->overruns), UL(a->starts ? a->level_min_us : 0), UL(a->level_max_us),
		   (long)(a->starts ? a->ppm_min : 0), (long)(a->starts ? a->ppm_max : 0),
		   UL(a->inserts), UL(a->drops), UL(a->warm.n ? (uint32_t)(a->warm.sum / a->warm.n) : 0));
	/* animations back later: not between two tracks, and the index build
	 * (about 240 ms of flash reads) never while a stream plays */
	av.hold_ms = uptime_ms() + BT_A2DP_HOLD_MS;
}

/* our latency in 0.1 ms (D5): the jitter queue's level, held from the
 * playback start (the target before), and the DAC ring */
static uint32_t av_delay(uint32_t held_us)
{
	return held_us / 100U + AUDIO_RING_BLOCKS * AUDIO_BLOCK_FRAMES * 10000U / av.rate;
}

/* Once the stream plays the held level is known (a start above the target
 * holds up to A2DP_HOLD_MAX_MS, a2dp.c): a new delay report when it moves
 * the latency by more than 1 ms. One try per held level (a refusal is
 * logged, not repeated); AVDTP allows the report while streaming. */
static void av_delay_tick(void)
{
	uint32_t held, d;
	uint8_t r;

	if (state != BT_ST_ON || av.state != AV_STREAMING || !av.delay)
		return;
	held = a2dp_sink_held_us(&sink);
	if (!held || held == av.delay_held)
		return;
	av.delay_held = held;
	d = av_delay(held);
	if (d + 10U >= av.delay && d <= av.delay + 10U)
		return;
	r = a2dp_sink_delay_report(av.cid, av.seid, (uint16_t)d);
	log_printf("bt: a2dp: delay report %lu.%lu ms %s (%02x): level held %lu us", UL(d / 10U),
		   UL(d % 10U), r ? "not sent" : "sent", r, UL(held));
	if (!r)
		av.delay = d;
}

static void stream_start(void)
{
	uint32_t d;
	uint8_t r;

	if (av.rate != 44100U && av.rate != 48000U) {	/* no configuration seen */
		av.fails++;
		log_printf("bt: a2dp: stream started without a configuration (%lu Hz)", UL(av.rate));
		return;
	}
	if (alarm_ringing()) {		/* plan 18 R2: the ring's sound has the memory */
		log_printf("bt: a2dp: start refused: an alarm rings");
		bt_host_avrcp_cmd(BT_RC_PAUSE);
		return;
	}
	if (av.upd_pause) {		/* plan 25: no music while an app update writes */
		log_printf("bt: a2dp: start refused: an update writes");
		bt_host_avrcp_cmd(BT_RC_PAUSE);
		return;
	}
	if (sink.state != A2DP_CLOSED)
		audio_stop();		/* the last stream still plays out: closed (and freed) now */
	if (!av.hold && settings_get()->music_anim != MUSIC_ANIM) {
		av.hold = 1;
		media_hold(1);
	}
	av.hold_ms = 0;
	av.bad_logged = 0;
	a2dp_sink_setup(&sink, "bt", av.rate);
	sink.on_close = stream_closed;
	if (audio_play_source(&sink.src)) {
		av.fails++;
		av.hold_ms = uptime_ms() + BT_A2DP_HOLD_MS;
		log_printf("bt: a2dp: stream at %lu Hz refused by the player (memory?)", UL(av.rate));
		return;
	}
	av.streams++;
#if !MAINT
	vis_stream(&sink.src);	/* plan 21: with the music display VIS, the visualiser */
#endif
	/* our latency with the jitter target; updated once the level held is known */
	d = av_delay(A2DP_TARGET_MS * 1000U);
	r = a2dp_sink_delay_report(av.cid, av.seid, (uint16_t)d);
	av.delay = r ? 0 : d;
	av.delay_held = 0;
	log_printf("bt: a2dp: stream %lu started: %lu Hz, %s, bitpool %lu; delay report %lu.%lu ms %s "
		   "(%02x)", UL(av.streams), UL(av.rate), av_modes[av.mode < 5 ? av.mode : 0],
		   UL(av.bitpool), UL(d / 10U),
		   UL(d % 10U), r ? "not sent" : "sent", r);
}

/* suspended, stopped, released: the queue plays out, then the source ends */
static void stream_end(const char *why)
{
	if (sink.state != A2DP_CLOSED)
		a2dp_sink_end(&sink);
	log_printf("bt: a2dp: stream %s", why);
}

/* signalling gone, link down, host down: stop now (frees the sink) */
static void stream_stop(const char *why)
{
	if (sink.state != A2DP_CLOSED) {
		log_printf("bt: a2dp: stream stopped (%s)", why);
		audio_stop();
	}
}

static void a2dp_media(uint8_t seid, uint8_t *p, uint16_t n)
{
	(void)seid;
	if (sink.state == A2DP_CLOSED)
		av.nosink++;
	else
		a2dp_sink_media(&sink, p, n);	/* p is BTstack's buffer: used here, not kept */
}

/* BTstack checks rate, mode, subbands and allocation against the
 * capabilities; the bitpool range and the rate (the DAC's) are checked here */
static uint8_t a2dp_validate(const avdtp_stream_endpoint_t *ep, const uint8_t *e, uint16_t n)
{
	uint32_t rate, maxbp, minbp;

	(void)ep;
	if (n < 18 || e[2] != A2DP_SUBEVENT_SIGNALING_MEDIA_CODEC_SBC_CONFIGURATION) {
		av.refused++;
		log_printf("bt: a2dp: configuration refused: not SBC");
		return CODEC_SPECIFIC_ERROR_CODE_NOT_SUPPORTED_CODEC_TYPE;
	}
	rate = a2dp_subevent_signaling_media_codec_sbc_configuration_get_sampling_frequency(e);
	maxbp = a2dp_subevent_signaling_media_codec_sbc_configuration_get_max_bitpool_value(e);
	minbp = a2dp_subevent_signaling_media_codec_sbc_configuration_get_min_bitpool_value(e);
	if (rate != 44100U && rate != 48000U) {
		av.refused++;
		log_printf("bt: a2dp: configuration refused: %lu Hz", UL(rate));
		return CODEC_SPECIFIC_ERROR_CODE_NOT_SUPPORTED_SAMPLING_FREQUENCY;
	}
	if (maxbp > BT_A2DP_BITPOOL_MAX || minbp < 2U || minbp > maxbp) {
		av.refused++;
		log_printf("bt: a2dp: configuration refused: bitpool %lu..%lu", UL(minbp), UL(maxbp));
		return maxbp > BT_A2DP_BITPOOL_MAX ?
		       CODEC_SPECIFIC_ERROR_CODE_NOT_SUPPORTED_MAXIMUM_BITPOOL_VALUE :
		       CODEC_SPECIFIC_ERROR_CODE_NOT_SUPPORTED_MINIMUM_BITPOOL_VALUE;
	}
	return 0;
}

static void a2dp_event(uint8_t type, uint16_t channel, uint8_t *p, uint16_t n)
{
	uint8_t st;

	(void)channel;
	if (type != HCI_EVENT_PACKET || n < 3 || hci_event_packet_get_type(p) != HCI_EVENT_A2DP_META)
		return;
	switch (hci_event_a2dp_meta_get_subevent_code(p)) {
	case A2DP_SUBEVENT_SIGNALING_CONNECTION_ESTABLISHED:
		st = a2dp_subevent_signaling_connection_established_get_status(p);
		if (st) {
			log_printf("bt: a2dp: signalling connection failed (%02x)", st);
			break;
		}
		av.cid = a2dp_subevent_signaling_connection_established_get_a2dp_cid(p);
		av.handle = a2dp_subevent_signaling_connection_established_get_con_handle(p);
		a2dp_subevent_signaling_connection_established_get_bd_addr(p, av.addr);
		av.state = AV_CONNECTED;
		av.sig_ms = uptime_ms();
		last_phone(av.handle);
		rc.tried = rc.reopened = 0;	/* D1: our own AVRCP connect once per A2DP connection */
		log_printf("bt: a2dp: signalling connected (cid %u, handle %04x)", av.cid, av.handle);
		if (rp.first && av.handle == rp.first_handle)
			rp.first_av = 1;
		if (rp.a2dp_ms) {
			rp.a2dp_ms = 0;
			log_printf("bt: reconnect: A2DP opened by the phone");
		}
		break;
	case A2DP_SUBEVENT_SIGNALING_MEDIA_CODEC_SBC_CONFIGURATION:
		av.rate = a2dp_subevent_signaling_media_codec_sbc_configuration_get_sampling_frequency(p);
		av.mode = a2dp_subevent_signaling_media_codec_sbc_configuration_get_channel_mode(p);
		av.bitpool = a2dp_subevent_signaling_media_codec_sbc_configuration_get_max_bitpool_value(p);
		av.seid = a2dp_subevent_signaling_media_codec_sbc_configuration_get_local_seid(p);
		log_printf("bt: a2dp: SBC configuration%s: %lu Hz, %s, block length %u, subbands %u, "
			   "allocation %u, bitpool %u..%lu",
			   a2dp_subevent_signaling_media_codec_sbc_configuration_get_reconfigure(p) ?
			   " (again)" : "", UL(av.rate), av_modes[av.mode < 5 ? av.mode : 0],
			   a2dp_subevent_signaling_media_codec_sbc_configuration_get_block_length(p),
			   a2dp_subevent_signaling_media_codec_sbc_configuration_get_subbands(p),
			   a2dp_subevent_signaling_media_codec_sbc_configuration_get_allocation_method(p),
			   a2dp_subevent_signaling_media_codec_sbc_configuration_get_min_bitpool_value(p),
			   UL(av.bitpool));
		/* a Reconfigure does not pass the validator (avdtp_acceptor.c,
		 * AVDTP_SI_RECONFIGURE): check it here; a configuration we cannot
		 * play leaves no rate, so a start is refused (stream_start) */
		if ((av.rate != 44100U && av.rate != 48000U) || av.bitpool > BT_A2DP_BITPOOL_MAX ||
		    a2dp_subevent_signaling_media_codec_sbc_configuration_get_min_bitpool_value(p) < 2U) {
			av.refused++;
			av.rate = 0;
			log_printf("bt: a2dp: configuration not playable: a start will be refused");
		}
		break;
	case A2DP_SUBEVENT_SIGNALING_DELAY_REPORTING_CAPABILITY:
		/* the unit configures (D7): BTstack picks our configuration at the
		 * phone's SBC capability, before this event (avdtp_util.c:1077-1105),
		 * so it would leave delay reporting out (a2dp.c:491, 677) and the
		 * delay report of D5 would be refused; asked for here, before its
		 * Set_Configuration goes out (after the capabilities are complete) */
		if (av_ep)
			av_ep->remote_configuration_bitmap |= 1U << AVDTP_DELAY_REPORTING;
		break;
	case A2DP_SUBEVENT_STREAM_ESTABLISHED:
		st = a2dp_subevent_stream_established_get_status(p);
		if (st) {
			log_printf("bt: a2dp: stream not opened (%02x)", st);
			break;
		}
		av.state = AV_OPEN;
		log_printf("bt: a2dp: stream open");
		break;
	case A2DP_SUBEVENT_STREAM_STARTED:
		av.state = AV_STREAMING;
		if (state != BT_ST_ON) {	/* host_down's disconnect loop: no new sink */
			log_printf("bt: a2dp: stream start ignored, the host is stopping");
			break;
		}
		stream_start();
		break;
	case A2DP_SUBEVENT_STREAM_SUSPENDED:
		av.state = AV_OPEN;
		stream_end("suspended");
		break;
	case A2DP_SUBEVENT_STREAM_STOPPED:
		av.state = AV_CONNECTED;
		stream_end("stopped");
		break;
	case A2DP_SUBEVENT_STREAM_RELEASED:
		av.state = AV_CONNECTED;
		stream_end("released");
		break;
	case A2DP_SUBEVENT_SIGNALING_CONNECTION_RELEASED:
		av.state = AV_OFF;
		av.rate = 0;		/* a new connection configures again */
		stream_stop("signalling released");
		log_printf("bt: a2dp: signalling released");
		break;
	default:
		break;
	}
}

/* after l2cap, sdp and the GAP settings (AVDTP's L2CAP service takes the
 * security level set there) */
static void a2dp_setup(void)
{
	avdtp_stream_endpoint_t *ep;
	uint8_t r;

	av.state = AV_OFF;
	av.cid = av.handle = 0;
	av.seid = 0;
	av.rate = 0;
	a2dp_sink_init();
	a2dp_sink_register_packet_handler(a2dp_event);
	a2dp_sink_register_media_handler(a2dp_media);
	a2dp_sink_register_media_config_validator(a2dp_validate);
	ep = a2dp_sink_create_stream_endpoint(AVDTP_AUDIO, AVDTP_CODEC_SBC, sbc_caps, sizeof(sbc_caps),
					      sbc_conf, sizeof(sbc_conf));
	if (!ep) {
		log_printf("bt: a2dp: no stream endpoint (BTstack heap?)");
		return;
	}
	av.seid = avdtp_stream_endpoint_seid(ep);
	av_ep = ep;
	/* when the unit configures (D7): 44.1 kHz as the phone itself chose (stock snoop) */
	avdtp_set_preferred_sampling_frequency(ep, 44100);
	memset(sdp_a2dp, 0, sizeof(sdp_a2dp));
	a2dp_sink_create_sdp_record(sdp_a2dp, sdp_create_service_record_handle(),
				    AVDTP_SINK_FEATURE_MASK_SPEAKER, "Audio Sink", "");
	r = sdp_register_service(sdp_a2dp);
	if (r)
		log_printf("bt: a2dp: SDP record not registered (%02x)", r);
}

/* ---- AVRCP (stage 5) ------------------------------------------------------------------------ */

/* The phone's absolute volume (0..127) as BTstack holds it for the
 * connection: what the phone reads at its next registration */
static avrcp_connection_t *rc_target(void)
{
	return rc.up ? avrcp_get_connection_for_avrcp_cid_for_role(AVRCP_TARGET, rc.cid) : 0;
}

/* Tell the phone our volume (0..127): BTstack stores it and sends CHANGED
 * only if the phone registered for volume changes (avrcp_target.c:942-958);
 * otherwise the phone reads it at its next registration (INTERIM) */
static void rc_tell(uint32_t a)
{
	avrcp_connection_t *c = rc_target();

	if (!c)
		return;
	if (c->target_absolute_volume != a &&
	    (c->notifications_enabled & (1U << AVRCP_NOTIFICATION_EVENT_VOLUME_CHANGED)))
		rcn.notes++;
	avrcp_target_volume_changed(rc.cid, (uint8_t)a);
}

/* BTstack's target sends one thing per CAN_SEND_NOW and asks for no
 * other: a CHANGED queued while a response was pending (D9: the ACCEPTED
 * of SetAbsoluteVolume, prepared after our callback, goes first) waits
 * until something else asks. Asked again here, from the tick. */
static void rc_kick(void)
{
	avrcp_connection_t *c = rc_target();

	if (c && c->target_notify_absolute_volume_changed && !c->wait_to_send &&
	    c->state == AVCTP_CONNECTION_OPENED) {
		rcn.kicks++;
		avrcp_request_can_send_now(c, c->l2cap_signaling_cid);
	}
}

static uint8_t rc_send(uint32_t op)
{
	if (op == BT_RC_PLAY)
		return avrcp_controller_play(rc.cid);
	if (op == BT_RC_PAUSE)
		return avrcp_controller_pause(rc.cid);
	if (op == BT_RC_NEXT)
		return avrcp_controller_forward(rc.cid);
	return avrcp_controller_backward(rc.cid);
}

/* the queued pass through, if the controller is free (press, then BTstack
 * sends the release after the press response); 0 sent or still queued */
static uint8_t rc_pump(void)
{
	const avrcp_connection_t *c;
	uint8_t r;

	if (!rc.up || rc.busy || !rc.q_op)
		return 0;
	/* the controller busy (a registration, GetCapabilities): again from the
	 * tick. Asked here first: BTstack logs an error line for every refused
	 * call (avrcp_controller.c:789-791), every 250 ms while a key waits */
	c = avrcp_get_connection_for_avrcp_cid_for_role(AVRCP_CONTROLLER, rc.cid);
	if (!c || c->state != AVCTP_CONNECTION_OPENED)
		return 0;
	r = rc_send(rc.q_op);
	if (r == ERROR_CODE_COMMAND_DISALLOWED)
		return 0;
	if (r) {
		rcn.pt_fail++;
		log_printf("bt: avrcp: %s not sent (%02x)", rc_ops[rc.q_op], r);
		rc.q_op = 0;
		return r;
	}
	rc.busy = rc.q_op;
	rc.press_ms = uptime_ms();
	rcn.pt_sent++;
	rc.q_op = 0;
	return 0;
}

static void rc_connect(const char *why)
{
	uint16_t cid = 0;
	uint8_t r = avrcp_connect(av.addr, &cid);

	rc.opening = !r;
	log_printf("bt: avrcp: the unit connects (%s): %02x", why, r);
}

/* released or the link down: a queued key is dropped; the reopen after a
 * press without answer (once per A2DP connection) */
static void rc_down(const char *why)
{
	if (!rc.up)
		return;
	rc.up = 0;
	rc.busy = 0;
	rc.q_op = 0;
	rc.notify = 0;
	log_printf("bt: avrcp: %s", why);
	/* a reopen (rc.reopen) waits for the tick: inside the release event
	 * BTstack still holds the old connection and avrcp_connect answers
	 * COMMAND_DISALLOWED (avrcp.c:1075-1077, 1173-1182) */
}

static void rc_up(const uint8_t *p)
{
	uint32_t v = settings_get()->volume, a = a2dp_volume_to_avrcp(v);
	uint8_t st = avrcp_subevent_connection_established_get_status(p), r;

	if (st) {			/* an SDP or L2CAP failure: no retry (D1) */
		if (rc.opening)
			log_printf("bt: avrcp: connect failed (%02x)", st);
		rc.opening = 0;
		return;
	}
	if (rc.up)
		return;
	rc.up = 1;
	rc.cid = avrcp_subevent_connection_established_get_avrcp_cid(p);
	rc.handle = avrcp_subevent_connection_established_get_con_handle(p);
	rc.up_ms = uptime_ms();
	rc.guard = 1;
	rc.have_told = 0;
	rc.play = 0xFF;
	rc.busy = rc.q_op = 0;
	rcn.conns++;
	/* the event list starts empty for every connection (avrcp_target.c:747):
	 * volume changed only; the phone's first INTERIM carries our volume */
	avrcp_target_support_event(rc.cid, AVRCP_NOTIFICATION_EVENT_VOLUME_CHANGED);
	avrcp_target_adjust_absolute_volume(rc.cid, (uint8_t)a);
	/* the phone's play status: the play key pauses or plays by it */
	r = avrcp_controller_enable_notification(rc.cid, AVRCP_NOTIFICATION_EVENT_PLAYBACK_STATUS_CHANGED);
	log_printf("bt: avrcp: connected (cid %u, %s), volume %lu = %lu of 127, play status %02x",
		   rc.cid, rc.opening ? "by the unit" : "by the phone", UL(v), UL(a), r);
	rc.opening = 0;
}

/* SetAbsoluteVolume from the phone (BTstack has stored v and answers
 * ACCEPTED with what it holds after this call, avrcp_target.c:1438-1440) */
static void rc_set_volume(uint32_t v)
{
	uint32_t now = uptime_ms(), ours = settings_get()->volume, m = a2dp_avrcp_to_volume(v);
	uint32_t a = a2dp_volume_to_avrcp(ours);

	rcn.sets++;
	if (!rc.up)
		return;
	if (rc.guard) {
		rc.guard = 0;
		if (now - rc.up_ms < BT_AVRCP_CONNECT_GUARD_MS) {
			/* D9: the unit's volume wins at connect: ACCEPTED carries
			 * ours, and a CHANGED with ours follows from the tick if the
			 * phone registered. Never send from inside this callback: L2CAP
			 * delivers CAN_SEND_NOW at once when a slot is free, the CHANGED
			 * would go out first and leave its transaction label for the
			 * ACCEPTED (avrcp_target.c:1458, :558-566, review 2026-11-13) */
			rcn.guards++;
			avrcp_target_adjust_absolute_volume(rc.cid, (uint8_t)a);
			rc.notify = 1;
			log_printf("bt: avrcp: the phone's volume %lu of 127 at connect not applied, "
				   "ours %lu (%lu of 127) kept", UL(v), UL(ours), UL(a));
			return;
		}
	}
	if (rc.have_told && now - rc.told_ms < BT_AVRCP_ECHO_MS && m + 1U >= rc.told &&
	    m <= rc.told + 1U) {
		/* the phone echoing what we told it: ACCEPTED with ours, no CHANGED */
		rcn.echoes++;
		avrcp_target_adjust_absolute_volume(rc.cid, (uint8_t)a);
		return;
	}
	if (volume_from_phone(m) != m) {
		/* the first change after a fine volume went to the key step next
		 * to it (app/volume.c): ACCEPTED carries that, and as for D9 a
		 * CHANGED follows from the tick if the phone registered, so its
		 * slider shows it (the ACCEPTED alone may not move it) */
		avrcp_target_adjust_absolute_volume(rc.cid,
						    (uint8_t)a2dp_volume_to_avrcp(settings_get()->volume));
		rc.notify = 1;
	}
}

static void rc_complete(const uint8_t *p)
{
	uint8_t st = avrcp_subevent_operation_complete_get_status(p);
	uint8_t ct = avrcp_subevent_operation_complete_get_command_type(p);

	if (avrcp_subevent_operation_complete_get_command_opcode(p) != AVRCP_CMD_OPCODE_PASS_THROUGH ||
	    !rc.busy)
		return;
	if (!st && ct == AVRCP_CTYPE_RESPONSE_ACCEPTED) {
		rcn.pt_ok++;
	} else {
		rcn.pt_fail++;
		log_printf("bt: avrcp: %s answered %02x (%02x)", rc_ops[rc.busy], ct, st);
	}
	rc.busy = 0;
	rc_pump();
}

/* one handler for BTstack's AVRCP, controller and target events */
static void rc_event(uint8_t type, uint16_t channel, uint8_t *p, uint16_t n)
{
	(void)channel;
	if (type != HCI_EVENT_PACKET || n < 3 || hci_event_packet_get_type(p) != HCI_EVENT_AVRCP_META)
		return;
	switch (hci_event_avrcp_meta_get_subevent_code(p)) {
	case AVRCP_SUBEVENT_CONNECTION_ESTABLISHED:
		rc_up(p);
		break;
	case AVRCP_SUBEVENT_CONNECTION_RELEASED:
		if (rc.up && avrcp_subevent_connection_released_get_avrcp_cid(p) == rc.cid)
			rc_down("released");
		break;
	case AVRCP_SUBEVENT_NOTIFICATION_VOLUME_CHANGED:
		rc_set_volume(avrcp_subevent_notification_volume_changed_get_absolute_volume(p));
		break;
	case AVRCP_SUBEVENT_PLAY_STATUS_QUERY:	/* BTstack leaves the answer to us (F7) */
		rcn.queries++;
		avrcp_target_play_status(rc.cid, 0xFFFFFFFFU, 0xFFFFFFFFU,
					 sink.state != A2DP_CLOSED ? AVRCP_PLAYBACK_STATUS_PLAYING :
					 AVRCP_PLAYBACK_STATUS_PAUSED);
		break;
	case AVRCP_SUBEVENT_OPERATION:		/* a pass through from the phone: answered by BTstack */
		if (avrcp_subevent_operation_get_button_pressed(p))
			log_printf("bt: avrcp: pass through %02x from the phone, ignored",
				   avrcp_subevent_operation_get_operation_id(p));
		break;
	case AVRCP_SUBEVENT_NOTIFICATION_PLAYBACK_STATUS_CHANGED:
		rc.play = avrcp_subevent_notification_playback_status_changed_get_play_status(p);
		break;
	case AVRCP_SUBEVENT_OPERATION_COMPLETE:
		rc_complete(p);
		break;
	default:
		break;
	}
}

/* the unit opens AVRCP if the phone has not (D1), the press timeout (F8),
 * a queued pass through, a stranded CHANGED */
static void rc_tick(uint32_t now)
{
	avrcp_connection_t *c;

	if (state != BT_ST_ON)
		return;
	if (av.state == AV_OFF)
		rc.reopen = 0;
	if (rc.reopen && !rc.up && !rc.opening) {
		rc.reopen = 0;
		rc.tried = 1;
		rc_connect("reopen");
	}
	if (rc.notify && (c = rc_target()) != 0 && c->state == AVCTP_CONNECTION_OPENED &&
	    !c->wait_to_send) {
		/* D9's CHANGED, outside BTstack's callbacks: the value is already
		 * ours (adjusted in rc_set_volume), so avrcp_target_volume_changed
		 * would see no change; set its flag as it would */
		rc.notify = 0;
		if (c->notifications_enabled & (1U << AVRCP_NOTIFICATION_EVENT_VOLUME_CHANGED)) {
			rcn.notes++;
			c->target_notify_absolute_volume_changed = true;
			avrcp_request_can_send_now(c, c->l2cap_signaling_cid);
		}
	}
	if (av.state != AV_OFF && !rc.up && !rc.opening && !rc.tried &&
	    now - av.sig_ms >= BT_AVRCP_OPEN_MS) {
		rc.tried = 1;
		rc_connect("no AVRCP from the phone");
	}
	if (rc.up && rc.busy && now - rc.press_ms >= BT_AVRCP_PRESS_MS) {
		rcn.pt_timeout++;
		log_printf("bt: avrcp: %s without an answer for %u ms: AVRCP dropped%s", rc_ops[rc.busy],
			   BT_AVRCP_PRESS_MS, rc.reopened ? "" : ", reopening");
		rc.busy = 0;
		rc.q_op = 0;
		if (!rc.reopened)
			rc.reopened = rc.reopen = 1;
		avrcp_disconnect(rc.cid);
		return;
	}
	rc_pump();
	rc_kick();
}

/* after a2dp_setup: the three parts (each with its handler: a missing one
 * is a NULL call, BTstack's asserts are off) and the two SDP records of the
 * stock firmware (F1): target category 2, controller category 1 */
static void avrcp_setup(void)
{
	uint8_t r;

	memset(&rc, 0, sizeof(rc));	/* the counters (rcn) stay */
	avrcp_init();
	avrcp_register_packet_handler(rc_event);
	avrcp_controller_init();
	avrcp_controller_register_packet_handler(rc_event);
	avrcp_target_init();
	avrcp_target_register_packet_handler(rc_event);
	memset(sdp_rc_target, 0, sizeof(sdp_rc_target));
	avrcp_target_create_sdp_record(sdp_rc_target, sdp_create_service_record_handle(),
				       AVRCP_FEATURE_MASK_CATEGORY_MONITOR_OR_AMPLIFIER, "AVRCP Target", "");
	r = sdp_register_service(sdp_rc_target);
	memset(sdp_rc_ctrl, 0, sizeof(sdp_rc_ctrl));
	avrcp_controller_create_sdp_record(sdp_rc_ctrl, sdp_create_service_record_handle(),
					   AVRCP_FEATURE_MASK_CATEGORY_PLAYER_OR_RECORDER,
					   "AVRCP Controller", "");
	r |= sdp_register_service(sdp_rc_ctrl);
	if (r)
		log_printf("bt: avrcp: SDP records not registered (%02x)", r);
}

/* one classic link; no SCO */
static int accept(bd_addr_t addr, hci_link_type_t type)
{
	const struct bt_link *l;
	uint32_t i;

	(void)addr;
	if (type != HCI_LINK_TYPE_ACL)
		return 0;
	for (i = 0; i < BT_PORT_LINKS; i++)
		if ((l = bt_port_link(i)) != 0 && !l->le)
			return 0;
	return 1;
}

/* ---- start and stop ---------------------------------------------------------------------- */

static const char *const hw_steps[] = { "ok", "board", "pulse", "params", "ana", "heap", "init" };

static void start_failed(const char *step)
{
	log_printf("bt: start failed: %s", step);
	if (start_reply)
		log_bare("@@BT on rc=0 step=%s", step);
	start_reply = 0;
}

static void host_down(const char *why, uint32_t reply);

static void working(void)
{
	struct bt_port_stats ps;
	struct bt_stats hs;

	state = BT_ST_ON;
	count_keys();
	visibility();
	bt_port_get_stats(&ps);
	bt_get_stats(&hs);
	log_printf("bt: host working in %lu ms (radio %lu ms, BTstack %lu ms), "
		   "non-zero statuses %lu, BTstack's heap %lu/%lu, keys %lu/%lu",
		   UL(ms_since(start_t0)), UL(hw_ms), UL(ms_since(host_t0)), UL(ps.nz),
		   UL(ps.heap_peak), UL(ps.heap_size), UL(keys_c), UL(keys_l));
	if (start_reply)
		log_bare("@@BT on rc=1 ms=%lu hw=%lu host=%lu heap=%lu/%lu", UL(ms_since(start_t0)),
			 UL(hw_ms), UL(ms_since(host_t0)), UL(hs.heap_peak), UL(ps.heap_peak));
	start_reply = 0;
	if (keys_c)
		recon_start("radio start");	/* D7; not in pairing mode */
}

static uint32_t addresses(void)
{
	char a[18], b[18];

	if (!bt_port_keys_open())
		return 0;		/* logged by the port */
	if (have_addrs)
		return 1;
	if (!bt_port_get_addrs(bd, le)) {
		if (!addr_generate(bd, le)) {
			log_printf("bt: no addresses: the random generator refused");
			return 0;
		}
		if (!bt_port_store_addrs(bd, le)) {
			log_printf("bt: addresses not stored (flash errors?)");
			return 0;
		}
		log_printf("bt: new addresses %s, LE %s stored in the key region",
			   addr_text(a, bd, 1), addr_text(b, le, 1));
	}
	have_addrs = 1;
	bt_hw_set_addr(bd);
	bt_hci_set_le_addr(le);
	return 1;
}

/* the saved seed (plan 20 M8.0): 32 bytes drawn with the stored one as
 * additional input replace it, so each start depends on every earlier one;
 * the stored value is a past output, never the generator's state */
static void seed_save(void)
{
	uint8_t old[32], s[32];
	uint32_t had = bt_port_get_seed(old), ok;

	ok = ctrl_rng_generate(s, sizeof(s), had ? old : 0, had ? sizeof(old) : 0) &&
	     bt_port_store_seed(s);
	log_printf("bt: random seed %s the key region%s", had ? "mixed in and replaced in" : "stored in",
		   ok ? "" : ": failed");
}

/* bt_name and the advertising data from the unit's address (bd, least
 * significant byte first) */
static void name_setup(void)
{
	static const char hx[] = "0123456789ABCDEF";
	uint32_t k = sizeof(BT_NAME) - 1, i;

	memcpy(bt_name, BT_NAME, k);
	if (have_addrs) {
		bt_name[k++] = '-';
		bt_name[k++] = hx[bd[1] >> 4];
		bt_name[k++] = hx[bd[1] & 15];
		bt_name[k++] = hx[bd[0] >> 4];
		bt_name[k++] = hx[bd[0] & 15];
	}
	bt_name[k] = 0;
	adv_data[0] = 2;
	adv_data[1] = 0x01;
	adv_data[2] = 0x1A;
	adv_data[3] = (uint8_t)(k + 1);
	adv_data[4] = 0x09;
	for (i = 0; i < k; i++)
		adv_data[5 + i] = (uint8_t)bt_name[i];
	adv_len = 5 + k;
}

const char *bt_host_name(void)
{
	return bt_name[0] ? bt_name : BT_NAME;
}

uint32_t bt_host_bd_addr(uint8_t a[6])
{
	if (have_addrs)
		memcpy(a, bd, 6);
	return have_addrs;
}

static __attribute__((noinline)) void gap_setup(void)
{
	name_setup();
	gap_set_local_name(bt_name);
	gap_set_class_of_device(BT_COD);
	gap_ssp_set_authentication_requirement(SSP_IO_AUTHREQ_MITM_PROTECTION_NOT_REQUIRED_GENERAL_BONDING);
	gap_set_bondable_mode(1);
	gap_set_security_level(LEVEL_2);
	gap_register_classic_connection_filter(accept);
	gap_set_page_timeout(BT_PAGE_TIMEOUT);	/* D7 pages and BT CONNECT */
	gap_connectable_control(1);
	disc = pairing || !keys_c;
	gap_discoverable_control((uint8_t)disc);
	sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
	sm_set_authentication_requirements(SM_AUTHREQ_BONDING);
	pair_gate();			/* D5: SSP and SM methods by pairing mode */
	/* no gap_random_address_set: BTstack then advertises with the public
	 * address (own address type 0, hci.c le_own_addr_type default); the
	 * stored LE static address (LEAD) stays unused for now */
	if (MAINT)
		return;			/* the helper: no LE advertising, no app link */
	gap_advertisements_set_params(0x0190, 0x0190, 0, 0, no_addr, 0x07, 0x00);
	gap_advertisements_set_data((uint8_t)adv_len, adv_data);
	gap_scan_response_set_data((uint8_t)sizeof(scan_data), (uint8_t *)scan_data);	/* plan 13 */
	gap_advertisements_enable(1);
}

static void host_start(const char *why, uint32_t reply)
{
	struct bt_init_info r;
	const btstack_tlv_t *tlv;
	void *ctx;

	start_reply = reply;
	start_t0 = uptime_us();
	seen_downs = bt_port_classic_downs();
	rescan_due = 0;
	if (audio_busy()) {
		start_failed("audio");
		return;
	}
	if (!ctrl_rng_wait(RNG_WAIT_MS)) {
		start_failed("entropy");
		return;
	}
	if (!addresses()) {
		start_failed("keys");
		return;
	}
	seed_save();
	ahead_due = 0;
	bt_port_erase_ahead();		/* before the radio: no link can be up */
	count_keys();
	if (!bt_port_open(BT_HOST_HEAP_BYTES)) {
		log_printf("bt: no room in the heap for BTstack's %lu bytes", UL(BT_HOST_HEAP_BYTES));
		start_failed("heap");
		return;
	}
	log_printf("bt: start (%s)", why);
	bt_hw_set_hook(bt_port_run);
	if (!bt_hw_init(&r)) {
		bt_hw_set_hook(0);
		bt_port_close();
		start_failed(hw_steps[r.step < sizeof(hw_steps) / sizeof(hw_steps[0]) ? r.step : 0]);
		return;
	}
	hw_ms = r.ms;
	(void)ctrl_rng_reseed(CTRL_RNG_MIC, "radio start", 0);
	host_t0 = uptime_us();
	state = BT_ST_STARTING;
	start_until_ms = uptime_ms() + BT_START_MS;
	tlv = bt_port_tlv();
	ctx = bt_port_tlv_context();
	bt_port_hci_init();
	btstack_tlv_set_instance(tlv, ctx);
	hci_set_link_key_db(btstack_link_key_db_tlv_get_instance(tlv, ctx));
	le_device_db_tlv_configure(tlv, ctx);
	l2cap_init();
	sdp_init();
	sm_init();
	att_server_init(profile_data, le_read, le_write);
	att_server_register_packet_handler(le_att_event);
	gap_setup();
	if (!MAINT) {			/* the helper: no A2DP, no AVRCP */
		a2dp_setup();
		avrcp_setup();
	}
	bt_upd_start();			/* plan 11: RFCOMM takes the security level of gap_setup */
	hci_reg.callback = on_hci;
	hci_add_event_handler(&hci_reg);
	sm_reg.callback = on_sm;
	sm_add_event_handler(&sm_reg);
	hci_power_control(HCI_POWER_ON);
}

static void host_down(const char *why, uint32_t reply)
{
	const struct bt_link *l;
	uint64_t t0 = uptime_us();
	uint32_t n, i, left;

	if (!host_running())
		return;
	state = BT_ST_STOPPING;
#if !MAINT
	fx_up = 0;			/* the radio goes off on purpose: no disconnect effect */
#endif
	stream_stop(why);		/* the DAC fades out first, the sink's memory is freed */
	n = bt_port_links();
	for (i = 0; i < BT_PORT_LINKS; i++)
		if ((l = bt_port_link(i)) != 0)
			gap_disconnect(l->handle);
	while (bt_port_links() && uptime_us() - t0 < BT_STOP_MS * 1000ULL) {
		bt_hw_process_now();
		bt_port_run();
		delay_ms(1);
	}
	left = bt_port_links();
	stream_stop(why);		/* again: nothing may have opened a sink in the loop */
	bt_upd_stop();
	bt_hw_stop();
	bt_hw_set_hook(0);
	bt_port_hci_deinit();
	hci_deinit();
	l2cap_deinit();
	sm_deinit();
	att_server_deinit();
	a2dp_sink_deinit();
	/* without these the next start's avrcp_init returns early (its static
	 * flag) and the phone's AVRCP is refused after a radio restart (F9) */
	avrcp_target_deinit();
	avrcp_controller_deinit();
	avrcp_deinit();
	rfcomm_deinit();
	sdp_client_deinit();
	sdp_deinit();
	btstack_crypto_deinit();
	btstack_memory_deinit();
	btstack_run_loop_deinit();
	bt_port_close();
	state = BT_ST_OFF;
	av.state = AV_OFF;
	memset(&rc, 0, sizeof(rc));	/* AVRCP down, a queued key dropped */
	memset(&rp, 0, sizeof(rp));	/* reconnect off; it runs again at the next start */
	cn.quiet = 0;			/* a quiet window cut short: gap_setup sets the scans afresh */
	le_reset();			/* the LE link and its reply buffer */
	adv_shown = 0;
	av_ep = 0;
	if (av.hold && !av.hold_ms)
		av.hold_ms = uptime_ms() + BT_A2DP_HOLD_MS;
	pairing = 0;
	disc = 0;
	if (cn.active)
		connect_reply(0x16, 0);	/* a BT CONNECT still waiting: terminated by the local host */
	cn.active = 0;
	/* as the settings save: not while a sound plays (an erase masks every
	 * IRQ for tens of ms); then at the next start or bt off */
	if (audio_busy()) {
		ahead_due = 1;
		log_printf("bt: erase ahead held back: a sound plays");
	} else {
		ahead_due = 0;
		bt_port_erase_ahead();
	}
	log_printf("bt: off (%s) in %lu ms, %lu link(s) disconnected%s", why, UL(ms_since(t0)),
		   UL(n), left ? ", some without Disconnection Complete" : "");
	if (start_reply)
		start_failed("host");
	if (reply)
		log_bare("@@BT off ms=%lu links=%lu", UL(ms_since(t0)), UL(n));
}

/* bt_stop (bt_hci.c): power off, update mode, soft reset, charge page */
static void host_stop(const char *why)
{
	boot_start = 0;			/* no radio start after a power off on the charge page */
	if (!host_running())
		return;
	if (bt_port_busy()) {		/* from inside BTstack (abort): radio off only */
		stream_stop(why);
		bt_hw_stop();
		return;
	}
	host_down(why, 0);
}

uint32_t bt_host_pause(const char *why)
{
	uint32_t was = boot_start || host_running();

	boot_start = 0;			/* no boot start in the middle of a ring */
	if (host_running() && !bt_port_busy())
		host_down(why, 0);
	return was;
}

void bt_host_resume(const char *why)
{
	if (!host_running() && !bt_radio_on() && settings_get()->bt)
		host_start(why, 0);
}

uint32_t bt_host_ring_stream(uint32_t op)
{
	if (state != BT_ST_ON || av.state != AV_STREAMING)
		return 0;
	if (op == BT_RS_PAUSE)
		log_printf("bt: a2dp: an alarm rings: the phone paused (%02lx)",
			   UL(bt_host_avrcp_cmd(BT_RC_PAUSE)));
	return 1;
}

#if !MAINT
/* plan 25: our sink closed (a flash erase masks interrupts longer than the DAC ring lasts), the phone
 * paused; at the end a stream the phone kept sending gets a sink again. An alarm's ring has the player
 * meanwhile: no sink then (stream_start would refuse anyway); nor after a link loss (the port drops the
 * link before BTstack's channels close, in whichever order they close) */
void bt_host_update_pause(uint32_t handle, uint32_t on)
{
	av.upd_pause = (uint8_t)on;
	if (state != BT_ST_ON || av.state != AV_STREAMING)
		return;
	if (on && av.handle == handle) {
		log_printf("bt: a2dp: an update writes: the phone paused (%02lx)",
			   UL(bt_host_avrcp_cmd(BT_RC_PAUSE)));
		stream_stop("an update writes");
	} else if (!on && sink.state == A2DP_CLOSED && !alarm_ringing() && classic_links()) {
		log_printf("bt: a2dp: the update is over: the phone's stream plays again");
		stream_start();
	}
}

/* plan 25 finding 7: device 2, 2026-11-17: after the tablet's app update the restart paged the stored last phone
 * (the Pixel 8a), which took the one classic link and the tablet's check after the restart failed. The sender
 * becomes the last phone at the SWITCH (D7 opens A2DP to the phone it pages, which makes it the last phone in any
 * case); the update host and a device without a stored key are refused by bt_port_set_last_peer */
void bt_host_update_sender(uint32_t handle)
{
	const struct bt_link *l;
	uint8_t a[6];
	char t[18];
	uint32_t i;

	for (i = 0; i < BT_PORT_LINKS; i++) {
		if ((l = bt_port_link(i)) == 0 || l->le || l->handle != handle)
			continue;
		bt_port_set_last_peer(l->peer);
		log_printf("bt: app update from %s: %s", addr_text(t, l->peer, 1),
			   bt_port_last_peer(a) && !memcmp(a, l->peer, 6) ?
			   "the last phone, paged after the restart" : "not stored as the last phone");
		return;
	}
}
#endif

/* ---- BT CONNECT: a link from the unit (hardware steps 2e and 2g) ------------------------------- */

/* Page scan, inquiry scan and LE advertising off while the unit opens a link
 * and authenticates it, as the stock host does (its log: "write scan
 * enable:0", "single connect!" between Connection Complete and
 * Authentication_Requested). On the unit (2026-11-13) with them on,
 * BBLib2 asked for the link key, took the reply and never reported the
 * authentication result (hypothesis H1, 07-stage2-plan.md 9a). Back as
 * gap_setup had them once the connect has its result. */
static void connect_quiet(uint32_t on)
{
	if (state != BT_ST_ON) {
		cn.quiet = 0;		/* the next start sets them up afresh (gap_setup) */
		return;
	}
	if (cn.quiet == on)
		return;
	cn.quiet = on;
	gap_connectable_control((uint8_t)!on);
	gap_discoverable_control((uint8_t)(on ? 0 : disc));
	if (!MAINT)
		gap_advertisements_enable((int)!on);
}

static void connect_reply(uint32_t status, uint32_t enc)
{
	char a[18];

	if (cn.replied)
		return;
	cn.replied = 1;
	log_bare("@@BT connect rc=%02lx peer=%s enc=%lu ms=%lu", UL(status), addr_text(a, cn.addr, 1),
		 UL(enc), UL(ms_since(cn.t0)));
	if (enc)
		log_printf("bt: connect: the unit is %s",
			   gap_get_role((hci_con_handle_t)cn.handle) == HCI_ROLE_MASTER ? "central" : "peripheral");
	if (!enc || !cn.keep_quiet)
		connect_quiet(0);
	if (!enc)
		cn.active = 0;
}

/* M6.4: the SDP channel that holds a Linux peer's side of the link (its
 * kernel ends a link without a channel 2 s after its setup); nothing is
 * sent on it */
static void hold_handler(uint8_t type, uint16_t ch, uint8_t *p, uint16_t n)
{
	(void)ch;
	if (type != HCI_EVENT_PACKET || n < 3)
		return;
	if (hci_event_packet_get_type(p) == L2CAP_EVENT_CHANNEL_OPENED) {
		log_printf("bt: connect: SDP channel to hold the link: status %02x",
			   l2cap_event_channel_opened_get_status(p));
		if (l2cap_event_channel_opened_get_status(p))
			cn.hold_cid = 0;
	} else if (hci_event_packet_get_type(p) == L2CAP_EVENT_CHANNEL_CLOSED) {
		log_printf("bt: connect: SDP channel closed");
		cn.hold_cid = 0;
	}
}

static void hold_open(void)
{
	bd_addr_t a;
	uint8_t r;

	reverse6(a, cn.addr);
	r = l2cap_create_channel(hold_handler, a, BLUETOOTH_PSM_SDP, 48, &cn.hold_cid);
	if (r) {
		cn.hold_cid = 0;
		log_printf("bt: connect: no SDP channel to hold the link (%02x)", r);
	}
}

/* M6.4: the test sink. A channel on BT_SINK_PSM is taken only from BT
 * CONNECT's peer while that connect runs with SINK, one at a time; each SDU
 * is counted and dropped, its first 4 bytes a sequence number (little
 * endian; a gap counts as missing SDUs). At the close "@@BT sink sdus=
 * bytes= missing= ms=<first to last SDU> bps= end=<closed>" */
static void sink_report(const char *why)
{
	uint32_t ms = (uint32_t)((sk.t1 - sk.t0) / 1000U);

	log_bare("@@BT sink sdus=%lu bytes=%lu missing=%lu ms=%lu bps=%lu end=%s", UL(sk.sdus), UL(sk.bytes),
		 UL(sk.missing), UL(ms), UL(ms ? (uint32_t)((uint64_t)sk.bytes * 1000U / ms) : 0), why);
}

static void sink_handler(uint8_t type, uint16_t ch, uint8_t *p, uint16_t n)
{
	bd_addr_t a;
	uint8_t peer[6];
	uint32_t seq;
	uint16_t cid;

	if (type == L2CAP_DATA_PACKET) {
		if (!sk.open || ch != sk.cid)
			return;
		sk.t1 = uptime_us();
		if (!sk.sdus++)
			sk.t0 = sk.t1;
		sk.bytes += n;
		if (n >= 4) {
			seq = little_endian_read_32(p, 0);
			if (sk.sdus > 1 && seq > sk.next)	/* a gap; a repeat or a step back: none */
				sk.missing += seq - sk.next;
			sk.next = seq + 1U;
		}
		return;
	}
	if (type != HCI_EVENT_PACKET || n < 3)
		return;
	switch (hci_event_packet_get_type(p)) {
	case L2CAP_EVENT_INCOMING_CONNECTION:
		l2cap_event_incoming_connection_get_address(p, a);
		reverse6(peer, a);
		cid = l2cap_event_incoming_connection_get_local_cid(p);
		if (cn.active && cn.replied && cn.sink && !sk.open && !memcmp(peer, cn.addr, 6)) {
			l2cap_accept_connection(cid);
		} else {
			log_printf("bt: sink: channel refused (not BT CONNECT's SINK peer, or one is open)");
			l2cap_decline_connection(cid);
		}
		break;
	case L2CAP_EVENT_CHANNEL_OPENED:
		if (l2cap_event_channel_opened_get_status(p))
			break;
		sk.sdus = sk.bytes = sk.missing = sk.next = 0;
		sk.t0 = sk.t1 = 0;
		sk.open = 1;
		sk.cid = l2cap_event_channel_opened_get_local_cid(p);
		sk.log_ms = uptime_ms() + BT_ECHO_LOG_MS;
		log_printf("bt: sink: channel open, MTU %u out", l2cap_event_channel_opened_get_remote_mtu(p));
		break;
	case L2CAP_EVENT_CHANNEL_CLOSED:
		if (sk.open && l2cap_event_channel_closed_get_local_cid(p) == sk.cid) {
			sk.open = 0;
			sink_report("closed");
		}
		break;
	default:
		break;
	}
}

/* connection events of the peer BT CONNECT asked for */
static void connect_event(const uint8_t *p, uint32_t n)
{
	if (!cn.active)
		return;
	switch (p[0]) {
	case HCI_EVENT_ROLE_CHANGE:		/* status, addr, role */
		if (n >= 10 && !memcmp(p + 3, cn.addr, 6))
			log_printf("bt: connect: role change %02x, the unit %s", p[2],
				   p[9] == HCI_ROLE_MASTER ? "central" : "peripheral");
		break;
	case HCI_EVENT_CONNECTION_COMPLETE:	/* status, handle, addr, type */
		if (n < 13 || memcmp(p + 5, cn.addr, 6))
			break;
		if (p[2]) {
			connect_reply(p[2], 0);
			break;
		}
		cn.handle = rd16le(p + 3) & 0xFFFU;
		cn.have_handle = 1;
		/* authentication with the stored key, then encryption */
		gap_request_security_level((hci_con_handle_t)cn.handle, LEVEL_2);
		break;
	case HCI_EVENT_AUTHENTICATION_COMPLETE_EVENT:	/* status, handle */
		if (n >= 5 && cn.have_handle && (rd16le(p + 3) & 0xFFFU) == cn.handle && p[2]) {
			connect_reply(p[2], 0);
			gap_disconnect((hci_con_handle_t)cn.handle);
		}
		break;
	case HCI_EVENT_ENCRYPTION_CHANGE:	/* status, handle, on */
		if (n < 6 || !cn.have_handle || (rd16le(p + 3) & 0xFFFU) != cn.handle)
			break;
		if (!p[2] && p[5]) {
			connect_reply(0, 1);
			cn.echo_ms = uptime_ms() + BT_CONNECT_ECHO_MS;
			if (cn.hold && !cn.hold_cid)
				hold_open();
		} else {
			connect_reply(p[2] ? p[2] : 0xFF, 0);
			gap_disconnect((hci_con_handle_t)cn.handle);
		}
		break;
	case HCI_EVENT_DISCONNECTION_COMPLETE:	/* status, handle, reason */
		if (n >= 6 && !p[2] && cn.have_handle && (rd16le(p + 3) & 0xFFFU) == cn.handle) {
			connect_reply(p[5], 0);
			cn.active = 0;
			connect_quiet(0);	/* QUIET: back with the link's end */
			log_printf("bt: connect: link down (reason %02x)", p[5]);
		}
		break;
	default:
		break;
	}
}

/* HCI Create_Connection through BTstack (hci.c tracks it as an outgoing
 * connection; gap_connect is LE central only): page scan repetition R1,
 * role switch allowed unless NOSWITCH (M6.4: the unit stays central); when
 * the command slot is busy, from the next tick */
static void connect_create(void)
{
	bd_addr_t a;
	uint8_t r;

	cn.create_due = !hci_can_send_command_packet_now();
	if (cn.create_due)
		return;
	reverse6(a, cn.addr);
	r = hci_send_cmd(&hci_create_connection, a, hci_usable_acl_packet_types(), 1, 0, 0, !cn.noswitch);
	if (r)
		connect_reply(r, 0);
}

static void connect_tick(uint32_t now)
{
	uint8_t data[4] = { 'K', 'E', 'E', 'P' };

	if (cn.create_due && (int32_t)(now - cn.create_ms) >= 0)
		connect_create();
	if (!cn.replied) {
		if (ms_since(cn.t0) >= BT_CONNECT_WAIT_MS) {
			connect_reply(0xFF, 0);	/* no result in time */
			if (cn.have_handle)
				gap_disconnect((hci_con_handle_t)cn.handle);
		}
		return;
	}
	if (sk.open && (int32_t)(now - sk.log_ms) >= 0) {
		sk.log_ms += BT_ECHO_LOG_MS;
		log_printf("bt: sink: %lu SDUs, %lu bytes, %lu missing", UL(sk.sdus), UL(sk.bytes), UL(sk.missing));
	}
	/* a flood keeps the link busy, and so does A2DP signalling on it (S4w: music with the unit as
	 * master, a NOSWITCH link to a Linux peer); the window starts again after them */
	if (ef.active || sk.open || (av.state != AV_OFF && av.handle == cn.handle)) {
		cn.end_ms = now + BT_CONNECT_KEEP_S * 1000U;
		cn.echo_ms = now + BT_CONNECT_ECHO_MS;
		return;
	}
	if ((int32_t)(now - cn.end_ms) >= 0) {
		log_printf("bt: connect: %u s over, disconnecting", BT_CONNECT_KEEP_S);
		cn.active = 0;
		connect_quiet(0);
		gap_disconnect((hci_con_handle_t)cn.handle);
		return;
	}
	if ((int32_t)(now - cn.echo_ms) >= 0) {
		cn.echo_ms = now + BT_CONNECT_ECHO_MS;
		l2cap_send_echo_request((hci_con_handle_t)cn.handle, data, sizeof(data));
	}
}

/* aa:bb:cc:dd:ee:ff, then the end or spaces (skipped) */
static uint32_t parse_addr(const char **sp, uint8_t a[6])
{
	const char *s = *sp;
	uint32_t i;
	int hi, lo;

	for (i = 0; i < 6; i++) {
		hi = hexval(s[0]);
		lo = hi < 0 ? -1 : hexval(s[1]);
		if (lo < 0 || (i < 5 ? s[2] != ':' : (s[2] != 0 && s[2] != ' ')))
			return 0;
		a[5 - i] = (uint8_t)(hi << 4 | lo);
		s += i < 5 ? 3 : 2;
	}
	while (*s == ' ')
		s++;
	*sp = s;
	return 1;
}

static void do_connect(const char *s)
{
	const struct bt_link *l;
	uint8_t a[6];
	char t[18];
	uint32_t i, have = 0, noswitch = 0, hold = 0, sink = 0, quiet = 0;

	/* parsed into locals first: a refused second connect must not change
	 * the address a connect in progress matches its Connection Complete by */
	if (*s && s[1] && s[2] == ':') {
		if (!parse_addr(&s, a)) {
			log_bare("@@ERR args BT");
			return;
		}
		have = 1;
	}
	for (;;) {
		if (word(&s, "NOSWITCH"))
			noswitch = 1;
		else if (word(&s, "HOLD"))
			hold = 1;
		else if (word(&s, "SINK"))
			sink = 1;
		else if (word(&s, "QUIET"))
			quiet = 1;
		else
			break;
	}
	if (*s) {
		log_bare("@@ERR args BT");
		return;
	}
	if (state != BT_ST_ON) {
		log_bare("@@ERR bt off");
		return;
	}
	for (i = 0; i < BT_PORT_LINKS; i++)
		if ((l = bt_port_link(i)) != 0 && !l->le) {
			log_bare("@@ERR bt link");
			return;
		}
	if (cn.active || rp.state == RP_PAGING || rp.pending) {
		log_bare("@@ERR bt busy");
		return;
	}
	if (have)
		memcpy(cn.addr, a, sizeof(a));
	else if (!bt_port_last_peer(cn.addr)) {
		log_bare("@@ERR bt nokey");
		return;
	}
	cn.active = 1;
	cn.replied = cn.have_handle = 0;
	cn.noswitch = noswitch;
	cn.hold = hold;
	cn.hold_cid = 0;
	cn.sink = sink;
	cn.keep_quiet = quiet;
	if (sink && !sk.reg) {		/* kept registered; channels refused unless a SINK connect runs */
		sk.reg = l2cap_register_service(sink_handler, BT_SINK_PSM, BT_SINK_MTU, LEVEL_0) == 0;
		if (!sk.reg)
			log_printf("bt: sink: PSM %04x not registered", BT_SINK_PSM);
	}
	cn.t0 = uptime_us();
	cn.end_ms = uptime_ms() + BT_CONNECT_KEEP_S * 1000U;
	log_printf("bt: connect to %s%s%s%s (page scan and advertising off %s)", addr_text(t, cn.addr, 1),
		   noswitch ? ", no role switch" : "", hold ? ", SDP channel held" : "",
		   sink ? ", sink on PSM 1001" : "", quiet ? "until the link ends" : "meanwhile");
	/* scans off first; BTstack sends those commands from its own run, so
	 * Create_Connection follows from the tick, at least 100 ms later */
	connect_quiet(1);
	cn.create_ms = uptime_ms() + 100U;
	cn.create_due = 1;
}

/* ---- BT ECHO: an L2CAP echo flood on BT CONNECT's link (plan 20 M6.4) -------------------------- */

/* The unit sends echo requests of size bytes, win at a time, each next one
 * as soon as an answer comes (a Linux peer answers with the same data, so
 * both directions carry size bytes; BTstack answers with none). Answers
 * come in order: each one counted by the port is the oldest one out. One
 * line at the end: "@@BT echo n= sent= ok= lost= size= win= ms= bps= rtt_min=
 * rtt_avg= rtt_max= over50= over100= end=" (bytes a second each way, round
 * trips in us from the send to the main loop seeing the answer). */
static void echo_end(const char *why)
{
	uint32_t ms = ms_since(ef.t0);

	ef.active = 0;
	log_bare("@@BT echo n=%lu sent=%lu ok=%lu lost=%lu size=%lu win=%lu ms=%lu bps=%lu rtt_min=%lu "
		 "rtt_avg=%lu rtt_max=%lu over50=%lu over100=%lu end=%s", UL(ef.n), UL(ef.sent), UL(ef.ok),
		 UL(ef.lost), UL(ef.size), UL(ef.win), UL(ms),
		 UL(ms ? (uint32_t)((uint64_t)ef.ok * ef.size * 1000U / ms) : 0),
		 UL(ef.ok ? ef.rtt_min : 0), UL(ef.ok ? (uint32_t)(ef.rtt_sum / ef.ok) : 0), UL(ef.rtt_max),
		 UL(ef.over50), UL(ef.over100), why);
}

/* main loop hook: answers, losses, the next requests */
static void echo_poll(void)
{
	uint64_t now;
	uint32_t e, rtt;

	if (!ef.active)
		return;
	if (state != BT_ST_ON || !cn.active || !cn.have_handle) {
		echo_end("link");
		return;
	}
	now = uptime_us();
	e = bt_port_echoes();
	for (; ef.seen != e; ef.seen++) {
		if (!ef.out)
			continue;	/* not ours */
		rtt = (uint32_t)(now - ef.sent_us[ef.first]);
		ef.first = (ef.first + 1U) % BT_ECHO_WIN;
		ef.out--;
		ef.ok++;
		ef.rtt_sum += rtt;
		if (rtt < ef.rtt_min)
			ef.rtt_min = rtt;
		if (rtt > ef.rtt_max)
			ef.rtt_max = rtt;
		ef.over50 += rtt > 50000U;
		ef.over100 += rtt > 100000U;
	}
	if (ef.out && now - ef.sent_us[ef.first] >= BT_ECHO_LOST_MS * 1000ULL) {
		ef.first = (ef.first + 1U) % BT_ECHO_WIN;
		ef.out--;
		ef.lost++;
	}
	while (ef.out < ef.win && ef.sent < ef.n &&
	       !l2cap_send_echo_request((hci_con_handle_t)cn.handle, (uint8_t *)(uintptr_t)echo_pad,
					(uint16_t)ef.size)) {
		ef.sent_us[(ef.first + ef.out) % BT_ECHO_WIN] = now;
		ef.out++;
		ef.sent++;
	}
	if (ef.sent == ef.n && !ef.out) {
		echo_end("done");
		return;
	}
	if ((int32_t)(uptime_ms() - ef.log_ms) >= 0) {
		ef.log_ms += BT_ECHO_LOG_MS;
		log_printf("bt: echo: %lu of %lu answered, %lu lost, %lu out", UL(ef.ok), UL(ef.n), UL(ef.lost),
			   UL(ef.out));
	}
}

/* a decimal number of at most 6 digits, then the end or spaces (skipped) */
static int next_num(const char **sp, uint32_t *v)
{
	const char *s = *sp;
	uint32_t n = 0, k = 0;

	while (*s >= '0' && *s <= '9' && k < 6) {
		n = n * 10U + (uint32_t)(*s++ - '0');
		k++;
	}
	if (!k || (*s && *s != ' '))
		return 0;
	while (*s == ' ')
		s++;
	*sp = s;
	*v = n;
	return 1;
}

/* BT ECHO <n> <size> [win] | BT ECHO STOP */
static void do_echo(const char *s)
{
	const char *t = s;
	uint32_t n, size, win = 1;

	if (word(&t, "STOP") && !*t) {
		if (ef.active)
			echo_end("stopped");
		else
			log_bare("@@ERR bt noecho");
		return;
	}
	if (!next_num(&s, &n) || !next_num(&s, &size) || (*s && !next_num(&s, &win)) || *s || !n ||
	    n > BT_ECHO_N_MAX || size > BT_ECHO_MAX || !win || win > BT_ECHO_WIN) {
		log_bare("@@ERR args BT");
		return;
	}
	if (state != BT_ST_ON || !cn.active || !cn.replied || !cn.have_handle) {
		log_bare("@@ERR bt nolink");
		return;
	}
	if (ef.active) {
		log_bare("@@ERR bt busy");
		return;
	}
	memset(&ef, 0, sizeof(ef));
	ef.n = n;
	ef.size = size;
	ef.win = win;
	ef.seen = bt_port_echoes();
	ef.rtt_min = 0xFFFFFFFFU;
	ef.t0 = uptime_us();
	ef.log_ms = uptime_ms() + BT_ECHO_LOG_MS;
	ef.active = 1;
	log_printf("bt: echo: %lu requests of %lu bytes, %lu at once", UL(n), UL(size), UL(win));
}

/* ---- housekeeping ---------------------------------------------------------------------------- */

static uint32_t classic_links(void)
{
	const struct bt_link *l;
	uint32_t i, n = 0;

	for (i = 0; i < BT_PORT_LINKS; i++)
		if ((l = bt_port_link(i)) != 0 && !l->le)
			n++;
	return n;
}

/* BBLib2 refuses Write_Scan_Enable while a classic link is up (0x0D, unit
 * 2026-11-13: the stock host's "single connect"). BTstack does not look at
 * the status and never sends the change again, so after the last classic
 * link the controller kept page scan off (after BT CONNECT) or inquiry scan
 * on (after a pairing turned discoverable off). Written again here, once,
 * with the value BTstack holds: connectable, plus discoverable by the rule. */
static void rescan(void)
{
	uint32_t c = classic_links(), d = bt_port_classic_downs(), v;

	if (d != seen_downs)		/* a classic link went down since the last tick */
		rescan_due = 1;
	seen_downs = d;
	if (!rescan_due || c || cn.quiet || state != BT_ST_ON || !hci_can_send_command_packet_now())
		return;
	rescan_due = 0;
	v = 2U | (disc ? 1U : 0U);
	hci_send_cmd(&hci_write_scan_enable, (uint8_t)v);
	log_printf("bt: scan state written again after the last classic link (%lu)", UL(v));
}

/* ---- D7: reconnect at power on (stage 5) -------------------------------------------------------- */

/* Pages the last phone (bt_port_last_peer) with page scan left on, as the
 * stock does (its log: "write scan enable:3" before the page). 0 started;
 * 0x0C not now (radio off, pairing mode, BT CONNECT, paging, a classic link,
 * auto connect off); 0x02 no stored phone. */
static uint8_t recon_start(const char *why)
{
	char t[18];

	if (MAINT || state != BT_ST_ON || pairing || cn.active || rp.state == RP_PAGING ||
	    rp.pending || classic_links() || !settings_get()->auto_connect)
		return ERROR_CODE_COMMAND_DISALLOWED;	/* the helper: no D7, no A2DP (plan 14) */
	if (!bt_port_last_peer(rp.addr) || bt_port_is_update_host(rp.addr))
		return ERROR_CODE_UNKNOWN_CONNECTION_IDENTIFIER;	/* never the update host (R8) */
	rp.search = 0;
	rp.state = RP_PAGING;
	rp.pages = rp.cancel_due = rp.cancelled = rp.incoming = rp.retried = 0;
	rp.t0_ms = uptime_ms();
	rp.until_ms = rp.t0_ms + BT_RECON_MS;
	rp.next_ms = rp.t0_ms + BT_RECON_FIRST_MS;
	log_printf("bt: reconnect: paging %s for %u s (%s)", addr_text(t, rp.addr, 1), BT_RECON_MS / 1000U, why);
	return 0;
}

/* pairing mode, BT DISCONNECT, BT FORGET, auto connect off: no more pages (a page under way
 * is cancelled) */
static void recon_stop(const char *why)
{
	if (rp.state != RP_PAGING)
		return;
	rp.state = RP_OFF;
	rp.cancel_due = rp.pending;
	log_printf("bt: reconnect: stopped (%s)", why);
}

/* when the next page may go: D7 BT_RECON_GAP_MS after the last one ended, the search
 * BT_SEARCH_EVERY_MS after the last one went out (at once if that is past) */
static void recon_next(uint32_t now)
{
	rp.next_ms = rp.search ? rp.sent_ms + BT_SEARCH_EVERY_MS : now + BT_RECON_GAP_MS;
}

/* Plan 23: an encrypted classic link to a went down with reason r (encrypted: a link our
 * search made that fails before encryption never starts another search). A timeout of
 * the last phone (not the update host, its key stored) with auto connect on starts the
 * search; the first page BT_SEARCH_FIRST_MS later. Not while D7 pages or in pairing mode */
static void recon_search(const uint8_t a[6], uint8_t r)
{
	uint8_t last[6];
	char t[18];

	if (r != ERROR_CODE_CONNECTION_TIMEOUT && r != ERROR_CODE_LMP_RESPONSE_TIMEOUT_LL_RESPONSE_TIMEOUT)
		return;			/* 13, 15, 16, ...: the phone or we ended it on purpose */
	if (MAINT || state != BT_ST_ON || pairing || cn.active || rp.state == RP_PAGING || rp.pending ||
	    !settings_get()->auto_connect)
		return;
	if (!bt_port_last_peer(last) || memcmp(last, a, 6) || bt_port_is_update_host(a))
		return;
	memcpy(rp.addr, a, 6);
	rp.search = 1;
	rp.state = RP_PAGING;
	rp.pages = rp.cancel_due = rp.cancelled = rp.incoming = rp.retried = 0;
	rp.t0_ms = uptime_ms();
	rp.until_ms = rp.t0_ms + BT_SEARCH_MS;
	rp.next_ms = rp.t0_ms + BT_SEARCH_FIRST_MS;
	log_printf("bt: reconnect: %s out of range (%02x): one page every %u s for %u min",
		   addr_text(t, a, 1), r, BT_SEARCH_EVERY_MS / 1000U, BT_SEARCH_MS / 60000U);
}

/* A link our page made failed before encryption (st: the HCI status or
 * disconnect reason, 0xFF for the timeout). Authentication Failure (05) and
 * PIN or Key Missing (06) mean the phone does not take the stored key: D7
 * ends. Any other reason (not encrypted in time, the link down, another
 * Encryption Change status) is taken for a phone that was not ready, as on
 * unit 1 (step 5.3: our page met the phone while its Bluetooth was still
 * starting): one more window of BT_RECON_MS pages, once per start (the
 * search, plan 23: its own window goes on, once per search). The next page
 * waits for the old link to be gone (recon_tick). */
static void recon_again(const char *why, uint8_t st)
{
	rp.state = RP_FAILED;
	if (rp.retried || st == ERROR_CODE_AUTHENTICATION_FAILURE || st == ERROR_CODE_PIN_OR_KEY_MISSING)
		return;
	rp.retried = 1;
	rp.state = RP_PAGING;
	rp.cancel_due = rp.cancelled = 0;
	recon_next(uptime_ms());
	if (rp.search) {
		log_printf("bt: reconnect: searching on (%s)", why);
		return;
	}
	rp.until_ms = uptime_ms() + BT_RECON_MS;
	log_printf("bt: reconnect: trying again for %u s (%s)", BT_RECON_MS / 1000U, why);
}

static void recon_fail(const char *why, uint8_t st)
{
	rp.a2dp_ms = 0;
	connect_quiet(0);
	log_printf("bt: reconnect: %s (%02x), link dropped", why, st);
	gap_disconnect((hci_con_handle_t)rp.handle);
	recon_again(why, st);
}

/* bt_upd.c: an update link opened on classic link h (plan 25 finding 10) */
void bt_host_update_link(uint32_t h)
{
	if (rp.first && h == rp.first_handle)
		rp.first_upd = 1;
}

/* Plan 25 finding 10 (2026-11-20): a classic link that came in first stopped the pages, carried
 * an update link (the app's check after an app update restart, update.py's after a PC update)
 * and went down (reason r) without A2DP on it: the last phone is paged again as at a radio start,
 * so its music link comes back (before, nobody opened it). Only after an update link: a phone
 * that connects first and ends its own link stays unpaged (plan 23); not after a link that
 * carried A2DP, nor where recon_start refuses (pairing mode, another classic link, auto connect
 * off, ...) */
static void recon_resume(uint8_t r)
{
	uint8_t e;

	log_printf("bt: reconnect: the link that came first went down without A2DP (%02x)", r);
	e = recon_start("again");
	if (e)
		log_printf("bt: reconnect: no pages (%02x)", e);
}

/* the slot of a classic link in rp.up (BT_PORT_LINKS: not there) */
static uint32_t recon_link_find(uint32_t h)
{
	uint32_t i;

	for (i = 0; i < BT_PORT_LINKS; i++)
		if (rp.up[i].used && rp.up[i].handle == h)
			break;
	return i;
}

/* a classic link came up: its peer, for the search when it times out (plan 23) */
static void recon_link(uint32_t h, const uint8_t a[6])
{
	uint32_t i = recon_link_find(h);

	if (i == BT_PORT_LINKS)
		for (i = 0; i < BT_PORT_LINKS && rp.up[i].used; i++)
			;
	if (i == BT_PORT_LINKS)
		return;
	rp.up[i].used = 1;
	rp.up[i].handle = h;
	rp.up[i].enc = 0;
	memcpy(rp.up[i].addr, a, 6);
}

/* HCI events: the page's result, a phone that connects first, security of our link */
static void recon_event(const uint8_t *p, uint32_t n)
{
	uint32_t now = uptime_ms(), in, i;
	char t[18];

	switch (p[0]) {
	case HCI_EVENT_COMMAND_STATUS:		/* status, ncmd, opcode */
		/* a page refused at once (BBLib2's status, or the port's for a
		 * refused send) gets no Connection Complete in BTstack
		 * (hci.c:3599-3625): the next page after the usual wait */
		if (n >= 6 && p[2] && rd16le(p + 4) == 0x0405U && rp.pending) {
			rp.pending = 0;
			rp.cancel_due = 0;
			recon_next(now);
			log_printf("bt: reconnect: page %lu refused (%02x)", UL(rp.pages), p[2]);
		}
		break;
	case HCI_EVENT_CONNECTION_REQUEST:	/* addr, class, link type */
		if (n >= 12 && p[11] == HCI_LINK_TYPE_ACL) {
			rp.incoming = 1;
			memcpy(rp.in_addr, p + 2, 6);
		}
		break;
	case HCI_EVENT_CONNECTION_COMPLETE:	/* status, handle, addr, type */
		if (n < 13 || p[11] != HCI_LINK_TYPE_ACL)
			break;
		if (!p[2])
			recon_link(rd16le(p + 3) & 0xFFFU, p + 5);
		in = rp.incoming && !memcmp(p + 5, rp.in_addr, 6);
		rp.incoming = 0;
		if (in) {
			if (p[2])
				break;
			/* someone connected to us: a page under way is cancelled; if
			 * it was the paged phone, BTstack drops the page's result after
			 * the collision (hci.c:4754-4760), so the page is forgotten */
			if (rp.pending) {
				rp.cancel_due = 1;
				if (!memcmp(p + 5, rp.addr, 6))
					rp.pending = 0;
			}
			if (rp.state == RP_PAGING) {
				rp.state = memcmp(p + 5, rp.addr, 6) ? RP_OFF : RP_DONE;
				rp.first = 1;
				rp.first_handle = (uint16_t)(rd16le(p + 3) & 0xFFFU);
				rp.first_upd = rp.first_av = 0;
				log_printf("bt: reconnect: %s connected first, paging stopped",
					   rp.state == RP_DONE ? "the phone" : addr_text(t, p + 5, 1));
			}
			break;
		}
		if (!rp.pending || memcmp(p + 5, rp.addr, 6))
			break;
		rp.pending = 0;
		rp.cancel_due = 0;
		if (p[2]) {
			log_printf("bt: reconnect: page %lu: no answer (%02x)", UL(rp.pages), p[2]);
			recon_next(now);
			break;
		}
		if (rp.state != RP_PAGING) {	/* stopped meanwhile (pairing mode, BT DISCONNECT, ...) */
			log_printf("bt: reconnect: page %lu answered after the stop, link dropped", UL(rp.pages));
			gap_disconnect((hci_con_handle_t)(rd16le(p + 3) & 0xFFFU));
			break;
		}
		/* our page made the link: advertising and scans off until it is
		 * encrypted ("single connect", as the stock host between Connection
		 * Complete and Authentication_Requested; BT CONNECT, H1; BBLib2
		 * refuses the scan change with 0x0D while the link is up, so page
		 * scan in fact stays on), then the stored key on the next main loop
		 * pass (recon_sec, finding 5) */
		rp.state = RP_DONE;
		rp.handle = rd16le(p + 3) & 0xFFFU;
		rp.have_handle = 1;
		rp.enc = 0;
		rp.link_ms = now;
		rp.sec_due = 1;
		connect_quiet(1);
		log_printf("bt: reconnect: page %lu answered, link up after %lu ms", UL(rp.pages),
			   UL(now - rp.t0_ms));
		break;
	case HCI_EVENT_AUTHENTICATION_COMPLETE_EVENT:	/* status, handle */
		if (n >= 5 && rp.have_handle && !rp.enc && rp.state == RP_DONE &&
		    (rd16le(p + 3) & 0xFFFU) == rp.handle && p[2]) {
			rp.retried = 1;		/* the phone forgot the bond: no more pages */
			recon_fail("the stored key failed", p[2]);
		}
		break;
	case HCI_EVENT_ENCRYPTION_CHANGE:	/* status, handle, on */
		if (n >= 6 && !p[2] && p[5] && (i = recon_link_find(rd16le(p + 3) & 0xFFFU)) < BT_PORT_LINKS)
			rp.up[i].enc = 1;
		if (n < 6 || !rp.have_handle || rp.enc || rp.state != RP_DONE ||
		    (rd16le(p + 3) & 0xFFFU) != rp.handle)
			break;
		if (p[2] || !p[5]) {
			recon_fail("not encrypted", p[2]);
			break;
		}
		rp.enc = 1;
		connect_quiet(0);
		rp.a2dp_ms = (now + BT_RECON_A2DP_MS) | 1U;
		log_printf("bt: reconnect: link encrypted after %lu ms", UL(now - rp.t0_ms));
		break;
	case HCI_EVENT_DISCONNECTION_COMPLETE:	/* status, handle, reason */
		if (n >= 6 && !p[2] && rp.have_handle && (rd16le(p + 3) & 0xFFFU) == rp.handle) {
			in = !rp.enc && rp.state == RP_DONE;
			if (in)
				log_printf("bt: reconnect: link down before encryption (%02x)", p[5]);
			rp.have_handle = rp.sec_due = rp.a2dp_ms = 0;
			connect_quiet(0);
			if (in)
				recon_again("link down before encryption", p[5]);
		}
		if (n >= 6 && !p[2] && (i = recon_link_find(rd16le(p + 3) & 0xFFFU)) < BT_PORT_LINKS) {
			rp.up[i].used = 0;
			if (rp.up[i].enc)
				recon_search(rp.up[i].addr, p[5]);
		}
		if (n >= 6 && !p[2] && rp.first && (rd16le(p + 3) & 0xFFFU) == rp.first_handle) {
			rp.first = 0;
			if (rp.first_upd && !rp.first_av)
				recon_resume(p[5]);
		}
		break;
	default:
		break;
	}
}

/* No A2DP signalling from the phone BT_RECON_A2DP_MS after encryption: the
 * unit opens it. The stock phone opened it itself 0.9 s after encryption
 * (and configured the stream); a phone that got no page from its own side
 * may open nothing (stage 4.5). BTstack's sink then discovers the phone's
 * endpoint, configures SBC (44.1 kHz preferred, bitpool 2..53 within the
 * phone's) and opens the stream; the phone's player starts it. */
static void recon_a2dp(void)
{
	bd_addr_t a;
	uint16_t cid = 0;
	uint8_t r;

	if (av.state != AV_OFF || !rp.have_handle)
		return;
	reverse6(a, rp.addr);
	if (avdtp_get_connection_for_bd_addr(a)) {	/* the phone's is on its way */
		log_printf("bt: reconnect: A2DP opened by the phone");
		return;
	}
	r = a2dp_sink_establish_stream(a, &cid);
	log_printf("bt: reconnect: no A2DP from the phone in %u ms, the unit opens it (%02x)",
		   BT_RECON_A2DP_MS, r);
}

/* Plan 25 finding 5 (2026-11-20): the security of the link our page made is asked for on the main
 * loop pass after its Connection Complete (host_loop). On the next 250 ms tick it came 0..250 ms
 * late, and a phone whose own secure RFCOMM connect was under way (the app's update link check
 * after a restart) asked first, about 140 ms after the link: its authentication passed, but BBLib2
 * left its Set_Connection_Encryption unanswered until the LMP response timeout (30 s, 0x22) */
static void recon_sec(void)
{
	if (state != BT_ST_ON || !rp.sec_due || !rp.have_handle)
		return;
	rp.sec_due = 0;
	gap_request_security_level((hci_con_handle_t)rp.handle, LEVEL_2);
}

static void recon_tick(uint32_t now)
{
	bd_addr_t a;

	if (state != BT_ST_ON)
		return;
	if (rp.cancel_due && hci_can_send_command_packet_now()) {
		rp.cancel_due = 0;
		rp.cancelled = 1;
		reverse6(a, rp.addr);
		hci_send_cmd(&hci_create_connection_cancel, a);
	}
	if (rp.have_handle && !rp.enc && rp.state == RP_DONE && now - rp.link_ms >= BT_CONNECT_WAIT_MS)
		recon_fail("not encrypted in time", 0xFF);
	if (rp.a2dp_ms && (int32_t)(now - rp.a2dp_ms) >= 0) {
		rp.a2dp_ms = 0;
		recon_a2dp();
	}
	if (rp.state == RP_PAGING && !settings_get()->auto_connect)
		recon_stop("auto connect off");
	if (rp.state != RP_PAGING)
		return;
	if ((int32_t)(now - rp.until_ms) >= 0) {
		/* a page still under way is cancelled; its result (or 3 s) ends it */
		if (rp.pending && now - rp.until_ms < 3000U) {
			if (!rp.cancelled)
				rp.cancel_due = 1;
			return;
		}
		rp.state = RP_FAILED;
		rp.pending = 0;
		log_printf("bt: reconnect: no answer in %u s (%lu pages); the phone can still connect",
			   (rp.search ? BT_SEARCH_MS : BT_RECON_MS) / 1000U, UL(rp.pages));
		return;
	}
	/* a page only if it can end in time: the last one ends before BT_RECON_MS (the search:
	 * BT_SEARCH_MS) */
	if (rp.pending || rp.incoming || (int32_t)(now - rp.next_ms) < 0 ||
	    (int32_t)(rp.until_ms - now) < (int32_t)(BT_PAGE_TIMEOUT * 5U / 8U) || classic_links() ||
	    !hci_can_send_command_packet_now())
		return;
	reverse6(a, rp.addr);
	rp.pages++;
	rp.cancelled = 0;
	rp.sent_ms = now;
	if (hci_send_cmd(&hci_create_connection, a, hci_usable_acl_packet_types(), 1, 0, 0, 1)) {
		log_printf("bt: reconnect: page %lu not sent", UL(rp.pages));
		recon_next(now);
		return;
	}
	rp.pending = 1;
}

/* the stream's first bad input frame, once (never from the media handler) */
static void bad_in_line(void)
{
	const struct a2dp_bad_in *b = &sink.st.bad_in;

	av.bad_logged = 1;
	log_printf("bt: a2dp: bad input frame (%s): seq %lu, frame %lu of %lu, packet %lu bytes, "
		   "header %02x %02x %02x %02x (%lu bytes), length %lu, rate %lu", a2dp_bad_name(b->why),
		   UL(b->seq), UL(b->index), UL(b->frames), UL(b->len), b->hdr[0], b->hdr[1], b->hdr[2],
		   b->hdr[3], UL(b->nhdr), UL(b->flen), UL(b->frate));
}

static void tick(int id, void *arg)
{
	uint32_t now = uptime_ms();

	(void)id;
	(void)arg;
	if (boot_start && (int32_t)(now - boot_at_ms) >= 0 && state == BT_ST_OFF &&
	    !bt_radio_on() && !audio_busy()) {
		boot_start = 0;
		host_start("boot", 0);
	}
	if (state == BT_ST_STARTING && (int32_t)(now - start_until_ms) >= 0) {
		log_printf("bt: BTstack not working after %u ms (state %u)", BT_START_MS,
			   (unsigned)hci_get_state());
		host_down("start timeout", 0);
	}
	if (host_running() && state != BT_ST_STOPPING && bt_port_keys_broken()) {
		host_down("key store failed", 0);
		return;
	}
	if (cn.active)
		connect_tick(now);
	if (state == BT_ST_ON)
		rescan();
	recon_tick(now);
	rc_tick(now);
	av_delay_tick();
	if (sink.st.bad_in.why && !av.bad_logged)
		bad_in_line();
	if (av.hold && av.hold_ms && sink.state == A2DP_CLOSED && (int32_t)(now - av.hold_ms) >= 0) {
		av.hold = 0;
		av.hold_ms = 0;
		media_hold(0);
	}
	if (MAINT && !maint_pair_over && now >= BT_MAINT_PAIR_MS) {
		maint_pair_over = 1;
		if (host_running())
			pair_gate();
		log_printf("bt: helper: pairing without a stored key is over (%u min after the boot); "
			   "pairing mode with the clock key held 6 s", BT_MAINT_PAIR_MS / 60000U);
	}
	if (pairing && (int32_t)(now - pair_until_ms) >= 0) {
		pairing = 0;
		pair_gate();
		log_printf("bt: pairing mode over");
		visibility();
	}
}

uint32_t bt_host_pair(uint32_t s, const char *why)
{
	if (!host_running() || state == BT_ST_STOPPING)
		return 0;
	pairing = 1;
	pair_gate();
	pair_until_ms = uptime_ms() + s * 1000U;
	recon_stop("pairing mode");
	log_printf("bt: pairing mode for %lu s (%s)", UL(s), why);
	visibility();
	return 1;
}

/* ---- commands ------------------------------------------------------------------------------- */

static int word(const char **s, const char *w)
{
	const char *p = *s;

	while (*w && (*p == *w || *p == *w - 'A' + 'a')) {
		p++;
		w++;
	}
	if (*w || (*p && *p != ' '))
		return 0;
	while (*p == ' ')
		p++;
	*s = p;
	return 1;
}

static int number(const char *s, uint32_t *v)
{
	uint32_t n = 0, k = 0;

	while (*s >= '0' && *s <= '9' && k < 6) {
		n = n * 10U + (uint32_t)(*s++ - '0');
		k++;
	}
	if (!k || *s)
		return 0;
	*v = n;
	return 1;
}

static const char *state_name(void)
{
	static const char *const names[] = { "off", "raw", "starting", "on", "stopping" };

	if (state == BT_ST_OFF && bt_radio_on())
		return names[BT_ST_RAW];
	return names[state < 5 ? state : 0];
}

/* the absolute volume (0..127): the phone's as BTstack holds it while
 * AVRCP is up, else ours mapped */
static uint32_t rc_volume(void)
{
	const avrcp_connection_t *c = rc_target();

	return c ? c->target_absolute_volume : a2dp_volume_to_avrcp(settings_get()->volume);
}

static void do_status(void)
{
	struct bt_port_stats ps;
	struct bt_key_stats k;
	struct bt_stats hs;
	const struct bt_link *l;
	char b[280], a1[18], a2[18], bank[8];
	uint8_t uh[6];
	uint32_t n, i, left = 0, now = uptime_ms();

	bt_port_get_stats(&ps);
	bt_port_key_stats(&k);
	bt_get_stats(&hs);
	if (k.bank >= 0) {
		count_keys();
		fmt_snprintf(bank, sizeof(bank), "%ld", (long)k.bank);
	} else {
		fmt_snprintf(bank, sizeof(bank), "none");
	}
	if (pairing && (int32_t)(pair_until_ms - now) > 0)
		left = (pair_until_ms - now + 999U) / 1000U;
	n = (uint32_t)fmt_snprintf(b, sizeof(b), "@@BTSTATUS state=%s addr=%s le=%s name=%s "
				   "disc=%lu pair=%lu links=%lu keys=%lu/%lu bank=%s used=%lu ",
				   state_name(), addr_text(a1, bd, have_addrs),
				   addr_text(a2, le, have_addrs), bt_name[0] ? bt_name : BT_NAME,
				   UL(state == BT_ST_ON && disc),
				   UL(left), UL(bt_port_links()), UL(keys_c), UL(keys_l), bank,
				   UL(k.used));
	log_raw(b, n);
	n = (uint32_t)fmt_snprintf(b, sizeof(b), "erases=%lu erasel=%lu shim=%lu nz=%lu nocp=%lu "
				   "acltx=%lu aclrx=%lu a2dp=%s rate=%lu bitpool=%lu avrcp=%s vol=%lu "
				   "recon=%s heap=%lu/%lu ring=%lu/%lu drops=%lu upd=%s uhost=%s\n",
				   UL(k.erases), UL(k.erasel), UL(ps.shim), UL(ps.nz), UL(ps.nocp),
				   UL(ps.acltx), UL(ps.aclrx), av_names[av.state], UL(av.rate),
				   UL(av.bitpool), rc.up ? "up" : "off", UL(rc_volume()),
				   rp.search && rp.state == RP_PAGING ? "search" : rp_names[rp.state],
				   UL(hs.heap_peak), UL(ps.heap_peak),
				   UL(hs.ring_peak), UL(BT_RING_BYTES), UL(hs.ring_drops),
				   bt_upd_state_name(), addr_text(a1, uh, bt_port_update_host(uh)));
	log_raw(b, n);
	if (!bt_host_streaming())	/* waiting for the UART would starve the DAC ring */
		log_flush();
	for (i = 0; i < BT_PORT_LINKS; i++)
		if ((l = bt_port_link(i)) != 0) {
			/* BTstack's role (a BT CONNECT link starts as central; a Role
			 * Change updates it); the port's own guess if BTstack has none */
			hci_role_t r = gap_get_role((hci_con_handle_t)l->handle);
			uint32_t central = r == HCI_ROLE_INVALID ? l->central : r == HCI_ROLE_MASTER;

			log_bare("@@BTLINK handle=%04x type=%s peer=%s role=%s enc=%u", l->handle,
				 l->le ? "le" : "classic", addr_text(a1, l->peer, 1),
				 central ? "central" : "peripheral", l->enc);
		}
	for (i = 0; i < ps.nz_kept; i++)
		log_bare("@@BTNZ op=%04x status=%02x", ps.nz_op[i], ps.nz_status[i]);
}

/* BT HOLD ON|OFF and MUSICDISP CLOCK|ANIM|VIS (plan 21): the saved choice of what the
 * display shows while music streams, and the hold that goes with it: clock and visualiser
 * hold the display (the animations stop; app/vis.c draws over the main page while a
 * stream plays), anim lets the mode run */
void bt_host_music_display(uint32_t v, const char *why)
{
	struct settings n = *settings_get();

	n.music_anim = (uint8_t)v;
	settings_update(&n, why);
	if (v != MUSIC_ANIM) {
		/* holding frees memory and reads no flash: at once, also during a stream */
		if (!av.hold && bt_host_streaming()) {
			av.hold = 1;
			media_hold(1);
		}
	} else if (av.hold && !bt_host_streaming()) {
		/* a hold ends at once only without a stream: ending it builds the animation
		 * index (about 240 ms of flash reads), longer than the DAC ring (46 ms); during
		 * a stream the hold ends as usual after it and the next stream leaves the
		 * display */
		av.hold = 0;
		av.hold_ms = 0;
		media_hold(0);
	}
#if !MAINT
	vis_update();		/* the visualiser starts or stops during a stream */
#endif
}

static void do_forget(void)
{
	uint32_t c = 0, l = 0;

	if (bt_port_links()) {
		log_bare("@@ERR bt link");
		return;
	}
	if (bt_port_keys_broken() || (bt_port_keys_valid() && !bt_port_keys_open())) {
		log_bare("@@ERR bt keys");
		return;
	}
	recon_stop("BT FORGET");	/* no paging of a phone whose key is gone */
	bt_port_forget(&c, &l);		/* nothing to delete while the store is not open */
	if (host_running())
		le_device_db_tlv_configure(bt_port_tlv(), bt_port_tlv_context());
	count_keys();
	log_printf("bt: forget: %lu classic keys and %lu LE bonds deleted", UL(c), UL(l));
	visibility();
	log_bare("@@BT forget keys=%lu/%lu", UL(c), UL(l));
}

/* BT FORGET <addr>: one peer's bond (classic key, LE bonds, the tags naming it); the other
 * links and bonds stay, so only a link of this peer refuses it */
static void do_forget_peer(const uint8_t a[6])
{
	const struct bt_link *l;
	uint32_t c = 0, n = 0, i;
	char t[18];

	for (i = 0; i < BT_PORT_LINKS; i++)
		if ((l = bt_port_link(i)) != 0 && !memcmp(l->peer, a, 6)) {
			log_bare("@@ERR bt link");
			return;
		}
	if (bt_port_keys_broken() || (bt_port_keys_valid() && !bt_port_keys_open())) {
		log_bare("@@ERR bt keys");
		return;
	}
	if (rp.state == RP_PAGING && !memcmp(rp.addr, a, 6))
		recon_stop("BT FORGET");
	bt_port_forget_peer(a, &c, &n);
	if (host_running())
		le_device_db_tlv_configure(bt_port_tlv(), bt_port_tlv_context());
	count_keys();
	log_printf("bt: forget: %s: %lu classic keys and %lu LE bonds deleted", addr_text(t, a, 1), UL(c), UL(n));
	visibility();
	log_bare("@@BT forget peer=%s keys=%lu/%lu", t, UL(c), UL(n));
}

static void do_newaddr(void)
{
	char a1[18], a2[18];
	uint32_t c = 0, l = 0;

	if (bt_radio_on() || host_running()) {
		log_bare("@@ERR bt on");
		return;
	}
	if (!bt_port_keys_open()) {
		log_bare("@@ERR bt keys");
		return;
	}
	if (!ctrl_rng_wait(RNG_WAIT_MS)) {
		log_bare("@@ERR bt entropy");
		return;
	}
	bt_port_forget(&c, &l);
	if (!addr_generate(bd, le) || !bt_port_store_addrs(bd, le)) {
		have_addrs = 0;
		log_bare("@@ERR bt flash");
		return;
	}
	have_addrs = 1;
	bt_hw_set_addr(bd);
	bt_hci_set_le_addr(le);
	count_keys();
	log_printf("bt: new addresses %s, LE %s; %lu keys and %lu bonds deleted",
		   addr_text(a1, bd, 1), addr_text(a2, le, 1), UL(c), UL(l));
	log_bare("@@BT newaddr addr=%s le=%s keys=%lu/%lu", a1, a2, UL(c), UL(l));
}

/* BT ERASEKEYS: the recovery from a damaged key region */
static void do_erasekeys(void)
{
	uint32_t n;

	if (bt_radio_on() || host_running()) {
		log_bare("@@ERR bt on");
		return;
	}
	n = bt_port_keys_erase_all();
	have_addrs = 0;
	keys_c = keys_l = 0;
	ahead_due = 0;
	log_printf("bt: key region erased (%lu of 4 sectors): keys, bonds and addresses gone; the "
		   "next start makes new addresses", UL(n));
	log_bare("@@BT erasekeys ok=%lu", UL(n));
}

/* the stage 2 words; 0: not ours (bt_hci.c's raw mode words, or @@ERR args) */
static int host_cmd(const char *args)
{
	const struct bt_link *l;
	const char *s, *t;
	uint32_t v, i, n;

	if ((s = args, word(&s, "ON")) && !*s) {
		if (host_running())
			log_bare("@@ERR bt on");
		else if (bt_radio_on())
			log_bare("@@BT on rc=0 step=raw");
		else {
			set_setting(1, "host command: bt on");
			boot_start = 0;
			host_start("host command", 1);
		}
	} else if ((s = args, word(&s, "OFF")) && !*s) {
		if (!host_running()) {
			if (bt_radio_on()) {
				boot_start = 0;	/* no host start once the raw radio is off */
				return 0;	/* the raw mode's off */
			}
			/* the host is off: still cancel a pending boot start and save
			 * the setting (the way out of a start that fails at boot) */
			boot_start = 0;
			set_setting(0, "host command: bt off");
			log_bare("@@BT off ms=0 links=0");
			return 1;
		}
		set_setting(0, "host command: bt off");
		host_down("host command", 1);
	} else if ((s = args, word(&s, "STATUS")) && !*s) {
		do_status();
	} else if ((s = args, word(&s, "LE")) && !*s) {
		char b[320];		/* the @@BTLE line: about 280 characters at most */

		log_raw(b, le_stat(b, sizeof(b)));
	} else if (s = args, word(&s, "PAIR")) {
		v = BT_PAIR_S;
		if (*s && (!number(s, &v) || !v || v > BT_PAIR_MAX_S))
			log_bare("@@ERR args BT");
		else if (!bt_host_pair(v, "host command"))
			log_bare("@@ERR bt off");
		else
			log_bare("@@BT pair s=%lu", UL(v));
	} else if (s = args, word(&s, "FORGET")) {
		uint8_t pa[6];

		if (!*s)
			do_forget();
		else if (parse_addr(&s, pa) && !*s)
			do_forget_peer(pa);
		else
			log_bare("@@ERR args BT");
	} else if ((s = args, word(&s, "ERASEKEYS")) && !*s) {
		do_erasekeys();
	} else if (s = args, word(&s, "CONNECT")) {
		do_connect(s);
	} else if ((s = args, word(&s, "RECONNECT")) && !*s) {
		log_bare("@@BT reconnect rc=%02x", recon_start("host command"));
	} else if (s = args, word(&s, "ECHO")) {
		do_echo(s);
	} else if ((s = args, word(&s, "DISCONNECT")) && !*s) {
		if (cn.active)		/* ends a BT CONNECT (reply if still waiting) or its keep alive */
			connect_reply(0x16, 0);
		cn.active = 0;
		connect_quiet(0);	/* QUIET: scans and advertising back */
		recon_stop("BT DISCONNECT");
		n = 0;
		for (i = 0; state == BT_ST_ON && i < BT_PORT_LINKS; i++)
			if ((l = bt_port_link(i)) != 0 && !gap_disconnect(l->handle))
				n++;
		log_bare("@@BT disconnect n=%lu", UL(n));
	} else if ((s = args, word(&s, "NEWADDR")) && !*s) {
		do_newaddr();
	} else if (s = args, word(&s, "HOLD")) {
		t = s;
		if (word(&t, "ON") && !*t) {
			bt_host_music_display(MUSIC_CLOCK, "BT HOLD ON");
		} else if ((t = s, word(&t, "OFF")) && !*t) {
			bt_host_music_display(MUSIC_ANIM, "BT HOLD OFF");
		} else {
			log_bare("@@ERR args BT");
			return 1;
		}
		log_bare("@@BT hold %s", settings_get()->music_anim == MUSIC_ANIM ? "off" : "on");
	} else if (s = args, word(&s, "AVRCP")) {
		for (i = BT_RC_PLAY; i <= BT_RC_PREV; i++)
			if ((t = s, word(&t, rc_words[i])) && !*t)
				break;
		if (i > BT_RC_PREV) {
			log_bare("@@ERR args BT");
			return 1;
		}
		log_bare("@@BT avrcp %s rc=%02lx", rc_ops[i], UL(bt_host_avrcp_cmd(i)));
	} else if (s = args, word(&s, "TRACE")) {
		t = s;
		if (word(&t, "ON") && !*t)
			bt_port_trace(1);
		else if ((t = s, word(&t, "OFF")) && !*t)
			bt_port_trace(0);
		else {
			log_bare("@@ERR args BT");
			return 1;
		}
		log_bare("@@BT trace %s", bt_port_tracing() ? "on" : "off");
	} else {
		return 0;
	}
	return 1;
}

/* ---- boot, display, heartbeat ----------------------------------------------------------------- */

/* main loop hook: a piece of the update link's frame, then BTstack, then
 * D7's security request, the app link's command and Service Changed check
 * (outside BTstack) */
static void host_loop(void)
{
	bt_upd_poll();
	bt_port_run();
	echo_poll();
	recon_sec();		/* D7's security request, defined with the classic code */
	le_bridge();
	le_sc();
}

void bt_host_boot(void)
{
	bt_hci_set_host(host_cmd, host_stop);
	platform_set_loop_hook(host_loop);
	ctrl_rng_boot();		/* plan 20 M8.0: whatever the setting */
	/* Nothing here reads or writes the key region: a damaged region must
	 * never stop the boot before the main loop (and the updater's poll)
	 * runs. The start, with the store's checks and the erase ahead, runs
	 * from the timer BT_BOOT_START_MS later. */
	boot_start = settings_get()->bt || MAINT;
	boot_at_ms = uptime_ms() + BT_BOOT_START_MS;
	log_printf("bt: radio start %s", MAINT ? "in 5 s (maintenance helper: whatever the setting)" :
		   boot_start ? "in 5 s (setting bt on)" :
		   "off (setting bt off; the key region is not touched)");
	if (timer_start(TICK_US, TICK_US, tick, 0) < 0)
		log_printf("bt: no software timer: no radio start at boot, no pairing timeout");
}

uint32_t bt_host_state(void)
{
	return state;
}

uint32_t bt_host_links(void)
{
	return host_running() ? bt_port_links() : 0;
}

uint32_t bt_host_pixel(uint32_t ms)
{
	if (state != BT_ST_ON)
		return 0;
	if (pairing)
		return ms % 1000U < 500U;	/* blinking at 1 Hz */
	if (bt_port_links())
		return 1;			/* steady: a link up */
	return ms % 4000U < 250U;		/* a short flash every 4 s */
}

void bt_host_heartbeat(void)
{
	struct bt_port_stats ps;
	struct bt_stats hs;

	if (!host_running() && !bt_radio_on())
		return;
	bt_port_get_stats(&ps);
	bt_get_stats(&hs);
	log_printf("hb: bt %s, links %lu, keys %lu/%lu, irq9 %lu max %lu us, process max %lu us, "
		   "heap %lu/%lu, ring drops %lu, nocp %lu, nz %lu", state_name(),
		   UL(bt_host_links()), UL(keys_c), UL(keys_l), UL(hs.irq), UL(hs.irq_max_us),
		   UL(hs.proc_max_us), UL(ps.heap_peak), UL(ps.heap_size), UL(hs.ring_drops),
		   UL(ps.nocp), UL(ps.nz));
	ctrl_cl_heartbeat();
	if (av.state != AV_OFF || av.streams)
		log_printf("hb: a2dp %s, %lu Hz bitpool %lu, streams %lu, refused %lu, player refused "
			   "%lu, packets without a sink %lu", av_names[av.state], UL(av.rate),
			   UL(av.bitpool), UL(av.streams), UL(av.refused), UL(av.fails), UL(av.nosink));
	if (rc.up || rcn.conns)
		rc_line("hb: ");
	bt_upd_heartbeat();
}

static const char *rc_play_name(void)
{
	static const char *const names[] = { "stopped", "playing", "paused", "fwdseek", "revseek" };

	return rc.play < 5 ? names[rc.play] : "unknown";
}

/* the AVRCP counters in one short line (heartbeat, speaker mode) */
static void rc_line(const char *pre)
{
	log_printf("%savrcp %s, vol %lu/127, phone sets %lu (guard %lu echo %lu), ours %lu (changed "
		   "%lu), keys sent %lu ok %lu failed %lu timeout %lu, phone %s", pre,
		   rc.up ? "up" : "off", UL(rc_volume()), UL(rcn.sets), UL(rcn.guards), UL(rcn.echoes),
		   UL(rcn.keys), UL(rcn.notes), UL(rcn.pt_sent), UL(rcn.pt_ok), UL(rcn.pt_fail),
		   UL(rcn.pt_timeout), rc_play_name());
}

uint32_t bt_host_streaming(void)
{
	return sink.state != A2DP_CLOSED;
}

/* speaker mode (plan 3.2, F8): one line instead of the heartbeat block */
void bt_host_stream_line(void)
{
	const struct a2dp_stats *a = &sink.st;
	struct audio_status au;
	struct heap_stats h;
	struct bt_stats hs;
	struct bt_port_stats ps;

	audio_get_status(&au);
	mem_stats(&h);
	bt_get_stats(&hs);
	bt_port_get_stats(&ps);
	log_printf("a2dp: %s %lu Hz bp %lu, pkts %lu lost %lu bad %lu frag %lu, queue %lu min %lu "
		   "us, under %lu/%lu over %lu, ppm %ld, dma gap %lu us",
		   av_names[av.state], UL(av.rate), UL(av.bitpool), UL(a->packets), UL(a->lost),
		   UL(a->bad_packets), UL(a->fragmented),
		   UL(sink.state != A2DP_CLOSED ? a2dp_sink_level_us(&sink) : 0),
		   UL(a->starts ? a->level_min_us : 0), UL(a->underruns), UL(au.underruns),
		   UL(a->overruns), (long)sink.rc.ppm, UL(au.dma_gap_us));
	log_printf("a2dp: radio ring peak %lu drops %lu, irq9 max %lu, proc max %lu us; host heap "
		   "%lu/%lu fails %lu; irq stack %lu, heap free %lu",
		   UL(hs.ring_peak), UL(hs.ring_drops), UL(hs.irq_max_us), UL(hs.proc_max_us),
		   UL(ps.heap_peak), UL(ps.heap_size), UL(ps.heap_fails), UL(stack_irq_used()),
		   UL(h.free));
	if (rc.up || rcn.conns)
		rc_line("a2dp: ");
}

/* the "@@A2DP" line of the AUDIO reply: the BT stream's sink, current or last */
void bt_host_a2dp_reply(void)
{
	static const char *const sink_names[] = { "closed", "buffering", "playing" };
	const struct a2dp_stats *a = &sink.st;
	struct audio_status au;
	char b[240];			/* the @@AVRCP line: about 121 fixed characters and 14 numbers */
	uint32_t n;

	audio_get_status(&au);
	n = (uint32_t)fmt_snprintf(b, sizeof(b), "@@A2DP a2dp=%s rate=%lu bitpool=%lu sink=%s "
				   "streams=%lu packets=%lu lost=%lu bad=%lu frag=%lu badin=%lu "
				   "overruns=%lu dropped=%lu underruns=%lu ",
				   av_names[av.state], UL(av.rate), UL(av.bitpool),
				   sink_names[sink.state < 3 ? sink.state : 0], UL(av.streams),
				   UL(a->packets), UL(a->lost), UL(a->bad_packets), UL(a->fragmented),
				   UL(a->bad_frames_in), UL(a->overruns), UL(a->dropped),
				   UL(a->underruns));
	log_raw(b, n);
	n = (uint32_t)fmt_snprintf(b, sizeof(b), "level=%lu qmin=%lu qmax=%lu ppm=%ld ppmmin=%ld "
				   "ppmmax=%ld inserts=%lu drops=%lu dec=%lu dmagap=%lu delay=%lu "
				   "nosink=%lu refused=%lu\n",
				   UL(sink.state != A2DP_CLOSED ? a2dp_sink_level_us(&sink) : 0),
				   UL(a->starts ? a->level_min_us : 0), UL(a->level_max_us),
				   (long)sink.rc.ppm, (long)(a->starts ? a->ppm_min : 0),
				   (long)(a->starts ? a->ppm_max : 0), UL(a->inserts), UL(a->drops),
				   UL(a->warm.n ? (uint32_t)(a->warm.sum / a->warm.n) : 0),
				   UL(au.dma_gap_us), UL(av.delay), UL(av.nosink), UL(av.refused));
	log_raw(b, n);
	n = (uint32_t)fmt_snprintf(b, sizeof(b), "@@AVRCP avrcp=%s vol=%lu conns=%lu sets=%lu "
				   "guard=%lu echo=%lu keys=%lu notes=%lu kicks=%lu queries=%lu "
				   "ptsent=%lu ptok=%lu ptfail=%lu pttime=%lu play=%s\n",
				   rc.up ? "up" : "off", UL(rc_volume()), UL(rcn.conns), UL(rcn.sets),
				   UL(rcn.guards), UL(rcn.echoes), UL(rcn.keys), UL(rcn.notes),
				   UL(rcn.kicks), UL(rcn.queries), UL(rcn.pt_sent), UL(rcn.pt_ok),
				   UL(rcn.pt_fail), UL(rcn.pt_timeout), rc_play_name());
	log_raw(b, n);
	/* no log_flush: the lines go out from the ring in order, and waiting
	 * for the UART (about 32 ms for these) would starve the DAC ring */
}

/* ---- AVRCP for the app (stage 5) -------------------------------------------------------------- */

uint32_t bt_host_avrcp_up(void)
{
	return state == BT_ST_ON && rc.up;
}

/* the phone's play status; not reported yet (or never: BTstack's
 * GetCapabilities timeout skips the registration): our sink plays */
uint32_t bt_host_avrcp_playing(void)
{
	if (rc.play == 0xFF)
		return bt_host_streaming();
	return rc.play == AVRCP_PLAYBACK_STATUS_PLAYING;
}

/* our volume changed (a key, a host command, the settings reset) */
void bt_host_avrcp_volume(uint32_t v)
{
	if (!bt_host_avrcp_up())
		return;
	rcn.keys++;
	rc.told = v;
	rc.told_ms = uptime_ms();
	rc.have_told = 1;
	rc_tell(a2dp_volume_to_avrcp(v));
}

uint32_t bt_host_avrcp_cmd(uint32_t op)
{
	if (!bt_host_avrcp_up())
		return ERROR_CODE_COMMAND_DISALLOWED;
	if (op < BT_RC_PLAY || op > BT_RC_PREV)
		return ERROR_CODE_INVALID_HCI_COMMAND_PARAMETERS;
	rc.q_op = op;			/* the latest key wins */
	return rc_pump();
}

/* ---- the update host (plan 11 R8) --------------------------------------------------------------- */

void bt_host_update_host(const uint8_t addr[6], uint32_t handle)
{
	uint8_t r[6];
	char t[18];

	reverse6(r, addr);
	if (bt_port_set_update_host(r))
		log_printf("bt: update host %s stored: never the last phone, no audio from it",
			   addr_text(t, r, 1));
	/* it opened A2DP or AVRCP before its update link (then it was the
	 * last phone, until now): closed, and no AVRCP of ours follows (D1) */
	if (av.state != AV_OFF && av.handle == handle) {
		rc.tried = 1;
		log_printf("bt: a2dp: closed, the update host's");
		a2dp_sink_disconnect(av.cid);
	}
	if (rc.up && rc.handle == handle) {
		log_printf("bt: avrcp: closed, the update host's");
		avrcp_disconnect(rc.cid);
	}
}
#endif
