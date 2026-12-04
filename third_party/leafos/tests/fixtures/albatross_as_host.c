/* albatross_as_host.c — the host half of the AS-facing Albatross doors.
 *
 * One line of input is one AS call, replayed in order into a REAL core and a
 * REAL noctilio state. No transport rule is written here: load, seek, the
 * play/pause flip and the time sentinels come from noctilio's authority. The
 * read projections go through tests/fixtures/albatross_binding.c; the flip
 * projects only its resulting is-playing bit into the leafOS core. The guest's
 * own call log is the input, so a wrong key or a coerced -1 in the sketch
 * cannot pass by being replaced with a "correct" value on this side.
 *
 * The only boundary check that is not an authority verb is an UNKNOWN
 * POSITION: noctilio always holds a measured position after load, while
 * leafOS has no position sentinel. The door refuses before projecting, which
 * is the same honesty alb_project_media applies to a state that carried -1.
 *
 * The control door answers 1 (playing), 0 (paused) or -1 (NO_AUTHORITY: IDLE,
 * UNAVAILABLE or no loaded track). It never flips the core twice: the core is
 * toggled only when its own playing bit differs from the authority's. Two
 * test-only commands make that count observable: `corepause` sets the core to
 * the opposite bit (setup, not a projection), and `projections` answers how
 * many flips the door made.
 *
 * This is a test fixture, not a product ABI and not a new pack path: no catalog
 * is mounted, so lk_audio_current refuses and lk_record_ordinal_current is -1.
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "albatross_binding.h"
#include "leafos_core.h"
#include "leafos_pack.h"
#include "leafos_user.h"
#include "leafos_wasm.h"
#include "noctilio/noctilio_transport.h"

#define ALB_AS_RESULT_BYTES 160
#define ALB_AS_MAX_CALLS 64
#define ALB_AS_LINE_BYTES 256
#define ALB_AS_NO_AUTHORITY (-1)
#define ALB_AS_REFUSAL_CODE 7

static uint8_t g_arena_a[LK_CORE_ARENA_BYTES];
static uint8_t g_arena_b[LK_CORE_ARENA_BYTES];
static lk_core *g_core;
static noctilio_transport_state_t g_state;
static int g_loaded;
static int g_projections;

static lk_core *fresh(uint8_t *arena) {
  memset(arena, 0, LK_CORE_ARENA_BYTES);
  return lk_init(arena, LK_CORE_ARENA_BYTES, &LK_PROFILE_KIN_BASE);
}

static void do_load(uint32_t release_id, uint32_t track_no,
                    int64_t duration_ms, int64_t position_ms, char *out) {
  noctilio_track_key_t key;
  noctilio_transport_state_t candidate;
  if (track_no > 0xffffu) {
    snprintf(out, ALB_AS_RESULT_BYTES, "load 0 %" PRIu32 " %" PRIu32 " -1 -1",
             release_id, track_no);
    return;
  }
  key.release_id = release_id;
  key.track_no = (uint16_t)track_no;
  candidate = noctilio_transport_load(noctilio_transport_init(), key, duration_ms);
  if (candidate.position_ms < 0 || position_ms < 0 ||
      !noctilio_transport_has_track(&candidate)) {
    snprintf(out, ALB_AS_RESULT_BYTES,
             "load 0 %" PRIu32 " %" PRIu32 " %" PRId64 " -1",
             release_id, track_no, candidate.duration_ms);
    return;
  }
  /* Seeking from LOADING lands in PAUSED by the authority's own rule; a view
   * that restores a position never silently starts audio. */
  candidate = noctilio_transport_seek(candidate, position_ms);
  if (!alb_project_media(g_core, &candidate) ||
      !alb_set_current_key(g_core, candidate.track)) {
    snprintf(out, ALB_AS_RESULT_BYTES,
             "load 0 %" PRIu32 " %" PRIu32 " %" PRId64 " %" PRId64,
             release_id, track_no, candidate.duration_ms, candidate.position_ms);
    return;
  }
  g_state = candidate;
  g_loaded = 1;
  /* Echo the AUTHORITY's key and times, not the arguments: a caller that
   * sent a different key would show up in this line. */
  snprintf(out, ALB_AS_RESULT_BYTES, "load 1 %" PRIu32 " %u %" PRId64 " %" PRId64,
           g_state.track.release_id, (unsigned)g_state.track.track_no,
           g_state.duration_ms, g_state.position_ms);
}

/* The one control door: ask the AUTHORITY, then project the resulting bit.
 * Status is read first, so PLAYING pauses, LOADING/PAUSED/ENDED play, and
 * IDLE/UNAVAILABLE refuse without touching either state. */
static void do_toggle(char *out) {
  const int before = noctilio_transport_status(&g_state);
  int playing;
  int after;
  if (before == (int)NOCTILIO_TRANSPORT_PLAYING) {
    g_state = noctilio_transport_pause(g_state);
  } else if (before == (int)NOCTILIO_TRANSPORT_LOADING ||
             before == (int)NOCTILIO_TRANSPORT_PAUSED ||
             before == (int)NOCTILIO_TRANSPORT_ENDED) {
    g_state = noctilio_transport_play(g_state);
  } else {
    snprintf(out, ALB_AS_RESULT_BYTES, "toggle %d %d",
             ALB_AS_NO_AUTHORITY, before);
    return;
  }
  after = noctilio_transport_status(&g_state);
  playing = noctilio_transport_is_playing(&g_state) ? 1 : 0;
  if (lk_wasm_playing() != playing) {
    (void)lk_wasm_toggle_play();
    g_projections++;
  }
  snprintf(out, ALB_AS_RESULT_BYTES, "toggle %d %d", playing, after);
}

