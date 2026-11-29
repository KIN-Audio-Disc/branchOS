/* scenes_expect.h — THE ONE TABLE of committed frame expectations.
 *
 * WHY THIS FILE EXISTS. Before it, every 16-hex expectation in this tree was a
 * local constant in whichever test binary happened to compare it: the 14 scene
 * hashes in tests/test_core.c, the two coarse frame pins in
 * tests/test_frame_golden.c, HOME's labelled frame in tests/test_layers.c, the
 * six radial frames in tests/test_radial.c, the two raster frames in
 * tests/test_text_raster.c, the four pack frames in tests/test_pack_bind.c and
 * the same scene hashes a second time (plus the text/raster/book-face pins) in
 * tests/leafos.test.mjs. Nobody could answer "what is committed here?" without
 * grepping eight files, and a scene's OP STREAM — the thing that makes its
 * frame what it is — was imperative C in tests/scenes_core.c, so a reviewer
 * could not see a scene's intent without reading a function.
 *
 * WHAT IT OWNS NOW. One row per expectation:
 *
 *   name      what the number is called (the scene id, or the pin's name)
 *   owner     the gate that compares it (a ctest row, or `node:<test>`)
 *   kind      SCE_DESIGN or SCE_CORRECT — see below
 *   frame     the 16-hex RGB222 FNV-1a of the committed frame (0 = the row
 *             asserts no pixel identity); for the 14 scene rows this is now
 *             HISTORICAL — see below
 *   gfx_ops   / touched_pixels: the scene's work numbers (scenes only, -1 for
 *             a bare pin: a pin has no op stream to cost)
 *   steps     the op stream, a readable list of SCE_* steps (scenes only)
 *   reason    ONE line: why this number is what it is
 *
 * THE TWO KINDS, AND WHY A FIELD RATHER THAN A FILE. SCE_DESIGN rows pin the
 * shipped COMPOSITION's pixels: they move when the UI is redesigned, and
 * re-baselining them is a deliberate act in the commit that changes the design.
 * LEAFOS_DESIGN_GOLDENS may excuse those, and only those.
 * SCE_CORRECT rows are correctness pins — parity, byte drift, a wire/op-surface
 * record, pack integrity, library purity. The switch NEVER excuses them, and
 * `sce_gate_skippable()` refuses to excuse a whole gate if even ONE row under
 * that gate is SCE_CORRECT: a mixed gate keeps its full strength and fails
 * loudly rather than half-skipping. Before this file the answer to "is this pin
 * excusable?" was "which file does it live in", which is not a property of the
 * expectation at all.
 *
 * HISTORICAL SCENE VALUES. The frame, gfx_ops and touched_pixels of the 14
 * scene rows were captured from the retired C pages. Those pages and their
 * host-only frame-proof painters are deleted, so the gates no longer assert
 * those numbers: the rows remain with their op streams as the record of what
 * those scenes drew. Do not re-baseline them to the blank host frame; they are
 * history, not a live pin. SCE_CORRECT rows and the live radial pins are still
 * asserted in enforced mode (the radial pins stay excusable in design mode).
 */
#ifndef LEAFOS_SCENES_EXPECT_H
#define LEAFOS_SCENES_EXPECT_H

#include <stdint.h>

/* ── the row ─────────────────────────────────────────────────────────── */
typedef enum {
  SCE_DESIGN = 0, /* composition pixels: the switch may excuse this row */
  SCE_CORRECT = 1 /* correctness: the switch never may */
} sce_kind;

typedef enum {
  SCE_GROUP_SCENE_CORE = 0, /* a core scene (tests/scenes_core.c)          */
  SCE_GROUP_SCENE_POLAR = 1, /* a polar scene (menu_polar mode)            */
  SCE_GROUP_PIN = 2          /* a bare frame pin: the caller draws it      */
} sce_group;

