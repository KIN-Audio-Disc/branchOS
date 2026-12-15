# Gyrfalcon — KIN Graphics Stack

**Status:** Design contract (2026-08-12). Gyrfalcon replaces NemaGFX as the
firmware's graphics stack — the miniBLE move, for graphics: same silicon (the
NemaP GPU core at `0x40090000`), our stack, no vendor black box. Its wire
format is the pin-derived KDP wire (currently v8; see [KDP.md](KDP.md)); the two documents are one
contract.

**Strategic direction (decided 2026-08-12):** KIN owns the entire render
pipeline. One C library, every consumer — AP510 (NemaP accelerator), AP510
(software/MVE), and the desktop/KIN Sync decoders — producing identical pixels
everywhere. Rich,
GPU-mapped primitives tailored to the 240×240 round panel and the KIN device
ecosystem. NemaGFX is removed once parity is proven.

---

## 1. Principles

1. **One op model, every consumer.** Gyrfalcon's primitive/state ops ARE the
   wire ops of the pin-derived KDP table. The device GPU executes them, the device software
   rasteriser executes them, and the desktop mirror decodes them. There is
   no second drawing path to drift from (extends v1's "one draw call, two
   consumers").
2. **GPU is an accelerator, never a dependency.** The NemaP backend is
   registered at init like any backend; the software rasteriser is the
   reference. Identical pixels across backends, verified by golden fixtures
   (see [Parity bar](#8-parity-bar--migration)).
3. **Determinism.** The raster core is fixed-point integer math (16.16) — the
   datasheet's "fixed point functional units" — with no float in the span
   generators, so pixels are identical on every target and every compiler.
4. **No malloc.** All Gyrfalcon state lives in static arenas (repo hard
   constraint).
5. **Rich primitives, GPU-mapped.** A circle is one op, not ~200 triangles.
   Information density is the point: one op encodes maximum meaning, and it
   maps to a real NemaP feature (circle/rect rasterisation, VG Bezier
   hardware, blit). Clients rasterise with matching Gyrfalcon algorithms.
6. **The round mask is the compositor's concern, not the wire's.** The KDP
   canvas stays a 240×240 rectangle; every consumer applies the inscribed-circle
   mask at compositor time.
7. **Fonts are immaculate.** Outline → hint → rasterise is decided once, in
   Gyrfalcon's font module; the glyph store is a retained resource over KDP.
8. **Self-contained ops beat state.** Colours travel inline with their draw op
   (loss-tolerant: a dropped op loses only that draw, never the stream state).
   State ops (clip, blend, transform) are reserved for things that genuinely
   amortise.

## 2. Architecture

```
┌─────────────────────────────────────────────────────────┐
│ 5. WASM surface     gyrfalcon_wasm.{c,h}   WAMR imports │
│ 4. Visual SDK       gyrfalcon_vfx.{c,h}    easing,      │
│                                              timelines   │
│ 3. Compositor       gyrfalcon_compositor.{c,h}  round   │
│                                              mask, 30Hz │
│ 2. Primitives+state gyrfalcon_prim.{c,h}   = KDP ops │
│ 1. Rasteriser       gyrfalcon_raster.{c,h}  software    │
│                                              spans      │
│ 0. Core             gyrfalcon_core.{c,h}   fixed-point, │
│                                              arenas     │
└─────────────────────────────────────────────────────────┘
   Accelerator backends (registered, optional):
   gyrfalcon_gpu_nemap.{c,h}   — NemaP command lists (AP510)
```

| Layer | File | Role |
|---|---|---|
| 0 Core | `src/gyrfalcon_core.{c,h}` | 16.16 fixed-point, pixel types (RGB565/RGB565A/ARGB8888), static arena allocator, colour conversion. Single conversion point for the whole system. |
| 1 Rasteriser | `src/gyrfalcon_raster.{c,h}` | Span-based software rasterisers: fill rect, rounded rect, circle, line (width), triangle, linear/radial gradient, glyph blit, image blit with per-pixel alpha. Pure functions over a `gfx_framebuffer_t`. |
| 2 Primitives + state | `src/gyrfalcon_prim.{c,h}` | The frozen op set — draw calls whose parameters mirror KDP ops 1:1, plus a `gfx_state_t` (clip, blend mode, transform) that serialises 1:1 with KDP state ops. |
| 3 Compositor | `src/gyrfalcon_compositor.{c,h}` | Frame assembly, 240×240 round mask (clip to inscribed circle), 30 Hz pacing, software/GPU mixing barrier (replaces the `display_service_software_barrier()` logic). |
| 4 Visual SDK | `src/gyrfalcon_vfx.{c,h}` | Easing curves, animation timeline, rotate/scale-around-pivot helpers — the p5/three-style conveniences sketches feel. |
| 5 WASM surface | `src/gyrfalcon_wasm.{c,h}` | Stable C ABI compiled for WAMR; the sketch-facing host imports (see §6). |
| Accel backend | `src/gyrfalcon_gpu_nemap.{c,h}` | NemaP backend: own command-list encoder + register HAL (replaces `nema_hal.c` + `lib_nema_apollo510_nemagfx.a`), D-cache flush, IRQ 28 completion, VG/TTF path. |

**Color policy (live authority).** Gyrfalcon owns the one quantizer: its RGB888
work surface becomes RGB565 for the panel with the generated blue-noise mask,
and the same mask policy derives RGB222 for the leafOS ABI. Bayer is a
superseded matrix, not live policy. branchOS owns only the panel sink (NemaGFX
still presents RGB565; Gyrfalcon is opt-in), and it does not decode leafOS
RGB222 bytes. Authority: `site/docs/QUANTIZATION_AUTHORITY.md`.

## 3. Primitive + state op set (frozen with KDP)

| Op | Params | NemaP mapping (datasheet §24.1) |
|---|---|---|
| CLEAR | colour | framebuffer clear / full-rect |
| RECT | x, y, w, h, colour | filled rectangle |
| RECT_ROUND | + r | rasterised in software; GPU via VG later |
| CIRCLE | cx, cy, r, colour | filled circle |
| LINE | x0,y0,x1,y1, width, colour | line drawing |
| TRIANGLE | x0,y0,x1,y1,x2,y2, colour | triangle (Gouraud later) |
| GRADIENT_LINEAR | x0,y0,x1,y1, n_stops, stops | radial/conical fill hardware |
| GRADIENT_RADIAL | cx,cy,r, n_stops, stops | radial/conical fill hardware |
| TEXT | x, y, font, size, colour, utf8 | VG / TTF block |
| BLIT | x, y, w, h, res, alpha | blit + per-pixel alpha |
| CLIP / CLIP_RESET | x, y, w, h | clip registers |
| BLEND_MODE | mode | programmable blending |
| TRANSFORM / TRANSFORM_RESET | 3×3 16.16 matrix | matrix / vertex transformation |

`gfx_state_t` holds clip, blend mode, transform. All draw ops carry their
colour inline (principle 8). PATH/Bézier is reserved as a KDP extension op
(draft layout in docs/KDP.md §3.2).

## 4. Software rasteriser

- 16.16 fixed-point span generation; MVE intrinsics on M55, scalar fallback
  elsewhere. Same C source everywhere — no float, no target-specific pixels.
- Rounded rect and circle use integer midpoint algorithms; line uses the
  integer Bresenham variant; gradients step stops in 16.16.
- Triangle fill: top/base split with fixed-point edge functions (identical to
  the NemaP's own rasterisation semantics).
- Anti-aliasing is OFF in v2.0 (must be pixel-identical when it lands in v2.1;
  only added if the panel needs it).

## 5. AP510 GPU accelerator backend (`gyrfalcon_gpu_nemap`)

- Translates Gyrfalcon ops into NemaP command lists. Own command-list encoder
  and register HAL at `GPU_BASE` (`0x40090000`), IRQ 28 completion, D-cache
  clean around the framebuffer — no `nema_*` dependency.
- Text uses the NemaP VG/TTF path (Bezier tessellation/draw hardware).
- Registered as a backend; `gyrfalcon_init()` falls back to software if absent.
- Parity: every op, every fixture, pixel-identical with the software rasteriser.

## 6. WASM surface

Sketches call these host imports (v2, supersedes the v1 imports in
`src/wasm_engine.c`):

```
clear(rgba)
fill_rect(x, y, w, h, rgba)
fill_rounded_rect(x, y, w, h, r, rgba)
circle(cx, cy, r, rgba)
line(x0, y0, x1, y1, width, rgba)
triangle(x0,y0, x1,y1, x2,y2, rgba)
linear_gradient(x0,y0, x1,y1, n_stops, stops_ptr)
radial_gradient(cx,cy, r, n_stops, stops_ptr)
text(x, y, font, size, rgba, utf8_ptr, len)
blit(x, y, w, h, res, alpha)
clip(x, y, w, h) / clip_reset()
blend_mode(mode)
register_resource(res, kind, lod, w, h, fmt, bytes)
```

`rgba` stays `0xRRGGBBAA`. Guest pointers are bounds-checked with
`wasm_runtime_validate_app_addr()` before dereference (v1 rule, unchanged —
skipping it lets a sketch read arbitrary firmware memory straight onto the
wire).

## 7. Fonts (immaculate)

- `src/gyrfalcon_font.{c,h}` owns the whole pipeline: TrueType outline
  parsing, hinting, rasterisation, kerning/advance metrics.
- The glyph store (baked atlas) is produced at build time from the SAME source
  file for firmware and the desktop decoder — the repo's "no duplication" principle.
  It flows over KDP as a `GLYPH_ATLAS` resource (`res == font_id`, v1
  convention preserved); `FONT_FACE` continues to carry family/weight/flags/
  fallback.
- Immaculate means identical metrics and pixels across all four consumers, and
  the v1 re-layout-on-atlas-commit rule preserved.
- Replaces `src/kin_font.c` (the 5×7 baked face) once parity is proven.

## 8. Migration (NemaGFX removal)

**Decision (2026-08-12, not yet active in the build):** Gyrfalcon is intended
to be the renderer, but `AP510_RENDERER_GYRFALCON` is NOT defined by CMake;
`AP510_ENABLE_NEMAGFX` is ON (`CMakeLists.txt:19,606-608`) and
`src/display_service.c:9` defaults Gyrfalcon OFF. There is no A/B parity
campaign against NemaGFX: the ground truth is the committed golden PPMs, not
the vendor binary. NemaGFX is the live path and the intended rollback lever
until the first hardware confirmation. The remaining gates are real-time
(30 Hz on the M55) and panel appearance — both hardware-only.

| Phase | Content | Gate |
|---|---|---|
| P0 | Gyrfalcon layers 0–2 (core, raster, primitives) host-tested; pin-derived KDP v8 wire + conformance vectors | `make ci` green — **DONE** |
| P1 | Compositor + round mask; desktop decoder renders fixtures pixel-identically to the software rasteriser | parity runner green — **DONE** |
| P2 | Gyrfalcon is the default on-device renderer (`AP510_RENDERER_GYRFALCON=ON`); WASM surface on Gyrfalcon; sketches run unmodified | firmware builds; host suite green — **code ready, flag not enabled in the current build** |
| P2.5 | Hardware confirmation: Gyrfalcon holds 30 Hz on the real M55; panel renders the KIN scene + a sketch correctly; corner bezel black under the round mask | EVB + J-Link (outside sandbox) |
| P3 | NemaP accelerator backend; immaculate font pipeline on the VG/TTF block | software vs GPU parity on the committed golden PPMs |
| P4 | Remove NemaGFX: `nema_*` includes, `lib_nema_apollo510_nemagfx.a`, `cmake/NemaGFX.cmake`, `AP510_ENABLE_NEMAGFX` | P2.5 confirmed + `ble-hil-test` green |

Golden PPMs live in `tests/fixtures/kdp_v4/golden/`; they are committed raster
output used by the compositor host test and the parity runner.

## 9. Acceptance criteria (non-negotiable)

- Identical pixels: software rasteriser == NemaP backend == desktop decoder,
  for every fixture.
- No malloc; static arenas only.
- Frame-synchronous 30 Hz compositor (v2.0); uplink input is event-driven.
- A dropped KDP frame costs one frame, never a desync (v1 rule, extended to
  checkpoint recovery in v2).
