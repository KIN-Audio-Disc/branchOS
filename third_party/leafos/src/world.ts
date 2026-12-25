/* world.ts — the typed view over the core's OWN state record.
 *
 * There is no block to mirror any more. The core emits the pin's state lanes
 * in record-op order; the host copies core|host into this module and `parse`
 * reads them through src/generated/state.generated.ts, which knows the ids and widths
 * because the pinned table does. Motion arrives in its OWN buffer after a
 * screen request, and `parseMotion` appends it behind the host lane so the
 * same generated walk reads every field. A field this build does not know is
 * skipped by its declared width, so the record can grow without moving this
 * file.
 *
 * NO STATE IS A NAMED ANSWER, not a zero: `parse` reports it, and the fields
 * then hold the DOCUMENTED DEFAULTS below rather than last tick's facts. A
 * page that cannot tell "no record" from "screen 0" would draw HOME from
 * numbers nobody supplied.
 *
 * Nothing here allocates after init: the Colour fields are reused, and the
 * bytes stay in the host-written buffer, so a draw never grows memory.
 *
 * core facts are GETTERS over the typed store in world_author.ts, never a
 * second copy. bindCoreHostLanes and parseMotion both call the store's ONE
 * adoptLanes fill method; this view only owns the byte buffers, the named
 * present answer and the reused Colour views. No fact is written here.
 */
import { U8, U16, U32, I32, Slot, i32FromU8 } from "./types";
import { Colour } from "./generated/sketch.generated";
import * as st from "./generated/state.generated";
import { authoredWorld } from "./world_author";
import { STATE_LANE_BYTES } from "./state_lane_io";

/* The three SYSTEM COLOUR tokens. These are the registry palette slots the C
 * core names LK_TOKEN_TEXT/BASE/SELECTION; a page passes one to ink() so a
 * call site says WHICH token it means instead of guessing an index. */
/** Token 0: TEXT/fg — every glyph, label and index glyph. */
export const TOKEN_TEXT: Slot = 0;
/** Token 1: BASE/bg — the backdrop wash and unselected tints. */
export const TOKEN_BASE: Slot = 1;
/** Token 2: SELECTION/ac — the chosen sector and the bezel tick. */
export const TOKEN_SELECTION: Slot = 2;

/* Draw-layer slots in the core's registry order. world.layer() reads the
 * shell-published visibility byte at one of these named positions. */
/** Layer 0: GFX — the disc/CD pass. */
export const LAYER_GFX: Slot = 0;
/** Layer 1: TEXT — the label pass. */
export const LAYER_TEXT: Slot = 1;
/** Layer 2: MENU — the radial menu and UI pass. */
export const LAYER_MENU: Slot = 2;
/** Layer 3: IND — the always-on indicator pass. */
export const LAYER_IND: Slot = 3;
/** The registry order as slots, for pages that walk all four gates. */
export const LAYER_ORDER: StaticArray<Slot> =
  [LAYER_GFX, LAYER_TEXT, LAYER_MENU, LAYER_IND];

/* Named defaults for confirmed host facts (state_host ids 73, 74, 80). An
 * absent field takes its documented default, never last tick's fact. */
export const HOST_MEDIA_POS_MS_DEFAULT: U32 = 0;
export const HOST_MEDIA_DUR_MS_DEFAULT: I32 = -1;
export const HOST_AUDIO_ASSET_DEFAULT: I32 = -1;

export class World {
  bytes: Uint8Array = new Uint8Array(0);
  len: I32 = 0;
  /* The two reads: core|host first, motion only after a screen request.
   * `stateLen` is the prefix `parse` owns; `parseMotion` rewrites only the
   * bytes after it, so a repeat in one present is idempotent. */
  stateLen: I32 = 0;
  motionBytes: Uint8Array = new Uint8Array(STATE_LANE_BYTES);
  motionLen: I32 = 0;
  /* The named "no state_core lane this tick" answer (state.generated.ts
   * statePresent). Pages branch on it; it is never inferred from a value. */
  present: bool = false;

