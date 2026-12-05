/*
 * ctrl_hci.c: the HCI layer of our own controller (plan 20 M4.2,
 * analysis/bt/ctrl/m4-plan.md section 2; README "BTstack on our
 * controller"). Built only with CTRL=own HOST=1 (CTRL_OWN and CTRL_HCI):
 * BTstack runs on top of it through bt/bt_port.c, which calls
 * ctrl_hci_cmd and ctrl_hci_acl (bt/hci_link.h) where it called BBLib2's
 * two entries until plan 20 M8.4, and reads what comes up from the RX
 * ring. This file also has bt.h's bt_hw_* interface (bring up, stop, the
 * ring, the 10 ms process timer, the address) in place of BBLib2's
 * bt/bt_hw.c, so bt_host.c and bt_hci.c (the raw BT INIT, CMD and PRESET
 * of stage 1) ran unchanged on our controller.
 *
 * Clean room: written from the Bluetooth Core Specification (Vol 4 Part E:
 * the commands, their parameters and return parameters, the events, the
 * error codes of Vol 1 Part F; flow control by Number Of Completed
 * Packets, the ACL packet boundary flags), the notes in analysis/bt/ctrl/
 * (the AES engine: m0-timing.md 5, m1-emulator.md 3.6) and the link layer
 * of M4.1, never from the vendor code.
 *
 * Commands (main context; each answered at once, into the ring; the events
 * a classic command causes follow its Command Status or Complete):
 *   0x0405 Create Connection     (M5.4) Command Status 0, we page the
 *                                device (its page scan repetition mode and
 *                                clock offset; the packet types taken as
 *                                given: we send DM1 and DH1, the peer may
 *                                send up to DH5; the role switch flag: the
 *                                peer may make us its slave during the
 *                                setup) and are the master of the link
 *                                (ctrl_classic.c): Connection Complete 0
 *                                after the LMP setup (Role Change before it
 *                                when the peer switched), 0x04 when nobody
 *                                answers within the page timeout, the
 *                                peer's reason when its host refuses; 0x0C
 *                                while a page or a link with another device
 *                                is on, 0x0B with a link to that address
 *                                (or Command Status 0 and Connection
 *                                Complete 0x0B when the phone's own page
 *                                made the link a moment before), 0x12 for a
 *                                repetition mode above R2
 *   0x0406 Disconnect            Command Status, then LL_TERMINATE_IND (LE)
 *                                or LMP_detach (classic) with the reason;
 *                                Disconnection Complete with 0x16 once it
 *                                is acknowledged
 *   0x0408 Create Connection Cancel   (M5.4) the page under way:
 *                                Command Complete 0, then Connection
 *                                Complete 0x02; answered but Connection
 *                                Complete not yet sent: the link detached,
 *                                the same events; Connection Complete sent
 *                                already: 0x0B; none: 0x02 (HCI 7.1.7)
 *   0x0409 Accept Connection Request  (M5.2) Command Status, LMP_accepted
 *                                and our LMP_setup_complete; we stay slave
 *                                whatever the role asked (no role switch,
 *                                M6); Connection Complete when the setup is
 *                                complete both ways
 *   0x040A Reject Connection Request  reason 0x0D..0x0F: LMP_not_accepted
 *                                with it and Connection Complete with it
 *   0x040B, 0x040C Link Key Request Reply, Negative Reply  (Command
 *                                Complete with the BD_ADDR) the key for the
 *                                master's or our challenge; no key: the
 *                                master's challenge, CTRL_KEY_MISSING 0:
 *                                ends the link with LMP_detach 0x13, never
 *                                LMP_not_accepted 0x06 (the bond safety
 *                                guard); 1: LMP_not_accepted 0x06, the link
 *                                stays (Core spec Vol 2 Part C 4.2.1.2); ours
 *                                starts Secure Simple Pairing (M5.3: IO
 *                                Capability Request) when the host and the
 *                                peer both support it, else Authentication
 *                                Complete 0x18
 *   0x0411 Authentication Requested  Command Status; Link Key Request, our
 *                                LMP_au_rand, Authentication Complete 0 or
 *                                0x05 (or the master's refusal reason); or
 *                                the pairing; during a pairing the phone
 *                                started, its result
 *   0x0413 Set Connection Encryption  Command Status; our
 *                                LMP_encryption_mode_req, the master runs
 *                                key size and start (or stop); Encryption
 *                                Change. Needs an authentication on the
 *                                link (else 0x0C)
 *   0x041B Read Remote Supported Features  Command Status; from the
 *                                master's features when known, else our
 *                                LMP_features_req; the Complete event
 *   0x041C Read Remote Extended Features  Command Status;
 *                                LMP_features_req_ext; its Complete event
 *                                (0x1A for a peer without extended features)
 *   0x042B, 0x0434 IO Capability Request Reply, Negative Reply  (Command
 *                                Complete with the BD_ADDR; M5.3) the
 *                                pairing goes on with the host's IO
 *                                capability, OOB flag and authentication
 *                                requirements; the negative reply's reason
 *                                (CTRL_KEY_MISSING 0: key missing 0x06 sent
 *                                as 0x18, the bond safety guard; 1: as
 *                                given) to the phone and in Simple Pairing
 *                                Complete; 0x0C when nothing waits
 *   0x042C, 0x042D User Confirmation Request Reply, Negative Reply  (M5.3)
 *                                the DHKey checks go on; no: the phone gets
 *                                LMP_numeric_comparison_failed, Simple
 *                                Pairing Complete 0x05; 0x0C when nothing
 *                                waits, 0x02 for an address without a link
 *   0x080F Write Default Link Policy Settings  bit 0: the peer's role
 *                                switch after the connection setup (as
 *                                master; ctrl_classic.c); hold, sniff and
 *                                park refused whatever it is
 *   0x0C01 Set Event Mask        kept; masks the events below
 *   0x0C03 Reset                 advertising off, an open link terminated,
 *                                a page stopped, the scans off, every
 *                                setting back to its default
 *   0x0C13, 0x0C14 Write and Read Local Name   248 bytes; the LMP name
 *   0x0C17, 0x0C18 Read and Write Page Timeout   default 0x2000
 *   0x0C19, 0x0C1A Read and Write Scan Enable   0..3 (bit 0 inquiry scan,
 *                                bit 1 page scan); kept during a link, the
 *                                scans run again after it
 *   0x0C23, 0x0C24 Read and Write Class of Device
 *   0x0C45 Write Inquiry Mode    0..2 kept (we do not inquire)
 *   0x0C52 Write Extended Inquiry Response   the whole structures that fit
 *                                a DH1 go out after our inquiry responses
 *   0x0C56 Write Simple Pairing Mode   0, 1: the host's SSP bit (LMP page 1)
 *   0x0C6D Write LE Host Supported   kept: LMP features page 1 bits 1, 2
 *   0x1001 Read Local Version    HCI and LL version 0x08 (4.2), company
 *                                0xFFFF, revision and subversion 0x2041
 *   0x1002 Read Local Supported Commands   the bits of exactly this list
 *   0x1003 Read Local Supported Features   ctrl_cl_feat0 (M5.2: basic
 *                                rate with 3 and 5 slot packets, encryption,
 *                                timing accuracy, AFH capable slave
 *                                (M6.2), LE supported, EIR,
 *                                simultaneous LE and BR/EDR, SSP,
 *                                encapsulated PDU, extended features)
 *   0x1005 Read Buffer Size      classic ACL: 339 bytes (a DH5) x 3
 *                                (CTRL_CL_ACL_LEN, CTRL_CL_ACL_N), no SCO
 *   0x1009 Read BD_ADDR          the unit's address (bt_hw_set_addr)
 *   0x1408 Read Encryption Key Size   the classic link's agreed size; 0x2F
 *                                while not encrypted
 *   0x2001 LE Set Event Mask     kept
 *   0x2002 LE Read Buffer Size   251 bytes x CTRL_ACL_N
 *   0x2003 LE Read Local Supported Features   CTRL_LL_FEATURES and
 *                                CTRL_LL_FEAT_ENC (LE Encryption)
 *   0x2005 LE Set Random Address
 *   0x2006 LE Set Advertising Parameters   ADV_IND, ADV_SCAN_IND,
 *                                ADV_NONCONN_IND; own address public or
 *                                random; all three channels; no filter
 *                                (the rest: 0x11)
 *   0x2008, 0x2009 LE Set Advertising Data, Scan Response Data
 *   0x200A LE Set Advertise Enable   our advertiser (ctrl_adv.c) with the
 *                                host's address, data and interval; 0x0C
 *                                while the link is up
 *   0x2013 LE Connection Update  Command Status 0x1A: as peripheral it
 *                                needs the Connection Parameters Request
 *                                procedure (LL_CONNECTION_PARAM_REQ), which
 *                                our link layer does not have; BTstack's
 *                                peripheral asks over L2CAP instead
 *   0x2017 LE Encrypt            the hardware AES engine (below)
 *   0x2018 LE Rand               8 bytes (below)
 *   0x201A, 0x201B LE Long Term Key Request Reply: the encryption start
 *                                (ctrl_link.c); Negative Reply,
 *                                CTRL_KEY_MISSING 0: the link ends with
 *                                LL_TERMINATE_IND 0x13 (the bond safety
 *                                guard); 1: LL_REJECT_EXT_IND (or
 *                                LL_REJECT_IND) 0x06, the link goes on
 *                                unencrypted (after a pause it ends with
 *                                LL_TERMINATE_IND 0x06); the host gets only
 *                                the Command Complete
 *   anything else: Command Complete with status 0x01 (unknown command)
 *
 * Events (most from the link layer's hooks, in the handler): Command
 * Complete and Status, LE Connection Complete (before the first connection
 * event), Disconnection Complete, Number Of Completed Packets (one per host
 * packet once all of its data PDUs are acknowledged), LE Connection Update
 * Complete (at the instant), LE Data Length Change, LE Long Term Key
 * Request, Encryption Change and Encryption Key Refresh Complete (when our
 * LL_START_ENC_RSP is queued, as the vendor's). Classic (M5.2, from
 * ctrl_classic.c's link manager through the ctrl_hci_cl_* calls):
 * Connection Request (the FHS's class of device, link type ACL), Connection
 * Complete (status 0 with handle 0x0002; a refusal's or a lost link's
 * reason; for Create Connection 0 with us master, 0x04, 0x02, 0x0B),
 * Disconnection Complete, Link Key Request (masked: as a negative reply),
 * Authentication Complete, Encryption Change, Read Remote Supported
 * Features Complete, Read Remote Extended Features Complete, IO Capability
 * Response and Request, Simple Pairing Complete, Number Of Completed
 * Packets for handle 0x0002; M5.3: User Confirmation Request (masked: as a
 * negative reply), Link Key Notification (the new key, type 0x04 or 0x05:
 * ctrl_classic.c); M5.4: Role Change (status 0, new role slave) when the
 * peer of our page switched roles (ctrl_classic.c "role switch"); as paged
 * we stay slave.
 *
 * Classic ACL (M5.2): handle 0x0002, packets of up to 339 bytes, 3 queued
 * (Read Buffer Size), cut by ctrl_classic.c into DM1 and DH1 pieces; up:
 * each baseband payload (up to a DH5's 339 bytes) as one HCI packet,
 * boundary 10 for LLID 2 and 01 for LLID 1, BTstack puts the L2CAP PDU
 * together; held at the baseband (not acknowledged) while the ring is full.
 *
 * LE ACL: one link, handle 0x0001. Down: a packet of at most 251 bytes
 * (CTRL_ACL_N queued in the link layer, the count LE Read Buffer Size
 * gives, so BTstack never sends one more); packet boundary 01 continues an
 * L2CAP PDU, anything else starts one. Up: a data PDU with LLID 2 becomes
 * boundary 10 (start), LLID 1 boundary 01 (continuing), straight into the
 * ring from the handler (header and payload written apart: the IRQ stack
 * has no room for a copy).
 *
 * AES (m0-timing.md 5, m1-emulator.md 3.6): the plaintext to 0x4F1780, the
 * key to 0x4F1790, both least significant byte first as on HCI, 0x4F0D02
 * bit 12 set keeping its low 12 bits (the data offset 0x780 of the bring
 * up), then bit 14 done and bit 15 OK; the result at 0x4F1780, as it is.
 * Which half is the key is the emulator's reading of BBLib2's copies *(not
 * yet proven on the unit, registers.md open point 3)*; the host test
 * checks the AES zero vector and FIPS-197 against the model of that
 * reading.
 *
 * LE Rand (plan 20 M8.0): ctrl_rng.c's HMAC_DRBG, seeded from the
 * microphone or the battery voltage ADC through health tests (no hardware
 * random source is known). The same generator gives the link layer our
 * SKDs and IVs for each LL_ENC_REQ (the process timer, at most 10 ms after
 * it arrived; the engine computes the session key), the classic side its
 * random numbers and P-192 private keys (ctrl_hci_rand) and the
 * advertising delay its seed. bt_hw_init waits for the generator's first
 * seed (at most RNG_WAIT_MS) and refuses without it. Should it refuse later
 * (2^24 requests without a reseed: in practice unreachable), LE Rand
 * answers Hardware Failure (0x03) without a value, the other draws get
 * zeros, it is logged once, and the radio stops at the next process pass as
 * for the controller's own stop requests below (no SKDs reach the link
 * layer).
 *
 * Safety (plan section 4): the controller's own stop requests (sequencer
 * end, interrupt or receive storm; a refused random number) switch the
 * radio off at once and stop the host (bt_stop). The 15 minute automatic stop of OWN ADV does not
 * apply here: BTstack drives the radio as the normal firmware does.
 */
