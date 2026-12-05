/*
 * ctrl_l2cap.c: the L2CAP test responder of plan 20 M5.1 (no BTstack), on
 * the classic link of ctrl_classic.c. Written from the Core Specification
 * (Vol 3 Part A: 3 the basic frame, 4 the signalling commands, 5 the
 * configuration options). Main context only: ctrl_classic.c hands every
 * frame over whole (reassembled from the ACL pieces) and cuts what we send.
 *
 *   signalling (CID 1, every command of a frame in turn)
 *     Information Request: extended features (type 2) none; fixed channels
 *       (type 3) the signalling channel only; any other type "not supported"
 *     Echo Request: Echo Response with the same data (l2ping)
 *     Connection Request: PSM 0x1001 accepted on our CID 0x0040 (one channel
 *       at a time: a second one gets "no resources"), every other PSM
 *       refused with 0x0002 (PSM not supported); after the accept our own
 *       Configuration Request (MTU 672) follows
 *     Configuration Request: accepted as it is (result 0, no options; its
 *       MTU option, if any, kept as the largest payload we may send);
 *       Configuration Response to ours: the channel is open when both are
 *       done
 *     Disconnection Request: answered, the channel gone
 *     Command Reject, the responses to nothing we asked: ignored; any other
 *       code: Command Reject "command not understood"
 *   the channel  data on CID 0x0040 goes back on the master's CID unchanged
 *     (a loopback for tools/bench/classic_loop.py); data on any other CID,
 *     or before the channel is open, is counted and dropped
 *
 * Reports: "@@OWNCL l2 t= dir=rx|tx cid=1 code= id= len= data=<the first 20
 * bytes>" for every signalling command both ways, "@@OWNCL data t= n=<data
 * frames so far> len= sent=<1 echoed, 0 dropped>" for the first 8 data
 * frames and every 100th, "@@OWNCL chan t= state=open|closed lcid= rcid=
 * mtu=" when the channel opens or closes.
 */
#include "platform.h"
#include "ctrl.h"

#if CTRL_OWN && !CTRL_HCI

#define UL(x) ((unsigned long)(x))
#define LCID            0x0040U		/* our CID of the loopback channel */
#define PSM_LOOP        0x1001U
#define SIG_CID         0x0001U
#define SIG_MAX         48U		/* the data of a signalling command we answer with */
#define DATA_LINES      8U

enum {
	SIG_REJECT = 0x01, SIG_CONN_REQ = 0x02, SIG_CONN_RSP = 0x03, SIG_CFG_REQ = 0x04,
	SIG_CFG_RSP = 0x05, SIG_DISC_REQ = 0x06, SIG_DISC_RSP = 0x07, SIG_ECHO_REQ = 0x08,
	SIG_ECHO_RSP = 0x09, SIG_INFO_REQ = 0x0A, SIG_INFO_RSP = 0x0B,
};

static struct {
	uint8_t chan;			/* a channel exists (connected) */
	uint8_t cfg_in, cfg_out;	/* we accepted the master's configuration; it ours */
	uint8_t next_id;		/* identifier of our next request */
	uint16_t rcid;			/* the master's CID */
	uint16_t rmtu;			/* its MTU: the largest payload we may send it */
	uint32_t ms;			/* of the frame being handled */
	struct ctrl_l2_stats st;
	uint8_t out[CTRL_CL_FRAME];	/* the frame being built */
} l2;

static void put16(uint8_t *b, uint32_t v)
{
	b[0] = (uint8_t)v;
	b[1] = (uint8_t)(v >> 8);
}

static uint32_t get16(const uint8_t *b)
{
	return (uint32_t)b[0] | (uint32_t)b[1] << 8;
}

static void hex_text(char *b, const uint8_t *d, uint32_t n)
{
	static const char hx[] = "0123456789abcdef";
	uint32_t i;

	for (i = 0; i < n; i++) {
		b[2 * i] = hx[d[i] >> 4];
		b[2 * i + 1] = hx[d[i] & 0xFU];
	}
	b[2 * n] = 0;
}

