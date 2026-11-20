/* screens/home/page.ts — HOME as a p5-shaped sketch over PAGE FACTS.
 *
 * The native fixture driver binds a deterministic cover with cover_fill and
 * lk_cover_bind, fixes the tokens, the two menu gates, home_sel, the tick and
 * a non-zero ring_shadow, drives the REAL C page lk_home_draw through
 * lk_sketch_capture_set and packs the registry tokens and pen alphas, the six
 * wedge facts (centre, radius, weight, panel-BAM a0/a1, exact ink), the six
 * separator-spoke arc facts, the medallion rim/ground and sprite facts (id and
 * box, angle, flags, dither, alpha), the gated hub fact and six shadowed label
 * strings with every coverage row, once-per-segment face and run intent. No
 * RGB444 payload, opcode, frame header, CRC or segment boundary crosses into
 * AS: the art stays in the caller's store and the page only names its id.
 *
 * The order is the C page's: the wash; the six wedges as strokeWeight+stroke+arc
 * (a thick stroked arc IS the sector, no new wedge op); six separator arcs AFTER
 * all six wedges so a neighbour cannot fill the boundary gap; one flush; the
 * medallion rim/ground and the sprite from their facts; the hub line; six
 * shadowed labels whose shadow coverage precedes glyph coverage, with
 * textRunAngle for tangential runs and one face declaration per intent segment;
 * a final flush. The status band and touch scrim are DISABLED in this fixture
 * (layers[3]=0, scrim_touch=0), not packed as facts, so neither draws a byte.
 * There is no op-tag switch, no
 * second rasteriser, no float, no per-draw allocation and no CD verb.
 */
import { Graphics } from "../../graphics";
import { HomeInput, HomeRecord } from "./state";

const f = new HomeRecord();

function text(g: Graphics, input: HomeInput, at: i32): void {
  input.text(at, f);
  /* The hub fact is empty when a cover is bound: C gates home_hub_label off.
   * No rows and no intent means no segment and no byte. */
  if (f.covCount == 0 && f.runCount == 0) return;
  /* Each C raster row closed its own segment at the point it painted. Shadow
   * rows carry the ring_shadow's token and opacity; glyph rows carry the
   * label's own ink. Both are the SAME coverage verb, in captured order. */
  for (let i: i32 = 0; i < f.covCount; i++) {
    input.coverage(i, f);
    g.coverageRow(f.x, f.y, f.w, f.h, f.stride,
                  g.color(f.covR, f.covG, f.covB, f.covA),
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

export function drawHome(g: Graphics, input: HomeInput): void {
  input.header(f);

  /* 1: the flat BASE wash. */
  g.fill(g.color(f.washR, f.washG, f.washB, f.washA));
  g.rect(0, 0, 240, 240);
  g.flush();

  /* The two gates the menu layer carried: layer visibility and polar switch.
   * Off either, HOME is the wash and the band, and no fact below is drawn. */
  if (f.ringOn == 0) return;

  /* 2: six gapped sectors, each ONE thick stroked arc. The weight is state,
   * the ink is exact, and the angles are panel BAM16 from the captured page. */
  for (let i: i32 = 0; i < input.wedges; i++) {
    input.wedge(i, f);
    g.strokeWeight(f.weight);
    g.stroke(g.color(f.inkR, f.inkG, f.inkB, f.inkA));
    g.arc(f.cx, f.cy, 2 * f.r, 2 * f.r, f.a0, f.a1);
  }

  /* 3: six radial separators AFTER every wedge, so no neighbour's arc fills
   * the gap its inset left. ang0 == ang1 is the wire's one-spoke arc. */
  for (let i: i32 = 0; i < input.spokes; i++) {
    input.spoke(i, f);
    g.strokeWeight(f.weight);
    g.stroke(g.color(f.inkR, f.inkG, f.inkB, f.inkA));
    g.arc(f.cx, f.cy, 2 * f.r, 2 * f.r, f.a0, f.a1);
  }
  g.flush();

  /* 4: the medallion's rim/ground lip is a FILLED disc in the SELECTION ink;
   * with a bound cover it IS the ground under the art (no second disc). */
  input.rim(f);
  g.fill(g.color(f.inkR, f.inkG, f.inkB, f.inkA));
  g.circle(f.cx, f.cy, 2 * f.r);
  g.flush();

  /* 5: the cover's committed RGB444 LOD. The sprite names the id; the payload
   * was streamed into the caller's store by the host, never through this page. */
  input.sprite(f);
  g.sprite(f.spriteId, f.spriteX, f.spriteY, f.spriteW, f.spriteH,
           f.spriteAngle, f.spriteFlags, f.spriteDither, f.spriteAlpha);
  g.flush();

  /* 6: the hub fact, then the six sector labels: every C coverage row in the
   * order it painted, then that string's face and run intents. */
  for (let i: i32 = 0; i < input.texts; i++) {
    text(g, input, input.textAt[i]);
  }
  /* The band gate is a captured fact: layers[3] == 0 emits nothing here. */
}
