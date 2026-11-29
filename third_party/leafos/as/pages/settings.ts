/* pages/settings.ts — SETTINGS: one row per live layer gate.
 *
 * The four layer bytes in the World block are the switches. The page only
 * draws their state; the host owns the state machine.
 */
import { Graphics } from "../graphics";
import { World } from "../world";
import { TextLabel } from "../components";
import { SketchPage, pageWash } from "./interface";
import { u8Wrap } from "../types";

export class SettingsPage implements SketchPage {
  private label: TextLabel = new TextLabel();

  draw(g: Graphics, world: World, tick: i32): void {
    pageWash(g, world);
    for (let i: i32 = 0; i < 4; i++) {
      const on: bool = world.layer(u8Wrap(i)) != 0;
      const y: i32 = 48 + i * 36;
      g.fill(g.color(on ? world.token(2, 0) : world.token(1, 0),
                     on ? world.token(2, 1) : world.token(1, 1),
                     on ? world.token(2, 2) : world.token(1, 2), 255));
      g.rect(24, y, 192, 24, 6);
      if (on) {
        g.fill(g.color(world.token(0, 0), world.token(0, 1), world.token(0, 2), 255));
        g.circle(196, y + 12, 14);
      }
    }
    this.label.draw(g, world, tick);
  }
}
