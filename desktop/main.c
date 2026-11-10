#include "kin_mirror.h"
#include "kin_live.h"
#include "kin_sync.h"

/* CDC line protocol command names (single source: tools/cdc_protocol.py ->
 * src/cdc_protocol_ids.h, docs/AUDIT_ARCH_DRAFT.md F-08). The firmware
 * dispatches these exact wire bytes; kin_device_connect already asserts the
 * INFO reply version, and the Connected popup shows the same constant. */
#include "../src/cdc_protocol_ids.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "raylib.h"

#define W 940
#define H 640
#define SIDE 220
#define MAX_TRACKS 512

static Color C_BG      = {248, 248, 252, 255};
static Color C_CARD    = {255, 255, 255, 255};
static Color C_SBAR    = {236, 236, 240, 255};
static Color C_DIM     = {142, 142, 147, 255};
static Color C_MAIN    = {30, 30, 32, 255};
static Color C_LINE    = {220, 220, 225, 255};
static Color C_BLUE    = {0, 122, 255, 255};
static Color C_GREEN   = {52, 199, 89, 255};
static Color C_RED     = {255, 59, 48, 255};
static Color C_FIELD   = {230, 230, 235, 255};

typedef enum { PNONE, PINFO, PWARN, PERR } popup_t;
static popup_t s_popup;
static char s_ptitle[64], s_pbody[512];

static void popup(popup_t t, const char *title, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    s_popup = t; snprintf(s_ptitle, sizeof(s_ptitle), "%s", title);
    vsnprintf(s_pbody, sizeof(s_pbody), fmt, ap); va_end(ap);
}

static void draw_popup(void) {
    if (s_popup == PNONE) return;
    int sw = GetScreenWidth(), sh = GetScreenHeight();
    DrawRectangle(0, 0, sw, sh, (Color){0,0,0,160});
    int px = (sw - 420) / 2, py = (sh - 220) / 2;
    DrawRectangleRounded((Rectangle){(float)px, (float)py, 420, 220}, 0.3f, 4, C_CARD);
    DrawRectangleRoundedLines((Rectangle){(float)px, (float)py, 420, 220}, 0.3f, 4, 1, C_LINE);
    Color tc = (s_popup == PERR) ? (Color){255,59,48,255} : (s_popup == PWARN) ? (Color){255,149,0,255} : C_BLUE;
    DrawRectangle(px + 1, py + 1, 418, 44, (Color){242,242,247,255});
    DrawText(TextFormat("%s%s", s_popup == PERR ? "!! " : s_popup == PWARN ? "! " : "i ", s_ptitle), px + 20, py + 14, 16, tc);
    DrawLine((float)px, (float)(py + 45), (float)(px + 420), (float)(py + 45), C_LINE);
    DrawText(s_pbody, px + 20, py + 56, 14, C_MAIN);
    Rectangle d = {(float)(px + 420 - 110), (float)(py + 220 - 42), 90, 28};
    DrawRectangleRounded(d, 0.4f, 4, C_BLUE);
    DrawText("Dismiss", (int)d.x + 16, (int)d.y + 6, 14, WHITE);
    if (CheckCollisionPointRec(GetMousePosition(), d) && IsMouseButtonPressed(0))
        s_popup = PNONE;
}

typedef enum { TAB_DEVICES, TAB_LIBRARY, TAB_CATALOG, TAB_MIRROR } tab_t;
static tab_t s_tab = TAB_DEVICES;

/* KDP v2 Mirror tab state (see desktop/kin_mirror.{h,c}). */
static kin_mirror_tab_t s_mirror_tab;

static kin_device_t s_device;
static kin_device_t s_ports[8];
static int s_nports;
static int s_connecting = -1;
static int s_refresh_timer;

typedef struct {
    uint32_t id;
    char path[100];
    char title[100];
    char artist[100];
    char album[100];
    uint32_t dur;
    uint16_t year;
    uint16_t track;
} track_t;

static track_t s_tracks[MAX_TRACKS];
static int s_track_count, s_scroll;
static int s_loading; /* >0 while catalog fetch in progress */

