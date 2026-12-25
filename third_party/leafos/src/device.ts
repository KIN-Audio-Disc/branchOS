/* device.ts — the AS-side WRITE surface behind @action targets.
 *
 * ONE VERB, ONE AXIS (the rule KIN Connect's interconnect/playback.ts states,
 * and the reason this file carries no readbacks): a verb here moves exactly one
 * fact, and every READ comes from the core's state record, which the tick
 * rebuilds. `playing()`, `seekValue()` and `selection()` used to live here as a
 * second read door beside World.playing / World.selection — two answers to one
 * question, and the pages already draw from the record. They are gone.
 *
 * The core stays the owner of playback, the USER IMAGE and the playlist: this
 * module only names the verbs it already exports.
 */
import * as sk from "./generated/sketch.generated";
import {
  TRANSPORT, REFUSAL_NONE, SEEK_STEP, CROSSFADE_STEP, CROSSFADE_FADE_MS_PER_UNIT
} from "./sound/transport";
import { QUEUE } from "./sound/queue";
import { syncSoundFacts } from "./world_author";

export { SEEK_STEP, CROSSFADE_STEP, CROSSFADE_FADE_MS_PER_UNIT };

/* The core's queue repeat modes (leafos_core.h LK_QUEUE_REPEAT_*), restated
 * because a page names the mode it wants, not a number it guessed. */
export const REPEAT_OFF: i32 = 0;
export const REPEAT_ALL: i32 = 1;
export const REPEAT_ONE: i32 = 2;

export class Device {
  /* PLAY / PAUSE: the host door is the intent; its answer (0/1, or a negative
   * refusal) feeds the leafOS transport machine as a host fact. */
  togglePlay(): void {
    const answer: i32 = sk.togglePlay();
    TRANSPORT.reportHostPlaying(answer);
    syncSoundFacts();
  }

  /* NEXT / PREV: advance the leafOS queue when it holds entries, then emit the
   * host intent. -1 means the host did not move — repeat OFF at an edge, or no
   * queue — and the page shows END OF QUEUE rather than pretending the track
   * changed. */
  nextTrack(): void {
    TRANSPORT.cancelPendingSeek();
    if (QUEUE.count > 0) QUEUE.next();
    sk.queueNext();
    syncSoundFacts();
  }
  prevTrack(): void {
    TRANSPORT.cancelPendingSeek();
    if (QUEUE.count > 0) QUEUE.prev();
    sk.queuePrev();
    syncSoundFacts();
  }

  /* LIKED is the USER IMAGE bitset, keyed by RECORD index. `recordCurrent()`
   * is the entry the catalogue owner NAMED for the transport's current entry,
   * re-validated on every read; -1 means unnamed, and the core's own hold path
   * REFUSES rather than guessing — the page cursor is a sector or a cell, and
   * liking by it writes a different, persisted song. */
  like(): void {
    const rec: i32 = sk.recordCurrent();
    if (rec >= 0) sk.likedToggle(rec);
  }

  /* SEEK is one command through the ONE transport machine. It validates the
   * loaded track and known duration, arms a bounded pendingSeek and emits
   * sk.seekSet(axis) ONCE; a refusal or a coalesced tap emits nothing. */
  seek(steps: i32): void {
    const refusal: i32 = TRANSPORT.commandSeek(steps);
    if (refusal == <i32>REFUSAL_NONE) {
      const axis: i32 = TRANSPORT.takeSeekCommand();
      if (axis >= 0) sk.seekSet(axis);
    }
    syncSoundFacts();
  }

  /* The remainder of the transport surface: the repeat mode (an out-of-range
   * mode is IGNORED by the core, so a page reads queueRepeat() back rather
   * than assuming), the USER's scrub taken exactly once (-1 = nothing
   * pending), and the queue's own entry. */
  setRepeat(mode: i32): void {
    QUEUE.setRepeat(<u8>(mode & 0xff));
    sk.queueSetRepeat(mode);
    syncSoundFacts();
  }
  takeScrub(): i32 { return sk.seekTake(); }

  /* The remaining write axes the core exports. `reportMedia` is the ELEMENT's
   * clock and belongs to the host, not to a sketch: only the element knows a
   * duration, and a sketch that invented one would print a total nobody
   * measured. */
  setVolume(v: i32): void { sk.volumeSet(v); }
  reportMedia(duration: i32, position: i32): void { sk.mediaSet(duration, position); }
  advance(releaseId: i32, trackNo: i32): void { sk.playbackAdvance(releaseId, trackNo); }
}
