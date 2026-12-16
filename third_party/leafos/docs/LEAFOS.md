# LeafOS — the KIN emulator (as built)

> As-built map of what runs on `/kin` today. The device emulator is a
> freestanding C core compiled to wasm; the browser is one host, not the OS.
> Machine model: [`KIN_SPEC.md`](./KIN_SPEC.md). The retired TypeScript
> simulator (kept as porting reference): [`LEAFOS_SDK.md`](./LEAFOS_SDK.md).
> Contract rows: [`STORE_CONTRACT.md`](./STORE_CONTRACT.md) §0 (`GET /kin`).
> Every claim below cites a file that exists in the tree.

## 1. What this is

LeafOS is one deterministic C core (`leafos`) plus its rasteriser
(`gyrfalcon`), built two ways: native for the CI golden/parity runners,
and `wasm32` for the browser. The core **calls Gyrfalcon directly**
(`src/draw.c`): there is no command stream and no second
interpreter. A frame is a number, reproducible from an input log.

Everything that paints the `/kin` device canvas is C in those two packages: the
TypeScript simulator that once drove the medallion is retired, and
`apps/store/src/lib/os/` and `apps/store/src/lib/cd/` are unmounted reference
(module map in [`LEAFOS_SDK.md`](./LEAFOS_SDK.md)). The only `/kin` TypeScript
that executes is the host adapter in §7.

## 2. Module map

| Path                                            | Job                                                                                               |
| ----------------------------------------------- | ------------------------------------------------------------------------------------------------- |
| `include/leafos/leafos_core.h`         | the only public core surface (+ `leafos_core_events.h`, `leafos_core_registry.h`)                 |
| `src/`                          | tick, input, prng, registry, screens, layers, transition, ease_q16, draw, save, cost, wasm_bridge |
| `src/playback.c`                | the transport state machine: `playing`, the entry step, the seek nudge, the media timeline (`src/playback.h`) |
| `host/sim_input.h`              | header-only host shim: browser + IQS7222C input maps, seam unwrap                                 |
| `tests/`                        | `scenes_core.c` + `test_core.c` — the 12-scene determinism runner                                 |
| `tools/kin-emu-core/`           | lookable dump host + `--repl` driver (`--ppm` / `--ansi` / `--repl`)                              |
| `gyrfalcon/include/leafos_gfx.h`       | the 1-bit draw API (`lk_paint`, `lk_canvas`, `gfx_stats`)                                         |
| `gyrfalcon/include/leafos_gfx_color.h` | the V1 colour API (RGB888 working buffer → RGB222 frame)                                          |
| `gyrfalcon/src/`                       | canvas, color, color_dither, paint, line, rect, disc, ring, bitmap, font_6x8, text, hash, support |
| `gyrfalcon/tests/`                     | `scenes.c`/`scenes_color.c` + `test_main.c`/`test_color.c` golden runners                         |
| `gyrfalcon/tools/kin-emu/`             | PNG/ANSI dumper for the 1-bit + colour scenes                                                     |
| `apps/store/src/lib/leafos/panelHost.ts`        | the sole wasm owner: load, fixed-tick step, input, setters/getters, blob save/load                |
| `apps/store/src/lib/leafos/panelView.ts`        | blits the work buffer at 2× + the cost overlay                                                    |
| `apps/store/src/lib/leafos/osPanel.ts`          | the device console (Machine / Tokens / Cost / State / Disc)                                       |
| `apps/store/src/routes/kin/+page.svelte`        | composition root: ring artwork, input wiring, the `panel` kernel task                             |

The module list names files, not policy owners. Output quantization belongs to
gyrfalcon's single blue-noise quantizer (`site/docs/QUANTIZATION_AUTHORITY.md`);
Bayer 4×4 is no longer live policy. leafOS keeps only the RGB888 work buffer,
the RGB222 ABI view, the frame doors and the arena.

## 3. Determinism + integer-only constraints

A frame is reproducible iff these hold; each is enforced by code or a test.

