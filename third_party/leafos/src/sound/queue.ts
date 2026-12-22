/* sound/queue.ts — the pure leafOS queue machine (Shape A).
 *
 * Owns the bounded playback order: up to QUEUE_CAPACITY canonical
 * (release_id, track_no) pairs, the cursor, the repeat mode and the launch
 * context kind. The host supplies candidate entries as facts and executes the
 * audible move; this machine decides what "next", "prev" and "the edge" mean.
 * Nothing here allocates after init, reads a clock or uses a float.
 *
 * State tuple: (entries[0..count-1], cursor, repeat off|all|one, context
 * none|release|playlist|queue|history|single). Cursor -1 means "no cursor";
 * the wire's queue_index is 0xFFFF in that case.
 *
 * Rules (KIN Connect queue.ts, bounded to leafOS):
 *  - next/prev step inside the context: repeat one does not move; repeat off
 *    at an edge does not move and answers QUEUE_END; repeat all wraps when the
 *    context holds more than one entry; an empty context answers NO_QUEUE and
 *    does not move.
 *  - loadContext(entries, context, startPair?) is the one adopting reducer:
 *    candidate entries are staged with loadBegin/loadAppend then committed by
 *    loadContext. A refused staging call makes loadContext a no-op that keeps
 *    the previous queue untouched — never a truncated prefix.
 *  - append/remove/move reshape the list; append makes the context the queue,
 *    remove keeps the context kind, move keeps the current pair under the
 *    cursor.
 *  - every refusal is named with the wire media_refusal enum; local aliases
 *    below name the queue cases (QUEUE_FULL etc. all land on BAD_ARGUMENT
 *    because the wire has one caller-bug code).
 */
import {
  REFUSAL_NONE, REFUSAL_QUEUE_END, REFUSAL_NO_QUEUE, REFUSAL_BAD_ARGUMENT
} from "./transport";

export const QUEUE_CAPACITY: i32 = 64;

export const QUEUE_REPEAT_OFF: u8 = 0;
export const QUEUE_REPEAT_ALL: u8 = 1;
export const QUEUE_REPEAT_ONE: u8 = 2;

export const QUEUE_CONTEXT_NONE: u8 = 0;
export const QUEUE_CONTEXT_RELEASE: u8 = 1;
export const QUEUE_CONTEXT_PLAYLIST: u8 = 2;
export const QUEUE_CONTEXT_QUEUE: u8 = 3;
export const QUEUE_CONTEXT_HISTORY: u8 = 4;
export const QUEUE_CONTEXT_SINGLE: u8 = 5;

export const QUEUE_CURSOR_NONE: i32 = -1;
export const QUEUE_WIRE_INDEX_NONE: u16 = 0xffff;

/* Named queue refusals on the wire enum: the queue-specific names are kept so
 * call sites read as the rule they broke. */
export const QUEUE_FULL: u8 = REFUSAL_BAD_ARGUMENT;
export const QUEUE_RANGE: u8 = REFUSAL_BAD_ARGUMENT;
export const QUEUE_BAD_ENTRY: u8 = REFUSAL_BAD_ARGUMENT;
export const QUEUE_DUPLICATE: u8 = REFUSAL_BAD_ARGUMENT;

export class QueueState {
  private releases: StaticArray<u32> = new StaticArray<u32>(QUEUE_CAPACITY);
  private tracks: StaticArray<u16> = new StaticArray<u16>(QUEUE_CAPACITY);
  /* Load-context staging: a caller stages candidate entries, then commits
   * them with loadContext in one atomic adoption. */
  private candidates: StaticArray<u32> = new StaticArray<u32>(QUEUE_CAPACITY);
  private candidateTracks: StaticArray<u16> = new StaticArray<u16>(QUEUE_CAPACITY);
  private candidateCount: i32 = 0;
  private candidateRefusal: u8 = REFUSAL_NONE;

