/*
 * host_rng.c: ctrl/ctrl_rng.c (plan 20 M8.0, the random generator of our
 * own controller) on the host, on virtual time, with fakes of the
 * microphone, the battery voltage ADC (VBAT) and the RTC. Compiled with
 * RNG_RESEED_MAX lowered to 16 (check.sh).
 *
 *   host_rng            the checks below; exit code 0 if all pass
 *   host_rng -v         with every log line
 *
 * Checks: HMAC_DRBG against NIST CAVP vectors (test/drbg-vectors.h: no
 * reseed without and with personalization and additional input, and the
 * procedure with a reseed of the pr_false file); a request above 1024 bytes
 * refused; the health tests at their cutoffs (repetition count: a run of
 * cutoff minus one passes, the cutoff fails; adaptive proportion: the first
 * symbol cutoff minus one times passes, the cutoff fails; microphone and
 * VBAT); the known answer test failing (a test hook): never ready, nothing
 * drawn; the start from the microphone (blocks thrown away, pools, credit,
 * the microphone closed); the microphone busy three times, then VBAT; busy
 * twice, then the microphone; a stuck microphone (both tests fail), then
 * VBAT; a microphone error and a sound starting during a capture, then
 * VBAT; both stuck: not ready, all again after 10 s; ctrl_rng_wait's bound
 * and its start of a pending retry; reseeds (the microphone, VBAT, a
 * microphone error during a reseed, a request kept while another runs,
 * every 600 s from VBAT only, a failed one keeping the state, the reply
 * lines); Generate refusing at the lowered reseed limit until a reseed;
 * OWN RNG's status line. Every microphone open is closed again.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctrl_rng.c"
#include "drbg-vectors.h"

#define N(a) (sizeof(a) / sizeof((a)[0]))

static int failures, checks, verbose;

static void check(int ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void check(int ok, const char *fmt, ...)
{
	va_list ap;

	checks++;
	printf("%s", ok ? "ok   " : "FAIL ");
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
	if (!ok)
		failures++;
}

/* ---- fakes of the platform ------------------------------------------------------------------ */

static uint64_t now_us;
static struct swt_set timers;

uint64_t uptime_us(void)
{
	return now_us;
}

void delay_ms(uint32_t ms)
{
	now_us += (uint64_t)ms * 1000U;
}

int timer_start(uint32_t delay_us, uint32_t period_us, swt_cb cb, void *arg)
{
	return swt_start(&timers, now_us, delay_us, period_us, cb, arg);
}

void timer_stop(int id)
{
	swt_stop(&timers, id);
}

uint32_t crit_enter(void)
{
	return 0;
}

void crit_exit(uint32_t saved)
{
	(void)saved;
}

static char logbuf[1 << 18];
static uint32_t log_n;
static char reply[600];

static void vlog(int bare, const char *fmt, va_list ap)
{
	char b[600];

	vsnprintf(b, sizeof(b), fmt, ap);
	if (bare)
		snprintf(reply, sizeof(reply), "%s", b);
	if (log_n + strlen(b) + 2 < sizeof(logbuf)) {
		memcpy(logbuf + log_n, b, strlen(b));
		log_n += (uint32_t)strlen(b);
		logbuf[log_n++] = '\n';
		logbuf[log_n] = 0;
	}
	if (verbose)
		printf("     | [%7.3f] %s\n", (double)now_us / 1e6, b);
}

void log_printf(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(0, fmt, ap);
	va_end(ap);
}

void log_bare(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(1, fmt, ap);
	va_end(ap);
}

static int has(const char *text)
{
	return strstr(logbuf, text) != 0;
}

static void log_clear(void)
{
	log_n = 0;
	logbuf[0] = 0;
	reply[0] = 0;
}

static uint32_t lcg_state = 12345;

static uint32_t lcg(void)
{
	lcg_state = lcg_state * 1103515245U + 12345U;
	return lcg_state >> 8;
}

