# RADIAL_OS — the shape of the OS

Status: **contract, and wired.** Decided by the owner: both the input and the display are
circles, so the OS is polar. There is no rectangle anywhere in this product.
The HOME screen is the pie menu as of 2026-10-30 (§12). The named
human-factors laws behind the shape, and the fixed-sector decision of
2026-10-31, are in `docs/INTERACTION.md`.

This document is the shape. It is deliberately short: it fixes what every later
screen inherits, and nothing here is a mock-up.

## 1. Two circles, one coordinate system

- **Input** is a clickwheel: a 4-fang capacitive slider reporting one *absolute*
  angle, 0..`Slider Resolution`, with on-chip tap/swipe/flick. One dimension.
- **Display** is a round 240×240 panel behind a circular aperture (r ≈ 120, a
  measured 45,223 px of visible area — see `docs/DISPLAY.md`).

Both are angular, so the OS is described in polar terms end to end:

| quantity | domain |
|---|---|
| angle | BAM16, 65536 per turn, **y-down** (`0 = +x`, `16384 = +y`) |
| radius | integer pixels from the centre |
| pen/position | Q16.16 where sub-pixel matters (text, damping) |
| time | ticks at the core's fixed 60 Hz |

`gfx_bam_sin_q15` is the **single** trigonometric authority (polar, the CD face,
`c_ring` and text rotation all walk it). There is no second table, no float, no
degrees.

## 2. The polar grid

Layout is two orthogonal families, which is what a rectangular grid is for
rectangles:

- **radial bands** — concentric regions: hub, item ring, bezel, rim.
- **angular sectors** — an item's slice, `LK_TURN / count` wide, at a known
  offset.

Every element is placed by `(band, sector)`. A "column" is an angle. A "row" is
a radius. Nothing needs a bounding box, so nothing needs a rectangle.

**CORRECTION (found while implementing, recorded rather than quietly fixed).**
This section used to say "the renderer's only curved verb is `c_arc` with
`t == r` for a filled pie sector". That is true of the *picture* and false of
this contract's own tiling gate, and `gyrfalcon/src/prims_ring.c` is the
measurement:

- `c_arc` samples **spokes** every `LK_TURN/(8r)` (78 BAM at r = 104) and walks
  `t` pixels inward per spoke. At r = 104 neighbours are 0.79 px apart; at
  rr = 3 they are 0.02 px apart, so ~40 consecutive spokes land on the same
  pixel near the centre. At alpha < 255 that pixel is composited ~40 times.
- `c_arc` always emits the far endpoint so a sweep "lands exactly on ang1".
  n sectors of `LK_TURN/n` means sector k's far endpoint IS sector k+1's start
  spoke: the boundary pixels are painted twice, and sector 0/sector n−1 do it
  again at angle 0.

Both behaviours are correct for an arc STROKE and both violate §8's "exactly
once at alpha 255". So the retired C renderer's item band used a **scanline with an exact integer
angular ownership test** (`src/radial.c`), one exact per-pixel ink through
`lk_chrome_point` (the retired `src/components/chrome.c`, the chrome component) per pixel: n−1 boundary
rays at `edge + k*spacing`, and `owner(p) = |{k : rel(b_k) <= rel(p)}|`, which is
the number of boundaries at or before the pixel's direction in the linear frame
whose origin is the ring's leading edge. The boundaries are strictly increasing,
so a binary search is exact (4 comparisons at the 16-item ceiling). `c_arc` is
still the verb for the bezel's outline; it is not the verb for a pie fill.

**The ring model owned no renderer verb.** In the retired C composition its
per-pixel band ink and its transient tap-flash ring were painted through the
retired `src/components/chrome.c`'s named helpers (`lk_chrome_point`,
`lk_chrome_ring`); that component also owned the status band's chrome for every
screen (the retired `lk_layer_ind`, `lk_layout_bezel`, `lk_layout_wash`,
`lk_layout_scrim`). The helpers kept the exact RGB888 ink and alpha the wire's
RGB565 half would move, so the ring's frame bytes did not change when the
direct `c_*` calls left `src/radial.c`.

Consequence to respect rather than fight: **text is not horizontal**. A label in
a sector is rotated to its sector's bisector, which is why the text engine
carries an angle per glyph run and why tracking exists at all.

## 3. The composition

Four bands, drawn in this order (`GYRFALCON` z-order is call order):

1. **Hub** (r ≲ 88): the ONE centre medallion — the rotating playing cover
   when bound, the focused item's detail otherwise. One line now: the status
   line (refusal, back hint, tick clock) used to print its second line here
   and moved to the item band's free arc (below) — over the medallion art on
   HOME and PLAYING, through row 3 on HISTORY and PLAYLIST, is where the
   old line printed.
2. **Item ring** (r ≈ 88..116): the pie menu — HOME's six named sectors
   (back, browse, play, playlist, history, settings), whose angles and
   targets are declared in `as/pages/home.ts` and generated into
   `lk_nav_page_ring_angles` / `lk_nav_page_ring_links`. Drawn on HOME as
   SIX FILLED WEDGES with a
   STROKED SPOKE between them and a tangential label per sector at r 103.
   The band is r 91..116 and each sector is ONE op: a thick stroked arc
   (`lk_arc`'s thickness walks inward from the outer radius, weight
   `116 - 91 + 1 = 26`), in the sector's SELECTION ink — the selected sector
   at full accent, the others at the slice dim. Each boundary is one radial
   spoke (`lk_arc` with `ang0 == ang1`) in the dim spike ink, drawn over the
   wedges. This is the primary navigation surface.
   **What it replaced, stated because it is gone:** the annulus used to be
   filled per pixel by `lk_radial_band_fill` — dark slices with a 1.2-degree
   GAP at each boundary, one dim spike TRIANGLE per boundary, and the
   slice-below-SLICE_IN wash — which was ~4,000 `c_point` composites a frame
   and a second picture to keep in step with the tap geometry. The gaps and
   the triangles are the part of §10's ornament this picture deliberately
   drops; the separators are the wedges' stroked spokes now. `lk_radial_band_fill`
   was retired with the C-page layer, its standalone renderer and its tests. The
   shipped picture belongs to AS World and the live wasm bridge, not to that C
   renderer.
3. **Bezel** (r ≈ 116..118): the index ring — one quiet SELECTION outline
   at the outer radius (the per-item ticks are gone: the slices and their
   labels carry position now, and a bright bar at a bisector would flank a
   label).
4. **Rim**: the aperture edge. Nothing is drawn on it — except on PLAYING,
   which paints a quiet 2 px SELECTION ring at r 118..119 (the bezel outline's
   own weight) so the 240 px circle keeps its silhouette now the CD plate no
   longer reaches the edge; it is the frame.

The pie menu is the main way the OS is shaped: **there are no screens that are
not sectors.** "Going to a screen" rebuilds the item set; the sectors stay put
in screen space (see `docs/INTERACTION.md` §2).

## 4. Navigation model

- **One resolver, two views.** Sector ids/screens/modules, rings and spoke
  wedges live in `as/pages/<module>.ts`; `tools/gen-nav-registry.mjs` derives
  `as/nav.generated.ts` (the routing authority) and the C compatibility view
  (`include/leafos/leafos_nav.h`, `src/nav.generated.c`) from those rows.
  `lk_nav_resolve` reads that generated view and the nav stack is
  `lk_nav_stack_t` (src/screens.c overlays it) for native hosts and parity.
  A page moves a sector by editing its own `RING`; `sync-page-rings.mjs` then
  copies the declaration into the pin for the consumer. A self-link stays put.
  With a guest bound the C core records the hit but does not navigate it: the
  guest calls the one `lk_wasm_screen_req` door; without a guest the fallback
  above runs unchanged.
  The polar model (`nautilus/nt_polar_i`) was the retired standalone C
  renderer's engine (tools, gates); that renderer went with the C-page layer.
  The shipped ring runs no follow/park tick; AS World and the wasm bridge own
  the live picture. The core now emits its observed nav input in `state_core`
  ids 16..20 (`nav_seq` 0 = no hit, `nav_radius` 0 = no pointer geometry), which
  AS reads through `stateRead`; AS classifies the zone from that radius and the
  generated page-layer boundaries, then resolves page targets through the one
  shipped door `lk_wasm_screen_req` (ABI 524367, version 8, 79 doors: 74 core imports + 5 host helpers).
- **Binding layer (milestone 4).** `as/pages/ring.ts` exports `RingActions`
  and `RingComponent`: a page passes its own `RING` and an action object, and
  the component dispatches tap (`LK_NAV_HIT_SECTOR`), hold
  (`LK_NAV_HIT_SECTOR_HOLD`, recorded only where the sector declares it) and
  motion (scroll steps where a sector declares `motion`) to named methods.
  HOME binds all three to a small page-state counter; the core's state record
  remains the only device-fact source.
- **A function can be a target.** `target: "@bump"` is an *action target*:
  The AS page layer declares `LK_NAV_LINK_ACTION` (254), the core records the hit and
  flashes but never navigates, and `RingActions.run("bump", id, index)` runs
  the named function. HOME's settings sector demonstrates it. A page target
  routes, `pop` requests the declared root id from AS (the native fallback
  pops one stack entry), and `@name` calls code — all declared on the same `RING` row.
- **Per-gesture bindings (`on`).** A row may add the OPTIONAL `on: {tap: "@name", hold: "@name", motion: "@name"}` map. Each named gesture overrides that gesture's default for that sector; a gesture absent from `on` keeps today's behaviour (tap follows `target`, hold/motion call `RingActions.hold`/`motion`). The old form without `on` is still valid, the parser rejects unknown gesture keys and non-`@` values, and the bindings are generated into `lk_nav_page_ring_actions[screen][sector][gesture]` (fixed slots tap, hold, motion) and `RING_ACTIONS`. The handler receives the bare name (without `@`), exactly as an `@name` target does. **`target` decides navigation; `on` decides code.** The guest runs the bound action, and the core follows only a page `target` when no guest is bound; with a guest, the guest's `screenReq` is the one navigation. To have a tap call ONLY code, set `target: ""` (a self-link) and bind the gesture. SETTINGS' `togglePlay` row demonstrates three bindings with an empty target; HOME keeps its shipped links untouched.
- **Reusable component surface.** `RingStyle` declares the band's radii, stroke weight, label radius/size and a World ink slot (never a packed pixel colour); `RingComponent.draw(g, world, RING, style)` draws one arc per declared sector between neighbour midpoints using `ringMidpoint`. HOME calls it instead of repeating arc geometry, so the declared angles still drive both the picture and the hit sectors.
- **Ring labels are transformed, not hand-trigged (KDP v8).** Each sector scopes one `push()`, translates to its ring-edge anchor using the engine's committed BAM16 unit vector, rotates by the sector's BAM16 direction, draws the label at local `(0, -labelSize/2)` — vertical centring is caller-side — and `pop()`s. The run angle is the quarter-turn that cancels the matrix rotation, so the composed angle the executor reads remains the sector's clock angle. `labelRadius` and `labelSize` stay the owner's controls in `RingStyle`; the private band weight and blue/white inks are unchanged. The matrix lives in the same AS scope as the style, so the medallion and the arcs are untouched.
- **Device-backed actions.** `as/device.ts` wraps the core's own verbs:
  `togglePlay` writes `lk_wasm_event`, `like` toggles the USER IMAGE LIKED bit
  for the named record, and `seek` writes the core seek field. SETTINGS binds
  its `@togglePlay`, `@like`, `@seekUp` and `@seekDown` sectors to those verbs
  and draws the readback on the next frame. No page-side state mirror: the
  core remains the authority, and AS only names the verb.
