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
- **sim** — screens, layer channels, transitions, tokens, then the one tick
  of the core-owned two-slot motion registry (curve tweens or analytical
  springs from the pinned nautilus). Integer Q16 only. The registry runs after
  input/events have retargeted a slot and before the state emit reports it;
  it never paints a pixel, so the frame stays a pure function of state.
  Its storage is an 8-aligned arena-tail region past the state channel, never
  a field of `lk_core` (`sizeof(lk_core)` and the 60 Hz tick are unchanged).
- **draw** — layer providers paint through primitive ops. A layer may call a
  `morpho` effect, which expands to ops. Layers paint in fixed order; registration
  order decides only *within* an order slot.
- **state emit** — between sim and draw the core rebuilds three TLV lanes in
  one arena-carved channel, in order `state_core` (0xCD), `state_host` (0xCB),
  `motion_state` (0xCF). The shell appends its record between the core lane
  and the motion lane, preserving the motion bytes; `lk_state_len` sums the
  lanes that are present. An old reader walks the first two lanes exactly.
  `state_host` ids 70..84 carry the extended media/queue model (`docs/STATE.md`):
  leafOS-authored transport/queue facts (70,71,72,75,76,77,78,79) mirrored by
  the shell, and host-fact audio position/duration/asset/format (73,74,80..84)
  written by the host and read-only in leafOS. An unknown id is skipped by its
  declared width.
  An accepted transport jump rebuilds the motion lane through the generated
  record writers: every record carries id 48 (generation) and id 49
  (`motion_cursor_reset_target_q16`) together on the command's own frame.
  Later emits keep that pair, so a held generation survives hidden pages
  without patching the generic `motion_value_q16`. An in-range seek whose
  measured position does not move publishes neither field. Slot 0 is left
  idle at the target: no curve ticks after the jump.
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
| Motion registry | `LK_MOTION_SLOTS` (2) | retarget replaces the slot; no growth |
| State channel | `LK_STATE_ARENA_BYTES` (384 B) | append refuses with `LK_STATE_FULL` rather than truncating |
| Arena | one allocation at init | init fails cleanly; nothing allocates afterwards (I2) |

The arena tail is carved in fixed order: core struct, work, frame, medallion
snapshot, pack state, user image, sketch producer, state channel, motion
registry. Each region is addressed from the one `lk_init` carve and its budget
is static-asserted against `LK_CORE_ARENA_BYTES`; adding a region costs no
`lk_core` field.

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
