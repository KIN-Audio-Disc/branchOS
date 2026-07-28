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

typedef enum { TAB_LIBRARY, TAB_CATALOG } tab_t;
static tab_t s_tab = TAB_LIBRARY;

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
static kin_device_t s_ports[4];
static int s_nports;
static int s_connecting; /* -1 = idle, 0..nports-1 = trying */

/* ---- Track model ------------------------------------------------------- */

typedef struct { uint32_t id; char path[100]; char title[100]; char artist[100]; char album[100]; uint32_t dur; } track_t;
static track_t s_tracks[512];
static int s_track_count, s_scroll;

static void clear_tracks(void) { s_track_count = 0; s_scroll = 0; }

static int recv_line(char *b, int m) { return kin_device_receive_line(&s_device, b, m, 3000); }
static int send_cmd(const char *c) {
    if (!s_device.connected) return 0;
    if (!kin_device_send(&s_device, c)) {
        popup(PERR, "Connection lost", "Device disconnected during command.");
        return 0;
    }
    return 1;
}

static void pull_catalog(void) {
    clear_tracks();
    if (!send_cmd("LIST")) return;
    char buf[64];
    if (!recv_line(buf, 64)) return;
    int n = atoi(buf); if (n > 512) n = 512;
    for (int i = 0; i < n; i++) {
        if (!recv_line(buf, 64)) break;
        char cmd[32]; snprintf(cmd, 32, "GET %d", atoi(buf));
        if (!send_cmd(cmd) || !recv_line(buf, 64)) break;
        track_t *t = &s_tracks[s_track_count++];
        sscanf(buf, "%u|%99[^|]|%99[^|]|%99[^|]|%99[^|]|%u",
               &t->id, t->path, t->title, t->artist, t->album, &t->dur);
    }
}

static void start_connect(void) {
    s_nports = 0; kin_device_scan(s_ports, 4, &s_nports);
    if (s_nports == 0) {
        popup(PWARN, "No device found", "Check USB cable and power.");
        return;
    }
    s_connecting = 0;
}

static void poll_connect(void) {
    if (s_connecting < 0 || s_connecting >= s_nports) {
        s_connecting = -1;
        if (!s_device.connected && s_nports > 0)
            popup(PERR, "Connection failed",
                  "Tried %d port(s).\nVerify firmware is running.", s_nports);
        return;
    }
    if (s_device.connected) { s_connecting = -1; return; }

    kin_device_t *p = &s_ports[s_connecting];
    kin_error_t e = kin_device_connect(p);
    if (e == KIN_OK) {
        s_device = *p;
        s_connecting = -1;
        pull_catalog();
        return;
    }
    s_connecting++;
}

/* ---- Sidebar ----------------------------------------------------------- */

static void draw_sidebar(void) {
    DrawRectangleRec((Rectangle){0, 0, SIDE, H}, C_SBAR);
    DrawLine((float)SIDE, 0, (float)SIDE, (float)H, C_LINE);
    DrawText("KIN Sync", 20, 32, 22, C_MAIN);
    int y = 76;
    const char *labs[] = {"Library", "Catalog"};
    tab_t tabs[] = {TAB_LIBRARY, TAB_CATALOG};
    for (int i = 0; i < 2; i++) {
        Rectangle r = {12, (float)y, SIDE - 24, 40};
        DrawRectangleRounded(r, 0.3f, 4, (s_tab == tabs[i]) ? C_CARD : (Color){0,0,0,0});
        DrawText(labs[i], 24, y + 10, 15, (s_tab == tabs[i]) ? C_MAIN : C_DIM);
        if (CheckCollisionPointRec(GetMousePosition(), r) && IsMouseButtonPressed(0))
            s_tab = tabs[i];
        y += 48;
    }

    y = H - 70;
    if (s_connecting >= 0) {
        DrawCircle(24, y + 4, 5, C_ORANGE);
        DrawText("Connecting...", 36, y, 13, C_DIM);
        DrawText(s_ports[s_connecting].port_name, 36, y + 18, 11, C_DIM);
    } else if (s_device.connected) {
        DrawCircle(24, y + 4, 5, C_GREEN);
        DrawText("Connected", 36, y, 13, C_DIM);
    } else {
        DrawCircle(24, y + 4, 5, C_RED);
        DrawText("Disconnected", 36, y, 13, C_DIM);
    }
}

/* ---- Tabs -------------------------------------------------------------- */

static void draw_library(void) {
    int x = SIDE + 32, y = 32;
    DrawText("Library", x, y, 28, C_MAIN); y += 50;
    if (!s_device.connected) {
        DrawText("Waiting for device...", x + 4, y, 16, C_DIM);
        return;
    }
    if (s_track_count == 0) {
        DrawText("No tracks in catalog.", x + 4, y, 14, C_DIM); y += 20;
        DrawText("Drop MP3s onto the KIN drive in Finder,", x + 4, y, 14, C_DIM); y += 20;
        DrawText("then refresh in Catalog.", x + 4, y, 14, C_DIM);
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
        DrawText("Waiting for device...", x + 4, y, 16, C_DIM);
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
    s_connecting = -1;
    start_connect();

    while (!WindowShouldClose()) {
        poll_connect();

        BeginDrawing();
        ClearBackground(C_BG);
        draw_sidebar();
        switch (s_tab) {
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
