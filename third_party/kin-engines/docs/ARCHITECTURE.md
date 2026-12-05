# KIN-v2 architecture

**Topology decided 2026-10-16 — two libraries repositories plus two consumers.
See [`REPO_TOPOLOGY.md`](REPO_TOPOLOGY.md).** This directory becomes
`kin-engines`; `leafos/` moves out to its own repository; the website
(`WEBSITE/`) consumes both as pinned artefacts and holds **no** library source —
never the reverse. A library file appearing in a consumer is a defect, not a
convenience; that is exactly how the website came to own the only real
implementation of leafOS while this tree stayed empty.

Until the split lands, this tree is still where the libraries are described.

## Libraries

- `leafos/` — deterministic OS core (tick/input/screens/layers). **Moves to the
  `leafos` repository**; the target layout is already written down
  (`leafos/README.md`, `leafos/docs/OS_MODEL.md`, `KERNEL.md`, `ABI.md`) and the
  seed exists at `FIRMWARE/leafos`. The implementation currently lives in
  `WEBSITE/packages/leafos/` and is **promoted, not re-written**.
- `gyrfalcon/` — software rasteriser (falcon eyes → graphics). Stays here. Status:
  three incompatible variants exist (the website's canvas API, upstream's
  four-layer `gyrfalcon_{core,raster,prim,compositor}` whose ops *are* the KDP v2
  wire, and this empty folder) — `REPO_TOPOLOGY.md` §4 records how that is
  adjudicated.
- `noctilio/` — audio DSP engine (bats → sound). Live, self-owned C11,
  SIMD backends (scalar/sse/neon/mve); see `noctilio/docs/`.
- `nautilus/` — input, animation and HID engine (spiral shell → touch wheel):
  96-grid cursor, Azoteq fang-ring decode, polar menu detent loop, and — as it
  grows — gestures, animation timelines and HID mapping. Live, narrow today,
  with an open float/integer decision to settle before it widens.
- `arachnid/` — debug, logging and statistics engine: eight legs for the eight
  Apollo510 debug subsystems (faults, trace/profiling, logging, assertions/panic,
  metrics, watchdogs/liveness, power/clock telemetry, transport/capture).
  **Logging leg implemented and host-gated; the other seven legs are
  reserved.** The RTT sink is the consumer's job and is not wired here. See
  `arachnid/README.md`.

## Hardware

See `docs/HARDWARE.md`: AP510DLite EVK first (Ambiq template in
`KIN_Apollo510D_Lite_Template/`), SiFli prototype second. Emulator +
goldens gate every library before hardware.
