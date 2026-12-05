/*
 * updproto.h: the updater protocol (firmware/README.md "Updater"), pure
 * logic shared by the firmware and the host tests.
 *
 * On the target everything in updproto.c runs from RAM (section .ramcode,
 * data in .ramdata or .bss), because it runs while the flash window is
 * paused for erasing and programming. On the host (UPD_HOST, or any non
 * ARM compiler) the same code is built against a simulated flash and a
 * pseudo terminal (firmware/test/host_upd*.c).
 *
 * Link: one line "@@TBX UPDATE\n" enters update mode (main loop, updater.c);
 * the target answers "@@READY v1 slot=<running slot> size=000df000
 * page=4096 build=<id>" (slot 007a0000 or 009e0000, README "Bluetooth
 * update"). Over Bluetooth (plan 11, updstep.c) the same frames go to the
 * inactive slot: "@@READY v2 slot=<inactive> running=<running> ...", and
 * SWITCH replaces REBOOT. Then binary frames from the host, one in flight:
 *
 *   offset  size  field
 *        0     4  magic "TBXF"
 *        4     1  type (UPD_PING .. UPD_ABORT)
 *        5     1  flags, 0
 *        6     2  seq, little endian; a new number for every new frame,
 *                 the same number for a retry
 *        8     4  off: slot offset (flash address = slot + off)
 *       12     4  len: range length; for WRITE also the payload length
 *       16     4  arg: REBOOT, SWITCH: CRC32 of the whole slot, else 0
 *       20   len  payload (WRITE, and TARGET 2 of plan 15)
 *   20+len     4  CRC32 (zlib / IEEE 802.3) of bytes 0 .. 20+len-1
 *
 * Replies are text lines on the UART0 log: "@@ACK <seq>", "@@NAK <seq>
 * <reason>", "@@CRC <seq> <crc32>" (seq 4 hex digits, crc 8 hex digits,
 * optional " key=value" fields after them).
 *
 * Plan 14 (analysis/bt/14-unit2-plan.md 4.2, README "Maintenance helper"),
 * Bluetooth only (updstep.c), each answered "@@ACK <seq> <fields>" or
 * "@@NAK <seq> <reason> [<fields>]":
 *   LAYOUT    off = item: 0 the table summary, 0x10 + i entry i, 0x20 + k
 *             what program slot k (UPD_SLOT_STOCK, A, B) holds; read only
 *   SETUP     the first table change (PROGB), as "@@TBX SLOT SETUP"
 *   TARGET    arg 0: ERASE, WRITE and CRC go to the inactive slot again
 *             (the default); arg 1: to the stock slot (helper only, the
 *             slot named PROG1 while slot A or B runs, refused "done"
 *             when it holds the golden program already; WRITE: the first
 *             page starts with UPD_STOCK_ID, nothing but 0xFF from
 *             UPD_STOCK_LEN on)
 *   STOCK     the stock slot holds the golden stock program: UPD_STOCK_ID,
 *             CRC32 of UPD_STOCK_LEN bytes UPD_STOCK_CRC, the rest 0xFF
 *             (helper only)
 *   RELOCATE  the helper running from the stock slot copies itself to
 *             slot A and makes it PROG (helper only); the unit reboots
 *             after the ACK, as after SWITCH
 *   BACK      the golden file table: the stock program runs from
 *             UPD_SLOT_STOCK after the reboot (helper only); with the
 *             helper at the stock slot (case B) RELOCATE's table change
 *             alone, no copy: the stock program in slot A runs again
 *   VOICE     arg 0: the VOICE region holds a VOICE file that checks:
 *             index, sound list (app/voicefmt.c) and the sum32 of its data
 *             (helper only; plan 15 3.6, read only). arg 1, the commit of
 *             a WRITE VOICE (only after TARGET 2 on the same link): the
 *             data's sum32 equals the checked header's, then the header
 *             is programmed from RAM into its blank pages (or is there
 *             already), read back and checked
 * The normal build answers the helper ops "@@NAK <seq> maint".
 *
 * Plan 15 (WRITE VOICE, helper only): TARGET arg 2 carries the new VOICE
 * file's first UPD_VOICE_HEAD bytes as its payload (len = UPD_VOICE_HEAD,
 * the only frame besides WRITE with a payload); the unit checks them and
 * keeps them in RAM (upds_hal_voice), and only then sends ERASE, WRITE and
 * CRC to the VOICE region [UPD_VOICE_START, + UPD_VOICE_SIZE), bounded by
 * that size. There every WRITE below UPD_VOICE_HEAD is refused: the host
 * writes the data only, and the header is written by the unit itself in
 * the commit (VOICE arg 1) once the data's sum32 is right. No change
 * note, no trial record; a whole region CRC never counts for SWITCH. Any
 * refused TARGET leaves the target at the inactive slot (fail closed).
 */
