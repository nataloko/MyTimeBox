/*
 * ctrl.h: our own Bluetooth controller (plan 20, milestone M2: README "Own
 * controller (plan 20 M2)", analysis/bt/ctrl/m2-plan.md). Built only with
 * CTRL=own (firmware/build.sh: a BT=0 build plus the ctrl/ sources with
 * -DCTRL_OWN=1); every file compiles to nothing otherwise.
 *
 * Clean room: written from analysis/bt/ctrl/m2-recipe.md (the step IDs
 * M1..M26, B.., C.., D.., E.. below are its rows), registers.md, the M0
 * notes and the Bluetooth Core Specification, never from the vendor code.
 *
 *   ctrl_reg.h   the one access layer for baseband, shared RAM, RF and the
 *                system registers the bring up touches
 *   ctrl_hw.c    bring up M1..M23, the bounded tick waits, the stop
 *   ctrl_adv.c   the random static address, the advertiser setup M24
 *   ctrl_ring.c  the IRQ 9 handler: ring start E1, refill E2..E6, and the
 *                scan entries (M3)
 *   ctrl_scan.c  the passive scanner (plan 20 M3, m3-plan.md): its setup,
 *                the receive copy in the handler, the packet ring
 *   ctrl_link.c  the LE peripheral link layer (plan 20 M4.1, m4-plan.md):
 *                connect receive, link setup, the event planner with
 *                channel selection, anchors, supervision, the data path
 *                and the LL control procedures
 *   ctrl_cmd.c   "@@TBX OWN ...", the 100 ms poll, the automatic stop, the
 *                reports of received packets and of the link
 *   ctrl_hci.c   the HCI layer of plan 20 M4.2 (CTRL=own HOST=1, CTRL_HCI:
 *                BTstack on our controller): the LE peripheral commands
 *                and events, ACL both ways, and bt.h's bt_hw_* interface in
 *                place of bt/bt_hw.c
 *   ctrl_classic.c  classic Bluetooth (plan 20 M5.1 without a host in
 *                CTRL=own; M5.2 with the host, CTRL_HCI): page scan and
 *                inquiry scan, the page scan hit to a slave link, its
 *                exchange, supervision, the link manager (with a host: the
 *                connection request, authentication, encryption)
 *   ctrl_crypto.c E1, E3 and the key length reduction (M5.2); SHA-256,
 *                HMAC, P-192, f1, g, f2, f3 for Secure Simple Pairing (M5.3)
 *   ctrl_rng.c   the random generator (M8.0, CTRL_HCI): HMAC_DRBG seeded
 *                from the microphone or VBAT through health tests
 *   ctrl_l2cap.c the L2CAP test responder of M5.1 (signalling, a loopback
 *                channel on PSM 0x1001)
 */
#ifndef CTRL_H
#define CTRL_H

#include <stdint.h>

#ifndef CTRL_OWN
#define CTRL_OWN 0
#endif
#ifndef CTRL_HCI
#define CTRL_HCI 0
#endif
/* The answer when our host has no key (m8-plan.md 2.3 D1a; build.sh
 * CTRL_DEFS may set it): 0 the bond safety guard of the bring up (the link
 * ends with LMP_detach or LL_TERMINATE_IND 0x13, the host's 0x06 goes out
 * as 0x18: never PIN or Key Missing, on which a phone may delete its bond);
 * 1 the Core spec's answers with 0x06, the link stays: the default since
 * M8.3 (2026-11-20, the user's D1a); CTRL_DEFS=-DCTRL_KEY_MISSING=0U brings
 * the guard back for a bring up */
#ifndef CTRL_KEY_MISSING
#define CTRL_KEY_MISSING 1U
#endif

#if CTRL_OWN
/* ---- ctrl_cmd.c: the commands and the life cycle (main context) -------- */

void own_cmd(const char *args);		/* the words after "@@TBX OWN " */
/* Radio off if on (update mode, power off, soft reset, charger unplugged),
 * with a log line. */
void own_stop(const char *why);
/* The baseband clock is on and out of reset, so its registers and the
 * shared RAM can be read (BT PEEK). */
uint32_t own_radio_on(void);

/* ---- ctrl_hw.c: bring up and stop ------------------------------------------ */

/*
 * The skippable rows (ablation: find out which unclear "U" rows of the
 * recipe the hardware really needs, one at a time). The ID is the recipe row
 * (m2-recipe.md tables 1b..1d); where a row is split over several places one
 * ID covers all of it. Never skippable, whatever their class: every RF
 * register write, the RF power block (M19, C26..C31), the interrupt enables
 * off (M7), the ring initialisation (M8), the IRQ handler install (M9), the
 * clock gate and reset pulse (M2), the bounded waits and what the safety
 * rules need. Not in the table because the own code does not implement them
 * at all: B0, B14, B21, C1, C2, C4, C7, C12, C37; C21 only reads the RF
 * table. OWN START skip=ID,ID,... sets the set for the session (until
 * OWN STOP), OWN STEPS lists the table.
 */
enum ctrl_skip {
	SK_B4, SK_B6, SK_B8A, SK_B8B, SK_B8C, SK_B9, SK_B13, SK_B19, SK_B20, SK_C8, SK_C11, SK_C14, SK_C15,
	SK_C16, SK_C17, SK_C22, SK_C25, SK_C32, SK_C38, SK_D1, SK_D2, SK_D3, SK_D5, SK_D9,
	SK_D10, SK_D11, SK_D13,
	SK_N,
	SK_NONE = 0xFF			/* in a write table: never skipped */
};

struct ctrl_skip_row {
	const char *id;			/* the recipe row, upper case */
	const char *step;		/* the minimum recipe step that has it (M4, ...) */
	const char *what;		/* what it writes or waits for */
};

extern const struct ctrl_skip_row ctrl_skip_tab[SK_N];
extern uint32_t ctrl_skip_bits;		/* bit enum ctrl_skip set: that row is skipped */
#define CTRL_SKIPPED(k) (((ctrl_skip_bits) >> (k)) & 1U)

/* "B4,c11,...": the bit mask in *mask; 1 ok, 0 an ID that is empty, unknown or not
 * skippable: it is copied upper case to bad (nbad bytes, "-" when empty), *mask
 * unchanged. */
uint32_t ctrl_skip_parse(const char *list, uint32_t *mask, char *bad, uint32_t nbad);
#define CTRL_SKIP_TEXT  (SK_N * 5U)	/* room for ctrl_skip_text of every ID */
/* the IDs of a mask, comma separated; "-" when none */
void ctrl_skip_text(uint32_t mask, char *b, uint32_t n);

