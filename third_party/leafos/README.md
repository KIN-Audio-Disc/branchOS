# leafos — the deterministic OS core for KIN

> A **deterministic state machine**, not an operating system in the
> scheduling sense. It owns state and pixels for one round 240×240 device
> and holds no clock, no allocator, no IO and no vendor code. Everything
> outside that is a *port*, a *provider*, or a *transport*.

Status: **implementation promoted 2026-10-20** (was `plentynights-store/packages/leafos`).
The split theory below is unchanged; the code now lives here.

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

### The wasm artefact

```bash
node scripts/build-leafos-wasm.mjs      # -> dist/leafos-core.wasm + its sha256
```

The compiler is pinned: the emscripten-bundled `wasm32-clang` (Apple clang
cannot target wasm32). `LEAFOS_WASM_CLANG` overrides the path. The build is
byte-deterministic, so the artefact's sha256 **is** the pin.

## What the consumers get

`dist/leafos-core.wasm` and `dist/leafos-core.pin.json` are the whole
cross-repo contract. The consumer (the website) keeps the artefact, keeps
the manifest, and checks the two against each other; it never builds this
repository and never holds its source.

```jsonc
// dist/leafos-core.pin.json
{
  "repo": "two1zero3/leafos",
  "tag": "v0.1.0",
  "commit": "…",
  "wasmSha256": "…",
  "toolchain": "emscripten 6.0.9 wasm32-clang",
  "exports": ["…"],
  "goldens": { "chart64": "0x…", "…": "0x…" }
}
```

## Not built yet

- **`runtime/`** — the sketch sandbox is a contract only. The sketch ABI
  (`docs/ABI.md`: `setup` / `draw(tick)` / `on_rotate` / `on_tap` /
  `on_hold`, per-tick instruction budget, LOD resources, hot swap) is
  **not implemented**; `apps/` is empty. The former local `vfx/` tier is gone:
  the CD effect (its only member) now lives in the pinned `morpho` engine, and
  `src/cd.c` is a ~50-line adapter over it.
- The header names in `include/leafos/` still carry the `leafos_core_*`
  spelling from before the promotion; the split names them
  `leafos_events.h`, `leafos_registry.h`, `leafos_cost.h`, `leafos_port.h`,
  `leafos_layer.h`, `leafos_runtime.h`. The rename is cosmetic and
  unmade — the `lk_*` API is frozen until it happens.
- `docs/OS_MODEL.md`, `docs/KERNEL.md`, `docs/ABI.md` describe the target
  contract; the implementation covers the core slice (tick, input, screens,
  layers, transitions, tokens, registry, save, PRNG, Q16, cost) and the
  wasm bridge.

## Read next

- [`docs/OS_MODEL.md`](docs/OS_MODEL.md) — layers, ownership, invariants
- [`docs/KERNEL.md`](docs/KERNEL.md) — tick pipeline, quotas, failure containment
- [`docs/ABI.md`](docs/ABI.md) — the sketch contract and the generated surface
- [`docs/ADR/0001-the-wire-is-the-interface.md`](docs/ADR/0001-the-wire-is-the-interface.md) — why there is one op model