#ifndef UPDPROTO_H
#define UPDPROTO_H

#include <stdint.h>

#if defined(__arm__) && !defined(UPD_HOST)
/* Code that runs with the flash window paused. long_call: the RAM is about
 * 6 MiB away from the flash code that calls in, beyond the Thumb BL range
 * (+-4 MiB), so callers load the address instead of using BL. */
#define UPD_RAM		__attribute__((section(".ramcode"), noinline, long_call))
#define UPD_RAMDATA	__attribute__((section(".ramdata")))
#else
#define UPD_RAM
#define UPD_RAMDATA
#endif

#define UPD_SLOT_A	0x007A0000U	/* our slot A (the PROG1 slot of the golden table) */
#define UPD_SLOT_B	0x009E0000U	/* our slot B (the end of LEAVE, plan 11 D1) */
#define UPD_SLOT_SIZE	0x000DF000U	/* reserved size of a slot */
#define UPD_SLOT_STOCK	0x006C0000U	/* the stock program's slot (PROG in the golden table) */
#define UPD_STOCK_ID	"PROGV1.0.0.8"	/* the golden stock program starts with it */
#define UPD_STOCK_ID_LEN 12U
#define UPD_STOCK_LEN	0x000D26B0U	/* its used bytes (golden table) */
#define UPD_STOCK_CRC	0x705F562AU	/* CRC32 of them in the golden dump (computed 2026-11-14) */
#define UPD_VOICE_START	0x0012A000U	/* the VOICE file (golden table entry 3), plan 15 */
#define UPD_VOICE_SIZE	0x00596000U	/* its reserved size: up to the stock slot */
#define UPD_VOICE_HEAD	0x00000400U	/* index, sum32 and length, sound list: TARGET 2's payload */
#define UPD_PAGE	256U		/* stage 1 page API unit */
#define UPD_SECTOR	4096U		/* erase unit (command 0x20) */
#define UPD_BLOCK	65536U		/* large erase unit (command 0xD8) */
#define UPD_MAX_DATA	4096U		/* WRITE payload limit */
#define UPD_HDR		20U
#define UPD_FRAME_MAX	(UPD_HDR + UPD_MAX_DATA + 4U)

#define UPD_MAGIC_LINE	"@@TBX UPDATE\n"
#define UPD_MAGIC_LEN	13U

#define UPD_PING	1U		/* no change; ACK carries the counters */
#define UPD_ERASE	2U		/* off, len: multiples of 4096 */
#define UPD_WRITE	3U		/* off, len: multiples of 256, len <= 4096, range blank */
#define UPD_CRC		4U		/* off, len: multiples of 256 -> @@CRC */
#define UPD_REBOOT	5U		/* arg = CRC32 of the whole slot as last measured */
#define UPD_ABORT	6U		/* reboot, only if the slot was not changed */
#define UPD_SWITCH	7U		/* Bluetooth only (updstep.c): arg = CRC32 of the whole slot */
#define UPD_LAYOUT	8U		/* plan 14, Bluetooth only: off = item (UPD_ITEM_*) */
#define UPD_SETUP	9U		/* the table setup (PROGB) */
#define UPD_TARGET	10U		/* arg: UPD_TGT_* */
#define UPD_STOCK	11U		/* the stock slot holds the golden stock program */
#define UPD_RELOCATE	12U		/* helper from the stock slot: copy to slot A, table, reboot */
#define UPD_BACK	13U		/* the golden table, reboot into the stock program */
#define UPD_VOICE	14U		/* plan 15: the VOICE region checked (index, list, sum32) */