#define CTRL_TICK_US     1250U		/* one count of 0x4F0808 (recipe section 0) */
#define CTRL_CLK_MASK    0x03FFFFFFU	/* 26 bit clock */
#define CTRL_ADPLL_TRIES 10U		/* recipe W4: 10 polls of 100 ticks */
#define CTRL_ADPLL_TAB   11U		/* RF 0x3C0..0x3D4 */
#define CTRL_SLOT        1U		/* data slot k of the advertiser and the scanner (recipe
					 * section 3, m3-scan-trace.md section 2) */

enum ctrl_step {
	CTRL_OK, CTRL_STEP_IRQ, CTRL_STEP_BOARD, CTRL_STEP_ANA, CTRL_STEP_CLOCK,
	CTRL_STEP_ADPLL, CTRL_STEP_TIMER, CTRL_STEP_HEAP,
};

struct ctrl_start {
	uint32_t step;			/* enum ctrl_step that failed */
	uint32_t ms;			/* whole bring up */
	uint32_t trim;			/* RF 0x3C: 0x7600 + BOARD trim */
	uint32_t c8;			/* 0x4000C8 after the pulse */
	uint32_t anaf_before, anaf_after;	/* analog reg 0xF */
	uint32_t rambase;		/* written to 0x4F0010 */
	uint32_t adpll_first;		/* RF 0x66 at the first poll */
	uint32_t adpll_tries;		/* polls made (1..10) */
	uint32_t adpll_tab[CTRL_ADPLL_TAB];
};

/* M1..M23 in the recipe's order, one log line per phase. 1: up (the
 * IRQ 9 handler installed, all enables off, no advertising); 0: r->step,
 * radio fully off again. */
uint32_t ctrl_hw_start(struct ctrl_start *r);
/* Line 9 masked, enables off, handler removed, reset pulse, clock gate
 * off; nothing if the clock is off. */
void ctrl_hw_stop(void);
uint32_t ctrl_hw_on(void);		/* clock on and reset released */
const char *ctrl_step_name(uint32_t step);	/* "ok", "irq", "board", "ana", ... */
/* The clock 0x4F0808 read until two reads agree (recipe W1); 1 ok. */
uint32_t ctrl_clock(uint32_t *clk);
/* Wait until the clock has advanced n + 1 counts (the vendor's "wait n
 * ticks" lasted n plus a partial count), bounded by the microsecond timer;
 * 1 ok, 0 the clock did not run. */
uint32_t ctrl_wait_ticks(uint32_t n);
/* 0x4F08A0, at most one write per two ticks (recipe W2); 0: clock stopped. */
uint32_t ctrl_cmd_write(uint32_t v);

/* ---- ctrl_adv.c: the advertiser ------------------------------------------- */

#define CTRL_ADV_DATA_LEN 16U		/* Flags (3) + Complete Local Name (13) */

/* A new random static address (top two bits 11, random part neither all
 * zeros nor all ones, never the unit's own addresses of bt_addr.h). */
void ctrl_adv_new_addr(uint32_t seed);
const uint8_t *ctrl_adv_addr(void);	/* least significant byte first */
/* M4.2, the HCI layer: AdvA (least significant byte first; is_public: TxAdd
 * 0), the advertising data and the scan response data (at most 31 bytes
 * each) for the next ctrl_adv_setup; ctrl_adv_reset: M2's again (the
 * address stays until the next ctrl_adv_new_addr). */
void ctrl_adv_set(const uint8_t addr[6], uint32_t is_public, const uint8_t *adv, uint32_t adv_n,
		  const uint8_t *scan, uint32_t scan_n);
void ctrl_adv_reset(void);
extern const uint8_t ctrl_adv_data[CTRL_ADV_DATA_LEN];
/* D1..D5 of data slot 1, the part advertising and scanning share
 * (m3-scan-trace.md section 2 rows 1 to 7); 1 ok, 0 the clock stopped (the
 * command write of D5). */
uint32_t ctrl_slot_setup(void);
/* M24 (D1..D12) for data slot 1; type: the 0x4F0A01 value, 3 as the vendor
 * writes for a non connectable advertiser, 2 the Core spec PDU type, 0 the
 * connectable ADV_IND (m4-conn-trace.md: the vendor's value for it). 1 ok,
 * 0 the clock stopped (the command write of D5). */
uint32_t ctrl_adv_setup(uint32_t type);

/* ---- ctrl_scan.c: the passive scanner (plan 20 M3) ------------------------ */

#define CTRL_RX_N        16U		/* received packets held for the main loop */
#define CTRL_RX_DATA     31U		/* AdvData of a legacy advertising PDU, at most */
#define CTRL_RX_LEN_MIN  6U		/* length byte: AdvA (6) plus the data */
#define CTRL_RX_LEN_MAX  37U
#define CTRL_RX_TYPES    9U		/* counts per PDU type 0..7, then 8..15 together */
#define CTRL_RX_RUN_MAX  40U		/* packets between two refills (5 ms): 40 of the
					 * shortest legacy PDU (128 us) do not fit in 5 ms of air */

struct ctrl_rx {			/* one received packet, as the hardware left it */
	uint32_t us;			/* handler entry, us since the scan setup */
	uint8_t hdr;			/* 0x4F0A08: PDU type in bits 0..3, TxAdd in bit 6 */
	uint8_t len;			/* 0x4F0A09: 6 + data length */
	uint8_t rssi;			/* low byte of 0x4F0A2A, a signed dBm value */
	uint8_t addr[6];		/* AdvA, least significant byte first */
	uint8_t data[32];		/* len - 6 bytes used (whole words are copied) */
};

struct ctrl_rx_stats {
	uint32_t received;		/* good length (copied or dropped) */
	uint32_t bad;			/* length byte outside 6..37: not copied */
	uint32_t dropped;		/* the packet ring was full */
	uint32_t types[CTRL_RX_TYPES];	/* received per PDU type */
};

/* The scanner of data slot 1 (m3-scan-trace.md section 2, in its order):
 * D1..D5 as advertising, 0x4F0A0E and 0x4F0A04 = 0 (passive), 0x4F0A05 = 1,
 * ScanA (the address of OWN START), 0x4F0124 bit 1, 0x4F0A82. The ring is
 * then started with ctrl_ring_start_scan. 1 ok, 0 the clock stopped (or no
 * ctrl_scan_take before). */
uint32_t ctrl_scan_setup(void);
/* The packet ring from the heap (main context): 1 held, 0 no room. Given back
 * by ctrl_scan_end (main context, the radio off, after the last pop) and at
 * bring up (ctrl_scan_init). */
