/*
 * platform.h: interfaces of the platform layer (interrupts, time base,
 * software timers, event queue and main loop, watchdog, heap, log).
 *
 * Contexts: "main" is the single foreground thread (SVC mode, stage 1 SVC
 * stack); "ISR" is irq_dispatch and the handlers it calls (IRQ mode, stage 1
 * IRQ stack, no nesting). Functions are main context only unless marked
 * "ISR safe".
 *
 * The pure modules (fmt.c, uptime.c, swtimer.c, evq.c, heap.c) touch no
 * hardware and are compiled for the host by firmware/test/host_units.c,
 * with crit_enter/crit_exit stubbed; caltime.c and cmdline.c likewise by
 * firmware/test/host_clock.c and test/host_cmd.c.
 */
#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdarg.h>
#include <stdint.h>

#ifndef BUILD_ID
#define BUILD_ID "unknown"
#endif
/* the commits since the tag platform-v1 (build.sh, from the build id); -1: not known */
#ifndef BUILD_NUM
#define BUILD_NUM (-1)
#endif

#define CPSR_I          0x80U
#define CPSR_F          0x40U
#define CPSR_MODE_MASK  0x1FU
#define CPSR_MODE_IRQ   0x12U
#define CPSR_MODE_SVC   0x13U

/* ---- cpu.S: ARM mode helpers (ARMv5 has no mrs/msr/mcr in Thumb) ------ */

/* Critical section: sets CPSR I, returns the previous CPSR; crit_exit
 * restores only the saved I bit, so sections nest. ISR safe. */
uint32_t crit_enter(void);
void crit_exit(uint32_t saved);
void cpu_irq_enable(void);		/* clear CPSR I */
void cpu_fiq_disable(void);		/* set CPSR F */
uint32_t cpu_get_cpsr(void);
uint32_t cpu_get_sp(void);
uint32_t cpu_get_sctlr(void);		/* CP15 c1 */
void cpu_wfi(void);			/* drain write buffer, wait for interrupt */
void cpu_code_patched(void);		/* clean+invalidate D, drain WB, invalidate I */
void cpu_drain_wb(void);		/* drain the write buffer (before a DMA reads RAM); ISR safe */
/* Read a word; returns 0 (and leaves *val) if the read takes a data abort,
 * which exc_data_abort skips while the probe is armed. */
uint32_t probe_read32(uint32_t addr, uint32_t *val);
/* The same for a halfword (ldrh); *val is zero extended. */
uint32_t probe_read16(uint32_t addr, uint32_t *val);
void irq_entry(void);			/* ARM IRQ entry, target of the redirect */

/* ---- fmt.c: printf style formatter ------------------------------------- */

/* Conversions d i u x X p s c %, flags '-' and '0', a decimal width, length
 * modifiers l and ll. Always NUL terminates (if size > 0); returns the
 * number of characters stored, not counting the NUL. */
int fmt_vsnprintf(char *buf, uint32_t size, const char *fmt, va_list ap);
int fmt_snprintf(char *buf, uint32_t size, const char *fmt, ...)
	__attribute__((format(printf, 3, 4)));

/* ---- log.c: UART0 log through stage 1 boot_print ----------------------- */

void log_init(void);			/* after time_init: lines get a time stamp */
/* Main context only: the line goes into the log ring (log.c) and waits
 * for room only if the ring is full. Called in any other CPU mode it drops
 * the line and counts it. */
