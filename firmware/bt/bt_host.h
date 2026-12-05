/*
 * bt_host.h: Bluetooth stage 2 (analysis/bt/07-stage2-plan.md, README
 * "Bluetooth stage 2"): BTstack v1.8.3 as the host on top of our own
 * controller (ctrl/ctrl_hci.c; on top of BBLib2 until plan 20 M8.4).
 *
 *   bt_host.c  the device: start and shutdown, identity, pairing mode,
 *              visibility, the "@@TBX BT ..." words of stage 2, the clock
 *              face pixel, the heartbeat line, the address generator; the
 *              LE app link of plan 13 (its GATT service, the bridge to the
 *              serial commands, Service Changed), the pairing mode gate
 *   bt_port.c  BTstack's platform: the HCI transport on our controller's
 *              HCI layer, the run loop glue, the key region store (TLV on two
 *              flash banks), malloc and free on a private heap, the log
 *              and trace output
 *
 * Everything is behind #if BT; the same sources build for the PC with
 * BT_HOST (the fake of our HCI layer, test/host_hcictl.c, or the real
 * controller on a hardware model, test/host_ownhost.c; a simulated flash).
 * Main context only.
 */
#ifndef BT_HOST_H
#define BT_HOST_H

#include <stdint.h>
#include "bt.h"

#if BT

/* ---- bt_host.c: the device --------------------------------------------------- */

#define BT_HOST_HEAP_BYTES 9500U		/* BTstack's private heap (stage 2 plan 3.7: first 10,000;
					 * stage 4 D1: 6,000, then 7,000 for ACL payload 676; stage 5
					 * D8: 8,000, AVRCP adds about 1 KB per link; plan 13.0: 9,500,
					 * the LE link takes about 1.8 KB, peak 8,200 with a stream,
					 * AVRCP and the LE link, host_bt case 59) */
#define BT_PAIR_S          120U		/* pairing mode, long press of the clock key */
#define BT_PAIR_MAX_S      3600U
#define BT_STOP_MS         500U		/* shutdown: wait this long for Disconnection_Complete */
#define BT_START_MS        3000U	/* BTstack must reach HCI_STATE_WORKING within this */
#define BT_BOOT_START_MS   5000U	/* boot: radio start after the boot page */
#define BT_NAME            "MyTimeBox"	/* decision D6; "TimeBox-Dev" until 2026-11-20 (the user's choice) */
#define BT_COD             0x240414U	/* loudspeaker (D6) */
#define BT_CONNECT_WAIT_MS 20000U	/* BT CONNECT: link up and encrypted within this */
#define BT_CONNECT_ECHO_MS 5000U	/* then an L2CAP echo this often (BTstack drops an
					 * idle link without a channel after 10 s) */
#define BT_CONNECT_KEEP_S  120U		/* for this long, unless BT DISCONNECT */
/* BT ECHO (plan 20 M6.4): an L2CAP echo flood on BT CONNECT's link */
#define BT_ECHO_MAX        668U		/* bytes of data: an echo request in one ACL buffer (676) */
#define BT_ECHO_WIN        4U		/* echo requests out at once, at most */
#define BT_ECHO_N_MAX      100000U
#define BT_ECHO_LOST_MS    5000U	/* an echo without an answer this long counts as lost */
#define BT_ECHO_LOG_MS     10000U	/* a progress line this often */
/* BT CONNECT SINK (plan 20 M6.4): a test L2CAP channel from that peer only, its data counted */
#define BT_SINK_PSM        0x1001U	/* a dynamic PSM (no SDP record) */
#define BT_SINK_MTU        672U		/* our ACL payload 676 less the L2CAP header */
/* Bluetooth stage 4b (A2DP sink, README "Bluetooth stage 4b") */
#define BT_A2DP_BITPOOL_MAX 53U		/* the stock stream's (notes 3.6.9) */
#define BT_A2DP_HOLD_MS    5000U	/* animations and text back this long after a stream
					 * (D3; not between two tracks) */
#define BT_A2DP_LINE_S     30U		/* speaker mode: one summary line this often */
/* Bluetooth stage 5 (AVRCP, README "Bluetooth stage 5", analysis/bt/10-stage5-plan.md) */
#define BT_AVRCP_OPEN_MS   3000U	/* no AVRCP this long after A2DP signalling: the unit opens it (D1) */
#define BT_AVRCP_CONNECT_GUARD_MS 2000U	/* the phone's first volume within this after connect is
					 * answered with ours (D9) */
