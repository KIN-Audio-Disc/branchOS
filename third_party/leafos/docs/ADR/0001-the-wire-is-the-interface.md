# ADR 0001 — the wire is the interface

Status: accepted. Applies to every library in `KIN-v2`.

## Context

The device has one display, one HID, one audio path, and a radio that mirrors the
screen. Historically the same frame was produced independently by more than one
implementation: a C renderer, a hand-written JS port, and a second graphics
engine in another repo. They drifted — different symbol counts, inverted
semantics for the same op, and a wire that could disagree with the renderer.

Every one of those defects had the same shape: **one contract, several
implementations, nothing enforcing agreement.**

## Decision

The primitive and state ops of the renderer **are** the wire ops. There is one op
model and every participant is a consumer of it:

firmware GPU · firmware software rasteriser · browser · desktop mirror · iOS
mirror · host tests · tests' golden capture.

Consequences:

1. **One op table generates everything** — primitive header, sketch imports, wire
   codec, host bindings, doc tables. Committed artefacts are verified by
   regeneration in CI.
2. **The sketch imports the op table.** Its ABI is not a separate API that must
   be kept in step; it is the renderer's vocabulary.
3. **The mirror is a recording, not a re-render.** Consumers decode the op stream
   the device actually executed, so a mirror cannot show something the panel did
   not.
4. **Compositor concerns stay out of the wire.** The round mask, dithering and
   format conversion are applied by each consumer at present time. The wire stays
   a 240×240 rectangle of primitive ops.
5. **Backends are admitted by evidence.** The software span generator is the
   reference. A GPU backend takes over an op only where a golden fixture proves
   byte-identical output.

## What this forbids

- a second rasteriser, in any language, for any host;
- hand-written bindings on any consumer;
- an op that exists on the wire but not in the reference implementation (or the
  reverse);
- a "device-only" drawing path;
- a mirror that re-renders from state instead of decoding the recorded stream.

## Why fixed point matters here

The Apollo510 Lite GPU is documented with *fixed point functional units*, and the
software rasteriser is 16.16 integer. Cross-backend pixel identity is therefore
the silicon's premise rather than a hope — which is what makes consequence 5
achievable instead of aspirational.

## Consequences to live with

- A new effect must be expressible in primitive ops, or it becomes several ops.
  This is the price of a mirror that cannot lie.
- Adding an op touches the table, the reference implementation and the goldens in
  one commit. That is deliberate friction.
- Some effects are cheaper on the GPU in a formulation the wire does not carry.
  Those are expressed as compositions, and the device may fuse them internally —
  invisibly, because the fused result must still match the reference.
