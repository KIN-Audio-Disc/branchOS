/* scenes_expect.c — the committed expectations, one row each. READ THIS FIRST.
 *
 * The 14 scene rows were CAPTURED from the C-page tree before this table
 * replaced the local copies. After the AS World cutover those pages (and the
 * host-only frame-proof painters) were deleted, so their frames and work
 * numbers are HISTORICAL DATA: kept with their op streams for the record, no
 * longer asserted by any gate. Nothing here was re-baselined to the blank host
 * frame. The pin rows that remain are the live radial pins and the SCE_CORRECT
 * byte/wire records.
 *
 * The rows below carry, in order: the name, the gate that owns it, whether the
 * design switch may excuse it (SCE_DESIGN) or never may (SCE_CORRECT), the
 * 16-hex frame, and — for a scene — its op stream and its two work numbers
 * (gfx_ops, touched_pixels) plus ONE line saying why the frame is what it is.
 * tests/scenes_expect.h states which of those numbers are still asserted.
 *
 * See docs/SCREEN.md for LEAFOS_DESIGN_GOLDENS and tests/expect_table.mjs for
 * the node half, which parses THIS file rather than keeping a second copy.
 * CENSUS NOTE (Phase 4): this is the only C harness file a live test still
 * reads. It is retained on purpose; the other unclaimed C harness files were
 * deleted with the C core. Do not delete this table or hand-edit its pins.
 */
#include "scenes_expect.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cd.h"        /* LK_CD_HOVER */
#include "leafos_core.h" /* LK_SCREEN_*, LK_WHEEL_RANGE */

/* ══ THE CORE SCENES (tests/scenes_core.c runs these op streams) ═════════
 *
 * A scene is a pure function of its steps: no clock, no RNG (D5). The step list
 * IS the scene, so its intent is readable instead of being folded into a
 * function body, and the frame hash beside it is the frame those steps draw. */
static const sce_step sce_steps_boot[] = {SCE_IDLE(1)};
static const sce_step sce_steps_idle_60[] = {SCE_IDLE(60)};
static const sce_step sce_steps_rotate_cw[] = {SCE_ROTATE(12, 8)};
/* Raw wheel readings walk 90 -> 95 -> 2 -> 10 -> 95 on a 96-step grid: the HOST
 * shim unwraps them to +5, +3, +8, -11 (total +5) and the core only ever adds
 * pre-unwrapped integers. Two wrap crossings, one gesture. */
static const sce_step sce_steps_rotate_seam[] = {
    SCE_WHEEL(90), SCE_WHEEL(95), SCE_WHEEL(2), SCE_WHEEL(10), SCE_WHEEL(95)};
/* TAP 0 is the back sector: refused at the root, so the frame carries the
 * refusal line instead of a transport toggle. */
static const sce_step sce_steps_tap_toggle[] = {
    SCE_TAP(0), SCE_IDLE(5), SCE_TAP(0), SCE_IDLE(5)};
/* TAP 1 is the browse sector (kestrel cut): the scene id keeps the old log
 * vocabulary, the screen it lands on is BROWSE. */
static const sce_step sce_steps_to_library[] = {SCE_TAP(1), SCE_IDLE(40)};
/* TAP 1 to BROWSE, settle, TAP 1 again (cell 0 -> PLAYING), settle. */
static const sce_step sce_steps_nowplay[] = {
    SCE_TAP(1), SCE_IDLE(35), SCE_TAP(1), SCE_IDLE(40)};
/* Save / drift / load as a scene: the restored frame must equal the snapshot
 * frame, and the step fails the scene's own log if it does not. */
static const sce_step sce_steps_save_roundtrip[] = {
    SCE_MENU(0), SCE_ROTATE(12, 4), SCE_IDLE(10), SCE_SAVE(40)};
/* CD face scenes: menu off, PLAYING requested, a CD preset/config, then a
 * RING hold on the 12 o'clock sector (clock 0, r 118). PLAYING's back sector
 * declares only TAP, so the hold is a silent fact and the face stays at rest:
 * a ring hold is no longer a transport scrub. The plate-on-scrub contract is
 * exercised directly in tests/test_core.c's medallion-flip block. */
