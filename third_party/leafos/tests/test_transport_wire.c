/* test_transport_wire.c — the transport the pips drive, and the time they show.
 *
 * CONTRACT: the browser <audio> element is the authority for time and the
 * transport verbs own play/pause, next/prev and scrub. Ring taps navigate;
 * the gate calls the transport verbs directly and keeps the event wire for
 * the paths that ARE navigation (back sector, browse entry, the legacy
 * addressless tap). Every claim here is executed against the core (direct
 * calls for the model, LK_EV_* through lk_tick for the wire) and, for the
 * draw, against real frames with a synthetic face.
 *
 *   tap-play-toggles      the transport toggle flips the playing bit — the
 *                         pip the page addresses is REACHABLE (it was not:
 *                         the page sent a=-1 b=0, the medallion dead zone).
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
 *   seek-take             the USER's scrub — the wheel turn and the FF/REWIND
 *                         hold — comes back exactly ONCE through
 *                         lk_seek_take, and 0xFF comes back as a seek rather
 *                         than as the "nothing pending" -1.
 *   seek-take-retrack     a track change drops a pending scrub instead of
 *                         seeking the next track with the old one's.
 *   retrack-on-step       every entry move restarts the timeline (position 0,
 *                         total UNKNOWN) — no frame shows stale time.
 *   tab-draw              with a bound face, known vs unknown totals differ
 *                         ONLY on the 65-degree band arc (the unified time);
 *                         unbound, known vs unknown are byte-identical (no
 *                         orphan time, no unbound churn).
 *   transition-table      THE MACHINE, EXECUTABLY: one row per transition —
 *                         the four toggle paths (the transport verb, the
 *                         addressless legacy tap, and the HOME ring OFF on
 *                         a transport page vs on BROWSE), the queue and
 *                         release steps with both refusals, the seek nudge and
 *                         its two clamps, the scrub window's arm and its length,
 *                         the BROWSE entry's new timeline — plus the invariant
 *                         behind all of them: a REFUSED action moves neither the
 *                         transport nor flash_ticks.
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
#include "leafos_motion.h"
#include "leafos_pack.h"
#include "playback.h"
#include "radial.h"
#include "weaver/weaver.h" /* the entry set's own API: a multi-track queue */
#include "harness.h"

#ifndef LEAFOS_SRCDIR
#define LEAFOS_SRCDIR "."
#endif
#ifndef LEAFOS_KIN_ENGINES_DIR_BUILD
#define LEAFOS_KIN_ENGINES_DIR_BUILD LEAFOS_SRCDIR "/third_party/kin-engines"
#endif
#define PACK_PATH LEAFOS_KIN_ENGINES_DIR_BUILD "/pica/fixtures/catalog.seed.pack"

static uint8_t g_arena[LK_CORE_ARENA_BYTES];
static uint8_t g_pack[1 << 21];


/* ── Transport verbs, not wedge addresses ─────────────────────────────────
 * The three constants below are just labels for the three transport verbs in
 * the transition table. No radius band maps onto them any more: the gate
 * calls lk_pb_toggle / lk_pb_step / lk_pb_scrub directly, and keeps the real
 * event wire for the paths that ARE navigation (back sector, browse entry,
 * the legacy addressless tap). */
#define TAP_PLAY_A ((int16_t)-32768)
#define TAP_NEXT_A ((int16_t)16384)
#define TAP_PREV_A ((int16_t)-16384)
#define TAP_R 100

