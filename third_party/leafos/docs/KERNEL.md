# The kernel contract

Authoritative for: the tick, the pipeline, quotas, failure containment, and what
the core does and does not schedule.

## 1. The tick

One tick is one unit of simulation. The core advances **exactly one tick** per
`lk_tick()` call and never reads a clock: time *is* the tick index (I3).

- Logical tick rate is fixed per build (60 Hz), per `AGENTS.md` §2.
- The **panel refresh rate is a port property**, never a simulation input. A
  30 Hz device frame runs **two ticks per frame**; the port does that arithmetic,
  nowhere else.
- The host never passes elapsed milliseconds into the core. If a sketch wants
  milliseconds it derives them from the tick. This is what keeps replay exact.

## 2. The pipeline

```
lk_tick():  input drain → sim → draw → present
```

- **input drain** — at most `LK_EV_MAX` events per tick, in order; overflow sets
  a sticky flag rather than dropping silently (I5).
- **sim** — screens, layer channels, transitions, tokens, motion. Integer Q16
  only.
- **draw** — layer providers paint through primitive ops. A layer may call a
  `morpho` effect, which expands to ops. Layers paint in fixed order; registration
  order decides only *within* an order slot.
- **present** — handed to the port. The compositor applies the round mask and
  the dither, and the port flushes **only the dirty lines** (MiP spends power on
  change, so dirty lines are the real currency).

The four stages are not a task model. **The core has no task model** — the port
schedules; the core is a pipeline.

## 3. Quotas — the policy layer

This is where the defect class lives that a per-primitive clamp only patches.

| Resource | Bound | On exhaustion |
|---|---|---|
| Events per tick | `LK_EV_MAX` | sticky overflow flag, readable by the host |
| Guest instructions per tick | per-tick instruction budget | guest is disabled for the session; the previous instance stays active |
| Ops per frame | op budget | draw is truncated at the budget, flag set |
| Every queue and buffer | compile-time constant | sticky flag, never a silent drop |
| Arena | one allocation at init | init fails cleanly; nothing allocates afterwards (I2) |

The guest budget is enforced with the runtime's instruction-count limit, which is
a **logical** quantity — so it does not break determinism or replay the way a
wall-clock timeout would. That is the whole reason this is the kernel's job and
not a clamp inside a primitive.

## 4. Failure containment (I8)

- A guest that traps is **disabled**, the previous instance is kept, and the
  fallback scene is drawn. Never retry a known-bad unit 30×/s.
- A cost overrun is clamped and reported, not absorbed silently.
- Every containment action increments a counter that the cost surface exposes,
  so "it kept working" is visible rather than assumed.

## 5. Cost, and why it is measured

The cost surface reports: dirty lines, panel bytes, op count, touched pixels,
estimated cycles, audio margin, and a **relative** power score. Every value is
computed from what was actually drawn.

`power_est` stays relative and labelled relative until the power table has real
coefficients — a fabricated mAh figure is worse than no figure.

## 6. The save blob

- A closed set: a field that cannot exist on the device cannot be in the blob.
- Versioned, integer, one-way migration only.
- Failure-atomic: build into scratch, checksum, commit only if every check
  passes; a refusal never mutates the core.
- The frame is never stored — it is redrawn from state.
- Crafted input is assumed hostile: every field is range-checked on load.

## 7. What the kernel deliberately does not do

- No threads, no priorities, no locking model. Concurrency belongs to the port
  (`kdp_lock` and friends live below the core, never inside it).
- No transport. The core never encodes a frame.
- No product UI. Apps register as providers; the core can build without them.
- No wall clock, no heap, no float, no vendor SDK.
