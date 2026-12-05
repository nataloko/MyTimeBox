/*
 * ctrl_cmd.c: the "@@TBX OWN ..." commands of our own controller (plan 20
 * M2, README "Own controller (plan 20 M2)"; scanning M3), from cmd_handle in
 * main context. One "@@..." reply line each, "@@ERR ..." for a refusal:
 *
 *   START [skip=<ID,ID,...>]  bring up (ctrl_hw.c, one log line per phase) and
 *           a new random static address: "@@OWN start rc=1 ms= trim= c8=
 *           anaf=<before>-><after> adpll=<RF 0x66 at the first poll> tries=
 *           tab=<the 11 ADPLL table values> addr= skip=<IDs|->" or "@@OWN start
 *           rc=0 ms= step=<irq|board|ana|clock|adpll|timer> skip=<IDs|->" (radio
 *           off again); "@@ERR own on". skip= (ablation, ctrl.h): the listed
 *           recipe rows are left out of the bring up and of the following ADV
 *           and SCAN of the session, until STOP; an unknown or not skippable ID:
 *           "@@ERR own skip <ID>" before the hardware is touched
 *   STEPS   the skippable rows, one "@@OWNSTEP id= step= what=<text>" line
 *           each, then "@@OWN steps n=<count>"
 *   ADV <ms> [2|3|conn]  advertise every ms (100..10000) plus 0..10 ms, type
 *           value 3 (default) or 2, or connectable (conn: ADV_IND, type value 0,
 *           plan 20 M4.1): "@@OWN adv rc=1 interval= ticks= type= addr= conn=",
 *           "@@OWN adv rc=0 step=clock" (radio off); "@@ERR own off",
 *           "@@ERR own adv" (already advertising), "@@ERR own scan"
 *           (scanning), "@@ERR own link" (a link is up), "@@ERR args OWN".
 *           With conn, the first good CONNECT_IND sets a link up and ends the
 *           advertising (ctrl_link.c); then, from a 20 ms timer, one line per
 *           report: "@@OWNCONN up t=<ms since ADV> peer= pt=<TxAdd> interval=
 *           latency= timeout= win= offset= hop= sca= chans=", "@@OWNCONN down
 *           t= reason=<error code, hex> why=<peer|local|sup_hw|sup_sw|est|
 *           instant|widen|plan|mic> events= anchors= missed= rx= tx= procs=",
 *           "@@OWNCONN refused t= field=<the CONNECT_IND field out of range>",
 *           "@@OWNLL t= ev=<event counter: the event it came in, for tx the
 *           one after the last heard, when it goes out> dir=<rx|tx> pdu=<LL
 *           control PDU, hex>", "@@OWNDATA t= ev= llid= len= data=<the first 16
 *           bytes>".
 *           After the link ends, ADV may be sent again
 *   DISCONNECT  LL_TERMINATE_IND (reason 0x13) to the central; the link ends
 *           when it is acknowledged (or after the supervision timeout), reason
 *           0x16: "@@OWN disconnect rc=1"; "@@ERR own off", "@@ERR own nolink".
 *           A classic link (M5.1): LMP_detach 0x13, the link ends when it is
 *           acknowledged (or after 2 s), reason 0x16
 *   SCAN <window ms> <interval ms> [addr=<aa:bb:cc:dd:ee:ff>|name=<text>]
 *           passive scan (M3; window 10..1000, interval window..10000):
 *           "@@OWN scan rc=1 window= interval= wticks= iticks= addr=<ScanA>
 *           filter=<-|addr=..|name=..>", "@@OWN scan rc=0 step=clock" (radio
 *           off) or "step=timer"; "@@ERR own off", "@@ERR own adv"
 *           (advertising), "@@ERR own scan" (already scanning), "@@ERR own
 *           nomem" (no heap for the packet ring, which the scan holds until
 *           its stop: M8.2), "@@ERR args OWN". Then one line per received
 *           packet that passes the filter,
 *           from a 20 ms timer: "@@OWNRX t=<ms since the scan setup> type=<PDU
 *           type> at=<TxAdd: 0 public, 1 random> addr=<AdvA> rssi=<dBm>
 *           data=<hex>". Without a filter each address at most once per
 *           second; with addr= or name= (a Complete or Shortened Local Name
 *           that starts with the text) every matching packet; the others are
 *           counted as filtered
 *   STOP    "@@OWN stop ms= irq= refills= events= received= reported="; "@@ERR
 *           own off"
 *   STATUS  "@@OWNSCAN scan= window= interval= filter= received= bad= dropped=
 *           filtered= reported= types=<counts of PDU types 0..7, then 8..15>",
 *           "@@OWNLINK conn=<connectable advertising on> up=<link up> links=
 *           refused= peer= pt= interval= latency= timeout= win= offset= hop= sca=
 *           chans= ev=<next event counter> events= anchors= missed= skipped=
 *           trunc= stray= rx= rxctrl= rxdata= rxbad= rxdrop= tx= procs= maxtx=
 *           maxrx= a84= a88= lost= reason=<hex|-> why=<word|-> enc=<enum ctrl_enc>
 *           encs=<encryption starts> mic=<0x4F0154 bit 4 seen>" (the current or
 *           the last link), then "@@OWNSTATUS on= adv= interval= type= addr= up= left= clk= rd=
 *           wr= lead= irq= irqmax= timer= ring= le= lec= seq= none= refills=
 *           late= events= st160= st164= st154= st178= irqstk=<used>/<size>
 *           slot= st142= stop=
 *           skip=<IDs|->" (the counters of the last session while off; clk, rd,
 *           wr and lead are read from the hardware, "-" while off; events are
 *           scan windows while scanning; skip: the set in force, "-" none).
 *           In the CTRL=own build "@@OWNCLASSIC state=<off|scan|up|done>
 *           runs= disc= addr= up= links= inq= refused= peer= lt= cod= clkofs=
 *           rx= rxempty= rxbad= rxlong= held= tx= txbytes= lmprx= lmptx=
 *           lmpbad= bit0= pico= shifts= limit= supto= tpoll= setup= framesin=
 *           framesout= drop= rabad= evlost= l2= sig= conn= refusedpsm= cfg=
 *           open= echoreq= echoed= bytes= reason= why= afh=<AFH maps taken>
 *           afhn=<N in use, 0 off>" comes before
 *           @@OWNSTATUS (the current or the last classic run)
 *   MISSES  the missed anchors of the current or last link (plan 20 M4.2,
 *           ctrl_link.c keeps the last 32): up to four lines "@@OWNMISS
 *           <ev>:<ch>:<ms> ..." of eight each (event counter, data channel,
 *           milliseconds from the anchor heard before it), oldest first, then
 *           "@@OWNMISSES n=<misses since the link setup> kept=<listed>
 *           chans=<different channels among them>": misses on a few channels
 *           point to interference, misses spread over all of them to timing
 *
 *   CLASSIC <seconds> [disc]  classic Bluetooth without a host (plan 20 M5.1,
 *           ctrl_classic.c; CTRL=own only): page scan, with disc also
 *           inquiry scan with the EIR (name "TimeBox-Own", class of device
 *           0x240414), for 1..900 s or, once a master has paged us, until
 *           that link ends; scanning does not restart. Its BD_ADDR is the
 *           classic test address made at START (never the unit's own):
 *           "@@OWN classic rc=1 seconds= disc= addr=<BD_ADDR> name=TimeBox-Own
 *           cod=240414", "@@OWN classic rc=0 step=clock" (radio off);
 *           "@@ERR own off", "@@ERR own classic" (classic on already),
 *           "@@ERR own scan" (LE scanning), "@@ERR own link" (an LE link or
 *           connectable advertising: not together with classic in M5.1),
 *           "@@ERR own nomem", "@@ERR args OWN". Non connectable ADV may run
 *           at the same time (either order). Then, from the 20 ms timer:
 *           "@@OWNCL up t=<ms since CLASSIC> peer=<the master's BD_ADDR>
 *           lt=<LT_ADDR> p=<piconet> sr= psm=<page scan mode> cod= clk=<the
 *           master's clock from the FHS> clkofs=<0x4F12CA> flags=<0x4F12C8>",
 *           "@@OWNCL lmp t= dir=<rx|tx> op=<opcode, decimal; escape/extended
 *           for 127> tid= pdu=<hex>", "@@OWNCL setup t= supto=<slots>
 *           limit=<counts>" (setup complete both ways), "@@OWNCL supto t=
 *           slots= limit=" (LMP_supervision_timeout), "@@OWNCL l2 t= dir=
 *           cid=1 code= id= len= data=" (L2CAP signalling), "@@OWNCL chan t=
 *           state=<open|closed> lcid= rcid= mtu=", "@@OWNCL data t= n= len=
 *           sent=" (loopback frames: the first 8 and every 100th), "@@OWNCL
 *           inq t= n=" (an inquiry response sent), "@@OWNCL refused t=
 *           flags=" (an FHS with LT_ADDR 0), "@@OWNCL pico t= fine=" and
 *           "@@OWNCL shift t= fine= reload= cmd= rc=" (the piconet clock event
 *           and the half count shift), "@@OWNCL down t= reason=<hex> why=<peer|
 *           local|sup_hw|sup_sw|est|guard|stop|detach_to> rx= tx= lmprx=
 *           lmptx= frames= sent= echoed= bytes= bit0=", "@@OWNCL end t=
 *           why=<time|stop|link>" (classic over)
 *   MUTE <s>  (plan 20 M6.1, both builds) the classic link's ring entries
 *           idle for 1..60 s: neither side hears the other (a link loss
 *           without a detach; the supervision timeout ends the link if s
 *           reaches it): "@@OWN mute s=<s>", "@@ERR own nolink" (no classic
 *           link up), "@@ERR args OWN"; at its end "@@OWNCL mute t= end
 *           cnt=<the no receive counter> limit=<its limit>" if the link
 *           lasted, else the usual "@@OWNCL down ... why=sup_hw|sup_sw"
 *   CLASSIC STOP  the scans off, or the link ended with LMP_detach as
 *           DISCONNECT: "@@OWN classic stop rc=1 link=<0|1>"; "@@ERR own
 *           off", "@@ERR own noclassic"
 *   ENTROPY <ADC|CLK> <n>, ENTROPY MIC <n> [gain]  (plan 20 M8.0, both
 *           builds) raw samples of a candidate noise source for the random
 *           generator, n of 1..999999, nothing mixed, from a soft timer
 *           every millisecond (main context): ADC the raw 10 bit codes of
 *           the key ladder, VBAT and aux inputs (drivers/adc.c) in that
 *           order, one triple a tick; CLK the phase of the radio clock
 *           against the 1 MHz uptime timer in quarter microseconds, (count x
 *           5000 + the fine counter 0x4F080E - uptime x 4) mod 5000 (radio
 *           on only), one a tick; MIC the microphone at 8000 Hz, gain 0..10
 *           (default 5; drivers/mic.c) in blocks of 256 samples: each tick
 *           polls the running block, the first 4 (128 ms) are thrown away,
 *           a kept block goes out one line a tick and the next block starts
 *           after its last line (gaps between blocks). "@@OWN entropy src=
 *           n= [gain=]", then lines "@@OWNENT a|c|m <hex> ..." of 24 samples
 *           (adc: 24 triples; mic: signed 16 bit as 4 hex digits, two's
 *           complement), at the end "@@OWNENT end n= ms= skipped=<clk reads
 *           without two equal counts>" (mic: then " gain= blocks=<captured,
 *           the thrown away ones included>" and " (mic <driver error>)" when
 *           one stopped it); ENTROPY STOP ends it early; "@@ERR own off"
 *           (CLK with the radio off), "@@ERR own busy" (another ENTROPY
 *           runs; MIC: also while the player has the DAC), "@@ERR own mic
 *           <driver error>" (MIC could not open or start), "@@ERR own nomem"
 *           (no heap for its state, held until its end: M8.2), "@@ERR args
 *           OWN".
 *           MIC's block buffer (own_mic_buf) is shared with the random
 *           generator (ctrl_rng.c), which also opens the microphone: while
 *           it collects, ENTROPY MIC answers "@@ERR own mic open"
 *   RNG     (plan 20 M8.0, CTRL=own HOST=1 only) the random generator
 *           (ctrl_rng.c): "@@OWNRNG state=<off|collecting|ready|katfail|
 *           limit> job=<start|reseed|-> src=<mic|vbat|-: the last seed's
 *           source> pools=<pools kept> rct=<mic>/<vbat> apt=<mic>/<vbat>
 *           low=<mic>/<vbat> (pools thrown away by the repetition count
 *           test, the adaptive proportion test, a credit below 320 bits)
 *           micerr=<microphone errors> last=<the last one|-> reseeds=
 *           reseedfail= draws=<requests since the last seed> age=<seconds
 *           since it> credit=<the last seed's credit, bits>"
 *   RNG RESEED MIC|VBAT  one reseed from that source (the microphone falls
 *           back to VBAT), in the background: "@@OWNRNG reseed start
 *           src=<mic|vbat>", at its end "@@OWNRNG reseed rc=<1|0> src=<the
 *           source used> credit= ms="; "@@ERR own rng" (not ready), "@@ERR
 *           args OWN"
 *
 * In the CTRL=own HOST=1 build (CTRL_HCI, plan 20 M4.2) BTstack drives the
 * controller through ctrl_hci.c: while it has the radio, START, ADV, SCAN,
 * DISCONNECT and STOP answer "@@ERR own host"; STATUS, MISSES, STEPS and
 * MUTE work as always, and an OWN START session keeps BT ON out (bt_hw_init).
 * It has no CLASSIC (M5.1 is the CTRL=own build's only).
 *
 * Safety (plan section 2.3): the radio stops by itself 15 minutes after
 * START, the last ADV or SCAN, or the end of the last link (a link up
 * counts as activity: the poll moves the deadline while it lasts), at a
 * sequencer end status, at an interrupt
 * storm (more than OWN_STORM handler runs in one 100 ms poll, about 20 are
 * expected, runs that took a received packet not counted; or CTRL_NONE_MAX
 * runs in a row with no known status, or more than CTRL_RX_RUN_MAX packets
 * between two refills, which the handler itself catches by masking line 9)
 * and at update mode, power off and soft reset (own_stop); every stop
 * switches the radio fully off (ctrl_hw_stop). Scanning and advertising are
 * not run together (M3: each is refused while the other runs). Classic
 * (M5.1) counts as activity while it scans or holds a link; it refuses
 * LE scanning and LE links both ways.
 */
