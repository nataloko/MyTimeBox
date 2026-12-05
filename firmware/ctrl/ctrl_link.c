/*
 * ctrl_link.c: the LE peripheral link layer of our own controller (plan 20
 * M4.1, analysis/bt/ctrl/m4-plan.md section 2). Clean room: written from
 * m4-conn-trace.md (what BBLib2 wrote and read in the emulator while a
 * scripted central held a connection), m4-applink-unit.md (unit 1 holding
 * our app's link), the M0 notes and the Bluetooth Core Specification (Vol
 * 6, Part B: 2.3.3.1 CONNECT_IND, 2.4 the data channel PDU, 4.5 the
 * connection state, 5.1 the LL control procedures), never from the vendor
 * code. One connection: LE connection j = 0 (record 0x4F0A80, enables
 * 0x4F0114, status 0x4F0154) on data slot 1 (the advertiser's), as the
 * trace shows.
 *
 *   connect   0x4F0164 bit 8 while connectable advertising runs
 *             (ctrl_link_arm): the enable 0x4F0124 bit 8 cleared (one
 *             connect per arming), the capture pair (the end of the
 *             CONNECT_IND), the header byte 0x4F0A0C, InitA 0x4F1036 and
 *             the LLData 0x4F10E6 read; a parameter out of range refuses
 *             the connect silently (the enable set again, advertising goes
 *             on). Else the access address to 0x4F1008, the CRC init to
 *             0x4F1714, the ring switched to the link, and the setup of
 *             m4-conn-trace.md 3.4 in its order, all in the handler (the
 *             vendor does it in its next process pass)
 *   events    planned in the ring refill (ctrl_link_entry), one event
 *             ahead: a lead entry (kind 1, 0x2B01; the first event's lead
 *             carries its channel) then 2 or 3 entries of kind 0x85 with
 *             the data channel in bits 8..14, all with 0x2001 (data slot 1,
 *             low bits 1). The channel is channel selection algorithm 1
 *             (ctrl_csa1). The time comes from the newest anchor heard of
 *             an event at least two events back (before any: the
 *             CONNECT_IND and the transmit window). The widening: the time
 *             since then in whole milliseconds plus one, times both clock
 *             accuracies (ours 500 ppm), in microseconds rounded down,
 *             plus 1; event 0 counts the transmit window offset only. The
 *             receive window opens the widening before the expected
 *             anchor, 45 us more for an event planned from an anchor. A
 *             window that would open in the first 128 us of a count (the
 *             radio lead 0x4F0A44 + 8) opens 240 us (twice the lead)
 *             earlier.
 *             The first 0x85 entry runs in the count where the window
 *             opens, 0x4F0A84 = 0x800 + the microseconds into that count,
 *             0x4F0A88 = 0x8000 | field << 11 with field = 1 + the counts
 *             from that count to the count of the window's end, which is
 *             where it would open before that move + twice the widening +
 *             one count; planned from the CONNECT_IND: transmit window
 *             size + 1 (+ 1 per count the window opens earlier). Entries:
 *             the field, 3 for field 2 after LL_LENGTH allowed long PDUs,
 *             more when the window needs it, and (plan 20 M8.2 S3) enough
 *             to reach the expected anchor plus the central's empty PDU,
 *             T_IFS and our longest PDU (+ 40 us) once our PDUs may be long. This is BBLib2's rule
 *             (m4-plan.md 9.2, checked against its placement in the
 *             emulator: every anchor position, intervals 10 to 80, all
 *             clock accuracies, missed events) and every value of the
 *             trace (0x0AED 0x9800, 0x0AAE 0x9800, 0x0BD3 0x9000, at the
 *             update instant 0x0BC8, then 0x0BBD) *(inferred: what the
 *             fields mean)*. The pair is
 *             written in the refill that writes the lead, unless the event
 *             before has not finished: then at its window closed status or
 *             a later refill
 *   anchors   0x4F0154 bit 2: the capture pair (count = 0x4F0A48 >> 2,
 *             microseconds = 0x4F0A40 >> 2) matched to the event whose
 *             entries hold that count. Bit 0 (established): 0x4F0A8E =
 *             timeout x 4, 0x4F0A0E = 0. Bit 5 (window closed): 0x4F0A80
 *             bit 0 set, then the pending work below. Bit 3: the hardware
 *             supervision count ran out: the link ends (0x08). Our own
 *             backstop: no anchor for the supervision timeout (0x08), none
 *             in 6 intervals after the transmit window (0x3E)
 *   data      0x4F0142 bits 1, 2, 4: the RX buffer holds header, length,
 *             payload PDUs up to the total at +6; only the LLID is used
 *             (SN, NESN, MD are the hardware's); +6 = 0 and the RX flag
 *             0x4F0404 = 0 re arm it. LL control PDUs go to a small queue,
 *             data PDUs (LLID 1, 2) are counted, their first bytes
 *             reported and, with the HCI layer (M4.2), passed up whole.
 *             TX: one PDU at a time through the TX descriptor (0x4F020C =
 *             1, the buffer after the one 0x4F020E names, type 0, flags
 *             max payload << 8 | 0xF for LL control, | 0x4 | LLID for data
 *             (m4-conn-trace.md 5.2), offset, length, then its flag 0);
 *             bits 6, 7: done when +6 reads 0. LL control PDUs go first;
 *             the host's ACL packets (M4.2, CTRL_ACL_N queued) are cut to
 *             the payload length in force: the first piece of an L2CAP
 *             start LLID 2, every other piece LLID 1
 *   process   the LL control answers and the TX hand over run after an
 *             event (window closed) or in a refill outside every event, so
 *             an answer goes out in the event after the request, as the
 *             vendor's (m4-conn-trace.md 6.1)
 *
 *   M4.2      the HCI layer (ctrl_hci.c) registers hooks (ctrl.h) that run
 *             here, in the handler: link up and down, ACL in, a host packet
 *             sent, the update instant, the data length, the encryption.
 *             Every missed anchor is recorded (the last CTRL_MISS_N: event
 *             counter, data channel, counts since the anchor heard before),
 *             to tell interference (misses on a few channels) from timing
 *             (misses spread)
 *   encrypt   (M4.2 part B, Core spec Vol 6, Part B, 5.1.3; the hardware's
 *             part from m4-conn-trace.md 5.4) LL_ENC_REQ: Rand, EDIV, SKDm,
 *             IVm kept; the main context gives our SKDs and IVs (LE Rand's
 *             source, ctrl_link_enc_rand), LL_ENC_RSP is queued and the host
 *             asked for the key. Its reply: SK = AES-128 of SKD = SKDm ||
 *             SKDs under the LTK (the engine as for LE Encrypt: SKD at
 *             0x4F1780, the LTK at 0x4F1790, least significant byte first),
 *             then the crypto context of data slot 1 (0x4F13B8 + 0x28 =
 *             0x4F13E0) as the vendor loads it: control word | 4 (hold), 0,
 *             SK at +4 and IV = IVm || IVs at +0x14 as they are in memory,
 *             the RX packet counter (+0x22, 6 bytes) cleared, control 5 (RX
 *             decryption on), 0x4F0114 bit 4 set; LL_START_ENC_REQ queued
 *             (it goes out plain: the TX bit is off). The central's
 *             LL_START_ENC_RSP (encrypted): control | 4, 0, SK and IV again,
 *             the TX counter (+0x1C) cleared, control 7 (TX encryption on);
 *             our LL_START_ENC_RSP queued (encrypted) and Encryption Change
 *             (or Key Refresh Complete) to the host. Received PDUs keep the
 *             MIC in their length byte but not in the buffer (the trace's
 *             reading): while control bit 0 is set the walk takes 4 off
 *             every length that is not 0. The TX descriptor length never
 *             counts the MIC (the trace). Pause (5.1.3.2): LL_PAUSE_ENC_REQ
 *             in, LL_PAUSE_ENC_RSP queued (still encrypted) and RX
 *             decryption off; the central's plain LL_PAUSE_ENC_RSP: TX off,
 *             bit 4 off; a new LL_ENC_REQ then runs the start again. Host
 *             data waits while a start or pause runs. 0x4F0154 bit 4 is read
 *             as the MIC failure *(inferred: enabled with the key, its
 *             enable still set on unit 1 after 36 s of an encrypted link, so
 *             it does not fire at the switch)*: the link ends at once with
 *             0x3D, nothing sent (5.1.3.1). At the end of a link the
 *             directions go off in the vendor's order (control 7, 6, 4).
 *             The host's negative reply, CTRL_KEY_MISSING 0: the link ends
 *             with LL_TERMINATE_IND 0x13, never LL_REJECT_EXT_IND 0x06 (key
 *             missing, on which a phone may delete its bond: the bond
 *             safety guard); 1 (5.1.3.1): LL_REJECT_EXT_IND (LL_ENC_REQ,
 *             0x06), LL_REJECT_IND 0x06 for a central without Extended
 *             Reject Indication, the link goes on unencrypted and the
 *             host's data after it; after a pause LL_TERMINATE_IND 0x06
 *
 * Every function here runs in the handler (ctrl_ring.c's ctrl_isr) except
 * ctrl_link_arm, _disconnect, _terminate, _acl_put, _ltk_*, _set_hooks,
 * _misses, _halt, _get, _pop and _init (main context, with the handler
 * kept out by crit_enter). Nothing is logged here: the reports go into a
 * ring that ctrl_cmd.c prints from the main loop.
 */