- **Motion library.** Nautilus now owns the Q16 core (`nt_motion.h`): a pure
  linear/smoothstep sampler and a bounded tween registry with retarget
  continuity. `lk_wasm_motion_ease` is the stateless wasm shim; `as/motion.ts`
  holds the page's tween state and calls the shader-free C maths. HOME's bar
  demonstrates a smooth retarget on every bound hit instead of a jump.
- **Tap = activate, and tap is the ONLY selection gesture (v0.12.0).** The
  event carries the SECTOR the finger was on; the core selects then activates in
  one gesture.
- **Back is the back SECTOR, never a gesture (kestrel era).** Sector 0 sits
  at 12 o'clock (clock-frame BAM16 angle 0) and resolves to LK_NAV_LINK_POP
  on every screen: a 13x3 SELECTION bar on the top bezel plus the `BACK HIGH`
  band hint for two seconds after arrival still mark it. In the retired C
  composition the hint rode the item band tangentially on the screen's free arc
  (HOME 17 deg clock, PLAYING 65 deg, every other screen the 180 deg bottom arc
  — layers.c `lk_status_arc_bam`, placed through the retired radial.c
  `lk_status_band_pen`, the sector labels' own machinery), and so did the
  refusal and the tick clock:
  the three overlays never print across the medallion any more. A refusal on
  HOME or PLAYING keeps the centre — no arc fits the longest refusal there,
  and a transient refusal over art beats an invisible one. It pops exactly ONE
  screen off the kestrel stack (`lk_screen_back`, src/screens.c), so PLAYING
  reached from BROWSE returns to BROWSE, not HOME; pop at root is refused.
  Long-press no longer navigates: a hold only means something on a wedge
  screen, where it is the hold side of the wedge (below).
- **BROWSE is a cursor grid, not a ring.** The crate as 3 columns of 52 px
  tiles in the inscribed square (`leafos_browse.h`): a row-major cursor with
  wrap at the row end, virtual (unbounded) rows, a liked-only filter mode,
  the cursor tile at full SELECTION and the rest dimmed. **A wheel detent is
  ONE LINEAR CELL** (v0.12.5, `lk_browse_step`): cell 9 follows cell 8 across
  the row boundary, and the sum CLAMPS to `[0, count-1]` — never a wrap inside
  the three columns. That is the rule the PLAYLIST and HISTORY cursors already
  kept, restated where it matters, and it is what makes a finite catalogue
  fully reachable from a one-axis control: before it, `lk_browse_move(steps, 0)`
  orbited cells 0,1,2 forever, `LK_EV_SWIPE` was a stub and a tap could only
  address the three visible rows, so with ten releases cell 9 had no input that
  reached it at all (GROUNDWORK §10, measured). The grid's GEOMETRY did not
  move — 3 columns, 52 px, 3 visible rows — only where the cursor may stand
  inside it; `lk_browse_move` keeps its two-axis row-wrap for horizontal
  movement and for a future two-axis input. A tap selects the cell and enters
  PLAYING, and the cursor persists in the save blob in place of
  `crate.selected`. LIBRARY is deleted: no screen, table, or ABI entry names it.
- **PLAYING is four wedges around the 88 px medallion (one medallion).**
  Kestrel's PLAY-screen wedges (clock frame, 0 = 12 o'clock, clockwise):
  top BACK, right NEXT (hold = fast-forward +32 seek), bottom PLAY/PAUSE
  (hold = like the current RECORD — one bit of the USER IMAGE's LIKED bitset,
  `leafos_user.h`, toggled at `lk_record_current(c)`), left PREV (hold =
  rewind -32 seek).
  A radius inside 88 px is the cover: no action — the medallion swallows
  input on the medallion screen (kestrel's own rule); BROWSE's grid covers
  its centre instead. TAP performs the
  tap action, LONGPRESS the hold action (`lk_pointer_tap`/`lk_pointer_hold`,
  src/input.c). The centre shows the bound album COVER, rotating one small
  step a second, by default and the CD plate only while a rewind /
  fast-forward hold is live (`LK_PLAYING_SCRUB_TICKS`): the CD is the flip
  side of the cover, revealed at scrub moments at medallion scale
  (LK_CD_SCRUB_R, confined to the cover circle, never panel scale), and the
  face returns to the cover when the window expires
  (`src/components/medallion.c`, `lk_medallion_draw`). A quiet 2 px SELECTION
  rim at r 89..90 edges the
  medallion, and a quiet 2 px SELECTION rim at r 118..119 edges every PLAYING
  frame, rest or scrub, so the panel keeps its silhouette with the plate
  gone. The screen itself was renamed PLAYING (was NOW PLAY) in v0.13.0.
- **PLAYING carries two text rows in the annulus corner lobes** (T2 text
  layer, src/layers.c `lk_layer_text`): the transport state — PLAYING while
  the transport bit is set, PAUSED otherwise — at the label step (em 12),
  and the normalised-track time — elapsed / total from seek and
  LK_SEEK_MAX, rendered as m:ss — at the label-small step (em 9), both in
  the INK role's slot. The track's length is not the core's noun (the
  platform owns the file), so the total is the seek range itself. Both rows
  are LEFT-aligned in the left lobes — state pen (59,30) at em 12, time pen
  (60,216) at em 9 — clear of the medallion, the wedge glyphs and both rims
  (measured: state r 91..115, time r 92..113; test_core.c play_in_glyphbox
  pins every row pixel outside the four glyph boxes and inside 88..118).
  They run
  through the MSDF pipeline with the baked Book face the host binds; an
  UNBOUND face lays out no runs, so the unbound frame is byte-identical
  with and without the layer.
- **Touching a control raises the scrim.** Any tap/hold that lands an action
  stamps the tick; a full-screen 50%-black layer fades in ABOVE the face
  (wash, sectors, medallion art) and BELOW the controls (labels, glyphs,
  dividers, bezel, status), then fades out over 180 idle ticks
  (`lk_scrim_alpha`, draw.c — a pure function of the tick difference, no
  clock). Glyphs and dividers stay bright; taps during the scrim still fire
  (it is visual state, not an input barrier).
- **Turning is the screen's CONTINUOUS parameter, not the selection** (v0.12.0,
  owner directive: *"I want to be able to tap the ring and rotating it is just
  for actions like volume / seek etc"*). This reverses the old "turning moves the
  selection highlight". Both entry points agree: `LK_EV_ROTATE` and the steps
  `nt_wheel` emits from a physical panel (`lk_apply_param`, src/input.c).

  | screen | the wheel drives | shown by |
  |---|---|---|
  | HOME | volume | the status ring's clockwise arc |
  | BROWSE | the cursor — a grid walk, which IS selection | the tiles (cursor accented) |
  | PLAYING | seek | the same clockwise arc |

  Values CLAMP; they never wrap (a volume that jumps from full to silent is a
  bug, not a feature). The two axes are split by KIND — the ring is discrete and
  absolute, the wheel is continuous — which is why the same physical control can
  carry both without a mode switch: a press that does not travel is a tap, a
  press that travels is a turn.
- **Fast travel collapses the ring.** Past the index stage the item labels are
  replaced by one large glyph: the initial of the range being crossed. This is
  the contextual UI shift, and the model reports the range — the renderer picks
  the glyph. **Wired (see §11):** `lk_radial_wheel_scroll()` mirrors
  `nt_scroll_fast()` into `lk_radial_set_index_mode()` and derives the glyph
  from the ring's own labels, uppercased.

## 5. Ownership

| concern | owner |
|---|---|
| ring sectors, per-screen wedges, links, screen stack (the navigation view) | `as/pages/*.ts` declarations → generated `as/nav.generated.ts` + `include/leafos/leafos_nav.h` / `src/nav.generated.c` (`lk_nav_resolve`, `lk_nav_stack_t`) |
| detent quantisation, reversal hysteresis, velocity | `nautilus/nt_wheel` |
| the *conversion* velocity ↔ permille of a revolution (needs `period`) | `leafos` / the platform that reads the sensor config |
| velocity → gear, exponential gain, index mode, click cadence | `nautilus/nt_scroll` |
| window/seam/damped angle/settle (standalone renderer only, not the shipped ring) | `nautilus/nt_polar_i` |
| BROWSE cursor, filter, cell geometry | `leafos/browse.c` (`leafos_browse.h`); the face is `leafos/screens/browse/page.c` over `leafos/coverflow.c` |
| glyph runs, tracking, alignment | `leafos/text.c` |
| coverage, sectors, rings, compositing, quantise | `gyrfalcon` |
| what an item *is*, what tap does, click volume | `leafos` / platform |
| which glyph index mode shows (the initial of a label) | `leafos/radial.c` — `nt_scroll` reports distance, never a character |

## 6. Budget (measured, not estimated)

- 60 Hz frame, 33.3 ms.
- `c_arc` sector: dominated by area; 12 sectors ≈ one full disc pass.
- `c_disc` r=62: 3.0 µs. `c_ring`: radial stack, cheap at these radii.
- Text: 1.3 µs per 16×16 glyph cell via `c_blit_a8`; a 12-item ring with short
  labels ≈ 60 glyphs ≈ 80 µs of compositing.
- Full frame quantise: 63–88 µs.
So the skeleton must be **dirty-line aware**: a selection change repaints the
ring band, not the hub, and the aperture means the corners are never touched.

## 7. What the skeleton is not

- No inertia. The original device was direct; a flick does not coast.
- No scrolling list. A sector that scrolls is a pie with a moving window, and
  that is `nt_scroll`'s job once a ring has more items than visible sectors.
- No rectangles, no cards, no dialogs. A modal is a band, not a box.
- No float. No heap. No RNG. Frame content is a pure function of state.

## 8. Gates

The skeleton is only a skeleton if the shape is provable:

- **Retired with the C-page layer:** the `radial-sectors-tile`,
  `radial-selection-moves`, `radial-select-absolute`, `radial-cover-hub`,
  `radial-seam`, `radial-labels-rotated`, `radial-frame-determinism`,
  `radial-budget`, `radial-scroll-*` and `radial-shadow-off-golden` rows were
  gates on the standalone C renderer; they are no longer ctest rows. Kestrel
  is still the live navigation authority, and the wasm bridge still exports
  `lk_wasm_radial_select/_count/_steps/_bam` and `lk_wasm_menu_polar`.

