/*
 * host_hcictl.c: a fake of our own controller's HCI layer (ctrl/ctrl_hci.c
 * with the link layer below it) for the host tests that run the shared
 * Bluetooth code as the shipped firmware compiles it: CTRL_HCI and
 * CTRL_OWN (build.sh's default build, timebox-ownhost). test/host_bt.c
 * runs BTstack, bt/bt_port.c, bt/bt_host.c, bt/bt_hci.c and the rest on
 * it with its scripted phone and LE central; test/host_cmd.c runs the raw
 * BT INIT, CMD and PRESET of bt_hci.c on it (check_bt_sim.py, check_tbx*.py).
 * Plan 20 M8.4 replaced the fake BBLib2 (with the vendor glue bt_hw.c) by
 * this one, so the shared code kept its tests when BBLib2 left the tree.
 * ctrl_hci.c itself and the real link layer are tested by
 * test/host_ownhost.c and test/host_clhci.c; here the radio side is a
 * script, and only what ctrl_hci.c shows the rest of the firmware is
 * modelled:
 *
 *   ctrl_hci_cmd (bt/hci_link.h): 0x12 when the length
 *     byte does not match, 0xF1 while the radio is off, else 0 with the
 *     answer already in the RX ring (Command Complete or Status, one free
 *     command slot, as ctrl_hci.c: no queue, no slots). The commands and
 *     their return parameters are ctrl_hci.c's (its list at the top):
 *     Read_Local_Version 0x08 / 0xFFFF / 0x2041, the supported commands
 *     bitmap of exactly that list, the features ctrl_cl_feat0,
 *     Read_Buffer_Size 339 x 3 (classic), LE_Read_Buffer_Size 251 x 4,
 *     Read_Local_Name the name last written, Write_Scan_Enable kept also
 *     during a link, LE_Set_Advertise_Enable 0x0C while an LE link is up,
 *     LE_Encrypt with a real AES-128, LE_Rand, the LTK replies 0x0C without
 *     a pending request, Read_Remote_Supported_Features (Command Status,
 *     then its Complete event with the phone's features,
 *     host_hcictl_remote_feat) and the extended page 1
 *     (host_hcictl_remote_feat1), Read_Encryption_Key_Size 16 on an
 *     encrypted classic link (0x2F before), a too short parameter list
 *     0x12, anything else status 01 (counted: host_hcictl_unknown). Which
 *     links exist the fake learns from the events the peer puts up
 *     (Connection Complete, LE Connection Complete, Disconnection Complete,
 *     Encryption Change, LE Long Term Key Request).
 *   ctrl_hci_acl: 0 when the packet is taken (copied), 0x0C for a handle
 *     without a link or a bad length, 7 when the link's buffers are in use
 *     (classic CTRL_CL_ACL_N, LE CTRL_ACL_N, the counts Read_Buffer_Size
 *     and LE_Read_Buffer_Size give), 0xF1 while off. The next process pass
 *     shows each packet to the peer (host_hcictl_on_acl) and reports it
 *     with Number_Of_Completed_Packets (host_hcictl_nocp).
 *   bt.h's bt_hw_* interface, as ctrl_hci.c's: bt_hw_init (the BOARD bt
 *     record, the 0x4000C8 pulse, analog register 0xF, the baseband clock
 *     and reset pulse in 0x400010 through the test's register model, the
 *     RF trim and TX values (for BTDUMP), IRQ 9 in; the heap blocks of the shipped build: the 4 KiB ring, the link
 *     layer's ACL queue, the classic link's state, the baseband pool), the
 *     10 ms process timer (then the hook, or bt_hci_poll), bt_hw_stop, the
 *     ring, the address, bt_get_stats.
 *   the controller symbols bt_host.c, commands.c and bt_peek.c reach in
 *     this build: ctrl_rng_boot, ctrl_rng_wait, ctrl_rng_generate (a
 *     deterministic generator, seeded at boot from the battery ADC the test
 *     gives, host_hcictl_entropy), ctrl_rng_reseed, ctrl_cl_heartbeat,
 *     own_cmd (refuses: OWN is tested by host_ctrl.c), own_radio_on.
 *
 * Test controls: hold opcodes (never answered: the timeout paths), one
 * refused Command Status (host_hcictl_cs_fail_op), the bring up failing at
 * its last step, events and ACL injected for the next process pass, the
 * command log, the call trace (host_hcictl_trace: every command's bytes,
 * for the order checks).
 */
#include <stdio.h>
#include <string.h>

#include "platform.h"
#include "drivers.h"
#include "app.h"
#include "stage1.h"
#include "bt.h"
#include "hci_link.h"
#include "ctrl.h"
#include "bt_addr.h"
#include "host_hcictl.h"
#include "host_bt_aes.h"

#define POLL_US         10000U		/* the process timer (ctrl_hci.c) */
#define CL_BYTES        2656U		/* sizeof(struct cl) of ctrl_classic.c (its DWARF, host and ARM,
					 * 2026-12-05): ctrl_cl_open's block */
