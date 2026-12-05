/*
 * host_clhci.c: plan 20 M5.2 on the host (README "Classic on our controller
 * (plan 20 M5.2)"): the classic HCI of our own controller (ctrl_hci.c with
 * ctrl_classic.c's link manager and ctrl_crypto.c, as the CTRL=own HOST=1
 * build compiles them) driven by a scripted host that sends HCI as our
 * BTstack does (m5-plan.md 2.1), against the hardware model, the classic
 * master and the LE central of test/host_ctrl.c (included with
 * HOST_CTRL_LIB) on virtual time.
 *
 *   host_clhci          the checks below; exit code 0 if all pass
 *   host_clhci -v       with every log line
 *
 * The host's side is written from the Core spec (Vol 4 Part E: the commands
 * and events, their parameters) and BTstack's order (hci.c: the init, the
 * GAP setup of bt/bt_host.c, the per link steps: Accept Connection Request,
 * Read Remote Supported Features, Read Remote Extended Features page 1,
 * Authentication Requested, Link Key Request Reply, Set Connection
 * Encryption, Read Encryption Key Size), not from the controller's code.
 * The expected crypto values come from ctrl_crypto.c (proven apart against
 * the Core spec sample data, test/host_crypto.c), computed by the master
 * model with its own copy of the key.
 *
 * Checks: the init sequence (every command answered, none unknown; the
 * supported commands bitmap exactly the commands we implement, the
 * features, the buffer sizes); the GAP setup (class of device, name, EIR,
 * page timeout, link policy, scan enable) and the read backs; inquiry scan
 * with the host's EIR in the response; a phone connecting: Connection
 * Request, Accept (a request to become master answered staying slave),
 * Connection Complete after setup complete both ways, LMP_max_slot 5; the
 * master's authentication with the stored key (SRES = E1) and its
 * encryption start (the context key equal to E3 with the ACO and the
 * reduction, written in BBLib2's order, Encryption Change); DH5 data from
 * the master put together by the host, a 600 byte frame from the host in
 * two HCI packets, Number Of Completed Packets per packet; BTstack's own
 * order (remote features at once, page 1, Authentication Requested with our
 * challenge (TID 1), Set Connection Encryption with our mode request, the
 * ACO of our challenge in the key, Read Encryption Key Size); a wrong key
 * both ways (0x05, the link stays when we verify); no key (the bond safety
 * guard: LMP_detach 0x13, never LMP_not_accepted 0x06; with
 * CTRL_KEY_MISSING 1 LMP_not_accepted 0x06 and the link stays;
 * Authentication Complete 0x18 for the host's own challenge; the master's
 * 0x06 passed up); the host's IO Capability Negative Reply 0x06 (0x18 to
 * the phone, as given with CTRL_KEY_MISSING 1: check.sh runs both builds);
 * key sizes 5 (refused 0x20, no encryption, data again), 7 (the reduced key
 * in the context, size 7 read back) and 17 (our 16 proposed); the stop; an
 * LE link at the same time with its events on time and LE advertising
 * running beside the classic link; disconnect both ways and page scan
 * again; Create Connection's page timeout, its cancel and the refusals; the
 * Connection Request rejected and not answered (0x10); the role switch,
 * sniff and hold refused, the phone's IO capability request refused through
 * the host; the handler's limits; the heap used.
 *
 * M5.3, Secure Simple Pairing with P-192 (the master model pairs as a phone
 * does, its values from ctrl_crypto.h's functions): our key pair made at the
 * radio start in the main loop; a new phone pairs as the initiator, our
 * host answers as bt_host.c in pairing mode: IO Capability Response before
 * the Request, our LMP_IO_capability_res with the host's values and the
 * phone's TID, the User Confirmation value equal to the phone's g(), Simple
 * Pairing Complete 0, Link Key Notification equal to the phone's f2 key
 * with type 0x04, the phone's checks of our commitment and DHKey check
 * value, every PDU with the initiator's TID, the mutual authentication
 * under the new key without a Link Key Request, its encryption and data;
 * the pairing finds our key pair made ahead and does one P-192 operation
 * (the DHKey), a new pair once LMP is quiet, nothing from the handler; the
 * next link with the notified key. Our host's Authentication Requested
 * without a key: we pair as the initiator (TID 1), Authentication Complete
 * after the mutual authentication, then the host's encryption. Failures,
 * each with the link kept and no key: the phone's wrong Ea, its public key
 * off the curve (no DHKey, no crash), its user's no, our host's no
 * (LMP_numeric_comparison_failed), outside pairing mode both ways (0x18);
 * as initiator the phone's wrong commitment, its wrong Eb, its key off the
 * curve (0x05, Authentication Complete too); a pairing request on an
 * encrypted link (0x24, nothing to the host); the host silent: 0x22 after
 * 30 s; never 0x06.
 *
 * M5.4, we page and are the master (test/host_ctrl.c's phone as slave, its
 * page scan and its answers written from m5-classic-trace.md 31 to 39, 42
 * and the Core spec): Create Connection as BTstack sends it; the page setup
 * in BBLib2's order (the recorded writes: 0x4F0912 read first, the scan
 * events off, 0x60A0, data slot 3 again, R1, the clock offset, clock entry
 * 0 reset, the page response event, 0x4F0912 = 5), our entry as piconet 0's
 * access code and the phone's at 0x4F12A8, the page command 0x0100 after the
 * first page entry, the train `6013 0003` with no scan entry; the phone's
 * answer: Connection Complete 0, no Connection Request, no Role Change, our
 * FHS as it took it, the master's setup (enables 0x00F6, device state 4,
 * the limit 0x3E80, no piconet clock event), LMP as pager in order with
 * TID 0 and every answer with its request's TID, the ring's 5 link entries
 * of 6, the hardware's polls; BTstack's order: remote features, our
 * challenge (TID 0), our encryption start (mode, key size 16, start; the
 * context receiving with E3's key before the start and transmitting after
 * the phone's LMP_accepted, written 0, key, 0, 0, 1, 3), key size 16; the
 * phone's challenge (TID 1), 900 bytes from the slave in DH5, 600 from the
 * host, its role switch (0x21), sniff, hold and LMP_set_AFH (0x1A) and max slot (accepted)
 * requests; our stop; the phone's own encryption with key sizes 5 (refused
 * 0x20) and 7 (on, the reduced key); the page timeout (0x2000 and 0x0800),
 * Create Connection Cancel during the train and after the answer (0x02, our
 * detach), with the link up and with none (0x0B, 0x02), the phone's host
 * refusing (its reason, our detach); the phone paging us while we page it
 * (ours wins: no page scan in the train), the hardware polling in every
 * link entry; the phone's page first (Connection Complete 0x0B for ours,
 * its link goes on); Secure Simple Pairing as master in both pairing roles
 * (the phone's f2 with us as master, every TID, the mutual authentication,
 * E0 with the new key); LE advertising during the train, an LE link beside
 * the master's link with DH5 data and encryption; supervision as master
 * (0x08 at 0x3E80 counts).
 *
 * M5.4, the role switch (m5-classic-trace.md 43; the phone's side and the
 * hardware's part at the instant in test/host_ctrl.c, L44 to L51): the
 * phone answers our LMP_host_connection_req with LMP_slot_offset and
 * LMP_switch_req (L51): our LMP_accepted (its TID 1), timer 3 for two
 * counts before the instant, the link in every count from five before, the
 * arming as BBLib2's (clock entries 0 and 1, 0x4F0122 bits 2, 8, 9, RX flag
 * B, the command 0xC14B two counts before the instant); its FHS (bit 2), its
 * first POLL (bit 8): Role Change 0 role slave before Connection Complete 0,
 * the slave's setup (enables 0x00F7, device state 5, the ring `6013 4003`,
 * piconet 0 released with 0x6080), the setup finished as slave (our
 * LMP_setup_complete and LMP_max_slot 5 with TID 1, the phone's PDUs TID 0
 * now); BTstack's order as slave (our challenge and mode request TID 1, the
 * phone's key size and start, E0 on with E3's key), the phone's own
 * challenge (TID 0), DH5 from the phone as master, 600 bytes from the host,
 * its request to make us master again refused (0x21). The failures, each
 * with the link going on as master (enables 0x00F6, the master's ring, 0x6080
 * and 0x60A0, no Role Change, data both ways): bit 9 without the FHS, bit 9
 * after the FHS, nothing at all (our deadline, 28 to 40 counts after the
 * instant); a late request with link policy 0 (0x21). With link policy 1:
 * a request with E0 on (0x24), one too close (0x28), one after the setup
 * accepted with host data held through it (Role Change after Connection
 * Complete, LMP_max_slot 5 as slave), the LT_ADDR 2 of the phone's FHS in
 * the ring at once, encryption after the switch.
 */
#define HOST_CTRL_LIB 1
#include "host_ctrl.c"

#include "hci_link.h"

#define CL_HANDLE       0x0002U
#define LE_HANDLE       0x0001U
#define EVN             8192U
#define BASE            "features,featext:1,version,name,hostconn,setup,idle:2"

static const uint8_t addr[6] = { 0x01, 0x23, 0x45, 0x67, 0x89, 0xAB };	/* ours (made up) */
static const uint8_t key_k[16] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
				   0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF };
static const uint8_t key_w[16] = { 0xFF, 0xEE, 0xDD, 0xCC, 0xBB, 0xAA, 0x99, 0x88,
				   0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 0x00 };

/* ---- fakes of the rest of the firmware --------------------------------------------------------- */

static struct heap gheap;
static uint8_t gheap_mem[64 * 1024] __attribute__((aligned(8)));

void *mem_alloc(uint32_t n)
{
	return heap_alloc(&gheap, n);
}

void mem_free(void *p)
{
	heap_free(&gheap, p);
}

void mem_stats(struct heap_stats *s)
{
	heap_get_stats(&gheap, s);
}

uint32_t flash_read(uint32_t a, void *dst, uint32_t len)
{
	uint8_t *d = dst;
	uint32_t i;

	for (i = 0; i < len; i++)
		d[i] = a + i - board_file.off == 0x40U + BOARD_BT_TRIM ? 0x55 : 0;
	return 1;
}

static uint32_t stops;
void bt_stop(const char *why)
{
	(void)why;
	stops++;
}

void bt_hci_poll(void)
{
}

uint32_t rtc_read(struct caltime *t, uint32_t raw[3])
{
	memset(t, 0, sizeof(*t));
	raw[0] = 0x1234;
	raw[1] = 0x5678;
	raw[2] = 0x9ABC;
	return 1;
}

/* the random generator (ctrl_rng.c, plan 20 M8.0; ld --wrap): refused on
 * request */
static int rng_refuse;
uint32_t __real_ctrl_rng_generate(uint8_t *out, uint32_t n, const uint8_t *add, uint32_t add_n);
uint32_t __wrap_ctrl_rng_generate(uint8_t *out, uint32_t n, const uint8_t *add, uint32_t add_n);

uint32_t __wrap_ctrl_rng_generate(uint8_t *out, uint32_t n, const uint8_t *add, uint32_t add_n)
{
	if (rng_refuse)
		return 0;
	return __real_ctrl_rng_generate(out, n, add, add_n);
}

/* ---- the host: what comes up -------------------------------------------------------------------- */

static struct hev {
	uint8_t code;
	uint16_t n;
	uint8_t b[64];
} evs[EVN];
static uint32_t ev_n;

static struct {
	uint8_t ra[2048];
	uint32_t ra_n;
	uint32_t pkts, starts, conts, longest, bad, frames;
	uint8_t last[2048];		/* the last whole L2CAP frame */
	uint32_t last_n;
	uint32_t nocp;			/* Number Of Completed Packets for the classic handle */
	uint32_t le_pkts;
} up;

static void up_acl(const uint8_t *b, uint32_t n)
{
	uint32_t hf = (uint32_t)b[0] | (uint32_t)b[1] << 8, len = (uint32_t)b[2] | (uint32_t)b[3] << 8;

	if ((hf & 0x0FFFU) != CL_HANDLE) {
		up.le_pkts++;
		return;
	}
	up.pkts++;
	if (len + 4U != n) {
		up.bad++;
		return;
	}
	if (len > up.longest)
		up.longest = len;
	if (((hf >> 12) & 3U) == 2U) {
		up.starts++;
		up.ra_n = 0;
	} else if (((hf >> 12) & 3U) == 1U) {
		up.conts++;
		if (!up.ra_n) {
			up.bad++;
			return;
		}
	} else {
		up.bad++;
		return;
	}
	if (up.ra_n + len > sizeof(up.ra)) {
		up.bad++;
		up.ra_n = 0;
		return;
	}
	memcpy(up.ra + up.ra_n, b + 4, len);
	up.ra_n += len;
	if (up.ra_n >= 4 && up.ra_n >= 4U + ((uint32_t)up.ra[0] | (uint32_t)up.ra[1] << 8)) {
		up.frames++;
		memcpy(up.last, up.ra, up.ra_n);
		up.last_n = up.ra_n;
		up.ra_n = 0;
	}
}

static int drain_off;

static void drain(void)
{
	uint8_t b[1024];
	uint32_t t, n;

	while (!drain_off && (n = bt_ring_get(&t, b, sizeof(b))) != 0) {
		if (t == HCI_LINK_UP_ACL) {
			up_acl(b, n);
			continue;
		}
		if (b[0] == 0x13 && n >= 7 && ((uint32_t)b[3] | (uint32_t)b[4] << 8) == CL_HANDLE)
			up.nocp += (uint32_t)b[5] | (uint32_t)b[6] << 8;
		if (ev_n < EVN) {
			evs[ev_n].code = b[0];
			evs[ev_n].n = (uint16_t)n;
			memcpy(evs[ev_n].b, b, n < 64 ? n : 64);
			ev_n++;
		}
	}
}

/* the index of the first event code (Command Complete or Status: of op) from
 * index from, -1 none */
static int ev_find(uint8_t code, uint32_t op, uint32_t from)
{
	uint32_t i, o;

	for (i = from; i < ev_n; i++) {
		if (evs[i].code != code)
			continue;
		o = code == 0x0E ? (uint32_t)evs[i].b[3] | (uint32_t)evs[i].b[4] << 8 :
		    code == 0x0F ? (uint32_t)evs[i].b[4] | (uint32_t)evs[i].b[5] << 8 : 0;
		if (code != 0x0E && code != 0x0F ? 1 : o == op)
			return (int)i;
	}
	return -1;
}

static uint32_t ev_count(uint8_t code, uint32_t from)
{
	uint32_t i, k = 0;

	for (i = from; i < ev_n; i++)
		k += evs[i].code == code;
	return k;
}

static void pump(uint64_t us)
{
	run_for(us);
	drain();
}

/* pump until the event code (of op) comes after from; its index, -1 */
static int until_ev(uint8_t code, uint32_t op, uint32_t from, uint64_t us)
{
	uint64_t end = now_us + us;
	int i;

	for (;;) {
		drain();
		i = ev_find(code, op, from);
		if (i >= 0 || now_us >= end)
			return i;
		run_for(1000);
	}
}

static void hci(uint32_t op, const uint8_t *par, uint32_t n)
{
	uint8_t b[260];

	b[0] = (uint8_t)op;
	b[1] = (uint8_t)(op >> 8);
	b[2] = (uint8_t)n;
	memcpy(b + 3, par, n);
	if (ctrl_hci_cmd(b, 3U + n))
		printf("     | command 0x%04x refused by the transport\n", (unsigned)op);
	drain();
}

/* the status of op's Command Complete (or Status) from index from; -1 none */
static int st_of(uint32_t op, uint32_t from)
{
	int i = ev_find(0x0E, op, from);

	if (i >= 0)
		return evs[i].b[5];
	i = ev_find(0x0F, op, from);
	return i >= 0 ? evs[i].b[2] : -1;
}

/* a command and its status */
static int cmd_st(uint32_t op, const uint8_t *par, uint32_t n)
{
	uint32_t from = ev_n;

	hci(op, par, n);
	return st_of(op, from);
}

static int handle_cmd(uint32_t op, uint32_t handle, int extra)
{
	uint8_t p[3] = { (uint8_t)handle, (uint8_t)(handle >> 8), (uint8_t)extra };

	return cmd_st(op, p, extra >= 0 ? 3U : 2U);
}

