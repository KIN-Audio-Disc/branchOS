# arachnid — debug, logging and statistics

**Status: reserved, not implemented.** The scope is decided; the code is not
written. Do not use it without recording the change of reservation in
`docs/ARCHITECTURE.md` first.

## Why the name

Eight legs, eight subsystems. The Apollo510 series exposes eight independent
debug and observability surfaces, and this engine is meant to be the single
place that *collects, correlates and exposes* them — one leg per subsystem,
one body that can reason across them.

The eight subsystems (working list; the exact mapping is settled when the code
lands, because it depends on the silicon revision and on which of them the
platform actually wires up):

| Leg | Debug subsystem |
|---|---|
| 1 | Fault handling — hard fault, bus fault, MPU, stack overflow, exception stack frames |
| 2 | Trace and profiling — SWO/ITM, DWT cycle counters, sampling profiler hooks |
| 3 | Logging — levelled, compile-time-strippable, ring-buffered to a sink |
| 4 | Assertions and panic — the policy for what happens when an invariant breaks |
| 5 | Metrics and counters — allocation, framebuffer cost, DSP load, bus traffic |
| 6 | Watchdogs and liveness — WDT, task liveness, heartbeat budgets |
| 7 | Power and clock telemetry — rail/clock state transitions, sleep accounting |
| 8 | Transport and capture — how any of the above leaves the device (UART, SWO, USB, flash dump) |

## Non-negotiables when this is written

These follow from the rest of this repository, and are the reason the engine
exists at all rather than being scattered `printf`s:

- **Off by default, zero cost when off.** Every hook must compile to nothing in
  a release build. A debug engine that costs cycles in production is a defect.
- **No heap, bounded buffers.** Ring buffers with fixed capacities; a debug
  path that can fail under memory pressure is useless precisely when it matters.
- **Deterministic and re-entrant.** Logging from an ISR and from the render
  loop must not corrupt each other, and must not reorder within a source.
- **Integer only.** No float in the collection path — a stats engine must not
  perturb the timing it measures.
- **No vendor SDK code here.** The HAL surfaces it observes arrive through the
  platform layer, behind shims, exactly as `gyrfalcon` and `noctilio` do.
- **One source of truth for cost.** `gyrfalcon` already reports `dirty_lines`
  and `touched_pixels`; `noctilio` exposes `realtime_load`. Arachnid's job is to
  receive those numbers, not to re-derive them.

## What it is not

- Not a logger with opinions about output syntax — the sink format is the
  consumer's problem.
- Not a replacement for the platform's crash dump — it is the vocabulary those
  dumps are written in.
- Not a performance profiler with its own sampling timer; it consumes counters
  the platform already has.

## Versioning

Arachnid will consume versioned engine interfaces: it reports what it is
instrumenting, and morpho already shows the pattern with its public dependency
on gyrfalcon (`morpho/README.md`, `morpho/cmake/morphoConfig.cmake.in`). See
`docs/VERSIONING.md` — the
per-library version macros exist so that a log entry can name the exact engine
build it came from.
