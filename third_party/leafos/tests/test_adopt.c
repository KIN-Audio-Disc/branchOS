/* test_adopt.c — E1 attach: the wire doors bound to a CALLER's core.
 *
 * WHY THIS FILE EXISTS. src/wasm_bridge.c used to be compiled only for wasm,
 * where it carves its own 307,712 B arena (g_arena) and binds it. A wire-v4
 * creative guest must draw into the CALLER's core instead of duplicating that
 * slab — on the device and in the website's native build — so the same TU is
 * now compiled natively, WITHOUT the arena, and bound by lk_wasm_attach. That
 * makes two cores in one process the failure mode worth proving away, and this
 * file is the proof. The claims, stated once each:
 *
 *   1. NOTHING IS BOUND UNTIL SOMETHING BINDS. Every door refuses before a
 *      bind, so "attached" is a fact a door answers and not an assumption.
 *
 *   2. THE INIT PATH AND THE ATTACH PATH ARE ONE SLOT. lk_wasm_init (wasm) and
 *      lk_wasm_attach (native) are two callers of lk_wasm_bind, and the second
 *      binder is refused BY NAME, whichever path holds the slot. Natively
 *      lk_wasm_init and its arena are compiled out (§2: no second 307 KB
 *      arena), so the INIT half is driven through the SAME binder with the same
 *      owner tag — the function lk_wasm_init calls, not a simulation of it.
 *
 *   3. THE DOORS DRAW INTO THE CALLER'S CORE. Two proofs of the same ownership:
 *      a drawn segment is read back through lk_sketch_frame ON THE CALLER'S OWN
 *      CORE POINTER (same bytes, same address), and a wheel sweep moves the
 *      caller's odometer — lk_motion_pos(the caller's core) is the number the
 *      door reported. A bridge that kept its own copy would answer itself.
 *
 *   4. A SECOND ATTACH IS REFUSED, BY NAME, and it binds nothing: the core it
 *      named still has an untouched odometer.
 *
 *   5. DETACH LEAVES THE DOORS REFUSING. Not one dereference after the release:
 *      the whole surface this build compiles is called with no core bound, each
 *      answering its documented "no core" value, and the caller's core keeps
 *      working on its own. The slot is then free, which is proven by binding it
 *      again and drawing the same frame.
 *
 * Everything is measured on the real core: no golden is re-baselined here. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon_ops.h" /* GFX_OP_OK / GFX_OP_BAD_ARG */
#include "leafos_core.h"  /* lk_core, lk_init, lk_motion_pos, LK_STATE_* */
#include "leafos_sketch.h" /* lk_sketch_frame: the caller-side reference */
#include "leafos_user.h"  /* LK_USER_ERR_ARG */
#include "leafos_wasm.h"  /* the doors, the binder, the native accessors */

static int failures = 0;

#define CHECK(cond, ...)                                                                           \
  do {                                                                                             \
    if (!(cond)) {                                                                                 \
      failures++;                                                                                  \
      printf("CHECK FAILED: ");                                                                    \
      printf(__VA_ARGS__);                                                                         \
      printf("\n");                                                                                \
    }                                                                                              \
  } while (0)

/* Two cores in the TEST's own memory. That is the whole shape of the seam: the
 * bridge owns no arena natively, so the only arenas in the picture are the ones
 * a caller carved. */
static uint8_t arena_a[LK_CORE_ARENA_BYTES];
static uint8_t arena_b[LK_CORE_ARENA_BYTES];

/* The datasheet's maximum angle resolution and a full absolute turn, the sweep
 * the wheel gate drives (tests/leafos.test.mjs): 96 grid steps per turn is the
 * number a second implementation would have to guess. */
#define WHEEL_PERIOD 4080

static void sweep_wheel(void) {
  int i;

  lk_wasm_wheel_cfg(WHEEL_PERIOD, 96, 0);
  for (i = 0; i <= 16; i++)
    (void)lk_wasm_wheel_pos(i * 255, 1);
}

/* Draw one segment through the doors and answer its length. The caller's own
 * lk_sketch_frame is the reference for claim 3. */
static int32_t draw_segment(void) {
  CHECK(lk_wasm_fill(255, 96, 32, 255) == GFX_OP_OK, "fill draws through a door");
  CHECK(lk_wasm_box(10, 12, 40, 24) == GFX_OP_OK, "box draws through a door");
  CHECK(lk_wasm_sketch_flush() == GFX_OP_OK, "flush closes the segment");
  return lk_wasm_sketch_len();
}

/* Claim 5: every door this build compiles, called with no core bound. None of
 * them may dereference, and each answers its own documented "no core" value. */