static void toggle_verb(lk_core *c) {
  lk_pb_toggle(c);
  c->flash_ticks = LK_FLASH_TICKS;
}
static void scrub_verb(lk_core *c, int dir) {
  lk_pb_scrub(c, dir);
  c->param_ticks = LK_PARAM_TICKS;
  c->flash_ticks = LK_FLASH_TICKS;
}
/* a/b are retained as verb labels so the transition table stays readable. */
static void send_row(lk_core *c, uint16_t ev, int16_t a, int16_t b) {
  int verb = 1;
  if (ev == (uint16_t)LK_EV_TAP && b == TAP_R) {
    if (a == TAP_PLAY_A) toggle_verb(c);
    else if (a == TAP_NEXT_A) (void)lk_pb_step(c, 1);
    else if (a == TAP_PREV_A) (void)lk_pb_step(c, -1);
    else {
      lk_event e;
      verb = 0;
      e.type = ev; e.a = a; e.b = b; e.c = 0;
      lk_tick(c, &e, 1); /* the back sector is navigation */
    }
  } else if (ev == (uint16_t)LK_EV_LONGPRESS && b == TAP_R) {
    scrub_verb(c, a == TAP_NEXT_A ? 1 : -1);
  } else {
    lk_event e;
    verb = 0;
    e.type = ev; e.a = a; e.b = b; e.c = 0;
    lk_tick(c, &e, 1);
  }
  /* A release step reloads its queue in lk_pack_tick; the entry-moving paths
   * document "next tick", so settle before reading the asset. A verb path
   * consumes no event tick, so it settles the table's two ticks explicitly. */
  lk_tick(c, 0, 0);
  if (verb)
    lk_tick(c, 0, 0);
}
static void send_tap(lk_core *c, int16_t a, int16_t b) {
  send_row(c, (uint16_t)LK_EV_TAP, a, b);
}