#include "platform.h"
#include "bt.h"
#include "ctrl.h"

#if CTRL_OWN && CTRL_HCI
#include "ctrl_reg.h"
#include "hci_link.h"
#include "bt_addr.h"

#define UL(x) ((unsigned long)(x))	/* the same source runs on the host */
#define HANDLE          0x0001U		/* our one LE link */
#define CL_HANDLE       0x0002U		/* the classic link (ctrl_classic.c) */
#define POLL_US         10000U		/* the process timer (as BBLib2's) */
#define AES_WAIT_US     2000U
#define RNG_WAIT_MS     5000U		/* bt_hw_init: the random generator's first seed at most */
#define BB_AES          0x004F0D02U	/* AES engine: start 12, busy 13, done 14, OK 15 */
#define AES_START       0x1000U
#define AES_BUSY        0x2000U
#define AES_DONE        0x4000U
#define AES_OK          0x8000U
#define EB_AES          0x004F1780U	/* plaintext, then the key at + 0x10 */

/* error codes (Core spec Vol 1, Part F) */
#define E_UNKNOWN_CMD   0x01U
#define E_UNKNOWN_CONN  0x02U
#define E_HW            0x03U
#define E_DISALLOWED    0x0CU
#define E_UNSUPP_PARAM  0x11U
#define E_INVALID_PARAM 0x12U
#define E_UNSUPP_REMOTE 0x1AU
#define E_EXISTS        0x0BU

/* event mask bits (page 1) and LE event mask bits we honour */
#define EV_CONN_DONE    2U
#define EV_CONN_REQ     3U
#define EV_DISCONN      4U
#define EV_AUTH         5U
#define EV_ROLE         17U
#define EV_FEATURES     10U
#define EV_KEY_REQ      22U
#define EV_KEY_NOTE     23U
#define EV_EXT_FEATURES 34U
#define EV_IO_REQ       48U
#define EV_IO_RSP       49U
#define EV_USER_CONF    50U
#define EV_SP_DONE      53U
#define EV_ENC          7U
#define EV_REFRESH      47U
#define EV_LE_META      61U
#define LE_CONN         0U
#define LE_UPDATE       2U
#define LE_LTK          4U
#define LE_LENGTH       6U

/* Read Local Supported Commands (Core spec Vol 4, Part E, 6.27): exactly
 * the commands above, as octet and bits (a 64 byte table would hold words
 * that read as addresses to check.py: octet 12 alone is 0x00800000) */
static const uint8_t commands[][2] = {
	{ 0, 0xB0 },			/* Create Connection, Disconnect, Create Connection Cancel */
	{ 1, 0x8F },			/* Accept and Reject Connection Request, Link Key Request
					 * Reply and Negative Reply, Authentication Requested */
	{ 2, 0x61 },			/* Set Connection Encryption, Read Remote Supported
					 * Features, Read Remote Extended Features */
	{ 5, 0xD0 },			/* Write Default Link Policy Settings, Set Event Mask,
					 * Reset */
	{ 7, 0xF3 },			/* Write and Read Local Name, Read and Write Page Timeout,
					 * Read and Write Scan Enable */
	{ 9, 0x03 },			/* Read and Write Class Of Device */
	{ 12, 0x80 },			/* Write Inquiry Mode */
	{ 14, 0xA8 },			/* Read Local Version, Read Local Supported Features,
					 * Read Buffer Size */
	{ 15, 0x02 },			/* Read BD_ADDR */
	{ 17, 0x42 },			/* Write Extended Inquiry Response, Write Simple Pairing
					 * Mode */
	{ 18, 0x80 },			/* IO Capability Request Reply */
	{ 19, 0x03 },			/* User Confirmation Request Reply and Negative Reply */
	{ 20, 0x18 },			/* IO Capability Request Negative Reply, Read Encryption
					 * Key Size */
	{ 24, 0x40 },			/* Write LE Host Support */
	{ 25, 0xB7 },			/* LE Set Event Mask, LE Read Buffer Size, LE Read Local
					 * Supported Features, LE Set Random Address, LE Set
					 * Advertising Parameters, LE Set Advertising Data */
	{ 26, 0x03 },			/* LE Set Scan Response Data, LE Set Advertise Enable */
	{ 27, 0xC0 },			/* LE Encrypt, LE Rand */
	{ 28, 0x06 },			/* LE Long Term Key Request Reply, Negative Reply */
};

