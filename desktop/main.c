#include "kin_sync.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raylib.h"

#define APP_WIDTH 920
#define APP_HEIGHT 640
#define SIDEBAR_WIDTH 220

static Color BG_LIGHT = {248, 248, 252, 255};
static Color CARD_BG = {255, 255, 255, 255};
static Color SIDEBAR_BG = {236, 236, 240, 255};
static Color TEXT_DIM = {142, 142, 147, 255};
static Color TEXT_MAIN = {30, 30, 32, 255};
static Color DIVIDER = {220, 220, 225, 255};
static Color ACCENT = {0, 122, 255, 255};
static Color SUCCESS = {52, 199, 89, 255};
static Color ROW_ALT = {242, 242, 247, 255};

typedef enum { TAB_DEVICES, TAB_LIBRARY, TAB_CATALOG } tab_t;

static tab_t s_active_tab = TAB_DEVICES;
static kin_device_t s_devices[8];
static int s_device_count;
static int s_selected_device = -1;
static kin_device_t *s_dev;
static int s_scroll;
static char s_status[128];

typedef struct { uint32_t id; char path[100]; char title[100]; char artist[100]; char album[100]; uint32_t dur; } track_t;
static track_t s_tracks[512];
static int s_track_count;

static void clear_tracks(void) { s_track_count = 0; s_scroll = 0; }

static int recv_line(char *buf, int max) {
    return kin_device_receive_line(s_dev, buf, max, 2000) ? 1 : 0;
}

static int send_cmd(const char *cmd) {
    if (!s_dev || !s_dev->connected) return 0;
    return kin_device_send(s_dev, cmd) ? 1 : 0;
}

static void pull_catalog(void) {
    clear_tracks();
    if (!send_cmd("LIST")) return;
    char buf[64];
    if (!recv_line(buf, sizeof(buf))) return;
    int count = atoi(buf);
    if (count > 512) count = 512;
    for (int i = 0; i < count; i++) {
        if (!recv_line(buf, sizeof(buf))) break;
        int id = atoi(buf);
        char cmd2[32]; snprintf(cmd2, sizeof(cmd2), "GET %d", id);
        if (!send_cmd(cmd2)) break;
        if (!recv_line(buf, sizeof(buf))) break;
        track_t *t = &s_tracks[s_track_count++];
        sscanf(buf, "%u|%99[^|]|%99[^|]|%99[^|]|%99[^|]|%u",
               &t->id, t->path, t->title, t->artist, t->album, &t->dur);
    }
}

