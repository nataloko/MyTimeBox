/*
 * bt_hci.c: the Bluetooth stage 1 host commands (README "Bluetooth stage
 * 1", analysis/bt/06-stage1-plan.md section 4), from cmd_handle in main
 * context ("@@TBX BT <args>"):
 *
 *   INIT    bt_hw_init: "@@BT init rc=1 ms= trim= c8= anaf=<before>-><after>
 *           heap= ver=" or "@@BT init rc=0 ms= step=<board|pulse|params|ana|
 *           heap|init>"; "@@ERR bt on" if it is on
 *   OFF     "@@BT off ms="; "@@ERR bt off" if it is off
 *   STATS   "@@BTSTATS on= irq= irqmax= proc= procmax= ring=<used>/<size>
 *           ringdrops= cb0= cb2= cb11= irqstk=<used>/<size> pending="
 *           (the last session while off; until plan 20 M8.4 also heap= and
 *           heappeak=, BBLib2's private heap)
 *   CMD <hex>  one HCI command: opcode (little endian), length, parameters,
 *           3..41 bytes, the length byte must match ("@@ERR args BT"). The
 *           send call's return is rc (00 queued, 0c refused, 07 full, 12
 *           length, f1 not initialised); queued commands complete in the
 *           background, from the process timer: at their Command Complete
 *           (0x0E) or Command Status (0x0F), or after 1000 ms (status none).
 *           Every packet the controller passed up meanwhile is printed
 *           ("@@BTEV <code, length, parameters>", "@@BTACL len= <first 16
 *           bytes>"), then "@@BTCMD op= rc= status=<hex|none> ms= events=".
 *           "@@ERR bt off", "@@ERR bt busy" while a CMD or PRESET runs.
 *   PRESET DISCOVERABLE | ADV  a fixed list of commands, one at a time as
 *           CMD: per command its events and "@@BTPRESET <name> op= rc=
 *           status=", at the end "@@BTPRESET <name> done ok= fail=" (ok =
 *           status 00)
 *
 *   PEEK ...  bt/bt_peek.c (also in CTRL=own builds), answered first
 *
 * Packets that arrive while no command runs stay in the ring and are
 * printed before the next command's. Every reply line is flushed before
 * the next one is built (as BTDUMP). Hex in replies is lowercase.
 *
 * Bluetooth stage 2 (README "Bluetooth stage 2"): this raw mode stays for
 * probes. While the host (bt_host.c) runs the radio, INIT, CMD and PRESET
 * answer "@@ERR bt host"; every other word goes to the host first
 * (bt_hci_set_host), and bt_stop runs the host's shutdown. The ADV preset
 * uses the LE address of the key region once bt_host_boot has set it.
 *
 * Arguments of %lu are cast to unsigned long: the same source runs on the
 * host (test/host_cmd.c with the fake of our HCI layer, test/host_hcictl.c).
 */
#include "platform.h"
#include "app.h"
#include "bt.h"

#if BT
#include "hci_link.h"
#include "bt_addr.h"

#define UL(x) ((unsigned long)(x))
#define CMD_TIMEOUT_US  1000000U
#define CMD_MAX         41U		/* bytes of a BT CMD (CMD_LINE_MAX 96) */
#define PKT_MAX         260U		/* an event: code, length, 255 bytes */

enum { IDLE, RUN_CMD, RUN_PRESET };

/* One command of a preset: parameters are data, zero padded to plen. */
struct bt_pre_cmd {
	uint16_t op;
	uint8_t plen, dlen;
	const uint8_t *data;
};

struct bt_preset {
	const char *name;
	const struct bt_pre_cmd *cmd;
	uint32_t n;
};

static struct {
	uint32_t mode;			/* IDLE, RUN_CMD, RUN_PRESET */
	uint32_t waiting;		/* queued, its Command Complete / Status not seen */
	uint32_t op, rc;
	int32_t status;			/* -1: none */
	uint64_t t0;
	uint32_t events;
	const struct bt_preset *pre;
	uint32_t step, ok, fail;
} q;

static int (*host_cmd)(const char *args);
static void (*host_stop)(const char *why);
static uint8_t le_addr[6];		/* bt_hci_set_le_addr */
static uint32_t have_le_addr;

/* ---- the presets (plan section 4; D2: name TimeBox-Dev, CoD 0x240414) ----- */