uint32_t ctrl_scan_take(void);
void ctrl_scan_end(void);
uint32_t ctrl_scan_on(void);		/* the setup ran and the ring is held */
/* From ctrl_isr when 0x4F0164 bit 1 was set and written back: clear the
 * enable 0x4F0124 bit 1, copy the packet, re arm (0x4F0A0E bits 0..1 clear,
 * then the enable again). now: the handler's entry time. */
void ctrl_scan_rx(uint64_t now);
/* The receive enable 0x4F0124 bit 1 off, nothing re armed (a receive storm). */
void ctrl_scan_rx_off(void);
uint32_t ctrl_scan_pop(struct ctrl_rx *p);	/* main context: 1 a packet taken */
void ctrl_scan_stats(struct ctrl_rx_stats *s);
void ctrl_scan_init(void);		/* off, ring given back, counters cleared (bring up) */

/* ---- ctrl_link.c: the LE peripheral link layer (plan 20 M4.1) -------------- */

/*
 * The radio buffers: one RX buffer and two TX buffers of data slot 1 in one
 * static block whose address is RamBase (0x4F0010, M6): descriptors hold 16
 * bit offsets from it (registers.md section 1).
 */
#define CTRL_POOL_RX     0x10U		/* offset of the RX buffer */
#define CTRL_POOL_RX_N   260U		/* header, length, 255 bytes (0x90FF: at most 255) */
#define CTRL_POOL_TX     (CTRL_POOL_RX + CTRL_POOL_RX_N)	/* TX buffer b at + b * CTRL_POOL_TX_N */
#define CTRL_POOL_TX_N   252U		/* a data PDU of CTRL_LL_MAX bytes (M4.2), rounded to words
					 * (M4.1: 32, an LL control PDU of at most 27 bytes) */
#if CTRL_HCI
/* M5.2: classic's own buffers behind the LE link's (the classic link runs on
 * data slot 3 while the LE link keeps data slot 1): one RX buffer for the
 * largest basic rate payload (DH5, 339 bytes), two TX buffers of a DH1 (27
 * bytes, the largest packet we send) and the EIR packet (DH1) */
#define CTRL_POOL_CL     (CTRL_POOL_TX + 2U * CTRL_POOL_TX_N)	/* classic RX buffer */
#define CTRL_POOL_CL_RX_N 340U
#define CTRL_POOL_CL_TX  (CTRL_POOL_CL + CTRL_POOL_CL_RX_N)	/* TX buffer b at + b * 28 */
#define CTRL_POOL_CL_TX_N 28U
#define CTRL_POOL_CL_EIR (CTRL_POOL_CL_TX + 2U * CTRL_POOL_CL_TX_N)
#define CTRL_POOL_SIZE   (CTRL_POOL_CL_EIR + CTRL_POOL_CL_TX_N)
#else
#define CTRL_POOL_SIZE   (CTRL_POOL_TX + 2U * CTRL_POOL_TX_N)
#endif
uint8_t *ctrl_pool(void);		/* RamBase */
#if CTRL_HCI
/* the block from the heap (M6 of every bring up; 1 ok, 0 no memory) and
 * back to it (after the radio stopped) */
uint32_t ctrl_pool_open(void);
void ctrl_pool_close(void);
#endif

#define CTRL_LL_MAX      251U		/* largest payload either way (the hardware's 0x90FF and
					 * the vendor's LL_LENGTH_RSP, m4-conn-trace.md 6.1) */
/* what our link layer is (LL_VERSION_IND, HCI Read Local Version) and does
 * (LL_FEATURE_RSP byte 0, HCI LE Read Local Supported Features) */
#define CTRL_LL_VERSION  0x08U		/* Bluetooth 4.2: what we do (data length extension) */
#define CTRL_LL_COMPANY  0xFFFFU	/* no company identifier (Assigned Numbers: for tests) */
#define CTRL_LL_SUBVER   0x2041U	/* ours: plan 20, M4.1 */
#define CTRL_LL_FEATURES 0x24U		/* Extended Reject Indication (bit 2), LE Data Packet
					 * Length Extension (bit 5): the link layer alone (M4.1,
					 * no host to give a key) */
#define CTRL_LL_FEAT_ENC 0x01U		/* LE Encryption (bit 0), added with a host (M4.2 part B);
					 * no LE Ping (bit 4): no authenticated payload timeout */
#define CTRL_ACL_N       4U		/* host ACL packets of up to CTRL_LL_MAX bytes the link
					 * layer queues (HCI LE Read Buffer Size) */
#define CTRL_MISS_N      32U		/* missed anchors kept (OWN MISSES) */
#define CTRL_LL_DATA_LOG 16U		/* bytes of a data PDU kept for the report */
#define CTRL_LL_CTRL_MAX 27U		/* the longest LL control PDU (LL_ENC_REQ is 23) */

enum ctrl_link_state { CTRL_LINK_OFF, CTRL_LINK_ARMED, CTRL_LINK_UP };

/* why a link ended (the reason code is the Core spec's error code) */
enum ctrl_link_why {
	CTRL_WHY_NONE, CTRL_WHY_PEER, CTRL_WHY_LOCAL, CTRL_WHY_SUP_HW, CTRL_WHY_SUP_SW,
	CTRL_WHY_EST, CTRL_WHY_INSTANT, CTRL_WHY_WIDEN, CTRL_WHY_STOP, CTRL_WHY_PLAN, CTRL_WHY_MIC,
};

/* the encryption of the link (M4.2 part B, Core spec Vol 6, Part B, 5.1.3) */
enum ctrl_enc {
	CTRL_ENC_OFF,			/* plain */
	CTRL_ENC_RAND,			/* LL_ENC_REQ in: our SKDs and IVs wanted (main context) */
	CTRL_ENC_WAIT,			/* LL_ENC_RSP queued, the host asked for the key */
	CTRL_ENC_START,			/* the key loaded, RX decryption on, LL_START_ENC_REQ queued */
	CTRL_ENC_ON,			/* both ways encrypted */
	CTRL_ENC_PAUSING,		/* LL_PAUSE_ENC_REQ in, our LL_PAUSE_ENC_RSP queued, RX off */
	CTRL_ENC_PAUSED,		/* both ways plain again, a new LL_ENC_REQ awaited */
};