/* The op-stream vocabulary. A scene is a pure function of its steps (D5): no
 * clock, no RNG, so a step list is the whole scene. */
typedef enum {
  SCE_STEP_IDLE = 0,   /* n ticks with no event                         */
  SCE_STEP_ROTATE = 1, /* n ticks, one LK_EV_ROTATE of `a` each         */
  SCE_STEP_TAP = 2,    /* one tick with LK_EV_TAP at sector `a`         */
  SCE_STEP_LONGPRESS = 3, /* one tick with LK_EV_LONGPRESS at (a, b)   */
  SCE_STEP_WHEEL = 4,  /* one tick: raw wheel reading `a`, HOST-shim unwrapped */
  SCE_STEP_MENU = 5,   /* lk_menu_polar_set(a)  (no draw, no tick)      */
  SCE_STEP_SCREEN = 6, /* lk_screen_request(a)  (no draw, no tick)      */
  SCE_STEP_CD_PRESET = 7, /* lk_cd_apply_preset(a=id, b=gain, c=flags, d=seed) */
  SCE_STEP_CD_CONFIG = 8, /* lk_cd_config(a..f)                          */
  SCE_STEP_SAVE = 9    /* save, n ticks, load: the round-trip is the claim */
} sce_step_op;

typedef struct sce_step {
  uint8_t op; /* sce_step_op */
  int16_t a;
  int16_t b;
  int16_t c;
  int16_t d;
  int16_t e;
  int16_t f;
  int16_t n; /* the repeat/tail count the op reads */
} sce_step;

typedef struct sce_expect {
  const char *name;
  const char *owner; /* the gate that compares it */
  uint8_t kind;      /* sce_kind */
  uint8_t group;     /* sce_group */
  uint64_t frame;    /* the committed RGB222 FNV-1a, 0 = no pixel identity */
  int gfx_ops;       /* scenes: the committed op count; pins: -1 */
  int touched_pixels; /* scenes: the committed touched count; pins: -1 */
  const sce_step *steps; /* scenes: the op stream; pins: 0 */
  int step_count;
  const char *reason; /* ONE line: why this number is this number */
} sce_expect;

/* ── the rows, in file order (core scenes, polar scenes, then pins) ──── */
extern const sce_expect sce_expect_rows[];
extern const int sce_expect_total;

/* Step tables, defined next to the rows that read them. The row macros name
 * them by convention (SCE_STEPS(tag) -> sce_steps_<tag>), so a row and its op
 * stream are one thing. */
