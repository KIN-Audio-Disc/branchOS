/* types.ts — semantic names for the AssemblyScript primitives a p5-shaped sketch uses.
 *
 * p5 names measured quantities and modes, not widths: textSize takes a `size`,
 * arc takes `start`/`stop` angles, and frameCount is an Integer (see the p5.js
 * reference under external/references/p5js). These aliases erase to the same
 * primitives, so op bytes, goldens and pins are untouched.
 *
 * Wrap is intentional: narrowing wraps modulo the target width; clamping/refusal is a separate decision.
 */
export type U8 = u8;
export type U16 = u16;
export type U32 = u32;
export type I32 = i32;

/* One turn is 65536 BAM16 units; the wire angle is i32, not a float radian.
 * BAM16/Colour565 stay as NAMES for the transport fields the C verbs take.
 * Pages name angles and ink semantically instead of naming those widths. */
export type BAM16 = i32;
export type Colour565 = u16;
export type Angle = i32;
export type Degrees = i32;
export type Milliradians = i32;
export type EmPx = u8;
export type Slot = u8;
export type Byte = u8;

/* p5-style vocabulary on top of the widths above. */
export type ColourChannel = Byte;
export type FrameCount = U16;
export type RectMode = U8;
export type EllipseMode = U8;
export type ImageMode = U8;
export type AlignMode = U8;
export type ColourMode = U8;
export type FontId = U8;

@inline
export function u8Wrap(v: I32): U8 { return <u8>v; }

@inline
export function u16Wrap(v: I32): U16 { return <u16>v; }

@inline
export function u32Wrap(v: I32): U32 { return <u32>v; }

@inline
export function i32FromU8(v: U8): I32 { return <i32>v; }

@inline
export function i32FromU16(v: U16): I32 { return <i32>v; }

@inline
export function i32FromU32(v: U32): I32 { return <i32>v; }

/* BAM16 wraps a turn the way the wire does: 65536 is the same angle as 0. */
@inline
export function bam16(v: I32): BAM16 { return v & 0xffff; }

/* Integer-only conversions. Truncating division is the contract: deg(12) is
 * 2184, not a rounded 2185, and the same rule applies to turns and mrad. */
@inline
export function deg(v: I32): Angle { return (v * 65536 / 360) & 0xffff; }

@inline
export function turn(n: I32, d: I32): Angle { return (n * 65536 / d) & 0xffff; }

@inline
export function mrad(v: I32): Angle { return (v * 65536 / 6283) & 0xffff; }