static void refuse_sweep(void) {
  int32_t len = -1;
  uint8_t *w;
  const uint8_t *r;

  CHECK(lk_wasm_fill(1, 2, 3, 4) == GFX_OP_BAD_ARG, "fill refuses with no core");
  CHECK(lk_wasm_box(0, 0, 1, 1) == GFX_OP_BAD_ARG, "box refuses with no core");
  CHECK(lk_wasm_sketch_flush() == GFX_OP_BAD_ARG, "flush refuses with no core");
  CHECK(lk_wasm_fill(0, 0, 0, 0) == GFX_OP_BAD_ARG, "fill still refuses");
  lk_wasm_tick(); /* a tick with no core is a no-op, not a crash */
  lk_wasm_event(1, 2, 3, 4);
  CHECK(lk_wasm_sketch_len() == 0, "no segment with no core");
  CHECK(lk_wasm_sketch_seq() == -1, "no sequence with no core");
  CHECK(lk_wasm_hash_lo() == 0 && lk_wasm_hash_hi() == 0, "no hash with no core");
  CHECK(lk_wasm_motion_pos() == 0, "no odometer with no core");
  CHECK(lk_wasm_wheel_pos(1000, 1) == 0, "no wheel with no core");
  CHECK(lk_wasm_last_reason() == 0, "no refusal to read with no core");
  CHECK(lk_wasm_save() == 0, "no blob with no core");
  CHECK(lk_wasm_user_size() > 0, "the image size is a constant, not core state");
  CHECK(lk_wasm_sketch_capture_len() == 0, "no capture with no core");
  CHECK(lk_wasm_state_len() == 0, "no state lane with no core");
  CHECK(lk_wasm_state_host(0u, 0) == LK_STATE_REFUSED, "the shell lane refuses");
  /* Two doors have NO g_core guard on purpose (they are one call to a core
   * verb), so the CORE is what answers "no core": black, and the sticky
   * overflow's documented 1. If either dereferenced the released binding, this
   * is where it would show. */
  CHECK(lk_wasm_sketch_color(255, 0, 0, 255) == 0xFF000000u,
        "colour conversion with no core answers black, not a dereference");
  CHECK(lk_wasm_sketch_capture_overflow() == 1,
        "capture overflow with no core answers its documented 1");
  CHECK(lk_wasm_cover_bind(64, 240, 240) == -1, "cover bind refuses");
  CHECK(lk_wasm_pack_bind(64, 4096) == LK_PACK_ERR_ARG, "pack mount refuses");
  CHECK(lk_wasm_text_bind(64, 2, 0, 0, 1000, 800, -200, 0, 16, 0) == -1,
        "metrics bind refuses");
  CHECK(lk_wasm_atlas_bind(64, 8, 8) == -1, "atlas bind refuses");
  CHECK(lk_wasm_playlist_create(64, 4) == LK_USER_ERR_ARG, "playlist refuses");
  CHECK(lk_wasm_replay_ops(64u, 8) == -1, "replay refuses");
  /* The (ptr, len) scratch doors keep their contract with no core too: the
   * region is the bridge's, the CORE is what they are missing. */
  w = lk_wasm_data_write(LK_WASM_DATA_SCRATCH, &len);
  CHECK(w != 0 && len == 8192, "the scratch is a bridge buffer (8,192 B)");
  CHECK(lk_wasm_coverage(0u, 4, 0, 0, 4, 4, 4, 4, 255, 255, 255, 255) ==
            GFX_OP_BAD_ARG,
        "a scratch door refuses with no core, before it reads a byte");
  CHECK(lk_wasm_sketch_capture_set(0u, 8) == GFX_OP_BAD_ARG,
        "the capture door refuses with no core");
  r = lk_wasm_data(LK_WASM_DATA_FRAME, &len);
  CHECK(r == 0 && len == 0, "no frame by address with no core");
  r = lk_wasm_data(LK_WASM_DATA_SKETCH, &len);
  CHECK(r == 0 && len == 0, "no segment by address with no core");
}

