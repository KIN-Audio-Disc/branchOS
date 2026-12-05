# GRAPHICS API — wire, operations, renderer, sketch

## 0. The pages (read this first)

There is **one named p5-shaped sketch per screen**. The six C page painters
and their six capture-derived AS parity ports were retired in `9f59ac4`; the
named sketches were restored in the current shape in `as/pages/`:

```sh
cd /Volumes/KIN/FIRMWARE/leafos
git ls-files as/pages as/pages.ts
node --test tests/leafos-as-pages.test.mjs
```

| `LK_SCREEN_*` | Sketch | Reads |
|---|---|---|
| `HOME` | `as/pages/home.ts` | ring, medallion, cover, label |
| `BROWSE` | `as/pages/browse.ts` | sector tiles, bound cover id, label |
| `PLAYING` | `as/pages/playing.ts` | playing flag, media position/duration, label |
| `PLAYLIST` | `as/pages/playlist.ts` | selection, sector count, label |
| `HISTORY` | `as/pages/history.ts` | pack count, token colours, label |
| `SETTINGS` | `as/pages/settings.ts` | four layer gates, token colours, label |

`as/pages/interface.ts` names the one contract: `draw(g: Graphics, world:
World, tick: i32): void`. `as/pages.ts` is the single registry, indexed in
`leafos_core.h` screen order. `as/runtime.ts` selects a page and owns the
30 Hz presentation gate; no page owns a second clock, rasteriser or capture.

`as/entry.ts` is the only module entry. `as/components.ts` holds reusable
widgets the sketches compose; `as/world.ts` is the typed view over the core's
own state record, and `as/state.generated.ts` (generated from the pinned op
table) is the walk that reads it — there is no side block to mirror. The
compiled module is named `leafos-creative.wasm` in its website/template pins.
It is a SEPARATE artefact from `dist/leafos-core.wasm`, which only exposes the
replay door. Routing reads `world.screen` only; the rest of the record is
there for the page that needs it, and `LK_EV_SWIPE` is a stub. The generated reader exposes nav_screen, nav_zone, nav_angle_bam16, nav_seq and nav_radius (ids 16..20) from the same `stateRead` lane; AS classifies the zone from the radius and its generated boundaries, not from C's nav_zone. `screenReq` (`lk_wasm_screen_req`) is the ONE shipped guest door, and the handshake is ABI 131154 (version 2 after the layout change). The retired doors and unsupported visual verbs are named refusals
(§§5–6), never silent fallbacks.

```
 SKETCH (as/pages/<name>.ts; one p5 draw per screen, World facts in)
        |
        v
 OPERATIONS (as/graphics.ts StyleDiffStack + as/components.ts widgets)
   resolves style state and decides which KDP ops express a draw
        |
        v  ops bytes into a bounded arena
 WIRE (kin-engines/kdp/ops/ops.json is the authority; gyrfalcon/ops is the gated mirror)
   opcode + payload fields + CRC + END_FRAME
        |
        v  gfx_exec_frame() / lk_sketch_replay()
 RENDERER (gyrfalcon executor + leafos core c_* verbs, one work buffer)
   clip, aperture, alpha, dirty lines, dither, quantise to RGB222 panel frame
```

## 1. The distinction, stated once

| Layer | Owns | Does NOT own | Authority |
|---|---|---|---|
| **Wire** | opcodes, payload layout, framing, CRC, which op is supported/refused | style state, units, p5 semantics | `kin-engines/kdp/ops/ops.json` (gyrfalcon mirror is gated) |
| **Operations** | style record, `push`/`pop`, modes, colour conversion, command names, op selection | pixels, framing, CRC | this document + the AS/C API |
| **Renderer** | rasterisation, clip, alpha, dithering, quantisation, cost | page layout, p5 modes, wire framing | gyrfalcon C API and executor |
| **Sketch** | the picture: World-fact-to-commands, draw order | op bytes, pixels | `as/pages/<name>.ts` via `as/pages.ts` |

A wire op is a byte-level verb, e.g. `0x51 pen_rect` or `0xC3 text_styled`.
An operation is a front-end call, e.g. `rect(30, 20, 55, 40, 8)` or
`text("PLAYLIST", 59, 30)`. One operation may emit several ops (state + draw),
or none (a style-only call). The renderer never sees a p5 concept; the sketch
never sees an opcode.

## 2. The p5 model we are copying

From the pinned reference (`external/references/p5js`, `v2.4.0`):

