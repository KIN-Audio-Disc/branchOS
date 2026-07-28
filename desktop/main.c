#include "kin_sync.h"

#include <stdio.h>
#include <string.h>

#include "raylib.h"

#define APP_WIDTH 920
#define APP_HEIGHT 640
#define SIDEBAR_WIDTH 220
#define ACCENT BLUE
#define BG_LIGHT (Color){248, 248, 252, 255}
#define CARD_BG (Color){255, 255, 255, 255}
#define SIDEBAR_BG (Color){236, 236, 240, 255}
#define TEXT_DIM (Color){142, 142, 147, 255}
#define TEXT_MAIN (Color){30, 30, 32, 255}
#define DIVIDER (Color){220, 220, 225, 255}
#define SUCCESS (Color){52, 199, 89, 255}

typedef enum { TAB_DEVICES, TAB_LIBRARY, TAB_CATALOG } tab_t;

static tab_t s_active_tab = TAB_DEVICES;
static kin_device_t s_devices[8];
static int s_device_count;
static int s_selected_device = -1;
static kin_device_t *s_active_device;

static Rectangle sidebar_rect(void) {
    return (Rectangle){0, 0, SIDEBAR_WIDTH, (float)GetScreenHeight()};
}

static Rectangle content_rect(void) {
    return (Rectangle){SIDEBAR_WIDTH, 0,
                       (float)GetScreenWidth() - SIDEBAR_WIDTH,
                       (float)GetScreenHeight()};
}

static void draw_sidebar(void) {
    DrawRectangleRec(sidebar_rect(), SIDEBAR_BG);
    DrawLine(SIDEBAR_WIDTH, 0, SIDEBAR_WIDTH, GetScreenHeight(), DIVIDER);

    int y = 32;
    DrawText("KIN Sync", 20, y, 22, TEXT_MAIN);
    y += 44;

    const char *labels[] = {"Devices", "Library", "Catalog"};
    tab_t tabs[] = {TAB_DEVICES, TAB_LIBRARY, TAB_CATALOG};

    for (int i = 0; i < 3; i++) {
        Rectangle item = {12, (float)y, SIDEBAR_WIDTH - 24, 40};
        Color bg = (s_active_tab == tabs[i]) ? (Color){255, 255, 255, 255} : (Color){0, 0, 0, 0};
        DrawRectangleRounded(item, 0.3f, 4, bg);
        DrawText(labels[i], 24, y + 10, 15,
                 s_active_tab == tabs[i] ? TEXT_MAIN : TEXT_DIM);

        if (CheckCollisionPointRec(GetMousePosition(), item) &&
            IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            s_active_tab = tabs[i];
        }
        y += 48;
    }

    if (s_active_device && s_active_device->connected) {
        y = GetScreenHeight() - 60;
        DrawCircle(24, y + 8, 5, SUCCESS);
        DrawText("Connected", 36, y, 13, TEXT_DIM);
        DrawText(s_active_device->port_name, 36, y + 18, 11, TEXT_DIM);
    }
}

static void draw_devices(void) {
    Rectangle content = content_rect();
    int x = (int)content.x + 32;
    int y = (int)content.y + 32;

    DrawText("Devices", x, y, 28, TEXT_MAIN);
    y += 50;

    s_device_count = 0;
    kin_device_scan(s_devices, 8, &s_device_count);

    if (s_device_count == 0) {
        DrawText("No KIN devices found", x + 4, y + 4, 16, TEXT_DIM);
        DrawText("Plug in your KIN player via USB", x + 4, y + 28, 14, TEXT_DIM);
        return;
    }

    for (int i = 0; i < s_device_count; i++) {
        Rectangle card = {(float)x, (float)y, content.width - 64, 64};
        DrawRectangleRounded(card, 0.3f, 4, CARD_BG);
        DrawRectangleRoundedLines(card, 0.3f, 4, 1, DIVIDER);

        DrawText("KIN Music Player", x + 16, y + 12, 16, TEXT_MAIN);
        DrawText(s_devices[i].port_name, x + 16, y + 34, 13, TEXT_DIM);

        Rectangle btn = {(float)x + card.width - 100, (float)y + 16, 80, 32};
        bool is_active = s_selected_device == i;
        Color btn_color = is_active ? (Color){142, 142, 147, 255} : ACCENT;
        DrawRectangleRounded(btn, 0.4f, 4, btn_color);
        const char *label = is_active ? "Connected" : "Connect";
        int tw = MeasureText(label, 14);
        DrawText(label, (int)btn.x + ((int)btn.width - tw) / 2, (int)btn.y + 8, 14, WHITE);

        if (!is_active && CheckCollisionPointRec(GetMousePosition(), btn) &&
            IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            if (kin_device_connect(&s_devices[i])) {
                s_selected_device = i;
                s_active_device = &s_devices[i];
            }
        }

        y += 80;
    }
}