static void clear_tracks(void) { s_track_count = 0; s_scroll = 0; }

static int recv_line(char *b, int m) { return kin_device_receive_line(&s_device, b, m, 3000); }

/* ---- Pipe-delimited field parser (handles empty fields and escaping) ---- */

static const char *next_field_unescape(const char *p, char *dst, int max) {
    int i = 0;
    while (*p && *p != '|' && i + 1 < max) {
        if (*p == '\\' && *(p + 1)) {
            p++;
            if (*p == 'n')      dst[i++] = '\n';
            else if (*p == 'r') dst[i++] = '\r';
            else if (*p == '|') dst[i++] = '|';
            else                dst[i++] = *p;
            p++;
        } else {
            dst[i++] = *p++;
        }
    }
    dst[i] = '\0';
    if (*p == '|') p++;
    return p;
}

static void escape_field(char *dst, int max, const char *src) {
    int i = 0;
    while (*src && i + 1 < max) {
        if (*src == '\\' || *src == '|' || *src == '\n' || *src == '\r') {
            if (i + 2 >= max) break;
            dst[i++] = '\\';
            if (*src == '\n')      dst[i++] = 'n';
            else if (*src == '\r') dst[i++] = 'r';
            else                   dst[i++] = *src;
            src++;
        } else {
            dst[i++] = *src++;
        }
    }
    dst[i] = '\0';
}

static int parse_track_line(const char *buf, track_t *t) {
    const char *p = buf;
    char tmp[32];
    p = next_field_unescape(p, tmp, sizeof(tmp)); t->id = (uint32_t)atoi(tmp);
    p = next_field_unescape(p, t->path, (int)sizeof(t->path));
    p = next_field_unescape(p, t->title, (int)sizeof(t->title));
    p = next_field_unescape(p, t->artist, (int)sizeof(t->artist));
    p = next_field_unescape(p, t->album, (int)sizeof(t->album));
    p = next_field_unescape(p, tmp, sizeof(tmp)); t->dur = (uint32_t)atoi(tmp);
    p = next_field_unescape(p, tmp, sizeof(tmp)); t->year = (uint16_t)atoi(tmp);
    p = next_field_unescape(p, tmp, sizeof(tmp)); t->track = (uint16_t)atoi(tmp);
    return 1;
}

/* ---- Catalog refresh ---- */

#define RECV_BUF 512

static void pull_catalog(void) {
    clear_tracks();
    if (!s_device.connected) return;
    s_loading++;
    if (!kin_device_send(&s_device, CDC_CMD_LIST)) { popup(PERR, "Comm error", "LIST command failed."); s_loading--; return; }
    char buf[RECV_BUF];
    if (!recv_line(buf, RECV_BUF)) { s_loading--; return; }
    int n = atoi(buf); if (n > MAX_TRACKS) n = MAX_TRACKS;
    for (int i = 0; i < n; i++) {
        if (!recv_line(buf, RECV_BUF)) break;
        char cmd[32]; snprintf(cmd, 32, "GET %d", atoi(buf));
        if (!kin_device_send(&s_device, cmd) || !recv_line(buf, RECV_BUF)) break;
        if (s_track_count < MAX_TRACKS) {
            parse_track_line(buf, &s_tracks[s_track_count++]);
        }
    }
    s_loading--;
}

/* ---- Connect / disconnect ---- */

static void try_connect(int idx) {
    if (s_connecting >= 0 || s_device.connected) return;
    s_connecting = idx;
}

static void disconnect_device(void) {
    if (s_device.connected) {
        kin_device_disconnect(&s_device);
        clear_tracks();
    }
}

