# LeafOS — the AS-only guest (as authored)

> Authority: `docs/ADR/0001-the-wire-is-the-interface.md` — the wire is the
> interface, and the C-free tree is one typed AssemblyScript OS. The AS guest
> authors world state and drawing intent; gyrfalcon's `ops_exec.c` is the one
> executor and the host owns bytes, clock, arena and presentation. The C
> translation units left in `src/` are cutover legacy, not an authoring surface
> and not a source of truth for anything below.

## 1. What this is

LeafOS is one authored World and six p5-style pages in AssemblyScript. Pages
draw by emitting `ops.json` ops through `src/graphics.ts`; the host reads facts
through generated doors and keeps no second copy. There is one seam at the
branchOS↔leafOS boundary, one fill point for facts in `src/world_author.ts`,
and one typed view over the state record in `src/world.ts`. The browser is a
host, not a second renderer, and the mirror decodes the recorded op stream.

What this changes is authorship, not authority: `ops.json` still generates
every view, and the pin still names the bytes the consumers verify. No C
renderer, C page layer or C state lane is a live claim about this tree.

## 2. Module map

| Path | Job |
|---|---|
| `src/entry.ts` | export surface only: `abi()`, pointer/cap doors, `present()` |
| `src/runtime.ts` | presentation loop, `KestrelRouter`, page selection; no facts and no draws |
| `src/world.ts` | the one typed view over the authored World and the state record |
| `src/world_author.ts` | the one fill point: TLV + CRC encode of the authored facts |
| `src/state_lane_io.ts` | the bounded state-lane copy buffers, one home for their capacity |
| `src/pages/` | six named pages, their ring declarations and layers |
| `src/graphics.ts` | the ops facade every page draws through |
| `src/components.ts` | deprecated draw helper names (pages use `src/ui/components/`) |
| `src/ui/view.ts` | static `ViewSpec`, bounded node pool, layout cache, painter slots |
| `src/ui/node.ts` | `ViewNode`/`NodePool` records, flags, modifier chain, motion-slot validation |
| `src/ui/env.ts` | one `Environment` defaults home, scoped overlay stack, circular metrics |
| `src/ui/polar.ts` | polar-native coordinates, `PolarRegion`/`PolarProposal`/`PolarSize`, geometry helpers |
| `src/ui/layout.ts` | box `Layout` + polar `PolarLayout` protocols and built-in containers |
| `src/ui/modifiers.ts` | layout/paint/event modifier descriptors and named limits |
| `src/ui/hit.ts` | recorded hit regions and polar/box lookup (`hitTest`, `hitTestRow`) |
| `src/ui/render.ts` | z/layer render walk, environment scoping, polar projection to frozen ops |
| `src/ui/components/` | Ring, Hub, Text, Cover, List/Row, Grid/Tile, ProgressRing, controls, polar cells |
| `docs/UI_FRAMEWORK.md` | the UI framework contract (API, env keys, layouts, components, migration map) |
| `tests/leafos-ui-framework.test.mjs` | compiled-AS proof for layout, env, modifiers, polar geometry, hit agreement, determinism |
| `src/layers.ts` | the fixed presentation layer stack |
| `src/nav.ts` | input facts, tap resolution and the AS-owned history stack |
| `src/motion.ts` | tweens, springs and easing facts |
| `src/sound/transport.ts` | pure leafOS transport machine: six states, pair, position/duration ms, named refusals |
| `src/sound/queue.ts` | pure leafOS queue machine: bounded 64 entries, cursor, repeat, context |
| `src/sound/playing-view.ts` | PLAYING view modes, 60-tick scrub window, progress latch and cursor-reset consumption |
| `src/albatross.ts` | thin adapter feeding host facts into the leafOS machines and emitting the host intents |
| `src/generated/` | generated ABI, sketch doors, state reader, pages and nav records |
| `tools/sketch-api.json` | the door and ABI input; regenerated views are checked in `src/generated/` |
| `tools/gen-sketch-bindings.mjs` | generates the sketch imports and doors |
| `tools/gen-nav-registry.mjs` | derives the ring/nav registry from the page declarations |
| `tools/gen-pins.mjs` | derives the pin views |
| `tests/leafos-as-pages.test.mjs` | proves the page registry and draw contract |
| `tests/leafos-as-world.test.mjs` | proves the one-store view and its defaults |
| `tests/leafos-nav.test.mjs` | proves the AS nav/ring decisions |

