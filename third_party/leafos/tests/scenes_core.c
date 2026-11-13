/* scenes_core.c — the RUNNER for the scene registries. The scenes themselves
 * are rows in tests/scenes_expect.c: one op stream plus the frame it commits.
 *
 * WHY THE OP STREAM MOVED OUT. Until this change each scene was a C function
 * here (scene_boot, scene_rotate_seam, ...), so a scene's intent and its
 * committed number lived in different files and neither could be read as a
 * table. Now the steps are data — SCE_IDLE / SCE_ROTATE / SCE_TAP / ... — and
 * this file is the one interpreter that runs them. Determinism is unchanged
 * (D5): a scene is still a pure function of its log, with no clock and no RNG,
 * which is exactly what makes a step list a sufficient definition.
 *
 * The seam scene builds its ROTATE deltas through the HOST shim
 * (host/sim_input.h lk_wheel_observe) — the core under test only ever sees
 * pre-unwrapped integers. */
#include "scenes_core.h"

#include "scenes_expect.h"
#include "sim_input.h"
#include "cd.h"

static lk_event ev_rotate(int16_t d) {
  lk_event e;
  e.type = (uint16_t)LK_EV_ROTATE;
  e.a = d;
  e.b = 0;
  e.c = 0;
  return e;
}

static lk_event ev_tap(int16_t target) {
  lk_event e;
  e.type = (uint16_t)LK_EV_TAP;
  e.a = target;
  e.b = 0;
  e.c = 0;
  return e;
}

static void idle(lk_core *c, int n) {
  int i;
  for (i = 0; i < n; i++)
    lk_tick(c, 0, 0);
}

/* One step list, run in order. A step that cannot complete (a save that
 * returns nothing, a load the core refuses) STOPS the scene, the way the
 * hand-written bodies returned early: the frame that follows is then the
 * frame of the failure, and the scene's own pin fails by name. */
static void run_steps(const sce_expect *row, lk_core *c) {
  static uint8_t blob[64]; /* the save blob: CORE state (LK01), scene-local */
  lk_wheel_cursor wheel;
  int wheel_ready = 0;
  int i;

  for (i = 0; i < row->step_count; i++) {
    const sce_step *st = &row->steps[i];
    switch ((sce_step_op)st->op) {
    case SCE_STEP_IDLE:
      idle(c, (int)st->n);
      break;
    case SCE_STEP_ROTATE: {
      int k;
      for (k = 0; k < (int)st->n; k++) {
        lk_event e = ev_rotate(st->a);
        lk_tick(c, &e, 1);
      }
      break;
    }
    case SCE_STEP_TAP: {
      lk_event e = ev_tap(st->a);
      lk_tick(c, &e, 1);
      break;
    }
    case SCE_STEP_LONGPRESS: {
      lk_event e;
      e.type = (uint16_t)LK_EV_LONGPRESS;
      e.a = st->a;
      e.b = st->b;
      e.c = 0;
      lk_tick(c, &e, 1);
      break;
    }
    case SCE_STEP_WHEEL: {
      lk_event e;
      if (wheel_ready == 0) {
        lk_wheel_cursor_init(&wheel, LK_WHEEL_RANGE);
        wheel_ready = 1;
      }
      e = ev_rotate(lk_wheel_observe(&wheel, (int)st->a));
      lk_tick(c, &e, 1);
      break;
    }
    case SCE_STEP_MENU:
      lk_menu_polar_set(c, (int)st->a);
      break;
    case SCE_STEP_SCREEN:
      lk_screen_request(c, (uint8_t)st->a);
      break;
    case SCE_STEP_CD_PRESET:
      lk_cd_apply_preset(c, (int)st->a, (int)st->b, (int)st->c, (int)st->d);
      break;
    case SCE_STEP_CD_CONFIG:
      lk_cd_config(c, (int)st->a, (int32_t)st->b, (int32_t)st->c, (int)st->d,
                   (int)st->e, (int)st->f);
      break;
    case SCE_STEP_SAVE: {
      uint64_t h1, h2;
      size_t n;
      int rc;
      /* The save blob is CORE state (LK01): the pie's live selection/angle is
       * deliberately outside it (same rule as the wheel and the CD face), so a
       * frame round trip through it is only meaningful with the menu off. The
       * scene says that with its SCE_MENU(0) step, not in a comment here. */
      n = lk_save(c, blob, sizeof(blob));
      if (n == 0)
        return;
      h1 = lk_frame_hash(c);
      idle(c, (int)st->n);
      rc = lk_load(c, blob, n);
      if (rc != 0)
        return;
      h2 = lk_frame_hash(c);
      /* Pin the round trip inside the scene log itself: a mismatch leaves the
       * core past the snapshot instead of restored, so the frame moves. */
      if (h1 != h2) {
        lk_event e = ev_tap(2);
        lk_tick(c, &e, 1);
      }
      break;
    }
    default:
      return;
    }
  }
}

/* ── the registries: the name lists, in the table's own order ─────────────
 *
 * The names are here because tools/kin-emu-core and tests/test_core.c read
 * `core_scene_names[i]` directly. They are NOT a second source of truth: the
 * `scenes-expect-table` row asserts every name and every total against the
 * table, so a registry that drifts from the rows is red, not silent. */
const char *const core_scene_names[] = {
    "boot",       "idle_60",    "rotate_cw", "rotate_seam",
    "tap_toggle", "to_library", "nowplay",   "save_roundtrip",
    "cd_hover",   "cd_spin",
};

const int core_scene_total =
    (int)(sizeof(core_scene_names) / sizeof(core_scene_names[0]));

void core_scene_run(int idx, lk_core *c) {
  const sce_expect *row = sce_expect_scene((int)SCE_GROUP_SCENE_CORE, idx);
  if (row != 0)
    run_steps(row, c);
}

static int name_eq(const char *a, const char *b) {
  while (*a != '\0' && *a == *b) {
    a++;
    b++;
  }
  return *a == *b;
}

int core_scene_index(const char *name) {
  int i;
  for (i = 0; i < core_scene_total; i++) {
    if (name_eq(core_scene_names[i], name))
      return i;
  }
  return -1;
}

const char *const polar_scene_names[] = {
    "polar_enable", "polar_rotate", "polar_settle", "polar_roundtrip",
};

const int polar_scene_total =
    (int)(sizeof(polar_scene_names) / sizeof(polar_scene_names[0]));

void polar_scene_run(int idx, lk_core *c) {
  const sce_expect *row = sce_expect_scene((int)SCE_GROUP_SCENE_POLAR, idx);
  if (row != 0)
    run_steps(row, c);
}

int polar_scene_index(const char *name) {
  int i;
  for (i = 0; i < polar_scene_total; i++) {
    if (name_eq(polar_scene_names[i], name))
      return i;
  }
  return -1;
}
