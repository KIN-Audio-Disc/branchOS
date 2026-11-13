/* scenes_core.h — the scene REGISTRIES (native only).
 * A scene is a row in tests/scenes_expect.c: an op stream plus the frame it
 * commits. This header is the registry the runner, tests/test_core.c and
 * tools/kin-emu-core address by index; the scenes themselves are data, so a
 * scene cannot be read (or re-baselined) away from its number.
 * Each scene inits nothing itself: the runner hands it a fresh core and the
 * scene runs a scripted (events, tick count) log, so the frame is a pure
 * function of the log (D5). The seam scene builds its ROTATE deltas through
 * the HOST shim (lk_host_unwrap) — the core under test only ever sees
 * pre-unwrapped integers. */
#ifndef LEAFOS_CORE_SCENES_H
#define LEAFOS_CORE_SCENES_H

#include "leafos_core.h"

extern const char *const core_scene_names[];
extern const int core_scene_total;

/* Run the scripted log for scene `idx` on an already-init'd core. */
void core_scene_run(int idx, lk_core *c);

/* Index of a scene by name, or -1. */
int core_scene_index(const char *name);

/* Polar menu-layer scenes (menu_polar mode: enable + rotate + settle +
 * disable round-trip). A SEPARATE registry from the 10 core scenes above,
 * held as SCE_GROUP_SCENE_POLAR rows in the same table: coverage today is the
 * native ctest checks in test_core.c (`pnpm core:test`) — per-scene POLAR
 * frame hashes + flag/API/input exact checks — plus the 4 scene names/order
 * asserted in tests/leafos.test.mjs. polar_sel has no state accessor by
 * design (flag + API only), so its selection behaviour rests on the
 * motion/selection exact checks in test_core.c. */
extern const char *const polar_scene_names[];
extern const int polar_scene_total;

/* Run the scripted log for polar scene `idx` on an already-init'd core. */
void polar_scene_run(int idx, lk_core *c);

/* Index of a polar scene by name, or -1. */
int polar_scene_index(const char *name);

#endif /* LEAFOS_CORE_SCENES_H */