#include "platform.h"
#include "ctrl.h"
#include "drivers.h"

#if CTRL_OWN
#include "ctrl_reg.h"
#if CTRL_HCI
#include "bt.h"
#endif

#define UL(x) ((unsigned long)(x))	/* the same source runs on the host */
#define OWN_POLL_US     100000U
#define OWN_LIMIT_US    (15ULL * 60U * 1000000U)
#define OWN_STORM       100U
#define OWN_MS_MIN      100U
#define OWN_MS_MAX      10000U
#define OWN_RX_POLL_US  20000U		/* the packet ring drained every 20 ms while scanning */
#define OWN_WIN_MIN     10U
#define OWN_WIN_MAX     1000U
#define OWN_SEEN_N      32U		/* addresses remembered for the once per second rule */
#define OWN_SEEN_MS     1000U
#define OWN_NAME_MAX    29U		/* a name AD structure fits in the 31 data bytes */

enum { FILT_NONE, FILT_ADDR, FILT_NAME };

struct own_filter {
	uint32_t kind;			/* FILT_* */
	uint8_t addr[6];		/* addr=, least significant byte first */
	char name[OWN_NAME_MAX + 1];	/* name= */
};

static struct {
	uint32_t on;			/* a session runs (bring up done, no stop since) */
	uint32_t adv, type, ms, ticks;
	uint32_t scan, win_ms, int_ms;	/* scanning (M3), its window and interval */
	uint32_t conn;			/* the advertising is connectable (M4.1) */
	uint32_t links_adv;		/* links set up before that ADV */
	uint32_t linked;		/* a link was up this session */
	uint64_t t_adv;			/* time of the last ADV */
	uint32_t have_addr;		/* an address was made since boot */
	uint32_t classic;		/* CLASSIC runs (M5.1): scanning or its link */
	uint32_t cl_secs, cl_disc;
	uint64_t t_cl, cl_end;		/* the CLASSIC command; the end of its scans */
	const char *cl_why;		/* why classic ends: "time", "stop", NULL (the link) */
	uint32_t timer;			/* poll timer id + 1, 0: none */
	uint32_t rx_timer;		/* report timer id + 1, 0: none */
	uint64_t t_on, deadline;
	uint32_t last_irq;		/* handler runs at the last poll, less those of packets */
	const char *stop;		/* word of the last stop, NULL: none */
	struct own_filter f;		/* of the last scan */
	uint32_t filtered, reported;	/* of the last scan */
	struct {
		uint8_t addr[6], at, used;
		uint32_t ms;		/* last report, ms since the scan setup */
	} seen[OWN_SEEN_N];
	struct ctrl_start r;
} own;

