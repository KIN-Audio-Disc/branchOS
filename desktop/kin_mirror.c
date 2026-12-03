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

/* BLE device identity (device name), single-sourced from tools/ble_ids.py
 * (docs/AUDIT_ARCH_DRAFT.md finding F-06) via src/ble_ids.h. The desktop tree
 * is a separate build (desktop/CMakeLists.txt); like desktop/kdp_v2_decoder.h
 * it reaches the generated header by relative include. */
#include "../src/ble_ids.h"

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
#define LIST_W 240
#define LIST_H 200
#define CANVAS_SCALE 1.6f
#define PLAYBACK_HZ 30.0

/* Layout columns: the left column (hero + developer) and the canvas column
 * must never overlap. Canvas begins at CANVAS_X and is CANVAS_PX wide; the
 * left column runs from LEFT_X to CANVAS_X - GUTTER. All left-column text
 * wraps to LEFT_W so nothing spills under the panel. */
#define LEFT_X (SIDE + 24)
#define GUTTER 24
#define CANVAS_X (SIDE + 310)
#define CANVAS_PX ((int)(240 * CANVAS_SCALE))
#define LEFT_W (CANVAS_X - GUTTER - LEFT_X)
#define UNDER_W (TAB_W - CANVAS_X - 24)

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

/* Start/stop the live BLE bridge (defined below; kin_mirror_tab_update's
 * auto-reconnect needs start before its definition). */
static void mirror_start_live(kin_mirror_tab_t *tab);
static void mirror_stop_live(kin_mirror_tab_t *tab);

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

/*
 * Show the input the user just produced in the uplink log.
 *
 * This is a DIAGNOSTIC ONLY and must never consume the client's uplink
 * queues. kin_live_flush_uplink() (desktop/kin_live.c) is what actually
 * writes to the BLE write characteristic (…1004), and the encoders here are
 * destructive: kdp_v2_client_encode_btn_event() pops the next unacknowledged
 * button event and kdp_v2_client_poll_resync() CLEARS resync_pending.
 *
 * Calling them from the draw/input path raced the send path and quietly stole
 * messages off the wire. Buttons survived by luck — the client re-emits until
 * the device's INPUT_STATE echo acknowledges them — but a resync request is
 * one-shot, so whenever the user happened to be touching the encoder or the
 * button, the mirror's ONLY request for a recovery checkpoint was written to
 * a text log and thrown away. That is the worst possible moment to lose it:
 * a user poking at a frozen mirror is exactly a user trying to make it come
 * back. kin_live.c already carried a workaround for the encoder half of this
 * race; the fix is for this function to stop draining anything at all.
 *
 * So log from the client's *state*, without touching the queues.
 */
static void drain_uplink(kin_mirror_tab_t *tab) {
    uint8_t msg[8];
    msg[0] = KDP_V2_UPLINK_OP_ENC_STATE;
    msg[1] = tab->client.enc_id;
    msg[2] = (uint8_t)((uint16_t)tab->client.enc_position & 0xFFU);
    msg[3] = (uint8_t)(((uint16_t)tab->client.enc_position >> 8) & 0xFFU);
    uplink_append_hex(tab, msg, KDP_V2_UPLINK_ENC_STATE_LEN, "ENC ");
}

/* ------------------------------------------------------------------ */
/* Virtual input surface                                               */
/* ------------------------------------------------------------------ */

/*
 * Detents per revolution, from the device's INPUT_DESC when it has arrived.
 * The client seeds this with the protocol default, so it is always the same
 * number the device uses — there is deliberately no second fallback here.
 */
static uint16_t mirror_encoder_resolution(const kin_mirror_tab_t *tab) {
    const uint16_t res = kdp_v2_client_input_resolution(&tab->client);
    return (res != 0U) ? res : KDP_V2_ENCODER_RESOLUTION_DEFAULT;
}

/*
 * Adopt the device's encoder position when it disagrees with ours.
 *
 * The device is authoritative: ENC_STATE is absolute state-sync, and the
 * device echoes back what it actually applied (INPUT_STATE, §3.5). Anything
 * that makes the two diverge — a dropped uplink write, a reconnect that reset
 * the device's position, the physical thumb-ring being turned on the device
 * itself — otherwise leaves the desktop needle pointing somewhere the KIN
 * never went, and it never recovers because the local position free-runs.
 *
 * Snapping to the echo is safe precisely because ENC_STATE is absolute rather
 * than incremental: adopting the device's value and re-sending it is a no-op
 * on the device. Local input still moves the needle instantly (we only adopt
 * when the user is not mid-gesture), so the control keeps its immediate feel
 * while the two ends provably converge to the same angle.
 */
