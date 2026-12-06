/* playback.h — the transport's state machine: the ONE writer of each of its
 * fields. src/input.c routes a gesture to a verb here and writes none of this
 * state itself, so a second input path cannot grow a second definition of
 * "next track" or of "the timeline restarts".
 *
 * Three fields are not here on purpose: `seek` is the wheel's number (input.c
 * writes it, lk_pb_position_from_seek follows it), the scrub window is counted
 * down by the CD face that shows it (src/cd.c), and the flash / parameter
 * clocks belong to the tick. The pending-scrub byte (c->seek_pending) IS
 * armed here: both doors that move the seek by the user's hand call
 * lk_pb_seek_moved, and lk_seek_take is the reader.
 */
#ifndef LK_PLAYBACK_H
#define LK_PLAYBACK_H

#include <stdint.h>

#include "leafos_core.h"

/* Toggle the transport. The CALLER owns the flash: the dev path (menu_polar
 * off) toggles without one, and that difference is the caller's, not this. */
void lk_pb_toggle(lk_core *c);

/* NEXT/PREV: the queue cursor first, the release when the cursor cannot move.
 * 0 when the entry moved, -1 when it could not (a refusal is already armed). */
int lk_pb_step(lk_core *c, int dir);

/* FF/REWIND hold: one seek step and a fresh scrub window. */
void lk_pb_scrub(lk_core *c, int dir);

/* Store (duration, position) in whole seconds; 0xFFFF duration = UNKNOWN. */
void lk_pb_media_store(lk_core *c, uint32_t dur_raw, uint32_t pos_raw);

/* The seek drives the stored position when the duration is known: the wheel's
 * write-back, so the time tab moves before the element answers. */
void lk_pb_position_from_seek(lk_core *c);

/* THE USER MOVED THE SEEK: the ONE setter of the pending scrub, called by the
 * wheel's seek branch and by lk_pb_scrub below, so a third door cannot forget
 * to arm the fact lk_seek_take reads (and lk_pb_retrack clears). */
void lk_pb_seek_moved(lk_core *c);

/* A new track is a new timeline: position 0, duration UNKNOWN. */
void lk_pb_retrack(lk_core *c);

/* ── Albatross → leafOS product binding ─────────────────────────────────
 *
 * The authority stays outside the core. A host hands one snapshot of its
 * facts here; no status machine, key map or clock is copied into leafOS. The
 * snapshot's identity is ONLY the canonical (release_id, track_no) pair —
 * never a second id. The status words match Albatross's stable wire values;
 * they are not a new transport.
 */
#define LK_ALB_IDLE 0
#define LK_ALB_LOADING 1
#define LK_ALB_PLAYING 2
#define LK_ALB_PAUSED 3
#define LK_ALB_ENDED 4
#define LK_ALB_UNAVAILABLE 5

#define LK_ALB_OK 0
#define LK_ALB_UNRESOLVED_PAIR (-1)
#define LK_ALB_NO_AUTHORITY (-2)
#define LK_ALB_UNKNOWN_TIME (-3)
#define LK_ALB_ARG_REFUSED (-4)

typedef struct {
  uint8_t status;
  uint8_t has_track;
  uint32_t release_id;
  uint16_t track_no;
  int64_t position_ms;
  int64_t duration_ms;
} lk_alb_facts_t;

/* The ONE signed-ms ↔ whole-second conversion. -1 (UNKNOWN) survives in both
 * directions; a negative or overflowing value is UNKNOWN, never 0. */
int lk_alb_ms_to_s(int64_t ms);
int64_t lk_alb_s_to_ms(int seconds);

/* Project status + time: one lk_media_set when the pair resolves and the time
 * is measurable, and one lk_pb_toggle ONLY when the core's bit differs from
 * the authority's PLAYING/PAUSED answer. Refusals are named above and write
 * nothing. */
int lk_alb_bind(lk_core *c, const lk_alb_facts_t *facts);
int lk_alb_project_playing(lk_core *c, int status);
const char *lk_alb_refusal_name(int code);

#endif /* LK_PLAYBACK_H */
