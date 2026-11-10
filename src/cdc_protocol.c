#include "cdc_protocol.h"

#include <stdio.h>
#include <string.h>

#include "app_runtime.h"
#include "audio_player.h"
#include "ff.h"
#include "fs_storage.h"
#include "id3.h"
#include "kin_catalog.h"
#include "kin_catalog_format.h"
#include "mixtape.h"
#include "mixtape_store.h"
#include "usb_cdc.h"
#include "usb_msc.h"

#define MAX_LINE 512

static char s_line[MAX_LINE];
static size_t s_line_pos;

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

    const uint32_t id = parse_u32(&p);
    const uint32_t count = kin_catalog_count();
    for (uint32_t i = 0; i < count; i++) {
        kin_catalog_record_t rec;
        if (!kin_catalog_get(i, &rec))
            continue;
        if (rec.id != id)
            continue;
        if (!audio_player_load(rec.path)) {
            send_err("load failed");
            return -1;
        }
        if (!audio_player_play()) {
            send_err("play failed");
            return -1;
        }
        send_ok();
        return 0;
    }
    send_err("not found");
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

/* ---- catalog CRUD ------------------------------------------------------- */

static int handle_put(const char *line) {
    const char *p = line + CDC_CMD_PUT_LEN;
    kin_catalog_record_t rec;
    memset(&rec, 0, sizeof(rec));

    rec.id = parse_u32(&p);
    if (*p != '|') {
        send_err("bad PUT: expected id|path|...");
        return -1;
    }
    p++;
    put_field_unescape(rec.path, sizeof(rec.path), &p);
    put_field_unescape(rec.title, sizeof(rec.title), &p);
    put_field_unescape(rec.artist, sizeof(rec.artist), &p);
    put_field_unescape(rec.album, sizeof(rec.album), &p);
    rec.duration_ms = parse_u32(&p);
    if (*p != '|') {
        send_err("bad PUT: expected |year");
        return -1;
    }
    p++;
    const uint32_t raw_year = parse_u32(&p);
    rec.year = (raw_year > 65535U) ? 0U : (uint16_t)raw_year;
    if (*p != '|') {
        send_err("bad PUT: expected |track");
        return -1;
    }
    p++;
    const uint32_t raw_track = parse_u32(&p);
    rec.track_number = (raw_track > 65535U) ? 0U : (uint16_t)raw_track;

    if (kin_catalog_put(&rec) != KIN_CATALOG_OK) {
        send_err("catalog write failed");
        return -1;
    }
    printf("[CDC] PUT ok id=%lu\r\n", (unsigned long)rec.id);
    send_ok();
    return 0;
}

static int handle_del(const char *line) {
    const char *p = line + CDC_CMD_DEL_LEN;
    const uint32_t id = parse_u32(&p);
    if (kin_catalog_remove(id) != KIN_CATALOG_OK) {
        send_err("catalog remove failed");
        return -1;
    }
    send_ok();
    return 0;
}

static int handle_list(void) {
    /* Count valid records first so the header count matches the lines we send.
     * Skipping records mid-stream would desync the line-oriented CDC protocol:
     * the host expects exactly <count> lines, and reading a partial response
     * as the next command would corrupt the session. */
    const uint32_t total = kin_catalog_count();
    uint32_t valid = 0;
    for (uint32_t i = 0; i < total; i++) {
        kin_catalog_record_t rec;
        if (kin_catalog_get(i, &rec))
            valid++;
    }
    send_u32(valid);
    for (uint32_t i = 0; i < total; i++) {
        kin_catalog_record_t rec;
        if (kin_catalog_get(i, &rec))
            send_u32(rec.id);
    }
    return 0;
}

