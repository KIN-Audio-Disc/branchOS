/* test_core_pack.c - the mounted catalog persists nothing, the user image
 * is a SECOND image, and the wasm handshake is one number.
 *
 * Split out of test_core.c; the checks are unchanged. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gyrfalcon_color.h"
#include "scenes_core.h"
#include "scenes_expect.h"
#include "sim_input.h"
#include "cd.h"
#include "radial.h"
#include "screens/layout.h"
#include "leafos_math.h"
#include "leafos_user.h"
#include "leafos_settings.h"
#include "leafos_wasm.h"
#include "leafos_abi.generated.h"
#include "leafos_nav.h"
#include "playback.h"
#include "harness.h"
#include "core_fixture.h"
/* ── 0b. The mounted catalog persists NOTHING ─────────────────────────────
 *
 * A pack is session state: a pointer into memory the core does not own, the
 * release list derived from it, and one medallion snapshot. So the claims are
 * the ones a determinism reader cares about:
 *
 *  - the 46-byte save blob is BYTE-IDENTICAL before the mount, while a
 *    catalog is mounted, and after it is unmounted — a mounted pack survives
 *    no power cycle and can never be resumed into a dangling window;
 *  - sizeof(lk_core) did not move: the mount lives in the arena TAIL past the
 *    medallion snapshot (leafos_core.h lk_pack_mem), which is why the
 *    exact-size gate still pins 3592 and why a mount cannot grow the struct a
 *    save blob was shaped around;
 *  - a mounted pack DOES move the frame, so the invariant above is not
 *    vacuous.
 *
 * Fixture: the PIN's fixtures/catalog.seed.pack (committed in the submodule).
 * Skipped with a printed reason when the pin is not checked out — this file is
 * also built from tarballs. */
#ifndef LEAFOS_KIN_ENGINES_DIR_BUILD
#define LEAFOS_KIN_ENGINES_DIR_BUILD "third_party/kin-engines"
#endif
#define CORE_PACK_PATH \
  LEAFOS_KIN_ENGINES_DIR_BUILD "/pica/fixtures/catalog.seed.pack"
static uint8_t g_core_pack[1600u * 1024u];

