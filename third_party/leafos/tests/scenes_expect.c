/* scenes_expect.c — the committed expectations, one row each. READ THIS FIRST.
 *
 * The numbers here were CAPTURED from the tree as it stood before this table
 * replaced the eight local copies (tests/test_core.c, tests/test_frame_golden.c,
 * tests/test_layers.c, tests/test_radial.c, tests/test_text_raster.c,
 * tests/test_pack_bind.c, tests/leafos.test.mjs and tests/scenes_core.c's
 * imperative scene bodies). Every one of them is the value the runner printed
 * on that tree — none is arithmetic, none is a re-baseline. A row that moves is
 * a failure that names the scene, not a number to paste over.
 *
 * The rows below carry, in order: the name, the gate that owns it, whether the
 * design switch may excuse it (SCE_DESIGN) or never may (SCE_CORRECT), the
 * 16-hex frame, and — for a scene — its op stream and its two work numbers
 * (gfx_ops, touched_pixels) plus ONE line saying why the frame is what it is.
 * tests/scenes_expect.h explains why the kind is a field and not "which file
 * the hash sat in".
 *
 * See docs/SCREEN.md for LEAFOS_DESIGN_GOLDENS and tests/leafos.test.mjs for
 * the node half, which parses this file rather than keeping a second copy.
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
/* TAP 1 to PLAYING, settle, TAP 1 again (the play wedge), settle. */
static const sce_step sce_steps_nowplay[] = {
    SCE_TAP(1), SCE_IDLE(35), SCE_TAP(1), SCE_IDLE(40)};
/* Save / drift / load as a scene: the restored frame must equal the snapshot
 * frame, and the step fails the scene's own log if it does not. */
static const sce_step sce_steps_save_roundtrip[] = {
    SCE_MENU(0), SCE_ROTATE(12, 4), SCE_IDLE(10), SCE_SAVE(40)};
/* CD face scenes: menu off, PLAYING requested, the plate armed, then the
 * fast-forward hold (clock 16384, r 100) that reveals it at medallion scale. */
static const sce_step sce_steps_cd_hover[] = {
    SCE_MENU(0), SCE_SCREEN(LK_SCREEN_PLAYING),
    SCE_CD_PRESET(LK_CD_HOVER, 128, 0x17, 42), SCE_LONGPRESS(16384, 100),
    SCE_IDLE(10)};
