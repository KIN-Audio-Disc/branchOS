# kin-motion

**kin-motion is where KIN works out what a finger did:** how far a wheel turned, which
way a ring was twisted, and how fast a list should glide afterwards. It turns touch
samples into small, predictable numbers that a UI can draw.

It is for the person tuning how a device *feels*, and for the engineer who needs that
feel to be the same on every run and every machine.

## What you can do with it

- **Decode input.** The single engine, [nautilus](nautilus/README.md), supplies a
  96-grid wheel cursor, a slider front-end (absolute position to detent steps), a
  4-channel fang-ring angle decode and a polar menu in both float and integer (BAM16, no
  libm) representations.
- **Tune scrolling.** A velocity ladder with doubling gears, ¾ hysteresis, carry, index
  mode and click cadence stages how far content moves for a given finger speed. Its
  thresholds are provisional and unmeasured — they are a tuning surface, not a claim
  about feel.
- **Animate deterministically.** Q16 and BAM16 samplers, a bounded tween registry and a
  closed-form spring advance state on an explicit tick, with no heap, no hidden globals
  and no wall-clock read.
- **Test it on the host.** The CTest suite mirrors the web tuning rig, so two runs with
  the same tick sequence produce the same state.

## How it fits the KIN family

[leafOS](../leafOS) turns these states into screens and pixels; [branchOS](../branchOS)
runs them on the Apollo510D Lite; [kin-graphics](../kin-graphics) renders the resulting
positions. Sound lives in [kin-audio](../kin-audio), connectivity in
[kin-wireless](../kin-wireless), and diagnostics in [kin-system](../kin-system).

## Quick start

Requires CMake 3.24 or newer and Ninja. From the repository root:

```sh
cmake --preset host-debug
cmake --build --preset host-debug
ctest --preset host-tests --output-on-failure --no-tests=error
```

## Repository map and design rules

- `nautilus/include/nautilus/` — the public headers (cursor, wheel, scroll, ring,
  polar, polar_i, motion).
- `nautilus/src/` — C11 implementations with no heap.
- `nautilus/tests/` — the CTest suite mirroring the web tuning rig.
- `nautilus/docs/NAUTILUS_ARCHITECTURE.md` — the architecture record, including
  the older float position noted below.

The non-negotiables are deliberate: deterministic per tick with an explicit delta,
caller-owned state with no hidden globals, modular seams between touch decode, menus
and animation, integer maths except where an exception is recorded, and no vendor SDK
code in the engine. That is why a change here is tested on the host before it can
affect a device.

## Proof

The same triple is the family root gate in
[.github/workflows/gates.yml](.github/workflows/gates.yml). The root is not a
superbuild: [CMakeLists.txt](CMakeLists.txt) configures, builds and tests `nautilus` in
its own CMake root and build tree. `--no-tests=error` prevents an empty suite from
passing. The gate proves host behaviour and determinism; it does not claim a touch
controller is wired or calibrated on a board.

## Scope and open decisions

Honest status from [nautilus/README.md](nautilus/README.md): timeline animation and HID
event mapping are **not implemented**; gestures are owned by leafOS page declarations
and Kestrel hit resolution, not by this C library; the slider is shipped inert until the
owner supplies the sensor's Slider Resolution. There is also an unresolved float
question for ring decode — `AGENTS.md` names integer-only surfaces while
[docs/NAUTILUS_ARCHITECTURE.md](nautilus/docs/NAUTILUS_ARCHITECTURE.md) records an older
"float is fine" position and the code uses float maths. This README does not settle that
contradiction.

Migrated from `kin-engines` at commit `34a44cdd51ae10f39dd3c4fbb1e5a448641e6a25`
(`34a44cdd`), per `KIN-AGENTS/docs/ADR/0003-family-repos.md`. Consumer pins are updated
separately by their owners; this repository does not rewrite them.

## Licence

AGPL-3.0 for original code — see [LICENSE](LICENSE) and [NOTICE](NOTICE). Third-party
and vendored components, if any, keep their own terms.
