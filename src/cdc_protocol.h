#ifndef AP510_CDC_PROTOCOL_H
#define AP510_CDC_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

/* CDC protocol constants (version, INFO reply header, command names). Single
 * source: tools/cdc_protocol.py, generated into src/cdc_protocol_ids.h
 * (docs/AUDIT_ARCH_DRAFT.md finding F-08). Regenerate with:
 * `python3 tools/cdc_protocol.py` — do not hand-edit the generated header. */
#include "cdc_protocol_ids.h"

void cdc_protocol_init(void);

/* Notify the CDC layer that the library / playback state has changed
 * so any pending STATUS command reflects the current state. */
void cdc_protocol_notify_library_changed(void);
void cdc_protocol_notify_playback_changed(void);

#endif
