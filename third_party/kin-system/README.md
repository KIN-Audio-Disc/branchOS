# kin-system

**kin-system is a tiny freestanding debug-and-logging engine for KIN firmware.** It
gives other engines a bounded place to leave sequence-ordered notes about what happened,
without pulling a whole logging framework onto a small device.

It is for engineers diagnosing a board, and for anyone who wants to know how a device
can explain itself without spending memory or cycles in normal operation.

## What you can do with it

- **Log without a heap.** The one engine, [arachnid](arachnid/README.md), offers a
  fixed-capacity record ring: 64 records of 16 bytes by default, each `{seq, module,
  level, code, arg0, arg1}`. Producers claim a sequence, fill a slot and publish; one
  consumer drains in order and counts overwritten records as drops.
- **Compile it away.** `ARACHNID_LOG` is off by default, so a release build emits no
  logging calls. The design intent is a debug path that costs nothing when nobody is
  debugging.
- **Rely on order under pressure.** Records are integer-only, bounded, deterministic and
  re-entrant; logging from an interrupt and from a render loop cannot corrupt each other
  or reorder within a source.
- **See the plan for the rest.** The engine is named for eight legs, one per debug
  surface (faults, trace, logging, assertions, metrics, watchdogs, power/clock and
  transport/capture). Only **leg 3, logging**, is implemented and host-gated; the other
  seven are reserved.

## How it fits the KIN family

[branchOS](../branchOS) is the firmware consumer that supplies the sink (RTT channel 0
is the consumer's job, not this engine's). [leafOS](../leafOS),
[kin-graphics](../kin-graphics), [kin-audio](../kin-audio), [kin-motion](../kin-motion)
and [kin-wireless](../kin-wireless) are the systems it is designed to observe.

## Quick start

Requires CMake 3.24 or newer and Ninja. From the repository root:

```sh
cmake --preset host-debug
cmake --build --preset host-debug
ctest --preset host-tests --output-on-failure --no-tests=error
```

The root `host-debug` preset enables AddressSanitizer and UndefinedBehaviorSanitizer for
the hosted tests. No board is involved.

## Proof

Those commands are the family root gate in
[.github/workflows/gates.yml](.github/workflows/gates.yml). The root is not a
superbuild: [CMakeLists.txt](CMakeLists.txt) configures, builds and tests `arachnid` in
its own CMake root and build tree. `--no-tests=error` means an empty suite is a failure.
The gate proves the hosted library behaviour and its purity checks; it does not claim a
wired board sink, and no hardware run is asserted here.

## Repository map and boundaries

- `arachnid/README.md` — engine status, the eight-leg map and the design rules.
- `arachnid/include/arachnid/arachnid.h` — the public surface: `ARACHNID_LOG`,
  `ARACHNID_LOG_CAPACITY` and the record layout.
- `arachnid/tests/test_log.c` and `arachnid/tests/test_log_disabled.c` — the two
  hosted tests, covering the enabled and compiled-out paths.
- `CMakePresets.json` and [CMakeLists.txt](CMakeLists.txt) — the root gate and
  its one-authority engine list.

This engine does **not** own a transport: branchOS supplies the RTT channel 0 sink,
and no board run is claimed here. It also does not re-derive cost numbers that other
engines already report; it receives them.

## Provenance

Migrated from `kin-engines` at commit `34a44cdd51ae10f39dd3c4fbb1e5a448641e6a25`
(`34a44cdd`) from the committed tree. Consumer pins are updated separately by their
owning repositories; this tree does not rewrite them.

## Licence

AGPL-3.0 for original code — see [LICENSE](LICENSE) and [NOTICE](NOTICE). Third-party
and vendored components, if any, keep their own terms and are not relicensed by this
notice.
