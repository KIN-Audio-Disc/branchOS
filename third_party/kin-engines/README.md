# kin-engines — KIN device engines

> The renderer, the KDP protocol and the HID/audio models for the KIN device.
> **This repository owns the op table** — the single source of truth for the
> primitive vocabulary that every consumer (firmware, browser emulator, desktop
> mirror, iOS mirror, host tests) draws with. Since KDP v0.0.1 that authority
> lives in `kdp/ops/ops.json`; gyrfalcon's copy is a gated mirror.

Status: **live** — ten gated engines (kdp, gyrfalcon, noctilio, nautilus,
pica, weaver, morpho, arachnid, sepia, catalog); luscinia remains a specification.
Arachnid's logging core is implemented and host-gated; its other seven legs
remain reserved. Gyrfalcon was promoted on 2026-10-20 from
`plentynights-store/packages/gyrfalcon`.

## What is in here

| Folder | Animal | Role | Status |
|---|---|---|---|
| `kdp/` | kingfisher → protocol | KDP v0.0.1: op table authority, frame writer/decoder, generated wire artefacts and the compatibility mirror generator | live |
| `gyrfalcon/` | falcon eyes → graphics | 240×240 RGB222 colour rasteriser + the op stream that writes and executes it (`gyrfalcon_ops.h`); `gyrfalcon/ops/` is the gated mirror of the KDP authority | live |
| `nautilus/` | spiral shell → touch wheel | input, animation and HID: 96-grid cursor, ring decode, slider front-end with detent quantisation + reversal hysteresis + velocity (`nt_wheel`, runtime detent counts), polar menu, tap/long-press/drag/flick gestures (flick disabled pending an owner threshold); animation/HID to come | live |
| `noctilio/` | bats → sound | audio DSP (scalar/sse/neon/mve backends) | live |
| `arachnid/` | eight legs → eight debug subsystems | debug, logging and statistics engine | logging core landed (host-gated); other seven legs reserved |
| `luscinia/` | nightingale → song | synthesizer: oscillators, envelopes, voice allocation, per-voice filter | **reserved (spec only)** |
| `sepia/` | cuttlefish ink → text | font engine: host-side baker (TTF/OTF → MSDF atlas + metric ABI) and the integer MSDF runtime (lookup, validation, sampling, coverage rows, glyph/shadow passes) | **live** (host-gated); no parser on device |
| `pica/` | magpie → catalog | catalog/art format and pack tooling: authoritative `CATALOG.md`, ingest, art decode and byte-identity fixtures | live |
| `catalog/` | release/song → canonical model | `kin-release-song/1` authority: schema, dependency-free validator, golden fixture; Pica v2 is only a projection | live (host-gated) |
| `weaver/` | loom → queue | playback queue and save-image format; consumes pica's catalog format, never re-parses it | live |
| `morpho/` | butterfly → effects | CD effect model with a versioned public dependency on gyrfalcon | live |

`kdp/ops/ops.json` is the op-table **spec**: the wire vocabulary the mirror
implements. Edit it, then run `python3 kdp/tools/genops/genops.py` to regenerate
the committed artefacts (`kdp/ops/generated/**`) and `--check` to verify they
agree. `gyrfalcon/ops/*` is a byte-identical compatibility mirror written by
the same generator with `--mirror`; its `genops.py` forwards here, and both
`--check` commands gate the same authority. KDP's framing and its two walks
(CLOSED core and generated-length extensions selected by `flags` bit 0) are in
[`kdp/README.md`](kdp/README.md) and [docs/OPS_STREAM.md](docs/OPS_STREAM.md).
The renderer has two surfaces: the C API in
`include/gyrfalcon_color.h`, and the op stream in `include/gyrfalcon_ops.h`
(writer + executor, generated from the same table).

> **Decision (2026-10-21).** The table and the C API are two different
> contracts, and the library implements only the second. The codec that
> dispatched the table (`ops/ops_codec.c`, 714 lines) was deleted because 15 of
> its 16 declared engine symbols never existed; keeping a serialiser for a model
> the renderer does not have was pure liability. A consumer that reads the wire
> decodes it in its own layer, exactly as the mirror does. The rule below still
> holds for the *wire*; it no longer claims the renderer's internals.
>
> **Amended (2026-11-02).** The second surface is back, under the conditions
> that made deleting it right: every op's bytes and every op's `engine` symbol
> are now generated-and-checked against the table, and the executor classifies
> every opcode so nothing is skipped silently. Ops-out — a producer emits ops,
> one native rasteriser draws them, the same bytes are the mirror wire — is
> [docs/OPS_STREAM.md](docs/OPS_STREAM.md), which also records what the
> executor refuses to fake and why. The 2026-10-21 rule survives as the reason
> there is no *undeclared* op, not as a rule against the stream.


## The pin contract