static const sce_step sce_steps_cd_spin[] = {
    SCE_MENU(0), SCE_SCREEN(LK_SCREEN_PLAYING),
    SCE_CD_CONFIG(1, 1820, 8192, 128, 0x1B, 7), SCE_LONGPRESS(16384, 100),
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
    /* ── the 10 core scenes ─────────────────────────────────────────── */
    SCE_SCENE(boot, SCE_DESIGN, 0x1cc201b9395554f7ull, 18, 120177,
              "one idle tick: the kestrel six-sector ring, play parked"),
    SCE_SCENE(idle_60, SCE_DESIGN, 0x1cc201b9395554f7ull, 18, 120177,
              "60 idle ticks land on boot's frame: the ring is at rest"),
    SCE_SCENE(rotate_cw, SCE_DESIGN, 0x72eae6312c3ed760ull, 18, 121111,
              "8 x ROTATE(+12): the volume sweep, clamped at 255"),
    SCE_SCENE(rotate_seam, SCE_DESIGN, 0x93b60e799f727b62ull, 18, 120289,
              "two grid wrap crossings through the host shim: +5 volume steps"),
    SCE_SCENE(tap_toggle, SCE_DESIGN, 0x7fae15b52ac27137ull, 18, 120177,
              "TAP the back sector at the root: the refusal line, no toggle"),
    SCE_SCENE(to_library, SCE_DESIGN, 0x3dfe76fbdbe0ea44ull, 14, 110510,
              "TAP the browse sector: the BROWSE grid, scrim and back chrome"),
    SCE_SCENE(nowplay, SCE_DESIGN, 0x5f628cdc960e2036ull, 73, 143352,
              "PLAYING at rest: medallion, dividers, rim, scrim, no plate"),
    SCE_SCENE(save_roundtrip, SCE_DESIGN, 0x7a0f8e153144c31eull, 3, 47124,
              "menu off: save, 40 ticks, load restores the snapshot frame"),
    SCE_SCENE(cd_hover, SCE_DESIGN, 0x54e453611e3ed5e6ull, 74, 146750,
              "the HOVER plate under a fast-forward hold, k=1 capture"),
    SCE_SCENE(cd_spin, SCE_DESIGN, 0x215d359e03119d9eull, 74, 146750,
              "the spinning plate under a fast-forward hold, 30 ticks"),
    /* ── the 4 polar scenes ─────────────────────────────────────────── */
    SCE_POLAR(polar_enable, SCE_DESIGN, 0x1cc201b9395554f7ull, 18, 120177,
              "menu on, 10 ticks: the ring parks on a settled item 0"),
    SCE_POLAR(polar_rotate, SCE_DESIGN, 0x72eae6312c3ed760ull, 18, 121111,
              "the same picture as rotate_cw: the menu adds nothing here"),
    SCE_POLAR(polar_settle, SCE_DESIGN, 0x72eae6312c3ed760ull, 18, 121111,
              "120 idle ticks settle onto the park target: still no move"),
    SCE_POLAR(polar_roundtrip, SCE_DESIGN, 0x08065edaaa294f20ull, 3, 46190,
              "menu off leaves no trace: the bare backdrop frame"),
    /* ── the frame pins, drawn by the gate named in column 2 ─────────── */
    SCE_PIN(home_clock, "frame-golden-home-clock", SCE_DESIGN,
            0x6136f2eb5da0b539ull,
            "HOME with the clock on the 17-degree arc, hint cleared"),
    SCE_PIN(playing_refusal, "frame-golden-playing-refusal", SCE_DESIGN,
            0x5b834d934dffd3dcull,
            "PLAYING with NO CATALOG MAP in the centre: the densest text frame"),
    SCE_PIN(home_label_frame, "status-band-label-pin", SCE_DESIGN,
            0xe72c329787bdee62ull,
            "HOME with the six lowercase sector words drawn on the wedge ring"),
    SCE_PIN(radial_armed_flash, "radial-armed-flash-golden", SCE_DESIGN,
            0xdd65bfd5842229dfull,
            "the bezel ring armed one tick: the flash's own accent ink"),
    SCE_PIN(radial_rest, "radial-shadow-off-golden", SCE_DESIGN,
            0xb9b5580acfc66c95ull,
            "the settled ring, shadow off — also the armed-flash gate's rest frame"),
    SCE_PIN(radial_after_turn, "radial-shadow-off-golden", SCE_DESIGN,
            0xe1b5b80b5b28379eull,
            "one +1 turn plus a tick: the shadow is still OFF (unchanged frame)"),
    SCE_PIN(radial_settled, "radial-shadow-off-golden", SCE_DESIGN,
            0xe1b5b80b5b28379eull,
            "settled again after the turn: the same frame as after_turn"),
    SCE_PIN(radial_index_mode, "radial-shadow-off-golden", SCE_DESIGN,
            0x24ef5cc36d3cf705ull,
            "absolute index mode on the current selection: one arched sector"),
    SCE_PIN(radial_turned_back, "radial-shadow-off-golden", SCE_DESIGN,
            0xcda51a37425be351ull,
            "index mode off, two turns back, settled: the shadow-off frame"),
    /* THREE 77 rows pin NO number at all: the hub's mapping is recomputed from
     * the source bytes and the medallion (and its fallback) is checked field by
     * field, so there is no frame hash to own. They appear here anyway, with frame 0, because the
     * design switch's list of excusable gates is read from this table — a
     * second static string array per binary is exactly the duplication this
     * file removes. */
    SCE_PIN(radial_cover_hub_none, "radial-cover-hub", SCE_DESIGN,
            0x0000000000000000ull,
            "no committed frame: the hub's texels are recomputed, not pinned"),
    SCE_PIN(pack_medallion_none, "medallion", SCE_DESIGN,
            0x0000000000000000ull,
            "no committed frame: the medallion is checked field by field"),
    SCE_PIN(pack_medallion_fallback_none, "medallion-fallback", SCE_DESIGN,
            0x0000000000000000ull,
            "no committed frame: the three centre rungs are checked by rung"),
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
    /* OWNER = THE BINARY'S OWN --gate id, because tests/test_pack_bind.c asks
     * the table with the name CMake hands it; its ctest row is "pack-" + that
     * id (CMakeLists.txt). The radial rows use the full ctest name because that
     * binary's gate ids ARE the row names. */
    SCE_PIN(pack_browse_placeholder, "no-mount-golden", SCE_DESIGN,
            0xc07998f1d62f017bull,
            "BROWSE with no pack mounted: the placeholder tiles and chrome"),
    SCE_PIN(pack_playing_placeholder, "no-mount-golden", SCE_DESIGN,
            0x444d03a30920cae5ull,
            "PLAYING with no pack mounted: the BASE disc, rim and pip"),
    SCE_PIN(pack_browse_mounted, "mounted-frames", SCE_DESIGN,
            0xcdb755a26b02048eull,
            "BROWSE with the fixture pack mounted: nine tiles, captions, cursor"),
    SCE_PIN(pack_playing_mounted, "mounted-frames", SCE_DESIGN,
            0x1bc55eaac9f5357bull,
            "PLAYING with the fixture pack mounted: the decoded medallion; "
            "re-based for the dither move (was 0x11d96cc9d77d0b56)"),
    SCE_PIN(bound_playing_synthetic, "golden-frames-core", SCE_DESIGN,
            0xc8292c57c34b9438ull,
            "the nowplay log with the SYNTHETIC face bound, playing"),
    SCE_PIN(bound_paused_synthetic, "golden-frames-core", SCE_DESIGN,
            0x3be2b4445e706943ull,
            "the same core paused: the transport bit moves the frame"),
    /* node:text-playing draws these four on the PUBLISHED module with the real
     * baked Book face, so they are a different picture from the synthetic
     * pair above and are pinned separately. */
    SCE_PIN(bound_nowplay_book, "node:text-playing", SCE_DESIGN,
            0x5cc6795805f460e8ull,
            "bound PLAYING on the wasm module with the Book face: state + time"),
    SCE_PIN(bound_paused_book, "node:text-playing", SCE_DESIGN,
            0xfd23b62e23b9ae7aull,
            "bound PAUSED on the wasm module: the transport bit, same rows"),
    SCE_PIN(bound_cd_hover_book, "node:text-playing", SCE_DESIGN,
            0x6cd1256aa1e36538ull,
            "bound cd_hover on the wasm module: the plate plus both text rows"),
    SCE_PIN(bound_cd_spin_book, "node:text-playing", SCE_DESIGN,
            0xa0ed0b9ca51ad804ull,
            "bound cd_spin on the wasm module: the plate under a live seek arc"),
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