static int acl_down(uint32_t pb, const uint8_t *d, uint32_t n)
{
	uint8_t b[400];

	b[0] = (uint8_t)CL_HANDLE;
	b[1] = (uint8_t)(CL_HANDLE >> 8 | pb << 4);
	b[2] = (uint8_t)n;
	b[3] = (uint8_t)(n >> 8);
	memcpy(b + 4, d, n);
	return ctrl_hci_acl(b, 4U + n);
}

/* the master's LMP PDUs from us since index from: opcode op (extended: 127,
 * ext) with parameter byte k equal to v (k < 0: any) */
static uint32_t lmp_seen(uint32_t from, uint32_t op, int k, uint32_t v)
{
	uint32_t i, n = 0;

	for (i = from; i < cp.lmp_n; i++)
		if ((uint32_t)cp.lmp[i].b[0] >> 1 == op && (k < 0 || (k < cp.lmp[i].len && cp.lmp[i].b[k] == v)))
			n++;
	return n;
}

/* our LMP_name_res since index from: offset 0, the length and first fragment
 * of want (the name the host wrote, not the M5.1 test name) */
static int name_res_is(uint32_t from, const char *want)
{
	uint32_t i, n = (uint32_t)strlen(want);

	for (i = from; i < cp.lmp_n; i++)
		if ((uint32_t)cp.lmp[i].b[0] >> 1 == 2 && cp.lmp[i].len >= 17)
			return cp.lmp[i].b[1] == 0 && cp.lmp[i].b[2] == n &&
			       !memcmp(cp.lmp[i].b + 3, want, n < 14U ? n : 14U);
	return 0;
}

/* any LMP_not_accepted or _ext with key missing (0x06) since index from:
 * the bond safety guard says never */
static uint32_t key_missing_sent(uint32_t from)
{
	uint32_t i, n = 0;

	for (i = from; i < cp.lmp_n; i++) {
		if (cp.lmp[i].b[0] >> 1 == 4 && cp.lmp[i].len >= 3 && cp.lmp[i].b[2] == 0x06)
			n++;
		if (cp.lmp[i].b[0] >> 1 == 127 && cp.lmp[i].len >= 5 && cp.lmp[i].b[1] == 2 &&
		    cp.lmp[i].b[4] == 0x06)
			n++;
	}
	return n;
}

/* ---- the steps of a host -------------------------------------------------------------------------- */

static int bt_up(void)
{
	struct bt_init_info r;

	bt_hw_set_addr(addr);
	bt_hw_set_hook(drain);
	return (int)bt_hw_init(&r);
}

/* our BTstack's init and GAP setup (m5-plan.md 2.1, BTstack hci.c, bt_host.c) */
static void host_setup(uint32_t scan, uint32_t *bad, uint32_t *unknown)
{
	static const uint8_t evmask[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F };
	static const uint8_t lemask[8] = { 0x1F, 0, 0, 0, 0, 0, 0, 0 };
	static const uint8_t cod[3] = { 0x14, 0x04, 0x24 };
	uint8_t p[248];
	int s;

#define STEP(op, par, n)                          \
	do {                                      \
		s = cmd_st((op), (par), (n));     \
		*bad += s != 0;                   \
		*unknown += s == 0x01;            \
	} while (0)

	*bad = *unknown = 0;
	STEP(0x0C03, p, 0);			/* Reset */
	STEP(0x1001, p, 0);			/* Read Local Version */
	STEP(0x1002, p, 0);			/* Read Local Supported Commands */
	STEP(0x1009, p, 0);			/* Read BD_ADDR */
	STEP(0x1005, p, 0);			/* Read Buffer Size */
	STEP(0x1003, p, 0);			/* Read Local Supported Features */
	STEP(0x0C01, evmask, 8);		/* Set Event Mask */
	p[0] = 1;
	STEP(0x0C56, p, 1);			/* Write Simple Pairing Mode */
	p[0] = 0;
	STEP(0x0C45, p, 1);			/* Write Inquiry Mode */
	p[0] = 1;
	p[1] = 0;
	STEP(0x0C6D, p, 2);			/* Write LE Host Supported */
	STEP(0x2001, lemask, 8);		/* LE Set Event Mask */
	STEP(0x2002, p, 0);			/* LE Read Buffer Size */
	STEP(0x2003, p, 0);			/* LE Read Local Supported Features */
	STEP(0x0C24, cod, 3);			/* Write Class of Device */
	memset(p, 0, sizeof(p));
	memcpy(p, "TimeBox-Dev-2110", 16);
	STEP(0x0C13, p, 248);			/* Write Local Name */
	memset(p, 0, sizeof(p));
	p[1] = 17;				/* Write EIR: FEC, then the name */
	p[2] = 0x09;
	memcpy(p + 3, "TimeBox-Dev-2110", 16);
	STEP(0x0C52, p, 241);
	p[0] = 0x00;
	p[1] = 0x20;
	STEP(0x0C18, p, 2);			/* Write Page Timeout 0x2000 */
	p[0] = p[1] = 0;
	STEP(0x080F, p, 2);			/* Write Default Link Policy Settings 0 */
	p[0] = (uint8_t)scan;
	STEP(0x0C1A, p, 1);			/* Write Scan Enable */
#undef STEP
}

/* the master pages us with this script; the host gets the Connection
 * Request; accept: role 0 or 1 (Accept), -1 none. Returns the index of the
 * Connection Request, -1 */
static int phone_pages(const char *script, const uint8_t *mkey, int role)
{
	uint32_t from = ev_n;
	uint8_t p[7];
	uint32_t ps = cp.pscmd;
	int i;

	cp_default(script);
	cp.pscmd = ps;			/* the page scan command written before (its air slot) */
	memcpy(cp.target, addr, 6);
	if (mkey) {
		memcpy(cp.key, mkey, 16);
		cp.has_key = 1;
	}
	cp.page_at = now_us + 1000U;
	i = until_ev(0x04, 0, from, 4000000U);
	if (i < 0 || role < 0)
		return i;
	memcpy(p, cp.bd, 6);
	p[6] = (uint8_t)role;
	hci(0x0409, p, 7);
	return i;
}

static int connected(uint32_t from)
{
	int i = until_ev(0x03, 0, from, 3000000U);

	return i >= 0 && evs[i].b[2] == 0;
}

/* the host answers the next Link Key Request (from index from): key or none */
static int key_reply(uint32_t from, const uint8_t *key)
{
	uint8_t p[22];
	int i = until_ev(0x17, 0, from, 3000000U);

	if (i < 0 || memcmp(evs[i].b + 2, cp.bd, 6))
		return 0;
	memcpy(p, cp.bd, 6);
	if (key) {
		memcpy(p + 6, key, 16);
		return cmd_st(0x040B, p, 22) == 0;
	}
	return cmd_st(0x040C, p, 6) == 0;
}

/* M5.3: our host's pairing replies as bt_host.c gives them. In pairing mode
 * (yes 1): IO Capability Request Reply NoInputNoOutput, no OOB data,
 * general bonding without MITM (0x04); outside it (yes 0): the Negative
 * Reply 0x18. The next IO Capability Request from index from; 1 answered */
static int host_io(uint32_t from, int yes)
{
	uint8_t p[9];
	int i = until_ev(0x31, 0, from, 3000000U);

	if (i < 0 || memcmp(evs[i].b + 2, cp.bd, 6))
		return 0;
	memcpy(p, cp.bd, 6);
	if (!yes) {
		p[6] = 0x18;
		return cmd_st(0x0434, p, 7) == 0;
	}
	p[6] = 3;
	p[7] = 0;
	p[8] = 4;
	return cmd_st(0x042B, p, 9) == 0;
}

/* the next User Confirmation Request from index from: its value in *v,
 * answered yes (BTstack's auto accept in pairing mode) or no; 1 answered */
static int host_confirm(uint32_t from, int yes, uint32_t *v)
{
	int i = until_ev(0x33, 0, from, 3000000U);

	if (i < 0 || memcmp(evs[i].b + 2, cp.bd, 6))
		return 0;
	*v = (uint32_t)evs[i].b[8] | (uint32_t)evs[i].b[9] << 8 | (uint32_t)evs[i].b[10] << 16 |
	     (uint32_t)evs[i].b[11] << 24;
	return cmd_st(yes ? 0x042C : 0x042D, cp.bd, 6) == 0;
}

/* the status of the first event code (0x36, 0x06, ...) from index from, -1 none */
static int ev_status(uint8_t code, uint32_t from)
{
	int i = ev_find(code, 0, from);

	return i >= 0 ? evs[i].b[2] : -1;
}

/* the log since the last log_clear: where text first comes after offset
 * at, -1 none; how often it comes between offsets a and b */
static int log_at(const char *text, int at)
{
	const char *p = at >= 0 ? strstr(logbuf + at, text) : 0;

	return p ? (int)(p - logbuf) : -1;
}

static uint32_t log_count(const char *text, int a, int b)
{
	uint32_t k = 0;
	int i = a;

	while ((i = log_at(text, i)) >= 0 && i < b) {
		k++;
		i++;
	}
	return k;
}

static int master_done(void)
{
	return (!cp.script[cp.sp] && !cp.wait && cp.qr == cp.qw && ticks() >= cp.idle_until) || cp.stopped;
}

static void until_master(uint64_t us)
{
	uint64_t end = now_us + us;

	while (now_us < end && !master_done())
		pump(2000);
}

static int cl_gone(uint32_t from, int *reason)
{
	int i = until_ev(0x05, 0, from, 4000000U);

	*reason = i >= 0 ? evs[i].b[5] : -1;
	return i >= 0;
}

/* the classic link down, scanning again */
static int scanning(void)
{
	return ctrl_cl_state() == CTRL_CL_SCAN && (m16(BB_EN_CL) & 0x0080U);
}

/* ---- the checks ------------------------------------------------------------------------------------ */

static void ch_init(void)
{
	/* the Core spec's table (Vol 4 Part E 6.27) for exactly the commands of
	 * ctrl_hci.c, written here apart */
	static const struct { uint8_t octet, bit; } want[] = {
		{ 0, 4 }, { 0, 5 }, { 0, 7 },			/* Create Connection, Disconnect, Cancel */
		{ 1, 0 }, { 1, 1 }, { 1, 2 }, { 1, 3 }, { 1, 7 },	/* Accept, Reject, Link Key Reply,
								 * Negative, Authentication Requested */
		{ 2, 0 }, { 2, 5 }, { 2, 6 },			/* Set Connection Encryption, Read Remote
								 * (Extended) Features */
		{ 5, 4 }, { 5, 6 }, { 5, 7 },			/* Write Default Link Policy, Set Event Mask,
								 * Reset */
		{ 7, 0 }, { 7, 1 }, { 7, 4 }, { 7, 5 }, { 7, 6 }, { 7, 7 },	/* Local Name, Page
								 * Timeout, Scan Enable */
		{ 9, 0 }, { 9, 1 },				/* Class of Device */
		{ 12, 7 },					/* Write Inquiry Mode */
		{ 14, 3 }, { 14, 5 }, { 14, 7 },		/* Local Version, Features, Buffer Size */
		{ 15, 1 },					/* Read BD_ADDR */
		{ 17, 1 }, { 17, 6 },				/* Write EIR, Write Simple Pairing Mode */
		{ 18, 7 }, { 19, 0 }, { 19, 1 },		/* IO Capability Reply, User Confirmation
								 * Reply and Negative */
		{ 20, 3 }, { 20, 4 },				/* IO Capability Negative, Read Encryption
								 * Key Size */
		{ 24, 6 },					/* Write LE Host Support */
		{ 25, 0 }, { 25, 1 }, { 25, 2 }, { 25, 4 }, { 25, 5 }, { 25, 7 },	/* LE (M4.2) */
		{ 26, 0 }, { 26, 1 }, { 27, 6 }, { 27, 7 }, { 28, 1 }, { 28, 2 },
	};
	static const uint8_t feat[8] = { 0x3F, 0, 0, 0, 0x48, 0, 0x1B, 0x80 };
	uint8_t bits[64], name[248];
	uint32_t bad, unknown, i, from;
	int k;
	struct heap_stats h0, h1;

	mem_stats(&h0);
	check(bt_up(), "bt_hw_init: our controller up");
	mem_stats(&h1);
	from = ev_n;
	host_setup(2, &bad, &unknown);
	check(!bad && !unknown, "BTstack's init and GAP setup: every command answered with status 0 (%u bad, "
	      "%u unknown)", bad, unknown);
	k = ev_find(0x0E, 0x1002, from);
	memset(bits, 0, sizeof(bits));
	for (i = 0; i < sizeof(want) / sizeof(want[0]); i++)
		bits[want[i].octet] |= (uint8_t)(1U << want[i].bit);
	check(k >= 0 && evs[k].n == 70 && !memcmp(evs[k].b + 6, bits, 58),
	      "Read Local Supported Commands: exactly our commands (Core spec table), no Write Secure "
	      "Connections Host Support (32.3)");
	k = ev_find(0x0E, 0x1003, from);
	check(k >= 0 && !memcmp(evs[k].b + 6, feat, 8),
	      "Read Local Supported Features 3f 00 00 00 48 00 1b 80: 3 and 5 slot, encryption, slot "
	      "offset, timing accuracy, role switch (M5.4), AFH capable slave (M6.2), LE, EIR, "
	      "simultaneous LE and BR/EDR, SSP, encapsulated PDU, extended features");
	k = ev_find(0x0E, 0x1005, from);
	check(k >= 0 && evs[k].b[6] == (339 & 0xFF) && evs[k].b[7] == 339 >> 8 && evs[k].b[9] == 3 &&
	      evs[k].b[8] == 0 && !evs[k].b[10] && !evs[k].b[11],
	      "Read Buffer Size: classic ACL 339 bytes (a DH5) x 3, no SCO");
	k = ev_find(0x0E, 0x1009, from);
	check(k >= 0 && !memcmp(evs[k].b + 6, addr, 6), "Read BD_ADDR: the address the host set");
	from = ev_n;
	hci(0x0C14, name, 0);
	k = ev_find(0x0E, 0x0C14, from);
	check(k >= 0 && evs[k].n == 254 && !memcmp(evs[k].b + 6, "TimeBox-Dev-2110", 16),
	      "Read Local Name gives the name written (248 bytes)");
	hci(0x0C23, name, 0);
	k = ev_find(0x0E, 0x0C23, from);
	check(k >= 0 && evs[k].b[6] == 0x14 && evs[k].b[7] == 0x04 && evs[k].b[8] == 0x24 &&
	      (m16(EB_COD) | m16(EB_COD + 2U) << 16) == 0x240414U,
	      "class of device 0x240414 read back and in the FHS source 0x4F128C");
	hci(0x0C19, name, 0);
	k = ev_find(0x0E, 0x0C19, from);
	check(k >= 0 && evs[k].b[6] == 2, "Read Scan Enable 2");
	hci(0x0C17, name, 0);
	k = ev_find(0x0E, 0x0C17, from);
	check(k >= 0 && evs[k].b[6] == 0x00 && evs[k].b[7] == 0x20, "Read Page Timeout 0x2000");
	name[0] = 4;
	check(cmd_st(0x0C1A, name, 1) == 0x12 && cmd_st(0x0C45, (const uint8_t *)"\x03", 1) == 0x12 &&
	      cmd_st(0x0C18, (const uint8_t *)"\x00\x00", 2) == 0x12,
	      "invalid values refused with 0x12 (scan enable 4, inquiry mode 3, page timeout 0)");
	check(cmd_st(0x0C7A, name, 1) == 0x01, "Write Secure Connections Host Support: unknown (0x01)");
	printf("NUM heap: %u bytes used before the radio, %u after bt_hw_init (ring, LE queue, classic "
	       "state, the radio block)\n", h0.used, h1.used);
	pump(100000);
	check(scanning(), "page scan on (Write Scan Enable 2): 0x4F0122 bit 7, classic state scanning");
	k = log_at("op=keypair", 0);
	check(k >= 0 && log_at("ok=1 tries=", k) > k && log_at("why=start", k) > k && !mdl.isr_logs,
	      "M5.3: our P-192 key pair made at the radio start, in the main loop (@@OWNCL p192 op=keypair "
	      "us=... why=start)");
}

