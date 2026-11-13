# LeafOS SDK — engine rundown (as built, browser simulator)

> **Status: the TypeScript simulator described here is RETIRED (unmounted,
> 2026-10-14).** Every pixel of `/kin` now comes from the wasm core; this
> document is kept as the _reference map_ of the simulator that was replaced, not
> a description of what runs. For what runs, read [`LEAFOS.md`](./LEAFOS.md) (the
> emulator design: shared C core, `gyrfalcon`, ports, hosts) and the `$lib/leafos/`
> rows below. `KIN_SPEC.md` is the machine model.
>
> **Live vs unmounted — the only `/kin` modules that execute** are
> `$lib/leafos/{panelHost,panelView,osPanel}.ts` (wasm owner, blit, device console),
> `$lib/kernel.ts` (the single frame scheduler, still driving the `panel` +
> `slideshow` tasks), `$lib/releases.ts`, `$lib/ring/geometry.ts` (the ring
> algorithm), and the Discogs crate/search half of `$lib/os/store.svelte.ts`
> (`os.ui`, `os.library`, `osActions`, `selectedIndex`/`selectedFrame`), and
> `$lib/os/config.ts` (stage/palette constants — imported by the mounted store, so
> live, despite what this paragraph used to claim). The sim classes
> (`$lib/os/apps/{element,ring,leafos}.ts`) and `$lib/os/compositor.ts` were
> **deleted on 2026-10-17**: zero inbound imports anywhere, the wasm core having
> replaced the sim; recoverable from git history. Everything under `$lib/cd/` is
> UNMOUNTED reference — it paints nothing — except the pure geometry/label modules
> the test suite now pins (`tests/kin-geometry.test.mjs`,
> `tests/kin-label-art.test.mjs`).
>
> Keep this doc honest about what is verified: a claim here that cannot be
> reproduced by a command in this repo is `OPEN`, not done (AGENTS.md §5).

Small operating system for the `/kin` medallion — one frame scheduler, one
state tree, a layer registry that drives the render, design tokens for all
canvas style, and full-state presets. Built by strangler (kernel → engine
loop → intervals → store P1–P4 → compositor → tokens → transitions) with the
per-step evidence recorded in `CHANGELOG.md`. **That machine now lives in the C
core**; the sections below describe the TypeScript implementation it replaced.

## Module map

