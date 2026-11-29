/* wire.ts — the leafOS operations layer's byte-writer surface.
 *
 * Framing, opcodes and payload order are GENERATED from the pinned
 * third_party/kin-engines/kdp/ops/ops.json into wire.generated.ts. This file
 * keeps only leafOS's vocabulary constants and the RGB565 packer; it owns no
 * byte layout. tools/genops-as/genops_as.py --check is a gate row.
 */
export * from "./wire.generated";

export const PEN_FILL: u8 = 0;
export const PEN_STROKE: u8 = 1;

export const RES_KIND_IMAGE: u8 = 0;
export const RES_FMT_RGB444: u8 = 4;

export const SPRITE_FLAG_MIRROR_Y: u8 = 0x01;
export const SPRITE_FLAG_ROW_FADE: u8 = 0x02;
export const SPRITE_DITHER_EXACT: u8 = 0;
export const SPRITE_DITHER_ORDERED: u8 = 1;

export const IMAGE_FLAG_REVERSE_Y: u8 = 0x01;
export const IMAGE_FLAG_ROW_FADE: u8 = 0x02;
export const IMAGE_FLAG_CLIP_MEDALLION: u8 = 0x04;
export const IMAGE_FLAG_CLIP_REFLECT: u8 = 0x08;
export const IMAGE_DITHER_EXACT: u8 = 0;
export const IMAGE_DITHER_ORDERED: u8 = 1;

/* RGB565 is the frozen `fill`/`stroke`/`clear`/`*_rgba` colour field. The
 * writer widens exact 8-bit ink with pen_rgb888 beside the enable op. */
export function rgb565(r: u8, g: u8, b: u8): u16 {
  return <u16>(((<u16>r >> 3) << 11) | ((<u16>g >> 2) << 5) | (<u16>b >> 3));
}