#define TRIM_BASE       0x7600U		/* RF 0x3C = 0x7600 + trim (ctrl_hw.c) */
#define ANA_REG_F       0xFU		/* ctrl_hw.c A4: analog register 0xF */
#define ANA_F_VALUE     0x2000U
#define ANA_WAIT_US     2000000U
#define ACL_Q           8U		/* packets waiting for the next process pass */
#define ACL_MAX         (4U + CTRL_CL_ACL_LEN)

/* error codes (Core spec Vol 1, Part F) */
#define E_UNKNOWN_CMD   0x01U
#define E_UNKNOWN_CONN  0x02U
#define E_EXISTS        0x0BU
#define E_DISALLOWED    0x0CU
#define E_UNSUPP_PARAM  0x11U
#define E_INVALID_PARAM 0x12U
#define E_UNSUPP_REMOTE 0x1AU
#define E_INSUFF_SEC    0x2FU

char host_hcictl_trace[8192];
int host_hcictl_fail_init;
uint32_t host_hcictl_hold[2];
uint32_t host_hcictl_trim, host_hcictl_rf10, host_hcictl_rf14;
void (*host_hcictl_on_cmd)(uint32_t op, const uint8_t *p, uint32_t n);
void (*host_hcictl_on_acl)(const uint8_t *p, uint32_t n);
int host_hcictl_nocp = 1;
struct host_hcictl_cmd host_hcictl_cmdlog[HOST_HCICTL_CMDLOG];
uint32_t host_hcictl_ncmd, host_hcictl_nrefused, host_hcictl_unknown;
uint16_t host_hcictl_unknown_op[8];
uint32_t host_hcictl_acl_sent, host_hcictl_acl_refused, host_hcictl_acl_inuse, host_hcictl_le_inuse;
uint32_t host_hcictl_nocp_sent;
uint32_t host_hcictl_adv_on;
uint32_t host_hcictl_scan_enable = 0xFF;
uint32_t host_hcictl_resets;
uint16_t host_hcictl_handles[4];
uint32_t host_hcictl_cs_fail_op, host_hcictl_cs_fail_status;
/* a phone's LMP features: page 0 with SSP (byte 6 bit 3) and extended
 * features (byte 7 bit 7), page 1 with the host's SSP bit (bit 0) */
uint8_t host_hcictl_remote_feat[8] = { 0xFF, 0xFE, 0x8F, 0xFE, 0xD8, 0x3F, 0x5B, 0x87 };
uint8_t host_hcictl_remote_feat1[8] = { 0x01, 0, 0, 0, 0, 0, 0, 0 };

/* Read Local Supported Commands: ctrl_hci.c's commands[] (octet, bits). This table, plen_of,
 * feat0 and CL_BYTES copy private things of the controller; test/check_hcictl.py (check.sh)
 * fails when a copy no longer matches its original */
static const uint8_t commands[][2] = {
	{ 0, 0xB0 }, { 1, 0x8F }, { 2, 0x61 }, { 5, 0xD0 }, { 7, 0xF3 }, { 9, 0x03 }, { 12, 0x80 },
	{ 14, 0xA8 }, { 15, 0x02 }, { 17, 0x42 }, { 18, 0x80 }, { 19, 0x03 }, { 20, 0x18 },
	{ 24, 0x40 }, { 25, 0xB7 }, { 26, 0x03 }, { 27, 0xC0 }, { 28, 0x06 },
};
/* ctrl_cl_feat0 (ctrl_classic.c, CL_FEAT0_B0 0x3F) */
static const uint8_t feat0[8] = { 0x3F, 0, 0, 0, 0x48, 0, 0x1B, 0x80 };
static const uint8_t default_bd[6] = { BT_BD_ADDR_LSB_FIRST };

static struct {
	uint32_t on, timer, in_poll;
	uint8_t name[248];
	uint8_t le_mask[8];
	uint32_t ltk_wait;		/* LE Long Term Key Request up, no reply yet */
} h;

/* the links the peer's events set up: handle | 0x8000 (handle 0 is valid) */
struct link {
	uint16_t h;
	uint8_t le, enc, addr[6];
};
static struct link links[4];
static uint32_t acl_pending[4];		/* taken packets per entry of host_hcictl_handles, not yet reported */
static uint8_t acl_q[ACL_Q][ACL_MAX];
static uint32_t acl_q_n[ACL_Q], acl_q_count;
static uint8_t inject[260];
static uint32_t inject_n;
static uint32_t rand_state = 0x12345678U;

/* bt.h's state, from the heap while the radio is on (as ctrl_hci.c) */
static uint8_t *ring;
static void *acl_mem, *cl_mem, *pool_mem;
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

static void trace(const char *fmt, uint32_t v)
{
	size_t n = strlen(host_hcictl_trace);

	if (n + 40 < sizeof(host_hcictl_trace))
		snprintf(host_hcictl_trace + n, sizeof(host_hcictl_trace) - n, fmt, v);
}

/* ---- the RX ring (as ctrl_hci.c's: u16 length, u8 type, bytes) ---------------------------------- */

