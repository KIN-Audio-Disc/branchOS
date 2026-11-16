/* test_transport_wire.c — the transport the pips drive, and the time they show.
 *
 * CONTRACT: the browser <audio> element is the authority and the PLAYING
 * wedges are the transport. The page sends real polar taps (clock BAM +
 * radius) and the core must route them: the bottom wedge toggles, the side
 * wedges walk the catalogue/queue, and the element's seconds drive both the
 * normalised seek and the unified band time. Every claim here is executed against the
 * core (direct calls for the model, LK_EV_* through lk_tick for the wire) and,
 * for the draw, against real frames with a synthetic face.
 *
 *   tap-play-toggles      the bottom wedge (clock 32768, r 100) toggles the
 *                         transport bit through the event wire — the pip the
 *                         page now addresses is REACHABLE (it was not: the page
 *                         sent a=-1 b=0, the medallion dead zone).
 *   legacy-tap-toggles    the addressless wire (a=-1, b=0) keeps its
 *                         pre-pointer meaning on PLAYING and toggles, so a host
 *                         with no geometry still has a transport.
 *   next-advances         NEXT on release 0 advances the asset id (the
 *                         singles catalogue steps the RELEASE when the queue
 *                         cursor cannot move); PREV walks back; the ends
 *                         refuse END OF QUEUE and keep playing.
 *   media-seek-follows    lk_media_set(10, 4) derives seek 102; unknown (-1)
 *                         leaves the seek alone; clamps hold.
 *   wheel-drives-position the PLAYING wheel writes the seek AND the stored
 *                         position, so the band time moves under the finger.
 *   retrack-on-step       every entry move restarts the timeline (position 0,
 *                         total UNKNOWN) — no frame shows stale time.
 *   tab-draw              with a bound face, known vs unknown totals differ
 *                         ONLY on the 65-degree band arc (the unified time);
 *                         unbound, known vs unknown are byte-identical (no
 *                         orphan time, no unbound churn).
 *
 * Fixture: the pinned fixture pack (the pin's fixtures/catalog.seed.pack, the
 * same image the pack/weaver/BROWSE gates mount), so the asset walk needs no
 * network. Integer only, no heap, no RNG: static arenas, a static face.
 * Exit non-zero on any failure. CTest row: transport-wire. */
#include <stdio.h>
#include <string.h>

#include "gyrfalcon_color.h"
#include "leafos_core.h"
#include "leafos_core_events.h"
#include "leafos_pack.h"
#include "radial.h"

#ifndef LEAFOS_SRCDIR
#define LEAFOS_SRCDIR "."
#endif
#ifndef LEAFOS_KIN_ENGINES_DIR_BUILD
#define LEAFOS_KIN_ENGINES_DIR_BUILD LEAFOS_SRCDIR "/third_party/kin-engines"
#endif
#define PACK_PATH LEAFOS_KIN_ENGINES_DIR_BUILD "/pica/fixtures/catalog.seed.pack"

static uint8_t g_arena[LK_CORE_ARENA_BYTES];
static uint8_t g_pack[1 << 21];
static int g_failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("CHECK FAILED: %s\n", (msg));                                     \
      g_failures++;                                                            \
    } else {                                                                   \
      printf("ok: %s\n", (msg));                                               \
    }                                                                          \
  } while (0)

/* ── Wedge addresses (kestrel's table: clock BAM, 0 = 12 o'clock) ──────────
 * The same addresses the fixed host sends: bottom 32768 (play/pause + like),
 * right 16384 (next + ff), left 49152 (prev + rewind), all at radius 100 —
 * inside the wedge band (LK_MEDALLION_R 88 < 100 <= LK_RADIAL_RING_OUT 116)
 * and on each wedge's centre. int16-wrapped, exactly as the wire carries
 * them (the bridge saturates; a host with the full angle wraps). */
#define TAP_PLAY_A ((int16_t)-32768)
#define TAP_NEXT_A ((int16_t)16384)
#define TAP_PREV_A ((int16_t)-16384)
#define TAP_R 100