struct ctrl_link_stats {
	uint32_t state;			/* enum ctrl_link_state */
	uint32_t links;			/* links set up since the bring up */
	uint32_t refused;		/* CONNECT_IND refused (a parameter out of range) */
	uint8_t peer[6], peer_type;	/* InitA, least significant byte first; TxAdd */
	uint32_t aa, crc;		/* access address, CRC init */
	uint32_t interval, latency, timeout;	/* in force for the newest planned event */
	uint32_t win_size, win_off, hop, sca, chans;	/* chans: used data channels */
	uint32_t ev;			/* event counter of the next event to plan */
	uint32_t events;		/* events planned (entries written) */
	uint32_t anchors, missed;	/* events heard (anchor captured), not heard */
	uint32_t stray, trunc, skipped;	/* anchor matching no event; event without its lead;
					 * events whose time passed before they were planned */
	uint32_t established;		/* first event heard (0x4F0154 bit 0) */
	uint32_t rx, rx_ctrl, rx_data;	/* PDUs received (not empty), of them control, data */
	uint32_t rx_bad, rx_drop;	/* bad length walk; software queue full */
	uint32_t rep_lost;		/* reports lost (their ring was full) */
	uint32_t tx, tx_queued;		/* control PDUs acknowledged; queued */
	uint32_t procs;			/* LL control procedures done */
	uint32_t max_tx, max_rx;	/* payload limits in force (27, or after LL_LENGTH) */
	uint32_t a84, a88;		/* last values written */
	uint32_t reason, why;		/* last end: error code, enum ctrl_link_why */
	uint32_t up_us;			/* uptime of the last link setup */
	uint32_t tx_data, acl_in, acl_done;	/* data PDUs acknowledged; to and from the host
						 * (M4.2: ACL packets up; host packets all sent) */
	uint32_t ltk_req, ltk_guard;	/* LTK requests to the host; links ended by the bond
					 * safety guard (negative reply; CTRL_KEY_MISSING 1:
					 * after a pause) or a failed key setup */
	uint32_t enc;			/* enum ctrl_enc */
	uint32_t enc_starts, enc_refresh;	/* encryption starts done; of them key refreshes */
	uint32_t enc_irq;		/* 0x4F0154 bit 4 seen (the MIC failure, inferred) */
	/* plan 20 M8.2 S3 (the LE link lost by timeout after a stall of our long
	 * replies): per event pushed with our PDU in flight, the room the event's
	 * entries leave after the expected anchor against the time the exchange
	 * needs (the central's empty PDU, T_IFS, ours with header, MIC and CRC) */
	uint32_t tx_ev;			/* events pushed with our PDU in flight */
	uint32_t tx_short;		/* of them, room under need */
	uint32_t tx_room_min;		/* the least room with a PDU over 27 bytes in flight
					 * (us; 0xFFFFFFFF: none) */
	uint32_t tx_need_max;		/* the most a PDU in flight needed (us) */
	uint32_t tx_hold_max;		/* the most events one PDU stayed in flight */
};

enum ctrl_rep_kind { CTRL_REP_UP, CTRL_REP_DOWN, CTRL_REP_RX, CTRL_REP_TX, CTRL_REP_DATA,
		     CTRL_REP_REFUSED };

struct ctrl_link_rep {			/* one report for the main loop */
	uint32_t us;			/* uptime when it happened */
	uint16_t ev;			/* event counter then */
	uint8_t kind;			/* enum ctrl_rep_kind */
	uint8_t llid, len, n;		/* PDU: LLID, payload length, bytes kept in b */
	uint8_t b[CTRL_LL_CTRL_MAX];	/* the PDU payload (data: its first bytes); DOWN: reason,
					 * why; REFUSED: the field that failed */
};

void ctrl_link_init(void);		/* off, counters cleared (bring up) */
/* Main context: connectable advertising on (the CONNECT_IND path armed) or
 * off; nothing is written. */
void ctrl_link_arm(uint32_t on);
uint32_t ctrl_link_state(void);		/* enum ctrl_link_state */
/* ISR: 0x4F0164 bit 8 (written back by the caller): the CONNECT_IND, the
 * link setup, the ring switched to the link (ctrl_ring_set_link) */
void ctrl_link_connect(uint64_t now);
/* ISR: the statuses of LE connection 0 (0x4F0154, written back by the caller) */
void ctrl_link_lec(uint32_t s, uint64_t now);
/* ISR: the status of data slot 1 (0x4F0142, read by the caller) */
void ctrl_link_slot(uint32_t s, uint64_t now);
/* ISR, the ring refill: the first halfword of the entry that runs in clock
 * count t (0: none, the ring pads it), its second in *h1 */
uint32_t ctrl_link_entry(uint32_t t, uint32_t *h1);
/* ISR, the ring refill, right after ctrl_link_entry(t) gave 0: 1 when the
 * link's next event has its lead within CTRL_LE_GUARD counts after t (read
 * only: the plan ctrl_link_entry made) */
uint32_t ctrl_link_soon(uint32_t t);
/* ISR, the ring refill after its batch: c the clock count now */
void ctrl_link_refill_done(uint32_t c);
/* Main context: LL_TERMINATE_IND queued (reason 0x13); 0 no link */
uint32_t ctrl_link_disconnect(void);
/* After ctrl_hw_stop: the link (if any) is gone with the radio */
void ctrl_link_halt(void);
void ctrl_link_get(struct ctrl_link_stats *s);
uint32_t ctrl_link_pop(struct ctrl_link_rep *r);	/* main context: 1 a report taken */

/*
 * The HCI side of the link (plan 20 M4.2, ctrl_hci.c). The hooks run in the
 * handler (ISR safe, never blocking); no hooks (NULL): the link layer of
 * M4.1 alone, as in the CTRL=own build.
 *   up       the link is set up (LE Connection Complete), before its first
 *            event
 *   down     the link ended, with its error code (Disconnection Complete);
 *            the host's queued packets are dropped with it
 *   acl_in   a data PDU from the central: LLID 2 starts an L2CAP PDU, 1
 *            continues it (the payload only valid during the call)
 *   acl_done a host packet (ctrl_link_acl_put) has gone out whole
 *   update   the connection update took effect (its instant)
 *   length   the data length changed (our LL_LENGTH_RSP was acknowledged)
 *   ltk_req  LL_ENC_REQ arrived and our LL_ENC_RSP is queued: the host is
 *            asked for the key (main context, from ctrl_link_enc_rand); data
 *            PDUs wait until the encryption start is done
 *   enc      the encryption start is done (our LL_START_ENC_RSP queued):
 *            refresh 0 Encryption Change, 1 Encryption Key Refresh Complete
 *   aes      AES-128 of pt under key, both least significant byte first (the
 *            engine; main context only); 1 ok
 */