static void check_pack_persists_nothing(void) {
  uint8_t blob_plain[64];
  uint8_t blob_packed[64];
  size_t n0, n1;
  uint32_t len = 0;
  uint64_t h_plain;
  uint64_t h_packed;
  int32_t releases;
  lk_core *a;
  lk_core *b;
  FILE *f;
  int i;

  f = fopen(CORE_PACK_PATH, "rb");
  if (f == 0) {
    printf("CHECK FAILED: fixture pack absent at %s\n", CORE_PACK_PATH);
    lk_test_failures++;
    return;
  }
  len = (uint32_t)fread(g_core_pack, 1, sizeof(g_core_pack), f);
  fclose(f);
  CHECK(len > 0u, "the pinned fixture pack is readable");
  if (len == 0u)
    return;

  CHECK(sizeof(lk_core) == 4304u,
        "the mount lives in the arena tail: sizeof(lk_core) is 4304 after the "
        "2-byte nav_hit radius (+272 pen and 8-deep state stack at 0.7.0, "
        "+216 transform at 0.8.0: "
        "24 live + 8 scopes x 24, +40 pen_rgb888 at 0.9.0-2: lk_pen 8 -> 10 B "
        "in nine copies, +32 stroke_style at c068f08: cap/join/blend in the "
        "pen and its eight snapshots, with alignment; +104 at wire v7: a "
        "12-byte canvas shadow and eight 12-byte scope saves, less 4 B of "
        "reclaimed padding)");

  /* TWO CORES, ONE INPUT LOG (AGENTS.md 2 D5). `a` runs the plain core, `b`
   * runs the same ticks with a catalog mounted. Everything the blob carries —
   * tick, prng, screen, volume, selection, the odometer, held ticks, the
   * browse cursor, the crate count — must be byte-identical, because a pack
   * is a window into memory the core does not own and must never be resumable
   * into a dangling pointer. */
  a = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  b = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
  CHECK(a != 0 && b != 0, "both arenas init");
  if (a == 0 || b == 0)
    return;
  CHECK(lk_pack_mount(b, g_core_pack, len) == LK_PACK_OK, "the pack mounts");
  /* TEN releases at the kin-engines 7d1a33b pin (676,888 B, one real-audio song
   * each); it was 20 releases (1,382,037 B) at 5f4993e. The number is the point:
   * it is what the mount arms crate.count to, and the check below pins that the
   * ONLY persisted byte a mount moves is that count. */
  CHECK(lk_pack_release_count(b) == 10, "ten releases (one song each)");
  releases = lk_pack_release_count(b);
  CHECK(lk_pack_mounted(a) == 0, "the control core is unmounted");
  lk_screen_request(a, (uint8_t)LK_SCREEN_BROWSE);
  lk_screen_request(b, (uint8_t)LK_SCREEN_BROWSE);
  for (i = 0; i < 5; i++) {
    lk_tick(a, 0, 0);
    lk_tick(b, 0, 0);
  }
  n0 = lk_save(a, blob_plain, sizeof(blob_plain));
  n1 = lk_save(b, blob_packed, sizeof(blob_packed));
  CHECK(n0 == 10u + LK_SAVE_LEN + 4u, "the blob is still 46 bytes");
  CHECK(n1 == n0, "and the mounted core writes the same length");
  /* The grid's row count IS persisted (save.c packs crate.count at blob
   * offset 37), and a mount arms it to the catalog's release count — that is
   * what makes every release selectable (src/pack.c lk_pack_mount). So the
   * honest claim is exact rather than absolute: the mounted blob differs from
   * the plain one in THAT byte and in NO other. The bare-aperture-edge
   * re-baseline does not touch this: it moves pixels (the r 118 rim outline),
   * no persisted byte, so this check is unchanged and still reads 1 at 37. */
  {
    size_t i;
    size_t diff = 0;
    size_t at = 0;
    /* The blob is head(10) | payload(32) | crc(4). The PAYLOAD is the state;
     * the CRC is a function of it, so it moves whenever a payload byte moves
     * and says nothing of its own. Count the payload only. */
    for (i = 10u; i < 10u + (size_t)LK_SAVE_LEN; i++) {
      if (blob_plain[i] != blob_packed[i]) {
        diff += 1;
        at = i;
      }
    }
    CHECK(memcmp(blob_plain, blob_packed, 10u) == 0,
          "the blob's head (magic, version, length) does not move");
    printf("PACKSTATE payload_diff_bytes=%u at=%u\n", (unsigned)diff,
           (unsigned)at);
    CHECK(diff == 1u && at == 37u,
          "a mounted catalog changes exactly ONE payload byte (37: the grid's "
          "row count)");
    CHECK(blob_packed[37] == (uint8_t)lk_pack_release_count(b),
          "and its value is the release count");
    CHECK(blob_packed[38] == (uint8_t)lk_setting_get(a, LK_SETTING_CROSSFADE),
          "byte 38 is the registry crossfade value (default 0)");
    CHECK(blob_packed[39] == 0u, "the padding beside it is untouched");
    CHECK(blob_packed[10] == blob_plain[10] && blob_packed[14] == blob_plain[14],
          "tick and prng are the plain core's (same input log)");
  }
  h_plain = lk_frame_hash(a);
  h_packed = lk_frame_hash(b);
  CHECK(h_packed != 0u && h_plain != 0u, "both frames hashed");

  /* Unmount: back to the plain core's frame and the same blob. */
  lk_pack_unmount(b);
  lk_tick(b, 0, 0);
  lk_tick(a, 0, 0);
  n1 = lk_save(b, blob_packed, sizeof(blob_packed));
  n0 = lk_save(a, blob_plain, sizeof(blob_plain));
  CHECK(n1 == n0 && memcmp(blob_plain, blob_packed, n0) == 0,
        "and after the unmount the blob is byte-identical to the plain core's "
        "(the row count is restored)");
  CHECK(lk_frame_hash(b) == lk_frame_hash(a),
        "the unmounted frame is the plain core's frame");
  printf("PACKSTATE blob=%u sizeof_core=%d releases_mounted=%d "
         "plain=0x%016llx packed=0x%016llx\n",
         (unsigned)n0, (int)sizeof(lk_core), (int)releases,
         (unsigned long long)h_plain, (unsigned long long)h_packed);
}

/* ── 0c. THE USER IMAGE IS A SECOND IMAGE (v0.15.0) ───────────────────────
 *
 * The user image (leafos_user.h: LIKED, eight playlists, 64 history sessions)
 * is 4814 bytes over a caller buffer. Two claims follow from "separate", and
 * this check is where they are proved rather than asserted:
 *
 *   1. FILLING IT DOES NOT MOVE ONE SETTINGS BYTE. The LK01 blob is 46 bytes
 *      (10 head + 32 payload + 4 crc) before and after a clock reading, a like,
 *      a playlist with an entry, and a closed history session — byte-identical,
 *      so "persist the playlist" never means "grow the frozen blob".
 *   2. FILLING IT DOES NOT MOVE ONE FRAME BYTE. There is no PLAYLIST and no
 *      HISTORY screen yet (a later stage), so every entry in leafos_user.h is
 *      state-only: the frame hash is unchanged across the same activity.
 *      Committed goldens stay pinned with nothing to re-measure.
 *
 * No tick runs between the two hashes on purpose: the frame depends on the tick
 * index (the medallion angle), so a tick in the middle would prove nothing. */