uint32_t rtc_read(struct caltime *t, uint32_t raw[3])
{
	(void)t;
	raw[0] = 0x00012345;
	raw[1] = 0x00067890;
	raw[2] = 0x000ABCDE;
	return 1;
}

/* VBAT: raw codes near 650 with varied low bits; stuck: always the same */
static struct {
	uint32_t reads, stuck;
} fv;

uint32_t adc_vbat_read(uint32_t *raw)
{
	fv.reads++;
	*raw = fv.stuck ? 0x28AU : 640U + lcg() % 32U;
	return 4100;
}

/* the microphone: a block ends 32 ms after its start; busy: that many opens
 * refused with MIC_EBUSY; err_at = b: block b (1 = the first) ends in err;
 * stuck: every sample the same, else varied low bits */
int16_t own_mic_buf[MIC_BLOCK / 2U] __attribute__((aligned(4)));

static struct {
	uint32_t open, running, busy, opens, tries, closes, blocks, err_at, stuck;
	int err;
	uint64_t t0;
} fm;

int mic_open(uint32_t gain)
{
	fm.tries++;
	if (gain != 10U)
		return MIC_EARGS;
	if (fm.open)
		return MIC_EOPEN;
	if (fm.busy) {
		fm.busy--;
		return MIC_EBUSY;
	}
	fm.open = 1;
	fm.opens++;
	return 0;
}

int mic_start_block(void *buf)
{
	if (!fm.open)
		return MIC_ECLOSED;
	if (fm.running)
		return MIC_EDMA;
	if (buf != own_mic_buf)
		return MIC_EBUF;
	fm.running = 1;
	fm.t0 = now_us;
	return 0;
}

int mic_block_done(void)
{
	uint32_t i;

	if (!fm.running)
		return MIC_ECLOSED;
	if (now_us - fm.t0 < 32000U)
		return 0;
	if (fm.err_at && fm.blocks + 1U == fm.err_at)
		return fm.err;
	for (i = 0; i < MIC_BLOCK / 2U; i++)
		own_mic_buf[i] = (int16_t)(fm.stuck ? 0x0123 : (int32_t)(lcg() % 2400U) - 800);
	fm.blocks++;
	fm.running = 0;
	return 1;
}

void mic_close(void)
{
	if (fm.open)
		fm.closes++;
	fm.open = fm.running = 0;
}

const char *mic_strerror(int e)
{
	static const char *const s[] = { "ok", "busy", "args", "open", "closed", "l2", "rate",
					 "latch", "buf", "dma", "timeout", "audio" };

	return e <= 0 && -e < (int)N(s) ? s[-e] : "?";
}

/* ---- helpers --------------------------------------------------------------------------------- */

/* main context: timers for us of virtual time */
static void run_for(uint64_t us)
{
	uint64_t end = now_us + us;

	while (now_us < end) {
		now_us += 1000U;
		swt_run(&timers, now_us);
	}
}

/* run until ready or us; the virtual milliseconds it took, or -1 */
static long run_until_ready(uint64_t us)
{
	uint64_t t0 = now_us, end = now_us + us;

	while (!ctrl_rng_ready() && now_us < end) {
		now_us += 1000U;
		swt_run(&timers, now_us);
	}
	return ctrl_rng_ready() ? (long)((now_us - t0) / 1000U) : -1;
}

/* run until no collection runs (or us) */
static void run_until_idle(uint64_t us)
{
	uint64_t end = now_us + us;

	while ((g.job || g.pend) && now_us < end) {
		now_us += 1000U;
		swt_run(&timers, now_us);
	}
}

/* everything back to the power on state */
static void fresh(void)
{
	if (g.timer)
		timer_stop(g.timer - 1);
	if (g.ptimer)
		timer_stop(g.ptimer - 1);
	memset(&g, 0, sizeof(g));
	memset(&fm, 0, sizeof(fm));
	memset(&fv, 0, sizeof(fv));
	rng_kat_flip = 0;
	swt_init(&timers);
	log_clear();
}