#define UPD_ITEM_SUMMARY 0x00U		/* LAYOUT items */
#define UPD_ITEM_ENTRY	0x10U		/* + entry index, 0..14 */
#define UPD_ITEM_SLOT	0x20U		/* + 0 stock slot, 1 slot A, 2 slot B */
#define UPD_ITEM_SLOTS	3U
#define UPD_TGT_INACTIVE 0U		/* TARGET arg */
#define UPD_TGT_STOCK	1U
#define UPD_TGT_VOICE	2U		/* plan 15, with the VOICE header as payload */
#define UPD_VOICE_CHECK	0U		/* VOICE arg: read only check */
#define UPD_VOICE_COMMIT 1U		/* VOICE arg: the header programmed after the data */

/* Reasons of "@@NAK <seq> <reason>" (names in updproto.c) */
#define UPD_R_OK	0U
#define UPD_R_CRC	1U
#define UPD_R_LEN	2U
#define UPD_R_TYPE	3U
#define UPD_R_BOUNDS	4U
#define UPD_R_ALIGN	5U
#define UPD_R_FLASH	6U
#define UPD_R_VERIFY	7U
#define UPD_R_NOTBLANK	8U
#define UPD_R_NOCRC	9U
#define UPD_R_BADCRC	10U
#define UPD_R_DIRTY	11U
#define UPD_R_PATCH	12U
#define UPD_R_FLAGS	13U
#define UPD_R_NOSLOT	14U		/* no slot to write (slot 0) */
#define UPD_R_TABLE	15U		/* SWITCH: the file table cannot be swapped */
#define UPD_R_TRIAL	16U		/* SWITCH: the trial record was not written */
#define UPD_R_IMAGE	17U		/* SWITCH: the slot does not start with our image header */
#define UPD_R_MAINT	18U		/* plan 14: a helper op, refused by the normal build */
#define UPD_R_STOCK	19U		/* the stock slot (or its WRITE) is not the golden program */
#define UPD_R_RUNNING	20U		/* the op is not for the slot that runs */
#define UPD_R_CONTENT	21U		/* BACK from the stock slot: slot A holds no stock program */
#define UPD_R_DONE	22U		/* TARGET 1: the stock slot holds the golden program already */
#define UPD_R_VOICE	23U		/* plan 15: the VOICE header (TARGET 2) does not check, a
					 * WRITE below it, or the region (VOICE) does not check */
#define UPD_R_MORE	0xFFU		/* internal (updstep.c): the job goes on at the next step */

#define UPD_BYTE_TIMEOUT_US	200000U		/* a frame with a gap this long is dropped */
#define UPD_IDLE_REBOOT_US	600000000U	/* unchanged slot, no byte for 10 min: reboot */
#define UPD_NO_SEQ		0x10000U

/* ---- hardware access, provided by updater.c on the target and by the
 * host tests; all run from RAM on the target ---------------------------- */

/* Bytes received since the last call (at most max), never blocks. */
uint32_t upd_hal_rx(uint8_t *buf, uint32_t max) UPD_RAM;
/* Send one reply line; the newline is added. */
void upd_hal_tx_line(const char *line) UPD_RAM;
/* Free running microseconds (wraps at 2^32). */
uint32_t upd_hal_now_us(void) UPD_RAM;
/* Once per pass of the update loop and during long flash work: feeds the
 * watchdog, keeps interrupts off. */
void upd_hal_idle(void) UPD_RAM;
/* Flash access by flash address. read/write: addr and len multiples of
 * 256, buf 4 byte aligned; erase: size 4096 or 65536, addr aligned to it.
 * Each returns 1 on success, 0 on failure. */
uint32_t upd_hal_flash_read(uint32_t addr, void *buf, uint32_t len) UPD_RAM;
uint32_t upd_hal_flash_write(uint32_t addr, const void *buf, uint32_t len) UPD_RAM;
uint32_t upd_hal_flash_erase(uint32_t addr, uint32_t size) UPD_RAM;
/* Reset the unit after the last reply line has left. */
void upd_hal_reboot(void) UPD_RAM __attribute__((noreturn));

