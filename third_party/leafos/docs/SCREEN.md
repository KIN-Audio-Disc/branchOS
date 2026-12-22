# SCREEN — shipped sketches

**Read the status first.** What draws today is six World-fact sketches in
`src/pages/*.ts`, registered in `src/generated/pages.ts` and selected by
`KestrelRouter` in `src/runtime.ts`. `src/entry.ts` publishes `present`; the
`draw`/`drawPage` doors are named refusals from the retired composition.
`pageWash` is the shared chrome. Routing uses `world.screen` only, read from the
core's own state record (`src/world.ts`, `src/generated/state.generated.ts`);
swipe is an unbound gesture. Verbs with no engine support are named refusals
(`docs/GRAPHICS_API.md` §6), not silent fallbacks.

## The AS frame order (shipped)

The layer stack in `src/layers.ts`, not an implicit call order, is the authority
for what a presented frame contains and in what order. It has five fixed,
allocation-free records, walked once from z 0 to 4 by the one presentation
path; each page in `src/pages/` answers `drawLayer(g, world, tick, layer)` for
the content it assigns to a slot. Each page's static `ViewSpec` is walked by
`src/ui/render.ts` inside that walk; the framework emits only through
`src/graphics.ts` and adds no opcode or import (`docs/UI_FRAMEWORK.md` §6).
A shell layer gate hides ONLY that layer's provider ops: the core state read,
routing and the crossfade scope remain.

| z | layer | shell gate (`src/world.ts`) | PLAYING content |
|---|---|---|---|
| 0 | `background` | `LAYER_GFX` | shared `pageWash` |
| 1 | `page` | `LAYER_TEXT` | the shell-bound cover |
| 2 | `ring` | `LAYER_MENU` | declared ring arcs and sector labels |
| 3 | `text` | `LAYER_MENU` | the shell label from `state_host` |
| 4 | `indicator` | `LAYER_IND` | white track and coloured progress sweep |

The track and the sweep are the always-on indicator pass, drawn AFTER the
shell label: that is where the shipped frame has always published them, so a
layer assignment cannot move one op past another. The other five pages keep
their existing frames the same way — HOME puts its motion rect in
`indicator`, SETTINGS its two readback shapes there, BROWSE/PLAYLIST/HISTORY
their rows in `page`.

A live core transition opens ONE outer `push`/`penAlpha` scope around the walk
and closes it with `pop`; no transform is added. The alpha is computed in
`src/layers.ts` from the same core from/to/progress fields and the pin's one
BAM table the router used before. `PresentationLoop` in `src/runtime.ts` still
presents on even ticks only, refuses a repeated tick, and calls `g.flush()`
exactly once per accepted tick.

Authority for the AS tree:

| question | authority |
|---|---|
| where is a control, what does a tap resolve to, which screen does a link reach | the generated nav records and the ring declarations in `src/pages/<module>.ts` (`docs/INTERACTION.md`) |
| what a page's view tree/layout/hit geometry is | `src/ui/view.ts` + `src/ui/layout.ts` + `src/ui/polar.ts` (`docs/UI_FRAMEWORK.md`); the shared reference is the same `PolarRegion`/`HitRegion` paint and hit read |
| what a screen IS | `src/pages/*.ts` via `src/generated/pages.ts` |
| the frame's order | the AS layer stack in `src/layers.ts`, walked z 0..4 once per presentation, plus the router's one `g.flush()` |
| what a pixel is | `docs/GRAPHICS_API.md` (wire and renderer) |

## History — the retired C composition

The C page painters and their capture-derived AS parity ports were retired in
`9f59ac4`. Their page table, chrome verbs, pass lists, cursor encodings and
frozen frame pins are a **historical record**, not a live inventory: the prose
that described them was removed from this file and belongs to
`git log -- docs/SCREEN.md` and `git show 9f59ac4`. No file from that
composition is a live claim here. `docs/ADR/0001-the-wire-is-the-interface.md`
is the authority for the tree that replaced it: one authored World, generated
doors, one executor and one recorded op stream.

