# GRAPHICS API — wire, operations, renderer, sketch

## 0. The pages (read this first)

There is **one named p5-shaped sketch per screen**. The six C page painters
and their six capture-derived AS parity ports were retired in `9f59ac4`; the
named sketches were restored in the current shape in `src/pages/`:

```sh
cd /path/to/FIRMWARE/leafOS
git ls-files src/pages src/generated/pages.ts
node --test tests/leafos-as-pages.test.mjs
```

| `LK_SCREEN_*` | Sketch | Reads |
|---|---|---|
| `HOME` | `src/pages/home.ts` | ring, medallion, cover, label |
| `BROWSE` | `src/pages/browse.ts` | sector tiles, bound cover id, label |
| `PLAYING` | `src/pages/playing.ts` | playing flag, media position/duration, label |
| `PLAYLIST` | `src/pages/playlist.ts` | selection, sector count, label |
| `HISTORY` | `src/pages/history.ts` | pack count, token colours, label |
| `SETTINGS` | `src/pages/settings.ts` | four layer gates, token colours, label |

`src/pages/interface.ts` names the one contract: `draw(g: Graphics, world:
World, tick: i32): void`. `src/generated/pages.ts` is the single registry, indexed in
`leafos_core.h` screen order. `src/runtime.ts` selects a page and owns the
30 Hz presentation gate; no page owns a second clock, rasteriser or capture.

`src/entry.ts` is the only module entry. `src/components.ts` holds reusable
widgets the sketches compose; `src/world.ts` is the typed view over the core's
own state record, and `src/generated/state.generated.ts` (generated from the pinned op
table) is the walk that reads it — there is no side block to mirror. The
`src/world.ts` exports the named slots a page should use instead of a literal index: `TOKEN_TEXT` (fg), `TOKEN_BASE` (bg), `TOKEN_SELECTION` (accent), and `LAYER_GFX`, `LAYER_TEXT`, `LAYER_MENU`, `LAYER_IND` in registry order. `world.ink(TOKEN_SELECTION)` and `world.layer(LAYER_MENU)` are the forms pages use; each constant carries the JSDoc shown on hover. The compiled module is named `leafos-creative.wasm` in its website/template pins.
It is a SEPARATE artefact from `dist/leafos-core.wasm`, which only exposes the
replay door. Routing reads `world.screen` only; the rest of the record is
there for the page that needs it, and `LK_EV_SWIPE` is a stub. The generated reader exposes nav_screen, nav_zone, nav_angle_bam16, nav_seq and nav_radius (ids 16..20) from the same `stateRead` lane; AS classifies the zone from the radius and its generated boundaries, not from C's nav_zone. `screenReq` (`lk_wasm_screen_req`) plus SETTINGS' `settingGet` / `settingSet` are the shipped guest doors, and the handshake is ABI 524374 (version 8 in the high half, 86 doors in the low half: 79 core imports + 7 host helpers). The AS-authored facts reach the host through the single `worldAuthored` (`lk_wasm_world_authored`) door, which publishes the encoded TLV+CRC bytes unchanged. The one generated `style` door carries all ink; the retired colour-bearing doors and unsupported visual verbs are named refusals
(§§5–6), never silent fallbacks.

```
 SKETCH (src/pages/<name>.ts; one p5 draw per screen, World facts in)
        |
        v
 OPERATIONS (src/graphics.ts one style record + src/components.ts widgets)
   forwards each p5-shaped verb in ONE transport call; the core owns state
        |
        v  ops bytes into a bounded arena
 WIRE (kin-engines/kdp/ops/ops.json is the authority; gyrfalcon/ops is the gated mirror)
   opcode + payload fields + CRC + END_FRAME
        |
        v  gfx_exec_frame() / lk_sketch_replay()
 RENDERER (gyrfalcon executor + leafos core c_* verbs, one work buffer)
   clip, aperture, alpha, dirty lines, quantise to the RGB222 ABI view
   dither policy: gyrfalcon's blue-noise quantizer, see
   site/docs/QUANTIZATION_AUTHORITY.md (no leafOS Bayer authority)
```