#define BT_AVRCP_ECHO_MS   1000U	/* a phone volume within 1 of ours notified this recently: an echo */
#define BT_AVRCP_PRESS_MS  1000U	/* a pass through without its response this long: drop and reopen */
/* stage 5 D7: reconnect at power on (README "D7 reconnect") */
#define BT_RECON_MS        30000U	/* page the last phone for this long after a radio start */
#define BT_RECON_FIRST_MS  1000U	/* the first page this long after the host works */
#define BT_RECON_GAP_MS    2500U	/* page scan only between two pages */
#define BT_PAGE_TIMEOUT    0x2000U	/* 0.625 ms slots: 5.12 s per page (the stock's 0x3E80 is 10.24 s) */
#define BT_RECON_A2DP_MS   2000U	/* no A2DP from the phone this long after encryption: the unit opens it */
/* plan 23: auto connect, the search for the last phone after its link timed out (README "Auto connect (plan 23)") */
#define BT_SEARCH_MS       600000U	/* search for this long after the drop */
#define BT_SEARCH_EVERY_MS 30000U	/* one page this often (from the start of one to the next) */
#define BT_SEARCH_FIRST_MS 5000U	/* the first page this long after the drop (a phone still near
					 * reconnects itself first) */
/* plan 11: our firmware update over Bluetooth (bt_upd.c, README "Bluetooth update") */
#define BT_MAINT_PAIR_MS   600000U	/* plan 14 helper: pairing without a key, after the boot */
#define BT_UPD_CHANNEL     7U		/* RFCOMM server channel (1 stays clear of the stock's) */
#define BT_UPD_NAME        "TimeBox Update"	/* SPP record */
#define BT_UPD_FRAME       667U		/* RFCOMM frame: L2CAP MTU 672 - 5 (F11) */
#define BT_UPD_CREDITS     4U		/* frames in flight at most (F12) */
#define BT_UPD_REBOOT_MS   300U		/* SWITCH: the ACK handed to RFCOMM this long before the reset */
/* plan 25: the phone app's update channel (not in MAINT builds): the same service as BT_UPD_CHANNEL,
 * its own SPP record (128 bit UUID b3e56df9-61f8-4b34-87b9-88932955813f), and its peer is not the update host */
#define BT_UPD_APP_CHANNEL 8U
#define BT_UPD_APP_NAME    "TimeBox App Update"
/* plan 13 (Bluetooth stage 6): the app link over LE (README "Bluetooth stage 6") */
#define BT_LE_LINE         280U		/* one command line per write: the serial link's CMD_LINE_MAX
					 * without "@@TBX " and the NUL (SETTINGS LOAD, plan 21; plan 24:
					 * 254 for the version 12 record, 144 before) */
#define BT_LE_NOTE_MAX     512U		/* the largest notification value: the ATT attribute limit (Core
					 * Vol 3 Part F 3.2.9); Android discards a longer one (gatt_cl.cc
					 * "value.len larger than GATT_MAX_ATTR_LEN, discard", 2026-11-15) */
#define BT_LE_OUT          1152U	/* reply bytes waiting for their notifications (13.0: 384;
					 * 640 until plan 24; the longest allowed reply is now the alarm
					 * list: 10 alarms with every field at its longest, a holiday
					 * and the state line are 1072 bytes, test/host_alarm.c) */
#define BT_LE_LOG_PER_S    16U		/* LE log lines a second at most (the rest counted) */
#define BT_REFUSE_MS       10000U	/* D5: a pairing refused outside pairing mode is logged once
					 * per peer in this time */
#define BT_REFUSE_PEERS    4U		/* peers remembered for that */
/* timebox.gatt's layout (plan 3.1, R5): raise it with every change of the
 * database; a bonded central that saw another one gets Service Changed.
 * The host tests change it between boots (test/host_bt.c) */
#ifdef BT_HOST
extern uint32_t bt_gatt_db_version;
#define BT_GATT_DB_VERSION bt_gatt_db_version
#else
#define BT_GATT_DB_VERSION 1U
#endif

enum bt_rc_op { BT_RC_PLAY = 1, BT_RC_PAUSE, BT_RC_NEXT, BT_RC_PREV };

enum bt_state { BT_ST_OFF, BT_ST_RAW, BT_ST_STARTING, BT_ST_ON, BT_ST_STOPPING };