static void do_unavailable(char *out) {
  g_state = noctilio_transport_unavailable(g_state, ALB_AS_REFUSAL_CODE);
  snprintf(out, ALB_AS_RESULT_BYTES, "unavailable %d",
           noctilio_transport_status(&g_state));
}

static void do_current(char *out) {
  lk_audio_desc_t desc;
  lk_audio_desc_t poison;
  memset(&desc, 0xA5, sizeof(desc));
  poison = desc;
  const int rc = lk_audio_current(g_core, &desc);
  if (memcmp(&desc, &poison, sizeof(desc)) != 0) {
    fprintf(stderr, "alb_as_host: a no-pack refusal wrote descriptor bytes\n");
  }
  snprintf(out, ALB_AS_RESULT_BYTES, "current_audio %d", rc);
}

static void do_resume(char *out) {
  noctilio_track_key_t key;
  int64_t position_s;
  uint8_t image[LK_USER_IMAGE_BYTES];
  uint8_t image2[LK_USER_IMAGE_BYTES];
  uint32_t needed = 0u;
  uint32_t needed2 = 0u;
  int32_t rc;
  int identical;
  if (!g_loaded) {
    snprintf(out, ALB_AS_RESULT_BYTES, "resume 0 0 0 -1 0");
    return;
  }
  rc = alb_resume_save(g_core, &g_state);
  if (rc == LK_USER_OK)
    rc = lk_user_save(g_core, image, (uint32_t)sizeof(image), &needed);
  if (rc == LK_USER_OK) {
    lk_core *b = fresh(g_arena_b);
    if (b != 0 && lk_user_load(b, image, needed) == LK_USER_OK) {
      key.release_id = 0u;
      key.track_no = 0u;
      position_s = -2;
      rc = alb_resume_read(b, &key, &position_s);
      if (rc == LK_USER_OK)
        rc = lk_user_save(b, image2, (uint32_t)sizeof(image2), &needed2);
      identical = rc == LK_USER_OK && needed == needed2 &&
                  memcmp(image, image2, needed) == 0;
      snprintf(out, ALB_AS_RESULT_BYTES, "resume %" PRId32 " %" PRIu32 " %u %" PRId64 " %d",
               rc, key.release_id, (unsigned)key.track_no, position_s,
               identical ? 1 : 0);
      return;
    }
    rc = LK_USER_ERR_ARG;
  }
  snprintf(out, ALB_AS_RESULT_BYTES, "resume %" PRId32 " 0 0 -1 0", rc);
}

int main(int argc, char **argv) {
  char line[ALB_AS_LINE_BYTES];
  char results[ALB_AS_MAX_CALLS][ALB_AS_RESULT_BYTES];
  int count = 0;
  int all = argc > 1 && strcmp(argv[1], "--all") == 0;
  g_core = fresh(g_arena_a);
  if (g_core == 0) {
    fprintf(stderr, "alb_as_host: lk_init refused the core arena\n");
    return 1;
  }
  /* The wasm doors name the bridge's ONE bound core. Attach this same core so
   * the projection goes into the fixture's instance, not a second arena. */
  if (lk_wasm_attach(g_core) != (int32_t)LK_WASM_BIND_OK) {
    fprintf(stderr, "alb_as_host: the wasm bridge refused the core\n");
    return 1;
  }
  while (fgets(line, (int)sizeof(line), stdin) != 0) {
    char out[ALB_AS_RESULT_BYTES];
    unsigned long release_id = 0ul;
    unsigned track_no = 0u;
    long long duration_ms = 0;
    long long position_ms = 0;
    line[strcspn(line, "\r\n")] = '\0';
    out[0] = '\0';
    if (sscanf(line, "load %lu %u %lld %lld", &release_id, &track_no,
               &duration_ms, &position_ms) == 4) {
      do_load((uint32_t)release_id, track_no, (int64_t)duration_ms,
              (int64_t)position_ms, out);
    } else if (strcmp(line, "media_duration") == 0) {
      snprintf(out, sizeof(out), "media_duration %d", lk_media_duration(g_core));
    } else if (strcmp(line, "media_position") == 0) {
      snprintf(out, sizeof(out), "media_position %d", lk_media_position(g_core));
    } else if (strcmp(line, "toggle") == 0) {
      do_toggle(out);
    } else if (strcmp(line, "unavailable") == 0) {
      do_unavailable(out);
    } else if (strcmp(line, "projections") == 0) {
      snprintf(out, sizeof(out), "projections %d", g_projections);
    } else if (strcmp(line, "corepause") == 0) {
      /* Test setup only: make the leafOS core differ from the authority so a
       * projection is required. Not counted as a projection. */
      (void)lk_wasm_toggle_play();
      snprintf(out, sizeof(out), "corepause %d", lk_wasm_playing());
    } else if (strcmp(line, "current_audio") == 0) {
      do_current(out);
    } else if (strcmp(line, "record_ordinal") == 0) {
      snprintf(out, sizeof(out), "record_ordinal %d",
               (int)lk_record_ordinal_current(g_core));
    } else if (strcmp(line, "resume") == 0) {
      do_resume(out);
    } else {
      fprintf(stderr, "alb_as_host: unknown AS door call: %s\n", line);
      return 1;
    }
    if (count >= ALB_AS_MAX_CALLS) {
      fprintf(stderr, "alb_as_host: call log exceeded %d commands\n",
              ALB_AS_MAX_CALLS);
      return 1;
    }
    snprintf(results[count], sizeof(results[count]), "%s", out);
    count++;
  }
  if (count == 0) {
    fprintf(stderr, "alb_as_host: the AS guest called no doors\n");
    return 1;
  }
  if (all) {
    int i;
    for (i = 0; i < count; i++) printf("%s\n", results[i]);
  } else {
    printf("%s\n", results[count - 1]);
  }
  return 0;
}