uint32_t bt_ring_put(uint32_t type, const uint8_t *p, uint32_t n)
{
	uint32_t s = crit_enter(), hd, i;

	if (!ring || n > 0xFFFFU || BT_RING_BYTES - (ring_head - ring_tail) < n + 3U) {
		st.ring_drops++;
		crit_exit(s);
		return 0;
	}
	hd = ring_head;
	ring[hd++ % BT_RING_BYTES] = (uint8_t)n;
	ring[hd++ % BT_RING_BYTES] = (uint8_t)(n >> 8);
	ring[hd++ % BT_RING_BYTES] = (uint8_t)type;
	for (i = 0; i < n; i++)
		ring[hd++ % BT_RING_BYTES] = p[i];
	ring_head = hd;
	if (hd - ring_tail > st.ring_peak)
		st.ring_peak = hd - ring_tail;
	crit_exit(s);
	return 1;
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

/* ---- the links, from the events the peer puts up ------------------------------------------------- */

static struct link *link_of(uint32_t handle)
{
	uint32_t i;

	for (i = 0; i < 4; i++)
		if (links[i].h == ((handle & 0xFFFU) | 0x8000U))
			return &links[i];
	return 0;
}

static void link_up(uint32_t handle, uint32_t le, const uint8_t *addr)
{
	uint32_t i;

	if (link_of(handle))
		return;
	for (i = 0; i < 4; i++)
		if (!links[i].h) {
			links[i].h = (uint16_t)((handle & 0xFFFU) | 0x8000U);
			links[i].le = (uint8_t)le;
			links[i].enc = 0;
			memcpy(links[i].addr, addr, 6);
			return;
		}
}

static uint32_t classic_up(void)
{
	uint32_t i, n = 0;

	for (i = 0; i < 4; i++)
		n += links[i].h && !links[i].le;
	return n;
}

static uint32_t le_up(void)
{
	uint32_t i;

	for (i = 0; i < 4; i++)
		if (links[i].h && links[i].le)
			return 1;
	return 0;
}

static void look_event(const uint8_t *p, uint32_t n)
{
	struct link *l;

	if (n >= 13 && p[0] == 0x03 && !p[2])			/* Connection Complete */
		link_up(rd16(p + 3), 0, p + 5);
	else if (n >= 13 && p[0] == 0x3E && p[2] == 0x01 && !p[3]) {	/* LE Connection Complete */
		link_up(rd16(p + 4), 1, p + 8);
		host_hcictl_adv_on = 0;		/* the advertiser stops at a connection (ctrl_hci.c hk_up) */
		h.ltk_wait = 0;
	} else if (n >= 6 && p[0] == 0x05 && !p[2] && (l = link_of(rd16(p + 3))) != 0) {
		if (l->le)
			h.ltk_wait = 0;
		memset(l, 0, sizeof(*l));
	} else if (n >= 6 && p[0] == 0x08 && !p[2] && (l = link_of(rd16(p + 3))) != 0)
		l->enc = p[5];
	else if (n >= 5 && p[0] == 0x3E && p[2] == 0x05)	/* LE Long Term Key Request */
		h.ltk_wait = 1;
}

void host_hcictl_emit(uint32_t type, const uint8_t *p, uint32_t n)
{
	if (!h.on)
		return;
	if (type == HCI_LINK_UP_EVENT)
		look_event(p, n);
	bt_ring_put(type, p, n);
}

void host_hcictl_inject(const uint8_t *e, uint32_t n)
{
	if (n <= sizeof(inject)) {
		memcpy(inject, e, n);
		inject_n = n;
	}
}

int host_hcictl_initialised(void)
{
	return (int)h.on;
}

void host_hcictl_handle_add(uint32_t handle)
{
	uint32_t i;

	for (i = 0; i < 4; i++)
		if (!host_hcictl_handles[i]) {
			host_hcictl_handles[i] = (uint16_t)handle;
			acl_pending[i] = 0;
			return;
		}
}

/* the ACL packet's link is an LE one */
static uint32_t pkt_le(const uint8_t *p)
{
	struct link *l = link_of(rd16(p));

	return l && l->le;
}

static void inuse_down(uint32_t le, uint32_t k)
{
	uint32_t *c = le ? &host_hcictl_le_inuse : &host_hcictl_acl_inuse;

	*c -= *c < k ? *c : k;
}

/* the packets of that handle the controller still holds go with the link */
void host_hcictl_handle_del(uint32_t handle)
{
	struct link *l = link_of(handle);
	uint32_t i, j, k, le = l && l->le;

	for (i = 0; i < 4; i++)
		if (host_hcictl_handles[i] == handle) {
			host_hcictl_handles[i] = 0;
			inuse_down(le, acl_pending[i]);
			acl_pending[i] = 0;
		}
	for (j = k = 0; j < acl_q_count; j++)
		if ((rd16(acl_q[j]) & 0xFFFU) != handle) {
			memcpy(acl_q[k], acl_q[j], sizeof(acl_q[k]));
			acl_q_n[k++] = acl_q_n[j];
		}
	acl_q_count = k;
}

void host_hcictl_reset_log(void)
{
	host_hcictl_ncmd = 0;
}

/* ---- answers --------------------------------------------------------------------------------------- */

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
	bt_ring_put(HCI_LINK_UP_EVENT, e, 6U + n);
}

