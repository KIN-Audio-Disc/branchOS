/* input.c — the event sink (LEAFOS S2): rotation, TAP and LONGPRESS are LIVE.
 *
 * Single navigation source: kestrel. There is NO leafos sector-angle table
 * and NO quadrant-angle logic in this file (deleted: lk_playing_quadrant,
 * the crate-sector helper, the bezel back-hit): a pointer is a clock-frame
 * angle plus a radius, the radius classifies the ZONE from the style radii
 * (medallion / wedges / ring — the classification kestrel leaves to the
 * caller that owns the pixels), and kestrel_resolve names the action.
 * BROWSE is the one exception, and it is not an angle table either: the
 * grid cell is pure cell geometry (lk_browse_cell_at).
 *
 * ROTATE deltas AND absolute wheel samples accumulate into motion.pos_steps
 * as the HID odometer; on BROWSE the same grid steps move the browse cursor,
 * and the wheel moves the context parameter elsewhere (volume on HOME, seek
 * on PLAYING — docs/INTERACTION.md §2). TAP is absolute (sector / cell /
 * wedge under the finger, immediate activation). LONGPRESS is the HOLD side
 * of the wedge on the transport screens. Back is the back SECTOR (12
 * o'clock, KESTREL_LINK_POP), never a gesture. SWIPE is still a documented
 * stub, and v0.12.5 kept it that way deliberately: BROWSE's rows became
 * reachable by the WHEEL instead (one detent = one linear cell,
 * lk_browse_step), which needs no new event and fixes the website's wheel by
 * the same change — GROUNDWORK §10 candidate 1. The seam still lives in the
 * host shim (host/sim_input.h, O7), so a seam crossing stays a plain integer
 * addition for LK_EV_ROTATE.
 * LK_EV_WHEEL_POS is the deliberate exception: the IQS7222A reports an
 * absolute slider position, so the seam is circumnavigated by
 * nautilus/nt_wheel (src/wheel.c), not by the host.
 */
#include "leafos_core.h"

#include "leafos_user.h" /* LK_USER_OK and the statuses the row verbs return */

#include "kestrel/kestrel.h"
#include "views.h"

#include "radial.h" /* zone radii only (no angle table is read from here) */

/* WHAT A SCREEN DECLARES (docs/SCREEN.md, 'the interface, one struct'):
 * caps/arc/param, written as the row of src/screens/table.h and read
 * through the named readers in src/screens/layout.h. This file asks those
 * questions instead of switching on c->screen — the switch is where "which
 * screen is this" and "what can this screen do" were conflated. */
#include "layout.h"

#include "leafos_math.h" /* lk_clamp, lk_q16_mul: the kit, not a local copy */

/* Shared with src/wheel.c: the context-parameter switch, minus the odometer.
 * Not in the public header — it is not a host-facing verb; the two callers are
 * the event sink and the wheel sampler. */
void lk_apply_param(lk_core *c, int32_t steps);

/* The media pack writer (defined below with the media accessors): the wheel's
 * PLAYING branch stores the scrubbed position, so it needs the declaration
 * before the switch. */
static void media_store(lk_core *c, uint32_t dur_raw, uint32_t pos_raw);

/* Defined below with the tap/hold verbs: the volume/seek branches of
 * lk_apply_param stamp it, so it needs the declaration before the switch. */
static void scrim_touch(lk_core *c);

/* The one rotation path: a signed step count reaching the odometer, and the
 * live polar reference mirroring nautilus/nt_polar_push. Both LK_EV_ROTATE and
 * the wheel's emitted steps go through THIS function, so a host can never get
 * two slightly different rotation behaviours depending on which input it used.
 */
/* ROTATION IS THE CONTEXT'S PARAMETER, NOT THE SELECTION (v0.12.0).
 *
 * Owner directive 2026-11-01: "I want to be able to tap the ring and rotating
 * it is just for actions like volume / seek etc." Two axes, split by KIND —
 * the ring is DISCRETE (tap a sector, absolute, immediate) and the wheel is
 * CONTINUOUS (the one number the current screen is about).
 *
 * THE MAPPING BELOW IS DECLARED IN src/screens/table.h (`param`) AND READ
 * FROM THERE (lk_screen_wheel_* in src/screens/layout.h); this table is the
 * prose for it, not a second authority. Adding a screen that claims a wheel is
 * a row in that file.
 *
 *     screen    the wheel drives
 *     HOME      volume
 *     BROWSE    the cursor — a grid walk, which IS selection, because a
 *               cursor grid is a list with a window; nothing here invents a
 *               second cursor (the cursor IS crate.selected, save.c). The
 *               walk is LINEAR and CLAMPED (lk_browse_step, v0.12.5): one
 *               detent is one cell in row-major order, stopped at the last
 *               item. See the BROWSE branch below for the defect that fixed.
 *     PLAYING   seek
 *
 * Step gains are deliberately coarse: one grid step is 1/96 of a turn, so a full
 * turn is 96 steps. Volume and seek span 255, so `steps * 3` makes a turn about
 * 1.14x the range — an eager but not twitchy sweep, and it clamps rather than
 * wrapping (a volume that wraps from full to silent is a bug, not a feature).
 *
 * `motion.pos_steps` keeps its job as the verbatim HID odometer, so every step is
 * still audited no matter what it drove.
 *
 * T2 MOTION TOKENS: the lingers this file stamps live in leafos_core.h, where
 * the style table's motion tokens are adopted only where they are identical by
 * construction (scrim fade 180 → LK_SCRIM_IDLE_TICKS, stamped via scrim_touch;
 * scrub 60 stays its own home — it only coincides with COVER_ROTATE_TICKS).
 * The rest are REFUSALS, not adoptions: flash 6 vs style 12, param 30 vs
 * style 45, hold-recency 6 vs style hold 30 (different concepts, different
 * numbers — adopting would change frames). Repeat 15 and scrim-ramp 12 have
 * no core counterpart; the cover step's true consumer (draw.c) is out of
 * scope. tests/style-allowlist.json pins what remains. */
#define LK_ROT_GAIN 3 /* detent gain, not the style slot count it coincides with (3) */