static void poll_connect(void) {
    if (s_device.connected) return;

    /* Re-scan and auto-connect when a device appears. */
    if (s_connecting < 0) {
        s_nports = 0;
        kin_device_scan(s_ports, 8, &s_nports);
        if (s_nports > 0) {
            s_connecting = 0;
        } else {
            s_connecting = -1;
        }
        return;
    }

    if (s_connecting >= s_nports) {
        s_connecting = -1;
        return;
    }

    if (s_device.connected) { s_connecting = -1; return; }

    /* Re-scan the port name in case it changed (e.g. after re-enumeration). */
    kin_device_scan(s_ports, 8, &s_nports);
    if (s_connecting >= s_nports) { s_connecting = -1; return; }

    kin_error_t e = kin_device_connect(&s_ports[s_connecting]);
    if (e == KIN_OK) {
        s_device = s_ports[s_connecting];
        s_connecting = -1;
        s_refresh_timer = 0;
        pull_catalog();
        popup(PINFO, "Connected", "Connected to %s\nProtocol v%s, catalog: %d tracks",
              s_device.port_name, CDC_PROTOCOL_VERSION, s_track_count);
    } else {
        /* The firmware asserted the CDC protocol version at connect; a
         * KIN_ERR_WRONG_DEVICE here means the INFO reply drifted from the
         * single-sourced header (tools/cdc_protocol.py). Fail loudly. */
        if (e == KIN_ERR_WRONG_DEVICE || e == KIN_ERR_NOT_RESPONDING) {
            popup(PERR, "Connect failed", "%s", kin_device_error_string(e));
        }
        s_connecting++;
    }
}

/* ---- Detect disconnection ---- */

static int s_disconnect_check;

static void check_connection(void) {
    if (!s_device.connected) return;
    if (!kin_device_ping(&s_device)) {
        disconnect_device();
        popup(PWARN, "Disconnected", "Device stopped responding.");
    }
}

/* ---- Catalog binary writer (writes .kin/catalog.bin via MSC volume) ---- */

#define KIN_CATALOG_MAGIC "KINCAT"
#define KIN_CATALOG_MAGIC_BYTES 6U
#define KIN_CATALOG_HEADER_BYTES 32U
#define KIN_CATALOG_RECORD_BYTES 320U
#define KIN_CATALOG_PATH_BYTES 100U
#define KIN_CATALOG_TEXT_BYTES 64U

static void le16(uint8_t *out, uint16_t v) {
    out[0] = (uint8_t)(v & 0xFF); out[1] = (uint8_t)((v >> 8) & 0xFF);
}

static void le32(uint8_t *out, uint32_t v) {
    out[0] = (uint8_t)(v & 0xFF); out[1] = (uint8_t)((v >> 8) & 0xFF);
    out[2] = (uint8_t)((v >> 16) & 0xFF); out[3] = (uint8_t)((v >> 24) & 0xFF);
}

static void put_text(uint8_t *out, int cap, const char *s) {
    memset(out, 0, (size_t)cap);
    for (int i = 0; i < cap - 1 && s[i]; i++) out[i] = (uint8_t)s[i];
}

static int write_catalog_binary(const track_t *tracks, int count) {
    /* Find the KIN MSC volume by scanning /Volumes for .kin/catalog.bin. */
    char vol[256] = {0};
    DIR *vd = opendir("/Volumes");
    if (!vd) return 0;
    struct dirent *ve;
    while ((ve = readdir(vd)) != NULL) {
        if (ve->d_name[0] == '.') continue;
        char kp[512];
        snprintf(kp, sizeof(kp), "/Volumes/%s/.kin", ve->d_name);
        struct stat st;
        if (stat(kp, &st) == 0 && S_ISDIR(st.st_mode)) {
            snprintf(vol, sizeof(vol), "%s", ve->d_name);
            break;
        }
    }
    closedir(vd);
    if (vol[0] == '\0') return 0;

    /* Write catalog header + records. */
    char path[512];
    snprintf(path, sizeof(path), "/Volumes/%s/.kin/catalog.bin", vol);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return 0;

    uint8_t hdr[KIN_CATALOG_HEADER_BYTES];
    memset(hdr, 0, sizeof(hdr));
    memcpy(hdr, KIN_CATALOG_MAGIC, KIN_CATALOG_MAGIC_BYTES);
    le16(&hdr[6], 1);           /* version */
    le16(&hdr[8], KIN_CATALOG_RECORD_BYTES);
    le32(&hdr[12], (uint32_t)count);
    le32(&hdr[16], (uint32_t)count);  /* generation = count (simple) */
    write(fd, hdr, sizeof(hdr));

    for (int i = 0; i < count; i++) {
        uint8_t rec[KIN_CATALOG_RECORD_BYTES];
        memset(rec, 0, sizeof(rec));
        le32(&rec[0], tracks[i].id);
        le32(&rec[4], tracks[i].dur);
        /* audio_offset, art_offset, art_length = 0 (not needed for catalog) */
        le16(&rec[20], tracks[i].year);
        le16(&rec[22], tracks[i].track);
        /* art_format=0, flags=0 at 24,25 */
        put_text(&rec[28], KIN_CATALOG_PATH_BYTES, tracks[i].path);
        put_text(&rec[128], KIN_CATALOG_TEXT_BYTES, tracks[i].title);
        put_text(&rec[192], KIN_CATALOG_TEXT_BYTES, tracks[i].artist);
        put_text(&rec[256], KIN_CATALOG_TEXT_BYTES, tracks[i].album);
        write(fd, rec, sizeof(rec));
    }
    close(fd);
    return 1;
}