## 1. The distinction, stated once

| Layer | Owns | Does NOT own | Authority |
|---|---|---|---|
| **Wire** | opcodes, payload layout, framing, CRC, which op is supported/refused | style state, units, p5 semantics | `kin-engines/kdp/ops/ops.json` (gyrfalcon mirror is gated) |
| **Operations** | one style record, `push`/`pop`, modes, colour conversion, command names | pixels, framing, CRC, op bytes | this document + the AS/C API |
| **Renderer** | rasterisation, clip, alpha, quantisation, cost; dithering follows the one gyrfalcon-owned policy in `site/docs/QUANTIZATION_AUTHORITY.md` | page layout, p5 modes, wire framing, dither policy | gyrfalcon C API and executor |
| **Sketch** | the picture: World-fact-to-commands, draw order | op bytes, pixels | `src/pages/<name>.ts` via `src/generated/pages.ts` |

A wire op is a byte-level verb, e.g. `0x13 rect` or `0xD0 text`.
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
- **`push()` / `pop()` are scopes.** p5 stores a state diff; the wire's
  push/pop ops (0x45/0x46) save and restore the pen and canvas in the CORE,
  including pen alpha, blend mode and stroke style. `Graphics` keeps a
  fixed-depth mirror of its one style record so a page reads back what the
  core restored — there is no AS diff stack to apply.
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
  the wire carries RGB888. leafOS already has integer HSB in the retired C HSB TU; HSL
  belongs in the operations layer until an op needs it.

## 3. Command map

| p5-shaped operation | Operations-layer work | Wire ops (today) | Renderer verb |
|---|---|---|---|
`fill`/`noFill`, `stroke`/`noStroke`, `penAlpha`, `penRgb888`,
`blendMode`, `capJoin` and both weights all write fields of the ONE 18-byte
`style` record (0x0C) and re-emit it; the retired v5 state ops (`fill` 0x47,
`no_fill` 0x48, `stroke` 0x49, `no_stroke` 0x4A, `blend_mode` 0x42,
`pen_alpha` 0x50, `pen_rgb888` 0x53, `stroke_style` 0xCE) are reserved forever.