/* The context switch itself, WITHOUT the odometer: both rotation entry points
 * need it (LK_EV_ROTATE, and the steps nautilus emits from the physical wheel),
 * and only one of them owns `motion.pos_steps`. Keeping the split here is what
 * lets a wheel sample drive the parameter without double-counting the odometer
 * the wheel path already updated (src/wheel.c:211). */
void lk_apply_param(lk_core *c, int32_t steps) {
  if (c == 0 || steps == 0)
    return;

  /* WHICH PARAMETER THE WHEEL DRIVES IS THE PAGE'S OWN ANSWER (`param` in
   * the row of src/screens/table.h), not a switch on the screen id: HOME
   * declares LK_PARAM_VOLUME, PLAYING LK_PARAM_SEEK, BROWSE and the two lists
   * LK_PARAM_CURSOR, SETTINGS LK_PARAM_NONE. A seventh screen claims a wheel
   * by declaring one, and this function never learns its name. */
  if (lk_screen_wheel_volume(c)) {
    /* int64 on the product: steps is a signed grid count that a fast wheel can
     * make large, and the clamp must see the true sum. */
    int64_t v = (int64_t)c->volume + (int64_t)steps * LK_ROT_GAIN;
    c->volume = lk_clamp((int32_t)v, 0, 255);
    /* The wheel overlay fades ONLY here and in the seek branch below:
     * wheel activity changing a continuous parameter. A cursor walk
     * (BROWSE) and every tap/hold stamp nothing -- see scrim_touch. */
    scrim_touch(c);
    return;
  }

  /* A CURSOR THAT IS NOT A LIST IS THE GRID: LK_CAP_LIST says the cursor is a
   * ROW (the two list screens), and its absence on a LK_PARAM_CURSOR row is
   * the cell grid. Still no screen id — the row's own declaration answers it. */
  if (lk_screen_wheel_cursor(c) && !lk_screen_steps_rows(c)) {
    /* THE GRID WALK IS LINEAR AND BOUNDED (v0.12.5). The grid walk IS the
     * selection (save.c: the cursor persists in place of crate.selected), and
     * one detent is ONE CELL in row-major order — the rule the list screens
     * below already keep, and the rule that makes the grid a list with a
     * window instead of a three-cell ring.
     *
     * WHAT WAS WRONG: this call was `lk_browse_move(&c->browse, steps, 0)`,
     * the two-axis model driven on one axis. `lk_browse_move` wraps inside
     * LK_BROWSE_COLS, so twelve +1 detents measured 1,2,0,1,2,0,1,2,0,1,2,0
     * — and nothing else moved a row either (lk_browse_cell_at refuses
     * `row >= LK_BROWSE_ROWS_SHOWN`, and the viewport only follows a cursor
     * that can leave row 0). With the shipped ten-release pack, cell 9 — the
     * tenth release — was unreachable by wheel AND by finger. GROUNDWORK §10.
     *
     * The clamp lives in lk_browse_step because the BOUND and the MOVE are
     * one fact: the catalogue is finite and the cursor is one index into it.
     * The grid GEOMETRY is untouched (3 columns, 52 px, 3 visible rows); this
     * changes where the cursor can go inside that geometry, not the geometry.
     *
     * NO MOUNT: cell count is `crate.count`, the demo rows the profile ships
     * (8 for KIN_BASE) — the same number browse.c's constructor falls back to,
     * so the wheel and the render cannot disagree about how many cells exist.
     * A MOUNTED catalog arms that same field (src/pack.c), so one bound covers
     * both. EMPTY crate: there is no cell to step onto, so the rotation is
     * visibly REFUSED by name (LK_REASON_EMPTY_CRATE) and the cursor stays
     * where it was — never a silent no-op, never a guess. */
    int n = (int)c->reg.crate.count;
    int32_t cur;
    if (n <= 0) {
      lk_refuse(c, (int)LK_REASON_EMPTY_CRATE);
      return;
    }
    /* Slew-limit the cursor to one cell per input event: a fast wheel
     * (desktop deltaY 100px = 12 steps at once) would jump 12 covers
     * instantly and read as skipping. CoverFlow snaps one detent at a
     * time; excess is dropped, not queued, so the next detent still
     * feels immediate. */
    int32_t clamped = steps;
    if (clamped > 1) clamped = 1;
    if (clamped < -1) clamped = -1;
    cur = lk_browse_step(&c->browse, clamped, (int32_t)n);
    /* lk_browse_step's clamp keeps this in [0, n-1], and n <= LK_CRATE_MAX
     * (32) <= UINT8_MAX, so the cast is a narrowing of a value that is
     * already in range — the tap paths below write the same byte from the
     * same domain, which is what "tap stays consistent" means. */
    c->reg.crate.selected = (uint8_t)cur;
    return;
  }

  if (lk_screen_wheel_seek(c)) {
    int64_t v = (int64_t)c->seek + (int64_t)steps * LK_ROT_GAIN;
    /* The turn still stamps the parameter window (LK_PARAM_TICKS). Its one
     * READER was the status band's arc, which borrowed the seek for this
     * window while defaulting to the volume otherwise — the arc now follows
     * the page's declared `arc` (src/screens/layout.c, lk_screen_arc_value),
     * so the field has no consumer left in src/. It is kept, and stamped, so
     * this change deletes no core state: `sizeof(lk_core)` is pinned to the
     * byte by tests/test_text_raster.c (headroom), and removing a field is
     * that gate's change, not this one. */
    c->param_ticks = LK_PARAM_TICKS;
    c->seek = (uint8_t)lk_clamp((int32_t)v, 0, LK_SEEK_MAX);
    /* Wheel seek: the second and last fade driver (volume above, seek
     * here). The cursor branch below stamps nothing on purpose. */
    scrim_touch(c);
    /* The display follows the scrub: with a known duration the stored position
     * tracks the seek, so the time tab moves under the finger even before the
     * element answers with a new currentTime. Integer-only, like everything
     * on this path. */
    {
      int dur = lk_media_duration(c);
      if (dur > 0) {
        int64_t p =
            (int64_t)(int)c->seek * (int64_t)dur + (int64_t)LK_SEEK_MAX / 2;
        media_store(c, (uint32_t)dur,
                    (uint32_t)(p / (int64_t)LK_SEEK_MAX));
      }
    }
    return;
  }

  /* THE LIST SCREENS (v0.16.0): the wheel is the CURSOR, one detent per row,
   * clamped and never wrapped (a list that wraps its cursor under the finger is
   * a list nobody can stop on). This is the BROWSE rule restated — "a cursor
   * grid is a list with a window" — and it is why the two list screens need no
   * second input path and no step gain: a detent IS a row here, so the same
   * turn that walks the grid by one cell walks a playlist by one row. The
   * `steps` are the odometer's own detents, already unwrapped by the host.
   * Neither screen claims a *parameter*, so no arc is borrowed. */
  if (lk_screen_steps_rows(c)) {
    /* WHICH LIST IS A PAGE-BODY QUESTION, not a capability one: the table
     * carries a draw hook, not a step verb, so the id is the only authority
     * left until the bodies move into screens/<name>/page.c. Both rows carry
     * LK_CAP_LIST and both step ONE ROW per detent. */
    if (c->screen == (uint8_t)LK_SCREEN_PLAYLIST) {
      (void)lk_playlist_step(c, steps);
      return;
    }
    if (c->screen == (uint8_t)LK_SCREEN_HISTORY) {
      (void)lk_history_step(c, steps);
      return;
    }
  }

  /* LK_PARAM_NONE: no screen claims the wheel. It used to be a silent no-op,
   * which is a dead control; now it says NOT HERE. (Every screen that declares
   * a parameter claims the wheel; a screen that declares one gets its branch
   * above — which is exactly when a silent no-op would turn into a mystery.) */
  lk_refuse(c, (int)LK_REASON_NO_RING);
}

