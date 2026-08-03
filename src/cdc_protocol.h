#ifndef AP510_CDC_PROTOCOL_H
#define AP510_CDC_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#define CDC_PROTOCOL_VERSION "2.0"

void cdc_protocol_init(void);

/* Notify the CDC layer that the library / playback state has changed
 * so any pending STATUS command reflects the current state. */
void cdc_protocol_notify_library_changed(void);
void cdc_protocol_notify_playback_changed(void);

#endif
