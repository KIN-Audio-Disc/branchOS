/* SPDX-License-Identifier: BSD-3-Clause */
/* >>> GENERATED from tools/cdc_protocol.py — do not edit by hand. */
/*
 * GENERATED from tools/cdc_protocol.py — do not edit by hand.
 *
 * The USB CDC line protocol constants (protocol version, the INFO
 * reply header and every command name the firmware dispatches)
 * previously lived only in src/cdc_protocol.c/.h while the host tools
 * and desktop app guessed them (docs/AUDIT_ARCH_DRAFT.md finding
 * F-08). Everything below is derived from the single table in
 * tools/cdc_protocol.py; the wire bytes are frozen — changing any of
 * them is a live-protocol change and requires a version bump.
 *
 * Regenerate with:
 *
 *     python3 tools/cdc_protocol.py
 */
#ifndef AP510_CDC_PROTOCOL_IDS_H
#define AP510_CDC_PROTOCOL_IDS_H

/* Protocol version + INFO reply header (handle_info in cdc_protocol.c). */
#define CDC_PROTOCOL_VERSION "2.1"
#define CDC_REPLY_PREFIX "KIN|branchOS|1.0.0"
#define CDC_REPLY_INFO "KIN|branchOS|1.0.0|2.1"

/* Command names (exact wire bytes, as dispatched in cdc_protocol.c). */
/* liveness probe; replies OK. */
#define CDC_CMD_PING "PING"

/* device identity + protocol version header. */
#define CDC_CMD_INFO "INFO"

/* total/free MiB as total|free. */
#define CDC_CMD_STORAGE "STORAGE"

/* player state|position_ms|duration_ms. */
#define CDC_CMD_STATUS "STATUS"

/* pause playback. */
#define CDC_CMD_PAUSE "PAUSE"

/* stop playback. */
#define CDC_CMD_STOP "STOP"

/* next track. */
#define CDC_CMD_NEXT "NEXT"

/* previous track. */
#define CDC_CMD_PREV "PREV"

/* resume, or play catalog id: PLAY <id>. */
#define CDC_CMD_PLAY "PLAY"
#define CDC_CMD_PLAY_LEN 4U

/* seek to position_ms: SEEK <ms>. */
#define CDC_CMD_SEEK "SEEK"
#define CDC_CMD_SEEK_LEN 4U

/* set volume (Q8 dB): VOLUME <db_q8>. */
#define CDC_CMD_VOLUME "VOLUME"
#define CDC_CMD_VOLUME_LEN 6U

/* upsert catalog record (see PUT_FIELDS). */
#define CDC_CMD_PUT "PUT "
#define CDC_CMD_PUT_LEN 4U

/* remove catalog record by id: DEL <id>. */
#define CDC_CMD_DEL "DEL "
#define CDC_CMD_DEL_LEN 4U

/* catalog ids: count header + id lines. */
#define CDC_CMD_LIST "LIST"

/* one catalog record by id: GET <id>. */
#define CDC_CMD_GET "GET "
#define CDC_CMD_GET_LEN 4U

/* paged records: TRACKS [start [limit]]. */
#define CDC_CMD_TRACKS "TRACKS"
#define CDC_CMD_TRACKS_LEN 6U

/* catalog record count. */
#define CDC_CMD_COUNT "COUNT"

/* on-device ID3 rescan; replies found count. */
#define CDC_CMD_SCAN "SCAN"

/* alias of SCAN. */
#define CDC_CMD_RESCAN "RESCAN"

/* mixtape headers, one per line. */
#define CDC_CMD_MIXTAPE_LIST "MIXTAPE-LIST"

/* header + entry lines: MIXTAPE-GET <id>. */
#define CDC_CMD_MIXTAPE_GET "MIXTAPE-GET "
#define CDC_CMD_MIXTAPE_GET_LEN 12U

/* create mixtape; replies id. */
#define CDC_CMD_MIXTAPE_CREATE "MIXTAPE-CREATE "
#define CDC_CMD_MIXTAPE_CREATE_LEN 15U

/* delete: MIXTAPE-DELETE <id>. */
#define CDC_CMD_MIXTAPE_DELETE "MIXTAPE-DELETE "
#define CDC_CMD_MIXTAPE_DELETE_LEN 15U

/* rename: MIXTAPE-RENAME <id> <name>. */
#define CDC_CMD_MIXTAPE_RENAME "MIXTAPE-RENAME "
#define CDC_CMD_MIXTAPE_RENAME_LEN 15U

/* set note: MIXTAPE-NOTE <id> <note>. */
#define CDC_CMD_MIXTAPE_NOTE "MIXTAPE-NOTE "
#define CDC_CMD_MIXTAPE_NOTE_LEN 13U

/* append entry; replies index. */
#define CDC_CMD_MIXTAPE_ENTRY_ADD "MIXTAPE-ENTRY-ADD "
#define CDC_CMD_MIXTAPE_ENTRY_ADD_LEN 18U

/* remove entry by index. */
#define CDC_CMD_MIXTAPE_ENTRY_REMOVE "MIXTAPE-ENTRY-REMOVE "
#define CDC_CMD_MIXTAPE_ENTRY_REMOVE_LEN 21U

/* move entry from/to index. */
#define CDC_CMD_MIXTAPE_ENTRY_MOVE "MIXTAPE-ENTRY-MOVE "
#define CDC_CMD_MIXTAPE_ENTRY_MOVE_LEN 19U

/* trim entry start/end ms. */
#define CDC_CMD_MIXTAPE_ENTRY_TRIM "MIXTAPE-ENTRY-TRIM "
#define CDC_CMD_MIXTAPE_ENTRY_TRIM_LEN 19U

/* play mixtape: MIXTAPE-PLAY <id>. */
#define CDC_CMD_MIXTAPE_PLAY "MIXTAPE-PLAY "
#define CDC_CMD_MIXTAPE_PLAY_LEN 13U

/* stop mixtape playback. */
#define CDC_CMD_MIXTAPE_STOP "MIXTAPE-STOP"

/* <<< END GENERATED (tools/cdc_protocol.py) */
#endif