static void lk_apply_rotation(lk_core *c, int32_t steps) {
  /* Verbatim odometer: for ROTATE the host already unwrapped the seam; for
   * the wheel nautilus already did (and quantised to the same grid). */
  c->reg.motion.pos_steps += steps;
  lk_apply_param(c, steps);
}

/* ── Clock frame (kestrel's frame: 0 = 12 o'clock, clockwise) ─────────────
 *
 * The event's int16 `a` carries the clock's low 16 bits (a host with the full
 * angle wraps it: (int16_t)clock); the core reinterprets the bits, so the full
 * 0..65535 range arrives despite the int16 wire. Direct callers
 * (lk_pointer_tap/hold) pass the full int32 clock instead. TAP performs the
 * tap action; LONGPRESS (hold) performs the hold action. */
static int32_t wrap_clock(int32_t bam) {
  int32_t a = bam % 65536;
  if (a < 0)
    a += 65536;
  return a;
}

/* Clock -> panel pixel (the ONE frame conversion in the input path). Panel
 * BAM is y-down with 0 = +x (gyrfalcon); clock 0 is 12 o'clock, so panel =
 * (clock + 49152) mod 65536 and clock 16384 is 3 o'clock (panel 0, +x).
 * LK_RADIAL_SLOT_BAM names that 12 o'clock slot — a frame offset shared
 * with the ring painter, not a sector angle. BROWSE needs it because the
 * grid is cell geometry, not angles. */
static void clock_to_panel(int32_t clock_bam, int radius, int *px, int *py) {
  int32_t s, co;
  int32_t pbam = (wrap_clock(clock_bam) + (int32_t)LK_RADIAL_SLOT_BAM) & 65535;
  lk_bam_sincos(pbam, &s, &co);
  *px = LK_RADIAL_CX + (int)lk_q16_mul(radius, co);
  *py = LK_RADIAL_CY + (int)lk_q16_mul(radius, s);
}

/* The zone classifier: radius only, from the style radii. kestrel names no
 * pixels, so the caller — which owns radii via the style surface — says
 * whether the touch is on the medallion, in the spoke band, or on the ring
 * BEFORE resolving. HOME's whole face outside the medallion is the ring;
 * the transport screens split spoke band (wedges) from bezel (ring). */
static int classify_zone(const lk_core *c, int radius) {
  if (radius < (int)LK_MEDALLION_R)
    return (int)KESTREL_ZONE_MEDALLION;
  /* HOME IS THE ONE SCREEN ID LEFT IN THIS FILE, and it is a declared gap, not
   * a shortcut: the page table has no RING capability (src/screens/layout.h
   * names it), and LK_CAP_WEDGES cannot answer it either — SETTINGS declares
   * no WEDGES because it draws no wedge band, yet kestrel still resolves its
   * spoke band to transport taps (views.c:70-83). Folding SETTINGS into the
   * ring zone here would change what a tap RESOLVES TO, which is step 4's
   * decision, not this refactor's. So HOME's item ring stays keyed by id.
   * The medallion below is gated in lk_pointer_tap: kestrel falls a
   * medallion-zone tap through to the wedge table on non-medallion screens,
   * so HOME's disc would resolve to PLAYING's transport without the gate. */
  if (c->screen == (uint8_t)LK_SCREEN_HOME)
    return (int)KESTREL_ZONE_RING;
  if (radius <= (int)LK_RADIAL_RING_OUT)
    return (int)KESTREL_ZONE_WEDGES;
  return (int)KESTREL_ZONE_RING;
}

/* The PLAYING liked readbacks that used to live here (`lk_playing_is_liked`,
 * `lk_playing_liked_mask`) are GONE with the bitset they read: the store is the
 * USER IMAGE's LIKED (leafos_user.h) and every reader asks it directly — the
 * pip in layers.c, the LIKED row in screens/playlist/page.c, the wasm readbacks in
 * wasm_bridge.c. Keeping a second accessor here would be the second authority
 * this change exists to delete. */

/* The scrub readback (leafos_core.h LK_PLAYING_SCRUB_TICKS): nonzero while the
 * rewind / fast-forward hold window owns the PLAYING centre. Pure read. */
int lk_playing_scrub(const lk_core *c) {
  if (c == 0)
    return 0;
  return c->scrub_ticks > 0u ? 1 : 0;
}

