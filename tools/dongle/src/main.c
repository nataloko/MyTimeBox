// tbxband: a listen only 2.4 GHz band monitor for the nRF52840 Dongle (PCA10059).
//
// The radio steps through 2400..2480 MHz in 1 MHz steps and takes one signal
// strength sample per step. Each report interval it sends one line over USB
// serial with, per channel, the strongest level seen and how often the level
// was at or above a threshold. See ../README.md for the line format and the
// commands.
//
// Listen only: the radio is only ever put in receive mode. Nothing in this
// folder may name the radio's transmit task; build.sh refuses to build if it does.
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "nrf.h"
#include "tusb.h"

#ifndef TBX_VERSION
#define TBX_VERSION "unknown"
#endif

#define CHANNELS        81      // 2400 + 0 .. 2400 + 80 MHz
#define LED1_PIN        6       // P0.06, green LED1, active low
#define RESET_LINK_PIN  19      // P0.19, wired to nRESET (P0.18) on the dongle
#define RADIO_WAIT_US   1000    // longest wait for one radio event
#define NO_SAMPLE       0x7F    // "max" value for a channel without a sample

// USB power events, numbered as TinyUSB's nRF driver expects
// (the same values as NRFX_POWER_USB_EVT_* in nrfx_power.h).
enum { USB_EVT_DETECTED = 0, USB_EVT_REMOVED = 1, USB_EVT_READY = 2 };
extern void tusb_hal_nrf_power_event(uint32_t event);

// Settings, changed by commands
static uint32_t interval_ms = 1000;
static int32_t threshold_dbm = -80;
static int32_t near_dbm = -50;         // "near": stronger than distant sources, e.g. devices on the same desk
static bool running = true;

// Radio events that did not come in time, since power up
static uint32_t timeouts;

// Statistics of the current report interval
static uint8_t level_min[CHANNELS];     // smallest RSSISAMPLE = strongest signal
static uint32_t busy[CHANNELS];         // samples at or above the threshold
static uint32_t near[CHANNELS];         // samples at or above the near threshold
static uint32_t samples[CHANNELS];
static uint32_t sweeps;
static uint64_t interval_start_us;

//--------------------------------------------------------------------+
// Time: TIMER1 counts microseconds from power up (crystal accurate while
// the HFXO runs). Called from the main loop only.
//--------------------------------------------------------------------+
static uint32_t timer_last;
static uint32_t timer_wraps;

static uint64_t now_us(void) {
    NRF_TIMER1->TASKS_CAPTURE[0] = 1;
    uint32_t t = NRF_TIMER1->CC[0];
    if (t < timer_last) {
        timer_wraps++;              // the 32 bit counter wraps every 71 minutes
    }
    timer_last = t;
    return ((uint64_t) timer_wraps << 32) | t;
}

// TinyUSB asks for a millisecond clock (it is not called from interrupts
// in the device stack without an RTOS).
uint32_t tusb_time_millis_api(void) {
    return (uint32_t) (now_us() / 1000);
}

// The HFXO (crystal) clock: the radio needs it, and USB needs it too.
// TinyUSB's driver starts it when USB power comes and stops it when USB
// power goes; it does nothing if it already runs. We start it at boot and
// start it again before each sweep if it was stopped.
static bool hfxo_running(void) {
    const uint32_t want = (CLOCK_HFCLKSTAT_SRC_Xtal << CLOCK_HFCLKSTAT_SRC_Pos) |
                          (CLOCK_HFCLKSTAT_STATE_Running << CLOCK_HFCLKSTAT_STATE_Pos);
    return (NRF_CLOCK->HFCLKSTAT & (CLOCK_HFCLKSTAT_SRC_Msk | CLOCK_HFCLKSTAT_STATE_Msk)) == want;
}

static void hfxo_keep_on(void) {
    if (hfxo_running()) {
        return;
    }
    // Wait on the status, not the HFCLKSTARTED event, so that we never
    // clear an event TinyUSB's driver might be using.
    NRF_CLOCK->TASKS_HFCLKSTART = 1;
    for (uint32_t i = 0; i < 1000000 && !hfxo_running(); i++) {
    }
}

