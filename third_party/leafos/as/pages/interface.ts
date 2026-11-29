/* pages/interface.ts — the one contract every named page implements.
 *
 * A page is a p5-shaped sketch: it receives the single Graphics surface, the
 * live 64-byte World fact record and the logical tick. It emits ops only. No
 * capture blob, no second rasteriser, no page-local state that survives a
 * frame. Six implementations live beside this file, one per LK_SCREEN_* id.
 */
import { Graphics } from "../graphics";
import { World } from "../world";

export interface SketchPage {
  draw(g: Graphics, world: World, tick: i32): void;
}

/* Every page starts from the SAME dark wash. The earlier shared Chrome widget
 * filled the whole panel with the FOREGROUND token, which on the default
 * palette is a white field with a bright rim and hid the page geometry. This
 * keeps the panel black, paints the rounded field in BACKGROUND, then draws a
 * thin foreground border as an outline. It also keeps the 0x01/0x47/0x03 op
 * shape the World gate pins. */
export function pageWash(g: Graphics, world: World): void {
  // Graphics.color() returns a reused scratch Color. Never keep two of them:
  // the second call overwrites the first, which painted the whole panel in
  // the FOREGROUND token and produced the white-field bug. Each consumer gets
  // its own freshly built colour, used before the next call.
  g.background(g.color(world.token(1, 0), world.token(1, 1), world.token(1, 2), 255));
  g.fill(g.color(world.token(1, 0), world.token(1, 1), world.token(1, 2), 255));
  g.rect(4, 4, 232, 232, 8);
  g.noFill();
  g.strokeWeight(2);
  g.stroke(g.color(world.token(0, 0), world.token(0, 1), world.token(0, 2), 160));
  g.rect(4, 4, 232, 232);
  g.noStroke();
}