static int sidebar_item(int y, const char *label, tab_t tab) {
    Rectangle r = {12, (float)y, SIDEBAR_WIDTH - 24, 40};
    int active = s_active_tab == tab;
    DrawRectangleRounded(r, 0.3f, 4, active ? CARD_BG : (Color){0,0,0,0});
    DrawText(label, 24, y + 10, 15, active ? TEXT_MAIN : TEXT_DIM);
    if (CheckCollisionPointRec(GetMousePosition(), r) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
        s_active_tab = tab;
    return y + 48;
}

static void draw_sidebar(void) {
    DrawRectangleRec((Rectangle){0, 0, SIDEBAR_WIDTH, APP_HEIGHT}, SIDEBAR_BG);
    DrawLine(SIDEBAR_WIDTH, 0, SIDEBAR_WIDTH, APP_HEIGHT, DIVIDER);
    DrawText("KIN Sync", 20, 32, 22, TEXT_MAIN);
    int y = 76;
    y = sidebar_item(y, "Devices", TAB_DEVICES);
    y = sidebar_item(y, "Library", TAB_LIBRARY);
    y = sidebar_item(y, "Catalog", TAB_CATALOG);
    if (s_dev && s_dev->connected) {
        y = APP_HEIGHT - 60;
        DrawCircle(24, y + 8, 5, SUCCESS);
        DrawText("Connected", 36, y, 13, TEXT_DIM);
        DrawText(s_dev->port_name, 36, y + 18, 11, TEXT_DIM);
    }
}

static void draw_devices(void) {
    int x = SIDEBAR_WIDTH + 32, y = 32;
    DrawText("Devices", x, y, 28, TEXT_MAIN); y += 50;
    s_device_count = 0;
    kin_device_scan(s_devices, 8, &s_device_count);
    if (!s_device_count) {
        DrawText("No KIN devices found", x + 4, y, 16, TEXT_DIM); y += 24;
        DrawText("Plug in your KIN player via USB", x + 4, y, 14, TEXT_DIM);
        return;
    }
    for (int i = 0; i < s_device_count; i++) {
        int bw = 80;
        Rectangle card = {(float)x, (float)y, APP_WIDTH - SIDEBAR_WIDTH - 96, 64};
        DrawRectangleRounded(card, 0.3f, 4, CARD_BG);
        DrawRectangleRoundedLines(card, 0.3f, 4, 1, DIVIDER);
        DrawText("KIN Music Player", x + 16, y + 12, 16, TEXT_MAIN);
        DrawText(s_devices[i].port_name, x + 16, y + 34, 13, TEXT_DIM);
        int con = s_selected_device == i;
        Color bc = con ? (Color){142,142,147,255} : ACCENT;
        Rectangle btn = {(float)x + card.width - bw - 16, (float)y + 16, (float)bw, 32};
        DrawRectangleRounded(btn, 0.4f, 4, bc);
        const char *lb = con ? "Connected" : "Connect";
        int tw = MeasureText(lb, 14);
        DrawText(lb, (int)btn.x + (bw - tw) / 2, (int)btn.y + 8, 14, WHITE);
        if (!con && CheckCollisionPointRec(GetMousePosition(), btn) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            if (kin_device_connect(&s_devices[i])) {
                s_selected_device = i; s_dev = &s_devices[i];
                snprintf(s_status, sizeof(s_status), "Connected to %s", s_dev->port_name);
                pull_catalog();
            } else {
                snprintf(s_status, sizeof(s_status), "Connection failed");
            }
        }
        y += 74;
    }
}

static void draw_library(void) {
    int x = SIDEBAR_WIDTH + 32, y = 32;
    DrawText("Library", x, y, 28, TEXT_MAIN); y += 50;
    if (!s_dev || !s_dev->connected) {
        DrawText("Connect to a device to browse", x + 4, y, 16, TEXT_DIM);
        return;
    }
    if (s_track_count == 0) {
        DrawText("No tracks in catalog. Add music via Finder,", x + 4, y, 14, TEXT_DIM); y += 20;
        DrawText("then manage metadata in the Catalog tab.", x + 4, y, 14, TEXT_DIM);
        return;
    }
    int vh = APP_HEIGHT - 100, ih = 52, th = s_track_count * ih;
    float w = GetMouseWheelMove();
    s_scroll -= (int)w * ih;
    if (s_scroll < 0) s_scroll = 0;
    if (s_scroll > th - vh && th > vh) s_scroll = th - vh;
    int sy = y - s_scroll;
    for (int i = 0; i < s_track_count; i++) {
        int ty = sy + i * ih;
        if (ty + ih < y || ty > y + vh) continue;
        DrawRectangle(x, ty, (int)(APP_WIDTH - SIDEBAR_WIDTH - 64), ih - 2, i % 2 ? ROW_ALT : CARD_BG);
        DrawText(s_tracks[i].title, x + 16, ty + 6, 15, TEXT_MAIN);
        DrawText(s_tracks[i].artist, x + 16, ty + 26, 13, TEXT_DIM);
        char dur[16]; int dm = s_tracks[i].dur / 60000, ds = (s_tracks[i].dur / 1000) % 60;
        snprintf(dur, sizeof(dur), "%d:%02d", dm, ds);
        DrawText(dur, x + APP_WIDTH - SIDEBAR_WIDTH - 100, ty + 14, 13, TEXT_DIM);
    }
}

static void draw_catalog(void) {
    int x = SIDEBAR_WIDTH + 32, y = 32;
    DrawText("Catalog", x, y, 28, TEXT_MAIN); y += 50;
    if (!s_dev || !s_dev->connected) {
        DrawText("Connect to a device to manage the catalog", x + 4, y, 16, TEXT_DIM);
        return;
    }
    DrawText("Drag MP3s onto the KIN drive in Finder, then", x + 4, y, 14, TEXT_DIM); y += 20;
    DrawText("manage your library here.", x + 4, y, 14, TEXT_DIM); y += 36;

    char buf[64]; snprintf(buf, sizeof(buf), "%d tracks in catalog", s_track_count);
    DrawText(buf, x + 4, y, 16, TEXT_MAIN); y += 36;

    Rectangle btn = {(float)x, (float)y, 140, 36};
    DrawRectangleRounded(btn, 0.4f, 4, ACCENT);
    DrawText("Refresh from device", x + 10, y + 10, 14, WHITE);
    if (CheckCollisionPointRec(GetMousePosition(), btn) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
        pull_catalog();
    y += 50;

    int vh = APP_HEIGHT - y - 20, ih = 48, th = s_track_count * ih;
    float w = GetMouseWheelMove();
    s_scroll -= (int)w * ih;
    if (s_scroll < 0) s_scroll = 0;
    if (s_scroll > th - vh && th > vh) s_scroll = th - vh;
    int sy = y - s_scroll;
    for (int i = 0; i < s_track_count; i++) {
        int ty = sy + i * ih;
        if (ty + ih < y || ty > y + vh) continue;
        DrawRectangle(x, ty, (int)(APP_WIDTH - SIDEBAR_WIDTH - 64), ih - 2, i % 2 ? ROW_ALT : CARD_BG);
        DrawText(s_tracks[i].title, x + 16, ty + 4, 15, TEXT_MAIN);
        DrawText(s_tracks[i].artist, x + 16, ty + 24, 13, TEXT_DIM);

        char pid[24]; snprintf(pid, sizeof(pid), "ID: %u", s_tracks[i].id);
        DrawText(pid, x + APP_WIDTH - SIDEBAR_WIDTH - 160, ty + 10, 12, TEXT_DIM);
    }
}

int main(void) {
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE);
    InitWindow(APP_WIDTH, APP_HEIGHT, "KIN Sync");
    SetTargetFPS(60);
    s_status[0] = '\0';

    while (!WindowShouldClose()) {
        BeginDrawing();
        ClearBackground(BG_LIGHT);
        draw_sidebar();
        switch (s_active_tab) {
        case TAB_DEVICES: draw_devices(); break;
        case TAB_LIBRARY: draw_library(); break;
        case TAB_CATALOG: draw_catalog(); break;
        }
        if (s_status[0]) {
            DrawText(s_status, SIDEBAR_WIDTH + 32, APP_HEIGHT - 30, 12, TEXT_DIM);
        }
        EndDrawing();
    }

    if (s_dev && s_dev->connected) kin_device_disconnect(s_dev);
    CloseWindow();
    return 0;
}