| p5-shaped operation | Operations-layer work | Wire ops (today) | Renderer verb |
|---|---|---|---|
| `background(c)` | resolve colour | `clear` (0x01) | `c_clear` |
| `fill(c)` / `noFill()` | one style-record write + one door | `style` (0x0C) | pen state |
| `stroke(c)`, `strokeWeight(w)` | one style-record write; weights are fields | `style` (0x0C) | pen state |
| `blendMode(mode)` | one style-record field | `style` (0x0C) | canvas state, scoped by push/pop |
| `penAlpha(alpha)` | three alpha fields in one write | `style` (0x0C) | pen state (all inks) |
| `penRgb888(which,r,g,b)` | exact 8-bit channel write, `which` = `PEN_FILL`/`PEN_STROKE` | `style` (0x0C) | pen state |
| `capJoin(cap,join)` | named cap/join; blend is a style field | `style` (0x0C) | pen state; blend affects ring/arc only |
| `rect(x,y,w,h,r?)` | apply `rectMode`, corner radii | `fill_rect` (0x0D) / `round_rect` (0x0E) | `c_rect` / `c_round_rect` |
| `rect(x,y,w,h)` outline | stroke bit of the style record | `rect_outline` (0xD1) | `c_rect_outline` |
| `circle(x,y,d)` | fill reads style, stroke-only maps to the ring | `circle` (0x0F) / `ring` (0x4B) | `c_disc` / `c_ring` |
| `ring(cx,cy,d)` | the general outline circle: d→r, uses the current stroke pen | `ring` (0x4B) | `c_ring` |
| `arc(x,y,w,h,a0,a1)` | normalise angles | `arc` (0x4C) | `c_arc` |
| `line(...)`, `point(...)` | resolve stroke | `line` (0x10), `point` (0xD2) | `c_line`, `c_point` |
| `lineRgba(x0,y0,x1,y1,c)` | exact RGBA from a page fact | `line_rgba` (retired 0xC5): use `line` + style | `c_line` |
| `triangle`, `quad`, `beginShape` | vertex list | `triangle` (0x11), `polygon` (0x4E), `curve` (0x4F) | `c_triangle`, `c_polygon`, `c_curve` |
| `text(str,x,y,size,angle,...)` | em in px (Q8 on the wire), BAM16 angle, style inks | `text` (0xD0), `text_shadow` (0xD5), `font_face` (0x84) | `c_text_msdf` + MSDF atlas |
| `fontFace(font,flags,weight,fallback,name,n)` | declare the segment's face | `font_face` (0x84) | resource, no pixel |
| rotated text | the run's own BAM16 angle | `Graphics.text(..., angle, ...)` emits `text` (0xD0) | `c_text_msdf` |
| `coverageRow(x,y,w,h,stride,ink,cov,n)` | one row of real C coverage | `coverage_blit` (0xD3) | `c_blit_a8` |
| `image(img,x,y)` | resource id + box | `image` (0xD4), `res_*` (0x80–0x83) | resource store |
| `sprite(...)` | committed RGB444 LOD, its own box | retired 0xC9 is reserved; use `image` (0xD4) | `gfx_res_draw_image_scaled` |
| `imageScaled(res,x,y,w,h,flags,dither,alpha)` | the same LOD scaled into any box | `image` (0xD4) | `gfx_res_draw_image_scaled` |
| `resourceEvict(res)` | drop a caller-store id before restreaming it | `res_evict` (0x83) | `gfx_res_evict` |
| `translate(x_q16,y_q16)`, `rotate(bam16)`, `scale(scale_q8)`, `shear(x_q16,y_q16)`, `transform(a,b,c,d,e_q16,f_q16)`, `resetMatrix()` / `resetTransform()` | compose one Q16 matrix in AS's reused 9-word scratch (or a caller's `lk_xform` in C); one 36-byte blob door per change, then one 0x43 state; reset emits 0x44 | `transform` (0x43), `transform_reset` (0x44) | `c_xform_set` / `c_xform_reset` |
| `textWidth(utf8,n,em_q8)` (C sketch door) | measure the bound face's advances and kern pairs into one Q16 pixel answer; unbound face, malformed UTF-8 and unmapped scalars are refusals | none — a pure read | none |
| `textLetters(utf8,x,y,styles)` | DECORATIVE per-scalar lettering: six-word stride em/face/band/weight/dx/dy, no kerning | one `text` (0xD0) per scalar, `from` + byte width (no copy) | `c_text_msdf` + MSDF atlas |
| `push()` / `pop()` | bounded style AND matrix mirror, core restores both | `push` / `pop` (0x45/0x46) | state stack |
| `colorMode(HSL)` | convert to RGB888 | none until emission | none |
| `shadow(...)`, `gradient(...)` | style records | new ops required (§6) | new engine verbs |

A BLIT IS A SEGMENT BOUNDARY. `image` and every other resource verb close the
segment they land in (`lk_sketch_image` in the retired C sketch TU), so a page that blits
a bound cover produces a MULTI-SEGMENT frame. The core executes every segment
into the one canvas, so the picture is complete — which is why a frame can draw
correctly and still mirror short: `lk_wasm_sketch()` and `lk_wasm_sketch_len()`
answer only the last CLOSED segment, and that is one record of several.
**The mirror is the WHOLE frame**, so `src/entry.ts` publishes through the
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

The façade keeps one style record and one reused colour, both integer-only and
settled at init; the state itself lives in the core's pen/canvas:

```
StyleRecord { blend: i32, alpha: i32, cap: i32, join: i32,
              strokeBlend: i32, weight: i32 }
Color { r: u8, g: u8, b: u8, a: u8 }  // wire always RGB888 + alpha
Graphics { scratch: Color, style: StyleRecord }  // every method is one door call
```