| Module                    | Job                                                                                                                                                                                                                                                                                                                                                                                                    |
| ------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `$lib/kernel.ts`          | Single rAF owner. Ordered tasks, hidden-tab gate.                                                                                                                                                                                                                                                                                                                                                      |
| `$lib/os/store.svelte.ts` | The one `$state` tree + actions + persistence. Must be `.svelte.ts` (plain `.ts` can't hold runes — SSR 500).                                                                                                                                                                                                                                                                                          |
| `$lib/os/config.ts`       | Visual defaults (stage, palette, ring metrics, font size). Seeds `os.design`.                                                                                                                                                                                                                                                                                                                          |
| `$lib/releases.ts`        | `Release` data (metadata + cover set, swap discipline).                                                                                                                                                                                                                                                                                                                                                |
| `$lib/cd/`                | Headless twin-disc engine: `cdEngine` (loop body as kernel task), `cdShader` (Stam grating + polar smear; reference: `diff.pdf` at repo root, Stam 1999), `discGeometry`, `studio`, `labelArt`, `osConsole` (the legacy CD console, now reached only through the Disc tab of the device console, mounted lazily).                                                                                      |
| `$lib/leafos/`            | The host layer: `panelHost.ts` (SOLE wasm owner — load, tick, input injection, core setters + getters, blob save/load), `panelView.ts` (blit + cost overlay), `osPanel.ts` (the DEVICE console mounted on `/kin` — Machine / Tokens / Cost / State / Disc tabs bound to the `PanelHost`, not to the sim store; owns no timer — the page calls `syncReadouts()` from the existing `panel` kernel task). |
| `routes/kin/+page.svelte` | Page (composition root).                                                                                                                                                                                                                                                                                                                                                                               |

## Kernel

> **Retired topology (unmounted 2026-10-14):** the three tasks below are the
> simulator's task set, not the live one — `/kin` now registers only `panel`
> (+ `slideshow`) from `routes/kin/+page.svelte`; `engine` lives on inside
> the uncalled `mountCdDisc`, and `console-sync` inside the Disc-tab-only
> `mountOsConsole`. Nothing below executes.

```ts
addTask('medallion', (dt, now) => {…}, 'present'); // present: crops the GL canvas
addTask('engine', stepEngine, 'render'); // render: draws the GL canvas first
addTask('slideshow', …); setTaskEnabled('slideshow', false);  // gated 1s tick
addTask('console-sync', …);               // 0.3s blade refresh accumulator
startKernel(); removeTask(name); stopKernel(); setTaskEnabled(name, on);
```

Phase rule (`$lib/kernel.ts`): `addTask(name, step, phase)` with `KernelPhase =`
`input|sim|render|present` (`PHASES`). The kernel runs phases in order;
registration order decides only _within_ a phase — `render: engine` →
`present: medallion`, so the medallion never crops a stale frame.

`dt` clamped 0.05. Skips work while `document.hidden`. No `setInterval`
anywhere on this surface.

## Store (`os`)

```
motion   tilt, tiltTop, activeDisc, spin, spinRPM, cruiseRPM, spinMode,
         paused, release (disc label {id,title,coverUrl})
look     exposure, grating{}, wear{}, grooveDepth/Count, strobe, eyeHz,
         smear, detune, coat{}, optical{}, lights[]
layers   screen, order[], channels{id: {target, current, blend, visible,
         rate, txtype, txdist, txzoom}}, transforms{id: {x,y,scale,rot}}
library  results, crate (Release[]), chosen{id:index}, query, hasSearched,
         searchedQuery, searching, error, tick
ui       panelPos, cratePos, panelOpen, crateOpen
design   fonts{family,weight,size,color}, colors{ink,veil},
         alphas{track,veil}, sizes{ringPadding,ringWidth,element},
         easings{veil,ring,cruise}, palette ('signal'|'ember'|'bone')
```

Rules: cross-module writes go through `osActions` (search, addToCrate,
removeFromCrate, cycleImage); same-module code may touch leaves. `Release`
instances update by swap (`withImages`), never mutation. 60fps leaves stay
raw numbers. DOM refs stay page-local (not app state).

`osActions.search()` owns fetch + 8-release prefill + slideshow enable.
`syncDiscLabel()` pushes the crate lead (chosen frame, relay URL) into
`motion.release`. `noteStoreChange()` debounces envelope writes (500ms).

## Compositor

Paints register once with closures over sim instances; the task calls
`paintLayers(sctx, STAGE)` and knows nothing about layers:

```ts
registerLayerPaint({
	id: 'veil',
	screenSpace: true,
	paint: (s) => leaf.draw(s, `${Math.round(ring.value)}%`, element.radius())
});
```

`placeLayer` applies, per channel: visibility (hard cut) → opacity ease →
`globalCompositeOperation` blend → transform + transition flourish →
paint, all under save/restore. Order = `os.layers.order`.

Actions: `showScreen` (targets from `SCREENS`), `updateLayers(dt)`
(per-channel rates), `layerOpacity/Transform`, `setLayerTarget`,
`setLayerBlend`, `setLayerVisible`, `moveLayer` (swap notifies),
`transitionProgress` (0..1 from the opacity ease).

Transitions: `fade` (opacity only), `rise` (`txdist` px upward while
fading), `zoom` (`txzoom` punch). They ride ease progress and vanish at
rest. `visible` is instant by design — flourishes fire on _target_
changes (screens, sliders), not solo toggles.

## Design tokens

All canvas style reads `os.design` at draw time (live-tunable):
fonts via `applyAlpha(hex, a)` helper, ring geometry, element size +
palette set (`PALETTES`), per-system ease rates (veil/ring/cruise/layer
channels). `STAGE` stays structural (read at mount).

## Presets + envelope

`kin-os-v1`: `{version: 1, crate, chosen, presets, panel/ui prefs}`.
`UserPreset = {name, screen, preset(motion), layers?, design?}` —
factory presets carry motion+screen; saved looks carry full state.
Legacy keys (`kin-crate-v1`, `kin-crate-sel-v1`, `kin-os-presets-v1`)
import once on both load paths, then delete. `snapshotLayers/Design`

- `applyLayerSnapshot/Design` do the capture/restore; console refreshes
  the whole pane after apply.

## Console + bridge

Two Tweakpanes, split by what drives what:

- **`$lib/leafos/osPanel.ts` — the DEVICE console (live).** Mounted on `/kin`,
  bound to the `PanelHost` rather than the sim store. Tabs: **Machine** (screen
  request, polar mode, input injection — tap / longpress / swipe / rotate — plus
  tick / playing / screen / wheel-steps readouts), **Tokens** (fg/bg/ac RGBA
  0-255 + dither, write-through to the core setters), **Cost** (live core
  telemetry: `dirtyLines`/`panelBytes`/`gfxOps`/`touchedPixels`/`cyclesEst`/
  `audioMargin`/`powerEst` — the last two are RELATIVE scores, KIN_SPEC §7),
  **State** (save/restore the device blob through `saveBlob`/`loadBlob`), and
  **Disc** (the CD console, mounted only when that tab's button is pressed, so
  its 3D dependency graph stays off the first paint).

**Not rendering — decided direction, not yet built (2026-10-14).** The Disc tab's
controls are inert: `mountCdDisc` is unmounted / uncalled since the /kin
consolidation and it was the only caller that would start the CD engine's
render task
(`cdEngine.ts` `addTask('engine', stepEngine, 'render')`), so nothing consumes
`os.look` / `os.motion` any more. Keeping the tab mounted is a deliberate owner
call ("just leave it for now"). The decided wiring is **two framebuffers named
`CD_DATA` and `CD_COVER`** — the existing twin-disc concept (`cdEngine.ts` "data
side below, flipped label side above"; `labelArt.ts` `backFaceTexture` /
`coverTexture`; sim layers `discA` / `discB`). **Neither name exists in the tree
yet.** Constraint to settle before wiring: `KIN_SPEC.md` keeps a
single-RGB222-framebuffer discipline (one 240×240 RGB222 frame = 57,600 B), so
two more full framebuffers in the core would be +115,200 B against a 17.6 KiB
module — decide whether they live in the core or host-side.

- **`$lib/cd/osConsole.ts` — the legacy CD console.** Reached only through the
  Disc tab. It still takes the `OsConsoleBridge` seam (`OsLayerBridge` +
  `OsScreenBridge` + pause), rebuilt from `$lib/os/store.svelte` inside the lazy
  mount. Its Screens / My-presets / Status / Layers / Design folders bind sim
  leaves that nothing paints — inert by construction, and the next group to
  split out from the CD-only folders.

## Dev handle

DEV-only `window.__os = os` (stripped from prod): poke the running OS
from devtools or the headless rig — the tightest tuning loop. Tweakpane
number inputs don't reliably commit _programmatic_ input events (view
updates, store disagrees); real drags and `__os` writes always land.

