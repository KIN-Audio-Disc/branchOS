/* test_albatross_binding.c — the host proof that leafOS PROJECTS Albatross
 * instead of owning a second transport.
 *
 * The state machine is compiled from noctilio's src/core/transport.c: every
 * transition below is asked of that one authority. leafOS sees only the four
 * narrow doors named in the dispatch — lk_media_set, lk_audio_current,
 * lk_record_ordinal_current and lk_user_save / lk_user_load — through the
 * fixture adapter. No pack is mounted: the template catalogue is streamed
 * through littlefs and its bytes are not contiguous yet, so the two
 * pack-backed accessors are checked at their no-mount boundary (a key alone
 * must not manufacture a descriptor or a record ordinal).
 *
 * CLAIMS, one CASE line each:
 *   authority        load / play / tick come from noctilio, not a copy here
 *   conversion       the product seam converts ms <-> s; -1 stays -1, never 0
 *   media            a loaded key's duration and elapsed time reach lk_media_set
 *   refusals         unresolved pair, unbound authority and UNKNOWN time write
 *                    no media bytes and name the reason
 *   toggle           PLAYING / PAUSED project one bit; IDLE / UNAVAILABLE refuse
 *   current-record   the SAME key is the core's current entry; the pack-backed
 *                    accessors refuse it without a catalog instead of guessing
 *   user-roundtrip   key + last position survive save -> fresh core -> load ->
 *                    save -> fresh core -> load, byte-identically
 *
 * The core lifecycle is the repo's existing one: a zeroed static arena and
 * lk_init, with a separate arena per live core (no second init/shutdown helper).
 * Host code: libc and printf are fine; this binary is never linked into wasm.
 */
#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "albatross_binding.h"
#include "leafos_core.h"
#include "leafos_pack.h"
#include "leafos_user.h"
#include "noctilio/noctilio_transport.h"

static const noctilio_track_key_t KEY = {0x4B494E55u, 7u}; /* KINU, track 7 */
static const int64_t DURATION_MS = 65000;
static const int64_t ELAPSED_MS = 4200;
static const int DURATION_S = 65;
static const int ELAPSED_S = 4;

static uint8_t g_arena_a[LK_CORE_ARENA_BYTES];
static uint8_t g_arena_b[LK_CORE_ARENA_BYTES];
static int g_failures;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("CHECK FAILED: %s\n", (msg));                                     \
      g_failures++;                                                            \
    } else {                                                                   \
      printf("ok: %s\n", (msg));                                               \
    }                                                                          \
  } while (0)

static void case_name(const char *name) { printf("CASE %s\n", name); }

static lk_core *fresh(uint8_t *arena, size_t bytes) {
  memset(arena, 0, bytes);
  return lk_init(arena, bytes, &LK_PROFILE_KIN_BASE);
}

static noctilio_transport_state_t loaded_state(void) {
  noctilio_transport_state_t s = noctilio_transport_init();
  s = noctilio_transport_load(s, KEY, DURATION_MS);
  s = noctilio_transport_play(s);
  s = noctilio_transport_tick(s, ELAPSED_MS);
  return s;
}

static void check_media(lk_core *c, const char *label) {
  char msg[160];
  snprintf(msg, sizeof(msg), "%s: duration is 65 whole seconds", label);
  CHECK(lk_media_duration(c) == DURATION_S, msg);
  snprintf(msg, sizeof(msg), "%s: position is the authority's 4 s", label);
  CHECK(lk_media_position(c) == ELAPSED_S, msg);
}

