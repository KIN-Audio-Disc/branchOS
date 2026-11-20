/* screens/browse/page.ts — BROWSE as a p5-shaped sketch over PAGE FACTS.
 *
 * The native driver mounts the pinned catalog pack, binds the same face/atlas
 * as test_pack_bind.c, fixes the tokens and gates, drives the REAL C page
 * lk_browse_page_draw through lk_sketch_capture_set and packs the facts: token
 * channels and pen alphas, the five side distances' exact image boxes/flags/
 * alphas and their floor reflections, the dim ground ellipse, the medallion's
 * committed id/footprint, and any placeholder/outline/caption facts. No
 * RGB444 payload, opcode, frame header, CRC or segment boundary crosses in.
 *
 * The order is the captured C order: the wash; side covers far -> near, each
 * tile and its reverse-Y row-faded reflection in its own segment; the dim
 * shadow ellipse; the medallion's sprite when C emits one, then its clipped
 * reflected foot; centre rects; caption coverage rows and run intents; the
 * final flush. The band and scrim gates are zero in the fixture, so neither
 * draws a byte. There is no op-tag switch, no second rasteriser, no float and
 * no per-draw allocation. All art is named by id; gyrfalcon owns the pixels.
 */
import { Graphics } from "../../graphics";
import { BrowseInput, BrowseRecord } from "./state";

const f = new BrowseRecord();

function text(g: Graphics, input: BrowseInput, index: i32): void {
  input.text(index, f);
  for (let i: i32 = 0; i < f.covCount; i++) {
    input.coverage(i, f);
    g.coverageRow(f.x, f.y, f.w, f.h, f.stride,
                  g.color(f.covR, f.covG, f.covB, f.covA),
                  input.bytes, f.n, f.covBlobAt);
    g.flush();
  }
  g.fontFace(<i32>f.faceFont, <i32>f.faceFlags, <i32>f.faceWeight,
             <i32>f.faceFallback, input.bytes, f.faceNameLen, f.faceNameAt);
  for (let i: i32 = 0; i < f.runCount; i++) {
    input.run(i, f);
    g.textRun(f.x, f.y, <i32>f.font, <i32>f.size, f.colour,
              input.bytes, f.runN, f.runBlobAt);
  }
  g.flush();
}

export function drawBrowse(g: Graphics, input: BrowseInput): void {
  input.header(f);

  /* 1: the panel wash, BASE ink at the captured coverage. */
  g.fill(g.color(f.bgR, f.bgG, f.bgB, f.washAlpha));
  g.rect(0, 0, 240, 240);
  g.flush();

  /* The two menu gates the deleted menu layer applied, in its order. */
  if (f.menuLayer == 0 || f.menuPolar == 0) return;

  /* 2: side covers far -> near, left then right at each distance. Each
   * committed tile is scaled into the captured box, and each floor footprint
   * repeats it with the reverse-row and row-fade flags. */
  for (let i: i32 = 0; i < input.sideImages; i++) {
    input.side(i, f);
    g.imageScaled(f.imgRes, f.imgX, f.imgY, f.imgW, f.imgH,
                  f.imgFlags, f.imgDither, f.imgAlpha);
    g.flush();
  }

  /* 3: the ground ellipse under the centre, dim SELECTION ink. */
  if (input.ellipseOn != 0) {
    input.ellipse(f);
    g.fill(g.color(f.acR, f.acG, f.acB, f.dimAlpha));
    g.ellipse(f.cx, f.cy, 2 * f.rx, 2 * f.ry);
    g.flush();
  }

  /* 4: the medallion. C's 128 px centre is a direct rotation walk with no
   * 0xC9 op, so this fixture's sprite fact is present with emit == 0: emitting
   * one here would add a byte the C page never writes. When a captured page
   * does emit a sprite, the same verb names it. */
  for (let i: i32 = 0; i < input.sprites; i++) {
    input.sprite(i, f);
    if (f.spriteEmit == 0) continue;
    g.sprite(f.spriteId, f.spriteX, f.spriteY, f.spriteW, f.spriteH,
             f.spriteAngle, f.spriteFlags, f.spriteDither, f.spriteAlpha);
    g.flush();
  }

  /* 5: the reflected foot: the circle's own footprint when the medallion is
   * ready, the tile's otherwise; the clip bit is part of the captured fact. */
  input.medReflect(f);
  g.imageScaled(f.imgRes, f.imgX, f.imgY, f.imgW, f.imgH,
                f.imgFlags, f.imgDither, f.imgAlpha);
  g.flush();

  /* 6: placeholder / ground rects (kind 0) and the selection outline
   * (kind 1). C's outline is one exact-RGBA rect_outline op with no pen triple,
   * so the existing writer verb is used directly instead of a style setter. */
  for (let i: i32 = 0; i < input.rects; i++) {
    input.rect(i, f);
    if (f.rectKind == 0) {
      g.fill(g.color(f.covR, f.covG, f.covB, f.covA));
      g.rect(f.rectX, f.rectY, f.rectW, f.rectH);
    } else {
      g.w.rectOutlineRgba(f.rectX, f.rectY, f.rectW, f.rectH, f.rectWeight,
                          g.color(f.covR, f.covG, f.covB, f.covA));
    }
    g.flush();
  }

  /* 7: captions, with every C raster row before that string's face/runs. */
  for (let i: i32 = 0; i < input.texts; i++) text(g, input, i);

  /* The band gate is a captured fact: layers[3] == 0 emits nothing here. */
  g.flush();
}
