/* tick.c — init + the fixed 60 Hz tick (LEAFOS §2 / §3 D1-D6).
 *
 * One call is exactly one logical tick: drain at most LK_EV_MAX events
 * (excess sets the sticky overflow flag — the remainder is dropped, and
 * the flag stays until the host clears it), advance the tick index (D1:
 * the tick IS the clock), step the PRNG (D4), ease channels, advance
 * the transition, redraw, re-cost. No heap after init (D3). */
#include "leafos_core.h"
#include "leafos_user.h"
#include "cd.h"
#include "playback.h" /* the seek→position derivation this door owns */

/* The wheel's three owner numbers live in nautilus (one place, not restated
 * here): the grid's detent count, hysteresis OFF and Slider Resolution
 * UNCONFIGURED. */
#include "nautilus/nt_wheel.h"

/* Kestrel navigation + BROWSE grid init (this file owns the product policy:
 * the root stack, the HOME selection default, the grid park). The standalone
 * polar renderer (src/radial.c) no longer has core state: HOME's ring is
 * the generated view's table, drawn in the shipped path by the AS World's KestrelRing
 * (as/components.ts); the C-page painters in layers.c are retired. */
#include "leafos_nav.h"

/* What the current screen DECLARES (caps/arc/param): the readers in
 * src/screens/layout.h, so this file asks a capability question instead of
 * switching on c->screen. */
#include "layout.h"

const lk_profile LK_PROFILE_KIN_BASE = {
    "kin-base", 60, 240, 240, 240, 48,
};

const lk_profile LK_PROFILE_KIN_PRO = {
    "kin-pro", 60, 240, 240, 250, 192,
};

/* Bytes the core needs: struct + work + fb, 8-byte aligned. (The 2048 B
 * 128x128 mono debug canvas left this budget with gyrfalcon's 1-bit
 * rasteriser — the colour frame is the only frame now.) */
static size_t core_need(void) {
  size_t n = sizeof(lk_core);
  n = (n + 7u) & ~(size_t)7u;
  n += (size_t)LK_COLOR_WORK_BYTES;
  n += (size_t)LK_COLOR_FB_BYTES;
  return n;
}

static void zero_mem(uint8_t *p, size_t n) {
  size_t i;
  for (i = 0; i < n; i++)
    p[i] = 0;
}