/* Boot (main.c, after clock_start): command words and the shutdown hook,
 * and the radio start BT_BOOT_START_MS later when the setting says so
 * (with the key region's checks, the addresses and the erase ahead; the
 * region is not touched before). */
void bt_host_boot(void);
uint32_t bt_host_state(void);		/* enum bt_state */
uint32_t bt_host_links(void);		/* links up (0 while the host does not run) */
const char *bt_host_name(void);		/* the unit's name, MyTimeBox-XXXX once the radio ran (plan 14 D3) */
uint32_t bt_host_bd_addr(uint8_t a[6]);	/* plan 25: the classic address of bt_host_name, least significant
					 * byte first; 1 known (once the radio ran) */
/* Pairing mode for s seconds (discoverable); 0 radio not on */
uint32_t bt_host_pair(uint32_t s, const char *why);
/* The clock face pixel at uptime ms: 1 lit (plan 3.10) */
uint32_t bt_host_pixel(uint32_t ms);
void bt_host_heartbeat(void);
/* Stage 4b: our A2DP sink plays (the heartbeat is quiet meanwhile, F8) */
uint32_t bt_host_streaming(void);
/* plan 21: the saved music display choice (MUSIC_CLOCK, MUSIC_ANIM, MUSIC_VIS) and its hold;
 * BT HOLD ON|OFF and MUSICDISP (commands.c) call it; why: the settings log reason */
void bt_host_music_display(uint32_t v, const char *why);
void bt_host_stream_line(void);		/* the speaker mode summary line */
void bt_host_a2dp_reply(void);		/* the "@@A2DP" and "@@AVRCP" lines before "@@AUDIO" */
/* Stage 5: AVRCP up (the phone connected for audio, D3); the phone reported
 * "playing"; our volume (0..100) changed by a key, a host command or the
 * settings reset: the phone is told (AVRCP volume changed); one pass
 * through to the phone (enum bt_rc_op), queued while the controller is
 * busy (the latest wins): 0 queued or sent, 0x0c AVRCP down, else
 * BTstack's error */
uint32_t bt_host_avrcp_up(void);
uint32_t bt_host_avrcp_playing(void);
void bt_host_avrcp_volume(uint32_t v);
uint32_t bt_host_avrcp_cmd(uint32_t op);
/* Plan 12 D3 (app/alarm.c): the radio stopped for an alarm ring without
 * changing the setting bt (a stream ends, the phone sees the speaker
 * leave); 1 if it was running, starting or due to start at boot. resume
 * starts it again if the setting bt is still on (D7 then pages the last
 * phone, as after every radio start). */
uint32_t bt_host_pause(const char *why);
void bt_host_resume(const char *why);
/* Plan 18 R2 (app/alarm.c): 1 if the phone streams (A2DP started); with
 * BT_RS_PAUSE it is also paused (AVRCP, as the play key); its media packets
 * are dropped while the sink is closed. While an alarm rings a stream start
 * is refused (no sink, no memory) and the phone paused. */
enum { BT_RS_ASK, BT_RS_PAUSE };
uint32_t bt_host_ring_stream(uint32_t op);
/* Plan 25 (bt_upd.c, an update session on BT_UPD_APP_CHANNEL; not in MAINT builds): on at its first ERASE or
 * WRITE: the phone streaming on ACL handle is paused (AVRCP, as the play key), its media packets dropped,
 * and a stream start is refused until off. off: a stream still running plays again (no play sent). Kept
 * apart from an alarm's pause (bt_host_ring_stream): neither ends the other */
void bt_host_update_pause(uint32_t handle, uint32_t on);
/* Plan 25 finding 7 (bt_upd.c, a SWITCH on BT_UPD_APP_CHANNEL; not in MAINT builds): the phone on ACL handle,
 * which sent the update, becomes the last phone (bt_port_set_last_peer: a bonded device, not the update host),
 * so the restart's D7 pages it and not another phone */
void bt_host_update_sender(uint32_t handle);
/* Plan 25 finding 10 (bt_upd.c): an update link opened on classic link handle; if that link came in first
 * and stopped D7's pages, D7 pages the last phone again when it goes down without A2DP */
void bt_host_update_link(uint32_t handle);
/* Plan 11 R8: the update link opened from addr (most significant byte
 * first, BTstack's order) on ACL handle: the update host (bt_port.c, tag
 * UHST); an A2DP or AVRCP connection it opened before is closed */
void bt_host_update_host(const uint8_t addr[6], uint32_t handle);