| #   | Rule                                                                                                                                              | Where                                                                  |
| --- | ------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------- |
| D1  | No wall clock inside the core. Time is the tick index; the host quantises real time to whole ticks.                                               | `src/tick.c`, `apps/store/src/lib/leafos/panelHost.ts` |
| D2  | No floating point in the core or Gyrfalcon. Geometry and animation are Q16.16. `-Werror=float-conversion` makes a float regression a build error. | `src/ease_q16.c`, `gyrfalcon/CMakeLists.txt`  |
| D3  | No allocation during a tick. `lk_init` carves one arena (`LK_CORE_ARENA_BYTES`) and never grows it.                                               | `src/tick.c`, `include/leafos/leafos_core.h`  |
| D4  | All randomness is the core-owned xorshift32 seeded at init. Never `rand()` / `Math.random()`.                                                     | `src/prng.c`                                           |
| D5  | Identical `(registry, input log, tick count)` ⇒ byte-identical framebuffer, native and wasm.                                                      | `tests/release/leafos-wasm.test.mjs` (release), `tests/leafos-text-runs.test.mjs` |
| D6  | The logical tick rate is fixed at 60 Hz (`LK_TICK_HZ`); panel refresh is a profile property, never a simulation input.                            | `include/leafos/leafos_core.h`                                |

`tests/leafos-text-runs.test.mjs` builds `leafos` and runs the native runner
twice, asserting all 14 scenes, byte-identical runs, and the transfer identity
per scene. `tests/release/leafos-wasm.test.mjs` asserts the same input log renders
byte-identically native vs wasm, and runs only at release. The committed core scene hashes are live again
(the HOME pie paints, so its hashes are the new baseline); the colour goldens
still hold.

## 4. ABI surface

The core's public surface is `include/leafos/leafos_core.h`: `lk_init`,
`lk_tick` (exactly one logical tick), `lk_save`/`lk_load`, the `lk_cost` accessor,
the frame readers (`lk_frame`, `lk_frame_mono`, `lk_frame_hash`, `lk_frame_stats`)
and the state readers. The wasm module exports a minimal subset, declared in
`include/leafos/leafos_wasm.h` and listed in
`CMakeLists.txt` (`LEAFOS_WASM_EXPORTS`): tick/input in;
framebuffer/cost/state out; the C wheel (`lk_wasm_wheel_*`) and the HOME pie's
absolute selection (`lk_wasm_radial_select`, v0.9.0) beside its grid-step input
(`lk_wasm_radial_steps`, kept for the wheel's click cadence). Those radial host
exports survive the C-page retirement: AS World owns the shipped picture, and
the wasm bridge keeps the radial host API. The glyph-run text
wire
(`lk_wasm_text_*` / `lk_wasm_atlas_bind`); colour-scene + save/load for the
parity gate. v0.7.0 adds the state readbacks the dashboard needs — token_get,
token_dither_get, menu_polar_get, motion_pos, overflow/clear, transition,
layer_visible(_get), cd_get, wheel_period/detents_cfg/reversal — all pure
integer reads (no render, no tick, no allocation). See `LEAFOS_DASH.md`.

`tests/leafos-abi.test.mjs` parses the header, the CMake export list, and the
`WasmExports` interface in `apps/store/src/lib/leafos/panelHost.ts`, then asserts
all three agree with the committed `dist/leafos-core.wasm` — a
dead-stripped symbol or a stale artifact fails there, not at runtime.
Frame size and stride, the reserved RGB222 bits, exact-level snap and this export
list stay stable until an owner-gated wire/pin change; the quantization authority
at `site/docs/QUANTIZATION_AUTHORITY.md` does not alter them.

Gyrfalcon's public API is `gyrfalcon/include/leafos_gfx.h` (1-bit:
`gfx_disc`, `gfx_ring`, `gfx_rect`, `gfx_line`, `gfx_text`, `gfx_bitmap_1bpp`,
clip stack, `lk_paint` ON/OFF/PATTERN/DITHER) and
`gyrfalcon/include/leafos_gfx_color.h` (colour: `c_rect`, `c_disc`,
`c_text`, `c_blit`, `lk_cpaint` SOLID/TEXEL/GRADIENT, `c_quantize_frame`).

## 5. Cost contract

Every tick reports its cost (`src/cost.c`, type in
`include/leafos/leafos_core.h`). The browser host displays it
(`apps/store/src/lib/leafos/panelView.ts`).