static void mac_text(char *b, const uint8_t *a)
{
	fmt_snprintf(b, 18, "%02lx:%02lx:%02lx:%02lx:%02lx:%02lx", UL(a[5]), UL(a[4]), UL(a[3]),
		     UL(a[2]), UL(a[1]), UL(a[0]));
}

static void addr_text(char *b)
{
	mac_text(b, ctrl_adv_addr());
}

/* a seed from the time, the radio clock and the ADPLL results */
static uint32_t seed_now(void)
{
	uint64_t t = uptime_us();
	uint32_t c = 0, x, i;

	(void)ctrl_clock(&c);
	x = (uint32_t)t ^ (uint32_t)(t >> 32) * 0x9E3779B9U ^ c * 0x85EBCA6BU;
	for (i = 0; i < CTRL_ADPLL_TAB; i++)
		x = (x ^ own.r.adpll_tab[i]) * 0x01000193U;
	x ^= x >> 16;
	return x ? x : 1U;
}

/* ---- reports of received packets (M3) -------------------------------------------------- */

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

/* a Complete (0x09) or Shortened (0x08) Local Name AD structure (Core
 * Supplement Part A, 1.2) that starts with the name filter */
static uint32_t name_match(const uint8_t *d, uint32_t n)
{
	uint32_t i = 0, l, k = (uint32_t)strlen(own.f.name);

	while (i + 1U < n && d[i]) {
		l = d[i];
		if (i + 1U + l > n)
			break;
		if ((d[i + 1] == 0x08 || d[i + 1] == 0x09) && l - 1U >= k &&
		    !memcmp(d + i + 2, own.f.name, k))
			return 1;
		i += 1U + l;
	}
	return 0;
}

/* without a filter: each address (with its type) at most once per OWN_SEEN_MS */
static uint32_t seen_ok(const uint8_t *a, uint32_t at, uint32_t ms)
{
	uint32_t i, k = 0;

	for (i = 0; i < OWN_SEEN_N; i++) {
		if (own.seen[i].used && own.seen[i].at == at && !memcmp(own.seen[i].addr, a, 6)) {
			if (ms - own.seen[i].ms < OWN_SEEN_MS)
				return 0;
			own.seen[i].ms = ms;
			return 1;
		}
		if (own.seen[k].used && (!own.seen[i].used || own.seen[i].ms < own.seen[k].ms))
			k = i;		/* a free entry, else the oldest report */
	}
	memcpy(own.seen[k].addr, a, 6);
	own.seen[k].at = (uint8_t)at;
	own.seen[k].used = 1;
	own.seen[k].ms = ms;
	return 1;
}

static void rx_one(const struct ctrl_rx *p)
{
	char addr[18], data[2 * CTRL_RX_DATA + 1];
	uint32_t n = p->len - CTRL_RX_LEN_MIN, at = (p->hdr >> 6) & 1U, ms = p->us / 1000U;

	if (own.f.kind == FILT_ADDR ? memcmp(p->addr, own.f.addr, 6) != 0 :
	    own.f.kind == FILT_NAME ? !name_match(p->data, n) : !seen_ok(p->addr, at, ms)) {
		own.filtered++;
		return;
	}
	mac_text(addr, p->addr);
	hex_text(data, p->data, n);
	log_bare("@@OWNRX t=%lu type=%lu at=%lu addr=%s rssi=%d data=%s", UL(ms), UL(p->hdr & 0x0FU),
		 UL(at), addr, (int)(int8_t)p->rssi, data);
	own.reported++;
}

static void drain(void)
{
	struct ctrl_rx p;

	while (ctrl_scan_pop(&p))
		rx_one(&p);
}

static void link_drain(void);
#if !CTRL_HCI
static void classic_poll(void);
#endif

/* the report timer of a scan, of connectable advertising or of classic */
static void rx_poll(int id, void *arg)
{
	(void)id;
	(void)arg;
	if (own.on && own.scan)
		drain();
	if (own.on)
		link_drain();
#if !CTRL_HCI
	if (own.on && own.classic)
		classic_poll();
#endif
}

static void filter_text(char *b, uint32_t n)
{
	char a[18];

	if (own.f.kind == FILT_ADDR) {
		mac_text(a, own.f.addr);
		fmt_snprintf(b, n, "addr=%s", a);
	} else if (own.f.kind == FILT_NAME) {
		fmt_snprintf(b, n, "name=%s", own.f.name);
	} else {
		fmt_snprintf(b, n, "-");
	}
}

/* ---- reports of the link (M4.1) -------------------------------------------------------- */

static const char *const why_words[] = {
	"-", "peer", "local", "sup_hw", "sup_sw", "est", "instant", "widen", "stop", "plan", "mic",
};
static const char *const field_words[] = {
	"-", "interval", "latency", "timeout", "window", "offset", "hop", "map", "aa", "type",
};

static const char *why_word(uint32_t w)
{
	return why_words[w < sizeof(why_words) / sizeof(why_words[0]) ? w : 0];
}

static void link_one(const struct ctrl_link_rep *r)
{
	struct ctrl_link_stats l;
	char hex[2 * CTRL_LL_CTRL_MAX + 1], addr[18];
	uint32_t t = (uint32_t)((r->us - (uint32_t)own.t_adv) / 1000U);

	hex_text(hex, r->b, r->n);
	switch (r->kind) {
	case CTRL_REP_UP:
		ctrl_link_get(&l);
		mac_text(addr, l.peer);
		log_printf("own: link up with %s (%s), interval %lu x 1.25 ms, latency %lu, timeout %lu "
			   "x 10 ms, %lu channels, hop %lu", addr, l.peer_type ? "random" : "public",
			   UL(l.interval), UL(l.latency), UL(l.timeout), UL(l.chans), UL(l.hop));
		log_bare("@@OWNCONN up t=%lu peer=%s pt=%lu interval=%lu latency=%lu timeout=%lu win=%lu "
			 "offset=%lu hop=%lu sca=%lu chans=%lu", UL(t), addr, UL(l.peer_type),
			 UL(l.interval), UL(l.latency), UL(l.timeout), UL(l.win_size), UL(l.win_off),
			 UL(l.hop), UL(l.sca), UL(l.chans));
		break;
	case CTRL_REP_DOWN:
		ctrl_link_get(&l);
		log_printf("own: link down, reason 0x%02lx (%s), %lu events, %lu heard", UL(r->b[0]),
			   why_word(r->b[1]), UL(l.events), UL(l.anchors));
		log_bare("@@OWNCONN down t=%lu reason=%02lx why=%s events=%lu anchors=%lu missed=%lu "
			 "rx=%lu tx=%lu procs=%lu", UL(t), UL(r->b[0]), why_word(r->b[1]), UL(l.events),
			 UL(l.anchors), UL(l.missed), UL(l.rx), UL(l.tx), UL(l.procs));
		break;
	case CTRL_REP_REFUSED:
		log_bare("@@OWNCONN refused t=%lu field=%s", UL(t),
			 field_words[r->b[0] < sizeof(field_words) / sizeof(field_words[0]) ? r->b[0] : 0]);
		break;
	case CTRL_REP_RX:
	case CTRL_REP_TX:
		log_bare("@@OWNLL t=%lu ev=%lu dir=%s pdu=%s", UL(t), UL(r->ev),
			 r->kind == CTRL_REP_RX ? "rx" : "tx", hex);
		break;
	default:
		log_bare("@@OWNDATA t=%lu ev=%lu llid=%lu len=%lu data=%s", UL(t), UL(r->ev), UL(r->llid),
			 UL(r->len), hex);
		break;
	}
}