static int mic_closed(void)
{
	return !fm.open && fm.opens == fm.closes;
}

/* ---- HMAC_DRBG against CAVP ------------------------------------------------------------------ */

static void t_cavp(void)
{
	struct part p[3];
	uint8_t out[128];
	uint32_t i, ok;

	printf("== HMAC_DRBG (SP 800-90A 10.1.2) against NIST CAVP (test/drbg-vectors.h)\n");
	for (i = 0; i < N(dv); i++) {
		p[0] = (struct part){ dv[i].ent, 32 };
		p[1] = (struct part){ dv[i].nonce, 16 };
		p[2] = (struct part){ dv[i].pers, dv[i].pers_n };
		instantiate(p, 3);
		if (dv[i].reseed) {
			p[0] = (struct part){ dv[i].ent_r, 32 };
			p[1] = (struct part){ dv[i].add_r, dv[i].add_r_n };
			reseed(p, 2);
		}
		ok = generate(out, 128, dv[i].add1, dv[i].add_n) &&
		     generate(out, 128, dv[i].add2, dv[i].add_n) && !memcmp(out, dv[i].out, 128);
		check(ok && g.ctr == 3, "%s: ReturnedBits (personalization %u bytes, additional input %u "
		      "bytes%s)", dv[i].name, dv[i].pers_n, dv[i].add_n,
		      dv[i].reseed ? ", one reseed" : "");
	}
	check(!generate(out, RNG_REQ_MAX + 1U, 0, 0) && g.ctr == 3 && generate(out, 128, 0, 0),
	      "a request above %u bytes refused (state unchanged), 128 bytes taken", RNG_REQ_MAX);
	memset(&g, 0, sizeof(g));
}

/* ---- the health tests ------------------------------------------------------------------------ */

#define POOL_MAX 1024U		/* the longest pool (VBAT) */

/* the first n symbols of a pool of src: sym[], raw values with other high
 * bits; its failure bits */
static uint32_t pool_of(uint32_t src, const uint8_t *sym, uint32_t n)
{
	uint32_t i;

	g.src = src;
	pool_start();
	for (i = 0; i < n; i++)
		take((uint32_t)sym[i] | (src == CTRL_RNG_MIC ? 0x0300U : 0x0280U));
	return g.fail;
}

/* filler: symbols 1..m-1 in turn (no symbol twice in a row, never 0) */
static void filler(uint8_t *sym, uint32_t m)
{
	uint32_t i;

	for (i = 0; i < POOL_MAX; i++)
		sym[i] = (uint8_t)(1U + i % (m - 1U));
}

/* symbol 0 n times in the window of APT_W at w, spread evenly, at its first
 * position too (runs of at most 3 for n up to 342) */
static void spread0(uint8_t *w, uint32_t n)
{
	uint32_t i;

	for (i = 0; i < APT_W; i++)
		if (i * n % APT_W < n)
			w[i] = 0;
}

/* a run of len symbols x at position 200 (its neighbours differ from x) */
static uint32_t rct_case(uint32_t src, uint32_t len)
{
	uint8_t sym[POOL_MAX];
	uint32_t m = src == CTRL_RNG_MIC ? 256U : 16U, i, x;

	filler(sym, m);
	x = sym[199] == 5 || sym[200 + len] == 5 ? 6U : 5U;
	if (sym[199] == x || sym[200 + len] == x)
		x = 7U;
	for (i = 0; i < len; i++)
		sym[200 + i] = (uint8_t)x;
	return pool_of(src, sym, APT_W);
}

/* the first window's first symbol (0) n times in it */
static uint32_t apt_case(uint32_t src, uint32_t n)
{
	uint8_t sym[POOL_MAX];

	filler(sym, src == CTRL_RNG_MIC ? 256U : 16U);
	spread0(sym, n);
	return pool_of(src, sym, APT_W);
}

/* a whole VBAT pool (2 windows): symbol 0 n1 times in the first, n2 times in
 * the second, each window starting with it */
