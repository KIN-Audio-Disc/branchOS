/*
 * The catalog command surface is RETIRED with the KINCAT dialect it addressed.
 *
 * PUT / DEL / LIST / GET / TRACKS / COUNT / SCAN / RESCAN and PLAY <id> all went
 * through src/kin_catalog.c, whose format (src/kin_catalog_format.c +
 * tools/catalog_format.py) has been deleted. A catalogue in this repository is
 * now a pica 3.0 wire v3 pack: tools/catalog_ingest.py builds one from a directory of
 * audio and tools/kin_provision.py writes it to the eMMC, and the device reads
 * it through src/catalog_mount.c in the boot path. Nothing on the device writes
 * catalog rows any more, so a write command would have no store to write to.
 *
 * What remains here is the transport and playback surface (PING/INFO/
 * STORAGE/STATUS/PLAY/PAUSE/STOP/NEXT/PREV/SEEK/VOLUME) and the MIXTAPE-*
 * layer, which is host-tested by test_cdc_mixtape and test_cdc_protocol.
 */
#include "cdc_protocol.h"

#include <stdio.h>
#include <string.h>

#include "audio_player.h"
#include "fs_storage.h"
#include "mixtape.h"
#include "mixtape_store.h"
#include "usb_cdc.h"

/*
 * Mixtape playback entry points. They used to be declared in
 * src/app_runtime.h while src/app_runtime.c defined them; that runtime was
 * the pre-port one, compiled by nothing, and is deleted. The CDC MIXTAPE-*
 * command layer is not in a firmware target either — it is host-tested
 * against tests/host/stubs/cdc_mixtape_stubs.c, which defines these two — so
 * the declaration lives at the only remaining call site rather than in a
 * header pointing at a file that no longer exists. Wiring cdc_protocol.c into
 * a firmware target means providing both symbols there.
 */
void app_runtime_play_mixtape(uint32_t mixtape_id);
void app_runtime_stop_mixtape(void);

#define MAX_LINE 512

static char s_line[MAX_LINE];
static size_t s_line_pos;
/* Sticky: once a line exceeds the buffer, discard every byte up to its
 * terminator. Without this the truncated head can match a real command
 * prefix (e.g. PLAY) and silently execute it. */
static bool s_line_overflow;

/* ---- helpers ------------------------------------------------------------ */

static char *utoa10(uint32_t v, char *end) {
    char *p = end;
    *--p = '\n';
    if (v == 0) {
        *--p = '0';
        return p;
    }
    while (v > 0) {
        *--p = (char)('0' + (v % 10));
        v /= 10;
    }
    return p;
}

static uint32_t parse_u32(const char **pp) {
    uint32_t v = 0;
    while (**pp >= '0' && **pp <= '9') {
        const uint32_t digit = (uint32_t)(**pp - '0');
        if (v > (UINT32_MAX - digit) / 10U) {
            /* Overflow — consume remaining digits then return saturated */
            while (**pp >= '0' && **pp <= '9')
                (*pp)++;
            return UINT32_MAX;
        }
        v = v * 10U + digit;
        (*pp)++;
    }
    return v;
}

static void send_ok(void) {
    usb_cdc_write("OK\n", 3);
}

static void send_err(const char *msg) {
    usb_cdc_write("ERR ", 4);
    usb_cdc_write(msg, strlen(msg));
    usb_cdc_write("\n", 1);
}

static void send_str(const char *s) {
    usb_cdc_write(s, strlen(s));
    usb_cdc_write("\n", 1);
}

static void send_u32(uint32_t v) {
    char buf[16];
    char *end = buf + sizeof(buf);
    char *start = utoa10(v, end);
    usb_cdc_write(start, (size_t)(end - start));
}

