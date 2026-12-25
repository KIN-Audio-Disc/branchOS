/* albatross.ts — the AS-facing caller surface of the existing host projection.
 *
 * This file does NOT own transport state, a key map or a catalogue. Each verb
 * is one scalar door into the host fixture that asks noctilio's one authority
 * and projects through tests/fixtures/albatross_binding.c: duration/position
 * to lk_media_set, the canonical key to the core's current entry, the
 * pack-backed readbacks and the user-image resume. A sketch that calls these
 * verbs is a caller of that projection, not a second transport.
 *
 * Time is signed milliseconds across this boundary because that is the
 * authority's wire: -1 is UNKNOWN and is never rounded to 0. The host converts
 * to whole seconds at the door; AS does not convert, clamp or remember a time.
 *
 * The doors are deliberately in their own `albatross` import module, NOT the
 * shipped `leafos` sketch surface or its ABI handshake: a host that has not
 * bound the authority cannot instantiate a guest that uses them.
 */

import * as sk from "./generated/sketch.generated";
import { TRANSPORT, REFUSAL_NO_AUTHORITY } from "./sound/transport";
import { QUEUE } from "./sound/queue";
import { syncSoundFacts } from "./world_author";

/** The authority's UNKNOWN sentinel, passed through unchanged. */
export const UNKNOWN_MS: i32 = -1;

/** The control door's named refusal: no authority, or one that cannot flip.
 * 0 and 1 are the authority's resulting is-playing bits, never refusals. */
export const NO_AUTHORITY: i32 = -1;

@external("albatross", "alb_as_load")
declare function rawLoad(releaseId: i32, trackNo: i32, durationMs: i32,
                         positionMs: i32): i32;

@external("albatross", "alb_as_media_duration")
declare function rawMediaDuration(): i32;

@external("albatross", "alb_as_media_position")
declare function rawMediaPosition(): i32;

@external("albatross", "alb_as_toggle")
declare function rawToggle(): i32;

@external("albatross", "alb_as_current_audio")
declare function rawCurrentAudio(): i32;

@external("albatross", "alb_as_record_ordinal")
declare function rawRecordOrdinal(): i32;

@external("albatross", "alb_as_resume")
declare function rawResume(): i32;

/* Three further `albatross` doors belong to the WEBSITE bridge contract. The
 * bridge binds exactly `alb_as_pingpong_start`, `alb_as_pingpong_stop` and
 * `alb_as_pingpong_status`; a host whose pinned wasm lacks the local exports
 * refuses all three with NO_AUTHORITY. Status -1 is inactive, 0/1 is active
 * with the current track; start takes (start_track, fade_ms) as signed i32.
 * They are guest imports only: no core door, no sketch-api row, no handshake.
 */
@external("albatross", "alb_as_pingpong_start")
declare function rawPingpongStart(startTrack: i32, fadeMs: i32): i32;

@external("albatross", "alb_as_pingpong_stop")
declare function rawPingpongStop(): i32;

@external("albatross", "alb_as_pingpong_status")
declare function rawPingpongStatus(): i32;

export class Albatross {
  /* Install a loaded (release_id, track_no) with the authority's times.
   * Returns 1 when the media and current-key projections landed, 0 when the
   * authority has no track or the position is UNKNOWN (leafOS has no unknown
   * POSITION sentinel, so the door refuses instead of inventing 0). */
  load(releaseId: i32, trackNo: i32, durationMs: i32, positionMs: i32): i32 {
    const answer: i32 = rawLoad(releaseId, trackNo, durationMs, positionMs);
    if (answer == 1)
      TRANSPORT.adoptAuthorityLoad(<u32>releaseId, <u16>trackNo, durationMs);
    else
      TRANSPORT.recordRefusal(REFUSAL_NO_AUTHORITY);
    syncSoundFacts();
    return answer;
  }

  /* Legacy whole-second projections behind the host's one-shot doors. They
   * are NOT the ring clock and NOT transport authorities: confirmed host
   * facts arrive through state_host ids 73/74/80 and are adopted by
   * TRANSPORT.adoptHostFacts once per present. Kept only as compatibility
   * readbacks for a host that still binds these two doors. */
  durationSeconds(): i32 { return rawMediaDuration(); }
  positionSeconds(): i32 { return rawMediaPosition(); }

  /* Ask the host to flip play/pause through noctilio's one authority. The
   * answer is 1 (now playing), 0 (now paused) or NO_AUTHORITY; it is a host
   * fact that feeds the leafOS transport machine. */
  toggle(): i32 {
    const answer: i32 = rawToggle();
    TRANSPORT.reportHostPlaying(answer);
    syncSoundFacts();
    return answer;
  }

  /* NEXT / PREV: advance the leafOS queue when it holds entries, clear any
   * in-flight seek, then emit the host intent and publish the transport. */
  next(): i32 {
    TRANSPORT.cancelPendingSeek();
    if (QUEUE.count > 0) QUEUE.next();
    const answer: i32 = sk.queueNext();
    syncSoundFacts();
    return answer;
  }
  prev(): i32 {
    TRANSPORT.cancelPendingSeek();
    if (QUEUE.count > 0) QUEUE.prev();
    const answer: i32 = sk.queuePrev();
    syncSoundFacts();
    return answer;
  }

  /* Pack-backed readbacks, deliberately unmounted here: 0 means no audio
   * descriptor and -1 means no record ordinal. A key alone is not a catalog. */
  currentAudio(): i32 { return rawCurrentAudio(); }
  recordOrdinal(): i32 { return rawRecordOrdinal(); }

  /* Save -> fresh core -> load -> read -> save through the user image. Returns
   * 1 only when the image is byte-identical and the key/position survived. */
  saveResume(): i32 { return rawResume(); }

  /* The WEBSITE bridge's ping-pong pair. Read status before choosing: -1 is
   * inactive, 0/1 active with the current track. Start carries the caller's
   * start track and fade in ms; a host without the bridge answers NO_AUTHORITY
   * (-1). AS owns no loop, current track or fade here. */
  pingpongStatus(): i32 { return rawPingpongStatus(); }
  pingpongStart(startTrack: i32, fadeMs: i32): i32 {
    return rawPingpongStart(startTrack, fadeMs);
  }
  pingpongStop(): i32 { return rawPingpongStop(); }
}
