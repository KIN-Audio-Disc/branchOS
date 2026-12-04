/* albatross_binding.h — the TEST-ONLY projection of Albatross state into
 * leafOS. The transport itself is compiled from noctilio's one authority; this
 * adapter contains no state machine and adds no leafOS ABI.
 *
 * Two boundaries are explicit here:
 *   - milliseconds are converted to whole seconds by named functions; the
 *     transport's -1 (UNKNOWN) stays -1 and is never coerced to 0;
 *   - the user image has no resume field, so a test-only pair of PLAYLISTS
 *     carries the canonical key and the last position through lk_user_save /
 *     lk_user_load. This is a fixture encoding, not a product format.
 */
#ifndef LEAFOS_ALBATROSS_BINDING_H
#define LEAFOS_ALBATROSS_BINDING_H

#include <stdint.h>

#include "leafos_core.h"
#include "leafos_user.h"
#include "noctilio/noctilio_transport.h"

/* -1 for UNKNOWN (the transport's sentinel and leafOS's media sentinel),
 * otherwise whole seconds by explicit integer division. */
int alb_duration_ms_to_s(int64_t ms);
int alb_position_ms_to_s(int64_t ms);

/* Project the authority's current facts. Refuses (returns 0) when a loaded
 * track has an unknown position: leafOS has no position sentinel, so it must
 * not invent 0:00 from one. Returns 1 on a projection. */
int alb_project_media(lk_core *c, const noctilio_transport_state_t *state);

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