static const sce_step sce_steps_cd_hover[] = {
    SCE_MENU(0), SCE_SCREEN(LK_SCREEN_PLAYING),
    SCE_CD_PRESET(LK_CD_HOVER, 128, 0x17, 42), SCE_LONGPRESS(0, 118),
    SCE_IDLE(10)};
static const sce_step sce_steps_cd_spin[] = {
    SCE_MENU(0), SCE_SCREEN(LK_SCREEN_PLAYING),
    SCE_CD_CONFIG(1, 1820, 8192, 128, 0x1B, 7), SCE_LONGPRESS(0, 118),
    SCE_IDLE(30)};

/* ══ THE POLAR SCENES (menu_polar ON: the HOME pie) ═════════════════════
 *
 * Rotation is the CONTEXT PARAMETER, not the selection (input.c
 * lk_apply_rotation): 48 steps at gain 3 take volume 128 to 272, so the frame
 * pins the CLAMP at 255 as well as the sweep. */
static const sce_step sce_steps_polar_enable[] = {SCE_MENU(1), SCE_IDLE(10)};
static const sce_step sce_steps_polar_rotate[] = {
    SCE_MENU(1), SCE_IDLE(5), SCE_ROTATE(12, 4)};
static const sce_step sce_steps_polar_settle[] = {
    SCE_MENU(1), SCE_IDLE(5), SCE_ROTATE(12, 4), SCE_IDLE(120)};
static const sce_step sce_steps_polar_roundtrip[] = {
    SCE_MENU(1), SCE_IDLE(30), SCE_MENU(0), SCE_IDLE(30)};

/* ══ THE TABLE ═════════════════════════════════════════════════════════
 *
 * ONE ROW PER LINE, name/kind/frame first, so the file reads as a table and
 * `grep 0x` still finds every committed frame in the tree. */
