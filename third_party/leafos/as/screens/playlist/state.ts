/* screens/playlist/state.ts — the PLAYLIST page's PACKED PAGE FACTS in, typed
 * facts out. Ported from src/screens/playlist/page.c lk_playlist_page_draw;
 * this is the input record and parser the page sketch reads, with a packed
 * input record instead of an lk_core pointer.
 *
 * PACKED INPUT (tests/test_as_playlist.c writes exactly these bytes):
 *   u8 magic 0x50, u8 version 1
 *   u8 fg[3], u8 bg[3], u8 ac[3], u8 accent_alpha
 *   u8 layers[2].visible, u8 menu_polar
 *   i32 selection (LE, the packed pane/cursor word)
 *   i32 liked_count (LE)
 *   u8 live_count
 *   per live playlist: u8 slot, u8 name[16], u8 entry_count,
 *                      per entry: u32 release_id (LE), u16 track_no (LE)
 *
 * No page-local rasteriser: every pixel is still produced by gyrfalcon
 * replaying the ops the page writes. */
import { Color } from "../../wire";

export const INPUT_MAGIC: u8 = 0x50;
export const INPUT_VERSION: u8 = 1;
export const MAX_PLAYLISTS: i32 = 8;
export const MAX_ENTRIES: i32 = 64;
export const NAME_BYTES: i32 = 16;

/* The static labels the C page spells as string literals. Byte arrays keep
 * text() free of string allocation. */
const S_LIKED: u8[] = [76, 73, 75, 69, 68];
const S_NEW: u8[] = [78, 69, 87];
const S_PLAY: u8[] = [80, 76, 65, 89];
const S_ADD: u8[] = [65, 68, 68];
const S_CLOSE: u8[] = [67, 76, 79, 83, 69];
const S_R: u8[] = [82];
const S_T: u8[] = [84];

export function putBytes(dst: Uint8Array, at: i32, src: u8[], n: i32): i32 {
  for (let i: i32 = 0; i < n; i++) dst[at + i] = src[i];
  return at + n;
}

/* One digit scratch, built once with the module: a page's decimal labels are
 * pure bytes, never a per-row array that would move the heap. */
const digitScratch = new Uint8Array(10);

export function putDecimal(dst: Uint8Array, at: i32, value: u32): i32 {
  const digits: Uint8Array = digitScratch;
  let k: i32 = 0;
  let v: u32 = value;
  if (v == 0) digits[k++] = 48;
  while (v > 0 && k < digits.length) {
    digits[k++] = <u8>(48 + <i32>(v % 10));
    v /= 10;
  }
  while (k > 0) dst[at++] = digits[--k];
  return at;
}

export class PlaylistInput {
  fg: Color = new Color();
  bg: Color = new Color();
  ac: Color = new Color();
  accentAlpha: u8 = 255;
  layers2Visible: u8 = 0;
  menuPolar: u8 = 0;
  selection: i32 = 0;
  likedCount: i32 = 0;
  count: i32 = 0;
  slots: Uint8Array = new Uint8Array(MAX_PLAYLISTS);
  names: Uint8Array = new Uint8Array(MAX_PLAYLISTS * NAME_BYTES);
  nameLens: Uint8Array = new Uint8Array(MAX_PLAYLISTS);
  entryCounts: Uint8Array = new Uint8Array(MAX_PLAYLISTS);
  releases: Uint32Array = new Uint32Array(MAX_PLAYLISTS * MAX_ENTRIES);
  tracks: Uint16Array = new Uint16Array(MAX_PLAYLISTS * MAX_ENTRIES);
  bad: bool = false;
  private limit: i32 = 0;

  private u8at(b: Uint8Array, at: i32): i32 {
    if (at < 0 || at >= this.limit || at >= b.length) { this.bad = true; return 0; }
    return <i32>b[at];
  }

  private u16at(b: Uint8Array, at: i32): i32 {
    return this.u8at(b, at) | (this.u8at(b, at + 1) << 8);
  }

  private u32at(b: Uint8Array, at: i32): u32 {
    return <u32>this.u8at(b, at) | ((<u32>this.u8at(b, at + 1)) << 8) |
           ((<u32>this.u8at(b, at + 2)) << 16) | ((<u32>this.u8at(b, at + 3)) << 24);
  }

  private i32at(b: Uint8Array, at: i32): i32 {
    return <i32>this.u32at(b, at);
  }

