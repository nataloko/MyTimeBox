/*
 * ctrl_rng.c: the random generator of our own controller (plan 20 M8.0,
 * analysis/bt/ctrl/m8-plan.md 8.2; README "The random generator"). Built
 * only with CTRL=own HOST=1 (CTRL_OWN and CTRL_HCI), beside ctrl_crypto.c,
 * whose SHA-256 and HMAC it uses. Every random value of that build comes
 * from here: LE Rand, the SKDs and IVs, AU_RAND and EN_RAND, the Simple
 * Pairing nonces, the P-192 private keys and the advertising delay's seed
 * (ctrl_hci_rand, ctrl_hci.c), the host's first addresses and the saved
 * seed (bt/bt_host.c).
 *
 * The generator: HMAC_DRBG with SHA-256 (SP 800-90A Rev. 1, 10.1.2):
 * Update, Instantiate, Reseed and Generate with additional input, no
 * prediction resistance, security strength 256, at most RNG_REQ_MAX bytes a
 * request and RNG_RESEED_MAX requests from one seed (then it refuses: the
 * reseed counter of 10.1.2.5). The seed material goes to the HMAC in pieces
 * (no concatenation buffers). Before the first Instantiate a known answer
 * test runs one NIST CAVP vector through the same functions
 * (drbgvectors_pr_false/HMAC_DRBG.rsp, [SHA-256] group 1, COUNT 0: no
 * personalization, no additional input, one Reseed; test/drbg-vectors.h has
 * it with the other vectors of test/host_rng.c); a mismatch leaves the
 * generator never ready.
 *
 * The entropy: pools of consecutive samples of one source (src_tab: 512
 * microphone, 1024 VBAT), the microphone (drivers/mic.c at gain 10, 8000
 * Hz: the symbol is a sample's low 8 bits) or the battery voltage
 * (adc_vbat_read, one a millisecond: the symbol is the raw code's low 4
 * bits). A pool:
 *   - goes through SHA-256 whole: a source byte, then each sample as 2
 *     bytes, least significant first, and after each 256 samples (a
 *     microphone block; for VBAT the same count) the uptime as 8 bytes;
 *   - is checked by SP 800-90B 4.4's health tests with a false alarm rate
 *     of 2^-20 and H NIST's assessment (m8-plan.md 8.4 to 8.6): the
 *     repetition count test over the pool (a run of rct equal symbols fails)
 *     and the adaptive proportion test in windows of APT_W (512) samples
 *     (a window's first symbol apt times in it fails); cutoffs in src_tab;
 *   - is credited half of NIST's H a sample (2.125 bits microphone, 0.415
 *     VBAT; in milli bits): 1088 and 424 bits a pool. Its 32 byte digest
 *     counts as full entropy only if both tests passed and the credit
 *     reaches 320 bits (256 + 64, SP 800-90C's margin for a vetted
 *     conditioning function). A failed pool is thrown away whole.
 *
 * The collector: a state machine on a 1 ms soft timer (main context, as
 * every user of the generator; ctrl_rng_wait runs the same steps itself):
 *   - microphone: mic_open(10), 4 blocks thrown away (128 ms settling, as
 *     OWN ENTROPY MIC), then 2 blocks a pool, into the buffer it shares
 *     with OWN ENTROPY MIC (own_mic_buf, ctrl_cmd.c: whoever has the
 *     microphone open owns it); closed whenever a collection leaves it. A
 *     sound starting during a capture ends it (mic_block_done: MIC_EAUDIO);
 *   - VBAT: one reading a millisecond, never in the way of the audio.
 * The start (ctrl_rng_boot, from bt_host_boot whatever the bt setting): the
 * test, then 2 pools from the microphone; busy (the player has the DAC, or
 * OWN ENTROPY holds it) tried again every second, 3 times, then VBAT; any
 * other microphone error or a failed pool: VBAT at once; VBAT failing too:
 * logged, everything again after 10 s. Instantiate: entropy input the two
 * digests (512 bits), nonce the uptime and the RTC's raw registers,
 * personalization a label and the build id.
 * Reseeds (ctrl_rng_reseed): one pool, its digest the entropy input, the
 * uptime the additional input; after each radio start (bt_host.c: the
 * microphone, on any of its errors or a failed pool VBAT at once) and every
 * 600 s (VBAT only); a failed reseed is logged and counted, the state stays.
 * A request while a collection runs is kept (the last one) and starts at
 * its end.
 *
 * Log: "rng: ..." for the test, the start (source, pools, credit, time),
 * each reseed and each failure (which test, which source).
 */