lk_core *lk_init(void *arena, size_t bytes, const lk_profile *prof) {
  lk_core *c;
  uint8_t *base;
  size_t off;
  if (arena == 0)
    return 0;
  if (bytes < core_need())
    return 0;
  if (prof == 0)
    prof = &LK_PROFILE_KIN_BASE;
  zero_mem((uint8_t *)arena, core_need());
  c = (lk_core *)arena;
  base = (uint8_t *)arena;
  off = (sizeof(lk_core) + 7u) & ~(size_t)7u;
  c->work = base + off;
  off += (size_t)LK_COLOR_WORK_BYTES;
  c->fb = base + off;
  off += (size_t)LK_COLOR_FB_BYTES;
  c->prof = prof;
  c->tick = 0;
  c->prng = 0x243F6A88u;
  c->overflow = 0;
  c->held_ticks = 0;
  c->seek_pending = 0;
  c->playing = 1;
  c->volume = 128;
  c->selection = 0;
  c->screen = 0;
  c->prev_screen = 0;
  /* Nav stack (the generated view native: the stack names where the finger IS, so init
   * parks the root) + PLAYING liked bits + HOME selection + BROWSE cursor:
   * live session state, zeroed with the arena (same rule as the wheel) and
   * deliberately outside the save blob — except the browse cursor, which
   * persists in place of crate.selected (save.c). */
  lk_nav_stack_init((lk_nav_stack_t *)(void *)c->nav_ids,
                      (uint8_t)LK_SCREEN_HOME);
  c->nav_depth = 1u;
  /* The PLAYING like is NOT here any more (v0.16.1): the flag is the USER
   * IMAGE's and its address is the user region's, both established by
   * lk_user_reset below (leafos_user.h "WHICH record"). */
  /* The the generated view HOME ring IS the landing screen: armed on init, parked on
   * the play sector, so the first frame is the six-sector ring and a host
   * that never touches the wheel still sees it. */
  c->menu_polar = 1;
  c->home_sel = (uint8_t)LK_NAV_SECTOR_PLAY;
  /* The navigation fact is a session fact, not save state: every field is
   * established here, so a re-init cannot inherit a previous hit or scroll. */
  c->nav_hit.kind = (uint8_t)LK_NAV_HIT_NONE;
  c->nav_hit.sector = 0u;
  c->nav_hit.action = 0u;
  c->nav_hit.zone = 0u;
  c->nav_hit.target = 0u;
  c->nav_hit._hit_pad = 0u;
  c->nav_hit.angle_bam16 = 0u;
  c->nav_hit.scroll_steps = 0;
  c->nav_hit.seq = 0u;
  c->nav_hit.radius = 0u;
  c->nav_scroll_tick = 0u;
  lk_browse_init(&c->browse);
  c->ring_shadow = (lk_text_shadow_t)LK_TEXT_SHADOW_NONE;
  c->flash_ticks = 0;
  c->param_ticks = 0;
  c->reason = (uint8_t)LK_REASON_NONE;
  c->reason_ticks = 0;
  c->hint_ticks = 0;
  /* CD face: parked, unit gain, full orders + groove + wear 1, key light at
   * +y, no phase. Drawn only when armed, so a scene that never configures it
   * stays byte-identical to one that never could. The context is morpho's;
   * lk_cd_reset is the adapter's (src/cd.c), so this file knows no pin type. */
  lk_cd_reset(c);
  /* PLAYING'S VISUAL IS THE DISC, SO THE DISC IS ARMED (v0.12.0).
   *
   * It was left parked, and nothing in the product ever enabled it: the Disc
   * tab and the dashboard can, but a plain `/kin` session could not. Meanwhile
   * the cover row still blitted `kin-cover-sample.bin` across the whole panel on
   * PLAYING, so what the screen actually showed was a fixed sample photograph —
   * owner report, 2026-11-01: "showing a random pic instead of a CD, it's been
   * showing this pic since the start." That was not a rendering bug; it was a
   * screen with two visuals and only the unintended one alive.
   *
   * HOVER is the cheapest honest default (one revolution per tick, so the face
   * reads as a still disc and costs nothing per frame). A host that wants
   * motion applies its own preset; anything that configures the face wins,
   * because this runs once at init. */
  lk_cd_apply_preset(c, LK_CD_HOVER, 128, 0x17, 42);
  lk_cd_config(c, 1, lk_cd_lock_step(3600, 60, 0), 8192, 128, 0x17, 42);
  c->tr.kind = (uint8_t)LK_TR_VISIBLE;
  c->tr.from = 0;
  c->tr.to = 0;
  c->tr.active = 0;
  c->tr.prog_q16 = LK_Q16_ONE;
  c->tr.step_q16 = 0;
  /* Wheel: UNCONFIGURED, hysteresis off, detents at the grid's own count —
   * i.e. inert until a host supplies the sensor's Slider Resolution
   * (lk_wheel_config / lk_wasm_wheel_cfg). Parked ON PURPOSE: period is a
   * number this core does not own (nt_wheel.h, NT_WHEEL_PERIOD_DEFAULT). */
  lk_wheel_config(c, NT_WHEEL_PERIOD_DEFAULT, NT_WHEEL_DETENTS_DEFAULT,
                  NT_WHEEL_REVERSAL_DEFAULT);
  lk_registry_init(&c->reg);
  c_init(&c->cc, c->work, c->fb, LK_COLOR_W, LK_COLOR_H);
  /* The catalog is UNMOUNTED: the arena tail past the medallion snapshot is
   * not zeroed by the carve, so the mount's region is established here rather
   * than assumed. Zero is "no pack" (leafos_pack.h), and every pack entry
   * point no-ops until a mount succeeds — which is why an unmounted frame is
   * byte-identical to one from before pack support existed. */
  lk_pack_reset(c);
  /* THE USER IMAGE: LIKED, the eight playlists, the history sessions, and the
   * host clock (leafos_user.h). Zero is NOT this state's default — "no likes,
   * no playlists, no sessions, no time reading yet, no playback position" is a
   * set of values (session_index is -1, for one) — so the region is established
   * here rather than assumed, exactly like the mount above. It costs the struct
   * nothing: it is the arena tail's third region. */
  lk_user_reset(c);
  /* THE MOTION REGISTRY (src/motion.c): the arena tail is not zeroed by the
   * carve, and an idle slot reads as zero only because the sampler contexts
   * are established here. It costs sizeof(lk_core) nothing. */
  lk_motion_init(c);
  /* THE STATE CHANNEL (src/state.c): the record a sketch reads is built here
   * once too, so the first frame has one — a tick-0 core is a real state and
   * an empty channel would draw the documented defaults instead. */
  lk_state_emit(c);
  lk_draw(c);
  lk_cost_fill(c);
  return c;
}