static void clock_init(void) {
    hfxo_keep_on();

    NRF_TIMER1->TASKS_STOP = 1;
    NRF_TIMER1->MODE = TIMER_MODE_MODE_Timer << TIMER_MODE_MODE_Pos;
    NRF_TIMER1->BITMODE = TIMER_BITMODE_BITMODE_32Bit << TIMER_BITMODE_BITMODE_Pos;
    NRF_TIMER1->PRESCALER = 4;      // 16 MHz / 2^4 = 1 MHz
    NRF_TIMER1->TASKS_CLEAR = 1;
    NRF_TIMER1->TASKS_START = 1;
}

//--------------------------------------------------------------------+
// LED and USB
//--------------------------------------------------------------------+
static void led_init(void) {
    NRF_P0->OUTSET = 1UL << LED1_PIN;     // off
    NRF_P0->PIN_CNF[LED1_PIN] = (GPIO_PIN_CNF_DIR_Output << GPIO_PIN_CNF_DIR_Pos) |
                                (GPIO_PIN_CNF_INPUT_Disconnect << GPIO_PIN_CNF_INPUT_Pos);
}

static void led_toggle(void) {
    if (NRF_P0->OUT & (1UL << LED1_PIN)) {
        NRF_P0->OUTCLR = 1UL << LED1_PIN;
    } else {
        NRF_P0->OUTSET = 1UL << LED1_PIN;
    }
}

void USBD_IRQHandler(void) {
    tud_int_handler(0);
}

// USB power (VBUS) events from the POWER peripheral, passed on to TinyUSB.
// This replaces the nrfx_power driver that TinyUSB's own board code uses.
void POWER_CLOCK_IRQHandler(void) {
    if (NRF_POWER->EVENTS_USBDETECTED) {
        NRF_POWER->EVENTS_USBDETECTED = 0;
        (void) NRF_POWER->EVENTS_USBDETECTED;     // read back so the clear lands before return
        tusb_hal_nrf_power_event(USB_EVT_DETECTED);
    }
    if (NRF_POWER->EVENTS_USBREMOVED) {
        NRF_POWER->EVENTS_USBREMOVED = 0;
        (void) NRF_POWER->EVENTS_USBREMOVED;
        tusb_hal_nrf_power_event(USB_EVT_REMOVED);
    }
    if (NRF_POWER->EVENTS_USBPWRRDY) {
        NRF_POWER->EVENTS_USBPWRRDY = 0;
        (void) NRF_POWER->EVENTS_USBPWRRDY;
        tusb_hal_nrf_power_event(USB_EVT_READY);
    }
}

static void usb_power_init(void) {
    NVIC_SetPriority(USBD_IRQn, 2);
    NVIC_SetPriority(POWER_CLOCK_IRQn, 7);

    NRF_POWER->EVENTS_USBDETECTED = 0;
    NRF_POWER->EVENTS_USBREMOVED = 0;
    NRF_POWER->EVENTS_USBPWRRDY = 0;
    NRF_POWER->INTENSET = POWER_INTENSET_USBDETECTED_Msk | POWER_INTENSET_USBREMOVED_Msk |
                          POWER_INTENSET_USBPWRRDY_Msk;

    // USB power is usually there already at boot, which raised its events
    // before we listened: act on the present state first. An event that
    // comes after the clear above waits in the interrupt controller until
    // it is enabled below; handling it twice is harmless.
    uint32_t status = NRF_POWER->USBREGSTATUS;
    if (status & POWER_USBREGSTATUS_VBUSDETECT_Msk) {
        tusb_hal_nrf_power_event(USB_EVT_DETECTED);
    }
    if (status & POWER_USBREGSTATUS_OUTPUTRDY_Msk) {
        tusb_hal_nrf_power_event(USB_EVT_READY);
    }
    NVIC_EnableIRQ(POWER_CLOCK_IRQn);
}

// Keep USB going for a while (used around the boot command).
static void service_usb_ms(uint32_t ms) {
    uint64_t start = now_us();
    while (now_us() - start < (uint64_t) ms * 1000) {
        tud_task();
    }
}

