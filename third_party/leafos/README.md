# leafos — the deterministic OS core for KIN

> A **deterministic state machine**, not an operating system in the
> scheduling sense. It owns state and pixels for one round 240×240 device
> and holds no clock, no allocator, no IO and no vendor code. Everything
> outside that is a *port*, a *provider*, or a *transport*.

Status: **implementation promoted 2026-10-20** (was `plentynights-store/packages/leafos`).
The split theory below is unchanged; the code now lives here.

## Contents

- [The splits](#the-splits) — what owns what, and the dependency direction
- [Dependency rules](#dependency-rules--enforced-not-advised) — enforced, not advised
- [The pin](#the-pin) — how the renderer dependency is pinned
- [Build](#build) — the verified quickstart and host gates
- [The wasm artefact](#the-wasm-artefact) — the freestanding build
- [What the consumers get](#what-the-consumers-get) — artefact plus manifest
- [Not built yet](#not-built-yet) — honest status and `OPEN` claims
- [Read next](#read-next) — the design docs
- [Contributing](#contributing) — rules and gates

## The splits

| Split | Target | What it is | May depend on | Must never |
|---|---|---|---|---|
| `include/leafos/` | `leafos::iface` | header-only contracts: events, registry, cost, port, layer, runtime | `gyrfalcon` headers | anything with a `.c` |
| `src/` | `leafos::core` | the state machine: tick, screens, layers, channels, transitions, tokens, input, registry, save, PRNG, Q16, cost | `iface`, `gyrfalcon::prim`, the `nautilus`/`morpho` pins | vendor SDKs, `platform/`, the wire, `apps` |
| *(pinned)* | `morpho` | effects that expand to primitive ops — **the CD face is its first member**; no effect code lives in this repo any more | `gyrfalcon::prim` | core state, vendor, `platform/` |
| `apps/` | `leafos::apps` | product UI as layer/screen providers | `iface`, `core`, `morpho`, `gyrfalcon` | vendor, `platform/`, the wire |
| `runtime/` | *(contract only)* | the sketch sandbox contract: tick the guest, deliver input, quota, resource ids | nothing | any implementation — WAMR lives in `platform/` |
| `tools/` | *(host only)* | generator, golden capture, cost report | everything, read-only | being linked into firmware |
| `tests/` | *(host only)* | unit + the gates, flat: `test_*.c` and `*.test.mjs` rows (see `tests/README.md`) | everything | — |

## Dependency rules — enforced, not advised

1. **No vendor SDK inside a library.** WAMR, NemaGFX, FreeRTOS, FatFs and
   AmbiqSuite live in `platform/`, behind shims.
2. **`platform/` is a leaf.** No library includes from `platform/`.
3. **The core does not know the wire.** KDP is generated from the op table
   and consumed by `platform/`'s transport. `leafos` never encodes a frame.
4. **The core does not link `apps`.** Providers are registered at
   init through the interface table.
5. **One authority per state noun** — see `docs/OS_MODEL.md` §4.

## The pin

The renderer is **not** vendored here. `third_party/kin-engines` is a git
submodule pinned to the latest `kin-engines` **commit whose gyrfalcon gate is
green** — not to a release tag, and never floated to a branch tip: a commit is
what a green gate was measured on, a tag is a name someone chose, and a branch
tip has had nothing measured on it. The leafos commit that moves the pin
carries the pinned SHA, the gate command that proved it, and that gate's
measured result, so the pin is evidence rather than a label. The entire surface
of that dependency is the op table
(`docs/ADR/0001-the-wire-is-the-interface.md`).

```bash
git submodule update --init --recursive
```

CMake refuses to configure without it, and says so.

## Build

```bash
scripts/gate.sh --clean-first     # the enforced host gate; clean build, ctest + node suite
cmake -S . -B build && cmake --build build -j
ctest --test-dir build
```

A dev container with the host gate's toolchain is in `.devcontainer/`; its VS
Code tasks run the gate and `npm test`.

The three commands above are the underlying CMake steps of the enforced gate.
For an application, the pattern is to register layer/screen providers through
the contracts in `include/leafos/` (see [`apps/README.md`](apps/README.md) —
currently a plan, not code); for a consumer, the only inputs are the wasm and
its generated pin (see [`tests/README.md`](tests/README.md) for what each gate
row proves). No native WAMR sandbox lives in this repository.

### The wasm artefact

```bash
LEAFOS_WASM_CLANG=/path/to/wasm32-clang node scripts/build-leafos-wasm.mjs
# equivalently: node scripts/build-leafos-wasm.mjs --clang /path/to/wasm32-clang
```

The compiler comes from `--clang` or `LEAFOS_WASM_CLANG`, or from `wasm32-clang`
on PATH; there is no baked-in /opt/homebrew path. It must prove it targets
wasm32 (Apple clang cannot), and the build is byte-deterministic, so the
artefact's sha256 **is** the pin. `scripts/publish-pin.mjs` derives the pin's
`toolchain` string from the `producers` section of those bytes, not from a
constant.

`OPEN`: the v0.39.0 pin says `emscripten 6.0.9 wasm32-clang`, but no release
build log is checked in here and the shipped module's `producers` section names
`clang 24.0.0git`; that legacy string's provenance is NOT reproducible from
this tree. New pins state the compiler version actually recorded in the bytes.

## What the consumers get

`dist/leafos-core.wasm` and `dist/leafos-core.pin.json` are the whole
cross-repo contract. The consumer (the website) keeps the artefact, keeps
the manifest, and checks the two against each other; it never builds this
repository and never holds its source.

Read the shipped manifest at [`dist/leafos-core.pin.json`](dist/leafos-core.pin.json)
(tag `v0.39.0`): `wasmSha256`, `wasmBytes`, `exports`, `goldens` and the host
contract are all derived from the artefacts and the reference runner by
`scripts/publish-pin.mjs`. It carries **no `commit` field** — a consumer derives
the commit from the immutable tag with `scripts/pin-identity.mjs`. Do not copy a
hand-written pin shape; the file is generated, never authored.

## Not built yet

- **`runtime/`** — this repo owns the contract, not the native WAMR sandbox:
  the sketch ABI (`docs/ABI.md`: `setup` / `draw(tick)` / `on_rotate` / `on_tap` /
  `on_hold`, per-tick instruction budget, LOD resources, hot swap) has **no
  native WAMR implementation here**, and `apps/` holds only its README. A
  separate artefact does ship: `dist/leafos-creative.pin.json` at v0.39.0 names
  the creative guest with **34 imports** (31 `leafos`, 3 `albatross`), built by
  `scripts/build-creative-guest.mjs`. The former local `vfx/` tier is gone: the
  CD effect (its only member) now lives in the pinned `morpho` engine, and
  `src/cd.c` is a 149-line adapter over it.
- The header names in `include/leafos/` still carry the `leafos_core_*`
  spelling from before the promotion. `OPEN`: the six target names from the
  split — `leafos_events.h`, `leafos_registry.h`, `leafos_cost.h`,
  `leafos_port.h`, `leafos_layer.h`, `leafos_runtime.h` — do not exist in this
  tree; they are planned names, not headers anyone can include today. The
  headers that do exist include `leafos_core_events.h`,
  `leafos_core_registry.h` and `leafos_core.h` (the latter carries the layer
  and cost contracts). The rename is cosmetic and unmade — the `lk_*` API is
  frozen until it happens.
- `docs/OS_MODEL.md`, `docs/KERNEL.md`, `docs/ABI.md` describe the target
  contract; the implementation covers the core slice (tick, input, screens,
  layers, transitions, tokens, registry, save, PRNG, Q16, cost) and the
  wasm bridge.

## Read next

- [`docs/OS_MODEL.md`](docs/OS_MODEL.md) — layers, ownership, invariants
- [`docs/KERNEL.md`](docs/KERNEL.md) — tick pipeline, quotas, failure containment
- [`docs/ABI.md`](docs/ABI.md) — the sketch contract and the generated surface
- [`docs/ADR/0001-the-wire-is-the-interface.md`](docs/ADR/0001-the-wire-is-the-interface.md) — why there is one op model

## Contributing

The enforceable rules are `AGENTS.md` §4 (commits with explicit paths, gate
first; publishing stays with the owner) and §7 (the gate and the release).
Run both from the repository root before proposing a change:

```sh
./scripts/gate.sh --clean-first   # the enforced C gate: clean build, ctest + node suite
npm test                          # second opinion: node --test tests/*.test.mjs
```

Under §5, a claim nothing in this tree reproduces is marked `OPEN`, never
implied. This repository has **no LICENSE file**: do not invent a licence or
badges; ask the owner before adding either.