  parse(b: Uint8Array, len: i32): bool {
    this.limit = len;
    this.bad = false;
    if (len < 23 || this.u8at(b, 0) != <i32>INPUT_MAGIC ||
        this.u8at(b, 1) != <i32>INPUT_VERSION) return false;
    /* Mutate the three Colors the record already owns: parse() runs on every
     * hosted draw and must not allocate a single byte. */
    this.fg.r = <u8>this.u8at(b, 2);
    this.fg.g = <u8>this.u8at(b, 3);
    this.fg.b = <u8>this.u8at(b, 4);
    this.bg.r = <u8>this.u8at(b, 5);
    this.bg.g = <u8>this.u8at(b, 6);
    this.bg.b = <u8>this.u8at(b, 7);
    this.ac.r = <u8>this.u8at(b, 8);
    this.ac.g = <u8>this.u8at(b, 9);
    this.ac.b = <u8>this.u8at(b, 10);
    this.accentAlpha = <u8>this.u8at(b, 11);
    this.layers2Visible = <u8>this.u8at(b, 12);
    this.menuPolar = <u8>this.u8at(b, 13);
    this.selection = this.i32at(b, 14);
    this.likedCount = this.i32at(b, 18);
    this.count = this.u8at(b, 22);
    if (this.count < 0 || this.count > MAX_PLAYLISTS) return false;
    let at: i32 = 23;
    for (let p: i32 = 0; p < this.count; p++) {
      this.slots[p] = <u8>this.u8at(b, at++);
      const base: i32 = p * NAME_BYTES;
      let n: i32 = 0;
      for (let i: i32 = 0; i < NAME_BYTES; i++) {
        const ch: i32 = this.u8at(b, at++);
        this.names[base + i] = <u8>ch;
        if (ch != 0 && n == i) n = i + 1;
      }
      this.nameLens[p] = <u8>n;
      const entries: i32 = this.u8at(b, at++);
      if (entries < 0 || entries > MAX_ENTRIES) { this.bad = true; return false; }
      this.entryCounts[p] = <u8>entries;
      for (let e: i32 = 0; e < entries; e++) {
        this.releases[p * MAX_ENTRIES + e] = this.u32at(b, at);
        at += 4;
        this.tracks[p * MAX_ENTRIES + e] = <u16>this.u16at(b, at);
        at += 2;
      }
    }
    return !this.bad;
  }

  /* The slot a LIST row names, or -1 for a verb row. */
  listSlot(row: i32): i32 {
    if (row <= 0 || row >= this.count + 2) return -1;
    return this.slots[row - 1];
  }

  openSlot(): i32 {
    if (this.selection < 256) return -1;
    const slot: i32 = this.selection / 256 - 1;
    if (slot < 0 || slot >= this.count) return -1;
    for (let p: i32 = 0; p < this.count; p++) {
      if (this.slots[p] == slot) return p;
    }
    return -1;
  }

  cursor(): i32 {
    if (this.selection < 256) {
      const rows: i32 = this.count + 2;
      const sel: i32 = this.selection < 0 ? 0 : this.selection;
      return sel < rows - 1 ? (sel > 0 ? sel : 0) : rows - 1;
    }
    const p: i32 = this.openSlot();
    if (p < 0) return 0;
    const rows: i32 = this.entryCounts[p] + 3;
    let cur: i32 = this.selection % 256;
    if (cur < 0) cur = 0;
    return cur < rows - 1 ? cur : rows - 1;
  }

  label(row: i32, out: Uint8Array): i32 {
    if (out.length < 24) return 0;
    const p: i32 = this.openSlot();
    if (p < 0) {
      const rows: i32 = this.count + 2;
      if (row < 0 || row >= rows) return 0;
      if (row == 0) return putBytes(out, 0, S_LIKED, 5);
      if (row == rows - 1) return putBytes(out, 0, S_NEW, 3);
      const q: i32 = this.listIndex(row);
      if (q < 0) return 0;
      const n: i32 = <i32>this.nameLens[q];
      for (let i: i32 = 0; i < n; i++) out[i] = this.names[q * NAME_BYTES + i];
      return n;
    }
    const len: i32 = <i32>this.entryCounts[p];
    const rows: i32 = len + 3;
    if (row < 0 || row >= rows) return 0;
    if (row == rows - 1) return putBytes(out, 0, S_CLOSE, 5);
    if (row == rows - 2) return putBytes(out, 0, S_ADD, 3);
    if (row == rows - 3) return putBytes(out, 0, S_PLAY, 4);
    if (row >= len) return 0;
    let at: i32 = putBytes(out, 0, S_R, 1);
    at = putDecimal(out, at, this.releases[p * MAX_ENTRIES + row]);
    at = putBytes(out, at, S_T, 1);
    return putDecimal(out, at, <u32>this.tracks[p * MAX_ENTRIES + row]);
  }

  private listIndex(row: i32): i32 {
    if (row <= 0 || row >= this.count + 2) return -1;
    return row - 1; /* the packed image holds only live slots, in row order */
  }

  countFor(row: i32): i32 {
    const p: i32 = this.openSlot();
    if (p < 0) {
      const rows: i32 = this.count + 2;
      if (row < 0 || row >= rows) return -1;
      if (row == 0) return this.likedCount;
      if (row == rows - 1) return -1;
      const q: i32 = this.listIndex(row);
      return q < 0 ? -1 : <i32>this.entryCounts[q];
    }
    const rows: i32 = <i32>this.entryCounts[p] + 3;
    if (row < 0 || row >= rows - 3) return -1;
    return <i32>this.entryCounts[p];
  }
}