static void sig_line(const char *dir, uint32_t code, uint32_t id, const uint8_t *d, uint32_t n)
{
	char hex[41];

	hex_text(hex, d, n < 20U ? n : 20U);
	log_bare("@@OWNCL l2 t=%lu dir=%s cid=1 code=%02lx id=%lu len=%lu data=%s", UL(l2.ms), dir,
		 UL(code), UL(id), UL(n), hex);
}

static void chan_line(void)
{
	log_bare("@@OWNCL chan t=%lu state=%s lcid=%04lx rcid=%04lx mtu=%lu", UL(l2.ms),
		 l2.chan && l2.cfg_in && l2.cfg_out ? "open" : "closed", UL(LCID), UL(l2.rcid), UL(l2.rmtu));
}

/* one signalling command to the master, in a frame of its own */
static void sig_send(uint32_t code, uint32_t id, const uint8_t *d, uint32_t n)
{
	put16(l2.out, 4U + n);
	put16(l2.out + 2, SIG_CID);
	l2.out[4] = (uint8_t)code;
	l2.out[5] = (uint8_t)id;
	put16(l2.out + 6, n);
	memcpy(l2.out + 8, d, n);
	sig_line("tx", code, id, d, n);
	if (ctrl_cl_acl_put(l2.out, 8U + n))
		l2.st.sent++;
	else
		l2.st.drop++;
}

static void reject(uint32_t id)
{
	uint8_t r[2] = { 0, 0 };	/* command not understood */

	sig_send(SIG_REJECT, id, r, 2);
}

static void open_check(void)
{
	if (l2.chan && l2.cfg_in && l2.cfg_out && !l2.st.open) {
		l2.st.open = 1;
		chan_line();
	}
}

static void conn_req(uint32_t id, const uint8_t *d, uint32_t n)
{
	uint8_t r[8], cfg[8];
	uint32_t psm, scid, result;

	if (n < 4) {
		reject(id);
		return;
	}
	psm = get16(d);
	scid = get16(d + 2);
	result = psm != PSM_LOOP ? 0x0002U : l2.chan ? 0x0004U : 0;
	put16(r, result ? 0 : LCID);
	put16(r + 2, scid);
	put16(r + 4, result);
	put16(r + 6, 0);
	sig_send(SIG_CONN_RSP, id, r, 8);
	if (result) {
		l2.st.conn_refused++;
		return;
	}
	l2.st.conn_ok++;
	l2.chan = 1;
	l2.cfg_in = l2.cfg_out = 0;
	l2.st.open = 0;
	l2.rcid = (uint16_t)scid;
	l2.rmtu = CTRL_CL_MTU;
	put16(cfg, scid);		/* destination: the master's CID */
	put16(cfg + 2, 0);
	cfg[4] = 0x01;			/* MTU option */
	cfg[5] = 2;
	put16(cfg + 6, CTRL_CL_MTU);
	sig_send(SIG_CFG_REQ, l2.next_id, cfg, 8);
	l2.next_id = (uint8_t)(l2.next_id == 0xFFU ? 1U : l2.next_id + 1U);
}

static void cfg_req(uint32_t id, const uint8_t *d, uint32_t n)
{
	uint8_t r[6];
	uint32_t p, t, len;

	if (n < 4 || !l2.chan || get16(d) != LCID) {
		r[0] = 0x02;		/* invalid CID in request */
		r[1] = 0;
		put16(r + 2, n >= 2 ? get16(d) : 0);
		put16(r + 4, 0);
		sig_send(SIG_REJECT, id, r, 6);
		return;
	}
	for (p = 4; p + 2U <= n; p += 2U + len) {
		t = d[p] & 0x7FU;
		len = d[p + 1];
		if (p + 2U + len > n)
			break;
		if (t == 0x01 && len == 2)
			l2.rmtu = (uint16_t)get16(d + p + 2);
	}
	put16(r, l2.rcid);
	put16(r + 2, 0);
	put16(r + 4, 0);		/* success */
	sig_send(SIG_CFG_RSP, id, r, 6);
	l2.st.cfg++;
	l2.cfg_in = 1;
	open_check();
}