static bool buf_put_str_escaped(char *buf, size_t *pos, size_t max, const char *s) {
    while (*s) {
        if (*pos + 1 > max)
            return false;
        if (*s == '\\' || *s == '|' || *s == '\n' || *s == '\r') {
            if (*pos + 2 > max)
                return false;
            buf[(*pos)++] = '\\';
            if (*s == '\n')
                buf[(*pos)++] = 'n';
            else if (*s == '\r')
                buf[(*pos)++] = 'r';
            else
                buf[(*pos)++] = *s;
            s++;
        } else {
            buf[(*pos)++] = *s++;
        }
    }
    return true;
}

static bool buf_put_u32(char *buf, size_t *pos, size_t max, uint32_t v) {
    if (v == 0) {
        if (*pos + 1 > max)
            return false;
        buf[(*pos)++] = '0';
        return true;
    }
    char rev[12];
    int ri = 0;
    while (v > 0) {
        rev[ri++] = (char)('0' + (v % 10));
        v /= 10;
    }
    if (*pos + (size_t)ri > max)
        return false;
    while (ri > 0)
        buf[(*pos)++] = rev[--ri];
    return true;
}

static void put_field_unescape(char *dst, size_t max, const char **pp) {
    const char *p = *pp;
    size_t n = 0;
    while (*p && *p != '|' && n + 1 < max) {
        if (*p == '\\' && *(p + 1)) {
            p++;
            if (*p == 'n')
                dst[n++] = '\n';
            else if (*p == 'r')
                dst[n++] = '\r';
            else
                dst[n++] = *p;
            p++;
        } else {
            dst[n++] = *p++;
        }
    }
    dst[n] = '\0';
    if (*p == '|')
        p++;
    *pp = p;
}

/* ---- commands ----------------------------------------------------------- */

static int handle_ping(void) {
    send_ok();
    return 0;
}

static int handle_info(void) {
    send_str(CDC_REPLY_INFO);
    return 0;
}

static int handle_storage(void) {
    if (!fs_storage_ready()) {
        send_str("0|0");
        return 0;
    }
    char buf[64];
    size_t pos = 0;
    if (!buf_put_u32(buf, &pos, sizeof(buf), (uint32_t)(fs_storage_total_bytes() >> 20)) ||
        pos + 1 > sizeof(buf) ||
        !buf_put_u32(buf, &pos, sizeof(buf), (uint32_t)(fs_storage_free_bytes() >> 20)) ||
        pos + 1 > sizeof(buf)) {
        send_err("overflow");
        return -1;
    }
    buf[pos++] = '\n';
    usb_cdc_write(buf, pos);
    return 0;
}

