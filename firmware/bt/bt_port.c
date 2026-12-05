/*
 * bt_port.c: BTstack's platform on this unit (Bluetooth stage 2, README
 * "Bluetooth stage 2", analysis/bt/07-stage2-plan.md sections 3.2, 3.3,
 * 3.5, 3.7, 3.8).
 *
 * Transport (hci_transport_t, synchronous: can_send_packet_now NULL, so
 * BTstack posts HCI_EVENT_TRANSPORT_PACKET_SENT itself, hci.c:909), on our
 * own controller's HCI layer (ctrl/ctrl_hci.c, bt/hci_link.h; plan 20
 * M4.2, README "BTstack on our controller"):
 *   every command goes to ctrl_hci_cmd, which answers it into the RX ring
 *   before it returns. A send it refuses (rc != 0) is answered here with a
 *   Command Status of status rc, so BTstack gets its command credit back
 *   instead of waiting forever (hci.c:8794 has already taken it); counted.
 *   ACL goes to ctrl_hci_acl, which copies the packet before it returns,
 *   so BTstack's buffer is free again at once; a refusal returns 1
 *   (BTstack logs it and drops the packet) with a Number Of Completed
 *   Packets for it.
 *   Up: the controller puts every event and ACL packet into the RX ring; a
 *   polled data source takes them out in main context into a buffer with
 *   HCI_INCOMING_PRE_BUFFER_SIZE bytes of room in front (hci.h:173) and
 *   hands them to BTstack. The port's own answers go into the same ring,
 *   so BTstack sees them after the send call returned and in order with
 *   the rest.
 *
 * Until plan 20 M8.4 the controller was the vendor's BBLib2 (2 queue
 * slots, answers from its process pass), and the port answered three
 * commands for it (a shim: 0x1002, 0x1003, 0x041B); our HCI layer answers
 * them itself, honestly.
 *
 * On the way up the port also counts Number_Of_Completed_Packets, keeps
 * the last non-zero command statuses, follows the links (Connection
 * Complete, LE Connection Complete, Role Change, Encryption Change,
 * Disconnection Complete; one log line each) and counts L2CAP echo
 * responses.
 *
 * Run loop: BTstack's embedded run loop with HAVE_EMBEDDED_TIME_MS
 * (hal_time_ms = uptime_ms); bt_port_run is one pass, called from the
 * main loop each pass and after each pass of the controller's process
 * timer (bt_hw_set_hook).
 * hal_cpu_enable_irqs_and_sleep does not sleep: our main loop has its own
 * WFI.
 *
 * Memory: malloc and free (BTstack is built with -Dmalloc=bt_malloc
 * -Dfree=bt_free) on a private heap from the global heap while the radio
 * is on. BTstack's initialised data (.bt_host_data) is copied again and
 * its .bss zeroed at every start (timebox.ld), so every bt on starts from
 * scratch even where a deinit function leaves state behind.
 *
 * Key region FLASH_KEYS_START (README "Flash map"): BTstack's TLV store
 * (platform/embedded/btstack_tlv_flash_bank.c) on two banks of 8 KiB
 * (bank 0 0xC18000, bank 1 0xC1A000), alignment 4. Reads through a one
 * page cache (the TLV reads entry headers one by one), writes with
 * flash_program_bytes, erases two sectors per bank (counted, and counted
 * apart when a link is up). Our own tags: BDAD and LEAD, the addresses
 * (6 bytes each, least significant byte first); LPHN, the last phone, and
 * LPH2, the last phone before it; UHST, the update host (the device that
 * last opened the update link). Each 6 bytes, least significant byte
 * first, written only when it changes. BTV0..BTV3 (plan 13): per LE bond
 * (BTstack's le_device_db index) the GATT database version the central
 * last saw, 4 bytes, written only when it changes. RSED (plan 20 M8.0):
 * the random generator's saved seed, 32 bytes,
 * replaced at each radio start (bt_host.c). BTstack's own: BTL and BTD (link
 * keys, LE bonds) and, since plan 13, BTC (att_server.c: the CCCD values of
 * a bonded LE central, written when it changes one).
 *
 * The update host gets no audio: its L2CAP Connection Requests for AVDTP
 * (PSM 0x19) and AVCTP (0x17) are refused on their way up. BTstack's
 * services take every request of their PSM and keep their handlers
 * private (avdtp.c, avrcp.c), so the port rewrites the PSM of such a
 * request to 0x0000, which no service has: BTstack's l2cap.c answers
 * "PSM not supported" itself and A2DP and AVRCP never see the request.
 *
 * Log: BTstack's log_error lines go to the log ring ("bt: BTstack ...");
 * with BT TRACE on, one short line per packet, at most 20 per second.
 *
 * The held command bookkeeping below was made for BBLib2; it follows our
 * classic commands too but never steps in: our HCI layer reports one free
 * command slot in every Command Status and Complete.
 */
#include "platform.h"
#include "drivers.h"
#include "bt_host.h"

#if BT
#include "hci_link.h"
#include "btstack_config.h"
#include "hci.h"
#include "hci_dump.h"
#include "hci_transport.h"
#include "btstack_memory.h"
#include "btstack_run_loop.h"
#include "btstack_run_loop_embedded.h"
#include "btstack_tlv.h"
#include "btstack_tlv_flash_bank.h"
#include "hal_flash_bank.h"
#include "hal_time_ms.h"
#include "hal_cpu.h"

#define UL(x) ((unsigned long)(x))
#define RX_PRE        HCI_INCOMING_PRE_BUFFER_SIZE
#define RX_MAX        (HCI_ACL_HEADER_SIZE + HCI_ACL_PAYLOAD_SIZE)	/* events are at most 257 */
#define RX_PER_POLL   8U		/* packets handed to BTstack per data source call */
#define REFUSED_LOGS  4U		/* refusals logged one by one, then only counted */
#define TRACE_PER_S   20U
#define KEY_BANK      (FLASH_KEYS_SIZE / 2U)
#define TAG_BDAD      0x42444144U	/* 'BDAD' */
#define TAG_LEAD      0x4C454144U	/* 'LEAD' */
#define TAG_LINK_KEY  0x42544C00U	/* 'BTL' + index, btstack_link_key_db_tlv.c */
#define TAG_LE_DB     0x42544400U	/* 'BTD' + index, le_device_db_tlv.c */
#define TAG_CCC       0x42544300U	/* 'BTC' + index, att_server.c: a bonded central's CCCD values */
#define CCC_TAGS      20U		/* att_server.c NVN_NUM_GATT_SERVER_CCC */
#define TAG_LAST      0x4C50484EU	/* 'LPHN': the bonded classic peer that last opened A2DP (stage 5 D7) */
#define TAG_LAST2     0x4C504832U	/* 'LPH2': the LPHN before the last change */
#define TAG_UHOST     0x55485354U	/* 'UHST': the update host (plan 11 R8) */
#define TAG_SEED      0x52534544U	/* 'RSED': the random generator's seed (plan 20 M8.0) */
#define TAG_GATT      0x42545600U	/* 'BTV' + index: the GATT database version a bonded LE central
					 * saw (plan 13, Service Changed) */