The file list names homes, not policy owners. Output quantization belongs to
gyrfalcon's one blue-noise policy (`site/docs/QUANTIZATION_AUTHORITY.md`); Bayer
4×4 is no longer live policy. leafOS keeps facts and drawing intent, not a
second quantizer.

## 3. Determinism and integer-only constraints

A frame is reproducible iff these hold. They are carried forward from
`AGENTS.md` §2 and the ADR's "Rules carried forward"; each has a gate.

| # | Constraint | Where |
|---|---|---|
| D1 | No wall clock in the guest. Time is the tick index; the host quantises real time to ticks. | `src/runtime.ts` |
| D2 | Integer only. Geometry is Q16.16/BAM16; no float in the authored path. | `AGENTS.md` §2, `src/types.ts` |
| D3 | No allocation after init; buffers are bounded and reused. | `src/entry.ts`, `src/state_lane_io.ts` |
| D4 | No RNG in the authored path (`AGENTS.md` §2); the retired C PRNG row has no live substitute. | `AGENTS.md` §2 |
| D5 | Same `(facts, input log, tick count)` ⇒ a byte-identical frame and op stream. | `tests/leafos-as-wire-golden.test.mjs` |
| D6 | The logical tick is 60 Hz; presentation cadence is a host/policy property. | `src/runtime.ts`, `docs/KERNEL.md` |
| ADR | One authored store. A mirror may read; it may not write; no last-tick fallback. | `src/world.ts`, `src/world_author.ts` |
| ADR | Every queue and buffer is bounded; overflow is sticky and readable. | `src/entry.ts`, `docs/KERNEL.md` |
| ADR | Zero imports in the shipped artefact. | `tests/artifact/leafos-wasm.test.mjs` |

`tests/leafos-single-writer.test.mjs` is the one-store proof;
`tests/leafos-as-wire-golden.test.mjs` fixes the emitted bytes. Frame size,
stride and the reserved RGB222 bits are ABI facts until an owner-gated wire
change; the quantization authority does not move them.

## 4. ABI surface

`src/generated/abi.generated.ts` is the one home for the handshake number
(local ABI 524374): the high half is the wire version and the low half the door
count. A host compares it with `lk_wasm_abi()` before binding, so a guest built
against another door surface is refused instead of drawing bad facts.

The generated sketch doors in `src/generated/sketch.generated.ts` are the only
guest↔host calls. Facts arrive through the state reader in
`src/generated/state.generated.ts`; absence is a named answer, never a zero a
page would draw. The authored World goes back out through the single
`worldAuthored` door as encoded TLV + CRC bytes, unchanged. Ids, widths and
door lists come from `tools/sketch-api.json` and the pin; no consumer writes a
hand-written binding.

`tests/leafos-abi.test.mjs` parses the generated surface and the artefact;
`tests/leafos-doors.test.mjs` proves the door set. The published pin stays at
the release's ABI; the local ABI bump is proven here and published by the
owner-gated cascade, not by a hand edit.

## 5. Cost contract

Cost is read from the generated door surface; every value describes work that
was actually emitted. `dirty_lines` and `panel_bytes` are the line-flush
currency (KIN_SPEC §3b), `gfx_ops` and `touched_pixels` count emitted ops and
pixels, `cycles_est` is an integer per-op estimate, and `audio_margin` /
`power_est` remain labelled headroom and a *relative* score until measured
coefficients exist. The host displays these numbers; it does not recompute a
second copy.

## 6. Build + test matrix

| Target | Command | Proof |
|---|---|---|
| host gates | `npm test` | `node --test tests/*.test.mjs` — names its own totals |
| gate | `scripts/gate.sh --clean-first` | clean host build, ctest, then the node suite |
| artefact | pinned `dist/leafos-core.wasm` | the published C core is never rebuilt here: the AS World is the build authority; its pin stays a release product |
| ABI / doors | `tests/leafos-abi.test.mjs`, `tests/leafos-doors.test.mjs` | generated surface agrees with the artefact |
| release rehearsal | `node scripts/release.mjs --tag vX.Y.Z --dry-run` | asc guest rebuild, tree check, all three pins derived; commits and pushes nothing |