static void send_tap(lk_core *c, int16_t a, int16_t b) {
  lk_event e;
  e.type = (uint16_t)LK_EV_TAP;
  e.a = a;
  e.b = b;
  e.c = 0;
  lk_tick(c, &e, 1);
  /* A release step reloads its queue in lk_pack_tick; the entry-moving paths
   * document "next tick", so settle one more before reading the asset. */
  lk_tick(c, 0, 0);
}

static int32_t current_asset(lk_core *c) {
  lk_audio_desc_t d;
  memset(&d, 0xA5, sizeof(d));
  if (lk_audio_current(c, &d) != 1)
    return -1;
  return (int32_t)d.asset;
}

static lk_core *fresh(void) {
  lk_core *c;
  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  return c;
}

static int mount_fixture(lk_core *c) {
  FILE *f = fopen(PACK_PATH, "rb");
  size_t n;
  if (f == 0)
    return -1;
  n = fread(g_pack, 1, sizeof(g_pack), f);
  fclose(f);
  if (n == 0)
    return -1;
  return lk_pack_mount(c, g_pack, (uint32_t)n);
}

static void goto_playing(lk_core *c) {
  lk_event e;
  e.type = (uint16_t)LK_EV_TAP;
  e.a = 2; /* the play sector on HOME */
  e.b = 0;
  e.c = 0;
  lk_tick(c, &e, 1);
  lk_tick(c, 0, 0);
}

/* ── The synthetic face: 0-9, ':', '/', '-', space ──────────────────────────
 * The same MSDF-stub recipe as tests/test_layers.c, plus '/' (the unified
 * band time prints "X:XX/X:XX" and "X:XX/--:--"; a codepoint the face does
 * not carry emits no run, which would move the layout). */
#define LATLAS_W 128
#define LATLAS_H 128
#define LCELL 16
/* Narrower than Book, for the same reason as before: a 500 fu synthetic
 * advance would lay the 11-glyph band line far past its arc — a fixture
 * artifact, not a product overflow. 300 fu keeps every time pixel on it. */
#define LADV_FU 300
#define LBEAR_Y_FU -700

static uint8_t g_latlas[LATLAS_W * LATLAS_H * 3];
static sepia_glyph_t g_lglyphs[14];
static sepia_font_t g_lfont;

static void build_face(void) {
  int x, y, i;
  for (y = 0; y < LATLAS_H; y++) {
    for (x = 0; x < LATLAS_W; x++) {
      size_t p = ((size_t)y * LATLAS_W + (size_t)x) * 3u;
      int cx = (x & 15) * 2 + 1 - 16;
      int cy = (y & 15) * 2 + 1 - 16;
      int d2 = cx * cx + cy * cy;
      int v = 128 + (8 * 8 - d2) / 4;
      unsigned char ch;
      if (v < 0)
        v = 0;
      if (v > 255)
        v = 255;
      ch = (unsigned char)v;
      g_latlas[p + 0] = ch;
      g_latlas[p + 1] = ch;
      g_latlas[p + 2] = ch;
    }
  }
  {
    static const uint32_t cps[14] = {0x0020u, 0x002Du, 0x002Fu, 0x0030u,
                                     0x0031u, 0x0032u, 0x0033u, 0x0034u,
                                     0x0035u, 0x0036u, 0x0037u, 0x0038u,
                                     0x0039u, 0x003Au};
    for (i = 0; i < 14; i++) {
      sepia_glyph_t *g = &g_lglyphs[i];
      g->codepoint = (uint16_t)cps[i];
      g->adv_fu = LADV_FU;
      g->bear_x_fu = 0;
      g->bear_y_fu = LBEAR_Y_FU;
      g->atlas_x = (i & 7) * LCELL;
      g->atlas_y = (i >> 3) * LCELL;
      g->w_px = LCELL;
      g->h_px = LCELL;
      g->atlas_index = (uint16_t)(i + 1);
      g->flags = i == 0 ? 0u : 1u; /* the space has no ink */
      g->reserved = 0u;
    }
  }
  g_lfont.glyphs = g_lglyphs;
  g_lfont.glyph_count = 14u;
  g_lfont.kerns = 0;
  g_lfont.kern_count = 0u;
  g_lfont.upm = 1000;
  g_lfont.ascender_fu = 700;
  g_lfont.descender_fu = -200;
  g_lfont.pxrange_q8 = 128;
  g_lfont.bake_px = 32;
  g_lfont.linegap_fu = 0;
  g_lfont.reserved[0] = 0;
  g_lfont.reserved[1] = 0;
  g_lfont.reserved[2] = 0;
}