static void ch_inquiry(void)
{
	static const uint8_t eir[] = { 17, 0x09, 'T', 'i', 'm', 'e', 'B', 'o', 'x', '-', 'D', 'e', 'v', '-', '2',
				       '1', '1', '0' };
	uint8_t p[1] = { 3 };

	cp_default("idle:1");
	memcpy(cp.target, addr, 6);
	cp.inquire = 1;
	cp.inq_next = now_us;
	check(cmd_st(0x0C1A, p, 1) == 0, "Write Scan Enable 3 (inquiry and page scan)");
	pump(4000000);
	check(cp.inq_resp > 0 && !cp.inq_bad && cp.eir_n == sizeof(eir) && !memcmp(cp.eir, eir, sizeof(eir)) &&
	      cp.eir_type == 4 && cp.eir_slot == CTRL_CL_EIR_SLOT,
	      "inquiry: %u responses, the EIR the host wrote (the name, 18 bytes, DH1 from data slot 2)",
	      cp.inq_resp);
	cp.inquire = 0;
	p[0] = 2;
	check(cmd_st(0x0C1A, p, 1) == 0 && scanning() && !(m16(BB_EN_CL) & 0x2000U),
	      "Write Scan Enable 2 again: page scan only");
}

/* the master authenticates with the stored key and encrypts; DH5 data both
 * ways */
static void ch_master_auth(void)
{
	uint8_t d[700];
	uint32_t from, i, l0, rx0;
	int k;

	from = ev_n;
	k = phone_pages(BASE ",auth,encrypt:16,idle:2,acl:900,idle:4,wait:500", key_k, 0);
	check(k >= 0 && !memcmp(evs[k].b + 2, cp.bd, 6) && evs[k].b[8] == 0x0C && evs[k].b[9] == 0x02 &&
	      evs[k].b[10] == 0x5A && evs[k].b[11] == 1,
	      "a phone pages: Connection Request with its address, class of device 0x5A020C, ACL");
	check(connected(from), "Accept Connection Request (role 0: become master) and Connection Complete "
	      "status 0");
	k = ev_find(0x03, 0, from);
	check(k >= 0 && evs[k].b[3] == CL_HANDLE && !evs[k].b[4] && !memcmp(evs[k].b + 5, cp.bd, 6) &&
	      evs[k].b[11] == 1 && !evs[k].b[12] && !ev_count(0x12, from),
	      "Connection Complete: handle 0x0002, the phone, ACL, not encrypted; no Role Change (we stay "
	      "slave)");
	check(lmp_seen(0, 3, 1, 51) == 1 && cp.setup_rx == 1, "LMP_accepted (host connection) and our "
	      "LMP_setup_complete");
	check(name_res_is(0, "TimeBox-Dev-2110"), "LMP_name_res: the name the host wrote (16 bytes), "
	      "not the test name of the build without a host");
	check(key_reply(from, key_k), "the master's LMP_au_rand: Link Key Request with its address, the "
	      "host's reply");
	until_master(4000000);
	check(cp.auth_ok == 1 && !cp.auth_bad, "LMP_sres equal to E1(key, AU_RAND, our BD_ADDR)");
	check(cp.s_max == 5, "LMP_max_slot 5 after the setup: the master may send DH5");
	k = ev_find(0x08, 0, from);
	check(k >= 0 && !evs[k].b[2] && evs[k].b[3] == CL_HANDLE && evs[k].b[5] == 1 && cp.enc_starts == 1 &&
	      cp.ks_used == 16, "the master's encryption (mode 1, key size 16, start): Encryption Change "
	      "status 0, on");
	check(cp.ctx_ok == 1 && !cp.ctx_bad, "the crypto context holds E3(key, EN_RAND, ACO) and control "
	      "0x0003 at our LMP_accepted");
	/* BBLib2's order (m5-classic-trace.md 18): control 0, Kc' by bytes, control, 2, 3 */
	l0 = cp.crlog_n >= 20 ? cp.crlog_n - 20U : 0;
	k = cp.crlog_n >= 20;
	k = k && cp.crlog[l0].a == CP_CTX && cp.crlog[l0].v == 0 && cp.crlog[l0].w == 2;
	for (i = 0; k && i < 16; i++)
		k = cp.crlog[l0 + 1 + i].a == CP_CTX + 4U + i && cp.crlog[l0 + 1 + i].w == 1 &&
		    cp.crlog[l0 + 1 + i].v == cp.kc[i];
	k = k && cp.crlog[l0 + 17].v == 0 && cp.crlog[l0 + 18].v == 2 && cp.crlog[l0 + 19].v == 3;
	check(k, "the context written in BBLib2's order: 0, the key least significant byte first, 0, 2, 3");
	check(handle_cmd(0x1408, CL_HANDLE, -1) == 0 && evs[ev_find(0x0E, 0x1408, from)].b[8] == 16,
	      "Read Encryption Key Size: 16");
	check(cp.multi_tx >= 3 && !cp.too_big && up.frames >= 1 && up.last_n == 904 && up.longest == 339 &&
	      !up.bad, "900 bytes of L2CAP from the master in DH5 packets: HCI packets of up to 339 bytes "
	      "(10, 01, 01) put together by the host");
	for (i = 0; i < 900; i++)
		if (up.last[4 + i] != (uint8_t)(i * 13U + 900U))
			break;
	check(i == 900 && up.last[2] == 0x40, "its bytes as sent (CID 0x0040) %u %02x", i, up.last[2]);
	/* a 600 byte frame from the host in two HCI packets */
	d[0] = 0x54;
	d[1] = 0x02;
	d[2] = 0x41;
	d[3] = 0x00;
	for (i = 4; i < 600; i++)
		d[i] = (uint8_t)(i * 7U);
	rx0 = cp.fr_n;
	k = up.nocp;
	check(!acl_down(2, d, 339) && !acl_down(1, d + 339, 261), "the host sends 600 bytes in two HCI "
	      "packets (339 + 261)");
	pump(800000);
	check(cp.fr_n == rx0 + 1 && cp.fr[rx0].len == 600 && !memcmp(cp.fr[rx0].b, d, 600) && !cp.s_bad,
	      "the master gets the whole frame (DM1 and DH1 pieces)");
	check(up.nocp - (uint32_t)k == 2, "Number Of Completed Packets: one per HCI packet");
	check(!cp.plain_bad && !cp.multi_lost, "data only with the context on; no DH5 lost to the ring");
	until_master(2000000);
	snprintf(cp.script, sizeof(cp.script), "detach:19");
	cp.sp = 0;
	cp.wait = CW_NONE;
	check(cl_gone(from, &k) && k == 0x13, "the master leaves: Disconnection Complete 0x13");
	pump(200000);
	check(scanning(), "page scan again");
}

/* BTstack's order after Connection Complete */
static void ch_host_auth(void)
{
	uint8_t p[4];
	uint32_t from = ev_n, l0;
	int k, reason;

	k = phone_pages(BASE ",wait:4000", key_k, 1);
	check(k >= 0 && connected(from), "connected again (role 1)");
	from = ev_n;
	check(handle_cmd(0x041B, CL_HANDLE, -1) == 0, "Read Remote Supported Features: Command Status 0");
	k = until_ev(0x0B, 0, from, 100000);
	check(k >= 0 && !evs[k].b[2] && evs[k].b[5] == 0x8F && evs[k].b[12] == 0x81,
	      "its Complete at once with the master's features (from its LMP_features_req)");
	l0 = cp.lmp_n;
	check(handle_cmd(0x041C, CL_HANDLE, 1) == 0, "Read Remote Extended Features page 1");
	k = until_ev(0x23, 0, from, 500000);
	check(k >= 0 && !evs[k].b[2] && evs[k].b[5] == 1 && evs[k].b[6] == 1 && evs[k].b[7] == 1 &&
	      lmp_seen(l0, 127, 1, 3) == 1, "its Complete: page 1 of 1, SSP host (our LMP_features_req_ext)");
	l0 = cp.lmp_n;
	check(handle_cmd(0x0411, CL_HANDLE, -1) == 0 && key_reply(from, key_k),
	      "Authentication Requested: Command Status 0, Link Key Request, the host's key");
	k = until_ev(0x06, 0, from, 1000000);
	check(k >= 0 && !evs[k].b[2] && cp.sl_auth == 1, "our LMP_au_rand answered: Authentication Complete 0");
	for (k = (int)l0; k < (int)cp.lmp_n && cp.lmp[k].b[0] >> 1 != 11; k++)
		;
	check(k < (int)cp.lmp_n && (cp.lmp[k].b[0] & 1U), "our LMP_au_rand carries TID 1 (the slave's)");
	l0 = cp.lmp_n;
	check(handle_cmd(0x0413, CL_HANDLE, 1) == 0, "Set Connection Encryption on: Command Status 0");
	k = until_ev(0x08, 0, from, 1000000);
	pump(100000);			/* our LMP_accepted reaches the master */
	check(k >= 0 && !evs[k].b[2] && evs[k].b[5] == 1 && cp.ctx_ok == 1 && !cp.ctx_bad,
	      "our LMP_encryption_mode_req, the master's size and start: Encryption Change 0 on; the key "
	      "from the ACO of our challenge");
	check(lmp_seen(l0, 15, 1, 1) == 1 && (cp.lmp[l0].b[0] & 1U), "the mode request: mode 1, TID 1");
	check(handle_cmd(0x1408, CL_HANDLE, -1) == 0, "Read Encryption Key Size");
	p[0] = (uint8_t)CL_HANDLE;
	p[1] = 0;
	p[2] = 0x13;
	from = ev_n;
	check(cmd_st(0x0406, p, 3) == 0 && cl_gone(from, &reason) && reason == 0x16 &&
	      cp.detach_reason == 0x13, "Disconnect 0x13: LMP_detach 0x13, Disconnection Complete 0x16");
	pump(200000);
	check(scanning(), "page scan again after the link");
}

static void ch_wrong_key(void)
{
	uint32_t from = ev_n;
	int k, reason;

	k = phone_pages(BASE ",auth,wait:2000", key_w, 1);
	check(k >= 0 && connected(from) && key_reply(from, key_k), "a master with another key: connected, "
	      "the host gives its key");
	check(cl_gone(from, &reason) && reason == 0x05 && cp.auth_bad == 1,
	      "its check of our SRES fails: it detaches with 0x05, Disconnection Complete 0x05");
	check(!key_missing_sent(0), "never LMP_not_accepted 0x06");
	pump(200000);
	from = ev_n;
	k = phone_pages(BASE ",wait:3000", key_w, 1);
	check(k >= 0 && connected(from), "connected again");
	check(handle_cmd(0x0411, CL_HANDLE, -1) == 0 && key_reply(from, key_k), "Authentication Requested");
	k = until_ev(0x06, 0, from, 1000000);
	check(k >= 0 && evs[k].b[2] == 0x05, "the master's SRES does not match: Authentication Complete 0x05");
	pump(300000);
	check(ctrl_cl_link_up() && ev_find(0x05, 0, from) < 0, "the link stays (the host decides)");
	check(handle_cmd(0x0413, CL_HANDLE, 1) == 0x0C, "Set Connection Encryption without a good "
	      "authentication: 0x0C");
	until_master(4000000);
	cp.script[cp.sp] = 0;
	snprintf(cp.script, sizeof(cp.script), "detach:19");
	cp.sp = 0;
	check(cl_gone(from, &reason) && reason == 0x13, "the master leaves: Disconnection Complete 0x13");
	pump(200000);
}

static void ch_no_key(void)
{
	uint32_t from = ev_n, l0;
	int k, reason;

	k = phone_pages(BASE ",auth,wait:2000", key_k, 1);
	check(k >= 0 && connected(from) && key_reply(from, 0), "the master challenges, the host has no key "
	      "(negative reply)");
#if CTRL_KEY_MISSING
	pump(1000000);
	check(cp.auth_refused == 1 && cp.auth_reason == 0x06 && key_missing_sent(0) == 1 &&
	      lmp_seen(0, 4, 1, 11) == 1 && lmp_seen(0, 4, 0, 4U << 1) == 1 && ev_find(0x05, 0, from) < 0 &&
	      !cp.detach_rx && ctrl_cl_link_up(),
	      "Core spec Vol 2 Part C 4.2.1.2: LMP_not_accepted (au_rand, 0x06) with the master's TID, "
	      "the link stays");
	snprintf(cp.script, sizeof(cp.script), "detach:19");
	cp.sp = 0;
	cp.wait = CW_NONE;
	check(cl_gone(from, &reason) && reason == 0x13, "the master leaves");
#else
	check(cl_gone(from, &reason) && reason == 0x16 && cp.detach_reason == 0x13 && !key_missing_sent(0),
	      "the bond safety guard: our LMP_detach 0x13 (Disconnection Complete 0x16), never "
	      "LMP_not_accepted 0x06");
#endif
	pump(200000);
	from = ev_n;
	k = phone_pages(BASE ",wait:3000", key_k, 1);
	check(k >= 0 && connected(from), "connected again");
	l0 = cp.lmp_n;
	check(handle_cmd(0x0411, CL_HANDLE, -1) == 0 && key_reply(from, 0), "Authentication Requested, "
	      "the host has no key");
	check(host_io(from, 0), "M5.3: pairing would start (IO Capability Request); the host outside pairing "
	      "mode refuses it (Negative Reply 0x18)");
	k = until_ev(0x06, 0, from, 500000);
	check(k >= 0 && evs[k].b[2] == 0x18 && ev_find(0x36, 0, from) >= 0 &&
	      evs[ev_find(0x36, 0, from)].b[2] == 0x18 && !lmp_seen(l0, 11, -1, 0) && !lmp_seen(l0, 127, 1, 25),
	      "Simple Pairing Complete 0x18 and Authentication Complete 0x18; no LMP_au_rand, no "
	      "LMP_IO_capability_req sent");
	cp.has_key = 0;
	from = ev_n;
	check(handle_cmd(0x0411, CL_HANDLE, -1) == 0 && key_reply(from, key_k), "again with a key, the "
	      "master has none");
	k = until_ev(0x06, 0, from, 1000000);
	check(k >= 0 && evs[k].b[2] == 0x06, "its LMP_not_accepted 0x06 passed up: Authentication Complete "
	      "0x06");
	snprintf(cp.script, sizeof(cp.script), "detach:19");
	cp.sp = 0;
	cp.wait = CW_NONE;
	check(cl_gone(from, &reason), "the master leaves");
	pump(200000);
}

/* the host refuses the phone's pairing with key missing (0x06): the bond
 * safety guard sends 0x18, CTRL_KEY_MISSING 1 the reason as given (Vol 4
 * Part E 7.1.36) */
static void ch_io_key_missing(void)
{
	uint8_t p[7];
	uint32_t from = ev_n, want = CTRL_KEY_MISSING ? 0x06U : 0x18U;
	int k, reason;

	k = phone_pages(BASE ",iocap,wait:2000", key_k, 1);
	check(k >= 0 && connected(from), "connected");
	k = until_ev(0x31, 0, from, 4000000);
	memcpy(p, cp.bd, 6);
	p[6] = 0x06;
	check(k >= 0 && cmd_st(0x0434, p, 7) == 0, "the phone's IO Capability Request: Negative Reply 0x06");
	k = until_ev(0x36, 0, from, 500000);
	until_master(4000000);
	check(k >= 0 && evs[k].b[2] == want && lmp_seen(0, 127, 1, 2) == 1 && lmp_seen(0, 127, 3, 25) == 1 &&
	      key_missing_sent(0) == (want == 0x06U) && !cp.detach_rx,
	      "LMP_not_accepted_ext (IO capability request) and Simple Pairing Complete 0x%02x, the link stays",
	      (unsigned)want);
	snprintf(cp.script, sizeof(cp.script), "detach:19");
	cp.sp = 0;
	cp.wait = CW_NONE;
	check(cl_gone(from, &reason) && reason == 0x13, "the master leaves");
	pump(200000);
}