This repository is a **leaf**: it knows nothing about leafOS, the wire
transport, the platform, or any consumer. `leafos` pins this repository at
a commit — normally the one a `gyrfalcon-v*` tag names, otherwise a commit whose
gate was measured green, named in the pin together with that measurement; the
wire authority of that dependency is the op table; the generated ops-out stream is the second surface derived from it.

```
kin-engines   (kdp · gyrfalcon · nautilus · noctilio · arachnid)
     ▲ pinned
   leafos      (deterministic core, ports, SDK)
     ▲ pinned
ap510dl-template  ·  plentynights   (device  ·  website/emulator)
```

Rules, from `docs/REPO_TOPOLOGY.md`:

1. **No back-reference.** No artefact here may name `leafos`.
2. **Generated or it did not happen.** The op surface and the wire exist
   only as generated artefacts, verified by regeneration.
3. **Pins, not branches.** A consumer pins a **commit**: normally a release
   tag's commit, otherwise a commit whose gate was measured green. A branch
   pointer is not a version, and neither is `HEAD`. The rule is against
   *floating*, not against untagged shas — a sha is the strongest
   anti-floating statement available, because a tag can be re-pointed and a sha
   cannot.
4. **The op table is the only cross-repo API.** If two repos need to agree
   about something else, it is either a port (leafOS's problem) or it
   belongs in the platform.

## gyrfalcon — the colour engine, and what is still open

`gyrfalcon/` arrived from `plentynights-store/packages/gyrfalcon` carrying two
half-engines: a 1-bit mono rasteriser and a 240×240 colour path. **The mono path
was retired on 2026-10-21**; the colour path is the engine (RGB888 working
buffer, integer source-over, one RGB222 pack per frame with Bayer 4×4 ordered
dither, BAM16 trig, dirty-line cost instrumentation). The mono path's verbs were
ported rather than dropped: line, rect outline, ring/arc, stipple paint and raw
pixel access now exist in colour.

`docs/GYRFALCON_COLOUR_REFACTOR.md` records the six-lens audit, the module map
and the phased plan.

**OPEN — the four-layer upstream engine.** The upstream Apollo template carries
a second, independent renderer (`gyrfalcon_{core,raster,prim,compositor}`,
whose ops *are* the KDP v2 wire, 1:1). It still has zero shared symbols with the
engine here. The colour-only merge narrows the comparison — there is no longer a
mono renderer to reconcile — but the semantic comparison is still owed: if the
two rasterisers disagree on a single bit, adopting upstream invalidates this
engine's goldens.

## Build

From the repository root, one command configures, builds and tests every engine
in its own build tree (a gate runner, not a superbuild — see
[`docs/CI.md`](docs/CI.md) §2):

```bash
cmake --preset host-debug && cmake --build --preset host-debug && ctest --preset host-debug
```

A dev container with the same CMake/Ninja/clang toolchain is in `.devcontainer/`;
its VS Code tasks run the three commands above.

An engine on its own, with its own presets:

```bash
cd gyrfalcon
cmake --preset host-debug                  # ASan + UBSan
cmake --build build/host-debug
ctest --preset host-debug                  # colour-goldens
```

`gyrfalcon/CMakePresets.json` also carries `host-release`. The wasm32 module
build is object-only:

```bash
cmake -S gyrfalcon -B gyrfalcon/build/wasm \
  -DCMAKE_TOOLCHAIN_FILE=cmake/wasm32-toolchain.cmake -DGYRFALCON_WASM=ON \
  -DCMAKE_C_COMPILER=/opt/homebrew/bin/wasm32-clang
```

`noctilio/` builds with its own presets (`cmake --preset host-debug`, plus
`host-sse`). `nautilus/` carries `CMakePresets.json` with `host-base`,
`host-debug` and `host-release`:

```bash
cd nautilus
cmake --preset host-debug   && cmake --build --preset host-debug   && ctest --preset host-debug
cmake --preset host-release && cmake --build --preset host-release && ctest --preset host-release
```

Every engine registers its CTest suite behind an option named after itself
(`GYRFALCON_BUILD_TESTS`, `PICA_BUILD_TESTS`, `WEAVER_BUILD_TESTS`,
`NAUTILUS_BUILD_TESTS`, `MORPHO_BUILD_TESTS`, `NOCTILIO_BUILD_TESTS`),
default `ON`. A cross configure passes
`-D<ENGINE>_BUILD_TESTS=OFF` and gets the library without the hosted test,
bench and preview binaries it could not link. The convention, the flags and the
per-engine entry counts are in [`docs/TEST_SUITES.md`](docs/TEST_SUITES.md) —
one page, not a paragraph in each `CMakeLists.txt`.

## History

This repository was `KIN-v2` until 2026-10-20, when the `leafos` library
left for its own repository and this tree became `kin-engines`. The root
`package.json` and `tests/` that came with it were the old mono golden harness
and were removed on 2026-10-21, when gyrfalcon became CTest-only. See
`docs/REPO_TOPOLOGY.md` §4 for what each location became.