| Field            | Meaning                                                     | Source                                    |
| ---------------- | ----------------------------------------------------------- | ----------------------------------------- |
| `dirty_lines`    | panel lines changed this tick                               | `c_stats_get` / `gfx_stats_get`           |
| `panel_bytes`    | `dirty_lines × stride` (line-only flusher, KIN_SPEC §3b)    | `src/cost.c`              |
| `gfx_ops`        | draw calls this tick (both canvases summed)                 | `src/cost.c`              |
| `touched_pixels` | pixels written this tick                                    | `src/cost.c`              |
| `cycles_est`     | integer per-pixel + per-op estimate scaled by profile       | `src/cost.c`              |
| `audio_margin`   | sketch headroom before the DMA deadline (no audio path yet) | `src/cost.c`              |
| `power_est`      | **relative** score (dirty lines + playing); no bench data   | `src/cost.c`, KIN_SPEC §7 |

## 6. Build + test matrix

| Target    | Toolchain                                                                             | Command                                                                              |
| --------- | ------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------ |
| native    | cmake + clang (`gyrfalcon/CMakeLists.txt`, `CMakeLists.txt`) | `npm run build && npm test` (cmake build + `ctest`)                                             |
| `wasm32`  | the pinned wasm clang; toolchain `gyrfalcon/cmake/wasm32-toolchain.cmake`    | `npm run wasm` (`scripts/build-leafos-wasm.mjs`) → `dist/leafos-core.wasm` |
| repo gate | cmake + ctest + node test runner                                                      | `./scripts/gate.sh --clean-first` and `npm test`                                     |

`npm test` is `node --test tests/*.test.mjs` (defined in `package.json`). The
C gates above are ctest rows run by `scripts/gate.sh`, which also runs the node
suite and the generated-record checks. There is no `scripts/test.sh`, `pnpm
check` or `pnpm test` in this repo. There is no `malloc` in the core, so the
wasm module has no allocator and never grows.

## 7. What `/kin` runs today

`apps/store/src/routes/kin/+page.svelte` creates exactly one
`PanelHost` (`apps/store/src/lib/leafos/panelHost.ts`) — the sole wasm owner — and
steps it from a `panel` kernel task (`apps/store/src/lib/kernel.ts`, phase `sim`).
The host accumulates `requestAnimationFrame` time and calls `lk_wasm_tick()` a
whole number of times (capped at 5 catch-up steps/frame); wall-clock never crosses
into the core.

- **View**: `panelView.ts` blits `lk_wasm_work()` — the 240×240 RGB888
  working buffer — at 2× with smoothing off. The panel-bound RGB222 frame is
  an ABI view, not a second renderer: dithering is gyrfalcon's policy at
  `site/docs/QUANTIZATION_AUTHORITY.md`, and Bayer 4×4 is no longer live policy
  (implementation and pin propagation remain pending).
- **Input**: wheel and Touch-Ring drag both feed the host's 96-step wheel cursor
  (`WheelCursor`, mirroring `host/sim_input.h`). The ring artwork is STATIC — it
  is the PCB around the display, not a spinner. The ring is an ABSOLUTE slider
  (v0.9.0): the HOME pie's sectors are fixed in panel space, so the page maps the
  pointer angle to the sector under the finger and calls `lk_wasm_radial_select`
  on pointerdown and on every drag sample. The wheel's grid steps
  (`lk_wasm_radial_steps`) are the click CADENCE only — they are off the
  selection path, which is what makes the first tap land on the touched slice.
  The seam (0°/360°) is host-owned; the core only adds signed deltas.
- **Console**: `osPanel.ts` binds the `PanelHost`, not the sim store — Machine
  (screen request + radial HOME + input injection), Tokens (fg/bg/ac/dither),
  Cost (live telemetry), State (blob save/restore), Disc (the legacy CD console,
  mounted lazily and no longer auto-armed). It owns no timer; the page calls
  `syncReadouts()`.