static void ch_key_sizes(void)
{
	uint32_t from = ev_n, f0 = up.frames;
	int k, reason;

	k = phone_pages(BASE ",auth,encrypt:5,idle:2,acl:100,idle:4,encrypt:7,idle:2,acl:300,idle:6,"
			"stopenc,idle:2,encrypt:17,wait:300", key_k, 1);
	check(k >= 0 && connected(from) && key_reply(from, key_k), "connected, authenticated");
	until_master(8000000);
	check(cp.ks_refused == 1 && cp.ks_reason == 0x20, "key size 5: LMP_not_accepted 0x20 (no encryption)");
	check(up.frames - f0 == 2 && up.last_n == 304 && !up.bad && !cp.plain_bad,
	      "data after the refusal (in clear) and under the key of size 7 (100 and 300 bytes: %u frames, "
	      "last %u, bad %u, plain %u)", up.frames - f0, up.last_n, up.bad, cp.plain_bad);
	check(cp.ks_n == 2 && cp.ks_hist[0] == 7 && cp.ks_hist[1] == 16 && cp.ctx_ok == 3 && !cp.ctx_bad,
	      "key size 7: the context holds E3 reduced to 7 bytes (checked at the start)");
	check(cp.enc_stops == 1, "the stop: control 0x0001 then 0x0000, Encryption Change off");
	check(ev_count(0x08, from) == 3, "Encryption Change for each start and the stop (3)");
	check(cp.ks_prop == 1 && cp.ks_used == 16, "key size 17: our own proposal 16, accepted and used");
	check(handle_cmd(0x1408, CL_HANDLE, -1) == 0 && evs[ev_n - 1].b[8] == 16, "Read Encryption Key "
	      "Size 16");
	snprintf(cp.script, sizeof(cp.script), "detach:19");
	cp.sp = 0;
	cp.wait = CW_NONE;
	check(cl_gone(from, &reason) && reason == 0x13, "the master leaves (0x13)");
	pump(200000);
}

/* LE advertising and an LE link at the same time as the classic link */
static void ch_le_and_classic(void)
{
	static const uint8_t prm[15] = { 0x40, 0x01, 0x40, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7, 0 };
	static const uint8_t adv[32] = { 3, 2, 1, 6 };
	uint8_t one = 1;
	uint32_t from = ev_n, a0, nev0, miss0, i, ok;
	int k, reason;
	struct ctrl_stats s;

	check(cmd_st(0x2006, prm, 15) == 0 && cmd_st(0x2008, adv, 32) == 0 && cmd_st(0x200A, &one, 1) == 0,
	      "LE advertising on (200 ms) beside page scan");
	k = phone_pages(BASE ",auth,encrypt:16,idle:2,acl:900,idle:4,acl:900,idle:4,wait:4000", key_k, 1);
	check(k >= 0 && connected(from) && key_reply(from, key_k), "a classic link while LE advertises");
	ctrl_get_stats(&s);
	a0 = s.events;
	pump(1500000);
	ctrl_get_stats(&s);
	check(s.events - a0 >= 5, "LE advertising goes on with the classic link up (%u events in 1.5 s)",
	      s.events - a0);
	cen_default("idle:4000");
	cen.adv_event = 1;
	k = until_ev(0x3E, 0, from, 3000000);
	check(k >= 0 && evs[k].b[2] == 0x01 && !evs[k].b[3], "an LE central connects: LE Connection Complete");
	nev0 = cen.nev;
	miss0 = cen.missed;
	pump(4000000);
	until_master(4000000);
	check(cen.nev - nev0 > 20 && cen.missed - miss0 <= (cen.nev - nev0) / 20U,
	      "the LE link's events on time beside the classic link (%u events, %u missed)",
	      cen.nev - nev0, cen.missed - miss0);
	ok = up.last_n == 904;
	for (i = 0; ok && i < 900; i++)
		ok = up.last[4 + i] == (uint8_t)(i * 13U + 900U);
	check(ok && cp.ctx_ok >= 1 && !cp.ctx_bad && !cp.plain_bad,
	      "classic data and encryption intact with the LE link (DH5 heard %u, lost to LE entries %u)",
	      cp.multi_tx, cp.multi_lost);
	check(cp.missed_le > 0, "the master's packets met LE entries now and then (%u): LE takes its counts",
	      cp.missed_le);
	snprintf(cp.script, sizeof(cp.script), "detach:19");
	cp.sp = 0;
	cp.wait = CW_NONE;
	check(cl_gone(from, &reason) && reason == 0x13, "the classic link ends, the LE link goes on");
	pump(500000);
	check(ctrl_link_state() == CTRL_LINK_UP, "LE link still up");
	k = handle_cmd(0x0406, LE_HANDLE, 0x13);
	check(k == 0, "Disconnect of the LE link");
	pump(1000000);
}

/* ---- M5.4: we page the phone and are the master ---------------------------------------------- */

static int master_leaves(uint32_t from);

/* the phone (test/host_ctrl.c's cp as slave) page scans and answers our page
 * from ms on (0: never); its script runs once its setup is through */
static void phone_scans(const char *script, const uint8_t *mkey, uint32_t ms)
{
	uint32_t ps = cp.pscmd;

	cp_default(script);
	cp.pscmd = ps;
	memcpy(cp.target, addr, 6);
	if (mkey) {
		memcpy(cp.key, mkey, 16);
		cp.has_key = 1;
	}
	cp.ans_at = ms ? now_us + (uint64_t)ms * 1000U : 0;
}

/* our host's Create Connection as our BTstack sends it (m5-classic-trace.md
 * 32: packet types 0xFE1C, R1, clock offset 0, role switch allowed); the
 * status of its Command Status */
static int create_conn(const uint8_t *bd)
{
	uint8_t p[13] = { 0, 0, 0, 0, 0, 0, 0x1C, 0xFE, 1, 0, 0, 0, 1 };

	memcpy(p, bd, 6);
	return cmd_st(0x0405, p, 13);
}

/* the status of the next Connection Complete from index from, -1 none in us */
static int cc_status(uint32_t from, uint64_t us)
{
	int i = until_ev(0x03, 0, from, us);

	return i >= 0 ? evs[i].b[2] : -1;
}

/* the index of the first of our LMP PDUs (as the phone got them) from index
 * from: opcode op (127: extended, ext), -1 none */
static int lmp_at(uint32_t from, uint32_t op, uint32_t ext)
{
	uint32_t i;

	for (i = from; i < cp.lmp_n; i++)
		if ((uint32_t)cp.lmp[i].b[0] >> 1 == op &&
		    (op != 127 || (cp.lmp[i].len >= 2 && cp.lmp[i].b[1] == ext)))
			return (int)i;
	return -1;
}

/* the master's ring now: in the 40 entries (consecutive counts from the
 * write index on) every 6 in a row hold 5 link entries `6013 0003` and one
 * idle `6011` (m5-classic-trace.md 35, 42) */
static int master_ring(void)
{
	uint32_t w = mem[BB_RING_WR - BB_LO], i, j, link, idle, h0;

	for (i = 0; i + 6U <= CTRL_RING_N; i++) {
		for (link = idle = 0, j = i; j < i + 6U; j++) {
			h0 = m16(RING_LO + 4U * ((w + j) % CTRL_RING_N));
			link += h0 == 0x6013U && m16(RING_LO + 4U * ((w + j) % CTRL_RING_N) + 2U) == CTRL_CL_SLOT;
			idle += h0 == 0x6011U;
		}
		if (link != 5U || idle != 1U)
			return 0;
	}
	return 1;
}

/* the writes of q in this order in the record from index from; the index
 * after the last, 0 when one is missing */
struct wseq {
	uint32_t a, v, m;
};

static uint32_t rec_seq(uint32_t from, const struct wseq *q, uint32_t n)
{
	uint32_t i = from, j;

	for (j = 0; j < n; j++) {
		while (i < rec_n && !(rec[i].rw == 'W' && rec[i].a == q[j].a && (rec[i].v & q[j].m) == q[j].v))
			i++;
		if (i == rec_n)
			return 0;
		i++;
	}
	return i;
}

/* the page, the master's link, LMP as master with its TIDs, authentication and
 * encryption as master both ways, DH5 from the slave, the slave's requests */
static void ch_page(void)
{
	static const struct wseq page[] = {	/* m5-classic-trace.md 34.1 with data slot 3, 42 */
		{ 0x004F0832U, 0, 0xFFFF }, { BB_EN_CL, 0, 0xFFFF }, { BB_CMD, 0x60A0, 0xFFFF },
		{ BB_EN_PICO + 2U, 0, 0xFFFF }, { BB_CMD, 0x7300, 0xFFFF }, { BB_SCANMODE, 0x0004, 0x000C },
		{ BB_PAGE_CLKOFS, 0, 0xFFFF }, { BB_CLK_ENT, 0, 0xFFFF }, { BB_CLK_ENT + 0xEU, 0, 0xFFFF },
		{ BB_CLK_ENT + 2U, 0, 0xFFFF }, { BB_CLK_ENT + 4U, 0x0014, 0xFFFF }, { BB_EN_CL, 0x0040, 0xFFFF },
		{ BB_PAGE_SR, 5, 0x1F },
	};
	static const uint8_t pf[8] = { 0x8F, 0x02, 0x00, 0x18, 0x08, 0x02, 0x19, 0x81 };
	uint8_t e[12], d[600];
	uint32_t from = ev_n, from2, r0, r1, rd, i, l0, n0, nocp0, fr0;
	int k, c39, c37, c3, c51, c49, ok;

	phone_scans("idle:1", key_k, 300);
	recording = 1;
	r0 = rec_n;
	check(create_conn(cp.bd) == 0, "M5.4: Create Connection (0xFE1C, R1, clock offset 0, role switch "
	      "allowed): Command Status 0");
	check(create_conn(cp.bd) == 0x0C, "a second one while we page: 0x0C");
	pump(100000);
	recording = 0;
	r1 = rec_seq(r0, page, sizeof(page) / sizeof(page[0]));
	rd = rec_find(r0, 'R', BB_PAGE_SR);
	check(r1 && rd < rec_find(r0, 'W', 0x004F0832U), "the page setup in BBLib2's order (34.1): 0x4F0912 "
	      "read first, the scans' events off, 0x60A0, data slot 3 again, R1, clock offset 0, clock entry "
	      "0 reset, the page response event, 0x4F0912 = 5");
	t_entry(addr, e);
	ok = mem_eq(EB_SYNC_SLOT, e, 12);
	t_entry(cp.bd, e);
	check(ok && mem_eq(EB_SYNC_PAGED, e, 12), "our sync entry as piconet 0's access code, the phone's at "
	      "0x4F12A8 (the Core spec's sync word of each address)");
	for (l0 = r0; l0 < rec_n && !(rec[l0].rw == 'W' && rec[l0].a == BB_CMD && rec[l0].v == 0x0100U); l0++)
		;
	for (i = r0; i < rec_n && !(rec[i].rw == 'W' && rec[i].a >= RING_LO && rec[i].a < RING_HI &&
				    rec[i].v == 0x6013U); i++)
		;
	check(l0 < rec_n && i < l0 && cp.pg_cmd == 0x0100U, "the page command 0x0100 (piconet 0, LT_ADDR 1) "
	      "after the first page entry `6013` went into the ring");
	check(m16(BB_EN_CL) == 0x0040U && cp.pg_entries > 50 && !cp.pg_scan && !cp.pg_bad,
	      "the page train: %u page entries `6013 0003` back to back, no scan entry (0x4F0122 = 0x0040)",
	      cp.pg_entries);
	k = until_ev(0x03, 0, from, 2000000);
	check(k >= 0 && !evs[k].b[2] && evs[k].b[3] == CL_HANDLE && !memcmp(evs[k].b + 5, cp.bd, 6) &&
	      evs[k].b[11] == 1 && !evs[k].b[12], "the phone answers: Connection Complete status 0, handle "
	      "0x0002, the phone, ACL, not encrypted");
	check(ev_find(0x04, 0, from) < 0 && ev_find(0x12, 0, from) < 0,
	      "no Connection Request (our page), no Role Change (we are master and stay so)");
	check(cp.slave && cp.fhs_ok && cp.fhs_cod == 0x240414U && cp.fhs_sr == 1 && cp.lt == 1 && cp.lp == 0 &&
	      cp.lslot == CTRL_CL_SLOT, "the phone took our FHS (our address, class of device 0x240414, SR 1, "
	      "LT_ADDR 1): piconet 0, data slot 3");
	check(m16(BB_EN_FIRST + 2U * CTRL_CL_SLOT) == 0x00F6U && mem[BB_DEVSTATE - BB_LO] == 4 &&
	      m16(CP_CNT + 2U) == 0x3E80U && m16(BB_CLK_ENT + 4U) == 0x000AU && !(m16(BB_EN_PICO) & 1U) &&
	      !m16(BB_CLK_ENT), "the master's setup (34.4): enables 0x00F6 (bit 0 never), device state 4, "
	      "the no receive limit 0x3E80, clock entry 0 mode 0, +4 0x000A, no piconet clock event");
	pump(50000);			/* our last setup PDUs reach the phone */
	c39 = lmp_at(0, 39, 0);
	c37 = lmp_at(0, 37, 0);
	c3 = lmp_at(0, 127, 3);
	c51 = lmp_at(0, 51, 0);
	c49 = lmp_at(0, 49, 0);
	check(c39 == 0 && c37 > c39 && c3 > c37 && c51 > c3 && c49 > c51,
	      "LMP as pager (33.1): features first, then version, features page 1, the host connection, our "
	      "setup complete");
	check(c49 > 0 && !cp.tid_bad && !(cp.lmp[c39].b[0] & 1U) && !(cp.lmp[c51].b[0] & 1U) &&
	      !(cp.lmp[c49].b[0] & 1U), "every LMP PDU we start with TID 0, every answer with the TID of what "
	      "it answers (%u wrong)", cp.tid_bad);
	check(cp.setup_rx == 1 && cp.s_max == 5, "one LMP_setup_complete of ours; LMP_max_slot 5: the phone "
	      "may send DH5");
	pump(300000);
	check(master_ring(), "the master's ring: `6013 0003` in 5 counts of 6, the sixth idle (35)");
	check(cp.s_polls > 3 && m16(CP_CNT) < 100U, "the hardware polls the slave (%u polls answered with "
	      "NULL), the no receive counter low (%u)", cp.s_polls, m16(CP_CNT));
	/* the host: remote features, authentication, encryption (BTstack's order) */
	from = ev_n;
	check(handle_cmd(0x041B, CL_HANDLE, -1) == 0, "Read Remote Supported Features");
	k = until_ev(0x0B, 0, from, 500000);
	check(k >= 0 && !evs[k].b[2] && !memcmp(evs[k].b + 5, pf, 8), "its Complete event with the phone's "
	      "features from the setup");
	n0 = cp.lmp_n;
	check(handle_cmd(0x0411, CL_HANDLE, -1) == 0 && key_reply(from, key_k), "Authentication Requested: "
	      "Link Key Request, the host's key");
	k = until_ev(0x06, 0, from, 1000000);
	c3 = lmp_at(n0, 11, 0);
	check(k >= 0 && !evs[k].b[2] && cp.sl_auth == 1 && c3 >= 0 && !(cp.lmp[c3].b[0] & 1U),
	      "our LMP_au_rand with TID 0, the phone's SRES = E1(key, AU_RAND, its BD_ADDR): Authentication "
	      "Complete 0");
	n0 = cp.lmp_n;
	check(handle_cmd(0x0413, CL_HANDLE, 1) == 0, "Set Connection Encryption on");
	k = until_ev(0x08, 0, from, 1000000);
	pump(50000);
	check(k >= 0 && !evs[k].b[2] && evs[k].b[5] == 1 && cp.enc && cp.ks_used == 16,
	      "Encryption Change on: our mode request, key size 16, start, all as master");
	check(lmp_at(n0, 15, 0) >= 0 && lmp_at(n0, 16, 0) > lmp_at(n0, 15, 0) &&
	      lmp_at(n0, 17, 0) > lmp_at(n0, 16, 0) && !cp.tid_bad,
	      "LMP_encryption_mode_req, _key_size_req, LMP_start_encryption_req, all TID 0");
	check(cp.ctx_rx_ok == 1 && !cp.ctx_rx_bad && cp.ctx_ok == 1 && !cp.ctx_bad,
	      "the context receives with E3(key, EN_RAND, ACO) before our start goes out, transmits after the "
	      "phone's LMP_accepted (34.6)");
	l0 = cp.crlog_n >= 21 ? cp.crlog_n - 21U : 0;
	ok = cp.crlog_n >= 21 && cp.crlog[l0].v == 0 && cp.crlog[l0].w == 2;
	for (i = 0; ok && i < 16; i++)
		ok = cp.crlog[l0 + 1 + i].a == CP_CTX + 4U + i && cp.crlog[l0 + 1 + i].w == 1 &&
		     cp.crlog[l0 + 1 + i].v == cp.kc[i];
	ok = ok && cp.crlog[l0 + 17].v == 0 && cp.crlog[l0 + 18].v == 0 && cp.crlog[l0 + 19].v == 1 &&
	     cp.crlog[l0 + 20].v == 3;
	check(ok, "the context in the master's order: 0, the key least significant byte first, 0, 0, 1, then 3");
	check(handle_cmd(0x1408, CL_HANDLE, -1) == 0 && evs[ev_find(0x0E, 0x1408, from)].b[8] == 16,
	      "Read Encryption Key Size: 16");
	/* the phone's turn: its challenge, DH5 data, its requests we refuse */
	from = ev_n;
	snprintf(cp.script, sizeof(cp.script), "auth,acl:900,idle:4,switch,sniff,hold,afh,maxslot:5,wait:300");
	cp.sp = 0;
	cp.wait = CW_NONE;
	n0 = cp.lmp_n;
	check(key_reply(from, key_k), "the phone's LMP_au_rand (TID 1): Link Key Request, the host's key");
	until_master(4000000);
	c3 = lmp_at(n0, 12, 0);
	check(cp.auth_ok == 1 && !cp.auth_bad && c3 >= 0 && (cp.lmp[c3].b[0] & 1U),
	      "our SRES right, with the phone's TID 1");
	check(cp.multi_tx >= 3 && !cp.too_big && up.last_n == 904 && up.longest == 339 && !up.bad &&
	      !cp.plain_bad, "900 bytes from the slave in DH5 (%u heard, %u lost): HCI packets of up to 339 "
	      "bytes, put together by the host", cp.multi_tx, cp.multi_lost);
	for (i = 0; i < 900 && up.last[4 + i] == (uint8_t)(i * 13U + 900U); i++)
		;
	check(i == 900, "its bytes as the phone sent them");
	check(lmp_seen(n0, 4, 1, 19) == 1 && lmp_seen(n0, 4, 2, 0x21) == 1,
	      "the phone's LMP_switch_req: 0x21 (role change not allowed)");
	check(lmp_seen(n0, 4, 1, 23) == 1 && lmp_seen(n0, 4, 1, 20) == 1 && lmp_seen(n0, 4, 1, 60) == 1 &&
	      lmp_seen(n0, 4, 2, 0x1A) == 3,
	      "its sniff and hold requests and its LMP_set_AFH (only a master sends it; M6.2): 0x1A");
	check(lmp_seen(n0, 3, 1, 46) == 1, "its LMP_max_slot_req 5: accepted");
	/* data from the host to the slave */
	d[0] = 0x54;
	d[1] = 0x02;
	d[2] = 0x41;
	d[3] = 0x00;
	for (i = 4; i < 600; i++)
		d[i] = (uint8_t)(i * 7U);
	nocp0 = up.nocp;
	fr0 = cp.fr_n;
	check(!acl_down(2, d, 339) && !acl_down(1, d + 339, 261), "the host sends 600 bytes (339 + 261)");
	pump(500000);
	check(cp.fr_n == fr0 + 1 && cp.fr[fr0].len == 600 && !memcmp(cp.fr[fr0].b + 4, d + 4, 596) &&
	      up.nocp == nocp0 + 2, "the phone gets the frame whole in DM1 and DH1 pieces; Number Of Completed "
	      "Packets 2");
	/* the host stops encryption, the phone asks for it with key sizes 5 and 7 */
	from = ev_n;
	check(handle_cmd(0x0413, CL_HANDLE, 0) == 0, "Set Connection Encryption off");
	k = until_ev(0x08, 0, from, 1000000);
	pump(50000);
	check(k >= 0 && !evs[k].b[2] && !evs[k].b[5] && !cp.enc && cp.enc_stops == 1 && cp.ctx_rx_ok == 2 &&
	      cp.ctx_ok == 2 && !m16(CP_CTX), "Encryption Change off: transmit encrypted, receive plain (0x0002, 4.2.5.4) before "
	      "LMP_stop_encryption_req, all off after the phone's LMP_accepted");
	from2 = ev_n;
	snprintf(cp.script, sizeof(cp.script), "encrypt:5,idle:2,encrypt:7,idle:2,acl:300,wait:300");
	cp.sp = 0;
	cp.wait = CW_NONE;
	until_master(4000000);
	k = ev_find(0x08, 0, from2);
	check(cp.ks_prop == 2 && cp.ks_refused == 1 && cp.ks_reason == 0x20 && cp.enc_starts == 2 &&
	      cp.ks_hist[1] == 7 && cp.enc, "the phone's encryption: its key size 5 refused (0x20, no "
	      "encryption), then 7 accepted and E0 on with it");
	check(k >= 0 && !evs[k].b[2] && evs[k].b[5] == 1 && ev_count(0x08, from2) == 1 &&
	      handle_cmd(0x1408, CL_HANDLE, -1) == 0 && evs[ev_find(0x0E, 0x1408, from2)].b[8] == 7 &&
	      cp.ctx_ok == 3 && !cp.ctx_bad, "one Encryption Change, on (the phone started it), Read "
	      "Encryption Key Size 7, the reduced key in the context");
	check(up.last_n == 304 && !cp.plain_bad && !cp.tid_bad, "data under the key of 7; every TID right "
	      "(the phone's procedure: TID 1 throughout)");
	check(!key_missing_sent(0) && ev_find(0x12, 0, 0) < 0, "never 0x06, never a Role Change");
	check(master_leaves(from), "the phone leaves (0x13)");
	pump(200000);
	check(scanning(), "page scan again");
}

