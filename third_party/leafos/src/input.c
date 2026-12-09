/* input.c — the event sink (LEAFOS S2): rotation, TAP and LONGPRESS are LIVE.
 *
 * Single navigation source: the generated leafos nav view. There is NO second sector-angle table
 * and NO quadrant-angle logic in this file (deleted: lk_playing_quadrant,
 * the crate-sector helper, the bezel back-hit): a pointer is a clock-frame
 * angle plus a radius, the radius classifies the ZONE from the generated
 * medallion boundary (medallion / ring), and lk_nav_resolve names the sector.
 * BROWSE is the one exception, and it is not an angle table either: the
 * grid cell is pure cell geometry (lk_browse_cell_at).
 *
 * ROTATE deltas AND absolute wheel samples accumulate into motion.pos_steps
 * as the HID odometer; on BROWSE the same grid steps move the browse cursor,
 * and the wheel moves the context parameter elsewhere (volume on HOME, seek
 * on PLAYING — docs/INTERACTION.md §2). TAP is absolute (sector / cell /
 * ring under the finger, immediate activation). LONGPRESS is a declared ring
 * sector's HOLD. Back is the back SECTOR (12
 * o'clock, LK_NAV_LINK_POP), never a gesture. SWIPE is still a documented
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

#include "leafos_nav.h"
#include "nav_owner.h" /* who owns navigation for a recorded hit */

#include "radial.h" /* zone radii only; the ring renderer is retired */

/* The transport's own verbs (src/playback.c): this file routes a gesture to
 * them and writes none of their state itself. */
#include "playback.h"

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

/* Defined below with the tap/hold verbs: the volume/seek branches of
 * lk_apply_param stamp it, so it needs the declaration before the switch. */
static void scrim_touch(lk_core *c);

/* The phase 3a SCROLL writer (defined with the clock helpers below): the
 * rotation entry point above it records the odometer delta on the same tick. */
static void nav_record_scroll(lk_core *c, int64_t steps);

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
     * element answers with a new currentTime. */
    lk_pb_position_from_seek(c);
    /* And the gesture is a FACT, not a value to poll: the host takes it once
     * through lk_seek_take, so `<audio>.currentTime` follows the wheel. */
    lk_pb_seek_moved(c);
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
  int64_t delta;
  /* Verbatim odometer: for ROTATE the host already unwrapped the seam; for
   * the wheel nautilus already did (and quantised to the same grid). */
  delta = (int64_t)c->reg.motion.pos_steps;
  c->reg.motion.pos_steps += steps;
  delta = (int64_t)c->reg.motion.pos_steps - delta;
  lk_apply_param(c, steps);
  nav_record_scroll(c, delta);
}

/* ── Clock frame (the generated view's frame: 0 = 12 o'clock, clockwise) ─────────────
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

/* Phase 3a: one SCROLL fact per turn. The record shares its sequence with
 * HITs; the fields that describe a pointer are deliberately left alone, so
 * a turn never rewrites a hit and never navigates. */
static void nav_record_scroll(lk_core *c, int64_t steps) {
  c->nav_hit.seq = (uint16_t)(c->nav_hit.seq + 1u);
  c->nav_hit.radius = 0u; /* a wheel turn has no pointer geometry */
  if (steps > (int64_t)INT16_MAX)
    steps = (int64_t)INT16_MAX;
  if (steps < (int64_t)INT16_MIN)
    steps = (int64_t)INT16_MIN;
  c->nav_hit.scroll_steps = (int16_t)steps;
  c->nav_scroll_tick = c->tick;
}

/* An @target is published as its generated action id, never as a page id:
 * field 23 is the C's answer and AS consumes it by name. A page/pop target
 * stays 0 so an old reader cannot mistake a link for an action. */
