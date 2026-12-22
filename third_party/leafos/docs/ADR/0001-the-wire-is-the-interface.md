# ADR 0001 — the wire is the interface

Status: accepted. Applies to every library in `KIN-v2`.

Sections marked **history** are records of the C→AS cutover, not live claims
about files in this tree. The decision, its consequences and the AS-only tree
are the live authority.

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
4. **Compositor concerns stay out of the wire.** The round mask and presentation
   are applied by each consumer at present time; the quantizer is not a
   per-consumer choice — gyrfalcon owns one blue-noise policy at
   `site/docs/QUANTIZATION_AUTHORITY.md` (Bayer 4×4 is no longer live policy).
   The wire stays a 240×240 rectangle of primitive ops, and its `dither` field
   stays frozen until an owner-gated wire change.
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

## Consequence: the AS guest authors the fact store (owner decision, 2026-12-16)

leafOS becomes this project's own p5-style superset: a fully typed
AssemblyScript guest that authors world state and draws by emitting `ops.json`
ops. The host reads those facts through generated doors only and keeps no second
copy, leaving one seam at the branchOS↔leafOS boundary.

This changes AUTHORSHIP, not authority: `ops.json` still generates every view,
and gyrfalcon's `kin-engines/gyrfalcon/src/ops_exec.c` remains the one reference executor. A separate
animal-named executor repo was considered and rejected — the executor is
already in gyrfalcon, and a third mirror would add cascade cost without speed.
Resource bytes (catalog, images, text metrics) stay host-side behind doors: the
guest has a pinned arena and zero host heap.

## Consequence: the C-free tree is a domain OS (design record, 2026-12-16)

The decision above changes **authorship, not authority**. Deleting `src/*.c` is
the cheap half of the migration; the improvement is carrying the core's hard-won
invariants into one typed AssemblyScript OS and collapsing the identities that
produced the old drift. This section is the criterion the `full-as-*` cascade is
executed against. It does not reopen the decision.

### What leafOS contains

leafOS is not a drawing guest with a few doors. These are its domains; the
right column is what stays in another repository and why.

| Domain | leafOS authors | Stays elsewhere |
|---|---|---|
| World / facts | one typed store, TLV + CRC codec, generated doors | host owns bytes, clock and arena |
| Pages / drawing | six p5-style pages, components, layers, transforms | gyrfalcon `ops_exec.c` is the one executor; mirrors decode the recorded stream |
| Interaction / nav | gesture facts, ring decisions, action targets | nautilus owns the detent model; host delivers input |
| Sound — transport | playing, seek/scrub, media time, queue/repeat, volume, crossfade facts and intents | noctilio's `noctilio_transport_*` remains the transport authority; branchOS owns the audible player (`KIN-AGENTS/docs/AUDIO_PLAYBACK_STATE.md`) |
| Sound — processing | gain/EQ **controls** and spectrogram **tile values** (dB, not colours) | noctilio runs DSP/FFT/spectrogram; KIN Connect owns tempo and colormap; branchOS owns one DSP engine |
| Library | LIKED bitset, weaver playlists, 64-session history, session clock rules, mounted-pack facts, cover handles | canonical catalog rows, tags, cover bytes and host intent stay in kin-engines/catalog, pica and KIN Connect |
| Settings | typed registry rows (key, type, default, min, max), crossfade value, LK01 persistence | host preference store is a different noun, never a second writer |
| Text / typography | label and layout intent, `textWidth` decisions | sepia metrics and atlas bytes stay host-side behind a door |
| Motion | tweens, spring, easing, wheel facts | nautilus Q16 sampler and the host's 60 Hz clock |
| System / runtime | tick index, registry, tokens, transitions, cost, PRNG, sticky overflow | host supplies real time and presentation cadence |
| Styles / doors | generated design tokens, one generated door table | `ops.json` and the pin generate every view |

Drawing, sound, library and settings are one authored World, not four stores
with four mirrors. A fact that a page draws and a fact a host reads are the
same field reached through the same generated door.

### Target tree

With the C core gone the guest is no longer a side directory: AssemblyScript
**is** the source. The tree becomes:

```
src/
  entry.ts        export surface only: abi(), ptr/cap doors, present()
  runtime.ts      presentation loop and cadence; no facts, no draws
  world/          ONE authored store — store.ts + codec.ts
  pages/          six p5 pages, ring declarations, generated registry
  graphics/       Graphics facade, components, layers, transforms
  sound/          transport.ts, processing.ts, spectro.ts, albatross.ts
  library/        catalog.ts, user.ts, persistence.ts
  interaction/    input.ts + nav.ts
  text/           metrics door, labels, glyph runs
  motion/         tweens, spring, easing, wheel
  system/         tick, registry, tokens, transitions, cost, prng
  styles/         generated design tokens
  generated/      abi / sketch / state / pins / nav
```

The move is one commit: 39 files previously named the old guest directory,
and the generators assert source paths by literal string. Paths are
regenerated, not hand-edited, and the gate is run on the moved tree.

### Rules carried forward

1. **One authored store.** A mirror may read; it may not write. No second fill
   point, no cached World copy and no last-tick fallback.
2. **One generated contract.** Ids, widths, door lists and op semantics come
   from `ops.json`, the pin and `tools/sketch-api.json`. No hand-written binding
   on any consumer.
3. **One noun per module.** Store, view, lane I/O, bridge and door table get one
   home each; cross-domain traffic goes through generated doors.
4. **Host owns resources and time.** Bytes, arena, clock, audible output and
   persistence drivers stay host-side. The guest owns facts and drawing intent.
5. **One executor, one DSP engine, one catalog authority.** No second
   rasteriser, no second transport state machine, no second tag vocabulary.
6. **Absence is named.** A missing lane has a documented default, never a zero
   a page would draw; defaults have one home; a CRC proves one field changed
   without moving another field's bytes.
7. **Bounded, sticky, observable.** Every queue and buffer is bounded, and
   overflow is a readable flag, never silent truncation.
8. **Integer only; no allocation after init; zero imports.** These are gates,
   not comments. The same `(facts, input log, tick count)` still produces a
   byte-identical frame.

### Port or delete — history

**Status: history.** The table records the C translation units considered at
the cutover; it is not an inventory of the tree and none of those paths is a
live claim. The decision and the rules carried forward above are not affected.

A C behaviour survives **only if** an AS domain still needs it **and** it can
exist once as a typed module with a generated id and a byte proof. Otherwise it
is deleted — a parity port whose only justification is the old C test is not an
improvement. Where bytes are the contract (ops, frame digests, tuned geometry,
LK01, LU01, pica v2, weaver v1), the AS replacement must prove identical bytes
**before** the C translation unit leaves the tree.

The translation is mechanical but strict: a C **fact** becomes a field of the
authored store; a C **verb** becomes a generated door; a C **algorithm** becomes
one typed AS module or stays in the engine that already owns it.

| C source | Fate |
|---|---|
| `state.c`, `tick.c`, `input.c`, `user.c`, `pack.c`, `settings.c`, `save.c`, `registry.c`, `nav.c`, `nav.generated.c`, `screens/state.c` | facts → authored store and generated doors |
| `sketch.c`, `pen.c`, `text.c`, `text_raster.c`, `image.c`, `draw.c`, `layers.c`, `components/medallion.c`, `cd.c`, `playback.c`, `motion.c`, `transition.c`, `wasm_bridge.c` | verbs and drawing intent → AS domains + gyrfalcon ops |
| `math.c`, `vec2.c`, `hsb.c`, `spring.c`, `ease_q16.c`, `prng.c`, `wheel.c`, `cost.c`, `wire.c` | port only if an AS domain needs the arithmetic and can prove its bytes; otherwise delete |

### Shapes refused in the new tree — history

**Status: history.** Each example below names a defect found in the C files
that were deleted, and the paths are the record of where it was found. They
are not live files or live rules; the AS tree must simply not reproduce the
defect class.

These are not hypotheticals: each is a defect actually found in the C files
being deleted, and the AS tree must not reproduce it.

- a god-header or a hand-written door table beside a generated one
  (`include/leafos/leafos_core.h` was 2,025 lines; the bridge TU 2,984);
- a module owning two nouns — the catalog TU also owned transport, and the
  sketch TU measured text that the text TU measured too;
- two implementations of one algorithm or draw path (the image resource emit
  and software fallback);
- three names for one noun (the state TU, the screen state TU and
  `src/generated/state.generated.ts` were all called "state");
- a fill point outside the store: `core_lane_adapter.ts` is temporary and is
  removed whole at the ABI bump that publishes guest-authored doors.

### Proof of improvement, not just deletion

Before a `full-as-delete-*` item is called done: there is no second store, no
hand-written binding, no new import in the artefact, and every generated
artefact regenerates identically. The gate proves the architecture, not the
absence of files.