#include "platform.h"
#include "ctrl.h"

#if CTRL_OWN
#include "ctrl_reg.h"

#define LJ              0U		/* LE connection index j */
#define LE_REC          (BB_LE_LINK0 + 0x10U * LJ)
#define EN_LEC          (BB_EN_LEC + 2U * LJ)
#define EN_SLOT         (BB_EN_FIRST + 2U * CTRL_SLOT)
#define TXF(b)          (BB_TX_FLAGS + 8U * CTRL_SLOT + 2U * (b))
#define TX_CMD          (BB_TX_FLAGS + 8U * CTRL_SLOT + 4U)
#define TX_NEXT         (BB_TX_FLAGS + 8U * CTRL_SLOT + 6U)
#define TXD(b)          (EB_TXDESC + 0x10U * CTRL_SLOT + 8U * (b))
#define RXF(b)          (BB_RX_FLAGS + 4U * CTRL_SLOT + 2U * (b))
#define RXD             (EB_RXDESC + 0xCU * CTRL_SLOT)
#define H1_LINK         ((CTRL_SLOT << 13) | 1U)
#define LEAD_H0         0x2B01U		/* lead of every event after the first */

#define LEC_EST         0x0001U		/* 0x4F0154 bits (m4-conn-trace.md 4.4) */
#define LEC_ANCHOR      0x0004U
#define LEC_STO         0x0008U
#define LEC_CLOSED      0x0020U
#define LEC_ENC         0x0010U		/* bit 4: enabled with the key (inferred: MIC failure) */
#define CRYPTO          (EB_CRYPTO + 0x28U * CTRL_SLOT)	/* crypto context of data slot 1 */
#define CR_RX           0x0001U		/* its control word: RX decryption on */
#define CR_TX           0x0002U		/* TX encryption on */
#define CR_HOLD         0x0004U		/* set before the keys are written, then kept */
#define CR_TXCNT        0x1CU		/* the packet counters, 6 bytes each */
#define CR_RXCNT        0x22U
#define SLOT_RX         0x0016U		/* 0x4F0142 bits 1, 2, 4 */
#define SLOT_TX0        0x0040U		/* bit 6 + b: TX buffer b done */

#define TICK            CTRL_TICK_US
#define T_IFS           150U
#define GUARD_US        45U		/* an event planned from an anchor opens this much more
					 * before it than the widening (m4-plan.md 9.2) */
#define OWN_PPM         500U		/* our clock accuracy in the widening */
#define LEAD_US         120U		/* radio lead, 0x4F0A44 (ctrl_hw.c writes 0x78) */
#define TAIL_US         400U		/* room after the anchor for the exchange */
#define EMPTY_US        80U		/* an empty PDU on air (1M: 10 bytes) */
#define EXCH_MARGIN_US  40U		/* past our longest PDU's end (M8.2 S3) */
#define EARLY_US        (LEAD_US + 8U)	/* a window opening earlier in a count ... */
#define SHIFT_US        (2U * LEAD_US)	/* ... opens this much earlier */
#define PLAN_TRIES      64U
#define RXQ_N           8U
#define TXQ_N           4U
#define REP_N           16U
#define PL_N            4U

/* LL control opcodes (Core spec Vol 6, Part B, 2.4.2) */
enum {
	LL_CONNECTION_UPDATE_IND = 0x00, LL_CHANNEL_MAP_IND = 0x01, LL_TERMINATE_IND = 0x02,
	LL_ENC_REQ = 0x03, LL_ENC_RSP = 0x04, LL_START_ENC_REQ = 0x05, LL_START_ENC_RSP = 0x06,
	LL_UNKNOWN_RSP = 0x07, LL_PAUSE_ENC_REQ = 0x0A, LL_PAUSE_ENC_RSP = 0x0B, LL_FEATURE_REQ = 0x08, LL_FEATURE_RSP = 0x09,
	LL_VERSION_IND = 0x0C, LL_REJECT_IND = 0x0D, LL_REJECT_EXT_IND = 0x11, LL_PING_REQ = 0x12,
	LL_PING_RSP = 0x13, LL_LENGTH_REQ = 0x14, LL_LENGTH_RSP = 0x15,
};

#define LL_VERSION      CTRL_LL_VERSION
#define LL_COMPANY      CTRL_LL_COMPANY
#define LL_SUBVERSION   CTRL_LL_SUBVER
#define FEAT_ER         0x04U		/* Extended Reject Indication */
#define LL_FEATURES     CTRL_LL_FEATURES
#define LL_TIME_MAX     2120U		/* 251 bytes at 1 Mbit/s */

#define ERR_UNSUPP_REMOTE 0x1AU		/* Unsupported Remote Feature */
#define ERR_DISALLOWED    0x0CU		/* Command Disallowed */
#define ERR_MIC           0x3DU		/* Connection Terminated due to MIC Failure */
#define ERR_SUP_TIMEOUT   0x08U
#define ERR_REMOTE_USER   0x13U
#define ERR_KEY_MISSING   0x06U		/* PIN or Key Missing */
#define ERR_LOCAL_HOST    0x16U
#define ERR_INSTANT       0x28U		/* Instant Passed */
#define ERR_EST_FAILED    0x3EU		/* Connection Failed to be Established */

/* central clock accuracy codes (Core spec Vol 6, Part B, 2.3.3.1), worst ppm (words:
 * no pair of them reads as an address to check.py) */
static const uint32_t sca_ppm[8] = { 500, 250, 150, 100, 75, 50, 30, 20 };

struct plan {				/* one connection event as written into the ring */
	uint32_t lead;			/* clock count of the lead entry */
	uint32_t last;			/* of the last 0x85 entry */
	uint32_t gap;			/* counts from the newest anchor heard (or the CONNECT_IND)
					 * to the lead, when it was planned */
	uint16_t ev;			/* event counter */
	uint16_t a84, a88;
	uint8_t ch, n85, first, heard;
	uint16_t room;			/* us from the expected anchor to the end of the entries */
};

struct anc {				/* an anchor heard */
	uint32_t c, us;			/* clock count, microseconds into it */
	uint16_t ev;
	uint8_t ok;
};

struct pdu {
	uint8_t llid, len, n;
	uint8_t b[CTRL_LL_CTRL_MAX];
};

#if CTRL_HCI
/* with a host (M5.2) the block, with classic's buffers, comes from the heap
 * while the radio is on (ctrl_hw.c M6): .bss has no room for it */
static uint8_t *pool;
static void *pool_mem;
#else
static uint8_t pool[CTRL_POOL_SIZE] __attribute__((aligned(16)));
#endif

static struct {
	uint32_t state;
	struct ctrl_link_stats st;
	uint8_t map[5];
	uint32_t ivl;			/* interval of the events before a pending update */
	uint32_t timeout;		/* supervision timeout in force, 10 ms units */
	uint32_t ci_c, ci_us;		/* end of the CONNECT_IND */
	uint32_t est_c;			/* transmit window start of event 0 */
	uint32_t o0_c, o0_us, o0_field;	/* where event 0's window opened, its field */
	uint32_t ppm;			/* the central's clock accuracy */
	uint32_t last_unm;		/* channel selection */
	uint16_t next_ev;		/* next event to plan */
	struct upd {
		uint8_t on;
		uint16_t instant;
		uint32_t ivl, off, win, latency, timeout;
	} upd, upd_next;		/* upd_next: one received before upd is behind the base */
	struct {
		uint8_t on;
		uint16_t instant;
		uint8_t map[5];
	} chm;
	uint8_t sto_reload;		/* reload the hardware count once the instant is heard */
	uint16_t sto_ev;
	struct anc anc[2];		/* [0] the newest */
	struct plan p;			/* the event being written */
	uint8_t p_valid, p_pushed;
	struct plan hist[PL_N];		/* events written, the newest at (hn - 1) % PL_N */
	uint32_t hn;
	uint8_t a84_pend;		/* the newest written event's pair not written yet */
	uint32_t a84_after;		/* not before this count has passed (the event before) */
	uint8_t end_req, end_reason, end_why;
	uint8_t peer_feat, ver_sent, term_rx, term_reason, disc_req, disc_sent, disc_reason;
	uint32_t disc_c;		/* the TERMINATE we sent gives up after this count */
	uint32_t now_c;			/* clock count at the last refill */
	uint8_t tx_busy, tx_buf, tx_op, len_pend, tx_data;
	uint16_t tx_chunk;		/* bytes of the host packet in the data PDU in flight */
	uint16_t tx_len, tx_held;	/* the PDU in flight: payload bytes, events pushed since */
	uint32_t new_tx, new_rx;	/* applied when our LL_LENGTH_RSP is acknowledged */
	struct pdu rxq[RXQ_N];
	uint32_t rxq_w, rxq_r;
	struct pdu txq[TXQ_N];
	uint32_t txq_w, txq_r;
	struct ctrl_link_rep rep[REP_N];
	uint32_t rep_w, rep_r;
	uint32_t acl_w, acl_r;		/* the host's packets (M4.2) in acl[] */
	uint8_t enc;			/* enum ctrl_enc */
	uint8_t enc_refresh;		/* this start follows a pause (key refresh) */
	uint8_t enc_rand[8];		/* of LL_ENC_REQ, for the host */
	uint8_t enc_skd[16];		/* SKDm || SKDs, least significant byte first */
	uint8_t enc_iv[8];		/* IVm || IVs */
	uint8_t enc_sk[16];		/* the session key, as the AES engine gave it */
	uint16_t enc_ediv;
	struct ctrl_miss miss[CTRL_MISS_N];
	uint32_t miss_n;		/* recorded since the link setup */
} lk;