/* ---- Metadata editing state ---- */

static int s_edit_index = -1;
static int s_edit_field; /* 0=title, 1=artist, 2=album */
static char s_edit_buf[100];
static int s_edit_len, s_edit_cursor;
static int s_edit_timer; /* blink timer */

static void begin_edit(int idx, int field) {
    s_edit_index = idx;
    s_edit_field = field;
    const char *src = field == 0 ? s_tracks[idx].title :
                      field == 1 ? s_tracks[idx].artist : s_tracks[idx].album;
    strncpy(s_edit_buf, src, sizeof(s_edit_buf));
    s_edit_buf[sizeof(s_edit_buf) - 1] = '\0';
    s_edit_len = (int)strlen(s_edit_buf);
    s_edit_cursor = s_edit_len;
    s_edit_timer = 0;
}

static void commit_edit(void) {
    if (s_edit_index < 0 || s_edit_index >= s_track_count) return;
    track_t *t = &s_tracks[s_edit_index];
    char *dst = s_edit_field == 0 ? t->title :
                s_edit_field == 1 ? t->artist : t->album;
    strncpy(dst, s_edit_buf, sizeof(t->title));
    dst[sizeof(t->title) - 1] = '\0';

    /* Write the full catalog binary to the mounted MSC volume. */
    if (write_catalog_binary(s_tracks, s_track_count)) {
        /* MSC write succeeded — tell firmware to reload. */
        kin_device_send(&s_device, CDC_CMD_RESCAN);
        char resp[RECV_BUF];
        recv_line(resp, RECV_BUF);
        /* Ignore RESCAN response — catalog is always freshly read. */
    } else {
        /* MSC volume not accessible — fall back to legacy PUT. */
        char epath[120], etitle[120], eartist[120], ealbum[120];
        escape_field(epath, sizeof(epath), t->path);
        escape_field(etitle, sizeof(etitle), t->title);
        escape_field(eartist, sizeof(eartist), t->artist);
        escape_field(ealbum, sizeof(ealbum), t->album);

        char cmd[512];
        snprintf(cmd, sizeof(cmd), CDC_CMD_PUT "%u|%s|%s|%s|%s|%u|%u|%u",
                 t->id, epath, etitle, eartist, ealbum, t->dur, t->year, t->track);
        if (!kin_device_send(&s_device, cmd)) {
            popup(PERR, "Save failed", "PUT command failed.");
            return;
        }
        char resp[RECV_BUF];
        if (!recv_line(resp, RECV_BUF) || strcmp(resp, "OK") != 0) {
            popup(PERR, "Save failed", "Device: %s", resp);
        }
    }
    s_edit_index = -1;
}

static void cancel_edit(void) {
    s_edit_index = -1;
}

/* ---- Sidebar ---- */

