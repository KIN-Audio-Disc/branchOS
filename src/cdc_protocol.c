#include "cdc_protocol.h"

#include <string.h>

#include "kin_catalog.h"
#include "kin_catalog_format.h"
#include "usb_cdc.h"

#define MAX_LINE 512

static char s_line[MAX_LINE];
static size_t s_line_pos;

static char *utoa10(uint32_t v, char *end) {
    char *p = end;
    *--p = '\n';
    if (v == 0) { *--p = '0'; return p; }
    while (v > 0) { *--p = (char)('0' + (v % 10)); v /= 10; }
    return p;
}

static uint32_t parse_u32(const char **pp) {
    uint32_t v = 0;
    while (**pp >= '0' && **pp <= '9') { v = v * 10 + (uint32_t)(**pp - '0'); (*pp)++; }
    return v;
}

static void send_ok(void) { usb_cdc_write("OK\n", 3); }

static void send_err(const char *msg) {
    usb_cdc_write("ERR ", 4);
    usb_cdc_write(msg, strlen(msg));
    usb_cdc_write("\n", 1);
}

static void send_u32(uint32_t v) {
    char buf[16];
    char *end = buf + sizeof(buf);
    char *start = utoa10(v, end);
    usb_cdc_write(start, (size_t)(end - start));
}

static void put_field(char *dst, size_t max, const char **pp) {
    const char *p = *pp;
    size_t n = 0;
    while (*p && *p != '|' && n + 1 < max) { dst[n++] = *p++; }
    dst[n] = '\0';
    if (*p == '|') p++;
    *pp = p;
}

static int handle_put(const char *line) {
    const char *p = line + 4;
    kin_catalog_record_t rec;
    memset(&rec, 0, sizeof(rec));

    rec.id = parse_u32(&p);
    if (*p != '|') { send_err("bad PUT: expected id|path|..."); return -1; }
    p++;
    put_field(rec.path, sizeof(rec.path), &p);
    put_field(rec.title, sizeof(rec.title), &p);
    put_field(rec.artist, sizeof(rec.artist), &p);
    put_field(rec.album, sizeof(rec.album), &p);
    if (*p != '|') { send_err("bad PUT: expected |duration"); return -1; }
    p++;
    rec.duration_ms = parse_u32(&p);
    if (*p != '|') { send_err("bad PUT: expected |year"); return -1; }
    p++;
    rec.year = (uint16_t)parse_u32(&p);
    if (*p != '|') { send_err("bad PUT: expected |track"); return -1; }
    p++;
    rec.track_number = (uint16_t)parse_u32(&p);

    if (kin_catalog_put(&rec) != KIN_CATALOG_OK) {
        send_err("catalog write failed");
        return -1;
    }
    send_ok();
    return 0;
}

static int handle_del(const char *line) {
    const char *p = line + 4;
    uint32_t id = parse_u32(&p);
    if (kin_catalog_remove(id) != KIN_CATALOG_OK) {
        send_err("catalog remove failed");
        return -1;
    }
    send_ok();
    return 0;
}

static int handle_list(void) {
    uint32_t count = kin_catalog_count();
    send_u32(count);

    for (uint32_t i = 0; i < count; i++) {
        kin_catalog_record_t rec;
        if (!kin_catalog_get(i, &rec)) continue;
        send_u32(rec.id);
    }
    return 0;
}

static void buf_put_str(char *buf, size_t *pos, size_t max, const char *s) {
    while (*s && *pos + 1 < max) buf[(*pos)++] = *s++;
}

static void buf_put_u32(char *buf, size_t *pos, size_t max, uint32_t v) {
    if (v == 0) { if (*pos + 1 < max) buf[(*pos)++] = '0'; return; }
    char rev[12]; int ri = 0;
    while (v > 0) { rev[ri++] = (char)('0' + (v % 10)); v /= 10; }
    while (ri > 0 && *pos + 1 < max) buf[(*pos)++] = rev[--ri];
}

static int handle_get(const char *line) {
    const char *p = line + 4;
    uint32_t id = parse_u32(&p);

    uint32_t count = kin_catalog_count();
    for (uint32_t i = 0; i < count; i++) {
        kin_catalog_record_t rec;
        if (!kin_catalog_get(i, &rec)) continue;
        if (rec.id != id) continue;

        char buf[MAX_LINE];
        size_t pos = 0;

        buf_put_u32(buf, &pos, sizeof(buf), rec.id); buf[pos++] = '|';
        buf_put_str(buf, &pos, sizeof(buf), rec.path); buf[pos++] = '|';
        buf_put_str(buf, &pos, sizeof(buf), rec.title); buf[pos++] = '|';
        buf_put_str(buf, &pos, sizeof(buf), rec.artist); buf[pos++] = '|';
        buf_put_str(buf, &pos, sizeof(buf), rec.album); buf[pos++] = '|';
        buf_put_u32(buf, &pos, sizeof(buf), rec.duration_ms); buf[pos++] = '|';
        buf_put_u32(buf, &pos, sizeof(buf), rec.year); buf[pos++] = '|';
        buf_put_u32(buf, &pos, sizeof(buf), rec.track_number); buf[pos++] = '\n';

        usb_cdc_write(buf, pos);
        return 0;
    }

    send_err("not found");
    return -1;
}

static int handle_count(void) {
    send_u32(kin_catalog_count());
    return 0;
}

static void process(const char *line) {
    if (strncmp(line, "PUT ", 4) == 0)      { handle_put(line); }
    else if (strncmp(line, "DEL ", 4) == 0) { handle_del(line); }
    else if (strcmp(line, "LIST") == 0)     { handle_list(); }
    else if (strncmp(line, "GET ", 4) == 0) { handle_get(line); }
    else if (strcmp(line, "COUNT") == 0)    { handle_count(); }
    else if (strcmp(line, "PING") == 0)     { send_ok(); }
    else if (line[0] && line[0] != '#')     { send_err("unknown command"); }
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