static const struct ctrl_link_hooks *hooks;	/* the HCI layer's (M4.2), NULL without a host */
static struct ctrl_acl *acl;		/* its CTRL_ACL_N packets, NULL without a host */

uint8_t *ctrl_pool(void)
{
	return pool;
}

#if CTRL_HCI
uint32_t ctrl_pool_open(void)
{
	if (!pool_mem) {
		pool_mem = mem_alloc(CTRL_POOL_SIZE + 15U);
		if (!pool_mem)
			return 0;
		pool = (uint8_t *)(((uintptr_t)pool_mem + 15U) & ~(uintptr_t)15U);
		memset(pool, 0, CTRL_POOL_SIZE);
	}
	return 1;
}

void ctrl_pool_close(void)
{
	if (pool_mem)
		mem_free(pool_mem);
	pool_mem = 0;
	pool = 0;
}
#endif

/* ---- small helpers -------------------------------------------------------------------------- */

/* a - b of two 26 bit clock counts, signed */
static int32_t cdiff(uint32_t a, uint32_t b)
{
	return (int32_t)(((a - b) & CTRL_CLK_MASK) << 6) >> 6;
}

/* event counters (16 bit, Core spec 4.5.1): a before b */
static int lt16(uint16_t a, uint16_t b)
{
	return (int16_t)(uint16_t)(a - b) < 0;
}

static uint32_t u16le(const uint8_t *b)
{
	return (uint32_t)b[0] | (uint32_t)b[1] << 8;
}

static uint32_t map_count(const uint8_t map[5])
{
	uint32_t i, n = 0;

	for (i = 0; i < 37; i++)
		n += (map[i >> 3] >> (i & 7)) & 1U;
	return n;
}

uint32_t ctrl_csa1(uint32_t *last, uint32_t hop, const uint8_t map[5])
{
	uint32_t u = (*last + hop) % 37U, i, k;

	*last = u;
	if ((map[u >> 3] >> (u & 7)) & 1U)
		return u;
	k = u % map_count(map);
	for (i = 0; i < 37; i++)
		if ((map[i >> 3] >> (i & 7)) & 1U) {
			if (!k)
				return i;
			k--;
		}
	return 0;			/* not reached: at least two channels are used */
}

static void rep_put(uint32_t kind, uint32_t llid, const uint8_t *b, uint32_t n, uint32_t len)
{
	struct ctrl_link_rep *r;

	if (lk.rep_w - lk.rep_r >= REP_N) {
		lk.st.rep_lost++;
		return;
	}
	r = &lk.rep[lk.rep_w % REP_N];
	r->us = (uint32_t)uptime_us();
	r->ev = (uint16_t)(lk.anc[0].ev + (kind == CTRL_REP_TX));	/* TX: the event it goes in */
	r->kind = (uint8_t)kind;
	r->llid = (uint8_t)llid;
	r->len = (uint8_t)len;
	if (n > CTRL_LL_CTRL_MAX)
		n = CTRL_LL_CTRL_MAX;
	r->n = (uint8_t)n;
	memcpy(r->b, b, n);
	lk.rep_w++;
}

static void txq_put(const uint8_t *b, uint32_t n)
{
	struct pdu *q;

	if (lk.txq_w - lk.txq_r >= TXQ_N)
		return;
	q = &lk.txq[lk.txq_w % TXQ_N];
	q->llid = 3;
	q->len = q->n = (uint8_t)n;
	memcpy(q->b, b, n);
	lk.txq_w++;
	lk.st.tx_queued++;
}

/* ---- the crypto context (m4-conn-trace.md 5.4) ------------------------------------------- */