//--------------------------------------------------------------------+
// Output lines
//--------------------------------------------------------------------+
typedef struct {
    char text[600];
    uint32_t len;
} line_t;

static void add_str(line_t *l, const char *s) {
    while (*s && l->len < sizeof(l->text)) {
        l->text[l->len++] = *s++;
    }
}

static void add_dec(line_t *l, uint32_t v) {
    char digits[10];
    int n = 0;
    do {
        digits[n++] = (char) ('0' + v % 10);
        v /= 10;
    } while (v);
    while (n && l->len < sizeof(l->text)) {
        l->text[l->len++] = digits[--n];
    }
}

static void add_int(line_t *l, int32_t v) {
    if (v < 0) {
        add_str(l, "-");
        add_dec(l, (uint32_t) -v);
    } else {
        add_dec(l, (uint32_t) v);
    }
}

static void add_hex(line_t *l, uint32_t v, int digits) {
    static const char hex[] = "0123456789ABCDEF";
    for (int shift = (digits - 1) * 4; shift >= 0 && l->len < sizeof(l->text); shift -= 4) {
        l->text[l->len++] = hex[(v >> shift) & 0xF];
    }
}

// Send a whole line or nothing: if the host is not reading and the send
// buffer is full, the line is dropped instead of waiting.
static void send_line(line_t *l) {
    add_str(l, "\r\n");
    if (tud_cdc_write_available() < l->len) {
        return;
    }
    tud_cdc_write(l->text, l->len);
    tud_cdc_write_flush();
}

static void reply(const char *s) {
    line_t l = { .len = 0 };
    add_str(&l, s);
    send_line(&l);
}

//--------------------------------------------------------------------+
// Radio: receive only, one signal strength sample per channel
//--------------------------------------------------------------------+
// Where the radio would store a packet if noise happened to match its
// address while listening. Packets are never used; this only keeps the
// radio's memory access pointed at RAM.
static uint8_t radio_packet[8];

static void radio_init(void) {
    NRF_RADIO->SHORTS = 0;                  // no automatic task chaining
    NRF_RADIO->INTENCLR = 0xFFFFFFFF;       // polled, no interrupts
    NRF_RADIO->MODE = RADIO_MODE_MODE_Ble_1Mbit << RADIO_MODE_MODE_Pos;
    NRF_RADIO->MODECNF0 = (NRF_RADIO->MODECNF0 & ~RADIO_MODECNF0_RU_Msk) |
                          (RADIO_MODECNF0_RU_Fast << RADIO_MODECNF0_RU_Pos);
    NRF_RADIO->PCNF0 = 0;                   // no length or header fields
    // payload at most 0 bytes; a 4 byte base address (the valid range is 2..4)
    // so that noise rarely matches the address
    NRF_RADIO->PCNF1 = 4UL << RADIO_PCNF1_BALEN_Pos;
    NRF_RADIO->PACKETPTR = (uint32_t) radio_packet;
}

// Wait for a radio event, then clear it. Gives up after RADIO_WAIT_US so a
// stuck radio cannot stop USB; each give up is counted.
static bool radio_wait(volatile uint32_t *event) {
    uint64_t start = now_us();
    while (*event == 0) {
        if (now_us() - start > RADIO_WAIT_US) {
            timeouts++;
            return false;
        }
    }
    *event = 0;
    return true;
}

// One sample on 2400 + channel MHz: the level as a -dBm magnitude
// (e.g. 70 means -70 dBm), or -1 if the radio did not answer in time.
static int32_t radio_sample(uint32_t channel) {
    int32_t level = -1;

    NRF_RADIO->FREQUENCY = channel;         // 2400 + channel MHz (default frequency map)
    NRF_RADIO->EVENTS_READY = 0;
    NRF_RADIO->TASKS_RXEN = 1;              // receiver on (fast ramp up, about 40 us)
    if (radio_wait(&NRF_RADIO->EVENTS_READY)) {
        NRF_RADIO->TASKS_START = 1;         // RXIDLE to RX: listen (still receive only)
        NRF_RADIO->EVENTS_RSSIEND = 0;
        NRF_RADIO->TASKS_RSSISTART = 1;
        if (radio_wait(&NRF_RADIO->EVENTS_RSSIEND)) {
            level = (int32_t) (NRF_RADIO->RSSISAMPLE & RADIO_RSSISAMPLE_RSSISAMPLE_Msk);
        }
    }
    NRF_RADIO->EVENTS_DISABLED = 0;
    NRF_RADIO->TASKS_DISABLE = 1;
    radio_wait(&NRF_RADIO->EVENTS_DISABLED);
    return level;
}