### 8.1 The sector labels' drop shadow (v0.10.0)

In the retired C renderer, `lk_radial_shadow(r, &sh)` wrote the ONE shadow the
sector labels were drawn with; `lk_text_draw_shadowed` then drew each label
twice from the same MSDF field (shadow first, glyph on top). It was a RENDER
parameter, not model state: it moved no selection, changed no angle, and was
deliberately outside the save blob (same rule as the wheel and the CD face — a
look is re-armed per session).
The record, the units and the mapping are GLYPH_RUN §4.1; `NULL` clears it, and
an all-zero record IS off.

DEFAULT OFF was load-bearing in the C renderer: the labels rode the shadow path
on every frame, so "off" had to be byte-identical to the pre-shadow renderer or
the polar goldens would move. They did not — that is what the retired
`radial-shadow-off-golden` gate measured, and what `text-shadow-headroom` still
asserts about a fresh core (its ring-shadow record is the all-zero one).

The C renderer's hub label and index-mode glyph were NOT shadowed (§3: the hub
is the quiet band), and slice-SHAPE shadows are out of v1: the atlas carries
glyphs, not wedges, so a shape shadow needs an SDF bake per slice.

The C implementation lived in `tests/test_radial.c` (one CTest row per
`--gate` entry) until the C-page layer retired it. The old wasm half of
`radial-frame-determinism` built a separate, unpublished module; it is gone, and
the published module's native-vs-wasm determinism is checked in the release
lane. Two notes on what the retired gates forced:

- **Dirty LINES cannot prove "the ring band, not the hub"** on a round panel:
  the item+bezel band spans 237 of the 240 rows, because a disc's rows are
  almost all of them. The retired `radial-budget` gate asserted BOTH the line
  count (237 vs 240) and that every hub pixel is byte-identical after a turn — the
  pixel comparison was the real claim, the line count the transfer number.
- **The retired `radial-labels-rotated` gate checked the band, not the wedge.**
  A label that spilled into its neighbour's wedge was measured and printed
  ("label_spill") but was not a failure: at n = 16 the chord at the mid radius
  is 29 px and the widest label is 29 px, so the ring is at its limit there and
  a wedge test would fail for a legitimate reason. The invariant it pinned was
  "inside the aperture and inside the item band".

### 8.2 The BROWSE grid + the single navigation source (kestrel cut)

- `browse-cursor` — row-major cursor, wrap at the row end both directions,
  row 0 is the floor, rows above are unbounded (virtual extent), absolute
  set clamps at 0, NULL reads 0.
- `browse-filter` — the liked-only filter arms/clears and `lk_browse_visible`
  shows every row when off, liked rows only when on.
- `browse-cell` — 52 px tiles at (42,42), 3 columns x 3 visible rows; the
  viewport follows the cursor with one row of context; outside the square
  is -1.
- `browse-render` — off-carousel panel pixels stay the backdrop wash. The
  cursor-tile ink, dim side covers and far-cursor wrap pixels belonged to the
  retired C carousel and are no longer asserted here; the cursor model and its
  virtual extent are pinned by `browse-cursor`, `browse-pack` and
  `browse-reach`.
- `browse-save` — the cursor persists in the save blob in place of
  `crate.selected` (same byte 36): move, snapshot, drift, restore.
- `browse-pack` — the grid's ITEM SOURCE follows a mounted catalog
  (`leafos_pack.h`): with the pinned pica image mounted, cell 8 stops being
  the demo crate's first hole and becomes a release tile, the grid grows to
  the catalog's TEN releases, and a cell past the last release is a hole. The
  tap probe uses the LAST release's cell (`lk_pack_release_count(c) - 1`), not
  a literal. Unmounting restores the placeholder frame, so "no pack" is still
  the old core. (At the 7d1a33b pin the fixture is ten songs over ten
  releases, so "releases, not records" no longer shows as two different
  numbers — the surviving teeth is the CELLS: cells 8 and 9 are drawn tiles
  where the demo crate has holes.)
- `browse-reach` — the gate that MOVES the cursor instead of setting it
  (`tests/test_browse_reach.c`, v0.12.5). One `LK_EV_ROTATE` detent at a time
  through `lk_tick`, for ten releases (the pinned fixture, mounted), a 4-cell
  grid and a 13-cell odd tail: every index `0..count-1` is reached EXACTLY
  once, no skips and no repeats; each visited cell is visible in the model
  (`lk_browse_visible`), inside the drawn 3-row window, and under its own
  centre pixel in `lk_browse_cell_at` (so the finger can address what the wheel
  reached); the last cell CLAMPS rather than wrapping to 0; and the walk runs
  backwards too. The unmounted demo crate is walked the same way, and an EMPTY
  crate refuses `LK_REASON_EMPTY_CRATE` with the cursor and the selection byte
  untouched. This is the row that fails on the pre-fix bytes — it reports
  `a +1 detent did not land on the next LINEAR cell (want 3, got 0)`.
- `nav-resolve` — every sector of the table resolves through
  `lk_nav_resolve` at its centre and near its boundaries, the back sector
  links to POP and the rest to their own screen id, PLAY's four wedges
  resolve their tap AND hold actions, and the medallion swallows. This is
  the proof leafos keeps no second angle table.
- `nav-back` — BROWSE → PLAYING → back → BROWSE with the screen ids
  reported, and pop at root is refused.

Implemented as `tests/test_browse.c` (nine `--gate` entries, one CTest row
each) plus `tests/test_browse_reach.c` (one row, `browse-reach`). The resolver
gates need a core plus the generated table; they prove
the navigation contract the frames only illustrate. The reach gate is in its
own binary because it is the only BROWSE gate that does not SET the cursor: it
drives `LK_EV_ROTATE` and reads what the input path did. The mounted catalog's own
gates live in `tests/test_pack_bind.c` (five rows) and are described in
`docs/CATALOG.md` §12.

### 8.3 The centre's content: pack, then cover, then placeholder

Every screen's centre goes through ONE composer
(`src/components/medallion.c`, `lk_medallion_draw`), and its content is a
precedence, not a mode:

1. **the mounted catalog's MEDALLION** for the CURRENT release — the BROWSE
   cursor clamped into the release list — when a pack is mounted and that
   release carries art. The artefact is 176x176 RGB444 on the wire; it is
   COPIED into the medallion snapshot as it stands (RGB444, undithered) at the
   mount (and again when the cursor crosses a release boundary, in `lk_tick`,
   never in a draw body) and rotated there by the same 1 Hz step the cover uses.
   The dither happens in the rotation, at the destination pixel.
2. **the host-bound cover**, area-averaged into the same snapshot
   (`src/components/medallion.c` `lk_cover_resample`, RGB444, undithered), when no pack medallion
   is live. This is the pre-pack behaviour, minus the pre-quantise.
3. **the placeholder disc**: BASE at the ground alpha, the SELECTION rim and
   the TEXT pip. Never garbage, never a blank.

A pack is the album surface and a host cover is the stand-in for not having
one; a release with no medallion is not an error and does not blank the
centre, it falls through to (2). Binding a cover AFTER a mount reclaims the
snapshot until the selection moves to another release, because both write one
snapshot — mount the pack last, or not at all, if both are in play.

### 8.4 The record's AUDIO descriptor (v0.12.3)

The browser has to turn "what is playing" into `audio/<sha256>.mp3`, and that
fact lives in exactly one place: the record's AUDIO frame (the pin's
`FORMAT_V2.md` §7.6, `pica/docs/AUDIO.md`). Deriving it in TypeScript would be
a second pack parser in a consumer, so the core answers instead:

- `int lk_audio_current(const lk_core *c, lk_audio_desc_t *out)` — reads the
descriptor of the record the TRANSPORT is on: `codec` (`LK_AUDIO_CODEC_MP3`),
`channels` (1 or 2), `sample_rate` (bare Hz, 44100) and `asset`, a content
address. The walk is one pass over the record section through pica's own
reader (`pica_record_at`, `pica_audio_at`), so nothing here is a second parser.
  - `1` = the descriptor was read; the out param is written **only** then.
  - `0` = no mount, no current transport entry, no matching record, or no
    AUDIO frame. The out param keeps every byte it had.
  - `asset == 0` with a `1` is a DIFFERENT answer: the parameters are known
    while the bytes are not provisioned. It is a playback refusal the host
    must draw as "cannot play yet", never as "play silence".
- `int32_t lk_wasm_audio_asset(void)` — the module's export for it: the asset
  id, or `-1` for "no descriptor". The id is a u32 content address, so it
  arrives through the int32 export NEGATIVE above 0x7FFFFFFF; a page reads it
  with `>>> 0`. Both entries are in `LEAFOS_WASM_EXPORTS` and in the pin.

**The gate.** `test_audio_desc` (`tests/test_audio_desc.c`) mounts the pinned
fixture and asserts the descriptor of the loaded record: MP3, 44100 Hz, 1..2
channels, and `asset != 0` — the pin's audio is REAL, so a zero there would
mean the id never reached the frame. It also pins the two refusals (no mount,
and a transport entry that names no catalog record) and, on every refusal, that
the out param keeps its sentinel bytes. The teeth against a constant: moving
the BROWSE selection to another release changes the id, and returning to the
first release brings the first id back. The browser half is
`tests/leafos.test.mjs` ("wasm audio"): the export exists on the published
module, the pack binds at `lk_wasm_heap_base()`, and the id it reads is the
fixture's real content address (`0xB4CB8D14`, the head of that MP3's sha256).

### 8.5 THE RECORD ORDINAL of the current entry (v0.12.4)

`lk_audio_current` answers "what does the playing record sound like". It does not
answer "WHICH record is it", and that is the number the PLAYING like needs:
`lk_record_bind` writes a bit in the user image's LIKED bitset, which is keyed by
RECORD index (the `i` in `pica_record_at(&cat, i, &rec)`), while everything a
host could see was keyed by RELEASE (`lk_pack_current`, `lk_pack_release_id`).
The two are different numbering spaces — the shipped fixture happens to be ten
records over ten releases, so "release 3" and "record 3" coincide there, and
that coincidence is exactly how a wrong index ships.

- `int32_t lk_record_ordinal_current(const lk_core *c)` — the current transport
  entry's record index in the catalog, or `-1` for no ordinal (no mount, no
  current transport entry, or an entry no record matches). `-1` is never a valid
  bind (the bitset cannot address it), so a host that binds it is refused rather
  than landing on record 0.
- `int32_t lk_wasm_record_current(void)` — the module's export for it, in
  `LEAFOS_WASM_EXPORTS` and in the v0.12.4 pin. A page now binds the PLAYING
  like with **no guessed index**: read the ordinal, `lk_wasm_record_bind` it,
  and `lk_wasm_record` reads the same number back.