static int handle_get(const char *line) {
    const char *p = line + CDC_CMD_GET_LEN;
    const uint32_t id = parse_u32(&p);

    const uint32_t count = kin_catalog_count();
    for (uint32_t i = 0; i < count; i++) {
        kin_catalog_record_t rec;
        if (!kin_catalog_get(i, &rec))
            continue;
        if (rec.id != id)
            continue;

        char buf[MAX_LINE];
        size_t pos = 0;
        if (!buf_put_u32(buf, &pos, sizeof(buf), rec.id) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_str_escaped(buf, &pos, sizeof(buf), rec.path) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_str_escaped(buf, &pos, sizeof(buf), rec.title) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_str_escaped(buf, &pos, sizeof(buf), rec.artist) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_str_escaped(buf, &pos, sizeof(buf), rec.album) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_u32(buf, &pos, sizeof(buf), rec.duration_ms) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_u32(buf, &pos, sizeof(buf), rec.year) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_u32(buf, &pos, sizeof(buf), rec.track_number) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '\n';
        usb_cdc_write(buf, pos);
        return 0;
    }
    send_err("not found");
    return -1;
}

static int handle_tracks(const char *line) {
    const char *p = line + CDC_CMD_TRACKS_LEN;
    while (*p == ' ')
        p++;
    uint32_t start = 0;
    uint32_t limit = 100;
    if (*p >= '0' && *p <= '9') {
        start = parse_u32(&p);
        while (*p == ' ')
            p++;
        if (*p >= '0' && *p <= '9')
            limit = parse_u32(&p);
    }

    /* Count valid records in range first, then send the count header followed
     * by the records — same convention as handle_list. Sending count last (as
     * the original code did) desyncs the CDC protocol: the host has no way to
     * know how many lines to read before seeing them. */
    const uint32_t total = kin_catalog_count();
    uint32_t valid = 0;
    for (uint32_t i = start; i < total && valid < limit; i++) {
        kin_catalog_record_t rec;
        if (kin_catalog_get(i, &rec))
            valid++;
    }
    send_u32(valid);

    char buf[MAX_LINE];
    uint32_t sent = 0;
    for (uint32_t i = start; i < total && sent < limit; i++) {
        kin_catalog_record_t rec;
        if (!kin_catalog_get(i, &rec))
            continue;

        size_t pos = 0;
        if (!buf_put_u32(buf, &pos, sizeof(buf), rec.id) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_str_escaped(buf, &pos, sizeof(buf), rec.path) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_str_escaped(buf, &pos, sizeof(buf), rec.title) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_str_escaped(buf, &pos, sizeof(buf), rec.artist) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_str_escaped(buf, &pos, sizeof(buf), rec.album) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_u32(buf, &pos, sizeof(buf), rec.duration_ms) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_u32(buf, &pos, sizeof(buf), rec.year) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '|';
        if (!buf_put_u32(buf, &pos, sizeof(buf), rec.track_number) || pos + 1 > sizeof(buf)) {
            send_err("overflow");
            return -1;
        }
        buf[pos++] = '\n';
        usb_cdc_write(buf, pos);
        sent++;
    }
    return 0;
}

static int handle_count(void) {
    send_u32(kin_catalog_count());
    return 0;
}

static int handle_scan(void) {
    /* On-device ID3 scan: walks /MUSIC/, reads tags, rebuilds catalog.
     * No desktop tool needed — the device self-indexes. */
    const uint32_t found = kin_catalog_scan();
    printf("[CDC] SCAN: %u track(s)\r\n", (unsigned int)found);
    send_u32(found);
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

static void process(const char *line) {
    if (strcmp(line, CDC_CMD_PING) == 0) {
        handle_ping();
    } else if (strcmp(line, CDC_CMD_INFO) == 0) {
        handle_info();
    } else if (strcmp(line, CDC_CMD_STORAGE) == 0) {
        handle_storage();
    } else if (strcmp(line, CDC_CMD_STATUS) == 0) {
        handle_status();
    } else if (strcmp(line, CDC_CMD_PAUSE) == 0) {
        handle_pause();
    } else if (strcmp(line, CDC_CMD_STOP) == 0) {
        handle_stop();
    } else if (strcmp(line, CDC_CMD_NEXT) == 0) {
        handle_next();
    } else if (strcmp(line, CDC_CMD_PREV) == 0) {
        handle_prev();
    } else if (strncmp(line, CDC_CMD_PLAY, CDC_CMD_PLAY_LEN) == 0) {
        handle_play(line);
    } else if (strncmp(line, CDC_CMD_SEEK, CDC_CMD_SEEK_LEN) == 0) {
        handle_seek(line);
    } else if (strncmp(line, CDC_CMD_VOLUME, CDC_CMD_VOLUME_LEN) == 0) {
        handle_volume(line);
    } else if (strncmp(line, CDC_CMD_PUT, CDC_CMD_PUT_LEN) == 0) {
        handle_put(line);
    } else if (strncmp(line, CDC_CMD_DEL, CDC_CMD_DEL_LEN) == 0) {
        handle_del(line);
    } else if (strcmp(line, CDC_CMD_LIST) == 0) {
        handle_list();
    } else if (strncmp(line, CDC_CMD_GET, CDC_CMD_GET_LEN) == 0) {
        handle_get(line);
    } else if (strncmp(line, CDC_CMD_TRACKS, CDC_CMD_TRACKS_LEN) == 0) {
        handle_tracks(line);
    } else if (strcmp(line, CDC_CMD_COUNT) == 0) {
        handle_count();
    } else if (strcmp(line, CDC_CMD_SCAN) == 0 || strcmp(line, CDC_CMD_RESCAN) == 0) {
        handle_scan();
    } else if (strcmp(line, CDC_CMD_MIXTAPE_LIST) == 0) {
        handle_mixtape_list();
    } else if (strncmp(line, CDC_CMD_MIXTAPE_GET, CDC_CMD_MIXTAPE_GET_LEN) == 0) {
        handle_mixtape_get(line);
    } else if (strncmp(line, CDC_CMD_MIXTAPE_CREATE, CDC_CMD_MIXTAPE_CREATE_LEN) == 0) {
        handle_mixtape_create(line);
    } else if (strncmp(line, CDC_CMD_MIXTAPE_DELETE, CDC_CMD_MIXTAPE_DELETE_LEN) == 0) {
        handle_mixtape_delete(line);
    } else if (strncmp(line, CDC_CMD_MIXTAPE_RENAME, CDC_CMD_MIXTAPE_RENAME_LEN) == 0) {
        handle_mixtape_rename(line);
    } else if (strncmp(line, CDC_CMD_MIXTAPE_NOTE, CDC_CMD_MIXTAPE_NOTE_LEN) == 0) {
        handle_mixtape_note(line);
    } else if (strncmp(line, CDC_CMD_MIXTAPE_ENTRY_ADD, CDC_CMD_MIXTAPE_ENTRY_ADD_LEN) == 0) {
        handle_mixtape_entry_add(line);
    } else if (strncmp(line, CDC_CMD_MIXTAPE_ENTRY_REMOVE, CDC_CMD_MIXTAPE_ENTRY_REMOVE_LEN) == 0) {
        handle_mixtape_entry_remove(line);
    } else if (strncmp(line, CDC_CMD_MIXTAPE_ENTRY_MOVE, CDC_CMD_MIXTAPE_ENTRY_MOVE_LEN) == 0) {
        handle_mixtape_entry_move(line);
    } else if (strncmp(line, CDC_CMD_MIXTAPE_ENTRY_TRIM, CDC_CMD_MIXTAPE_ENTRY_TRIM_LEN) == 0) {
        handle_mixtape_entry_trim(line);
    } else if (strncmp(line, CDC_CMD_MIXTAPE_PLAY, CDC_CMD_MIXTAPE_PLAY_LEN) == 0) {
        handle_mixtape_play(line);
    } else if (strcmp(line, CDC_CMD_MIXTAPE_STOP) == 0) {
        handle_mixtape_stop();
    } else if (line[0] && line[0] != '#') {
        send_err("unknown command");
    }
}

static void rx(const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        char c = (char)data[i];
        if (c == '\n' || c == '\r') {
            if (s_line_pos) {
                s_line[s_line_pos] = '\0';
                process(s_line);
                s_line_pos = 0;
            }
        } else if (s_line_pos + 1 < MAX_LINE) {
            s_line[s_line_pos++] = c;
        }
    }
}

void cdc_protocol_init(void) {
    s_line_pos = 0;
    usb_cdc_set_rx_callback(rx);
}

void cdc_protocol_notify_library_changed(void) {
}
void cdc_protocol_notify_playback_changed(void) {
}