  count: i32 = 0;
  cursor: i32 = QUEUE_CURSOR_NONE;
  repeatMode: u8 = QUEUE_REPEAT_OFF;
  context: u8 = QUEUE_CONTEXT_NONE;
  refusal: u8 = REFUSAL_NONE;

  reset(): void {
    for (let i: i32 = 0; i < this.count; i++) {
      this.releases[i] = 0;
      this.tracks[i] = 0;
    }
    this.count = 0;
    this.cursor = QUEUE_CURSOR_NONE;
    this.repeatMode = QUEUE_REPEAT_OFF;
    this.context = QUEUE_CONTEXT_NONE;
    this.refusal = REFUSAL_NONE;
    this.candidateCount = 0;
    this.candidateRefusal = REFUSAL_NONE;
  }

  private refuse(code: u8): i32 {
    this.refusal = code;
    return <i32>code;
  }

  private static validPair(releaseId: u32, trackNo: u16): bool {
    return releaseId != 0 && trackNo != 0;
  }

  private indexOf(releaseId: u32, trackNo: u16, limit: i32): i32 {
    for (let i: i32 = 0; i < limit; i++) {
      if (this.releases[i] == releaseId && this.tracks[i] == trackNo) return i;
    }
    return -1;
  }

  /* Stage one candidate entry for the next loadContext. A refused append
   * sticky-fails the whole staging so the commit cannot load a prefix. */
  loadBegin(): void {
    this.candidateCount = 0;
    this.candidateRefusal = REFUSAL_NONE;
  }

  loadAppend(releaseId: u32, trackNo: u16): i32 {
    if (this.candidateRefusal != REFUSAL_NONE) return <i32>this.candidateRefusal;
    if (!QueueState.validPair(releaseId, trackNo)) {
      this.candidateRefusal = REFUSAL_BAD_ARGUMENT;
      this.refusal = REFUSAL_BAD_ARGUMENT;
      return <i32>REFUSAL_BAD_ARGUMENT;
    }
    if (this.candidateCount >= QUEUE_CAPACITY) {
      this.candidateRefusal = QUEUE_FULL;
      this.refusal = QUEUE_FULL;
      return <i32>QUEUE_FULL;
    }
    let duplicate: bool = false;
    for (let i: i32 = 0; i < this.candidateCount; i++) {
      if (this.candidates[i] == releaseId && this.candidateTracks[i] == trackNo)
        duplicate = true;
    }
    if (duplicate) {
      this.candidateRefusal = QUEUE_DUPLICATE;
      this.refusal = QUEUE_DUPLICATE;
      return <i32>QUEUE_DUPLICATE;
    }
    this.candidates[this.candidateCount] = releaseId;
    this.candidateTracks[this.candidateCount] = trackNo;
    this.candidateCount += 1;
    return <i32>REFUSAL_NONE;
  }

  /* Adopt the staged entries as the queue and record the launch context kind.
   * startPair (both non-zero) selects the cursor entry; an absent or unknown
   * start pair leaves the cursor on the first entry. Empty staged entries
   * leave the queue empty with no cursor. Repeat mode is kept. */
  loadContext(contextKind: u8, startRelease: u32, startTrack: u16): i32 {
    if (this.candidateRefusal != REFUSAL_NONE) {
      const err: u8 = this.candidateRefusal;
      this.candidateRefusal = REFUSAL_NONE;
      this.refusal = err;
      return <i32>err;
    }
    if (contextKind > QUEUE_CONTEXT_SINGLE)
      return this.refuse(QUEUE_BAD_ENTRY);
    if ((startRelease == 0) != (startTrack == 0))
      return this.refuse(QUEUE_BAD_ENTRY);
    for (let i: i32 = 0; i < QUEUE_CAPACITY; i++) {
      this.releases[i] = this.candidates[i];
      this.tracks[i] = this.candidateTracks[i];
    }
    this.count = this.candidateCount;
    this.context = contextKind;
    this.cursor = this.count == 0 ? QUEUE_CURSOR_NONE : 0;
    if (this.count > 0 && startRelease != 0) {
      const at: i32 = this.indexOf(startRelease, startTrack, this.count);
      if (at >= 0) this.cursor = at;
    }
    this.candidateCount = 0;
    this.refusal = REFUSAL_NONE;
    return <i32>REFUSAL_NONE;
  }