int main(void) {
  noctilio_transport_state_t state;
  lk_core *a;
  lk_core *b;
  lk_audio_desc_t desc;
  lk_audio_desc_t poison;
  noctilio_track_key_t recovered_key;
  int64_t recovered_pos;
  uint8_t image[LK_USER_IMAGE_BYTES];
  uint8_t image2[LK_USER_IMAGE_BYTES];
  uint32_t needed = 0u;
  uint32_t needed2 = 0u;
  int32_t rc;

  /* ── the authority, not a copied six-state table ─────────────────────── */
  case_name("authority");
  state = noctilio_transport_init();
  CHECK(noctilio_transport_status(&state) == NOCTILIO_TRANSPORT_IDLE,
        "authority: init is IDLE");
  CHECK(state.duration_ms == NOCTILIO_TRANSPORT_UNKNOWN_MS,
        "authority: init's duration is UNKNOWN (-1)");
  state = noctilio_transport_load(state, KEY, DURATION_MS);
  CHECK(noctilio_transport_status(&state) == NOCTILIO_TRANSPORT_LOADING,
        "authority: load moves to LOADING");
  CHECK(noctilio_transport_has_track(&state) &&
            state.track.release_id == KEY.release_id &&
            state.track.track_no == KEY.track_no,
        "authority: the canonical key is the one installed");
  CHECK(state.duration_ms == DURATION_MS && state.position_ms == 0,
        "authority: load installs the duration and a zero position");
  state = noctilio_transport_play(state);
  CHECK(noctilio_transport_is_playing(&state),
        "authority: play moves LOADING to PLAYING");
  state = noctilio_transport_tick(state, ELAPSED_MS);
  CHECK(state.position_ms == ELAPSED_MS &&
            noctilio_transport_status(&state) == NOCTILIO_TRANSPORT_PLAYING,
        "authority: a 4200 ms tick lands at 4200 ms");

  /* ── explicit time conversion ────────────────────────────────────────── */
  case_name("conversion");
  CHECK(alb_duration_ms_to_s(NOCTILIO_TRANSPORT_UNKNOWN_MS) == -1,
        "conversion: an UNKNOWN duration stays -1");
  CHECK(alb_position_ms_to_s(NOCTILIO_TRANSPORT_UNKNOWN_MS) == -1,
        "conversion: an UNKNOWN position stays -1");
  CHECK(alb_duration_ms_to_s(DURATION_MS) == DURATION_S &&
            alb_position_ms_to_s(ELAPSED_MS) == ELAPSED_S,
        "conversion: 65000 ms / 4200 ms are 65 s / 4 s");
  CHECK(lk_alb_s_to_ms(DURATION_S) == DURATION_MS &&
            lk_alb_s_to_ms(ELAPSED_S) == (ELAPSED_MS / 1000) * 1000,
        "conversion: whole seconds re-enter the authority as signed ms");
  CHECK(lk_alb_s_to_ms(-1) == NOCTILIO_TRANSPORT_UNKNOWN_MS &&
            lk_alb_ms_to_s((int64_t)INT_MAX * 1000 + 1000) == -1,
        "conversion: -1 and an overflowing ms value stay UNKNOWN");
  {
    noctilio_transport_state_t unknown =
        noctilio_transport_load(noctilio_transport_init(), KEY, -7);
    CHECK(unknown.duration_ms == NOCTILIO_TRANSPORT_UNKNOWN_MS,
          "conversion: the authority normalises a negative duration to -1");
    CHECK(alb_duration_ms_to_s(unknown.duration_ms) == -1,
          "conversion: that normalised -1 is NOT 0 s");
  }

  /* ── the media projection and the current-record boundary ───────────── */
  case_name("media");
  a = fresh(g_arena_a, sizeof(g_arena_a));
  CHECK(a != 0, "media: the existing lk_init lifecycle carves the arena");
  CHECK(alb_project_media(a, &state) == 1,
        "media: the loaded authority projects through lk_media_set");
  check_media(a, "media");
  CHECK(lk_seek(a) == 16, "media: the derived seek follows the 4 s of 65 s");

  case_name("refusals");
  {
    lk_alb_facts_t facts;
    facts.status = NOCTILIO_TRANSPORT_PLAYING;
    facts.has_track = 1u;
    facts.release_id = KEY.release_id;
    facts.track_no = KEY.track_no;
    facts.position_ms = 0;
    facts.duration_ms = DURATION_MS;
    CHECK(lk_alb_bind(a, 0) == LK_ALB_ARG_REFUSED,
          "refusals: a missing snapshot is ARG_REFUSED");
    facts.has_track = 0u;
    CHECK(lk_alb_bind(a, &facts) == LK_ALB_NO_AUTHORITY,
          "refusals: no loaded track is NO_AUTHORITY");
    facts.has_track = 1u;
    facts.status = NOCTILIO_TRANSPORT_IDLE;
    CHECK(lk_alb_bind(a, &facts) == LK_ALB_NO_AUTHORITY,
          "refusals: IDLE is NO_AUTHORITY, not paused playback");
    facts.status = NOCTILIO_TRANSPORT_UNAVAILABLE;
    CHECK(lk_alb_bind(a, &facts) == LK_ALB_NO_AUTHORITY &&
              strcmp(lk_alb_refusal_name(LK_ALB_NO_AUTHORITY), "NO_AUTHORITY") == 0,
          "refusals: UNAVAILABLE names NO_AUTHORITY");
    facts.status = NOCTILIO_TRANSPORT_PLAYING;
    facts.release_id = 0u;
    CHECK(lk_alb_bind(a, &facts) == LK_ALB_UNRESOLVED_PAIR,
          "refusals: a zero release id is UNRESOLVED_PAIR");
    facts.release_id = KEY.release_id;
    facts.track_no = 0u;
    CHECK(lk_alb_bind(a, &facts) == LK_ALB_UNRESOLVED_PAIR,
          "refusals: a zero track number is UNRESOLVED_PAIR");
    facts.track_no = KEY.track_no;
    facts.position_ms = NOCTILIO_TRANSPORT_UNKNOWN_MS;
    CHECK(lk_alb_bind(a, &facts) == LK_ALB_UNKNOWN_TIME &&
              strcmp(lk_alb_refusal_name(LK_ALB_UNKNOWN_TIME), "UNKNOWN_TIME") == 0,
          "refusals: an UNKNOWN position is UNKNOWN_TIME, never 0:00");
    check_media(a, "refusals");
  }

  case_name("toggle");
  if (lk_playing(a) != 0)
    lk_pb_toggle(a);
  CHECK(lk_alb_project_playing(a, NOCTILIO_TRANSPORT_PAUSED) == 0 &&
            lk_playing(a) == 0,
        "toggle: a PAUSED authority answer projects the paused bit");
  CHECK(alb_project_status(a, NOCTILIO_TRANSPORT_PLAYING) == 1 &&
            lk_playing(a) != 0,
        "toggle: a PLAYING answer flips the core once through the product seam");
  CHECK(lk_alb_project_playing(a, NOCTILIO_TRANSPORT_IDLE) == LK_ALB_NO_AUTHORITY &&
            lk_playing(a) != 0,
        "toggle: IDLE refuses without inventing a flip");
  CHECK(lk_alb_project_playing(a, NOCTILIO_TRANSPORT_UNAVAILABLE) ==
            LK_ALB_NO_AUTHORITY && lk_playing(a) != 0,
        "toggle: UNAVAILABLE refuses without inventing a flip");

  case_name("current-record");
  CHECK(alb_set_current_key(a, state.track) == 1,
        "current-record: the key installs as the core's transport entry");
  CHECK(lk_queue_count(a) == 1 && lk_queue_release(a) == (int32_t)KEY.release_id,
        "current-record: the queue names the authority's release id");
  CHECK(lk_queue_track(a) == (int)KEY.track_no,
        "current-record: that entry has the authority's track number");
  memset(&desc, 0xA5, sizeof(desc));
  poison = desc;
  CHECK(lk_audio_current(a, &desc) == 0,
        "current-record: no pack mounted means no audio descriptor");
  CHECK(memcmp(&desc, &poison, sizeof(desc)) == 0,
        "current-record: the refusal writes no descriptor bytes");
  CHECK(lk_record_ordinal_current(a) == -1,
        "current-record: no catalog means NO record ordinal");
  CHECK(lk_record_ordinal_current(a) != (int32_t)KEY.track_no,
        "current-record: a track number is never mistaken for an ordinal");
  check_media(a, "current-record");

  case_name("unknown-media");
  b = fresh(g_arena_b, sizeof(g_arena_b));
  CHECK(b != 0, "unknown-media: a second core has its own arena");
  state = noctilio_transport_load(noctilio_transport_init(), KEY, -1);
  CHECK(alb_project_media(b, &state) == 1,
        "unknown-media: an unmeasured duration still projects");
  CHECK(lk_media_duration(b) == -1,
        "unknown-media: leafOS keeps UNKNOWN, it does not become 0:00");
  CHECK(lk_media_position(b) == 0 && lk_seek(b) == 0,
        "unknown-media: the known position of 0 s is the authority's own");

  /* ── user image round trip, with two independent cores ──────────────── */
  case_name("user-roundtrip");
  a = fresh(g_arena_a, sizeof(g_arena_a));
  state = loaded_state();
  CHECK(a != 0 && alb_project_media(a, &state) == 1,
        "user-roundtrip: source core carries the projected media view");
  CHECK(alb_set_current_key(a, state.track) == 1,
        "user-roundtrip: source core carries the canonical key");
  rc = alb_resume_save(a, &state);
  CHECK(rc == LK_USER_OK, "user-roundtrip: the fixture resume is written");
  rc = lk_user_save(a, 0, 0u, &needed);
  CHECK(rc == LK_USER_OK && needed == (uint32_t)LK_USER_IMAGE_BYTES,
        "user-roundtrip: the size query names the fixed image");
  rc = lk_user_save(a, image, (uint32_t)sizeof(image), &needed);
  CHECK(rc == LK_USER_OK && needed == (uint32_t)sizeof(image),
        "user-roundtrip: lk_user_save writes the caller's image");

  b = fresh(g_arena_b, sizeof(g_arena_b));
  CHECK(b != 0 && lk_user_load(b, image, needed) == LK_USER_OK,
        "user-roundtrip: a fresh core loads the saved image");
  recovered_key.release_id = 0u;
  recovered_key.track_no = 0u;
  recovered_pos = 0;
  rc = alb_resume_read(b, &recovered_key, &recovered_pos);
  CHECK(rc == LK_USER_OK && recovered_key.release_id == KEY.release_id &&
            recovered_key.track_no == KEY.track_no,
        "user-roundtrip: the canonical key survives the image bytes");
  CHECK(recovered_pos == ELAPSED_MS / 1000,
        "user-roundtrip: the last position survives in whole seconds");
  /* Resume through the authority again: the persisted seconds become ms at
   * the door, never a second state machine or a copied struct. */
  state = noctilio_transport_load(noctilio_transport_init(), recovered_key,
                                  DURATION_MS);
  /* A resume restores the position; it does not silently start audio. Seeking
   * from LOADING lands in PAUSED by the authority's own rule. */
  state = noctilio_transport_seek(state, lk_alb_s_to_ms((int)recovered_pos));
  CHECK(state.position_ms == lk_alb_s_to_ms((int)recovered_pos) &&
            noctilio_transport_status(&state) == NOCTILIO_TRANSPORT_PAUSED,
        "user-roundtrip: the authority resumes in PAUSED at the saved seconds");
  CHECK(alb_project_media(b, &state) == 1,
        "user-roundtrip: the resumed state drives the fresh core's media");
  check_media(b, "user-roundtrip");
  rc = lk_user_save(b, image2, (uint32_t)sizeof(image2), &needed2);
  CHECK(rc == LK_USER_OK && needed2 == needed &&
            memcmp(image, image2, needed) == 0,
        "user-roundtrip: save -> load -> save is byte-identical");

  a = fresh(g_arena_a, sizeof(g_arena_a));
  CHECK(a != 0 && lk_user_load(a, image2, needed2) == LK_USER_OK,
        "user-roundtrip: the second image loads on a clean core too");
  recovered_key.release_id = 0u;
  recovered_key.track_no = 0u;
  recovered_pos = 0;
  CHECK(alb_resume_read(a, &recovered_key, &recovered_pos) == LK_USER_OK &&
            recovered_key.release_id == KEY.release_id &&
            recovered_key.track_no == KEY.track_no &&
            recovered_pos == ELAPSED_S,
        "user-roundtrip: key and position survive the second load");

  if (g_failures == 0)
    printf("ALBATROSS_BINDING all gates green\n");
  return g_failures == 0 ? 0 : 1;
}
