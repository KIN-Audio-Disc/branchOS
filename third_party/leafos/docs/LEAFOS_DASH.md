# LEAFOS_DASH — the dashboard's device contract

Status: **live contract for the `/kin` dashboard console.** The dashboard is not a
second engine: it is a browser host of the pinned wasm, in the same family as
`/kin` and `/play`. On `/kin` the page owns one `PanelHost`, the `panel` and
`cursor` tasks and the device canvas; the console adds one readback task
(`dash`) and never re-implements the renderer, the wheel or the CD phase lock.

## 1. Where it lives

The code is in the website repo at `apps/store/src/routes/kin/+page.svelte` and
`apps/store/src/lib/leafos/dash/` because that is where the pinned wasm, the
Discogs proxy, Tweakpane and the shop gate already are. The console shell lives
in `.../dash/shell/` (DashConsole, DeviceStage, TimelineBar, dash.css); this repo
owns the **device side**: the ABI below, the fixed-sector radial contract, the
CD-on-PLAYING gate, and the pin.

## 2. The v0.8.0 readback surface (carried forward in v0.9.0)

Every control with a setter has a read side, because a host mirror is the drift
class this release removes. All of the following are state-only: no render, no
tick, no allocation, no float, no RNG.

| export | reads |
|---|---|
| `lk_wasm_token_get(slot)` | one system-colour row packed `r<<24|g<<16|b<<8|a`; slot = `LK_TOKEN_TEXT` (0, fg) / `LK_TOKEN_BASE` (1, bg) / `LK_TOKEN_SELECTION` (2, ac) |
| `lk_wasm_token_dither_get()` | dither 0/1 |
| `lk_wasm_menu_polar_get()` | radial HOME menu 0/1 |
| `lk_wasm_motion_pos()` | the signed grid-step odometer |
| `lk_wasm_overflow()` / `_clear()` | the sticky input-overflow flag |
| `lk_wasm_transition(field)` | active / kind / from / to / prog_q16 |
| `lk_wasm_layer_visible(slot, on)` / `_get(slot)` | the four registry layers |
| `lk_wasm_cd_get(field)` | enable / phase / step / light / gain / flags / seed |
| `lk_wasm_wheel_period()` / `_detents_cfg()` / `_reversal()` | the clamped wheel config |
| `lk_wasm_playing_liked(idx)` / `lk_wasm_playing_liked_mask()` | the PLAYING liked bits (v0.13.0): 1/0 per crate row, and the packed mask |

`lk_wasm_token_dither_get()` reads the frozen wire state field (0/1), not a
second quantizer: Bayer 4×4 is no longer live policy. Output quantization is
gyrfalcon's single blue-noise quantizer at
`site/docs/QUANTIZATION_AUTHORITY.md`; the ABI readback stays stable until an
owner-gated wire change (implementation and pin propagation are pending).

The existing setters (`token_*`, `screen_req`, `menu_polar`, `cd_*`,
`wheel_cfg`, text, cover, save/load, radial steps) are unchanged.

### The sketch segment

The sketch producer's own door, shaped like the pixel readers above it
(`lk_wasm_frame` / `_len`): `lk_sketch_frame` in the core
(`include/leafos/leafos_sketch.h`) already answers the bytes of the last CLOSED
sketch segment — the ops a frame drew — and these three hand that answer to a
host without copying, decoding or re-deriving it.

**THE BUFFER IS THE CORE'S AND IS VALID ONLY UNTIL THE NEXT VERB**, which
reopens it at byte 0. A host that must keep the segment copies it, and reads
the sequence before and after the copy: a pair that differs is a TORN copy, not
a segment.

| export | answers |
|---|---|
| `lk_wasm_sketch()` | byte offset of the last closed sketch segment; 0 when nothing has been closed |
| `lk_wasm_sketch_len()` | its length in bytes; 0 when there is none |
| `lk_wasm_sketch_seq()` | the segment's own wire `frame_seq` (0..255), the number that moves on every reopen; -1 when there is no closed segment (0 is a real first segment) |

## 3. The PLAYING sketch: World facts over the CD ground