/* ── Media time: the element is the authority (leafos_core.h) ──────────────
 *
 * The pack holds the two int16 fields in `media_pack` (high: duration,
 * low: position). 0xFFFF in the high half — and 0, the fresh-core value —
 * means UNKNOWN: a track the element has not measured yet has no total to
 * print and no normalised position to derive, so the seek is left alone and
 * the total renders as `--:--` (layers.c), never as `0:00`. Everything here
 * is integer-only: the rounding is `+ dur/2`, the multiplies are int64 so a
 * long track cannot overflow them, and a position past a known duration
 * clamps to it (an element that overshoots the end still names this track). */
#define LK_MEDIA_UNKNOWN_RAW 0xFFFFu

static uint32_t media_dur_raw(const lk_core *c) {
  return ((uint32_t)c->media_pack >> 16) & 0xFFFFu;
}

static void media_store(lk_core *c, uint32_t dur_raw, uint32_t pos_raw) {
  c->media_pack =
      (int32_t)(((dur_raw & 0xFFFFu) << 16) | (pos_raw & 0xFFFFu));
}

int lk_media_duration(const lk_core *c) {
  uint32_t r;
  if (c == 0)
    return -1;
  r = media_dur_raw(c);
  if (r == 0u || r == (uint32_t)LK_MEDIA_UNKNOWN_RAW)
    return -1;
  return (int)r;
}

int lk_media_position(const lk_core *c) {
  int dur;
  uint32_t pos;
  if (c == 0)
    return 0;
  pos = (uint32_t)c->media_pack & 0xFFFFu;
  dur = lk_media_duration(c);
  if (dur >= 0 && (int)pos > dur)
    return dur;
  return (int)pos;
}

void lk_media_set(lk_core *c, int duration_s, int position_s) {
  uint32_t dur, pos;
  if (c == 0)
    return;
  /* A negative or zero duration is UNKNOWN (the volume precedent: a gauge
   * reporting nonsense does not invent a timeline). Above the field, clamp
   * like every other host input — the digits after 65534 s are outside the
   * device's whole evening, not a second track. */
  if (duration_s <= 0) {
    /* UNKNOWN: the element has not measured this track (or named an
     * unrepresentable one). The position is still stored — the elapsed side
     * is the element's own reading — but the seek is left alone: deriving it
     * from an unknown total would be inventing a fact about the track. */
    position_s = lk_clamp(position_s, 0, 65534);
    media_store(c, (uint32_t)LK_MEDIA_UNKNOWN_RAW, (uint32_t)position_s);
    return;
  }
  if (duration_s > 65534)
    duration_s = 65534;
  dur = (uint32_t)duration_s;
  /* One clamp, both ends: `duration_s` is already 1..65534 here, so the
   * interval is never empty. */
  position_s = lk_clamp(position_s, 0, duration_s);
  pos = (uint32_t)position_s;
  media_store(c, dur, pos);
  /* The normalised seek FOLLOWS the element: rounded, clamped, one writer.
   * The wheel writes the seek directly (lk_apply_param) and the position
   * follows it back there, so the two never fight — each direction has one
   * door. */
  {
    int64_t v =
        (int64_t)pos * (int64_t)LK_SEEK_MAX + (int64_t)dur / 2;
    c->seek =
        (uint8_t)lk_clamp((int32_t)(v / (int64_t)dur), 0, LK_SEEK_MAX);
  }
}

/* A new track is a new timeline: the position restarts at 0 and the total is
 * UNKNOWN until the element reports it. Called wherever the transport entry
 * moves (queue step, release step, BROWSE entry) — never per frame, and never
 * on a screen change that keeps the entry (HOME <-> PLAYING keeps playing
 * the same track, so its time survives the navigation). */
static void media_retrack(lk_core *c) {
  if (c == 0)
    return;
  media_store(c, (uint32_t)LK_MEDIA_UNKNOWN_RAW, 0u);
}

/* Wheel overlay (leafos_core.h: the medallion block): ONLY a wheel turn
 * that changes a continuous parameter stamps the tick -- volume on HOME,
 * seek on PLAYING, both in lk_apply_param above. The layer alpha is
 * derived from it (lk_scrim_alpha), never stored. No tap, hold, screen
 * arrival or BROWSE cursor walk stamps it: a page load carries no fade,
 * and scrolling the CoverFlow cursor is selection, not a parameter. */
static void scrim_touch(lk_core *c) {
  if (c != 0)
    c->scrim_touch = c->tick + 1u;
}

/* Wedge action -> face highlight slot (top/right/bottom/left). Render noun
 * only: the geometry was kestrel's, this only says which glyph the face
 * accents while the touch is fresh. */
static int wedge_quad(uint16_t tap) {
  switch (tap) {
  case KESTREL_ACTION_BACK:
    return (int)LK_PLAYING_BACK;
  case KESTREL_ACTION_NEXT:
    return (int)LK_PLAYING_NEXT;
  case KESTREL_ACTION_PLAY_PAUSE:
  case KESTREL_ACTION_SELECT:
    return (int)LK_PLAYING_PLAY;
  case KESTREL_ACTION_PREV:
    return (int)LK_PLAYING_PREV;
  default:
    return (int)LK_PLAYING_NONE;
  }
}

/* THE TRANSPORT STEPS TRACKS, THEN RELEASES (v0.15.0, release step v0.17.0).
 *
 * Before v0.15.0, next/prev did `sel = (sel + 1) % crate.count` — a modulo
 * over the GRID's row count, i.e. over RELEASES, so a press moved the user to
 * a different album. crate.count is the grid's item source (one cell per
 * release) and was never the transport's set; the transport's set is the
 * current release's TRACKS, which the mounted catalog supplies and weaver
 * orders (leafos_pack.h "PLAYING'S TRANSPORT QUEUE").
 *
 * So the cursor moves in the queue first, and only when the cursor CANNOT
 * move does the RELEASE move with it. That second step is what keeps the
 * wedges musical on a singles catalogue: every shipped release holds one
 * track and the queue's repeat defaults to ALL, so a queue-only NEXT would
 * wrap onto the same entry forever — the asset would never advance and the
 * wedge would be a dead control. Stepping the BROWSE cursor (the same two
 * writes a cell tap makes, so the medallion, the queue and the grid stay one
 * fact) loads the neighbour release's queue on the next tick; only the
 * catalogue's own ends refuse. Three outcomes, each named:
 *
 *   cursor moved         0, a new timeline (media_retrack), the flash/scrim
 *                        arm. Next/prev walk the album you are on.
 *   release stepped      0, same as above, on the neighbour release. The host
 *                        sees the asset edge a frame later (lk_pack_tick).
 *   empty queue          -1, NO RECORDS. No pack mounted, or a release the pin
 *                        could not enumerate: there is nothing to step, and
 *                        the panel says so rather than inventing a track.
 *   catalogue end        -1, END OF QUEUE. weaver parks the cursor and writes
 *                        nothing (WEAVER_END) and the release cannot step past
 *                        the last/first, so the entry that was playing keeps
 *                        playing — "stops at the last track" is that park,
 *                        and "reports it" is this refusal.
 *
 * NO `lk_record_unbind` HERE, and that is the point: the record name is
 * VALIDATED against the transport's current entry on every read
 * (leafos_user.h "WHICH record"), so this step invalidates it by moving the
 * entry. Enumerating "paths that must remember to unbind" was the shape that
 * let a BROWSE rotation (src/pack.c queue_load_current, not a step at all)
 * write a like onto the record the user had left. */