static const uint8_t default_bd[6] = { BT_BD_ADDR_LSB_FIRST };

static struct {
	uint32_t on;			/* bt_hw_init done, no stop since */
	uint32_t dead;			/* a safety stop: the radio is off, the host stops */
	uint32_t timer;			/* process timer id + 1, 0: none */
	uint32_t in_poll;
	uint8_t ev_mask[8], le_mask[8];
	uint8_t rnd_addr[6], have_rnd;
	uint16_t adv_min, adv_max;
	uint8_t adv_type, own_type, adv_chans, adv_filter;
	uint8_t adv_n, scan_n;
	uint8_t adv[31], scan[31];
	volatile uint8_t adv_on;	/* advertising as the host asked (off again at a connection) */
	volatile uint8_t link;		/* LE Connection Complete sent, no Disconnection Complete yet */
	volatile uint8_t ltk_wait;	/* LE Long Term Key Request sent, no answer yet */
	uint8_t rng_stop;		/* the random generator refused: a safety stop */
	uint32_t cmds, unknown;		/* commands, of them unknown */
	uint32_t enc_log;		/* encryption starts logged */
	/* classic (M5.2) */
	volatile uint8_t cl_link;	/* Connection Complete 0 sent, no Disconnection Complete yet */
	uint8_t inq_mode, ssp, le_host, simul;
	uint16_t page_to;		/* slots */
	uint16_t policy;		/* Write Default Link Policy Settings */
	/* events of a classic command held until its Command Status or Complete */
	uint8_t hold;
	uint32_t held_n;
	uint8_t held[96];
} h;

/* bt.h's state of bt_hw.c, and the link layer's queue of host packets, both
 * from the heap while the radio is on (.bss has no room left) */
static uint8_t *ring;			/* BT_RING_BYTES */
static struct ctrl_acl *acl_q;		/* CTRL_ACL_N */
static volatile uint32_t ring_head, ring_tail;
static struct bt_stats st;
static void (*proc_hook)(void);
static uint8_t bd_addr[6];
static uint32_t have_addr;