#include "platform.h"
#include "drivers.h"
#include "ctrl.h"

#if CTRL_OWN && CTRL_HCI
#include "ctrl_crypto.h"

#define UL(x) ((unsigned long)(x))	/* the same source runs on the host */
#ifndef RNG_RESEED_MAX
#define RNG_RESEED_MAX  0x1000000U	/* 2^24 requests from one seed (10.1, at most 2^48) */
#endif
#define RNG_REQ_MAX     1024U		/* bytes a request (at most 2^19 bits) */
#define APT_W           512U		/* the adaptive proportion window (SP 800-90B 4.4.2) */
#define BLOCK_N         (MIC_BLOCK / 2U)	/* samples a microphone block */
#define MIC_GAIN        10U
#define MIC_SKIP        4U		/* blocks thrown away at the open */
#define MIC_TRIES       3U		/* busy at the start: tried again this often */
#define TICK_US         1000U
#define BUSY_MS         1000U
#define RETRY_MS        10000U		/* both sources failed at the start */
#define PERIOD_MS       600000U		/* VBAT reseeds */
#define CREDIT_MIN      320000U		/* milli bits a pool must reach */
#define LABEL           "timebox own controller rng "

enum { J_NONE, J_START, J_RESEED };
enum { S_IDLE, S_WAIT, S_MIC, S_VBAT };
enum { F_RCT = 1, F_APT = 2, F_LOW = 4 };

/* SP 800-90B 4.4 with alpha 2^-20, H NIST's assessment of the symbol:
 * repetition count cutoff 1 + ceil(20 / H), adaptive proportion cutoff
 * 1 + CRITBINOM(512, 2^-H, 1 - 2^-20); credit H / 2 a sample; a pool long
 * enough for at least 320 bits.
 *   microphone, low 8 bits, H 4.25: 1 + 5 = 6, 1 + 54 = 55, 2.125 bits, 512
 *     (the lowest measured: the microphone unplugged, the radio off, as at
 *     the first seed; plugged in 6.31 to 6.52: m8-plan.md 8.4, 8.5)
 *   VBAT, low 4 bits, H 0.83: 1 + 25 = 26, 1 + 341 = 342, 0.415 bits, 1024
 *     (on battery; on USB power the charger's ripple gives 3.04: 8.6) */
static const struct {			/* 16 bytes, in this order no word of it reads
					 * as an address (check.py) */
	uint16_t apt, milli, pool;
	uint8_t mask, rct;
	char name[8];
} src_tab[2] __attribute__((aligned(4))) = {
	{ 55, 2125, 512, 0xFF, 6, "mic" },
	{ 342, 415, 1024, 0x0F, 26, "vbat" },
};

/* a byte string of the provided data, in pieces */
struct part {
	const uint8_t *p;
	uint32_t n;
};

static struct {
	uint8_t k[32], v[32];		/* HMAC_DRBG's Key and V */
	uint32_t ctr;			/* its reseed counter; 0: not instantiated */
	uint32_t kat;			/* 0 not run, 1 passed, 2 failed */
	int timer, ptimer;		/* soft timer id + 1: the collector, the VBAT reseeds */
	uint32_t job, st, src, want, got, blocks, tries, reply;
	const char *why;
	uint32_t pend, pend_src, pend_reply;	/* a reseed asked while a collection ran */
	const char *pend_why;
	uint64_t t0, until, seed_us;
	/* the pool being filled */
	struct cr_sha sha;
	uint32_t n, last, run, first, cnt, fail, credit_now;
	uint8_t dig[64];		/* the digests of the kept pools */
	/* OWN RNG */
	uint32_t pools, fails[2][3], mic_errs, reseeds, reseed_fails, last_src, credit;
	int mic_err;
} g;

#ifdef CTRL_HOST
static uint32_t rng_kat_flip;		/* test/host_rng.c: a known answer test failure */
#endif

static void step(void);

/* ---- HMAC_DRBG (SP 800-90A Rev. 1, 10.1.2) ----------------------------------------------- */

/* Update (10.1.2.2) with the provided data in pieces; all empty: only its
 * first half */