static int playing_next_prev(lk_core *c, int dir) {
  int rc;
  int32_t before_rel, before_trk;
  if (lk_queue_count(c) <= 0) {
    lk_refuse(c, (int)LK_REASON_EMPTY_CRATE);
    return -1;
  }
  before_rel = lk_queue_release(c);
  before_trk = lk_queue_track(c);
  rc = dir > 0 ? lk_queue_next(c) : lk_queue_prev(c);
  if (rc == 0 && (lk_queue_release(c) != before_rel ||
                   lk_queue_track(c) != before_trk)) {
    /* A new track is a new position on the timeline; leaving the old one
     * would open the next track already scrubbed. */
    c->seek = 0;
    media_retrack(c);
    c->param_ticks = LK_PARAM_TICKS;
    c->flash_ticks = LK_FLASH_TICKS;
    return 0;
  }
  /* The cursor went nowhere: a one-track release under the default REPEAT
   * ALL (which wraps onto the same entry), or repeat OFF at the edge (which
   * parks). The wedge then walks the CATALOGUE — the same two writes a cell
   * tap makes, so the queue reload (lk_pack_tick, next tick), the medallion
   * and the grid cannot disagree about which release is showing. */
  {
    int n = (int)c->reg.crate.count;
    int32_t cur = lk_browse_cursor(&c->browse);
    int32_t nxt = cur + (dir > 0 ? 1 : -1);
    if (n <= 0 || nxt < 0 || nxt >= (int32_t)n) {
      lk_refuse(c, (int)LK_REASON_QUEUE_END);
      return -1;
    }
    lk_browse_set(&c->browse, nxt);
    c->reg.crate.selected = (uint8_t)nxt;
    /* The new release's queue loads on the next tick; the timeline resets
     * now so no frame shows the old track's time under the new medallion. */
    c->seek = 0;
    media_retrack(c);
    c->param_ticks = LK_PARAM_TICKS;
    c->flash_ticks = LK_FLASH_TICKS;
    return 0;
  }
}

/* One wedge TAP through the table's vocabulary (kestrel/views.h
 * kestrel_action_t). SELECT is the transport toggle on the wedge screens
 * (their bottom wedge); on BROWSE the bottom wedge never fires — the grid
 * cell selects (lk_pointer_tap's BROWSE path) — so SELECT here always means
 * the transport. PLAY/PAUSE is the same toggle on PLAYING. */
static int wedge_tap(lk_core *c, uint16_t tap) {
  switch (tap) {
  case KESTREL_ACTION_BACK:
    if (lk_screen_back(c) != 0) {
      lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
      return -1;
    }
    c->scrub_ticks = 0u;
    break;
  case KESTREL_ACTION_NEXT:
    return playing_next_prev(c, 1);
  case KESTREL_ACTION_PREV:
    return playing_next_prev(c, -1);
  case KESTREL_ACTION_PLAY_PAUSE:
  case KESTREL_ACTION_SELECT:
    /* A plain tap only toggles the transport. It never touches liked. */
    c->playing = c->playing != 0 ? 0 : 1;
    break;
  case KESTREL_ACTION_NONE:
  default:
    return -1; /* no tap verb on this wedge: no action, no refusal */
  }
  c->flash_ticks = LK_FLASH_TICKS;
  return 0;
}

/* One wedge HOLD through the same vocabulary. A hold of NONE is a no-op
 * (the wedge has no hold gesture — the caller already cleared the hold
 * clock). Only PLAYING's wedges carry holds (ff/like/rewind); everywhere
 * else this is unreachable, which is why the flip lives here and not in a
 * screen switch. */
static int wedge_hold(lk_core *c, uint16_t hold) {
  switch (hold) {
  case KESTREL_ACTION_FF: {
    int v = (int)c->seek + LK_PLAYING_FF_STEP;
    c->seek = (uint8_t)lk_clamp(v, 0, LK_SEEK_MAX);
    /* THE FLIP: a fast-forward hold arms the scrub window, so the face shows
     * the CD plate instead of the cover until it expires (layers.c). */
    c->scrub_ticks = (uint16_t)LK_PLAYING_SCRUB_TICKS;
    break;
  }
  case KESTREL_ACTION_REWIND: {
    int v = (int)c->seek - LK_PLAYING_RW_STEP;
    c->seek = (uint8_t)lk_clamp(v, 0, LK_SEEK_MAX);
    /* THE FLIP, rewind side: same window as fast-forward. */
    c->scrub_ticks = (uint16_t)LK_PLAYING_SCRUB_TICKS;
    break;
  }
  case KESTREL_ACTION_LIKE: {
    /* Bottom hold likes exactly once per activation — ONCE, in ONE store.
     *
     * It used to XOR a crate row of `playing_liked`, a core bitset the PLAYLIST
     * screen never counted, so the LIKED row stayed empty however many times
     * the user liked. The bit now goes into the USER IMAGE (leafos_user.h),
     * which is what the LIKED row counts and what survives a save.
     *
     * WHICH record: `lk_record_current` — the index the catalog owner NAMED for
     * the transport's current entry, VALIDATED against that entry on this read.
     * It is -1 while unnamed (or when the transport has moved since the name
     * was taken), and then this refuses by NAME instead of guessing one,
     * because the only index this function could invent (the crate row) is a
     * RELEASE: it would like a different, persisted song. The map is pica's
     * (src/pack.c), so the core does not manufacture it here — leafos_user.h
     * states the rule and who names it. */
    int32_t rec = lk_record_current(c);
    if (rec < 0) {
      lk_refuse(c, (int)LK_REASON_NO_CATALOG);
      return -1;
    }
    if (lk_liked_toggle(c, rec) != LK_USER_OK) {
      lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
      return -1;
    }
    break;
  }
  case KESTREL_ACTION_NONE:
  default:
    return -1;
  }
  c->param_ticks = LK_PARAM_TICKS;
  c->flash_ticks = LK_FLASH_TICKS;
  return 0;
}

