/* screens/history/page.ts — HISTORY as a p5-shaped sketch over PAGE FACTS.
 *
 * The native fixture driver (tests/test_as_history.c) loads the committed
 * synthetic user image, drives the real C lk_history_page_draw and packs the
 * registry's token channels and alphas, both menu gates, the stored and
 * clamped cursor, the first-row window and row count, each line's geometry and
 * exact RGBA, each raster row's coverage and ink, the once-per-segment face,
 * every run intent and one NAMED BLOB per string. It packs no opcode, frame
 * header, CRC or payload range. This page decides which verbs express the
 * picture and in what order.
 *
 * The order is the C page's: the wash, then for each visible row the hairline
 * rule and the selected row's eleven accent bars (one exact-RGBA line each),
 * then each string's coverage rows (one segment per row), its once-per-segment
 * face and its textRun intents, then the final flush. HISTORY emits several
 * strings per frame -- a title, a stamp and a right-aligned entry per row --
 * so the record carries several named blobs, not one screen-name slice.
 *
 * There is no op-tag switch, no second rasteriser, no per-draw allocation and
 * no DOM. Every style is a direct colour of packed channels; every geometry
 * fact reaches a direct Graphics verb.
 */
import { Graphics } from "../../graphics";
import { HistoryInput, HistoryRecord, LINE_FIXED } from "./state";

const f = new HistoryRecord();

function line(g: Graphics, input: HistoryInput, at: i32): void {
  input.line(at, f);
  g.lineRgba(f.x0, f.y0, f.x1, f.y1, g.color(f.r, f.g, f.b, f.a));
  g.flush(); /* lk_chrome_line closes each line's own segment */
}

function text(g: Graphics, input: HistoryInput, at: i32): void {
  input.text(at, f);
  /* The C rasteriser's rows land before the intent segment, one flush each. */
  for (let i: i32 = 0; i < f.covCount; i++) {
    input.coverage(i, f);
    g.coverageRow(f.x, f.y, f.w, f.h, f.stride,
                  g.color(f.r, f.g, f.b, f.a),
                  input.bytes, f.n, f.covBlobAt);
    g.flush();
  }
  /* One face declaration per segment, then one intent per glyph run. A run's
   * UTF-8 is a slice of THIS string's named blob, not a screen-name slice. */
  g.fontFace(<i32>f.faceFont, <i32>f.faceFlags, <i32>f.faceWeight,
             <i32>f.faceFallback, input.bytes, f.faceNameLen, f.faceNameAt);
  for (let i: i32 = 0; i < f.runCount; i++) {
    input.run(i, f);
    if (f.angle == 0) {
      g.textRun(f.x, f.y, <i32>f.font, <i32>f.size, f.colour,
                input.bytes, f.runN, f.runBlobAt);
    } else {
      g.textRunAngle(f.x, f.y, <i32>f.font, <i32>f.size, f.colour, f.angle,
                     input.bytes, f.runN, f.runBlobAt);
    }
  }
  g.flush();
}

export function drawHistory(g: Graphics, input: HistoryInput): void {
  input.header(f);

  /* Both gates are facts: a frame with either off draws no timeline at all. */
  if (f.menuLayer == 0 || f.menuPolar == 0) return;

  /* 1: the flat BASE wash, the registry's channels at the captured alpha. */
  g.fill(g.color(f.bgR, f.bgG, f.bgB, f.washAlpha));
  g.rect(0, 0, 240, 240);
  g.flush();

  /* 2: the title string. */
  text(g, input, input.titleAt);

  /* 3: the four-row window. The stored and clamped cursor and the first-row
   * fact say which row owns the accent bars; the packed line facts say where
   * every rule and bar lands and in which exact ink. */
  for (let i: i32 = 0; i < input.rows; i++) {
    const at: i32 = input.lineOffset(i);
    const count: i32 = <i32>input.lineCounts[i];
    const selected: bool = f.firstRow + i == f.cursorClamped;
    line(g, input, at); /* the hairline rule */
    if (selected) {
      for (let k: i32 = 1; k < count; k++) {
        line(g, input, at + k * LINE_FIXED);
      }
    }
    text(g, input, input.stampOffset(i));
    text(g, input, input.entryOffset(i));
  }
  /* The last text() above closed the C page's final segment. */
}