#define UHOST_LOG_MS  10000U		/* one refusal line per kind in this time */
#define HEAP_STRUCT   ((sizeof(struct heap) + HEAP_ALIGN - 1) & ~(uint32_t)(HEAP_ALIGN - 1))

void *bt_malloc(__SIZE_TYPE__ n);
void bt_free(void *p);
void abort(void);

static struct heap *bheap;		/* at the start of its allocation, NULL while off */
static struct bt_port_stats st;
static struct bt_link links[BT_PORT_LINKS];
static void (*up)(uint8_t type, uint8_t *p, uint16_t n);
static btstack_data_source_t rx_source;
static uint8_t rx[RX_PRE + RX_MAX];
static uint32_t running, in_run, dead, cpu_saved, trace_on, trace_win_ms, trace_n;

static btstack_tlv_flash_bank_t tlv;
static const btstack_tlv_t *tlv_impl;
static struct bt_key_stats ks;
static uint32_t cache[FLASH_PAGE / 4];	/* one page of the key region */
static uint32_t cache_addr, cache_ok;	/* the page cached, if cache_ok */
static uint32_t keys_broken;		/* 1: the store is not used until BT ERASEKEYS */

/* ---- BTstack's static data ---------------------------------------------------------- */

#ifndef BT_HOST
extern uint32_t __btdata_load[], __btdata_start[], __btdata_end[];
extern uint32_t __btbss_start[], __btbss_end[];

static void reset_statics(void)
{
	uint32_t *d;
	const uint32_t *s = __btdata_load;

	for (d = __btdata_start; d < __btdata_end; d++)
		*d = *s++;
	for (d = __btbss_start; d < __btbss_end; d++)
		*d = 0;
}
#else
static void reset_statics(void)
{
}
#endif

/* ---- malloc and free on the private heap ---------------------------------------------- */

void *bt_malloc(__SIZE_TYPE__ n)
{
	void *p = bheap ? heap_alloc(bheap, (uint32_t)n) : 0;

	if (bheap && bheap->used > st.heap_peak)
		st.heap_peak = bheap->used;
	if (!p)
		st.heap_fails++;
	return p;
}

void bt_free(void *p)
{
	if (bheap)
		heap_free(bheap, p);
}

/* hci_init calls it when its first malloc fails (cannot happen with the
 * heap just set up); BTstack's asserts are compiled out (no HAVE_ASSERT,
 * no ENABLE_BTSTACK_ASSERT). */
void abort(void)
{
	dead = 1;			/* bt_port_busy: the shutdown must not touch BTstack */
	log_printf("bt: BTstack abort (out of memory?): soft reset");
	bt_hw_stop();
	power_soft_reset();
}

/* ---- hal: time, CPU -------------------------------------------------------------------- */

uint32_t hal_time_ms(void)
{
	return uptime_ms();
}

void hal_cpu_disable_irqs(void)
{
	cpu_saved = crit_enter();
}

void hal_cpu_enable_irqs(void)
{
	crit_exit(cpu_saved);
}

/* our main loop does its own WFI (platform.c) */
void hal_cpu_enable_irqs_and_sleep(void)
{
	crit_exit(cpu_saved);
}

/* ---- log and trace (hci_dump) ----------------------------------------------------------- */

static const char *const hexd = "0123456789abcdef";

static void dump_packet(uint8_t type, uint8_t in, uint8_t *p, uint16_t n)
{
	static const char *const kinds[] = { "?", "cmd", "acl", "sco", "ev" };
	uint32_t now = uptime_ms(), i, k = 0, code;
	char hx[2 * 16 + 1];		/* an ACL packet to its signalling code and id */

	if (!trace_on)
		return;
	if (now - trace_win_ms >= 1000U) {
		trace_win_ms = now;
		trace_n = 0;
	}
	if (trace_n >= TRACE_PER_S) {
		st.trace_drops++;
		return;
	}
	trace_n++;
	for (i = 0; i < n && i < 16; i++) {
		hx[k++] = hexd[p[i] >> 4];
		hx[k++] = hexd[p[i] & 15];
	}
	hx[k] = 0;
	if (type == HCI_COMMAND_DATA_PACKET && n >= 2)
		code = (uint32_t)p[0] | (uint32_t)p[1] << 8;
	else if (type == HCI_EVENT_PACKET && n >= 1)
		code = p[0];
	else if (n >= 2)
		code = ((uint32_t)p[0] | (uint32_t)p[1] << 8) & 0xFFFU;
	else
		code = 0;
	log_printf("bt: %s %s %04lx len %u %s", in ? "rx" : "tx", type <= 4 ? kinds[type] : "?",
		   UL(code), (unsigned)n, hx);
}

#ifndef BT_HOST
/* BTstack's snprintf helpers (btstack_util.c; AVRCP's attribute values and
 * names since stage 5) need vsnprintf: ours, without floating point (the
 * host build has the C library's) */
int vsnprintf(char *b, size_t n, const char *fmt, va_list ap);
int vsnprintf(char *b, size_t n, const char *fmt, va_list ap)
{
	return fmt_vsnprintf(b, (uint32_t)n, fmt, ap);
}
#endif

static void dump_message(int level, const char *fmt, va_list ap)
{
	char b[128];

	(void)level;
	fmt_vsnprintf(b, sizeof(b), fmt, ap);
	log_printf("bt: BTstack %s", b);
}

static const hci_dump_t dump = {
	.reset = 0,
	.log_packet = dump_packet,
	.log_message = dump_message,
};