/* One RING sector through the table's links. POP (the back sector at 12
 * o'clock) pops one screen; any other link IS a screen id (the 1:1 mirror
 * screens.c asserts) and navigates there. */
static int sector_link(lk_core *c, uint8_t sector) {
  uint8_t target;
  if (sector >= (uint8_t)KESTREL_SECTOR_COUNT) {
    lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
    return -1;
  }
  target = kestrel_screen_links[c->screen][sector];
  if (target == (uint8_t)KESTREL_LINK_POP) {
    if (lk_screen_back(c) != 0) {
      lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
      return -1;
    }
    c->scrub_ticks = 0u;
    c->flash_ticks = LK_FLASH_TICKS;
    return 0;
  }
  lk_screen_request(c, target);
  c->flash_ticks = LK_FLASH_TICKS;
  return 0;
}

int lk_pointer_tap(lk_core *c, int32_t clock_bam, int radius) {
  kestrel_hit_t hit;
  int zone;
  if (c == 0)
    return -1;
  clock_bam = wrap_clock(clock_bam);
  /* THE LIST SCREENS (v0.16.0): the surface IS the options, and the bezel band
   * is still the ring, exactly the BROWSE rule one branch below — so back stays
   * the 12 o'clock sector (KESTREL_LINK_POP), and no wedge verb is invented
   * where kestrel's table declares none (its PLAYLIST/HISTORY holds are NONE).
   * A row is resolved by the y under the finger against the SAME layout
   * constants the draw uses (ROW_TOP + i * ROW_STEP), so "the picture" and "the
   * tap" cannot disagree about where a row is — the ring's own invariant. */
  if (lk_screen_steps_rows(c)) {
    int px, py;
    int32_t row, rc;
    if (radius > (int)LK_RADIAL_RING_OUT) {
      hit = kestrel_resolve(c->screen, (uint16_t)clock_bam,
                            (uint8_t)KESTREL_ZONE_RING);
      if (hit.kind != (uint8_t)KESTREL_HIT_SECTOR) {
        lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
        return -1;
      }
      return sector_link(c, hit.sector);
    }
    clock_to_panel(clock_bam, radius, &px, &py);
    (void)px; /* a row is a horizontal band: the y is the whole test */
    /* The ROW and its verb are the page body's (one draw hook per list in the
     * table, no step/tap verb), so the id picks the body — LK_CAP_LIST already
     * said both are rows. */
    row = c->screen == (uint8_t)LK_SCREEN_PLAYLIST ? lk_playlist_row_at(c, py)
                                                 : lk_history_row_at(c, py);
    if (row < 0)
      return -1; /* between rows / outside the block: no row, no refusal */
    rc = c->screen == (uint8_t)LK_SCREEN_PLAYLIST ? lk_playlist_tap(c, row)
                                                 : lk_history_tap(c, row);
    if (rc != LK_USER_OK) {
      /* A refused row is VISIBLY refused (D3) and does NOT flash: a lit ring
       * after a failed action is a lie. */
      if (rc == LK_USER_ERR_NO_QUEUE)
        lk_refuse(c, (int)LK_REASON_NO_QUEUE);
      else if (rc == LK_USER_ERR_NOMAP)
        lk_refuse(c, (int)LK_REASON_NO_CATALOG);
      else if (rc == LK_USER_ERR_FULL)
        lk_refuse(c, (int)LK_REASON_PLAYLIST_FULL);
      else if (rc == LK_USER_ERR_EMPTY)
        lk_refuse(c, (int)LK_REASON_EMPTY_CRATE);
      else
        lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
      return -1;
    }
    c->flash_ticks = LK_FLASH_TICKS;
    return 0;
  }
  if (lk_screen_wheel_cursor(c) && !lk_screen_steps_rows(c)) {
    /* The grid, not the ring: cell geometry (leafos_browse.h), with the
     * bezel band resolving as the ring so back stays at the top everywhere.
     * A radius inside the medallion is still a cell — the grid covers the
     * centre (it has no dead zone); the bezel is chrome. */
    if (radius > (int)LK_RADIAL_RING_OUT) {
      hit = kestrel_resolve((uint8_t)LK_SCREEN_BROWSE,
                            (uint16_t)clock_bam, (uint8_t)KESTREL_ZONE_RING);
      if (hit.kind != (uint8_t)KESTREL_HIT_SECTOR) {
        lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
        return -1;
      }
      return sector_link(c, hit.sector);
    }
    {
      int px, py;
      int32_t cell;
      int n = (int)c->reg.crate.count;
      clock_to_panel(clock_bam, radius, &px, &py);
      cell = lk_browse_cell_at(px, py, lk_browse_view_row(&c->browse));
      if (cell < 0)
        return -1; /* outside the square: no cell, no action */
      if (n <= 0) {
        lk_refuse(c, (int)LK_REASON_EMPTY_CRATE);
        return -1;
      }
      if (cell >= (int32_t)n ||
          lk_browse_visible(&c->browse, cell, n, 0u) == 0) {
        lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
        return -1;
      }
      /* A record is entered the way a record is entered: press it. PLAYING
       * is where the CD face lives (RADIAL_OS §12 keeps it off HOME). A
       * fresh arrival always lands on the cover: any stale scrub window
       * dies here. Entering a release is a new timeline (the queue reloads
       * on the next tick): the old track's time must not survive under the
       * new medallion. */
      lk_browse_set(&c->browse, cell);
      c->reg.crate.selected = (uint8_t)cell;
      c->scrub_ticks = 0u;
      media_retrack(c);
      /* A cell is a RELEASE, so entering one loads THAT release's queue
       * (src/pack.c queue_load_current) — on the NEXT TICK, not here. The
       * record name does not have to be dropped for it: the name carries the
       * entry it was made for and validates against the live one, so the hold
       * refuses until the catalog owner names the new entry's record
       * (leafos_user.h "WHICH record"). */
      lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
      c->flash_ticks = LK_FLASH_TICKS;
      return 0;
    }
  }
  /* The kestrel path: HOME's ring, the transport screens' wedges, every
   * bezel's back sector. The clock IS kestrel's angle — no conversion, no
   * second table — and the radius only named the zone above.
   * The medallion is swallowed on every screen that draws no wedges:
   * kestrel falls a medallion-zone tap through to the wedge table when the
   * screen's medallion flag is 0, so without this HOME's disc resolves
   * to back/next/select/prev — PLAYING's transport, at every angle, and
   * the media controls are reachable on the menu screen. PLAYING keeps
   * its medallion swallow inside kestrel (its flag is 1). */
  zone = classify_zone(c, radius);
  if (zone == (int)KESTREL_ZONE_MEDALLION && !lk_screen_draws_wedges(c))
    return -1;
  hit = kestrel_resolve(c->screen, (uint16_t)clock_bam, (uint8_t)zone);
  if (hit.kind == (uint8_t)KESTREL_HIT_SECTOR) {
    /* HOME's item-ring selection — the same undeclared RING fact
     * classify_zone above names. */
    if (c->screen == (uint8_t)LK_SCREEN_HOME)
      c->home_sel = hit.sector;
    return sector_link(c, hit.sector);
  }
  if (hit.kind == (uint8_t)KESTREL_HIT_WEDGE) {
    /* Every landed tap names its wedge for the face: the touched glyph
     * carries the SELECTION token while the flash lives (layers.c). A tap
     * never arms the scrub window — the CD plate is a HOLD moment, so a tap
     * that leaves PLAYING kills any live window on the way out. */
    /* LK_CAP_WEDGES: only a screen whose spoke band is a DRAWN control has a
     * glyph to name. PLAYING is the only row with the flag, so this is the
     * same set the old `c->screen == LK_SCREEN_PLAYING` named. */
    if (lk_screen_draws_wedges(c)) {
      c->play_touch = (uint8_t)wedge_quad(hit.tap);
      if (wedge_quad(hit.tap) == (int)LK_PLAYING_BACK)
        c->scrub_ticks = 0u;
    }
    /* No drawn wedges, no wedge verb: a hit here arrived via the spoke
     * band on a screen with no wedge glyphs (SETTINGS), and calling
     * wedge_tap would toggle transport where no transport is drawn. */
    if (!lk_screen_draws_wedges(c))
      return -1;
    return wedge_tap(c, hit.tap);
  }
  return -1; /* swallowed medallion / unknown screen: no action, no refusal */
}