struct ctrl_acl {			/* a host ACL packet queued in the link layer */
	uint16_t n, at;			/* length; bytes sent */
	uint8_t start;			/* it begins an L2CAP PDU */
	uint8_t b[CTRL_LL_MAX];
};

struct ctrl_link_hooks {
	void (*up)(const struct ctrl_link_stats *l);
	void (*down)(uint32_t reason);
	void (*acl_in)(uint32_t llid, const uint8_t *b, uint32_t len);
	void (*acl_done)(void);
	void (*update)(uint32_t interval, uint32_t latency, uint32_t timeout);
	void (*length)(uint32_t tx, uint32_t rx);
	void (*ltk_req)(const uint8_t rand[8], uint32_t ediv);
	void (*enc)(uint32_t refresh);
	uint32_t (*aes)(const uint8_t key[16], const uint8_t pt[16], uint8_t out[16]);
};
/* main context, link off: the hooks and the queue of CTRL_ACL_N host
 * packets (the HCI layer's, from the heap: .bss has no room; NULL: none) */
void ctrl_link_set_hooks(const struct ctrl_link_hooks *h, struct ctrl_acl *q);
/* Main context: one host ACL packet (n <= CTRL_LL_MAX bytes of L2CAP; start:
 * it begins an L2CAP PDU) queued, sent as data PDUs of the length in force;
 * 0 no link or CTRL_ACL_N packets queued already. */
uint32_t ctrl_link_acl_put(const uint8_t *b, uint32_t n, uint32_t start);
/* Main context: LL_TERMINATE_IND with this error code queued; 0 no link */
uint32_t ctrl_link_terminate(uint32_t reason);
/* Main context: 1 an LL_ENC_REQ waits for our random SKDs and IVs, which
 * ctrl_link_enc_rand gives; it then queues LL_ENC_RSP and calls ltk_req. */
uint32_t ctrl_link_enc_due(void);
void ctrl_link_enc_rand(const uint8_t skds[8], const uint8_t ivs[4]);
/* Main context, the host's answer to ltk_req: a key (16 bytes, least
 * significant byte first) starts the encryption (the session key with the
 * aes hook, the crypto context, LL_START_ENC_REQ); 2 the AES engine failed
 * (the link ends with LL_TERMINATE_IND 0x13). No key, CTRL_KEY_MISSING 0:
 * the link ends with LL_TERMINATE_IND 0x13, never LL_REJECT_EXT_IND with
 * 0x06 (key missing), which may make a phone delete its bond (the bond
 * safety guard, README); 1: LL_REJECT_EXT_IND (or LL_REJECT_IND) 0x06, the
 * link goes on unencrypted, but after a pause it ends with LL_TERMINATE_IND
 * 0x06 (the negative reply then gives 2). 0 no request waits. */
uint32_t ctrl_link_ltk_reply(const uint8_t ltk[16]);
uint32_t ctrl_link_ltk_negative(void);

struct ctrl_miss {			/* an event whose anchor was not heard */
	uint16_t ev;			/* its event counter */
	uint8_t ch;			/* its data channel */
	uint8_t pad;
	uint32_t counts;		/* clock counts from the last anchor heard before it was
					 * planned (the CONNECT_IND before any) to its lead */
};
/* Main context: the last missed anchors of the current or last link,
 * oldest first, at most n (CTRL_MISS_N kept); returns how many were copied,
 * *total the misses recorded since that link was set up. */
uint32_t ctrl_link_misses(struct ctrl_miss *m, uint32_t n, uint32_t *total);
/* channel selection algorithm 1 (Core spec Vol 6, Part B, 4.5.8.2): the
 * channel of the event after the one whose unmapped channel was *last */
uint32_t ctrl_csa1(uint32_t *last, uint32_t hop, const uint8_t map[5]);

/* ---- ctrl_hci.c: the HCI layer (plan 20 M4.2, CTRL_HCI only) ---------------- */

/* bt.h's bt_hw_* interface and hci_link.h's ctrl_hci_cmd, ctrl_hci_acl; and
 * the AES engine on its own (LE Encrypt; the host tests): AES-128 of pt
 * under key, both least significant byte first; 1 ok */
uint32_t ctrl_hci_aes(const uint8_t key[16], const uint8_t pt[16], uint8_t out[16]);
/* AES-128 of one block in software, most significant byte first (FIPS-197; aes128.c, plan 20
 * M8.2 S3: the hardware engine hung when a run met an A2DP stream) */
void aes128_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);
/* OWN MISSES and the safety rules (ctrl_cmd.c): an OWN START session runs */
uint32_t own_session(void);

/* ---- ctrl_ring.c: the slot ring and the IRQ 9 handler ----------------------- */

#define CTRL_RING_N      40U		/* entries, never fewer (recipe section 5 item 6) */
#define CTRL_DELAY_MAX   8U		/* advDelay 0..8 ticks (0..10 ms) */
#define CTRL_REQ_SEQ     1U		/* stop request: sequencer end status 0x4F0178 bit 0 */
#define CTRL_REQ_STORM   2U		/* stop request: CTRL_NONE_MAX handler runs in a row with no
					 * status we serve (line 9 masked in the handler) */
#define CTRL_REQ_RXSTORM 4U		/* stop request: more than CTRL_RX_RUN_MAX packets (or data
					 * slot statuses) between two refills (line 9 masked,
					 * receive enable off) */
#define CTRL_NONE_MAX    32U

struct ctrl_stats {			/* of the running or the last session */
	uint32_t irq, irq_max_us;	/* handler runs, longest */
	uint32_t timer, ring, le, lec, seq, none;	/* runs per source (none: no status) */
	uint32_t slot;			/* runs with a status of data slot 1 (the link, M4.1) */
	uint32_t none_run;		/* runs in a row with no status we serve */
	uint32_t rx, rx_run;		/* runs that took a received packet (scan) or a data slot
					 * status (link); since the last refill */
	uint32_t refills, late, events;	/* late: the read index had passed the write index;
					 * events: scan windows while scanning */
	uint32_t st160, st164, st154;	/* every status bit seen (OR) */
	uint32_t st142;			/* data slot 1 status bits seen (OR) */
	uint32_t st178;			/* the sequencer end status that stopped it */
	uint32_t stop_req;		/* CTRL_REQ_*, for the poll in main context */
	uint32_t cl, st162, pico;	/* classic (M5.1): runs with 0x4F0162 bits, the bits seen
					 * (OR), piconet clock events */
};

