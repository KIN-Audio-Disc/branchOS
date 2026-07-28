#include "kin_sync.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raylib.h"

#define APP_WIDTH 920
#define APP_HEIGHT 640
#define SIDEBAR_WIDTH 220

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
typedef enum { POPUP_NONE, POPUP_INFO, POPUP_WARN, POPUP_ERR } popup_t;

static tab_t s_tab = TAB_DEVICES;

static kin_device_t s_device;    /* active connection */
static kin_device_t s_ports[8];  /* scan results */
static int s_port_count;
static int s_scroll;

/* ---- Connection state machine ------------------------------------------ */

typedef enum { CON_IDLE, CON_WAITING, CON_PINGING, CON_DONE } con_state_t;
static con_state_t s_con_state = CON_IDLE;
static int s_con_idx;          /* which port we are trying */
static int s_con_try;          /* attempts on current port */
static char s_con_error[256];  /* last error detail */

/* ---- Popup system ------------------------------------------------------ */

static popup_t s_popup_type = POPUP_NONE;
static char s_popup_title[64];
static char s_popup_body[512];
static int s_popup_ticks;           /* auto-dismiss countdown (0 = sticky) */

static void popup_show(popup_t type, const char *title, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    s_popup_type = type;
    snprintf(s_popup_title, sizeof(s_popup_title), "%s", title);
    vsnprintf(s_popup_body, sizeof(s_popup_body), fmt, ap);
    va_end(ap);
    s_popup_ticks = 0;
}

static void popup_dismiss(void) {
    s_popup_type = POPUP_NONE;
    s_popup_body[0] = '\0';
}

static void draw_popup(void) {
    if (s_popup_type == POPUP_NONE) return;

    int sw = GetScreenWidth(), sh = GetScreenHeight();
    DrawRectangle(0, 0, sw, sh, C_OVERLAY);

    int pw = 420, ph = 220;
    int px = (sw - pw) / 2, py = (sh - ph) / 2;
    DrawRectangleRounded((Rectangle){(float)px, (float)py, (float)pw, (float)ph}, 0.3f, 4, C_CARD);
    DrawRectangleRoundedLines((Rectangle){(float)px, (float)py, (float)pw, (float)ph}, 0.3f, 4, 1, C_LINE);

    Color tc;
    const char *icon;
    switch (s_popup_type) {
    case POPUP_ERR:  tc = C_RED;    icon = "⚠ "; break;
    case POPUP_WARN: tc = C_ORANGE; icon = "△ "; break;
    default:         tc = C_BLUE;   icon = "i ";  break;
    }

    /* Title bar */
    DrawRectangle(px + 1, py + 1, pw - 2, 44, C_ALT);
    DrawText(TextFormat("%s%s", icon, s_popup_title), px + 20, py + 14, 16, tc);
    DrawLine(px, py + 45, px + pw, py + 45, C_LINE);

    /* Body */
    int by = py + 56, bh = 120;
    DrawText(s_popup_body, px + 20, by, 14, C_MAIN);

    /* Dismiss button */
    Rectangle dbtn = {(float)px + pw - 110, (float)py + ph - 42, 90, 28};
    DrawRectangleRounded(dbtn, 0.4f, 4, C_BLUE);
    DrawText("Dismiss", (int)dbtn.x + 16, (int)dbtn.y + 6, 14, WHITE);

    if (CheckCollisionPointRec(GetMousePosition(), dbtn) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        popup_dismiss();
    }
}

/* ---- Track model ------------------------------------------------------- */

typedef struct { uint32_t id; char path[100]; char title[100]; char artist[100]; char album[100]; uint32_t dur; } track_t;
static track_t s_tracks[512];
static int s_track_count;

static void clear_tracks(void) { s_track_count = 0; s_scroll = 0; }

static int recv_line(char *buf, int max) {
    return kin_device_receive_line(&s_device, buf, max, 3000) ? 1 : 0;
}

static int send_cmd(const char *cmd) {
    int ok = s_device.connected && kin_device_send(&s_device, cmd);
    if (!ok) popup_show(POPUP_ERR, "Communication lost", "Device disconnected while sending command.");
    return ok ? 1 : 0;
}