const sce_expect sce_expect_rows[] = {
    /* RE-PINNED for the exact-level sector/spike inks (radial.c
     * sector_ink): sector pixels that repeated composites used to
     * brighten now flatten to the single-composite byte, so the eight
     * HOME frames moved (boot/idle_60/polar_enable
     * 0xc5aab6fba0e70ed6 -> 0x3fe552a110801b59, rotate_cw/polar_rotate
     * 0xa53a9b22c7ed0806 -> 0x322f3d6f2caa6dae, rotate_seam
     * 0xde65f6273c6dfcbf -> 0xd567ac1ed16676d8, tap_toggle
     * 0xcd0f084e1261529c -> 0xda8d9d45d2dcfe41, polar_settle
     * 0x4acfcd043b72b82d -> 0x3caa2a3059affd29). The other six scenes
     * did not move. Values are the runner's own printout. */
    /* ── the 10 core scenes ─────────────────────────────────────────── */
    SCE_SCENE(boot, SCE_DESIGN, 0x3fe552a110801b59ull, 18, 120177,
              "one idle tick: the kestrel six-sector ring, play parked"),
    SCE_SCENE(idle_60, SCE_DESIGN, 0x3fe552a110801b59ull, 18, 120177,
              "60 idle ticks land on boot's frame: the ring is at rest"),
    SCE_SCENE(rotate_cw, SCE_DESIGN, 0x322f3d6f2caa6daeull, 19, 145424,
              "8 x ROTATE(+12): the volume sweep, clamped at 255, wheel overlay on"),
    SCE_SCENE(rotate_seam, SCE_DESIGN, 0xd567ac1ed16676d8ull, 19, 144602,
              "two grid wrap crossings through the host shim: +5 volume steps"),
    SCE_SCENE(tap_toggle, SCE_DESIGN, 0xda8d9d45d2dcfe41ull, 18, 120177,
              "TAP the back sector at the root: the refusal line, no toggle"),
    SCE_SCENE(to_library, SCE_DESIGN, 0xdf8738c14f240475ull, 17, 61498,
              "TAP the browse sector: the BROWSE carousel and back chrome"),
    /* RE-PINNED for the upright time (angle 0 at (120, 170)): the band-
     * pen tangency is gone for X:XX/X:XX, so the PLAYING scenes moved
     * (nowplay 0x5ec01eb9adaa8362 -> 0xc7e4dfd184911c94, cd_hover
     * 0x256b9440fd52b213 -> 0x7528c96bf59949b9, cd_spin
     * 0xa1b439e0d93320f2 -> 0x5a3f1765f471df00). */
    SCE_SCENE(nowplay, SCE_DESIGN, 0xc7e4dfd184911c94ull, 149, 98083,
              "PLAYING at rest: medallion, dividers, rim, no plate"),
    SCE_SCENE(save_roundtrip, SCE_DESIGN, 0x2e3d729bd3afe2feull, 4, 71437,
              "menu off: save, 40 ticks, load restores the snapshot frame"),
    SCE_SCENE(cd_hover, SCE_DESIGN, 0x7528c96bf59949b9ull, 150, 101481,
              "the HOVER CD config at rest after a ring hold (no scrub)"),
    SCE_SCENE(cd_spin, SCE_DESIGN, 0x5a3f1765f471df00ull, 150, 101481,
              "the spinning CD config at rest after a ring hold, 30 ticks"),
    /* ── the 4 polar scenes ─────────────────────────────────────────── */
    SCE_POLAR(polar_enable, SCE_DESIGN, 0x3fe552a110801b59ull, 18, 120177,
              "menu on, 10 ticks: the ring parks on a settled item 0"),
    SCE_POLAR(polar_rotate, SCE_DESIGN, 0x322f3d6f2caa6daeull, 19, 145424,
              "the same picture as rotate_cw: the menu adds nothing here"),
    SCE_POLAR(polar_settle, SCE_DESIGN, 0x3caa2a3059affd29ull, 19, 145424,
              "120 idle ticks settle onto the park target: still no move"),
    SCE_POLAR(polar_roundtrip, SCE_DESIGN, 0xe7eacf34dc1bb1f0ull, 3, 46190,
              "menu off leaves no trace: the bare backdrop frame"),
    /* ── the frame pins, drawn by the gate named in column 2 ─────────── */
    /* The frame-golden and HOME-label pin rows were retired with the C pages:
     * their host-only painters and goldens are deleted, and no blank host frame
     * replaced any of these numbers. */
    SCE_PIN(radial_armed_flash, "radial-armed-flash-golden", SCE_DESIGN,
            0x4783ddeef3e079b2ull,
            "the bezel ring armed one tick: the flash's own accent ink"),
    SCE_PIN(radial_rest, "radial-shadow-off-golden", SCE_DESIGN,
            0xe848d4f72494b2bcull,
            "the settled ring, shadow off — also the armed-flash gate's rest frame"),
    SCE_PIN(radial_after_turn, "radial-shadow-off-golden", SCE_DESIGN,
            0x18b28a1a2e9a3dcdull,
            "one +1 turn plus a tick: the shadow is still OFF (unchanged frame)"),
    SCE_PIN(radial_settled, "radial-shadow-off-golden", SCE_DESIGN,
            0x18b28a1a2e9a3dcdull,
            "settled again after the turn: the same frame as after_turn"),
    SCE_PIN(radial_index_mode, "radial-shadow-off-golden", SCE_DESIGN,
            0x24ef5cc36d3cf705ull,
            "absolute index mode on the current selection: one arched sector"),
    SCE_PIN(radial_turned_back, "radial-shadow-off-golden", SCE_DESIGN,
            0xcf1c82a88a605e2aull,
            "index mode off, two turns back, settled: the shadow-off frame"),
    /* ONE 77 row pins NO number at all: the hub's mapping is recomputed from
     * the source bytes, so there is no frame hash to own. It appears here
     * anyway, with frame 0, because the design switch's list of excusable gates
     * is read from this table — a second static string array per binary is
     * exactly the duplication this file removes. The two pack rows that used
     * to sit beside it were C-page pictures and were retired with them. */
    SCE_PIN(radial_cover_hub_none, "radial-cover-hub", SCE_DESIGN,
            0x0000000000000000ull,
            "no committed frame: the hub's texels are recomputed, not pinned"),
    /* The three node-side BACKEND pins: parity and byte drift, never pixels of
     * a design. The switch must not touch them, which is what SCE_CORRECT is. */
    SCE_PIN(text_run_golden, "text-run-golden", SCE_CORRECT,
            0x3c4defa58e0c52e0ull,
            "FNV-1a over the laid-out RUN BYTES (not pixels): the run ABI"),
    SCE_PIN(text_raster_golden, "text-raster-golden", SCE_CORRECT,
            0xd834de5358b10811ull,
            "the rasterised 'LEAF S' work plane: the sampler's byte drift"),
    SCE_PIN(text_raster_shadow_frame, "text-shadow-determinism", SCE_CORRECT,
            0x7d35b3dd38f7200cull,
            "the same draw with every shadow field exercised: byte drift"),
    /* The four pack frame pins (placeholder and mounted BROWSE/PLAYING) were
     * C-page pictures; mount, state and refusal assertions remain in
     * tests/test_pack_bind.c. No pack frame was re-baselined here. */
    /* The synthetic-face pair (golden-frames-core) and the four Book-face
     * node pins were C-page pictures; they are retired with those pages, not
     * re-baselined to the blank host frame. */
};