static void draw_sidebar(void) {
    DrawRectangleRec((Rectangle){0, 0, SIDE, H}, C_SBAR);
    DrawLine((float)SIDE, 0, (float)SIDE, (float)H, C_LINE);
    DrawText("KIN Sync", 20, 32, 22, C_MAIN);
    int y = 76;
    struct { const char *l; tab_t t; } items[] = {
        {"Devices", TAB_DEVICES}, {"Library", TAB_LIBRARY}, {"Catalog", TAB_CATALOG},
        {"Mirror", TAB_MIRROR}};
    for (int i = 0; i < 4; i++) {
        Rectangle r = {12, (float)y, SIDE - 24, 40};
        DrawRectangleRounded(r, 0.3f, 4, s_tab == items[i].t ? C_CARD : (Color){0,0,0,0});
        DrawText(items[i].l, 24, y + 10, 15, s_tab == items[i].t ? C_MAIN : C_DIM);
        if (CheckCollisionPointRec(GetMousePosition(), r) && IsMouseButtonPressed(0)) {
            if (s_edit_index >= 0) commit_edit();
            s_tab = items[i].t;
        }
        y += 48;
    }
    y = H - 70;
    if (s_connecting >= 0) {
        DrawCircle(24, y + 4, 5, (Color){255,149,0,255});
        DrawText("Connecting...", 36, y, 13, C_DIM);
    } else if (s_device.connected) {
        DrawCircle(24, y + 4, 5, C_GREEN);
        DrawText("Connected", 36, y, 13, C_DIM);
        DrawText(s_device.port_name, 36, y + 18, 11, C_DIM);
    } else {
        DrawCircle(24, y + 4, 5, C_RED);
        DrawText("Disconnected", 36, y, 13, C_DIM);
    }
}

/* ---- Devices tab ---- */

static void draw_devices(void) {
    int x = SIDE + 32, y = 32;
    DrawText("Devices", x, y, 28, C_MAIN); y += 50;

    s_nports = 0;
    kin_device_scan(s_ports, 8, &s_nports);

    if (s_nports == 0) {
        DrawText("No KIN devices found", x + 4, y, 16, C_DIM); y += 24;
        DrawText("Plug in your KIN player via USB", x + 4, y, 14, C_DIM); y += 20;
        DrawText("Both USB-C ports: power+debug and data", x + 4, y, 14, C_DIM);
        return;
    }

    Rectangle disconnect_btn = {0};
    if (s_device.connected) {
        disconnect_btn = (Rectangle){(float)(x + 4), (float)(y + 8), 110, 36};
        DrawRectangleRounded(disconnect_btn, 0.4f, 4, (Color){255,59,48,255});
        DrawText("Disconnect", (int)disconnect_btn.x + 8, (int)disconnect_btn.y + 10, 13, WHITE);
        y += 52;
    }

    for (int i = 0; i < s_nports; i++) {
        Rectangle card = {(float)x, (float)y, W - SIDE - 96, 64};
        DrawRectangleRounded(card, 0.3f, 4, C_CARD);
        DrawRectangleRoundedLines(card, 0.3f, 4, 1, C_LINE);

        DrawText("KIN Music Player", x + 16, y + 8, 16, C_MAIN);
        DrawText(s_ports[i].port_name, x + 16, y + 30, 13, C_DIM);

        int active = s_device.connected && strcmp(s_device.port_name, s_ports[i].port_name) == 0;
        int trying = s_connecting == i;
        int bw = 100;
        Color bc = active ? (Color){142,142,147,255} : (trying ? (Color){255,149,0,255} : C_BLUE);
        Rectangle btn = {(float)x + card.width - bw - 16, (float)y + 16, (float)bw, 32};
        DrawRectangleRounded(btn, 0.4f, 4, bc);
        const char *lb = active ? "Connected" : (trying ? "..." : "Connect");
        int tw = MeasureText(lb, 14);
        DrawText(lb, (int)btn.x + (bw - tw) / 2, (int)btn.y + 8, 14, WHITE);

        if (!active && !trying && s_connecting < 0 &&
            CheckCollisionPointRec(GetMousePosition(), btn) && IsMouseButtonPressed(0))
            try_connect(i);

        y += 74;
    }

    if (s_device.connected && CheckCollisionPointRec(GetMousePosition(), disconnect_btn) && IsMouseButtonPressed(0)) {
        if (s_edit_index >= 0) cancel_edit();
        disconnect_device();
    }
}

