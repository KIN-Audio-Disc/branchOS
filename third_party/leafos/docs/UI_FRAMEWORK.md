# UI_FRAMEWORK — leafOS's SwiftUI-shaped framework, polar-first

Authority for the UI/UX framework under `src/ui/` (owner direction 2026-12-22,
including the polar-native grid in §10 of
`KIN-AGENTS/docs/LEAFOS_UI_FRAMEWORK.md`). Read with `docs/SCREEN.md` (five
layer slots), `docs/INTERACTION.md` (fixed-sector laws), `docs/OS_MODEL.md`
(single writer), `docs/API.md` (the frozen op surface) and `docs/STATE.md`
(the page-read machines that components render).

The framework is integer-only, clock-free, allocation-free after module init,
and emits only through `src/graphics.ts`; it adds no wire opcode and no import.
A page builds one static `ViewSpec` at init; a presented frame only runs the
cached layout pass (when its epoch changed), the polar hit lookup on recorded
regions, and the render walk.

## 1. Module map

| Path | Owns |
|---|---|
| `src/ui/view.ts` | `ViewSpec` (bounded `NodePool`, shared `LayoutCache`, `HitTester`, painter slots, epoch/invalidate) and the `Painter` hook for stateful components |
| `src/ui/node.ts` | `ViewNode` record, `NodePool`, node kinds/tags/flags, bounded modifier chain, `validateMotionSlots` |
| `src/ui/env.ts` | one home for `Environment` defaults, the scoped `EnvironmentStack` (`.environment` push/pop), circular `Metrics`, theme sync from `World`, colour packing and circle geometry |
| `src/ui/polar.ts` | polar-native coordinate/region home: `PolarRegion` (Disc/Annulus/Sector/Cell/Box), `PolarProposal`, `PolarSize`, `PolarCell`, `Box`, `PolarGridSpec`, and the geometry helpers |
| `src/ui/layout.ts` | `Layout` (box) and `PolarLayout` protocols, built-in box layouts (`VStack`, `HStack`, `ZStack`, `SafeCircle`, `List`, `Grid`, `AlongArc`) and polar-native layouts (`PolarGrid`, `PolarRing`, `PolarRadial`, `PolarSector`, `ArcList`, `PolarAlongArc`) |
| `src/ui/modifiers.ts` | the three modifier phases (layout / paint / event), descriptor records, `MODIFIER_LIMIT`, `LAYOUT_MODIFIER_LIMIT` and named refusal codes |
| `src/ui/hit.ts` | `HitRegion` writers and the one polar/box lookup: `hitTest(angleBam16, radiusQ16)`, `hitTestRow(y)`, `hitTestTile`, `hitTestPoint`, plus the `HitTester` result record |
| `src/ui/render.ts` | the z/layer walk over the static tree, environment scoping, layer assignment, polar region projection to the frozen op set, motion-slot validation |
| `src/ui/components/` | the reusable components (wash, ring, hub, text, cover, list, grid, controls, progress-ring, layout-parts, polar) |
| `tests/leafos-ui-framework.test.mjs` | the compiled-AS proof (probe `tests/fixtures/as-ui-framework-probe.ts`) for layout, environment, modifiers, polar geometry, hit agreement, determinism and negative controls |
| `docs/UI_FRAMEWORK.md` | this contract |

`src/components.ts` is retired as a draw library: pages no longer call its
`Medallion` / `Coverflow` / `TextLabel` classes. The file remains only as the
deprecated historical name (tests still scan it for forbidden wire-shaped
tokens); new code uses `src/ui/components/`.

## 2. Coordinates, metrics and regions