typedef struct {
    char title[100];
    char artist[100];
    char album[100];
} track_entry_t;

static track_entry_t s_tracks[256];
static int s_track_count;
static int s_scroll_offset;

static void draw_library(void) {
    Rectangle content = content_rect();
    int x = (int)content.x + 32;
    int y = (int)content.y + 32;

    DrawText("Library", x, y, 28, TEXT_MAIN);
    y += 50;

    if (!s_active_device || !s_active_device->connected) {
        DrawText("Connect to a device to browse", x + 4, y + 4, 16, TEXT_DIM);
        return;
    }

    if (s_track_count == 0) {
        s_track_count = snprintf(s_tracks[0].title, sizeof(s_tracks[0].title),
                                 "%s", "No music files found. Drag MP3s onto the drive in Finder.");
        DrawText(s_tracks[0].title, x + 4, y + 4, 14, TEXT_DIM);
        return;
    }

    DrawText("Music on device", x, y - 20, 14, TEXT_DIM);

    int visible_area = (int)content.height - 80;
    int item_height = 56;
    int total_height = s_track_count * item_height;

    float wheel = GetMouseWheelMove();
    s_scroll_offset -= (int)wheel * item_height;
    if (s_scroll_offset < 0) s_scroll_offset = 0;
    if (s_scroll_offset > total_height - visible_area && total_height > visible_area)
        s_scroll_offset = total_height - visible_area;

    int start_y = y - s_scroll_offset;
    for (int i = 0; i < s_track_count; i++) {
        int ty = start_y + i * item_height;
        if (ty + item_height < y || ty > y + visible_area) continue;

        Rectangle card = {(float)x, (float)ty, content.width - 64, (float)item_height - 4};
        DrawRectangleRounded(card, 0.3f, 4, CARD_BG);
        DrawText(s_tracks[i].title, x + 16, ty + 8, 15, TEXT_MAIN);
        DrawText(s_tracks[i].artist, x + 16, ty + 28, 13, TEXT_DIM);
    }
}

static void draw_catalog(void) {
    Rectangle content = content_rect();
    int x = (int)content.x + 32;
    int y = (int)content.y + 32;

    DrawText("Catalog", x, y, 28, TEXT_MAIN);
    y += 50;

    if (!s_active_device || !s_active_device->connected) {
        DrawText("Connect to manage the catalog", x + 4, y + 4, 16, TEXT_DIM);
        return;
    }

    if (kin_device_send(s_active_device, "COUNT")) {
        char resp[64];
        if (kin_device_receive_line(s_active_device, resp, sizeof(resp), 1000)) {
            char label[64];
            snprintf(label, sizeof(label), "%s tracks in catalog", resp);
            DrawText(label, x, y, 16, TEXT_MAIN);
            y += 36;
        }
    }

    DrawText("Catalog is synced from your desktop library.", x, y, 14, TEXT_DIM);
    y += 24;
    DrawText("Use Finder to drag MP3s onto the KIN drive, then", x, y, 14, TEXT_DIM);
    y += 20;
    DrawText("manage metadata here.", x, y, 14, TEXT_DIM);
}

int main(void) {
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE);
    InitWindow(APP_WIDTH, APP_HEIGHT, "KIN Sync");
    SetTargetFPS(60);

    while (!WindowShouldClose()) {
        BeginDrawing();
        ClearBackground(BG_LIGHT);

        draw_sidebar();

        switch (s_active_tab) {
        case TAB_DEVICES:
            draw_devices();
            break;
        case TAB_LIBRARY:
            draw_library();
            break;
        case TAB_CATALOG:
            draw_catalog();
            break;
        }

        EndDrawing();
    }

    if (s_active_device && s_active_device->connected) {
        kin_device_disconnect(s_active_device);
    }

    CloseWindow();
    return 0;
}