- **Input defaults**: on HOME, TAP carries the sector (0 toggles the transport,
  1 requests LIBRARY) or, with `b != 0`, the pointer angle the core maps to a
  sector itself; on LIBRARY a TAP selects a crate row and enters PLAYING; on
  PLAYING every TAP is a pointer into the quadrants (top back, right next,
  bottom play/pause, left previous) around the 64 px dead zone. LONGPRESS is
  the HOLD side of the same pointer on PLAYING only (fast-forward / like /
  rewind) and elsewhere only clears the hold clock — back is the 12 o'clock
  control (`lk_screen_back`), never a gesture. `P` / `1` / `2` / `M` in the page
  map onto the transport and the screen requests. Hold timing is counted in
  ticks (`LK_EV_TICK_HOLD`), matching `lk_iqs_hold`.
- **The transport** is four facts and no enum — the `playing` byte, the queue
  cursor, the media timeline (duration + position, from which the seek follows)
  and the scrub window — owned by `src/playback.c`; `src/input.c` only routes a
  gesture to one of its verbs. NEXT/PREV step the queue cursor and step the
  RELEASE when the cursor cannot move; a FF/REWIND hold nudges the seek and arms
  the scrub window; `lk_media_set` is the element's clock coming in and
  `lk_wasm_seek` the tab's normalised position going out. There is no ENDED
  state: nothing in the core advances on position reaching duration, so a host
  that plays a track to its end leaves the cursor parked until a gesture moves
  it.

The HOME pie menu and the rotation/tap/long-press meanings are **live**; the
other three layer bodies still paint nothing (§9).

## 8. Slices — what is built

| Slice   | Content                                                                                         | Status                                                                                                                            |
| ------- | ----------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------- |
| **S1**  | Gyrfalcon 1-bit canvas + native golden frames                                                   | `BUILT` — `gyrfalcon/src/`, `gyrfalcon/tests/`                                                                  |
| **S1b** | colour paint + working-buffer → RGB222 quantisation                                             | `BUILT` — `gyrfalcon/src/color.c`, `src/color_dither.c`, `tests/scenes_color.c` + `test_color.c`                         |
| **S2**  | `leafos` tick / registry / screens / transitions / fixed-point easing / input queue / save-load | `BUILT` — `src/`, `host/sim_input.h`, 12-scene runner (`tests/scenes_core.c`)                     |
| **S3**  | wasm32 build + `/kin` panel mode (core frame + cost overlay)                                    | `BUILT` — `src/wasm_bridge.c`, `apps/store/src/lib/leafos/`, `dist/leafos-core.wasm`                 |
| **S4**  | port the route sims into the core; Tweakpane drives core fields                                 | `PARTIAL` — Tweakpane→core is built (`apps/store/src/lib/leafos/osPanel.ts`); the HOME pie and ROTATE/TAP/LONGPRESS are live; the gfx/text/ind layers and SWIPE remain stubs (§9) |

## 9. Not built

Claims that were aspirational, kept here so they are not mistaken for code:

- **The retired draw layers** (`src/layers.c`): in the C composition
  `lk_layer_menu` was LIVE (the HOME pie and the LIBRARY crate ring);
  `lk_layer_gfx` drew the PLAYING quadrant face (the CD ground plus the token
  delineation and the 64 px centre medallion — the screen gate kept it off
  HOME/LIBRARY); `lk_layer_text`
  was a stub and `lk_layer_ind` was the always-on status band (clock,
  play-state, volume/seek arcs, battery, refusal/hint lines) — each kept its
  visibility check and a documented contract. None of these names a live draw
  layer now; the wasm radial exports remain.
- **Gesture meanings** (`src/input.c`): ROTATE/WHEEL_POS, TAP and LONGPRESS are
  live (the pie, transport and HOME return); SWIPE is still a documented stub.
- **The HAL ports** (`port_panel_flush`, `port_audio_push`, `port_input_poll`,
  `port_ticks`) — no such module exists in the tree.
- **Noctilio audio, power coefficients, the device cross-compile, and
  record/replay from device traces** — none exist; `audio_margin` and `power_est`
  are sketches (KIN_SPEC §7/§9).
- **KDP / BLE display transport** — nothing in the tree.
- **The diffraction disc** (`apps/store/src/lib/cd/cdShader.ts`, Stam 1999) — a
  host-side showcase, unmounted; it never enters the core or Gyrfalcon.
- **Temporal (8-level) grayscale** — not built; the pinned mono path has only
  its legacy spatial Bayer writer, and Bayer is no longer live policy
  (`site/docs/QUANTIZATION_AUTHORITY.md`).
</content>

</invoke>
