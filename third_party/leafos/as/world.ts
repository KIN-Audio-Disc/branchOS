/* world.ts — the typed view over the core's OWN state record.
 *
 * There is no block to mirror any more. The core emits the pin's `state_core`
 * TLV record (0xC9) in every tick and the shell appends `state_host` (0xCB) at
 * its tail; the host copies both lanes into this module and `parse` reads them
 * through as/state.generated.ts, which knows the ids and widths because the
 * pinned table does. A field this build does not know is skipped by its
 * declared width, so the record can grow without moving this file.
 *
 * NO STATE IS A NAMED ANSWER, not a zero: `parse` reports it, and the fields
 * then hold the DOCUMENTED DEFAULTS below rather than last tick's facts. A
 * page that cannot tell "no record" from "screen 0" would draw HOME from
 * numbers nobody supplied.
 *
 * Nothing here allocates after init: the Colour fields are reused, and the
 * bytes stay in the host-written buffer, so a draw never grows memory.
 */
import { U8, U16, U32, I32, Slot, i32FromU8 } from "./types";
import { Colour } from "./sketch.generated";
import * as st from "./state.generated";

/* The label is a str8 field, so its extent is the wire's own width byte; this
 * is the cap a PAGE draws within, not a wire limit. */
export const LABEL_CAP: i32 = 8;

/* THE DOCUMENTED DEFAULTS. The panel keeps its two universal inks (white on
 * black), every layer stays ON so no page silently disappears, and there is no
 * label: nothing here is a guess about the device, and none of it is state a
 * previous tick left behind. A host word packs r in the LOW byte (the wire's
 * one packing), so black opaque is 0xff000000 and white is 0xffffffff. */
const DEFAULT_FG: u32 = 0xffffffff;
const DEFAULT_BG: u32 = 0xff000000;
const DEFAULT_ACCENT: u32 = 0xffffffff;
const DEFAULT_LAYERS: u32 = 0x01010101;

export class World {
  bytes: Uint8Array = new Uint8Array(0);
  len: I32 = 0;
  /* The named "no state_core lane this tick" answer (state.generated.ts
   * statePresent). Pages branch on it; it is never inferred from a value. */
  present: bool = false;

  /* state_core: the core's facts. */
  screen: U8 = 0;
  playing: U8 = 0;
  selection: U16 = 0;
  mediaPos: U32 = 0;
  mediaDur: I32 = -1;
  packCount: U16 = 0;

  /* state_host: the shell's facts, parsed into reused scratch inks. No draw
   * allocates a Colour; C's colour door stays the normaliser at the Graphics
   * boundary and these are the bytes it starts from. */
  fg: Colour = new Colour();
  bg: Colour = new Colour();
  accent: Colour = new Colour();
  layers: U32 = DEFAULT_LAYERS;
  labelLen: I32 = 0;
  labelAt: I32 = -1;
  /* state_host.cover: the image RESOURCE handle the SHELL bound for this tick,
   * 0 = nothing bound. It is a handle the shell owns, not state_core's
   * cover_id (which is core prose: none / host-bound / pack medallion), so a
   * page that blits this repeats the shell's binding instead of naming a
   * resource nobody declared. */
  cover: I32 = 0;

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

  /* Read both lanes. `len` is what the host copied, so a short buffer is a
   * refusal here rather than a read past its end. */
  parse(b: Uint8Array, len: i32): bool {
    this.bytes = b;
    this.len = len;
    this.present = st.statePresent(b, len);
    if (!this.present) {
      /* The defaults, field by field: a stale record is worse than none. */
      this.setInk(this.fg, DEFAULT_FG);
      this.setInk(this.bg, DEFAULT_BG);
      this.setInk(this.accent, DEFAULT_ACCENT);
      this.layers = DEFAULT_LAYERS;
      this.labelLen = 0;
      this.labelAt = -1;
      this.cover = 0;
      this.screen = 0;
      this.playing = 0;
      this.selection = 0;
      this.mediaPos = 0;
      this.mediaDur = -1;
      this.packCount = 0;
      return false;
    }
    /* A field the table dropped reads ABSENT, so it takes the default rather
     * than a sentinel a page would draw. */
    const screen: i32 = st.stateCoreScreen(b, len);
    this.screen = <u8>(screen == st.STATE_ABSENT ? 0 : screen & 0xff);
    const playing: i32 = st.stateCorePlaying(b, len);
    this.playing = <u8>(playing == st.STATE_ABSENT ? 0 : (playing != 0 ? 1 : 0));
    const selection: i32 = st.stateCoreSelection(b, len);
    this.selection = <u16>(selection == st.STATE_ABSENT ? 0 : selection & 0xffff);
    const pos: i32 = st.stateCoreMediaPos(b, len);
    this.mediaPos = <u32>(pos == st.STATE_ABSENT ? 0 : pos);
    const dur: i32 = st.stateCoreMediaDur(b, len);
    this.mediaDur = dur == st.STATE_ABSENT ? -1 : dur;
    const packs: i32 = st.stateCorePackCount(b, len);
    this.packCount = <u16>(packs == st.STATE_ABSENT ? 0 : packs & 0xffff);
    this.setInk(this.fg, st.stateHostFg(b, len));
    this.setInk(this.bg, st.stateHostBg(b, len));
    this.setInk(this.accent, st.stateHostAccent(b, len));
    const layers: i32 = st.stateHostLayers(b, len);
    this.layers = layers == st.STATE_ABSENT ? DEFAULT_LAYERS : <u32>layers;
    const labelAt: i32 = st.stateHostLabelAt(b, len);
    const labelLen: i32 = st.stateHostLabelLen(b, len);
    /* The label is drawn from THIS buffer, so its offset is the guest offset
     * the generated walk found — never a copy, and never past the cap a page
     * draws within. */
    this.labelAt = labelAt > 0 && labelLen >= 0 && labelLen <= LABEL_CAP ? labelAt : -1;
    this.labelLen = this.labelAt > 0 ? labelLen : 0;
    /* Absent takes 0, not the sentinel: `image` takes the handle itself, and
     * handle 0 is the shell's own "nothing bound", so the page draws its tile
     * bare instead of blitting whatever 0 would have meant. */
    const cover: i32 = st.stateHostCover(b, len);
    this.cover = cover == st.STATE_ABSENT ? 0 : cover;
    return true;
  }

  /* 0/1/2 name the three host ink words. A slot outside that range is a page
   * bug, not a fourth ABI word: default to fg, the panel's foreground, rather
   * than guess. The returned value is a reused field, never a copy. */
  ink(slot: Slot): Colour {
    if (slot == 1) return this.bg;
    if (slot == 2) return this.accent;
    return this.fg;
  }

  /* The four layer gates, packed by the shell into ONE u32 word: byte `slot`,
   * 0 = hidden. A slot outside 0..3 is hidden, not layer 0. */
  layer(slot: Slot): I32 {
    if (slot > 3) return 0;
    return i32FromU8(<u8>((this.layers >> (slot * 8)) & 0xff));
  }
}