static void put_le32(uint32_t a, const uint8_t *b)
{
	WR32(a, (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24);
}

/* the key and IV loaded with the hold bit, one packet counter (ctr: CR_TXCNT
 * or CR_RXCNT) cleared, then the direction on switched on */
static void enc_load(uint32_t on, uint32_t ctr)
{
	uint32_t v = RD16(CRYPTO) | CR_HOLD;

	WR16(CRYPTO, v);
	(void)RD16(CRYPTO);
	WR16(CRYPTO, 0);
	/* word by word, no loop: the compiler's loop keeps the difference of
	 * the two addresses as a constant, which check.py takes for a pointer */
	put_le32(CRYPTO + 4U, lk.enc_sk);
	put_le32(CRYPTO + 8U, lk.enc_sk + 4);
	put_le32(CRYPTO + 0xCU, lk.enc_sk + 8);
	put_le32(CRYPTO + 0x10U, lk.enc_sk + 12);
	put_le32(CRYPTO + 0x14U, lk.enc_iv);
	put_le32(CRYPTO + 0x18U, lk.enc_iv + 4);
	if (ctr == CR_TXCNT) {
		WR32(CRYPTO + CR_TXCNT, 0);
		WR16(CRYPTO + CR_TXCNT + 4U, 0);
	} else {
		WR16(CRYPTO + CR_RXCNT, 0);
		WR32(CRYPTO + CR_RXCNT + 2U, 0);
	}
	WR16(CRYPTO, v | on);
}

/* directions off, RX first (the vendor at a disconnection: 7, 6, 4); with
 * both off the MIC failure enable goes too */
static void enc_off(uint32_t bits)
{
	uint32_t v = RD16(CRYPTO);

	if (!(v & (CR_RX | CR_TX)))
		return;
	v |= CR_HOLD;
	WR16(CRYPTO, v);
	if (bits & v & CR_RX) {
		v &= ~CR_RX;
		WR16(CRYPTO, v);
	}
	if (bits & v & CR_TX) {
		v &= ~CR_TX;
		WR16(CRYPTO, v);
	}
	if (!(v & (CR_RX | CR_TX)))
		WR16(EN_LEC, RD16(EN_LEC) & ~LEC_ENC);
}

/* ---- the end of a link -------------------------------------------------------------------- */

static void link_end(uint32_t reason, uint32_t why)
{
	uint8_t b[2];

	if (lk.state != CTRL_LINK_UP)
		return;
	WR16(EN_LEC, 0);
	WR16(EN_SLOT, 0);
	enc_off(CR_RX | CR_TX);
	ctrl_ring_set_link(0);
	lk.state = CTRL_LINK_OFF;
	lk.st.reason = reason;
	lk.st.why = why;
	b[0] = (uint8_t)reason;
	b[1] = (uint8_t)why;
	rep_put(CTRL_REP_DOWN, 0, b, 2, 2);
	lk.acl_r = lk.acl_w;		/* the host's packets go with the link */
	lk.enc = CTRL_ENC_OFF;
	if (hooks && hooks->down)
		hooks->down(reason);
}

/* from inside the ring refill: done in ctrl_link_refill_done */
static void end_later(uint32_t reason, uint32_t why)
{
	if (!lk.end_req) {
		lk.end_req = 1;
		lk.end_reason = (uint8_t)reason;
		lk.end_why = (uint8_t)why;
	}
}

/* ---- connect ------------------------------------------------------------------------------ */

/* the CONNECT_IND fields (Core spec 2.3.3.1, 4.5.2); 0 good, else what failed */
static uint32_t ci_check(uint32_t win, uint32_t off, uint32_t ivl, uint32_t lat, uint32_t to,
			 uint32_t hop, const uint8_t *map, uint32_t aa)
{
	if (ivl < 6 || ivl > 3200)
		return 1;
	if (lat > 499)
		return 2;
	if (to < 10 || to > 3200 || to * 4U <= (1U + lat) * ivl)
		return 3;
	if (win < 1 || win > 8 || win > ivl - 1U)
		return 4;
	if (off > ivl)
		return 5;
	if (hop < 5 || hop > 16)
		return 6;
	if (map_count(map) < 2)
		return 7;
	if (aa == 0x8E89BED6U)
		return 8;
	return 0;
}

void ctrl_link_connect(uint64_t now)
{
	uint8_t ll[22], ia[6], why;
	uint32_t cap, fine, hdr, v, i, aa, crc, win, off, ivl, lat, to, hop, sca, sto;

	(void)now;
	WR16(BB_EN_LE, RD16(BB_EN_LE) & ~LE_CONNECT);
	if (lk.state != CTRL_LINK_ARMED)
		return;
	cap = RD32(BB_LE_CAP_CLK);
	fine = RD16(BB_LE_CAP_US);
	hdr = RD8(BB_LE_CIHDR);
	for (i = 0; i < 6; i += 2) {
		v = RD16(EB_RX_INITA + i);
		ia[i] = (uint8_t)v;
		ia[i + 1] = (uint8_t)(v >> 8);
	}
	for (i = 0; i < 22; i += 2) {
		v = RD16(EB_RX_LLDATA + i);
		ll[i] = (uint8_t)v;
		ll[i + 1] = (uint8_t)(v >> 8);
	}
	aa = u16le(ll) | u16le(ll + 2) << 16;
	crc = u16le(ll + 4) | (uint32_t)ll[6] << 16;
	win = ll[7];
	off = u16le(ll + 8);
	ivl = u16le(ll + 10);
	lat = u16le(ll + 12);
	to = u16le(ll + 14);
	ll[20] &= 0x1FU;		/* channels 37..39 are not data channels */
	hop = ll[21] & 0x1FU;
	sca = ll[21] >> 5;
	why = (uint8_t)((hdr & 0x0FU) != 5U ? 9U : ci_check(win, off, ivl, lat, to, hop, ll + 16, aa));
	if (why) {
		lk.st.refused++;
		rep_put(CTRL_REP_REFUSED, 0, &why, 1, 1);
		WR16(BB_EN_LE, RD16(BB_EN_LE) | LE_CONNECT);	/* advertising goes on */
		return;
	}
	WR32(EB_CONN_AA + 4U * LJ, aa);
	WR8(EB_CONN_CRC + 3U * LJ, crc & 0xFFU);
	WR8(EB_CONN_CRC + 3U * LJ + 1U, (crc >> 8) & 0xFFU);
	WR8(EB_CONN_CRC + 3U * LJ + 2U, crc >> 16);

	/* the link state; the counters are per link */
	v = lk.st.links + 1U;
	i = lk.st.refused;
	memset(&lk.st, 0, sizeof(lk.st));
	lk.st.tx_room_min = 0xFFFFFFFFU;
	lk.st.links = v;
	lk.st.refused = i;
	memcpy(lk.st.peer, ia, 6);
	lk.st.peer_type = (uint8_t)((hdr >> 6) & 1U);
	lk.st.aa = aa;
	lk.st.crc = crc;
	lk.st.interval = lk.ivl = ivl;
	lk.st.latency = lat;
	lk.st.timeout = lk.timeout = to;
	lk.st.win_size = win;
	lk.st.win_off = off;
	lk.st.hop = hop;
	lk.st.sca = sca;
	lk.st.max_tx = lk.st.max_rx = 27;
	lk.st.up_us = (uint32_t)uptime_us();
	memcpy(lk.map, ll + 16, 5);
	lk.ci_c = (cap >> 2) & CTRL_CLK_MASK;
	lk.ci_us = fine >> 2;
	lk.est_c = (lk.ci_c + 1U + off) & CTRL_CLK_MASK;
	lk.ppm = sca_ppm[sca];
	lk.last_unm = 0;
	lk.next_ev = 0;
	memset(&lk.upd, 0, sizeof(lk.upd));
	memset(&lk.upd_next, 0, sizeof(lk.upd_next));
	memset(&lk.chm, 0, sizeof(lk.chm));
	memset(lk.anc, 0, sizeof(lk.anc));
	memset(lk.hist, 0, sizeof(lk.hist));
	lk.hn = 0;
	lk.p_valid = lk.p_pushed = lk.a84_pend = 0;
	lk.sto_reload = lk.end_req = 0;
	lk.peer_feat = lk.ver_sent = lk.term_rx = lk.disc_req = lk.disc_sent = 0;
	lk.tx_busy = lk.len_pend = lk.tx_data = 0;
	lk.rxq_w = lk.rxq_r = lk.txq_w = lk.txq_r = 0;
	lk.acl_w = lk.acl_r = 0;
	lk.enc = CTRL_ENC_OFF;
	lk.miss_n = 0;
	lk.state = CTRL_LINK_UP;
	ctrl_ring_set_link(1);

	/* m4-conn-trace.md 3.4 steps 2 to 5 in their order */
	sto = (off + 6U * ivl + 1U) / 8U + 1U;
	WR16(EN_LEC, RD16(EN_LEC) | LEC_ANCHOR);
	WR16(LE_REC, 0x0001);
	WR16(LE_REC + 0xEU, sto);
	WR16(LE_REC + 6U, 0x0064);
	WR16(EN_LEC, RD16(EN_LEC) | LEC_STO);
	WR16(EN_LEC, RD16(EN_LEC) | LEC_EST);
	WR16(EN_LEC, RD16(EN_LEC) | 0x0002U);
	WR16(EN_LEC, RD16(EN_LEC) | LEC_CLOSED);
	WR16(TXF(0), 1);
	WR16(TXF(1), 1);
	WR16(TXD(0) + 6U, 0);
	WR16(TXD(1) + 6U, 0);
	WR16(RXF(0), 1);
	WR16(RXF(1), 1);
	WR16(RXD + 4U, 0);
	WR16(RXD + 6U, 0);
	WR16(TX_CMD, 0);
	WR16(TX_NEXT, 1);
	WR16(RXD, CTRL_POOL_RX);
	WR16(RXD + 2U, 0x90FFU);
	WR16(RXD + 4U, 1);
	WR16(RXF(0), 0);
	WR16(RXF(1), 0);
	WR16(EN_SLOT, 0x00C0);
	WR16(EN_SLOT, 0x00D6);
	WR16(LE_REC + 2U, 0x0037);
	(void)RD16(BB_LE_LEAD);
	rep_put(CTRL_REP_UP, 0, 0, 0, 0);
	if (hooks && hooks->up)
		hooks->up(&lk.st);
}

/* ---- the event planner ---------------------------------------------------------------------- */

/* the base of event k: the newest anchor heard of an event at least two
 * before it; 0: none, the CONNECT_IND */
static const struct anc *base_of(uint16_t k)
{
	uint32_t i;

	for (i = 0; i < 2; i++)
		if (lk.anc[i].ok && lt16(lk.anc[i].ev, (uint16_t)(k - 1U)))
			return &lk.anc[i];
	return 0;
}

/* the count, from count 0, of v microseconds (v may be negative) */
static int32_t cnt_floor(int32_t v)
{
	return v >= 0 ? v / (int32_t)TICK : -(int32_t)(((uint32_t)-v + TICK - 1U) / TICK);
}

/* the interval from event k to the next one */
static uint32_t ivl_after(uint16_t k)
{
	if (lk.upd.on && !lt16(k, lk.upd.instant))
		return lk.upd.ivl;
	if (lk.upd.on && (uint16_t)(k + 1U) == lk.upd.instant)
		return lk.ivl + lk.upd.off;
	return lk.ivl;
}

/*
 * Plan event k (the next in order: the channel advances once per event,
 * planned or not). 0: the window widening has reached half the interval,
 * the link is lost (Core spec 4.5.7).
 */
static uint32_t plan_make(uint16_t k, struct plan *p)
{
	const struct anc *b;
	uint32_t c, us, win, ref, n, ms, wid, g, ivl, ncov, n85, field, cap, tail;
	int32_t rel, cl, sh, off, end;

	if (lk.chm.on && !lt16(k, lk.chm.instant)) {
		memcpy(lk.map, lk.chm.map, 5);
		lk.chm.on = 0;
	}
	b = base_of(k);
	if (lk.upd.on && b && !lt16(b->ev, lk.upd.instant)) {
		lk.ivl = lk.upd.ivl;	/* the update is behind the base: done */
		lk.upd = lk.upd_next;
		lk.upd_next.on = 0;
	}
	if (b) {
		c = b->c;
		us = b->us;
		n = b->ev;
		win = 0;
		ref = b->c;
	} else if (k == 0) {		/* event 0 in the transmit window */
		c = lk.est_c;
		us = lk.ci_us;
		n = 0;
		win = lk.st.win_size;
		ref = lk.ci_c;
	} else {			/* no anchor yet: from where event 0's window opened */
		c = lk.o0_c;
		us = lk.o0_us;
		n = 0;
		win = lk.st.win_size;
		ref = lk.o0_c;
	}
	if (lk.upd.on && lt16((uint16_t)n, lk.upd.instant) && !lt16(k, lk.upd.instant)) {
		c += (uint32_t)(uint16_t)(lk.upd.instant - n) * lk.ivl + lk.upd.off +
		     (uint32_t)(uint16_t)(k - lk.upd.instant) * lk.upd.ivl;
		win += lk.upd.win;
	} else {
		c += (uint32_t)(uint16_t)(k - n) * (lk.upd.on && !lt16((uint16_t)n, lk.upd.instant) ?
						     lk.upd.ivl : lk.ivl);
	}
	c &= CTRL_CLK_MASK;
	if (lk.upd.on && !lt16(k, lk.upd.instant)) {
		lk.st.interval = lk.upd.ivl;
		lk.st.latency = lk.upd.latency;
		lk.st.timeout = lk.timeout = lk.upd.timeout;
		if (k == lk.upd.instant && hooks && hooks->update)
			hooks->update(lk.st.interval, lk.st.latency, lk.st.timeout);
	}
	/* the widening: the time since the reference in whole ms + 1 (event 0: the
	 * transmit window offset) times both accuracies, rounded down, + 1 */
	ms = ((uint32_t)cdiff(c, ref) - (k == 0 ? 1U : 0U)) * 5U / 4U + 1U;
	wid = ms * (OWN_PPM + lk.ppm) / 1000U + 1U;
	ivl = ivl_after(k);
	if (lk.st.interval < ivl)
		ivl = lk.st.interval;
	if (wid + T_IFS >= ivl * TICK / 2U)
		return 0;
	g = k != 0 ? GUARD_US : 0U;
	rel = (int32_t)us - (int32_t)(wid + g);		/* the opening, from count c's start */
	cl = rel + (int32_t)(2U * wid + TICK);		/* and the end */
	sh = cnt_floor(rel);
	if ((uint32_t)(rel - sh * (int32_t)TICK) < EARLY_US) {
		rel -= (int32_t)SHIFT_US;
		sh = cnt_floor(rel);
	}
	off = rel - sh * (int32_t)TICK;
	/* the room after the anchor: TAIL_US, or with long PDUs allowed (LL_LENGTH)
	 * the central's empty PDU, T_IFS and our longest PDU (header, MIC, CRC)
	 * and a margin (plan 20 M8.2 S3, m8-plan.md 10.6, 10.7: device 1's idle
	 * app links whose anchor sat where the entries ended first held our long
	 * replies until the phone's supervision timeout) */
	tail = TAIL_US;
	if (lk.st.max_tx > 27U) {
		uint32_t x = EMPTY_US + T_IFS + (lk.st.max_tx + 10U + (lk.enc != CTRL_ENC_OFF ? 4U : 0U)) * 8U +
			     EXCH_MARGIN_US;

		if (x > tail)
			tail = x;
	}
	end = (int32_t)(us + win * TICK + wid + g + tail);
	ncov = (uint32_t)(end / (int32_t)TICK - sh) + 1U;
	if (b)
		field = (uint32_t)(cnt_floor(cl) - sh) + 1U;
	else if (k == 0)
		field = win + 1U + (uint32_t)-sh;
	else
		field = lk.o0_field;
	if (field > 15U)
		field = 15U;
	if (k == 0) {
		lk.o0_c = (c + (uint32_t)sh) & CTRL_CLK_MASK;
		lk.o0_us = (uint32_t)off;
		lk.o0_field = field;
	}
	n85 = field == 2U && (lk.st.max_tx > 27U || lk.st.max_rx > 27U) ? 3U : field;
	if (ncov > n85)
		n85 = ncov;
	cap = ivl - 2U;
	if (n85 > cap)
		n85 = cap;
	p->lead = (c + (uint32_t)sh - 1U) & CTRL_CLK_MASK;
	p->last = (p->lead + n85) & CTRL_CLK_MASK;
	p->ev = k;
	p->n85 = (uint8_t)n85;
	p->first = k == 0;
	p->heard = 0;
	p->a84 = (uint16_t)(0x800U + (uint32_t)off);
	p->a88 = (uint16_t)(0x8000U | field << 11);
	p->ch = (uint8_t)ctrl_csa1(&lk.last_unm, lk.st.hop, lk.map);
	p->gap = (uint32_t)cdiff(p->lead, b ? b->c : lk.ci_c);
	end = (sh + (int32_t)n85) * (int32_t)TICK - (int32_t)us;
	p->room = (uint16_t)(end < 0 ? 0 : end > 0xFFFF ? 0xFFFF : end);
	return 1;
}

/* the next event whose entries can still be written from count t on */
static uint32_t plan_next(uint32_t t)
{
	uint32_t n;

	for (n = 0; n < PLAN_TRIES; n++) {
		if (lk.upd.on && lk.upd.instant == lk.next_ev) {
			lk.sto_reload = 1;
			lk.sto_ev = lk.next_ev;
		}
		if (!plan_make(lk.next_ev, &lk.p)) {
			end_later(ERR_SUP_TIMEOUT, CTRL_WHY_WIDEN);
			return 0;
		}
		lk.next_ev++;
		if (cdiff(lk.p.last, t) < 0) {	/* its time has passed */
			lk.st.skipped++;
			continue;
		}
		lk.p_valid = 1;
		lk.p_pushed = 0;
		return 1;
	}
	end_later(ERR_SUP_TIMEOUT, CTRL_WHY_PLAN);
	return 0;
}

/* the event's entries start in the ring: kept for the anchors, its pair due */
static void push(void)
{
	const struct plan *prev = lk.hn ? &lk.hist[(lk.hn - 1U) % PL_N] : 0;

	/* no event before: at once (the lead is written at most 8 counts ahead) */
	lk.a84_after = prev ? prev->last : (lk.p.lead - 16U) & CTRL_CLK_MASK;
	if (lk.hn >= PL_N && !lk.hist[lk.hn % PL_N].heard) {
		struct ctrl_miss *m = &lk.miss[lk.miss_n % CTRL_MISS_N];
		const struct plan *h = &lk.hist[lk.hn % PL_N];

		lk.st.missed++;		/* PL_N events ago: long over */
		m->ev = h->ev;
		m->ch = h->ch;
		m->counts = h->gap;
		lk.miss_n++;
	}
	lk.hist[lk.hn % PL_N] = lk.p;
	lk.hn++;
	lk.a84_pend = 1;
	lk.p_pushed = 1;
	lk.st.events++;
	if (lk.tx_busy && !lk.p.first) {	/* M8.2 S3: the room for our PDU in flight */
		uint32_t need = 80U + T_IFS + (lk.tx_len + 10U + (lk.enc != CTRL_ENC_OFF ? 4U : 0U)) * 8U;

		lk.st.tx_ev++;
		if (lk.p.room < need)
			lk.st.tx_short++;
		if (lk.tx_len > 27U && lk.p.room < lk.st.tx_room_min)
			lk.st.tx_room_min = lk.p.room;
		if (need > lk.st.tx_need_max)
			lk.st.tx_need_max = need;
		if (++lk.tx_held > lk.st.tx_hold_max)
			lk.st.tx_hold_max = lk.tx_held;
	}
}

uint32_t ctrl_link_entry(uint32_t t, uint32_t *h1)
{
	int32_t d;

	if (lk.state != CTRL_LINK_UP || lk.end_req)
		return 0;
	for (;;) {
		if (!lk.p_valid && !plan_next(t))
			return 0;
		d = cdiff(t, lk.p.lead);
		if (d <= (int32_t)lk.p.n85)
			break;
		if (!lk.p_pushed)	/* passed (a late refill): never written */
			lk.st.skipped++;
		lk.p_valid = 0;
	}
	if (d < 0)
		return 0;
	*h1 = H1_LINK;
	if (d == 0) {
		push();
		return lk.p.first ? ((uint32_t)lk.p.ch << 8) | 0x01U : LEAD_H0;
	}
	if (!lk.p_pushed) {		/* came in after its lead count */
		lk.st.trunc++;
		push();
	}
	if (d >= lk.p.n85)
		lk.p_valid = 0;
	return ((uint32_t)lk.p.ch << 8) | 0x85U;
}

uint32_t ctrl_link_soon(uint32_t t)
{
	int32_t d;

	if (lk.state != CTRL_LINK_UP || lk.end_req || !lk.p_valid)
		return 0;
	d = cdiff(lk.p.lead, t);
	return d >= 1 && d <= (int32_t)CTRL_LE_GUARD;
}

/* ---- the transmit path ------------------------------------------------------------------- */

/* the TX buffer to fill: the one after the one 0x4F020E names, else the
 * other; -1 neither is free */
static int tx_buffer(void)
{
	uint32_t f0, f1, b;

	WR16(TX_CMD, 1);
	f0 = RD16(TXF(0));
	f1 = RD16(TXF(1));
	b = RD16(TX_NEXT) & 1U ? 0U : 1U;	/* the buffer after the one named */
	if (!(b ? f1 : f0) || RD16(TXD(b) + 6U)) {
		b ^= 1U;
		if (!(b ? f1 : f0) || RD16(TXD(b) + 6U))
			return -1;	/* neither free: try again later */
	}
	return (int)b;
}

/* a PDU into TX buffer b: payload d of n bytes, the descriptor flags */
static void tx_start(uint32_t b, const uint8_t *d, uint32_t n, uint32_t flags)
{
	uint32_t a = CTRL_POOL_TX + b * CTRL_POOL_TX_N;

	memcpy(pool + a, d, n);
	ctrl_dcache();
	WR16(TXD(b), 0);
	WR16(TXD(b) + 2U, flags);
	WR16(TXD(b) + 4U, a);
	WR16(TXD(b) + 6U, n);
	WR16(TXF(b), 0);
	lk.tx_busy = 1;
	lk.tx_buf = (uint8_t)b;
	lk.tx_len = (uint16_t)n;
	lk.tx_held = 0;
}

static void tx_kick(void)
{
	const struct pdu *q;
	const struct ctrl_acl *c;
	uint32_t n, llid;
	int b;

	if (lk.tx_busy)
		return;
	if (lk.txq_r != lk.txq_w) {		/* LL control first */
		if ((b = tx_buffer()) < 0)
			return;
		q = &lk.txq[lk.txq_r % TXQ_N];
		/* LLID 3, bit 2, bit 3: LL control */
		tx_start((uint32_t)b, q->b, q->len, lk.st.max_tx << 8 | 0x000FU);
		lk.tx_data = 0;
		lk.tx_op = q->b[0];
		lk.txq_r++;
		rep_put(CTRL_REP_TX, 3, q->b, q->len, q->len);
		return;
	}
	/* the host's data; none while an encryption start or pause runs */
	if (!acl || lk.acl_r == lk.acl_w || (lk.enc != CTRL_ENC_OFF && lk.enc != CTRL_ENC_ON) ||
	    (b = tx_buffer()) < 0)
		return;
	c = &acl[lk.acl_r % CTRL_ACL_N];
	n = (uint32_t)c->n - c->at;
	if (n > lk.st.max_tx)
		n = lk.st.max_tx;
	llid = !c->at && c->start ? 2U : 1U;
	tx_start((uint32_t)b, c->b + c->at, n, lk.st.max_tx << 8 | 0x0004U | llid);	/* bit 2, LLID */
	lk.tx_data = 1;
	lk.tx_chunk = (uint16_t)n;
}

static void tx_done(uint32_t b)
{
	if (RD16(TXD(b) + 6U) || !lk.tx_busy || lk.tx_buf != b)
		return;
	lk.tx_busy = 0;
	if (lk.tx_data) {
		struct ctrl_acl *c = acl ? &acl[lk.acl_r % CTRL_ACL_N] : 0;

		lk.tx_data = 0;
		lk.st.tx_data++;
		if (!c)
			return;		/* the queue is gone (the host stopped) */
		c->at = (uint16_t)(c->at + lk.tx_chunk);
		if (c->at >= c->n && lk.acl_r != lk.acl_w) {
			lk.acl_r++;
			lk.st.acl_done++;
			if (hooks && hooks->acl_done)
				hooks->acl_done();
		}
		return;
	}
	lk.st.tx++;
	if (lk.tx_op == LL_LENGTH_RSP && lk.len_pend) {	/* in force from now on (trace 5.2) */
		uint32_t changed = lk.st.max_tx != lk.new_tx || lk.st.max_rx != lk.new_rx;

		lk.st.max_tx = lk.new_tx;
		lk.st.max_rx = lk.new_rx;
		lk.len_pend = 0;
		if (changed && hooks && hooks->length)
			hooks->length(lk.st.max_tx, lk.st.max_rx);
	}
	if (lk.tx_op == LL_TERMINATE_IND)
		link_end(ERR_LOCAL_HOST, CTRL_WHY_LOCAL);
}

/* ---- the LL control procedures -------------------------------------------------------------- */

static void unknown(uint32_t op)
{
	uint8_t r[2] = { LL_UNKNOWN_RSP, (uint8_t)op };

	txq_put(r, 2);
}

/* a procedure refused (Core spec 5.1.3.1 for LL_ENC_REQ): LL_REJECT_EXT_IND
 * when both sides have Extended Reject Indication, else LL_REJECT_IND */
static void reject(uint32_t op, uint32_t err)
{
	uint8_t r[3];

	if (lk.peer_feat & FEAT_ER) {
		r[0] = LL_REJECT_EXT_IND;
		r[1] = (uint8_t)op;
		r[2] = (uint8_t)err;
		txq_put(r, 3);
	} else {
		r[0] = LL_REJECT_IND;
		r[1] = (uint8_t)err;
		txq_put(r, 2);
	}
}

/* the features we have: encryption only with a host to give the key */
static uint32_t features(void)
{
	return LL_FEATURES | (hooks && hooks->ltk_req && hooks->aes ? CTRL_LL_FEAT_ENC : 0U);
}

/* the encryption PDUs from the central (Core spec 5.1.3) */
static void ll_enc(uint32_t op, const uint8_t *b)
{
	uint8_t r = 0;

	if (op == LL_ENC_REQ) {
		if (!(features() & CTRL_LL_FEAT_ENC)) {
			/* no host (M4.1): our features do not offer encryption */
			reject(LL_ENC_REQ, ERR_UNSUPP_REMOTE);
		} else if (lk.enc != CTRL_ENC_OFF && lk.enc != CTRL_ENC_PAUSED) {
			reject(LL_ENC_REQ, ERR_DISALLOWED);	/* encrypted and not paused */
		} else {
			/* the host is asked once our SKDs and IVs are there */
			memcpy(lk.enc_rand, b + 1, 8);
			lk.enc_ediv = (uint16_t)u16le(b + 9);
			memcpy(lk.enc_skd, b + 11, 8);
			memcpy(lk.enc_iv, b + 19, 4);
			lk.enc_refresh = lk.enc == CTRL_ENC_PAUSED;
			lk.enc = CTRL_ENC_RAND;
			lk.st.ltk_req++;
			return;
		}
		lk.st.procs++;
		return;
	}
	if (op == LL_START_ENC_RSP && lk.enc == CTRL_ENC_START) {
		enc_load(CR_TX, CR_TXCNT);
		r = LL_START_ENC_RSP;
		txq_put(&r, 1);
		lk.enc = CTRL_ENC_ON;
		lk.st.enc_starts++;
		lk.st.enc_refresh += lk.enc_refresh;
		lk.st.procs++;
		if (hooks && hooks->enc)
			hooks->enc(lk.enc_refresh);
	} else if (op == LL_PAUSE_ENC_REQ && lk.enc == CTRL_ENC_ON) {
		r = LL_PAUSE_ENC_RSP;
		txq_put(&r, 1);		/* still encrypted: the TX bit stays */
		enc_off(CR_RX);		/* the central's answer comes plain */
		lk.enc = CTRL_ENC_PAUSING;
	} else if (op == LL_PAUSE_ENC_RSP && lk.enc == CTRL_ENC_PAUSING) {
		enc_off(CR_TX);
		lk.enc = CTRL_ENC_PAUSED;
		lk.st.procs++;
	} else {
		lk.st.rx_bad++;		/* out of its procedure: ignored */
	}
}

/* an instant in a received PDU: 0 if it is not after the last event planned */
static uint32_t instant_ok(uint16_t instant)
{
	if (!lt16(instant, lk.next_ev))
		return 1;
	link_end(ERR_INSTANT, CTRL_WHY_INSTANT);
	return 0;
}

static const uint8_t ignored[] = {
	LL_UNKNOWN_RSP, LL_FEATURE_RSP, LL_REJECT_IND, LL_REJECT_EXT_IND, LL_PING_RSP, LL_LENGTH_RSP,
};

static void ll_ctrl(const struct pdu *q)
{
	const uint8_t *b = q->b;
	uint32_t op = b[0], n = q->len, ivl, win, off, to, lat, i;
	struct upd *u;
	uint8_t r[9];

	switch (op) {
	case LL_CONNECTION_UPDATE_IND:
		if (n != 12)
			break;
		win = b[1];
		off = u16le(b + 2);
		ivl = u16le(b + 4);
		lat = u16le(b + 6);
		to = u16le(b + 8);
		if (ivl < 6 || ivl > 3200 || win < 1 || win > 8 || win > ivl - 1U || off > ivl ||
		    to < 10 || to > 3200 || to * 4U <= (1U + lat) * ivl) {
			lk.st.rx_bad++;
			return;
		}
		if (!instant_ok((uint16_t)u16le(b + 10)))
			return;
		u = lk.upd.on ? &lk.upd_next : &lk.upd;	/* the one before still in the timeline */
		u->instant = (uint16_t)u16le(b + 10);
		u->ivl = ivl;
		u->off = off;
		u->win = win;
		u->latency = lat;
		u->timeout = to;
		u->on = 1;
		lk.st.procs++;
		return;
	case LL_CHANNEL_MAP_IND:
		if (n != 8)
			break;
		memcpy(r, b + 1, 5);
		r[4] &= 0x1FU;
		if (map_count(r) < 2) {
			lk.st.rx_bad++;
			return;
		}
		if (!instant_ok((uint16_t)u16le(b + 6)))
			return;
		memcpy(lk.chm.map, r, 5);
		lk.chm.instant = (uint16_t)u16le(b + 6);
		lk.chm.on = 1;
		lk.st.procs++;
		return;
	case LL_TERMINATE_IND:
		if (n != 2)
			break;
		lk.term_rx = 1;
		lk.term_reason = b[1];
		return;
	case LL_ENC_REQ:
		if (n != 23)
			break;
		ll_enc(op, b);
		return;
	case LL_START_ENC_RSP:
	case LL_PAUSE_ENC_REQ:
	case LL_PAUSE_ENC_RSP:
		if (n != 1)
			break;
		ll_enc(op, b);
		return;
	case LL_FEATURE_REQ:
		if (n != 9)
			break;
		lk.peer_feat = b[1];
		memset(r, 0, 9);
		r[0] = LL_FEATURE_RSP;
		r[1] = (uint8_t)(b[1] & features());	/* byte 0: the features both have */
		txq_put(r, 9);
		lk.st.procs++;
		return;
	case LL_VERSION_IND:
		if (n != 6)
			break;
		if (!lk.ver_sent) {
			r[0] = LL_VERSION_IND;
			r[1] = LL_VERSION;
			r[2] = LL_COMPANY & 0xFFU;
			r[3] = LL_COMPANY >> 8;
			r[4] = LL_SUBVERSION & 0xFFU;
			r[5] = LL_SUBVERSION >> 8;
			txq_put(r, 6);
			lk.ver_sent = 1;
		}
		lk.st.procs++;
		return;
	case LL_PING_REQ:
		if (n != 1)
			break;
		r[0] = LL_PING_RSP;
		txq_put(r, 1);
		lk.st.procs++;
		return;
	case LL_LENGTH_REQ:
		if (n != 9)
			break;
		lk.new_tx = u16le(b + 1) < CTRL_LL_MAX ? u16le(b + 1) : CTRL_LL_MAX;
		lk.new_rx = u16le(b + 5) < CTRL_LL_MAX ? u16le(b + 5) : CTRL_LL_MAX;
		if (lk.new_tx < 27)
			lk.new_tx = 27;
		if (lk.new_rx < 27)
			lk.new_rx = 27;
		lk.len_pend = 1;
		r[0] = LL_LENGTH_RSP;
		r[1] = CTRL_LL_MAX & 0xFFU;
		r[2] = CTRL_LL_MAX >> 8;
		r[3] = LL_TIME_MAX & 0xFFU;
		r[4] = LL_TIME_MAX >> 8;
		memcpy(r + 5, r + 1, 4);
		txq_put(r, 9);
		lk.st.procs++;
		return;
	default:
		/* answers to procedures we never start are ignored (a table, not
		 * cases: the compiler's bit mask of them reads as an address) */
		for (i = 0; i < sizeof(ignored); i++)
			if (op == ignored[i])
				return;
		break;
	}
	unknown(op);			/* an opcode we do not know, or a wrong length */
}

/* the pending work after an event: answers, the hand over, the ends */
static void link_process(void)
{
	uint8_t term[2];

	while (lk.state == CTRL_LINK_UP && lk.rxq_r != lk.rxq_w)
		ll_ctrl(&lk.rxq[lk.rxq_r++ % RXQ_N]);
	if (lk.state != CTRL_LINK_UP)
		return;
	if (lk.disc_req && !lk.disc_sent) {
		term[0] = LL_TERMINATE_IND;
		term[1] = lk.disc_reason;
		txq_put(term, 2);
		lk.disc_sent = 1;
		lk.disc_c = (lk.now_c + lk.timeout * 8U) & CTRL_CLK_MASK;
	}
	if (lk.sto_reload && lk.anc[0].ok && !lt16(lk.anc[0].ev, lk.sto_ev)) {
		WR16(EN_LEC, RD16(EN_LEC) & ~LEC_STO);
		WR16(LE_REC + 0xEU, lk.timeout * 4U);
		WR16(EN_LEC, RD16(EN_LEC) | LEC_STO);
		lk.sto_reload = 0;
	}
	tx_kick();
	if (lk.term_rx)
		link_end(lk.term_reason, CTRL_WHY_PEER);
}

static void a84_write(void)
{
	const struct plan *h = &lk.hist[(lk.hn - 1U) % PL_N];

	WR16(LE_REC + 8U, h->a88);
	WR16(LE_REC + 4U, h->a84);
	lk.st.a84 = h->a84;
	lk.st.a88 = h->a88;
	lk.a84_pend = 0;
}

/* a count inside an event's entries (lead included) */
static uint32_t in_event(uint32_t c)
{
	uint32_t i;

	for (i = 0; i < 2 && i < lk.hn; i++) {
		const struct plan *h = &lk.hist[(lk.hn - 1U - i) % PL_N];

		if (cdiff(c, h->lead) >= 0 && cdiff(c, h->last) <= 0)
			return 1;
	}
	return 0;
}

void ctrl_link_refill_done(uint32_t c)
{
	const struct plan *h;

	if (lk.state != CTRL_LINK_UP)
		return;
	lk.now_c = c;
	if (lk.end_req) {
		link_end(lk.end_reason, lk.end_why);
		return;
	}
	if (lk.st.established && lk.anc[0].ok) {
		if (cdiff(c, lk.anc[0].c) > (int32_t)(lk.timeout * 8U)) {
			link_end(ERR_SUP_TIMEOUT, CTRL_WHY_SUP_SW);
			return;
		}
	} else if (cdiff(c, lk.est_c) > (int32_t)(6U * lk.ivl + lk.st.win_size)) {
		link_end(ERR_EST_FAILED, CTRL_WHY_EST);
		return;
	}
	if (lk.disc_sent && cdiff(c, lk.disc_c) > 0) {
		link_end(ERR_LOCAL_HOST, CTRL_WHY_LOCAL);
		return;
	}
	if (lk.a84_pend) {
		h = &lk.hist[(lk.hn - 1U) % PL_N];
		/* the event before is over, or the next refill would come too late */
		if (cdiff(c, lk.a84_after) > 0 || cdiff(c + 4U, h->lead + 1U) >= 0)
			a84_write();
	}
	if (!in_event(c))
		link_process();
}

/* ---- the handler's statuses ------------------------------------------------------------------ */

static void anchor(uint32_t c, uint32_t us)
{
	struct plan *h = 0;
	uint32_t i;

	for (i = 0; i < PL_N && i < lk.hn; i++) {
		h = &lk.hist[(lk.hn - 1U - i) % PL_N];
		if (cdiff(c, h->lead) > 0 && cdiff(c, h->last) <= 0)
			break;
		h = 0;
	}
	if (!h) {
		lk.st.stray++;
		return;
	}
	if (h->heard)
		return;
	h->heard = 1;
	lk.st.anchors++;
	lk.st.established = 1;
	if (!lk.anc[0].ok || lt16(lk.anc[0].ev, h->ev)) {
		lk.anc[1] = lk.anc[0];
		lk.anc[0].c = c;
		lk.anc[0].us = us;
		lk.anc[0].ev = h->ev;
		lk.anc[0].ok = 1;
	}
}

void ctrl_link_lec(uint32_t s, uint64_t now)
{
	uint32_t cap, fine;

	(void)now;
	if (lk.state != CTRL_LINK_UP)
		return;
	if (s & LEC_EST) {
		WR16(EN_LEC, RD16(EN_LEC) & ~LEC_EST);
		WR16(LE_REC + 0xEU, lk.timeout * 4U);
		WR8(BB_LE_DONE, 0);
		lk.st.established = 1;
	}
	if (s & LEC_ANCHOR) {
		WR16(EN_LEC, RD16(EN_LEC) & ~LEC_ANCHOR);
		cap = RD32(BB_LE_CAP_CLK);
		fine = RD16(BB_LE_CAP_US);
		WR16(EN_LEC, RD16(EN_LEC) | LEC_ANCHOR);
		anchor((cap >> 2) & CTRL_CLK_MASK, fine >> 2);
	}
	if (s & LEC_CLOSED) {
		WR16(LE_REC, RD16(LE_REC) | 1U);
		if (lk.a84_pend)
			a84_write();
		link_process();
	}
	if ((s & LEC_STO) && lk.state == CTRL_LINK_UP)
		link_end(lk.st.established ? ERR_SUP_TIMEOUT : ERR_EST_FAILED, CTRL_WHY_SUP_HW);
	if ((s & LEC_ENC) && lk.state == CTRL_LINK_UP) {
		/* the MIC failure (inferred): masked as the vendor does, the link
		 * ends at once, nothing sent (Core spec 5.1.3.1) */
		WR16(EN_LEC, RD16(EN_LEC) & ~LEC_ENC);
		lk.st.enc_irq++;
		if (lk.enc == CTRL_ENC_START || lk.enc == CTRL_ENC_ON || lk.enc == CTRL_ENC_PAUSING)
			link_end(ERR_MIC, CTRL_WHY_MIC);
	}
}

/* a data PDU from the central (L2CAP): counted and reported in M4.1; the
 * HCI layer of M4.2 takes it from here */
static void link_rx_data(uint32_t llid, const uint8_t *b, uint32_t len)
{
	lk.st.rx_data++;
	rep_put(CTRL_REP_DATA, llid, b, len < CTRL_LL_DATA_LOG ? len : CTRL_LL_DATA_LOG, len);
	if (hooks && hooks->acl_in) {
		lk.st.acl_in++;
		hooks->acl_in(llid, b, len);
	}
}

static void rx_take(void)
{
	const uint8_t *buf = pool + CTRL_POOL_RX;
	struct pdu *q;
	uint32_t total, i, llid, len, mic;

	(void)RD16(RXD);
	total = RD16(RXD + 6U);
	if (!total)
		return;
	/* RX decryption on: every length byte but 0 counts the MIC, which the
	 * buffer does not hold (m4-conn-trace.md 5.4) */
	mic = RD16(CRYPTO) & CR_RX ? 4U : 0U;
	if (total > CTRL_POOL_RX_N)
		total = CTRL_POOL_RX_N;
	ctrl_dcache();
	for (i = 0; i + 2U <= total; i += 2U + len) {
		llid = buf[i] & 3U;
		len = buf[i + 1];
		if (len && mic) {
			if (len <= mic) {
				lk.st.rx_bad++;
				break;
			}
			len -= mic;
		}
		if (i + 2U + len > total || !llid) {
			lk.st.rx_bad++;
			break;
		}
		if (llid == 1U && !len)
			continue;	/* an empty PDU */
		lk.st.rx++;
		if (llid != 3U) {
			link_rx_data(llid, buf + i + 2U, len);
			continue;
		}
		lk.st.rx_ctrl++;
		rep_put(CTRL_REP_RX, 3, buf + i + 2U, len, len);
		if (lk.rxq_w - lk.rxq_r >= RXQ_N || !len) {
			lk.st.rx_drop++;
			continue;
		}
		q = &lk.rxq[lk.rxq_w % RXQ_N];
		q->llid = 3;
		q->len = (uint8_t)len;
		q->n = (uint8_t)(len < CTRL_LL_CTRL_MAX ? len : CTRL_LL_CTRL_MAX);
		memcpy(q->b, buf + i + 2U, q->n);
		lk.rxq_w++;
	}
	WR16(RXD + 6U, 0);
	WR16(RXF(0), 0);
}

void ctrl_link_slot(uint32_t s, uint64_t now)
{
	(void)now;
	if (lk.state != CTRL_LINK_UP)
		return;
	if (s & SLOT_RX)
		rx_take();
	if (s & SLOT_TX0)
		tx_done(0);
	if (s & (SLOT_TX0 << 1))
		tx_done(1);
}

/* ---- main context ---------------------------------------------------------------------------- */

void ctrl_link_init(void)
{
	uint32_t s = crit_enter();

	memset(&lk, 0, sizeof(lk));
	crit_exit(s);
}

void ctrl_link_arm(uint32_t on)
{
	uint32_t s = crit_enter();

	if (on && lk.state == CTRL_LINK_OFF)
		lk.state = CTRL_LINK_ARMED;
	else if (!on && lk.state == CTRL_LINK_ARMED)
		lk.state = CTRL_LINK_OFF;
	crit_exit(s);
}

uint32_t ctrl_link_state(void)
{
	return lk.state;
}

uint32_t ctrl_link_terminate(uint32_t reason)
{
	uint32_t s = crit_enter(), ok = lk.state == CTRL_LINK_UP;

	if (ok && !lk.disc_req) {
		lk.disc_req = 1;
		lk.disc_reason = (uint8_t)reason;
	}
	crit_exit(s);
	return ok;
}

uint32_t ctrl_link_disconnect(void)
{
	return ctrl_link_terminate(ERR_REMOTE_USER);
}

void ctrl_link_set_hooks(const struct ctrl_link_hooks *h, struct ctrl_acl *q)
{
	uint32_t s = crit_enter();

	hooks = h;
	acl = q;
	lk.acl_w = lk.acl_r = 0;
	crit_exit(s);
}

uint32_t ctrl_link_acl_put(const uint8_t *b, uint32_t n, uint32_t start)
{
	uint32_t s = crit_enter(), ok;
	struct ctrl_acl *c;

	ok = acl && lk.state == CTRL_LINK_UP && !lk.disc_req && n <= CTRL_LL_MAX &&
	     lk.acl_w - lk.acl_r < CTRL_ACL_N;
	if (ok) {
		c = &acl[lk.acl_w % CTRL_ACL_N];
		memcpy(c->b, b, n);
		c->n = (uint16_t)n;
		c->at = 0;
		c->start = (uint8_t)(start != 0);
		lk.acl_w++;
	}
	crit_exit(s);
	return ok;
}

/* the link ends with LL_TERMINATE_IND 0x13 instead of an encryption start:
 * the host has no key, or the AES engine failed */
static uint32_t ltk_end(void)
{
	uint32_t s = crit_enter(), ok = lk.state == CTRL_LINK_UP && lk.enc == CTRL_ENC_WAIT;

	if (ok) {
		lk.enc = CTRL_ENC_OFF;
		lk.st.ltk_guard++;
		if (!lk.disc_req) {
			lk.disc_req = 1;
			lk.disc_reason = ERR_REMOTE_USER;
		}
	}
	crit_exit(s);
	return ok;
}

uint32_t ctrl_link_enc_due(void)
{
	return lk.state == CTRL_LINK_UP && lk.enc == CTRL_ENC_RAND;
}

void ctrl_link_enc_rand(const uint8_t skds[8], const uint8_t ivs[4])
{
	uint8_t r[13], rand[8];
	uint32_t s = crit_enter(), ok = lk.state == CTRL_LINK_UP && lk.enc == CTRL_ENC_RAND, ediv = 0;

	if (ok) {
		memcpy(lk.enc_skd + 8, skds, 8);
		memcpy(lk.enc_iv + 4, ivs, 4);
		r[0] = LL_ENC_RSP;
		memcpy(r + 1, skds, 8);
		memcpy(r + 9, ivs, 4);
		txq_put(r, 13);
		lk.enc = CTRL_ENC_WAIT;
		memcpy(rand, lk.enc_rand, 8);
		ediv = lk.enc_ediv;
	}
	crit_exit(s);
	if (ok && hooks && hooks->ltk_req)
		hooks->ltk_req(rand, ediv);
}

uint32_t ctrl_link_ltk_reply(const uint8_t ltk[16])
{
	uint8_t skd[16], sk[16], r = LL_START_ENC_REQ;
	uint32_t s = crit_enter(), ok = lk.state == CTRL_LINK_UP && lk.enc == CTRL_ENC_WAIT;

	if (ok)
		memcpy(skd, lk.enc_skd, 16);
	crit_exit(s);
	if (!ok)
		return 0;
	/* SK = e(LTK, SKD) (Core spec 5.1.3.1), outside the critical section:
	 * the handler never uses the engine */
	if (!hooks || !hooks->aes || !hooks->aes(ltk, skd, sk)) {
		ltk_end();
		return 2;
	}
	s = crit_enter();
	ok = lk.state == CTRL_LINK_UP && lk.enc == CTRL_ENC_WAIT;
	if (ok) {
		memcpy(lk.enc_sk, sk, 16);
		enc_load(CR_RX, CR_RXCNT);
		WR16(EN_LEC, RD16(EN_LEC) | LEC_ENC);
		txq_put(&r, 1);		/* plain: the TX bit is still off */
		lk.enc = CTRL_ENC_START;
	}
	crit_exit(s);
	return ok;
}

uint32_t ctrl_link_ltk_negative(void)
{
#if CTRL_KEY_MISSING
	/* Core spec Vol 6, Part B, 5.1.3.1: no key from the host: the reject
	 * with 0x06 and the link goes on unencrypted (no encryption was on: the
	 * session key and the crypto context come only with a key; the next
	 * LL_ENC_REQ gives new SKD and IV halves). The reject goes before the
	 * host's data (LL control first, one PDU at a time). After a pause
	 * (a key refresh) the link ends with 0x06 instead */
	uint32_t s = crit_enter(), ok = lk.state == CTRL_LINK_UP && lk.enc == CTRL_ENC_WAIT;

	if (ok) {
		lk.enc = CTRL_ENC_OFF;
		if (lk.enc_refresh) {
			lk.st.ltk_guard++;
			ok = 2;
			if (!lk.disc_req) {
				lk.disc_req = 1;
				lk.disc_reason = ERR_KEY_MISSING;
			}
		} else {
			reject(LL_ENC_REQ, ERR_KEY_MISSING);
			lk.st.procs++;
		}
	}
	crit_exit(s);
	return ok;
#else
	/* the bond safety guard: never LL_REJECT_EXT_IND with 0x06 (PIN or Key
	 * Missing), on which a phone may delete its bond */
	return ltk_end();
#endif
}

uint32_t ctrl_link_misses(struct ctrl_miss *m, uint32_t n, uint32_t *total)
{
	uint32_t s = crit_enter(), k, i, first;

	*total = lk.miss_n;
	k = lk.miss_n < CTRL_MISS_N ? lk.miss_n : CTRL_MISS_N;
	if (k > n)
		k = n;
	first = lk.miss_n - k;
	for (i = 0; i < k; i++)
		m[i] = lk.miss[(first + i) % CTRL_MISS_N];
	crit_exit(s);
	return k;
}

void ctrl_link_halt(void)
{
	uint32_t s = crit_enter();

	if (lk.state == CTRL_LINK_UP) {
		lk.st.reason = 0;
		lk.st.why = CTRL_WHY_STOP;
	}
	lk.state = CTRL_LINK_OFF;
	crit_exit(s);
}

void ctrl_link_get(struct ctrl_link_stats *s)
{
	uint32_t c = crit_enter();

	*s = lk.st;
	s->state = lk.state;
	s->ev = lk.next_ev;
	s->chans = map_count(lk.map);
	s->enc = lk.enc;
	crit_exit(c);
}

uint32_t ctrl_link_pop(struct ctrl_link_rep *r)
{
	uint32_t s = crit_enter(), ok = lk.rep_w != lk.rep_r;

	if (ok)
		*r = lk.rep[lk.rep_r++ % REP_N];
	crit_exit(s);
	return ok;
}
#endif