/* ---- protocol ---------------------------------------------------------- */

struct upd_line {
	uint32_t n;			/* bytes of UPD_MAGIC_LINE matched so far */
};

struct upd_stats {
	uint32_t rx;			/* bytes received in update mode */
	uint32_t junk;			/* bytes outside frames and the magic line */
	uint32_t frames;		/* frames with a good CRC */
	uint32_t crc_errors;
	uint32_t timeouts;		/* frames dropped after UPD_BYTE_TIMEOUT_US */
	uint32_t dups;			/* repeated seq answered from the cache */
	uint32_t naks;
	uint32_t erase_retries;
};

struct upd {
	uint8_t *buf;			/* UPD_FRAME_MAX bytes, 4 byte aligned */
	uint8_t *page;			/* UPD_PAGE bytes, 4 byte aligned */
	const char *build;		/* build id of the running firmware */
	uint32_t erase_ok;		/* 0: erase not possible (NAK "patch") */
	uint32_t slot;			/* flash address of the target slot; 0: none (NAK "noslot") */
	uint32_t running;		/* 0: READY v1; else READY v2 with running=<this> (Bluetooth) */
	uint32_t defer;			/* 1 (Bluetooth): a frame is left in buf (pending) for
					 * the caller, a reply line in out */
	/* receiver */
	struct upd_line line;
	uint32_t n;			/* frame bytes held in buf */
	uint32_t need;			/* frame length once the header is in, else 0 */
	uint32_t last_byte_us;
	uint32_t idle_us;		/* time without any received byte */
	/* session */
	uint32_t last_seq;		/* seq of the last successful frame */
	uint32_t dirty;			/* slot erased or written in this session */
	uint32_t crc_valid;		/* crc is of the whole slot, taken after the last change */
	uint32_t crc;
	char reply[128];		/* answer to last_seq, repeated for a retry */
	char tmp[128];			/* NAK and READY lines (never repeated; READY v2 is 72
					 * characters and the build id) */
	struct upd_stats st;
	/* defer mode */
	uint32_t pending;		/* a new frame with a good CRC waits in buf */
	const char *out;		/* the line to send (reply or tmp), NULL: none */
};

/* zlib compatible: upd_crc32(0, p, n) == zlib.crc32(p); chains like zlib.
 * upd_crc_init must have run once. */
void upd_crc_init(void) UPD_RAM;
uint32_t upd_crc32(uint32_t crc, const uint8_t *p, uint32_t n) UPD_RAM;

/* Feed one received byte to the magic line matcher; 1 when the whole line
 * has just been matched (the matcher is then reset). */
uint32_t upd_line_feed(struct upd_line *l, uint8_t c) UPD_RAM;

/* Set up u (buf, page, build, erase_ok, slot, running, defer must be
 * filled in first). */
void upd_reset(struct upd *u) UPD_RAM;
/* Feed one received byte; frames are executed and answered from here. */
void upd_feed(struct upd *u, uint8_t c, uint32_t now_us) UPD_RAM;
/* Drop a frame whose bytes stopped arriving; called once per loop pass. */
void upd_check_timeout(struct upd *u, uint32_t now_us) UPD_RAM;
/* Send the READY line (also the answer to the magic line in update mode). */
void upd_send_ready(struct upd *u) UPD_RAM;
/* The answer to a frame that worked: "@@ACK <seq>" (with the counters for
 * PING, " us=<us>" for ERASE, WRITE, CRC) or "@@CRC <seq> <crc> us=<us>";
 * remembered as the answer to seq. And "@@NAK <seq> <reason>" (UPD_R_*),
 * not remembered. Both for updstep.c, which runs the frames itself. */
void upd_send_ok(struct upd *u, uint32_t seq, uint32_t type, uint32_t crc, uint32_t us) UPD_RAM;
void upd_send_nak(struct upd *u, uint32_t seq, uint32_t r) UPD_RAM;
/* The update loop: READY, then frames until REBOOT / ABORT. */
void upd_session(struct upd *u) UPD_RAM __attribute__((noreturn));

