/* pages/interface.ts — the one contract every named page implements.
 *
 * A page is a p5-shaped sketch: it receives the single Graphics surface, the
 * parsed state record and the logical tick. It emits ops only — no capture
 * blob and no second rasteriser. A page may keep bound state (the
 * RingComponent's action object) across frames, but the record remains the
 * only device-fact source. Six implementations live beside this file, one per
 * LK_SCREEN_* id.
 */
import { Graphics } from "../graphics";
import { World } from "../world";

export interface SketchPage {
  /** Draw one 30 Hz frame. `g` is the single p5-shaped surface; type `g.`
   * for its scoped methods. `world.ink` and `world.layer` take the named
   * token and layer slots instead of numeric indices. */
  draw(g: Graphics, world: World, tick: i32): void;
  /** Supply this page's content for ONE named layer (src/layers.ts' z slot).
   * The router never calls this directly: the layer stack walks z order once
   * per presented frame and skips hidden layers, so this must emit only that
   * layer's ops. `layer` is one of LAYER_BACKGROUND..LAYER_INDICATOR. */
  drawLayer(g: Graphics, world: World, tick: i32, layer: i32): void;
  /* The router calls these from the core's single HIT/SCROLL record, once per
   * presented frame. Defaults are empty: a page that does not react emits no
   * ops, so an unchanged input log still produces a byte-identical frame. */
  onHit(kind: i32, sector: i32, action: i32, target: i32): void;
  /* A ring sector whose declaration carries the hold gesture produces this
   * separately from a tap, with the page-local sector index. */
  onHold(sector: i32): void;
  onScroll(steps: i32): void;
}

/* Every page starts from the SAME dark wash. The earlier shared Chrome widget
 * filled the whole panel with the FOREGROUND token, which on the default
 * palette is a white field with a bright rim and hid the page geometry. This
 * keeps the panel black, paints the rounded field in BACKGROUND, then draws a
 * thin foreground border as an outline. It also keeps the 0x01/0x47/0x03 op
 * shape the state gate pins. */
export function pageWash(g: Graphics, world: World): void {
  // Graphics.color() returns a reused scratch Color. Never keep two of them:
  // the second call overwrites the first, which painted the whole panel in
  // the FOREGROUND token and produced the white-field bug. Each consumer gets
  // its own freshly built colour, used before the next call.
  const bg = world.bg;
  const fg = world.fg;
  g.background(g.color(bg.r, bg.g, bg.b, 255));
  g.fill(g.color(bg.r, bg.g, bg.b, 255));
  g.rect(4, 4, 232, 232, 8);
  g.noFill();
  g.strokeWeight(2);
  g.stroke(g.color(fg.r, fg.g, fg.b, 160));
  g.rect(4, 4, 232, 232);
  g.noStroke();
}
