# leafOS — the OS model

Authoritative for: the layers, who owns which state, the invariants, and the
reasoning behind the splits. If code and this document disagree, the document is
wrong and gets fixed in the same change — never silently.

## 1. The thesis

The device is defined by its **wire**, not by an OS. The primitive and state ops
of the renderer *are* the KDP v2 wire ops (`gyrfalcon/docs/GYRFALCON.md`), so
firmware, browser, desktop, iOS and the test harness are all consumers of one op
stream, and the sketch is the only sandboxed thing. Everything else is a port.

## 2. Layers, and what each may not know

```
sketch (wasm, sandboxed, quota'd)        ← the only untrusted code
    │ imports = op table (generated)      ▲ exports = setup/draw/on_*
leafos::core   pure integer state machine ← no clock, no heap, no IO, no vendor
    │ calls primitive ops, never emits commands
morpho (pin)   effects that expand to ops
    │
gyrfalcon      core → raster → prim → compositor   ONE engine, software reference
    │ ports
platform/      ticks · panel flush · input · audio · art · trace · mirror
               (FreeRTOS, WAMR, NemaGFX, FatFs, AmbiqSuite all live here)
```

| Layer | Owns | Must not know |
|---|---|---|
| `leafos::core` | tick, registry, screens, layers, channels, transitions, tokens, presets, motion/look, input queue, cost | pixels, the wire, vendor SDKs, wall-clock time, heap, `platform/` |
| `morpho` (pinned) | effects expressed as ops — the CD face is its first member | core state, the wire, vendor SDKs |
| `leafos::apps` | layer bodies and screen definitions | vendor SDKs, the wire, `platform/` |
| `gyrfalcon` | the op model, rasterisation, compositor, round mask, the single blue-noise quantizer policy (`site/docs/QUANTIZATION_AUTHORITY.md`) | OS state, the panel bus, `platform/` |
| `leafos` | the RGB888 work buffer, the RGB222 ABI view, frame doors and arena | dithering algorithm, panel conversion |
| `nautilus` | touch HID models: 96-grid cursor, ring decode, detent | OS state, pixels |
| `platform/` | time sources, panel, input device, audio, art store, transport | OS semantics |
| `noctilio` | audio DSP | everything graphical |

There is no per-port dither choice: Bayer 4×4 is no longer live policy, and
the wire `dither` field stays frozen until an owner-gated wire change. The
authority document decides the quantizer; implementation and pin propagation
are still pending, so none of the frame size, stride or ABI rows change here.

## 3. Invariants

| | Invariant | Why |
|---|---|---|
| I1 | Same `(registry, input log, tick count)` ⇒ byte-identical framebuffer, on every target | makes replay the debugger |
| I2 | No allocation after init — one arena, never grown | bounded RAM, no fragmentation, no failure path mid-frame |
| I3 | No wall clock inside the core. Time **is** the tick | determinism; ports own real time |
| I4 | Integer only in the pipeline. No float in core, vfx, gyrfalcon or the wire | cross-target identity, and the GPU is fixed point too |
| I5 | Every queue and buffer is bounded, and overflow is a **sticky readable flag** | silent truncation reads as success |
| I6 | One writer per state noun | the alternative is a lying badge |
| I7 | No unit can starve another; per-tick work is bounded | a guest must not wedge the device |
| I8 | Failure is contained and reported, and never repeated | trap once, fall back, keep serving |

I5 is the template for the rest: **bounded · sticky · observable**.

## 4. One authority per noun

The failure this rule exists to prevent: seven nouns with two writers each, no
mapping and no test — screens, layers, tokens, pause, polar mode, clocks, save.
Each of those had a device truth *and* a host copy that drifted.