static void update(const struct part *d, uint32_t nd)
{
	struct cr_hmac m;
	uint32_t i, len = 0;
	uint8_t b;

	for (i = 0; i < nd; i++)
		len += d[i].n;
	for (b = 0; b < 2; b++) {
		cr_hmac_start(&m, g.k, 32);
		cr_hmac_add(&m, g.v, 32);
		cr_hmac_add(&m, &b, 1);
		for (i = 0; i < nd; i++)
			cr_hmac_add(&m, d[i].p, d[i].n);
		cr_hmac_end(&m, g.k);
		cr_hmac_sha256(g.k, 32, g.v, 32, g.v);
		if (!len)
			break;
	}
}

/* Instantiate (10.1.2.3): entropy input || nonce || personalization */
static void instantiate(const struct part *d, uint32_t nd)
{
	memset(g.k, 0, sizeof(g.k));
	memset(g.v, 1, sizeof(g.v));
	update(d, nd);
	g.ctr = 1;
}

/* Reseed (10.1.2.4): entropy input || additional input */
static void reseed(const struct part *d, uint32_t nd)
{
	update(d, nd);
	g.ctr = 1;
}

/* Generate (10.1.2.5); 0: refused (not instantiated, a reseed is due, or
 * too long), nothing written */
static uint32_t generate(uint8_t *out, uint32_t n, const uint8_t *add, uint32_t add_n)
{
	struct part a = { add, add_n };
	uint32_t k;

	if (!g.ctr || g.ctr > RNG_RESEED_MAX || n > RNG_REQ_MAX)
		return 0;
	if (add_n)
		update(&a, 1);
	for (; n; out += k, n -= k) {
		cr_hmac_sha256(g.k, 32, g.v, 32, g.v);
		k = n < 32U ? n : 32U;
		memcpy(out, g.v, k);
	}
	update(&a, 1);
	g.ctr++;
	return 1;
}

/* the power on test: drbgvectors_pr_false/HMAC_DRBG.rsp, [SHA-256] group 1
 * ([PersonalizationStringLen = 0] [AdditionalInputLen = 0]), COUNT = 0 */
static uint32_t kat(void)
{
	static const uint8_t ent[32] = {
		0x06, 0x03, 0x2c, 0xd5, 0xee, 0xd3, 0x3f, 0x39, 0x26, 0x5f, 0x49, 0xec, 0xb1, 0x42, 0xc5, 0x11,
		0xda, 0x9a, 0xff, 0x2a, 0xf7, 0x12, 0x03, 0xbf, 0xfa, 0xf3, 0x4a, 0x9c, 0xa5, 0xbd, 0x9c, 0x0d,
	};
	static const uint8_t nonce[16] = {
		0x0e, 0x66, 0xf7, 0x1e, 0xdc, 0x43, 0xe4, 0x2a, 0x45, 0xad, 0x3c, 0x6f, 0xc6, 0xcd, 0xc4, 0xdf,
	};
	static const uint8_t ent_r[32] = {
		0x01, 0x92, 0x0a, 0x4e, 0x66, 0x9e, 0xd3, 0xa8, 0x5a, 0xe8, 0xa3, 0x3b, 0x35, 0xa7, 0x4a, 0xd7,
		0xfb, 0x2a, 0x6b, 0xb4, 0xcf, 0x39, 0x5c, 0xe0, 0x03, 0x34, 0xa9, 0xc9, 0xa5, 0xa5, 0xd5, 0x52,
	};
	static const uint8_t want[128] = {
		0x76, 0xfc, 0x79, 0xfe, 0x9b, 0x50, 0xbe, 0xcc, 0xc9, 0x91, 0xa1, 0x1b, 0x56, 0x35, 0x78, 0x3a,
		0x83, 0x53, 0x6a, 0xdd, 0x03, 0xc1, 0x57, 0xfb, 0x30, 0x64, 0x5e, 0x61, 0x1c, 0x28, 0x98, 0xbb,
		0x2b, 0x1b, 0xc2, 0x15, 0x00, 0x02, 0x09, 0x20, 0x8c, 0xd5, 0x06, 0xcb, 0x28, 0xda, 0x2a, 0x51,
		0xbd, 0xb0, 0x38, 0x26, 0xaa, 0xf2, 0xbd, 0x23, 0x35, 0xd5, 0x76, 0xd5, 0x19, 0x16, 0x08, 0x42,
		0xe7, 0x15, 0x8a, 0xd0, 0x94, 0x9d, 0x1a, 0x9e, 0xc3, 0xe6, 0x6e, 0xa1, 0xb1, 0xa0, 0x64, 0xb0,
		0x05, 0xde, 0x91, 0x4e, 0xac, 0x2e, 0x9d, 0x4f, 0x2d, 0x72, 0xa8, 0x61, 0x6a, 0x80, 0x22, 0x54,
		0x22, 0x91, 0x82, 0x50, 0xff, 0x66, 0xa4, 0x1b, 0xd2, 0xf8, 0x64, 0xa6, 0xa3, 0x8c, 0xc5, 0xb6,
		0x49, 0x9d, 0xc4, 0x3f, 0x7f, 0x2b, 0xd0, 0x9e, 0x1e, 0x0f, 0x8f, 0x58, 0x85, 0x93, 0x51, 0x24,
	};
	struct part p[2] = { { ent, 32 }, { nonce, 16 } };
	uint8_t out[128];
	uint32_t ok;

	instantiate(p, 2);
	p[0].p = ent_r;
	reseed(p, 1);
	ok = generate(out, 128, 0, 0) && generate(out, 128, 0, 0);
#ifdef CTRL_HOST
	out[0] ^= (uint8_t)rng_kat_flip;
#endif
	ok = ok && !memcmp(out, want, sizeof(want));
	memset(g.k, 0, sizeof(g.k));
	memset(g.v, 0, sizeof(g.v));
	g.ctr = 0;
	return ok;
}