/* The interrupt statuses at a storm stop (CTRL_REQ_STORM; plan 20 M8.2 S3:
 * device 1 stopped 21 ms after an LE MIC failure with no status of ours
 * pending, the source unknown): read once by the handler when the run of
 * CTRL_NONE_MAX starts the stop, only the registers BBLib2's handler reads
 * (m0-control.md 2: data slots 0..6, the LE connection words, ring, timers,
 * classic, LE, piconets 0..2, voice, the sequencer end), each nonzero one
 * kept with its enable (0x4F0100 + the same offset) */
#define CTRL_STORM_KEEP 8U
struct ctrl_storm {
	uint8_t n;			/* statuses kept */
	uint8_t more;			/* nonzero ones past CTRL_STORM_KEEP */
	uint8_t off[CTRL_STORM_KEEP];	/* offset from 0x4F0140 */
	uint16_t st[CTRL_STORM_KEEP];	/* the status as read */
	uint16_t en[CTRL_STORM_KEEP];	/* its enable */
};
void ctrl_storm_get(struct ctrl_storm *s);
/* the kept statuses as " 4f0142=0040/00d6 ..." (status/enable), or " none";
 * returns the length */
uint32_t ctrl_storm_text(char *b, uint32_t size);

void ctrl_isr(void);			/* IRQ 9 (installed by M9) */
void ctrl_ring_init(void);		/* after M8: state and counters cleared */
/* M25: the advertising ring through timer 2 (D13, then E1 in the ISR),
 * events interval_ticks plus 0..8 ticks apart. */
void ctrl_ring_start(uint32_t interval_ticks, uint32_t seed);
/* The scan ring through timer 2 as advertising: windows of win_ticks kind
 * 0x83 entries on 37, 38, 39 in turn, one every interval_ticks (>= win_ticks),
 * idle padding between (m3-scan-trace.md section 3). */
void ctrl_ring_start_scan(uint32_t win_ticks, uint32_t interval_ticks);
/* ISR: on 1 the ring plans the link's events (ctrl_link_entry), on 0 it pads
 * every entry; either way the entries already given to the hardware that
 * are not idle get their first halfword made idle (kind 1, a single
 * halfword write) */
void ctrl_ring_set_link(uint32_t on);
uint32_t ctrl_ring_running(void);
void ctrl_get_stats(struct ctrl_stats *s);

/* ring entries planned so far since the ring start (the count of the entry
 * at the write index); main context or handler */
uint32_t ctrl_ring_count(void);
/* main context: classic entries in the ring (ctrl_cl_entry) on or off. On:
 * the ring is started (timer 2) if it is not running, padding every entry
 * that is neither an advertising event nor classic. Off: the classic entries
 * already handed to the hardware are made idle (one halfword each). */
void ctrl_ring_classic(uint32_t on);
/* ISR: the entries already handed to the hardware that are not LE get the
 * classic entry of their count at once (the page scan hit: the link's) */
void ctrl_ring_cl_now(void);
/* main context or handler: the ring count of the entry that runs in count
 * clk of the clock 0x4F0808 (the entry at the read index runs in the
 * clock's next count) */
uint32_t ctrl_ring_count_at(uint32_t clk);

/* ---- ctrl_classic.c, ctrl_l2cap.c: classic (plan 20 M5.1, M5.2) ----------- */

/* the constants in both builds (test/host_ctrl.c's model, also included by
 * the CTRL_HCI host tests); M5.1's functions (no host, with ctrl_l2cap.c)
 * in CTRL=own, M5.2's (the host's side) in CTRL=own HOST=1 */
#define CTRL_CL_NAME     "TimeBox-Own"	/* LMP_name_res and the EIR */
#define CTRL_CL_COD      0x240414U	/* class of device, as the stock firmware's (never a
					 * literal word in the image: it would read as an
					 * address in a BBLib2 range to check.py; halfwords and
					 * the text below) */
#define CTRL_CL_COD_TEXT "240414"
#if CTRL_HCI
#define CTRL_CL_SLOT     3U		/* data slot k of the page scan and the link: with a host
					 * the LE link keeps data slot 1 at the same time (M5.2;
					 * BBLib2 gives each link its own slot, m5-ring.md 1) */
#else
#define CTRL_CL_SLOT     1U		/* data slot k of the page scan and the link */
#endif
#define CTRL_CL_EIR_SLOT 2U		/* data slot of the inquiry response's EIR */
#define CTRL_CL_P        1U		/* air slot (piconet) P of the scans and the link */
#define CTRL_CL_FRAME    680U		/* largest L2CAP frame either way (basic header + 676) */
#define CTRL_CL_MTU      672U		/* our L2CAP MTU (Core spec default) */
/* AFH as slave (plan 20 M6.2, m6-afh.md 4; ctrl_classic.c), pure, any
 * context: the table of used channels of a 10 byte map (even channels
 * ascending, then odd, zeros after; an empty map: 0, 2, .., 38), returns N;
 * the hop kernel's E of a LAP (its odd bits); a set's control word without
 * bit 15 for N, the mode and the instant in counts */
uint32_t ctrl_afh_table(const uint8_t map[10], uint8_t tab[79]);
uint32_t ctrl_afh_e(uint32_t lap);
uint32_t ctrl_afh_ctl(uint32_t n, uint32_t mode, uint32_t inst, uint32_t e);

/* PAGE (M5.4, with a host only): our page train runs (Create Connection) */
enum ctrl_cl_state { CTRL_CL_OFF, CTRL_CL_SCAN, CTRL_CL_UP, CTRL_CL_DONE, CTRL_CL_PAGE };

/* ---- both builds --------------------------------------------------------- */

uint32_t ctrl_cl_state(void);		/* enum ctrl_cl_state */
/* ISR: 0x4F0162 (read by the caller); 1 a status of ours was served */
uint32_t ctrl_cl_scan_irq(uint32_t s);
/* ISR: the status of the classic data slot (0x4F0140 + 2 CTRL_CL_SLOT, read by
 * the caller) */
void ctrl_cl_slot(uint32_t s);
/* ISR: the piconet P clock event status (0x4F0168 + 2P, read by the caller) */
void ctrl_cl_pico(uint32_t s);
/* ISR, the ring refill: the first halfword of the classic entry of count n
 * (entries since the ring start), 0 none; the second in *h1 */
uint32_t ctrl_cl_entry(uint32_t n, uint32_t *h1);
/* ISR, the ring refill: classic's entry of count n went to LE (or was left
 * idle) instead; counted when it was a page scan entry */