AS routing reads `world.screen` only; there is no C `lk_layer_gfx` dispatch and
no `screens/playing/page.c`. `KestrelRouter` in `src/runtime.ts` selects
`src/pages/playing.ts` from the `src/generated/pages.ts` registry. That sketch reads
`playing`, `mediaPos`/`mediaDur` and `selection` from the core's state record
and `fg`/`bg`/`accent`/`layers`/`label` from the shell's half of it, and emits
`Graphics` ops (the shared `pageWash`, medallion and a progress line);
gyrfalcon still owns every pixel. The quadrant face it
replaced belongs to the retired C composition — see `git show 9f59ac4`.

The CD effect is still previewed only on screen 2 (`LK_SCREEN_PLAYING`, renamed
from NOW PLAY 2026-11-06), never as a global overlay: arm/park it through
`lk_wasm_cd_preset`/`lk_wasm_cd_config` and read the armed state back through
`lk_wasm_cd_get`. The liked state reads back through
`lk_wasm_playing_liked(_mask)` (§2); it is a host readback, not an AS sketch
input.

## 4. Pin and gates

`dist/leafos-core.wasm` + `dist/leafos-core.pin.json` are the only artefacts the
website keeps; the current tag, byte count and sha256 are in
`dist/leafos-core.pin.json` (derived by `scripts/publish-pin.mjs`, never
restated here). v0.13.0 adds two state-only readbacks
(`lk_wasm_playing_liked`, `lk_wasm_playing_liked_mask`, §2) and moved the
then-current PLAYING goldens (historical: the C quadrant face is retired);
everything else in the pin is carried forward. v0.11.0 changes NO ABI
(the export list is the v0.10.0 list): it names the THREE SYSTEM COLOURS in
`leafos_core.h` (`LK_TOKEN_TEXT` = 0 = fg, `LK_TOKEN_BASE` = 1 = bg,
`LK_TOKEN_SELECTION` = 2 = ac — the same three names the Look page edits, see
§6) and used them in `text_raster.c` / the retired `radial.c` / `registry.c`
instead of bare slots, and it made HOME's hub show the WHOLE cover SCALED into
the 92 px circle instead of a 1:1 centre crop (`lk_cover_blit_hub`, §7). Both
were picture changes only for a bound cover, so every then-current unbound
golden was unchanged; the gates that pinned them were `text-palette-tokens` and
the now-retired `radial-cover-hub`. v0.10.0 added the MSDF DROP SHADOW
(`lk_wasm_text_shadow_set/_get`, `lk_wasm_text_draw_shadowed`,
`lk_wasm_radial_shadow/_get` — GLYPH_RUN §4.1): one extra tap in the same
sampler, 0 B of per-pixel state, and shadow OFF is byte-identical by
construction, so every committed text and polar golden is unchanged. v0.9.0 had
added the ABSOLUTE ring surface (`lk_wasm_radial_select`, §5 below) to the
v0.8.0 readback set; the frame goldens moved with THAT release because the
backdrop became a SOLID background token and the selection became the device
accent. The then-current device gates were the CTest rows and the node tests
(including `tests/leafos-dashboard.test.mjs` and the shadow's `text-shadow-*`
rows plus the retired `radial-shadow-off-golden` row); the website gates are
`check`, `lint`, `test`, `build`, `format:check`, `device-pin` and the dashboard
route smoke.

## 5. The ring is an absolute slider (v0.9.0)

The HOME pie's sectors are FIXED in panel space (item 0 centred on the top
reading slot, clockwise). So the sector under the finger is a pure function of
the pointer angle, and the host does not accumulate anything:

```
rel   = (deg - 270 + 360) % 360          // deg: clockwise from +x
index = floor((rel + 180/n) / (360/n)) % n      n = 3 (LK_POLAR_ITEMS)
```

`lk_wasm_radial_select(index)` sets the model (one whole-sector push through
`nt_polar_i`) and answers with the selection; an out-of-range index is a
refusal that returns the current selection. `/kin` calls it on `pointerdown` and
on every drag sample over the copper annulus, and ONLY there — the SVG's
transparent corners are dead. `lk_wasm_radial_steps` is still exported for the
wheel's click cadence (detent count, gain, haptics), but it is OFF the selection
path: mixing the two was what made the first tap land on a neighbour.