int lk_pointer_hold(lk_core *c, int32_t clock_bam, int radius) {
  kestrel_hit_t hit;
  int zone;
  if (c == 0)
    return -1;
  clock_bam = wrap_clock(clock_bam);
  if (lk_screen_wheel_cursor(c) && !lk_screen_steps_rows(c))
    return -1; /* the grid has no holds: a hold is a no-op */
  /* Holds are wedge verbs (PLAYING's ff/like/rewind): the ring and the
   * medallion swallow them, and anywhere without a hold wedge this is the
   * documented no-op. The hold clock is cleared by the caller. */
  zone = classify_zone(c, radius);
  if (zone != (int)KESTREL_ZONE_WEDGES)
    return -1;
  hit = kestrel_resolve(c->screen, (uint16_t)clock_bam, (uint8_t)zone);
  if (hit.kind != (uint8_t)KESTREL_HIT_WEDGE)
    return -1;
  if (hit.hold == (uint16_t)KESTREL_ACTION_NONE)
    return -1;
  if (lk_screen_draws_wedges(c))
    c->play_touch = (uint8_t)wedge_quad(hit.tap);
  return wedge_hold(c, hit.hold);
}

/* TAP: absolute, one gesture, immediate activation (owner directive
 * 2026-11-01, extended 2026-11-06 with the pointer, re-homed on kestrel).
 *
 * Two shapes share this event so the int16 wire needs no new type:
 *   b == 0                       legacy tap: `a` is the sector index on HOME
 *                                (or -1 for "whatever is selected"), the cell
 *                                index on BROWSE, and the transport toggle on
 *                                PLAYING — the addressless path for a host with
 *                                no geometry, which keeps working.
 *   otherwise                    POINTER tap: `a`'s low 16 bits are the
 *                                clock-frame angle (0 = 12 o'clock; a host
 *                                with the full angle wraps it to int16) and
 *                                `b` is the radius px from the centre.
 * On PLAYING a pointer tap routes to the wedge under the finger (radius 0 is
 * the cover dead zone); a legacy tap keeps its pre-pointer meaning and
 * toggles the transport. On BROWSE a legacy tap carries the cell index.
 *
 * Every activation sets `flash_ticks`, so SOMETHING visible happens on the same
 * tick as the tap (INTERACTION §1, Doherty). A refusal — and the dead zone —
 * deliberately does NOT flash: a lit ring after a failed action is a lie
 * (D3: visibly refused). */