void lk_tick(lk_core *c, const lk_event *ev, int nev) {
  int n, i;
  if (c == 0)
    return;
  if (nev < 0)
    nev = 0;
  n = nev;
  if (n > LK_EV_MAX) {
    c->overflow = 1;
    n = LK_EV_MAX;
  }
  if (ev != 0) {
    for (i = 0; i < n; i++)
      lk_apply_event(c, &ev[i]);
  } else if (nev > 0) {
    c->overflow = 1;
  }
  c->tick++;
  (void)lk_prng_next(&c->prng);
  /* Activation feedback: a lit index ring is a TIMED picture, so it is counted
   * here, in the one place that owns time — never in a draw body (a frame must
   * remain a pure function of state, D5). */
  if (c->flash_ticks > 0u)
    c->flash_ticks--;
  if (c->param_ticks > 0u)
    c->param_ticks--;
  if (c->hint_ticks > 0u)
    c->hint_ticks--;
  if (c->reason_ticks > 0u) {
    c->reason_ticks--;
    /* The countdown is the ONLY thing that clears it: a refusal stays readable
     * long enough to be read, then leaves without anyone acknowledging it. */
    if (c->reason_ticks == 0u)
      c->reason = (uint8_t)LK_REASON_NONE;
  }
  lk_screen_tick(c);
  lk_cd_tick(c);
  /* The mounted catalog's one per-tick job: if the BROWSE selection moved to a
   * different release, re-snapshot that release's MEDALLION. It runs AFTER the
   * input dispatch (the cursor is this tick's) and BEFORE the draw, so a frame
   * stays a pure function of state: the copy is a tick's work, never a draw's
   * (leafos_pack.h lk_pack_tick). A no-op with no mount. */
  lk_pack_tick(c);
  /* THE USER MODEL'S ONE PER-TICK JOB (leafos_user.h): notice a transport move
   * (one playback advance, taken from the queue's cursor) and enforce the
   * session boundary — LK_USER_SESSION_GAP_TICKS with no advance ends the
   * session. It runs AFTER the input dispatch and BEFORE the draw, for the same
   * reason lk_pack_tick does: the observer reads this tick's state, and the
   * frame stays a pure function of state (D5) because nothing here draws. */
  lk_user_tick(c);
  /* THE MOTION REGISTRY: one tick for the whole registry, after the input
   * that may retarget a slot and before the state that reports it. The frame
   * stays a pure function of state (D5): no sampler here paints a pixel. */
  lk_motion_tick(c);
  /* THE STATE CHANNEL: rebuilt from the state this tick established and BEFORE
   * the draw, exactly like the two jobs above — a frame stays a pure function
   * of state, and the bytes a sketch reads describe the frame it draws. */
  lk_state_emit(c);
  lk_draw(c);
  lk_cost_fill(c);
}

/* The generated view HOME ring flag. The TABLE lives in the generated nav
 * registry (six sectors on every page, the links, the stack): what stays in
 * this core is the product policy — the selection byte, the dispatcher in
 * input.c, the painters in layers.c. */

void lk_menu_polar_set(lk_core *c, int on) {
  if (c == 0)
    return;
  c->menu_polar = on != 0 ? (uint8_t)1 : (uint8_t)0;
}

int lk_menu_polar(const lk_core *c) {
  if (c == 0)
    return 0;
  return c->menu_polar != 0 ? 1 : 0;
}

const uint8_t *lk_frame(const lk_core *c) {
  if (c == 0)
    return 0;
  return c->fb;
}

uint64_t lk_frame_hash(const lk_core *c) {
  if (c == 0)
    return 0;
  return gfx_hash_frame(c->fb, (size_t)LK_COLOR_FB_BYTES);
}

