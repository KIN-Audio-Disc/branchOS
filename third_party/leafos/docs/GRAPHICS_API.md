# GRAPHICS API — wire, operations, renderer, sketch

The front end of leafOS has four layers. Keeping them separate is the whole
design: a page reads like a p5 sketch (C today, AssemblyScript in `as/`), the
wire stays a frozen byte contract, and gyrfalcon is the one rasteriser.

```
 SKETCH (page.c today; as/screens/playlist/ is the proven AssemblyScript page)
   calls fill(), stroke(), rect(), circle(), text(), background(), push()
        |
        v
 OPERATIONS (the p5-shaped API: style state + typed drawing commands)
   resolves rectMode/colourMode, holds fill/stroke/text state,
   decides which wire ops express the command
        |
        v  ops bytes into a bounded arena
 WIRE (kin-engines/gyrfalcon/ops/ops.json, generated emit/layout/wire files)
   opcode + payload fields + CRC + END_FRAME; the mirror and golden artefact
        |
        v  gfx_exec_frame()
 RENDERER (gyrfalcon executor + c_* verbs, one work buffer)
   clip, aperture, alpha, dirty lines, dither, quantise to RGB222 panel frame
```

## 1. The distinction, stated once

| Layer | Owns | Does NOT own | Authority |
|---|---|---|---|
| **Wire** | opcodes, payload layout, framing, CRC, which op is supported/refused | style state, units, p5 semantics | `kin-engines/gyrfalcon/ops/ops.json` |
| **Operations** | style record, `push`/`pop`, modes, colour conversion, command names, op selection | pixels, framing, CRC | this document + the AS/C API |
| **Renderer** | rasterisation, clip, alpha, dithering, quantisation, cost | page layout, p5 modes, wire framing | gyrfalcon C API and executor |
| **Sketch** | the picture: constants, state-to-commands, draw order | op bytes, pixels | `screens/<name>/page.c` |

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