static void lk_apply_tap(lk_core *c, int32_t a, int32_t b) {
  if (c->menu_polar == 0) {
    /* The dev escape hatch: no ring, so tap keeps its pre-ring meaning —
     * the transport toggle, but only where the spoke band is a DRAWN
     * control. On HOME the ring is the menu, so a menu-off tap must never
     * toggle transport; it is refused by name instead. */
    if (lk_screen_draws_wedges(c)) {
      c->playing = c->playing != 0 ? 0 : 1;
    } else {
      lk_refuse(c, (int)LK_REASON_NO_RING);
    }
    return;
  }

  /* PLAYING without an address (the legacy -1/0 wire): the transport is the
   * only action, so it toggles — the same verb the bottom wedge taps. A
   * pointer tap carries a radius and routes below. */
  /* LK_CAP_WEDGES: the spoke band is a DRAWN control, so an addressless tap
   * on it is the transport toggle. PLAYING is the only row carrying the flag,
   * which is exactly the set the old screen test named. */
  if (lk_screen_draws_wedges(c) && b == 0) {
    c->playing = c->playing != 0 ? 0 : 1;
    c->flash_ticks = LK_FLASH_TICKS;
    return;
  }

  /* POINTER taps route next: PLAYING always, elsewhere when b names a radius. */
  if (lk_screen_draws_wedges(c) || b != 0) {
    int32_t clock = (int32_t)(uint16_t)(uint32_t)(a & 0xFFFF);
    (void)lk_pointer_tap(c, clock, (int)b);
    return;
  }

  /* HOME's item ring again (the undeclared RING fact classify_zone names): a
   * legacy addressless tap carries a SECTOR index, which is the ring's
   * vocabulary and not the volume parameter's, so the id stays. */
  if (c->screen == (uint8_t)LK_SCREEN_HOME) {
    int sel = a >= 0 ? (int)a : (int)c->home_sel;
    if (sel < 0 || sel >= (int)KESTREL_SECTOR_COUNT) {
      /* Refused: moves nothing, flashes nothing, and SAYS SO. */
      lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
      return;
    }
    /* Absolute: the sector under the finger selects AND its link fires —
     * the ring is discrete, so one gesture is select-then-activate. */
    c->home_sel = (uint8_t)sel;
    (void)sector_link(c, (uint8_t)sel);
    return;
  }

  if (lk_screen_wheel_cursor(c) && !lk_screen_steps_rows(c)) {
    int n = (int)c->reg.crate.count;
    int sel = a >= 0 ? (int)a : (int)lk_browse_cursor(&c->browse);
    if (n <= 0) {
      lk_refuse(c, (int)LK_REASON_EMPTY_CRATE);
      return; /* refused, not guessed */
    }
    if (sel < 0 || sel >= n ||
        lk_browse_visible(&c->browse, (int32_t)sel, n, 0u) == 0) {
      lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
      return;
    }
    lk_browse_set(&c->browse, (int32_t)sel);
    c->reg.crate.selected = (uint8_t)sel;
    /* Same rule as the cell tap above: the new release's queue load moves the
     * transport entry, and the record name validates against that entry. */
    /* A record is entered the way a record is entered: press it. PLAYING is
     * where the CD face lives (RADIAL_OS §12 keeps it off HOME). A new release
     * is a new timeline: the old track's time dies here, not on the new
     * medallion. */
    c->scrub_ticks = 0u;
    media_retrack(c);
    lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
    c->flash_ticks = LK_FLASH_TICKS;
    return;
  }

  /* Wedge screens without a pointer (legacy wire): the transport is the
   * only action. A screen that draws no wedges has no transport
   * vocabulary, so it is refused by name rather than toggling a
   * transport the screen does not offer. */
  if (!lk_screen_draws_wedges(c)) {
    lk_refuse(c, (int)LK_REASON_NO_RING);
    return;
  }
  c->playing = c->playing != 0 ? 0 : 1;
  c->flash_ticks = LK_FLASH_TICKS;
}

void lk_apply_event(lk_core *c, const lk_event *e) {
  if (c == 0 || e == 0)
    return;
  switch (e->type) {
  case LK_EV_POWER:
    /* Clamped, not refused: a gauge reporting 105 is a bad sensor, and a
     * visible full battery beats a blank indicator. Any sample — even an
     * out-of-range one — makes the level KNOWN, because "the sensor answered"
     * is exactly what `battery_known` means. */
    {
      const int pct = lk_clamp((int32_t)e->a, 0, 100);
      c->battery_pct = (uint8_t)pct;
      c->battery_charging = e->b != 0 ? 1u : 0u;
      c->battery_known = 1u;
    }
    break;
  case LK_EV_ROTATE:
    lk_apply_rotation(c, (int32_t)e->a);
    break;
  case LK_EV_WHEEL_POS:
    /* Absolute Slider Position + touch flag. nt_wheel owns the unwrap, the
     * detent grid, the hysteresis and the velocity (src/wheel.c); the steps
     * it emits ride the ROTATE odometer. Out-of-range positions are rejected
     * there, so a saturated int16 wire value injects no motion. */
    (void)lk_wheel_sample(c, (int32_t)e->a, (int32_t)e->b);
    break;
  case LK_EV_TAP:
    lk_apply_tap(c, (int32_t)e->a, (int32_t)e->b);
    break;
  case LK_EV_LONGPRESS:
    /* Long-press navigates nowhere (2026-11-06, kestrel era: back is the
     * back SECTOR). A hold only means something on a wedge screen, where it
     * is the hold side of the wedge (PLAYING: fast-forward / like /
     * rewind). Anywhere else the hold clock is simply cleared. */
    c->held_ticks = 0;
    /* A hold only means something on a screen whose spoke band is a DRAWN
     * control: LK_CAP_WEDGES. kestrel's table gives every screen four wedges,
     * but their HOLD column is NONE on all six rows but PLAYING
     * (views.c:70-83), so this capability is the same set the old
     * "not HOME and not BROWSE" pair named — and it says why. */
    if (lk_screen_draws_wedges(c)) {
      int32_t clock = (int32_t)(uint16_t)(uint32_t)(e->a & 0xFFFF);
      (void)lk_pointer_hold(c, clock, (int32_t)e->b);
    }
    break;
  case LK_EV_SWIPE:
    /* STUB (was: screen step on x, volume trim on y). v0.12.5 did NOT
     * implement it: rows are reachable without it now, and turning one
     * control into a two-axis device is a bigger behavioural change than the
     * defect calls for (GROUNDWORK §10 candidate 2 was measured unnecessary —
     * the wheel walks the whole grid after this change). A stub that does
     * nothing is the honest state; a half-implemented gesture is not. */
    break;
  case LK_EV_TICK_HOLD:
    /* Timing infrastructure, not UI: the held-tick counter still runs so
     * hold-derived gestures keep a clock when the mapping returns. */
    if (e->a > 0)
      c->held_ticks += (uint32_t)e->a;
    break;
  case LK_EV_NONE:
  default:
    break;
  }
}