static const uint8_t bt_pre_name[11] = { 'T', 'i', 'm', 'e', 'B', 'o', 'x', '-', 'D', 'e', 'v' };
static const uint8_t bt_pre_cod[3] = { 0x14, 0x04, 0x24 };
static const uint8_t bt_pre_v0[1] = { 0 };
static const uint8_t bt_pre_v1[1] = { 1 };
static const uint8_t bt_pre_v2[1] = { 2 };
static const uint8_t bt_pre_v3[1] = { 3 };
static const uint8_t bt_pre_inq_act[4] = { 0x00, 0x04, 0x12, 0x00 };	/* 0x0400, 0x0012 */
static const uint8_t bt_pre_page_act[4] = { 0x00, 0x02, 0x12, 0x00 };	/* 0x0200, 0x0012 */
/* FEC 0, then the EIR: complete local name */
static const uint8_t bt_pre_eir[14] = {
	0x00, 12, 0x09, 'T', 'i', 'm', 'e', 'B', 'o', 'x', '-', 'D', 'e', 'v',
};
static const uint8_t bt_pre_evmask[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F };
static const uint8_t bt_pre_le_host[2] = { 1, 0 };
static const uint8_t bt_pre_le_addr[6] = { BT_LE_ADDR_LSB_FIRST };
/* interval min, max 0x0190, ADV_IND, own address random, peer 0 and zero
 * address, channels 37..39, no filter */
static const uint8_t bt_pre_adv_par[15] = {
	0x90, 0x01, 0x90, 0x01, 0x00, 0x01, 0x00, 0, 0, 0, 0, 0, 0, 0x07, 0x00,
};
/* data length 16, then flags 0x06 and the complete local name */
static const uint8_t bt_pre_adv_data[17] = {
	16, 0x02, 0x01, 0x06, 12, 0x09, 'T', 'i', 'm', 'e', 'B', 'o', 'x', '-', 'D', 'e', 'v',
};

static const struct bt_pre_cmd pre_disc[] = {
	{ 0x0C13, 248, sizeof(bt_pre_name), bt_pre_name },	/* Write_Local_Name */
	{ 0x0C24, 3, sizeof(bt_pre_cod), bt_pre_cod },		/* Write_Class_Of_Device */
	{ 0x0C56, 1, 1, bt_pre_v1 },				/* Write_Simple_Pairing_Mode */
	{ 0x0C45, 1, 1, bt_pre_v2 },				/* Write_Inquiry_Mode */
	{ 0x0C43, 1, 1, bt_pre_v1 },				/* Write_Inquiry_Scan_Type */
	{ 0x0C1E, 4, 4, bt_pre_inq_act },			/* Write_Inquiry_Scan_Activity */
	{ 0x0C47, 1, 1, bt_pre_v0 },				/* Write_Page_Scan_Type */
	{ 0x0C1C, 4, 4, bt_pre_page_act },			/* Write_Page_Scan_Activity */
	{ 0x0C52, 241, sizeof(bt_pre_eir), bt_pre_eir },	/* Write_Extended_Inquiry_Response */
	{ 0x0C1A, 1, 1, bt_pre_v3 },				/* Write_Scan_Enable */
};

static const struct bt_pre_cmd pre_adv[] = {
	{ 0x0C01, 8, 8, bt_pre_evmask },			/* Set_Event_Mask */
	{ 0x0C6D, 2, 2, bt_pre_le_host },			/* Write_LE_Host_Supported */
	{ 0x2005, 6, 6, bt_pre_le_addr },			/* LE_Set_Random_Address */
	{ 0x2006, 15, 15, bt_pre_adv_par },			/* LE_Set_Advertising_Parameters */
	{ 0x2008, 32, sizeof(bt_pre_adv_data), bt_pre_adv_data },	/* LE_Set_Advertising_Data */
	{ 0x200A, 1, 1, bt_pre_v1 },				/* LE_Set_Advertise_Enable */
};

static const struct bt_preset presets[] = {
	{ "discoverable", pre_disc, sizeof(pre_disc) / sizeof(pre_disc[0]) },
	{ "adv", pre_adv, sizeof(pre_adv) / sizeof(pre_adv[0]) },
};

/* ---- output -------------------------------------------------------------------- */

static void hex_out(const uint8_t *p, uint32_t n)
{
	static const char digits[] = "0123456789abcdef";
	char b[64];
	uint32_t i, k = 0;

	for (i = 0; i < n; i++) {
		b[k++] = digits[p[i] >> 4];
		b[k++] = digits[p[i] & 15];
		if (k == sizeof(b)) {
			log_raw(b, k);
			k = 0;
		}
	}
	if (k)
		log_raw(b, k);
}