## What must not move

- the `LK_SCREEN_*` numbering (wire-visible)
- the three encodings of the selection fact (`world.selection` in `src/world.ts`): HOME's ring sector, BROWSE's
  `row * LK_BROWSE_COLS + col`, and PLAYLIST's two panes packed into one int
  (a readback that needs to unpack it, or a field to hold a decoded pane, is a
  different change with a save-blob consequence)
- the wire-visible surface and the deterministic mapping from input to frame:
  op codes, `LK_SCREEN_*` ids, the three selection encodings, and the
  native-vs-wasm comparison in `tests/release/leafos-wasm.test.mjs` (release
  only). What a screen PICTURES is explicitly allowed to move while the UI is
  being shaped — the five frame-pin rows and their committed hashes were removed
  for exactly that reason
- the INTERACTION ORDER as a PAGE fact: the scrim sits between the page's face and
  its controls (`INTERACTION.md` §4c) because the page calls the layout's verbs in
  that order — stated in the page, not trusted to a pixel test
- integer-only, allocation-free, no clock in the draw path (`AGENTS.md` §2)

## The design-goldens switch: one environment variable, ctest's and node's own skip counts

While the composition is being redesigned the pins that hold its PIXELS are
what churn, and re-baselining them is a deliberate act in the commit that shows
what moved. `LEAFOS_DESIGN_GOLDENS` is the one switch that excuses them. It is
**opt-in**: unset, empty, or any value outside `1,true,yes,on` is the enforced
behaviour — exactly what every gate did before the switch existed — and the
tokens are the same in the ctest runners and in the node gates (`tests/leafos-history-fixture.test.mjs`).
Nothing was deleted to make room for it when it landed: each pin moved to where
its runner could count a skip, and every property beside it stayed where it
was. The radial and band rows it later excused went with the C-page layer.

**How a skip is made visible (the part the first attempt got wrong).** Both
runners have a skip primitive of their own, and both of them COUNT it:

- ctest — the pins are their own rows, and `SKIP_RETURN_CODE 77` is on each
  (`CMakeLists.txt`). Switched on, the binary returns 77, ctest records the row
  `***Skipped` and prints, WITHOUT `-V`, `The following tests did not run:` with
  the row names.
- node — the pins are their own `test(...)` calls with `{ skip: DESIGN_SKIP }`
  (`tests/leafos-history-fixture.test.mjs`), so node prints one `﹣ <name>` per skipped pin and
  `ℹ skipped N` in its own summary.

A `printf` from inside a PASSING test is discarded by ctest unless `-V`, and
that is why the previous attempt was invisible. Nothing here prints a count.

**The gate says it in one line.** `scripts/gate.sh` runs ctest (with
`--output-junit`) and then `node --test tests/*.test.mjs`, adds the two
runners' OWN skipped counts, and prints:

```
DESIGN MODE: 16 design golden(s) SKIPPED [mode=design, source=LEAFOS_DESIGN_GOLDENS=1] — green does not mean verified
```

With the switch unset the same line prints `0`, and a non-zero count there
FAILS the gate: an excused pin nobody asked to excuse. The count is never a
hand-kept list.

**Release mode is stricter.** `.github/workflows/release.yml` sets
`LEAFOS_RELEASE_GATE=1` on its gate step alongside the design switch: any
skipped golden then FAILS the gate even in design mode. Local design work keeps
the opt-in; publication never ships unverified composition. The verdict is one
shell function in `scripts/gate.sh`, driven with a skipped golden by the
negative control in `tests/leafos-release.test.mjs`.

### What the switch may excuse — the DESIGN goldens