/* ---- Track row rendering (shared between Library and Catalog) ---- */

static const char *or_unknown(const char *s) {
    return (s && s[0]) ? s : "Unknown";
}

static void draw_track_row(int x, int *y, int w, int i, int is_catalog) {
    int ih = is_catalog ? 48 : 52;
    int ty = *y;
    track_t *t = &s_tracks[i];
    int row_w = w - SIDE - 64;

    DrawRectangle(x, ty, row_w, ih - 2, i % 2 ? (Color){242,242,247,255} : C_CARD);

    char num[8];
    snprintf(num, sizeof(num), "%d.", i + 1);
    DrawText(num, x + 4, ty + (is_catalog ? 4 : 6), 13, C_DIM);

    int lx = x + 32;
    DrawText(or_unknown(t->title), lx, ty + (is_catalog ? 4 : 6), 15, C_MAIN);
    DrawText(or_unknown(t->artist), lx, ty + (is_catalog ? 24 : 26), 13, C_DIM);

    if (!is_catalog) {
        char dur[16];
        int dm = t->dur / 60000, ds = (t->dur / 1000) % 60;
        snprintf(dur, 16, "%d:%02d", dm, ds);
        DrawText(dur, x + row_w - 60, ty + 14, 13, C_DIM);
    }

    /* Status dots for catalog view */
    if (is_catalog && t->year > 0) {
        DrawCircle(x + row_w - 16, ty + 10, 3, C_GREEN);
    }
}

/* ---- Library tab ---- */

static void draw_library(void) {
    int x = SIDE + 32, y = 32;
    DrawText("Library", x, y, 28, C_MAIN); y += 50;
    if (!s_device.connected) {
        DrawText("Connect to a device to browse", x + 4, y, 16, C_DIM);
        return;
    }
    if (s_loading) {
        DrawText("Loading catalog...", x + 4, y, 14, C_DIM);
        return;
    }
    if (s_track_count == 0) {
        DrawText("No tracks in catalog.", x + 4, y, 14, C_DIM); y += 20;
        DrawText("Drop MP3s onto the KIN drive and refresh in Catalog.", x + 4, y, 14, C_DIM);
        return;
    }

    int vh = H - 100, ih = 52, th = s_track_count * ih;
    float w = GetMouseWheelMove(); s_scroll -= (int)w * ih;
    if (s_scroll < 0) s_scroll = 0;
    if (s_scroll > th - vh && th > vh) s_scroll = th - vh;

    for (int i = 0; i < s_track_count; i++) {
        int ty = (y - s_scroll) + i * ih;
        if (ty + ih < y || ty > y + vh) continue;
        draw_track_row(x, &ty, W, i, 0);
    }
}

/* ---- Catalog tab ---- */

