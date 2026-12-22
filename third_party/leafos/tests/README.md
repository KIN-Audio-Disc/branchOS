The suite is FLAT ROWS, not directories: there is no `tests/unit/`, `golden/`,
`parity/`, `determinism/`, `budget/`, `abi/` or `splits/` — those directories held
nothing but a `.gitkeep` and advertised a structure the suite never had. The
deliberate exceptions are the release/artefact lanes in `tests/release/` and
`tests/artifact/`: `npm test` runs `tests/*.test.mjs` only, so the release lane
invokes `tests/release/leafos-wasm.test.mjs`,
`tests/release/release-parity.test.mjs` and
`tests/artifact/leafos-wasm.test.mjs` explicitly. Run the flat rows with
`./scripts/gate.sh --clean-first` (the enforced gate) and `npm test` (the second
opinion). There is no `pnpm test`, `pnpm check` or `scripts/test.sh` here.
Each gate is a CTest row or a `*.test.mjs` row, named below by what it PROVES.

## C harness census (Phase 4, AS cutover)

The product C core and its CTest binaries were retired: no file under `tests/`
is compiled by the gate any more. Of the 45 tracked `tests/*.c` / `*.h` files,
24 had neither a live reader nor a document citing them and were deleted.
`tests/single-writer-map.json` and `tests/single-writer-ignore.json` were
orphaned by the AS single-writer rewrite (the gate now derives the fields from
`src/world_author.ts`) and were deleted too. The 21 that remain have a named
claimant and are KEPT, not revived:

- `tests/scenes_expect.c` — the one committed frame table, read live by
  `tests/expect_table.mjs`; `tests/scenes_expect.h` is its field contract and is
  cited by `docs/SCREEN.md`. Do not delete either.
- `tests/harness.h`, `tests/core_fixture.h`, `tests/scenes_core.h` — included by
  the retained C files below; their headers document the old harness layout.
- `tests/fixtures/albatross_binding.c`, `.h` and `albatross_as_host.c` — cited
  by `docs/ALBATROSS_BINDING.md` as the native snapshot adapter the AS proofs
  replay into.
- `tests/test_audio_desc.c`, `test_browse.c`, `test_browse_reach.c`,
  `test_core.c`, `test_liked_unify.c`, `test_pack_bind.c`,
  `test_screens_lists.c`, `test_text_raster.c`, `test_text_stroke.c`,
  `test_text_wire.c`, `test_transport_wire.c`, `test_user_image.c`,
  `test_weaver_queue.c` — cited by `docs/` as the historical evidence for the
  claims the AS World now owns. `tests/leafos-doc-refs.test.mjs` resolves those
  citations, so deleting one without purging its docs is a red gate.

A new proof must have a LIVE subject (a `*.test.mjs` row or a pinned CTest row);
none of these retained files is a gate input except `tests/scenes_expect.c`.

# tests — the gates

Host-only, and the only reason to trust anything in this library.
`AGENTS.md` §1: **every library proves itself on the host before it touches
hardware.**

```sh
./scripts/gate.sh --clean-first   # the enforced gate: clean build, ctest + node suite
npm test                          # second opinion: node --test tests/*.test.mjs

# the real CMake commands the gate runs (not preset invocations)
cmake -S . -B build -DLEAFOS_BUILD_TESTS=ON -DLEAFOS_CORE_WASM=OFF
cmake --build build --clean-first -j
ctest --test-dir build --output-on-failure
```

`CMakePresets.json` defines `host-debug` and `host-release`, but the enforced
gate does not run `ctest --preset ...`; a preset invocation is not the gate.

## The gates

| Gate | Asserts | Fails when |
|---|---|---|
| ctest module rows (`core-gate`, `math-gate`, `state-gate`, …) | module contracts: tick semantics, registry, save round trip, event drain, quota | any assertion |
| ctest `golden-frames-core` | committed frames match, byte for byte | one byte differs |
| `npm test` (`tests/*.test.mjs`) | generated records, pins, ABI and host contracts | any assertion |
The polar-OS skeleton's gates (`docs/RADIAL_OS.md` §8) were CTest rows driven
by the retired `tests/test_radial.c`, one `--gate` each: `radial-sectors-tile`,
`radial-selection-moves`, `radial-seam`, `radial-labels-rotated`,
`radial-frame-determinism`, `radial-budget`, and (v0.10.0)
`radial-shadow-off-golden`. There is no wasm half of
`radial-frame-determinism`: the separate, unpublished `leafos-radial.wasm`
module and its four node-side rows were removed earlier. The release-only
determinism gate (`tests/release/leafos-wasm.test.mjs`) replays ONE committed op
segment through the PUBLISHED module — twice on one core and once on a fresh one
— and a deliberately perturbed segment whose frame must differ. It compares that
op segment against ITSELF. Native-vs-wasm parity is not retired in general:
that file's header names the live `text-raster-determinism` and
`text-run-parity` rows. Only the retired radial/C-page frames have no native
half now (`src/draw.c` keeps the quantise, and `frame_proof.c` is gone).