void ctrl_cl_taken(uint32_t n);
/* ISR, the ring refill: where an advertising event of len counts planned
 * at count n may go: n, or the count just after the page scan window it
 * would fall in, whose counts it would take (plan 20, the soak's slow
 * phone reconnects: a cut window answers a page 1.28 s later, m8-plan
 * 11.5); the moves counted in the heartbeat */
uint32_t ctrl_cl_ps_clear(uint32_t n, uint32_t len);
/* ISR, the ring refill: count n's classic entry comes within CTRL_LE_GUARD
 * counts before an LE entry; 1: leave it idle (M6.4: a master link, where
 * an LE entry inside the slave's multi slot reply loses that reply: the
 * hardware acknowledges it, m6-plan.md 11.1), 0: the classic entry */
uint32_t ctrl_cl_guard(uint32_t n);
#ifndef CTRL_LE_GUARD		/* build.sh CTRL_DEFS may set it: 0 turns the guard off */
#define CTRL_LE_GUARD    2U		/* counts: a DH5 reply ends 2 counts after the poll's */
#endif
/* ISR, after a refill's batch: supervision backstop, bit 0 re arm, the
 * detach timeout */
void ctrl_cl_refill_done(uint32_t n);
uint32_t ctrl_cl_link_up(void);
/* OWN MUTE (plan 20 M6.1): the classic link's entries idle for s seconds
 * (s x 800 counts): neither side hears the other, a real supervision
 * timeout if s is long enough; 0: no classic link up */
uint32_t ctrl_cl_mute(uint32_t s);
/* classic scans, pages or holds a link (the handler reads 0x4F0162) */
uint32_t ctrl_cl_on(void);
/* Main context: the report timer's work (LMP answered, the handler's events,
 * a clock shift written, the held receive buffer taken; with a host also
 * the scans again after a link). 1 classic is still on, 0 it is off. */
uint32_t ctrl_cl_poll(void);
/* After ctrl_hw_stop (or classic done): the state freed, nothing written */
void ctrl_cl_halt(void);
/* Main context: only the handler's events printed (no register access: also
 * after the radio stopped) */
void ctrl_cl_lines(void);
#define CTRL_CL_DETACH_COUNTS 1600U	/* 2 s */

#if !CTRL_HCI
/* ---- M5.1, no host (CTRL=own) --------------------------------------------- */

/* A new classic test BD_ADDR (least significant byte first; OWN START): 48
 * random bits, the LAP outside the reserved 0x9E8B00..0x9E8B3F, never the
 * unit's own addresses of bt_addr.h. */
void ctrl_cl_new_addr(uint32_t seed);
const uint8_t *ctrl_cl_addr(void);
/* Main context: page scan (and with disc inquiry scan with the EIR) on, the
 * state allocated from the heap. 1 ok; 0 the clock stopped (a command
 * write); 2 no memory. */
uint32_t ctrl_cl_start(uint32_t disc);
uint32_t ctrl_cl_slot_busy(void);	/* data slot 1 is classic's (scanning or a link) */
/* Main context: the scans off (time over or CLASSIC STOP without a link) */
void ctrl_cl_scan_stop(void);
/* Main context: LMP_detach (0x13) queued; the link ends when it is
 * acknowledged (reason 0x16) or after CTRL_CL_DETACH_COUNTS. 0 no link. */
uint32_t ctrl_cl_disconnect(void);
/* Main context: "@@OWNCLASSIC ..." (OWN STATUS) */
void ctrl_cl_status(void);

/* ctrl_l2cap.c (main context only) */
void ctrl_l2_reset(void);		/* a new link: no channel */
/* a whole L2CAP frame from the master (basic header included) */
void ctrl_l2_frame(const uint8_t *b, uint32_t n, uint32_t ms);
/* the classic side: a whole L2CAP frame queued to the master; 0 no room */
uint32_t ctrl_cl_acl_put(const uint8_t *b, uint32_t n);
struct ctrl_l2_stats {
	uint32_t frames, sig, bad, echo_req, conn_ok, conn_refused, cfg, disc, data, data_bytes,
		 sent, drop, open;
};
void ctrl_l2_get(struct ctrl_l2_stats *s);
#else
/* ---- M5.2, with the host (CTRL_HCI): ctrl_classic.c's side ------------------ */

#define CTRL_CL_ACL_LEN  339U		/* classic host ACL packets: length (HCI Read Buffer Size) */
#define CTRL_CL_ACL_N    3U		/* and count */
#define CTRL_CL_KEY_MIN  7U		/* encryption key sizes we accept (Core spec: at least 7) */
#define CTRL_CL_KEY_MAX  16U

/* data slot 1 is never classic's with a host (classic has data slot 3) */
static inline uint32_t ctrl_cl_slot_busy(void)
{
	return 0;
}

/* Main context (bt_hw_init): the state from the heap, every host setting
 * at its default, our BD_ADDR (least significant byte first). 1 ok, 0 no
 * memory. */
uint32_t ctrl_cl_open(const uint8_t bd[6]);
/* the host's settings (HCI commands); scan: bit 0 inquiry scan, bit 1 page
 * scan. ctrl_cl_set_scan: 0 ok, else an HCI error code */
uint32_t ctrl_cl_set_scan(uint32_t scan);
uint32_t ctrl_cl_get_scan(void);
/* Main context, the heartbeat: "hb: own scans ..." (the scan state, the page
 * scan counters since boot, the ring's late refills); nothing while the radio
 * is off */
void ctrl_cl_heartbeat(void);
void ctrl_cl_set_cod(uint32_t cod);
uint32_t ctrl_cl_get_cod(void);
void ctrl_cl_set_name(const uint8_t name[248]);
const uint8_t *ctrl_cl_get_name(void);	/* 248 bytes */
void ctrl_cl_set_eir(const uint8_t eir[240]);
void ctrl_cl_set_host_feat(uint32_t ssp, uint32_t le, uint32_t simul);
/* the per link commands: 0 ok (the events follow), else the HCI error code
 * of the command's Command Status or Command Complete */
uint32_t ctrl_cl_accept(const uint8_t bd[6]);
uint32_t ctrl_cl_reject(const uint8_t bd[6], uint32_t reason);
uint32_t ctrl_cl_link_key(const uint8_t bd[6], const uint8_t *key);	/* NULL: negative */
uint32_t ctrl_cl_auth(void);
uint32_t ctrl_cl_encrypt(uint32_t on);
uint32_t ctrl_cl_features(int32_t page);	/* -1: Read Remote Supported Features */
uint32_t ctrl_cl_key_size(uint32_t *size);
/* M5.3, Secure Simple Pairing: the host's IO Capability Request Reply (io:
 * IO capability, OOB data present, authentication requirements) or its
 * Negative Reply (io NULL, its reason); User Confirmation Request Reply
 * (yes 1) or Negative Reply (0) */