/* one packet from the ring, if any; matches the command in flight */
static uint32_t print_one(void)
{
	uint8_t p[PKT_MAX];
	uint32_t type, n, op, k;
	char h[24];

	n = bt_ring_get(&type, p, sizeof(p));
	if (!n)
		return 0;
	q.events++;
	if (type == HCI_LINK_UP_EVENT) {
		log_raw("@@BTEV ", 7);
		hex_out(p, n < sizeof(p) ? n : sizeof(p));
		log_raw("\n", 1);
	} else {
		k = (uint32_t)fmt_snprintf(h, sizeof(h), "@@BTACL len=%lu ", UL(n));
		log_raw(h, k);
		hex_out(p, n < 16 ? n : 16);
		log_raw("\n", 1);
	}
	log_flush();
	if (q.waiting && type == HCI_LINK_UP_EVENT && n >= 6) {
		if (p[0] == 0x0E) {		/* code, len, ncmd, op lo, op hi, status */
			op = (uint32_t)p[3] | (uint32_t)p[4] << 8;
			if (op == q.op) {
				q.status = p[5];
				q.waiting = 0;
			}
		} else if (p[0] == 0x0F) {	/* code, len, status, ncmd, op lo, op hi */
			op = (uint32_t)p[4] | (uint32_t)p[5] << 8;
			if (op == q.op) {
				q.status = p[2];
				q.waiting = 0;
			}
		}
	}
	return 1;
}

/* every packet in the ring, or up to the reply of the command in flight */
static void drain(void)
{
	uint32_t w = q.waiting;

	while (print_one())
		if (w && !q.waiting)
			break;
}

/* ---- commands in flight ------------------------------------------------------- */

static void send(const uint8_t *p, uint32_t n)
{
	q.waiting = 0;
	drain();			/* what arrived since the last command */
	q.op = (uint32_t)p[0] | (uint32_t)p[1] << 8;
	q.status = -1;
	q.t0 = uptime_us();
	q.rc = (uint32_t)ctrl_hci_cmd(p, n) & 0xFFU;
	if (q.rc == HCI_LINK_QUEUED)
		q.waiting = 1;
	else
		drain();		/* an event the refusal produced (before Reset) */
}

static void send_step(void)
{
	const struct bt_pre_cmd *c = &q.pre->cmd[q.step];
	uint8_t b[3 + 255];
	uint32_t i;

	b[0] = (uint8_t)c->op;
	b[1] = (uint8_t)(c->op >> 8);
	b[2] = c->plen;
	for (i = 0; i < c->plen; i++)
		b[3 + i] = i < c->dlen ? c->data[i] : 0;
	if (c->data == bt_pre_le_addr && have_le_addr)
		memcpy(b + 3, le_addr, sizeof(le_addr));
	send(b, 3U + c->plen);
}

static void report(void)
{
	char st[8];

	if (q.status < 0)
		fmt_snprintf(st, sizeof(st), "none");
	else
		fmt_snprintf(st, sizeof(st), "%02lx", UL(q.status));
	if (q.mode == RUN_CMD) {
		log_bare("@@BTCMD op=%04lx rc=%02lx status=%s ms=%lu events=%lu", UL(q.op),
			 UL(q.rc), st, UL((uptime_us() - q.t0) / 1000U), UL(q.events));
		log_flush();
		q.mode = IDLE;
		return;
	}
	log_bare("@@BTPRESET %s op=%04lx rc=%02lx status=%s", q.pre->name, UL(q.op), UL(q.rc),
		 st);
	log_flush();
	if (q.status == 0)
		q.ok++;
	else
		q.fail++;
}

/* Run the command in flight, and a preset's next ones, as far as they go
 * now; stop: end a command that still waits (radio going off). */
static void advance(uint32_t stop)
{
	while (q.mode != IDLE) {
		if (q.waiting) {
			drain();
			if (q.waiting && !stop && uptime_us() - q.t0 < CMD_TIMEOUT_US)
				return;
			q.waiting = 0;
		}
		report();
		if (q.mode != RUN_PRESET)
			continue;
		if (++q.step < q.pre->n && !stop) {
			send_step();
			continue;
		}
		log_bare("@@BTPRESET %s done ok=%lu fail=%lu", q.pre->name, UL(q.ok), UL(q.fail));
		log_flush();
		q.mode = IDLE;
	}
}

void bt_hci_poll(void)
{
	advance(0);
}

/* ---- the BT command words ------------------------------------------------------- */