The panel is a disc: **native coordinates are polar** — radius in Q16.16 px
from the centre (120, 120) and angle in BAM16 (0 at 12 o'clock, clockwise, the
same units as `state_core.nav_angle_bam16` and the declared `RING` rows).
Cartesian rects are a projection for box content (`List`/`Grid` inside
`SafeCircle`'s inscribed box) and for the op edge.

| metric | value | source |
|---|---|---|
| panel side | 240 px | `ENV_PANEL` / `PANEL` |
| centre | (120, 120) | `CENTER_X`, `CENTER_Y` |
| aperture radius | 120 px | `ENV_RADIUS` |
| safe radius | 112 px | `ENV_SAFE_RADIUS` (inscribed square side 158 px) |
| hub radius | 88 px | `ENV_HUB_RADIUS` |
| ring band | 104..116 px | `ENV_RING_INNER`, `ENV_RING_OUTER` |
| bezel band | 116..120 px | `ENV_BEZEL` (default 4 px) |
| label radius | 90 px | `ENV_LABEL_RADIUS` |
| stroke weight / corner | 8 / 4 px | `ENV_STROKE_WEIGHT`, `ENV_RADIUS_CORNER` |

`PolarRegion` is the layout unit: `Disc(r)`, `Annulus(r_in, r_out)`,
`Sector(r_in, r_out, a0, a1)`, `Cell(ring, sector)` and the `Box(x,y,w,h)`
projection. Radii are Q16.16; angles are BAM16 (span 65536 = full turn).
`src/ui/polar.ts` is the one home for:

- `polarToXY(r, angle)` / `xyToPolar(x, y)` (Q16 panel coordinates, BAM16 clock
  angles) — the inverse uses the pinned 256-step BAM table, no libm;
- `arcLength(r, span)` (Q16), `chord(r, span)` (Q16), `angleNormalize(a)`;
- `cellCentre(cell)`, `cellContains(cell, angle, r)`,
  `regionContains(region, angle, r)`, `nearestSector(angle, n)`;
- `safeBox(radius)` (the centred inscribed square, 158 px at r=112);
- `PolarGridSpec` / `PolarGridRing` (`{r_in, r_out, sectors, offset}`) and the
  bounded registry selected by `EnvGridRings` or `node.aux`.

No content may be painted in the panel corners: `SafeCircle` refuses content
that exceeds its inscribed box (`LAYOUT_OUTSIDE_CIRCLE`), `Ring`/`PolarGrid`/
`ArcList` cells are annular regions, and `AlongArc` refuses a label wider than
the chord (`LAYOUT_ARC_TOO_WIDE`).

## 3. Layout protocol

Both protocols live in `src/ui/layout.ts`; the polar protocol is primary for
the circular panel and §10.7 applies:

```ts
interface PolarLayout {
  sizeThatFits(proposal: PolarProposal, subviews: LayoutSubviews,
               cache: LayoutCache): PolarSize;
  placeSubviews(bounds: PolarRegion, proposal: PolarProposal,
                subviews: LayoutSubviews, cache: LayoutCache): void;
}
```

`PolarProposal` = `{r_in, r_out, a0, a1, safeRadius}`; `PolarSize` =
`{radial, span}` (Q16 radial extent, BAM16 angular span). Rect proposals
(`ProposedViewSize` with `width`/`height`/`safeRadius`) and `Layout` remain for
box content: `VStack`, `HStack`, `ZStack`, `SafeCircle`, `List` and `Grid`
inside the inscribed box. `ProposedViewSize` fields are Q16.16, `UNSPECIFIED`
(-1) or `MAX` (0x7fffffff); `Size` is Q16.16; `Rect` is the bounded Q16 box.

Native polar containers:

| layout id | container | behaviour |
|---|---|---|
| `LAYOUT_POLARGRID` | `PolarGrid(rings)` | cells fill a ring table in order; a child's `p0 > 1` spans that many cells of its ring; advances to the next ring when full |
| `LAYOUT_POLAR_RING` | `Ring(n, {r_in,r_out,labelRadius})` | one band divided into fixed sectors; declared child `p0` degrees are honoured (HOME's non-uniform `@gift` sector); equal divisions when all declared centres are zero; carousel is explicit `ENV_RING_STYLE` opt-in only |
| `LAYOUT_POLAR_RADIAL` | `Radial` | hub/cover -> page, ring -> ring, text/label -> text, progress -> indicator; each child receives its `PolarRegion` (`Disc`, `Annulus`, or its intrinsic `Box`) |
| `LAYOUT_POLAR_SECTOR` | `Sector` | one cell stacked radially inner -> outer; children split the radial band in order |
| `LAYOUT_ARCLIST` | `ArcList` | rows are angular slices of a band; selection is read from `World.selection` |
| `LAYOUT_POLAR_ALONGARC` | `AlongArc` | children anchored at `polarToXY(radius, start + i*step)`; label width checked against `chord(radius, step)` -> `LAYOUT_ARC_TOO_WIDE` |

Box layouts stay for existing pages: `List` places rows at `(cy, r)` and writes
`HIT_ROW` bands (`|y - cy| <= r`); `Grid` places tiles in the safe square and
writes `HIT_TILE` rect ∩ panel circle; `SafeCircle` yields the inscribed
`Box` and refuses oversized content (`LAYOUT_OUTSIDE_CIRCLE`). The `List` /
`Grid` layouts live inside `SafeCircle`'s box and never claim a corner.

Refusals are named codes on `LayoutCache.refusal` (reset on each fresh pass):
`LAYOUT_OUTSIDE_CIRCLE` (-2), `LAYOUT_ARC_TOO_WIDE` (-3),
`LAYOUT_ENV_DEPTH` (-4), `LAYOUT_STACK_OVERFLOW` (-5),
`LAYOUT_MODIFIER_LIMIT` (-11) and `LAYOUT_MOTION_SLOT_LIMIT` (-12).

## 4. Environment

`Environment` in `src/ui/env.ts` is the one home for defaults; the base frame
is refreshed from `World`'s state_host tokens (`fg`, `bg`, `accent`) at every
presentation. `.environment(key, value)` is a node modifier that pushes a copy
of the top frame and sets one key; layout and render pop it on exit. The
overlay stack is fixed (`ENV_DEPTH_MAX`) and pops on every path.

| group | keys |
|---|---|
| theme | `ENV_FG`, `ENV_BG`, `ENV_ACCENT`, `ENV_DITHER` (0 exact / 1 ordered) |
| circular metrics | `ENV_PANEL`, `ENV_RADIUS`, `ENV_SAFE_RADIUS`, `ENV_HUB_RADIUS`, `ENV_RING_INNER`, `ENV_RING_OUTER`, `ENV_STROKE_WEIGHT`, `ENV_RADIUS_CORNER` |
| polar grid | `ENV_LABEL_RADIUS`, `ENV_BEZEL`, `ENV_SECTOR_COUNT`, `ENV_GRID_RINGS` |
| typography | `ENV_FONT`, `ENV_EM`, `ENV_WEIGHT`, `ENV_ALIGN`, `ENV_TRACKING`, `ENV_SHADOW` |
| motion | `ENV_MOTION_CURVE`, `ENV_MOTION_TICKS`, `ENV_MOTION_BOUNCE` |
| components | `ENV_RING_STYLE`, `ENV_ROW_STYLE`, `ENV_TILE_STYLE`, `ENV_PROGRESS_STYLE`, `ENV_DISABLED_ALPHA` |
| policy | `ENV_DITHER_POLICY`, `ENV_LAYER_GATES` |

`.preferredRing(inner, outer, labelRadius)` (`MOD_PREFERRED_RING`) is a layout
modifier that scopes `ENV_RING_INNER`, `ENV_RING_OUTER` and `ENV_LABEL_RADIUS`
for its subtree (one frame, three keys, popped on exit).

## 5. Modifiers

Modifiers are `{kind, a..e}` records on a node's bounded chain (`modCount <= 8`).
The phase is a pure function (`modifierPhase`):

- **layout** — `padding`, `frame`, `safeCircle`, `position`, `rotation`,
  `scale`, `clipCircle`, `preferredRing`, `layoutPriority`, `environment`.
  Order composes outermost last: `.padding(10).frame(200,100)` gives 200x100,
  `.frame(200,100).padding(10)` gives 220x120.
- **paint** — `fill`, `stroke`, `opacity`, `dither`, `shadow`, `textStyle`.
  Paint modifiers never change bounds; `MOD_DITHER` is read by `Cover` and the
  polar cell painter.
- **event/state** — `onTap`, `onHold`, `onScroll`, `disabled`, `selected`,
  `focused`, `animation(curve, ticks, slot)`, `onAppear`, `onDisappear`.
  They fold into node flags/hit actions; `.animation` claims one of the two
  core motion slots (0 or 1). A third simultaneous tween, a repeated slot or
  an out-of-range slot is `LAYOUT_MOTION_SLOT_LIMIT` (validated by
  `validateMotionSlots`; no state and no allocation).

A ninth modifier on one node is refused at build time with
`LAYOUT_MODIFIER_LIMIT` and the chain stays at 8.

## 6. Hit testing and rendering

Layout records the same geometry paint reads:

- polar nodes store the `PolarRegion` in the node's hit fields (kinds 10..13)
  and answer `regionContains(kind, r_in, r_out, a0, a1, angle, radiusQ16)`;
- box tiles store `HIT_TILE` (rect ∩ panel circle); rows store `HIT_ROW`
  (`|y - cy| <= r`); generic leaves store `HIT_RECT`/`HIT_CIRCLE`;
- `hitTest(angleBam16, radiusQ16)` walks deepest first (children are allocated
  after containers), prefers a matching node with an action id and falls back
  to the deepest match; it converts the polar point once for box tests.
  `hitTestRow(y)` remains the box-row case. All lookups reuse `HitMatch`; no
  allocation and no second geometry pass.
- `.disabled` nodes are skipped; `.onTap` supplies the returned action id.

`renderLayer(view, g, world, tick, layer)` syncs environment tokens, validates
motion slots, ensures layout at the view's epoch (cached bounds are reused
when unchanged) and walks the tree once for that z layer: pushes node
environment/preferredRing scopes, paints matching visible nodes through the
`Graphics` facade, walks children, pops. `LayerStack` in `src/layers.ts` still
owns the five layer slots and shell gates; `Radial`/`List`/`Grid` assign child
layers (hub -> page, ring -> ring, text -> text, progress -> indicator; rows/
tiles -> page). Polar regions project at the edge to existing ops only:
Sector = thick stroked `arc` (weight `r_out - r_in`), Annulus = `ring`/`arc`,
Disc = `circle`, AlongArc label = `text` at `polarToXY(labelRadius, midAngle)`,
Box = `rect`/`image`/`text` as before. No new opcode and no import.

## 7. Component catalogue

Each component's source header states owns / does-not-own / states / hit region
/ layer slot / environment keys. Summary:

| component | file | owns (paint/layout) | hit region | layer | reads |
|---|---|---|---|---|---|
| `PageWash` / `PageClear` | `src/ui/components/wash.ts` | shared chrome wash / HOME clear | none | background | bg, fg |
| `Ring` | `src/ui/components/ring.ts` | fixed sector arcs + rotated labels | per-sector `HIT_RING_SECTOR`/polar sector from child region | ring | ringInner/Outer, fg, strokeWeight; p0..p7 per-view style |
| `Bezel` | `src/ui/components/ring.ts` | outer-band tick marks | none | ring | ringOuter, fg, strokeWeight |
| `Hub` / `Medallion` | `src/ui/components/hub.ts` | centred disc (Hub radius / selection jitter) | circle | page | accent, hubRadius, selection |
| `HubLabel` | `src/ui/components/hub.ts` | centred upright hub run with text band | none | text | fg, em, strokeWeight; p0..p3 band/weight/em |
| `Text` / `Label` | `src/ui/components/text.ts` | shell label / static UTF-8 run; `paintArcText` for AlongArc | none | text | fg/accent, em; p0..p4 |
| `Cover` | `src/ui/components/cover.ts` | state_host.cover blit with one dither policy; >=8-bit source | rect / polar region of its node | page | dither, MOD_DITHER; handle from `World.cover` |
| `List` / `Row` | `src/ui/components/list.ts` | playlist/history/settings row loops; Divider is separate | row bands from `ListLayout` (`HIT_ROW`) | page | accent, bg, fg, row radius; world selection/packCount/layer gates |
| `Grid` / `Tile` | `src/ui/components/grid.ts` | tile rects in safe square + cover on every other tile + indicator line | per-tile `HIT_TILE` (rect ∩ circle) | page | accent, fg, safeRadius, radiusCorner; `World.cover` |
| `ProgressRing` | `src/ui/components/progress-ring.ts` | white track + selection sweep projection; on-demand motion command | none (page Ring owns band) | indicator | ringOuter, strokeWeight, accent; `PlayingViewState` from page |
| `Toggle` / `Slider` / `Stepper` | `src/ui/components/controls.ts` | toggle row paint; registry value/indicator slider; bounded stepper bar | rect (row/tile rules) | page/text/indicator | accent, bg, fg, radiusCorner; registry key via node p0 |
| `PolarGrid` / `ArcList` paint | `src/ui/components/polar.ts` | projects each child `PolarRegion` sector to a thick stroked arc | child regions from `PolarGridLayout` / `ArcListLayout` | page | accent/fg, MOD_FILL |
| `Divider` / `Spacer` | `src/ui/components/layout-parts.ts` | one stroked line / layout-only gap | none | caller slot | fg, strokeWeight |

Stateful painters register through `Painter` (`ViewSpec.addPainter`) and a node
`painter` slot; stateless components dispatch by tag in `src/ui/render.ts`.
`src/components.ts` is deprecated and no page imports it.

## 8. Page migration map

| page | view spec now | components / layouts |
|---|---|---|
| `src/pages/home.ts` | static `ViewSpec` (`Radial` root) | polar `Radial` + polar `Ring` (7 declared sectors incl. `@gift`) + `HubLabel` (`KIN`) + `PolarGrid` consent cells + avatar readout / motion `Painter`s; `RING`/`PAGE` declarations unchanged |
| `src/pages/playing.ts` | static `ViewSpec` (`Radial` root) | polar `Radial` + `Cover` (dither override + dither modifier) + polar `Ring` (no arcs) + `Label` + `ProgressRing` painter; `PlayingViewState`/Albatross/ring action wiring kept; source markers kept |
| `src/pages/browse.ts` | static `ViewSpec` (`PolarRadial` root) | polar `PolarGrid` (registered two-ring spec of three cells each); `REGION_CELL` hit records; cover box projection + indicator arc; shell cover handle |
| `src/pages/playlist.ts` | static `ViewSpec` (`PolarRadial` root) | polar `ArcList` (selection mode); `ROWS` remains the single row declaration; generated `LIST_ROW_CENTRES`/`LIST_ROW_RADII` set the annular band; `REGION_SECTOR` hit records |
| `src/pages/history.ts` | static `ViewSpec` (`PolarRadial` root) | polar `Divider` chord + `ArcList` (`ARCLIST_MODE_CHARTS` derived rows); generated row tables set the annular band; `REGION_SECTOR` hit records |
| `src/pages/settings.ts` | static `ViewSpec` (`PolarRadial` root) | polar `ArcList` (toggle gates) + `AlongArc` `Slider` value readout + page `Painter` media indicator (state_host ids 70/73); crossfade/pingpong ring wiring kept |

`RING`/`ROWS`/`PAGE` stay the page-owned declarations and the source of
`tools/gen-nav-registry.mjs` / `tools/parse-page-ring.mjs`; no generator shape
change was needed. Page-local literals are now view-spec parameters
(`COVER_SIZE`, row/grid geometry, ring style constants kept where a test pins
their source spelling); `SEEK_STEP` and `CROSSFADE_STEP` remain owned by
`src/sound/transport.ts`.

## 9. Tests and gate

`tests/leafos-ui-framework.test.mjs` compiles
`tests/fixtures/as-ui-framework-probe.ts` through `tools/sketch-host.mjs`
(`compileSketch`) and proves, from wasm-computed values:

- box layout maths (`VStack`/`HStack`/`ZStack`/`SafeCircle`), refusal codes;
- environment scoping (subtree override, one default home, base change moves
  default consumers, polar keys restored);
- modifier phase/order (`padding`/`frame` composition, bounds unchanged by
  paint, 9th modifier refused);
- polar geometry (`polarToXY`/`xyToPolar` round-trip, `arcLength`, `chord`,
  `nearestSector`, `safeBox`, `cellContains`/`cellCentre`);
- `PolarGrid` cell assignment + spanning, polar `Ring` fixed sectors,
  `ArcList` rows, `Sector` radial stack, `AlongArc` chord refusal, `Radial`
  layer mapping, `.preferredRing` scoping;
- geometry↔hit agreement (row band, tile rect∩circle, polar ring, polar grid
  cell) and negative controls (out-of-ring, out-of-band, out-of-circle,
  disabled, third motion slot, 9th modifier);
- determinism, layout cache reuse, no allocation after init, and shipped
  guest determinism / op-count sanity.

The existing gates stay green: `./scripts/gate.sh --clean-first` (ctest 40 +
node 214/214 after the Phase 1 StreetPass rows and the kin-audio bd41637 Rust
packer cutover) and `npm test`; the
design-goldens switch (`docs/SCREEN.md`) is unchanged and no frame golden was
re-baselined by this framework.