/* the page's ends: timeout, cancel (during the train and after the answer),
 * a refused host connection, the phone paging us at the same time */
static void ch_page_end(void)
{
	static const uint8_t pt[2] = { 0x00, 0x08 }, pt0[2] = { 0x00, 0x20 };
	uint8_t a7[7];
	uint32_t from = ev_n, n0;
	uint64_t t0;
	int k, st;

	phone_scans("idle:1", key_k, 0);	/* it never answers */
	t0 = now_us;
	check(create_conn(cp.bd) == 0, "Create Connection to a phone that never answers");
	k = until_ev(0x03, 0, from, 7000000);
	check(k >= 0 && evs[k].b[2] == 0x04 && !memcmp(evs[k].b + 5, cp.bd, 6) && now_us - t0 >= 5120000U &&
	      now_us - t0 < 5200000U, "Connection Complete 0x04 (page timeout) after the page timeout 0x2000 "
	      "(%llu ms)", (unsigned long long)((now_us - t0) / 1000U));
	check(cp.pg_entries > 3500 && !cp.pg_scan, "the train ran the whole time (%u page entries)",
	      cp.pg_entries);
	pump(50000);
	check(scanning(), "page scan back after the train");
	check(cmd_st(0x0C18, pt, 2) == 0, "Write Page Timeout 0x0800 (1.28 s)");
	from = ev_n;
	t0 = now_us;
	k = create_conn(cp.bd);
	st = cc_status(from, 2000000);
	t0 = now_us - t0;
	check(!k && st == 0x04 && t0 >= 1280000U && t0 < 1360000U, "Connection Complete 0x04 after 1.28 s "
	      "(%llu ms)", (unsigned long long)(t0 / 1000U));
	check(cmd_st(0x0C18, pt0, 2) == 0, "Write Page Timeout 0x2000 again");
	/* cancel during the train */
	from = ev_n;
	check(create_conn(cp.bd) == 0, "Create Connection again");
	pump(200000);
	k = (int)ev_n;
	hci(0x0408, cp.bd, 6);
	check(st_of(0x0408, (uint32_t)k) == 0, "Create Connection Cancel during the train: Command Complete 0");
	k = until_ev(0x03, 0, from, 100000);
	check(k >= 0 && evs[k].b[2] == 0x02 && k > ev_find(0x0E, 0x0408, from), "then Connection Complete 0x02");
	pump(50000);
	check(scanning() && cmd_st(0x0408, cp.bd, 6) == 0x02, "page scan back; a Cancel with none pending: 0x02");
	/* cancel after the answer, before Connection Complete (HCI 7.1.7) */
	from = ev_n;
	phone_scans("idle:1", key_k, 50);
	check(create_conn(cp.bd) == 0, "Create Connection, the phone answers");
	for (t0 = now_us; ctrl_cl_state() != CTRL_CL_UP && now_us - t0 < 1000000U;)
		pump(500);
	k = (int)ev_n;
	hci(0x0408, cp.bd, 6);
	st = st_of(0x0408, (uint32_t)k);
	k = until_ev(0x03, 0, from, 100000);
	pump(500000);
	check(st == 0 && k >= 0 && evs[k].b[2] == 0x02 && cp.detach_rx == 1 && ev_find(0x05, 0, from) < 0 &&
	      ev_count(0x03, from) == 1, "Cancel after the phone answered, before Connection Complete: "
	      "Command Complete 0, Connection Complete 0x02, our LMP_detach, nothing more");
	check(scanning(), "page scan back");
	/* the phone's host refuses */
	from = ev_n;
	phone_scans("idle:1", key_k, 50);
	cp.sl_refuse = 0x0F;
	check(create_conn(cp.bd) == 0 && cc_status(from, 2000000) == 0x0F, "the phone's host refuses the "
	      "connection: Connection Complete with its reason 0x0F");
	pump(500000);
	check(cp.detach_rx == 1 && cp.detach_reason == 0x13 && ev_find(0x05, 0, from) < 0 && scanning(),
	      "our LMP_detach 0x13, no Disconnection Complete, page scan back");
	/* the phone pages us while we page it: our train holds the ring (no page
	 * scan, 34.2), so its page is not heard and it answers ours */
	from = ev_n;
	phone_scans("idle:1", key_k, 300);
	cp.page_at = now_us + 50000U;
	cp.m_tpoll = 1;			/* the hardware polls in every link entry this time (M3) */
	check(create_conn(cp.bd) == 0 && cc_status(from, 2000000) == 0, "the phone pages us while we page "
	      "it: our page wins (it page scans too), Connection Complete 0");
	check(cp.slave && ev_find(0x04, 0, from) < 0 && !cp.hit_bad, "we are master; no Connection Request");
	pump(200000);
	check(cp.cnt_max < 10U && !cp.tid_bad && master_ring(), "with the hardware polling in every link "
	      "entry: the no receive counter at most %u, the ring and the TIDs as before", cp.cnt_max);
	check(create_conn(cp.bd) == 0x0B && cmd_st(0x0408, cp.bd, 6) == 0x0B, "Create Connection and Cancel "
	      "with the link up: 0x0B");
	check(master_leaves(from), "the phone leaves");
	pump(200000);
	/* the phone's page came first (we are slave), then our host's page */
	from = ev_n;
	k = phone_pages(BASE ",wait:1000", key_k, -1);
	n0 = ev_n;
	check(k >= 0 && create_conn(cp.bd) == 0 && cc_status(n0, 50000) == 0x0B, "the phone's page came first "
	      "(Connection Request), then our host's Create Connection: Command Status 0, Connection Complete "
	      "0x0B at once (a collision, BTstack ignores it)");
	memcpy(a7, cp.bd, 6);
	a7[6] = 1;
	n0 = ev_n;
	hci(0x0409, a7, 7);
	check(connected(n0) && ctrl_cl_link_up() && !cp.slave, "the phone's link goes on: Accept, Connection "
	      "Complete 0, we are its slave");
	check(master_leaves(from), "the phone leaves");
	pump(200000);
	check(!key_missing_sent(0), "never 0x06");
}

/* Secure Simple Pairing with us as master, both pairing roles */
static void ch_page_pair(void)
{
	uint8_t ours[4] = { 25, 3, 0, 4 }, theirs[4] = { 26, 3, 0, 4 };
	uint32_t from = ev_n, v = 0, i, ok;
	int k, a;

	/* our host pairs (Authentication Requested without a key): we initiate, TID 0 */
	log_clear();
	phone_scans("wait:8000", 0, 100);
	check(create_conn(cp.bd) == 0 && cc_status(from, 2000000) == 0, "M5.4: a new phone answers our page");
	check(handle_cmd(0x0411, CL_HANDLE, -1) == 0 && key_reply(from, 0), "Authentication Requested; Link "
	      "Key Request, no key");
	check(host_io(from, 1), "IO Capability Request: the host's reply");
	pump(50000);
	for (ok = 0, i = 0; i < cp.lmp_n; i++)
		ok |= cp.lmp[i].b[0] == (127 << 1) && cp.lmp[i].len == 5 && !memcmp(cp.lmp[i].b + 1, ours, 4);
	check(ok, "our LMP_IO_capability_req: 3, 0, 0x04 with TID 0 (we are the master and start it)");
	ok = host_confirm(from, 1, &v);
	k = until_ev(0x18, 0, from, 2000000);
	a = until_ev(0x06, 0, from, 2000000);
	pump(100000);
	check(ok && v == cp.value && ev_status(0x36, from) == 0, "User Confirmation %06u equal to the phone's "
	      "g() %06u; Simple Pairing Complete 0", v, cp.value);
	check(k >= 0 && a > k && !evs[a].b[2] && !memcmp(evs[k].b + 8, cp.lk, 16) && evs[k].b[24] == 0x04,
	      "Link Key Notification: the phone's f2(DHKey, N_master, N_slave, btlk, master, slave) with us "
	      "the master, type 0x04; Authentication Complete 0 after the mutual authentication");
	check(cp.sp_ok == 1 && cp.sp_e_ok == 1 && cp.sp_dh_ok && !cp.sp_tid_bad && !cp.tid_bad &&
	      cp.sl_auth == 1 && cp.auth_ok == 1, "the phone took our public key and Ea, every PDU with our TID "
	      "0; our challenge and its challenge back answered under the new key");
	check(handle_cmd(0x0413, CL_HANDLE, 1) == 0 && until_ev(0x08, 0, from, 1000000) >= 0, "Set Connection "
	      "Encryption on");
	pump(100000);
	check(cp.enc && cp.ctx_ok == 1 && !cp.ctx_bad && cp.ctx_rx_ok == 1, "E0 with the new key");
	check(master_leaves(from), "the phone leaves");
	pump(200000);
	/* the phone pairs (it initiates as slave, TID 1); we respond as master */
	from = ev_n;
	phone_scans("pair,idle:2,encrypt:16,idle:2,acl:300,wait:3000", 0, 100);
	check(create_conn(cp.bd) == 0 && cc_status(from, 2000000) == 0, "a new phone answers our page");
	check(host_io(from, 1), "its LMP_IO_capability_req (TID 1): IO Capability Request, the host's reply");
	pump(50000);
	for (ok = 0, i = 0; i < cp.lmp_n; i++)
		ok |= cp.lmp[i].b[0] == (127 << 1 | 1) && cp.lmp[i].len == 5 &&
		      !memcmp(cp.lmp[i].b + 1, theirs, 4);
	check(ok, "our LMP_IO_capability_res: 3, 0, 0x04 with the phone's TID 1");
	ok = host_confirm(from, 1, &v);
	k = until_ev(0x18, 0, from, 2000000);
	until_master(6000000);
	check(ok && v == cp.value && ev_status(0x36, from) == 0 && k >= 0 && !memcmp(evs[k].b + 8, cp.lk, 16) &&
	      evs[k].b[24] == 0x04, "Simple Pairing Complete 0, Link Key Notification: the phone's key with "
	      "us the master, type 0x04");
	check(cp.sp_ok == 1 && cp.sp_cb_ok == 1 && cp.sp_e_ok == 1 && !cp.sp_tid_bad && cp.auth_ok == 1 &&
	      cp.sl_auth == 1, "the phone checked our commitment and Eb; the mutual authentication both ways, "
	      "every pairing PDU with its TID 1");
	check(cp.enc && cp.ctx_ok == 1 && !cp.ctx_bad && up.last_n == 304 && !cp.plain_bad && !cp.tid_bad,
	      "its encryption with the new key (our key size and start as master), data");
	check(!key_missing_sent(0) && !mdl.isr_logs, "never 0x06; nothing from the handler");
	check(master_leaves(from), "the phone leaves");
	pump(200000);
}

/* LE advertising during the page train, an LE link beside the master's link;
 * then supervision of the master's link */