gfx_stats lk_frame_stats(const lk_core *c) {
  gfx_stats z;
  if (c == 0) {
    z.dirty_lines = 0;
    z.panel_bytes = 0;
    z.gfx_ops = 0;
    z.touched_pixels = 0;
    return z;
  }
  return c->last_cstats;
}

int lk_overflow(const lk_core *c) {
  if (c == 0)
    return 0;
  return c->overflow;
}

void lk_overflow_clear(lk_core *c) {
  if (c == 0)
    return;
  c->overflow = 0;
}

int32_t lk_motion_pos(const lk_core *c) {
  if (c == 0)
    return 0;
  return c->reg.motion.pos_steps;
}

int lk_selection(const lk_core *c) {
  /* THE PAGE OWNS ITS CURSOR READBACK (docs/SCREEN.md, 'The cursor').
   * `c->selection` is one int with three encodings, and this function used to
   * decode all three itself: a `c->screen == LK_SCREEN_HOME` test, then a
   * capability test ('a LK_PARAM_CURSOR row without LK_CAP_LIST is the grid'),
   * then the legacy field as the fall-through. The decode now lives with the
   * unit that WRITES each encoding — HOME's sector, BROWSE's grid index, the
   * packed PLAYLIST panes and the plain row int — and the reader asks the page
   * table's slot (src/screens/layout.h lk_screen_cursor, resolved in
   * src/layers.c).
   *
   * NOTHING ABOUT THE VALUE CHANGES: each page's readback returns exactly what
   * this function returned for it before, so the wasm export
   * (lk_wasm_selection), every frame hash, the save blob's i16 layout
   * (src/save.c) and sizeof(lk_core) are unmoved. */
  return (int)lk_screen_cursor(c);
}

int lk_home_selection(const lk_core *c) {
  if (c == 0)
    return -1;
  return (int)c->home_sel;
}

/* HOME's sector count and absolute angle select (see leafos_core.h).
 * Implemented HERE — next to the dispatcher — so the wasm bridge (which
 * the parity gate syntax-checks with only the gfx include dir) never
 * includes a the generated view header: the table stays behind the core API. */
int lk_home_sector_count(void) { return (int)LK_NAV_SECTOR_COUNT; }

int lk_home_select_bam(lk_core *c, int32_t clock_bam) {
  lk_nav_resolve_hit_t hit;
  int32_t w = clock_bam % 65536;
  if (c == 0)
    return -1;
  if (w < 0)
    w += 65536;
  hit = lk_nav_resolve((uint8_t)LK_SCREEN_HOME, (uint16_t)w,
                         (uint8_t)LK_NAV_ZONE_RING);
  if (hit.kind != (uint8_t)LK_NAV_RESOLVE_SECTOR)
    return (int)c->home_sel;
  c->home_sel = hit.sector;
  return (int)c->home_sel;
}

int lk_screen(const lk_core *c) {
  if (c == 0)
    return 0;
  return (int)c->screen;
}

/* Battery level/charging readback. Returns 1 when a sample has arrived, 0 when
 * the level is UNKNOWN — and in that case writes nothing through the out
 * pointers, so a caller cannot mistake a zeroed variable for a flat battery.
 * Both out-pointers accept NULL. */
int lk_battery(const lk_core *c, int *pct, int *charging) {
  if (c == 0 || c->battery_known == 0u)
    return 0;
  if (pct != 0)
    *pct = (int)c->battery_pct;
  if (charging != 0)
    *charging = c->battery_charging != 0u ? 1 : 0;
  return 1;
}

/* Volume 0..255 (u8 in the save blob). The wheel owns the only writer once the
 * context parameter lands; this is the read parents and the indicator use. */
int lk_volume(const lk_core *c) {
  if (c == 0)
    return 0;
  return c->volume;
}

/* ── Refusals ─────────────────────────────────────────────────────────────
 * The label table is the ONE source of the words: the panel draws them and the
 * wasm readback hands the same characters to a host, so a console log and the
 * screen can never disagree about what went wrong. */