/* ---- pools ---------------------------------------------------------------------------- */

static void put_u64(uint8_t *b, uint64_t v)
{
	uint32_t i;

	for (i = 0; i < 8; i++)
		b[i] = (uint8_t)(v >> (8U * i));
}

static void pool_start(void)
{
	uint8_t b = (uint8_t)g.src;

	cr_sha_start(&g.sha);
	cr_sha_add(&g.sha, &b, 1);
	g.n = g.fail = 0;
}

/* one sample: the health tests on its symbol, its 2 bytes into the hash */
static void take(uint32_t raw)
{
	uint32_t sym = raw & src_tab[g.src].mask;
	uint8_t b[8];

	if (g.n && sym == g.last) {
		if (++g.run >= src_tab[g.src].rct)
			g.fail |= F_RCT;
	} else {
		g.last = sym;
		g.run = 1;
	}
	if (g.n % APT_W == 0) {
		g.first = sym;
		g.cnt = 1;
	} else if (sym == g.first && ++g.cnt >= src_tab[g.src].apt) {
		g.fail |= F_APT;
	}
	b[0] = (uint8_t)raw;
	b[1] = (uint8_t)(raw >> 8);
	cr_sha_add(&g.sha, b, 2);
	if (++g.n % BLOCK_N == 0) {
		put_u64(b, uptime_us());
		cr_sha_add(&g.sha, b, 8);
	}
}

/* the pool complete: its digest kept (1) or thrown away (0) */
static uint32_t pool_end(void)
{
	uint32_t credit = g.n * src_tab[g.src].milli, i;

	if (credit < CREDIT_MIN)
		g.fail |= F_LOW;
	cr_sha_end(&g.sha, g.dig + 32U * g.got);
	if (g.fail) {
		for (i = 0; i < 3; i++)
			g.fails[g.src][i] += (g.fail >> i) & 1U;
		log_printf("rng: a %s pool failed:%s%s%s (thrown away)", src_tab[g.src].name,
			   g.fail & F_RCT ? " repetition count" : "",
			   g.fail & F_APT ? " adaptive proportion" : "", g.fail & F_LOW ? " credit" : "");
		return 0;
	}
	g.got++;
	g.pools++;
	g.credit_now += credit / 1000U;
	return 1;
}

/* ---- the collector ------------------------------------------------------------------------ */

static void rng_tick(int id, void *arg)
{
	(void)id;
	(void)arg;
	step();
}

/* the collector's timer: its first run after ms (0: a tick), then every ms */
static void arm(uint32_t ms)
{
	int id;

	if (g.timer)
		timer_stop(g.timer - 1);
	id = timer_start(ms ? ms * 1000U : TICK_US, TICK_US, rng_tick, 0);
	g.timer = id >= 0 ? id + 1 : 0;
	if (id < 0)
		log_printf("rng: no software timer (the collection waits for ctrl_rng_wait)");
}

static void go(uint32_t src);

static void wait_for(uint32_t ms)
{
	g.st = S_WAIT;
	g.src = CTRL_RNG_MIC;
	g.until = uptime_us() + (uint64_t)ms * 1000U;
	arm(ms);
}