static uint32_t apt_two(uint32_t n1, uint32_t n2)
{
	uint8_t sym[POOL_MAX];

	filler(sym, 16U);
	spread0(sym, n1);
	spread0(sym + APT_W, n2);
	return pool_of(CTRL_RNG_VBAT, sym, src_tab[CTRL_RNG_VBAT].pool);
}

static void t_health(void)
{
	uint32_t s;

	printf("== the health tests (SP 800-90B 4.4) at their cutoffs\n");
	for (s = 0; s < 2; s++) {
		uint32_t r = src_tab[s].rct, a = src_tab[s].apt;

		check(rct_case(s, r - 1U) == 0, "%s: a run of %u equal symbols passes", src_tab[s].name, r - 1U);
		check(rct_case(s, r) == F_RCT, "%s: a run of %u fails the repetition count test (only it)",
		      src_tab[s].name, r);
		check(apt_case(s, a - 1U) == 0, "%s: the first symbol %u times in the pool passes",
		      src_tab[s].name, a - 1U);
		check(apt_case(s, a) == F_APT, "%s: %u times fails the adaptive proportion test (only it)",
		      src_tab[s].name, a);
	}
	{
		uint32_t a = src_tab[1].apt;

		check(apt_two(a - 1U, a - 1U) == 0, "vbat: the window starts again after %u samples: %u times "
		      "in each of a pool's 2 windows passes", APT_W, a - 1U);
		check(apt_two(a - 1U, a) == F_APT, "vbat: %u times in the second window fails (only it)", a);
		check(apt_two(a, 1U) == F_APT, "vbat: %u times in the first window fails", a);
	}
	check(src_tab[0].rct == 6 && src_tab[0].apt == 55 && src_tab[1].rct == 26 && src_tab[1].apt == 342 &&
	      src_tab[0].mask == 0xFF && src_tab[1].mask == 0x0F,
	      "cutoffs: microphone 6 and 55 (low 8 bits), VBAT 26 and 342 (low 4 bits)");
	check(src_tab[0].pool == 512 && src_tab[1].pool == 1024 &&
	      src_tab[0].pool * src_tab[0].milli / 1000U == 1088 &&
	      src_tab[1].pool * src_tab[1].milli / 1000U == 424,
	      "a pool: microphone 512 samples, 1088 bits; VBAT 1024 samples, 424 bits (at least 320)");
	memset(&g, 0, sizeof(g));
}

/* ---- the collector --------------------------------------------------------------------------- */

static void t_kat_fail(void)
{
	uint8_t b[8];
	uint64_t t0;

	printf("== the known answer test failing (test hook)\n");
	fresh();
	rng_kat_flip = 1;
	ctrl_rng_boot();
	check(has("rng: known answer test FAILED") && !ctrl_rng_ready() && !g.job && !fm.tries,
	      "logged, not ready, no collection, the microphone never opened");
	t0 = now_us;
	check(!ctrl_rng_wait(2000) && now_us == t0, "ctrl_rng_wait returns 0 at once");
	check(!ctrl_rng_generate(b, 8, 0, 0) && !ctrl_rng_reseed(CTRL_RNG_VBAT, "test", 0),
	      "Generate and reseeds refused");
	ctrl_rng_status();
	check(strstr(reply, "@@OWNRNG state=katfail ") != 0, "OWN RNG: %s", reply);
}