const int sce_expect_total =
    (int)(sizeof(sce_expect_rows) / sizeof(sce_expect_rows[0]));

/* ══ lookups ══════════════════════════════════════════════════════════ */

static int sce_same(const char *a, const char *b) {
  if (a == 0 || b == 0)
    return 0;
  while (*a != '\0' && *a == *b) {
    a++;
    b++;
  }
  return *a == *b;
}

const sce_expect *sce_expect_find(const char *name) {
  int i;
  for (i = 0; i < sce_expect_total; i++)
    if (sce_same(sce_expect_rows[i].name, name))
      return &sce_expect_rows[i];
  return 0;
}

uint64_t sce_expect_frame(const char *name) {
  const sce_expect *row = sce_expect_find(name);
  return row == 0 ? 0ull : row->frame;
}

const sce_expect *sce_expect_scene(int group, int idx) {
  int i, seen = 0;
  if (idx < 0)
    return 0;
  for (i = 0; i < sce_expect_total; i++) {
    const sce_expect *row = &sce_expect_rows[i];
    if ((int)row->group != group)
      continue;
    if (seen == idx)
      return row;
    seen++;
  }
  return 0;
}

/* ══ THE DESIGN SWITCH, STATED ONCE ═════════════════════════════════════
 *
 * Four binaries used to carry their own copy of this token parser (and the
 * same comment in four places). It lives here now: opt-in, tokens
 * 1/true/yes/on, unset/empty/unrecognised => enforced. */
#define SCE_DESIGN_ENV "LEAFOS_DESIGN_GOLDENS"
#define SCE_DESIGN_ON "1,true,yes,on"

/* Does `value` equal lowercase `token`, ignoring case and surrounding space?
 * Written out because this build is -ffreestanding and strcasecmp is not
 * declared there. */
static int sce_design_token(const char *value, const char *token) {
  while (*value == ' ' || *value == '\t')
    value++;
  while (*token != '\0') {
    char c = *value;
    if (c >= 'A' && c <= 'Z')
      c = (char)(c - 'A' + 'a');
    if (c != *token)
      return 0;
    value++;
    token++;
  }
  while (*value == ' ' || *value == '\t' || *value == '\n' || *value == '\r')
    value++;
  return *value == '\0';
}

static int sce_design_yes(const char *value) {
  const char *tok = SCE_DESIGN_ON;
  char buf[8];
  size_t n = 0;
  int hit = 0;

  while (!hit) {
    if (*tok == ',' || *tok == '\0') {
      if (n > 0 && n < sizeof(buf)) {
        buf[n] = '\0';
        hit = sce_design_token(value, buf);
      }
      n = 0;
      if (*tok == '\0')
        break;
    } else if (n < sizeof(buf)) {
      buf[n++] = (char)*tok;
    }
    tok++;
  }
  return hit;
}

