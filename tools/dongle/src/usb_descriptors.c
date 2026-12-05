// USB descriptors: one CDC ACM serial port.
// VID 0x1209 / PID 0x0001 is the pid.codes test ID (for private use only).
// Linux names the port /dev/serial/by-id/usb-divoom-bench_band_monitor_<serial>-if00,
// with <serial> = FICR DEVICEID[1] then DEVICEID[0], 16 upper case hex digits.
#include <string.h>

#include "nrf.h"
#include "tusb.h"

#define USB_VID 0x1209
#define USB_PID 0x0001

static const tusb_desc_device_t desc_device = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    // CDC uses an Interface Association Descriptor, so the device class is
    // "miscellaneous, common, IAD" as the USB spec asks.
    .bDeviceClass       = TUSB_CLASS_MISC,
    .bDeviceSubClass    = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol    = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = USB_VID,
    .idProduct          = USB_PID,
    .bcdDevice          = 0x0100,
    .iManufacturer      = 1,
    .iProduct           = 2,
    .iSerialNumber      = 3,
    .bNumConfigurations = 1,
};

const uint8_t *tud_descriptor_device_cb(void) {
    return (const uint8_t *) &desc_device;
}

enum { ITF_NUM_CDC = 0, ITF_NUM_CDC_DATA, ITF_NUM_TOTAL };

#define EPNUM_CDC_NOTIF 0x81
#define EPNUM_CDC_OUT   0x02
#define EPNUM_CDC_IN    0x82

#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN)

static const uint8_t desc_configuration[] = {
    // config number, interface count, string index, total length, attributes, power in mA
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 100),
    // interface number, string index, notification endpoint and size, data endpoints (out, in) and size
    TUD_CDC_DESCRIPTOR(ITF_NUM_CDC, 0, EPNUM_CDC_NOTIF, 8, EPNUM_CDC_OUT, EPNUM_CDC_IN, 64),
};

const uint8_t *tud_descriptor_configuration_cb(uint8_t index) {
    (void) index;
    return desc_configuration;
}

enum { STRID_LANGID = 0, STRID_MANUFACTURER, STRID_PRODUCT, STRID_SERIAL };

static const char *const strings[] = {
    [STRID_MANUFACTURER] = "divoom-bench",
    [STRID_PRODUCT]      = "band monitor",
};

static uint16_t desc_str[1 + 32];

// The chip's factory ID as 16 upper case hex characters, high word first.
static size_t serial_string(uint16_t *out) {
    static const char hex[] = "0123456789ABCDEF";
    const uint32_t words[2] = { NRF_FICR->DEVICEID[1], NRF_FICR->DEVICEID[0] };
    size_t n = 0;
    for (int w = 0; w < 2; w++) {
        for (int shift = 28; shift >= 0; shift -= 4) {
            out[n++] = (uint16_t) hex[(words[w] >> shift) & 0xF];
        }
    }
    return n;
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    (void) langid;
    size_t count;

    if (index == STRID_LANGID) {
        desc_str[1] = 0x0409;           // English (United States)
        count = 1;
    } else if (index == STRID_SERIAL) {
        count = serial_string(&desc_str[1]);
    } else if (index < sizeof(strings) / sizeof(strings[0]) && strings[index] != NULL) {
        const char *s = strings[index];
        count = strlen(s);
        if (count > 32) {
            count = 32;
        }
        for (size_t i = 0; i < count; i++) {
            desc_str[1 + i] = (uint16_t) s[i];   // ASCII to UTF-16
        }
    } else {
        return NULL;
    }

    // first byte: length in bytes including this header; second: descriptor type
    desc_str[0] = (uint16_t) ((TUSB_DESC_STRING << 8) | (2 * count + 2));
    return desc_str;
}