static void t_mic_start(void)
{
	uint8_t a[32], b[32];
	long ms;

	printf("== the start from the microphone\n");
	fresh();
	ctrl_rng_boot();
	check(has("rng: known answer test passed") && !ctrl_rng_ready() && fm.open,
	      "the test passed, the microphone open, not ready yet");
	check(!ctrl_rng_generate(a, 8, 0, 0), "Generate refused before the first seed");
	ms = run_until_ready(2000000);
	check(ms >= 256 && ms <= 270, "ready after %ld ms: 4 blocks thrown away and 4 kept, 32 ms each", ms);
	check(fm.blocks == 8 && fm.opens == 1 && mic_closed() && !fv.reads,
	      "8 blocks, one open, closed again, no VBAT read");
	check(has("rng: ready: mic, 2 pools, credit 2176 bits"), "logged: the source, pools, credit");
	check(g.pools == 2 && g.last_src == CTRL_RNG_MIC && g.credit == 2176 && g.ptimer && !g.timer,
	      "2 pools kept, the 600 s timer on, the collector's off");
	check(ctrl_rng_generate(a, 32, 0, 0) && ctrl_rng_generate(b, 32, 0, 0) && memcmp(a, b, 32),
	      "two draws differ");
	ctrl_rng_status();
	check(strstr(reply, "@@OWNRNG state=ready job=- src=mic pools=2 rct=0/0 apt=0/0 low=0/0 micerr=0 "
		     "last=- reseeds=0 reseedfail=0 draws=2 age=0 credit=2176") != 0, "OWN RNG: %s", reply);
}

static void t_busy(void)
{
	long ms;

	printf("== the microphone busy at the start\n");
	fresh();
	fm.busy = 99;
	ctrl_rng_boot();
	ms = run_until_ready(6000000);
	check(ms >= 3000 + 1024 * 2 && ms <= 3000 + 1024 * 2 + 20,
	      "busy at the boot and 3 times a second later, then VBAT: ready after %ld ms", ms);
	check(fm.tries == 4 && !fm.opens && fv.reads == 2U * src_tab[1].pool && g.last_src == CTRL_RNG_VBAT,
	      "4 opens tried, %u VBAT reads, the seed from VBAT", fv.reads);
	check(has("rng: microphone busy, again in 1 s (3 of 3)") && has("rng: microphone busy: VBAT instead") &&
	      has("rng: ready: vbat, 2 pools, credit 848 bits"), "logged");
	check(g.mic_errs == 4 && g.mic_err == MIC_EBUSY, "4 microphone errors counted");

	fresh();
	fm.busy = 2;
	ctrl_rng_boot();
	ms = run_until_ready(6000000);
	check(ms >= 2000 + 256 && ms <= 2000 + 280 && g.last_src == CTRL_RNG_MIC && mic_closed() && !fv.reads,
	      "busy twice, then the microphone: ready after %ld ms, closed, no VBAT", ms);
}

static void t_stuck_mic(void)
{
	long ms;

	printf("== a stuck microphone\n");
	fresh();
	fm.stuck = 1;
	ctrl_rng_boot();
	ms = run_until_ready(3000000);
	check(ms > 0 && g.last_src == CTRL_RNG_VBAT && g.fails[0][0] == 1 && g.fails[0][1] == 1 &&
	      g.pools == 2, "the first microphone pool fails both tests, then VBAT: ready after %ld ms", ms);
	check(has("rng: a mic pool failed: repetition count adaptive proportion (thrown away)") &&
	      mic_closed() && fm.blocks == 6, "logged; the microphone closed after 6 blocks");
}

static void t_mic_errors(void)
{
	long ms;

	printf("== microphone errors during the capture\n");
	fresh();
	fm.err_at = 3;
	fm.err = MIC_ETIME;
	ctrl_rng_boot();
	ms = run_until_ready(3000000);
	check(ms > 0 && g.last_src == CTRL_RNG_VBAT && fm.blocks == 2 && mic_closed() &&
	      has("rng: microphone timeout: VBAT instead"), "a timeout in block 3: closed, VBAT at once "
	      "(ready after %ld ms)", ms);

	fresh();
	fm.err_at = 6;
	fm.err = MIC_EAUDIO;
	ctrl_rng_boot();
	ms = run_until_ready(3000000);
	check(ms > 0 && g.last_src == CTRL_RNG_VBAT && mic_closed() && g.pools == 2 &&
	      has("rng: microphone audio: VBAT instead"), "a sound starts during block 6 (the first "
	      "pool half full, thrown away): closed, 2 VBAT pools (ready after %ld ms)", ms);
}