- **Style state lives on the renderer/context, not on each shape.**
  `p5.Renderer.js` declares `states` with `fillColor`, `strokeColor`,
  `strokeSet`, `fillSet`, `strokeWeight`, `rectMode`, `ellipseMode`,
  `imageMode`, `textFont`, `textSize`, `textAlign`, `tint`. Setters such as
  `fill(...)`, `stroke(...)` and `strokeWeight(...)` mutate that record; draw
  calls read it. Our operations layer keeps one equivalent record per frame.
- **`push()` / `pop()` are a diff stack.** `p5.Renderer.push()` stores
  `states.takeDiff()`; `pop()` applies the previous diff back
  (`src/core/States.js`). Our wire already has push/pop ops; the operations
  layer mirrors the same pattern in typed state.
- **Modes are resolved before emission.** `rect(x,y,w,h)` and `circle(x,y,d)`
  call `modeAdjust(...)` using `rectMode`/`ellipseMode` before reaching the
  renderer (`src/shape/2d_primitives.js`). The wire gets resolved geometry only.
- **Custom shapes are vertex streams.** `beginShape()` resets a `Shape`,
  `vertex`/`bezierVertex`/`splineVertex` append, `endShape()` draws it
  (`p5.Renderer.js`). This maps to `polygon`/`curve` ops, not to a new rasteriser.
- **`p5.Graphics` is a surface, not a second renderer.** It owns a renderer,
  width/height, `reset()` and `pixelDensity()`; it can be drawn with `image()`.
  Our medallion snapshot and off-screen art buffers are the same idea.
- **Colour has modes.** `colorMode(RGB|HSB|HSL)` is an operation-layer concern;
  the wire carries RGB888. leafOS already has integer HSB in `src/hsb.c`; HSL
  belongs in the operations layer until an op needs it.

## 3. Command map

| p5-shaped operation | Operations-layer work | Wire ops (today) | Renderer verb |
|---|---|---|---|
| `background(c)` | resolve colour | `clear` / `fill_rect` | `c_clear` / `c_rect` |
| `fill(c)` / `noFill()` | set state diff | `fill`, `pen_rgb888`, `no_fill` | pen state |
| `stroke(c)`, `strokeWeight(w)` | set state diff; weight is the stroke payload | `stroke`, `pen_rgb888`, `pen_alpha` (0x49/0x53/0x50) | pen state |
| `rect(x,y,w,h,r?)` | apply `rectMode`, corner radii | `pen_rect` or `round_rect` (0x03) | `c_rect` / `c_round_rect` |
| `rect(x,y,w,h)` outline | apply mode | `rect_outline_rgba` (0xC6) | `c_rect_outline` |
| `circle(x,y,d)` | `ellipseMode`, d→r | `pen_disc` (0x52) / `ring` (0x4B) | `c_disc` / `c_ring` |
| `ring(cx,cy,d)` | the general outline circle: d→r, uses the current stroke pen | `ring` (0x4B) | `c_ring` |
| `arc(x,y,w,h,a0,a1)` | normalise angles | `arc` (0x4C) / `polygon` (0x4E) | `c_arc` / `c_polygon` |
| `line(...)`, `point(...)` | resolve stroke | `line_rgba` (0xC5), `point_rgba` (0xC7) | `c_line`, `c_point` |
| `lineRgba(x0,y0,x1,y1,c)` | exact RGBA from a page fact, no pen state | `line_rgba` (0xC5) | `c_line` |
| `triangle`, `quad`, `beginShape` | vertex list | `triangle` (0x08), `polygon` (0x4E), `curve` (0x4F) | `c_triangle`, `c_polygon`, `c_curve` |
| `text(str,x,y)` | layout, align, font | `text_styled` (0xC3), `font_face` (0x84) | `c_text` + atlas |
| `fontFace(font,flags,weight,fallback,name,n)` | declare the segment's face | `font_face` (0x84) | resource, no pixel |
| `textRun(...)` / `textRunAngle(...)` | upright / rotated run INTENT | `text` (0x06), `text_angle` (0xC2) | executor refusal by name |
| `coverageRow(x,y,w,h,stride,ink,cov,n)` | one row of real C coverage | `coverage_blit` (0xC8) | `c_blit_a8` |
| `image(img,x,y)` | resource id + box | `blit` (0x07), `res_*` (0x80–0x83) | resource store |
| `sprite(res,x,y,w,h,angle,flags,dither,alpha)` | committed RGB444 LOD, its own box | `sprite` (0xC9) | `gfx_res_draw_sprite` |
| `imageScaled(res,x,y,w,h,flags,dither,alpha)` | the same LOD scaled into any box | `image` (0xCA) | `gfx_res_draw_image_scaled` |
| `resourceEvict(res)` | drop a caller-store id before restreaming it | `res_evict` (0x83) | `gfx_res_evict` |
| `push()` / `pop()` | state diff stack | `push` / `pop` (0x45/0x46) | state stack |
| `colorMode(HSL)` | convert to RGB888 | none until emission | none |
| `shadow(...)`, `gradient(...)` | style records | new ops required (§6) | new engine verbs |