## 6. The three system colours (v0.11.0)

The owner's rule: *"the key ones are text, selection and base colours and all
colours applied are based on that."* So the device has exactly three named
system colours and every rendered byte derives from them:

| name | C constant | slot | role |
|---|---|---|---|
| text | `LK_TOKEN_TEXT` | 0 (`fg`) | every glyph, label, hub label, index glyph |
| base | `LK_TOKEN_BASE` | 1 (`bg`) | the SOLID backdrop wash; every unselected sector; the hub disc |
| selection | `LK_TOKEN_SELECTION` | 2 (`ac`) | the selected sector at full alpha, the bezel's extended tick |

The constants ARE the registry slot indices — the same numbers `lk_wasm_token_get`
takes, `lk_text_draw`'s `color`, the shadow's `colour` — so a call site names the
system colour it means and there is ONE palette row (no second struct, no derived
palette).

**No blends (owner directive 2026-11-01).** This paragraph used to say every
other colour in a frame was "an integer blend of two of the three": the
unselected sector tints (selection-over-base 20% / 52%) and the no-cover hub wash
(base lifted 8% toward selection). Both are gone. A blend is a colour the token
row cannot name and the Look page cannot reach, so on a green Look the ring
rendered as three greens plus fg — five colours from a three-colour palette.
Unselected sectors and the hub are BASE, the selected sector is SELECTION, the
labels are TEXT, and that is the whole frame. Definition comes from the bezel's
ticks and from geometry, never from a mix. `text-palette-tokens` proves the names,
the values and the pixels; `radial-select-absolute` reads the selected sector
through `lk_tokens_get(c, LK_TOKEN_SELECTION)` so the ring and the host's
`selection` role cannot drift.

One direction only: the HOST's Look page (`themeEngine.ts`) maps its three roles
to the row as `fg = text`, `ac = selection`, `bg = base` (`deriveDeviceTokens()`,
no near-white/ink branch any more) and stores them at `kin.dash.look.v2`. **Theme
(9, `theme.ts`, `kin.dash.theme.v1`) remains the DASHBOARD chrome** — shell,
`/kin` stage and PCB custom properties — and is NOT a device palette: nothing in
`src/` reads a CSS token, and a Look edit cannot repaint the shell.

## 7. The hub shows the whole cover (v0.11.0)

**Historical (retired C composition).** The hub mapping and the
`radial-cover-hub` gate below describe the pre-`9f59ac4` renderer. The shipped
AS pages read World facts and emit `Graphics` ops (§3); none blits a full-frame
cover.

A bound cover on HOME used to be a 1:1 centre crop inside the 92 px hub, which
read as a ~2.6x zoom because the dead zone is much smaller than the display. The
hub now shows the WHOLE image, scaled into the hub's diameter and clipped by its
circle (`lk_cover_blit_hub`, draw.c; RADIAL_OS.md §3 has the mapping). It is
nearest-neighbour, integer, edge to edge — `sx = u * 239 / (2r)`,
`sy = v * (cover_h - 1) / (2r)` — so the cover's first and last row/column are
reachable inside the hub and no destination pixel can read outside the source.
The retired C row `k_screen_cover` was all zeroes: LIBRARY was the crate ring,
and the old PLAYING face carried only its 64 px centre medallion, scaled through
the same verb (`lk_cover_blit_hub` at `LK_PLAYING_COVER_R`). No LIBRARY screen
exists now.

`radial-cover-hub` measures the scaling from the work buffer: every hub pixel is
the texel the mapping names, the four rim pixels are the cover's edges, the set
of sampled source texels reaches outside a crop's window, a marked cover shows
its border at the rim and its quadrants in the hub's quadrants, everything
outside the radius is untouched, and an unbound core still paints the disc. It
writes `/tmp/leafos-home-cover.ppm` (`$LEAFOS_COVER_HUB_PPM`) — the picture a
human checks.