/* ---- bt_upd.c: the update link (plan 11) ------------------------------------ */

enum bt_upd_state { BT_UPD_OFF, BT_UPD_LINK, BT_UPD_WRITING };

void bt_upd_start(void);		/* host_start, after the GAP settings: RFCOMM, SPP record */
void bt_upd_stop(void);			/* host_down, before the deinit calls: the session freed */
void bt_upd_poll(void);			/* main loop hook (never BTstack's or BBLib2's context) */
uint32_t bt_upd_state(void);		/* enum bt_upd_state: link open, slot changed on it */
const char *bt_upd_state_name(void);	/* off, link, writing */
void bt_upd_heartbeat(void);
/* plan 14, the helper's screen: the last operation of the update link
 * (UPD_* type: an ERASE, WRITE, SWITCH or plan 14 op, or any frame that
 * was refused) and its UPD_R_* result; returns how many since the boot */
uint32_t bt_upd_last(uint32_t *type, uint32_t *r);

/* Address generation (pure, host tested): one 64 bit mixing step
 * (splitmix64), and the next BD_ADDR and LE static address drawn from the
 * state, both least significant byte first. bt_bd_addr_ok: LAP outside
 * 0x9E8B00..0x9E8B3F, not the stock prefix 11:75:58, not all 0 or 1 bits;
 * bt_le_addr_ok: top two bits 11, the other 46 bits neither all 0 nor
 * all 1. */
uint64_t bt_mix64(uint64_t x);
void bt_addr_draw(uint64_t *state, uint8_t bd[6], uint8_t le[6]);
uint32_t bt_bd_addr_ok(const uint8_t bd[6]);
uint32_t bt_le_addr_ok(const uint8_t le[6]);

/* ---- bt_port.c: BTstack's platform -------------------------------------------- */

#define BT_PORT_LINKS 2			/* one classic and one LE link (plan 3.4) */
#define BT_PORT_NZ    4			/* non-zero command statuses remembered */

struct bt_link {
	uint16_t handle;
	uint8_t used, le, central, enc;
	uint8_t peer[6];		/* least significant byte first */
};

struct bt_port_stats {
	uint32_t cmds;			/* commands sent to the controller */
	uint32_t shim;			/* commands the port answered for BBLib2: 0 since plan 20 M8.4,
					 * kept for the BT STATUS line's fields */
	uint32_t refused;		/* send returns other than 0 (answered with a Command Status) */
	uint32_t nz;			/* Command Complete / Status with a non-zero status */
	uint32_t nocp;			/* Number_Of_Completed_Packets events */
	uint32_t acltx, aclrx, aclrefused;
	uint32_t rx_long;		/* packets longer than the receive buffer, dropped */
	uint32_t nops;			/* "1 free slot" Command Completes after a held command (bt_port.c held_ops) */
	uint32_t echo;			/* L2CAP echo responses seen */
	uint32_t trace_drops;		/* trace lines over 20 per second */
	uint32_t heap_size, heap_used, heap_peak, heap_fails;
	uint32_t adv, adv_req;		/* LE advertising on, as far as the controller took the
					 * enables (an LE link up stops it); the last enable sent */
	uint16_t nz_op[BT_PORT_NZ];	/* the last non-zero statuses, oldest first */
	uint8_t nz_status[BT_PORT_NZ];
	uint32_t nz_kept;
};

struct bt_key_stats {
	int32_t bank;			/* current TLV bank, -1: no valid bank */
	uint32_t used;			/* bytes of it in use */
	uint32_t erases;		/* bank erases (two sectors each) */
	uint32_t erasel;		/* of them with a link up (should stay 0) */
	uint32_t ahead;			/* of them done ahead (boot, bt off) */
	uint32_t writes, errors;	/* hal writes, flash failures */
};

/* Radio start: the private heap (bytes), BTstack's static data reset
 * (initialised data copied, .bss zeroed), counters and links cleared.
 * 1 ok, 0 no room. */
uint32_t bt_port_open(uint32_t heap_bytes);
/* After bt_port_open: BTstack memory, run loop, log, hci_init on our
 * transport, the receive data source; BTstack's run loop runs from then
 * on (bt_port_run). */
void bt_port_hci_init(void);
void bt_port_hci_deinit(void);		/* before the BTstack deinit calls */
void bt_port_close(void);		/* the private heap freed (after BTstack's deinit) */
/* One pass of BTstack's run loop (main loop hook and process hook); does
 * nothing while BTstack does not run or already runs (nested). */
