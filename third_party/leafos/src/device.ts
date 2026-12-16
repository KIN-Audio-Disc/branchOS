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

/* The core's queue repeat modes (leafos_core.h LK_QUEUE_REPEAT_*), restated
 * because a page names the mode it wants, not a number it guessed. */
export const REPEAT_OFF: i32 = 0;
export const REPEAT_ALL: i32 = 1;
export const REPEAT_ONE: i32 = 2;

export class Device {
  /* PLAY / PAUSE, wherever the sketch is. The addressless tap this used to
   * send is the core's legacy wire, and its toggle branch needs a screen whose
   * transport is a DRAWN control (LK_CAP_TRANSPORT, PLAYING alone): on HOME it
   * popped, on BROWSE it entered the first release, and on a list screen it
   * REFUSED with NO_RING. `togglePlay()` is the transport's own flip with no
   * screen in the way, and it answers the state it left. */
  togglePlay(): void { sk.togglePlay(); }

  /* NEXT / PREV: the queue cursor first, the release when the cursor cannot
   * move (the catalogue is the fallback transport). -1 means it did not move
   * — repeat OFF at an edge, or no queue — and the core has armed its refusal,
   * so the page shows END OF QUEUE rather than pretending the track changed. */
  nextTrack(): void { sk.queueNext(); }
  prevTrack(): void { sk.queuePrev(); }

  /* LIKED is the USER IMAGE bitset, keyed by RECORD index. `recordCurrent()`
   * is the entry the catalogue owner NAMED for the transport's current entry,
   * re-validated on every read; -1 means unnamed, and the core's own hold path
   * REFUSES rather than guessing — the page cursor is a sector or a cell, and
   * liking by it writes a different, persisted song. */
  like(): void {
    const rec: i32 = sk.recordCurrent();
    if (rec >= 0) sk.likedToggle(rec);
  }

  /* The seek AXIS is position only, and the relative form reads the live value
   * inside one verb (the core's own readback), so no caller mirrors it. */
  seek(steps: i32): void { sk.seekSet(sk.seekValue() + steps); }

  /* The remainder of the transport surface: the repeat mode (an out-of-range
   * mode is IGNORED by the core, so a page reads queueRepeat() back rather
   * than assuming), the USER's scrub taken exactly once (-1 = nothing
   * pending), and the queue's own entry. */
  setRepeat(mode: i32): void { sk.queueSetRepeat(mode); }
  takeScrub(): i32 { return sk.seekTake(); }

  /* The remaining write axes the core exports. `reportMedia` is the ELEMENT's
   * clock and belongs to the host, not to a sketch: only the element knows a
   * duration, and a sketch that invented one would print a total nobody
   * measured. */
  setVolume(v: i32): void { sk.volumeSet(v); }
  reportMedia(duration: i32, position: i32): void { sk.mediaSet(duration, position); }
  advance(releaseId: i32, trackNo: i32): void { sk.playbackAdvance(releaseId, trackNo); }
}