int main(void) {
  lk_core *a = lk_init(arena_a, (size_t)sizeof(arena_a), &LK_PROFILE_KIN_BASE);
  lk_core *b = lk_init(arena_b, (size_t)sizeof(arena_b), &LK_PROFILE_KIN_BASE);
  const uint8_t *seg;
  const uint8_t *mine;
  int32_t seg_len = 0;
  int32_t len = 0;
  size_t core_len = 0u;

  CHECK(a != 0 && b != 0, "the test carved two cores");
  if (a == 0 || b == 0)
    return 1;

  /* 1. Nothing is bound until something binds. Natively there is no
   *    lk_wasm_init to bind the module's arena: this build is handed a core. */
  CHECK(lk_wasm_bound() == LK_WASM_OWNER_NONE, "no core is bound at start");
  refuse_sweep();

  /* 2a. THE INIT HALF. lk_wasm_bind IS lk_wasm_init's binder (the wasm build
   *     calls it with this tag) and its arena is compiled out here, so this is
   *     the same call init makes, not a stand-in for it. */
  CHECK(lk_wasm_bind(a, LK_WASM_OWNER_INIT) == LK_WASM_BIND_OK,
        "the init path binds a core");
  CHECK(lk_wasm_bound() == LK_WASM_OWNER_INIT, "the slot says WHO holds it");

  /* 2b. A second core, by either path, is REFUSED BY NAME — including the
   *     attach of the core the init path already bound. */
  CHECK(lk_wasm_attach(b) == LK_WASM_BIND_BY_INIT,
        "attach after the init path is refused, by name");
  CHECK(strcmp(lk_wasm_bind_reason(LK_WASM_BIND_BY_INIT),
               "CORE ALREADY INITED") == 0,
        "the init refusal names itself");
  CHECK(lk_wasm_bind(b, LK_WASM_OWNER_INIT) == LK_WASM_BIND_BY_INIT,
        "a second INIT core is refused too: one slot, one core");
  CHECK(lk_wasm_attach(a) == LK_WASM_BIND_BY_INIT,
        "the already-bound core cannot be re-bound by another path");
  CHECK(lk_wasm_bound() == LK_WASM_OWNER_INIT, "the refusal moved nothing");
  CHECK(lk_motion_pos(b) == 0, "the refused core was never written");
  CHECK(lk_wasm_bind(0, LK_WASM_OWNER_ATTACH) == LK_WASM_BIND_NO_CORE,
        "a null core is refused by name");
  CHECK(lk_wasm_bind(a, 99) == LK_WASM_BIND_BAD_OWNER,
        "an unknown binder is refused by name");
  CHECK(strcmp(lk_wasm_bind_reason(LK_WASM_BIND_NO_CORE), "NO CORE") == 0,
        "the null refusal names itself");

  CHECK(lk_wasm_detach() == 1, "detach releases the init binding");
  CHECK(lk_wasm_bound() == LK_WASM_OWNER_NONE, "the slot is free again");
  CHECK(lk_wasm_detach() == 0, "a second detach releases nothing");

  /* 3. ATTACH, and the doors draw into the CALLER'S core. */
  CHECK(lk_wasm_attach(a) == LK_WASM_BIND_OK, "attach binds the caller's core");
  CHECK(lk_wasm_bound() == LK_WASM_OWNER_ATTACH, "the slot says ATTACH");

  seg_len = draw_segment();
  mine = lk_sketch_frame(a, &core_len);
  CHECK(seg_len > 0, "the door reports a closed segment (%d B)", (int)seg_len);
  CHECK(mine != 0 && core_len > 0u, "the CALLER's core holds a segment");
  CHECK((size_t)seg_len == core_len,
        "the door's length is the caller core's (%d vs %u)", (int)seg_len,
        (unsigned)core_len);
  seg = lk_wasm_data(LK_WASM_DATA_SKETCH, &len);
  CHECK(seg == mine && (size_t)len == core_len,
        "the native accessor names the caller core's own bytes");

  /* 3b. The same ownership through the odometer: one absolute turn is 96 grid
   *     steps, and the number the door reported is the CALLER's state. */
  sweep_wheel();
  CHECK(lk_wasm_motion_pos() == 96, "the door's odometer read is 96 (%d)",
        (int)lk_wasm_motion_pos());
  CHECK(lk_motion_pos(a) == 96,
        "the CALLER's core holds those 96 steps (%d)", (int)lk_motion_pos(a));
  CHECK(lk_motion_pos(b) == 0, "the other core is untouched");

  /* 3c. The frame accessors answer the caller's frame, and its length. */
  CHECK(lk_wasm_frame_len() == LK_WASM_FRAME_BYTES, "the frame length is frozen");
  CHECK(lk_wasm_data(LK_WASM_DATA_FRAME, &len) != 0 && len == LK_WASM_FRAME_BYTES,
        "the frame is reachable by address, at its full length");

  /* 3d. The (ptr, len) doors KEEP their contract in this build: an offset is
   *     measured from the region lk_wasm_data_write names, the bytes inside it
   *     reach the core, and one byte past the region is REFUSED. */
  CHECK(lk_wasm_data_write(LK_WASM_DATA_SCRATCH, &len) != 0 && len == 8192,
        "the scratch region is 8,192 B by address");
  CHECK(lk_wasm_font_face(0, 4, 0, 0, 400, 0) == GFX_OP_OK,
        "an offset inside the scratch reaches the verb");
  CHECK(lk_wasm_font_face(len - 3, 4, 0, 0, 400, 0) == GFX_OP_BAD_ARG,
        "an offset that would leave the scratch is refused");
  CHECK(lk_wasm_font_face(len, 0, 0, 0, 400, 0) == GFX_OP_OK,
        "an empty blob AT the end is still inside it");

  /* 3e. A PAGE door is REFUSED here, not truncated. Natively there is no
   *     linear memory to resolve an offset against, so a door that names one
   *     (cover, pack, metrics, atlas, a playlist name) answers its refusal
   *     instead of casting 64 bits down to 32 and dereferencing the remainder.
   *     A native caller owns its bytes and calls the core's own pointer verb. */
  CHECK(lk_wasm_cover_bind(64, 240, 240) == -1,
        "cover bind refuses an unresolvable page");
  CHECK(lk_wasm_pack_bind(64, 4096) == LK_PACK_ERR_ARG,
        "pack mount refuses an unresolvable page");
  CHECK(lk_wasm_text_bind(64, 2, 0, 0, 1000, 800, -200, 0, 16, 0) == -1,
        "metrics bind refuses an unresolvable page");
  CHECK(lk_wasm_atlas_bind(64, 8, 8) == -1,
        "atlas bind refuses an unresolvable page");
  CHECK(lk_wasm_playlist_create(64, 4) == LK_USER_ERR_ARG,
        "a playlist name cannot be resolved here either");
  CHECK(lk_wasm_text_layout(64, 4, 0, 0, 16, 0, 0) == 0,
        "a string cannot be resolved here either");
  CHECK(lk_wasm_state_host(64u, 4) == LK_STATE_REFUSED,
        "the shell lane cannot be resolved here either");

  /* 4. A SECOND attach is refused by name, and binds nothing. */
  CHECK(lk_wasm_attach(b) == LK_WASM_BIND_BY_ATTACH,
        "a second attach is refused, by name");
  CHECK(strcmp(lk_wasm_bind_reason(LK_WASM_BIND_BY_ATTACH),
               "CORE ALREADY ATTACHED") == 0,
        "the attach refusal names itself");
  CHECK(lk_wasm_bound() == LK_WASM_OWNER_ATTACH, "the refusal moved nothing");
  CHECK(lk_motion_pos(b) == 0, "the refused core is still untouched");
  CHECK(lk_motion_pos(a) == 96, "the bound core still holds its state");

  /* 5. DETACH leaves the doors refusing, and the caller's core still works. */
  CHECK(lk_wasm_detach() == 1, "detach releases the binding");
  CHECK(lk_wasm_bound() == LK_WASM_OWNER_NONE, "nothing is bound");
  refuse_sweep();
  lk_tick(a, 0, 0); /* the core is the CALLER's: detach did not take it away */
  CHECK(lk_motion_pos(a) == 96, "the caller's core kept its state across detach");

  /* The slot is free: binding it again draws into the same core again, which
   * is how a stale pointer would show itself — the same two draws answer the
   * same two lengths, and the bytes are the caller core's. */
  CHECK(lk_wasm_attach(a) == LK_WASM_BIND_OK, "the released slot accepts a bind");
  /* Close the segment 3d's font ops left open, so the two draws below are two
   * segments of the SAME ops: a flush closes what is pending, it never merges. */
  CHECK(lk_wasm_sketch_flush() == GFX_OP_OK, "flush the pending segment");
  seg_len = draw_segment();
  CHECK(seg_len > 0, "the re-bound core draws again (%d B)", (int)seg_len);
  CHECK(draw_segment() == seg_len, "the same draw answers the same length");
  CHECK(lk_wasm_data(LK_WASM_DATA_SKETCH, &len) ==
            lk_sketch_frame(a, &core_len) &&
            (size_t)len == core_len,
        "and the bytes are still the caller core's");
  CHECK(lk_wasm_detach() == 1, "and it releases again");

  if (failures != 0) {
    printf("adopt: FAIL (%d check(s))\n", failures);
    return 1;
  }
  printf("adopt: OK (one core per process: attach binds a caller's core and the "
         "doors draw into it, init and attach are one slot refused by name, "
         "detach leaves every door refusing and the core the caller's)\n");
  return 0;
}