/* ---- updstep.c: the protocol in pieces for the Bluetooth link (plan 11) ----
 * Normal main context, flash code (not RAM): the receiver and the replies
 * above in defer mode, the frames run by upds_step one piece per main
 * loop pass (one 4 KiB erase, one WRITE of up to 4 KiB, 4 KiB of a CRC),
 * so BTstack and the controller run between them. Target: the inactive slot. */

#define UPDS_OUT        256U		/* reply lines waiting for the link */
#define UPDS_TEXT       100U		/* fields of a plan 14 reply (upds_hal_job) */
#define UPDS_GAP_US     2000000U	/* a frame with a gap this long is dropped */

struct upds {
	struct upd u;			/* receiver, replies, session (defer mode) */
	uint32_t job;			/* frame type being worked on, 0: none */
	uint32_t seq, off, len, arg, pos, t0, crc;
	uint32_t noted;			/* the slot change of this link was noted (slot.c) */
	uint32_t switched;		/* SWITCH (RELOCATE, BACK) answered ACK: the caller reboots */
	uint32_t target;		/* ERASE, WRITE, CRC go to: 0 the inactive slot (u.slot),
					 * else UPD_SLOT_STOCK (TARGET 1, plan 14) or
					 * UPD_VOICE_START (TARGET 2, plan 15) */
	uint32_t first;			/* the next upds_hal_job call starts the job */
	uint32_t last_type, last_r;	/* the last frame finished and its reason (the helper's
					 * screen) */
	char text[UPDS_TEXT];		/* fields of the reply (upds_hal_job) */
	uint32_t busy_drops;		/* bytes received while a frame was worked on */
	uint32_t out_drops;		/* reply bytes that did not fit */
	uint32_t nout;
	char out[UPDS_OUT];		/* reply lines, "\n" after each */
};

/* Hardware of updstep.c (bt/bt_upd.c on the target, the tests on the host);
 * each returns UPD_R_OK or the reason. */
uint32_t upds_hal_read(uint32_t addr, void *buf, uint32_t len);
uint32_t upds_hal_erase(uint32_t addr);			/* one 4 KiB sector, read back blank */
uint32_t upds_hal_write(uint32_t addr, const void *page);	/* one page, read back */
uint32_t upds_hal_note(uint32_t slot);			/* before the first change on this link */
uint32_t upds_hal_switch(void);				/* trial record and table swap */
/* Plan 14: LAYOUT, SETUP, TARGET, STOCK, RELOCATE, BACK, VOICE (type), arg the
 * frame's off (LAYOUT) or arg (TARGET). first: 1 at the job's first call.
 * UPD_R_MORE: call again at the next step; else the reply's reason. text
 * (size bytes, empty at the call) takes the fields of the reply. */
uint32_t upds_hal_job(uint32_t type, uint32_t arg, uint32_t first, char *text, uint32_t size);
/* Plan 15: TARGET 2's payload (head, len bytes), the new VOICE file's
 * header, checked (and kept for the commit) before the target is set:
 * UPD_R_OK, or the reason (UPD_R_MAINT in the normal build). text as for
 * upds_hal_job. Defined by app/slot.c itself (its voicefmt.c check), not
 * bt/bt_upd.c. */
uint32_t upds_hal_voice(const uint8_t *head, uint32_t len, char *text, uint32_t size);

/* s zeroed by the caller; buf UPD_FRAME_MAX, page UPD_PAGE bytes (4 byte
 * aligned). Queues READY v2 for slot (the inactive slot) and running. */
void upds_open(struct upds *s, uint8_t *buf, uint8_t *page, const char *build,
	       uint32_t slot, uint32_t running);
/* Bytes from the link; while a frame is worked on they are dropped. */
void upds_rx(struct upds *s, const uint8_t *p, uint32_t n, uint32_t now_us);
/* One piece of the frame being worked on (and the gap timeout); 1 if
 * there was work. The reply is queued in out after the last piece. */
uint32_t upds_step(struct upds *s, uint32_t now_us);
uint32_t upds_busy(const struct upds *s);	/* a frame is worked on */

#endif
