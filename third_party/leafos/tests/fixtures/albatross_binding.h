/* albatross_binding.h — the TEST adapter over the leafOS PRODUCT binding.
 * The transport itself is compiled from noctilio's one authority; this header
 * contains no state machine and adds no leafOS ABI. Conversion and the media /
 * toggle projections live in src/playback.c; the fixture only builds one
 * lk_alb_facts_t snapshot from the authority's own readbacks.
 *
 * The user image has no resume field, so a test-only pair of PLAYLISTS carries
 * the canonical key and the last position through lk_user_save / lk_user_load.
 * That encoding is a fixture, not a product format.
 */
#ifndef LEAFOS_ALBATROSS_BINDING_H
#define LEAFOS_ALBATROSS_BINDING_H

#include <stdint.h>

#include "leafos_core.h"
#include "leafos_user.h"
#include "noctilio/noctilio_transport.h"
#include "playback.h"

/* Thin named views of the product conversion, so a test calls the same seam a
 * product host calls. -1 stays -1 in both directions. */
int alb_duration_ms_to_s(int64_t ms);
int alb_position_ms_to_s(int64_t ms);

/* Build one snapshot and ask the product binding to project it. A refusal is
 * returned as 0: no media bytes are written. */
int alb_project_media(lk_core *c, const noctilio_transport_state_t *state);
int alb_project_status(lk_core *c, int status);

/* Install the canonical (release_id, track_no) as the core's current weaver
 * entry WITHOUT mounting a pack. Returns 1 on success. */
int alb_set_current_key(lk_core *c, noctilio_track_key_t key);

/* Persist / read the test resume through the two named playlists. Both return
 * LK_USER_* codes; a read reports -1 seconds for an UNKNOWN position. */
#define ALB_RESUME_KEY_NAME "ALB-KEY"
#define ALB_RESUME_POS_NAME "ALB-POS"
#define ALB_POS_TAG_KNOWN 0x5053u  /* "PS": known whole seconds */
#define ALB_POS_TAG_UNKNOWN 0x5555u /* "UU": no measured position */

int32_t alb_resume_save(lk_core *c, const noctilio_transport_state_t *state);
int32_t alb_resume_read(const lk_core *c, noctilio_track_key_t *key,
                        int64_t *position_s);

#endif /* LEAFOS_ALBATROSS_BINDING_H */