static void mic_fail(int e)
{
	g.mic_errs++;
	g.mic_err = e;
	if (g.job == J_START && (e == MIC_EBUSY || e == MIC_EOPEN) && g.tries < MIC_TRIES) {
		g.tries++;
		log_printf("rng: microphone %s, again in 1 s (%lu of %lu)", mic_strerror(e), UL(g.tries),
			   UL(MIC_TRIES));
		wait_for(BUSY_MS);
		return;
	}
	log_printf("rng: microphone %s: VBAT instead", mic_strerror(e));
	go(CTRL_RNG_VBAT);
}

/* a collection from src, its pools from the first */
static void go(uint32_t src)
{
	int e;

	g.src = src;
	g.got = g.blocks = g.credit_now = 0;
	pool_start();
	if (src == CTRL_RNG_VBAT) {
		g.st = S_VBAT;
		return;
	}
	g.st = S_MIC;
	e = mic_open(MIC_GAIN);
	if (!e) {
		e = mic_start_block(own_mic_buf);
		if (e)
			mic_close();
	}
	if (e)
		mic_fail(e);
}

static void begin(uint32_t job, uint32_t src, const char *why, uint32_t reply)
{
	g.job = job;
	g.want = job == J_START ? 2U : 1U;
	g.tries = 0;
	g.why = why;
	g.reply = reply;
	g.t0 = uptime_us();
	arm(0);
	go(src);
}

static void rng_periodic(int id, void *arg)
{
	(void)id;
	(void)arg;
	(void)ctrl_rng_reseed(CTRL_RNG_VBAT, "periodic", 0);
}

/* the collection's end: the seed taken (ok) or the reseed counted as failed */
static void finish(uint32_t ok)
{
	struct caltime t;
	uint8_t nonce[20], up[8];
	uint32_t ms = (uint32_t)((uptime_us() - g.t0) / 1000U), raw[3] = { 0, 0, 0 }, i, job = g.job;
	struct part p[4];
	int id;

	if (g.timer)
		timer_stop(g.timer - 1);
	g.timer = 0;
	g.st = S_IDLE;
	g.job = J_NONE;
	put_u64(up, uptime_us());
	if (job == J_START) {
		(void)rtc_read(&t, raw);
		memcpy(nonce, up, 8);
		for (i = 0; i < 12; i++)
			nonce[8U + i] = (uint8_t)(raw[i / 4U] >> (8U * (i % 4U)));
		p[0] = (struct part){ g.dig, 64 };
		p[1] = (struct part){ nonce, sizeof(nonce) };
		p[2] = (struct part){ (const uint8_t *)LABEL, sizeof(LABEL) - 1U };
		p[3] = (struct part){ (const uint8_t *)BUILD_ID, sizeof(BUILD_ID) - 1U };
		instantiate(p, 4);
		log_printf("rng: ready: %s, 2 pools, credit %lu bits, %lu ms", src_tab[g.src].name,
			   UL(g.credit_now), UL(ms));
		id = timer_start(PERIOD_MS * 1000U, PERIOD_MS * 1000U, rng_periodic, 0);
		g.ptimer = id >= 0 ? id + 1 : 0;
		if (id < 0)
			log_printf("rng: no software timer: no reseeds every 600 s");
	} else if (ok) {
		p[0] = (struct part){ g.dig, 32 };
		p[1] = (struct part){ up, 8 };
		reseed(p, 2);
		g.reseeds++;
		log_printf("rng: reseed (%s): %s, credit %lu bits, %lu ms", g.why, src_tab[g.src].name,
			   UL(g.credit_now), UL(ms));
	} else {
		g.reseed_fails++;
		log_printf("rng: reseed (%s) failed: no good pool, the state kept", g.why);
	}
	if (ok) {
		g.last_src = g.src;
		g.credit = g.credit_now;
		g.seed_us = uptime_us();
	}
	if (job == J_RESEED && g.reply)
		log_bare("@@OWNRNG reseed rc=%lu src=%s credit=%lu ms=%lu", UL(ok), src_tab[g.src].name,
			 UL(ok ? g.credit_now : 0), UL(ms));
	memset(g.dig, 0, sizeof(g.dig));
	if (g.pend) {
		g.pend = 0;
		begin(J_RESEED, g.pend_src, g.pend_why, g.pend_reply);
	}
}

/* a full pool: the next pool (1: the same capture goes on), else the next
 * source or the end (0: whatever runs now was set up here, perhaps a
 * pending reseed's new capture) */