static void check_user_image_isolated(void) {
  uint8_t blob_before[64];
  uint8_t blob_after[64];
  uint8_t img[LK_USER_IMAGE_BYTES];
  uint32_t need = 0;
  size_t n0, n1;
  uint64_t h_before, h_after;
  lk_core *c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  int i;

  CHECK(c != 0, "the arena inits for the user-image isolation check");
  if (c == 0)
    return;
  for (i = 0; i < 3; i++)
    lk_tick(c, 0, 0);
  h_before = lk_frame_hash(c);
  n0 = lk_save(c, blob_before, sizeof(blob_before));
  CHECK(n0 == 10u + LK_SAVE_LEN + 4u, "the settings blob is 46 bytes");
  CHECK(LK_SAVE_LEN == 32u, "and its payload is still 32 (46 with head + crc)");

  /* Fill the user image as far as one core can in a few calls. */
  CHECK(lk_time_set(c, 1700000000) == LK_USER_OK, "the host clock is set");
  CHECK(lk_liked_toggle(c, 3) == LK_USER_OK, "a record is liked");
  CHECK(lk_playlist_create(c, "MIX", 3) == 0, "a playlist is created");
  CHECK(lk_playlist_append(c, 0, 1u, 2u) == LK_USER_OK, "and gets an entry");
  CHECK(lk_playback_advance(c, 1u, 2u) == LK_USER_OK, "playback advances");
  CHECK(lk_time_set(c, 1700000000 + (int64_t)LK_USER_SESSION_GAP_S) ==
            LK_USER_OK,
        "a host reading 30 minutes on");
  CHECK(lk_history_count(c) == 1, "closes the session into the history");

  h_after = lk_frame_hash(c);
  n1 = lk_save(c, blob_after, sizeof(blob_after));
  CHECK(h_after == h_before,
        "the user image draws nothing: the frame is byte-identical");
  CHECK(n1 == n0 && memcmp(blob_before, blob_after, n0) == 0,
        "and the settings blob is byte-identical too (user state is a SECOND "
        "image, not a grown LK01)");

  /* The second image is real: it saves, it is its own size, and it carries what
   * was just recorded. */
  CHECK(lk_user_image_size() == (uint32_t)LK_USER_IMAGE_BYTES,
        "the user image has its own size");
  CHECK(lk_user_save(c, img, sizeof(img), &need) == LK_USER_OK,
        "and it saves over a caller buffer");
  CHECK(need == (uint32_t)LK_USER_IMAGE_BYTES && sizeof(img) == need,
        "at exactly that size");
  CHECK(img[0] == 'L' && img[1] == 'U' && img[2] == '0' && img[3] == '1',
        "with its own magic (LU01, not LK01)");
  CHECK((img[LK_USER_HEAD_BYTES + LK_USER_OFF_LIKED] & 0x08u) != 0u,
        "and record 3's bit is in the image's LIKED region");
  printf("USERSTATE blob=%u payload=%u image=%u history=%d playlists=%d "
         "frame=0x%016llx blob_moved=0 frame_moved=0\n",
         (unsigned)n1, (unsigned)LK_SAVE_LEN, (unsigned)need,
         (int)lk_history_count(c), (int)lk_playlist_count(c),
         (unsigned long long)h_after);
}

/* ── 0b. THE HANDSHAKE (E2) ───────────────────────────────────────────────
 *
 * The guest (as/entry.ts abi()) and the core (lk_wasm_abi()) answer ONE
 * number from tools/sketch-api.json: the handshake version in the high half,
 * the door count in the low half. It is pinned HERE, beside sizeof(lk_core) ==
 * 4304 in check_pack_persists_nothing(), because both are claims the compiler
 * cannot check: a layout change moves the struct a guest reads through, and a
 * door-table change moves the surface a guest calls, so either one must bump
 * this number in the same commit or this row is red.
 *
 * The row is NOT inside the pack check, which skips when the pin's fixture is
 * absent: a handshake that can be skipped is not a handshake. */
static void check_wasm_handshake(void) {
  printf("HANDSHAKE abi=0x%05x version=%d doors=%d\n",
         (unsigned)lk_wasm_abi(), (int)(lk_wasm_abi() >> 16),
         (int)(lk_wasm_abi() & 0xffff));
  CHECK(lk_wasm_abi() == LK_WASM_ABI,
        "the handshake is the generated door-table number; a lk_core layout "
        "or door-table change bumps tools/sketch-api.json abi and regenerates "
        "both ABI views in the same commit");
}

int main(void) {
  c_cd_perturb_set(getenv("LK_CD_PERTURB") != 0 ? 1 : 0);
  check_wasm_handshake();
  check_pack_persists_nothing();
  check_user_image_isolated();
  if (lk_test_failures != 0) {
    printf("FAILURES: %d\n", lk_test_failures);
    return 1;
  }
  printf("OK core-pack\n");
  return 0;
}