uint32_t ctrl_cl_io_reply(const uint8_t bd[6], const uint8_t io[3], uint32_t reason);
uint32_t ctrl_cl_user_reply(const uint8_t bd[6], uint32_t yes);
uint32_t ctrl_cl_disconnect(uint32_t reason);
/* M5.4, Create Connection: we page bd (least significant byte first) with
 * the page scan repetition mode psrm (0..2) and the clock offset, for
 * page_to slots, and are the master of the link (allow_rs: the peer may
 * switch roles during the setup, ctrl_classic.c). 0 the page runs (or, the
 * phone's own page made a link with bd just before: Connection Complete
 * 0x0B at once); 0x0C a page or a link with another device; 0x12 psrm out
 * of range; 0x03 a command write found the clock stopped. Connection
 * Complete follows: 0 with the link set up, 0x04 at the page timeout, the
 * slave's reason when it refuses the host connection. */
uint32_t ctrl_cl_page(const uint8_t bd[6], uint32_t psrm, uint32_t clkofs, uint32_t page_to,
		      uint32_t allow_rs);
/* Write Default Link Policy Settings: bit 0 allows a role switch the peer
 * asks for after the connection setup (before it, Create Connection's
 * allow_rs decides) */
void ctrl_cl_set_policy(uint32_t policy);
/* ISR: timer 3 ran out (0x4F0160 bit 3, its enable already off): the role
 * switch is armed two counts before its instant */
void ctrl_cl_timer(void);
/* Create Connection Cancel (bd NULL: HCI Reset, nothing to the host): 0 the
 * page stopped, Connection Complete 0x02 follows; 0x0B Connection Complete
 * went up already; 0x02 no page to bd */
uint32_t ctrl_cl_page_cancel(const uint8_t *bd);
/* one host ACL packet (n <= CTRL_CL_ACL_LEN; start: it begins an L2CAP PDU);
 * 0 no link or CTRL_CL_ACL_N queued already */
uint32_t ctrl_cl_acl_put(const uint8_t *b, uint32_t n, uint32_t start);
const uint8_t *ctrl_cl_peer(void);	/* the link's peer (valid while it is up) */
/* LMP features page 0 (also HCI Read Local Supported Features) */
extern const uint8_t ctrl_cl_feat0[8];

/* ctrl_hci.c's side, called by ctrl_classic.c: the HCI events of the
 * classic link (the event mask applied there). ISR safe: _down, _acl_in,
 * _acl_done, _conn_done; the rest from the main context. */
void ctrl_hci_cl_conn_req(const uint8_t bd[6], uint32_t cod);
void ctrl_hci_cl_conn_done(uint32_t status, const uint8_t bd[6]);
void ctrl_hci_cl_down(uint32_t reason);
/* an ACL payload from the master (LLID 2 starts an L2CAP PDU, 1 continues
 * it) into the HCI ring; 0 no room (the packet is held) */
uint32_t ctrl_hci_cl_acl_in(uint32_t llid, const uint8_t *b, uint32_t n);
void ctrl_hci_cl_acl_done(void);
void ctrl_hci_cl_key_req(const uint8_t bd[6]);
void ctrl_hci_cl_auth(uint32_t status);
void ctrl_hci_cl_enc(uint32_t status, uint32_t on);
/* page -1: Read Remote Supported Features Complete, else Read Remote
 * Extended Features Complete */
void ctrl_hci_cl_features(uint32_t status, int32_t page, uint32_t max, const uint8_t f[8]);
/* M5.3: IO Capability Request (masked: as a negative reply 0x18), IO
 * Capability Response (the peer's), User Confirmation Request (masked: as
 * a negative reply), Simple Pairing Complete, Link Key Notification (the
 * key as HCI carries it, least significant byte first) */
void ctrl_hci_cl_io_req(const uint8_t bd[6]);
void ctrl_hci_cl_io_rsp(const uint8_t bd[6], uint32_t io, uint32_t oob, uint32_t auth);
void ctrl_hci_cl_user_conf(const uint8_t bd[6], uint32_t value);
void ctrl_hci_cl_sp_done(uint32_t status, const uint8_t bd[6]);
void ctrl_hci_cl_key_note(const uint8_t bd[6], const uint8_t key[16], uint32_t type);
/* Role Change (main context): role 0 master, 1 slave */
void ctrl_hci_cl_role(uint32_t status, const uint8_t bd[6], uint32_t role);
/* n random bytes from ctrl_rng.c (LE Rand's source); refused: zeros (LE
 * Rand itself answers Hardware Failure), and the radio stops at the next
 * process pass */
void ctrl_hci_rand(uint8_t *out, uint32_t n);

/* ---- ctrl_rng.c: the random generator (plan 20 M8.0; main context only) ---- */

#define CTRL_RNG_MIC    0U		/* sources: the microphone */
#define CTRL_RNG_VBAT   1U		/* the battery voltage ADC */
/* the known answer test, then the first seed collected (bt_host_boot; once) */
void ctrl_rng_boot(void);
uint32_t ctrl_rng_ready(void);		/* instantiated */
/* the first seed's collection run here (delay_ms(1) between its steps, a
 * pending retry at once) until ready or max_ms; returns ready */
uint32_t ctrl_rng_wait(uint32_t max_ms);
/* one pool from src (the microphone falls back to VBAT), in the background;
 * reply: an "@@OWNRNG reseed ..." line at its end. 0: not ready */
uint32_t ctrl_rng_reseed(uint32_t src, const char *why, uint32_t reply);
/* n bytes (at most 1024), add (may be 0) the additional input; 1 ok, 0
 * refused (not ready, or 2^24 requests since the last seed) */
uint32_t ctrl_rng_generate(uint8_t *out, uint32_t n, const uint8_t *add, uint32_t add_n);
void ctrl_rng_status(void);		/* the "@@OWNRNG ..." line of OWN RNG */
#endif

/* OWN ENTROPY MIC's block buffer (ctrl_cmd.c), shared with ctrl_rng.c: the
 * one that has the microphone open owns it */
extern int16_t own_mic_buf[];

/* xorshift32 (Marsaglia): the advertising delay and the address; s != 0 */
static inline uint32_t ctrl_rand(uint32_t *s)
{
	uint32_t x = *s;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*s = x;
	return x;
}
#endif

#endif