static int word(const char **s, const char *w)
{
	const char *p = *s;

	while (*w && *p == *w) {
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

static int hexdigit(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* <hex>: 3..CMD_MAX bytes, nothing after it, length byte = bytes - 3 */
static uint32_t parse_hex(const char *s, uint8_t *b)
{
	uint32_t n = 0;
	int hi, lo;

	while (*s && *s != ' ') {
		hi = hexdigit(s[0]);
		lo = hi < 0 ? -1 : hexdigit(s[1]);
		if (lo < 0 || n >= CMD_MAX)
			return 0;
		b[n++] = (uint8_t)(hi << 4 | lo);
		s += 2;
	}
	if (*s || n < 3 || b[2] != n - 3)
		return 0;
	return n;
}

static const char *const step_names[] = {
	"ok", "board", "pulse", "params", "ana", "heap", "init",
};

static void do_init(void)
{
	struct bt_init_info r;
	char ver[40];
	uint32_t i;

	if (bt_radio_on()) {
		log_bare(bt_hw_hosted() ? "@@ERR bt host" : "@@ERR bt on");
		return;
	}
	if (!bt_hw_init(&r)) {
		log_bare("@@BT init rc=0 ms=%lu step=%s", UL(r.ms),
			 step_names[r.step < sizeof(step_names) / sizeof(step_names[0]) ? r.step : 0]);
		return;
	}
	for (i = 0; i + 1 < sizeof(ver) && r.version && r.version[i]; i++)
		ver[i] = r.version[i] == ' ' ? '_' : r.version[i];
	ver[i] = 0;
	log_bare("@@BT init rc=1 ms=%lu trim=%04lx c8=%08lx anaf=%04lx->%04lx heap=%lu ver=%s",
		 UL(r.ms), UL(r.trim), UL(r.c8), UL(r.anaf_before), UL(r.anaf_after), UL(r.heap),
		 ver);
}

static void do_stats(void)
{
	struct bt_stats s;

	bt_get_stats(&s);
	log_bare("@@BTSTATS on=%lu irq=%lu irqmax=%lu proc=%lu procmax=%lu "
		 "ring=%lu/%lu ringdrops=%lu cb0=%lu cb2=%lu cb11=%lu "
		 "irqstk=%lu/%lu pending=%lu criterr=%lu", UL(bt_radio_on()), UL(s.irq), UL(s.irq_max_us),
		 UL(s.proc), UL(s.proc_max_us), UL(s.ring_used), UL(BT_RING_BYTES), UL(s.ring_drops), UL(s.cb0),
		 UL(s.cb2), UL(s.cb11), UL(stack_irq_used()), UL(stack_irq_size()),
		 UL(q.mode != IDLE), UL(s.crit_errors));
}

void bt_hci_set_host(int (*cmd)(const char *args), void (*stop)(const char *why))
{
	host_cmd = cmd;
	host_stop = stop;
}

void bt_hci_set_le_addr(const uint8_t le[6])
{
	memcpy(le_addr, le, sizeof(le_addr));
	have_le_addr = 1;
}

void bt_stop(const char *why)
{
	if (host_stop) {
		host_stop(why);		/* the host's shutdown, or nothing if it does not run */
		if (bt_hw_hosted())
			return;
	}
	if (!bt_radio_on())
		return;
	advance(1);
	drain();
	bt_hw_stop();
	log_printf("bt: radio off (%s)", why);
}

void bt_cmd(const char *args)
{
	uint8_t b[CMD_MAX];
	const char *s;
	uint64_t t0;
	uint32_t n, i;

	if (bt_peek_cmd(args))
		return;
	if (host_cmd && host_cmd(args))
		return;
	if ((s = args, word(&s, "INIT")) && !*s) {
		do_init();
	} else if ((s = args, word(&s, "OFF")) && !*s) {
		if (!bt_radio_on()) {
			log_bare("@@ERR bt off");
			return;
		}
		t0 = uptime_us();
		bt_stop("host command");
		log_bare("@@BT off ms=%lu", UL((uptime_us() - t0) / 1000U));
	} else if ((s = args, word(&s, "STATS")) && !*s) {
		do_stats();
	} else if (s = args, word(&s, "CMD")) {
		n = parse_hex(s, b);
		if (!n)
			log_bare("@@ERR args BT");
		else if (!bt_radio_on())
			log_bare("@@ERR bt off");
		else if (bt_hw_hosted())
			log_bare("@@ERR bt host");
		else if (q.mode != IDLE)
			log_bare("@@ERR bt busy");
		else {
			q.mode = RUN_CMD;
			q.events = 0;
			send(b, n);
			advance(0);
		}
	} else if (s = args, word(&s, "PRESET")) {
		for (i = 0; i < sizeof(presets) / sizeof(presets[0]); i++) {
			const char *w = s, *p = presets[i].name;

			while (*p && (*w == *p || *w == *p - 'a' + 'A')) {
				w++;
				p++;
			}
			if (!*p && !*w)
				break;
		}
		if (i == sizeof(presets) / sizeof(presets[0]))
			log_bare("@@ERR args BT");
		else if (!bt_radio_on())
			log_bare("@@ERR bt off");
		else if (bt_hw_hosted())
			log_bare("@@ERR bt host");
		else if (q.mode != IDLE)
			log_bare("@@ERR bt busy");
		else {
			q.mode = RUN_PRESET;
			q.pre = &presets[i];
			q.step = q.ok = q.fail = 0;
			q.events = 0;
			send_step();
			advance(0);
		}
	} else {
		log_bare("@@ERR args BT");
	}
}
#endif