static void cstatus(uint32_t op, uint32_t status)
{
	uint8_t e[6];

	e[0] = 0x0F;
	e[1] = 4;
	e[2] = (uint8_t)status;
	e[3] = 1;
	wr16(e + 4, op);
	bt_ring_put(HCI_LINK_UP_EVENT, e, 6);
}

static void complete_handle(uint32_t op, uint32_t status, uint32_t handle)
{
	uint8_t rp[2];

	wr16(rp, handle);
	complete(op, status, rp, 2);
}

static struct link *cl_handle(const uint8_t *a)
{
	struct link *l = link_of(rd16(a));

	return l && !l->le ? l : 0;
}

static struct link *le_handle(const uint8_t *a)
{
	struct link *l = link_of(rd16(a));

	return l && l->le ? l : 0;
}

static struct link *cl_addr(const uint8_t *a)
{
	uint32_t i;

	for (i = 0; i < 4; i++)
		if (links[i].h && !links[i].le && !memcmp(links[i].addr, a, 6))
			return &links[i];
	return 0;
}

/* Read Remote (Extended) Features Complete from the phone's features */
static void features(uint32_t handle, int32_t page)
{
	uint8_t e[15];

	e[2] = 0;
	wr16(e + 3, handle);
	if (page < 0) {
		e[0] = 0x0B;
		e[1] = 11;
		memcpy(e + 5, host_hcictl_remote_feat, 8);
		bt_ring_put(HCI_LINK_UP_EVENT, e, 13);
		return;
	}
	e[0] = 0x23;
	e[1] = 13;
	e[5] = (uint8_t)page;
	e[6] = 1;
	if (page == 1)
		memcpy(e + 7, host_hcictl_remote_feat1, 8);
	else if (page == 0)
		memcpy(e + 7, host_hcictl_remote_feat, 8);
	else
		memset(e + 7, 0, 8);
	bt_ring_put(HCI_LINK_UP_EVENT, e, 15);
}

/* the parameter length each known command needs (ctrl_hci.c plen_of) */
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

static uint32_t cs_status(uint32_t op, uint32_t status)
{
	if (op != host_hcictl_cs_fail_op || status)
		return status;
	host_hcictl_cs_fail_op = 0;
	return host_hcictl_cs_fail_status;
}

static void rev(uint8_t *d, const uint8_t *s, uint32_t n)
{
	uint32_t i;

	for (i = 0; i < n; i++)
		d[i] = s[n - 1 - i];
}