  /* state_core: GETTERS over the one typed store, never a second copy.
   * `selection` is i16 in the pin — keep the sign, do not widen to u16.
   * The media fields (`playing`, `mediaPos`, `mediaDur`, ...) stay FROZEN as
   * the pinned core's legacy projection; pages read the state_host media model
   * below instead. */
  get screen(): U8 { return <u8>authoredWorld().screen; }
  get playing(): U8 { return authoredWorld().playing; }
  get selection(): i16 { return authoredWorld().selection; }
  get mediaPos(): U32 { return authoredWorld().mediaPos; }
  get mediaDur(): I32 { return authoredWorld().mediaDur; }
  get packCount(): U16 { return authoredWorld().packCount; }

  /* state_host media/queue model (ids 70..79). LeafOS-authored fields are in
   * the one typed store (the sound machines publish into it); host-fact
   * fields (73,74,80..84) are READ-ONLY over the state_host lane with the
   * documented defaults below when the lane or field is absent. */
  get mediaStatus(): U8 { return authoredWorld().hostMediaStatus; }
  get mediaReleaseId(): U32 { return authoredWorld().hostMediaReleaseId; }
  get mediaTrackNo(): U16 { return authoredWorld().hostMediaTrackNo; }
  get queueIndex(): U16 { return authoredWorld().hostQueueIndex; }
  get queueCount(): U16 { return authoredWorld().hostQueueCount; }
  get queueRepeat(): U8 { return authoredWorld().hostQueueRepeat; }
  get queueContext(): U8 { return authoredWorld().hostQueueContext; }
  get mediaRefusal(): U8 { return authoredWorld().hostMediaRefusal; }

  /* Confirmed host facts (ids 73, 74, 80): the ONLY ring clock and audio
   * asset authority. Absent is the named default, never last tick's fact. */
  get hostMediaPosMs(): U32 {
    const v: i32 = st.stateHostMediaPosMs(this.bytes, this.len);
    return v == st.STATE_ABSENT ? HOST_MEDIA_POS_MS_DEFAULT : <u32>v;
  }
  get hostMediaDurMs(): I32 {
    const v: i32 = st.stateHostMediaDurMs(this.bytes, this.len);
    return v == st.STATE_ABSENT ? HOST_MEDIA_DUR_MS_DEFAULT : v;
  }
  get hostAudioAsset(): I32 {
    const v: i32 = st.stateHostMediaAudioAsset(this.bytes, this.len);
    return v == st.STATE_ABSENT ? HOST_AUDIO_ASSET_DEFAULT : v;
  }
  /* Legacy aliases over the same three confirmed facts. */
  get mediaPosMs(): U32 { return this.hostMediaPosMs; }
  get mediaDurMs(): I32 { return this.hostMediaDurMs; }
  get mediaAudioAsset(): I32 { return this.hostAudioAsset; }
  get mediaCodec(): U8 {
    const v: i32 = st.stateHostMediaCodec(this.bytes, this.len);
    return v == st.STATE_ABSENT ? <u8>0 : <u8>v;
  }
  get mediaBits(): U8 {
    const v: i32 = st.stateHostMediaBits(this.bytes, this.len);
    return v == st.STATE_ABSENT ? <u8>0 : <u8>v;
  }
  get mediaChannels(): U8 {
    const v: i32 = st.stateHostMediaChannels(this.bytes, this.len);
    return v == st.STATE_ABSENT ? <u8>0 : <u8>v;
  }
  get mediaRate(): U32 {
    const v: i32 = st.stateHostMediaRate(this.bytes, this.len);
    return v == st.STATE_ABSENT ? <u32>0 : <u32>v;
  }