int sce_design_goldens_on(void) {
  static int cached = -1;
  if (cached < 0) {
    const char *value = getenv(SCE_DESIGN_ENV);
    cached = (value != NULL && sce_design_yes(value)) ? 1 : 0;
  }
  return cached;
}

int sce_row_skippable(const sce_expect *row) {
  if (row == 0)
    return 0;
  /* A correctness pin is never excused, switch or no switch: that is the whole
   * reason the kind is a field. */
  if (row->kind != (uint8_t)SCE_DESIGN)
    return 0;
  return sce_design_goldens_on();
}

int sce_gate_skippable(const char *owner) {
  int i, rows = 0;
  if (owner == 0 || !sce_design_goldens_on())
    return 0;
  for (i = 0; i < sce_expect_total; i++) {
    if (!sce_same(sce_expect_rows[i].owner, owner))
      continue;
    /* One correctness pin under this gate and the whole gate stays enforced —
     * and says so, rather than skipping the design rows around it. */
    if (sce_expect_rows[i].kind != (uint8_t)SCE_DESIGN) {
      printf("GATE %s owns the CORRECTNESS pin '%s': not excusable\n", owner,
             sce_expect_rows[i].name);
      return 0;
    }
    rows++;
  }
  return rows > 0 ? 1 : 0;
}

int sce_gate_owns(const char *owner) {
  int i;
  if (owner == 0)
    return 0;
  for (i = 0; i < sce_expect_total; i++)
    if (sce_same(sce_expect_rows[i].owner, owner))
      return 1;
  return 0;
}

/* ══ THE TABLE'S OWN COHERENCE ══════════════════════════════════════════ */
int sce_expect_problems(void) {
  int i, j, bad = 0;
  for (i = 0; i < sce_expect_total; i++) {
    const sce_expect *row = &sce_expect_rows[i];
    if (row->name == 0 || row->name[0] == '\0') {
      printf("EXPECT row %d has no name\n", i);
      bad++;
    }
    if (row->owner == 0 || row->owner[0] == '\0') {
      printf("EXPECT '%s' has no owning gate\n", row->name);
      bad++;
    }
    if (row->reason == 0 || row->reason[0] == '\0') {
      printf("EXPECT '%s' has no reason: an unexplained number is a guess\n",
             row->name);
      bad++;
    }
    if (row->kind != (uint8_t)SCE_DESIGN && row->kind != (uint8_t)SCE_CORRECT) {
      printf("EXPECT '%s' has kind %u, which is neither DESIGN nor CORRECT\n",
             row->name, (unsigned)row->kind);
      bad++;
    }
    for (j = i + 1; j < sce_expect_total; j++) {
      if (sce_same(row->name, sce_expect_rows[j].name)) {
        printf("EXPECT '%s' appears twice (rows %d and %d): one name, one "
               "expectation\n",
               row->name, i, j);
        bad++;
      }
    }
    if (row->group == (uint8_t)SCE_GROUP_PIN) {
      if (row->steps != 0 || row->step_count != 0) {
        printf("EXPECT '%s' is a pin with an op stream\n", row->name);
        bad++;
      }
    } else {
      if (row->steps == 0 || row->step_count <= 0) {
        printf("EXPECT '%s' is a scene with no op stream\n", row->name);
        bad++;
      } else {
        for (j = 0; j < row->step_count; j++) {
          if (row->steps[j].op > (uint8_t)SCE_STEP_SAVE) {
            printf("EXPECT '%s' step %d has opcode %u outside the vocabulary\n",
                   row->name, j, (unsigned)row->steps[j].op);
            bad++;
          }
        }
      }
      if (row->frame == 0ull) {
        printf("EXPECT '%s' is a scene with no committed frame\n", row->name);
        bad++;
      }
      if (row->gfx_ops <= 0 || row->touched_pixels <= 0) {
        printf("EXPECT '%s' has no committed work numbers (%d ops, %d px)\n",
               row->name, row->gfx_ops, row->touched_pixels);
        bad++;
      }
    }
  }
  return bad;
}