static void bind_face(lk_core *c) {
  lk_text_bind_metrics(c, &g_lfont);
  lk_text_bind_atlas(c, g_latlas, LATLAS_W, LATLAS_H);
}

int main(void) {
  lk_core *c;
  int32_t a0, a1;
  int32_t ord0, ord1;
  int n, i;

  build_face();

  /* ── tap-play-toggles: the pip is reachable through the wire ─────────── */
  c = fresh();
  CHECK(c != 0, "wire: lk_init carves the arena");
  CHECK(mount_fixture(c) == LK_PACK_OK, "wire: the fixture pack mounts");
  goto_playing(c);
  CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING, "wire: the play sector lands on PLAYING");
  CHECK(lk_playing(c) != 0, "wire: the core boots playing");
  send_tap(c, TAP_PLAY_A, TAP_R);
  CHECK(lk_playing(c) == 0, "wire: a tap at the play pip PAUSES (32768, 100)");
  send_tap(c, TAP_PLAY_A, TAP_R);
  CHECK(lk_playing(c) != 0, "wire: a second tap at the play pip RESUMES");

  /* ── legacy-tap-toggles: the addressless wire still works ────────────── */
  {
    lk_event e;
    int was;
    e.type = (uint16_t)LK_EV_TAP;
    e.a = -1;
    e.b = 0;
    e.c = 0;
    was = lk_playing(c);
    lk_tick(c, &e, 1);
    CHECK(lk_playing(c) == (was == 0 ? 1 : 0),
          "wire: legacy tap (-1, 0) on PLAYING toggles the transport");
  }

  /* ── next-advances: the side wedges walk the catalogue ───────────────── */
  a0 = current_asset(c);
  ord0 = lk_record_ordinal_current(c);
  CHECK(a0 != -1, "wire: the entry names an asset on arrival");
  send_tap(c, TAP_NEXT_A, TAP_R);
  a1 = current_asset(c);
  ord1 = lk_record_ordinal_current(c);
  CHECK(a1 != -1 && a1 != a0, "wire: NEXT advances the asset id");
  CHECK(ord1 != ord0, "wire: NEXT moves the record ordinal");
  CHECK(lk_seek(c) == 0, "wire: the new track restarts at seek 0");
  CHECK(lk_media_duration(c) == -1 && lk_media_position(c) == 0,
        "wire: the new track restarts UNKNOWN at 0:00");
  send_tap(c, TAP_PREV_A, TAP_R);
  CHECK(current_asset(c) == a0, "wire: PREV walks back to the entry asset");
  /* Walk to the catalogue's own ends: every step advances, the last refuses.
   * (lk_reason persists after a refusal, so the loops count steps — n-1
   * advances from one end to the other — instead of breaking on it.) */
  n = lk_pack_release_count(c);
  for (i = 0; i < n - 1; i++) {
    int32_t before_o = lk_record_ordinal_current(c);
    int32_t before_a = current_asset(c);
    send_tap(c, TAP_NEXT_A, TAP_R);
    CHECK(lk_record_ordinal_current(c) != before_o,
          "wire: each NEXT step moves the record");
    CHECK(current_asset(c) != -1 && current_asset(c) != before_a,
          "wire: each NEXT step advances the asset");
  }
  send_tap(c, TAP_NEXT_A, TAP_R);
  CHECK(lk_reason(c) == (int)LK_REASON_QUEUE_END,
        "wire: NEXT at the last release refuses END OF QUEUE");
  CHECK(current_asset(c) != -1, "wire: the refused NEXT keeps playing its entry");
  /* And the first release refuses backwards. */
  for (i = 0; i < n - 1; i++) {
    int32_t before_o = lk_record_ordinal_current(c);
    int32_t before_a = current_asset(c);
    send_tap(c, TAP_PREV_A, TAP_R);
    CHECK(lk_record_ordinal_current(c) != before_o,
          "wire: each PREV step moves the record");
    CHECK(current_asset(c) != -1 && current_asset(c) != before_a,
          "wire: each PREV step retreats the asset");
  }
  send_tap(c, TAP_PREV_A, TAP_R);
  CHECK(lk_reason(c) == (int)LK_REASON_QUEUE_END,
        "wire: PREV at the first release refuses END OF QUEUE");

  /* ── media-seek-follows: the normalised seek follows the element ─────── */
  c = fresh();
  CHECK(c != 0, "media: a fresh core for the clock-free path");
  CHECK(lk_media_duration(c) == -1, "media: a fresh core names no total");
  CHECK(lk_media_position(c) == 0, "media: a fresh core sits at 0:00");
  CHECK(lk_seek(c) == 0, "media: a fresh core sits at seek 0");
  lk_media_set(c, 10, 4);
  CHECK(lk_media_duration(c) == 10, "media: the duration is stored");
  CHECK(lk_media_position(c) == 4, "media: the position is stored");
  CHECK(lk_seek(c) == 102, "media: 4s of 10s derives seek 102");
  lk_media_set(c, -1, 7);
  CHECK(lk_media_duration(c) == -1, "media: -1 un-knows the total");
  CHECK(lk_media_position(c) == 7, "media: the elapsed side is still stored");
  CHECK(lk_seek(c) == 102, "media: UNKNOWN leaves a derived seek alone");
  lk_media_set(c, 0, 3);
  CHECK(lk_media_duration(c) == -1, "media: a zero duration is UNKNOWN, not 0:00");
  lk_media_set(c, 10, 99);
  CHECK(lk_media_position(c) == 10, "media: a position past the total clamps to it");
  CHECK(lk_seek(c) == 255, "media: a clamped position derives the top seek");
  lk_media_set(c, 70000, 5);
  CHECK(lk_media_duration(c) == 65534, "media: an unrepresentable duration clamps");

  /* ── wheel-drives-position: the scrub moves the display ───────────────── */
  {
    lk_event e;
    c = fresh();
    lk_media_set(c, 10, 0);
    CHECK(lk_seek(c) == 0, "wheel: the element zeroes the seek");
    lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
    e.type = (uint16_t)LK_EV_ROTATE;
    e.a = 34;
    e.b = 34;
    e.c = 0;
    lk_tick(c, &e, 1);
    CHECK(lk_seek(c) == 102, "wheel: +34 steps scrub the seek to 102");
    CHECK(lk_media_position(c) == 4, "wheel: the stored position follows the seek");
    CHECK(lk_media_duration(c) == 10, "wheel: the scrub never un-knows the total");
  }

  /* ── retrack-on-step: BROWSE entry restarts the timeline too ──────────── */
  {
    lk_event e;
    c = fresh();
    CHECK(mount_fixture(c) == LK_PACK_OK, "retrack: the fixture pack mounts");
    lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
    CHECK(lk_screen(c) == (int)LK_SCREEN_BROWSE, "retrack: the setup reaches BROWSE");
    /* Enter release 3 through the legacy cell wire, the way the page's
     * digit keys do. */
    e.type = (uint16_t)LK_EV_TAP;
    e.a = 3;
    e.b = 0;
    e.c = 0;
    lk_tick(c, &e, 1);
    lk_tick(c, 0, 0);
    CHECK(lk_screen(c) == (int)LK_SCREEN_PLAYING, "retrack: the cell tap enters PLAYING");
    lk_media_set(c, 10, 4);
    CHECK(current_asset(c) != -1, "retrack: the entered release names an asset");
    /* Step to the neighbour: the queue reloads, the timeline restarts. */
    e.a = TAP_NEXT_A;
    e.b = TAP_R;
    lk_tick(c, &e, 1);
    lk_tick(c, 0, 0);
    CHECK(current_asset(c) != -1, "retrack: the neighbour release names an asset");
    CHECK(lk_media_duration(c) == -1 && lk_media_position(c) == 0,
          "retrack: stepping releases restarts UNKNOWN at 0:00");
  }

  /* ── band-draw: the total renders on the band, and UNKNOWN is not a total ── */
  {
    static uint8_t arena_a[LK_CORE_ARENA_BYTES];
    static uint8_t arena_b[LK_CORE_ARENA_BYTES];
    lk_core *ca = lk_init(arena_a, sizeof(arena_a), &LK_PROFILE_KIN_BASE);
    lk_core *cb = lk_init(arena_b, sizeof(arena_b), &LK_PROFILE_KIN_BASE);
    const uint8_t *fa, *fb;
    int x, y, diff = 0, outside = 0, tabrect = 0;
    CHECK(ca != 0 && cb != 0, "band: twin cores for the armed-vs-known diff");
    bind_face(ca);
    bind_face(cb);
    lk_screen_request(ca, (uint8_t)LK_SCREEN_PLAYING);
    lk_screen_request(cb, (uint8_t)LK_SCREEN_PLAYING);
    lk_media_set(ca, -1, 0);
    lk_media_set(cb, 10, 0);
    lk_draw(ca);
    lk_draw(cb);
    fa = lk_frame(ca);
    fb = lk_frame(cb);
    CHECK(fa != 0 && fb != 0, "band: both twins render a frame");
    for (y = 0; y < 240; y++) {
      for (x = 0; x < 240; x++) {
        if (fa[y * 240 + x] != fb[y * 240 + x]) {
          int dx = x - 120;
          int dy = y - 120;
          int r2 = dx * dx + dy * dy;
          diff++;
          /* The unified time rides the 65-degree band arc (right quadrant,
           * mid radius): every differing pixel must sit in that arc's
           * neighbourhood, and none in the deleted tab's rect. */
          if (r2 < 85 * 85 || r2 > 120 * 120 || x < 160 || y < 20 || y > 140)
            outside++;
          if (x >= 132 && x <= 184 && y >= 203 && y <= 220)
            tabrect++;
        }
      }
    }
    CHECK(diff > 0, "band: UNKNOWN and known totals render differently");
    CHECK(outside == 0, "band: every differing pixel is on the 65-degree arc");
    CHECK(tabrect == 0, "band: the deleted tab rect inks nothing");
  }

  /* ── no-font-no-tab: unbound, the timeline moves no pixel ─────────────── */
  {
    static uint8_t arena_a[LK_CORE_ARENA_BYTES];
    static uint8_t arena_b[LK_CORE_ARENA_BYTES];
    lk_core *ca = lk_init(arena_a, sizeof(arena_a), &LK_PROFILE_KIN_BASE);
    lk_core *cb = lk_init(arena_b, sizeof(arena_b), &LK_PROFILE_KIN_BASE);
    const uint8_t *fa, *fb;
    CHECK(ca != 0 && cb != 0, "tab: twin cores for the unbound diff");
    lk_screen_request(ca, (uint8_t)LK_SCREEN_PLAYING);
    lk_screen_request(cb, (uint8_t)LK_SCREEN_PLAYING);
    lk_media_set(ca, -1, 0);
    /* POSITION 0, NOT 42, AND THAT IS THE FIXTURE, NOT THE ASSERTION. The
     * twins must differ in exactly ONE thing — whether the TOTAL is known —
     * because the whole-frame memcmp below is only an instrument for "no
     * orphan tab" while nothing else can differ. A nonzero position is no
     * longer such a thing: PLAYING declares `arc = LK_ARC_SEEK`
     * (src/screens/table.h), so `lk_media_set`'s normalised seek reaches
     * the status band's context arc and moves it (measured: the seek at 42/300
     * paints a 36/255 arc). The orphan tab is still falsifiable here — a tab
     * painting "0:00 / 5:00" is ink this comparison sees — and the block
     * above is where known-vs-unknown totals are compared inside the tab rect
     * with a position in play. */
    lk_media_set(cb, 300, 0);
    lk_draw(ca);
    lk_draw(cb);
    fa = lk_frame(ca);
    fb = lk_frame(cb);
    CHECK(fa != 0 && fb != 0, "tab: both unbound twins render a frame");
    CHECK(memcmp(fa, fb, 240u * 240u) == 0,
          "tab: unbound, known vs unknown move no pixel (no orphan tab)");
  }

  if (g_failures == 0)
    printf("transport-wire: all gates green\n");
  return g_failures == 0 ? 0 : 1;
}