static void link_drain(void)
{
	struct ctrl_link_rep r;

	while (ctrl_link_pop(&r))
		link_one(&r);
}

/* connectable advertising ends with the first link */
static void adv_refresh(void)
{
	struct ctrl_link_stats l;

	ctrl_link_get(&l);
	if (l.links != own.links_adv)
		own.linked = 1;
	if (own.conn && l.links != own.links_adv)
		own.adv = own.conn = 0;
}

/* ---- classic (M5.1) ------------------------------------------------------------------------ */

#if !CTRL_HCI
/* classic is over: its state freed, "@@OWNCL end" */
static void classic_end(const char *why)
{
	ctrl_cl_halt();
	own.classic = 0;
	own.deadline = uptime_us() + OWN_LIMIT_US;	/* 15 minutes from here, as after a link */
	log_bare("@@OWNCL end t=%lu why=%s", UL((uptime_us() - own.t_cl) / 1000U), why);
}

static void classic_poll(void)
{
	if (!ctrl_cl_poll())
		classic_end(own.cl_why ? own.cl_why : "link");
}
#endif

/* ---- stops and the poll ------------------------------------------------------------------ */

static void stop_now(const char *word, const char *why)
{
	struct ctrl_stats s;

	if (own.timer)
		timer_stop((int)own.timer - 1);
	if (own.rx_timer)
		timer_stop((int)own.rx_timer - 1);
	own.timer = own.rx_timer = 0;
	ctrl_hw_stop();
	ctrl_link_halt();
	ctrl_skip_bits = 0;
	if (own.scan) {
		drain();		/* what the handler copied before the stop */
		ctrl_scan_end();	/* the packet ring back to the heap */
	}
	link_drain();
#if !CTRL_HCI
	if (own.classic) {
		ctrl_cl_lines();	/* the handler's events before the stop */
		classic_end("stop");
	}
#endif
	ctrl_get_stats(&s);
	log_printf("own: radio off (%s) after %lu s: irq %lu, refills %lu, events %lu, late %lu",
		   why, UL((uptime_us() - own.t_on) / 1000000U), UL(s.irq), UL(s.refills),
		   UL(s.events), UL(s.late));
	own.on = own.adv = own.scan = own.conn = 0;
	own.stop = word;
}

static void poll(int id, void *arg)
{
	struct ctrl_stats s;
	char why[48];

	(void)id;
	(void)arg;
	if (!own.on)
		return;
	ctrl_get_stats(&s);
	if (s.stop_req & CTRL_REQ_SEQ) {
		fmt_snprintf(why, sizeof(why), "sequencer end status 0x%04lx", UL(s.st178));
		stop_now("seq", why);
		return;
	}
	if (s.stop_req & CTRL_REQ_STORM) {
		char t[CTRL_STORM_KEEP * 17U + 16U];

		ctrl_storm_text(t, sizeof(t));	/* plan 20 M8.2 S3: which source it was */
		log_printf("own: storm statuses (address=status/enable):%s; LE link state %lu",
			   t, UL(ctrl_link_state()));
		fmt_snprintf(why, sizeof(why), "interrupt storm: %lu in a row, no known status",
			     UL(s.none_run));
		stop_now("storm", why);
		return;
	}
	if (s.stop_req & CTRL_REQ_RXSTORM) {
		fmt_snprintf(why, sizeof(why), "receive storm: over %lu packets in 5 ms",
			     UL(CTRL_RX_RUN_MAX));
		stop_now("storm", why);
		return;
	}
	if (s.irq - s.rx - own.last_irq > OWN_STORM) {
		fmt_snprintf(why, sizeof(why), "interrupt storm: %lu in 100 ms",
			     UL(s.irq - s.rx - own.last_irq));
		stop_now("storm", why);
		return;
	}
	own.last_irq = s.irq - s.rx;
	adv_refresh();
	if (ctrl_link_state() == CTRL_LINK_UP)	/* a link counts as activity */
		own.deadline = uptime_us() + OWN_LIMIT_US;
#if !CTRL_HCI
	if (own.classic && ctrl_cl_state() == CTRL_CL_UP) {
		own.linked = 1;
		own.deadline = uptime_us() + OWN_LIMIT_US;
	} else if (own.classic && ctrl_cl_state() == CTRL_CL_SCAN && uptime_us() >= own.cl_end) {
		own.cl_why = "time";
		ctrl_cl_scan_stop();
	}
#endif
	if (uptime_us() >= own.deadline)
		stop_now("auto", own.adv ? "15 minutes of advertising" :
			 own.scan ? "15 minutes of scanning" : own.linked ? "15 minutes after the link" :
			 "15 minutes on");
}

void own_stop(const char *why)
{
	/* with BTstack on the controller (CTRL_HCI) the radio may be the host's,
	 * which bt_stop switches off */
	if (own.on || (!CTRL_HCI && ctrl_hw_on()))
		stop_now("ext", why);
}

uint32_t own_session(void)
{
	return own.on;
}

uint32_t own_radio_on(void)
{
	return ctrl_hw_on();
}

/* ---- the commands ------------------------------------------------------------------------ */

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

static const char *prefix(const char *s, const char *p)
{
	while (*p && *s == *p) {
		s++;
		p++;
	}
	return *p ? 0 : s;
}