static void ch_page_le(void)
{
	static const uint8_t prm[15] = { 0x40, 0x01, 0x40, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7, 0 };
	static const uint8_t adv[32] = { 3, 2, 1, 6 };
	uint8_t one = 1;
	uint32_t from = ev_n, a0, nev0, miss0, i, ok;
	int k, reason;
	struct ctrl_stats s;

	check(cmd_st(0x2006, prm, 15) == 0 && cmd_st(0x2008, adv, 32) == 0 && cmd_st(0x200A, &one, 1) == 0,
	      "LE advertising on (200 ms)");
	phone_scans("auth,encrypt:16,idle:2,acl:900,idle:4,acl:900,idle:4,wait:4000", key_k, 1500);
	ctrl_get_stats(&s);
	a0 = s.events;
	check(create_conn(cp.bd) == 0, "Create Connection while LE advertises");
	pump(1200000);
	ctrl_get_stats(&s);
	check(s.events - a0 >= 5 && cp.pg_entries > 500, "LE advertising keeps its events during the page train "
	      "(%u in 1.2 s, %u page entries beside them)", s.events - a0, cp.pg_entries);
	check(cc_status(from, 2000000) == 0 && key_reply(from, key_k), "the phone answers; its "
	      "authentication with the stored key");
	cen_default("idle:4000");
	cen.adv_event = 1;
	k = until_ev(0x3E, 0, from, 3000000);
	check(k >= 0 && evs[k].b[2] == 0x01 && !evs[k].b[3], "an LE central connects beside the master's link");
	nev0 = cen.nev;
	miss0 = cen.missed;
	until_master(8000000);
	check(cen.nev - nev0 > 20 && cen.missed - miss0 <= (cen.nev - nev0) / 20U,
	      "the LE link's events on time beside our master's link (%u events, %u missed)",
	      cen.nev - nev0, cen.missed - miss0);
	ok = up.last_n == 904;
	for (i = 0; ok && i < 900; i++)
		ok = up.last[4 + i] == (uint8_t)(i * 13U + 900U);
	check(ok && cp.enc && cp.ctx_ok >= 1 && !cp.ctx_bad && !cp.plain_bad && !cp.multi_cut,
	      "classic DH5 data and encryption intact (DH5 heard %u, sent again %u, cut by an LE entry %u)",
	      cp.multi_tx, cp.multi_lost, cp.multi_cut);
	k = handle_cmd(0x0406, LE_HANDLE, 0x13);
	check(k == 0, "Disconnect of the LE link");
	pump(500000);
	/* supervision as master (33.4): the phone goes silent */
	snprintf(cp.script, sizeof(cp.script), "silence");
	cp.sp = 0;
	cp.wait = CW_NONE;
	from = ev_n;
	log_clear();			/* the link's @@OWNCL down below in an empty log */
	pump(19000000);
	check(cl_gone(from, &reason) && reason == 0x08 && cp.cnt_max >= 0x3E80U, "the phone goes silent: "
	      "Disconnection Complete 0x08 when the no receive counter reaches 0x3E80 (20 s)");
	pump(200000);
	check(scanning(), "page scan again");
	check(atoi(field(last_line("@@OWNCL down "), "guard")) > 0, "M6.4: the master left counts idle before "
	      "LE events (guard=%s)", field(last_line("@@OWNCL down "), "guard"));
}

/* the slave's ring after a switch: every entry `60L3 4003` (kind 3, the
 * LT_ADDR, piconet 1, data slot 3) */
static int slave_ring(uint32_t lt)
{
	uint32_t i;

	for (i = 0; i < CTRL_RING_N; i++)
		if (m16(RING_LO + 4U * i) != (0x6003U | lt << 4) ||
		    m16(RING_LO + 4U * i + 2U) != (CTRL_CL_P << 14 | CTRL_CL_SLOT))
			return 0;
	return 1;
}

/* the index of our LMP PDU op with first parameter ref (as the phone got
 * it) from index from, -1 none */
static int lmp_ref(uint32_t from, uint32_t op, uint32_t ref)
{
	uint32_t i;

	for (i = from; i < cp.lmp_n; i++)
		if ((uint32_t)cp.lmp[i].b[0] >> 1 == op && cp.lmp[i].len >= 2 && cp.lmp[i].b[1] == ref)
			return (int)i;
	return -1;
}

/* the phone's script from now on */
static void phone_script(const char *script)
{
	snprintf(cp.script, sizeof(cp.script), "%s", script);
	cp.sp = 0;
	cp.wait = CW_NONE;
	cp.idle_until = 0;
}

/* the host's 600 bytes to the phone (its frame whole), the phone's 300
 * (put together by the host): 1 both arrived */
static int data_both_ways(void)
{
	uint8_t d[600];
	uint32_t i, fr0 = cp.fr_n, nocp0 = up.nocp;

	d[0] = 0x54;
	d[1] = 0x02;
	d[2] = 0x41;
	d[3] = 0x00;
	for (i = 4; i < 600; i++)
		d[i] = (uint8_t)(i * 5U);
	if (acl_down(2, d, 339) || acl_down(1, d + 339, 261))
		return 0;
	up.last_n = 0;
	phone_script("acl:300,wait:300");
	until_master(3000000);
	pump(300000);
	return cp.fr_n == fr0 + 1 && cp.fr[fr0].len == 600 && !memcmp(cp.fr[fr0].b + 4, d + 4, 596) &&
	       up.nocp == nocp0 + 2 && up.last_n == 304;
}

/* the switch the phone asks for at our host connection request (L51) */
static void ch_switch(void)
{
	static const struct wseq done[] = {	/* after bit 8: the slave's setup, piconet 0 released */
		{ BB_EN_CL, 0, 0xFFFF }, { BB_CLK_ENT + 0x20U + 4U, 0x000A, 0xFFFF },
		{ BB_CLK_ENT + 0x20U, 1, 0xFFFF }, { BB_DEVSTATE, 5, 0xFF },
		{ BB_CLK_ENT + 0x20U + 4U, 0x010A, 0xFFFF }, { BB_EN_FIRST + 2U * CTRL_CL_SLOT, 0x00F7, 0xFFFF },
		{ BB_CMD, 0x6080, 0xFFFF }, { BB_EN_PICO, 0, 0xFFFF },
	};
	static const struct wseq arm[] = {	/* timer 3: 43.4 in BBLib2's order */
		{ BB_RX_FLAGS + 4U * CTRL_CL_SLOT + 2U, 1, 0xFFFF }, { BB_CLK_ENT + 0x20U + 0xEU, 0x09C4, 0xFFFF },
		{ BB_CLK_ENT + 0x20U + 4U, 0x0214, 0xFFFF }, { BB_CLK_ENT + 0x20U, 1, 0xFFFF },
		{ BB_CLK_ENT + 0x20U + 2U, 1, 0xFFFF }, { BB_CLK_ENT + 0x20U + 0x1CU, 1, 0xFFFF },
		{ BB_CLK_ENT, 1, 0xFFFF }, { BB_CLK_ENT + 2U, 1, 0xFFFF }, { BB_CLK_ENT + 0x1CU, 1, 0xFFFF },
		{ BB_EN_CL, 0x0004, 0xFFFF }, { BB_EN_CL, 0x0304, 0xFFFF }, { BB_CMD, 0xC14B, 0xFFFF },
	};
	uint8_t zero = 0;
	uint32_t from = ev_n, r0, n0, i, t3 = 0, t3_at = 0, a, ok;
	int rc, cc, k, k2;

	(void)cmd_st(0x200A, &zero, 1);		/* no LE advertising in these runs */
	phone_scans("idle:1", key_k, 50);
	cp.sw_hc = 1;
	recording = 1;
	r0 = rec_n;
	check(create_conn(cp.bd) == 0, "M5.4 role switch: Create Connection (role switch allowed); the phone "
	      "answers our LMP_host_connection_req with LMP_slot_offset and LMP_switch_req (L51)");
	cc = until_ev(0x03, 0, from, 3000000);
	pump(50000);
	recording = 0;
	rc = ev_find(0x12, 0, from);
	check(rc >= 0 && !evs[rc].b[2] && !memcmp(evs[rc].b + 3, cp.bd, 6) && evs[rc].b[9] == 1,
	      "Role Change: status 0, the phone, new role slave (1)");
	check(cc > rc && !evs[cc].b[2] && ev_count(0x12, from) == 1 && ev_count(0x03, from) == 1,
	      "then Connection Complete 0 (Role Change first: the switch came inside the setup, as BBLib2's "
	      "in the emulator)");
	k = lmp_ref(0, 3, 19);
	check(k >= 0 && (cp.lmp[k].b[0] & 1U) && lmp_ref(0, 4, 19) < 0 && lmp_at(0, 52, 0) < 0,
	      "our LMP_accepted for its LMP_switch_req with its TID 1; no LMP_slot_offset of ours (the slave "
	      "sends it)");
	for (i = r0; i < rec_n; i++) {
		if (rec[i].rw == 'W' && rec[i].a == EB_TIMER3 && rec[i].v) {
			t3 = rec[i].v;
			t3_at = rec[i].tick;
		}
	}
	a = t3_at + t3 / 2U;
	check(t3 && a + 3U >= cp.sw_inst && a + 1U <= cp.sw_inst, "timer 3 (0x4F1302 = %u half counts) runs "
	      "out %d counts before the instant (2: BBLib2's)", t3, (int)(cp.sw_inst - a));
	check(cp.sw_cmd == 0xC14BU && cp.sw_inst - cp.sw_cmd_n >= 1U && cp.sw_inst - cp.sw_cmd_n <= 2U &&
	      !cp.sw_cmd_bad, "the switch command 0xC14B (piconet 0 LT_ADDR 1 to piconet 1 LT_ADDR 1, to slave) "
	      "%u counts before the instant", cp.sw_inst - cp.sw_cmd_n);
	check(rec_seq(r0, arm, sizeof(arm) / sizeof(arm[0])) && !cp.sw_prep_bad, "the arming in 43.4's order: "
	      "RX flag B, clock entry 1 (fine 0x09C4, +4 0x0214, mode 1, flags 1, LT_ADDR 1), clock entry 0 "
	      "(1, 1, 1), 0x4F0122 bit 2 then bits 8, 9, the command; no TX buffer handed over at the instant");
	check(!cp.sw_ring_bad && !cp.sw_entry_bad, "the link's entry in every count from 5 before the instant "
	      "to the end of the switch (BBLib2's timer 5)");
	check(cp.sw_done == 1 && !cp.sw_failed && cp.sw_bit2 == 1 && cp.sw_bit8 == 1 && !cp.sw_bit9 &&
	      !cp.sw_lost && cp.sw_end_n == cp.sw_fhs_n + 1U, "on the air: the phone's FHS (bit 2), its first "
	      "POLL a count later (bit 8)");
	check(rec_seq(r0, done, sizeof(done) / sizeof(done[0])) && !cp.slave && m16(BB_EN_CL) == 0 &&
	      (m16(BB_EN_FIRST + 2U * CTRL_CL_SLOT) | 1U) == 0x00F7U && mem[BB_DEVSTATE - BB_LO] == 5 &&
	      (m16(BB_EN_PICO + 2U) & 1U) && !m16(BB_EN_PICO), "then we are slave of piconet 1: bits 2, 8, 9 "
	      "off, the slave's setup (mode 1, 0x010A, device state 5, enables 0x00F7: bit 0 for the master's "
	      "first packet, its clock event), "
	      "0x6080 for piconet 0 and its clock event off");
	pump(100000);
	check(slave_ring(1) && cp.cnt_max < 0x3E80U, "the ring: `6013 4003` in every count (the slave's)");
	k = lmp_at(0, 49, 0);
	k2 = lmp_at(0, 45, 0);
	check(k >= 0 && (cp.lmp[k].b[0] & 1U) && k2 > k && (cp.lmp[k2].b[0] & 1U) && cp.lmp[k2].b[1] == 5 &&
	      cp.s_max == 5 && cp.setup_rx == 1, "the setup finished as slave: our LMP_setup_complete with "
	      "TID 1, then LMP_max_slot 5 (TID 1)");
	check(!cp.sw_acl_bad && !cp.tid_bad, "no ACL from us during the switch; every TID right while the "
	      "phone was slave");
	/* BTstack's order: remote features, its challenge, its encryption (we are slave now) */
	from = ev_n;
	check(handle_cmd(0x041B, CL_HANDLE, -1) == 0 && until_ev(0x0B, 0, from, 500000) >= 0,
	      "Read Remote Supported Features");
	n0 = cp.lmp_n;
	check(handle_cmd(0x0411, CL_HANDLE, -1) == 0 && key_reply(from, key_k), "Authentication Requested: "
	      "the host's key");
	k = until_ev(0x06, 0, from, 1000000);
	k2 = lmp_at(n0, 11, 0);
	check(k >= 0 && !evs[k].b[2] && cp.sl_auth == 1 && k2 >= 0 && (cp.lmp[k2].b[0] & 1U),
	      "our LMP_au_rand with TID 1 (we are slave), the phone's SRES right: Authentication Complete 0");
	n0 = cp.lmp_n;
	check(handle_cmd(0x0413, CL_HANDLE, 1) == 0, "Set Connection Encryption on");
	k = until_ev(0x08, 0, from, 1000000);
	pump(50000);
	k2 = lmp_at(n0, 15, 0);
	check(k >= 0 && !evs[k].b[2] && evs[k].b[5] == 1 && cp.enc && k2 >= 0 && (cp.lmp[k2].b[0] & 1U) &&
	      cp.ctx_ok >= 1 && !cp.ctx_bad, "our LMP_encryption_mode_req with TID 1, the phone as master runs "
	      "key size and start: E0 on with E3's key (the context as a slave writes it)");
	/* the phone's turn, as master: its challenge (TID 0), DH5, a switch back */
	from = ev_n;
	n0 = cp.lmp_n;
	phone_script("auth:7,acl:900,idle:4,switch,wait:300");
	check(key_reply(from, key_k), "the phone's LMP_au_rand: Link Key Request, the host's key");
	until_master(4000000);
	k = lmp_at(n0, 12, 0);
	check(cp.auth_ok == 1 && k >= 0 && !(cp.lmp[k].b[0] & 1U), "our SRES right, with the phone's TID 0 "
	      "(its transaction as master)");
	ok = up.last_n == 904;
	for (i = 0; ok && i < 900; i++)
		ok = up.last[4 + i] == (uint8_t)(i * 13U + 900U);
	check(ok && cp.multi_tx >= 3 && !cp.plain_bad, "900 bytes from the phone as master in DH5 (%u heard)",
	      cp.multi_tx);
	check(lmp_seen(n0, 4, 1, 19) == 1 && lmp_seen(n0, 4, 2, 0x21) == 1, "its LMP_switch_req to make us "
	      "master again: 0x21");
	check(data_both_ways(), "600 bytes from the host to the phone, 300 from it to the host");
	check(!key_missing_sent(0) && ev_count(0x12, 0) == 1, "never 0x06; one Role Change in all");
	check(master_leaves(from), "the phone leaves (0x13)");
	pump(200000);
	check(scanning(), "page scan again");
}

/* a switch that fails (air: SWA_*): the link goes on as master */
static void sw_fails(int air, const char *what)
{
	static const struct wseq back[] = {	/* bit 9 or our deadline: back to master (43.4, 43.8) */
		{ BB_EN_CL, 0, 0xFFFF }, { BB_CLK_ENT, 0, 0xFFFF }, { BB_CLK_ENT + 2U, 0, 0xFFFF },
		{ BB_CLK_ENT + 0x20U + 2U, 0, 0xFFFF }, { BB_CLK_ENT + 0x20U + 0xEU, 0, 0xFFFF },
		{ BB_RX_FLAGS + 4U * CTRL_CL_SLOT + 2U, 0, 0xFFFF }, { BB_CMD, 0x6080, 0xFFFF },
		{ BB_CLK_ENT + 4U, 0x000A, 0xFFFF }, { BB_CMD, 0x60A0, 0xFFFF }, { BB_EN_PICO + 2U, 0, 0xFFFF },
	};
	uint32_t from = ev_n, r0, i, off = 0, at = 0;

	phone_scans("idle:1", key_k, 50);
	cp.sw_hc = 1;
	cp.sw_air = air;
	recording = 1;
	r0 = rec_n;
	check(create_conn(cp.bd) == 0 && cc_status(from, 3000000) == 0, "%s: Connection Complete 0 after the "
	      "switch failed (the phone accepts the host connection as slave)", what);
	pump(100000);
	recording = 0;
	for (i = r0; i < rec_n; i++)
		if (rec[i].rw == 'W' && rec[i].a == BB_EN_CL && !rec[i].v && rec[i].tick > cp.sw_inst && !off) {
			off = rec[i].tick;
			at = i;
		}
	check(cp.sw_failed == 1 && !cp.sw_done && cp.slave && cp.sw_bit9 == (air != SWA_SILENT) &&
	      cp.sw_bit2 == (air == SWA_NOPOLL) && ev_find(0x12, 0, from) < 0, "%s: the phone stays slave, no "
	      "Role Change", what);
	if (air == SWA_SILENT)
		check(off >= cp.sw_inst + 28U && off <= cp.sw_inst + 40U, "%s: our deadline %u counts after the "
		      "instant (BBLib2 waits for ever)", what, off - cp.sw_inst);
	check(off && rec_seq(at, back, sizeof(back) / sizeof(back[0])) && m16(BB_EN_CL) == 0 &&
	      m16(BB_EN_FIRST + 2U * CTRL_CL_SLOT) == 0x00F6U && !(m16(BB_EN_TIMER) & TIMER3) &&
	      !m16(BB_EN_PICO + 2U) && master_ring(), "%s: the master's link again (clock entry 0 a master's "
	      "entry, entry 1 cleared, RX flag B off, 0x6080, 0x60A0, enables 0x00F6, the ring 5 of 6)", what);
	check(data_both_ways() && !cp.sw_acl_bad && !cp.tid_bad, "%s: data both ways after it, every TID right",
	      what);
}