static uint32_t pool_done(void)
{
	uint32_t ok = pool_end();

	if (ok && g.got < g.want) {
		pool_start();
		return 1;
	}
	if (g.st == S_MIC)
		mic_close();
	if (ok) {
		finish(1);
	} else if (g.src == CTRL_RNG_MIC) {
		go(CTRL_RNG_VBAT);
	} else if (g.job == J_START) {
		log_printf("rng: no seed from the microphone or VBAT: all again in 10 s");
		g.tries = 0;
		wait_for(RETRY_MS);
	} else {
		finish(0);
	}
	return 0;
}

static void step(void)
{
	uint32_t raw, i;
	int r;

	if (g.st == S_WAIT) {
		if (uptime_us() >= g.until)
			go(g.src);
	} else if (g.st == S_VBAT) {
		raw = 0;
		(void)adc_vbat_read(&raw);
		take(raw);
		if (g.n == src_tab[g.src].pool)
			(void)pool_done();
	} else if (g.st == S_MIC) {
		r = mic_block_done();
		if (!r)
			return;
		if (r > 0 && ++g.blocks > MIC_SKIP) {
			for (i = 0; i < BLOCK_N; i++)
				take((uint16_t)own_mic_buf[i]);
			if (g.n == src_tab[g.src].pool && !pool_done())
				return;
		}
		if (r > 0)
			r = mic_start_block(own_mic_buf);
		if (r < 0) {
			mic_close();
			mic_fail(r);
		}
	}
}

/* ---- the interface (ctrl.h) ----------------------------------------------------------------- */

void ctrl_rng_boot(void)
{
	if (g.kat)
		return;
	g.kat = kat() ? 1U : 2U;
	if (g.kat != 1) {
		log_printf("rng: known answer test FAILED (HMAC_DRBG SHA-256): no random numbers");
		return;
	}
	log_printf("rng: known answer test passed (HMAC_DRBG SHA-256, NIST CAVP)");
	begin(J_START, CTRL_RNG_MIC, "start", 0);
}

uint32_t ctrl_rng_ready(void)
{
	return g.kat == 1 && g.ctr;
}

uint32_t ctrl_rng_wait(uint32_t max_ms)
{
	uint64_t t0 = uptime_us();

	ctrl_rng_boot();
	if (g.st == S_WAIT)
		g.until = 0;		/* a retry pending: now */
	while (g.kat == 1 && !g.ctr && g.job && uptime_us() - t0 < (uint64_t)max_ms * 1000U) {
		step();
		delay_ms(1);
	}
	return ctrl_rng_ready();
}

uint32_t ctrl_rng_reseed(uint32_t src, const char *why, uint32_t reply)
{
	if (!ctrl_rng_ready() || src > CTRL_RNG_VBAT)
		return 0;
	if (g.job) {
		g.pend = 1;
		g.pend_src = src;
		g.pend_why = why;
		g.pend_reply = reply;
		return 1;
	}
	begin(J_RESEED, src, why, reply);
	return 1;
}

uint32_t ctrl_rng_generate(uint8_t *out, uint32_t n, const uint8_t *add, uint32_t add_n)
{
	return g.kat == 1 && generate(out, n, add, add_n);
}

void ctrl_rng_status(void)
{
	static const char *const states[] = { "off", "collecting", "ready", "katfail", "limit" };
	uint32_t s = g.kat == 2 ? 3U : !g.kat ? 0U : !g.ctr ? 1U : g.ctr > RNG_RESEED_MAX ? 4U : 2U;

	log_bare("@@OWNRNG state=%s job=%s src=%s pools=%lu rct=%lu/%lu apt=%lu/%lu low=%lu/%lu "
		 "micerr=%lu last=%s reseeds=%lu reseedfail=%lu draws=%lu age=%lu credit=%lu",
		 states[s], g.job == J_START ? "start" : g.job ? "reseed" : "-",
		 g.ctr ? src_tab[g.last_src].name : "-", UL(g.pools), UL(g.fails[0][0]),
		 UL(g.fails[1][0]), UL(g.fails[0][1]), UL(g.fails[1][1]), UL(g.fails[0][2]),
		 UL(g.fails[1][2]), UL(g.mic_errs), g.mic_errs ? mic_strerror(g.mic_err) : "-",
		 UL(g.reseeds), UL(g.reseed_fails), UL(g.ctr ? g.ctr - 1U : 0),
		 UL(g.ctr ? (uint32_t)((uptime_us() - g.seed_us) / 1000000U) : 0), UL(g.credit));
}
#endif