/* "" or "skip=<ID,ID,...>" */
static void do_start(const char *s)
{
	char addr[18], tab[CTRL_ADPLL_TAB * 5], bad[12], sk[CTRL_SKIP_TEXT];
	uint32_t i, k, mask = 0;
	const char *p = s;
	int id;

	if (*s && ((p = prefix(s, "skip=")) == 0 || !*p)) {
		log_bare("@@ERR args OWN");
		return;
	}
	if (*s && !ctrl_skip_parse(p, &mask, bad, sizeof(bad))) {
		log_bare("@@ERR own skip %s", bad);
		return;
	}
	if (own.on) {
		log_bare("@@ERR own on");
		return;
	}
	ctrl_skip_bits = mask;
	ctrl_skip_text(mask, sk, sizeof(sk));
	ctrl_adv_reset();		/* M2's data, not what a BTstack session (M4.2) set */
	if (mask)
		log_printf("own: skipping recipe rows %s (set by OWN START, until OWN STOP)", sk);
	if (!ctrl_hw_start(&own.r)) {
		ctrl_skip_bits = 0;
		own.stop = "error";
		log_bare("@@OWN start rc=0 ms=%lu step=%s skip=%s", UL(own.r.ms),
			 ctrl_step_name(own.r.step), sk);
		return;
	}
	ctrl_adv_new_addr(seed_now());
#if !CTRL_HCI
	ctrl_cl_new_addr(seed_now() ^ 0x9E3779B9U);	/* the classic test address (M5.1) */
#endif
	own.have_addr = 1;
	id = timer_start(OWN_POLL_US, OWN_POLL_US, poll, 0);
	if (id < 0) {
		ctrl_hw_stop();
		ctrl_skip_bits = 0;
		own.stop = "error";
		log_printf("own: no software timer for the poll: radio off");
		log_bare("@@OWN start rc=0 ms=%lu step=timer skip=%s", UL(own.r.ms), sk);
		return;
	}
	own.timer = (uint32_t)id + 1U;
	own.on = 1;
	own.adv = own.scan = own.conn = own.linked = own.classic = 0;
	own.links_adv = 0;
	own.t_on = uptime_us();
	own.deadline = own.t_on + OWN_LIMIT_US;
	own.last_irq = 0;
	own.stop = 0;
	memset(&own.f, 0, sizeof(own.f));
	own.filtered = own.reported = 0;
	addr_text(addr);
	log_printf("own: AdvA %s (random static, new at every start)", addr);
	for (i = k = 0; i < CTRL_ADPLL_TAB; i++)
		k += (uint32_t)fmt_snprintf(tab + k, sizeof(tab) - k, i ? ",%04lx" : "%04lx",
					    UL(own.r.adpll_tab[i]));
	log_bare("@@OWN start rc=1 ms=%lu trim=%04lx c8=%08lx anaf=%04lx->%04lx adpll=%04lx "
		 "tries=%lu tab=%s addr=%s skip=%s", UL(own.r.ms), UL(own.r.trim),
		 UL(own.r.c8), UL(own.r.anaf_before), UL(own.r.anaf_after), UL(own.r.adpll_first),
		 UL(own.r.adpll_tries), tab, addr, sk);
}

static void do_steps(void)
{
	uint32_t k;

	for (k = 0; k < SK_N; k++)
		log_bare("@@OWNSTEP id=%s step=%s what=%s", ctrl_skip_tab[k].id, ctrl_skip_tab[k].step,
			 ctrl_skip_tab[k].what);
	log_bare("@@OWN steps n=%lu", UL(SK_N));
}

/* the set in force, for the ADV and SCAN log lines */
static void skip_log(void)
{
	char sk[CTRL_SKIP_TEXT];

	if (ctrl_skip_bits) {
		ctrl_skip_text(ctrl_skip_bits, sk, sizeof(sk));
		log_printf("own: skip set in force: %s", sk);
	}
}

/* "<ms> [2|3|conn]" */
static void do_adv(const char *s)
{
	struct ctrl_link_stats l;
	char addr[18];
	uint32_t ms = 0, n = 0, type = 3, conn = 0;
	int id;

	while (*s >= '0' && *s <= '9' && n < 6) {
		ms = ms * 10U + (uint32_t)(*s++ - '0');
		n++;
	}
	while (n && *s == ' ')
		s++;
	if (n && (*s == '2' || *s == '3') && (!s[1] || s[1] == ' ')) {
		type = (uint32_t)(*s++ - '0');
		while (*s == ' ')
			s++;
	} else if (n && word(&s, "conn")) {
		type = 0;
		conn = 1;
	}
	if (!n || *s || ms < OWN_MS_MIN || ms > OWN_MS_MAX) {
		log_bare("@@ERR args OWN");
		return;
	}
	if (!own.on) {
		log_bare("@@ERR own off");
		return;
	}
	adv_refresh();
	if (ctrl_link_state() == CTRL_LINK_UP) {
		log_bare("@@ERR own link");
		return;
	}
	if (own.adv) {
		log_bare("@@ERR own adv");
		return;
	}
	if (own.scan) {
		log_bare("@@ERR own scan");
		return;
	}
	if (conn && own.classic) {	/* M5.1: no LE link together with classic */
		log_bare("@@ERR own classic");
		return;
	}
	if (conn && !own.rx_timer) {
		id = timer_start(OWN_RX_POLL_US, OWN_RX_POLL_US, rx_poll, 0);
		if (id < 0) {
			log_printf("own: no software timer for the link reports: not advertising");
			log_bare("@@OWN adv rc=0 step=timer");
			return;
		}
		own.rx_timer = (uint32_t)id + 1U;
	}
	skip_log();
	ctrl_link_get(&l);
	own.links_adv = l.links;
	own.t_adv = uptime_us();
	ctrl_link_arm(conn);
	if (!ctrl_adv_setup(type)) {
		stop_now("error", "clock stopped in the advertiser setup");
		log_bare("@@OWN adv rc=0 step=clock");
		return;
	}
	own.ms = ms;
	own.ticks = (ms * 4U + 2U) / 5U;	/* 1.25 ms per tick */
	own.type = type;
	own.adv = 1;
	own.conn = conn;
	own.deadline = uptime_us() + OWN_LIMIT_US;
	ctrl_ring_start(own.ticks, seed_now());
	addr_text(addr);
	log_printf("own: M24 advertiser in data slot %lu, type %lu%s, AdvA %s; M25 ring through timer "
		   "2; every %lu ms (%lu ticks) plus 0..%lu ticks on 37, 38, 39", UL(CTRL_SLOT), UL(type),
		   conn ? " (connectable)" : "", addr, UL(ms), UL(own.ticks), UL(CTRL_DELAY_MAX));
	log_bare("@@OWN adv rc=1 interval=%lu ticks=%lu type=%lu addr=%s conn=%lu", UL(ms),
		 UL(own.ticks), UL(type), addr, UL(conn));
}

static void do_disconnect(void)
{
	if (!own.on) {
		log_bare("@@ERR own off");
		return;
	}
#if !CTRL_HCI
	if (ctrl_cl_disconnect()) {	/* the classic link (M5.1): LMP_detach */
		log_bare("@@OWN disconnect rc=1");
		return;
	}
#endif
	if (!ctrl_link_disconnect()) {
		log_bare("@@ERR own nolink");
		return;
	}
	log_bare("@@OWN disconnect rc=1");
}

/* a decimal number of at most 6 digits, then the end or spaces */
static uint32_t number(const char **s, uint32_t *v)
{
	const char *p = *s;
	uint32_t n = 0;

	*v = 0;
	while (*p >= '0' && *p <= '9' && n < 6) {
		*v = *v * 10U + (uint32_t)(*p++ - '0');
		n++;
	}
	if (!n || (*p && *p != ' '))
		return 0;
	while (*p == ' ')
		p++;
	*s = p;
	return 1;
}