/* one command, answered as ctrl_hci.c answers it */
static void answer(uint32_t op, const uint8_t *a, uint32_t plen)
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
	uint8_t rp[64], key[16], pt[16], ct[16];
	struct link *l;
	uint32_t s, i;

	if (plen < plen_of(op)) {
		complete(op, E_INVALID_PARAM, 0, 0);
		return;
	}
	switch (op) {
	/* classic */
	case 0x0405:			/* Create Connection: our page (the peer's script answers) */
		s = cl_addr(a) ? E_EXISTS : classic_up() ? E_DISALLOWED : a[8] > 2U ? E_INVALID_PARAM : 0;
		cstatus(op, cs_status(op, s));
		return;
	case 0x0408:			/* Create Connection Cancel */
		complete(op, cl_addr(a) ? E_EXISTS : 0, a, 6);
		return;
	case 0x0409:			/* Accept Connection Request */
		cstatus(op, cs_status(op, a[6] > 1U ? E_INVALID_PARAM : 0));
		return;
	case 0x040A:			/* Reject Connection Request */
		cstatus(op, a[6] < 0x0DU || a[6] > 0x0FU ? E_INVALID_PARAM : 0);
		return;
	case 0x040B: case 0x040C:	/* Link Key Request (Negative) Reply */
	case 0x042B: case 0x0434:	/* IO Capability Request (Negative) Reply */
	case 0x042C: case 0x042D:	/* User Confirmation Request (Negative) Reply */
		complete(op, 0, a, 6);
		return;
	case 0x0411:			/* Authentication Requested */
		cstatus(op, cs_status(op, cl_handle(a) ? 0 : E_UNKNOWN_CONN));
		return;
	case 0x0413:			/* Set Connection Encryption */
		cstatus(op, cs_status(op, !cl_handle(a) ? E_UNKNOWN_CONN : a[2] > 1U ? E_INVALID_PARAM : 0));
		return;
	case 0x041B:			/* Read Remote Supported Features: the phone's (LMP) */
		s = cs_status(op, cl_handle(a) ? 0 : E_UNKNOWN_CONN);
		cstatus(op, s);
		if (!s)
			features(rd16(a) & 0xFFFU, -1);
		return;
	case 0x041C:			/* Read Remote Extended Features */
		s = cs_status(op, cl_handle(a) ? 0 : E_UNKNOWN_CONN);
		cstatus(op, s);
		if (!s)
			features(rd16(a) & 0xFFFU, a[2]);
		return;
	case 0x080F:			/* Write Default Link Policy Settings */
	case 0x0C24:			/* Write Class of Device */
		complete(op, 0, 0, 0);
		return;
	case 0x0C13:			/* Write Local Name */
		memcpy(h.name, a, 248);
		complete(op, 0, 0, 0);
		return;
	case 0x0C14:			/* Read Local Name */
		complete(op, 0, h.name, 248);
		return;
	case 0x0C17:			/* Read Page Timeout */
		wr16(rp, 0x2000);
		complete(op, 0, rp, 2);
		return;
	case 0x0C18:			/* Write Page Timeout */
		complete(op, rd16(a) ? 0 : E_INVALID_PARAM, 0, 0);
		return;
	case 0x0C19:			/* Read Scan Enable */
		rp[0] = (uint8_t)(host_hcictl_scan_enable & 3U);
		complete(op, 0, rp, 1);
		return;
	case 0x0C1A:			/* Write Scan Enable: kept during a link too */
		if (a[0] > 3U) {
			complete(op, E_INVALID_PARAM, 0, 0);
			return;
		}
		host_hcictl_scan_enable = a[0];
		complete(op, 0, 0, 0);
		return;
	case 0x0C23:			/* Read Class of Device */
		memset(rp, 0, 3);
		complete(op, 0, rp, 3);
		return;
	case 0x0C45:			/* Write Inquiry Mode */
	case 0x0C52:			/* Write Extended Inquiry Response */
	case 0x0C56:			/* Write Simple Pairing Mode */
		complete(op, a[0] > (op == 0x0C45 ? 2U : 1U) ? E_INVALID_PARAM : 0, 0, 0);
		return;
	case 0x0C6D:			/* Write LE Host Supported */
		complete(op, 0, 0, 0);
		return;
	case 0x1408:			/* Read Encryption Key Size */
		l = cl_handle(a);
		s = !l ? E_UNKNOWN_CONN : !l->enc ? E_INSUFF_SEC : 0;
		wr16(rp, rd16(a) & 0x0FFFU);
		rp[2] = (uint8_t)(s ? 0U : CTRL_CL_KEY_MAX);
		complete(op, s, rp, 3);
		return;
	/* both */
	case 0x0406:			/* Disconnect: handle, reason (the peer's script ends the link) */
		if (!link_of(rd16(a)))
			s = E_UNKNOWN_CONN;
		else if (a[2] != 0x05 && a[2] != 0x13 && a[2] != 0x14 && a[2] != 0x15 && a[2] != 0x1A &&
			 a[2] != 0x29 && a[2] != 0x3B)
			s = E_INVALID_PARAM;
		else
			s = 0;
		cstatus(op, cs_status(op, s));
		return;
	case 0x0C01:			/* Set Event Mask */
		complete(op, 0, 0, 0);
		return;
	case 0x0C03:			/* Reset */
		host_hcictl_resets++;
		host_hcictl_adv_on = 0;
		host_hcictl_scan_enable = 0;
		memset(h.name, 0, sizeof(h.name));
		complete(op, 0, 0, 0);
		return;
	case 0x1001:
		complete(op, 0, version, sizeof(version));
		return;
	case 0x1002:
		memset(rp, 0, sizeof(rp));
		for (i = 0; i < sizeof(commands) / sizeof(commands[0]); i++)
			rp[commands[i][0]] = commands[i][1];
		complete(op, 0, rp, 64);
		return;
	case 0x1003:
		complete(op, 0, feat0, 8);
		return;
	case 0x1005:
		complete(op, 0, buf_size, sizeof(buf_size));
		return;
	case 0x1009:
		complete(op, 0, bt_hw_addr(), 6);
		return;
	/* LE */
	case 0x2001:			/* LE Set Event Mask */
		memcpy(h.le_mask, a, 8);
		complete(op, 0, 0, 0);
		return;
	case 0x2002:
		complete(op, 0, le_buf, sizeof(le_buf));
		return;
	case 0x2003:
		complete(op, 0, le_feat, sizeof(le_feat));
		return;
	case 0x2005:			/* LE Set Random Address */
		complete(op, host_hcictl_adv_on ? E_DISALLOWED : 0, 0, 0);
		return;
	case 0x2006:			/* LE Set Advertising Parameters */
		if (host_hcictl_adv_on)
			s = E_DISALLOWED;
		else if (a[4] > 4 || a[5] > 3 || !a[13] || a[13] > 7 || a[14] > 3 || rd16(a) < 0x20U ||
			 rd16(a + 2) > 0x4000U || rd16(a) > rd16(a + 2))
			s = E_INVALID_PARAM;
		else if (a[4] == 1 || a[4] == 4 || a[5] > 1 || a[13] != 7 || a[14])
			s = E_UNSUPP_PARAM;
		else
			s = 0;
		complete(op, s, 0, 0);
		return;
	case 0x2008: case 0x2009:	/* LE Set Advertising Data, Scan Response Data */
		complete(op, a[0] > 31U ? E_INVALID_PARAM : 0, 0, 0);
		return;
	case 0x200A:			/* LE Set Advertise Enable */
		if (a[0] > 1U)
			s = E_INVALID_PARAM;
		else if (a[0] && !host_hcictl_adv_on && le_up())
			s = E_DISALLOWED;
		else
			s = 0;
		if (!s)
			host_hcictl_adv_on = a[0];
		complete(op, s, 0, 0);
		return;
	case 0x2013:			/* LE Connection Update: not as peripheral */
		cstatus(op, le_handle(a) ? E_UNSUPP_REMOTE : E_UNKNOWN_CONN);
		return;
	case 0x2017:			/* LE Encrypt: key, plaintext, least significant byte first */
		rev(key, a, 16);
		rev(pt, a + 16, 16);
		aes128(key, pt, ct);
		rev(rp, ct, 16);
		complete(op, 0, rp, 16);
		return;
	case 0x2018:			/* LE Rand */
		(void)ctrl_rng_generate(rp, 8, 0, 0);
		complete(op, 0, rp, 8);
		return;
	case 0x201A: case 0x201B:	/* LE Long Term Key Request (Negative) Reply */
		s = !le_handle(a) ? E_UNKNOWN_CONN : !h.ltk_wait ? E_DISALLOWED : 0;
		if (!s)
			h.ltk_wait = 0;
		complete_handle(op, s, rd16(a) & 0x0FFFU);
		return;
	default:
		if (host_hcictl_unknown < sizeof(host_hcictl_unknown_op) / sizeof(host_hcictl_unknown_op[0]))
			host_hcictl_unknown_op[host_hcictl_unknown] = (uint16_t)op;
		host_hcictl_unknown++;
		complete(op, E_UNKNOWN_CMD, 0, 0);
		return;
	}
}