## Verification discipline

**Reproducible from this repo (run it):**

- `pnpm --filter store check` 0/0 · `pnpm build:store` green.
- No automated coverage of this surface exists: `tests/*.test.mjs` are backend
  suites (commerce, sync, processing, SEO) and none import `lib/os`, `kernel`,
  or the `/kin` route. CI runs `pnpm check`, `pnpm test`, and the prettier gate.

**`OPEN` — previously claimed as measured, but not reproducible here.** These
were observations from an ad-hoc headless-Chromium + SwiftShader session. No such
rig is committed (no playwright/puppeteer dependency, no browser test file), so
treat them as unverified until `tools/kin-rig/` exists with golden frames and a
pixel report (`LEAFOS.md` §7, slice S3):

- Headless Chromium + SwiftShader rig: zero page errors on every pass.
- Settled pause is 0.00% static (ring frozen; veil is the pause affordance).
- play→label swings ~20% and round-trips home with 0.00% settle.
- Rise flourish ~5% mid-flight, pixel-identical at rest.
- Search 10 results, slideshow rotates, crate + selection + presets
  survive reload via the envelope, legacy keys migrate-then-delete.
- Cross-run pixel comparisons are confounded by frozen spin phase (~11%
  GL noise) — compare within a run, or compare state, not pixels.

The determinism gap behind that last point is structural, not a nuisance: the
simulation reads wall-clock time and live `dt`, so no frame is reproducible. That
is exactly what [`LEAFOS.md`](./LEAFOS.md) §3 fixes with a fixed logical tick and
byte-identical determinism (visual golden hashes suspended — see `LEAFOS.md` §3).

## Recipes

- **New layer**: add channel + transform entries, `registerLayerPaint`,
  append id to `order`/screens. No loop edits.
- **New token**: add to `os.design` (seed from `config.ts`), read at draw
  time, add a Design blade.
- **New preset**: factory tuple in `OS_PRESETS`, or tune live → Save this
  look → full state in the envelope.