| Noun | Authority | Mirror (read-only, named) |
|---|---|---|
| screens | core registry | host console |
| layers, channels, transitions | core registry | host console |
| design tokens | core registry | host console |
| transport status, pair, refusal | **leafOS** transport machine (`src/sound/transport.ts`), published in `state_host` ids 70..72,79 | shell mirrors `worldAuthored` verbatim; host badge reads state_host |
| queue order, cursor, repeat, context | **leafOS** queue machine (`src/sound/queue.ts`), published in `state_host` ids 75..78 | shell mirrors `worldAuthored` verbatim; host executes the audible move |
| audible position/duration, audio asset, codec/bits/channels/rate | **host** audible player, as `state_host` host-fact ids 73,74,80..84 | read-only in leafOS `World` getters; never decided or encoded by leafOS |
| playing view mode, scrub window, progress latch | **leafOS** playing-view machine (`src/sound/playing-view.ts`) | page draws from it; host supplies the sampled seconds |
| page layout geometry, polar regions, hit regions | **leafOS** UI framework (`src/ui/layout.ts`, `src/ui/polar.ts`, `src/ui/hit.ts`); one `PolarRegion`/`HitRegion` written by layout, read by paint and hit | `docs/UI_FRAMEWORK.md`; pages build static view specs once at init |
| legacy `state_core` media fields (`playing`, `media_pos`, `media_dur`, `seek`, `scrub`, `volume`, `queue_index`, `queue_count`, `repeat`) | frozen pinned core projection | NOT the page read path; pages read `state_host` 70..79 |
| polar menu mode | core flag (state); `nautilus` owns the detent model | host console |
| time | core tick index | ports quantise real time → ticks |
| device save state | core `LK01` blob | host preference store is a **different noun**, named differently |
| art and resources | `platform/` art store | core holds ids only |
| cost and power | core computes | host displays; never recomputes |

A mirror may not write. A second writer is a design defect, not a convenience.

Shape A (owner decision 2026-12-22, `docs/STATE.md`): leafOS owns the transport
and queue **logic** in pure AssemblyScript; the host owns the audible player,
decoding and audio facts. The shell mirrors the leafOS-authored values into
the extended `state_host` lane verbatim and never decides them.

## 5. The generated surface — the split that prevents drift

One machine-readable op table (owned by `gyrfalcon`) generates, in CI:

- the primitive header the core calls,
- the sketch's wasm imports,
- the KDP encoder/decoder,
- host bindings for the browser/desktop/iOS consumers,
- the ABI tables in this repo's docs and the ABI gate.

Committed artefacts are verified by regeneration in CI, so "the header says one
thing and the wire does another" is impossible rather than merely forbidden. The
6-vs-17-symbol drift class dies here.

## 6. Why these splits and not others

- **core / apps as separate targets**, not directories: the linker then
  enforces what a diagram would only request. `apps` is optional on a smaller
  tier; the core must build without it. The effects tier is not a directory in
  this repo at all — it is the pinned `morpho` engine, so the same enforcement
  happens at the pin instead of at a subdirectory.
- **contracts in `include/leafos/`** so `platform/` can implement `port.h` and
  `runtime.h` without reaching into core internals.
- **`runtime/` is a contract, not a component**: WAMR is vendor code, so the
  sandbox implementation lives in `platform/`, and leafOS only says what a guest
  is allowed to be.
- **`tools/` and `tests/` are host-only** and never linked into firmware.
- **no geometry in leafOS**: ring math is `nautilus`, drawing is `gyrfalcon`.

## 7. Open

Recorded so nobody assumes settled:

- **Ring model**: hardware wheel vs host-unwrapped slider. The IQS7222C slider UI
  documents a wheel-enable option; the model change is an owner decision and it
  changes the input contract, not just the driver.
- **Panel tier**: 1-bit, RGB222, or both — decides whether dithering and the
  colour working buffer are always-on.
- **Power coefficients**: every row of the power table is still unmeasured;
  `power_est` stays *relative* and labelled as such until they exist.
- **GPU admission**: which ops the NemaP backend may take over. The software
  span generator is the reference; a backend is admitted only where golden
  fixtures prove identical pixels.