static uint8_t resolved_action(const lk_nav_resolve_hit_t *hit) {
  if (hit->kind != (uint8_t)LK_NAV_RESOLVE_SECTOR ||
      hit->screen >= (uint8_t)LK_NAV_SCREEN_COUNT ||
      hit->target != (uint8_t)LK_NAV_LINK_ACTION ||
      hit->sector >= lk_nav_page_ring_counts[hit->screen])
    return 0u;
  return lk_nav_page_ring_target_actions[hit->screen][hit->sector];
}

/* The ONE hit writer. The kind codes are leafos's mapping, not the generated
 * view's enum; a swallowed medallion is a HIT with no action. A hold is the
 * same record with the hold kind and the resolved sector's target. */
static void nav_record_pointer(lk_core *c, const lk_nav_resolve_hit_t *hit,
                               uint8_t zone, int32_t clock_bam,
                               uint8_t target, int radius, uint8_t hold) {
  c->nav_hit.seq = (uint16_t)(c->nav_hit.seq + 1u);
  if (hold != 0u)
    c->nav_hit.kind = (uint8_t)LK_NAV_HIT_SECTOR_HOLD;
  else if (zone == (uint8_t)LK_NAV_ZONE_MEDALLION &&
           hit->kind == (uint8_t)LK_NAV_RESOLVE_NONE)
    c->nav_hit.kind = (uint8_t)LK_NAV_HIT_MEDALLION;
  else if (hit->kind == (uint8_t)LK_NAV_RESOLVE_SECTOR)
    c->nav_hit.kind = (uint8_t)LK_NAV_HIT_SECTOR;
  else
    c->nav_hit.kind = (uint8_t)LK_NAV_HIT_NONE;
  c->nav_hit.sector = hit->kind == (uint8_t)LK_NAV_RESOLVE_SECTOR
                          ? hit->sector
                          : 0u;
  c->nav_hit.action = resolved_action(hit);
  c->nav_hit.zone = zone;
  c->nav_hit.target = target;
  c->nav_hit.angle_bam16 = (uint16_t)wrap_clock(clock_bam);
  c->nav_hit.scroll_steps = 0;
  c->nav_hit.radius = (uint16_t)lk_clamp(radius, 0, 65535);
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

/* The zone classifier: radius only, from the GENERATED navigation boundary.
 * Paint radii in leafos_styles.h stay the style's; this one boundary is the
 * AS page layer's routing contract, emitted into leafos_nav.h by the
 * generator. Inside the medallion there is no navigation; outside it the
 * ring owns every page. */
static int classify_zone(int radius) {
  if (radius < (int)LK_NAV_RADIUS_MEDALLION)
    return (int)LK_NAV_ZONE_MEDALLION;
  return (int)LK_NAV_ZONE_RING;
}

/* One pointer -> one target. Geometry only: the classifier records no hit,
 * refuses nothing and navigates nowhere, so TAP and HOLD read the same answer
 * and each verb keeps its own action. The bezel band is always the ring;
 * inside it a row screen yields a row, BROWSE a cell, and every other page a
 * swallowed medallion. `index` is the row OR the cell, named by the kind. */
enum {
  PTR_NONE,
  PTR_SECTOR,
  PTR_ROW,
  PTR_CELL,
  PTR_SWALLOW
};

typedef struct {
  int kind;
  uint8_t zone;
  lk_nav_resolve_hit_t hit;
  int32_t index;
  int px, py;
} pointer_target_t;

static pointer_target_t pointer_target(const lk_core *c, int32_t clock_bam,
                                       int radius) {
  pointer_target_t t;
  t.kind = PTR_NONE;
  t.zone = (uint8_t)classify_zone(radius);
  t.hit.kind = (uint8_t)LK_NAV_RESOLVE_NONE;
  t.hit.sector = 0u;
  t.hit.target = c->screen;
  t.index = -1;
  t.px = 0;
  t.py = 0;
  if (lk_screen_steps_rows(c) || lk_screen_wheel_cursor(c)) {
    /* The row/grid pages have a SURFACE inside the boundary; only the bezel
     * band belongs to the ring. Resolve in the same order the verbs always
     * did — the band first, the surface second. */
    if (radius >= (int)LK_NAV_RADIUS_MEDALLION)
      goto ring;
    clock_to_panel(clock_bam, radius, &t.px, &t.py);
    if (lk_screen_steps_rows(c)) {
      t.index = c->screen == (uint8_t)LK_SCREEN_PLAYLIST
                    ? lk_playlist_row_at(c, t.py)
                    : lk_history_row_at(c, t.py);
      if (t.index >= 0)
        t.kind = PTR_ROW;
    } else {
      t.index = lk_browse_cell_at(t.px, t.py,
                                  lk_browse_view_row(&c->browse));
      if (t.index >= 0)
        t.kind = PTR_CELL;
    }
    return t;
  }
  if (t.zone == (uint8_t)LK_NAV_ZONE_MEDALLION) {
    t.kind = PTR_SWALLOW;
    return t;
  }
ring:
  t.hit = lk_nav_resolve(c->screen, (uint16_t)clock_bam,
                         (uint8_t)LK_NAV_ZONE_RING);
  if (t.hit.kind == (uint8_t)LK_NAV_RESOLVE_SECTOR) {
    t.zone = (uint8_t)LK_NAV_ZONE_RING;
    t.kind = PTR_SECTOR;
  }
  return t;
}

/* The PLAYING liked readbacks that used to live here (`lk_playing_is_liked`,
 * `lk_playing_liked_mask`) are GONE with the bitset they read: the store is the
 * USER IMAGE's LIKED (leafos_user.h) and every reader asks it directly — the
 * pip in layers.c, the LIKED row in screens/playlist/page.c, the wasm readbacks in
 * wasm_bridge.c. Keeping a second accessor here would be the second authority
 * this change exists to delete. */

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

/* 3/5: the scrim's public alpha curve (INTERACTION.md §4c owns its position).
 * Tick arithmetic wraps; the touch stamps tick+1, so a tick-0 touch reads 0. */
int lk_scrim_alpha(const lk_core *c) {
  uint32_t age;
  if (c == 0 || c->scrim_touch == 0u) return 0;
  age = (c->tick + 1u) - c->scrim_touch;
  if (age >= (uint32_t)LK_SCRIM_IDLE_TICKS) return 0;
  if (age <= 3u) return (int)((age + 1u) * 32u); /* fade in */
  if (age > (uint32_t)(LK_SCRIM_IDLE_TICKS - 32))
    return (int)(128u * ((uint32_t)LK_SCRIM_IDLE_TICKS - age) / 32u);
  return LK_SCRIM_MAX;
}

/* One RING sector through the target the generated navigation view resolved for THIS page. POP
 * pops one screen; any other link IS a screen id (the 1:1 mirror screens.c
 * asserts) and navigates there. A self-link reaches lk_screen_request's
 * early return, so a page can leave a sector inert by declaring itself. */
static int sector_link(lk_core *c, uint8_t sector, uint8_t target) {
  if (sector >= lk_nav_page_ring_counts[c->screen]) {
    lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
    return -1;
  }
  /* ONE navigation per hit. With a bound guest the hit is a FACT only: the
   * guest resolves the generated target and calls the one screenReq door.
   * The core still records the hit and flashes the face. A host with no
   * guest keeps the fallback below, byte-for-byte with the native history. */
  if (lk_wasm_guest_routing()) {
    c->flash_ticks = LK_FLASH_TICKS;
    return 0;
  }
  if (target == (uint8_t)LK_NAV_LINK_POP) {
    if (lk_screen_back(c) != 0) {
      lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
      return -1;
    }
    c->scrub_ticks = 0u;
    c->flash_ticks = LK_FLASH_TICKS;
    return 0;
  }
  if (target == (uint8_t)LK_NAV_LINK_ACTION) {
    /* The page's @action target: the hit is recorded and flashed, but the
     * core does not navigate. The guest dispatches the named action. */
    c->flash_ticks = LK_FLASH_TICKS;
    return 0;
  }
  lk_screen_request(c, target);
  c->flash_ticks = LK_FLASH_TICKS;
  return 0;
}

int lk_pointer_tap(lk_core *c, int32_t clock_bam, int radius) {
  pointer_target_t t;
  if (c == 0)
    return -1;
  clock_bam = wrap_clock(clock_bam);
  t = pointer_target(c, clock_bam, radius);
  if (t.kind == PTR_SECTOR) {
    /* Generated ring sector: record the fact before the link. HOME's item
     * ring selects AND activates; every other page only activates. */
    nav_record_pointer(c, &t.hit, t.zone, clock_bam, t.hit.target, radius, 0u);
    if (c->screen == (uint8_t)LK_SCREEN_HOME)
      c->home_sel = t.hit.sector;
    return sector_link(c, t.hit.sector, t.hit.target);
  }
  if (t.kind == PTR_ROW) {
    int32_t rc = c->screen == (uint8_t)LK_SCREEN_PLAYLIST
                     ? lk_playlist_tap(c, t.index)
                     : lk_history_tap(c, t.index);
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
  if (t.kind == PTR_CELL) {
    int n = (int)c->reg.crate.count;
    if (n <= 0) {
      lk_refuse(c, (int)LK_REASON_EMPTY_CRATE);
      return -1;
    }
    if (t.index >= (int32_t)n ||
        lk_browse_visible(&c->browse, t.index, n, 0u) == 0) {
      lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
      return -1;
    }
    /* A record is entered the way a record is entered: press it. PLAYING is
     * where the CD face lives (RADIAL_OS §12 keeps it off HOME). A fresh
     * arrival lands on the cover: the old scrub window dies here, and this
     * release's queue loads on the NEXT TICK, not during the draw. */
    lk_browse_set(&c->browse, t.index);
    c->reg.crate.selected = (uint8_t)t.index;
    c->scrub_ticks = 0u;
    lk_pb_retrack(c);
    lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
    c->flash_ticks = LK_FLASH_TICKS;
    return 0;
  }
  if (t.kind == PTR_SWALLOW) {
    /* The medallion is a HIT fact on every generic page, never a navigation. */
    nav_record_pointer(c, &t.hit, t.zone, clock_bam, (uint8_t)c->screen,
                       radius, 0u);
    return -1;
  }
  if (lk_screen_steps_rows(c) || lk_screen_wheel_cursor(c)) {
    /* A resolve miss on a row/grid page's bezel is a named refusal. */
    if (t.zone == (uint8_t)LK_NAV_ZONE_RING)
      lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
    return -1; /* between rows/cells: no hit, no refusal */
  }
  /* An unknown screen's bezel is still a HIT fact, with no action. */
  nav_record_pointer(c, &t.hit, t.zone, clock_bam, t.hit.target, radius, 0u);
  return -1;
}

int lk_pointer_hold(lk_core *c, int32_t clock_bam, int radius) {
  pointer_target_t t;
  if (c == 0)
    return -1;
  clock_bam = wrap_clock(clock_bam);
  if (lk_screen_wheel_cursor(c) && !lk_screen_steps_rows(c))
    return -1; /* the grid has no holds: a hold is a no-op */
  /* A ring hold is a fact, not navigation: only a sector that declared the
   * hold gesture records one. The page's binding layer decides what it does. */
  t = pointer_target(c, clock_bam, radius);
  if (t.kind == PTR_SECTOR &&
      (lk_nav_page_ring_gestures[c->screen][t.hit.sector] &
       (uint8_t)LK_NAV_GESTURE_HOLD) != 0u) {
    nav_record_pointer(c, &t.hit, t.zone, clock_bam, t.hit.target, radius, 1u);
    return 0;
  }
  /* The medallion swallows holds. Outside it, only a sector that declared
   * the hold gesture records one; the page's binding layer decides what it
   * does. The hold clock is cleared by the caller. */
  return -1;
}

/* TAP: absolute, one gesture, immediate activation (owner directive
 * 2026-11-01, extended 2026-11-06 with the pointer, re-homed on the generated navigation view).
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
 * A pointer tap routes to the ring sector under the finger (radius 0 is
 * swallowed); a legacy tap on a transport page keeps its pre-pointer meaning
 * and toggles play/pause. On BROWSE a legacy tap carries the cell index.
 *
 * Every activation sets `flash_ticks`, so SOMETHING visible happens on the same
 * tick as the tap (INTERACTION §1, Doherty). A refusal — and the dead zone —
 * deliberately does NOT flash: a lit ring after a failed action is a lie
 * (D3: visibly refused). */
static void lk_apply_tap(lk_core *c, int32_t a, int32_t b) {
  if (c->menu_polar == 0) {
    /* The dev escape hatch: no ring, so tap keeps its pre-ring meaning —
     * the transport toggle, but only where the page declares one. On HOME
     * the ring is the menu, so a menu-off tap must never toggle transport;
     * it is refused by name instead. */
    if (lk_screen_has_transport(c)) {
      lk_pb_toggle(c);
    } else {
      lk_refuse(c, (int)LK_REASON_NO_RING);
    }
    return;
  }

  /* A page with a transport (PLAYING) and no address (the legacy -1/0 wire):
   * the toggle is the only action. A pointer tap carries a radius and routes
   * below. */
  if (lk_screen_has_transport(c) && b == 0) {
    lk_pb_toggle(c);
    c->flash_ticks = LK_FLASH_TICKS;
    return;
  }

  /* POINTER taps are any tap that carries a radius. */
  if (b != 0) {
    int32_t clock = (int32_t)(uint16_t)(uint32_t)(a & 0xFFFF);
    (void)lk_pointer_tap(c, clock, (int)b);
    return;
  }

  /* HOME's item ring again (the undeclared RING fact classify_zone names): a
   * legacy addressless tap carries a SECTOR index, which is the ring's
   * vocabulary and not the volume parameter's, so the id stays. */
  if (c->screen == (uint8_t)LK_SCREEN_HOME) {
    int sel = a >= 0 ? (int)a : (int)c->home_sel;
    if (sel < 0 || sel >= (int)lk_nav_page_ring_counts[c->screen]) {
      /* Refused: moves nothing, flashes nothing, and SAYS SO. */
      lk_refuse(c, (int)LK_REASON_OUT_OF_RANGE);
      return;
    }
    /* Absolute: the sector under the finger selects AND its link fires —
     * the ring is discrete, so one gesture is select-then-activate. The
     * target comes from the page's own ring, through the generated navigation view. */
    {
      lk_nav_resolve_hit_t h = lk_nav_resolve(
          c->screen,
          lk_nav_page_ring_angles[c->screen][(uint8_t)sel],
          (uint8_t)LK_NAV_ZONE_RING);
      c->home_sel = (uint8_t)sel;
      (void)sector_link(c, (uint8_t)sel, h.target);
    }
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
    lk_pb_retrack(c);
    lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
    c->flash_ticks = LK_FLASH_TICKS;
    return;
  }

  /* Legacy addressless wire on a page with no transport declaration: refused
   * by name rather than toggling a transport the screen does not offer. */
  if (!lk_screen_has_transport(c)) {
    lk_refuse(c, (int)LK_REASON_NO_RING);
    return;
  }
  lk_pb_toggle(c);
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
    {
      int64_t before = (int64_t)c->reg.motion.pos_steps;
      (void)lk_wheel_sample(c, (int32_t)e->a, (int32_t)e->b);
      nav_record_scroll(
          c, (int64_t)c->reg.motion.pos_steps - before);
    }
    break;
  case LK_EV_TAP:
    lk_apply_tap(c, (int32_t)e->a, (int32_t)e->b);
    break;
  case LK_EV_LONGPRESS:
    /* Long-press navigates nowhere: back is the back SECTOR. A hold only
     * records a declared ring-sector hold; anywhere else the hold clock is
     * simply cleared. */
    c->held_ticks = 0;
    {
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