static int32_t current_asset(lk_core *c) {
  lk_audio_desc_t d;
  memset(&d, 0xA5, sizeof(d));
  if (lk_audio_current(c, &d) != 1)
    return -1;
  return (int32_t)d.asset;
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

/* ── transition-table: the transport machine, one row per transition ───────
 *
 * src/playback.c is the ONE writer of the transport's four facts — the playing
 * byte, the queue cursor, the media timeline and the scrub window — and
 * src/input.c routes ring gestures to navigation only. `rows[]` below
 * states that machine executably: a NAME, the scene it is sent from, the event,
 * and what must be true afterwards, so adding a transition is one line and a red
 * run names the transition instead of a number.
 *
 * THREE COLUMNS ARE THE CONTRACT, not decoration:
 *   seek   the wheel's number (0..LK_SEEK_MAX). The element's seconds are the
 *          authority and derive it; a FF/REWIND hold moves the number and
 *          leaves the stored position alone (playback.c lk_pb_scrub).
 *   scrub  `scrub_ticks` remaining, cross-checked through lk_playing_scrub. A
 *          row reads the window's LITERAL 60 less the driver's own ticks — the
 *          constant here, not LK_PLAYING_SCRUB_TICKS, so shortening the window
 *          fails a row instead of moving both sides of the comparison. The
 *          driver spends two: one to apply the event, one for a release step to
 *          reload its queue.
 *   flash  the activation ring: LK_FLASH_TICKS less those same two ticks when the
 *          action LANDED, and 0 when it must not look like it happened — a
 *          refusal, and the ring-off dev path, which playback.h hands to the
 *          CALLER with no flash while every other toggle arms one.
 *
 * THE INVARIANT behind every row whose `reason` is not NONE: a REFUSED action
 * moves NOTHING — not the transport bit, the seek, the window, the queue entry or
 * flash_ticks. A lit ring after a failed action is a documented lie (leafos_core.h,
 * the refusal contract), so it is asserted against the whole before/after
 * snapshot and a refusal that touches one field fails under its own name.
 */
#define TR_ROW_TICKS 2 /* the driver's own ticks — see `scrub` above */

typedef enum {
  TR_PLAYING,          /* mounted, PLAYING, playing, every transient drained */
  TR_PLAYING_PAUSED,   /* the same, transport paused by the play pip */
  TR_PLAYING_MEDIA,    /* ... with the element at 4 s of 10 (seek 102) */
  TR_PLAYING_SEEK_50,  /* ... seek 50, no timeline */
  TR_PLAYING_SEEK_250, /* ... seek 250: one FF step past the top */
  TR_PLAYING_MULTI,    /* a second track appended: the QUEUE cursor can move */
  TR_PLAYING_LAST,     /* parked on the catalogue's last release, seek 102 */
  TR_PLAYING_SCRUB,    /* a FF hold's window, still live */
  TR_PLAYING_EMPTY,    /* PLAYING with no pack mounted at all */
  TR_PLAYING_RING_OFF, /* the dev path: HOME ring OFF, still on PLAYING */
  TR_BROWSE_MEDIA,     /* BROWSE with a live timeline to restart */
  TR_BROWSE_RING_OFF   /* BROWSE with the HOME ring OFF: no transport */
} tr_scene;

typedef struct {
  const char *name; /* the transition, named: every failing row prints it */
  tr_scene scene;
  uint16_t ev; /* LK_EV_*; a/b label a verb or a real navigation event */
  int16_t a;   /* the event's own fields: clock BAM + radius px */
  int16_t b;
  int screen; /* expected lk_screen() */
  int playing; /* expected lk_playing() */
  int seek;    /* expected lk_seek() */
  int scrub;   /* expected c->scrub_ticks */
  int dur;     /* expected lk_media_duration() */
  int pos;     /* expected lk_media_position() */
  int entry;   /* 1 = the (release, track) entry must MOVE, 0 = must not */
  int reason;  /* expected lk_reason() */
  int flash;   /* 1 = the activation ring is lit, 0 = it stays dark */
} transition_row;

static char g_row_msg[192];
static int g_scene_ok = 0;

/* Labels a CHECK with the row it belongs to; reads `row` from the enclosing
 * loop, so a red run says WHICH transition broke. */
#define ROW_CHECK(cond, what)                                                  \
  do {                                                                         \
    snprintf(g_row_msg, sizeof(g_row_msg), "%s — %s", row->name, (what));      \
    CHECK((cond), "%s", g_row_msg);                                                  \
  } while (0)

static void settle(lk_core *c) {
  int i;
  for (i = 0; i < 2 * (int)LK_FLASH_TICKS; i++)
    lk_tick(c, 0, 0);
}

/* The scene a row is sent from. Built FRESH per row, so no row can lean on the
 * one above it, and every builder ends quiet (flash 0, no refusal) — which is
 * what lets `flash` and `reason` be absolute numbers in the table. */
static lk_core *build_scene(tr_scene s) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0);
  int i, n;
  g_scene_ok = 0;
  if (c == 0)
    return 0;
  if (s == TR_PLAYING_EMPTY) {
    /* No pack at all: the transport screen exists, nothing is on it. */
    lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
  } else {
    if (mount_fixture(c) != LK_PACK_OK)
      return 0;
    if (s == TR_BROWSE_MEDIA || s == TR_BROWSE_RING_OFF) {
      lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
    } else {
      goto_playing(c);
      if (lk_screen(c) != (int)LK_SCREEN_PLAYING)
        return 0;
    }
  }
  switch (s) {
  case TR_PLAYING_MEDIA:
  case TR_BROWSE_MEDIA:
    lk_media_set(c, 10, 4); /* seek 102: a live timeline to restart or scrub */
    break;
  case TR_PLAYING_SEEK_50:
    lk_seek_set(c, 50);
    break;
  case TR_PLAYING_SEEK_250:
    lk_seek_set(c, 250);
    break;
  case TR_PLAYING_MULTI: {
    /* THE FIXTURE HOLDS ONE SONG PER RELEASE, so the queue cursor cannot move
     * inside a release unless a second track is appended through the queue's
     * own API; the entry the cursor sits on stays the catalog's real one. */
    struct weaver_queue *q = lk_transport_queue(c);
    int32_t rel = lk_queue_release(c);
    if (q == 0 || rel <= 0 || weaver_append(q, (uint32_t)rel, 2u) != WEAVER_OK)
      return 0;
    lk_media_set(c, 10, 4);
    break;
  }
  case TR_PLAYING_LAST:
    /* Walk to the catalogue's own end through the wire, then give it a live
     * timeline so the next step's restart is measurable. */
    n = (int)lk_pack_release_count(c);
    if (n < 2)
      return 0;
    for (i = 0; i < n - 1; i++)
      send_tap(c, TAP_NEXT_A, TAP_R);
    if (lk_browse_cursor(&c->browse) != (int32_t)(n - 1))
      return 0;
    lk_media_set(c, 10, 4);
    break;
  case TR_PLAYING_SCRUB:
    /* The window the BACK row must kill has to be LIVE, or that row would
     * prove nothing: one FF verb, through playback.c's own scrub door. */
    scrub_verb(c, 1);
    if (lk_playing_scrub(c) != 1)
      return 0;
    break;
  case TR_PLAYING_PAUSED:
    send_tap(c, TAP_PLAY_A, TAP_R);
    break;
  default:
    break;
  }
  /* The dev escape hatch, set AFTER the arrival: with the ring off a legacy tap
   * on HOME could not reach the transport at all (LK_REASON_NO_RING). */
  if (s == TR_PLAYING_RING_OFF || s == TR_BROWSE_RING_OFF)
    lk_menu_polar_set(c, 0);
  settle(c);
  /* A scene that starts dirty would make its row's absolutes lie. */
  if (c->flash_ticks != 0u || lk_reason(c) != (int)LK_REASON_NONE)
    return 0;
  g_scene_ok = 1;
  return c;
}

