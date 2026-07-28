#include "usb_cdc.h"

#include <stdio.h>
#include <string.h>
#include "tusb.h"

static usb_cdc_rx_callback_t s_rx_callback;
static uint8_t s_rx_buffer[64];
static size_t s_rx_length;

bool usb_cdc_init(void) {
    s_rx_callback = NULL;
    s_rx_length = 0;
    return true;
}

void usb_cdc_task(void) {
    if (!tud_cdc_connected()) {
        return;
    }
    if (s_rx_callback != NULL) {
        while (tud_cdc_available() > 0) {
            s_rx_length = tud_cdc_read(s_rx_buffer, sizeof(s_rx_buffer));
            if (s_rx_length > 0) {
                s_rx_callback(s_rx_buffer, s_rx_length);
            }
        }
    }
}

bool usb_cdc_connected(void) {
    return tud_cdc_connected();
}

size_t usb_cdc_write(const void *data, size_t length) {
    if (!tud_cdc_connected()) {
        return 0;
    }
    size_t written = tud_cdc_write(data, length);
    tud_cdc_write_flush();
    return written;
}

size_t usb_cdc_read(void *buffer, size_t max_length) {
    if (!tud_cdc_connected()) {
        return 0;
    }
    return tud_cdc_read(buffer, max_length);
}

void usb_cdc_set_rx_callback(usb_cdc_rx_callback_t callback) {
    s_rx_callback = callback;
}

void tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const *coding) {
    (void)itf;
    (void)coding;
}

void tud_cdc_send_break_cb(uint8_t itf, uint16_t duration_ms) {
    (void)itf;
    (void)duration_ms;
}