static void t_both_stuck(void)
{
	uint64_t t0, t1;
	uint32_t tries, r;

	printf("== both sources stuck\n");
	fresh();
	fm.stuck = 1;
	fv.stuck = 1;
	ctrl_rng_boot();
	run_for(2000000);
	check(!ctrl_rng_ready() && g.st == S_WAIT && mic_closed() && g.fails[0][0] == 1 &&
	      g.fails[1][0] == 1 && has("rng: no seed from the microphone or VBAT: all again in 10 s"),
	      "not ready, both pools failed, waiting");
	tries = fm.tries;
	t0 = now_us;
	run_for(8000000);
	check(fm.tries == tries && !ctrl_rng_ready(), "nothing tried within the 10 s");
	fm.stuck = 0;
	fv.stuck = 0;
	while (fm.tries == tries && now_us < t0 + 10000000U)
		run_for(1000);
	t1 = g.until;
	check(fm.tries == tries + 1 && now_us >= t1 && now_us - t1 <= 1000U,
	      "the microphone again 10 s after the failure");
	check(run_until_ready(1000000) > 0 && g.last_src == CTRL_RNG_MIC, "then ready from the microphone");

	printf("== ctrl_rng_wait: its bound, a pending retry at once\n");
	fresh();
	fm.stuck = 1;
	fv.stuck = 1;
	t0 = now_us;
	r = ctrl_rng_wait(3000);
	check(!r && now_us - t0 >= 3000000U && now_us - t0 <= 3002000U,
	      "booted by the wait, both stuck: 0 after %lu ms (bound 3000)",
	      (unsigned long)((now_us - t0) / 1000U));
	run_for(100000);
	check(g.st == S_WAIT && mic_closed(), "the 10 s retry pending");
	fm.stuck = 0;
	t0 = now_us;
	r = ctrl_rng_wait(3000);
	check(r && now_us - t0 <= 300000U && g.last_src == CTRL_RNG_MIC,
	      "a wait starts it at once: ready from the microphone after %lu ms",
	      (unsigned long)((now_us - t0) / 1000U));
	check(mic_closed(), "the microphone closed");
}

static void t_reseeds(void)
{
	uint8_t b[16];
	uint32_t i, opens;

	printf("== reseeds\n");
	fresh();
	ctrl_rng_boot();
	run_until_ready(1000000);
	for (i = 0; i < 5; i++)
		(void)ctrl_rng_generate(b, 16, 0, 0);
	check(g.ctr == 6, "5 draws");
	check(ctrl_rng_reseed(CTRL_RNG_MIC, "radio start", 0) && fm.open, "a reseed from the microphone starts");
	run_until_idle(1000000);
	check(g.reseeds == 1 && g.ctr == 1 && mic_closed() && fm.blocks == 8 + 6 &&
	      has("rng: reseed (radio start): mic, credit 1088 bits"),
	      "one pool after 4 blocks thrown away; the counter back to 1, closed");
	check(ctrl_rng_reseed(CTRL_RNG_VBAT, "one", 1) && ctrl_rng_reseed(CTRL_RNG_MIC, "two", 1) && g.pend,
	      "a request while one runs is kept");
	run_until_idle(2000000);
	check(g.reseeds == 3 && has("rng: reseed (one): vbat, credit 424 bits") &&
	      has("rng: reseed (two): mic") && has("@@OWNRNG reseed rc=1 src=vbat credit=424 ms=1024") &&
	      mic_closed(), "both ran, in order, with their reply lines");
	opens = g.mic_errs;
	check(ctrl_rng_reseed(CTRL_RNG_MIC, "three", 0) && ctrl_rng_reseed(CTRL_RNG_MIC, "four", 0) && g.pend,
	      "a microphone reseed asked while one from the microphone runs is kept");
	run_until_idle(2000000);
	check(g.reseeds == 5 && g.mic_errs == opens && g.last_src == CTRL_RNG_MIC &&
	      has("rng: reseed (four): mic") && mic_closed(),
	      "the second one's capture started once, from the microphone (no driver error)");
	fm.err_at = fm.blocks + 2U;
	fm.err = MIC_EAUDIO;
	check(ctrl_rng_reseed(CTRL_RNG_MIC, "radio start", 0), "a reseed from the microphone, a sound starts");
	run_until_idle(2000000);
	check(g.reseeds == 6 && g.last_src == CTRL_RNG_VBAT && mic_closed(), "VBAT at once instead");
	fm.err_at = 0;
	fv.stuck = 1;
	check(ctrl_rng_reseed(CTRL_RNG_VBAT, "stuck", 1), "a reseed from a stuck VBAT");
	(void)ctrl_rng_generate(b, 16, 0, 0);
	i = g.ctr;
	run_until_idle(2000000);
	check(g.reseeds == 6 && g.reseed_fails == 1 && g.ctr == i && ctrl_rng_ready() &&
	      has("rng: reseed (stuck) failed: no good pool, the state kept") &&
	      has("@@OWNRNG reseed rc=0 src=vbat credit=0"), "failed, counted, logged, the state kept");
	fv.stuck = 0;
	opens = fm.opens;
	log_clear();
	run_for(600000000);
	check(has("rng: reseed (periodic): vbat") && fm.opens == opens, "every 600 s a reseed from VBAT "
	      "only (%u since the start)", g.reseeds - 6U);
	ctrl_rng_status();
	check(strstr(reply, "src=vbat") && strstr(reply, "reseedfail=1") && strstr(reply, "rct=0/1"),
	      "OWN RNG: %s", reply);
}