void bt_port_trace(uint32_t on)
{
	trace_on = on != 0;
}

uint32_t bt_port_tracing(void)
{
	return trace_on;
}

/* ---- links ----------------------------------------------------------------------------- */

static uint32_t rd16(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

static struct bt_link *link_find(uint32_t handle)
{
	uint32_t i;

	for (i = 0; i < BT_PORT_LINKS; i++)
		if (links[i].used && links[i].handle == handle)
			return &links[i];
	return 0;
}

static char *addr_str(char *b, const uint8_t *a)
{
	uint32_t i, k = 0;

	for (i = 0; i < 6; i++) {
		b[k++] = hexd[a[5 - i] >> 4];
		b[k++] = hexd[a[5 - i] & 15];
		b[k++] = i < 5 ? ':' : 0;
	}
	return b;
}

static void link_up(uint32_t handle, uint32_t le, uint32_t central, const uint8_t *peer)
{
	struct bt_link *l = link_find(handle);
	char a[18];
	uint32_t i;

	for (i = 0; !l && i < BT_PORT_LINKS; i++)
		if (!links[i].used)
			l = &links[i];
	if (!l) {
		log_printf("bt: link %04lx up, but %u links are known already", UL(handle),
			   BT_PORT_LINKS);
		return;
	}
	l->used = 1;
	l->handle = (uint16_t)handle;
	l->le = (uint8_t)le;
	l->central = (uint8_t)central;
	l->enc = 0;
	memcpy(l->peer, peer, 6);
	log_printf("bt: %s link %04lx up, peer %s, we are %s", le ? "LE" : "classic", UL(handle),
		   addr_str(a, peer), central ? "central" : "peripheral");
}

static uint32_t classic_downs;		/* classic links that went down (bt_host.c rescan) */

static void link_down(uint32_t handle, uint32_t reason)
{
	struct bt_link *l = link_find(handle);

	log_printf("bt: link %04lx down, reason %02lx%s", UL(handle), UL(reason),
		   l ? "" : " (not known)");
	if (l) {
		if (!l->le)
			classic_downs++;
		l->used = 0;
	}
}

uint32_t bt_port_echoes(void)
{
	return st.echo;
}

uint32_t bt_port_classic_downs(void)
{
	return classic_downs;
}

/* nz: the last BT_PORT_NZ non-zero command statuses */
static void nz_add(uint32_t op, uint32_t status)
{
	uint32_t i;

	st.nz++;
	if (st.nz_kept == BT_PORT_NZ) {
		for (i = 1; i < BT_PORT_NZ; i++) {
			st.nz_op[i - 1] = st.nz_op[i];
			st.nz_status[i - 1] = st.nz_status[i];
		}
		st.nz_kept--;
	}
	st.nz_op[st.nz_kept] = (uint16_t)op;
	st.nz_status[st.nz_kept] = (uint8_t)status;
	st.nz_kept++;
}

/* Commands BBLib2 keeps in its 2 slot queue after their Command Status until
 * their completion event. Measured for Authentication_Requested
 * (2026-11-13): its Command Status said 1 free slot, the Command Complete of
 * the next command (Link_Key_Request_Reply) 0, and no later event raised
 * the count again: BTstack honours the 0 (hci.c:3081) and never sent
 * Set_Connection_Encryption after the authentication, nor the Disconnect at
 * the BT CONNECT timeout. Inferred for the other three. When such a command
 * completes while BTstack was last told 0, the port hands BTstack what the
 * HCI specification provides for this, a Command Complete for opcode 0x0000
 * with one free slot, right after that completion event. */
static const uint16_t held_ops[4] = { 0x0405, 0x0411, 0x0413, 0x0406 };
static struct { uint16_t op, handle; uint8_t used, addr[6]; } held[4];
static uint8_t stalled;		/* the last command count BTstack got was 0 */
static uint8_t nop_due;		/* a held command completed while stalled */
/* The last ACL Connection Request (stage 5 D7: a page goes on while page
 * scan is on): the Connection Complete of its Accept is not the end of a
 * held Create_Connection, which ends only with a Connection Complete of
 * its own address (the page's result: success, page timeout, 02 after a
 * cancel, 0x0B after a collision) */
static uint8_t in_addr[6], in_seen;
/* a Role Change that came before its Connection Complete (a switch inside the
 * setup, plan 20 M5.4): the peer and our role then, for link_up */
static uint8_t rc_addr[6], rc_role, rc_seen;

static void held_add(uint32_t op, const uint8_t *p, int size)
{
	uint32_t i;

	for (i = 0; i < 4; i++)
		if (held_ops[i] == op)
			break;
	if (i == 4)
		return;
	for (i = 0; i < 4; i++)
		if (!held[i].used) {
			held[i].used = 1;
			held[i].op = (uint16_t)op;
			/* Create_Connection carries an address, the others a handle */
			held[i].handle = op != 0x0405 && size >= 5 ? (uint16_t)(rd16(p + 3) & 0xFFFU) : 0xFFFFU;
			if (op == 0x0405 && size >= 9)
				memcpy(held[i].addr, p + 3, 6);
			return;
		}
}

/* a completion (or a failed Command Status) for op: 1 if it was held;
 * handle 0xFFFF matches any */
static uint32_t held_done(uint32_t op, uint32_t handle)
{
	uint32_t i;

	for (i = 0; i < 4; i++)
		if (held[i].used && held[i].op == op &&
		    (handle == 0xFFFFU || held[i].handle == 0xFFFFU || held[i].handle == handle)) {
			held[i].used = 0;
			return 1;
		}
	return 0;
}

/* a Connection Complete for addr: the end of a held Create_Connection to it */
static uint32_t held_page_done(const uint8_t *addr)
{
	uint32_t i;

	for (i = 0; i < 4; i++)
		if (held[i].used && held[i].op == 0x0405 && !memcmp(held[i].addr, addr, 6)) {
			held[i].used = 0;
			return 1;
		}
	return 0;
}

static void held_freed(uint32_t freed)
{
	if (freed && stalled)
		nop_due = 1;
}

/* an event on its way up (p = code, length, parameters) */
static void look_event(const uint8_t *p, uint32_t n)
{
	struct bt_link *l;
	uint32_t i, h;

	if (n < 2)
		return;
	switch (p[0]) {
	case 0x0E:			/* Command Complete: ncmd, op, status */
		if (n >= 3)
			stalled = p[2] == 0;
		if (n >= 6 && p[5])
			nz_add(rd16(p + 3), p[5]);
		if (n >= 6 && !p[5] && rd16(p + 3) == 0x200AU)
			st.adv = st.adv_req;
		break;
	case 0x0F:			/* Command Status: status, ncmd, op */
		if (n >= 4)
			stalled = p[3] == 0;
		if (n >= 6 && p[2]) {
			nz_add(rd16(p + 4), p[2]);
			held_freed(held_done(rd16(p + 4), 0xFFFFU));	/* failed: never completes */
		}
		break;
	case 0x06:			/* Authentication Complete: status, handle */
		if (n >= 5)
			held_freed(held_done(0x0411, rd16(p + 3) & 0xFFFU));
		break;
	case 0x13:			/* Number_Of_Completed_Packets */
		st.nocp++;
		break;
	case 0x04:			/* Connection Request: addr, class, link type */
		if (n >= 12 && p[11] == 1) {
			memcpy(in_addr, p + 2, 6);
			in_seen = 1;
		}
		break;
	case 0x03:			/* Connection Complete: status, handle, addr, type */
		/* the Accept's (the peer paged us: we are peripheral) or our page's
		 * (we are central until a Role Change says otherwise) */
		h = n >= 13 && in_seen && !memcmp(p + 5, in_addr, 6);
		if (h)
			in_seen = 0;	/* the Accept's: a page to that address ends with its own */
		else if (n >= 11)
			held_freed(held_page_done(p + 5));
		if (n >= 13 && !p[2] && p[11] == 1) {
			i = !h;
			if (rc_seen && !memcmp(rc_addr, p + 5, 6))
				i = rc_role;	/* switched before the link was up */
			rc_seen = 0;
			link_up(rd16(p + 3) & 0xFFFU, 0, i, p + 5);
		}
		break;
	case 0x05:			/* Disconnection Complete: status, handle, reason */
		if (n >= 6) {
			h = rd16(p + 3) & 0xFFFU;
			i = held_done(0x0406, h);
			if (!p[2]) {	/* the link is gone: nothing of it completes any more */
				i |= held_done(0x0411, h);
				i |= held_done(0x0413, h);
			}
			held_freed(i);
		}
		if (n >= 6 && !p[2])
			link_down(rd16(p + 3) & 0xFFFU, p[5]);
		break;
	case 0x08:			/* Encryption Change: status, handle, on */
		if (n >= 5)
			held_freed(held_done(0x0413, rd16(p + 3) & 0xFFFU));
		if (n >= 6 && !p[2] && (l = link_find(rd16(p + 3) & 0xFFFU)) != 0)
			l->enc = p[5] != 0;
		break;
	case 0x12:			/* Role Change: status, addr, role */
		if (n >= 10 && !p[2]) {
			for (h = 0, i = 0; i < BT_PORT_LINKS; i++)
				if (links[i].used && !links[i].le && !memcmp(links[i].peer, p + 3, 6)) {
					links[i].central = p[9] == 0;
					h = 1;
				}
			if (!h) {	/* before its Connection Complete: for link_up */
				memcpy(rc_addr, p + 3, 6);
				rc_role = p[9] == 0;
				rc_seen = 1;
			}
		}
		break;
	case 0x3E:			/* LE Meta: (Enhanced) Connection Complete */
		if ((p[2] == 0x01 && n >= 21) || (p[2] == 0x0A && n >= 33))
			if (!p[3]) {
				link_up(rd16(p + 4) & 0xFFFU, 1, p[6] == 0, p + 8);
				st.adv = 0;	/* a connectable advertiser stops on a connection */
			}
		break;
	default:
		break;
	}
}

static struct { uint32_t n, log_ms, logged; } uh_refused[2];	/* A2DP, AVRCP */

/* the update host's AVDTP or AVCTP Connection Request (p: the command)
 * gets PSM 0x0000: BTstack answers "PSM not supported". The maintenance
 * helper (plan 14) refuses them from every device */
static void refuse_uhost(const struct bt_link *l, uint8_t *p)
{
	uint32_t psm = rd16(p + 4), k = psm == 0x17U, now = hal_time_ms();
	char a[18];

	if ((psm != 0x19U && psm != 0x17U) || (!MAINT && !bt_port_is_update_host(l->peer)))
		return;
	p[4] = p[5] = 0;
	uh_refused[k].n++;
	if (uh_refused[k].logged && now - uh_refused[k].log_ms < UHOST_LOG_MS)
		return;
	uh_refused[k].logged = 1;
	uh_refused[k].log_ms = now;
	log_printf("bt: %s: refused from %s %s (%lu so far)", k ? "avrcp" : "a2dp",
		   MAINT ? "(maintenance helper)" : "the update host", addr_str(a, l->peer),
		   UL(uh_refused[k].n));
}

/* an ACL packet on its way up: an L2CAP echo response on the classic
 * signalling channel (CID 1, code 0x09); Connection Requests (code 0x02)
 * of the update host refused. Only a whole PDU in one start packet is
 * looked at (signalling PDUs are short) */
static void look_acl(uint8_t *p, uint32_t n)
{
	const struct bt_link *l;
	uint32_t len, at;

	st.aclrx++;
	if (n >= 12 && (rd16(p) >> 12 & 3U) != 1U && rd16(p + 6) == 1 && p[8] == 0x09)
		st.echo++;		/* a first fragment only: a continuation's bytes are data */
	if (n < 12 || rd16(p + 6) != 1 || (rd16(p) >> 12 & 3U) == 1U ||
	    (l = link_find(rd16(p) & 0xFFFU)) == 0 || l->le)
		return;
	len = rd16(p + 4);
	if (len + 8U > n)
		return;
	for (at = 8; at + 4U <= len + 8U; at += 4U + rd16(p + at + 2)) {
		if (p[at] == 0x02 && rd16(p + at + 2) >= 4U && at + 8U <= len + 8U)
			refuse_uhost(l, p + at);
	}
}

/* ---- transport --------------------------------------------------------------------------- */

static void put_event(const uint8_t *e, uint32_t n)
{
	if (!bt_ring_put(HCI_LINK_UP_EVENT, e, n))
		log_printf("bt: RX ring full, answer %02x dropped", e[0]);
}

static int tr_send(uint8_t type, uint8_t *p, int size)
{
	uint32_t op, rc;
	uint8_t e[7];

	if (type == HCI_COMMAND_DATA_PACKET && size >= 3) {
		op = rd16(p);
		if (op == 0x200A && size >= 4)
			st.adv_req = p[3] != 0;
		st.cmds++;
		rc = (uint32_t)ctrl_hci_cmd(p, (uint32_t)size) & 0xFFU;
		if (rc == HCI_LINK_QUEUED)
			held_add(op, p, size);
		/* The Command Status below reports 1 free slot: our HCI layer
		 * has no queue (it reports 1 free slot in every answer) */
		if (rc != HCI_LINK_QUEUED) {
			if (st.refused++ < REFUSED_LOGS)
				log_printf("bt: controller refused command %04lx: %02lx", UL(op), UL(rc));
			e[0] = 0x0F;		/* Command Status: status, ncmd, op */
			e[1] = 4;
			e[2] = (uint8_t)rc;
			e[3] = 1;
			e[4] = (uint8_t)op;
			e[5] = (uint8_t)(op >> 8);
			put_event(e, 6);
		}
		return 0;
	}
	if (type == HCI_ACL_DATA_PACKET) {
		rc = (uint32_t)ctrl_hci_acl(p, (uint32_t)size) & 0xFFU;
		if (rc == HCI_LINK_QUEUED) {
			st.acltx++;
			return 0;
		}
		if (st.aclrefused++ < REFUSED_LOGS)
			log_printf("bt: controller refused ACL for %04lx: %02lx", UL(rd16(p) & 0xFFFU),
				   UL(rc));
		/* hci.c counted the packet before the send (hci.c:991) and on an
		 * error return frees the buffer but never gives the controller
		 * credit back: a Number_Of_Completed_Packets for it does */
		e[0] = 0x13;
		e[1] = 5;
		e[2] = 1;
		e[3] = p[0];
		e[4] = (uint8_t)(p[1] & 0x0F);
		e[5] = 1;
		e[6] = 0;
		put_event(e, 7);
		return 1;
	}
	return 1;			/* no SCO */
}

static void tr_init(const void *config)
{
	(void)config;
}

static int tr_open(void)
{
	return 0;
}

static int tr_close(void)
{
	return 0;
}

static void tr_register(void (*handler)(uint8_t type, uint8_t *p, uint16_t n))
{
	up = handler;
}

static const hci_transport_t transport = {
	.name = "own",
	.init = tr_init,
	.open = tr_open,
	.close = tr_close,
	.register_packet_handler = tr_register,
	.can_send_packet_now = 0,	/* synchronous */
	.send_packet = tr_send,
};

static void rx_process(btstack_data_source_t *ds, btstack_data_source_callback_type_t type)
{
	uint8_t *p = rx + RX_PRE;
	uint32_t i, n, t;

	(void)ds;
	(void)type;
	for (i = 0; i < RX_PER_POLL; i++) {
		n = bt_ring_get(&t, p, RX_MAX);
		if (!n)
			return;
		if (n > RX_MAX) {
			st.rx_long++;
			continue;
		}
		if (t == HCI_LINK_UP_EVENT)
			look_event(p, n);
		else if (t == HCI_LINK_UP_ACL)
			look_acl(p, n);
		else
			continue;
		/* the ring's H4 types are BTstack's packet types (4 event, 2 ACL) */
		if (up)
			up((uint8_t)t, p, (uint16_t)n);
		if (nop_due) {
			/* right after the completion event that freed the slot:
			 * Command Complete, 1 free slot, opcode 0x0000 (see held_ops) */
			static const uint8_t nop[5] = { 0x0E, 3, 1, 0x00, 0x00 };

			nop_due = 0;
			stalled = 0;
			if (st.nops++ < REFUSED_LOGS)
				log_printf("bt: the controller left 0 command slots; a held command completed, "
					   "BTstack told 1 is free (%lu)", UL(st.nops));
			memcpy(p, nop, sizeof(nop));
			if (up)
				up(HCI_EVENT_PACKET, p, sizeof(nop));
		}
	}
}

/* ---- start and stop ------------------------------------------------------------------------ */

uint32_t bt_port_open(uint32_t heap_bytes)
{
	void *mem;

	if (bheap)
		return 1;
	memset(&st, 0, sizeof(st));
	memset(held, 0, sizeof(held));
	stalled = nop_due = in_seen = 0;
	memset(links, 0, sizeof(links));
	mem = mem_alloc(HEAP_STRUCT + heap_bytes);
	if (!mem)
		return 0;
	bheap = mem;
	heap_init(bheap, (uint8_t *)mem + HEAP_STRUCT, heap_bytes);
	st.heap_size = heap_bytes;
	reset_statics();
	return 1;
}

void bt_port_hci_init(void)
{
	btstack_memory_init();
	btstack_run_loop_init(btstack_run_loop_embedded_get_instance());
	hci_dump_init(&dump);
	hci_init(&transport, 0);
	btstack_run_loop_set_data_source_handler(&rx_source, rx_process);
	btstack_run_loop_enable_data_source_callbacks(&rx_source, DATA_SOURCE_CALLBACK_POLL);
	btstack_run_loop_add_data_source(&rx_source);
	running = 1;
}

void bt_port_hci_deinit(void)
{
	running = 0;
	btstack_run_loop_remove_data_source(&rx_source);
	up = 0;
}

void bt_port_close(void)
{
	struct heap_stats hs;

	running = 0;
	up = 0;
	if (bheap) {
		heap_get_stats(bheap, &hs);
		st.heap_used = hs.used;
		mem_free(bheap);
		bheap = 0;
	}
	memset(links, 0, sizeof(links));
}

void bt_port_run(void)
{
	if (!running || in_run)
		return;
	in_run = 1;
	btstack_run_loop_embedded_execute_once();
	in_run = 0;
}

uint32_t bt_port_busy(void)
{
	return in_run || dead;
}

uint32_t bt_port_links(void)
{
	uint32_t i, n = 0;

	for (i = 0; i < BT_PORT_LINKS; i++)
		n += links[i].used;
	return n;
}

const struct bt_link *bt_port_link(uint32_t i)
{
	return i < BT_PORT_LINKS && links[i].used ? &links[i] : 0;
}

void bt_port_get_stats(struct bt_port_stats *s)
{
	struct heap_stats hs;

	if (bheap) {
		heap_get_stats(bheap, &hs);
		st.heap_used = hs.used;
	}
	*s = st;
}

/* ---- the key region: hal_flash_bank -------------------------------------------------------- */

static uint32_t bank_addr(int bank)
{
	return FLASH_KEYS_START + (bank ? KEY_BANK : 0U);
}

static void kb_flush(void)
{
	cache_ok = 0;
}

static uint32_t kb_size(void *c)
{
	(void)c;
	return KEY_BANK;
}

static uint32_t kb_align(void *c)
{
	(void)c;
	return 4;
}

static uint8_t opening;		/* inside btstack_tlv_flash_bank_init_instance */

/* a flash failure while the store is open, or while BTstack opens it: it is
 * not used again (BTstack would go on with a bank it believes written, or,
 * after a failed read inside the open, migrate or erase a good bank): from
 * here kb_read answers erased flash (every walk ends at once) and kb_write
 * and kb_erase refuse; bt_host.c stops the host from its timer, not from
 * inside the BTstack call that wrote */
static void key_failure(const char *what)
{
	ks.errors++;
	if ((tlv_impl || opening) && !keys_broken) {
		keys_broken = 1;
		log_printf("bt: key region %s failed: the store is not used until BT ERASEKEYS", what);
	}
}

static void erase_bank(int bank)
{
	uint32_t a = bank_addr(bank);

	kb_flush();
	if (flash_keys_erase(a) != FLASH_OK || flash_keys_erase(a + FLASH_SECTOR) != FLASH_OK)
		key_failure("erase");
	ks.erases++;
}

static void kb_erase(void *c, int bank)
{
	(void)c;
	if (keys_broken) {
		ks.errors++;
		return;
	}
	if (bt_port_links())
		ks.erasel++;
	erase_bank(bank);
}

/* read through the page cache; a failed read gives zeros (never taken as
 * erased flash, so nothing is written over it) and latches the store as
 * broken; once broken every read answers erased flash, so a walk over a
 * half written entry header (BTstack's iterator trusts the stored length)
 * ends at once instead of looping */
static void kb_read(void *c, int bank, uint32_t off, uint8_t *b, uint32_t n)
{
	const uint8_t *cb = (const uint8_t *)cache;
	uint32_t a = bank_addr(bank) + off, page, k;

	(void)c;
	if (keys_broken) {
		memset(b, 0xFF, n);
		return;
	}
	while (n) {
		page = a & ~(FLASH_PAGE - 1);
		if (!cache_ok || page != cache_addr) {
			if (!flash_read(page, cache, FLASH_PAGE)) {
				key_failure("read");
				kb_flush();
				memset(b, 0, n);
				return;
			}
			cache_addr = page;
			cache_ok = 1;
		}
		k = FLASH_PAGE - (a - page);
		if (k > n)
			k = n;
		memcpy(b, cb + (a - page), k);
		a += k;
		b += k;
		n -= k;
	}
}

static void kb_write(void *c, int bank, uint32_t off, const uint8_t *d, uint32_t n)
{
	(void)c;
	kb_flush();
	if (keys_broken) {		/* not one more write into a store that failed */
		ks.errors++;
		return;
	}
	ks.writes++;
	if (flash_program_bytes(bank_addr(bank) + off, d, n) != FLASH_OK)
		key_failure("write");
}

static const hal_flash_bank_t kb_hal = {
	.get_size = kb_size,
	.get_alignment = kb_align,
	.erase = kb_erase,
	.read = kb_read,
	.write = kb_write,
};

static uint32_t be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* The bank btstack_tlv_flash_bank_get_latest_bank picks (a valid header;
 * of two, the one whose epoch is one more than the other's), read without
 * the cache: 0 or 1; -1 no valid header (BTstack starts bank 0 afresh);
 * -2 two valid headers without a newer one (BTstack would erase bank 0);
 * -3 a read failed. */
static int latest_bank(void)
{
	uint8_t h0[8], h1[8];
	int v0, v1, e0, e1;

	if (!flash_read(bank_addr(0), h0, 8) || !flash_read(bank_addr(1), h1, 8))
		return -3;
	v0 = !memcmp(h0, "BTstack", 7);
	v1 = !memcmp(h1, "BTstack", 7);
	if (!v0 && !v1)
		return -1;
	if (v0 != v1)
		return v0 ? 0 : 1;
	e0 = h0[7] & 3;
	e1 = h1[7] & 3;
	if (e0 == ((e1 + 1) & 3))
		return 0;
	if (e1 == ((e0 + 1) & 3))
		return 1;
	return -2;
}

/* Walk a bank's entries as BTstack's tlv_iterator does (from offset 8, an
 * entry header of tag and length, both big endian, the next entry 4 byte
 * aligned after the value; the end at tag 0xFFFFFFFF or when a header no
 * longer fits), but with every length checked against the room left. A
 * header programmed only in part (a power cut) can hold a length such as
 * 0xFFFFFFF5..0xFFFFFFF8, whose 32 bit step is 0 in BTstack's iterator (an
 * endless loop at every open), or slightly smaller ones that jump back
 * into a cycle. 1 sane, 0 damaged, -1 a read failed. */
static int bank_sane(int bank, uint32_t *at)
{
	uint8_t e[8];
	uint32_t off = 8, len;

	while (off + 8U < KEY_BANK) {
		if (!flash_read(bank_addr(bank) + off, e, sizeof(e)))
			return -1;
		if (be32(e) == 0xFFFFFFFFU)
			return 1;
		len = be32(e + 4);
		*at = off;
		if (len > KEY_BANK - off - 8U)
			return 0;
		off += (8U + len + 3U) & ~3U;
	}
	return 1;
}

/* latch: damage stays refused until BT ERASEKEYS (or a reboot); a failed
 * read is tried again at the next start */
static uint32_t refuse(const char *why, int bank, uint32_t at, uint32_t latch)
{
	keys_broken = latch;
	tlv_impl = 0;
	kb_flush();
	log_printf("bt: key region not used: %s (bank %d, offset %lu); the radio stays off%s", why,
		   bank, UL(at), latch ? ", BT ERASEKEYS clears the region" : "");
	return 0;
}

uint32_t bt_port_keys_valid(void)
{
	int b = latest_bank();

	return b >= 0 || b == -2;
}

uint32_t bt_port_keys_open(void)
{
	uint32_t e0, w0, x0, touched, at = 0;
	int b, r;

	if (keys_broken)
		return 0;
	if (tlv_impl)
		return 1;
	b = latest_bank();
	if (b == -3)
		return refuse("a bank header read failed", b, 0, 0);
	if (b == -2)
		return refuse("both banks hold the same epoch", b, 0, 1);
	if (b >= 0 && (r = bank_sane(b, &at)) <= 0)
		return r < 0 ? refuse("a read failed", b, at, 0) :
			       refuse("an entry length runs past the bank", b, at, 1);
	e0 = ks.errors;
	w0 = ks.writes;
	x0 = ks.erases;
	opening = 1;
	tlv_impl = btstack_tlv_flash_bank_init_instance(&tlv, &kb_hal, 0);
	opening = 0;
	if (ks.errors != e0 || tlv.current_bank < 0) {
		/* nothing reached the flash (a read failed, then every write and
		 * erase was refused): tried again at the next start; otherwise
		 * refused until BT ERASEKEYS */
		touched = ks.writes != w0 || ks.erases != x0;
		return refuse(touched ? "flash errors while opening (or writing the first header)" :
					"a read failed while opening", tlv.current_bank, 0, touched);
	}
	return 1;
}

uint32_t bt_port_keys_broken(void)
{
	return keys_broken;
}

uint32_t bt_port_keys_erase_all(void)
{
	uint32_t a, n = 0;

	kb_flush();
	tlv_impl = 0;
	memset(&tlv, 0, sizeof(tlv));
	for (a = FLASH_KEYS_START; a < FLASH_KEYS_START + FLASH_KEYS_SIZE; a += FLASH_SECTOR)
		n += flash_keys_erase(a) == FLASH_OK;
	ks.erases += 2;
	keys_broken = n != FLASH_KEYS_SIZE / FLASH_SECTOR;
	if (keys_broken)
		ks.errors++;
	return n;
}

const void *bt_port_tlv(void)
{
	return tlv_impl;
}

void *bt_port_tlv_context(void)
{
	return &tlv;
}

uint32_t bt_port_get_addrs(uint8_t bd[6], uint8_t le[6])
{
	if (!tlv_impl || keys_broken)
		return 0;
	return tlv_impl->get_tag(&tlv, TAG_BDAD, bd, 6) == 6 &&
	       tlv_impl->get_tag(&tlv, TAG_LEAD, le, 6) == 6;
}

uint32_t bt_port_store_addrs(const uint8_t bd[6], const uint8_t le[6])
{
	uint8_t b[6], l[6];

	if (!tlv_impl || keys_broken || tlv_impl->store_tag(&tlv, TAG_BDAD, bd, 6) ||
	    tlv_impl->store_tag(&tlv, TAG_LEAD, le, 6) || keys_broken)
		return 0;
	return bt_port_get_addrs(b, l) && !memcmp(b, bd, 6) && !memcmp(l, le, 6);
}

uint32_t bt_port_get_seed(uint8_t s[32])
{
	if (!tlv_impl || keys_broken)
		return 0;
	return tlv_impl->get_tag(&tlv, TAG_SEED, s, 32) == 32;
}

uint32_t bt_port_store_seed(const uint8_t s[32])
{
	uint8_t b[32];

	if (!tlv_impl || keys_broken || tlv_impl->store_tag(&tlv, TAG_SEED, s, 32) || keys_broken)
		return 0;
	return bt_port_get_seed(b) && !memcmp(b, s, 32);
}

static uint32_t tags(uint32_t base, uint32_t n, uint32_t del)
{
	uint32_t i, k = 0;

	for (i = 0; tlv_impl && !keys_broken && i < n; i++)
		if (tlv_impl->get_tag(&tlv, base | i, 0, 0) > 0) {
			k++;
			if (del)
				tlv_impl->delete_tag(&tlv, base | i);
		}
	return k;
}

void bt_port_key_counts(uint32_t *classic, uint32_t *le)
{
	*classic = tags(TAG_LINK_KEY, NVM_NUM_LINK_KEYS, 0);
	*le = tags(TAG_LE_DB, NVM_NUM_DEVICE_DB_ENTRIES, 0);
}

/* btstack_link_key_db_tlv.c's entry (link_key_nvm_t, stored as it is in
 * RAM): u32 sequence number, bd_addr_t (most significant byte first), the
 * key, its type. The index of the entry of addr (least significant byte
 * first), or -1 */
static int key_index(const uint8_t addr[6])
{
	uint8_t e[28];
	uint32_t i, k;

	for (i = 0; tlv_impl && !keys_broken && i < NVM_NUM_LINK_KEYS; i++) {
		if (tlv_impl->get_tag(&tlv, TAG_LINK_KEY | i, e, sizeof(e)) < 10)
			continue;
		for (k = 0; k < 6 && addr[k] == e[4 + 5 - k]; k++)
			;
		if (k == 6)
			return (int)i;
	}
	return -1;
}

/* one of our 6 byte address tags; 1 stored */
static uint32_t get_addr_tag(uint32_t tag, uint8_t addr[6])
{
	return tlv_impl && !keys_broken && tlv_impl->get_tag(&tlv, tag, addr, 6) == 6;
}

uint32_t bt_port_update_host(uint8_t addr[6])
{
	return get_addr_tag(TAG_UHOST, addr);
}

uint32_t bt_port_is_update_host(const uint8_t addr[6])
{
	uint8_t e[6];

	return get_addr_tag(TAG_UHOST, e) && !memcmp(e, addr, 6);
}

uint32_t bt_port_last_peer(uint8_t addr[6])
{
	uint8_t e[28];
	uint32_t i, k, seq, best = 0, found = 0;

	/* the last one used, while its key is still stored */
	if (get_addr_tag(TAG_LAST, e) && key_index(e) >= 0 && !bt_port_is_update_host(e)) {
		memcpy(addr, e, 6);
		return 1;
	}
	for (i = 0; tlv_impl && !keys_broken && i < NVM_NUM_LINK_KEYS; i++) {
		if (tlv_impl->get_tag(&tlv, TAG_LINK_KEY | i, e, sizeof(e)) < 10)
			continue;
		memcpy(&seq, e, 4);
		if (found && seq <= best)
			continue;
		for (k = 0; k < 6; k++)
			e[k + 10] = e[4 + 5 - k];
		if (bt_port_is_update_host(e + 10))
			continue;
		best = seq;
		found = 1;
		memcpy(addr, e + 10, 6);
	}
	return found;
}

void bt_port_set_last_peer(const uint8_t addr[6])
{
	uint8_t e[6];
	uint32_t had;

	if (key_index(addr) < 0 || bt_port_is_update_host(addr))
		return;
	had = get_addr_tag(TAG_LAST, e);
	if (had && !memcmp(e, addr, 6))
		return;
	if (had)			/* the one before, should it turn out to be the update host */
		tlv_impl->store_tag(&tlv, TAG_LAST2, e, 6);
	tlv_impl->store_tag(&tlv, TAG_LAST, addr, 6);
}

uint32_t bt_port_set_update_host(const uint8_t addr[6])
{
	uint8_t e[6];

	if (!tlv_impl || keys_broken)
		return 0;
	/* it opened A2DP before its first update link: the phone before it.
	 * Checked at every link and before the tag is written, so a power cut
	 * in between leaves work the next update link does again */
	if (get_addr_tag(TAG_LAST, e) && !memcmp(e, addr, 6)) {
		if (get_addr_tag(TAG_LAST2, e) && memcmp(e, addr, 6))
			tlv_impl->store_tag(&tlv, TAG_LAST, e, 6);
		else
			tlv_impl->delete_tag(&tlv, TAG_LAST);
	}
	if (get_addr_tag(TAG_LAST2, e) && !memcmp(e, addr, 6))
		tlv_impl->delete_tag(&tlv, TAG_LAST2);
	if (bt_port_is_update_host(addr))
		return 0;
	tlv_impl->store_tag(&tlv, TAG_UHOST, addr, 6);
	return 1;
}

uint32_t bt_port_gatt_version(uint32_t i)
{
	uint32_t v;

	if (!tlv_impl || keys_broken ||
	    tlv_impl->get_tag(&tlv, TAG_GATT | i, (uint8_t *)&v, sizeof(v)) != (int)sizeof(v))
		return 0;
	return v;
}

void bt_port_set_gatt_version(uint32_t i, uint32_t v)
{
	if (tlv_impl && !keys_broken && bt_port_gatt_version(i) != v)
		tlv_impl->store_tag(&tlv, TAG_GATT | i, (const uint8_t *)&v, sizeof(v));
}

void bt_port_forget(uint32_t *classic, uint32_t *le)
{
	*classic = tags(TAG_LINK_KEY, NVM_NUM_LINK_KEYS, 1);
	*le = tags(TAG_LE_DB, NVM_NUM_DEVICE_DB_ENTRIES, 1);
	tags(TAG_CCC, CCC_TAGS, 1);	/* else a new bond at a freed index would get them */
	tags(TAG_GATT, NVM_NUM_DEVICE_DB_ENTRIES, 1);
	tags(TAG_LAST, 1, 1);
	tags(TAG_LAST2, 1, 1);
	tags(TAG_UHOST, 1, 1);
}

/* delete the tag when it holds addr (6 bytes, least significant byte first) */
static uint32_t del_if_addr(uint32_t tag, const uint8_t addr[6])
{
	uint8_t e[6];

	if (!get_addr_tag(tag, e) || memcmp(e, addr, 6))
		return 0;
	tlv_impl->delete_tag(&tlv, tag);
	return 1;
}

/* BT FORGET <addr>: one peer's bond. le_device_db_tlv.c's entry (le_device_db_entry_t):
 * u32 sequence number, int address type, bd_addr_t (most significant byte first, offset 8);
 * att_server.c's CCCD entry (persistent_ccc_entry_t, tag BTC + k): u32 sequence number,
 * u16 handle, u8 value, u8 device index (offset 7) */
void bt_port_forget_peer(const uint8_t addr[6], uint32_t *classic, uint32_t *le)
{
	uint8_t e[16];
	uint32_t i, k, j;
	int x;

	*classic = *le = 0;
	if (!tlv_impl || keys_broken)
		return;
	if ((x = key_index(addr)) >= 0) {
		tlv_impl->delete_tag(&tlv, TAG_LINK_KEY | (uint32_t)x);
		*classic = 1;
	}
	for (i = 0; !keys_broken && i < NVM_NUM_DEVICE_DB_ENTRIES; i++) {
		if (tlv_impl->get_tag(&tlv, TAG_LE_DB | i, e, sizeof(e)) < 14)
			continue;
		for (k = 0; k < 6 && addr[k] == e[8 + 5 - k]; k++)
			;
		if (k < 6)
			continue;
		tlv_impl->delete_tag(&tlv, TAG_LE_DB | i);
		tlv_impl->delete_tag(&tlv, TAG_GATT | i);
		for (j = 0; j < CCC_TAGS; j++)	/* else a new bond at a freed index would get them */
			if (tlv_impl->get_tag(&tlv, TAG_CCC | j, e, sizeof(e)) >= 8 && e[7] == i)
				tlv_impl->delete_tag(&tlv, TAG_CCC | j);
		(*le)++;
	}
	del_if_addr(TAG_LAST, addr);
	del_if_addr(TAG_LAST2, addr);
	del_if_addr(TAG_UHOST, addr);
}

static uint32_t bank_blank(int bank)
{
	uint8_t b[64];
	uint32_t off, i;

	for (off = 0; off < KEY_BANK; off += sizeof(b)) {
		kb_read(0, bank, off, b, sizeof(b));
		for (i = 0; i < sizeof(b); i++)
			if (b[i] != 0xFF)
				return 0;
	}
	return 1;
}

uint32_t bt_port_erase_ahead(void)
{
	int other;

	if (!tlv_impl || keys_broken || tlv.current_bank < 0)
		return 0;
	other = 1 - tlv.current_bank;
	if (bank_blank(other))
		return 0;
	erase_bank(other);
	ks.ahead++;
	log_printf("bt: key region bank %d erased ahead (%s)", other,
		   ks.errors ? "with flash errors" : "ok");
	return 1;
}

void bt_port_key_stats(struct bt_key_stats *s)
{
	ks.bank = tlv_impl ? tlv.current_bank : -1;
	ks.used = tlv_impl && tlv.current_bank >= 0 ? tlv.write_offset : 0;
	*s = ks;
}
#endif