static void draw_catalog(void) {
    int x = SIDE + 32, y = 32;
    DrawText("Catalog", x, y, 28, C_MAIN); y += 50;
    if (!s_device.connected) {
        DrawText("Connect to a device to manage the catalog", x + 4, y, 16, C_DIM);
        return;
    }

    char buf[64];
    snprintf(buf, sizeof(buf), "%d tracks  |  Click a field to edit", s_track_count);
    DrawText(buf, x + 4, y, 14, C_DIM); y += 30;

    /* Refresh + Disconnect buttons */
    Rectangle rb = {(float)x, (float)y, 100, 32};
    DrawRectangleRounded(rb, 0.4f, 4, C_BLUE);
    DrawText("Refresh", x + 12, y + 8, 13, WHITE);

    Rectangle dsb = {(float)(x + 114), (float)y, 100, 32};
    DrawRectangleRounded(dsb, 0.4f, 4, (Color){255,59,48,255});
    DrawText("Disconnect", x + 118, y + 8, 13, WHITE);

    if (CheckCollisionPointRec(GetMousePosition(), rb) && IsMouseButtonPressed(0)) {
        if (s_edit_index >= 0) commit_edit();
        pull_catalog();
    }
    if (CheckCollisionPointRec(GetMousePosition(), dsb) && IsMouseButtonPressed(0)) {
        if (s_edit_index >= 0) cancel_edit();
        disconnect_device();
    }

    y += 46;

    if (s_loading) {
        DrawText("Loading...", x + 4, y, 14, C_DIM);
        return;
    }
    if (s_track_count == 0) {
        DrawText("No tracks yet.", x + 4, y, 14, C_DIM); y += 20;
        DrawText("Drop MP3 files onto the KIN mass-storage drive.", x + 4, y, 14, C_DIM); y += 20;
        DrawText("Then refresh this page to pull the catalog.", x + 4, y, 14, C_DIM);
        return;
    }

    int vh = H - y - 20, ih = 48, th = s_track_count * ih;
    float w = GetMouseWheelMove(); s_scroll -= (int)w * ih;
    if (s_scroll < 0) s_scroll = 0;
    if (s_scroll > th - vh && th > vh) s_scroll = th - vh;

    for (int i = 0; i < s_track_count; i++) {
        int ty = (y - s_scroll) + i * ih;
        if (ty + ih < y || ty > y + vh) continue;

        track_t *t = &s_tracks[i];
        int row_w = W - SIDE - 64;
        DrawRectangle(x, ty, row_w, ih - 2, i % 2 ? (Color){242,242,247,255} : C_CARD);

        /* Track number */
        char num[8]; snprintf(num, sizeof(num), "%d.", i + 1);
        DrawText(num, x + 4, ty + 5, 13, C_DIM);

        /* Three editable fields side by side */
        const char *fields[3] = { t->title, t->artist, t->album };
        const char *labels[3] = { "Title", "Artist", "Album" };
        int fw = (row_w - 40) / 3;
        int fx = x + 32;

        for (int f = 0; f < 3; f++) {
            Rectangle fr = {(float)fx, (float)ty + 2, (float)fw, (float)(ih - 6)};

            if (s_edit_index == i && s_edit_field == f) {
                /* Editing: draw input box */
                DrawRectangleRounded(fr, 0.2f, 4, WHITE);
                DrawRectangleRoundedLines(fr, 0.2f, 4, 1, C_BLUE);

                char display[120];
                int blen = s_edit_len;
                if (blen > 25) blen = 25;
                memcpy(display, s_edit_buf, (size_t)blen);
                display[blen] = '\0';

                int tx = fx + 6;
                DrawText(display, tx, ty + 7, 14, C_MAIN);

                /* Cursor blink */
                int cw = MeasureText(display, 14);
                if ((s_edit_timer / 20) % 2 == 0) {
                    DrawText("_", tx + cw, ty + 7, 14, C_BLUE);
                }
            } else {
                /* Display field value with fallback */
                const char *val = or_unknown(fields[f]);
                Color fc = fields[f][0] ? C_MAIN : C_DIM;

                /* Click to edit */
                if (CheckCollisionPointRec(GetMousePosition(), fr) && IsMouseButtonPressed(0)) {
                    if (s_edit_index >= 0 && s_edit_index != i) commit_edit();
                    if (s_edit_index == i && s_edit_field == f) {
                        commit_edit();
                    } else {
                        begin_edit(i, f);
                    }
                }

                if (s_edit_index == i) {
                    /* Highlight row being edited */
                    DrawRectangleRoundedLines(fr, 0.2f, 4, 1, C_BLUE);
                }

                DrawText(val, fx + 6, ty + 7, 14, fc);
            }

            fx += fw + 4;
        }

        /* Year indicator dot */
        if (t->year > 0) {
            DrawCircle(x + row_w - 12, ty + 10, 3, C_GREEN);
        }
    }
}