  /* state_host: GETTERS over the same typed store. The inks below are only
   * reused Colour views of the stored words; no draw allocates a Colour. */
  fg: Colour = new Colour();
  bg: Colour = new Colour();
  accent: Colour = new Colour();
  get layers(): U32 { return authoredWorld().hostLayers; }
  get labelLen(): I32 { return authoredWorld().hostLabelLen; }
  get labelAt(): I32 { return authoredWorld().hostLabelAt; }
  /* The image RESOURCE handle the SHELL bound for this tick, 0 = nothing
   * bound. A handle the shell owns, not state_core's cover_id. */
  get cover(): I32 { return authoredWorld().hostCover; }

  private setInk(out: Colour, word: I32): void {
    if (word == st.STATE_ABSENT) {
      out.r = 0;
      out.g = 0;
      out.b = 0;
      out.a = 255;
      return;
    }
    out.r = <u8>(word & 0xff);
    out.g = <u8>((word >> 8) & 0xff);
    out.b = <u8>((word >> 16) & 0xff);
    out.a = <u8>((word >> 24) & 0xff);
  }

  /* Bind the core|host lanes. `len` is what the host copied, so a short
   * buffer is a refusal here rather than a read past its end. Core facts are
   * adopted into the typed store; only host-lane facts are decoded below. */
  bindCoreHostLanes(b: Uint8Array, len: i32): bool {
    this.bytes = b;
    this.stateLen = len > 0 && len <= b.length ? len : 0;
    this.len = this.stateLen;
    this.present = st.statePresent(b, len);
    /* The store is the ONE source of core and host facts and the ONE fill
     * point: adoptLanes reads the generated lanes from the bytes this bind
     * owns, including the IMU/nav projection. No field is written here. */
    authoredWorld().adoptLanes(b, this.stateLen, 0);
    const facts = authoredWorld();
    /* Colour views are rebuilt from the stored words on every bind, including
     * the absent lane, so no previous tick's ink can survive into a draw. */
    this.setInk(this.fg, <i32>facts.hostFg);
    this.setInk(this.bg, <i32>facts.hostBg);
    this.setInk(this.accent, <i32>facts.hostAccent);
    return this.present;
  }

  /* Append the motion-only read behind core|host. No allocation, no second
   * model: the generated lane walk sees the three lanes in the pin's order,
   * and a refused or absent lane leaves no stale bytes inside `len`. The ONE
   * store method re-adopts with the motion length; absent motion names 0. */
  parseMotion(b: Uint8Array, len: i32): void {
    this.motionLen = len > 0 && len <= b.length ? len : 0;
    this.len = this.stateLen + this.motionLen;
    if (this.motionLen == 0) {
      authoredWorld().adoptLanes(this.bytes, this.stateLen, 0);
      return;
    }
    if (this.len > this.bytes.length) {
      this.motionLen = 0;
      this.len = this.stateLen;
      authoredWorld().adoptLanes(this.bytes, this.stateLen, 0);
      return;
    }
    /* Copy without subarray(): a per-present Uint8Array view would allocate
     * after init; the fixed loop writes the same bytes into this buffer. */
    for (let i = 0; i < this.motionLen; i++) this.bytes[this.stateLen + i] = b[i];
    authoredWorld().adoptLanes(this.bytes, this.stateLen, this.motionLen);
  }

  /** Read one SYSTEM COLOUR token: TOKEN_TEXT (fg), TOKEN_BASE (bg) or
   * TOKEN_SELECTION (ac). An out-of-range slot is a page bug, not a fourth
   * ABI word, so it returns TOKEN_TEXT. The Colour is a reused field. */
  ink(slot: Slot): Colour {
    if (slot == 1) return this.bg;
    if (slot == 2) return this.accent;
    return this.fg;
  }

  /** Read a visibility gate: LAYER_GFX, LAYER_TEXT, LAYER_MENU or LAYER_IND.
   * The four bytes are packed in ONE u32 word; 0 is hidden, any other byte is
   * visible, and an unknown slot is hidden rather than LAYER_GFX. */
  layer(slot: Slot): I32 {
    if (slot > 3) return 0;
    return i32FromU8(<u8>((this.layers >> (slot * 8)) & 0xff));
  }
}

