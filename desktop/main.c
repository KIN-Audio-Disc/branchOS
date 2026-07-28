#include "kin_sync.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raylib.h"

#define W 940
#define H 640
#define SIDE 220

static Color C_BG      = {248, 248, 252, 255};
static Color C_CARD    = {255, 255, 255, 255};
static Color C_SBAR    = {236, 236, 240, 255};
static Color C_DIM     = {142, 142, 147, 255};
static Color C_MAIN    = {30, 30, 32, 255};
static Color C_LINE    = {220, 220, 225, 255};
static Color C_BLUE    = {0, 122, 255, 255};
static Color C_GREEN   = {52, 199, 89, 255};
static Color C_ORANGE  = {255, 149, 0, 255};
static Color C_RED     = {255, 59, 48, 255};
static Color C_ALT     = {242, 242, 247, 255};
static Color C_OVERLAY = {0, 0, 0, 160};

typedef enum { TAB_DEVICES, TAB_LIBRARY, TAB_CATALOG } tab_t;
static tab_t s_tab = TAB_DEVICES;

/* ---- Popup ------------------------------------------------------------- */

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
    DrawRectangle(0, 0, sw, sh, C_OVERLAY);
    int px = (sw - 420) / 2, py = (sh - 220) / 2;
    DrawRectangleRounded((Rectangle){(float)px, (float)py, 420, 220}, 0.3f, 4, C_CARD);
    DrawRectangleRoundedLines((Rectangle){(float)px, (float)py, 420, 220}, 0.3f, 4, 1, C_LINE);
    Color tc = (s_popup == PERR) ? C_RED : (s_popup == PWARN) ? C_ORANGE : C_BLUE;
    const char *ic = (s_popup == PERR) ? "!! " : (s_popup == PWARN) ? "! " : "i ";
    DrawRectangle(px + 1, py + 1, 418, 44, C_ALT);
    DrawText(TextFormat("%s%s", ic, s_ptitle), px + 20, py + 14, 16, tc);
    DrawLine((float)px, (float)(py + 45), (float)(px + 420), (float)(py + 45), C_LINE);
    DrawText(s_pbody, px + 20, py + 56, 14, C_MAIN);
    Rectangle d = {(float)(px + 420 - 110), (float)(py + 220 - 42), 90, 28};
    DrawRectangleRounded(d, 0.4f, 4, C_BLUE);
    DrawText("Dismiss", (int)d.x + 16, (int)d.y + 6, 14, WHITE);
    if (CheckCollisionPointRec(GetMousePosition(), d) && IsMouseButtonPressed(0))
        s_popup = PNONE;
}

/* ---- Device state ------------------------------------------------------ */

static kin_device_t s_device;
static kin_device_t s_ports[8];
static int s_nports;
static int s_connecting; /* -1 = idle, else index being tried */
static int s_refresh_timer;

/* ---- Track model ------------------------------------------------------- */

typedef struct { uint32_t id; char path[100]; char title[100]; char artist[100]; char album[100]; uint32_t dur; } track_t;
static track_t s_tracks[512];
static int s_track_count, s_scroll;

static void clear_tracks(void) { s_track_count = 0; s_scroll = 0; }

static int recv_line(char *b, int m) { return kin_device_receive_line(&s_device, b, m, 3000); }

static void pull_catalog(void) {
    clear_tracks();
    if (!s_device.connected) return;
    if (!kin_device_send(&s_device, "LIST")) { popup(PERR, "Comm error", "LIST command failed."); return; }
    char buf[64];
    if (!recv_line(buf, 64)) return;
    int n = atoi(buf); if (n > 512) n = 512;
    for (int i = 0; i < n; i++) {
        if (!recv_line(buf, 64)) break;
        char cmd[32]; snprintf(cmd, 32, "GET %d", atoi(buf));
        if (!kin_device_send(&s_device, cmd) || !recv_line(buf, 64)) break;
        track_t *t = &s_tracks[s_track_count++];
        sscanf(buf, "%u|%99[^|]|%99[^|]|%99[^|]|%99[^|]|%u",
               &t->id, t->path, t->title, t->artist, t->album, &t->dur);
    }
}

static void try_connect(int idx) {
    if (s_connecting >= 0 || s_device.connected) return;
    s_connecting = idx;
}

static void poll_connect(void) {
    if (s_connecting < 0 || s_connecting >= s_nports) {
        if (s_connecting >= 0) {
            popup(PERR, "Connection failed",
                  "Tried %d port(s).\n"
                  "The device did not respond to PING.\n\n"
                  "Possible causes:\n"
                  "- Firmware not flashed or not running\n"
                  "- Wrong firmware version (missing CDC protocol)\n"
                  "- USB cable is charge-only (no data lines)",
                  s_nports);
        }
        s_connecting = -1;
        return;
    }
    if (s_device.connected) { s_connecting = -1; return; }

    kin_error_t e = kin_device_connect(&s_ports[s_connecting]);
    if (e == KIN_OK) {
        s_device = s_ports[s_connecting];
        s_connecting = -1;
        s_refresh_timer = 0;
        pull_catalog();
        popup(PINFO, "Connected", "Connected to %s\nCatalog: %d tracks",
              s_device.port_name, s_track_count);
    } else {
        s_connecting++;
    }
}

/* ---- Sidebar ----------------------------------------------------------- */