static void sweep(void) {
    for (uint32_t ch = 0; ch < CHANNELS; ch++) {
        int32_t level = radio_sample(ch);
        if (level < 0) {
            continue;
        }
        samples[ch]++;
        if (level < level_min[ch]) {
            level_min[ch] = (uint8_t) level;
        }
        if (-level >= threshold_dbm) {
            busy[ch]++;
        }
        if (-level >= near_dbm) {
            near[ch]++;
        }
    }
    sweeps++;
}

//--------------------------------------------------------------------+
// Reports
//--------------------------------------------------------------------+
static void stats_clear(void) {
    memset(level_min, NO_SAMPLE, sizeof(level_min));
    memset(busy, 0, sizeof(busy));
    memset(near, 0, sizeof(near));
    memset(samples, 0, sizeof(samples));
    sweeps = 0;
}

static void interval_restart(void) {
    stats_clear();
    interval_start_us = now_us();
}

// R <ms> <sweeps> <81 x max level> <81 x busy percent> <81 x near percent>, 2 hex digits each
static void report(uint64_t now) {
    line_t l = { .len = 0 };
    add_str(&l, "R ");
    add_dec(&l, (uint32_t) (now / 1000));
    add_str(&l, " ");
    add_dec(&l, sweeps);
    add_str(&l, " ");
    for (int ch = 0; ch < CHANNELS; ch++) {
        add_hex(&l, level_min[ch], 2);
    }
    add_str(&l, " ");
    for (int ch = 0; ch < CHANNELS; ch++) {
        uint32_t percent = 0;
        if (samples[ch]) {
            percent = (busy[ch] * 100 + samples[ch] / 2) / samples[ch];   // rounded
        }
        add_hex(&l, percent, 2);
    }
    add_str(&l, " ");
    for (int ch = 0; ch < CHANNELS; ch++) {
        uint32_t percent = 0;
        if (samples[ch]) {
            percent = (near[ch] * 100 + samples[ch] / 2) / samples[ch];   // rounded
        }
        add_hex(&l, percent, 2);
    }
    send_line(&l);
    led_toggle();
}

//--------------------------------------------------------------------+
// Commands
//--------------------------------------------------------------------+

// A decimal number with an optional minus sign and nothing after it.
static bool parse_int(const char *s, int32_t *out) {
    bool negative = false;
    int32_t v = 0;
    int digits = 0;
    if (*s == '-') {
        negative = true;
        s++;
    }
    while (*s >= '0' && *s <= '9') {
        if (++digits > 6) {
            return false;
        }
        v = v * 10 + (*s++ - '0');
    }
    if (digits == 0 || *s != '\0') {
        return false;
    }
    *out = negative ? -v : v;
    return true;
}

// Pull P0.19 low: it is wired to the reset pin, so the chip resets and the
// Open Bootloader starts in DFU mode. This works only if UICR PSELRESET
// makes P0.18 the reset pin (SystemInit sets it if it is not set yet).
static void enter_bootloader(void) {
    reply("OK boot");
    service_usb_ms(50);                     // let the reply go out first

    NRF_P0->OUTCLR = 1UL << RESET_LINK_PIN;
    NRF_P0->PIN_CNF[RESET_LINK_PIN] = (GPIO_PIN_CNF_DIR_Output << GPIO_PIN_CNF_DIR_Pos) |
                                      (GPIO_PIN_CNF_INPUT_Disconnect << GPIO_PIN_CNF_INPUT_Pos);
    service_usb_ms(100);

    // Still running: no reset happened. Let go of the line and say why.
    NRF_P0->PIN_CNF[RESET_LINK_PIN] = (GPIO_PIN_CNF_DIR_Input << GPIO_PIN_CNF_DIR_Pos) |
                                      (GPIO_PIN_CNF_INPUT_Disconnect << GPIO_PIN_CNF_INPUT_Pos);
    line_t l = { .len = 0 };
    add_str(&l, "ERR boot: no reset (pselreset=");
    add_hex(&l, NRF_UICR->PSELRESET[0], 8);
    add_str(&l, ")");
    send_line(&l);
}

