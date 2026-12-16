#include "tusb.h"

#define KIN_USB_VID 0xCAFE
#define KIN_USB_PID 0x4002
#define KIN_USB_BCD 0x0100

static const tusb_desc_device_t s_device_descriptor = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    /* Per-interface (0x00) rather than IAD (0xEF). macOS chokes on CDC
     * ACM in an IAD-headed composite — it never loads AppleUSBCDC for
     * the CDC interface, so no /dev/cu.usbmodem appears for our device.
     * The MSC and CDC each carry their own IAD inside the config. */
    .bDeviceClass = 0x00,
    .bDeviceSubClass = 0x00,
    .bDeviceProtocol = 0x00,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = KIN_USB_VID,
    .idProduct = KIN_USB_PID,
    .bcdDevice = KIN_USB_BCD,
    .iManufacturer = 0x01,
    .iProduct = 0x02,
    .iSerialNumber = 0x03,
    .bNumConfigurations = 0x01,
};

uint8_t const *tud_descriptor_device_cb(void) {
    return (uint8_t const *)&s_device_descriptor;
}

enum {
    ITF_NUM_MSC = 0,
    ITF_NUM_CDC,
    ITF_NUM_CDC_DATA,
    ITF_NUM_TOTAL,
};

#define EPNUM_MSC_OUT 0x01
#define EPNUM_MSC_IN 0x81
#define EPNUM_CDC_NOTIF 0x82
#define EPNUM_CDC_OUT 0x03
#define EPNUM_CDC_IN 0x84

#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_MSC_DESC_LEN + TUD_CDC_DESC_LEN)

static uint8_t const s_configuration_hs[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 100),
    TUD_MSC_DESCRIPTOR(ITF_NUM_MSC, 0, EPNUM_MSC_OUT, EPNUM_MSC_IN, 512),
    TUD_CDC_DESCRIPTOR(ITF_NUM_CDC, 4, EPNUM_CDC_NOTIF, 8, EPNUM_CDC_OUT, EPNUM_CDC_IN, 512),
};

static uint8_t const s_configuration_fs[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 100),
    TUD_MSC_DESCRIPTOR(ITF_NUM_MSC, 0, EPNUM_MSC_OUT, EPNUM_MSC_IN, 64),
    TUD_CDC_DESCRIPTOR(ITF_NUM_CDC, 4, EPNUM_CDC_NOTIF, 8, EPNUM_CDC_OUT, EPNUM_CDC_IN, 64),
};

uint8_t const *tud_descriptor_configuration_cb(uint8_t index) {
    (void)index;
    return (tud_speed_get() == TUSB_SPEED_HIGH) ? s_configuration_hs : s_configuration_fs;
}

#if TUD_OPT_HIGH_SPEED
uint8_t const *tud_descriptor_other_speed_configuration_cb(uint8_t index) {
    (void)index;
    static uint8_t other_speed[CONFIG_TOTAL_LEN];
    const uint8_t *source =
        (tud_speed_get() == TUSB_SPEED_HIGH) ? s_configuration_fs : s_configuration_hs;
    for (size_t i = 0U; i < CONFIG_TOTAL_LEN; ++i) {
        other_speed[i] = source[i];
    }
    other_speed[1] = TUSB_DESC_OTHER_SPEED_CONFIG;
    return other_speed;
}

static const tusb_desc_device_qualifier_t s_device_qualifier = {
    .bLength = sizeof(tusb_desc_device_qualifier_t),
    .bDescriptorType = TUSB_DESC_DEVICE_QUALIFIER,
    .bcdUSB = 0x0200,
    .bDeviceClass = 0x00,
    .bDeviceSubClass = 0x00,
    .bDeviceProtocol = 0x00,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .bNumConfigurations = 0x01,
    .bReserved = 0x00,
};

uint8_t const *tud_descriptor_device_qualifier_cb(void) {
    return (uint8_t const *)&s_device_qualifier;
}
#endif

static char const *const s_strings[] = {
    (const char[]){0x09, 0x04},
    "KIN",
    "KIN Music Player",
    "branchOS-0001",
    "KIN Media",
    "KIN Control",
};

static uint16_t s_string_buffer[32];

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    (void)langid;

    size_t length;
    if (index == 0U) {
        s_string_buffer[1] = 0x0409U;
        length = 1U;
    } else {
        if (index >= (sizeof(s_strings) / sizeof(s_strings[0]))) {
            return NULL;
        }
        const char *str = s_strings[index];
        length = 0U;
        while ((str[length] != '\0') && (length < ((sizeof(s_string_buffer) / 2U) - 1U))) {
            s_string_buffer[1U + length] = (uint16_t)str[length];
            length++;
        }
    }
    s_string_buffer[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2U * length + 2U));
    return s_string_buffer;
}
