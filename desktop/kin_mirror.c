/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP v2 Mirror tab (raylib) — implementation.
 *
 * Replays v2 chunk streams (tests/fixtures/kdp_v2/, or a dropped file)
 * through kdp_v2_client_t at 30 Hz, draws the presented canvas with the
 * round mask, and hosts the virtual input surface + input echo readout.
 * Fixtures use the repo's stream-container convention: records of
 * [u16 LE chunk length][chunk bytes (6-byte v2 header + payload)].
 */
#include "kin_mirror.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TAB_W 940
#define TAB_H 640
#define SIDE 220
#define LIST_W 260
#define LIST_H 220
#define CANVAS_SCALE 1.6f
#define PLAYBACK_HZ 30.0

static Color C_CARD = {255, 255, 255, 255};
static Color C_DIM = {142, 142, 147, 255};
static Color C_MAIN = {30, 30, 32, 255};
static Color C_LINE = {220, 220, 225, 255};
static Color C_BLUE = {0, 122, 255, 255};
static Color C_GREEN = {52, 199, 89, 255};
static Color C_RED = {255, 59, 48, 255};
static Color C_FIELD = {230, 230, 235, 255};
static Color C_DARK = {24, 24, 28, 255};

/* ------------------------------------------------------------------ */
/* Fixture discovery                                                   */
/* ------------------------------------------------------------------ */

static int find_fixtures_dir(char *out, size_t cap) {
    const char *env = getenv("KDP_FIXTURES_DIR");
    if (env && env[0]) {
        snprintf(out, cap, "%s", env);
        return 1;
    }
    char cwd[1024];
    if (!getcwd(cwd, sizeof(cwd))) {
        return 0;
    }
    for (int up = 0; up < 6; up++) {
        char probe[1200];
        snprintf(probe, sizeof(probe), "%s/tests/fixtures/kdp_v2", cwd);
        struct stat st;
        if (stat(probe, &st) == 0 && S_ISDIR(st.st_mode)) {
            snprintf(out, cap, "%s", probe);
            return 1;
        }
        char *slash = strrchr(cwd, '/');
        if (!slash || slash == cwd) {
            break;
        }
        *slash = '\0';
    }
    return 0;
}