| row / test | pin | where |
|---|---|---|
| `golden-frames-core` | 10 core + 4 polar unbound scene hashes | `tests/test_core.c:261`, `:275` |
| ″ | bound PLAYING / PAUSED frames | `tests/test_core.c:1656`, `:1668` |
| `pack-no-mount-golden` | unmounted BROWSE + PLAYING frames | `tests/test_pack_bind.c:106`, `:107` |
| `pack-medallion`, `pack-medallion-fallback` | the decoded medallion frames | `tests/test_pack_bind.c:1008`, `:1095` |
| `pack-mounted-frames` | a mounted pack's BROWSE + PLAYING frames | `tests/test_pack_bind.c:1218`, `:1219` |
| node `native runner scenes: the 14 committed frames are pinned` | the 14 scene hashes | `tests/leafos-text-runs.test.mjs` |
| node `text-playing: unbound PLAYING is the committed frame` | unbound PLAYING | `tests/leafos-text-runs.test.mjs` |
| node `text-playing: the bound PLAYING and PAUSED frames are pinned` | `TEXT_BOUND_NOWPLAY` / `_PAUSED` | `tests/leafos-text-runs.test.mjs` |
| node `text-playing: the scrub frames carry the rows too` | `TEXT_BOUND_CD_HOVER` / `_CD_SPIN` | `tests/leafos-text-runs.test.mjs` |
| node `history fixture: the committed image is the locked sha256` | the committed image's sha256 | `tests/leafos-history-fixture.test.mjs` |

The two coarse frame pins (`frame-golden-home-clock`,
`frame-golden-playing-refusal`) are RETIRED with the C page layer: the ctest
rows, their host-only painters and the frame-golden translation unit are
deleted, and no blank frame replaced their numbers. Every committed frame
expectation now lives in ONE table, `tests/scenes_expect.h`
(`tests/scenes_expect.c`) — its scene rows are HISTORICAL and printed, not
asserted. What the surviving ctest row proves is recorded beside it in
`CMakeLists.txt` (`golden-frames-core`).

### What it may never excuse — CORRECTNESS, enforced in every mode

These rows carry no `SKIP_RETURN_CODE` and never read the variable, and where a
pin shared a binary with them the binary was split in two (`core-gate` vs
`golden-frames-core`, `status-band-placement` vs the now-retired
`status-band-label-pin`) rather than excusing the whole file:

- wasm determinism — `tests/release/leafos-wasm.test.mjs`: one input log, the
  same frame and work counters native and wasm, with a negative control; runs
  at release, not on a UI edit;
- source ↔ published artefact — `tests/artifact/leafos-wasm.test.mjs`: byte
  drift with the pinned compiler, ABI export set with another toolchain; a
  path-filtered push lane, not the dev suite;
- the pin / op-surface record — `tests/leafos-op-surface.test.mjs`, run as its
  own gate step;
- pack integrity — `pack-mount`, `pack-refusals`,
  `pack-tile-fallback`, `pack-reach`, `pack-remount` (`tests/test_pack_bind.c`);
- the work counts — the retired `radial-budget`, `radial-scroll-budget`, and
  the scroll rows' tick counts were correctness rows in the retired ring
  renderer, not design pins;
- the glyph pins — `TEXT_GOLDEN_HASH`, `RASTER_FRAME`, `RASTER_SHADOW_FRAME`,
  and the `text-run-*` / `text-raster-*` / `text-shadow-*` rows: they pin a
  component's own output, which a composition change does not move;
- every PROPERTY stated next to a pin: the aperture, the flush edge, the rim's
  bucket count, `textAnalyseDiff`'s band/hub/tab partition, the `notEqual`
  "ink appears" checks, the D5 determinism `memcmp`, the two `--gate status`
  holders above, and ctest's `math-gate`, `pen-gate`, `status-band-clock`,
  `status-band-placement` and the rest of the property rows.

### What a design change still owes

Green under the switch is NOT a verified green, and it is not a design change:
a pixel change also moves the published core, so a release must carry the new
`dist/leafos-core.wasm` with its derived pin (`npm run pin` — AGENTS.md §3: the
pin is derived, never hand-edited). There is no C rebuild step — the C lane is
retired and the AS World is the build authority — and the pins excused here
must be re-baselined by the commit that shows what moved.