A BLIT IS A SEGMENT BOUNDARY. `image` and every other resource verb close the
segment they land in (`lk_sketch_image` in `src/sketch.c`), so a page that blits
a bound cover produces a MULTI-SEGMENT frame. The core executes every segment
into the one canvas, so the picture is complete — which is why a frame can draw
correctly and still mirror short: `lk_wasm_sketch()` and `lk_wasm_sketch_len()`
answer only the last CLOSED segment, and that is one record of several.
**The mirror is the WHOLE frame**, so `as/entry.ts` publishes through the
recorder instead: `begin()` installs it in the core's own capture buffer
(`lk_wasm_sketch_capture_set`), `flush` records every closed segment there as
`[u16 length][segment]` in the order the core closed them, and the host copies
the whole recorder back (`lk_wasm_sketch_capture_ptr` /
`lk_wasm_sketch_capture_len`) — the same framed stream `lk_wasm_replay_ops`
executes, so the ops a mirror consumer reads are the ops that were run. The
segment door stays bound for a consumer that asks for the last segment; a
mirror built from it is truncated by every mid-frame blit
(`tests/leafos-as-world.test.mjs`, "a BROWSE frame with cover art publishes the
WHOLE frame").

## 4. Data structures

The operations layer keeps four small records, all integer-only, allocation-free
after init, and byte-identical across hosts:

```
States { fillColor: Color, strokeColor: Color, fillSet: bool, strokeSet: bool,
         strokeWeight: u8, rectMode: u8, ellipseMode: u8, imageMode: u8,
         textFont: u8, textSize: u8, textAlign: u8, tint: Color,
         colourMode: u8, textSlot: u8 }

Color { r: u8, g: u8, b: u8, a: u8 }  // wire always RGB888 + alpha
StateDiff { key: u8, previous: u32 }  // key + packed previous, fixed depth 8

Graphics { scratch: Color, weight: u8 }  // every method is one door call
```

A frame is `States` + an op stream. The wire carries no colour mode, no p5 mode
and no shape name — only resolved numbers.

## 5. AssemblyScript surface (implemented)

The operations layer is `as/graphics.ts` over the generated scalar doors in
`as/sketch.generated.ts`; the six shipped pages
are `as/pages/home.ts`, `browse.ts`, `playing.ts`, `playlist.ts`, `history.ts`
and `settings.ts`; `as/pages/interface.ts` is their one contract, `as/pages.ts`
the registry, `as/runtime.ts` the router and `as/entry.ts` the bounded hosted
entry. The old capture-derived page tree and C `page.c` painters were retired
in `9f59ac4` (`git show 9f59ac4`); neither exists here. `draw(len)` and
`drawPage(len)` are named refusals (`-1` for a valid length, `-2` for a bad
one, the `draw`/`drawPage` exports of `as/entry.ts`); `drawWorld`/`present` are
the live doors. Compile with `asc as/entry.ts --outFile ... --runtime stub --use
abort= --use trace=`;
the module instantiates in Node with `{}` imports and exports no allocator.

`Graphics` owns a p5-style `states` record (the field names above; AssemblyScript
cannot give a field and a setter the same name, so the record is the `states`
member exactly as p5's renderer holds `renderer.states`). Its methods are
`background`, `fill`, `noFill`, `stroke`, `noStroke`, `strokeWeight`, `rect`,
`circle`, `ellipse`, `arc`, `line`, `point`, `triangle`, `quad`,
`beginShape`/`vertex`/`endShape`, `text`, `textAlign`, `textSize`, `image`,
`push`, `pop`, `colorMode`, plus `rectMode`, `ellipseMode`, `imageMode`,
`textFont`, `tint`, `textSlot` and `flush`. `text` takes UTF-8 bytes (and an
optional explicit length), not an allocated string; `arc` angles are wire BAM16
so no float enters the path. `modeAdjust` follows the v2.4.0 reference's four
modes; p5's odd-dimension `x.5` is truncated toward zero to fit the wire's i16.
`push`/`pop` emit 0x45/0x46 and keep a fixed-depth (8) key + previous-value diff
stack, applied on pop. `resourceEvict(res)` is the missing 0x83 row: the C
bridge writes opcode + u16 res in the pinned `ops.json` field order and
`Graphics` forwards it unchanged; no existing emitter's bytes move. Emitters
exist only in the C bridge, for the opcodes named in `ops.json`; the guest
calls doors and encodes no bytes, and there is no second rasteriser and no DOM.

The text seam adds four general verbs without changing `text()`'s text_styled
path: `fontFace` declares a face (the caller decides how often), `textRun`
emits the unchanged 0x06 run, `textRunAngle` emits the additive 0xC2 run in
`ops.json` field order
(`i16 x, i16 y, u8 font, u8 size, u16 colour, i16 angle_bam16, u8 n, blob utf8`),
and `coverageRow` emits one 0xC8 row in the pin's order. There is no public
coverage accessor and no second rasteriser: a page replays rows the real C
rasteriser produced. All blob emitters refuse a short caller buffer BEFORE
`reserve()`, so a rejected run can never leave stale bytes under a valid CRC.
The optional `from` argument hands over one field inside a packed buffer
without allocating a subarray view.

The old migration rule required a page to move from `page.c` to AssemblyScript
only when its op bytes and frame hash were byte-identical to the C page. The
per-page capture suites (`test:as-parity`, `test:as-text`, `test:history`,
`test:playing`, `test:home`, `test:browse`) and their C page oracles were retired
with the pages in `9f59ac4`; their measurements are in git history
(`git show 9f59ac4^`), not in the live tree. The live proof is
`npm run test:as-world` and `node --test tests/leafos-as-pages.test.mjs`.
Three verbs introduced for those ports remain part of the surface:
`Graphics.lineRgba` writes one exact-alpha `line_rgba` with no pen-state change,
`Graphics.ring` is the general p5-shaped outline circle over the existing 0x4B
emitter, and shadow stays a C rasteriser fact carried as coverage rows — there
is no shadow style op. New style ops (shadow, HSL gradients) remain out of
scope until they are rows in `ops.json`.

## 5.1 Resource-backed art (gyrfalcon 0.12.0)

The three hot C blits state what they draw on the wire. The medallion path
below survived the C-page retirement, and the wasm bridge keeps the radial
host API. `src/components/medallion.c` `lk_radial_blit_medallion` (declared in
`src/radial.h`) registers the 176x176 (61,952 B) RGB444 snapshot
on the caller's bytes and emits sprite 0xC9: inverse rotation with the fused
Q16 `+32768` round, the clamped source, the destination Bayer phase and the
medallion disc are the pin's verb, not a second loop. Off-size radii keep the
direct walk because the verb's disc radius is the LOD's half-width. `src/image.c`
`lk_image_draw` and `lk_image_draw_reflect` register small RGB444 tiles and emit
image 0xCA with the source-size-aware `sx`/`sy` map, the medallion and
reflected-foot footprint selectors, reverse rows and the row-fade alpha.

The store is a **caller-owned** `gfx_res_store` (263,168 B), never a field or
a static payload in `lk_core`: `lk_sketch_res_store(c, store)` installs it on
the sketch at any time (it starts no frame), `lk_sketch_flush` executes with
`gfx_exec_frame_res` when one is installed, and the host build binds a small
per-core bank for the native runner and C gates. Art bytes go straight from
the caller's buffer through `gfx_res_declare`/`gfx_res_chunk`/`gfx_res_commit`
into the store's pool; the 1,536 B wire arena carries only the op. Resource ids
`0xE000` (snapshot) and `0xE001` (tile) are high so they cannot name a font
atlas; a committed LOD cannot be redeclared, so each new payload evicts its id
deliberately before declaring again.

Pixels, dirty lines and touched pixels are unchanged. The committed runner
stdout is byte-identical to the pre-migration baseline: the measured scenes do
not bind the migrated art, and a direct `c_point` never counted an op per
pixel. `npm run test:runner-baseline` pins the stdout sha256, re-runs the
native runner and requires both committed fixtures to agree in every field;
if a future scene binds art and `gfx_ops` moves, that is a new re-baseline
decision, not a silent pass. The wire paths themselves are covered by the
art-bound pixel gates and gyrfalcon's `image-draw-leafos-parity` row.

## 6. Shadows, HSL gradients and shapes

- **Shapes**: `round_rect`, `ellipse`, `triangle`, `polygon` and `curve` are
  already on the wire. New shapes are new op rows plus engine verbs, not new
  page-local painters. A page-local helper may compose ops from existing verbs
  when the composition is byte-identical.
- **HSL gradients**: `colorMode(HSL)` is operation-layer conversion into RGB888.
  The wire has `gradient_linear` (0x09) and `gradient_radial` (0x0A) rows but
  both are refused with a reason because the engine only has an axis-aligned
  two-endpoint paint. Making them real means: a multi-stop engine paint, an
  executor case, generated artefacts and parity tests — then the operations
  layer can emit them. Until then a gradient is a named refusal, never a
  fake made of bands in a page.
- **Text shadows**: leafOS already has a 12-byte shadow record and a second
  MSDF sample (`docs/GLYPH_RUN.md` §4.1). To put it on the wire, add a shadow
  style op (offset, blur, grow, opacity, colour slot); the executor replays the
  coverage with the shifted pen. This must be gated against the existing
  shadow tests before any page emits it.

All three follow the same rule as native RGB888 ops: new op rows in
`ops.json`, one rasteriser, byte-identity proof, pin cascade. Nothing is
rendered twice — once by the front end and again by the engine.

## 7. Target: a pure creative template (owner decision, 2026-11-19)

The six byte-identical pages are the COMPATIBILITY PROOF, not the end state.
Under `KIN-AGENTS/docs/ECOSYSTEM.md` F5, leafOS remains the user OS and owns
the pixels; FreeRTOS is the system OS; WASM is the glue between them. The
target front end is one AssemblyScript creative template in that glue ring:

- one **30 Hz** presentation loop (`draw(tick)`); the logical core tick stays
  60 Hz and is not conflated with panel cadence;
- a reusable class library for the components — chrome, medallion, text, the
  kestrel ring and coverflow — each with explicit props and owned state;
- **the AS page layer as the sketch router**: one active sketch per screen,
  selected from `world.screen`, not six page binaries. The C view's
  `lk_nav_resolve` is the native hit lookup; the guest resolves the same
  generated rows from `state_core` and owns navigation through `screenReq`;
- one always-present `World` record for leafOS (tokens, layer gates, input,
  media, pack, battery, reason/hint), updated by the host every tick and read
  by sketches and components alike.

The capture-derived ports and their C page oracles were the compatibility proof
during the transition and were retired in `9f59ac4`; their detail is in git
history (`git show 9f59ac4^`). The NAMED pages are back in `as/pages/`, but as
World-fact sketches rather than capture parsers: one p5-shaped
`draw(g, world, tick)` per screen, registered in `as/pages.ts` and selected by
`as/runtime.ts`. They emit only `ops.json` ops into the single gyrfalcon
rasteriser. `/kin` runs the module natively and replays its ops through
`lk_wasm_replay_ops`; the device runs the same module under pinned WAMR and
replays through `lk_sketch_replay`. There is no `src/screens/frame_proof.c` in
this tree: the optional `LEAFOS_HOST_FRAME_PROOF` hook in `src/draw.c` is a
host-supplied proof, not a live sketch path.

### Implemented seam

The runtime lives in `as/world.ts` (the typed view over the core's state
record), `as/state.generated.ts` (the generated reader for its two lanes),
`as/components.ts` (the typed widget library), `as/pages/*.ts` (the six named
sketches), `as/runtime.ts` (`KestrelRouter` and `PresentationLoop`) and the
`present` export in `as/entry.ts`. `present(tick)` copies the record off the
core on every call (`lk_wasm_state_read`), presents on even logical ticks only,
and refuses an odd or repeated tick; the host owns the 60 Hz clock. The `draw`/`drawPage`
exports are named refusals and the six capture byte-identity suites were
retired with their page oracles in `9f59ac4`. `npm run test:as-world` proves a
live-fact sketch emits ops, that one World field changes one payload byte (plus
its CRC), and that 41 presentations neither grow linear memory nor change the
output. `node --test tests/leafos-as-pages.test.mjs` proves the six named pages
route from World facts and emit six distinct frames.