void bt_port_run(void);
uint32_t bt_port_busy(void);		/* inside bt_port_run, or BTstack aborted */
uint32_t bt_port_links(void);
uint32_t bt_port_echoes(void);		/* L2CAP echo responses seen so far */
uint32_t bt_port_classic_downs(void);	/* classic links gone down so far (counts on) */
const struct bt_link *bt_port_link(uint32_t i);	/* i < BT_PORT_LINKS; NULL: free slot */
void bt_port_get_stats(struct bt_port_stats *s);
void bt_port_trace(uint32_t on);
uint32_t bt_port_tracing(void);

/* The key region (FLASH_KEYS_*): the TLV store of BTstack's link keys and
 * LE bonds plus our addresses. bt_port_keys_valid reads only (a bank
 * header present); bt_port_keys_open checks the region and sets the store
 * up (on a blank region it writes the first bank header). */
uint32_t bt_port_keys_valid(void);
/* 1 open. 0: not used (logged; also later until bt_port_keys_erase_all):
 * a header read failed, both banks claim the same epoch, an entry of the
 * bank BTstack would open has a length that runs past the bank (BTstack's
 * iterator would loop for ever on it), or flash errors while opening. */
uint32_t bt_port_keys_open(void);
/* the store is not used: refused at open, or a flash write, erase or
 * read failed while it was open */
uint32_t bt_port_keys_broken(void);
/* BT ERASEKEYS: every sector of the region erased, the store closed; the
 * sectors erased (4: ok, and no longer broken) */
uint32_t bt_port_keys_erase_all(void);
/* the last phone: the bonded classic peer that last opened A2DP signalling
 * (tag LPHN; plan 11 F14: not the PC, which only opens the update link), else
 * the one whose link key was stored last (highest sequence number of
 * btstack_link_key_db_tlv.c); never the update host; least significant
 * byte first; 1 found */
uint32_t bt_port_last_peer(uint8_t addr[6]);
/* a bonded classic peer (least significant byte first) opened A2DP
 * signalling: remembered as the last phone (tag LPHN, written only when it
 * changes; the one it replaces kept as LPH2). Not the update host */
void bt_port_set_last_peer(const uint8_t addr[6]);
/* the update link opened from addr (least significant byte first): the
 * update host (tag UHST, written only when it changes; one host, a new one
 * replaces it). Never the last phone: an LPHN equal to it goes back to
 * LPH2, or is deleted without one. Its AVDTP and AVCTP Connection
 * Requests are refused (PSM not supported). 1 stored now */
uint32_t bt_port_set_update_host(const uint8_t addr[6]);
uint32_t bt_port_update_host(uint8_t addr[6]);			/* 1 one is stored */
uint32_t bt_port_is_update_host(const uint8_t addr[6]);
const void *bt_port_tlv(void);		/* const btstack_tlv_t *, NULL until open */
void *bt_port_tlv_context(void);
uint32_t bt_port_get_addrs(uint8_t bd[6], uint8_t le[6]);	/* 1 both stored */
uint32_t bt_port_store_addrs(const uint8_t bd[6], const uint8_t le[6]);	/* 1 ok */
/* plan 20 M8.0: the random generator's saved seed, tag
 * RSED, 32 bytes; store reads it back */
uint32_t bt_port_get_seed(uint8_t s[32]);			/* 1 one is stored */
uint32_t bt_port_store_seed(const uint8_t s[32]);		/* 1 ok */
void bt_port_key_counts(uint32_t *classic, uint32_t *le);
/* plan 13: the GATT database version the bonded LE central with le_device_db
 * index i last saw (tag BTV), 0 none; set writes only when it changes */
uint32_t bt_port_gatt_version(uint32_t i);
void bt_port_set_gatt_version(uint32_t i, uint32_t v);
void bt_port_forget(uint32_t *classic, uint32_t *le);	/* deletes them (and the CCCD values, BTV, LPHN, LPH2,
							 * UHST), returns how many */
/* one peer's (addr, least significant byte first) classic key and LE bonds, with their CCCD
 * values and BTV, and LPHN, LPH2, UHST when they name it; returns how many keys and bonds */
void bt_port_forget_peer(const uint8_t addr[6], uint32_t *classic, uint32_t *le);
uint32_t bt_port_erase_ahead(void);	/* 1 the inactive bank was erased */
void bt_port_key_stats(struct bt_key_stats *s);

#endif
#endif