int main(void) {
  lk_core *c;
  int32_t a0, a1;
  int32_t ord0, ord1;
  int n, i;
  lk_test_print_ok = 1;

  build_face();

  /* ── tap-play-toggles: the pip is reachable through the wire ─────────── */
  c = fresh(g_arena, sizeof(g_arena), 0);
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

  /* ── next-advances: the transport walks the catalogue ───────────────── */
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
  c = fresh(g_arena, sizeof(g_arena), 0);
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
    c = fresh(g_arena, sizeof(g_arena), 0);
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

  /* ── seek-take: the USER's scrub reaches the host ──────────────────────
   * The defect this closes: the wheel's seek branch and the FF/REWIND hold
   * moved `seek` and the tab followed, but nothing told the page that the
   * USER moved it, so `<audio>.currentTime` could only follow by polling and
   * diffing. `lk_seek_take` is that other direction, read-and-clear. -1 is
   * the "nothing pending" answer because a seek is never negative — 0xFF
   * itself is a LEGAL seek (LK_SEEK_MAX is 255) and must survive. */
  {
    lk_event e;
    c = fresh(g_arena, sizeof(g_arena), 0);
    lk_media_set(c, 10, 0);
    lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
    CHECK(lk_seek_take(c) == -1, "take: a fresh core has nothing pending");
    lk_seek_set(c, 40);
    CHECK(lk_seek_take(c) == -1, "take: the host's own lk_seek_set arms nothing");
    lk_seek_set(c, 0);
    e.type = (uint16_t)LK_EV_ROTATE;
    e.a = 34;
    e.b = 34;
    e.c = 0;
    lk_tick(c, &e, 1);
    CHECK(lk_seek(c) == 102, "take: the wheel scrubs the seek to 102");
    CHECK(lk_seek_take(c) == 102, "take: the wheel's scrub comes back exactly once");
    CHECK(lk_seek_take(c) == -1, "take: the second take reports nothing pending");
    CHECK(lk_seek(c) == 102, "take: taking the fact does not move the seek");
    /* The top of the range is a SEEK, not the sentinel: a turn that saturates
     * must answer 255, never -1. */
    e.a = 200;
    e.b = 200;
    lk_tick(c, &e, 1);
    CHECK(lk_seek(c) == LK_SEEK_MAX, "take: a saturated turn tops out at 255");
    CHECK(lk_seek_take(c) == LK_SEEK_MAX,
          "take: 0xFF comes back as a seek, not as nothing pending");
    CHECK(lk_seek_take(c) == -1, "take: and 0xFF is consumed exactly once too");
    /* FF: the scrub verb moves the number and arms the pending take. */
    lk_seek_set(c, 0);
    CHECK(lk_seek_take(c) == -1, "take: the host's reset arms nothing either");
    scrub_verb(c, 1);
    CHECK(lk_seek(c) > 0, "take: a fast-forward hold scrubs the seek");
    CHECK(lk_seek_take(c) == lk_seek(c),
          "take: the ff hold's scrub comes back exactly once");
    CHECK(lk_seek_take(c) == -1, "take: the ff hold is taken once, not twice");
    /* REWIND is the other direction and the same fact, and seek 0 is a VALUE:
     * the sentinel is -1, so the bottom of the range is not "nothing". */
    scrub_verb(c, -1);
    CHECK(lk_seek(c) == 0, "take: the rewind hold walks the seek back to 0");
    CHECK(lk_seek_take(c) == 0,
          "take: seek 0 comes back as a value, not as nothing pending");
    CHECK(lk_seek_take(c) == -1, "take: the rewind hold is taken once");
  }

  /* ── seek-jump: the accepted FF/REWIND verb moves BOTH the tab and the
   * cursor. The cursor lands on the new seeked Q16 position with no sampler;
   * out-of-range and unknown-duration writes are inert. This is the wire's
   * half of the contract the motion gate measures directly. */
  {
    lk_motion_slot_view view;
    uint16_t gen;
    lk_media_set(c, 100, 0);
    gen = lk_motion_cursor_reset_generation(c);
    lk_seek_set(c, 75);
    CHECK(lk_media_position(c) == 29, "seek 75 of 100 moves the tab to 29 s");
    CHECK(lk_motion_cursor_reset_generation(c) == (uint16_t)(gen + 1u),
          "the accepted seek bumps the generation once");
    CHECK(lk_motion_view(c, 0, &view) == 0 && view.value_q16 == 104 * 65536 &&
              view.to_q16 == 104 * 65536 && view.active == 0u &&
              view.duration_ticks == 0u &&
              view.kind == (uint8_t)LK_MOTION_KIND_NONE,
          "29/100 -> 104 degrees, written instantly, no curve");
    CHECK((lk_motion_active_mask(c) & 1u) == 0u, "the seek leaves slot 0 idle");
    gen = lk_motion_cursor_reset_generation(c);
    lk_seek_set(c, -1);
    lk_seek_set(c, 256);
    lk_pb_retrack(c);
    lk_seek_set(c, 50);
    CHECK(lk_motion_cursor_reset_generation(c) == gen &&
              lk_motion_value(c, 0) == 104 * 65536,
          "refused, out-of-range and unknown-duration seeks change nothing");
  }

  /* ── seek-take-retrack: a new track drops the old track's scrub ───────── */
  {
    lk_event e;
    c = fresh(g_arena, sizeof(g_arena), 0);
    CHECK(mount_fixture(c) == LK_PACK_OK, "take: the fixture pack mounts for the retrack case");
    goto_playing(c);
    lk_media_set(c, 10, 0);
    e.type = (uint16_t)LK_EV_ROTATE;
    e.a = 34;
    e.b = 34;
    e.c = 0;
    lk_tick(c, &e, 1);
    CHECK(lk_seek_take(c) == 102, "take: a scrub on the first track is pending");
    lk_tick(c, &e, 1); /* arm a second, unconsumed scrub */
    send_tap(c, TAP_NEXT_A, TAP_R);
    CHECK(lk_seek_take(c) == -1,
          "take: stepping to the next track drops the pending scrub");
  }

  /* ── retrack-on-step: BROWSE entry restarts the timeline too ──────────── */
  {
    lk_event e;
    c = fresh(g_arena, sizeof(g_arena), 0);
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
    send_tap(c, TAP_NEXT_A, TAP_R);
    CHECK(current_asset(c) != -1, "retrack: the neighbour release names an asset");
    CHECK(lk_media_duration(c) == -1 && lk_media_position(c) == 0,
          "retrack: stepping releases restarts UNKNOWN at 0:00");
  }

  /* ── band facts: UNKNOWN is a sentinel, not an invented total ──────────
   * The pixel half of this gate (65-degree arc and deleted tab rect) belonged
   * to the retired C PLAYING layout and is retired with a reason in
   * tests/README.md. The surviving claim is the media fact itself. */
  {
    static uint8_t arena_a[LK_CORE_ARENA_BYTES];
    lk_core *ca = lk_init(arena_a, sizeof(arena_a), &LK_PROFILE_KIN_BASE);
    CHECK(ca != 0, "band: a core for the UNKNOWN sentinel");
    lk_media_set(ca, -1, 0);
    CHECK(lk_media_duration(ca) == -1, "band: UNKNOWN stays a sentinel");
    lk_media_set(ca, 10, 0);
    CHECK(lk_media_duration(ca) == 10, "band: a known total reads back");
  }

  /* ── transition-table: the machine, one row per transition ────────────────
   * Where the blocks above walk ONE path with a story, these rows are the
   * table: every transition states its own before and after. */
  {
    static const transition_row rows[] = {
        /* ── the four transport-toggle paths ────────────────────────────────
         * These rows pin both DIRECTIONS of the one toggle. The a/b fields
         * label verbs for the driver; a=0 with b=TAP_R is the real back ring
         * sector and a=-1 with b=0 is the legacy addressless wire.
         * a = -32768 (toggle), 16384 (next/FF), -16384 (prev/rewind). */
        {"transport-toggle-pauses", TR_PLAYING, LK_EV_TAP, TAP_PLAY_A,
         TAP_R, LK_SCREEN_PLAYING, 0, 0, 0, -1, 0, 0, LK_REASON_NONE, 1},
        {"pointer-tap-on-the-play-pip-resumes", TR_PLAYING_PAUSED, LK_EV_TAP,
         TAP_PLAY_A, TAP_R, LK_SCREEN_PLAYING, 1, 0, 0, -1, 0, 0,
         LK_REASON_NONE, 1},
        {"legacy-addressless-tap-toggles", TR_PLAYING, LK_EV_TAP, -1, 0,
         LK_SCREEN_PLAYING, 0, 0, 0, -1, 0, 0, LK_REASON_NONE, 1},
        /* The dev path: no ring, so the tap is the transport and nothing else —
         * and it arms NO flash (playback.h: the caller owns the flash). */
        {"ring-off-tap-on-the-transport-page-toggles-dark", TR_PLAYING_RING_OFF,
         LK_EV_TAP, 0, 0, LK_SCREEN_PLAYING, 0, 0, 0, -1, 0, 0,
         LK_REASON_NONE, 0},
        {"ring-off-tap-on-browse-refuses", TR_BROWSE_RING_OFF,
         LK_EV_TAP, 0, 0, LK_SCREEN_BROWSE, 1, 0, 0, -1, 0, 0,
         LK_REASON_NO_RING, 0},
        /* ── NEXT / PREV: the queue cursor, then the release ───────────────── */
        {"next-moves-the-queue-cursor", TR_PLAYING_MULTI, LK_EV_TAP,
         TAP_NEXT_A, TAP_R, LK_SCREEN_PLAYING, 1, 0, 0, -1, 0, 1,
         LK_REASON_NONE, 1},
        {"next-steps-the-release-when-the-cursor-cannot-move", TR_PLAYING_MEDIA,
         LK_EV_TAP, TAP_NEXT_A, TAP_R, LK_SCREEN_PLAYING, 1, 0, 0, -1, 0, 1,
         LK_REASON_NONE, 1},
        {"prev-steps-the-release-back", TR_PLAYING_LAST, LK_EV_TAP, TAP_PREV_A,
         TAP_R, LK_SCREEN_PLAYING, 1, 0, 0, -1, 0, 1, LK_REASON_NONE, 1},
        {"prev-at-the-first-release-refuses", TR_PLAYING_MEDIA, LK_EV_TAP,
         TAP_PREV_A, TAP_R, LK_SCREEN_PLAYING, 1, 102, 0, 10, 4, 0,
         LK_REASON_QUEUE_END, 0},
        {"next-at-the-last-release-refuses", TR_PLAYING_LAST, LK_EV_TAP,
         TAP_NEXT_A, TAP_R, LK_SCREEN_PLAYING, 1, 102, 0, 10, 4, 0,
         LK_REASON_QUEUE_END, 0},
        {"next-with-no-pack-mounted-refuses", TR_PLAYING_EMPTY, LK_EV_TAP,
         TAP_NEXT_A, TAP_R, LK_SCREEN_PLAYING, 1, 0, 0, -1, 0, 0,
         LK_REASON_EMPTY_CRATE, 0},
        /* ── FF / REWIND holds: the seek, its clamps, the window ───────────── */
        {"ff-hold-nudges-the-seek-and-arms-the-window", TR_PLAYING,
         LK_EV_LONGPRESS, TAP_NEXT_A, TAP_R, LK_SCREEN_PLAYING, 1, 32,
         60 - TR_ROW_TICKS, -1, 0, 0, LK_REASON_NONE, 1},
        {"ff-hold-clamps-at-the-seek-top", TR_PLAYING_SEEK_250,
         LK_EV_LONGPRESS, TAP_NEXT_A, TAP_R, LK_SCREEN_PLAYING, 1, LK_SEEK_MAX,
         60 - TR_ROW_TICKS, -1, 0, 0, LK_REASON_NONE, 1},
        {"rewind-hold-clamps-at-the-seek-bottom", TR_PLAYING, LK_EV_LONGPRESS,
         TAP_PREV_A, TAP_R, LK_SCREEN_PLAYING, 1, 0, 60 - TR_ROW_TICKS, -1, 0, 0,
         LK_REASON_NONE, 1},
        {"rewind-hold-nudges-the-seek-back", TR_PLAYING_SEEK_50,
         LK_EV_LONGPRESS, TAP_PREV_A, TAP_R, LK_SCREEN_PLAYING, 1,
         50 - 32, 60 - TR_ROW_TICKS, -1, 0, 0, LK_REASON_NONE, 1},
        /* The hold moves the NUMBER; the element answers on its next
         * lk_media_set, so the position must still read the old 4 s. */
        {"ff-hold-does-not-re-derive-the-position", TR_PLAYING_MEDIA,
         LK_EV_LONGPRESS, TAP_NEXT_A, TAP_R, LK_SCREEN_PLAYING, 1,
         102 + 32, 60 - TR_ROW_TICKS, 10, 4, 0, LK_REASON_NONE, 1},
        /* ── the entry step from BROWSE, and the window a tap kills ───────── */
        /* A new release is a new timeline AND a new position: lk_pb_retrack
         * zeroes both, so a seek left over from the release the user left
         * cannot open the new one already scrubbed. */
        {"browse-entry-restarts-the-timeline-and-the-seek", TR_BROWSE_MEDIA,
         LK_EV_TAP, 0, 0, LK_SCREEN_PLAYING, 1, 0, 0, -1, 0, 0,
         LK_REASON_NONE, 1},
        /* The back RING sector still clears a live scrub window on the way
         * out: the POP link owns that write in sector_link, not a gesture band. */
        {"back-sector-leaves-playing-and-kills-the-window", TR_PLAYING_SCRUB,
         LK_EV_TAP, 0, TAP_R, LK_SCREEN_HOME, 1, 32, 0, -1, 0,
         0, LK_REASON_NONE, 1},
    };
    int r;

    /* The window's LENGTH, pinned once: the verb arms it at 60
     * (playback.c lk_pb_scrub) and only the tick counts it down, so every armed
     * row above reads that literal less the driver's two ticks. */
    c = build_scene(TR_PLAYING);
    if (c == 0) {
      CHECK(0, "table: the FF scene must build");
    } else {
      scrub_verb(c, 1);
      CHECK(1, "table: the FF verb lands");
    }
    CHECK(c != 0 && (int)c->scrub_ticks == 60,
          "table: a FF hold arms the window at its FULL length");

    for (r = 0; r < (int)(sizeof(rows) / sizeof(rows[0])); r++) {
      const transition_row *row = &rows[r];
      int32_t w_rel, w_trk, w_asset;
      int w_screen, w_playing, w_seek, w_scrub, w_count;
      uint16_t w_flash;

      c = build_scene(row->scene);
      if (g_scene_ok == 0 || c == 0) {
        snprintf(g_row_msg, sizeof(g_row_msg), "%s — the scene must build",
                 row->name);
        CHECK(0, "%s", g_row_msg);
        continue;
      }
      w_rel = lk_queue_release(c);
      w_trk = lk_queue_track(c);
      w_asset = current_asset(c);
      w_screen = lk_screen(c);
      w_playing = lk_playing(c);
      w_seek = lk_seek(c);
      w_scrub = (int)c->scrub_ticks;
      w_count = lk_queue_count(c);
      w_flash = c->flash_ticks;

      send_row(c, row->ev, row->a, row->b);

      ROW_CHECK(lk_screen(c) == row->screen, "the row lands on its screen");
      ROW_CHECK(lk_playing(c) == row->playing,
                "the transport bit is the row's");
      ROW_CHECK(lk_seek(c) == row->seek, "the seek is the row's");
      ROW_CHECK((int)c->scrub_ticks == row->scrub,
                "the scrub window is the row's");
      ROW_CHECK(lk_playing_scrub(c) == (row->scrub > 0 ? 1 : 0),
                "lk_playing_scrub reads that window back");
      ROW_CHECK(lk_media_duration(c) == row->dur,
                "the timeline's total is the row's");
      ROW_CHECK(lk_media_position(c) == row->pos,
                "the timeline's position is the row's");
      ROW_CHECK(lk_reason(c) == row->reason,
                "the refusal is the row's (a landing names none)");
      ROW_CHECK((int)c->flash_ticks ==
                    (row->flash != 0 ? (int)LK_FLASH_TICKS - TR_ROW_TICKS : 0),
                "the activation ring is lit exactly where the row says");
      if (row->entry != 0)
        ROW_CHECK(lk_queue_release(c) != w_rel || lk_queue_track(c) != w_trk,
                  "the entry MOVED");
      else
        ROW_CHECK(lk_queue_release(c) == w_rel && lk_queue_track(c) == w_trk,
                  "the entry did NOT move");
      if (row->reason != (int)LK_REASON_NONE)
        ROW_CHECK(lk_screen(c) == w_screen && lk_playing(c) == w_playing &&
                      lk_seek(c) == w_seek && (int)c->scrub_ticks == w_scrub &&
                      lk_queue_count(c) == w_count &&
                      current_asset(c) == w_asset && c->flash_ticks == w_flash,
                  "a REFUSED action moves NOTHING (no lit ring, no moved entry)");
    }
  }

  if (lk_test_failures == 0)
    printf("transport-wire: all gates green\n");
  return lk_test_failures == 0 ? 0 : 1;
}