`blend` is canvas state scoped by push/pop; `alpha` is the ONE pen alpha for
fill and stroke together; `strokeBlend` (0 = INHERIT) changes only stroke
pixels from ring/arc, never fills. Phase A exposes these four existing doors
and stops there: split fill/stroke alpha and pen-driven outline verbs are a
phase-B wire change in kin-engines, not AS-side inventions.

A frame is the core's state + an op stream. The wire carries no colour mode,
no p5 mode and no shape name — only resolved numbers.

## 5. AssemblyScript surface (implemented)

The operations layer is `src/graphics.ts` over the generated scalar doors in
`src/generated/sketch.generated.ts`. For editor completion, VS Code's built-in TypeScript server uses this
repository's `tsconfig.json` when `FIRMWARE/leafOS` is the workspace root, and
the workspace `KIN/tsconfig.json` when the whole `KIN` tree is open. Both index
`src/**/*.ts` and include AssemblyScript's `std/assembly/index.d.ts` so `i32`,
`u8` and `StaticArray` resolve; no AssemblyScript language client replaces the
server. `g` in a page's `draw(g: Graphics, ...)` then resolves to the one
`Graphics` surface. `g.` offers
that class's members, `g.text(` shows its parameter hints, and JSDoc on the
façade methods supplies the short description in each completion row. Do not
install a separate AssemblyScript language client for this: the former
recommendation `AssemblyScript.as-ide` is not published on the marketplace,
and `saulecabrera.asls` defaults to `assembly/**/*.ts`, not this tree's `src/`,
so it replaces a working server with one that indexes no page. The six shipped pages
are `src/pages/home.ts`, `browse.ts`, `playing.ts`, `playlist.ts`, `history.ts`
and `settings.ts`; `src/pages/interface.ts` is their one contract, `src/generated/pages.ts`
the registry, `src/runtime.ts` the router and `src/entry.ts` the bounded hosted
entry. The old capture-derived page tree and C `page.c` painters were retired
in `9f59ac4` (`git show 9f59ac4`); neither exists here. `draw(len)` and
`drawPage(len)` are named refusals (`-1` for a valid length, `-2` for a bad
one, the `draw`/`drawPage` exports of `src/entry.ts`); `drawWorld`/`present` are
the live doors. Compile with `asc src/entry.ts --outFile ... --runtime stub --use
abort= --use trace=`;
the module instantiates in Node with `{}` imports and exports no allocator.

`Graphics` owns one p5-style `style` record (the field names above; AssemblyScript
cannot give a field and a setter the same name, so `Graphics.style` is the one
record the façade mirrors). Its methods are
`background`, `fill`, `noFill`, `stroke`, `noStroke`, `strokeWeight`, `rect`,
`circle`, `ellipse`, `arc`, `line`, `point`, `triangle`, `quad`,
`beginShape`/`vertex`/`endShape`, `text`, `textAlign`, `textSize`, `image`,
`push`, `pop`, `colorMode`, plus `rectMode`, `ellipseMode`, `imageMode`,
`textFont`, `tint`, `textSlot` and `flush`. `text` takes UTF-8 bytes (and an
optional explicit length), not an allocated string; `arc` angles are wire BAM16
so no float enters the path. `modeAdjust` follows the v2.4.0 reference's four
modes; p5's odd-dimension `x.5` is truncated toward zero to fit the wire's i16.
`push`/`pop` emit 0x45/0x46; the core restores pen/canvas state and the
façade's fixed-depth (8) mirror restores `style`. `resourceEvict(res)` is the missing 0x83 row: the C
bridge writes opcode + u16 res in the pinned `ops.json` field order and
`Graphics` forwards it unchanged; no existing emitter's bytes move. Emitters
exist only in the C bridge, for the opcodes named in `ops.json`; the guest
calls doors and encodes no bytes, and there is no second rasteriser and no DOM.