int ctrl_hci_cmd(const uint8_t *p, uint32_t n)
{
	struct host_hcictl_cmd *l = 0;
	uint32_t op, i, rc = 0, tell;

	if (n < 3 || n != 3U + p[2]) {
		rc = HCI_LINK_LENGTH;
		goto out;
	}
	if (!h.on)
		return HCI_LINK_NOINIT;
	op = rd16(p);
	if (host_hcictl_ncmd < HOST_HCICTL_CMDLOG) {
		l = &host_hcictl_cmdlog[host_hcictl_ncmd++];
		l->op = (uint16_t)op;
		l->len = (uint8_t)(n - 3);
		memcpy(l->p, p + 3, n - 3 < sizeof(l->p) ? n - 3 : sizeof(l->p));
	}
	trace("cmd=", 0);
	for (i = 0; i < n; i++)
		trace("%02x", p[i]);
	trace(" ", 0);
	if (op == host_hcictl_hold[0] || op == host_hcictl_hold[1])
		goto out;		/* never answered */
	tell = host_hcictl_cs_fail_op == op;	/* armed: a refusal it makes is not passed on */
	answer(op, p + 3, p[2]);
	tell = !tell || host_hcictl_cs_fail_op;
	if (tell && host_hcictl_on_cmd)
		host_hcictl_on_cmd(op, p, n);
out:
	if (l)
		l->rc = (uint8_t)rc;
	if (rc)
		host_hcictl_nrefused++;
	return (int)rc;
}

int ctrl_hci_acl(const uint8_t *p, uint32_t n)
{
	uint32_t hd, len, i, le;
	struct link *l;

	if (n < 4 || !h.on)
		return HCI_LINK_NOINIT;
	hd = rd16(p) & 0x0FFFU;
	len = rd16(p + 2);
	l = link_of(hd);
	for (i = 0; i < 4 && host_hcictl_handles[i] != hd; i++)
		;
	le = l ? l->le : 0;
	if (i == 4 || !l || len != n - 4U || len > (le ? CTRL_LL_MAX : CTRL_CL_ACL_LEN)) {
		host_hcictl_acl_refused++;
		return 0x0C;
	}
	if ((le ? host_hcictl_le_inuse >= CTRL_ACL_N : host_hcictl_acl_inuse >= CTRL_CL_ACL_N) ||
	    acl_q_count >= ACL_Q) {
		host_hcictl_acl_refused++;
		return 0x07;
	}
	if (le)
		host_hcictl_le_inuse++;
	else
		host_hcictl_acl_inuse++;
	acl_pending[i]++;
	host_hcictl_acl_sent++;
	memcpy(acl_q[acl_q_count], p, n);
	acl_q_n[acl_q_count++] = n;
	return 0;
}

/* ---- the process timer ----------------------------------------------------------------------------- */