static void ch_switch_fail(void)
{
	uint32_t from = ev_n, n0;

	sw_fails(SWA_NOFHS, "no FHS");
	check(master_leaves(from), "the phone leaves");
	pump(200000);
	sw_fails(SWA_NOPOLL, "the FHS, no POLL");
	check(master_leaves(from), "the phone leaves");
	pump(200000);
	sw_fails(SWA_SILENT, "nothing at all");
	/* a late request with BTstack's link policy 0 */
	n0 = cp.lmp_n;
	cp.sw_st = SWM_NONE;
	phone_script("swreq,wait:200");
	until_master(2000000);
	check(cp.sw_refused == 1 && cp.sw_reason == 0x21 && lmp_ref(n0, 4, 19) >= 0 && cp.slave,
	      "after the setup with link policy 0: its LMP_switch_req refused with 0x21");
	check(master_leaves(from), "the phone leaves");
	pump(200000);
	check(scanning() && !key_missing_sent(0), "page scan again; never 0x06");
}

/* with link policy 1: requests after the setup */
static void ch_switch_policy(void)
{
	static const uint8_t pol1[2] = { 1, 0 }, pol0[2] = { 0, 0 };
	uint8_t d[600];
	uint32_t from = ev_n, n0, n1, i, fr0, cc, rc;
	int k;

	check(cmd_st(0x080F, pol1, 2) == 0, "Write Default Link Policy Settings 0x0001 (role switch)");
	phone_scans("idle:1", key_k, 50);
	cp.sw_lt = 2;
	check(create_conn(cp.bd) == 0 && cc_status(from, 3000000) == 0 && cp.slave, "Create Connection: "
	      "Connection Complete 0, we are master (the phone asks nothing in the setup)");
	check(handle_cmd(0x0411, CL_HANDLE, -1) == 0 && key_reply(from, key_k) &&
	      until_ev(0x06, 0, from, 1000000) >= 0 && handle_cmd(0x0413, CL_HANDLE, 1) == 0 &&
	      until_ev(0x08, 0, from, 1000000) >= 0, "the host's authentication and encryption as master");
	pump(50000);
	n0 = cp.lmp_n;
	cp.sw_st = SWM_NONE;
	phone_script("swreq,wait:200");
	until_master(2000000);
	check(cp.enc && cp.sw_refused == 1 && cp.sw_reason == 0x24 && cp.slave, "its LMP_switch_req with E0 on: "
	      "0x24 (no switch while encrypted: the Core spec, no encryption pause offered)");
	from = ev_n;
	check(handle_cmd(0x0413, CL_HANDLE, 0) == 0 && until_ev(0x08, 0, from, 1000000) >= 0 && !cp.enc,
	      "Set Connection Encryption off");
	pump(50000);
	cp.sw_st = SWM_NONE;
	phone_script("swreq:1,wait:200");
	until_master(2000000);
	check(cp.sw_refused == 2 && cp.sw_reason == 0x28 && cp.slave, "one with its instant too close: 0x28");
	/* accepted: the host's data waits through the switch */
	from = ev_n;
	n0 = cp.lmp_n;
	cp.sw_st = SWM_NONE;
	phone_script("swreq,wait:300");
	pump(1000);
	d[0] = 0x54;
	d[1] = 0x02;
	d[2] = 0x41;
	d[3] = 0x00;
	for (i = 4; i < 600; i++)
		d[i] = (uint8_t)(i * 3U);
	fr0 = cp.fr_n;
	check(!acl_down(2, d, 339) && !acl_down(1, d + 339, 261), "the host sends 600 bytes as the phone asks");
	for (i = 0; i < 400 && cp.sw_st != SWM_AGREED; i++)
		pump(500);
	cp.sw_deaf = 1;			/* what we hand over now stays there to the arming */
	n1 = cp.lmp_n;
	check(cp.sw_st == SWM_AGREED && handle_cmd(0x041C, CL_HANDLE, 1) == 0, "our LMP_accepted in; the host "
	      "asks for the extended features (page 1) while the phone hears nothing from us");
	until_master(3000000);
	pump(200000);
	k = lmp_at(n1, 127, 3);
	check(cp.sw_done == 1 && !cp.sw_prep_bad && ev_find(0x23, 0, from) >= 0 &&
	      !evs[ev_find(0x23, 0, from)].b[2] && k >= 0 && cp.lmp[k].n > cp.sw_end_n && (cp.lmp[k].b[0] & 1U),
	      "what was handed over was taken back at the arming (none handed over at the instant) and goes "
	      "out after the switch, as slave: LMP_features_req_ext with TID 1, Read Remote Extended Features "
	      "Complete 0");
	rc = (uint32_t)ev_find(0x12, 0, from);
	check(cp.sw_done == 1 && !cp.slave && (int)rc >= 0 && !evs[rc].b[2] && evs[rc].b[9] == 1,
	      "after the setup with link policy 1: switched (bit 8), Role Change 0 role slave");
	k = lmp_ref(n0, 3, 19);
	cc = (uint32_t)lmp_at(n0, 45, 0);
	check(k >= 0 && (int)cc > k && (cp.lmp[cc].b[0] & 1U) && cp.lmp[cc].b[1] == 5, "LMP_max_slot 5 again "
	      "after the switch, TID 1 (as the new slave, as BBLib2)");
	check(!cp.sw_acl_bad && cp.fr_n == fr0 + 1 && !memcmp(cp.fr[fr0].b + 4, d + 4, 596), "no host data "
	      "during the switch; the frame whole after it");
	check(cp.lt == 2 && slave_ring(2), "the LT_ADDR 2 of the phone's FHS (clock entry 1 + 0x1C) in the "
	      "ring at once: `6023 4003`");
	from = ev_n;
	n0 = cp.lmp_n;
	check(handle_cmd(0x0413, CL_HANDLE, 1) == 0 && until_ev(0x08, 0, from, 1000000) >= 0, "encryption "
	      "after the switch");
	pump(50000);
	k = lmp_at(n0, 15, 0);
	check(cp.enc && k >= 0 && (cp.lmp[k].b[0] & 1U) && !cp.ctx_bad && !cp.plain_bad,
	      "our mode request TID 1, the phone's start as master: E0 on");
	check(data_both_ways(), "data both ways, encrypted");
	check(master_leaves(from), "the phone leaves");
	pump(200000);
	check(cmd_st(0x080F, pol0, 2) == 0 && scanning(), "link policy 0 again; page scan");
}

static void ch_refusals(void)
{
	uint8_t p[9] = { 0 };
	uint32_t from = ev_n;
	int k, reason;

	/* rejected */
	k = phone_pages("features,hostconn,detach:19", key_k, -1);
	memcpy(p, cp.bd, 6);
	p[6] = 0x0D;
	check(k >= 0 && cmd_st(0x040A, p, 7) == 0, "Reject Connection Request 0x0D: Command Status 0");
	k = until_ev(0x03, 0, from, 500000);
	until_master(3000000);
	check(k >= 0 && evs[k].b[2] == 0x0D && lmp_seen(0, 4, 2, 0x0D) == 1 && cp.detach_rx == 0,
	      "LMP_not_accepted (host connection) 0x0D, Connection Complete 0x0D, the master detaches");
	pump(500000);
	check(ev_find(0x05, 0, from) < 0 && scanning(), "no Disconnection Complete; page scan again");
	/* not answered */
	from = ev_n;
	k = phone_pages("features,hostconn,wait:6000,detach:19", key_k, -1);
	k = until_ev(0x03, 0, from, 7000000);
	pump(100000);
	check(k >= 0 && evs[k].b[2] == 0x10 && lmp_seen(0, 4, 2, 0x10) == 1,
	      "no answer from the host: refused after 5 s (Connection Accept Timeout 0x10)");
	until_master(8000000);
	pump(500000);
	/* the phone's requests we refuse */
	from = ev_n;
	k = phone_pages(BASE ",switch,sniff,hold,maxslot:5,iocap,wait:2000", key_k, 1);
	check(k >= 0 && connected(from), "connected");
	k = until_ev(0x31, 0, from, 4000000);
	check(k >= 0 && ev_find(0x32, 0, from) >= 0 && evs[ev_find(0x32, 0, from)].b[8] == 1,
	      "the phone's LMP_IO_capability_req: IO Capability Response (its capabilities) and Request");
	memcpy(p, cp.bd, 6);
	p[6] = 0x18;
	check(cmd_st(0x0434, p, 7) == 0, "IO Capability Request Negative Reply 0x18");
	k = until_ev(0x36, 0, from, 500000);
	check(k >= 0 && evs[k].b[2] == 0x18, "Simple Pairing Complete 0x18");
	until_master(4000000);
	check(lmp_seen(0, 4, 2, 0x21) == 1, "LMP_switch_req refused: 0x21 (role change not allowed)");
	check(lmp_seen(0, 4, 1, 23) == 1 && lmp_seen(0, 4, 1, 20) == 1,
	      "sniff and hold refused (0x1A)");
	check(lmp_seen(0, 3, 1, 46) == 1, "LMP_max_slot_req 5 accepted");
	check(lmp_seen(0, 127, 2, 127) >= 1, "LMP_not_accepted_ext for the IO capability request");
	check(cmd_st(0x042C, p, 6) == 0x0C && cmd_st(0x042B, p, 9) == 0x0C,
	      "User Confirmation Reply and IO Capability Reply with nothing asked: 0x0C");
	check(!key_missing_sent(0), "never 0x06 to a phone in the whole run");
	snprintf(cp.script, sizeof(cp.script), "detach:19");
	cp.sp = 0;
	cp.wait = CW_NONE;
	check(cl_gone(from, &reason) && reason == 0x13, "the master leaves");
	pump(200000);
}

/* the HCI ring full: the baseband holds the packet (not acknowledged) and
 * nothing is lost; then supervision ends a silent master's link (0x08) */
static void ch_flow_sup(void)
{
	uint32_t from = ev_n, f0, i, ok;
	int k, reason;
	struct bt_stats b0, b1;

	k = phone_pages(BASE ",auth,encrypt:16,idle:2,acl:1500,acl:1500,acl:1500,acl:1500,acl:1500,"
			"wait:4000", key_k, 1);
	check(k >= 0 && connected(from) && key_reply(from, key_k), "connected, authenticated");
	bt_get_stats(&b0);
	f0 = up.frames;
	drain_off = 1;			/* the host reads nothing for a while */
	pump(1500000);
	drain_off = 0;
	pump(3000000);
	bt_get_stats(&b1);
	ok = up.frames - f0 == 5 && up.last_n == 1504;
	for (i = 0; ok && i < 1500; i++)
		ok = up.last[4 + i] == (uint8_t)(i * 13U + 1500U);
	check(b1.ring_drops == b0.ring_drops && ok && !up.bad && cp.nak > 0,
	      "7.5 KB from the master with the HCI ring full for 1.5 s: held at the baseband (%u NAKed), "
	      "nothing dropped, all 5 frames whole after the ring drained", cp.nak);
	until_master(3000000);
	snprintf(cp.script, sizeof(cp.script), "supto:800,idle:2,silence");
	cp.sp = 0;
	cp.wait = CW_NONE;
	check(cl_gone(from, &reason) && reason == 0x08, "the master's LMP_supervision_timeout 800 slots, then "
	      "silence: Disconnection Complete 0x08");
	pump(300000);
	check(scanning(), "page scan again");
}

/* ---- M5.3: Secure Simple Pairing ------------------------------------------------------------------- */

/* the master leaves now (LMP_detach 0x13); 1 Disconnection Complete 0x13 came */
static int master_leaves(uint32_t from)
{
	int reason;

	snprintf(cp.script, sizeof(cp.script), "detach:19");
	cp.sp = 0;
	cp.wait = CW_NONE;
	cp.idle_until = 0;
	return cl_gone(from, &reason) && reason == 0x13;
}

/* a new phone (no key) pairs as the initiator, Just Works on our side,
 * then encrypts; the key it gets works on the next link */
static void ch_pair_responder(void)
{
	uint8_t lk[16], ours[4] = { 26, 3, 0, 4 };
	uint32_t from = ev_n, v = 0, i, ok;
	int k, s0, e0, kp;

	log_clear();
	k = phone_pages(BASE ",pair,idle:2,encrypt:16,idle:2,acl:300,idle:4,wait:3000", 0, 1);
	check(k >= 0 && connected(from), "M5.3: a new phone (no key) connects");
	check(host_io(from, 1), "its LMP_IO_capability_req (TID 0): IO Capability Request, the host's reply "
	      "(NoInputNoOutput, no OOB, 0x04)");
	k = ev_find(0x32, 0, from);
	check(k >= 0 && k < ev_find(0x31, 0, from) && !memcmp(evs[k].b + 2, cp.bd, 6) && evs[k].b[8] == 1 &&
	      !evs[k].b[9] && evs[k].b[10] == 5, "IO Capability Response first: the phone's DisplayYesNo, "
	      "no OOB, MITM general bonding (0x05)");
	ok = host_confirm(from, 1, &v);
	k = until_ev(0x36, 0, from, 2000000);
	check(k >= 0 && !evs[k].b[2] && !memcmp(evs[k].b + 3, cp.bd, 6), "Simple Pairing Complete 0");
	pump(100000);			/* our last PDUs reach the phone */
	check(ok && v == cp.value, "User Confirmation Request: %06u, equal to the phone's g(PKax, PKbx, Na, "
	      "Nb) mod 10^6 (%06u); the host accepted", v, cp.value);
	for (ok = 0, i = 0; i < cp.lmp_n; i++)
		ok |= cp.lmp[i].b[0] == (127 << 1) && cp.lmp[i].len == 5 && !memcmp(cp.lmp[i].b + 1, ours, 4);
	check(ok, "our LMP_IO_capability_res: the host's 3, 0, 0x04, the phone's TID 0");
	k = until_ev(0x18, 0, from, 1000000);
	check(k >= 0 && !memcmp(evs[k].b + 2, cp.bd, 6) && !memcmp(evs[k].b + 8, cp.lk, 16) &&
	      evs[k].b[24] == 0x04, "Link Key Notification: f2(DHKey, Na, Nb, btlk, phone, us) as the phone "
	      "has it, type 0x04 (unauthenticated P-192)");
	check(cp.sp_ok == 1 && cp.sp_cb_ok == 1 && cp.sp_e_ok == 1 && cp.sp_dh_ok && !cp.sp_hdr_bad,
	      "the phone checked our public key (on the curve), our commitment Cb = f1(PKbx, PKax, Nb, 0) "
	      "against our nonce, our Eb = f3(...): all right");
	check(!cp.sp_tid_bad, "every PDU of ours in the pairing carries the phone's TID 0");
	until_master(8000000);
	check(cp.auth_ok == 1 && !cp.auth_bad && cp.sl_auth == 1, "the mutual authentication: our SRES to "
	      "the phone's challenge right under the new key, our challenge back answered");
	check(ev_find(0x17, 0, from) < 0 && ev_find(0x06, 0, from) < 0,
	      "no Link Key Request (the new key answers at once), no Authentication Complete (the host did "
	      "not ask)");
	k = ev_find(0x08, 0, from);
	check(k >= 0 && !evs[k].b[2] && evs[k].b[5] == 1 && cp.ctx_ok >= 1 && !cp.ctx_bad && cp.enc,
	      "the phone's encryption: E3 with the new key in the context, Encryption Change on");
	check(up.last_n == 304 && !up.bad && !cp.plain_bad, "data under the new key (300 bytes)");
	s0 = log_at("start role=responder tid=0 key=ready", 0);
	e0 = s0 >= 0 ? log_at("end status=00", s0) : -1;
	check(s0 >= 0 && e0 > s0, "the pairing found our key pair made ahead (key=ready)");
	check(e0 > s0 && log_count("op=dhkey", s0, e0) == 1 && !log_count("op=keypair", s0, e0) &&
	      log_count("op=dhkey us=", s0, e0) == 1, "in the pairing one P-192 operation only: the DHKey "
	      "(timed: @@OWNCL p192 op=dhkey us=...), no key pair");
	kp = log_at("op=keypair", e0 > 0 ? e0 : 0);
	check(kp > e0 && log_at("why=next", kp) > kp, "a new key pair after the pairing, once LMP was quiet "
	      "(why=next)");
	check(!mdl.isr_logs, "the P-192 work and every report from the main loop, none from the handler");
	check(!key_missing_sent(0), "never 0x06");
	memcpy(lk, cp.lk, 16);
	check(master_leaves(from), "the phone leaves");
	pump(200000);
	/* the next link: the phone and BTstack hold the key */
	from = ev_n;
	k = phone_pages(BASE ",auth,encrypt:16,idle:2,wait:1000", lk, 1);
	check(k >= 0 && connected(from) && key_reply(from, lk), "the phone again: Link Key Request, the host "
	      "gives the notified key");
	until_master(4000000);
	check(cp.auth_ok == 1 && !cp.auth_bad && cp.enc && cp.ctx_ok && !cp.ctx_bad,
	      "its challenge answered right with the stored key, encryption on");
	check(master_leaves(from), "the phone leaves");
	pump(200000);
}