const char *lk_reason_text(int code) {
  switch (code) {
  case LK_REASON_NONE:
    return "";
  case LK_REASON_BAD_BLOB:
    return "SAVE UNREADABLE";
  case LK_REASON_BAD_VERSION:
    return "SAVE TOO NEW";
  case LK_REASON_BAD_SAVE:
    return "NO ROOM";
  case LK_REASON_OUT_OF_RANGE:
    return "OUT OF RANGE";
  case LK_REASON_EMPTY_CRATE:
    return "NO RECORDS";
  case LK_REASON_NO_RING:
    return "NOT HERE";
  case LK_REASON_PACK:
    /* The CLASS, not the code: the hub has one line and the specific reason
     * (bad magic, truncated, no art) is lk_pack_status_name's, read back by a
     * host through lk_wasm_pack_status. Two readers, one source each. */
    return "PACK REFUSED";
  case LK_REASON_QUEUE_END:
    /* NEXT/PREV with repeat OFF at an end. Four words so it fits the hub's
     * line like every other refusal; the entry that was playing is still
     * playing, which is what the sentence means. */
    return "END OF QUEUE";
  case LK_REASON_NO_QUEUE:
    /* PLAYLIST's LOAD, with no transport queue reachable from this build
     * (leafos_core.h lk_playlist_load_row states the gap and its one-line
     * close). Two words, so it cannot be mistaken for the settings blob's. */
    return "NO QUEUE";
  case LK_REASON_NO_CATALOG:
    /* LIKED is a bitset over RECORD index; without the catalog reader there is
     * no record -> (release, track) map. The row still shows its count. */
    return "NO CATALOG MAP";
  case LK_REASON_PLAYLIST_FULL:
    /* A playlist refused an append at its 64-entry bound — the queue's own
     * capacity (leafos_user.h), so this is "full", not "broken". */
    return "PLAYLIST FULL";
  default:
    return "REFUSED";
  }
}

void lk_refuse(lk_core *c, int code) {
  if (c == 0 || code == (int)LK_REASON_NONE)
    return;
  c->reason = (uint8_t)code;
  c->reason_ticks = LK_REASON_TICKS;
}

int lk_reason(const lk_core *c) {
  if (c == 0)
    return (int)LK_REASON_NONE;
  return (int)c->reason;
}

int lk_hint_ticks(const lk_core *c) {
  if (c == 0)
    return 0;
  return (int)c->hint_ticks;
}

int lk_reason_ticks(const lk_core *c) {
  if (c == 0)
    return 0;
  return (int)c->reason_ticks;
}

/* Seek: the normalised track position the wheel scrubs on PLAYING. */
#define LK_CURSOR_FULL_TURN_DEGREES 360

int lk_seek(const lk_core *c) {
  if (c == 0)
    return 0;
  return (int)c->seek;
}

void lk_seek_set(lk_core *c, int v) {
  int accepted;
  int dur, before, after;
  int64_t degrees;

  if (c == 0)
    return;
  before = lk_media_position(c);
  /* An out-of-range seek still clamps, but the jump belongs to an ACCEPTED
   * transport command: a refused FF/REWIND must not move the tab, bump the
   * generation the presentation layer watches, or animate. */
  accepted = v >= 0 && v <= LK_SEEK_MAX;
  if (v < 0)
    v = 0;
  if (v > LK_SEEK_MAX)
    v = LK_SEEK_MAX;
  c->seek = (uint8_t)v;
  if (!accepted)
    return;
  dur = lk_media_duration(c);
  if (dur <= 0)
    return;
  /* The element's position follows the accepted seek BEFORE the cursor
   * target is derived: both the arc and the host's time answer must name
   * the new sample on the command's own frame. The tab is the authority:
   * a short track or a clamped/unchanged seek can move `seek` without moving
   * `position`, and that is NOT a jump to publish. */
  lk_pb_position_from_seek(c);
  after = lk_media_position(c);
  if (after == before)
    return;
  degrees = ((int64_t)LK_CURSOR_FULL_TURN_DEGREES * (int64_t)after) /
            (int64_t)dur;
  if (degrees < 0)
    degrees = 0;
  else if (degrees > LK_CURSOR_FULL_TURN_DEGREES - 1)
    degrees = LK_CURSOR_FULL_TURN_DEGREES - 1;
  (void)lk_motion_cursor_jump(c, (int32_t)(degrees << 16));
}

void lk_volume_set(lk_core *c, int v) {
  if (c == 0)
    return;
  if (v < 0)
    v = 0;
  if (v > 255)
    v = 255;
  c->volume = v;
}

uint32_t lk_tick_index(const lk_core *c) {
  if (c == 0)
    return 0;
  return c->tick;
}