static void info_req(uint32_t id, const uint8_t *d, uint32_t n)
{
	uint8_t r[12];
	uint32_t type = n >= 2 ? get16(d) : 0;

	memset(r, 0, sizeof(r));
	put16(r, type);
	if (type == 2) {		/* extended features: none */
		sig_send(SIG_INFO_RSP, id, r, 8);
	} else if (type == 3) {		/* fixed channels: signalling only */
		r[4] = 0x02;
		sig_send(SIG_INFO_RSP, id, r, 12);
	} else {
		put16(r + 2, 1);	/* not supported */
		sig_send(SIG_INFO_RSP, id, r, 4);
	}
}

static void sig_cmd(uint32_t code, uint32_t id, const uint8_t *d, uint32_t n)
{
	uint8_t r[4];

	sig_line("rx", code, id, d, n);
	l2.st.sig++;
	switch (code) {
	case SIG_CONN_REQ:
		conn_req(id, d, n);
		return;
	case SIG_CFG_REQ:
		cfg_req(id, d, n);
		return;
	case SIG_CFG_RSP:
		if (n >= 6 && l2.chan && get16(d) == LCID && !get16(d + 4)) {
			l2.cfg_out = 1;
			open_check();
		}
		return;
	case SIG_DISC_REQ:
		if (n < 4) {
			reject(id);
			return;
		}
		memcpy(r, d, 4);
		sig_send(SIG_DISC_RSP, id, r, 4);
		if (l2.chan && get16(d) == LCID) {
			l2.chan = 0;
			l2.st.disc++;
			chan_line();
			l2.st.open = 0;
		}
		return;
	case SIG_ECHO_REQ:
		l2.st.echo_req++;
		sig_send(SIG_ECHO_RSP, id, d, n < CTRL_CL_FRAME - 8U ? n : CTRL_CL_FRAME - 8U);
		return;
	case SIG_INFO_REQ:
		info_req(id, d, n);
		return;
	case SIG_REJECT:
	case SIG_CONN_RSP:
	case SIG_DISC_RSP:
	case SIG_ECHO_RSP:
	case SIG_INFO_RSP:
		return;
	default:
		reject(id);
		return;
	}
}

static void data_frame(const uint8_t *b, uint32_t n)
{
	uint32_t ok = 0, len = n - 4U;

	if (l2.chan && l2.cfg_in && l2.cfg_out && len <= l2.rmtu) {
		memcpy(l2.out, b, n);
		put16(l2.out + 2, l2.rcid);
		ok = ctrl_cl_acl_put(l2.out, n);
	}
	l2.st.data++;
	if (ok)
		l2.st.data_bytes += len;
	else
		l2.st.drop++;
	if (l2.st.data <= DATA_LINES || l2.st.data % 100U == 0)
		log_bare("@@OWNCL data t=%lu n=%lu len=%lu sent=%lu", UL(l2.ms), UL(l2.st.data), UL(len),
			 UL(ok));
}

void ctrl_l2_frame(const uint8_t *b, uint32_t n, uint32_t ms)
{
	uint32_t cid = get16(b + 2), p, len;

	l2.ms = ms;
	l2.st.frames++;
	if (cid == SIG_CID) {
		for (p = 4; p + 4U <= n; p += 4U + len) {
			len = get16(b + p + 2);
			if (p + 4U + len > n) {
				l2.st.bad++;
				return;
			}
			sig_cmd(b[p], b[p + 1], b + p + 4, len);
		}
		return;
	}
	if (cid == LCID) {
		data_frame(b, n);
		return;
	}
	l2.st.bad++;			/* a CID we do not have */
}

void ctrl_l2_reset(void)
{
	memset(&l2.st, 0, sizeof(l2.st));
	l2.chan = l2.cfg_in = l2.cfg_out = 0;
	l2.next_id = 1;
	l2.rcid = 0;
	l2.rmtu = CTRL_CL_MTU;
}

void ctrl_l2_get(struct ctrl_l2_stats *s)
{
	*s = l2.st;
}
#endif