The MSDF drop shadow's gates (`docs/GLYPH_RUN.md` §5) are the same shape: one
CTest row per claim — `text-shadow-offset`, `text-shadow-spread`,
`text-shadow-ramp`, `text-shadow-determinism`, `text-shadow-headroom` — plus the
wasm half of `text-shadow-determinism` in `tests/leafos-text-raster.test.mjs`. The claim they
exist to protect is that shadow OFF is the PRE-shadow renderer byte for byte
(`text-shadow-offset` pins the pre-shadow golden hash; the retired
`radial-shadow-off-golden` gate pinned the five C-renderer polar frames), because
the retired ring's labels rode the shadow path on every frame.

## Retired gates

The `radial-*` rows (`radial-sectors-tile`, `radial-selection-moves`,
`radial-select-absolute`, `radial-cover-hub`, `radial-seam`,
`radial-labels-rotated`, `radial-frame-determinism`, `radial-budget`,
`radial-scroll-*`, `radial-shadow-off-golden`) plus `status-band-hint`,
`status-band-label-pin` and `kestrel-agree` were retired with the C-page layer:
they pinned its ring, shadow, band-label and kestrel-agreement pictures. The wasm
bridge keeps the radial host API, so no radial export was removed.

`leafos-transport-time-row.test.mjs` is gone with the C screen pages it read:
`src/screens/layout.c` and `src/screens/playing/page.c` no longer exist, so the
test could only fail on `ENOENT`. Its claim — one UNKNOWN time string, owned by
the status band, with no second PLAYING row — is now a fact of the live World
path, not a source-text inspection. No pixel golden or committed fixture was
re-baselined by this retirement.

`leafos-runner-baseline.test.mjs` and its two stdout fixtures are also gone. They
pinned the exact transcript — including `CHECK FAILED` lines from retired C
screens — of a runner over scenes the AS cutover deleted. Its real claim,
determinism over the same inputs, survives in the replay-determinism row; the
exact old transcript is not a contract. No fixture hash was refreshed.

The pixel-only halves of `wasm cover`, `wasm liked` and `wasm pack` were removed
from `tests/leafos.test.mjs` (now `tests/leafos-cover.test.mjs`, `tests/leafos-liked.test.mjs`, `tests/leafos-pack.test.mjs`): hub texel, like-pip ink and BROWSE placeholder
frame hashes all described the retired C composition. Heap-base safety, bind
refusals, bitset/readback agreement, bounded pack reads and enumerated releases
are still asserted. No frame hash was re-baselined.

The `text-playing` property row and its `textAnalyseDiff` helper are gone: they
partitioned a bound-vs-unbound diff into annulus, hub and deleted time-tab ink
for the retired C PLAYING layout. The design pin rows for bound PLAYING/PAUSED
remain, switched by `LEAFOS_DESIGN_GOLDENS`; no pixel pin was refreshed.

The two `leafos.test.mjs` native-runner rows (`emits all scenes` and `D5`) are
retired: their runner still exits 1 on ten self-checks over deleted PLAYING text,
and scene/rim properties pinned the retired C composition. The clean-scene and
determinism claims survive in `tests/release/leafos-wasm.test.mjs`, which replays
one committed op segment through the published module and requires the same
frame twice, plus a perturbed segment that must move it — a comparison with
teeth, over a subject that still renders. No committed
stdout fixture was re-baselined.

The `transport-wire` CTest row keeps its wire and media-fact assertions; its
65-degree band-arc pixel scan and whole-frame tab comparison were removed as
retired C PLAYING layout. `tests/test_transport_wire.c` now checks the UNKNOWN
media sentinel directly. No frame was re-baselined.

Four CTest rows/checks were retired with the C compositions they measured:
`status-band-clock` (band/hub digit ink), `status-band-placement`
(band/disc/row disjointness), `pack-tiles` (side-sliver signatures and the
source-text adoption check), and the C PLAYING quadrant/flip pixel checks inside
`core-gate`. `core-gate` keeps its pack, wheel, transport and determinism rows;
transport-wire now checks the UNKNOWN media sentinel directly. No committed
frame or signature was refreshed.

Three `leafos-sketch-export.test.mjs` rows are retired: they decoded a C HOME
sketch segment, watched its tear sequence and replayed it twice. The shipped
core no longer emits a C sketch segment; the last-inch claim now belongs to
`leafos-replay-export.test.mjs`, which drives live AS ops through the replay
door. The export-presence and decoder-table rows stay. No op list was
re-baselined.

## Rules

1. **Seen to fail.** A test that has never failed is documentation. Every gate
   lands with evidence that it fails against the broken state.
2. **No silent skips.** `scripts/gate.sh` has no skip path: a missing toolchain,
   submodule or generated record fails the gate on CI **and** locally. In
   enforced mode any skipped golden fails; `LEAFOS_DESIGN_GOLDENS=1` is the
   explicit opt-in that prints the skip count, and `LEAFOS_RELEASE_GATE=1`
   refuses every skip. A green run that quietly skipped a parity check is
   worse than a red one.
3. **Fixtures are committed** and small. Datasheets and golden frames are source.
4. **Latency and power claims are measured here or not made at all.** An
   unmeasured number is labelled relative, or absent.