static void handle_edit_input(void) {
    if (s_edit_index < 0) return;
    s_edit_timer++;

    int key = GetCharPressed();
    while (key > 0) {
        /* Reject | and \n — they would break the pipe-delimited protocol. */
        if (key == '|' || key == '\n' || key == '\r') { key = GetCharPressed(); continue; }
        if (key >= 32 && key <= 126 && s_edit_len < 99) {
            memmove(s_edit_buf + s_edit_cursor + 1, s_edit_buf + s_edit_cursor,
                    (size_t)(s_edit_len - s_edit_cursor));
            s_edit_buf[s_edit_cursor] = (char)key;
            s_edit_len++;
            s_edit_cursor++;
        }
        key = GetCharPressed();
    }

    if (IsKeyPressed(KEY_BACKSPACE) && s_edit_cursor > 0) {
        memmove(s_edit_buf + s_edit_cursor - 1, s_edit_buf + s_edit_cursor,
                (size_t)(s_edit_len - s_edit_cursor));
        s_edit_len--;
        s_edit_cursor--;
    }
    if (IsKeyPressed(KEY_DELETE) && s_edit_cursor < s_edit_len) {
        memmove(s_edit_buf + s_edit_cursor, s_edit_buf + s_edit_cursor + 1,
                (size_t)(s_edit_len - s_edit_cursor - 1));
        s_edit_len--;
    }
    if (IsKeyPressed(KEY_LEFT) && s_edit_cursor > 0) s_edit_cursor--;
    if (IsKeyPressed(KEY_RIGHT) && s_edit_cursor < s_edit_len) s_edit_cursor++;
    if (IsKeyPressed(KEY_HOME)) s_edit_cursor = 0;
    if (IsKeyPressed(KEY_END)) s_edit_cursor = s_edit_len;
    if (IsKeyPressed(KEY_ENTER)) commit_edit();
    if (IsKeyPressed(KEY_ESCAPE)) cancel_edit();
    if (IsKeyPressed(KEY_TAB)) {
        /* Cycle through fields */
        s_edit_field = (s_edit_field + 1) % 3;
        const char *src = s_edit_field == 0 ? s_tracks[s_edit_index].title :
                          s_edit_field == 1 ? s_tracks[s_edit_index].artist :
                                              s_tracks[s_edit_index].album;
        strncpy(s_edit_buf, src, sizeof(s_edit_buf));
        s_edit_buf[sizeof(s_edit_buf) - 1] = '\0';
        s_edit_len = (int)strlen(s_edit_buf);
        s_edit_cursor = s_edit_len;
    }
}

int main(void) {
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE);
    InitWindow(W, H, "KIN Sync");
    SetTargetFPS(60);

    memset(&s_device, 0, sizeof(s_device));
    s_device.fd = -1;
    kin_mirror_tab_init(&s_mirror_tab); /* preloads the first v2 fixture */

    while (!WindowShouldClose()) {
        poll_connect();

        /* Periodic connection check (every ~5s when connected) */
        if (s_device.connected) {
            s_disconnect_check++;
            if (s_disconnect_check >= 300) {
                s_disconnect_check = 0;
                check_connection();
            }
        } else {
            s_disconnect_check = 0;
        }

        handle_edit_input();

        /* Mirror tab: pacing, virtual input, live drain, dropped fixtures. */
        if (s_tab == TAB_MIRROR) {
            kin_mirror_tab_update(&s_mirror_tab);
        }

        BeginDrawing();
        ClearBackground(C_BG);
        draw_sidebar();
        switch (s_tab) {
        case TAB_DEVICES: draw_devices(); break;
        case TAB_LIBRARY: draw_library(); break;
        case TAB_CATALOG: draw_catalog(); break;
        case TAB_MIRROR: kin_mirror_tab_draw(&s_mirror_tab); break;
        }
        draw_popup();
        EndDrawing();
    }

    if (s_edit_index >= 0) commit_edit();
    if (s_device.connected) kin_device_disconnect(&s_device);
    kin_mirror_tab_cleanup(&s_mirror_tab);
    CloseWindow();
    return 0;
}
