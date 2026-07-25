/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * USB descriptors for the KIN mass-storage interface.
 *
 * One configuration, one interface, two bulk endpoints. Nothing here is
 * negotiable by the host beyond the speed, so the descriptors are static.
 */
#include "tusb.h"

/*
 * Vendor and product IDs.
 *
 * 0xCAFE is TinyUSB's example VID and is NOT allocated to anyone. It is fine on
 * a bench - hosts only use it to pick a driver, and MSC is class-driven - but it
 * must be replaced with a real USB-IF vendor ID before anything ships.
 */
#define KIN_USB_VID 0xCAFE
#define KIN_USB_PID 0x4001
#define KIN_USB_BCD 0x0100

static const tusb_desc_device_t s_device_descriptor = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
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
    ITF_NUM_TOTAL,
};

#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_MSC_DESC_LEN)

/*
 * Endpoint numbers. 1 in / 1 out is all MSC needs; the packet size is filled in
 * per speed below, because high speed mandates 512 and full speed 64.
 */
#define EPNUM_MSC_OUT 0x01
#define EPNUM_MSC_IN 0x81

static uint8_t const s_configuration_hs[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 100),
    TUD_MSC_DESCRIPTOR(ITF_NUM_MSC, 0, EPNUM_MSC_OUT, EPNUM_MSC_IN, 512),
};

static uint8_t const s_configuration_fs[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 100),
    TUD_MSC_DESCRIPTOR(ITF_NUM_MSC, 0, EPNUM_MSC_OUT, EPNUM_MSC_IN, 64),
};

uint8_t const *tud_descriptor_configuration_cb(uint8_t index) {
    (void)index;
    return (tud_speed_get() == TUSB_SPEED_HIGH) ? s_configuration_hs : s_configuration_fs;
}

#if TUD_OPT_HIGH_SPEED
/*
 * The other-speed descriptor describes what the device would look like at the
 * speed it is *not* running at. A host may ask for it during enumeration, and
 * returning the same-speed configuration would misreport packet sizes.
 */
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
    (const char[]){0x09, 0x04}, /* 0: language, English (US) */
    "KIN",                      /* 1: manufacturer */
    "KIN Music Storage",        /* 2: product */
    "AP510DL-0001",             /* 3: serial */
    "KIN Media",                /* 4: MSC interface */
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
            /* ASCII to UTF-16LE. Every string here is ASCII by construction. */
            s_string_buffer[1U + length] = (uint16_t)str[length];
            length++;
        }
    }

    /* First word is the descriptor header: total byte length and type. */
    s_string_buffer[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2U * length + 2U));
    return s_string_buffer;
}