static void pull_catalog(void) {
    clear_tracks();
    if (!send_cmd("LIST")) return;
    char buf[64];
    if (!recv_line(buf, sizeof(buf))) { popup_show(POPUP_ERR, "Catalog read failed", "No response to LIST command. Device may be busy."); return; }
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

/* ---- Connection state machine ------------------------------------------ */

static void connect_start(void) {
    if (s_device.connected || s_con_state != CON_IDLE) return;
    s_port_count = 0;
    kin_device_scan(s_ports, 8, &s_port_count);
    if (s_port_count == 0) {
        popup_show(POPUP_WARN, "No devices found",
                   "No KIN device detected on USB.\n\n"
                   "Check the cable and ensure the device is powered on.\n"
                   "Look for /dev/cu.usbmodem* in your terminal.");
        return;
    }
    s_con_state = CON_WAITING;
    s_con_idx = 0;
    s_con_try = 0;
    s_con_error[0] = '\0';
}

static void connect_poll(void) {
    if (s_con_state == CON_IDLE || s_con_state == CON_DONE) return;

    if (s_con_idx >= s_port_count) {
        /* Tried every port, none worked. */
        popup_show(POPUP_ERR, "Connection failed",
                   "Could not connect to any available port.\n\n"
                   "Last error: %s\n\n"
                   "Ports tried: %d\n"
                   "Make sure the KIN firmware is running and the\n"
                   "USB cable supports data (not charge-only).",
                   s_con_error[0] ? s_con_error : "unknown",
                   s_port_count);
        s_con_state = CON_IDLE;
        return;
    }

    kin_device_t *port = &s_ports[s_con_idx];
    s_con_state = CON_PINGING;

    kin_error_t err = kin_device_connect(port);
    if (err == KIN_OK) {
        s_device = *port;
        s_con_state = CON_DONE;
        popup_show(POPUP_INFO, "Connected",
                   "Connected to %s.\n\n"
                   "Catalog has %d tracks.",
                   s_device.port_name, s_track_count);
        pull_catalog();
        return;
    }

    /* Capture the error for the final failure dialog */
    snprintf(s_con_error, sizeof(s_con_error), "%s: %s",
             port->port_name, kin_device_error_string(err));

    s_con_idx++;
    s_con_state = CON_WAITING;
}

static void connect_disconnect(void) {
    if (s_device.connected) {
        kin_device_disconnect(&s_device);
        memset(&s_device, 0, sizeof(s_device));
        s_device.fd = -1;
        clear_tracks();
        popup_show(POPUP_INFO, "Disconnected", "Device disconnected.");
    }
    s_con_state = CON_IDLE;
}

/* ---- Sidebar ----------------------------------------------------------- */

static int sidebar_item(int y, const char *label, tab_t tab) {
    Rectangle r = {12, (float)y, SIDEBAR_WIDTH - 24, 40};
    Color bg = (s_tab == tab) ? C_CARD : (Color){0,0,0,0};
    DrawRectangleRounded(r, 0.3f, 4, bg);
    DrawText(label, 24, y + 10, 15, s_tab == tab ? C_MAIN : C_DIM);
    if (CheckCollisionPointRec(GetMousePosition(), r) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
        s_tab = tab;
    return y + 48;
}

static void draw_sidebar(void) {
    DrawRectangleRec((Rectangle){0, 0, SIDEBAR_WIDTH, APP_HEIGHT}, C_SBAR);
    DrawLine(SIDEBAR_WIDTH, 0, SIDEBAR_WIDTH, APP_HEIGHT, C_LINE);
    DrawText("KIN Sync", 20, 32, 22, C_MAIN);
    int y = 76;
    y = sidebar_item(y, "Devices", TAB_DEVICES);
    y = sidebar_item(y, "Library", TAB_LIBRARY);
    y = sidebar_item(y, "Catalog", TAB_CATALOG);

    y = APP_HEIGHT - 90;
    if (s_con_state == CON_WAITING || s_con_state == CON_PINGING) {
        DrawCircle(24, y + 4, 5, C_ORANGE);
        DrawText("Connecting…", 36, y, 13, C_DIM);
        DrawText(TextFormat("trying %s", s_ports[s_con_idx].port_name), 36, y + 18, 11, C_DIM);
    } else if (s_device.connected) {
        DrawCircle(24, y + 4, 5, C_GREEN);
        DrawText("Connected", 36, y, 13, C_DIM);
        DrawText(s_device.port_name, 36, y + 18, 11, C_DIM);
    }

    if (s_device.connected) {
        Rectangle dbtn = {14, (float)(APP_HEIGHT - 36), SIDEBAR_WIDTH - 28, 28};
        DrawRectangleRounded(dbtn, 0.4f, 4, C_RED);
        int tw = MeasureText("Disconnect", 13);
        DrawText("Disconnect", (int)dbtn.x + ((int)dbtn.width - tw) / 2, (int)dbtn.y + 6, 13, WHITE);
        if (CheckCollisionPointRec(GetMousePosition(), dbtn) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
            connect_disconnect();
    }
}

/* ---- Tabs -------------------------------------------------------------- */

static void draw_devices(void) {
    int x = SIDEBAR_WIDTH + 32, y = 32;
    DrawText("Devices", x, y, 28, C_MAIN); y += 50;

    s_port_count = 0;
    kin_device_scan(s_ports, 8, &s_port_count);

    if (!s_port_count) {
        DrawText("No KIN devices found", x + 4, y, 16, C_DIM); y += 24;
        DrawText("Plug in your KIN player via USB", x + 4, y, 14, C_DIM); y += 20;
        DrawText("If connected, try a different cable or port.", x + 4, y, 14, C_DIM);
        return;
    }

    for (int i = 0; i < s_port_count; i++) {
        int bw = 100;
        Rectangle card = {(float)x, (float)y, APP_WIDTH - SIDEBAR_WIDTH - 96, 64};
        DrawRectangleRounded(card, 0.3f, 4, C_CARD);
        DrawRectangleRoundedLines(card, 0.3f, 4, 1, C_LINE);
        DrawText("KIN Music Player", x + 16, y + 12, 16, C_MAIN);
        DrawText(s_ports[i].port_name, x + 16, y + 34, 13, C_DIM);

        int active = s_device.connected && strcmp(s_device.port_name, s_ports[i].port_name) == 0;
        int trying = (s_con_state == CON_WAITING || s_con_state == CON_PINGING) && s_con_idx == i;
        Color bc = active ? (Color){142,142,147,255} : (trying ? C_ORANGE : C_BLUE);
        Rectangle btn = {(float)x + card.width - bw - 16, (float)y + 16, (float)bw, 32};
        DrawRectangleRounded(btn, 0.4f, 4, bc);
        const char *lb = active ? "Connected" : (trying ? "…" : "Connect");
        int tw = MeasureText(lb, 14);
        DrawText(lb, (int)btn.x + (bw - tw) / 2, (int)btn.y + 8, 14, WHITE);

        if (!active && !trying && s_con_state == CON_IDLE &&
            CheckCollisionPointRec(GetMousePosition(), btn) &&
            IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            s_con_idx = i;
            connect_start();
        }
        y += 74;
    }
}

static void draw_library(void) {
    int x = SIDEBAR_WIDTH + 32, y = 32;
    DrawText("Library", x, y, 28, C_MAIN); y += 50;
    if (!s_device.connected) {
        DrawText("Connect to a device to browse", x + 4, y, 16, C_DIM);
        return;
    }
    if (s_track_count == 0) {
        DrawText("No tracks in catalog.", x + 4, y, 14, C_DIM); y += 20;
        DrawText("Drag MP3s onto the KIN drive in Finder,", x + 4, y, 14, C_DIM); y += 20;
        DrawText("then refresh in the Catalog tab.", x + 4, y, 14, C_DIM);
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
        DrawRectangle(x, ty, (int)(APP_WIDTH - SIDEBAR_WIDTH - 64), ih - 2, i % 2 ? C_ALT : C_CARD);
        DrawText(s_tracks[i].title, x + 16, ty + 6, 15, C_MAIN);
        DrawText(s_tracks[i].artist, x + 16, ty + 26, 13, C_DIM);
        char dur[16]; int dm = s_tracks[i].dur / 60000, ds = (s_tracks[i].dur / 1000) % 60;
        snprintf(dur, sizeof(dur), "%d:%02d", dm, ds);
        DrawText(dur, x + APP_WIDTH - SIDEBAR_WIDTH - 100, ty + 14, 13, C_DIM);
    }
}

static void draw_catalog(void) {
    int x = SIDEBAR_WIDTH + 32, y = 32;
    DrawText("Catalog", x, y, 28, C_MAIN); y += 50;
    if (!s_device.connected) {
        DrawText("Connect to a device to manage the catalog", x + 4, y, 16, C_DIM);
        return;
    }
    DrawText("Drag MP3s onto the KIN drive in Finder, then", x + 4, y, 14, C_DIM); y += 20;
    DrawText("manage your library here.", x + 4, y, 14, C_DIM); y += 36;

    char buf[64]; snprintf(buf, sizeof(buf), "%d tracks in catalog", s_track_count);
    DrawText(buf, x + 4, y, 16, C_MAIN); y += 36;

    Rectangle rbtn = {(float)x, (float)y, 140, 36};
    DrawRectangleRounded(rbtn, 0.4f, 4, C_BLUE);
    DrawText("Refresh", x + 10, y + 10, 14, WHITE);
    if (CheckCollisionPointRec(GetMousePosition(), rbtn) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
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
        DrawRectangle(x, ty, (int)(APP_WIDTH - SIDEBAR_WIDTH - 64), ih - 2, i % 2 ? C_ALT : C_CARD);
        DrawText(s_tracks[i].title, x + 16, ty + 4, 15, C_MAIN);
        DrawText(s_tracks[i].artist, x + 16, ty + 24, 13, C_DIM);
        char pid[24]; snprintf(pid, sizeof(pid), "ID: %u", s_tracks[i].id);
        DrawText(pid, x + APP_WIDTH - SIDEBAR_WIDTH - 160, ty + 10, 12, C_DIM);
    }
}

int main(void) {
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE);
    InitWindow(APP_WIDTH, APP_HEIGHT, "KIN Sync");
    SetTargetFPS(60);

    memset(&s_device, 0, sizeof(s_device));
    s_device.fd = -1;

    while (!WindowShouldClose()) {
        connect_poll();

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

    connect_disconnect();
    CloseWindow();
    return 0;
}
