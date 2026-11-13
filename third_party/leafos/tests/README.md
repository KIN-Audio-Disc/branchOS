The gates are FLAT ROWS, not directories: there is no `tests/unit/`, `golden/`,
`parity/`, `determinism/`, `budget/`, `abi/` or `splits/` — those directories held
nothing but a `.gitkeep` and advertised a structure the suite never had. Each gate is
a CTest row or a `*.test.mjs` row, and `tests/README.md` (this file) names them by
what they PROVE.

# tests — the gates

Host-only, and the only reason to trust anything in this library.
`AGENTS.md` §1: **every library proves itself on the host before it touches
hardware.**

```
ctest --preset host-debug      # ASan + UBSan, the default gate
ctest --preset host-release    # goldens + parity at optimisation level
```

## The gates

| Gate | Asserts | Fails when |
|---|---|---|
| `unit/` | module contracts: tick semantics, registry, save round trip, event drain, quota | any assertion |
| `golden/` | committed frames match, byte for byte | one byte differs |
The polar-OS skeleton's gates (`docs/RADIAL_OS.md` §8) are CTest rows driven by
`tests/test_radial.c`, one `--gate` each: `radial-sectors-tile`,
`radial-selection-moves`, `radial-seam`, `radial-labels-rotated`,
`radial-frame-determinism`, `radial-budget`, and (v0.10.0)
`radial-shadow-off-golden`. The wasm half of
`radial-frame-determinism` lives in `tests/leafos-radial.test.mjs`: it builds a
**separate, unpublished** module (`leafos-radial.wasm`, zero imports) from the
same sources and compares the five frame hashes the C gate prints, because
`dist/leafos-core.wasm` is pinned and the radial renderer is not wired into
`lk_draw` yet.

The MSDF drop shadow's gates (`docs/GLYPH_RUN.md` §5) are the same shape: one
CTest row per claim — `text-shadow-offset`, `text-shadow-spread`,
`text-shadow-ramp`, `text-shadow-determinism`, `text-shadow-headroom` — plus the
wasm half of `text-shadow-determinism` in `tests/leafos.test.mjs`. The claim they
exist to protect is that shadow OFF is the PRE-shadow renderer byte for byte
(`text-shadow-offset` pins the pre-shadow golden hash, `radial-shadow-off-golden`
pins the five polar frames), because the ring's labels ride the shadow path on
every frame.

## Rules

1. **Seen to fail.** A test that has never failed is documentation. Every gate
   lands with evidence that it fails against the broken state.
2. **No silent skips.** If a required toolchain is missing: fail on CI, skip
   locally — and say which and why. A green run that quietly skipped its parity
   check is worse than a red one.
3. **Fixtures are committed** and small. Datasheets and golden frames are source.
4. **Latency and power claims are measured here or not made at all.** An
   unmeasured number is labelled relative, or absent.