#define SCE_SCENE(tag, kind, frame, ops, px, reason)                           \
  {                                                                            \
    #tag, "golden-frames-core", (uint8_t)(kind), (uint8_t)SCE_GROUP_SCENE_CORE,\
        (uint64_t)(frame), (ops), (px), sce_steps_##tag,                       \
        (int)(sizeof(sce_steps_##tag) / sizeof(sce_steps_##tag[0])), (reason)   \
  }
#define SCE_POLAR(tag, kind, frame, ops, px, reason)                           \
  {                                                                            \
    #tag, "golden-frames-core", (uint8_t)(kind),                               \
        (uint8_t)SCE_GROUP_SCENE_POLAR, (uint64_t)(frame), (ops), (px),         \
        sce_steps_##tag,                                                       \
        (int)(sizeof(sce_steps_##tag) / sizeof(sce_steps_##tag[0])), (reason)   \
  }
/* One line per pin: name, owner, kind and the 16-hex number first, so the file
 * reads as a table and `grep 0x` still finds every committed frame. */
#define SCE_PIN(tag, owner, kind, frame, reason)                               \
  { #tag, owner, (uint8_t)(kind), (uint8_t)SCE_GROUP_PIN, (uint64_t)(frame),   \
    -1, -1, 0, 0, reason }

/* ── the op stream's step constructors ───────────────────────────────── */
#define SCE_IDLE(n)                                                            \
  { SCE_STEP_IDLE, 0, 0, 0, 0, 0, 0, (int16_t)(n) }
#define SCE_ROTATE(d, n)                                                       \
  { SCE_STEP_ROTATE, (int16_t)(d), 0, 0, 0, 0, 0, (int16_t)(n) }
#define SCE_TAP(a)                                                             \
  { SCE_STEP_TAP, (int16_t)(a), 0, 0, 0, 0, 0, 1 }
#define SCE_LONGPRESS(a, b)                                                    \
  { SCE_STEP_LONGPRESS, (int16_t)(a), (int16_t)(b), 0, 0, 0, 0, 1 }
#define SCE_WHEEL(raw)                                                         \
  { SCE_STEP_WHEEL, (int16_t)(raw), 0, 0, 0, 0, 0, 1 }
#define SCE_MENU(on)                                                           \
  { SCE_STEP_MENU, (int16_t)(on), 0, 0, 0, 0, 0, 0 }
#define SCE_SCREEN(s)                                                          \
  { SCE_STEP_SCREEN, (int16_t)(s), 0, 0, 0, 0, 0, 0 }
#define SCE_CD_PRESET(id, gain, flags, seed)                                   \
  { SCE_STEP_CD_PRESET, (int16_t)(id), (int16_t)(gain), (int16_t)(flags),      \
    (int16_t)(seed), 0, 0, 0 }
#define SCE_CD_CONFIG(enable, step, light, gain, flags, seed)                  \
  { SCE_STEP_CD_CONFIG, (int16_t)(enable), (int16_t)(step), (int16_t)(light),  \
    (int16_t)(gain), (int16_t)(flags), (int16_t)(seed), 0 }
#define SCE_SAVE(tail)                                                         \
  { SCE_STEP_SAVE, 0, 0, 0, 0, 0, 0, (int16_t)(tail) }

/* ── lookups ─────────────────────────────────────────────────────────── */
/* A row by name, or 0. Callers CHECK the result: a missing row is a broken
 * table, not a skipped expectation. */
const sce_expect *sce_expect_find(const char *name);

/* The row's committed frame, or 0 when there is no such row. A convenience for
 * the pin sites, which compare one number and name it in the CHECK. */
uint64_t sce_expect_frame(const char *name);

/* The op stream of scene `group` at `idx` (0 when out of range). The registry
 * order IS the table order, which is what the node gate asserts. */
const sce_expect *sce_expect_scene(int group, int idx);

/* ── the design switch, stated once for every binary ─────────────────── */
/* LEAFOS_DESIGN_GOLDENS: opt-in, tokens 1/true/yes/on, anything else (and
 * unset or empty) leaves every pin enforced. Read once and cached. */
int sce_design_goldens_on(void);

/* Is this ROW excusable right now? Only a SCE_DESIGN row, and only when the
 * switch is on. A SCE_CORRECT row answers 0 in every mode. */
int sce_row_skippable(const sce_expect *row);

/* Is this whole GATE excusable right now? Only if the switch is on AND every
 * row it owns is SCE_DESIGN AND it owns at least one row. A gate that mixes a
 * correctness pin with a design pin keeps its full strength: half-excusing it
 * would be a loosening nobody asked for. */
int sce_gate_skippable(const char *owner);

/* Does any row belong to this gate? A gate with no committed number of its own
 * (a pure property row) still appears in the table, with frame 0 and a reason
 * saying so, which is what keeps the switch's gate list in ONE place instead of
 * a static string array per binary. */
int sce_gate_owns(const char *owner);

/* ── the table's own coherence check (one ctest row) ─────────────────── */
/* Returns the number of problems printed: a duplicate name, an empty reason, a
 * scene with no steps, a step opcode outside the vocabulary, a row with no
 * owner, or a scene registry that disagrees with the table. */
int sce_expect_problems(void);

#endif /* LEAFOS_SCENES_EXPECT_H */
