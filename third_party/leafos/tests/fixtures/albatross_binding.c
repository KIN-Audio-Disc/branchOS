/* albatross_binding.c — the host-side projection under test.
 *
 * No transport logic lives here: every state transition is asked of the
 * noctilio authority. This file only NAMES the two conversions and the two
 * doors that are the leafOS boundary. Keeping them here means the C harness can
 * read like the claim it proves, and that no product header grows a resume it
 * does not own.
 */
#include "albatross_binding.h"

#include <limits.h>
#include <string.h>

#include "weaver/weaver.h"

static int ms_to_s(int64_t ms) {
  /* NOCTILIO_TRANSPORT_UNKNOWN_MS is -1, never 0. Any other negative is
   * unmeasured too: refusing it is the same honesty, not a silent clock start.
   * The cast is made only after the range check, so a host ILP32 build cannot
   * wrap a large ms value into a small positive second count. */
  if (ms < 0 || ms > (int64_t)INT_MAX * 1000)
    return -1;
  return (int)(ms / 1000);
}

int alb_duration_ms_to_s(int64_t ms) { return ms_to_s(ms); }
int alb_position_ms_to_s(int64_t ms) { return ms_to_s(ms); }

int alb_project_media(lk_core *c, const noctilio_transport_state_t *state) {
  int duration_s, position_s;
  if (c == 0 || state == 0 || !noctilio_transport_has_track(state))
    return 0;
  position_s = alb_position_ms_to_s(state->position_ms);
  if (position_s < 0)
    return 0; /* leafOS has no unknown POSITION; never invent 0:00 */
  duration_s = alb_duration_ms_to_s(state->duration_ms);
  lk_media_set(c, duration_s, position_s);
  return 1;
}

int alb_set_current_key(lk_core *c, noctilio_track_key_t key) {
  weaver_queue_t *q = lk_transport_queue(c);
  if (q == 0)
    return 0;
  return weaver_append(q, key.release_id, key.track_no) == WEAVER_OK ? 1 : 0;
}

static int32_t make_one(lk_core *c, const char *name, uint32_t len,
                        uint32_t a, uint16_t b) {
  int32_t slot = lk_playlist_create(c, name, len);
  int32_t rc;
  if (slot < 0)
    return slot;
  rc = lk_playlist_append(c, slot, a, b);
  return rc;
}

static int32_t find_one(const lk_core *c, const char *name, uint32_t len) {
  int32_t n = lk_playlist_count(c);
  int32_t i;
  for (i = 0; i < n; i++) {
    lk_user_playlist_info_t info;
    if (lk_playlist_info(c, i, &info) == LK_USER_OK &&
        info.count == 1u && memcmp(info.name, name, len) == 0)
      return i;
  }
  return LK_USER_ERR_EMPTY;
}

int32_t alb_resume_save(lk_core *c, const noctilio_transport_state_t *state) {
  int64_t position_s;
  uint32_t word;
  uint16_t tag;
  int32_t rc;
  if (c == 0 || state == 0 || !noctilio_transport_has_track(state))
    return LK_USER_ERR_ARG;
  rc = make_one(c, ALB_RESUME_KEY_NAME, sizeof(ALB_RESUME_KEY_NAME) - 1u,
                state->track.release_id, state->track.track_no);
  if (rc != LK_USER_OK)
    return rc;
  position_s = alb_position_ms_to_s(state->position_ms);
  if (position_s < 0) {
    word = 0u;
    tag = (uint16_t)ALB_POS_TAG_UNKNOWN;
  } else if (position_s > (int64_t)UINT32_MAX) {
    return LK_USER_ERR_RANGE;
  } else {
    word = (uint32_t)position_s;
    tag = (uint16_t)ALB_POS_TAG_KNOWN;
  }
  return make_one(c, ALB_RESUME_POS_NAME, sizeof(ALB_RESUME_POS_NAME) - 1u,
                  word, tag);
}

int32_t alb_resume_read(const lk_core *c, noctilio_track_key_t *key,
                        int64_t *position_s) {
  lk_user_entry_t entry;
  int32_t slot;
  int32_t rc;
  if (c == 0 || key == 0 || position_s == 0)
    return LK_USER_ERR_ARG;
  slot = find_one(c, ALB_RESUME_KEY_NAME, sizeof(ALB_RESUME_KEY_NAME) - 1u);
  if (slot < 0)
    return slot;
  rc = lk_playlist_entry(c, slot, 0u, &entry);
  if (rc != LK_USER_OK)
    return rc;
  key->release_id = entry.release_id;
  key->track_no = entry.track_no;

  slot = find_one(c, ALB_RESUME_POS_NAME, sizeof(ALB_RESUME_POS_NAME) - 1u);
  if (slot < 0)
    return slot;
  rc = lk_playlist_entry(c, slot, 0u, &entry);
  if (rc != LK_USER_OK)
    return rc;
  if (entry.track_no == (uint16_t)ALB_POS_TAG_KNOWN)
    *position_s = (int64_t)entry.release_id;
  else if (entry.track_no == (uint16_t)ALB_POS_TAG_UNKNOWN)
    *position_s = NOCTILIO_TRANSPORT_UNKNOWN_MS;
  else
    return LK_USER_ERR_LENGTH;
  return LK_USER_OK;
}