static void scan_fixtures(kin_mirror_tab_t *tab) {
    tab->fixture_count = 0;
    tab->fixtures_dir[0] = '\0';
    if (!find_fixtures_dir(tab->fixtures_dir, sizeof(tab->fixtures_dir))) {
        return;
    }
    DIR *root = opendir(tab->fixtures_dir);
    if (!root) {
        return;
    }
    struct dirent *de;
    while ((de = readdir(root)) != NULL && tab->fixture_count < KIN_MIRROR_FIXTURES_MAX) {
        if (de->d_name[0] == '.') {
            continue;
        }
        /* Root-level *.kdp plus one level of subdirectories (fixtures may be
         * organised into folders, as the v1 corpus was). */
        char sub[1200];
        snprintf(sub, sizeof(sub), "%s/%s", tab->fixtures_dir, de->d_name);
        struct stat st;
        if (stat(sub, &st) == 0 && S_ISDIR(st.st_mode)) {
            DIR *dir = opendir(sub);
            if (!dir) {
                continue;
            }
            struct dirent *fe;
            while ((fe = readdir(dir)) != NULL && tab->fixture_count < KIN_MIRROR_FIXTURES_MAX) {
                size_t n = strlen(fe->d_name);
                if (n < 4 || strcmp(fe->d_name + n - 4, ".kdp") != 0) {
                    continue;
                }
                snprintf(tab->fixtures[tab->fixture_count++], KIN_MIRROR_FIXTURE_NAME_MAX,
                         "%s/%s", de->d_name, fe->d_name);
            }
            closedir(dir);
        } else {
            size_t n = strlen(de->d_name);
            if (n >= 4 && strcmp(de->d_name + n - 4, ".kdp") == 0) {
                snprintf(tab->fixtures[tab->fixture_count++], KIN_MIRROR_FIXTURE_NAME_MAX, "%s",
                         de->d_name);
            }
        }
    }
    closedir(root);
    for (int i = 0; i < tab->fixture_count - 1; i++) {
        for (int j = i + 1; j < tab->fixture_count; j++) {
            if (strcmp(tab->fixtures[j], tab->fixtures[i]) < 0) {
                char tmp[KIN_MIRROR_FIXTURE_NAME_MAX];
                snprintf(tmp, sizeof(tmp), "%s", tab->fixtures[i]);
                snprintf(tab->fixtures[i], sizeof(tab->fixtures[i]), "%s",
                         tab->fixtures[j]);
                snprintf(tab->fixtures[j], sizeof(tab->fixtures[j]), "%s", tmp);
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Container parser: [u16 LE length][chunk bytes] records              */
/* ------------------------------------------------------------------ */

static bool read_record(const unsigned char *data, size_t len, size_t *off, size_t *chunk_len,
                        const unsigned char **chunk) {
    if (*off + 2U > len) {
        return false;
    }
    uint16_t rec_len = (uint16_t)(data[*off] | ((unsigned int)data[*off + 1] << 8));
    if (rec_len < KDP_V2_CHUNK_HEADER_SIZE || *off + 2U + rec_len > len) {
        return false;
    }
    kdp_v2_chunk_header_t h;
    if (!kdp_v2_parse_chunk_header(data + *off + 2U, rec_len, &h)) {
        return false;
    }
    *chunk = data + *off + 2U;
    *chunk_len = rec_len;
    *off += 2U + rec_len;
    return true;
}

/* ------------------------------------------------------------------ */
/* Texture (round-masked RGBA)                                         */
/* ------------------------------------------------------------------ */

static void mirror_ensure_texture(kin_mirror_tab_t *tab) {
    if (tab->tex_valid) {
        return;
    }
    static uint8_t black[KDP_V2_CANVAS_PIXELS * 4];
    memset(black, 0, sizeof(black));
    Image img = {0};
    img.data = black;
    img.width = KDP_V2_CANVAS_WIDTH;
    img.height = KDP_V2_CANVAS_HEIGHT;
    img.mipmaps = 1;
    img.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    tab->tex = LoadTextureFromImage(img);
    SetTextureFilter(tab->tex, TEXTURE_FILTER_POINT);
    tab->tex_valid = true;
    tab->tex_needs_update = false;
}

/* Upload the presented canvas, applying the round mask: alpha 0 outside the
 * inscribed circle (centre 120,120, radius 120) — the compositor rule of
 * docs/GYRFALCON.md §3 layer 3. */
static void mirror_update_texture(kin_mirror_tab_t *tab) {
    const uint16_t *cv = kdp_v2_client_canvas(&tab->client);
    static uint8_t rgba[KDP_V2_CANVAS_PIXELS * 4];
    for (int y = 0; y < (int)KDP_V2_CANVAS_HEIGHT; y++) {
        for (int x = 0; x < (int)KDP_V2_CANVAS_WIDTH; x++) {
            size_t i = (size_t)y * KDP_V2_CANVAS_WIDTH + (size_t)x;
            uint16_t p = cv[i];
            unsigned int r5 = (p >> 11) & 0x1F;
            unsigned int g6 = (p >> 5) & 0x3F;
            unsigned int b5 = p & 0x1F;
            /* Bit replication, matching the fixture golden convention. */
            rgba[i * 4 + 0] = (uint8_t)((r5 << 3) | (r5 >> 2));
            rgba[i * 4 + 1] = (uint8_t)((g6 << 2) | (g6 >> 4));
            rgba[i * 4 + 2] = (uint8_t)((b5 << 3) | (b5 >> 2));
            int dx = x - 120;
            int dy = y - 120;
            rgba[i * 4 + 3] = (dx * dx + dy * dy <= 120 * 120) ? 255U : 0U;
        }
    }
    if (tab->tex_valid) {
        UpdateTexture(tab->tex, rgba);
    }
    tab->tex_needs_update = false;
}

/* ------------------------------------------------------------------ */
/* Playback                                                            */
/* ------------------------------------------------------------------ */

static void mirror_restart(kin_mirror_tab_t *tab) {
    if (!tab->loaded) {
        return;
    }
    kdp_v2_client_init(&tab->client);
    tab->data_off = 0;
    tab->playing = 0;
    tab->error[0] = '\0';
    tab->pace_initialised = false;
    mirror_ensure_texture(tab);
    mirror_update_texture(tab);
}

static void mirror_load_path(kin_mirror_tab_t *tab, const char *path, const char *display) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(tab->error, sizeof(tab->error), "cannot open %s", path);
        return;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0 || (unsigned long)sz > 64UL * 1024UL * 1024UL) {
        fclose(f);
        snprintf(tab->error, sizeof(tab->error), "fixture too large: %s", path);
        return;
    }
    unsigned char *data = (unsigned char *)malloc((size_t)sz + 1);
    if (!data) {
        fclose(f);
        snprintf(tab->error, sizeof(tab->error), "out of memory loading %s", path);
        return;
    }
    size_t got = fread(data, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        free(data);
        snprintf(tab->error, sizeof(tab->error), "short read on %s", path);
        return;
    }
    data[sz] = 0;
    if (tab->data) {
        free(tab->data);
    }
    tab->data = data;
    tab->data_len = (size_t)sz;
    tab->loaded = true;
    tab->uplink_log[0] = '\0';
    (void)display;
    mirror_restart(tab);
}

static void mirror_load_index(kin_mirror_tab_t *tab, int idx) {
    if (idx < 0 || idx >= tab->fixture_count) {
        return;
    }
    char path[1200];
    snprintf(path, sizeof(path), "%s/%s", tab->fixtures_dir, tab->fixtures[idx]);
    tab->fixture_sel = idx;
    mirror_load_path(tab, path, tab->fixtures[idx]);
}

static void mirror_load_dropped_file(kin_mirror_tab_t *tab, const char *path) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    for (int i = 0; i < tab->fixture_count; i++) {
        if (strstr(tab->fixtures[i], base)) {
            mirror_load_index(tab, i);
            return;
        }
    }
    if (tab->fixture_count < KIN_MIRROR_FIXTURES_MAX) {
        snprintf(tab->fixtures[tab->fixture_count++], KIN_MIRROR_FIXTURE_NAME_MAX, "drop/%s",
                 base);
        mirror_load_path(tab, path, base);
    }
}

/* Feed chunks until one frame completes (or the fixture runs out). Returns
 * true when a frame event fired. */
static bool mirror_feed_one(kin_mirror_tab_t *tab) {
    if (!tab->loaded || !tab->playing) {
        return false;
    }
    int guard = 0;
    while (guard++ < 8192 && tab->data_off < tab->data_len) {
        size_t off = tab->data_off;
        size_t chunk_len = 0;
        const unsigned char *chunk = NULL;
        if (!read_record(tab->data, tab->data_len, &off, &chunk_len, &chunk)) {
            snprintf(tab->error, sizeof(tab->error),
                     "bad record at offset %zu - expected [u16 len][v2 chunk] "
                     "(tests/fixtures/kdp_v2 container)",
                     tab->data_off);
            tab->playing = 0;
            return false;
        }
        tab->data_off = off;
        kdp_v2_event_t ev = kdp_v2_client_feed_chunk(&tab->client, chunk, chunk_len);
        if (ev != KDP_V2_EVENT_NONE) {
            if (ev == KDP_V2_EVENT_FRAME_RENDERED || ev == KDP_V2_EVENT_CHECKPOINT_RENDERED) {
                tab->tex_needs_update = true;
            }
            if (tab->data_off >= tab->data_len) {
                tab->playing = 0;
            }
            return true;
        }
    }
    if (tab->data_off >= tab->data_len) {
        tab->playing = 0;
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* Uplink                                                              */
/* ------------------------------------------------------------------ */

static void uplink_append_hex(kin_mirror_tab_t *tab, const uint8_t *bytes, size_t len,
                              const char *label) {
    size_t used = strlen(tab->uplink_log);
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "%s[", label);
    for (size_t i = 0U; i < len && n < (int)sizeof(buf) - 2; i++) {
        n += snprintf(buf + n, (size_t)(sizeof(buf) - (size_t)n), "%02x", bytes[i]);
    }
    n += snprintf(buf + n, (size_t)(sizeof(buf) - (size_t)n), "] ");
    if (used + (size_t)n >= sizeof(tab->uplink_log)) {
        return; /* keep the log bounded; drop old lines */
    }
    memcpy(tab->uplink_log + used, buf, (size_t)n + 1U);
}

/* Emit whatever the client has queued (encoder state, button events, resync
 * control) into the uplink log. On a live link these bytes would be written
 * to the BLE write characteristic (…1004); the bridge does not carry uplink
 * yet (tools lane), so the payloads are shown for verification. */
static void drain_uplink(kin_mirror_tab_t *tab) {
    uint8_t msg[8];
    size_t n = kdp_v2_client_encode_enc_state(&tab->client, msg);
    if (n > 0U) {
        uplink_append_hex(tab, msg, n, "ENC ");
    }
    n = kdp_v2_client_encode_btn_event(&tab->client, msg);
    if (n > 0U) {
        uplink_append_hex(tab, msg, n, "BTN ");
    }
    if (kdp_v2_client_poll_resync(&tab->client)) {
        n = kdp_v2_client_encode_resync_request(msg);
        if (n > 0U) {
            uplink_append_hex(tab, msg, n, "RESYNC ");
        }
    }
}

/* ------------------------------------------------------------------ */
/* Virtual input surface                                               */
/* ------------------------------------------------------------------ */

static void input_encoder_wheel(kin_mirror_tab_t *tab, Vector2 pos, float radius) {
    Rectangle region = {pos.x - radius, pos.y - radius, radius * 2.0f, radius * 2.0f};
    bool hover = CheckCollisionPointRec(GetMousePosition(), region);
    int before = tab->encoder_pos;
    float wheel = GetMouseWheelMove();
    if (hover && wheel != 0.0f) {
        tab->encoder_pos += (int)(wheel * 16.0f);
    }
    /* Drag vertically to scrub the wheel. */
    static bool dragging = false;
    if (hover && IsMouseButtonPressed(0)) {
        dragging = true;
    }
    if (dragging && IsMouseButtonDown(0)) {
        tab->encoder_pos -= (int)GetMouseDelta().y;
    }
    if (IsMouseButtonReleased(0)) {
        dragging = false;
    }
    /* No clamp: the KIN thumb-ring is an infinite encoder. Position is
     * free-running signed detents; the device derives selection by wrapping
     * (src/kin_input.c: "A ring has no ends"). Clamping to [0, res) here
     * would turn a free spinner into a hard-stopped dial. */
    if (tab->encoder_pos != before) {
        kdp_v2_client_set_encoder(&tab->client, 0, (int16_t)tab->encoder_pos);
        drain_uplink(tab);
    }
}

static void input_button(kin_mirror_tab_t *tab, Rectangle rect) {
    if (IsMouseButtonPressed(0) && CheckCollisionPointRec(GetMousePosition(), rect)) {
        if (!tab->btn_down) {
            tab->btn_down = true;
            tab->btn_down_time = GetTime();
            kdp_v2_client_push_button(&tab->client, 0, KDP_V2_BTN_DOWN);
            drain_uplink(tab);
        }
    }
    if (tab->btn_down && IsMouseButtonReleased(0)) {
        tab->btn_down = false;
        kdp_v2_client_push_button(&tab->client, 0, KDP_V2_BTN_UP);
        if (GetTime() - tab->btn_down_time < 0.25) {
            kdp_v2_client_push_button(&tab->client, 0, KDP_V2_BTN_CLICK);
        }
        drain_uplink(tab);
    }
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

void kin_mirror_tab_init(kin_mirror_tab_t *tab) {
    memset(tab, 0, sizeof(*tab));
    kdp_v2_client_init(&tab->client);
    scan_fixtures(tab);
    if (tab->fixture_count > 0) {
        mirror_load_index(tab, 0);
        tab->playing = 0;
    }
}

void kin_mirror_tab_update(kin_mirror_tab_t *tab) {
    /* Drain live bridge chunks (diagnostics-only until the bridge is v2). */
    if (tab->live_started) {
        int fed = kin_live_poll(&tab->live, &tab->client);
        tab->live_fed_total += fed;
        if (fed > 0) {
            tab->tex_needs_update = true;
        }
    }

    /* Keyboard shortcuts: space play/pause, right step, R restart. */
    if (IsKeyPressed(KEY_SPACE)) {
        if (!tab->playing && tab->data_off >= tab->data_len) {
            mirror_restart(tab);
        }
        tab->playing = !tab->playing;
        tab->pace_initialised = false;
    }
    if (IsKeyPressed(KEY_RIGHT)) {
        tab->playing = 1;
        tab->pace_initialised = false;
        mirror_feed_one(tab);
        tab->playing = 0;
    }
    if (IsKeyPressed(KEY_R)) {
        mirror_restart(tab);
    }
    if (IsFileDropped()) {
        FilePathList dropped = LoadDroppedFiles();
        if (dropped.count > 0 && dropped.paths && dropped.paths[0]) {
            mirror_load_dropped_file(tab, dropped.paths[0]);
        }
        UnloadDroppedFiles(dropped);
    }

    /* 30 Hz pacing matching the wire's frame cadence. */
    if (tab->playing && tab->loaded) {
        double now = GetTime();
        if (!tab->pace_initialised) {
            tab->last_step_time = now;
            tab->pace_initialised = true;
        }
        if (now - tab->last_step_time >= 1.0 / PLAYBACK_HZ) {
            tab->last_step_time = now;
            mirror_feed_one(tab);
        }
    }

    if (tab->tex_needs_update) {
        mirror_ensure_texture(tab);
        mirror_update_texture(tab);
    }
}

static void draw_wrapped_text(const char *text, int x, int y, int width, int font_size,
                              int max_lines) {
    int line = 0;
    while (*text && line < max_lines) {
        const char *space = NULL;
        const char *p = text;
        while (*p && *p != '\n' && MeasureText(TextFormat("%.*s", (int)(p - text) + 1, text),
                                               font_size) <= width) {
            if (*p == ' ') {
                space = p;
            }
            p++;
        }
        if (p == text) {
            p = text + 1;
        } else if (*p != '\0' && *p != '\n' && space && space > text) {
            p = space;
        }
        DrawText(TextFormat("%.*s", (int)(p - text), text), x, y + line * (font_size + 4),
                 font_size, C_DIM);
        if (*p == '\n') {
            p++;
        }
        text = p;
        line++;
    }
}

void kin_mirror_tab_draw(kin_mirror_tab_t *tab) {
    int x = SIDE + 24, y = 32;
    DrawText("Mirror", x, y, 28, C_MAIN);
    y += 40;
    DrawText("KDP v2 display stream — fixture replay, live bridge, virtual input", x, y, 13,
             C_DIM);
    y += 22;

    if (tab->fixture_count == 0) {
        DrawText("No v2 fixtures found. Create tests/fixtures/kdp_v2/", x, y, 14, C_DIM);
        y += 20;
        DrawText("(chunk-stream containers) or set $KDP_FIXTURES_DIR.", x, y, 14, C_DIM);
    } else {
        /* Fixture list. */
        DrawText("Fixtures", x, y, 14, C_MAIN);
        y += 22;
        float wheel = GetMouseWheelMove();
        if (CheckCollisionPointRec(GetMousePosition(),
                                   (Rectangle){(float)x, (float)y, LIST_W, LIST_H})) {
            tab->fixture_scroll -= (int)wheel * 20;
        }
        int list_rows = LIST_H / 20;
        int max_scroll = tab->fixture_count > list_rows ? (tab->fixture_count - list_rows) * 20
                                                        : 0;
        if (tab->fixture_scroll < 0) {
            tab->fixture_scroll = 0;
        }
        if (tab->fixture_scroll > max_scroll) {
            tab->fixture_scroll = max_scroll;
        }
        for (int i = 0; i < tab->fixture_count; i++) {
            int ry = y - tab->fixture_scroll + i * 20;
            if (ry < y - 20 || ry > y + LIST_H) {
                continue;
            }
            bool sel = (i == tab->fixture_sel);
            Rectangle r = {(float)x, (float)ry, LIST_W, 19};
            if (sel) {
                DrawRectangleRec(r, C_FIELD);
            }
            DrawText(TextFormat("%s%s", tab->fixtures[i], sel ? "  <" : ""), x + 6, ry + 3, 12,
                     sel ? C_MAIN : C_DIM);
            if (!sel && CheckCollisionPointRec(GetMousePosition(), r) &&
                IsMouseButtonPressed(0)) {
                mirror_load_index(tab, i);
            }
        }

        /* Controls. */
        int cy = y + LIST_H + 10;
        const char *play_label = tab->playing ? "Pause" : "Play";
        Rectangle pb = {(float)x, (float)cy, 70, 30};
        DrawRectangleRounded(pb, 0.4f, 4, C_BLUE);
        DrawText(play_label, (int)pb.x + 18, (int)pb.y + 8, 13, WHITE);
        Rectangle sb = {(float)(x + 80), (float)cy, 70, 30};
        DrawRectangleRounded(sb, 0.4f, 4, C_BLUE);
        DrawText("Step", (int)sb.x + 17, (int)sb.y + 8, 13, WHITE);
        Rectangle rb = {(float)(x + 160), (float)cy, 84, 30};
        DrawRectangleRounded(rb, 0.4f, 4, C_BLUE);
        DrawText("Restart", (int)rb.x + 12, (int)rb.y + 8, 13, WHITE);
        Rectangle lb = {(float)(x + 252), (float)cy, 110, 30};
        DrawRectangleRounded(lb, 0.4f, 4, tab->live_started ? C_GREEN : C_BLUE);
        DrawText(tab->live_started ? "Live: ON" : "Live BLE", (int)lb.x + 14, (int)lb.y + 8, 13,
                 WHITE);

        if (!tab->loaded) {
            DrawText("Select a fixture to start.", x, cy + 40, 14, C_DIM);
        }
        if (CheckCollisionPointRec(GetMousePosition(), lb) && IsMouseButtonPressed(0)) {
            if (tab->live_started) {
                kin_live_stop(&tab->live);
                tab->live_started = false;
                tab->live_fed_total = 0;
            } else {
                if (kin_live_start(&tab->live, "/tmp/kin-kdp.sock", KIN_LIVE_BRIDGE) == 0) {
                    tab->live_started = true;
                    tab->live_fed_total = 0;
                    kdp_v2_client_init(&tab->client);
                    mirror_restart(tab);
                } else {
                    snprintf(tab->error, sizeof(tab->error), "live bridge failed to start");
                }
            }
        }
        if (CheckCollisionPointRec(GetMousePosition(), pb) && IsMouseButtonPressed(0)) {
            if (!tab->playing && tab->data_off >= tab->data_len) {
                mirror_restart(tab);
            }
            tab->playing = !tab->playing;
            tab->pace_initialised = false;
        }
        if (CheckCollisionPointRec(GetMousePosition(), sb) && IsMouseButtonPressed(0)) {
            tab->playing = 1;
            tab->pace_initialised = false;
            mirror_feed_one(tab);
            tab->playing = 0;
        }
        if (CheckCollisionPointRec(GetMousePosition(), rb) && IsMouseButtonPressed(0)) {
            mirror_restart(tab);
        }

        if (tab->error[0]) {
            DrawText(tab->error, x, cy + 40, 12, C_RED);
        }
    }

    /* Canvas with round mask. */
    const kdp_v2_stats_t *st = kdp_v2_client_stats(&tab->client);
    Vector2 pos = {(float)(SIDE + 310), 70};
    DrawRectangle((int)pos.x - 4, (int)pos.y - 4, (int)(240 * CANVAS_SCALE) + 8,
                  (int)(240 * CANVAS_SCALE) + 8, C_DARK);
    DrawRectangleLines((int)pos.x - 4, (int)pos.y - 4, (int)(240 * CANVAS_SCALE) + 8,
                       (int)(240 * CANVAS_SCALE) + 8, C_LINE);
    if (tab->tex_valid) {
        DrawTextureEx(tab->tex, pos, 0, CANVAS_SCALE, WHITE);
    }

    /* Status + stats. */
    int sx = (int)pos.x;
    int sy = (int)pos.y + (int)(240 * CANVAS_SCALE) + 14;
    char status[512];
    if (tab->live_started) {
        snprintf(status, sizeof(status),
                 "LIVE %s  |  chunks %d  |  synced %s  |  presented %llu  incomplete %llu  "
                 "resync %llu",
                 kin_live_is_connected(&tab->live) ? "connected" : "connecting…",
                 tab->live_fed_total, kdp_v2_client_synced(&tab->client) ? "yes" : "no",
                 (unsigned long long)st->frames_presented,
                 (unsigned long long)st->frames_incomplete,
                 (unsigned long long)st->resync_requests);
    } else {
        snprintf(status, sizeof(status),
                 "%s  |  frame %llu  |  synced %s  |  presented %llu  chkpt %llu  "
                 "incomplete %llu  crc %llu  resync %llu  ops %llu",
                 tab->playing ? "playing" : "paused",
                 (unsigned long long)kdp_v2_client_frame_index(&tab->client),
                 kdp_v2_client_synced(&tab->client) ? "yes" : "no",
                 (unsigned long long)st->frames_presented,
                 (unsigned long long)st->checkpoints_rendered,
                 (unsigned long long)st->frames_incomplete,
                 (unsigned long long)st->frames_crc_mismatch,
                 (unsigned long long)st->resync_requests,
                 (unsigned long long)st->ops_decoded);
    }
    DrawText(status, sx, sy, 13, C_MAIN);
    sy += 20;
    if (tab->live_started) {
        DrawText(tab->live.diagnostics, sx, sy, 12, C_DIM);
        sy += 18;
    }

    /* Virtual input surface: encoder wheel + button + echo readout. */
    Vector2 wheel_pos = {(float)sx + 200, (float)sy + 60};
    float wheel_r = 42.0f;
    DrawText("Virtual input", sx, sy, 13, C_MAIN);
    sy += 22;
    DrawCircleV(wheel_pos, wheel_r, C_FIELD);
    DrawCircleLines((int)wheel_pos.x, (int)wheel_pos.y, wheel_r, C_LINE);
    DrawCircleV(wheel_pos, 10, C_BLUE);
    double ang = ((double)tab->encoder_pos / (double)(kdp_v2_client_input_resolution(&tab->client) > 0
                                                          ? kdp_v2_client_input_resolution(&tab->client)
                                                          : 1024)) *
                 360.0;
    DrawLineEx(wheel_pos,
               (Vector2){wheel_pos.x + cosf((float)(ang * 3.14159265 / 180.0)) * (wheel_r - 8),
                         wheel_pos.y + sinf((float)(ang * 3.14159265 / 180.0)) * (wheel_r - 8)},
               2.0f, C_MAIN);
    DrawText(TextFormat("enc %d / %u", tab->encoder_pos,
                        kdp_v2_client_input_resolution(&tab->client)),
             sx, (int)wheel_pos.y + (int)wheel_r + 10, 12, C_DIM);
    Rectangle btn = {(float)sx, (float)sy + 34, 120, 40};
    DrawRectangleRounded(btn, 0.4f, 4, tab->btn_down ? C_BLUE : C_CARD);
    DrawRectangleRoundedLines(btn, 0.4f, 4, 1, C_LINE);
    DrawText("Button", (int)btn.x + 34, (int)btn.y + 12, 13, tab->btn_down ? WHITE : C_MAIN);
    input_encoder_wheel(tab, wheel_pos, wheel_r);
    input_button(tab, btn);

    /* Input echo readout (device INPUT_STATE, docs/KDP_V2.md §3.5). */
    uint8_t enc = 0, pressed = 0, last_seq = 0;
    int16_t pos16 = 0;
    kdp_v2_client_input_state(&tab->client, &enc, &pos16, &pressed, &last_seq);
    sy += 80;
    DrawText(TextFormat("input echo: enc %u pos %d pressed 0x%02X last_seq %u", enc, pos16,
                        pressed, last_seq),
             sx, sy, 12, C_DIM);
    sy += 18;
    DrawText(TextFormat("descriptor: encoders %u buttons %u flags 0x%02X res %u",
                        kdp_v2_client_input_encoders(&tab->client),
                        kdp_v2_client_input_buttons(&tab->client),
                        kdp_v2_client_input_flags(&tab->client),
                        kdp_v2_client_input_resolution(&tab->client)),
             sx, sy, 12, C_DIM);
    sy += 18;
    if (tab->uplink_log[0]) {
        DrawText("uplink:", sx, sy, 12, C_DIM);
        draw_wrapped_text(tab->uplink_log, sx + 48, sy, TAB_W - sx - 48 - 24, 12, 3);
        sy += 66;
    }

    /* Button/encoder telemetry. */
    DrawText(TextFormat("blits drawn %llu missed %llu undecoded %llu  |  resources %llu "
                        "crc-mismatch %llu  |  btn sent %llu acked %llu retried %llu",
                        (unsigned long long)st->blits_drawn,
                        (unsigned long long)st->blits_missed,
                        (unsigned long long)st->blits_undecoded,
                        (unsigned long long)st->resources_committed,
                        (unsigned long long)st->resource_crc_mismatches,
                        (unsigned long long)st->uplink_btn_sent,
                        (unsigned long long)st->uplink_btn_acked,
                        (unsigned long long)st->uplink_btn_retried),
             sx, sy, 12, C_DIM);
}

void kin_mirror_tab_cleanup(kin_mirror_tab_t *tab) {
    if (tab == NULL) {
        return;
    }
    if (tab->live_started) {
        kin_live_stop(&tab->live);
        tab->live_started = false;
    }
    if (tab->tex_valid) {
        UnloadTexture(tab->tex);
        tab->tex_valid = false;
    }
    if (tab->data) {
        free(tab->data);
        tab->data = NULL;
    }
}