static void draw_sidebar(void) {
    DrawRectangleRec((Rectangle){0, 0, SIDE, H}, C_SBAR);
    DrawLine((float)SIDE, 0, (float)SIDE, (float)H, C_LINE);
    DrawText("KIN Sync", 20, 32, 22, C_MAIN);
    int y = 76;

    struct { const char *l; tab_t t; } items[] = {
        {"Devices", TAB_DEVICES}, {"Library", TAB_LIBRARY}, {"Catalog", TAB_CATALOG}};
    for (int i = 0; i < 3; i++) {
        Rectangle r = {12, (float)y, SIDE - 24, 40};
        DrawRectangleRounded(r, 0.3f, 4, s_tab == items[i].t ? C_CARD : (Color){0,0,0,0});
        DrawText(items[i].l, 24, y + 10, 15, s_tab == items[i].t ? C_MAIN : C_DIM);
        if (CheckCollisionPointRec(GetMousePosition(), r) && IsMouseButtonPressed(0))
            s_tab = items[i].t;
        y += 48;
    }

    y = H - 70;
    if (s_connecting >= 0) {
        DrawCircle(24, y + 4, 5, C_ORANGE);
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

/* ---- Devices tab ------------------------------------------------------- */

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

    for (int i = 0; i < s_nports; i++) {
        int bw = 100;
        Rectangle card = {(float)x, (float)y, W - SIDE - 96, 64};
        DrawRectangleRounded(card, 0.3f, 4, C_CARD);
        DrawRectangleRoundedLines(card, 0.3f, 4, 1, C_LINE);

        /* Friendly label: differentiate the two JLink ports */
        const char *label = (i == 0) ? "KIN Music Player (CDC)" : "KIN Music Player (Debug)";
        DrawText(label, x + 16, y + 8, 16, C_MAIN);
        DrawText(s_ports[i].port_name, x + 16, y + 30, 13, C_DIM);

        int active = s_device.connected && strcmp(s_device.port_name, s_ports[i].port_name) == 0;
        int trying = s_connecting == i;
        Color bc = active ? (Color){142,142,147,255} : (trying ? C_ORANGE : C_BLUE);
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
}

/* ---- Library & Catalog tabs -------------------------------------------- */

static void draw_library(void) {
    int x = SIDE + 32, y = 32;
    DrawText("Library", x, y, 28, C_MAIN); y += 50;
    if (!s_device.connected) {
        DrawText("Connect to a device to browse", x + 4, y, 16, C_DIM);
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
        DrawRectangle(x, ty, W - SIDE - 64, ih - 2, i % 2 ? C_ALT : C_CARD);
        DrawText(s_tracks[i].title, x + 16, ty + 6, 15, C_MAIN);
        DrawText(s_tracks[i].artist, x + 16, ty + 26, 13, C_DIM);
        char dur[16]; int dm = s_tracks[i].dur / 60000, ds = (s_tracks[i].dur / 1000) % 60;
        snprintf(dur, 16, "%d:%02d", dm, ds);
        DrawText(dur, x + W - SIDE - 100, ty + 14, 13, C_DIM);
    }
}

static void draw_catalog(void) {
    int x = SIDE + 32, y = 32;
    DrawText("Catalog", x, y, 28, C_MAIN); y += 50;
    if (!s_device.connected) {
        DrawText("Connect to a device to manage the catalog", x + 4, y, 16, C_DIM);
        return;
    }
    char buf[64]; snprintf(buf, 64, "%d tracks", s_track_count);
    DrawText(buf, x + 4, y, 16, C_MAIN); y += 36;
    Rectangle rb = {(float)x, (float)y, 140, 36};
    DrawRectangleRounded(rb, 0.4f, 4, C_BLUE);
    DrawText("Refresh", x + 10, y + 10, 14, WHITE);
    if (CheckCollisionPointRec(GetMousePosition(), rb) && IsMouseButtonPressed(0))
        pull_catalog();
    y += 50;
    int vh = H - y - 20, ih = 48, th = s_track_count * ih;
    float w = GetMouseWheelMove(); s_scroll -= (int)w * ih;
    if (s_scroll < 0) s_scroll = 0;
    if (s_scroll > th - vh && th > vh) s_scroll = th - vh;
    for (int i = 0; i < s_track_count; i++) {
        int ty = (y - s_scroll) + i * ih;
        if (ty + ih < y || ty > y + vh) continue;
        DrawRectangle(x, ty, W - SIDE - 64, ih - 2, i % 2 ? C_ALT : C_CARD);
        DrawText(s_tracks[i].title, x + 16, ty + 4, 15, C_MAIN);
        DrawText(s_tracks[i].artist, x + 16, ty + 24, 13, C_DIM);
    }
}

int main(void) {
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE);
    InitWindow(W, H, "KIN Sync");
    SetTargetFPS(60);

    memset(&s_device, 0, sizeof(s_device));
    s_device.fd = -1;

    while (!WindowShouldClose()) {
        poll_connect();

        BeginDrawing();
        ClearBackground(C_BG);
        draw_sidebar();
        switch (s_tab) {
        case TAB_DEVICES: draw_devices(); break;
        case TAB_LIBRARY: draw_library(); break;
        case TAB_CATALOG: draw_catalog(); break;
        }
        draw_popup();
        EndDrawing();
    }

    if (s_device.connected) kin_device_disconnect(&s_device);
    CloseWindow();
    return 0;
}