void log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* No .bss use, no time stamp: for the hooks that run before .bss is set. */
void log_early(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* As log_printf, without the time stamp: replies to host commands, which
 * must start the line with "@@". */
void log_bare(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
uint32_t log_dropped(void);
uint32_t log_waits(void);		/* lines that waited for room in the ring */
#define LOG_RING 1024U			/* log ring bytes, power of two (logring.c) */
extern char log_ring[LOG_RING];
extern uint32_t log_ring_head, log_ring_tail, log_ring_waits;
void log_pump(void);			/* main loop: one chunk if UART0 is idle, never waits */
void log_flush(void);			/* send all of the ring now (blocks) */
/* BT=1 builds: n bytes into the ring as they are (no time stamp, no
 * newline), for reply lines longer than a log line (Bluetooth stage 1
 * events); main context only, like log_bare. */
void log_raw(const char *s, uint32_t n);
/* BT=1 builds: while fn is set, every log_bare line (with its newline,
 * n bytes, not NUL terminated) also goes to fn: the reply capture of the
 * app link over LE (plan 13); 0 ends it. Main context only. */
void log_set_capture(void (*fn)(const char *s, uint32_t n));

/* ---- uptime.c: 64 bit microseconds from the 22 bit timer A count ------- */

#define TIMER_A_RELOAD  0x1E8480U	/* 2,000,000 counts of 1 us, literal 0x29B7CC */

struct uptime {
	uint32_t last;			/* last count seen */
	uint64_t us;			/* microseconds accumulated */
};

void uptime_reset(struct uptime *u, uint32_t count);
/* Add the counts elapsed since the last call (down counter, reload
 * TIMER_A_RELOAD) and return the total. Correct while consecutive calls
 * are less than one counter period (2 s) apart. */
uint64_t uptime_advance(struct uptime *u, uint32_t count);

/* ---- caltime.c: calendar time <-> seconds since 2000-01-01 00:00:00 ---- */

#define CAL_EPOCH_YEAR  2000U
#define CAL_MAX_YEAR    2127U		/* RTC year field: 7 bits from 2000 */

struct caltime {
	uint16_t year;			/* 2000..2127 */
	uint8_t month;			/* 1..12 */
	uint8_t day;			/* 1..31 */
	uint8_t hour;			/* 0..23 */
	uint8_t min;
	uint8_t sec;
	uint8_t wday;			/* 0 = Sunday .. 6 = Saturday */
};

uint32_t cal_days_in_month(uint32_t year, uint32_t month);	/* 0 if month invalid */
int cal_valid(const struct caltime *t);		/* every field but wday in range */
uint32_t cal_to_seconds(const struct caltime *t);	/* t must be valid */
void cal_from_seconds(uint32_t s, struct caltime *t);	/* sets wday too */
uint32_t cal_weekday(const struct caltime *t);
/* "YYYY-MM-DD HH:MM:SS", nothing before or after; 0 ok (wday set), -1 bad */
int cal_parse(const char *s, struct caltime *t);
int cal_format(char *buf, uint32_t size, const struct caltime *t);

/* ---- cmdline.c: "@@TBX ..." host command lines on UART0 RX ------------- */

#define CMD_LINE_MAX      288		/* bytes per line including the NUL: "@@TBX ", the longest
					 * SETTINGS LOAD (14 + 240 hex digits for the 120 byte record
					 * of version 12, plan 24; 152 before) and room for 13 more
					 * record bytes; a BT CMD is 41 bytes. BT_LE_LINE (bt_host.h)
					 * is this minus 8 */
#define CMD_KEYLOG_MAX_S  3600U
#define CMD_TONE_MAX_MS   60000U
#define CMD_MP3BENCH_FRAMES 100U	/* MP3BENCH default frames */
#define CMD_MP3BENCH_MAX    3000U	/* more than the longest VOICE prompt (2752) */
#define CMD_SBCBENCH_FRAMES 200U	/* SBCBENCH default frames per clip */
#define CMD_SBCBENCH_MAX    10000U
#define CMD_SBCPLAY_S       10U		/* SBCPLAY default seconds */
#define CMD_SBCPLAY_MAX_S   3600U
#define CMD_SBCPLAY_PPM_MAX 1000	/* clock offset of the canned stream, +-ppm */
#define CMD_SBCPLAY_JITTER  10U		/* default ms of delivery jitter */
#define CMD_SBCPLAY_JITTER_MAX 200U
#define CMD_BRIGHT_MAX    15U		/* BRIGHT 1..15: the GD32's levels */
#define CMD_COLOUR_MAX    6U		/* COLOUR 0..6: FACE_CLOCK_COLOURS (app.h) */
#define CMD_FONT_MAX      4U		/* FONT 0..4: FACE_FONTS - 1 (app.h) */
/* CMD_COLOUR value2: no change, preset (value), hour or minute (value3 1:
 * auto, else value = 0xRRGGBB) */
enum { CMD_COLOUR_SHOW, CMD_COLOUR_PRESET, CMD_COLOUR_HOUR, CMD_COLOUR_MINUTE };
/* CMD_BRIGHTX value2 (plan 16 D9): BRIGHT AUTO (show), AUTO ON|OFF (value 1, 0),
 * NIGHT (value 1..15), TIMES (value from, value3 to, minutes of the day) */
enum { CMD_BRIGHTX_SHOW, CMD_BRIGHTX_AUTO, CMD_BRIGHTX_NIGHT, CMD_BRIGHTX_TIMES };

struct cmd_line {
	char buf[CMD_LINE_MAX];		/* the line, NUL terminated, when feed returns 1 */
	uint32_t n;
	uint32_t overflow;		/* dropping the rest of this line */
	uint32_t lines;			/* command lines completed */
	uint32_t dropped;		/* other or too long lines */
};

enum cmd_type {
	CMD_NONE, CMD_UPDATE, CMD_TIME, CMD_GETTIME, CMD_KEYLOG, CMD_STATUS,
	CMD_UNKNOWN, CMD_BADARGS, CMD_FILES, CMD_PLAY, CMD_MODE, CMD_SETTINGS,
	CMD_SETTINGS_RESET, CMD_TONE, CMD_BEEP, CMD_VOLUME, CMD_AUDIO, CMD_AUDIO_STOP,
	CMD_AUDIO_DUMP, CMD_AUDIO_PA, CMD_KEYCLICK, CMD_EFFECT, CMD_MP3BENCH, CMD_BTDUMP,
	CMD_SBCBENCH, CMD_SBCPLAY, CMD_SCREENSLICE, CMD_LOOPGAP, CMD_LOOPGAP_RESET,
	CMD_BT, CMD_CLOCK, CMD_CLOCK_SET, CMD_CLOCK_BOOT, CMD_SLOT, CMD_SLOT_SWAP,
	CMD_SLOT_SETUP, CMD_ALARM, CMD_INFO, CMD_BRIGHT, CMD_HOUR12, CMD_COLOUR, CMD_ANIM,
	CMD_FONT, CMD_BRIGHTX,
	/* plan 21 */
	CMD_MUSICDISP, CMD_VIS, CMD_FACE, CMD_LOUDNESS, CMD_SETTINGS_DUMP, CMD_SETTINGS_LOAD,
	CMD_AUTOCONN,			/* plan 23 */
	CMD_POWER,			/* POWER RESTART (value 1) | OFF (value 0) */
	/* plan 20 M2 (CTRL=own builds only) */
	CMD_OWN,
};

/* CMD_VIS value2 bit 0: value is a style (0..5), bit 1: value3 is the colour mode (1
 * rainbow, 0 clock); CMD_FACE value2: 0 show, 1 value is the face, 2 NIGHT (value 1 on, 0
 * off); CMD_LOUDNESS and CMD_AUTOCONN value2 0 show, 1 value 1 on, 0 off; CMD_MUSICDISP
 * value2 0 show, 1 value 0 clock, 1 anim, 2 vis */
enum { CMD_VIS_STYLE = 1, CMD_VIS_COLOUR = 2 };
#define CMD_VIS_MAX   11U		/* VIS 0..11: VIS_STYLES - 1 (app.h) */
#define CMD_FACE_MAX  5U		/* FACE 0..5: FACES - 1 (app.h) */

struct cmd {
	enum cmd_type type;
	char name[16];			/* first word after "@@TBX " */
	struct caltime time;		/* CMD_TIME */
	uint32_t value;			/* CMD_KEYLOG seconds, CMD_PLAY animation or prompt,
					 * CMD_TONE Hz, CMD_BEEP / VOLUME / AUDIO_PA /
					 * KEYCLICK value, CMD_MP3BENCH prompt,
					 * CMD_CLOCK_SET / CLOCK_BOOT MHz (120, 240),
					 * CMD_BRIGHT / HOUR12 / COLOUR / FONT / BRIGHTX value, CMD_ANIM
					 * 1 next, 0 previous */
	uint32_t value2, value3;	/* CMD_TONE ms and sample rate (0: default);
					 * CMD_MP3BENCH frames */
	char arg[16];			/* CMD_PLAY file name, CMD_MODE mode name (CMD_EFFECT:
					 * value is the effect, 0..3) */
	int32_t ivalue;			/* CMD_SBCPLAY ppm (value seconds, value2
					 * jitter ms, value3 clip); CMD_SBCBENCH,
					 * CMD_SCREENSLICE: value */
	/* CMD_BT (BT=1 builds; CTRL=own builds for PEEK): value = offset of the
	 * words after "BT" in the line, parsed by bt/bt_hci.c (bt/bt_peek.c);
	 * CMD_OWN (CTRL=own builds) the same after "OWN", ctrl/ctrl_cmd.c; CMD_ALARM the same for the words
	 * after "ALARM", parsed by app/alarm.c; CMD_SETTINGS_LOAD the offset of
	 * the hex digits, parsed by app/commands.c */
};

/* Feed one byte; 1 when l->buf holds a complete "@@TBX ..." line. */
uint32_t cmd_line_feed(struct cmd_line *l, uint8_t c);
void cmd_parse(const char *line, struct cmd *c);

/* ---- swtimer.c: software timers, run in main context ------------------- */

#define SWT_MAX 16

typedef void (*swt_cb)(int id, void *arg);

struct swt {
	uint64_t due;			/* uptime in us */
	uint32_t period;		/* us, 0 = one shot */
	swt_cb cb;
	void *arg;
	uint32_t active;
};

struct swt_set {
	struct swt t[SWT_MAX];
	uint64_t next_due;		/* earliest due of the active timers */
	uint32_t fired;
	uint32_t resynced;		/* periodic timers that fell a period behind */
};

void swt_init(struct swt_set *s);
/* Returns the timer id or -1 if all SWT_MAX are in use. */
int swt_start(struct swt_set *s, uint64_t now, uint32_t delay_us,
	      uint32_t period_us, swt_cb cb, void *arg);
void swt_stop(struct swt_set *s, int id);
/* Run the callbacks of every timer due at now; returns how many ran. */
uint32_t swt_run(struct swt_set *s, uint64_t now);
uint64_t swt_next_due(const struct swt_set *s);	/* ISR safe */

/* ---- evq.c: event ring ------------------------------------------------- */

#define EVQ_SIZE 32			/* power of two */

struct event {
	uint16_t type;
	uint16_t aux;
	uint32_t arg;
};

struct evq {
	struct event buf[EVQ_SIZE];
	uint32_t head;			/* next slot to write */
	uint32_t tail;			/* next slot to read */
	uint32_t posted;
	uint32_t dropped;
	uint32_t max_depth;
};

void evq_init(struct evq *q);
int evq_post(struct evq *q, uint16_t type, uint16_t aux, uint32_t arg);	/* ISR safe; -1 if full */
int evq_get(struct evq *q, struct event *e);	/* 1 if an event was taken */
uint32_t evq_depth(struct evq *q);		/* ISR safe */

/* ---- heap.c: first fit allocator with coalescing ----------------------- */

struct heap {
	uint8_t *base;
	uint32_t size;
	uint32_t used;			/* bytes in used blocks, headers included */
	uint32_t peak;
	uint32_t fails;
	uint32_t bad_frees;
};

struct heap_stats {
	uint32_t total;			/* bytes managed */
	uint32_t used;			/* bytes in used blocks, headers included */
	uint32_t free;			/* bytes in free blocks, headers included */
	uint32_t largest;		/* largest allocation that would succeed */
	uint32_t used_blocks;
	uint32_t free_blocks;
	uint32_t peak;
	uint32_t fails;
	uint32_t bad_frees;
};

#define HEAP_ALIGN 8
#define HEAP_HDR   8

void heap_init(struct heap *h, void *base, uint32_t size);
void *heap_alloc(struct heap *h, uint32_t n);	/* NULL for 0 or no room */
void heap_free(struct heap *h, void *p);	/* NULL ignored, bad pointers counted */
void heap_get_stats(struct heap *h, struct heap_stats *st);
int heap_check(struct heap *h);		/* 0 if consistent, else a negative code */

/* ---- time.c: timers A and B, uptime, tick, delays ---------------------- */

#define TICK_RELOAD_VENDOR 10		/* 0x29B7A2: 0x400038 = 10, gives 909 Hz on the unit */
#define TICK_RELOAD 9			/* period = reload + 1 counts at 10 kHz: 1000 Hz (notes 3.6.3) */
#define TICK_HZ_EXPECTED   1000UL		/* inferred, see time.c */

void timer_a_start(void);		/* no .bss use: called from the DrvLib hook */
uint32_t timer_a_count(void);		/* no .bss use */
void time_init(void);			/* uptime 0 = now */
uint64_t uptime_us(void);		/* ISR safe */
uint32_t uptime_ms(void);		/* ISR safe */
void delay_us(uint32_t us);		/* busy wait, feeds the watchdog */
void delay_ms(uint32_t ms);

enum tick_mode { TICK_NONE, TICK_IRQ, TICK_POLLED };

void tick_timer_start(uint32_t reload);
/* Polled look at timer B with its IRQ line masked: counts pending flags in
 * window_us and logs what it saw. Returns the estimated rate in Hz (0 if no
 * flag was seen). */
uint32_t tick_preflight(uint32_t window_us);
void time_attach_irqs(void);		/* attach the timer A and B ISRs */
void tick_set_mode(enum tick_mode m);
enum tick_mode tick_get_mode(void);
uint32_t tick_count(void);		/* ISR safe */
uint32_t tick_reload(void);
uint32_t timer_a_wraps(void);		/* ISR safe */
/* Called from the tick ISR with the new tick count, then cleared. */
void tick_call_once(void (*fn)(uint32_t tick));
void tick_poll(void);			/* polled mode: the tick ISR's work */
void time_run_timers(void);		/* EV_TIMERS handler: run due timers */

/* ---- irq.c: IRQ redirect and dispatch ---------------------------------- */

#define IRQ_L2DMA   0			/* L2 DMA completion (stage 1 0x800B34 -> 0x801EA8) */
#define IRQ_TIMER_A 19
#define IRQ_TIMER_B 20

struct irq_patch {
	uint32_t addr;
	uint32_t old;			/* stage 1 word (boot0.bin) */
	uint32_t new;
};

extern const struct irq_patch irq_patch_table[4];

void irq_mask_all(void);		/* 0x401000 = 0, 0x401004 = 0, CPSR F */
void irq_probe_vectors(void);		/* log the words at VA 0x0..0x1C */
int irq_install(void);			/* write the redirect; 0 ok, -1 refused */
void irq_attach(uint32_t line, void (*fn)(void));
void irq_line_enable(uint32_t line);
void irq_line_disable(uint32_t line);
void irq_dispatch(void);		/* called by irq_entry (cpu.S) */
uint32_t irq_count(uint32_t line);
uint32_t irq_entries(void);
uint32_t irq_spurious(void);
uint32_t irq_spurious_bits(void);

/* ---- wdt.c: watchdog ----------------------------------------------------- */

#define WDT_TIMEOUT_VENDOR 6UL		/* app_wdt_start 0x2044BE: movs r0, #6 */

uint32_t wdt_read(void);
void wdt_start(uint32_t t);		/* vendor app_wdt_start: stop, then start(t) */
void wdt_feed(void);			/* at most once per ms; no-op when feeding is off */
void wdt_feeding(uint32_t on);
uint32_t wdt_feeds(void);

/* ---- updater.c: in-firmware updater over UART0 (README "Updater") ------ */

struct upd_link_stats {
	uint32_t ok;			/* UART0 RX set up */
	uint32_t bytes;			/* bytes received */
	uint32_t ignored;		/* bytes that were not part of the magic line */
	uint32_t magic;			/* magic lines matched */
	uint32_t cmds;			/* "@@TBX ..." command lines handed on */
	uint32_t index;			/* RX ring read index */
	uint32_t flags;			/* UART0 status flags seen and acknowledged */
	uint32_t status;		/* UART0 status register now */
};

void upd_init(void);			/* running slot, erase path thunk, UART0 RX on; after log_init */
/* The slot update mode writes (plan 11): the running one, UPD_SLOT_A or
 * UPD_SLOT_B (updproto.h), from the XIP window and the file table */
uint32_t upd_running_slot(void);
/* The XIP window register as read at upd_init (the flash offset of the
 * booted PROG): slot.c lets Bluetooth write only if it equals the table */
uint32_t upd_xip_slot(void);
/* Main loop: read UART0 RX; on "@@TBX UPDATE\n" enter update mode (never
 * returns: the unit resets at its end). */
void upd_poll(void);
void upd_get_stats(struct upd_link_stats *s);
/* Other "@@TBX ..." lines (cmdline.c) go to fn, in main context, from
 * upd_poll; without a handler they are only counted. */
void upd_set_cmd_handler(void (*fn)(const char *line));
/* Called by upd_start just before update mode (flash code, IRQs still on):
 * a weak empty default in updater.c, the audio driver's in audio.c
 * (amplifier off, DMA stopped). */
void upd_before_update(void);

/* The erase path thunk patch of upd_init (updater.c, stage1.h): flash.c
 * checks it before every erase, as the updater's RAM code does. */
extern const struct irq_patch upd_thunk_patch;

/* ---- flash.c: SPI flash access through the stage 1 page API ------------- */

/* Reads: anywhere in the chip. Erase and write: only the settings store
 * region, (Bluetooth stage 2) the key region and (plan 11, README
 * "Bluetooth update") the trial record sector, the inactive slot of ours
 * and the file table sector (README "Flash map"), each through its own
 * functions, checked before every stage 1 call. Each
 * stage 1 call runs with CPSR I set and 0x401000 = 0 (XIP is paused while
 * it runs and every ISR lives in the flash window), one call per 1 KiB
 * read chunk, 4 KiB erase or 256 byte page write. Main context only. */
#define FLASH_SIZE         0x01000000U
#define FLASH_PAGE         256U
#define FLASH_SECTOR       4096U
#define FLASH_READ_CHUNK   1024U	/* bytes per stage 1 read call */
#define FLASH_STORE_START  0x00C1C000U	/* last 4 sectors of MOVIE, erased and unused */
#define FLASH_STORE_SIZE   0x00004000U
#define FLASH_KEYS_START   0x00C18000U	/* Bluetooth keys: 4 sectors of MOVIE below the store */
#define FLASH_KEYS_SIZE    0x00004000U
#define FLASH_TRIAL_START  0x00C17000U	/* plan 11 trial record: the sector of MOVIE below the keys */
#define FLASH_TRIAL_SIZE   0x00001000U
#define FLASH_TABLE        0x00006000U	/* file table sector (stage 1 reads its first 2 pages) */
#define FLASH_TABLE_BYTES  0x00000200U
#define FLASH_VOICE_START  0x0012A000U	/* the VOICE file (golden entry 3), plan 15 */
#define FLASH_VOICE_SIZE   0x00596000U	/* its reserved size: ends at the stock slot */

#define EV_FLASH      2			/* a flash operation failed: aux = op | err << 8, arg = address */

enum flash_op { FLASH_OP_READ, FLASH_OP_ERASE, FLASH_OP_WRITE, FLASH_OPS };
enum flash_err {
	FLASH_OK, FLASH_E_BOUNDS, FLASH_E_ALIGN, FLASH_E_PATCH, FLASH_E_STAGE1,
	FLASH_E_VERIFY, FLASH_E_TABLE,
};

struct flash_stats {
	uint32_t calls[FLASH_OPS];	/* stage 1 calls (read chunks, erases, page writes) */
	uint32_t bytes_read;
	uint32_t retries;		/* extra stage 1 tries of an erase or write */
	uint32_t refused;		/* erase or write outside its region, unaligned, no patch, a
					 * table content refused */
	uint32_t errors;		/* stage 1 failure or read back mismatch */
	uint32_t max_off_us[FLASH_OPS];	/* longest time with IRQs off per stage 1 call */
	uint32_t last_op, last_err, last_addr;
};

void flash_init(void);			/* log the store region and the patch; EV_FLASH handler */
/* 1 ok. The access attribute: GCC refuses a read larger than dst (a
 * 20 byte read into a 16 byte buffer let it drop slot_switch's body,
 * plan 11 step 5.3) */
uint32_t flash_read(uint32_t addr, void *dst, uint32_t len) __attribute__((access(write_only, 2, 3)));
uint32_t flash_store_range_ok(uint32_t addr, uint32_t len);	/* inside the store */
enum flash_err flash_store_erase(uint32_t addr);	/* one 4 KiB sector, read back blank */
enum flash_err flash_store_write(uint32_t addr, const void *page);	/* one page, read back */
/* Bluetooth stage 2: the key region (bt/bt_port.c's key store) */
uint32_t flash_keys_range_ok(uint32_t addr, uint32_t len);	/* inside the key region */
enum flash_err flash_keys_erase(uint32_t addr);	/* one 4 KiB sector, read back blank */
/* len bytes at addr, any alignment (pages of 0xFF with the new bytes),
 * those bytes read back */
enum flash_err flash_program_bytes(uint32_t addr, const void *src, uint32_t len);
/* Plan 11: the trial record sector (app/slot.c): the sector erased, or
 * bytes at an offset inside it programmed as above */
uint32_t flash_trial_range_ok(uint32_t addr, uint32_t len);
enum flash_err flash_trial_erase(void);
enum flash_err flash_trial_program(uint32_t off, const void *src, uint32_t len);
/* Plan 11: the slots. Set once at boot (app/slot.c) from the running slot,
 * checked against the file table, and the stock program's offset: the
 * inactive slot is the other of SLOT_A and SLOT_B, unless it overlaps the
 * stock program or a BOARD copy; nothing (0) if running is not one of
 * them. Later calls change nothing. Returns the inactive slot. */
uint32_t flash_slots_set(uint32_t running, uint32_t stock);
uint32_t flash_slot_inactive(void);	/* 0: none */
uint32_t flash_slot_range_ok(uint32_t addr, uint32_t len);	/* inside the inactive slot */
/* The Bluetooth update only (platform/updstep.c through bt/bt_upd.c; check.py
 * checks the callers): one 4 KiB sector read back blank, one page read back */
enum flash_err flash_slot_erase(uint32_t addr);
enum flash_err flash_slot_write(uint32_t addr, const void *page);
/* The file table sector, slottab.c's operation op (SLOT_TAB_*) on the table
 * read here: the first 512 bytes read, the rest of the sector must be
 * blank, the new table built by slot_table_build (with the running slot of
 * flash_slots_set), the entries of the stock files checked unchanged; then
 * the sector erased, the 2 pages written and read back, up to 3 times.
 * work: 1 KiB of the caller's RAM, used as scratch. FLASH_E_TABLE: the
 * table was refused (*why = SLOT_TAB_E_*), nothing written. Only app/slot.c
 * (check.py checks the callers). */
enum flash_err flash_table_rewrite(uint32_t op, uint8_t *work, uint32_t *why);
/* the same checks, no write (slot.c: SWITCH tries it before the trial record) */
enum flash_err flash_table_check(uint32_t op, uint8_t *work, uint32_t *why);
/* Plan 14, the maintenance helper (MAINT builds only; README "Maintenance
 * helper"): reads of the asset regions are refused (flash_read: GIF, FONT,
 * VOICE, MOVIE below the trial sector, PIC, ALARM, DIVM), and one more
 * write region, set once at boot (app/slot.c) from the slot that runs
 * (the XIP window and the table's PROG agree): running the stock slot
 * SLOT_STOCK, slot A (RELOCATE copies the helper there); running slot A
 * or B, the stock slot (WRITE STOCK); else none. Gone after a table write
 * of SWAP, RELOCATE or BACK (the next boot runs another program). The
 * table operations RELOCATE and BACK are refused by every other build. */
#ifndef MAINT
#define MAINT 0
#endif
uint32_t flash_maint_set(uint32_t running);	/* returns the region set, 0: none */
uint32_t flash_maint_region(void);
uint32_t flash_maint_range_ok(uint32_t addr, uint32_t len);
/* Only bt/bt_upd.c's upds_hal_erase, upds_hal_write and app/slot.c's
 * copy_sector (check.py checks the callers) */
enum flash_err flash_maint_erase(uint32_t addr);
enum flash_err flash_maint_write(uint32_t addr, const void *page);
uint32_t flash_asset_range(uint32_t addr, uint32_t len);	/* 1: touches an asset region */
/* Plan 15 (WRITE VOICE, analysis/app/15-alarm-sounds-plan.md 3.6): inside
 * [FLASH_VOICE_START, + FLASH_VOICE_SIZE) (every build). In the helper
 * the one asset range flash_read takes (whole reads inside it only: the
 * update link's blank check, verify and CRC, the VOICE check), and its
 * erase and page write (MAINT builds only; only bt/bt_upd.c's
 * upds_hal_erase and upds_hal_write, check.py checks the callers) */
uint32_t flash_voice_range_ok(uint32_t addr, uint32_t len);
enum flash_err flash_voice_erase(uint32_t addr);	/* one 4 KiB sector, read back blank */
enum flash_err flash_voice_write(uint32_t addr, const void *page);	/* one page, read back */
void flash_get_stats(struct flash_stats *s);
const char *flash_err_name(uint32_t err);

/* ---- slottab.c: our two program slots, the file table operations and the
 * trial record (plan 11, README "Bluetooth update"); pure ---------------- */

#define SLOT_A        0x007A0000U	/* our slot A (PROG1 in the golden table) */
#define SLOT_B        0x009E0000U	/* our slot B: the end of LEAVE (plan 11 D1) */
#define SLOT_SIZE     0x000DF000U
#define SLOT_STOCK    0x006C0000U	/* the stock program (PROG in the golden table) */
#define SLOT_BOARD    0x0079F000U	/* the two BOARD copies, 4 KiB each */
#define SLOT_BOAR1    0x0087F000U
#define SLOT_LEAVE    0x008D0000U	/* LEAVE, shortened by the setup to end at SLOT_B */
#define SLOT_HEADER   "TIMEBOX custom PROG "	/* our image starts with it (app/main.c) */
#define SLOT_HEADER_LEN 20U
#define SLOT_STOCK_ID "PROGV1.0.0.8"	/* the stock program starts with it */

enum slot_tab_op { SLOT_TAB_SETUP = 1, SLOT_TAB_SWAP, SLOT_TAB_RELOCATE, SLOT_TAB_BACK };
enum slot_tab_err {
	SLOT_TAB_OK, SLOT_TAB_E_OP, SLOT_TAB_E_COUNT, SLOT_TAB_E_NAMES, SLOT_TAB_E_LAYOUT,
	SLOT_TAB_E_TAIL, SLOT_TAB_E_RUNNING, SLOT_TAB_E_DONE, SLOT_TAB_E_NOTSET,
	SLOT_TAB_E_SECTOR, SLOT_TAB_E_STOCK,
	SLOT_TAB_E_LEAVE,		/* SETUP: LEAVE used at most the shortened size (plan 14) */
};
/* Plan 14 (the helper): RELOCATE takes the 14 entry table with the golden
 * names (PROG at SLOT_STOCK, entries 4 to 7 PROG, BOARD, PROG1, BOAR1:
 * the stock updater put the helper at SLOT_STOCK) and running SLOT_STOCK,
 * and swaps the names of entries 4 and 6 and of 5 and 7: the table the
 * stock updater leaves on a unit that never had a vendor update (PROG at
 * slot A). BACK takes a table of ours (14 entries with PROG at slot A, or
 * 15 with PROGB) with PROG at running (A or B) and gives the golden
 * table: the golden names of entries 4 to 7, LEAVE at its golden size
 * (its used bytes keeping their distance to the end, as SETUP did), no
 * entry 14; every other byte as found. */
/* The new 512 byte table for op from the old one (FLASH_TABLE_BYTES each),
 * if the old one is a table we know: the golden layout of 14 entries (PROG
 * and PROG1, BOARD and BOAR1 named either way) for SETUP, with PROGB added
 * by a SETUP for SWAP, the entry named PROG at running. SETUP: a 15th entry
 * PROGB (the PROG entry with the name PROGB and the offset SLOT_B), LEAVE
 * shortened to end at SLOT_B. SWAP: the names PROG and PROGB exchanged.
 * Nothing else changes. SLOT_TAB_OK or the reason. */
uint32_t slot_table_build(uint32_t op, uint32_t running, const uint8_t *old, uint8_t *out);
const char *slot_tab_err_name(uint32_t e);
/* The flash offset of the entry named name in a raw table, 0 if none */
uint32_t slot_table_find(const uint8_t *raw, const char *name);
/* CRC32 as zlib.crc32(p, crc) (bitwise, no table) */
uint32_t slot_crc32(uint32_t crc, const uint8_t *p, uint32_t n);

/* Trial record (FLASH_TRIAL_START, page programs only between trials):
 *   +0  u32 magic SLOT_TRIAL_MAGIC (a SWITCH of the update link) or
 *       SLOT_TRIAL_MAGIC_HAND (a swap by hand), +4 u32 slot on trial, +8 u32
 *       generation, +12 u32 CRC32 of +0..+11 (written in one page program)
 *   +16 one byte per boot of the trial slot, 0 = counted (16 bytes)
 *   +32 u32 not 0xFFFFFFFF: confirmed
 *   +36 u32 not 0xFFFFFFFF: closed (the trial ended without confirmation)
 *   +256 change notes: u32 slot each (64), one per Bluetooth link that
 *       changed that slot; a slot with a note is not swapped to by hand
 * Any other byte of the sector stays 0xFF. */
#define SLOT_TRIAL_MAGIC  0x54584254U	/* "TBXT" */
#define SLOT_TRIAL_MAGIC_HAND 0x4D584254U	/* "TBXM" */
#define SLOT_TRIAL_BYTES  40U
#define SLOT_TRIAL_MARKS  16U
#define SLOT_TRIAL_MARK_AT  16U
#define SLOT_TRIAL_CONF_AT  32U
#define SLOT_TRIAL_CLOSE_AT 36U
#define SLOT_TRIAL_BOOTS  3U		/* boots without confirmation before the revert (D3) */
#define SLOT_NOTES_AT     256U
#define SLOT_NOTES        64U

enum slot_trial_state {
	SLOT_TRIAL_NONE, SLOT_TRIAL_DAMAGED, SLOT_TRIAL_OPEN, SLOT_TRIAL_CONFIRMED,
	SLOT_TRIAL_CLOSED,
};
enum slot_trial_action { SLOT_ACT_NONE, SLOT_ACT_COUNT, SLOT_ACT_REVERT, SLOT_ACT_CLOSE };

struct slot_trial {
	uint32_t state;			/* enum slot_trial_state */
	uint32_t slot, gen, marks;	/* OPEN, CONFIRMED, CLOSED */
	uint32_t hand;			/* 1: started by a swap by hand (TBXM) */
};

void slot_trial_parse(const uint8_t *rec, struct slot_trial *t);	/* SLOT_TRIAL_BYTES */
/* 16 bytes; hand: the magic of a swap by hand */
void slot_trial_header(uint8_t *out, uint32_t slot, uint32_t gen, uint32_t hand);
/* What the boot does with the record (README "Bluetooth update", D3) */
uint32_t slot_trial_action(const struct slot_trial *t, uint32_t running);
const char *slot_trial_name(uint32_t state);
/* notes: the 256 bytes at SLOT_NOTES_AT. 1: slot has a note */
uint32_t slot_notes_has(const uint8_t *notes, uint32_t slot);
uint32_t slot_notes_used(const uint8_t *notes);	/* index of the first free note */

/* ---- cpuclk.c: the clock step (Bluetooth stage 4a, README "Clock") ----- */

#define CLK_HZ_240       240000000U	/* the stock operating point (app_set_cpu_240mhz 0x20D704) */
#define CLK_LOOP_N       20000U		/* measurement loop iterations */
#define CLK_LOOP_CYCLES  34U		/* cycles per iteration: 30 nops, subs, taken bne (3) */
#define CLK_POLL_MAX     1000000U	/* busy bit polls before the step gives up */

/* The stage 1 UART state the divisor rewrite reads (stage1.h
 * S1_UART_OPEN_MASK, S1_UART_BAUD_TABLE), copied before the step so the
 * RAM code reads no stage 1 address. */
struct clk_uarts {
	uint32_t mask;			/* bit n: UART n open */
	uint32_t baud[3];
};

/* RAM code (section .clockram, check.py): callable at any time after
 * platform_early_init, also with the clock changing. */
uint32_t clk_ram_periph_hz(uint32_t pll);	/* peripheral clock of a 0x400004 value */
uint32_t clk_ram_uart_div(uint32_t periph_hz, uint32_t baud);	/* divisor field, as stock */
uint32_t clk_ram_at_240(uint32_t pll);		/* already at the stock operating point */
uint32_t clk_ram_path_ok(uint32_t pll);		/* a state the copied stock path starts from */
/* The stock sequence; IRQs off, no flash access. 0 done, else the 1 based
 * number of the busy wait that did not end (CLK_POLL_MAX polls). */
uint32_t clk_ram_switch_240(const struct clk_uarts *u);

struct cpuclk_meas {
	uint32_t pll, flash;		/* 0x400004, 0x400018 */
	uint32_t u0, u2;		/* UART0 and UART2 divisor fields [15:0], 0 if not open */
	uint32_t periph_hz;		/* from 0x400004 */
	uint32_t mask;			/* stage 1 UART open mask */
	uint32_t ram_us, xip_us;	/* CLK_LOOP_N iterations from RAM, from flash */
	uint32_t cpu_mhz, xip_mhz;	/* CLK_LOOP_N * CLK_LOOP_CYCLES / us */
	uint32_t tick_hz;		/* timer B IRQs against timer A, 0 if not IRQ driven */
};

enum cpuclk_result { CLK_DONE, CLK_ALREADY, CLK_STATE, CLK_BUSY };

/* IRQs off twice for a few ms, ~50 ms; then resets the critical section
 * maximum (diag_crit_reset) */
void cpuclk_measure(struct cpuclk_meas *m);
void cpuclk_log(const char *what, const struct cpuclk_meas *m);
uint32_t cpuclk_pll(void);			/* 0x400004 now */
uint32_t cpuclk_switched(void);		/* 1: cpuclk_set_240 gave CLK_DONE since this boot */
/* Switch to the stock "240 MHz" point (logs; flushes the log first).
 * CLK_BUSY: *step = the busy wait that never ended. */
enum cpuclk_result cpuclk_set_240(uint32_t *step);
/* Boot: measure and log; if want_240, switch and measure again. After the
 * tick preflight, before UART2 (the GD32 link) is opened. */
void cpuclk_boot(uint32_t want_240);

/* ---- platform.c: RAM, stacks, events, main loop ------------------------ */

#define EV_TIMERS     1			/* software timers due (posted by the tick) */
#define EV_APP_FIRST  8
#define EV_TYPES      32

typedef void (*ev_handler)(const struct event *e);

extern struct evq platform_evq;
extern struct swt_set platform_timers;

void *memset(void *d, int c, __SIZE_TYPE__ n);
void *memcpy(void *d, const void *s, __SIZE_TYPE__ n);
void *memmove(void *d, const void *s, __SIZE_TYPE__ n);
int memcmp(const void *a, const void *b, __SIZE_TYPE__ n);	/* BTstack (stage 2) */
__SIZE_TYPE__ strlen(const char *s);

void platform_early_init(void);		/* .bss, stack fill, masks, time, log, heap */
enum tick_mode platform_irq_init(void);	/* vector probe, tick, redirect, IRQs on */
void ev_register(uint16_t type, ev_handler fn);
int ev_post(uint16_t type, uint16_t aux, uint32_t arg);	/* ISR safe */
int timer_start(uint32_t delay_us, uint32_t period_us, swt_cb cb, void *arg);
void timer_stop(int id);
void *mem_alloc(uint32_t n);
void mem_free(void *p);
void mem_stats(struct heap_stats *st);
int mem_check(void);
void platform_loop_once(void);
/* Called once per main loop pass, before the event (Bluetooth stage 2:
 * BTstack's run loop); NULL: none. */
void platform_set_loop_hook(void (*fn)(void));
void platform_run(void) __attribute__((noreturn));

struct platform_stats {
	uint32_t loops;
	uint32_t idles;
	uint32_t dispatched;
	uint32_t unhandled;
};

void platform_get_stats(struct platform_stats *st);

/* ---- loopgap.c: main loop pass times (Bluetooth stage 3) ---------------- */

#define LOOP_GAP_BINS 4			/* passes over 5, 10, 20, 40 ms */

struct loop_gap {
	uint32_t passes;		/* passes that did work, since the reset */
	uint32_t max_us;		/* the longest one */
	uint32_t over[LOOP_GAP_BINS];
	uint32_t skip;			/* do not count the pass in progress */
};

extern struct loop_gap loop_gap;

void loop_gap_note(uint32_t us);	/* one pass took us */
void loop_gap_reset(void);		/* from inside a pass: that pass is not counted */
uint32_t loop_gap_limit(uint32_t i);	/* the bin limits in us */
uint32_t stack_svc_used(void);		/* high water mark in bytes */
uint32_t stack_svc_size(void);
uint32_t stack_irq_used(void);
uint32_t stack_irq_size(void);
uint32_t stack_canaries_ok(void);	/* 1 if SVC, ABT and IRQ canaries intact */

/* ---- diag.c: IRQ and critical section timing (Bluetooth stage 0) ------- */

struct diag {
	uint32_t irq_count[32];		/* handler runs per line */
	uint32_t isr_max_us[32];	/* longest handler run per line */
	uint32_t isr_max_line;		/* line of the longest of them */
	uint32_t entry_max_us;		/* longest irq_dispatch (all lines served in one entry) */
	uint32_t crit_max_us;		/* longest time with CPSR I set (outermost critical section) */
	uint32_t crit_at;		/* where that section ended (return address of crit_exit) */
	uint32_t flash_max_us;		/* longest stage 1 flash call with IRQs off (flash.c) */
	uint32_t irqoff_max_us;		/* the larger of crit_max_us and flash_max_us */
	uint32_t svc_used, svc_size;	/* stack high water marks, bytes */
	uint32_t irq_used, irq_size;
	uint32_t canaries_ok;
};

/* cpu.S: crit_enter (outermost) and cpu_wfi (after waking) call
 * diag_crit_begin, crit_exit (outermost) calls diag_crit_end with its
 * return address; CPSR I is set during all three. */
void diag_crit_begin(void);
void diag_crit_end(uint32_t caller);
void diag_crit_reset(void);		/* critical section maximum back to 0 (cpuclk.c) */
/* irq.c, ISR: timer A counts before and after a handler or an entry */
void diag_isr_done(uint32_t line, uint32_t t0, uint32_t t1);
void diag_entry_done(uint32_t t0, uint32_t t1);
void diag_get(struct diag *d);		/* maxima since boot */

#endif