static void mirror_sync_encoder_from_device(kin_mirror_tab_t *tab, bool user_is_driving) {
    if (!tab->live_started || tab->state != MIRROR_STATE_CONNECTED || user_is_driving) {
        return;
    }
    uint8_t enc = 0U, pressed = 0U, last_seq = 0U;
    int16_t device_pos = 0;
    kdp_v2_client_input_state(&tab->client, &enc, &device_pos, &pressed, &last_seq);
    /* The wire carries i16; the local position is kept in that same range
     * (see the wrap in input_encoder_wheel), so this compares like with like. */
    if ((int16_t)tab->encoder_pos == device_pos) {
        return;
    }
    tab->encoder_pos = device_pos;
    /* Re-seed the client so the next ENC_STATE agrees with what we now show
     * instead of immediately fighting the device back to the old value. */
    kdp_v2_client_set_encoder(&tab->client, 0, device_pos);
}

static void input_encoder_wheel(kin_mirror_tab_t *tab, Vector2 pos, float radius) {
    Rectangle region = {pos.x - radius, pos.y - radius, radius * 2.0f, radius * 2.0f};
    bool hover = CheckCollisionPointRec(GetMousePosition(), region);
    int before = tab->encoder_pos;
    float wheel = GetMouseWheelMove();

    /*
     * Sensitivity: the device's absolute-position path maps selection =
     * position mod item_count (src/kin_input.c), and the physical ring is
     * KDP_UPLINK_DESC_ENCODER_RESOLUTION (16) detents per revolution. Each
     * detent moves the selection by ONE item - that is the native thumb-ring
     * feel, so:
     *   * scroll wheel notch  -> 1 detent (one item per notch; 3 felt too
     *     aggressive)
     *   * drag                -> 1 detent per 6 px (a deliberate scrub; a
     *     full ring sweep ≈ 96 px ≈ one physical revolution)
     * Sending raw pixel deltas (1 px = 1 detent) made the wheel wildly
     * oversensitive - a 20 px drag was more than a full revolution.
     *
     * Both paths accumulate fractional detents: GetMouseWheelMove() returns
     * fractional values under macOS smooth scrolling / momentum (e.g. 0.3 per
     * frame), and GetMouseDelta() is a per-frame delta. Truncating either
     * would make slow movement dead (always 0) or jumpy (whole detents at
     * once); keeping the remainder means a full notch lands exactly its
     * detents whether it arrives in one frame or several.
     */
#define KIN_ENC_SCROLL_DETENTS 1.0f
#define KIN_ENC_DRAG_PX_PER_DETENT 6.0f
    if (hover && wheel != 0.0f) {
        tab->scroll_frac += wheel * KIN_ENC_SCROLL_DETENTS;
        const int detents = (int)tab->scroll_frac;
        if (detents != 0) {
            tab->encoder_pos += detents;
            tab->scroll_frac -= (double)detents;
        }
    }
    /* Drag vertically to scrub the wheel. Kept on the tab, not a function
     * static, so the device-sync path can tell whether the user is mid-gesture
     * (and so two tabs cannot share one drag state). */
    if (hover && IsMouseButtonPressed(0)) {
        tab->enc_dragging = true;
    }
    if (tab->enc_dragging && IsMouseButtonDown(0)) {
        /*
         * Accumulate fractional detents instead of truncating the per-frame
         * delta: GetMouseDelta() is a frame delta, so a slow deliberate scrub
         * (say 2 px/frame) would truncate to 0 detents EVERY frame and the
         * encoder would never move. Keeping the fraction means a 6 px sweep
         * still lands exactly one detent whether it arrives in one frame or
         * six.
         */
        tab->drag_frac_y += GetMouseDelta().y / KIN_ENC_DRAG_PX_PER_DETENT;
        const int detents = (int)tab->drag_frac_y;
        if (detents != 0) {
            tab->encoder_pos -= detents;
            tab->drag_frac_y -= (double)detents;
        }
    }
    if (IsMouseButtonReleased(0)) {
        tab->enc_dragging = false;
        tab->drag_frac_y = 0.0;
    }
    /*
     * Outside a gesture, the device's echoed position wins. This is what makes
     * the two dials the SAME dial rather than two that merely started equal:
     * any divergence (a dropped uplink write, a reconnect, the ring turned on
     * the device itself) is corrected on the next echo instead of persisting
     * forever in a free-running local counter.
     */
    mirror_sync_encoder_from_device(tab, tab->enc_dragging || wheel != 0.0f);
    /* No clamp: the KIN thumb-ring is an infinite encoder. Position is
     * free-running signed detents; the device derives selection by wrapping
     * (src/kin_input.c: "A ring has no ends"). Clamping to [0, res) here
     * would turn a free spinner into a hard-stopped dial. */
    if (tab->encoder_pos != before) {
        /*
         * The wire carries i16 positions (KDP v2 ENC_STATE, frozen). Keep the
         * local position in that same range by wrapping modulo 65536: the
         * device's selection = pos mod item_count and the dial angle both
         * stay correct (the dial repeats every 65536/16 = 4096 revolutions),
         * and a long continuous scrub never pushes the truncated value across
         * the i16 boundary mid-stream - which would look like a huge
         * opposite-direction jump on the device.
         */
        tab->encoder_pos = (int32_t)(int16_t)tab->encoder_pos;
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
    if (!tab->state_initialised) {
        tab->state = MIRROR_STATE_IDLE;
        tab->state_uplink_ok = true;
        tab->state_rssi_band = -1;
        tab->reconnect_attempts = 0;
        tab->reconnect_at = 0.0;
        tab->state_changed_at = GetTime();
        tab->dev_open = false;
        tab->state_initialised = true;
    }

    /* Drive the first-time-user state machine from the bridge's STATE lines.
     * kin_live.diagnostics is the latest 'D' message from tools/kdp_ble_bridge.py
     * (e.g. "STATE connected mtu=247 uplink=yes"). Map to tab state once. */
    if (tab->live_started) {
        const char *d = tab->live.diagnostics;
        if (strncmp(d, "STATE ", 6) == 0) {
            if (strncmp(d, "STATE connected", 15) == 0) {
                if (tab->state != MIRROR_STATE_CONNECTED) {
                    tab->state = MIRROR_STATE_CONNECTED;
                    tab->state_changed_at = GetTime();
                }
                tab->state_uplink_ok = (strstr(d, "uplink=yes") != NULL);
                tab->reconnect_attempts = 0;
            } else if (strncmp(d, "STATE connecting", 16) == 0) {
                tab->state = MIRROR_STATE_CONNECTING;
                snprintf(tab->state_device_addr, sizeof(tab->state_device_addr), "%s",
                         strstr(d, "addr=") ? strstr(d, "addr=") + 5 : "");
            } else if (strncmp(d, "STATE bridge-connected", 22) == 0) {
                if (tab->state != MIRROR_STATE_CONNECTED) {
                    tab->state = MIRROR_STATE_SEARCHING;
                    tab->state_changed_at = GetTime();
                }
            } else if (strncmp(d, "STATE discovery-failed", 22) == 0 ||
                       strncmp(d, "STATE connect-failed", 20) == 0 ||
                       strncmp(d, "STATE no-kdp-char", 17) == 0) {
                if (tab->state != MIRROR_STATE_FAILED) {
                    tab->state = MIRROR_STATE_FAILED;
                    tab->state_changed_at = GetTime();
                }
            } else if (strncmp(d, "STATE no-uplink-char", 20) == 0) {
                /* Still mirrors, just without control. */
                tab->state = MIRROR_STATE_CONNECTED;
                tab->state_uplink_ok = false;
            }
            /* RSSI updates arrive as "STATE {\"rssi\":…, \"mtu\":…}" — parse the band. */
            if (strchr(d, 'r') != NULL && strstr(d, "rssi") != NULL) {
                const char *rv = strstr(d, "\"rssi\":");
                if (rv != NULL) {
                    int rssi = atoi(rv + 7);
                    tab->state_rssi_band = (rssi >= -60) ? 0 : (rssi >= -75) ? 1 : 2;
                }
            }
        }
    }

    /* Primary action buttons handled in draw via hit-test state helpers, so
     * update() only drives the state from bridge signals + transitions. */

    /* Drain live bridge chunks (diagnostics-only until the bridge is v2). */
    if (tab->live_started) {
        int fed = kin_live_poll(&tab->live, &tab->client);
        tab->live_fed_total += fed;
        if (fed > 0) {
            tab->tex_needs_update = true;
        }

        /*
         * Auto-reconnect with backoff after the bridge dies.
         *
         * The CONN_DROP wedge (docs/BLE_RADIO_RECOVERY.md) presents to the
         * app as: the bridge was connected, then the socket closed (the
         * bridge process exits when the BLE link drops). Restarting the
         * bridge process re-runs the whole scan → connect → subscribe flow,
         * which both retries the device (whose radio self-re-arms after two
         * CONN_DROPs — see ble_peripheral.c) and re-arms the macOS
         * CoreBluetooth side (bluetoothd wedging is a known contributor).
         * Backoff keeps a dead link from hammering the Mac's BLE stack:
         * 1 s, then 2 s, then 4 s, then give up and show DISCONNECTED.
         *
         * The trigger is the bridge's terminal "STATE socket-closed"
         * diagnostic, not just "not connected": while a fresh Connect is
         * scanning, the bridge is alive and "not connected" — that is the
         * normal first-time flow and must NOT be restarted every frame. This
         * path is specifically the "we had a link and it died" recovery.
         */
        const bool bridge_died =
            (strncmp(tab->live.diagnostics, "STATE socket-closed", 19) == 0);
        if (bridge_died && tab->reconnect_attempts < 3) {
            tab->state = MIRROR_STATE_SEARCHING;
            tab->state_changed_at = GetTime();
            const double delay = (tab->reconnect_attempts == 0)   ? 1.0
                                 : (tab->reconnect_attempts == 1) ? 2.0
                                                                  : 4.0;
            if (tab->reconnect_at == 0.0) {
                tab->reconnect_at = GetTime() + delay;
            }
            if (GetTime() >= tab->reconnect_at) {
                tab->reconnect_at = 0.0;
                /* Restart the bridge process: a fresh scan+connect.
                 * mirror_start_live resets the client and re-enters
                 * SEARCHING, so a healthy link recovers on its own.
                 * It also zeroes reconnect_attempts, so preserve the
                 * budget across the restart. */
                const int attempts = tab->reconnect_attempts + 1;
                kin_live_stop(&tab->live);
                tab->live_started = false;
                mirror_start_live(tab);
                tab->reconnect_attempts = attempts;
            }
        } else if (bridge_died) {
            tab->state = MIRROR_STATE_DISCONNECTED;
            tab->state_changed_at = GetTime();
        } else if (kin_live_is_connected(&tab->live)) {
            /* A healthy link resets the backoff. */
            tab->reconnect_attempts = 0;
            tab->reconnect_at = 0.0;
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

/* Primary action button (big rounded rect). Returns true on click. */
static bool draw_action_button(const char *label, int x, int y, int w, int h,
                               Color fill) {
    Rectangle r = {(float)x, (float)y, (float)w, (float)h};
    DrawRectangleRounded(r, 0.4f, 4, fill);
    DrawRectangleRoundedLines(r, 0.4f, 4, 1, C_LINE);
    int lw = MeasureText(label, 16);
    DrawText(label, x + (w - lw) / 2, y + (h - 22) / 2, 16, WHITE);
    return CheckCollisionPointRec(GetMousePosition(), r) && IsMouseButtonPressed(0);
}

/* Start the live bridge and enter SEARCHING. */
static void mirror_start_live(kin_mirror_tab_t *tab) {
    if (kin_live_start(&tab->live, "/tmp/kin-kdp.sock", KIN_LIVE_BRIDGE) == 0) {
        tab->live_started = true;
        tab->live_fed_total = 0;
        tab->state = MIRROR_STATE_SEARCHING;
        tab->state_changed_at = GetTime();
        tab->reconnect_attempts = 0;
        kdp_v2_client_init(&tab->client);
        mirror_restart(tab);
    } else {
        snprintf(tab->error, sizeof(tab->error), "Couldn't start the connection helper.");
        tab->state = MIRROR_STATE_FAILED;
        tab->state_changed_at = GetTime();
    }
}

/* Stop the live bridge and return to IDLE. */
static void mirror_stop_live(kin_mirror_tab_t *tab) {
    if (tab->live_started) {
        kin_live_stop(&tab->live);
        tab->live_started = false;
    }
    tab->state = MIRROR_STATE_IDLE;
    tab->state_changed_at = GetTime();
    tab->reconnect_attempts = 0;
    tab->reconnect_at = 0.0;
}

void kin_mirror_tab_draw(kin_mirror_tab_t *tab) {
    int x = SIDE + 24, y = 32;
    DrawText("Mirror", x, y, 28, C_MAIN);
    y += 40;
    DrawText("See your KIN's screen on your Mac", x, y, 13, C_DIM);
    y += 24;

    /* ── Primary surface: state-driven hero ─────────────────────────── */
    switch (tab->state) {
    case MIRROR_STATE_IDLE: {
        DrawText("Connect your KIN", x, y, 24, C_MAIN);
        y += 34;
        draw_wrapped_text("Turn on your KIN, then tap Connect. Its screen will "
                          "appear here, and you can turn and click the wheel to "
                          "control it from your Mac.",
                          x, y, LEFT_W, 15, 4);
        y += 78;
        if (draw_action_button("Connect", x, y, 200, 44, C_BLUE)) {
            mirror_start_live(tab);
        }
        y += 56;
        DrawText("No KIN nearby? Try a demo", x, y, 13, C_BLUE);
        if (CheckCollisionPointRec(GetMousePosition(),
                                   (Rectangle){(float)x, (float)y, 220, 22}) &&
            IsMouseButtonPressed(0)) {
            tab->dev_open = true;
        }
        break;
    }
    case MIRROR_STATE_SEARCHING: {
        DrawText("Looking for your KIN…", x, y, 24, C_MAIN);
        y += 34;
        draw_wrapped_text("Make sure your KIN is powered on and nearby.", x, y, LEFT_W, 15, 3);
        y += 62;
        /* Gentle pulse: a ring that grows and fades. */
        float t = (float)(GetTime() - tab->state_changed_at);
        float r = 16.0f + fmodf(t, 1.5f) * 14.0f;
        unsigned char a = (unsigned char)(180 - (unsigned char)(fmodf(t, 1.5f) / 1.5f * 120));
        DrawCircleLines((int)(x + 26), (int)(y + 20), r,
                        (Color){C_BLUE.r, C_BLUE.g, C_BLUE.b, a});
        DrawCircleV((Vector2){(float)(x + 26), (float)(y + 20)}, 8, C_BLUE);
        y += 48;
        if (draw_action_button("Cancel", x, y, 200, 44, C_CARD)) {
            mirror_stop_live(tab);
        }
        break;
    }
    case MIRROR_STATE_CONNECTING: {
        DrawText("Found it — connecting…", x, y, 24, C_MAIN);
        y += 34;
        DrawText(tab->state_device_addr[0] ? tab->state_device_addr : AP510_BLE_DEVICE_NAME, x, y,
                 14, C_DIM);
        y += 56;
        if (draw_action_button("Cancel", x, y, 200, 44, C_CARD)) {
            mirror_stop_live(tab);
        }
        break;
    }
    case MIRROR_STATE_CONNECTED: {
        const char *pill = tab->state_uplink_ok ? "Connected" : "Connected — control off";
        Color pill_col = tab->state_uplink_ok ? C_GREEN : (Color){255, 179, 0, 255};
        DrawText(pill, x, y, 18, pill_col);
        /* Friendly signal strength. */
        const char *sig = tab->state_rssi_band == 0
                              ? "Signal: strong"
                              : tab->state_rssi_band == 1
                                    ? "Signal: ok"
                                    : tab->state_rssi_band == 2 ? "Signal: weak" : "Signal: …";
        DrawText(sig, x + MeasureText(pill, 18) + 24, y + 2, 13, C_DIM);
        y += 30;
        if (!tab->state_uplink_ok) {
            draw_wrapped_text("Your KIN is showing, but it can't receive input yet.", x, y,
                              TAB_W - SIDE - 520, 13, 2);
            y += 40;
        } else {
            draw_wrapped_text("Turn and click the wheel to control your KIN from here.",
                              x, y, TAB_W - SIDE - 520, 13, 2);
            y += 40;
        }
        if (draw_action_button("Disconnect", x, y, 200, 40, C_CARD)) {
            mirror_stop_live(tab);
        }
        break;
    }
    case MIRROR_STATE_DISCONNECTED: {
        DrawText("Your KIN disconnected", x, y, 24, C_MAIN);
        y += 34;
        draw_wrapped_text("Bring your KIN closer and try again.", x, y, LEFT_W, 15, 2);
        y += 56;
        if (draw_action_button("Try Again", x, y, 200, 44, C_BLUE)) {
            mirror_start_live(tab);
        }
        break;
    }
    case MIRROR_STATE_FAILED: {
        DrawText("We couldn't connect", x, y, 24, C_MAIN);
        y += 36;
        draw_wrapped_text("• Make sure your KIN is powered on.\n"
                          "• Bring it closer to your Mac.\n"
                          "• Check that Bluetooth is on.",
                          x, y, LEFT_W, 15, 4);
        y += 96;
        if (draw_action_button("Try Again", x, y, 200, 44, C_BLUE)) {
            mirror_start_live(tab);
        }
        /* Surface the real cause from the bridge (STATE bridge-failed: …)
         * instead of hiding it behind the generic message. */
        if (tab->error[0]) {
            y += 52;
            DrawText(tab->error, x, y, 12, C_RED);
        } else if (tab->live_started && strncmp(tab->live.diagnostics, "STATE bridge-failed", 19) == 0) {
            y += 52;
            draw_wrapped_text(tab->live.diagnostics + 19, x, y, LEFT_W, 12, 3);
        }
        break;
    }
    }

    /* ── Developer section (collapsible) ────────────────────────────── */
    /* Place it AFTER the hero content (the switch left y at its end) so a
     * tall state (FAILED bullets, CONNECTED amber note) never overlaps the
     * header. Clamp into the left column. */
    if (y < 140) {
        y = 140;
    }
    Rectangle dev_hdr = {(float)x, (float)y, LEFT_W, 26};
    DrawRectangleRounded(dev_hdr, 0.3f, 4, tab->dev_open ? C_FIELD : C_CARD);
    DrawRectangleRoundedLines(dev_hdr, 0.3f, 4, 1, C_LINE);
    DrawText(TextFormat("%s  Developer", tab->dev_open ? "▾" : "▸"), x + 10, y + 5, 13, C_MAIN);
    if (CheckCollisionPointRec(GetMousePosition(), dev_hdr) && IsMouseButtonPressed(0)) {
        tab->dev_open = !tab->dev_open;
    }
    y += 34;

    if (tab->dev_open) {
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

            if (!tab->loaded) {
                DrawText("Select a fixture to start.", x, cy + 40, 14, C_DIM);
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
        }

        if (tab->error[0]) {
            DrawText(tab->error, x, y, 12, C_RED);
        }
    }

    /* Canvas with round mask. */
    const kdp_v2_stats_t *st = kdp_v2_client_stats(&tab->client);
    Vector2 pos = {(float)(SIDE + 310), 70};
    DrawRectangle((int)pos.x - 4, (int)pos.y - 4, CANVAS_PX + 8, CANVAS_PX + 8, C_DARK);
    DrawRectangleLines((int)pos.x - 4, (int)pos.y - 4, CANVAS_PX + 8, CANVAS_PX + 8, C_LINE);
    if (tab->tex_valid) {
        DrawTextureEx(tab->tex, pos, 0, CANVAS_SCALE, WHITE);
    }

    /* Everything below the canvas (status, control surface, dev readouts)
     * clips at the tab bottom instead of overflowing into the window edge. */
    BeginScissorMode((int)pos.x - 8, (int)pos.y + CANVAS_PX, UNDER_W + 16,
                     TAB_H - ((int)pos.y + CANVAS_PX));

    /* Status under canvas — friendly on the primary surface. */
    int sx = (int)pos.x;
    int sy = (int)pos.y + (int)(240 * CANVAS_SCALE) + 14;
    if (tab->state == MIRROR_STATE_CONNECTED && tab->live_started) {
        DrawText("Live from your KIN", sx, sy, 14, C_MAIN);
    } else if (tab->loaded) {
        DrawText(tab->playing ? "Demo playback" : "Demo — paused", sx, sy, 14, C_MAIN);
    } else {
        DrawText("Your KIN's screen will appear here", sx, sy, 14, C_DIM);
    }
    sy += 24;

    /* Control surface: visible as a feature when connected; always available
     * for fiddling in the Developer section (it only sends when live). */
    Vector2 wheel_pos = {(float)sx + 200, (float)sy + 60};
    float wheel_r = 42.0f;
    if (tab->state == MIRROR_STATE_CONNECTED && tab->live_started) {
        DrawText("Control your KIN", sx, sy, 14, C_MAIN);
    } else {
        DrawText("Control (needs a connection)", sx, sy, 13, C_DIM);
    }
    sy += 22;
    DrawCircleV(wheel_pos, wheel_r, C_FIELD);
    DrawCircleLines((int)wheel_pos.x, (int)wheel_pos.y, wheel_r, C_LINE);
    DrawCircleV(wheel_pos, 10, C_BLUE);
    /*
     * One angle, one divisor. The device turns its ring by
     * 360/encoder_resolution degrees per detent (KDP_V2.md §3.8), and this
     * needle must use the SAME number or the two dials visibly disagree —
     * which is exactly what a second, different fallback here used to cause.
     * mirror_encoder_resolution() is the only source of that value.
     */
    const double deg_per_detent = 360.0 / (double)mirror_encoder_resolution(tab);
    const double ang = (double)tab->encoder_pos * deg_per_detent;
    DrawLineEx(wheel_pos,
               (Vector2){wheel_pos.x + cosf((float)(ang * 3.14159265 / 180.0)) * (wheel_r - 8),
                         wheel_pos.y + sinf((float)(ang * 3.14159265 / 180.0)) * (wheel_r - 8)},
               2.0f, C_MAIN);
    Rectangle btn = {(float)sx, (float)sy + 34, 120, 40};
    DrawRectangleRounded(btn, 0.4f, 4, tab->btn_down ? C_BLUE : C_CARD);
    DrawRectangleRoundedLines(btn, 0.4f, 4, 1, C_LINE);
    DrawText("Click", (int)btn.x + 34, (int)btn.y + 12, 13, tab->btn_down ? WHITE : C_MAIN);
    input_encoder_wheel(tab, wheel_pos, wheel_r);
    input_button(tab, btn);

    /* ── Developer-only readouts (hidden on the primary surface) ────── */
    if (tab->dev_open) {
        sy += 80;
        char status[512];
        if (tab->live_started) {
            snprintf(status, sizeof(status),
                     "live %s  |  chunks %d  |  synced %s  |  presented %llu  incomplete %llu  "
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
        draw_wrapped_text(status, sx, sy, UNDER_W, 12, 3);
        sy += 66;
        if (tab->live_started) {
            draw_wrapped_text(tab->live.diagnostics, sx, sy, UNDER_W, 12, 2);
            sy += 42;
        }

        /* Input echo readout (device INPUT_STATE, docs/KDP_V2.md §3.5). */
        uint8_t enc = 0, pressed = 0, last_seq = 0;
        int16_t pos16 = 0;
        kdp_v2_client_input_state(&tab->client, &enc, &pos16, &pressed, &last_seq);
        draw_wrapped_text(TextFormat("input echo: enc %u pos %d pressed 0x%02X last_seq %u",
                                     enc, pos16, pressed, last_seq),
                          sx, sy, UNDER_W, 12, 2);
        sy += 42;
        draw_wrapped_text(TextFormat("descriptor: encoders %u buttons %u flags 0x%02X res %u",
                                     kdp_v2_client_input_encoders(&tab->client),
                                     kdp_v2_client_input_buttons(&tab->client),
                                     kdp_v2_client_input_flags(&tab->client),
                                     kdp_v2_client_input_resolution(&tab->client)),
                          sx, sy, UNDER_W, 12, 2);
        sy += 42;
        if (tab->uplink_log[0]) {
            DrawText("uplink:", sx, sy, 12, C_DIM);
            draw_wrapped_text(tab->uplink_log, sx + 48, sy, TAB_W - sx - 48 - 24, 12, 3);
            sy += 66;
        }

        /* Button/encoder telemetry. */
        draw_wrapped_text(TextFormat("blits %llu miss %llu undec %llu rot %llu  |  res %llu crc %llu  |  "
                                     "btn %llu ack %llu retry %llu",
                                     (unsigned long long)st->blits_drawn,
                                     (unsigned long long)st->blits_missed,
                                     (unsigned long long)st->blits_undecoded,
                                     (unsigned long long)st->blits_rotated,
                                     (unsigned long long)st->resources_committed,
                                     (unsigned long long)st->resource_crc_mismatches,
                                     (unsigned long long)st->uplink_btn_sent,
                                     (unsigned long long)st->uplink_btn_acked,
                                     (unsigned long long)st->uplink_btn_retried),
                          sx, sy, UNDER_W, 12, 3);
    }

    EndScissorMode();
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
