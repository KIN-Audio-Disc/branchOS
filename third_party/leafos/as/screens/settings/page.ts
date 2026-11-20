/* screens/settings/page.ts — SETTINGS as a p5-shaped sketch over PAGE FACTS.
 *
 * The native fixture driver (tests/test_as_text_seam.c) drives the real C
 * page and packs the registry's token channels, the pen alphas, the centre
 * and radius, the two menu gates, the uppercased screen name, the face
 * declaration, the run intents and the C rasteriser's coverage rows. It packs
 * no opcode, frame header, CRC or payload range: this page decides which
 * verbs express the picture and in what order.
 *
 * The order is the C page's: the wash, the medallion rim, the unbound
 * placeholder (both discs in one segment), one segment per coverage row,
 * then the face and its run intents in the closing segment. Every style is a
 * direct `fill(...)` of a packed token + alpha; geometry is direct `rect` and
 * `circle`; the C rasteriser's rows are direct `coverageRow` calls. There is
 * no op tag switch, no second rasteriser, no per-draw allocation and no DOM.
 */
import { Graphics } from "../../graphics";
import { SettingsInput, SettingsRecord } from "./state";

const f = new SettingsRecord();

export function drawSettings(g: Graphics, input: SettingsInput): void {
  input.header(f);

  /* 1/5: the flat BASE wash. 240 is the panel the C page washes, and the
   * colour is the registry's BASE channels at the captured wash alpha. */
  g.fill(g.color(f.bgR, f.bgG, f.bgB, f.washAlpha));
  g.rect(0, 0, 240, 240);
  g.flush();

  /* 2/5: the rim, the first ground the medallion paints. The radius comes
   * from the C disc fact; the +2 lip is the C composer's own expression. */
  g.fill(g.color(f.acR, f.acG, f.acB, f.accentAlpha));
  g.circle(f.cx, f.cy, 2 * (f.radius + 2));
  g.flush();

  /* Both gates are facts, so a frame with no face draws no composer and no
   * name line — the C page's single `halves_on` expression. */
  if (f.menuLayer == 0 || f.menuPolar == 0) return;

  g.fill(g.color(f.bgR, f.bgG, f.bgB, f.groundAlpha));
  g.circle(f.cx, f.cy, 2 * f.radius);
  g.fill(g.color(f.fgR, f.fgG, f.fgB, f.inkAlpha));
  g.circle(f.cx, f.cy, 8);
  g.flush();

  /* Each row the C rasteriser produced closed its own segment at the point
   * it painted; a page cannot accumulate them into one wire frame. */
  for (let i: i32 = 0; i < input.rows; i++) {
    input.row(i, f);
    g.coverageRow(f.x, f.y, f.w, f.h, f.stride,
                  g.color(f.r, f.g, f.b, f.a),
                  input.bytes, f.n, f.blobAt);
    g.flush();
  }

  /* One face declaration for the segment, then one intent per glyph. A run's
   * UTF-8 is a named slice of the packed uppercased screen name. */
  if (input.runs > 0) {
    input.face(f);
    g.fontFace(<i32>f.faceFont, <i32>f.faceFlags, <i32>f.faceWeight,
               <i32>f.faceFallback, input.bytes, f.faceNameLen, f.blobAt);
    for (let i: i32 = 0; i < input.runs; i++) {
      input.run(i, f);
      if (f.angle == 0) {
        g.textRun(f.x, f.y, <i32>f.font, <i32>f.size, f.colour,
                  input.bytes, f.n, f.blobAt);
      } else {
        g.textRunAngle(f.x, f.y, <i32>f.font, <i32>f.size, f.colour, f.angle,
                       input.bytes, f.n, f.blobAt);
      }
    }
    g.flush();
  }
}