static void run_command(const char *cmd) {
    line_t l = { .len = 0 };
    int32_t v;

    if (strcmp(cmd, "v") == 0) {
        add_str(&l, "V tbxband " TBX_VERSION " pselreset=");
        add_hex(&l, NRF_UICR->PSELRESET[0], 8);
        add_str(&l, " timeouts=");
        add_dec(&l, timeouts);
        add_str(&l, " i=");
        add_dec(&l, interval_ms);
        add_str(&l, " t=");
        add_int(&l, threshold_dbm);
        add_str(&l, " u=");
        add_int(&l, near_dbm);
        send_line(&l);
    } else if (strncmp(cmd, "i ", 2) == 0) {
        if (!parse_int(cmd + 2, &v) || v < 100 || v > 60000) {
            reply("ERR i: 100..60000 ms");
            return;
        }
        interval_ms = (uint32_t) v;
        interval_restart();
        add_str(&l, "OK i ");
        add_dec(&l, interval_ms);
        send_line(&l);
    } else if (strncmp(cmd, "t ", 2) == 0) {
        if (!parse_int(cmd + 2, &v) || v < -100 || v > -20) {
            reply("ERR t: -100..-20 dBm");
            return;
        }
        threshold_dbm = v;
        interval_restart();
        add_str(&l, "OK t ");
        add_int(&l, threshold_dbm);
        send_line(&l);
    } else if (strncmp(cmd, "u ", 2) == 0) {
        if (!parse_int(cmd + 2, &v) || v < -100 || v > -20) {
            reply("ERR u: -100..-20 dBm");
            return;
        }
        near_dbm = v;
        interval_restart();
        add_str(&l, "OK u ");
        add_int(&l, near_dbm);
        send_line(&l);
    } else if (strcmp(cmd, "s") == 0) {
        running = false;
        reply("OK s");
    } else if (strcmp(cmd, "g") == 0) {
        running = true;
        interval_restart();
        reply("OK g");
    } else if (strcmp(cmd, "boot") == 0) {
        enter_bootloader();
    } else {
        reply("ERR unknown command");
    }
}

// Collect characters into a command; CR or LF ends it.
static void poll_commands(void) {
    static char cmd[32];
    static uint32_t len;
    static bool too_long;

    while (tud_cdc_available()) {
        int32_t c = tud_cdc_read_char();
        if (c < 0) {
            break;
        }
        if (c == '\r' || c == '\n') {
            if (too_long) {
                reply("ERR too long");
            } else if (len) {
                cmd[len] = '\0';
                run_command(cmd);
            }
            len = 0;
            too_long = false;
        } else if (len < sizeof(cmd) - 1) {
            cmd[len++] = (char) c;
        } else {
            too_long = true;
        }
    }
}

//--------------------------------------------------------------------+
// Main loop: sweep, keep USB serviced, report each interval
//--------------------------------------------------------------------+
int main(void) {
    clock_init();
    led_init();
    radio_init();
    usb_power_init();

    tusb_rhport_init_t dev_init = { .role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_AUTO };
    tusb_init(0, &dev_init);

    interval_restart();
    for (;;) {
        tud_task();
        poll_commands();
        if (!running) {
            continue;
        }
        hfxo_keep_on();
        sweep();

        uint64_t now = now_us();
        uint64_t length = (uint64_t) interval_ms * 1000;
        if (now - interval_start_us >= length) {
            report(now);
            stats_clear();
            // next interval starts where this one should have ended, so the
            // reports do not drift; after a long stall start afresh
            interval_start_us += length;
            if (now - interval_start_us >= length) {
                interval_start_us = now;
            }
        }
    }
}