  /* One step forward through the context. */
  next(): i32 { return this.step(1); }

  /* One step back through the context. */
  prev(): i32 { return this.step(-1); }

  private step(direction: i32): i32 {
    if (this.count == 0) return this.refuse(REFUSAL_NO_QUEUE);
    if (this.cursor < 0 || this.cursor >= this.count) {
      this.cursor = direction > 0 ? 0 : this.count - 1;
      this.refusal = REFUSAL_NONE;
      return <i32>REFUSAL_NONE;
    }
    if (this.repeatMode == QUEUE_REPEAT_ONE) {
      this.refusal = REFUSAL_NONE;
      return <i32>REFUSAL_NONE;
    }
    const target: i32 = this.cursor + direction;
    if (target >= 0 && target < this.count) {
      this.cursor = target;
      this.refusal = REFUSAL_NONE;
      return <i32>REFUSAL_NONE;
    }
    if (this.repeatMode == QUEUE_REPEAT_ALL && this.count > 1) {
      this.cursor = direction > 0 ? 0 : this.count - 1;
      this.refusal = REFUSAL_NONE;
      return <i32>REFUSAL_NONE;
    }
    /* The edge under repeat off (or a single-entry repeat-all context) is a
     * stop, not an error that changes the cursor. */
    this.refusal = REFUSAL_QUEUE_END;
    return <i32>REFUSAL_QUEUE_END;
  }

  setRepeat(mode: u8): i32 {
    if (mode > QUEUE_REPEAT_ONE) return this.refuse(QUEUE_BAD_ENTRY);
    this.repeatMode = mode;
    this.refusal = REFUSAL_NONE;
    return <i32>REFUSAL_NONE;
  }

  /* The queue's only cursor mover: index is within 0..count-1. */
  moveCursor(index: i32): i32 {
    if (index < 0 || index >= this.count) return this.refuse(QUEUE_RANGE);
    this.cursor = index;
    this.refusal = REFUSAL_NONE;
    return <i32>REFUSAL_NONE;
  }

  /* Append one entry by hand. The context becomes QUEUE because the queue is
   * no longer the album/playlist it was launched from. */
  append(releaseId: u32, trackNo: u16): i32 {
    if (!QueueState.validPair(releaseId, trackNo)) return this.refuse(QUEUE_BAD_ENTRY);
    if (this.count >= QUEUE_CAPACITY) return this.refuse(QUEUE_FULL);
    if (this.indexOf(releaseId, trackNo, this.count) >= 0) return this.refuse(QUEUE_DUPLICATE);
    this.releases[this.count] = releaseId;
    this.tracks[this.count] = trackNo;
    if (this.count == 0) this.cursor = 0;
    this.count += 1;
    this.context = QUEUE_CONTEXT_QUEUE;
    this.refusal = REFUSAL_NONE;
    return <i32>REFUSAL_NONE;
  }

  /* Remove one entry by index. The cursor follows the remaining entry; a
   * removed current entry parks on the nearest one or no cursor when empty.
   * The context KIND is kept: removing an entry does not change the place. */
  remove(index: i32): i32 {
    if (index < 0 || index >= this.count) return this.refuse(QUEUE_RANGE);
    for (let i: i32 = index; i + 1 < this.count; i++) {
      this.releases[i] = this.releases[i + 1];
      this.tracks[i] = this.tracks[i + 1];
    }
    this.count -= 1;
    this.releases[this.count] = 0;
    this.tracks[this.count] = 0;
    if (this.count == 0) {
      this.cursor = QUEUE_CURSOR_NONE;
    } else if (index < this.cursor) {
      this.cursor -= 1;
    } else if (this.cursor >= this.count) {
      this.cursor = this.count - 1;
    }
    this.refusal = REFUSAL_NONE;
    return <i32>REFUSAL_NONE;
  }