The v7 text seam has ONE run verb and one STATE verb: `text()` writes the
face ink into `style.fill`, keeps the band ink in `style.text`, and emits
`text` (0xD0) with `i16 x,y · u16 angle_bam16,em_q8 · u8 font,align,n ·
i16 tracking_q8,word_q8 · u8 flags · blob utf8` in the pin's field order.
The face alpha is composed once in the façade:
`fill_a = (colour.a * scopedOpacity + 127) / 255`, clamped to `0..255`,
where `scopedOpacity` is the value last set by `penAlpha()` (255 by default)
and is saved and restored by `push()`/`pop()`. The colour's alpha is
always authoritative for the face, whether or not a band is set. Stroke/band
ink alpha composes with the scoped opacity by the SAME integer rule:
`textStroke(c)` writes `text_a = (c.a * scopedOpacity + 127) / 255`, clamped to
`0..255`; its RGB, mask bit and weight are untouched, and a refused style
restores the whole record. The raster reads `text_a` for the band paint, so a
scoped fade reaches both inks; composing again from each call's raw colour
alpha never compounds across repeated runs. `textLetters()` applies the same
multiplier to its face and band alpha.
The `textP5` door carries the RGB565 colour word for RGB plus ONE trailing
integer alpha scalar (`0..255`, refused out of range): that scalar is the
FACE alpha only, not the band's. The C emitter widens that colour to RGBA,
writes the scalar into `.a` and emits the final `style` op immediately before
`text` — carrying the façade's already-composed `text_a` band alpha — so it no
longer forces 255 and the composed alphas survive to the rendered op stream.
`textLetters()` passes its composed face alpha; `textRaw()` passes 255, since
RGB565 has no alpha.
`textRaw()` carries no alpha channel and is outside the multiplier rule.
`em_q8` is a true Q8 size (the façade takes em in pixels and shifts once);
flags bit 0 trims the left bearing and bit 1 disables optical corrections.
`textShadow()` / `textShadowGet()` reach the 12-byte `text_shadow` (0xD5)
state through two scalar doors; it is off by default and restored by push/pop.
`fontFace` declares a face; `coverageRow` emits one 0xD3 row in the pin's order.
`textRun`, `textRunAngle`, `text_styled` (0xC3) and `text_angle` (0xC2) are
retired numbers, not silent aliases. All blob emitters refuse a short caller
buffer BEFORE `reserve()`, so a rejected run can never leave stale bytes under
a valid CRC.
The optional `from` argument hands over one field inside a packed buffer
without allocating a subarray view.

**`textLetters()` is decorative lettering, not typography.** Each UTF-8 scalar
is an independent run with its own em, face RGBA, band RGBA, band weight and
pixel offset; there is no kern pair, advance sharing, shaping or bidi. It is
for deliberate per-character art. `g.text()` remains the typographic path: one
run with the face's own advances and optional tracking/word spacing. The
façade steps the UTF-8 leading byte and passes `from` plus the byte width to
`textP5`, so no substring, `String.UTF8.encode`, closure or per-draw heap is
created. It snapshots the style once, applies each letter's ink once, and
restores the record after the last letter.

