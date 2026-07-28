#ifndef AP510_USB_CDC_H
#define AP510_USB_CDC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool usb_cdc_init(void);
void usb_cdc_task(void);
bool usb_cdc_connected(void);
size_t usb_cdc_write(const void *data, size_t length);
size_t usb_cdc_read(void *buffer, size_t max_length);

typedef void (*usb_cdc_rx_callback_t)(const uint8_t *data, size_t length);
void usb_cdc_set_rx_callback(usb_cdc_rx_callback_t callback);

#endif
