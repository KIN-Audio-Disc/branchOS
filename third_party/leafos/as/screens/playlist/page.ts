/* screens/playlist/page.ts — the PLAYLIST page's own op production, ported from
 * src/screens/playlist/page.c lk_playlist_page_draw. The C page's picture is
 * data in, ops out; this is the same function with a p5-shaped Graphics and
 * the packed input record parsed by ./state.
 *
 * No page-local rasteriser: every pixel is still produced by gyrfalcon
 * replaying the ops this page writes. */
import { Graphics, LEFT, RIGHT } from "../../graphics";
import { Color } from "../../wire";
import { PlaylistInput, putBytes, putDecimal } from "./state";

const ROW_TOP: i32 = 52;
const ROW_STEP: i32 = 16;
const ROWS_SHOWN: i32 = 6;
const NAME_X: i32 = 34;
const COUNT_RIGHT: i32 = 206;
const BAR_X: i32 = 22;

const TOKEN_TEXT: u8 = 0;
const TOKEN_SELECTION: u8 = 2;
const ALIGN_LEFT: u8 = LEFT;
const ALIGN_RIGHT: u8 = RIGHT;

/* The title the C page spells as a string literal. A byte array keeps text()
 * free of string allocation. */
const S_TITLE: u8[] = [80, 76, 65, 89, 76, 73, 83, 84];

const labelBuf = new Uint8Array(32);
const numberBuf = new Uint8Array(16);
const titleBuf = new Uint8Array(8);
const accent = new Color();

function setColor(c: Color, r: u8, g: u8, b: u8, a: u8): void {
  c.r = r; c.g = g; c.b = b; c.a = a;
}

export function drawPlaylist(g: Graphics, input: PlaylistInput): void {
  const bar: Color = accent;
  setColor(bar, input.ac.r, input.ac.g, input.ac.b, input.accentAlpha);

  /* The C page's wash: lk_fill(BASE) + lk_box(0,0,240,240) + flush. */
  g.fill(input.bg);
  g.rect(0, 0, 240, 240);
  g.flush();

  const faceOn: bool = input.layers2Visible != 0 && input.menuPolar != 0;
  const cursor: i32 = faceOn ? input.cursor() : 0;
  let first: i32 = 0;
  if (cursor >= ROWS_SHOWN) first = cursor - (ROWS_SHOWN - 1);

  /* Generic slots 0/1/2 = the three registry tokens, in row order. */
  g.w.paletteSet(input.fg.r, input.fg.g, input.fg.b,
                 input.bg.r, input.bg.g, input.bg.b,
                 input.ac.r, input.ac.g, input.ac.b);
  if (faceOn) {
    for (let i: i32 = 0; i < ROWS_SHOWN; i++) {
      const row: i32 = first + i;
      if (row >= (input.openSlot() < 0 ? input.count + 2
                                       : <i32>input.entryCounts[input.openSlot()] + 3)) break;
      if (row != cursor) continue;
      g.fill(bar);
      g.rect(BAR_X, ROW_TOP + i * ROW_STEP - 10, 3, 11);
    }
  }
  /* Palette is frame-scoped in the executor: declare it again after the seam. */
  g.flush();

  if (faceOn) {
    g.w.paletteSet(input.fg.r, input.fg.g, input.fg.b,
                   input.bg.r, input.bg.g, input.bg.b,
                   input.ac.r, input.ac.g, input.ac.b);
    g.textSize(1);
    g.textAlign(ALIGN_LEFT);
    g.textSlot(TOKEN_TEXT);
    const n: i32 = putBytes(titleBuf, 0, S_TITLE, 8);
    g.text(titleBuf, 59, 30, n);

    const rows: i32 = input.openSlot() < 0 ? input.count + 2
                                           : <i32>input.entryCounts[input.openSlot()] + 3;
    for (let i: i32 = 0; i < ROWS_SHOWN && first + i < rows; i++) {
      const row: i32 = first + i;
      const baseline: i32 = ROW_TOP + i * ROW_STEP;
      const len: i32 = input.label(row, labelBuf);
      const count: i32 = input.countFor(row);
      const slot: u8 = row == cursor ? TOKEN_SELECTION : TOKEN_TEXT;
      if (len > 0 && len <= 255) {
        g.textAlign(ALIGN_LEFT);
        g.textSlot(slot);
        g.text(labelBuf, NAME_X, baseline, len);
      }
      if (count >= 0) {
        const digits: i32 = putDecimal(numberBuf, 0, <u32>count);
        g.textAlign(ALIGN_RIGHT);
        g.textSlot(slot);
        g.text(numberBuf, COUNT_RIGHT, baseline, digits);
      }
    }
  }

  /* scrim_touch 0 and layers[3] invisible in the fixture: the C page's two
   * trailing painters emit nothing. The final flush closes the text segment. */
  g.flush();
}