static int handle_status(void) {
    const audio_player_state_t state = audio_player_state();
    const char *s = "STOPPED";
    if (state == AUDIO_PLAYER_PLAYING)
        s = "PLAYING";
    else if (state == AUDIO_PLAYER_PAUSED)
        s = "PAUSED";

    char buf[96];
    size_t pos = 0;
    if (!buf_put_str_escaped(buf, &pos, sizeof(buf), s) || pos + 1 > sizeof(buf) ||
        !buf_put_u32(buf, &pos, sizeof(buf), audio_player_position_ms()) || pos + 1 > sizeof(buf)) {
        send_err("overflow");
        return -1;
    }
    buf[pos++] = '|';
    audio_player_info_t info;
    if (audio_player_info(&info)) {
        if (!buf_put_u32(buf, &pos, sizeof(buf), info.duration_ms) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
    } else {
        buf[pos++] = '0';
    }
    buf[pos++] = '\n';
    usb_cdc_write(buf, pos);
    return 0;
}

static int handle_play(const char *line) {
    const char *p = line + CDC_CMD_PLAY_LEN;
    while (*p == ' ')
        p++;

    if (*p == '\0') {
        audio_player_resume();
        send_ok();
        return 0;
    }

    /* PLAY <id> used to resolve the id through the KINCAT catalog store
     * (kin_catalog_count/kin_catalog_get). That store is gone: a catalogue is
     * a pica 3.0 wire v3 pack read through src/catalog_mount.c, whose rows are
     * addressed by index and are not CDC ids. So the id form is refused rather than
     * answered from a store nobody writes. */
    send_err("PLAY by id needs a catalog; none is stored (pica pack is read-only)");
    return -1;
}

static int handle_pause(void) {
    audio_player_pause();
    send_ok();
    return 0;
}

static int handle_stop(void) {
    audio_player_stop();
    send_ok();
    return 0;
}

static int handle_next(void) {
    audio_player_stop();
    send_ok();
    return 0;
}

static int handle_prev(void) {
    audio_player_stop();
    send_ok();
    return 0;
}

static int handle_seek(const char *line) {
    const char *p = line + CDC_CMD_SEEK_LEN;
    while (*p == ' ')
        p++;
    const uint32_t pos_ms = parse_u32(&p);
    if (!audio_player_seek(pos_ms)) {
        send_err("seek failed");
        return -1;
    }
    send_ok();
    return 0;
}

static int handle_volume(const char *line) {
    const char *p = line + CDC_CMD_VOLUME_LEN;
    while (*p == ' ')
        p++;
    bool neg = false;
    if (*p == '-') {
        neg = true;
        p++;
    }
    const uint32_t abs_val = parse_u32(&p);
    /* Clamp to the valid volume range (Q8: -60*256 .. +6*256) via saturating
     * arithmetic on the unsigned value, avoiding signed overflow UB from -INT32_MIN. */
    const int32_t v =
        (abs_val > 1536U) ? (neg ? -15360 : 1536) : (neg ? -(int32_t)abs_val : (int32_t)abs_val);
    audio_player_set_volume(v);
    send_ok();
    return 0;
}

/* ---- MIXTAPE-* (Heaven, HEAVEN.md §8.1) -------------------------------- */

/* Persist after a mutation; report store status as an error string. */
static int mixtape_commit_or_err(ap510_mixtape_status_t st) {
    if (st == AP510_MIXTAPE_OK) {
        send_ok();
        return 0;
    }
    switch (st) {
    case AP510_MIXTAPE_ERR_NOT_FOUND:
        send_err("mixtape not found");
        break;
    case AP510_MIXTAPE_ERR_FULL:
        send_err("mixtape store full");
        break;
    case AP510_MIXTAPE_ERR_FORMAT:
        send_err("mixtape format error");
        break;
    case AP510_MIXTAPE_ERR_IO:
        send_err("mixtape io error");
        break;
    default:
        send_err("mixtape error");
        break;
    }
    return -1;
}

/* MIXTAPE-LIST: headers as | separated fields, one mixtape per line. */
static int handle_mixtape_list(void) {
    char buf[512];
    for (uint32_t i = 0U; i < mixtape_count(); i++) {
        const uint32_t id = mixtape_id_at(i);
        const mixtape_header_t *h = mixtape_get(id);
        if (h == NULL) {
            continue;
        }
        size_t pos = 0;
        if (!buf_put_u32(buf, &pos, sizeof(buf), h->id) || pos + 1 > sizeof(buf)) {
            send_err("response too large");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_str_escaped(buf, &pos, sizeof(buf), h->name) || pos + 1 > sizeof(buf)) {
            send_err("response too large");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_u32(buf, &pos, sizeof(buf), h->entry_count) || pos + 1 > sizeof(buf)) {
            send_err("response too large");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_u32(buf, &pos, sizeof(buf), h->side_duration_ms) || pos + 1 > sizeof(buf)) {
            send_err("response too large");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_u32(buf, &pos, sizeof(buf), h->side_count) || pos + 1 > sizeof(buf)) {
            send_err("response too large");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_u32(buf, &pos, sizeof(buf), h->total_duration_ms) || pos + 1 > sizeof(buf)) {
            send_err("response too large");
            return -1;
        }
        buf[pos++] = '\n';
        buf[pos] = '\0';
        send_str(buf);
    }
    send_ok();
    return 0;
}

static int handle_mixtape_get(const char *line) {
    const char *p = line + CDC_CMD_MIXTAPE_GET_LEN;
    while (*p == ' ')
        p++;
    const uint32_t id = parse_u32(&p);
    const mixtape_header_t *h = mixtape_get(id);
    if (h == NULL) {
        send_err("mixtape not found");
        return -1;
    }
    char buf[512];
    size_t pos = 0;
    if (!buf_put_u32(buf, &pos, sizeof(buf), h->id) || pos + 1 > sizeof(buf)) {
        send_err("response too large");
        return -1;
    }
    buf[pos++] = '|';
    if (!buf_put_str_escaped(buf, &pos, sizeof(buf), h->name) || pos + 1 > sizeof(buf)) {
        send_err("response too large");
        return -1;
    }
    buf[pos++] = '|';
    if (!buf_put_u32(buf, &pos, sizeof(buf), h->entry_count) || pos + 1 > sizeof(buf)) {
        send_err("response too large");
        return -1;
    }
    buf[pos++] = '|';
    if (!buf_put_u32(buf, &pos, sizeof(buf), h->side_duration_ms) || pos + 1 > sizeof(buf)) {
        send_err("response too large");
        return -1;
    }
    buf[pos++] = '|';
    if (!buf_put_u32(buf, &pos, sizeof(buf), h->side_count) || pos + 1 > sizeof(buf)) {
        send_err("response too large");
        return -1;
    }
    buf[pos++] = '|';
    if (!buf_put_u32(buf, &pos, sizeof(buf), h->total_duration_ms) || pos + 1 > sizeof(buf)) {
        send_err("response too large");
        return -1;
    }
    buf[pos++] = '\n';
    buf[pos] = '\0';
    send_str(buf);
    /* Entries follow, one per line: track_id|start_ms|end_ms|flags. */
    for (uint32_t i = 0U; i < h->entry_count; i++) {
        const mixtape_entry_t *e = mixtape_entry_get(id, i);
        if (e == NULL) {
            send_err("entry missing");
            return -1;
        }
        pos = 0;
        if (!buf_put_u32(buf, &pos, sizeof(buf), e->track_id) || pos + 1 > sizeof(buf)) {
            send_err("entry encode error");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_u32(buf, &pos, sizeof(buf), e->start_ms) || pos + 1 > sizeof(buf)) {
            send_err("entry encode error");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_u32(buf, &pos, sizeof(buf), e->end_ms) || pos + 1 > sizeof(buf)) {
            send_err("entry encode error");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_u32(buf, &pos, sizeof(buf), e->flags) || pos + 1 > sizeof(buf)) {
            send_err("entry encode error");
            return -1;
        }
        buf[pos++] = '\n';
        buf[pos] = '\0';
        send_str(buf);
    }
    return 0;
}

static int handle_mixtape_create(const char *line) {
    const char *p = line + CDC_CMD_MIXTAPE_CREATE_LEN;
    while (*p == ' ')
        p++;
    const uint32_t side_ms = parse_u32(&p);
    while (*p == ' ')
        p++;
    if (*p == '\0') {
        send_err("name required");
        return -1;
    }
    char name[AP510_MIXTAPE_NAME_BYTES];
    put_field_unescape(name, sizeof(name), &p);
    uint32_t id = 0U;
    ap510_mixtape_status_t st = mixtape_create(name, side_ms, &id);
    if (st != AP510_MIXTAPE_OK) {
        return mixtape_commit_or_err(st);
    }
    (void)mixtape_store_commit();
    send_u32(id);
    return 0;
}

static int handle_mixtape_delete(const char *line) {
    const char *p = line + CDC_CMD_MIXTAPE_DELETE_LEN;
    while (*p == ' ')
        p++;
    const uint32_t id = parse_u32(&p);
    ap510_mixtape_status_t st = mixtape_delete(id);
    if (st == AP510_MIXTAPE_OK) {
        st = mixtape_store_commit();
    }
    return mixtape_commit_or_err(st);
}

static int handle_mixtape_rename(const char *line) {
    const char *p = line + CDC_CMD_MIXTAPE_RENAME_LEN;
    while (*p == ' ')
        p++;
    const uint32_t id = parse_u32(&p);
    while (*p == ' ')
        p++;
    if (*p == '\0') {
        send_err("name required");
        return -1;
    }
    char name[AP510_MIXTAPE_NAME_BYTES];
    put_field_unescape(name, sizeof(name), &p);
    ap510_mixtape_status_t st = mixtape_rename(id, name);
    if (st == AP510_MIXTAPE_OK) {
        st = mixtape_store_commit();
    }
    return mixtape_commit_or_err(st);
}

static int handle_mixtape_note(const char *line) {
    const char *p = line + CDC_CMD_MIXTAPE_NOTE_LEN;
    while (*p == ' ')
        p++;
    const uint32_t id = parse_u32(&p);
    while (*p == ' ')
        p++;
    if (*p == '\0') {
        send_err("note required");
        return -1;
    }
    char note[AP510_MIXTAPE_NOTE_MAX];
    put_field_unescape(note, sizeof(note), &p);
    ap510_mixtape_status_t st = mixtape_set_note(id, note, (uint16_t)strlen(note));
    if (st == AP510_MIXTAPE_OK) {
        st = mixtape_store_commit();
    }
    return mixtape_commit_or_err(st);
}

static int handle_mixtape_entry_add(const char *line) {
    const char *p = line + CDC_CMD_MIXTAPE_ENTRY_ADD_LEN;
    while (*p == ' ')
        p++;
    const uint32_t id = parse_u32(&p);
    while (*p == ' ')
        p++;
    const uint32_t track_id = parse_u32(&p);
    while (*p == ' ')
        p++;
    const uint32_t start_ms = parse_u32(&p);
    while (*p == ' ')
        p++;
    const uint32_t end_ms = parse_u32(&p);
    uint32_t index = 0U;
    ap510_mixtape_status_t st = mixtape_entry_add(id, track_id, start_ms, end_ms, 0U, &index);
    if (st == AP510_MIXTAPE_OK) {
        st = mixtape_store_commit();
    }
    if (st != AP510_MIXTAPE_OK) {
        return mixtape_commit_or_err(st);
    }
    send_u32(index);
    return 0;
}

static int handle_mixtape_entry_remove(const char *line) {
    const char *p = line + CDC_CMD_MIXTAPE_ENTRY_REMOVE_LEN;
    while (*p == ' ')
        p++;
    const uint32_t id = parse_u32(&p);
    while (*p == ' ')
        p++;
    const uint32_t index = parse_u32(&p);
    ap510_mixtape_status_t st = mixtape_entry_remove(id, index);
    if (st == AP510_MIXTAPE_OK) {
        st = mixtape_store_commit();
    }
    return mixtape_commit_or_err(st);
}

static int handle_mixtape_entry_move(const char *line) {
    const char *p = line + CDC_CMD_MIXTAPE_ENTRY_MOVE_LEN;
    while (*p == ' ')
        p++;
    const uint32_t id = parse_u32(&p);
    while (*p == ' ')
        p++;
    const uint32_t from = parse_u32(&p);
    while (*p == ' ')
        p++;
    const uint32_t to = parse_u32(&p);
    ap510_mixtape_status_t st = mixtape_entry_move(id, from, to);
    if (st == AP510_MIXTAPE_OK) {
        st = mixtape_store_commit();
    }
    return mixtape_commit_or_err(st);
}

static int handle_mixtape_entry_trim(const char *line) {
    const char *p = line + CDC_CMD_MIXTAPE_ENTRY_TRIM_LEN;
    while (*p == ' ')
        p++;
    const uint32_t id = parse_u32(&p);
    while (*p == ' ')
        p++;
    const uint32_t index = parse_u32(&p);
    while (*p == ' ')
        p++;
    const uint32_t start_ms = parse_u32(&p);
    while (*p == ' ')
        p++;
    const uint32_t end_ms = parse_u32(&p);
    ap510_mixtape_status_t st = mixtape_entry_trim(id, index, start_ms, end_ms);
    if (st == AP510_MIXTAPE_OK) {
        st = mixtape_store_commit();
    }
    return mixtape_commit_or_err(st);
}

static int handle_mixtape_play(const char *line) {
    const char *p = line + CDC_CMD_MIXTAPE_PLAY_LEN;
    while (*p == ' ')
        p++;
    const uint32_t id = parse_u32(&p);
    if (mixtape_get(id) == NULL) {
        send_err("mixtape not found");
        return -1;
    }
    app_runtime_play_mixtape(id);
    send_ok();
    return 0;
}

static int handle_mixtape_stop(void) {
    app_runtime_stop_mixtape();
    send_ok();
    return 0;
}

/* ---- dispatch ----------------------------------------------------------- */

/* Every handler gets the whole line; the wrappers below only discard it for
 * the fixed commands. This keeps the table one {name, prefix, handler} entry
 * per command instead of a 22-way if/else chain. */
typedef void (*cdc_handler_t)(const char *line);

#define CDC_NOARG_WRAPPER(name, fn)                                                                \
    static void name(const char *line) {                                                           \
        (void)line;                                                                                \
        fn();                                                                                      \
    }
#define CDC_LINE_WRAPPER(name, fn)                                                                 \
    static void name(const char *line) {                                                           \
        (void)fn(line);                                                                            \
    }

CDC_NOARG_WRAPPER(dispatch_ping, handle_ping)
CDC_NOARG_WRAPPER(dispatch_info, handle_info)
CDC_NOARG_WRAPPER(dispatch_storage, handle_storage)
CDC_NOARG_WRAPPER(dispatch_status, handle_status)
CDC_NOARG_WRAPPER(dispatch_pause, handle_pause)
CDC_NOARG_WRAPPER(dispatch_stop, handle_stop)
CDC_NOARG_WRAPPER(dispatch_next, handle_next)
CDC_NOARG_WRAPPER(dispatch_prev, handle_prev)
CDC_NOARG_WRAPPER(dispatch_mixtape_list, handle_mixtape_list)
CDC_NOARG_WRAPPER(dispatch_mixtape_stop, handle_mixtape_stop)
CDC_LINE_WRAPPER(dispatch_play, handle_play)
CDC_LINE_WRAPPER(dispatch_seek, handle_seek)
CDC_LINE_WRAPPER(dispatch_volume, handle_volume)
CDC_LINE_WRAPPER(dispatch_mixtape_get, handle_mixtape_get)
CDC_LINE_WRAPPER(dispatch_mixtape_create, handle_mixtape_create)
CDC_LINE_WRAPPER(dispatch_mixtape_delete, handle_mixtape_delete)
CDC_LINE_WRAPPER(dispatch_mixtape_rename, handle_mixtape_rename)
CDC_LINE_WRAPPER(dispatch_mixtape_note, handle_mixtape_note)
CDC_LINE_WRAPPER(dispatch_mixtape_entry_add, handle_mixtape_entry_add)
CDC_LINE_WRAPPER(dispatch_mixtape_entry_remove, handle_mixtape_entry_remove)
CDC_LINE_WRAPPER(dispatch_mixtape_entry_move, handle_mixtape_entry_move)
CDC_LINE_WRAPPER(dispatch_mixtape_entry_trim, handle_mixtape_entry_trim)
CDC_LINE_WRAPPER(dispatch_mixtape_play, handle_mixtape_play)

typedef struct {
    const char *name;
    /* 0 = exact match; nonzero = match this many leading bytes. */
    size_t prefix_len;
    cdc_handler_t handler;
} cdc_command_t;

static const cdc_command_t kCommands[] = {
    {CDC_CMD_PING, 0U, dispatch_ping},
    {CDC_CMD_INFO, 0U, dispatch_info},
    {CDC_CMD_STORAGE, 0U, dispatch_storage},
    {CDC_CMD_STATUS, 0U, dispatch_status},
    {CDC_CMD_PAUSE, 0U, dispatch_pause},
    {CDC_CMD_STOP, 0U, dispatch_stop},
    {CDC_CMD_NEXT, 0U, dispatch_next},
    {CDC_CMD_PREV, 0U, dispatch_prev},
    {CDC_CMD_PLAY, CDC_CMD_PLAY_LEN, dispatch_play},
    {CDC_CMD_SEEK, CDC_CMD_SEEK_LEN, dispatch_seek},
    {CDC_CMD_VOLUME, CDC_CMD_VOLUME_LEN, dispatch_volume},
    {CDC_CMD_MIXTAPE_LIST, 0U, dispatch_mixtape_list},
    {CDC_CMD_MIXTAPE_GET, CDC_CMD_MIXTAPE_GET_LEN, dispatch_mixtape_get},
    {CDC_CMD_MIXTAPE_CREATE, CDC_CMD_MIXTAPE_CREATE_LEN, dispatch_mixtape_create},
    {CDC_CMD_MIXTAPE_DELETE, CDC_CMD_MIXTAPE_DELETE_LEN, dispatch_mixtape_delete},
    {CDC_CMD_MIXTAPE_RENAME, CDC_CMD_MIXTAPE_RENAME_LEN, dispatch_mixtape_rename},
    {CDC_CMD_MIXTAPE_NOTE, CDC_CMD_MIXTAPE_NOTE_LEN, dispatch_mixtape_note},
    {CDC_CMD_MIXTAPE_ENTRY_ADD, CDC_CMD_MIXTAPE_ENTRY_ADD_LEN, dispatch_mixtape_entry_add},
    {CDC_CMD_MIXTAPE_ENTRY_REMOVE, CDC_CMD_MIXTAPE_ENTRY_REMOVE_LEN, dispatch_mixtape_entry_remove},
    {CDC_CMD_MIXTAPE_ENTRY_MOVE, CDC_CMD_MIXTAPE_ENTRY_MOVE_LEN, dispatch_mixtape_entry_move},
    {CDC_CMD_MIXTAPE_ENTRY_TRIM, CDC_CMD_MIXTAPE_ENTRY_TRIM_LEN, dispatch_mixtape_entry_trim},
    {CDC_CMD_MIXTAPE_PLAY, CDC_CMD_MIXTAPE_PLAY_LEN, dispatch_mixtape_play},
    {CDC_CMD_MIXTAPE_STOP, 0U, dispatch_mixtape_stop},
};

static void process(const char *line) {
    for (size_t i = 0U; i < sizeof(kCommands) / sizeof(kCommands[0]); i++) {
        const cdc_command_t *cmd = &kCommands[i];
        const bool matched = cmd->prefix_len != 0U ? strncmp(line, cmd->name, cmd->prefix_len) == 0
                                                   : strcmp(line, cmd->name) == 0;
        if (matched) {
            cmd->handler(line);
            return;
        }
    }
    if (line[0] && line[0] != '#')
        send_err("unknown command");
}

static void rx(const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        const char c = (char)data[i];
        if (c == '\n' || c == '\r') {
            if (s_line_overflow) {
                send_err("line too long");
            } else if (s_line_pos) {
                s_line[s_line_pos] = '\0';
                process(s_line);
            }
            s_line_overflow = false;
            s_line_pos = 0;
        } else if (s_line_overflow) {
            /* Sticky discard: no truncated prefix may be dispatched. */
            continue;
        } else if (s_line_pos + 1 < MAX_LINE) {
            s_line[s_line_pos++] = c;
        } else {
            s_line_overflow = true;
        }
    }
}

void cdc_protocol_init(void) {
    s_line_pos = 0;
    s_line_overflow = false;
    usb_cdc_set_rx_callback(rx);
}

void cdc_protocol_notify_library_changed(void) {
}
void cdc_protocol_notify_playback_changed(void) {
}