`package.json` defines `npm test`. The ctest rows and the design-goldens switch
are described in `docs/SCREEN.md`; the gate prints both runners' skip counts.
No pin or artefact is rebuilt as a side effect of a docs edit.

## 7. What `/kin` runs today

`src/entry.ts` exports `present()`; `src/runtime.ts` accepts a tick, presents on
the policy cadence and refuses a repeated tick. `KestrelRouter` selects one of
the six pages from `world.screen` through the registry in
`src/generated/pages.ts`. Each page answers `drawLayer(g, world, tick, layer)`
for the content it assigns to a fixed slot in `src/layers.ts`; a layer gate
hides only that layer's provider ops, never the state read or the routing.

Input arrives as facts through generated doors. HOME's six sectors are
declared in `src/pages/home.ts` and generated into the nav records in
`src/generated/nav.generated.ts`; the wheel carries detent cadence, not a
second selection model. The hub's refusal, back hint and clock are drawn from
the same typed facts. The host owns the clock, the resource bytes, the audible
player and persistence.

## 8. Domains

| Domain | leafOS authors | Stays elsewhere |
|---|---|---|
| World / facts | one typed store, TLV + CRC codec, generated doors | host owns bytes, clock and arena |
| Pages / drawing | six p5-style pages, components, layers, transforms | gyrfalcon is the one executor; mirrors decode the recorded stream |
| Interaction / nav | gesture facts, ring decisions, action targets | nautilus owns the detent model; host delivers input |
| Sound — transport | `src/sound/transport.ts` (six states, position/duration ms, named refusals) and the `state_host` ids 70..72,79 it publishes; `src/device.ts`/`src/albatross.ts` feed host facts and emit intents | host owns the audible player, decoding and the host-fact ids 73,74,80..84; the shell mirrors leafOS-authored values verbatim |
| Sound — queue | `src/sound/queue.ts` (bounded 64 entries, cursor, repeat off/all/one, context kind none/release/playlist/queue/history/single) and ids 75..78 | host executes the audible move; no shuffle/seed claim |
| Sound — playback view | `src/sound/playing-view.ts` (rest/scrubbing/paused/ended/unknown, 60-tick scrub window, progress latch, cursor-reset generation consumption) | page draws the ring; core owns the motion sampler and the reset jump |
| Sound — processing | gain/EQ controls and spectrogram tile values (dB, not colours) | noctilio runs DSP/FFT; KIN Connect owns tempo and colormap |
| Library | LIKED bitset, playlists, history, session rules, mounted-pack facts | canonical catalog rows and cover bytes stay in kin-engines/catalog |
| Settings | typed registry rows, crossfade value, LK01 persistence rules | host preference store is a different noun |
| Text / typography | label and layout intent, `textWidth` decisions | sepia metrics and atlas bytes stay host-side behind a door |
| Motion | tweens, spring, easing, wheel facts | nautilus Q16 sampler and the host clock |
| System / runtime | tick index, registry, tokens, transitions, cost, PRNG | real time and presentation cadence are host-side |
| Styles / doors | generated design tokens, one generated door table | `ops.json` and the pin generate every view |

Drawing, sound, library and settings are one authored World, not four stores
with four mirrors. A fact a page draws and a fact a host reads are the same
field reached through the same generated door.

## 9. Not in this tree

- No second rasteriser, sketch port, second transport/queue logic copy, DSP
  engine or tag vocabulary; each would be another implementation of one noun.
  leafOS owns the transport/queue logic and the host owns the audible player.
- No hand-written binding or second fill point: absence is named, defaults
  have one home, and a CRC proves one field changed without moving another's
  bytes.
- No device-only drawing path and no mirror that re-renders from state.
- No allocation after init, no float in the authored path, no import in the
  artefact.
- No host-side re-derivation of ring geometry or detent physics; the browser
  sends facts and reads doors.