static uint32_t rd16(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

static void wr16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

/* ---- the RX ring (as bt_hw.c's: u16 length, u8 type, bytes; ISR safe) ------------------------- */

static uint32_t ring_put2(uint32_t type, const uint8_t *a, uint32_t na, const uint8_t *b, uint32_t nb)
{
	uint32_t s = crit_enter(), n = na + nb, hd, i;

	if (!ring || n > 0xFFFFU || BT_RING_BYTES - (ring_head - ring_tail) < n + 3U) {
		st.ring_drops++;
		crit_exit(s);
		return 0;
	}
	hd = ring_head;
	ring[hd++ % BT_RING_BYTES] = (uint8_t)n;
	ring[hd++ % BT_RING_BYTES] = (uint8_t)(n >> 8);
	ring[hd++ % BT_RING_BYTES] = (uint8_t)type;
	for (i = 0; i < na; i++)
		ring[hd++ % BT_RING_BYTES] = a[i];
	for (i = 0; i < nb; i++)
		ring[hd++ % BT_RING_BYTES] = b[i];
	ring_head = hd;
	if (hd - ring_tail > st.ring_peak)
		st.ring_peak = hd - ring_tail;
	crit_exit(s);
	return 1;
}

uint32_t bt_ring_put(uint32_t type, const uint8_t *p, uint32_t n)
{
	return ring_put2(type, p, n, 0, 0);
}

uint32_t bt_ring_get(uint32_t *type, uint8_t *buf, uint32_t max)
{
	uint32_t s, n, i, t;

	s = crit_enter();
	if (!ring || ring_head == ring_tail) {
		crit_exit(s);
		return 0;
	}
	t = ring_tail;
	n = ring[t++ % BT_RING_BYTES];
	n |= (uint32_t)ring[t++ % BT_RING_BYTES] << 8;
	*type = ring[t++ % BT_RING_BYTES];
	for (i = 0; i < n; i++, t++)
		if (i < max)
			buf[i] = ring[t % BT_RING_BYTES];
	ring_tail = t;
	crit_exit(s);
	return n;
}

/* ---- events ---------------------------------------------------------------------------------- */

static uint32_t mask_bit(const uint8_t *m, uint32_t bit)
{
	return (m[bit >> 3] >> (bit & 7U)) & 1U;
}

static uint32_t le_event_on(uint32_t bit)
{
	return mask_bit(h.ev_mask, EV_LE_META) && mask_bit(h.le_mask, bit);
}

static void event(const uint8_t *e, uint32_t n)
{
	uint32_t s = crit_enter();

	if (h.hold && h.held_n + 1U + n <= sizeof(h.held)) {
		h.held[h.held_n++] = (uint8_t)n;
		memcpy(h.held + h.held_n, e, n);
		h.held_n += n;
		crit_exit(s);
		return;
	}
	crit_exit(s);
	bt_ring_put(HCI_LINK_UP_EVENT, e, n);
}

/* the events a classic command caused, after its own Command Status or
 * Complete (in one critical section: nothing comes between) */
static void unhold(void)
{
	uint32_t s = crit_enter(), i, n;

	h.hold = 0;
	for (i = 0; i < h.held_n; i += 1U + n) {
		n = h.held[i];
		bt_ring_put(HCI_LINK_UP_EVENT, h.held + i + 1U, n);
	}
	h.held_n = 0;
	crit_exit(s);
}

/* Command Complete: op, status, then the return parameters */
static void complete(uint32_t op, uint32_t status, const uint8_t *rp, uint32_t n)
{
	uint8_t e[6 + 248];

	e[0] = 0x0E;
	e[1] = (uint8_t)(4U + n);
	e[2] = 1;			/* one command may be sent */
	wr16(e + 3, op);
	e[5] = (uint8_t)status;
	if (n)
		memcpy(e + 6, rp, n);
	bt_ring_put(HCI_LINK_UP_EVENT, e, 6U + n);	/* never held */
}

static void cstatus(uint32_t op, uint32_t status)
{
	uint8_t e[6];

	e[0] = 0x0F;
	e[1] = 4;
	e[2] = (uint8_t)status;
	e[3] = 1;
	wr16(e + 4, op);
	bt_ring_put(HCI_LINK_UP_EVENT, e, 6);	/* never held */
}

/* Command Complete with status and the connection handle */
static void complete_handle(uint32_t op, uint32_t status, uint32_t handle)
{
	uint8_t rp[2];

	wr16(rp, handle);
	complete(op, status, rp, 2);
}

/* ---- the link layer's hooks (in the handler) ------------------------------------------------ */

static void hk_up(const struct ctrl_link_stats *l)
{
	uint8_t e[21];

	h.link = 1;
	h.adv_on = 0;			/* a connectable advertiser stops at a connection */
	h.ltk_wait = 0;
	if (!le_event_on(LE_CONN))
		return;
	e[0] = 0x3E;
	e[1] = 19;
	e[2] = 0x01;			/* LE Connection Complete */
	e[3] = 0;
	wr16(e + 4, HANDLE);
	e[6] = 1;			/* peripheral */
	e[7] = l->peer_type;
	memcpy(e + 8, l->peer, 6);
	wr16(e + 14, l->interval);
	wr16(e + 16, l->latency);
	wr16(e + 18, l->timeout);
	e[20] = (uint8_t)l->sca;
	event(e, sizeof(e));
}

static void hk_down(uint32_t reason)
{
	uint8_t e[6];

	h.link = 0;
	h.ltk_wait = 0;
	if (!mask_bit(h.ev_mask, EV_DISCONN))
		return;
	e[0] = 0x05;
	e[1] = 4;
	e[2] = 0;
	wr16(e + 3, HANDLE);
	e[5] = (uint8_t)reason;
	event(e, sizeof(e));
}

static void hk_acl_in(uint32_t llid, const uint8_t *b, uint32_t len)
{
	uint8_t hd[4];

	/* boundary 10: the start of an L2CAP PDU, 01: a continuing piece */
	wr16(hd, HANDLE | (llid == 2U ? 0x2000U : 0x1000U));
	wr16(hd + 2, len);
	ring_put2(HCI_LINK_UP_ACL, hd, 4, b, len);
}

static void hk_acl_done(void)
{
	uint8_t e[7];

	e[0] = 0x13;			/* Number Of Completed Packets: one handle, one packet */
	e[1] = 5;
	e[2] = 1;
	wr16(e + 3, HANDLE);
	wr16(e + 5, 1);
	event(e, sizeof(e));
}

static void hk_update(uint32_t interval, uint32_t latency, uint32_t timeout)
{
	uint8_t e[12];

	if (!le_event_on(LE_UPDATE))
		return;
	e[0] = 0x3E;
	e[1] = 10;
	e[2] = 0x03;			/* LE Connection Update Complete */
	e[3] = 0;
	wr16(e + 4, HANDLE);
	wr16(e + 6, interval);
	wr16(e + 8, latency);
	wr16(e + 10, timeout);
	event(e, sizeof(e));
}

/* the time of n bytes at 1 Mbit/s: (n + 14 bytes of the rest of the packet) x 8 us */
static uint32_t pdu_us(uint32_t n)
{
	return (n + 14U) * 8U;
}

static void hk_length(uint32_t tx, uint32_t rx)
{
	uint8_t e[13];

	if (!le_event_on(LE_LENGTH))
		return;
	e[0] = 0x3E;
	e[1] = 11;
	e[2] = 0x07;			/* LE Data Length Change */
	wr16(e + 3, HANDLE);
	wr16(e + 5, tx);
	wr16(e + 7, pdu_us(tx));
	wr16(e + 9, rx);
	wr16(e + 11, pdu_us(rx));
	event(e, sizeof(e));
}

static void hk_ltk_req(const uint8_t rand[8], uint32_t ediv)
{
	uint8_t e[15];

	if (!le_event_on(LE_LTK)) {	/* the host does not want it: no key */
		ctrl_link_ltk_negative();
		return;
	}
	h.ltk_wait = 1;
	e[0] = 0x3E;
	e[1] = 13;
	e[2] = 0x05;			/* LE Long Term Key Request */
	wr16(e + 3, HANDLE);
	memcpy(e + 5, rand, 8);
	wr16(e + 13, ediv);
	event(e, sizeof(e));
}

/* Encryption Change (status 0, on) or, after a pause, Encryption Key
 * Refresh Complete */
static void hk_enc(uint32_t refresh)
{
	uint8_t e[6];

	if (!mask_bit(h.ev_mask, refresh ? EV_REFRESH : EV_ENC))
		return;
	e[0] = refresh ? 0x30 : 0x08;
	e[1] = refresh ? 3 : 4;
	e[2] = 0;
	wr16(e + 3, HANDLE);
	e[5] = 1;
	event(e, refresh ? 5U : 6U);
}

static uint32_t aes(const uint8_t key[16], const uint8_t pt[16], uint8_t out[16]);

static const struct ctrl_link_hooks hooks = {
	.up = hk_up,
	.down = hk_down,
	.acl_in = hk_acl_in,
	.acl_done = hk_acl_done,
	.update = hk_update,
	.length = hk_length,
	.ltk_req = hk_ltk_req,
	.enc = hk_enc,
	.aes = aes,
};

/* ---- the classic link's events (ctrl_classic.c, M5.2) ----------------------------------------- */

void ctrl_hci_cl_conn_req(const uint8_t bd[6], uint32_t cod)
{
	uint8_t e[12];

	if (!mask_bit(h.ev_mask, EV_CONN_REQ))
		return;			/* never asked: the Connection Accept Timeout refuses it */
	e[0] = 0x04;
	e[1] = 10;
	memcpy(e + 2, bd, 6);
	e[8] = (uint8_t)cod;
	e[9] = (uint8_t)(cod >> 8);
	e[10] = (uint8_t)(cod >> 16);
	e[11] = 1;			/* ACL */
	event(e, sizeof(e));
}

static void conn_done(uint32_t status, const uint8_t bd[6])
{
	uint8_t e[13];

	if (!mask_bit(h.ev_mask, EV_CONN_DONE))
		return;
	e[0] = 0x03;
	e[1] = 11;
	e[2] = (uint8_t)status;
	wr16(e + 3, CL_HANDLE);
	memcpy(e + 5, bd, 6);
	e[11] = 1;			/* ACL */
	e[12] = 0;			/* encryption off */
	event(e, sizeof(e));
}

void ctrl_hci_cl_conn_done(uint32_t status, const uint8_t bd[6])
{
	if (!status)
		h.cl_link = 1;
	conn_done(status, bd);
}

void ctrl_hci_cl_down(uint32_t reason)
{
	uint8_t e[6];

	h.cl_link = 0;
	if (!mask_bit(h.ev_mask, EV_DISCONN))
		return;
	e[0] = 0x05;
	e[1] = 4;
	e[2] = 0;
	wr16(e + 3, CL_HANDLE);
	e[5] = (uint8_t)reason;
	event(e, sizeof(e));
}

uint32_t ctrl_hci_cl_acl_in(uint32_t llid, const uint8_t *b, uint32_t n)
{
	uint8_t hd[4];

	if (!ring || BT_RING_BYTES - (ring_head - ring_tail) < n + 7U)
		return 0;		/* no room: the baseband holds the packet */
	wr16(hd, CL_HANDLE | (llid == 2U ? 0x2000U : 0x1000U));
	wr16(hd + 2, n);
	return ring_put2(HCI_LINK_UP_ACL, hd, 4, b, n);
}

void ctrl_hci_cl_acl_done(void)
{
	uint8_t e[7];

	e[0] = 0x13;			/* Number Of Completed Packets */
	e[1] = 5;
	e[2] = 1;
	wr16(e + 3, CL_HANDLE);
	wr16(e + 5, 1);
	event(e, sizeof(e));
}

void ctrl_hci_cl_key_req(const uint8_t bd[6])
{
	uint8_t e[8];

	if (!mask_bit(h.ev_mask, EV_KEY_REQ)) {
		(void)ctrl_cl_link_key(bd, 0);	/* as a negative reply */
		return;
	}
	e[0] = 0x17;
	e[1] = 6;
	memcpy(e + 2, bd, 6);
	event(e, sizeof(e));
}

void ctrl_hci_cl_auth(uint32_t status)
{
	uint8_t e[5];

	if (!mask_bit(h.ev_mask, EV_AUTH))
		return;
	e[0] = 0x06;
	e[1] = 3;
	e[2] = (uint8_t)status;
	wr16(e + 3, CL_HANDLE);
	event(e, sizeof(e));
}

void ctrl_hci_cl_enc(uint32_t status, uint32_t on)
{
	uint8_t e[6];

	if (!mask_bit(h.ev_mask, EV_ENC))
		return;
	e[0] = 0x08;
	e[1] = 4;
	e[2] = (uint8_t)status;
	wr16(e + 3, CL_HANDLE);
	e[5] = (uint8_t)on;
	event(e, sizeof(e));
}

void ctrl_hci_cl_features(uint32_t status, int32_t page, uint32_t max, const uint8_t f[8])
{
	uint8_t e[15];

	if (page < 0) {
		if (!mask_bit(h.ev_mask, EV_FEATURES))
			return;
		e[0] = 0x0B;
		e[1] = 11;
		e[2] = (uint8_t)status;
		wr16(e + 3, CL_HANDLE);
		memcpy(e + 5, f, 8);
		event(e, 13);
		return;
	}
	if (!mask_bit(h.ev_mask, EV_EXT_FEATURES))
		return;
	e[0] = 0x23;
	e[1] = 13;
	e[2] = (uint8_t)status;
	wr16(e + 3, CL_HANDLE);
	e[5] = (uint8_t)page;
	e[6] = (uint8_t)max;
	memcpy(e + 7, f, 8);
	event(e, 15);
}

void ctrl_hci_cl_io_req(const uint8_t bd[6])
{
	uint8_t e[8];

	if (!mask_bit(h.ev_mask, EV_IO_REQ)) {
		(void)ctrl_cl_io_reply(bd, 0, 0x18);	/* nobody to ask: pairing not allowed */
		return;
	}
	e[0] = 0x31;			/* IO Capability Request */
	e[1] = 6;
	memcpy(e + 2, bd, 6);
	event(e, sizeof(e));
}

void ctrl_hci_cl_io_rsp(const uint8_t bd[6], uint32_t io, uint32_t oob, uint32_t auth)
{
	uint8_t e[11];

	if (!mask_bit(h.ev_mask, EV_IO_RSP))
		return;
	e[0] = 0x32;			/* IO Capability Response: the peer's */
	e[1] = 9;
	memcpy(e + 2, bd, 6);
	e[8] = (uint8_t)io;
	e[9] = (uint8_t)oob;
	e[10] = (uint8_t)auth;
	event(e, sizeof(e));
}

void ctrl_hci_cl_user_conf(const uint8_t bd[6], uint32_t value)
{
	uint8_t e[12];

	if (!mask_bit(h.ev_mask, EV_USER_CONF)) {
		(void)ctrl_cl_user_reply(bd, 0);	/* nobody to ask: as a negative reply */
		return;
	}
	e[0] = 0x33;			/* User Confirmation Request: the six digits */
	e[1] = 10;
	memcpy(e + 2, bd, 6);
	e[8] = (uint8_t)value;
	e[9] = (uint8_t)(value >> 8);
	e[10] = (uint8_t)(value >> 16);
	e[11] = (uint8_t)(value >> 24);
	event(e, sizeof(e));
}

void ctrl_hci_cl_sp_done(uint32_t status, const uint8_t bd[6])
{
	uint8_t e[9];

	if (!mask_bit(h.ev_mask, EV_SP_DONE))
		return;
	e[0] = 0x36;
	e[1] = 7;
	e[2] = (uint8_t)status;
	memcpy(e + 3, bd, 6);
	event(e, sizeof(e));
}

void ctrl_hci_cl_key_note(const uint8_t bd[6], const uint8_t key[16], uint32_t type)
{
	uint8_t e[25];

	if (!mask_bit(h.ev_mask, EV_KEY_NOTE))
		return;
	e[0] = 0x18;			/* Link Key Notification */
	e[1] = 23;
	memcpy(e + 2, bd, 6);
	memcpy(e + 8, key, 16);
	e[24] = (uint8_t)type;
	event(e, sizeof(e));
}

void ctrl_hci_cl_role(uint32_t status, const uint8_t bd[6], uint32_t role)
{
	uint8_t e[10];

	if (!mask_bit(h.ev_mask, EV_ROLE))
		return;
	e[0] = 0x12;			/* Role Change */
	e[1] = 8;
	e[2] = (uint8_t)status;
	memcpy(e + 3, bd, 6);
	e[9] = (uint8_t)role;
	event(e, sizeof(e));
}

/* ---- the AES engine and LE Rand --------------------------------------------------------------- */

/* AES-128 of pt under key (both least significant byte first, as on HCI);
 * 1 ok. In software (aes128.c), not on the hardware engine 0x4F0D02: plan 20
 * M8.2 S3 (m8-plan.md 10.10, 10.11) device 1's engine hung busy (0x3780)
 * when a run started during an A2DP stream, and every later LE encryption
 * failed until a radio restart; clearing its start bit did not free it */
static uint32_t aes(const uint8_t key[16], const uint8_t pt[16], uint8_t out[16])
{
	uint8_t k[16], d[16], o[16];
	uint32_t i;

	for (i = 0; i < 16; i++) {
		k[i] = key[15U - i];
		d[i] = pt[15U - i];
	}
	aes128_encrypt(k, d, o);
	for (i = 0; i < 16; i++)
		out[i] = o[15U - i];
	return 1;
}

uint32_t ctrl_hci_aes(const uint8_t key[16], const uint8_t pt[16], uint8_t out[16])
{
	return aes(key, pt, out);
}

/* n bytes from the random generator; refused: zeros, logged once, the
 * radio stopped at the next process pass (safety); 1 ok */
static uint32_t rnd(uint8_t *out, uint32_t n)
{
	if (ctrl_rng_generate(out, n, 0, 0))
		return 1;
	memset(out, 0, n);
	if (!h.rng_stop)
		log_printf("bt: own controller: the random generator refused %lu bytes", UL(n));
	h.rng_stop = 1;
	return 0;
}

void ctrl_hci_rand(uint8_t *out, uint32_t n)
{
	(void)rnd(out, n);
}

/* ---- advertising -------------------------------------------------------------------------------- */

static void adv_stop(void)
{
	uint32_t s;

	ctrl_link_arm(0);
	s = crit_enter();
	if (ctrl_hw_on() && ctrl_link_state() != CTRL_LINK_UP) {
		ctrl_ring_set_link(0);	/* every entry made idle: no more events */
		WR16(BB_EN_LE, RD16(BB_EN_LE) & ~LE_CONNECT);
	}
	crit_exit(s);
	h.adv_on = 0;
}

/* advertising with the host's parameters and data; 0 ok, else the error code */
static uint32_t adv_start(void)
{
	const uint8_t *a = h.own_type ? h.rnd_addr : bt_hw_addr();
	uint8_t r[4];
	uint32_t ticks;

	if (h.own_type && !h.have_rnd)
		return E_INVALID_PARAM;
	ctrl_adv_set(a, !h.own_type, h.adv, h.adv_n, h.scan, h.scan_n);
	ctrl_link_arm(h.adv_type == 0);	/* ADV_IND: a CONNECT_IND sets the link up */
	if (!ctrl_adv_setup(h.adv_type)) {
		ctrl_link_arm(0);
		return E_HW;
	}
	/* the interval in 0.625 ms units, the ring in 1.25 ms ticks (plus
	 * 0..8 ticks of advDelay from the ring) */
	ticks = (h.adv_max + 1U) / 2U;
	(void)rnd(r, 4);
	ctrl_ring_start(ticks, (uint32_t)r[0] | (uint32_t)r[1] << 8 | (uint32_t)r[2] << 16 |
			(uint32_t)r[3] << 24);
	h.adv_on = 1;
	return 0;
}

/* ---- commands ---------------------------------------------------------------------------------- */

static void defaults(void)
{
	static const uint8_t ev_default[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x1F, 0, 0 };

	memcpy(h.ev_mask, ev_default, 8);
	memset(h.le_mask, 0, 8);
	h.le_mask[0] = 0x1F;
	h.have_rnd = 0;
	h.adv_min = h.adv_max = 0x0800;
	h.adv_type = h.own_type = h.adv_filter = 0;
	h.adv_chans = 7;
	h.adv_n = h.scan_n = 0;
	h.page_to = 0x2000;		/* 5.12 s, the Core spec default */
	h.inq_mode = h.ssp = h.le_host = h.simul = 0;
	h.policy = 0;
}

/* the classic settings back to their defaults (Reset) */
static void cl_defaults(void)
{
	uint8_t z[248];

	memset(z, 0, sizeof(z));
	(void)ctrl_cl_set_scan(0);
	ctrl_cl_set_cod(0);
	ctrl_cl_set_name(z);
	ctrl_cl_set_eir(z);
	ctrl_cl_set_host_feat(0, 0, 0);
	ctrl_cl_set_policy(0);
}

static uint32_t link_handle(const uint8_t *a)
{
	return h.link && (rd16(a) & 0x0FFFU) == HANDLE;
}

static uint32_t cl_handle(const uint8_t *a)
{
	return h.cl_link && (rd16(a) & 0x0FFFU) == CL_HANDLE;
}

static void cmd_adv_params(uint32_t op, const uint8_t *a)
{
	uint32_t mn = rd16(a), mx = rd16(a + 2), type = a[4], own = a[5];

	if (h.adv_on) {
		complete(op, E_DISALLOWED, 0, 0);
		return;
	}
	if (type > 4 || own > 3 || !a[13] || a[13] > 7 || a[14] > 3 || mn < 0x20U || mx > 0x4000U ||
	    mn > mx) {
		complete(op, E_INVALID_PARAM, 0, 0);
		return;
	}
	if (type == 1 || type == 4 || own > 1 || a[13] != 7 || a[14]) {
		/* directed advertising, privacy (own types 2, 3), fewer channels,
		 * an accept list filter: not ours */
		complete(op, E_UNSUPP_PARAM, 0, 0);
		return;
	}
	h.adv_min = (uint16_t)mn;
	h.adv_max = (uint16_t)mx;
	h.adv_type = (uint8_t)type;
	h.own_type = (uint8_t)own;
	h.adv_chans = a[13];
	h.adv_filter = a[14];
	complete(op, 0, 0, 0);
}

/* LE Set Advertising Data or Scan Response Data: length, 31 bytes */
static void cmd_data(uint32_t op, const uint8_t *a, uint8_t *d, uint8_t *n)
{
	uint32_t st_;

	if (a[0] > 31U) {
		complete(op, E_INVALID_PARAM, 0, 0);
		return;
	}
	*n = a[0];
	memcpy(d, a + 1, a[0]);
	st_ = 0;
	if (h.adv_on) {			/* in force at once: the advertiser set up again */
		adv_stop();
		st_ = adv_start();
	}
	complete(op, st_, 0, 0);
}

static void cmd_adv_enable(uint32_t op, uint32_t on)
{
	uint32_t r = 0;

	if (on > 1U) {
		r = E_INVALID_PARAM;
	} else if (on && !h.adv_on) {
		/* one link: no advertising while it is up (BTstack's default too) */
		r = h.link || ctrl_link_state() == CTRL_LINK_UP ? E_DISALLOWED : adv_start();
	} else if (!on && h.adv_on) {
		adv_stop();
	}
	complete(op, r, 0, 0);
}

static void cmd_reset(uint32_t op)
{
	if (h.adv_on)
		adv_stop();
	if (h.link)
		ctrl_link_terminate(0x16);	/* terminated by the local host */
	if (h.cl_link)
		(void)ctrl_cl_disconnect(0x16);
	(void)ctrl_cl_page_cancel(0);	/* a page under way stops, nothing to the host */
	defaults();
	cl_defaults();
	complete(op, 0, 0, 0);
}

/* ---- classic commands (M5.2) ------------------------------------------------------------------- */

/* the BD_ADDR of the classic link up (Connection Complete sent) */
static uint32_t cl_addr(const uint8_t *a)
{
	return h.cl_link && !memcmp(a, ctrl_cl_peer(), 6);
}

/* the classic commands; 1: handled */
static uint32_t cmd_classic(uint32_t op, const uint8_t *a)
{
	uint8_t rp[248];
	uint32_t st_, k = 0;

	switch (op) {
	case 0x0405:			/* Create Connection: BD_ADDR, packet types, repetition
					 * mode, reserved, clock offset, allow role switch (M5.4) */
		cstatus(op, cl_addr(a) ? E_EXISTS : ctrl_cl_page(a, a[8], rd16(a + 10), h.page_to, a[12]));
		return 1;
	case 0x0408:			/* Create Connection Cancel */
		complete(op, ctrl_cl_page_cancel(a), a, 6);
		return 1;
	case 0x0409:			/* Accept Connection Request (as slave whatever the role) */
		cstatus(op, a[6] > 1U ? E_INVALID_PARAM : ctrl_cl_accept(a));
		return 1;
	case 0x040A:			/* Reject Connection Request */
		cstatus(op, a[6] < 0x0DU || a[6] > 0x0FU ? E_INVALID_PARAM : ctrl_cl_reject(a, a[6]));
		return 1;
	case 0x040B:			/* Link Key Request Reply */
		complete(op, ctrl_cl_link_key(a, a + 6), a, 6);
		return 1;
	case 0x040C:			/* Link Key Request Negative Reply (the guard) */
		complete(op, ctrl_cl_link_key(a, 0), a, 6);
		return 1;
	case 0x0411:			/* Authentication Requested */
		cstatus(op, cl_handle(a) ? ctrl_cl_auth() : E_UNKNOWN_CONN);
		return 1;
	case 0x0413:			/* Set Connection Encryption */
		cstatus(op, !cl_handle(a) ? E_UNKNOWN_CONN : a[2] > 1U ? E_INVALID_PARAM :
			ctrl_cl_encrypt(a[2]));
		return 1;
	case 0x041B:			/* Read Remote Supported Features */
		cstatus(op, cl_handle(a) ? ctrl_cl_features(-1) : E_UNKNOWN_CONN);
		return 1;
	case 0x041C:			/* Read Remote Extended Features */
		cstatus(op, cl_handle(a) ? ctrl_cl_features(a[2]) : E_UNKNOWN_CONN);
		return 1;
	case 0x042B:			/* IO Capability Request Reply: capability, OOB, auth */
		complete(op, ctrl_cl_io_reply(a, a + 6, 0), a, 6);
		return 1;
	case 0x0434:			/* IO Capability Request Negative Reply */
		complete(op, ctrl_cl_io_reply(a, 0, a[6]), a, 6);
		return 1;
	case 0x042C:			/* User Confirmation Request Reply */
	case 0x042D:			/* and Negative Reply */
		complete(op, ctrl_cl_user_reply(a, op == 0x042CU), a, 6);
		return 1;
	case 0x080F:			/* Write Default Link Policy Settings */
		h.policy = (uint16_t)rd16(a);
		ctrl_cl_set_policy(h.policy);
		complete(op, 0, 0, 0);
		return 1;
	case 0x0C13:			/* Write Local Name */
		ctrl_cl_set_name(a);
		complete(op, 0, 0, 0);
		return 1;
	case 0x0C14:			/* Read Local Name */
		complete(op, 0, ctrl_cl_get_name(), 248);
		return 1;
	case 0x0C17:			/* Read Page Timeout */
		wr16(rp, h.page_to);
		complete(op, 0, rp, 2);
		return 1;
	case 0x0C18:			/* Write Page Timeout */
		if (!rd16(a)) {
			complete(op, E_INVALID_PARAM, 0, 0);
			return 1;
		}
		h.page_to = (uint16_t)rd16(a);
		complete(op, 0, 0, 0);
		return 1;
	case 0x0C19:			/* Read Scan Enable */
		rp[0] = (uint8_t)ctrl_cl_get_scan();
		complete(op, 0, rp, 1);
		return 1;
	case 0x0C1A:			/* Write Scan Enable */
		complete(op, a[0] > 3U ? E_INVALID_PARAM : ctrl_cl_set_scan(a[0]), 0, 0);
		return 1;
	case 0x0C23:			/* Read Class of Device */
		k = ctrl_cl_get_cod();
		rp[0] = (uint8_t)k;
		rp[1] = (uint8_t)(k >> 8);
		rp[2] = (uint8_t)(k >> 16);
		complete(op, 0, rp, 3);
		return 1;
	case 0x0C24:			/* Write Class of Device */
		ctrl_cl_set_cod((uint32_t)a[0] | (uint32_t)a[1] << 8 | (uint32_t)a[2] << 16);
		complete(op, 0, 0, 0);
		return 1;
	case 0x0C45:			/* Write Inquiry Mode */
		if (a[0] > 2U) {
			complete(op, E_INVALID_PARAM, 0, 0);
			return 1;
		}
		h.inq_mode = a[0];
		complete(op, 0, 0, 0);
		return 1;
	case 0x0C52:			/* Write Extended Inquiry Response */
		if (a[0] > 1U) {
			complete(op, E_INVALID_PARAM, 0, 0);
			return 1;
		}
		ctrl_cl_set_eir(a + 1);
		complete(op, 0, 0, 0);
		return 1;
	case 0x0C56:			/* Write Simple Pairing Mode */
		if (a[0] > 1U) {
			complete(op, E_INVALID_PARAM, 0, 0);
			return 1;
		}
		h.ssp = a[0];
		ctrl_cl_set_host_feat(h.ssp, h.le_host, h.simul);
		complete(op, 0, 0, 0);
		return 1;
	case 0x0C6D:			/* Write LE Host Supported: LMP page 1 bits */
		h.le_host = (uint8_t)(a[0] != 0);
		h.simul = (uint8_t)(a[1] != 0);
		ctrl_cl_set_host_feat(h.ssp, h.le_host, h.simul);
		complete(op, 0, 0, 0);
		return 1;
	case 0x1408:			/* Read Encryption Key Size */
		st_ = cl_handle(a) ? ctrl_cl_key_size(&k) : E_UNKNOWN_CONN;
		wr16(rp, rd16(a) & 0x0FFFU);
		rp[2] = (uint8_t)(st_ ? 0U : k);
		complete(op, st_, rp, 3);
		return 1;
	default:
		return 0;
	}
}

static void cmd_ltk(uint32_t op, const uint8_t *a)
{
	uint32_t neg = op == 0x201BU, handle = rd16(a) & 0x0FFFU;

	if (!link_handle(a)) {
		complete_handle(op, E_UNKNOWN_CONN, handle);
		return;
	}
	if (!h.ltk_wait) {
		complete_handle(op, E_DISALLOWED, handle);
		return;
	}
	h.ltk_wait = 0;
	complete_handle(op, 0, handle);
	if (!neg) {
		if (ctrl_link_ltk_reply(a + 2) == 2)
			log_printf("own: LTK reply from the host: the AES engine failed, link ended with "
				   "LL_TERMINATE_IND 0x13");
		return;
	}
#if CTRL_KEY_MISSING
	/* Core spec Vol 6 Part B 5.1.3.1: the central's host is told, ours
	 * gets nothing more (no encryption change, Vol 4 Part E 7.7.8) */
	log_printf("own: LTK negative reply from the host: %s", ctrl_link_ltk_negative() == 2 ?
		   "after a pause, LL_TERMINATE_IND 0x06" : "LL_REJECT(_EXT)_IND 0x06, the link stays");
#else
	/* the Core spec's answer would be LL_REJECT_EXT_IND with 0x06 (key
	 * missing) to the central, on which a phone may delete its bond: the
	 * link ends instead (development guard, README "BTstack on our
	 * controller") */
	ctrl_link_ltk_negative();
	log_printf("own: LTK negative reply from the host: link ended with LL_TERMINATE_IND 0x13 "
		   "(bond safety guard: never LL_REJECT_EXT_IND 0x06)");
#endif
}

/* the parameter length each known command needs (0xFF: any) */
static uint32_t plen_of(uint32_t op)
{
	switch (op) {
	case 0x0406: case 0x0413: case 0x041C: return 3;
	case 0x0405: return 13;
	case 0x0408: case 0x040C: case 0x042C: case 0x042D: return 6;
	case 0x0409: case 0x040A: case 0x0434: return 7;
	case 0x040B: return 22;
	case 0x042B: return 9;
	case 0x0411: case 0x041B: case 0x080F: case 0x0C18: case 0x1408: return 2;
	case 0x0C13: return 248;
	case 0x0C1A: case 0x0C45: case 0x0C56: return 1;
	case 0x0C24: return 3;
	case 0x0C52: return 241;
	case 0x0C01: case 0x2001: return 8;
	case 0x0C6D: return 2;
	case 0x2005: return 6;
	case 0x2006: return 15;
	case 0x2008: case 0x2009: return 32;
	case 0x200A: return 1;
	case 0x2013: return 14;
	case 0x2017: return 32;
	case 0x201A: return 18;
	case 0x201B: return 2;
	default: return 0;
	}
}

int ctrl_hci_cmd(const uint8_t *p, uint32_t n)
{
	static const uint8_t version[8] = {
		CTRL_LL_VERSION, CTRL_LL_SUBVER & 0xFF, CTRL_LL_SUBVER >> 8, CTRL_LL_VERSION,
		CTRL_LL_COMPANY & 0xFF, CTRL_LL_COMPANY >> 8, CTRL_LL_SUBVER & 0xFF, CTRL_LL_SUBVER >> 8,
	};
	static const uint8_t buf_size[7] = {
		CTRL_CL_ACL_LEN & 0xFF, CTRL_CL_ACL_LEN >> 8, 0, CTRL_CL_ACL_N, 0, 0, 0,
	};
	static const uint8_t le_buf[3] = { CTRL_LL_MAX, 0, CTRL_ACL_N };
	static const uint8_t le_feat[8] = { CTRL_LL_FEATURES | CTRL_LL_FEAT_ENC, 0, 0, 0, 0, 0, 0, 0 };
	const uint8_t *a = p + 3;
	uint8_t rp[16], rp64[64];
	uint32_t op, done;

	if (n < 3 || n != 3U + p[2])
		return HCI_LINK_LENGTH;
	if (!h.on || h.dead)
		return HCI_LINK_NOINIT;
	op = rd16(p);
	h.cmds++;
	if (p[2] < plen_of(op)) {
		complete(op, E_INVALID_PARAM, 0, 0);
		return 0;
	}
	/* a classic command's events follow its own Command Status or Complete */
	h.hold = 1;
	done = cmd_classic(op, a);
	unhold();
	if (done)
		return 0;
	switch (op) {
	case 0x0406:			/* Disconnect: handle, reason */
		if (!link_handle(a) && !cl_handle(a))
			cstatus(op, E_UNKNOWN_CONN);
		else if (a[2] != 0x05 && a[2] != 0x13 && a[2] != 0x14 && a[2] != 0x15 && a[2] != 0x1A &&
			 a[2] != 0x29 && a[2] != 0x3B)
			cstatus(op, E_INVALID_PARAM);
		else if (cl_handle(a))
			cstatus(op, ctrl_cl_disconnect(a[2]));
		else
			cstatus(op, ctrl_link_terminate(a[2]) ? 0 : E_UNKNOWN_CONN);
		break;
	case 0x0C01:			/* Set Event Mask */
		memcpy(h.ev_mask, a, 8);
		complete(op, 0, 0, 0);
		break;
	case 0x0C03:
		cmd_reset(op);
		break;
	case 0x1001:
		complete(op, 0, version, sizeof(version));
		break;
	case 0x1002:
		memset(rp64, 0, sizeof(rp64));
		for (done = 0; done < sizeof(commands) / sizeof(commands[0]); done++)
			rp64[commands[done][0]] = commands[done][1];
		complete(op, 0, rp64, sizeof(rp64));
		break;
	case 0x1003:
		complete(op, 0, ctrl_cl_feat0, 8);
		break;
	case 0x1005:
		complete(op, 0, buf_size, sizeof(buf_size));
		break;
	case 0x1009:
		complete(op, 0, bt_hw_addr(), 6);
		break;
	case 0x2001:			/* LE Set Event Mask */
		memcpy(h.le_mask, a, 8);
		complete(op, 0, 0, 0);
		break;
	case 0x2002:
		complete(op, 0, le_buf, sizeof(le_buf));
		break;
	case 0x2003:
		complete(op, 0, le_feat, sizeof(le_feat));
		break;
	case 0x2005:			/* LE Set Random Address */
		if (h.adv_on) {
			complete(op, E_DISALLOWED, 0, 0);
			break;
		}
		memcpy(h.rnd_addr, a, 6);
		h.have_rnd = 1;
		complete(op, 0, 0, 0);
		break;
	case 0x2006:
		cmd_adv_params(op, a);
		break;
	case 0x2008:
		cmd_data(op, a, h.adv, &h.adv_n);
		break;
	case 0x2009:
		cmd_data(op, a, h.scan, &h.scan_n);
		break;
	case 0x200A:
		cmd_adv_enable(op, a[0]);
		break;
	case 0x2013:			/* LE Connection Update: see the top of the file */
		cstatus(op, link_handle(a) ? E_UNSUPP_REMOTE : E_UNKNOWN_CONN);
		break;
	case 0x2017:			/* LE Encrypt: key, plaintext */
		if (aes(a, a + 16, rp))
			complete(op, 0, rp, 16);
		else
			complete(op, E_HW, 0, 0);
		break;
	case 0x2018:			/* LE Rand; refused: Hardware Failure, no value */
		if (rnd(rp, 8))
			complete(op, 0, rp, 8);
		else
			complete(op, E_HW, 0, 0);
		break;
	case 0x201A:
	case 0x201B:
		cmd_ltk(op, a);
		break;
	default:
		h.unknown++;
		complete(op, E_UNKNOWN_CMD, 0, 0);
		break;
	}
	return 0;
}

int ctrl_hci_acl(const uint8_t *p, uint32_t n)
{
	uint32_t hf, len;

	if (n < 4 || !h.on || h.dead)
		return HCI_LINK_NOINIT;
	hf = rd16(p);
	len = rd16(p + 2);
	if ((hf & 0x0FFFU) == CL_HANDLE) {	/* the classic link (M5.2) */
		if (len != n - 4U || len > CTRL_CL_ACL_LEN || !h.cl_link)
			return 0x0C;
		return ctrl_cl_acl_put(p + 4, len, ((hf >> 12) & 3U) != 1U) ? 0 : 0x07;
	}
	if (len != n - 4U || len > CTRL_LL_MAX || (hf & 0x0FFFU) != HANDLE || !h.link)
		return 0x0C;		/* as BBLib2: unknown handle or link not up */
	/* packet boundary 01: a continuing piece, else the start of an L2CAP PDU */
	return ctrl_link_acl_put(p + 4, len, ((hf >> 12) & 3U) != 1U) ? 0 : 0x07;
}

/* ---- the process timer --------------------------------------------------------------------------- */

static const char *const why_words[] = {
	"-", "peer", "local", "sup_hw", "sup_sw", "est", "instant", "widen", "stop", "plan", "mic",
};

/* the link layer's reports: a line for the link going up or down, the rest
 * dropped (the host has them as HCI); a line per encryption start; our SKDs
 * and IVs for an LL_ENC_REQ */
static void reports(void)
{
	struct ctrl_link_rep r;
	struct ctrl_link_stats l;
	uint8_t skds[8], ivs[4];

	if (ctrl_link_enc_due() && rnd(skds, 8) && rnd(ivs, 4))
		ctrl_link_enc_rand(skds, ivs);
	ctrl_link_get(&l);
	if (l.state == CTRL_LINK_UP && l.enc_starts != h.enc_log) {
		h.enc_log = l.enc_starts;
		log_printf("own: link encrypted (%s), %lu start(s) on this link",
			   l.enc_refresh ? "key refresh" : "encryption start", UL(l.enc_starts));
	}

	while (ctrl_link_pop(&r)) {
		if (r.kind == CTRL_REP_UP) {
			ctrl_link_get(&l);
			log_printf("own: link up with %02x:%02x:%02x:%02x:%02x:%02x (%s), interval %lu x "
				   "1.25 ms, latency %lu, timeout %lu x 10 ms, %lu channels", l.peer[5], l.peer[4],
				   l.peer[3], l.peer[2], l.peer[1], l.peer[0], l.peer_type ? "random" : "public",
				   UL(l.interval), UL(l.latency), UL(l.timeout), UL(l.chans));
		} else if (r.kind == CTRL_REP_DOWN) {
			ctrl_link_get(&l);
			h.enc_log = 0;
			log_printf("own: link down, reason 0x%02x (%s), %lu events, %lu heard, %lu missed, "
				   "data %lu in %lu out, encryption starts %lu, MIC status %lu", r.b[0],
				   why_words[r.b[1] < sizeof(why_words) / sizeof(why_words[0]) ? r.b[1] : 0],
				   UL(l.events), UL(l.anchors), UL(l.missed), UL(l.acl_in), UL(l.tx_data),
				   UL(l.enc_starts), UL(l.enc_irq));
			/* plan 20 M8.2 S3: the room for our PDUs in flight (least room 0: no PDU over 27 bytes) */
			log_printf("own: link TX: %lu events with a PDU in flight, %lu short; least room %lu us, "
				   "need %lu; held %lu at most; aes %04lx", UL(l.tx_ev), UL(l.tx_short),
				   UL(l.tx_room_min == 0xFFFFFFFFU ? 0U : l.tx_room_min), UL(l.tx_need_max),
				   UL(l.tx_hold_max), UL(RD16(BB_AES)));
		} else if (r.kind == CTRL_REP_REFUSED) {
			log_printf("own: a CONNECT_IND refused (field %u out of range)", r.b[0]);
		}
	}
}

/* a stop request of the controller (plan section 4): radio off now, the
 * host stopped after it */
static uint32_t safety(void)
{
	struct ctrl_stats s;
	struct ctrl_link_stats l;
	uint8_t e[6];
	const char *why;

	ctrl_get_stats(&s);
	if (!s.stop_req && !h.rng_stop)
		return 0;
	ctrl_link_get(&l);		/* the LE link as the stop found it */
	why = s.stop_req & CTRL_REQ_SEQ ? "sequencer end status" :
	      s.stop_req & CTRL_REQ_RXSTORM ? "receive storm" :
	      s.stop_req ? "interrupt storm" : "random generator refused";
	h.dead = 1;
	ctrl_hw_stop();			/* line 9 masked first: no hook runs after this */
	ctrl_link_halt();
	ctrl_link_set_hooks(0, 0);
	ctrl_cl_halt();
	h.adv_on = 0;
	if (h.cl_link) {		/* the classic link is gone too */
		h.cl_link = 0;
		e[0] = 0x05;
		e[1] = 4;
		e[2] = 0;
		wr16(e + 3, CL_HANDLE);
		e[5] = 0x08;
		event(e, sizeof(e));
	}
	if (h.link) {			/* BTstack is told the link is gone */
		h.link = 0;
		e[0] = 0x05;
		e[1] = 4;
		e[2] = 0;
		wr16(e + 3, HANDLE);
		e[5] = 0x08;
		event(e, sizeof(e));
	}
	log_printf("bt: own controller: %s (0x%04lx): radio off, host stopped", why, UL(s.st178));
	if (s.stop_req & CTRL_REQ_STORM) {	/* plan 20 M8.2 S3: which source it was */
		char t[CTRL_STORM_KEEP * 17U + 16U];

		ctrl_storm_text(t, sizeof(t));
		log_printf("own: storm statuses (address=status/enable):%s; LE link state %lu, "
			   "encryption %lu", t, UL(l.state), UL(l.enc));
	}
	bt_stop("own controller stop request");
	return 1;
}

static void process(int id, void *arg)
{
	uint64_t t0;
	uint32_t us;

	(void)id;
	(void)arg;
	if (!h.on || h.dead || h.in_poll)
		return;
	h.in_poll = 1;
	t0 = uptime_us();
	reports();
	ctrl_cl_poll();
	if (safety()) {
		h.in_poll = 0;
		return;
	}
	us = (uint32_t)(uptime_us() - t0);
	st.proc++;
	if (us > st.proc_max_us)
		st.proc_max_us = us;
	h.in_poll = 0;
	if (proc_hook)
		proc_hook();
	else
		bt_hci_poll();
}

/* ---- bt.h's bt_hw_* interface ----------------------------------------------------------------------- */

void bt_hw_process_now(void)
{
	process(0, 0);
}

void bt_hw_set_hook(void (*hook)(void))
{
	proc_hook = hook;
}

uint32_t bt_hw_hosted(void)
{
	return h.on && proc_hook;
}

void bt_hw_set_addr(const uint8_t bd[6])
{
	memcpy(bd_addr, bd, sizeof(bd_addr));
	have_addr = 1;
}

const uint8_t *bt_hw_addr(void)
{
	return have_addr ? bd_addr : default_bd;
}

static uint32_t step_of(uint32_t s)
{
	return s == CTRL_STEP_BOARD ? BT_STEP_BOARD : s == CTRL_STEP_ANA ? BT_STEP_ANA :
	       s == CTRL_STEP_HEAP ? BT_STEP_HEAP : BT_STEP_INIT;
}

static void release(void)
{
	if (ring) {
		st.ring_used = ring_head - ring_tail;
		mem_free(ring);
		ring = 0;
	}
	if (acl_q) {
		mem_free(acl_q);
		acl_q = 0;
	}
	ctrl_cl_halt();
}

uint32_t bt_hw_init(struct bt_init_info *r)
{
	struct ctrl_start cs;
	uint64_t t0 = uptime_us();
	int id;

	memset(r, 0, sizeof(*r));
	if (h.on)
		return 0;
	if (ctrl_hw_on()) {
		log_printf("bt: refused: an OWN session has the radio (OWN STOP first)");
		r->step = BT_STEP_INIT;
		return 0;
	}
	/* no radio without random numbers (the raw mode's BT INIT too; the
	 * host's start waited already) */
	if (!ctrl_rng_wait(RNG_WAIT_MS)) {
		log_printf("bt: refused: the random generator is not ready");
		r->step = BT_STEP_INIT;
		return 0;
	}
	memset(&st, 0, sizeof(st));
	ring = mem_alloc(BT_RING_BYTES);
	acl_q = mem_alloc(CTRL_ACL_N * sizeof(*acl_q));
	if (!ring || !acl_q || !ctrl_cl_open(bt_hw_addr())) {
		log_printf("bt: no room in the heap for the %lu byte ring, %lu ACL buffers and the classic "
			   "link", UL(BT_RING_BYTES), UL(CTRL_ACL_N));
		release();
		r->step = BT_STEP_HEAP;
		return 0;
	}
	ring_head = ring_tail = 0;
	if (!ctrl_hw_start(&cs)) {
		release();
		r->step = step_of(cs.step);
		r->ms = (uint32_t)((uptime_us() - t0) / 1000U);
		return 0;
	}
	r->trim = cs.trim;
	r->c8 = cs.c8;
	r->anaf_before = cs.anaf_before;
	r->anaf_after = cs.anaf_after;
	r->version = "own controller (plan 20 M4.2)";
	memset(&h, 0, sizeof(h));
	defaults();
	ctrl_link_set_hooks(&hooks, acl_q);
	h.on = 1;
	id = timer_start(POLL_US, POLL_US, process, 0);
	if (id < 0) {
		log_printf("bt: no software timer for the process task");
		bt_hw_stop();
		r->step = BT_STEP_INIT;
		return 0;
	}
	h.timer = (uint32_t)id + 1U;
	r->ms = (uint32_t)((uptime_us() - t0) / 1000U);
	log_printf("bt: own controller up in %lu ms, trim 0x%04lx, ring %lu bytes, %lu ACL buffers of %lu",
		   UL(r->ms), UL(r->trim), UL(BT_RING_BYTES), UL(CTRL_ACL_N), UL(CTRL_LL_MAX));
	return 1;
}

void bt_hw_stop(void)
{
	struct ctrl_stats s;

	if (!h.on)
		return;
	if (h.timer)
		timer_stop((int)h.timer - 1);
	h.timer = 0;
	h.on = 0;
	ctrl_hw_stop();			/* line 9 masked first: no hook runs after this */
	ctrl_link_halt();
	ctrl_link_set_hooks(0, 0);
	ctrl_adv_reset();
	reports();
	ctrl_get_stats(&s);
	st.irq = s.irq;
	st.irq_max_us = s.irq_max_us;
	release();
	h.adv_on = h.link = h.ltk_wait = 0;
	h.cl_link = 0;
}

uint32_t bt_radio_on(void)
{
	return h.on;
}

void bt_get_stats(struct bt_stats *s)
{
	struct ctrl_stats c;
	uint32_t k;

	if (h.on) {
		ctrl_get_stats(&c);
		st.irq = c.irq;
		st.irq_max_us = c.irq_max_us;
	}
	k = crit_enter();
	if (ring)
		st.ring_used = ring_head - ring_tail;
	*s = st;
	crit_exit(k);
}
#endif