Graphics { states: States, w: OpWriter }
```

A frame is `States` + an op stream. The wire carries no colour mode, no p5 mode
and no shape name — only resolved numbers.

## 5. AssemblyScript surface (implemented)

The operations layer is `as/wire.ts` + `as/graphics.ts`;
`as/screens/playlist/`, `as/screens/settings/`, `as/screens/history/`,
`as/screens/playing/`, `as/screens/home/` and `as/screens/browse/` are the
ported pages and `as/entry.ts` is the bounded hosted entry. `draw(len)` stays the PLAYLIST
shim; `drawPage(len)` dispatches on the packed record's magic. Compile
with `asc as/entry.ts --outFile ... --runtime stub --use abort= --use trace=`;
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
stack, applied on pop. `resourceEvict(res)` is the missing 0x83 row: `OpWriter`
writes opcode + u16 res in the pinned `ops.json` field order and `Graphics`
forwards it unchanged; no existing emitter's bytes move. Emitters exist only
for the opcodes named in `ops.json` and listed in `as/wire.ts`; there is no
second rasteriser and no DOM.

The text seam adds four general verbs without changing `text()`'s text_styled
path: `fontFace` declares a face (the caller decides how often — SETTINGS has
one declaration at the head of its text segment), `textRun` emits the unchanged
0x06 run, `textRunAngle` emits the additive 0xC2 run in `ops.json` field order
(`i16 x, i16 y, u8 font, u8 size, u16 colour, i16 angle_bam16, u8 n, blob utf8`),
and `coverageRow` emits one 0xC8 row in the pin's order. There is no public
coverage accessor and no second rasteriser: a page replays rows the real C
rasteriser produced. All blob emitters refuse a short caller buffer BEFORE
`reserve()`, so a rejected run can never leave stale bytes under a valid CRC.
The optional `from` argument hands over one field inside a packed buffer
without allocating a subarray view.

Migration rule: a page moves from `page.c` to AssemblyScript only when its op
bytes and resulting frame hash are byte-identical to the C page. Proof for
PLAYLIST is `npm run test:as-parity`: the real C page's closed segments are
captured in `lk_sketch_flush`, the AS page is fed the same packed inputs, the
streams are compared byte for byte, and both are executed through
`gfx_exec_frame` on fresh cores before `lk_frame_hash` is compared. The device
still executes the wire through gyrfalcon; the WAMR glue question
(`template.wasm-glue`) remains a separate owner decision. The website can run
the same AS module directly because it consumes the same wire. New style ops
(shadow, HSL gradients) remain out of scope until they are rows in `ops.json`.

Proof for SETTINGS is `npm run test:as-text`: the native fixture driver binds
a synthetic face, drives the real C page with no pack and no cover, reads its
closed segments through `lk_sketch_capture_set` and DERIVES PAGE FACTS from
the ops — the registry's token channels and the four pen alphas, the packed
medallion centre and radius, the two menu gates, the uppercased screen name,
the once-per-segment face, each run intent (x, y, font, size, colour, angle
and a named UTF-8 slice of that name) and each coverage row the C rasteriser
produced (x, y, w, h, stride, n, ink, cov). No opcode, frame header, CRC,
segment boundary or payload byte range is packed.

`as/screens/settings/page.ts` is then a p5-shaped sketch over those facts, not
an op-record replay: `fill(background) + rect(0,0,240,240) + flush` for the
wash, `fill(accent) + circle(cx,cy,2*(r+2)) + flush` for the rim, the
unbound placeholder's two filled circles and flush behind both menu gates,
one `coverageRow` and flush per C row, one `fontFace` declaration, the
upright or rotated `textRun` calls, and the final flush. The verbs own the
wire; the page owns only the picture and its order. The test mutates ONE page
fact — a name byte used by a single run — shows that exactly the matching op
payload changes, and restores it to recover every byte. The same C natively
drives emitter field order from the generated pin emitters and replays both
streams on fresh cores before comparing `lk_frame_hash`.

Proof for HISTORY is `npm run test:history`: the native driver loads the
COMMITTED synthetic user image (`tests/fixtures/history.synthetic.bin`) with
`lk_user_load`, binds a deterministic face, fixes the tokens and both menu
gates, and drives **lk_history_page_draw** itself for two cursors — one top
window and one scrolled window (first visible row 2). It interprets the real
page's closed segments into more page facts: the registry token channels and
the wash/hairline/accent alphas, the stored and clamped cursor, the first-row
window and row count, each line's four coordinates plus exact RGBA, each C
raster row's box/ink/coverage, the once-per-segment face, every run intent
(x, y, font, size, colour, angle, align and a byte slice) and **one named blob
per string**: `TITLE`, `STAMP0..3` and `ENTRY0..3`, not one screen-name slice.
No opcode, frame header, CRC, segment boundary or payload byte range crosses
the seam.

`as/screens/history/page.ts` draws those facts with direct verbs in the C
page's order: the wash (`fill` + `rect` + `flush`), then each visible row's
hairline rule and the selected row's eleven accent bars, then each string's
coverage rows (one flush each), its once-per-segment `fontFace` and its
`textRun` intents, then the final flush. There is no op-tag switch. HISTORY's
line ink carries an exact alpha that the p5 pen state cannot supply without
emitting pen ops the C page never emits, so `Graphics.lineRgba` is an ADDITIONAL
verb that writes one `line_rgba` with no state change; no existing verb's bytes
changed. HISTORY also closes over a thousand segments (one per C raster row
and line), so `as/entry.ts` uses one `PageWriter` subclass with the same
framing, checksum and seq wrap as the frozen `OpWriter` and only a higher
record ceiling — `as/wire.ts` is untouched.

The test compares every op byte and replays both streams through
`gfx_exec_frame` before comparing `lk_frame_hash` for both cursors. It then
mutates two single facts in turn: one byte of a named title blob changes only
that glyph's `text` payload, and one line fact's `x0` byte changes only that
`line_rgba` payload; restoring the facts restores every byte. The proof is
therefore about reconstructed facts, not a copy of the C frame.

Proof for PLAYING is `npm run test:playing`: the first page with REAL cover art.
The native driver generates the deterministic RGB222 cover with `cover_fill`,
binds it with `lk_cover_bind` into a CALLER-OWNED `gfx_res_store`, fixes the
tokens, the two layer gates (band and scrim off), the playing/flash/touch facts
and the LIKED pip, and drives `lk_playing_draw` through the capture door. It
interprets the closed segments into the page's facts: token channels and pen
alphas, rim and medallion geometry, the medallion sprite fields (resource id
`0xE000`, box, angle, flags, dither, alpha), twelve exact-ink control lines,
the LIKED pip, and **one named blob per string** — five KIN transport glyphs
and the state row — with every coverage row, once-per-segment face and run
intent. The RGB444 snapshot stays in the caller's store: no payload byte,
opcode, frame header, CRC or segment boundary enters the packed input, and the
AssemblyScript page emits only the `sprite` verb naming the committed id.

`as/screens/playing/page.ts` is a p5-shaped sketch over those facts, with no
op-tag switch: wash (`fill` + `rect` + `flush`), the rim and medallion ground in
the C page's one segment (`strokeWeight`, `stroke`, the general `ring` verb,
`fill`, `circle`, `flush`), the sprite and its flush, twelve `lineRgba` calls
(one segment each), each string's coverage rows and its face/run segment, the
pip, and the state row. The status band's gate is off in the fixture, and the
scrim is absent, so neither draws a byte; scrub is off, so no CD disc verb is
in scope. `Graphics.ring` is the general p5-shaped outline circle over the
writer's existing `ring` (0x4B) emitter — no new opcode, no changed emitter.

The test compares every op byte, seeds the same RGB444 snapshot on two fresh
cores before replaying both streams through `gfx_exec_frame_res` and comparing
`lk_frame_hash`, then changes ONE line fact's `x0` byte: exactly one
`line_rgba` payload follows, and restoring the byte restores every op byte.
`npm run test:playing` prints `PLAYING_PARITY identical=1 hash_equal=1`.

Proof for HOME is `npm run test:home`: the second page with real cover art and
the first with the wedged ring. The native driver binds the deterministic
cover through `lk_cover_bind`, fixes the tokens, the two menu gates,
`home_sel`, the logical tick and a NON-ZERO `ring_shadow`, and drives
`lk_home_draw` through `lk_sketch_capture_set`. It interprets the closed
segments into page facts: the wash channels/alpha, six wedge facts (centre,
radius, weight, panel-BAM `a0`/`a1`, exact ink), six separator-spoke arc facts,
the medallion rim/ground disc and the sprite (id, box, angle, flags, dither,
alpha), the hub text fact and the six sector labels with every coverage row,
once-per-segment face and run intent. A bound cover gates the hub line off in
C, so its fact is present with zero rows and zero intents; the shadow pass is
visible as exact BASE-ink coverage rows ahead of the TEXT-coloured glyph rows.
No RGB444 payload, opcode, frame header, CRC or segment boundary crosses in.

`as/screens/home/page.ts` is a p5-shaped sketch over those facts, with no
op-tag switch: the wash (`fill` + `rect` + `flush`); six wedges composed from
`strokeWeight` + `stroke` + `arc` — a thick stroked arc IS a sector, so there
is no new wedge op; six separator arcs AFTER all six wedges so a neighbour
cannot fill the boundary gap; one flush; the rim/ground disc and the sprite;
then the hub fact and the six shadowed labels, where shadow coverage precedes
glyph coverage, upright runs use `textRun` and tangential runs use
`textRunAngle`, each intent segment declares its face once and every C row
gets its own `coverageRow` + flush. The band and scrim gates are zero in this
fixture, so neither draws a byte. `npm run test:home` prints
`HOME_PARITY identical=1 hash_equal=1`; changing one wedge's packed `a0` byte
changes exactly that one `arc` payload and restoring it restores every byte.
The shadow remains a C rasteriser fact carried as coverage rows — this change
adds no shadow style op.

Proof for BROWSE is `npm run test:browse`, the sixth and last front-end page.
The native driver mounts the pinned `pica/fixtures/catalog.seed.pack` through
the same macro and reader as `test_pack_bind.c`, binds that test's sepia metrics
and 232x232 atlas, fixes the tokens, sets `screen = BROWSE`, `layers[2].visible
= 1`, `menu_polar = 1`, browse cursor 1 and filter 0, leaves `layers[3] = 0`
and `scrim_touch = 0`, and drives `lk_browse_page_draw` itself through
`lk_sketch_capture_set`. It interprets the closed capture into page facts: the
token channels and pen alphas; all ten side covers' exact `image` boxes with
flags 0 (tile) / `REVERSE_Y|ROW_FADE` (floor reflection), dither and alpha; the
dim shadow ellipse; the medallion's committed id, footprint, angle, dither and
alpha; the `+CLIP_REFLECT` centre foot; and generic placeholder/outline rect
and caption coverage/face/run records (zero in this mounted frame, which draws
no centre tile and no caption). No RGB444 payload, opcode, frame header, CRC
or segment boundary is packed. A separate host-only seed file names the release
whose tile the verifier streams into a caller-owned store before each replayed
segment; it is never an AS input.

`as/screens/browse/page.ts` is a p5-shaped sketch over those facts with no
op-tag switch: the wash; side covers far -> near, each tile and its reflection
closing their own segment; the ground ellipse; the medallion sprite when a
captured page emits one; its clipped reflected foot; centre rects; caption
coverage rows and face/run intents; the final flush. The sprite fact is packed
with `emit = 0` in this fixture because C's 128 px centre (r 64) takes the
direct rotation walk — `lk_radial_blit_medallion`'s 0xC9 path needs the 88 px
snapshot radius — so emitting a sprite would add a byte the C page never
writes. The page keeps the existing `sprite` verb for a capture that does emit
one; no C page, wire row or pin changed. `npm run test:browse` prints
`BROWSE_PARITY identical=1 hash_equal=1`; flipping one packed side-cover flag
changes exactly that cover's `0xCA` payload, and restoring it restores every
byte.

## 5.1 Resource-backed art (gyrfalcon 0.12.0)

The three hot C blits now state what they draw on the wire. `src/components/medallion.c`
`lk_radial_blit_medallion` registers the 176x176 (61,952 B) RGB444 snapshot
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
- **kestrel as the sketch router**: one active sketch per screen, selected from
  live leafOS navigation state, not six page binaries. `kestrel_resolve` in C is
  a pure hit lookup; leafOS applies it to events. The AS ring reads the result,
  it does not replace the C state machine or its back stack;
- one always-present `World` record for leafOS (tokens, layer gates, input,
  media, pack, battery, reason/hint), updated by the host every tick and read
  by sketches and components alike.

The six `as/screens/<name>` ports and their C page oracles were the
compatibility proof during the transition and have now been RETIRED. The
template is the only sketch path: a live `World` provider and component state
emit only `ops.json` ops into the single gyrfalcon rasteriser. `/kin` runs the
module natively and replays its ops through `lk_wasm_replay_ops`; the device
runs the same module under pinned WAMR and replays through `lk_sketch_replay`.
Host-only retired painters in `src/screens/frame_proof.c` keep the committed
frame goldens reproducible without shipping a C page in the core.

### Implemented seam

The additive runtime lives in `as/world.ts` (the authority for the fixed
64-byte World ABI), `as/components.ts` (the typed class library),
`as/runtime.ts` (`KestrelRouter` and `PresentationLoop`) and the `drawWorld` /
`present` exports in `as/entry.ts`. `present(tick)` re-reads the World block on
every call, presents on even logical ticks only, and refuses an odd or repeated
tick; the host owns the 60 Hz clock. `drawPage` and the six byte-identity suites
are unchanged. `npm run test:as-world` proves a live-fact sketch emits ops, that
one World field changes one payload byte (plus its CRC), and that 41
presentations neither grow linear memory nor change the output.
