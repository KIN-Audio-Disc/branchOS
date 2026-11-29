/* pages/home.ts — a p5-shaped HOME while the owner designs the pie.
 *
 * The sketch owns the picture: a clear, then ONE centred `text_angle` run whose
 * angle comes from the logical tick. The engine has no rotated-text verb, so
 * leafOS's replay seam renders this op through the core's MSDF sampler — the
 * same path the host's textDraw used, now driven entirely by AS.
 */
import { Graphics } from "../graphics";
import { World } from "../world";
import { rgb565 } from "../wire";
import { SketchPage } from "./interface";
import { BAM16, Colour565, bam16, u8Wrap, i32FromU16 } from "../types";

const LABEL = new Uint8Array(3); // "KIN", UTF-8; allocated once at module init
LABEL[0] = 0x4b;
LABEL[1] = 0x49;
LABEL[2] = 0x4e;

export class HomePage implements SketchPage {
    draw(g: Graphics, world: World, tick: i32): void {
        g.background(g.color(world.token(1, 0), world.token(1, 1), world.token(1, 2), 255));

        // One full turn per 30 Hz presentation: the runtime refuses odd ticks.
        const angle: BAM16 = bam16((i32FromU16(world.frameCount) + 1) * 2184);
        const ink: Colour565 = rgb565(u8Wrap(world.token(0, 0)), u8Wrap(world.token(0, 1)), u8Wrap(world.token(0, 2)));
        g.text(LABEL, 120, 120, 96, LABEL.length, angle, ink);
    }
}