/* the packets the host sent: the peer sees them, then each is reported */
static void acl_out(void)
{
	static uint8_t pk[ACL_Q][ACL_MAX];
	uint32_t pn[ACL_Q], pc = acl_q_count, i, j, hd, le;

	memcpy(pk, acl_q, sizeof(pk));
	memcpy(pn, acl_q_n, sizeof(pn));
	acl_q_count = 0;
	for (i = 0; i < pc; i++) {
		hd = rd16(pk[i]) & 0x0FFFU;
		le = pkt_le(pk[i]);
		if (host_hcictl_on_acl)
			host_hcictl_on_acl(pk[i], pn[i]);
		for (j = 0; j < 4; j++)
			if (host_hcictl_handles[j] == hd && acl_pending[j]) {
				acl_pending[j]--;
				if (host_hcictl_nocp) {
					uint8_t e[7] = { 0x13, 5, 1, (uint8_t)hd, (uint8_t)(hd >> 8), 1, 0 };

					inuse_down(le, 1);
					host_hcictl_nocp_sent++;
					bt_ring_put(HCI_LINK_UP_EVENT, e, sizeof(e));
				}		/* else the buffer stays counted as in use */
				break;
			}
	}
}

static void process(int id, void *arg)
{
	uint64_t t0;
	uint32_t us;

	(void)id;
	(void)arg;
	if (!h.on || h.in_poll)
		return;
	h.in_poll = 1;
	t0 = uptime_us();
	if (inject_n) {
		if (inject[0] == 0xFF)
			bt_ring_put(HCI_LINK_UP_ACL, inject + 1, inject_n - 1);
		else
			host_hcictl_emit(HCI_LINK_UP_EVENT, inject, inject_n);
		inject_n = 0;
	}
	if (acl_q_count)
		acl_out();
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

/* our controller's interrupt handler: here only counted (the script has no radio) */
static void isr(void)
{
	st.irq++;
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

static void clk2_rmw(uint32_t clear, uint32_t set)
{
	host_bt_wr(R_CLK_GATE2, (host_bt_rd(R_CLK_GATE2) & ~clear) | set);
}

/* ctrl_hw.c's reset pulse: bit 24 low, bit 24 high with bit 25 low, bit 25 high */
static void reset_pulse(void)
{
	clk2_rmw(CLK2_BB_RESET1, 0);
	delay_ms(10);
	clk2_rmw(CLK2_BB_RESET2, CLK2_BB_RESET1);
	delay_ms(10);
	clk2_rmw(0, CLK2_BB_RESET2);
}

static int board_bt(uint32_t *trim, uint32_t *role)
{
	const struct as_file *f = as_table_find(media_table(), "BOARD");
	uint8_t dir[BOARD_DIR_BYTES], b[2];
	uint32_t off;

	if (!f || !flash_read(f->off, dir, sizeof(dir)) ||
	    board_find_section(dir, "bt", &off) || off + BOARD_BT_ROLE >= f->used ||
	    !flash_read(f->off + off + BOARD_BT_TRIM, b, 2))
		return 0;
	*trim = b[0];
	*role = b[1];
	return 1;
}

static void hw_off(void)
{
	irq_line_disable(IRQ_BT);
	irq_attach(IRQ_BT, 0);
	reset_pulse();
	clk2_rmw(CLK2_BB_CLOCK, 0);
}

static void release(void)
{
	if (ring) {
		st.ring_used = ring_head - ring_tail;
		mem_free(ring);
		ring = 0;
	}
	mem_free(acl_mem);
	mem_free(cl_mem);
	mem_free(pool_mem);
	acl_mem = cl_mem = pool_mem = 0;
}

static void forget(void)
{
	memset(links, 0, sizeof(links));
	memset(host_hcictl_handles, 0, sizeof(host_hcictl_handles));
	memset(acl_pending, 0, sizeof(acl_pending));
	acl_q_count = 0;
	inject_n = 0;
	host_hcictl_acl_inuse = host_hcictl_le_inuse = 0;
	host_hcictl_adv_on = 0;
	host_hcictl_scan_enable = 0xFF;
	h.ltk_wait = 0;
}

uint32_t bt_hw_init(struct bt_init_info *r)
{
	uint64_t t0 = uptime_us();
	uint32_t trim, role, v;
	int id;

	memset(r, 0, sizeof(*r));
	if (h.on)
		return 0;
	if (!ctrl_rng_wait(5000)) {
		log_printf("bt: refused: the random generator is not ready");
		r->step = BT_STEP_INIT;
		return 0;
	}
	memset(&st, 0, sizeof(st));
	/* ctrl_hci.c's blocks (ring, ACL queue), ctrl_cl_open's */
	ring = mem_alloc(BT_RING_BYTES);
	acl_mem = mem_alloc(CTRL_ACL_N * sizeof(struct ctrl_acl));
	cl_mem = mem_alloc(CL_BYTES);
	if (!ring || !acl_mem || !cl_mem) {
		log_printf("bt: no room in the heap for the %lu byte ring, %lu ACL buffers and the classic "
			   "link", (unsigned long)BT_RING_BYTES, (unsigned long)CTRL_ACL_N);
		release();
		r->step = BT_STEP_HEAP;
		return 0;
	}
	ring_head = ring_tail = 0;
	/* ctrl_hw_start: M1 BOARD, RF clock pulse, analog register 0xF */
	if (!board_bt(&trim, &role) || role != 0) {
		release();
		r->step = BT_STEP_BOARD;
		r->ms = (uint32_t)((uptime_us() - t0) / 1000U);
		return 0;
	}
	r->trim = TRIM_BASE | trim;
	host_bt_wr(R_ANA_C8, host_bt_rd(R_ANA_C8) & ~ANA_C8_RF_RESET);
	delay_us(100);
	host_bt_wr(R_ANA_C8, host_bt_rd(R_ANA_C8) | ANA_C8_RF_CLOCK);
	delay_ms(100);
	r->c8 = host_bt_rd(R_ANA_C8);
	v = ana_set_wait_limit(ANA_WAIT_US);
	if (!ana_read(ANA_REG_F, &r->anaf_before) || !ana_write(ANA_REG_F, ANA_F_VALUE) ||
	    !ana_read(ANA_REG_F, &r->anaf_after)) {
		ana_set_wait_limit(v);
		release();
		r->step = BT_STEP_ANA;
		r->ms = (uint32_t)((uptime_us() - t0) / 1000U);
		return 0;
	}
	ana_set_wait_limit(v);
	/* M2..M9: clock on, reset pulse, the baseband pool, IRQ 9 in; M16: the trim */
	clk2_rmw(0, CLK2_BB_CLOCK);
	reset_pulse();
	pool_mem = mem_alloc(CTRL_POOL_SIZE + 15U);
	if (!pool_mem) {
		hw_off();
		release();
		r->step = BT_STEP_HEAP;
		r->ms = (uint32_t)((uptime_us() - t0) / 1000U);
		return 0;
	}
	irq_attach(IRQ_BT, isr);
	irq_line_enable(IRQ_BT);
	host_hcictl_trim = r->trim;
	host_hcictl_rf10 = 0x4E37;	/* C18: the vendor's TX values (ctrl_hw.c) */
	host_hcictl_rf14 = 0xF0C2;
	if (host_hcictl_fail_init) {
		hw_off();
		release();
		r->step = BT_STEP_INIT;
		r->ms = (uint32_t)((uptime_us() - t0) / 1000U);
		return 0;
	}
	r->version = "own controller (plan 20 M4.2)";
	memset(&h, 0, sizeof(h));
	forget();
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
		   (unsigned long)r->ms, (unsigned long)r->trim, (unsigned long)BT_RING_BYTES,
		   (unsigned long)CTRL_ACL_N, (unsigned long)CTRL_LL_MAX);
	return 1;
}

void bt_hw_stop(void)
{
	if (!h.on)
		return;
	if (h.timer)
		timer_stop((int)h.timer - 1);
	h.timer = 0;
	h.on = 0;
	hw_off();
	release();
	forget();
}

uint32_t bt_radio_on(void)
{
	return h.on;
}

void bt_get_stats(struct bt_stats *s)
{
	uint32_t k = crit_enter();

	if (ring)
		st.ring_used = ring_head - ring_tail;
	*s = st;
	crit_exit(k);
}

/* ---- the other controller symbols of this build ------------------------------------------------------ */

/* the random generator (ctrl_rng.c, tested by host_rng.c): an LCG seeded
 * at boot from the test's battery ADC (host_hcictl_entropy; none: fixed),
 * the uptime mixed in at each draw as a stand in for the entropy the real
 * one keeps taking in (a draw later in a boot never repeats an earlier
 * boot's), the additional input too; the same boot gives the same numbers */
uint32_t (*host_hcictl_entropy)(uint32_t *raw);

void ctrl_rng_boot(void)
{
	uint32_t i, raw = 0;

	rand_state = 0x12345678U;
	for (i = 0; host_hcictl_entropy && i < 64; i++) {
		host_hcictl_entropy(&raw);
		rand_state = (rand_state ^ raw) * 2654435761U + uptime_us();
	}
}

uint32_t ctrl_rng_ready(void)
{
	return 1;
}

uint32_t ctrl_rng_wait(uint32_t max_ms)
{
	(void)max_ms;
	return 1;
}

uint32_t ctrl_rng_reseed(uint32_t src, const char *why, uint32_t reply)
{
	(void)src;
	(void)why;
	(void)reply;
	return 1;
}

uint32_t ctrl_rng_generate(uint8_t *out, uint32_t n, const uint8_t *add, uint32_t add_n)
{
	uint32_t i;

	rand_state = (rand_state ^ (uint32_t)uptime_us()) * 2654435761U;
	for (i = 0; i < add_n; i++)
		rand_state = (rand_state ^ add[i]) * 2654435761U;
	for (i = 0; i < n; i++) {
		rand_state = rand_state * 1664525U + 1013904223U;
		out[i] = (uint8_t)(rand_state >> 24);
	}
	return 1;
}

void ctrl_cl_heartbeat(void)
{
}

uint32_t own_radio_on(void)
{
	return h.on;
}

/* the OWN session commands are host_ctrl.c's (check_tbx_own.py); with
 * BTstack on the radio they refuse as ctrl_cmd.c does */
void own_cmd(const char *args)
{
	(void)args;
	log_bare(h.on ? "@@ERR own host" : "@@ERR args OWN");
}