/* our host asks for authentication without a key (BTstack's order for a
 * new phone): we pair as the initiator */
static void ch_pair_initiator(void)
{
	uint8_t ours[5] = { 25, 3, 0, 4 };
	uint32_t from = ev_n, v = 0, i, ok;
	int k, a;

	log_clear();
	k = phone_pages(BASE ",wait:8000", 0, 1);
	check(k >= 0 && connected(from), "a new phone connects (it has no key and leaves the security to us)");
	check(handle_cmd(0x041C, CL_HANDLE, 1) == 0 && until_ev(0x23, 0, from, 500000) >= 0,
	      "Read Remote Extended Features page 1: the phone's SSP host bit");
	check(handle_cmd(0x0411, CL_HANDLE, -1) == 0 && key_reply(from, 0), "Authentication Requested; Link "
	      "Key Request, no key (negative reply)");
	check(host_io(from, 1), "IO Capability Request: the host's reply");
	k = until_ev(0x32, 0, from, 500000);
	check(k >= 0 && evs[k].b[8] == 1 && evs[k].b[10] == 5, "IO Capability Response: the phone's (1, 0, 5)");
	for (ok = 0, i = 0; i < cp.lmp_n; i++)
		ok |= cp.lmp[i].b[0] == (127 << 1 | 1) && cp.lmp[i].len == 5 && !memcmp(cp.lmp[i].b + 1, ours, 4);
	check(ok, "our LMP_IO_capability_req: 3, 0, 0x04 with TID 1 (we are the slave and start it)");
	ok = host_confirm(from, 1, &v);
	k = until_ev(0x36, 0, from, 2000000);
	check(k >= 0 && !evs[k].b[2], "Simple Pairing Complete 0 (the phone's commitment checked by us)");
	k = until_ev(0x18, 0, from, 1000000);
	a = until_ev(0x06, 0, from, 2000000);
	check(a > k && k >= 0 && !evs[a].b[2], "Link Key Notification, then Authentication Complete 0 after "
	      "the mutual authentication");
	pump(100000);			/* our last PDUs reach the phone */
	check(ok && v == cp.value, "User Confirmation Request %06u equal to the phone's g() %06u; accepted", v,
	      cp.value);
	check(k >= 0 && !memcmp(evs[k].b + 8, cp.lk, 16) && evs[k].b[24] == 0x04,
	      "Link Key Notification: the phone's f2 key, type 0x04");
	check(cp.sp_ok == 1 && cp.sp_e_ok == 1 && cp.sp_dh_ok && !cp.sp_tid_bad && !cp.sp_hdr_bad,
	      "the phone took our public key, our Ea = f3(...) right; every PDU with our TID 1");
	check(cp.sl_auth == 1 && cp.auth_ok == 1 && !cp.auth_bad, "our challenge under the new key answered, "
	      "the phone's challenge back answered right by us");
	check(ev_count(0x17, from) == 1, "one Link Key Request only (the one before the pairing)");
	check(handle_cmd(0x0413, CL_HANDLE, 1) == 0, "Set Connection Encryption on");
	k = until_ev(0x08, 0, from, 1000000);
	pump(100000);
	check(k >= 0 && !evs[k].b[2] && evs[k].b[5] == 1 && cp.ctx_ok == 1 && !cp.ctx_bad,
	      "Encryption Change on: E3 under the new key with the ACO of the last authentication");
	check(!mdl.isr_logs && !key_missing_sent(0), "nothing from the handler, never 0x06");
	check(master_leaves(from), "the phone leaves");
	pump(200000);
}

/* one pairing on a new link that is to fail: init 1 our host starts it
 * (Authentication Requested without a key), 0 the phone (script item
 * pair); the phone's fault; the host's IO reply and confirmation (yes or
 * no); *sp the Simple Pairing Complete status, *au the Authentication
 * Complete status (-1 none). The link stays (Core spec Vol 2 Part C
 * 4.2.7.4.1): the function checks it and lets the phone leave */
static void pair_try(const char *what, int init, int fault, int io_yes, int conf_yes, int *sp, int *au)
{
	uint32_t from = ev_n, v;
	int k;

	k = phone_pages(init ? BASE ",wait:8000" : BASE ",pair,wait:8000", 0, 1);
	cp.sp_fault = fault;
	if (k < 0 || !connected(from)) {
		*sp = *au = -2;
		check(0, "%s: connected", what);
		return;
	}
	if (init) {
		(void)handle_cmd(0x041C, CL_HANDLE, 1);
		(void)until_ev(0x23, 0, from, 500000);
		(void)handle_cmd(0x0411, CL_HANDLE, -1);
		(void)key_reply(from, 0);
	}
	if (host_io(from, io_yes) && io_yes)
		(void)host_confirm(from, conf_yes, &v);
	pump(1500000);
	*sp = ev_status(0x36, from);
	*au = ev_status(0x06, from);
	check(ctrl_cl_link_up() && ev_find(0x05, 0, from) < 0 && ev_find(0x18, 0, from) < 0,
	      "%s: no Link Key Notification, the link stays", what);
	check(master_leaves(from), "%s: then the phone leaves", what);
	pump(200000);
}

static void ch_pair_fail(void)
{
	uint32_t from, l0;
	int sp, au, k;

	log_clear();
	l0 = cp.lmp_n;
	pair_try("the phone's Ea wrong", 0, SPX_CHECK, 1, 1, &sp, &au);
	check(sp == 0x05 && au < 0 && cp.sp_fail == 1 && cp.sp_reason == 0x05,
	      "the phone's DHKey check wrong: our LMP_not_accepted 0x05, Simple Pairing Complete 0x05");
	pair_try("the phone's public key off the curve", 0, SPX_PUBKEY, 1, 1, &sp, &au);
	check(sp == 0x05 && cp.sp_reason == 0x05 && log_count("op=dhkey", 0, (int)log_n) == 2 &&
	      log_count("ok=0\n", 0, (int)log_n) == 1, "the phone's public key off the curve: no DHKey "
	      "(op=dhkey ok=0, no crash), its Ea refused 0x05, Simple Pairing Complete 0x05");
	pair_try("the phone's user says no", 0, SPX_USER, 1, 1, &sp, &au);
	check(sp == 0x05, "the phone's LMP_numeric_comparison_failed: Simple Pairing Complete 0x05");
	pair_try("our host says no", 0, SPX_NONE, 1, 0, &sp, &au);
	check(sp == 0x05 && cp.sp_peer_failed == 27, "our host's User Confirmation Negative Reply: "
	      "LMP_numeric_comparison_failed to the phone, Simple Pairing Complete 0x05");
	pair_try("outside pairing mode (phone)", 0, SPX_NONE, 0, 0, &sp, &au);
	check(sp == 0x18 && cp.sp_reason == 0x18, "outside pairing mode, the phone pairs: IO Capability "
	      "Request Negative Reply 0x18 to the phone, Simple Pairing Complete 0x18");
	pair_try("the phone's commitment wrong", 1, SPX_COMMIT, 1, 1, &sp, &au);
	check(sp == 0x05 && au == 0x05 && cp.sp_reason == 0x05 && lmp_seen(0, 4, 1, 64) == 1,
	      "we pair, the phone's commitment wrong: LMP_not_accepted 0x05 at its nonce, Simple Pairing "
	      "Complete and Authentication Complete 0x05");
	pair_try("the phone's Eb wrong", 1, SPX_CHECK, 1, 1, &sp, &au);
	check(sp == 0x05 && au == 0x05 && cp.sp_reason == 0x05, "we pair, the phone's DHKey check wrong: "
	      "0x05 both");
	pair_try("our pairing, the phone's key off the curve", 1, SPX_PUBKEY, 1, 1, &sp, &au);
	check(sp == 0x05 && au == 0x05 && cp.sp_e_bad == 1, "we pair, the phone's key off the curve: our "
	      "Ea random, the phone refuses it, 0x05 both");
	pair_try("outside pairing mode (ours)", 1, SPX_NONE, 0, 0, &sp, &au);
	check(sp == 0x18 && au == 0x18 && !cp.sp_runs, "Authentication Requested outside pairing mode: the "
	      "host's negative reply, Simple Pairing Complete and Authentication Complete 0x18, nothing to "
	      "the phone");
	check(!key_missing_sent(l0) && !mdl.isr_logs, "never 0x06; nothing from the handler");

	/* a pairing on an encrypted link: refused (0x24), nothing to the host */
	from = ev_n;
	k = phone_pages(BASE ",auth,encrypt:16,idle:2,pair,wait:1000", key_k, 1);
	check(k >= 0 && connected(from) && key_reply(from, key_k), "a phone with a key authenticates");
	until_master(4000000);
	check(cp.enc && cp.sp_fail == 1 && cp.sp_reason == 0x24 && ev_find(0x31, 0, from) < 0 &&
	      ev_find(0x32, 0, from) < 0 && ev_find(0x36, 0, from) < 0, "then LMP_IO_capability_req on "
	      "the encrypted link: LMP_not_accepted_ext 0x24, no HCI event");
	check(master_leaves(from), "the phone leaves");
	pump(200000);

	/* the host never answers the IO capability request: 0x22 after 30 s */
	from = ev_n;
	k = phone_pages(BASE ",pair,wait:35000", 0, 1);
	check(k >= 0 && connected(from) && until_ev(0x31, 0, from, 3000000) >= 0, "a phone pairs, the host "
	      "says nothing");
	k = until_ev(0x36, 0, from, 31000000);
	check(k >= 0 && evs[k].b[2] == 0x22 && ctrl_cl_link_up(), "after 30 s Simple Pairing Complete 0x22 "
	      "(LMP response timeout), the link stays");
	check(master_leaves(from), "the phone leaves");
	pump(200000);
}

static void ch_limits(void)
{
	struct heap_stats h;
	struct bt_stats b;

	check(!mdl.isr_logs && mdl.isr_acc_max <= 120 && !mdl.gated, "the handler: never logs, at most %u "
	      "register accesses per run (limit 120, as M5.1's classic: the page scan hit), no gated "
	      "access", mdl.isr_acc_max);
	bt_get_stats(&b);
	check(!b.ring_drops && !stops, "no HCI ring drops (%u), no safety stop", b.ring_drops);
	mem_stats(&h);
	printf("NUM heap peak %u bytes (the radio block alone %u bytes)\n", h.peak, (unsigned)CTRL_POOL_SIZE);
	bt_hw_stop();
	mem_stats(&h);
	check(h.used == 0 && !h.bad_frees, "bt_hw_stop: the heap back to empty (%u used)", h.used);
}

/* M8.0: the random generator refuses (2^24 requests without a reseed, in
 * practice unreachable): LE Rand gets Hardware Failure and no value, one
 * log line, the radio stops
 * at the next process pass by the safety path (bt_stop), commands refused */
static void ch_rng_refused(void)
{
	uint8_t z[8] = { 0 };
	uint32_t from, s0 = stops, n;
	const char *p;
	int k;

	printf("== the random generator refusing (M8.0)\n");
	check(bt_up(), "bt_hw_init: our controller up again");
	from = ev_n;
	hci(0x2018, 0, 0);
	k = ev_find(0x0E, 0x2018, from);
	check(k >= 0 && !evs[k].b[5] && evs[k].n >= 14 && memcmp(evs[k].b + 6, z, 8),
	      "LE Rand from the generator: status 0, not zeros");
	rng_refuse = 1;
	log_clear();
	from = ev_n;
	hci(0x2018, 0, 0);
	hci(0x2018, 0, 0);
	k = ev_find(0x0E, 0x2018, from);
	check(k >= 0 && evs[k].b[5] == 0x03 && evs[k].n == 6,
	      "refused: LE Rand answered Hardware Failure (0x03), no value");
	for (p = logbuf, n = 0; (p = strstr(p, "the random generator refused")) != 0; p++)
		n++;
	check(n == 1, "logged once for the two refusals (%u)", n);
	pump(20000);
	check(stops == s0 + 1 && strstr(logbuf, "bt: own controller: random generator refused") &&
	      radio_off(), "the radio stopped by the safety path, the host stopped (bt_stop)");
	check(ctrl_hci_cmd((const uint8_t *)"\x18\x20\x00", 3) == HCI_LINK_NOINIT,
	      "commands refused after the stop");
	rng_refuse = 0;
	bt_hw_stop();
}

/* plan 20 M8.2 S3 (device 1: the stop 21 ms after an LE MIC failure, the
 * source unknown): a status we never serve (data slot 2, its enable set) runs
 * the handler back to back; the safety path stops the radio and logs the
 * statuses it found, with the LE link's state */
static void ch_storm(void)
{
	uint32_t s0 = stops;

	printf("== an interrupt storm: the statuses logged (M8.2 S3)\n");
	check(bt_up(), "bt_hw_init: our controller up again");
	log_clear();
	s16(BB_EN_FIRST + 4U, 0x0040);
	s16(BB_ST_SLOT + 4U, 0x0040);
	pump(20000);
	check(stops == s0 + 1 && strstr(logbuf, "bt: own controller: interrupt storm") && radio_off(),
	      "the radio stopped by the safety path as a storm");
	check(strstr(logbuf, "own: storm statuses (address=status/enable):") &&
	      strstr(logbuf, " 4f0144=0040/0040") && strstr(logbuf, "; LE link state 0, encryption 0"),
	      "the line names data slot 2's status and enable, and the LE link (none)");
	s16(BB_ST_SLOT + 4U, 0);
	s16(BB_EN_FIRST + 4U, 0);
	bt_hw_stop();
}

int main(int argc, char **argv)
{
	verbose = argc >= 2 && !strcmp(argv[1], "-v");
	swt_init(&timers);
	model_reset();
	heap_init(&gheap, gheap_mem, sizeof(gheap_mem));
	recording = 0;
	ctrl_rng_boot();		/* M8.0: the generator, as bt_host_boot starts it */
	check(ctrl_rng_wait(3000), "the random generator ready (fake microphone of test/host_ctrl.c)");
	ch_init();
	ch_inquiry();
	ch_master_auth();
	ch_host_auth();
	ch_wrong_key();
	ch_no_key();
	ch_io_key_missing();
	ch_key_sizes();
	ch_le_and_classic();
	ch_refusals();
	ch_flow_sup();
	ch_pair_responder();
	ch_pair_initiator();
	ch_pair_fail();
	ch_page();
	ch_page_end();
	ch_page_pair();
	ch_page_le();
	ch_switch();
	ch_switch_fail();
	ch_switch_policy();
	ch_limits();
	ch_rng_refused();
	ch_storm();
	printf("\n%s: %d failure(s)%s\n", failures ? "FAILED" : "all classic HCI checks passed", failures,
	       CTRL_KEY_MISSING ? " (CTRL_KEY_MISSING 1)" : "");
	return failures ? 1 : 0;
}