  /* Move one entry in load order; the current pair keeps playing wherever it
   * lands. Both indices are 0..count-1. */
  move(from: i32, to: i32): i32 {
    if (from < 0 || from >= this.count || to < 0 || to >= this.count)
      return this.refuse(QUEUE_RANGE);
    if (from == to) {
      this.refusal = REFUSAL_NONE;
      return <i32>REFUSAL_NONE;
    }
    const keepRelease: u32 = this.cursor >= 0 && this.cursor < this.count
      ? this.releases[this.cursor] : 0;
    const keepTrack: u16 = this.cursor >= 0 && this.cursor < this.count
      ? this.tracks[this.cursor] : 0;
    const movedRelease: u32 = this.releases[from];
    const movedTrack: u16 = this.tracks[from];
    if (from < to) {
      for (let i: i32 = from; i < to; i++) {
        this.releases[i] = this.releases[i + 1];
        this.tracks[i] = this.tracks[i + 1];
      }
    } else {
      for (let i: i32 = from; i > to; i--) {
        this.releases[i] = this.releases[i - 1];
        this.tracks[i] = this.tracks[i - 1];
      }
    }
    this.releases[to] = movedRelease;
    this.tracks[to] = movedTrack;
    if (keepRelease != 0) {
      const at: i32 = this.indexOf(keepRelease, keepTrack, this.count);
      if (at >= 0) this.cursor = at;
    }
    this.refusal = REFUSAL_NONE;
    return <i32>REFUSAL_NONE;
  }

  /* Drop the list and context; keep the repeat mode (KIN Connect clear). */
  clear(): i32 {
    for (let i: i32 = 0; i < this.count; i++) {
      this.releases[i] = 0;
      this.tracks[i] = 0;
    }
    this.count = 0;
    this.cursor = QUEUE_CURSOR_NONE;
    this.context = QUEUE_CONTEXT_NONE;
    this.refusal = REFUSAL_NONE;
    return <i32>REFUSAL_NONE;
  }

  /** Wire queue_index: 0xFFFF when there is no cursor. */
  wireIndex(): u16 {
    return this.cursor >= 0 && this.cursor < this.count
      ? <u16>this.cursor : QUEUE_WIRE_INDEX_NONE;
  }

  hasCursor(): bool { return this.cursor >= 0 && this.cursor < this.count; }

  releaseAt(index: i32): u32 {
    return index >= 0 && index < this.count ? this.releases[index] : 0;
  }

  trackAt(index: i32): u16 {
    return index >= 0 && index < this.count ? this.tracks[index] : 0;
  }

  currentRelease(): u32 {
    return this.hasCursor() ? this.releases[this.cursor] : 0;
  }

  currentTrack(): u16 {
    return this.hasCursor() ? this.tracks[this.cursor] : 0;
  }

  /* Invariant helper: index in range when count > 0; cursor none or valid. */
  valid(): bool {
    if (this.repeatMode > QUEUE_REPEAT_ONE) return false;
    if (this.context > QUEUE_CONTEXT_SINGLE) return false;
    if (this.count < 0 || this.count > QUEUE_CAPACITY) return false;
    if (this.count == 0) return this.cursor == QUEUE_CURSOR_NONE;
    return this.cursor >= 0 && this.cursor < this.count &&
           this.releases[this.cursor] != 0 && this.tracks[this.cursor] != 0;
  }
}

/* ONE queue machine for the guest. */
export const QUEUE: QueueState = new QueueState();