static int hexval(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 :
	       c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* "", "addr=aa:bb:cc:dd:ee:ff" or "name=<1..29 printable characters>": the
 * rest of the line; 1 ok */
static uint32_t filter_parse(const char *s, struct own_filter *f)
{
	const char *p;
	uint32_t i, n;
	int h, l;

	memset(f, 0, sizeof(*f));
	if (!*s)
		return 1;
	if ((p = prefix(s, "addr=")) != 0) {
		s = p;
		for (i = 0; i < 6; i++) {
			h = hexval(s[3 * i]);
			l = h < 0 ? -1 : hexval(s[3 * i + 1]);
			if (l < 0 || s[3 * i + 2] != (i < 5 ? ':' : 0))
				return 0;
			f->addr[5 - i] = (uint8_t)(h << 4 | l);
		}
		f->kind = FILT_ADDR;
		return 1;
	}
	if ((p = prefix(s, "name=")) != 0) {
		s = p;
		for (n = 0; s[n]; n++)
			if (n >= OWN_NAME_MAX || s[n] <= ' ' || s[n] > '~')
				return 0;
		if (!n)
			return 0;
		memcpy(f->name, s, n + 1U);
		f->kind = FILT_NAME;
		return 1;
	}
	return 0;
}

/* "<window ms> <interval ms> [addr=..|name=..]" */
static void do_scan(const char *s)
{
	struct own_filter f;
	char addr[18], filt[40];
	uint32_t w, i, wt, it;
	int id;

	if (!number(&s, &w) || !number(&s, &i) || w < OWN_WIN_MIN || w > OWN_WIN_MAX || i < w ||
	    i > OWN_MS_MAX || !filter_parse(s, &f)) {
		log_bare("@@ERR args OWN");
		return;
	}
	if (!own.on) {
		log_bare("@@ERR own off");
		return;
	}
	adv_refresh();
	if (ctrl_link_state() == CTRL_LINK_UP) {
		log_bare("@@ERR own link");
		return;
	}
	if (own.adv) {
		log_bare("@@ERR own adv");
		return;
	}
	if (own.scan) {
		log_bare("@@ERR own scan");
		return;
	}
	if (own.classic) {		/* M5.1: data slot 1 is classic's */
		log_bare("@@ERR own classic");
		return;
	}
	if (!ctrl_scan_take()) {	/* the packet ring, from the heap while the scan runs */
		log_bare("@@ERR own nomem");
		return;
	}
	if (own.rx_timer)		/* the one of an earlier connectable ADV */
		timer_stop((int)own.rx_timer - 1);
	own.rx_timer = 0;
	id = timer_start(OWN_RX_POLL_US, OWN_RX_POLL_US, rx_poll, 0);
	if (id < 0) {
		ctrl_scan_end();
		log_printf("own: no software timer for the reports: not scanning");
		log_bare("@@OWN scan rc=0 step=timer");
		return;
	}
	own.rx_timer = (uint32_t)id + 1U;
	own.f = f;
	own.filtered = own.reported = 0;
	memset(own.seen, 0, sizeof(own.seen));
	own.scan = 1;
	skip_log();
	if (!ctrl_scan_setup()) {
		stop_now("error", "clock stopped in the scanner setup");
		log_bare("@@OWN scan rc=0 step=clock");
		return;
	}
	wt = (w * 4U + 2U) / 5U;	/* 1.25 ms per tick */
	it = (i * 4U + 2U) / 5U;
	own.win_ms = w;
	own.int_ms = i;
	own.deadline = uptime_us() + OWN_LIMIT_US;
	ctrl_ring_start_scan(wt, it);
	addr_text(addr);
	filter_text(filt, sizeof(filt));
	log_printf("own: M3 passive scanner in data slot %lu, ScanA %s; ring through timer 2; windows "
		   "of %lu ms (%lu ticks) every %lu ms (%lu ticks) on 37, 38, 39 in turn; filter %s",
		   UL(CTRL_SLOT), addr, UL(w), UL(wt), UL(i), UL(it), filt);
	log_bare("@@OWN scan rc=1 window=%lu interval=%lu wticks=%lu iticks=%lu addr=%s filter=%s",
		 UL(w), UL(i), UL(wt), UL(it), addr, filt);
}

#if !CTRL_HCI
#define OWN_CL_SECS_MAX 900U

/* "<seconds> [disc]" or "STOP" (plan 20 M5.1) */
static void do_classic(const char *s)
{
	char addr[18];
	uint32_t secs = 0, disc = 0, rc, link;

	if (word(&s, "STOP") && !*s) {
		if (!own.on) {
			log_bare("@@ERR own off");
			return;
		}
		if (!own.classic) {
			log_bare("@@ERR own noclassic");
			return;
		}
		link = ctrl_cl_disconnect();
		if (!link) {
			own.cl_why = "stop";
			ctrl_cl_scan_stop();
		}
		log_bare("@@OWN classic stop rc=1 link=%lu", UL(link));
		return;
	}
	if (!number(&s, &secs) || (*s && !(disc = (uint32_t)word(&s, "disc"))) || *s || !secs ||
	    secs > OWN_CL_SECS_MAX) {
		log_bare("@@ERR args OWN");
		return;
	}
	if (!own.on) {
		log_bare("@@ERR own off");
		return;
	}
	adv_refresh();
	if (own.classic) {
		log_bare("@@ERR own classic");
		return;
	}
	if (own.scan) {
		log_bare("@@ERR own scan");
		return;
	}
	if (ctrl_link_state() != CTRL_LINK_OFF || own.conn) {
		log_bare("@@ERR own link");	/* an LE link, or one may come (M5.1: not together) */
		return;
	}
	if (!own.rx_timer) {
		int id = timer_start(OWN_RX_POLL_US, OWN_RX_POLL_US, rx_poll, 0);

		if (id < 0) {
			log_printf("own: no software timer for the classic reports: not scanning");
			log_bare("@@OWN classic rc=0 step=timer");
			return;
		}
		own.rx_timer = (uint32_t)id + 1U;
	}
	skip_log();
	own.t_cl = uptime_us();
	rc = ctrl_cl_start(disc);
	if (rc == 2) {
		log_bare("@@ERR own nomem");
		return;
	}
	if (!rc) {
		ctrl_cl_halt();
		stop_now("error", "clock stopped in the classic setup");
		log_bare("@@OWN classic rc=0 step=clock");
		return;
	}
	own.classic = 1;
	own.cl_secs = secs;
	own.cl_disc = disc;
	own.cl_end = own.t_cl + (uint64_t)secs * 1000000U;
	own.cl_why = 0;
	own.deadline = uptime_us() + OWN_LIMIT_US;
	mac_text(addr, ctrl_cl_addr());
	log_printf("own: classic page scan%s in data slot %lu, piconet %lu, as %s (\"%s\", class of "
		   "device 0x%s) for %lu s; the ring shared with LE advertising", disc ?
		   " and inquiry scan" : "", UL(CTRL_CL_SLOT), UL(CTRL_CL_P), addr, CTRL_CL_NAME,
		   CTRL_CL_COD_TEXT, UL(secs));
	log_bare("@@OWN classic rc=1 seconds=%lu disc=%lu addr=%s name=%s cod=%s", UL(secs), UL(disc),
		 addr, CTRL_CL_NAME, CTRL_CL_COD_TEXT);
}
#endif

static void do_stop(void)
{
	struct ctrl_stats s;
	struct ctrl_rx_stats r;
	uint64_t t0 = uptime_us();

	if (!own.on) {
		log_bare("@@ERR own off");
		return;
	}
	stop_now("cmd", "host command");
	ctrl_get_stats(&s);
	ctrl_scan_stats(&r);
	log_bare("@@OWN stop ms=%lu irq=%lu refills=%lu events=%lu received=%lu reported=%lu",
		 UL((uptime_us() - t0) / 1000U), UL(s.irq), UL(s.refills), UL(s.events),
		 UL(r.received), UL(own.reported));
}

static void link_status(void)
{
	struct ctrl_link_stats l;
	char addr[18], reason[4];

	adv_refresh();
	ctrl_link_get(&l);
	if (l.links)
		mac_text(addr, l.peer);
	else
		fmt_snprintf(addr, sizeof(addr), "-");
	if (l.why)
		fmt_snprintf(reason, sizeof(reason), "%02lx", UL(l.reason));
	else
		fmt_snprintf(reason, sizeof(reason), "-");
	log_bare("@@OWNLINK conn=%lu up=%lu links=%lu refused=%lu peer=%s pt=%lu interval=%lu "
		 "latency=%lu timeout=%lu win=%lu offset=%lu hop=%lu sca=%lu chans=%lu ev=%lu events=%lu "
		 "anchors=%lu missed=%lu skipped=%lu trunc=%lu stray=%lu rx=%lu rxctrl=%lu rxdata=%lu "
		 "rxbad=%lu rxdrop=%lu tx=%lu procs=%lu maxtx=%lu maxrx=%lu a84=%04lx a88=%04lx lost=%lu "
		 "reason=%s why=%s enc=%lu encs=%lu mic=%lu",
		 UL(own.on && own.conn && l.state == CTRL_LINK_ARMED),
		 UL(l.state == CTRL_LINK_UP), UL(l.links), UL(l.refused), addr, UL(l.peer_type),
		 UL(l.interval), UL(l.latency), UL(l.timeout), UL(l.win_size), UL(l.win_off), UL(l.hop),
		 UL(l.sca), UL(l.chans), UL(l.ev), UL(l.events), UL(l.anchors), UL(l.missed),
		 UL(l.skipped), UL(l.trunc), UL(l.stray), UL(l.rx), UL(l.rx_ctrl), UL(l.rx_data),
		 UL(l.rx_bad), UL(l.rx_drop), UL(l.tx), UL(l.procs), UL(l.max_tx), UL(l.max_rx),
		 UL(l.a84), UL(l.a88), UL(l.rep_lost), reason, why_word(l.why), UL(l.enc), UL(l.enc_starts),
		 UL(l.enc_irq));
}

static void do_status(void)
{
	struct ctrl_stats s;
	struct ctrl_rx_stats r;
	char addr[18], clk[12], rd[4], wr[4], lead[4], filt[40], types[CTRL_RX_TYPES * 11];
	char sk[CTRL_SKIP_TEXT];
	uint64_t now = uptime_us();
	uint32_t c, i, k;

	ctrl_get_stats(&s);
	ctrl_scan_stats(&r);
	filter_text(filt, sizeof(filt));
	for (i = k = 0; i < CTRL_RX_TYPES; i++)
		k += (uint32_t)fmt_snprintf(types + k, sizeof(types) - k, i ? ",%lu" : "%lu",
					    UL(r.types[i]));
	log_bare("@@OWNSCAN scan=%lu window=%lu interval=%lu filter=%s received=%lu bad=%lu "
		 "dropped=%lu filtered=%lu reported=%lu types=%s", UL(own.scan),
		 UL(own.scan ? own.win_ms : 0), UL(own.scan ? own.int_ms : 0), filt, UL(r.received),
		 UL(r.bad), UL(r.dropped), UL(own.filtered), UL(own.reported), types);
	link_status();
#if !CTRL_HCI
	ctrl_cl_status();
#endif
	addr_text(addr);
	fmt_snprintf(clk, sizeof(clk), "-");
	fmt_snprintf(rd, sizeof(rd), "-");
	fmt_snprintf(wr, sizeof(wr), "-");
	fmt_snprintf(lead, sizeof(lead), "-");
	ctrl_skip_text(ctrl_skip_bits, sk, sizeof(sk));
	if (ctrl_hw_on()) {
		if (ctrl_clock(&c))
			fmt_snprintf(clk, sizeof(clk), "%lx", UL(c));
		fmt_snprintf(rd, sizeof(rd), "%lu", UL(RD8(BB_RING_RD)));
		fmt_snprintf(wr, sizeof(wr), "%lu", UL(RD8(BB_RING_WR)));
		fmt_snprintf(lead, sizeof(lead), "%lu", UL(RD8(BB_RING_LEAD)));
	}
	log_bare("@@OWNSTATUS on=%lu adv=%lu interval=%lu type=%lu addr=%s up=%lu left=%lu clk=%s "
		 "rd=%s wr=%s lead=%s irq=%lu irqmax=%lu timer=%lu ring=%lu le=%lu lec=%lu seq=%lu "
		 "none=%lu refills=%lu late=%lu events=%lu st160=%04lx st164=%04lx st154=%04lx "
		 "st178=%04lx irqstk=%lu/%lu slot=%lu st142=%04lx stop=%s skip=%s", UL(own.on), UL(own.adv),
		 UL(own.adv ? own.ms : 0),
		 UL(own.adv ? own.type : 0), own.have_addr ? addr : "-",
		 UL(own.on ? (now - own.t_on) / 1000000U : 0),
		 UL(own.on && own.deadline > now ? (own.deadline - now) / 1000000U : 0), clk, rd, wr,
		 lead, UL(s.irq), UL(s.irq_max_us), UL(s.timer), UL(s.ring), UL(s.le), UL(s.lec),
		 UL(s.seq), UL(s.none), UL(s.refills), UL(s.late), UL(s.events), UL(s.st160),
		 UL(s.st164), UL(s.st154), UL(s.st178), UL(stack_irq_used()), UL(stack_irq_size()),
		 UL(s.slot), UL(s.st142), own.stop ? own.stop : "-", sk);
}

/* the missed anchors of the link (M4.2) */
static void do_misses(void)
{
	struct ctrl_miss m[CTRL_MISS_N];
	char b[8 * 16 + 1];
	uint32_t n, total, i, k, at, used[2] = { 0, 0 }, chans = 0;

	n = ctrl_link_misses(m, CTRL_MISS_N, &total);
	for (i = 0; i < n; i += 8) {
		for (k = at = 0; i + k < n && k < 8; k++)
			at += (uint32_t)fmt_snprintf(b + at, sizeof(b) - at, "%s%lu:%lu:%lu", k ? " " : "",
						     UL(m[i + k].ev), UL(m[i + k].ch),
						     UL(m[i + k].counts * CTRL_TICK_US / 1000U));
		log_bare("@@OWNMISS %s", b);
	}
	for (i = 0; i < n; i++)
		if (!((used[m[i].ch >> 5] >> (m[i].ch & 31U)) & 1U)) {
			used[m[i].ch >> 5] |= 1U << (m[i].ch & 31U);
			chans++;
		}
	log_bare("@@OWNMISSES n=%lu kept=%lu chans=%lu", UL(total), UL(n), UL(chans));
}

/* ---- ENTROPY (plan 20 M8.0) ------------------------------------------------------------ */

#define ENT_LINE 24U			/* samples a line (adc: triples) */
#define ENT_US   1000U			/* one sample a millisecond */
#define ENT_MIC_SKIP 4U			/* mic blocks thrown away: 128 ms, the stock settles 100 ms */
#define ENT_MIC_N    (MIC_BLOCK / 2U)	/* samples a mic block */
#define ENT_MIC_GAIN 5U

enum { ENT_ADC, ENT_CLK, ENT_MIC };

/* from the heap while an ENTROPY runs, NULL otherwise: static RAM is short
 * (plan 20 M8.2, the merge of plans 23 to 25) */
static struct {
	int timer;			/* id + 1 */
	uint32_t src, n, done, k, skipped;
	uint32_t gain, blocks;		/* mic: blocks captured, the thrown away ones included */
	uint32_t pos, avail;		/* mic: next sample of the kept block to print, samples left */
	uint64_t t0;
	uint16_t v[ENT_LINE * 3U];
} *ent;

int16_t own_mic_buf[ENT_MIC_N] __attribute__((aligned(4)));	/* the DMA writes it (ctrl.h) */

static void ent_line(void)
{
	char b[ENT_LINE * 3U * 4U + 16U];
	uint32_t i, o, m = ent->k * (ent->src == ENT_ADC ? 3U : 1U);

	o = (uint32_t)fmt_snprintf(b, sizeof(b), "@@OWNENT %s",
				   ent->src == ENT_ADC ? "a" : ent->src == ENT_CLK ? "c" : "m");
	for (i = 0; i < m && o < sizeof(b); i++)
		o += (uint32_t)fmt_snprintf(b + o, sizeof(b) - o, ent->src == ENT_MIC ? " %04x" : " %x",
					    (unsigned)ent->v[i]);
	log_bare("%s", b);
	ent->k = 0;
}

static void ent_end(const char *why)
{
	char mic[32];

	if (ent->k)
		ent_line();
	if (ent->timer)
		timer_stop(ent->timer - 1);
	ent->timer = 0;
	mic[0] = 0;
	if (ent->src == ENT_MIC) {
		mic_close();
		fmt_snprintf(mic, sizeof(mic), " gain=%lu blocks=%lu", UL(ent->gain), UL(ent->blocks));
	}
	log_bare("@@OWNENT end n=%lu ms=%lu skipped=%lu%s%s", UL(ent->done),
		 UL((uint32_t)((uptime_us() - ent->t0) / 1000U)), UL(ent->skipped), mic, why);
	mem_free(ent);
	ent = 0;
}

static void ent_mic_err(int e)
{
	char why[24];

	fmt_snprintf(why, sizeof(why), " (mic %s)", mic_strerror(e));
	ent_end(why);
}

/* MIC, one tick: a line of the kept block, else a look at the running one */
static void ent_mic_tick(void)
{
	uint32_t i;
	int r;

	if (ent->avail) {
		for (i = 0; i < ENT_LINE && ent->avail; i++, ent->avail--)
			ent->v[ent->k++] = (uint16_t)own_mic_buf[ent->pos++];
		ent->done += i;
		ent_line();
		if (ent->avail)
			return;
		if (ent->done >= ent->n) {
			ent_end("");
			return;
		}
		r = mic_start_block(own_mic_buf);
		if (r)
			ent_mic_err(r);
		return;
	}
	r = mic_block_done();
	if (r < 0) {
		ent_mic_err(r);
		return;
	}
	if (!r)
		return;
	if (++ent->blocks > ENT_MIC_SKIP) {
		ent->pos = 0;
		ent->avail = ent->n - ent->done < ENT_MIC_N ? ent->n - ent->done : ENT_MIC_N;
		return;
	}
	r = mic_start_block(own_mic_buf);
	if (r)
		ent_mic_err(r);
}

/* the phase of the radio clock (count and fine counter of entry 0) against
 * uptime, in quarter microseconds; 0: no two equal counts around the fine read */
static uint32_t ent_phase(uint32_t *ph)
{
	uint32_t a, b, f, i;
	uint64_t u;

	for (i = 0; i < 4; i++) {
		a = RD32(BB_CLOCK) & CTRL_CLK_MASK;
		u = uptime_us();
		f = RD16(BB_CLOCK + 6U);
		b = RD32(BB_CLOCK) & CTRL_CLK_MASK;
		if (a == b && f < 5000U) {
			*ph = (uint32_t)(((uint64_t)a * 5000U + f + 5000U * 4U - (u * 4U) % 5000U) % 5000U);
			return 1;
		}
	}
	return 0;
}

static void ent_tick(int id, void *arg)
{
	uint32_t raw, ph;

	(void)id;
	(void)arg;
	if (ent->src == ENT_MIC) {
		ent_mic_tick();
		return;
	}
	if (ent->src == ENT_CLK) {
		if (!own_radio_on()) {
			ent_end(" (radio off)");
			return;
		}
		if (!ent_phase(&ph)) {
			ent->skipped++;
			return;
		}
		ent->v[ent->k] = (uint16_t)ph;
	} else {
		raw = 0;
		(void)adc_ain_read(&raw);
		ent->v[3U * ent->k] = (uint16_t)raw;
		raw = 0;
		(void)adc_vbat_read(&raw);
		ent->v[3U * ent->k + 1U] = (uint16_t)raw;
		raw = 0;
		(void)adc_aux_read(&raw);
		ent->v[3U * ent->k + 2U] = (uint16_t)raw;
	}
	ent->k++;
	ent->done++;
	if (ent->k == ENT_LINE)
		ent_line();
	if (ent->done >= ent->n)
		ent_end("");
}

static void do_entropy(const char *s)
{
	const char *t = s;
	uint32_t src, n, gain = ENT_MIC_GAIN;
	int id, e;

	if (word(&t, "STOP") && !*t) {
		if (ent)
			ent_end(" (stopped)");
		else
			log_bare("@@ERR args OWN");
		return;
	}
	t = s;
	if (word(&t, "ADC"))
		src = ENT_ADC;
	else if ((t = s, word(&t, "CLK")))
		src = ENT_CLK;
	else if ((t = s, word(&t, "MIC")))
		src = ENT_MIC;
	else {
		log_bare("@@ERR args OWN");
		return;
	}
	if (!number(&t, &n) || !n || (src == ENT_MIC && *t && (!number(&t, &gain) || gain > 10U)) ||
	    *t) {
		log_bare("@@ERR args OWN");
		return;
	}
	if (ent) {
		log_bare("@@ERR own busy");
		return;
	}
	if (src == ENT_CLK && !own_radio_on()) {
		log_bare("@@ERR own off");
		return;
	}
	ent = mem_alloc(sizeof(*ent));
	if (!ent) {
		log_bare("@@ERR own nomem");
		return;
	}
	memset(ent, 0, sizeof(*ent));
	ent->src = src;
	ent->n = n;
	ent->gain = gain;
	ent->t0 = uptime_us();
	if (src == ENT_MIC) {
		e = mic_open(gain);
		if (!e) {
			e = mic_start_block(own_mic_buf);
			if (e)
				mic_close();
		}
		if (e) {
			mem_free(ent);
			ent = 0;
			if (e == MIC_EBUSY)
				log_bare("@@ERR own busy");
			else
				log_bare("@@ERR own mic %s", mic_strerror(e));
			return;
		}
	}
	id = timer_start(ENT_US, ENT_US, ent_tick, 0);
	if (id < 0) {
		if (src == ENT_MIC)
			mic_close();
		mem_free(ent);
		ent = 0;
		log_bare("@@ERR own busy");
		return;
	}
	ent->timer = id + 1;
	if (src == ENT_MIC)
		log_bare("@@OWN entropy src=mic n=%lu gain=%lu", UL(n), UL(gain));
	else
		log_bare("@@OWN entropy src=%s n=%lu", src == ENT_CLK ? "clk" : "adc", UL(n));
}

#if CTRL_HCI
/* ---- RNG (plan 20 M8.0) ----------------------------------------------------------------- */

static void do_rng(const char *s)
{
	uint32_t src;

	if (!*s) {
		ctrl_rng_status();
		return;
	}
	if (!word(&s, "RESEED") || !((src = CTRL_RNG_MIC, word(&s, "MIC")) ||
				     (src = CTRL_RNG_VBAT, word(&s, "VBAT"))) || *s) {
		log_bare("@@ERR args OWN");
		return;
	}
	if (!ctrl_rng_reseed(src, "OWN RNG RESEED", 1)) {
		log_bare("@@ERR own rng");
		return;
	}
	log_bare("@@OWNRNG reseed start src=%s", src == CTRL_RNG_MIC ? "mic" : "vbat");
}
#endif

static void do_mute(const char *s)
{
	uint32_t v;

	if (!number(&s, &v) || *s || v < 1 || v > 60) {
		log_bare("@@ERR args OWN");
		return;
	}
	if (!ctrl_cl_mute(v)) {
		log_bare("@@ERR own nolink");
		return;
	}
	log_bare("@@OWN mute s=%lu", UL(v));
}

void own_cmd(const char *args)
{
	const char *s = args;

#if CTRL_HCI
	/* BTstack has the radio (M4.2): only the reading commands */
	if (bt_radio_on() && (word(&s, "START") || word(&s, "ADV") || word(&s, "SCAN") ||
			      word(&s, "STOP") || word(&s, "DISCONNECT"))) {
		log_bare("@@ERR own host");
		return;
	}
#endif
	if (s = args, word(&s, "START"))
		do_start(s);
	else if ((s = args, word(&s, "STEPS")) && !*s)
		do_steps();
	else if (s = args, word(&s, "ADV"))
		do_adv(s);
	else if (s = args, word(&s, "SCAN"))
		do_scan(s);
	else if ((s = args, word(&s, "STOP")) && !*s)
		do_stop();
	else if ((s = args, word(&s, "DISCONNECT")) && !*s)
		do_disconnect();
	else if ((s = args, word(&s, "STATUS")) && !*s)
		do_status();
	else if ((s = args, word(&s, "MISSES")) && !*s)
		do_misses();
	else if (s = args, word(&s, "MUTE"))
		do_mute(s);
	else if (s = args, word(&s, "ENTROPY"))
		do_entropy(s);
#if CTRL_HCI
	else if (s = args, word(&s, "RNG"))
		do_rng(s);
#endif
#if !CTRL_HCI
	else if (s = args, word(&s, "CLASSIC"))
		do_classic(s);
#endif
	else
		log_bare("@@ERR args OWN");
}
#endif