**The v8 matrix is canvas state.** `Graphics` composes in call order in one
reused nine-word Q16 scratch (the pin's word order `[a,c,e,b,d,f,0,0,ONE]`),
crosses it through the 36-byte `lk_wasm_transform` door once per change, and
`resetMatrix()` / `resetTransform()` emit the scalar reset. `translate` takes
Q16 pixels, `rotate` takes BAM16 and uses the pin's 256-entry sine table (a
half-turn flip wraps by the pin's convention, as `types.ts` states), `scale`
takes Q8 (256 = 1:1) and `shear(x,y)` skews x by `x*y` and y by `y*x`. The C
sketch layer offers the same five doors over a caller-owned `lk_xform`: no
second core mirror, no new wasm import and no ABI change. Coefficients past
+/-2^30 (and a scale outside 1..32767) are refused without an op or a matrix
change. `push`/`pop` save and restore the AS matrix beside the 18 style fields,
so the façade and the executor's state stack move together; the frame seam also
resets an active transform so one page cannot leak it into the next.

**`textWidth()` measures; it does not multiply a guessed glyph width.** The C
sketch door walks one UTF-8 run through the BOUND face's real advances and kern
pairs on the same 1/256-font-unit pen grid the retired C text TU uses, and answers the
pen after the last glyph in Q16 pixels. No bound face, malformed UTF-8, an
unmapped scalar and a line past the run capacity are named refusals; the output
word is written only on success.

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
host API. the retired C medallion TU `lk_radial_blit_medallion` (declared in
the retired C radial header) registers the 176x176 (61,952 B) RGB444 snapshot
on the caller's bytes and emits `image` 0xD4 (sprite 0xC9 and v5 `image` 0xCA are retired and reserved): inverse rotation with the fused
Q16 `+32768` round, the clamped source, the destination quantizer phase (policy
owned by gyrfalcon at `site/docs/QUANTIZATION_AUTHORITY.md`; the Bayer phase
this row once named is legacy) and the medallion disc are the pin's verb, not a
second loop. Off-size radii keep the
direct walk because the verb's disc radius is the LOD's half-width. the retired C image TU
`lk_image_draw` and `lk_image_draw_reflect` register small RGB444 tiles and emit
image 0xD4 with the source-size-aware `sx`/`sy` map, the medallion and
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
  generated rows from `state_core` (`0xCD`; `0xC9` is the retired sprite number,
  not this record) and owns navigation through `screenReq`;
- one always-present `World` record for leafOS (tokens, layer gates, input,
  media, pack, battery, reason/hint), updated by the host every tick and read
  by sketches and components alike.

The capture-derived ports and their C page oracles were the compatibility proof
during the transition and were retired in `9f59ac4`; their detail is in git
history (`git show 9f59ac4^`). The NAMED pages are back in `src/pages/`, but as
World-fact sketches rather than capture parsers: one p5-shaped
`draw(g, world, tick)` per screen, registered in `src/generated/pages.ts` and selected by
`src/runtime.ts`. They emit only `ops.json` ops into the single gyrfalcon
rasteriser. `/kin` runs the module natively and replays its ops through
`lk_wasm_replay_ops`; the device runs the same module under pinned WAMR and
replays through `lk_sketch_replay`. The retired C frame-proof path is a historical record,
not a live sketch path; proof of the shipped picture is the emitted op stream
and its golden bytes.

### Implemented seam

The runtime lives in `src/world.ts` (the typed view over the core's state
record), `src/generated/state.generated.ts` (the generated reader for its two lanes),
`src/components.ts` (the typed widget library), `src/pages/*.ts` (the six named
sketches), `src/runtime.ts` (`KestrelRouter` and `PresentationLoop`) and the
`present` export in `src/entry.ts`. `present(tick)` copies the record off the
core on every call (`lk_wasm_state_read`), presents on even logical ticks only,
and refuses an odd or repeated tick; the host owns the 60 Hz clock. The `draw`/`drawPage`
exports are named refusals and the six capture byte-identity suites were
retired with their page oracles in `9f59ac4`. `npm run test:as-world` proves a
live-fact sketch emits ops, that one World field changes one payload byte (plus
its CRC), and that 41 presentations neither grow linear memory nor change the
output. `node --test tests/leafos-as-pages.test.mjs` proves the six named pages
route from World facts and emit six distinct frames.

### Target: AS-authored World (owner decision, 2026-12-16)

The typed AssemblyScript layer becomes the AUTHOR of the World record, not a
reader of a C-built one. leafOS is our own fully typed p5-style superset; the
host reads World facts only through generated doors and keeps no second copy.
The single seam is branchOS↔leafOS, and the native reference executor stays
`kin-engines/gyrfalcon/src/ops_exec.c`. This is the decision recorded in
`docs/ADR/0001-the-wire-is-the-interface.md`; the implemented seam above stays
as the honest description of the current tree until the migration lands.

The domain inventory, the target `src/` tree, the port-or-delete criterion and
the shapes refused in the new tree are recorded in
`docs/ADR/0001-the-wire-is-the-interface.md`, "Consequence: the C-free tree is a
domain OS". leafOS after migration contains pages, drawing, sound, library,
settings, interaction, text, motion and system facts in one authored World;
noctilio, branchOS, gyrfalcon and the catalog keep execution and canonical
bytes behind generated doors.
