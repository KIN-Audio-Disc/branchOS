/* screens/playing/page.ts — PLAYING as a p5-shaped sketch over PAGE FACTS.
 *
 * The native fixture driver binds a deterministic cover, drives the REAL C
 * page lk_playing_draw through lk_sketch_capture_set and packs the registry's
 * tokens and pen alphas, the face/row/band gates, the rim and medallion
 * geometry, the sprite fields (resource id and box, angle, flags, dither,
 * alpha), the twelve exact-ink control lines, the LIKED pip, and one NAMED BLOB
 * per string (five KIN glyphs and the state row) with every coverage row,
 * once-per-segment face and run intent. It packs no RGB444 payload, opcode,
 * frame header, CRC or segment boundary: the art stays in the caller's
 * resource store and the page only names its id in the sprite fact.
 *
 * The order is the C page's: panel wash, the rim + medallion ground in one
 * segment, the sprite in its own segment, the twelve lines (one segment each),
 * the glyph coverage rows and their face/run segments, the pip, and finally
 * the state row's coverage and intent. The status band is a captured gate with
 * value 0 in this fixture, and the touch scrim is absent: neither draws a byte.
 * There is no op-tag switch, no second rasteriser, no per-draw allocation and
 * no CD disc verb (scrub is off in the fixture).
 */
import { Graphics } from "../../graphics";
import { PlayingInput, PlayingRecord } from "./state";

const f = new PlayingRecord();

function text(g: Graphics, input: PlayingInput, at: i32): void {
  input.text(at, f);
  /* Each C raster row closed its own segment at the point it painted. */
  for (let i: i32 = 0; i < f.covCount; i++) {
    input.coverage(i, f);
    g.coverageRow(f.x, f.y, f.w, f.h, f.stride,
                  g.color(f.r, f.g, f.b, f.a),
                  input.bytes, f.n, f.covBlobAt);
    g.flush();
  }
  /* One face declaration per intent segment, then one intent per glyph run.
   * A run names a slice of THIS string's named blob. */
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

export function drawPlaying(g: Graphics, input: PlayingInput): void {
  input.header(f);

  /* 1: the flat BASE wash. */
  g.fill(g.color(f.bgR, f.bgG, f.bgB, f.washAlpha));
  g.rect(0, 0, 240, 240);
  g.flush();

  if (f.faceLayer == 0) return;

  /* 2: the panel rim and the medallion ground share ONE C segment: stroke +
   * ring, then fill + pen disc. The rim's width is state, not a wire op. */
  g.strokeWeight(<i32>f.rimWeight);
  g.stroke(g.color(f.acR, f.acG, f.acB, f.rimAlpha));
  g.ring(f.cx, f.cy, 2 * f.rimRadius);
  /* With a bound cover the composer paints the medallion's ground in the
   * SELECTION token, not the unbound BASE placeholder. */
  g.fill(g.color(f.acR, f.acG, f.acB, f.groundAlpha));
  g.circle(f.cx, f.cy, 2 * f.discRadius);
  g.flush();

  /* 3: the cover's committed RGB444 LOD. The sprite verb closes its own
   * segment in C; the payload is already in the caller's store. */
  g.sprite(f.spriteId, f.spriteX, f.spriteY, f.spriteW, f.spriteH,
           f.spriteAngle, f.spriteFlags, f.spriteDither, f.spriteAlpha);
  g.flush();

  /* 4: no scrim fact is present (scrim_touch == 0 in the fixture), so there
   * is no dimming disc between the face and its controls. */

  /* 5: the twelve divider lines, each with its own exact RGBA and segment. */
  for (let i: i32 = 0; i < input.lines; i++) {
    input.line(input.lineAt[i], f);
    g.lineRgba(f.x0, f.y0, f.x1, f.y1, g.color(f.r, f.g, f.b, f.a));
    g.flush();
  }

  /* 6: five transport glyphs: KIN face, C coverage rows, one intent each.
   * The first five text records are the glyphs; the last is the state row. */
  for (let t: i32 = 0; t < input.texts - 1; t++) {
    text(g, input, input.textAt[t]);
  }

  /* 7: the LIKED pip, one exact-RGBA rectangle closed with the controls. */
  g.fill(g.color(f.pipR, f.pipG, f.pipB, f.pipA));
  g.rect(f.pipX, f.pipY, f.pipW, f.pipH);
  g.flush();

  /* 8: the transport state string, drawn only while the text layer is on.
   * The elapsed/total time belongs to the status band, whose gate is off in
   * this fixture; no band verb is in scope here. */
  if (f.rowsLayer != 0) {
    text(g, input, input.textAt[input.texts - 1]);
  }
  /* The band gate is a captured fact: with bandLayer == 0 lk_layer_ind emits
   * nothing, so there is no volume/seek/battery arc to draw. */
}