**ONE WALK, NOT TWO.** Both public accessors go through a single private helper
(`src/pack.c` `find_current_record`), because they are both answering "the record
whose `(album_id, track_no)` is the transport's current entry". A second search
would be a second definition of "current record", and the two could disagree.
Cost is unchanged from §8.4 and stated again: one pass over the record section
per call — a control-path read (call it when the transport entry changes), never
a render-path one. Out params are written only on success, on both.

**The ordinal gate.** `test_audio_desc` gains four cases.
`ordinal-current-record` opens the fixture a SECOND time, through pica directly,
and checks that `pica_record_at(cat, ordinal)` carries the transport's own
`(album_id, track_no)` and an AUDIO frame whose four values are the ones
`lk_audio_current` returned — so the ordinal addresses the very record whose
descriptor was read, not a neighbouring one — then binds it (`LK_USER_OK`, reads
back, unbinds).
`ordinal-follows-the-transport` moves the BROWSE selection and requires the
ordinal to CHANGE and to come back, which a constant would fail.
`ordinal-unmounted-refuses` and `ordinal-no-record-refuses` pin `-1` (no mount;
a fabricated entry matching no record) and that binding that `-1` is refused by
range. The browser half is `tests/leafos.test.mjs` ("wasm record"): the export
exists on the published module, the mount's playing record reports ordinal `0`
(measured on the pinned fixture), binding `0` reads `0` back, a tick does not
move it, and an unmount answers `-1` again.

## 9. Open

- **Sector count per ring.** 6, 8, 12? A 12-item ring with 96 detents is 8
  detents per item, which is comfortable; 16 items is 6, still fine; 20 is 4.8
  and the labels stop fitting. Not decided.
- **Label orientation.** Tangent (text curves around the ring) vs radial (text
  points outward) vs upright-with-rotated-baseline. Radial is easier and reads
  well at 8 sectors; tangent is what makes a pie menu feel like a wheel. This
  is the single biggest visual decision and it is not made.
- **Depth.** Whether a ring can contain a ring (nested pie), or whether depth is
  always a rotation to a new ring. Nested pies get unreadable fast; rotation is
  cheap and lossless.
- **The hub's authority.** Whether the hub always shows detail, or only when a
  sector is focused. Affects the dirty-line budget, not the shape.
- **Antialiasing.** Sectors are hard-edged today (`c_arc` has no edge coverage;
  the retired scanline fill in `src/radial.c` was hard-edged per pixel too, and
  it is 2x2 supersampling away from being able to say otherwise). A pie menu is *all*
  edges, so this is the strongest argument yet for the AA decision — but the
  algorithm is the same whichever door AA enters by. **Still open.**

Two of the items above are now decided and moved to §10: label orientation and
"sector count per ring" (the ring's count is a runtime input 3..16, and the
*default* is 8). Depth, the hub's authority and antialiasing stay open.

## 10. Decided while implementing the skeleton (2026-10-26)

Every number below was chosen here because §1–§8 did not fix it, and each one was
implemented in the retired C renderer (`src/radial.c`) and gated in the retired
`tests/test_radial.c`; the shipped picture belongs to AS World.

**Bands are r² thresholds, and they partition.** `hub: r² <= 88²`,
`item: 88² < r² <= 116²`, `bezel: 116² < r² <= 118²`, rim: `118² < r² <= 120²`
untouched. The hub radius IS the medallion radius (`LK_MEDALLION_R`): one
constant, not two copies of 88 — so no sector band can start inside the
medallion by construction. Squared comparisons, so no square root anywhere and no pixel is in
two bands — the same lattice rule `c_disc` uses (`dx² + dy² <= r²` on pixel
centres), which is why the hub's outermost pixel and the ring's innermost one
are the same pixel's two sides of one inequality.

**The approved sp_rays ring (slices, gaps, spikes).** The item band is not a
full disc of sectors. The SLICES are the dark annular band r 91..116
(`LK_RADIAL_SLICE_IN`..`LK_RADIAL_RING_OUT`): unselected slices paint the
device SELECTION token at `LK_RADIAL_SLICE_DIM` (44/255 — dark, not black),
the selected slice paints it at full alpha. Between neighbouring slices sits
a 1.2-degree GAP at each boundary (half-width `LK_RADIAL_GAP_HALF_BAM` = 109
BAM each side); between the medallion rim (88..90) and the slices sits a 1 px
wash hairline. On every boundary sits ONE dim spike: an isosceles triangle in
(radius, angle) with its apex at `LK_RADIAL_SPIKE_APEX_R` (72 — hidden behind
the medallion) widening linearly to `LK_RADIAL_SPIKE_HALF_BAM` (2.6 deg)
half-width at the outer edge, painted at `LK_RADIAL_SPIKE_DIM` (96/255) under
the slices — visible as short stubs in the 88..91 annulus and as thin
separators inside the gaps, never as a bright bar flanking a label. The per-item
bezel ticks are gone with the spikes' arrival (a bar at a bisector would flank
a label); the bezel keeps its one quiet SELECTION outline. All angular tests
are squared cross-product comparisons against Q16 boundary rays — no angles,
no roots — and every pixel is still painted exactly once, so the tiling gate's
single-composite arithmetic holds (the dim inks quantise their alphas, and the
gate allows the ±1 cascade that costs).

**The reading slot is the top of the panel** (`LK_RADIAL_SLOT_BAM = 49152`,
i.e. −16384 in the y-down frame). §3 does not name one; a wheel read by a thumb
is read at 12 o'clock. The sectors are fixed; the grid's leading edge is
`SLOT - s/2`, so item 0's bisector is the top:

```
edge       = SLOT - s/2
bisector(i) = edge + i·s + s/2
```

The model still owns `phi` (the command angle and its damp) and `sel`; `phi` is
a selection coordinate, not a screen coordinate. The selected sector's
highlight, the hub label and the extended bezel tick move with `sel`; the
sectors themselves do not move. **One detent is one item at any speed** because
a detent pushes ONE `spacing` through `nt_polar_i_push` — a step in the GRID,
not in the finger's BAM travel. (Pushing raw wheel steps, 12 steps = 8184 BAM
per click, moves 1.5 sectors at n = 12 and 2 at n = 16; that is the mutation
`radial-selection-moves` was written to catch.)

**Label orientation: TANGENT at r 103, em 12, with a half-turn flip in the
lower half.** §9 left this open; the retired `tools/radialpreview` measured it
at 3/6/8/12/16 sectors × em 10/12/16, and TANGENT was the orientation that fitted at
every count where RADIAL does and keeps every label the same distance from
the edge. Concretely: the run is perpendicular to the radius
(`bisector + ¼ turn`), centred on the bisector's mid-radius point (103), with
the baseline shifted so the cap band straddles that point (`cap = 92/256 em`).
One em (12) on every ring: the labels sit on a 25 px slice band, so one size
holds across the whole 2..16 count range the model accepts.

**The bug that decision found, and the rule it forced.** A plain tangential run
draws every label from 3 o'clock round to 9 o'clock MIRRORED — the first render
of the sheet was half upside-down ("ǝlq", "oıpɐɹ"). The fix is the one every
radial menu uses: flip the run by half a turn when its reading direction points
leftwards. The predicate is on the ANGLE, not on a rounded cosine —
`cos < 0 ⟺ ang ∈ (16384, 49152)` — so it is exact and the gate can apply the
same comparison (a lerped cosine can disagree with a raw one within a hair of
90°; an angle comparison cannot). The anchor does not move; only the direction
the baseline runs. RADIAL mode pays one extra consequence: its pen is the
OUTER end of the run, so it is right-aligned when upright and left-aligned when
flipped (the ink occupies the same radial span either way).

**Sector count for the preview: 3, 6, 8, 12, 16 at em 10/12/16**, and the
skeleton's default ring was **8**. The retired preview's measurement
(`radialpreview`, real face, Arial at bake 32), chord = `2·75·sin(π/n)` and the widest label measured in
pixels:

| n | chord @ r103 | widest label @ em 12 | verdict |
|---|---|---|---|
| 2 | 206 px | 42 px | lots of room |
| 8 | 79 px | 27 px | comfortable |
| 12 | 53 px | 27 px | comfortable |
| 16 | 40 px | 29 px | comfortable (the tilt puts long labels along the arc) |

So: em 12 holds across the whole modelled range on the 25 px slice band.
Nothing is auto-shrunk: the renderer draws what it is asked for and the
labels gate prints the measurement.