static void t_limit(void)
{
	uint8_t b[8];
	uint32_t i, ok = 1;

	printf("== Generate at the reseed limit (lowered to %u)\n", RNG_RESEED_MAX);
	fresh();
	ctrl_rng_boot();
	run_until_ready(1000000);
	for (i = 0; i < RNG_RESEED_MAX; i++)
		ok &= ctrl_rng_generate(b, 8, 0, 0);
	check(ok, "%u requests from one seed", RNG_RESEED_MAX);
	check(!ctrl_rng_generate(b, 8, 0, 0) && ctrl_rng_ready(), "the next refused");
	ctrl_rng_status();
	check(strstr(reply, "state=limit") != 0, "OWN RNG: %s", reply);
	(void)ctrl_rng_reseed(CTRL_RNG_VBAT, "test", 0);
	run_until_idle(2000000);
	check(ctrl_rng_generate(b, 8, 0, 0), "after a reseed drawn again");
}

/* the saved seed's use: additional input changes the output */
static void t_add(void)
{
	uint8_t k[32], v[32], a[32], b[32], s[32];
	uint32_t c;

	printf("== additional input (the saved seed's draw)\n");
	fresh();
	ctrl_rng_boot();
	run_until_ready(1000000);
	memcpy(k, g.k, 32);
	memcpy(v, g.v, 32);
	c = g.ctr;
	memset(s, 0x5A, sizeof(s));
	(void)ctrl_rng_generate(a, 32, s, 32);
	memcpy(g.k, k, 32);
	memcpy(g.v, v, 32);
	g.ctr = c;
	(void)ctrl_rng_generate(b, 32, 0, 0);
	check(memcmp(a, b, 32) != 0, "the same state, with and without a stored seed: different outputs");
}

int main(int argc, char **argv)
{
	verbose = argc >= 2 && !strcmp(argv[1], "-v");
	swt_init(&timers);
	t_cavp();
	t_health();
	t_kat_fail();
	t_mic_start();
	t_busy();
	t_stuck_mic();
	t_mic_errors();
	t_both_stuck();
	t_reseeds();
	t_limit();
	t_add();
	printf("\n%s: %d of %d checks failed\n", failures ? "FAILED" : "all random generator checks passed",
	       failures, checks);
	return failures ? 1 : 0;
}