So: labels fit at em 12 up to n = 15, and at n = 16 they are exactly at the
chord and start to intrude on their neighbours (measured: 2 px of ink in a
neighbour's wedge). The honest recommendation is **n ≤ 12 for labelled rings at
em 12**, and n = 16 only at em ≤ 10 or in index mode. Nothing is auto-shrunk:
the renderer draws what it is asked for and the preview prints the measurement.

**Selection styling: fill, SELECTION. Unselected slices are the same token,
dim — nothing else.** The selected slice is filled with the device SELECTION token
(`LK_TOKEN_SELECTION`, slot 2, the Look's `selection` role) at full alpha and
its label is drawn in `LK_TOKEN_BASE` (slot 1, the `base` role) for contrast. It
was a fixed `#FF5E00` until the owner's 2026-10-31 directive: a colour outside
the token row is a second palette the Look presets cannot reach, and the whole
point of Light / Dark / Sepia / Inverted sepia is that one edit moves the panel.
Unselected slices were BASE at full alpha from v0.12.0 to v0.13.0 (shipped BASE
is black, so the ring was a black annulus with one lit slice); the sp_rays ring
paints them SELECTION at 44/255 instead, so the ring reads as one dim physical
surface with one highlight.

**CORRECTION (2026-11-01, owner directive — recorded because this paragraph was
wrong for three versions).** v0.8.0 through v0.11.0 alternated two integer tints
of SELECTION over BASE on the unselected sectors (20% / 52%) to stop a ring of
identical sectors "reading as one blob". That was a fourth and fifth colour wearing
a disguise: a tint is a blend, and a blend is not one of the three tokens. On a
green Look it rendered as **three unrelated greens** (LIBRARY 52%, PLAYING 20%,
selected 100%) with no meaning attached to any of them, plus fg on top — five
colours in a frame whose palette permits three. Owner's words: *"what is up with
that… that's already 3 without the white / black text so 5 total."*

The chroma is gone. Unselected slices paint the dim SELECTION, the hub paints
BASE (it used to be BASE lifted 8% toward SELECTION — the same defect,
smaller), and the ring now reads as **one physical surface with one
highlight**, which is the clickwheel metaphor §1 has always claimed and which
the alternation was fighting. The separation that colour used to buy is owned
by GEOMETRY: the inter-slice gaps, the dim boundary spikes and each sector's
own tangential label. A ring that reads as one surface is the correct reading;
the blob was never the bug, the extra hues were.

If the dead zone or the sector boundaries ever need more definition, it is a
hairline in one of the three tokens (geometry), **never a blend** — that is the
rule, and it is now enforced by review, not by a gate (a gate can only see the
ink the code produces).

### 10.1 The one documented exception: the CD face is FULL colour

**Decided 2026-11-01 (owner): "leave the CD, it's the identity for it to be full
color."** The three-token rule above governs the OS chrome — bands, sectors, ticks,
text, the status ring. It does **not** govern the disc.

The CD data side (`src/cd.c` adapter over morpho's `mg_cd_draw`) computes an
interference pattern: diffracted order sums with wear, grooves and a key light,
quantised through the same RGB222 pack. Its spectral wedges are the point of the
effect and cannot be expressed as a blend of three tokens — desaturating it would
delete the visual rather than restyle it.

So the rule is stated precisely, which is why it is written down:

> **Every element the OS *places* uses the three tokens. The one element the OS
> *computes* — the CD face — carries its own spectrum.**

The line is "placed vs computed", not "big vs small": a future effect that
renders its own colour (a spectrum, a photographic process) belongs here and
needs its own named decision; a shape, a band, a tick or a glyph does not, no
matter how vivid it would look in orange.

**Index mode is an input, and the trigger is `nt_scroll`'s — now WIRED (§11).**
`lk_radial_set_index_mode(r, glyph_or_index)`: `>= 0` shows the FIRST GLYPH of
`labels[i]` (uppercased, §11) at em 56 centred on the hub with the ring's labels
suppressed, `< 0` restores them. When this section was written the trigger was a
follow-up because `nautilus/nt_scroll` was not in the pin; it is in the pin now
(nautilus 0.5.0) and `lk_radial_wheel_scroll()` is the single call site that
reads it. There is still no local velocity model anywhere in this tree.

**Touch is ABSOLUTE, not a relative cursor (2026-10-31).** The ring is an
absolute slider: the sectors are fixed in panel space, so the sector under the
finger is a function of the pointer angle alone. `lk_radial_select(r, index)`
moves the model by `(sel - index) * spacing` in ONE `nt_polar_i_push` — a
whole-sector push in the model's own unit — and returns the selection.

**THE CORE MAPS THE ANGLE, NOT THE HOST (v0.12.0).** The host used to derive the
index itself — `rel = (deg - 270 + 360) % 360`, `index = floor((rel + 180/n) /
(360/n)) % n` with a hard-coded `RING_SECTORS = 3` in `$lib/ring/geometry`. That
was a SECOND opinion about the device's geometry, and it broke exactly as that
class of bug does: when HOME went from 3 sectors to 2, one third of the ring
mapped to an index the core refused, so **taps there did nothing**, and LIBRARY's
eight crate items were only ever reachable at 0..2 (owner report: "the direct tap
is broken"). The page now sends the finger's absolute angle in BAM16
(`lk_wasm_radial_select_bam`) and the core answers with
`lk_radial_sector_at_bam` — one point at `LK_RADIAL_MID_R` along the angle, handed
to `lk_radial_sector_at`, the documented owner of "which sector owns this pixel".
No second derivation exists; `lk_wasm_radial_count()` publishes the count for any
host that needs to size an overlay.

There is no accumulated step cursor between the finger and the highlight, and
`wheelPos` keeps its only job: the click detent cadence and its haptics
(`lk_wasm_radial_steps` still carries those steps, and nothing on the selection
path reads them). Only the copper annulus starts a drag; the SVG's transparent
corners are dead.

**The hub shows the selected item's label** (one line, em capped at 14) when
labels are on, and the index glyph when index mode is on. If a COVER is bound,
the medallion is instead the WHOLE cover AREA-AVERAGED into the 176x176
snapshot and ROTATED one small step a second (src/components/medallion.c:
`lk_medallion_draw` → `lk_cover_blit_medallion`): the disc and the repeated
label are skipped,
because the medallion is the album. The step is `((tick / 60) % 64) * 1024`
BAM — one 5.625° step exactly every 60 ticks, deterministic, driven by the
tick counter, never a clock. The pipeline is box-filter average at bind time
(integer, expanded RGB888, rounded half up) STORED UNDITHERED at RGB444 (two
bytes per texel, four bits per channel), then a per-frame counter-rotation that
samples ONLY the snapshot and QUANTISES AT THE DESTINATION PIXEL:

```
x0 = u * w / D, x1 = (u+1) * w / D      source box for snapshot texel u
                                        (floor, D = 176, w = cover stride)
avg = (sum(expanded box) + n/2) / n    one channel; expanded = ch * 85
texel(u,v) = round4(avg)                the snapshot: RGB444, NO dither
q = quant(texel(u,v), cx+dx, y)         the frame writer's Bayer + exact snap,
                                        at the DESTINATION pixel
```

THE ORDER IS THE POINT, and it used to be the other way round. A Bayer phase
is meaningful in PANEL space; `(u, v)` is ART space, and the medallion rotates,
so one texel visits many cells over a turn. Quantising at `(u, v)` fixed the
pattern to the art and the grain turned with the disc (the owner's complaint in
`GROUNDWORK.md`); quantising after the inverse rotation pins it to the panel —
the rule the tile blit (`pack.c`) and `lk_image_draw` (`image.c`) already kept.
RGB444 is what makes the move honest: the box average keeps four bits per
channel instead of being rounded to the panel's two before the dither sees it,
and the snapshot grows to 61,952 B (the arena is PSRAM).

so the first and last column/row of the cover are averaged into the snapshot
and the rotation reads undithered texels instead of re-averaging the source:
not point-sampled, and not pre-quantised to the panel. The circle
(`dx² + dy² <= r²`) is the
clip, and each pixel goes through gyrfalcon's `c_point` — the same `c_plot`
path, one paint per pixel; no float, no heap, no RNG, no blend, so the same
state paints the same bytes. No screen keeps a 1:1 full-display cover
(`k_screen_cover` is all zeroes); every screen reaches the same
medallion composer (`lk_medallion_draw`), so no screen owns centre code. A turn
dirties the medallion in principle, which is why the budget gate's "a turn
repaints the ring" is expressed as an explicit band mask the caller passes
(`LK_RADIAL_BAND_*`). The SHIPPED home layer passes ALL every frame (the ring
is the whole landing screen and the hub label changes with the selection); the
gate still proves the narrower claim — a turn CAN pass ITEM|BEZEL and leave
every medallion pixel byte-identical. Whether the hub should chase the
selection at all is §9's "hub's authority" and **stays open**.

**The state is in `lk_core`, and the pin moved once, deliberately.** The
context (`lk_radial_t`, 56 B: the 32 B `nt_polar_i_t` word overlay + label
pointers + em/mode/arm/index) is now embedded BY VALUE in `lk_core`. The
retired polar context (32 B) and its last-input word (4 B) are gone, so the net
struct cost after alignment is 32 B — headroom 12,032 → 11,760 B, still > 0 and
still asserted by `text-raster-headroom`. The renderer's wasm parity is now
checked on the shipped module in the release lane; the HOME ring is drawn by
`lk_layer_menu` in that same module.

## 10.2 The hub cover's depth constraint (decided 2026-11-01; order half shipped)

**Status: the ORDER half is implemented in the medallion pipeline; the SOURCE
format half is still a constraint on the producer.**

**The defect.** The medallion showed the whole cover scaled into the circle
(`draw.c lk_cover_blit_medallion`). The source is bound as **panel-ready RGB222**
(`leafos_core.h`, the cover binding: one byte per pixel, low 6 bits) and the hub
sampled it nearest-neighbour at ~2.6x, then `c_quantize_frame` Bayer-dithered the
result. If the source already carries a Bayer pattern — which is what "panel-ready
RGB222" normally means, and what the dev fixture carried — the order becomes
**dither, upscale, dither**: the pattern is magnified into visible blotches and
then re-dithered on top of itself. Owner report: "the center image being dithered
and then scaled after instead of being scaled then dithered."

**The order half, implemented (sp_rays hero).** The medallion path no longer
upscales-then-dithers. At bind time the source is AREA-AVERAGED (box filter,
integer, expanded RGB888) down to the medallion's own 2r resolution and
DITHERED once at that resolution with the frame writer's own ordered dither;
per frame the rotation samples ONLY the snapshot (`lk_cover_resample` +
`lk_cover_blit_medallion`, draw.c). For undithered 6-bit art this is the whole
fix: steps average smoothly and one dither lands on final pixels. For an
already-Bayer-dithered source the 1.36x boxes pass most pattern texels through
in pairs, so the pattern is softened, not removed — which is why the source
half of the constraint below still stands.

**Why leafOS cannot fix it.** `gyrfalcon` has NO image verb above 6 bits:
`c_image` consumes packed RGB222 only (`gyrfalcon_color.h:397,421`). The renderer
cannot be handed a higher-depth source, so no amount of care in `draw.c` can stop
the upscale from amplifying a 6-bit pattern. The fix is an RGB888 image verb in
`gyrfalcon`, a depth flag on the binding, a 3-byte texel read in the hub sampler,
and a pin bump — three repos in lockstep.

**Why it is parked rather than done.** No screen blits a full-frame cover since
v0.12.0 (`k_screen_cover` is all zeroes) and `/kin` no longer binds the sample
fixture, so the hub cover is reachable **only when a host explicitly binds art**.
The bug has no user-visible manifestation today. Meanwhile the cover SOURCE is
itself an open decision (a store route + processing credential, upload-first, or
browser quantisation) — so the right move is to constrain that decision rather
than migrate three repos for a surface nothing uses.

**THE BINDING CONSTRAINT.** Cover art must reach the device at **≥ 8 bits per
channel**, and the hub sampler must be the ONLY quantiser in the path:

> One dither, at the end, on the final scaled pixels — never on the source.

Consequences, which is why this is written down:

- A producer must not hand leafOS a pre-dithered RGB222 blob for hub display.
  6-bit-per-channel *art* (no dither pattern) is tolerable — it upscales as
  steps, which is a different and much milder artefact — but a **Bayer-dithered**
  source is not, because the pattern is information the renderer then magnifies.
- Therefore the cover-source decision cannot choose a path whose only output is
  panel-ready RGB222. Upload-first and store-route paths can keep 8-bit source
  bytes; browser quantisation must be told to stop at 8 bits and let the device
  do the single dither.
- Implementing the RGB888 verb does not change this rule; it is what lets the
  rule be obeyed.

If a later change wants to relax this — for instance because flash pressure
forces 222 covers — it is a NEW named decision that must state what happens to
the magnified dither pattern, not a quiet re-use of the 222 binding for the hub.

## 11. Decided while wiring the collapse (2026-10-26, second pass)

Every number and every rule below was implemented in `src/wheel.c` + the
retired `src/radial.c` and gated by the retired `radial-scroll-*` rows in
`tests/test_radial.c`.

**The trigger was `nt_scroll`, and it was the ONLY trigger.** §4 wanted fast
travel to collapse the ring and §5 gave the policy to `nautilus/nt_scroll`; that
model was in the pin (nautilus 0.5.0) and this was its C wiring. Its one call
site was `lk_radial_wheel_scroll(c, r, remaining_items, dt_ticks)` →

1. `lk_wheel_scroll()` (src/wheel.c) drained the wheel's detent edges, converted
   the wheel velocity and pushed the model, returning **items**;
2. those items went through `nt_polar_i` as one push of `items × spacing_bam`
   (the model's own grid unit — §4's "one detent is one item" was preserved by
   construction, because at gear 0 `out == steps`);
3. `nt_scroll_fast()` drove the retired `lk_radial_set_index_mode()`. There is
   no second velocity test anywhere in this tree, which is the point of §5.

**The velocity conversion, and why it is the easy bug.** `nt_scroll` is specified
in *permille of a revolution per tick*; `nt_wheel_velocity()` returns *slider
position units per tick*, a hardware-scaled number. So
`vel_pm = velocity * 1000 / period`, with `period` = the IQS7222A's Slider
Resolution, and the product done in `int64` (two int32s, not assumed to fit
int32). Passing slider units would look almost right and be a different feel on
every panel — a ladder rung (8 permille) is 33 slider units at period 4080 and 2
at period 240. `period == 0` (UNCONFIGURED) makes the whole path inert: no push,
no division, no motion. Divisor is 1 detent per item, so a slow turn is exact
rather than merely close (no carry to lose).

**The glyph was derived, uppercased, and non-letters were first-class.**
The retired `lk_radial_initial()` took the first UTF-8 scalar of `labels[item]`
— the ring's OWN label, never a hard-coded alphabet — and uppercased ASCII a..z
and the Latin-1 supplement's lowercase letters with the range rule (subtract
0x20). Everything else passed through: a ring labelled "01", "#tags"
collapsed to `0` and `#`, not to a substitute letter and not to a crash. The
earlier render showed a lowercase "r" filling the hub, which read as a bug; it
was fixed at the source (the derivation), not at the draw site.

**Which item's initial.** The *leading* item of the range the push crossed — the
model's post-push selection. A range is read at its end, and the dwell (below) is
what makes the end stable enough to read. A ring that cannot derive an initial
does not collapse at all: a blank hub is worse than the ring it replaced.

**Cadence authority: the model, not the page.** `nt_scroll_click_ticks()` /
`_gap_pm()` are read out through `lk_wheel_scroll_click_ticks()` /
`_gap_pm()` and are REPORTED, never played (decision 17 — leafos reports, it
never plays). Measured ladder (printed by `radial-scroll-accelerates`):
gears 0..5 → `click_ticks` 32, 16, 8, 4, 2, 2 and `gap_pm` 1000, 500, 250, 125,
62, 62, i.e. `max(2, 32 >> stage)` with the clamp binding from gear 4. The `/kin`
web page derives its own cadence client-side in a separate repo; that copy is
**not authoritative** — a cadence that does not shorten with the gain sounds
broken, and only the side that knows the gear can guarantee it. It is not wrong
today, it is a second derivation of one number, and the day the ladder is
retuned the page will disagree with the device. The page should read
`click_ticks`/`gap_pm` from the module and keep its own value only as a fallback
for hosts that never configure a wheel.

**What index mode does NOT buy, measured rather than assumed.** At top gear the
model moves `gain = 32` items per detent, so on a 96-detent wheel (~12 detents a
tick) the glyph changes every frame and the hub is repainted every frame. The
collapse is a saving on the *item band* (12 labels suppressed: 8.6 ms → 6.2 ms in
the host-debug/ASan build, i.e. −28%), not a promise that the hub is static. The
budget gate therefore asserts the honest form: a tick whose mask excludes the
hub leaves every hub pixel byte-identical, and the hub is redrawn only when the
letter changes. Constraining the redraw further would need a slower wheel or a
bigger alphabet, and that is a feel decision for §9, not a renderer one.

**Still open.** (1) Every `nt_scroll` threshold, the 12-push dwell and the
32-item index floor are PROVISIONAL and unmeasured (NT_SCROLL.md §8) — the
defaults must not be quoted as tuned. (2) `remaining_items` is the CALLER's
belief about how much list is behind the ring; today the only list a ring has is
its own ≤ 16 items, which is below the model's index floor of 32, so a ring with
no catalogue behind it can NEVER collapse. That is a real hole and it is why the
trigger takes `remaining_items` as an argument: a moving window over a longer
list (§7's "no scrolling list") is the thing that makes the collapse reachable
in production. (3) Whether the collapse should also suppress the bezel, and
whether the glyph should be one letter or a letter plus a count, are undecided.


## 12. Wired: the HOME pie is the landing screen (2026-10-30)

This is the change that turned §3's composition into the product's first frame.
Every rule below is implemented in `src/tick.c`, `src/input.c`, `src/layers.c`,
`src/radial.c` and `src/wasm_bridge.c`; the `/kin` host side is in the website
repo and is a CONSUMER of the pin, not a second renderer.

**The menu is on by default, and HOME never shows a cover.** `lk_init` arms the
radial context; `lk_layer_menu` draws all three bands on HOME while
`lk_menu_polar` is on. `lk_menu_polar_set(0)` is the dev escape hatch that
leaves the empty backdrop (the website console exposes it as "radial home").
`k_screen_cover[0]` is 0: a bound cover no longer paints on HOME — the pie owns
the aperture.

**NO SCREEN BLITS A FULL-FRAME COVER SINCE v0.12.0** (`k_screen_cover` is
`{0,0,0}`, draw.c). Two defects were fixed together on 2026-11-01:

- LIBRARY stopped being the cover screen when it became the crate ring — the
  blit runs BEFORE the layers, so a 1:1 cover there was art with a pie painted
  over it, and the ring's BASE-coloured sectors vanished into it.
- PLAYING carried both the cover AND the CD face, and the face was left parked,
  so the only live visual was a fixed sample image. Owner report: *"showing a
  random pic instead of a CD, it's been showing this pic since the start."* The
  face is now **armed at init** (`lk_init`, HOVER preset — one revolution per
  tick, so it costs nothing per frame). Since the medallion flip the armed face
  is a SCRUB moment, not the ground: at rest `lk_cd_draw` is not called and the
  decided look is the whole picture (src/components/medallion.c
  `lk_medallion_draw` + `lk_playing_ctrl`) — the ONE 88 px medallion (the
  averaged rotating cover
  bound, the dark disc unbound, the CD plate on a hold), 3 px SELECTION
  divider rays on the quadrant boundaries from r 89.1, one glyph per quadrant
  centred on its mid radius (back chevron, play/pause, next/prev, the touched
  one in SELECTION), and the 2 px SELECTION rim at r 89..90. While a rewind /
  fast-forward hold is live the centre shows the CD plate instead — a
  medallion-scale disc (LK_CD_SCRUB_R, radius 32 inside the 88 clip), the rim
  edging the plate. A host
  that applies its own preset or config still wins, because the arming happens
  once.

A bound cover is still reachable in the product: as **the medallion on
every screen**, one composer (`lk_medallion_draw`) scaling the
same art into the same circle — the album-art surface. The row itself stays
because "which screens show art 1:1" is a real capability; it simply has no
takers today.

**SIX sectors, page-owned since v0.17.0.** back, browse, play, playlist,
history, settings — names fixed by Kestrel, angles and targets declared as
typed `RingSector` rows in `as/pages/<module>.ts`: `degrees` is 0..359
clockwise from 12 o'clock, `id` names the hit sector, and `target` is a page
name, `pop`, or empty for a self-link (a hit with no navigation). `gestures`
lists what the sector can bind (`tap`, `hold`, `motion`); Kestrel emits the
same list as a C bitmask and an AS table. The sync tool converts degrees to
clock units for the resolver, which reads
`lk_nav_page_ring_angles` / `lk_nav_page_ring_links`. Ids and sector counts
are page-local (up to 12); the legacy global sector enum mirrors HOME only.
HOME draws its arcs from those same rows, so picture and hit sectors cannot
drift. It was TWO
until the cut (`PLAY`/`PAUSE` + `LIBRARY`, v0.12.0), and three before that
(owner directive 2026-11-01: two live sectors beat three where the extra one
is a hole). PLAYING is reached the way a record is reached — from BROWSE, by
tapping a grid cell. That is also the only route that gives the CD face a
screen (it stays off HOME, §12 above).

**TAP is absolute and immediate.** On HOME with `b == 0` the event carries
the SECTOR the finger was on (`a` = index, or -1 for the parked play sector);
the core SELECTS then fires the sector's link in one gesture, so a tap always
lands on the slice it touched. On BROWSE with `b == 0` the event carries the
cell index and enters PLAYING with that row selected. Everywhere else — and
always on PLAYING — TAP carries a POINTER (`a` low 16 bits = clock-frame
angle, 0 = 12 o'clock, `b` = radius px): PLAYING resolves it through
kestrel's wedge band, BROWSE through the grid geometry, and any bezel through
the ring (sector 0 is the back sector). LONGPRESS is the HOLD side of the
same pointer on wedge screens only (PLAYING: fast-forward / like / rewind);
elsewhere it only clears the hold clock and never navigates — back is the
back sector (LK_NAV_LINK_POP), never a gesture.

**The `a = 1 / 2` legacy screen-step shortcut is GONE.** It collided with the
sector indices — `a = 1` meant both "sector 1 (LIBRARY)" and "next screen" — so
the same event meant two things depending on a field no user controls. A host
that wants to step screens calls `lk_screen_request` (the dashboard already has
`lk_wasm_screen_req`). Scene scripts were updated with the change.

**Every activation flashes the index ring** for `LK_FLASH_TICKS` (6 ticks, 100 ms)
— the Doherty threshold (INTERACTION §1) wants a perceivable result inside
~400 ms, and a tap that only changes a distant label does not clear it. The flash
lights the existing ticks; it adds no colour and moves no selection. A REFUSAL
does not flash: a lit ring after a failed action is a lie.

**Input is the grid, NOT the detent count.** `lk_radial_input` feeds the same
96-grid steps the wheel emitted into `nt_polar_i_push_steps` (`steps * 65536 /
96`), so the grid moves the selection while the sectors stay fixed and the
nearest-item reselect fires only when the command angle crosses a sector
midpoint. `lk_radial_turn` (one item per detent) stays the helper for a
per-detent caller and the radial gates; using it for the wheel would be a 16x
gain at 96 grid steps per turn, the jumpy ring this change replaced. The
wheel's `detents` count is therefore CLICK FEEDBACK ONLY — the web host
configures 24 per revolution (15 degrees per click), four grid steps per
detent, and the click/haptic cadence is derived from those edges. The staged
`nt_scroll` path (§11) remains for lists longer than the ring window; a
three-sector HOME ring never enters index mode (its item count is below the
model's 32-item floor), which is the intended behaviour.

**The hold window is 6 ticks (100 ms).** While input is recent the model's
render angle `phi` follows the command angle; after it, `nt_polar_i_tick`
damps toward the model's park target. This keeps `phi`/`sel` consistent for the
selection and for any caller reading the model, but it does not move the fixed
sectors on screen (`docs/INTERACTION.md` §2). The selection is a function of the
finger's total travel, not of how many notches a host happened to emit.

**The labels are a FONT dependency, not a core asset.** The sector labels and the
hub run through `lk_text_draw_styled`, so the host binds the baked metrics +
atlas past `__heap_base` (`lk_wasm_text_bind` / `lk_wasm_atlas_bind`). The web
host uses the owner's licensed PP Neue Montreal bake; the font pin records the
input hash, the atlas hash and the licence. An unbound font draws no labels and
never breaks the ring — a missing face is a degraded look, not a failed frame.

**What the gates now pin.** The 87 CTest rows and the 45 node tests are green
(v0.11.0: the new row is `text-palette-tokens`; `radial-cover-hub` now proves
the hub SCALES the cover instead of cropping it; v0.14.0 adds `pack-no-mount-golden`,
`pack-mount`, `pack-refusals`, `pack-tiles`, `pack-medallion` and `browse-pack`,
plus pica's own six rows, which arrive with the pin's `add_subdirectory`;
v0.12.3 adds `test_audio_desc` — §8.4 — and the module's
`lk_wasm_audio_asset`; v0.12.4 adds the record ordinal to that row — §8.5 — and
`lk_wasm_record_current`).
The HOME scene hashes moved twice — first when the ring became the default, then
at v0.9.0 when the backdrop became a SOLID background token and the selection
became the device accent — so `k_unbound_core`, `k_unbound_polar` and the
website's `UNBOUND_FRAMES` carry the measured values; the
CD scenes switch the menu off (`lk_menu_polar_set(c, 0)`) so their goldens still
test the face, not the pie. The save/restore scenes also switch it off: the
pie's live angle/selection is deliberately outside the 46-byte LK01 blob, the
same rule as the wheel and the CD context.

**Still open after the wiring.** (1) Three sectors is the product's current set,
not a ceiling: §9's count question is answered only for THIS menu (the renderer
still accepts 3..16). (2) The label orientation is tangent + half-turn flip,
as §10 decided; the lower-half labels read bottom-to-top on the left and
top-to-bottom on the right, which is the wheel convention. (3) Antialiasing is
still hard-edged. (4) The hub shows the selected label and therefore repaints on
a turn; whether that is authority or noise is §9's open question. (5) The
PLAY/PAUSE label swap is a renderer-visible consequence of the transport bit;
an alternative is one static label plus a play-state indicator in the bezel.

## 13. The two LIST screens: PLAYLIST and HISTORY (v0.16.0)

The user image (`docs/CATALOG.md` §14) put LIKED, eight playlists and 64 history
sessions in a persisted image and said, in one line, **"Nothing draws"**. This
section is the drawing: `LK_NAV_SCREEN_PLAYLIST = 3` and
`LK_NAV_SCREEN_HISTORY = 4` were already screens in the AS page declarations, so this is
a face and an input rule per screen, not navigation. Back is still the 12 o'clock
sector (`LK_NAV_LINK_POP` → `lk_screen_back` → one pop), and there is **no local
sector table, no local stack and no local angle constant** in either module.

**The rule both screens follow is BROWSE's, restated.** The SURFACE IS THE
OPTIONS and the WHEEL IS THE CURSOR: a tap is absolute and activates the row
under the finger; a wheel detent moves the cursor one row and never activates.
That is why neither screen needs a gesture the AS page declarations does not have — the
generated table gives PLAYLIST and HISTORY `hold = NONE` on all four wedges, and
a HOLD verb invented here would be exactly the local gesture table the screen
contract forbids.

**The cursor lives in `c->selection`, and that is a deliberate budget choice.**
`sizeof(lk_core)` is pinned TO THE BYTE by the `text-raster-headroom` gate
(`tests/test_text_raster.c`: 3592 B, `3696 - 2*sizeof(lk_radial_t) +
sizeof(lk_browse_t) + sizeof(lk_text_shadow_t) + 4`), and that gate belongs to the
text stage. So the list cursor is the legacy screen-selection field
`lk_selection()` already answers "otherwise" for a ringless screen — the field the
settings blob has always carried as `selection` (i16, `src/save.c:77`). Nothing in the
blob changes SHAPE: `tests/test_screens_lists.c` (`blob-of-46`) proves the model
is byte-identical after a make, an append, a like and a session, and that a
cursor step moves the selection field and its crc **in place** — 46 bytes before
and after. The PLAYLIST screen packs its two panes into that one int:

```
[0, 256)      LIST pane:  row = selection
[256, ...)    EDIT pane:  slot   = selection / 256 - 1
                          cursor = selection % 256
```

**The rows are ACTIONS, which is how the verbs fit four wedges.** A row is an
option; nothing is hidden behind a press:

| pane | rows | tap |
|---|---|---|
| LIST | `LIKED`, each LIVE playlist, `NEW` | OPEN a playlist, MAKE (`NEW`); `LIKED` is refused by name |
| EDIT | the open playlist's entries, `PLAY`, `ADD`, `CLOSE` | REMOVE (the cursor's row), MOVE (any other entry → the cursor), LOAD (`PLAY`), APPEND (`ADD`), leave (`CLOSE`) |

In the EDIT pane the cursor is the **insertion point**, so `MOVE` costs no
gesture of its own — the row you tap travels to the point the cursor is on, and
tapping the point itself removes it. `MAKE` generates the name (`MIX 1`,
`MIX 2`, …): a 240 px pie has no text entry, a name is a LABEL the model
truncates to 16 bytes anyway, and a generated name can never collide with the
`LK_USER_ERR_DUP` refusal.

**OPEN AND PLAY ARE TWO ROWS, because a refusal must not write state.**
`leafos_core.h` promises that a refused verb writes nothing — no cursor move, not
one image byte — and a first cut welded LOAD to OPEN, so a *refused* load still
moved the cursor and opened the pane. Splitting them is what makes the rule
true: OPEN is a read that cannot fail, and PLAY is the only row here that can
refuse, from a row where refusing costs nothing. `tests/test_screens_lists.c`
(`refusal-writes-nothing`) snapshots the cursor, the pane and the user image
around four refusals (`NOMAP`, `RANGE`, `NO_QUEUE`, `EMPTY`) and asserts not one
of them moved.

**HISTORY is a record, not a control.** Rows are NEWEST FIRST
(`lk_history_get_recent`; the image is still WRITTEN in age order, so the wire does
not move), four sessions fit, and each row is a 1 px **rule** across the inscribed
square plus the session's own **stamp** — `YYYY-MM-DD HH:MM` (UTC) from
`lk_history_stamp`, whose civil date comes from a day count (integer, no libm, no
`struct tm`) — plus the entry handle it opened and closed on, right-aligned. A tap
selects; no row has a verb.

**A SESSION WITH NO HOST TIME DRAWS AS `UNTIMED`, NEVER AS `00:00`.** The image's
0/0 epochs mean UNKNOWN (`docs/CATALOG.md` §14), so `lk_history_stamp` answers
`UNTIMED` from the flag BEFORE it looks at either epoch, and a timed session that
really began at midnight UTC reads `1970-01-01 00:00` — a different string, which
is the pair `tests/test_screens_lists.c` (`history-newest-first`) asserts.

**LIKED on PLAYING: ONE STORE (v0.16.1).** The bottom wedge's HOLD toggles one bit
of the USER IMAGE's LIKED bitset (the AS page declarations: `play.bottom: play_pause (hold
like)`) at the record the catalog owner named, and the wedge *shows* what it did: a
5x5 SELECTION pip in the bottom quadrant's outer corner, present for as long as
THAT record is liked (`layers.c` `lk_playing_ctrl`, reading the same bit). That is
state feedback, not a flash — the flash already fires on every landed wedge and
would not distinguish a like from a pause. The pip used to read `playing_liked`, a
core bitset over crate rows, while the PLAYLIST screen counted the image: two
stores, and the one the playlist counted never moved. There is one store now, so
the pip, the LIKED row's count and a save agree by construction.

**Text and ink.** Every row draws through the ONE MSDF pipeline
(`lk_text_draw_styled`) at the style type scale: the title and the row names at
`LEAFOS_STYLE_TYPE_LABEL_EM_PX` (12), the counts and the stamps at
`LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX` (9), right-aligned where a column is meant.
The cursor row is named in the SELECTION slot and marked with a 3 px accent bar;
everything else is the TEXT slot — two inks, no blend (the ring's rule). **Glyph
ink stays neutral after the dither**: measured on the review frame, the four
non-cursor text rows hold 606 inked pixels of which **2** are non-neutral, and
both are the status band's SELECTION arc crossing the row band at r ≈ 116
(x = 34, y = 42..43) — not glyph ink. The measurement is host-only:
`NEUTRAL rows=4 inked=606 nonneutral=2` (the frame tool binds the baked Book face
and its atlas, then scans each row band for `r != g || g != b`).

**TWO NAMED GAPS, both closed by one accessor each in `src/pack.c`.** This stage's
contract excluded `src/pack.c`, so neither gap is papered over:

1. **LOAD cannot reach the transport.** `lk_playlist_load_row` takes the queue the
   CALLER owns (`lk_playlist_load`'s own discipline — a load replaces the queue
   through weaver's own `weaver_append` and keeps repeat/shuffle/seed). The
   transport's queue is `lk_pack_state.queue`, private to `src/pack.c`, so the
   input path passes no queue and the tap refuses by NAME: `LK_REASON_NO_QUEUE` —
   on PLAYLIST the refusal rides the band's bottom arc (it keeps the band
   wherever the band has room). Close: export
   `struct weaver_queue *lk_transport_queue(lk_core *c)` from `src/pack.c` and pass
   it in `src/screens/playlist/page.c` `tap_edit`.
2. **LIKED cannot be turned into entries.** The image's LIKED is a bitset over
   RECORD index and a weaver entry is `(release_id, track_no)`; the map needs the
   pica reader, which is behind `src/pack.c` (`pica_record_at`). So the LIKED row
   reports its real count (`lk_liked_count`) and its load refuses by name:
   `LK_REASON_NO_CATALOG`, **NO CATALOG MAP**. Close: export
   `int32_t lk_pack_record_entry(const lk_core *c, int32_t record_index,
   uint32_t *release_id, uint16_t *track_no)` and build the entries in
   `lk_playlist_load_row`'s LIKED branch.

   **The same missing map is what the PLAYING hold needed, and v0.16.1 answered
   it the only way that does not lie: NO SECOND STORE, NO GUESSED INDEX.** The
   hold used to write `playing_liked`, a crate-row bitset in the core, while the
   LIKED row counted the image's record-index bitset — so liking a track on
   PLAYING moved a flag the LIKED playlist never saw, and a save carried the
   empty one. `playing_liked` is deleted (`leafos_core.h`); the hold toggles
   `lk_liked(c, lk_record_current(c))` and every reader — the PLAYING pip
   (`layers.c`), the LIKED row (`screens/playlist/page.c`), the wasm readbacks
   (`wasm_bridge.c`) — reads that ONE bit.

   **The one thing this release could not close inside its own contract, said
   plainly:** a like names a RECORD index and PLAYING knows a `(release, track)`
   entry, and the map between them is pica's, behind `src/pack.c`. The catalog
   owner NAMES the record instead (`lk_record_bind`, `lk_record_current`,
   `lk_record_unbind` — `leafos_user.h` "WHICH record"); until something names it
   the hold REFUSES by name (`LK_REASON_NO_CATALOG`, **NO CATALOG MAP**) and
   writes not one image byte, because the only index it could invent — the crate
   row — is a RELEASE, and liking by it would persist a like onto a different
   song. That refusal, not a fallback, is what `tests/test_liked_unify.c` pins in
   `no-name-refuses` and `mounted-unmapped-refuses`.

   **THE GUESS IS GONE (v0.12.4).** `src/pack.c` is no longer excluded, so the
   map is ANSWERED instead of assumed: `lk_record_ordinal_current` (§8.5) returns
   the current transport entry's record index — from the SAME single walk
   `lk_audio_current` makes — and `lk_wasm_record_current` exposes it. A host
   reads the ordinal, binds it, and the hold lands on that record's bit; nothing
   in the path decides that a release index is a record ordinal (it is not: the
   fixture's ten-and-ten is a coincidence of one song per release).

   **WHO NAMES IT, and why the name cannot go stale.** Two callers, both real:
   a HOST through the module's own exports (`lk_wasm_record_current` for the
   ordinal, `lk_wasm_record_bind` to name it, and `lk_wasm_record` to read the
   answer back — all three in `LEAFOS_WASM_EXPORTS` and in the v0.12.4 pin), and,
   on a device, `src/pack.c` when it loads a release's queue. The device call is
   the OPEN half and it is one line in `queue_load_current`: `enumerate_releases`
   already walks the record section with the record ordinal in hand
   (`src/pack.c:313-370`), so naming the entry's record is a stamp plus a read,
   and its inverse is the `lk_pack_record_entry` accessor gap 2 already asks for.
   **A name is VALIDATED, never trusted:** `lk_record_bind` records the transport
   ENTRY it was made for beside the index, and every read compares that pair with
   `lk_queue_release` / `lk_queue_track`. So a NEXT, a BROWSE move or absolute
   select, a release change, a playlist LOAD, a mount and an unmount all
   invalidate it BY THEMSELVES — there is no list of "paths that must remember to
   unbind", which is exactly how the first cut shipped a hole: a BROWSE ROTATION
   reloads the queue inside `src/pack.c`'s tick observer and touched no input
   path. `tests/test_liked_unify.c` (`browse-move-invalidates`) is that hole as a
   regression CASE — with the validation removed, twelve assertions in this gate
   go red.

   **What a reader will notice, stated plainly:** with nothing named — a demo
   core, or a device before the `src/pack.c` line above — the hold refuses NO
   CATALOG MAP. The gesture, the wedge, the flash and the pip are unchanged; the
   like simply cannot be attributed, and saying so beats persisting it onto a
   different song. Name it once (a host can, today) and the same gesture lands on
   the image's bit for that record, paints the pip, and moves the LIKED row.

   **And the BROWSE liked-only FILTER belongs to the same gap.** Its mask is keyed
   by CELL (a crate row, i.e. a RELEASE when mounted) and the store is keyed by
   RECORD, so this release feeds it `0u` — "no cell is known to be liked" —
   rather than the image's first 32 record bits, which would have made a like on
   record N decide whether RELEASE N could be opened (the predicate is also the
   cell-entry guard, `src/input.c`). The armed filter therefore hides every cell
   until a release-grain mask exists. That is a display-and-guard consequence of
   the missing map, named here rather than papered over with a coincidence.

   `tests/test_screens_lists.c` (`liked-one-authority`) and
   `tests/test_liked_unify.c` (`hold-writes-the-image`) pin the unification
   instead of the divergence: the hold sets the image's bit and the LIKED row's
   count increments in the same breath.

**Gates.** `tests/test_screens_lists.c` (`ctest`, nineteen named cases) pins the row
set and the clamping cursor, MAKE (generated name, pane opens), LOAD into a weaver
queue (order, count, repeat and seed kept), the FULL refusal at 64, REMOVE and MOVE
(the set preserved), CLOSE, the pane encoding, HISTORY's newest-first rows and the
UNTIMED-vs-epoch-0 pair, the row hit test against the draw's own layout constants,
that both screens MOVE THE FRAME, the PLAYING like BINDING (kestrel's
`play.bottom` hold toggles IMAGE bit of the NAMED record, paints 25 pip pixels
while it is set, and a second hold takes the bit AND the pip back to where they
started, while a TAP on the same wedge touches the transport and not the like,
and an UNNAMED record refuses `NO CATALOG MAP` instead of guessing a row), that a
refusal
writes nothing, that ADD appends the TRANSPORT'S own `(release_id, track_no)`
from the pinned fixture and that the 65th ADD refuses `PLAYLIST FULL`, the INPUT
WIRING (one `LK_EV_ROTATE` detent moves the cursor one row and does not touch the
volume or the parameter arc; a tap at clock 0 / radius 120 − baseline lands on
that row; a gap raises no refusal; the ring band still pops), that the two
bitsets are ONE noun (`liked-one-authority`: the hold's bit and the LIKED row's
count move together, and a `lk_record_bind` past 256 is refused with the old name
intact), the 46-byte blob's isolation, and
that a LIKED toggle twice restores the image byte for byte. **ONE MORE GATE:**
`tests/test_liked_unify.c` (`test_liked_unify`, EIGHT cases) is the dedicated
proof of the unification — hold → image bit → LIKED row count, the named refusal
with a byte-identical image around it (unmounted AND mounted on the pinned
fixture), the pip following the IMAGE rather than the gesture, two holds
restoring the serialized image byte for byte, the 256 bound refusing without
writing, a transport step (NEXT) invalidating the record name, and a BROWSE
ROTATION doing the same through `src/pack.c`'s queue reload — the path no input
code sees. The two review frames are
`/tmp/leafos-frames/PLAYLIST.png` (three playlists with 4/7/2 entries, the cursor
accented) and `/tmp/leafos-frames/HISTORY.png` (three rows: two timed sessions and
one `UNTIMED`).

## 14. The SYNTHETIC HISTORY fixture (development only)

HISTORY draws a record, and a record needs something recorded. A device (and the
emulator on the website) needs half an hour of stillness before the first row
exists, which makes the populated screen hard to look at while it is being built.
So there is a **fixture**: `tests/fixtures/history.synthetic.json` (the spec) and
`tests/fixtures/history.synthetic.bin` (a 4814-byte LU01 user image) hold seven
**fabricated** listening sessions, spread over five days, so a test and the
emulator can render a filled HISTORY screen at once.

**The rows are fiction; the bytes are not.** `tools/make-history-fixture.mjs`
drives `dist/leafos-core.wasm` — the pinned artefact a consumer installs — through
the spec: mount the pinned catalog pack (`pica/fixtures/catalog.seed.pack`), arm
the record gesture (`lk_wasm_record_current` → `lk_wasm_record_bind`), set the host
clock, advance real `(release_id, track_no)` pairs from the shipped ten, let the
session gap close each session, and write what `lk_wasm_user_save` returns. The
generator never computes a CRC, an offset or a layout: the format is the core's,
and a second implementation of it in JS is the bug class this tree exists to
avoid. `node tools/make-history-fixture.mjs` regenerates the blob;
`--check` regenerates it in memory and compares (that is the `history-fixture`
`ctest` row).

**The marker is the spec and this section, because the wire has no room for
one.** A session record on the wire is 24 bytes — start, end, first entry, last
entry and a flag byte whose only defined bit is `LK_USER_SESSION_UNTIMED`
(`docs/CATALOG.md` §14). `lk_user_load` REFUSES any other flag bit as
`LK_USER_ERR_LENGTH` (`src/user.c`), so a "synthetic" bit cannot be added without
changing the format, its version and its CRC rule. The binary therefore carries no
flag, and that is stated rather than invented: the JSON says
`"synthetic": true` and a note that these sessions were written by a generator,
not captured from a device or a person, and this section says the same.

**The fixture does NOT change the §11 behaviour.** Every session in it is
CLOSED through the real gap before the save, exactly as a device closes one:
session 1 by `lk_user_tick` after `LK_USER_SESSION_GAP_TICKS` (108,000 ticks =
1800 s at 60 Hz), the other six by a host reading of `last advance + 1800 s` —
the same `user_close`, the same constant, the same end. So an in-progress session
is still absent from `lk_wasm_history_count`; a real device still shows an empty
HISTORY until half an hour of stillness passes; and a populated screen reading the
fixture says only that the MODEL can hold history. It says nothing about the
experience GROUNDWORK §11 describes, and must not be cited as if it did: the fix
there (show the live session as a row, or close on a transport release) is a
product fork for the owner, not a fixture.

**What the populated screen shows.** Seven sessions newest first: `15/1`
(2026-01-11 01:00 UTC), `9/8 → 19/3` (2026-01-10), `18/11` (2026-01-09), `6/4`
(2026-01-08), `11/5 → 13/2` (2026-01-07), `3/5` (2026-01-06) and `UNTIMED`
(oldest, the session that opened before any host clock). Four rows fit the
inscribed square at a time (`screens/history/page.c`), so the screen opens on the
newest four and the wheel walks the rest (`lk_wasm_history_step` clamps at the
last row). Two rows show a session that MOVED between releases, and no row is an
empty slot: the untimed one is FLAGGED, not blank.

**Determinism and the lock.** The generator is integer-only — no `Date`, no
`Math.random`, no float, no core allocation — so two runs are byte-identical, and
`image.sha256` in the spec is the lock (`a6c61ece…caa2918`). `tests/leafos.test.mjs`
loads the committed blob through `lk_wasm_user_load`, compares all seven
`lk_wasm_history_field` values and the screen's stamp for every session against the
spec, proves a corrupted image is still refused (`LK_USER_ERR_CRC` / `_MAGIC` /
`_VERSION` / `_LENGTH`) with the previous rows untouched, and re-runs the generator
into a temp path expecting the same bytes. A fixture that drifted, or a reader that
accepted anything, fails there.
