# Nautilus — input, animation and HID

The single home for the device's **input and motion models**: the 96-grid wheel
cursor, the slider front-end that feeds it (absolute position -> detent steps),
the 4-channel fang-ring angle decode, the polar menu (detent loop + snap easing,
in **both** a float and an integer representation — see [Polar](#polar-two-representations-one-model)),
the tap / long-press / drag / flick gesture classifier, the velocity ladder that
sits beneath them (how far the content should move for a given finger speed —
see [Scroll](#scroll-velocity-staging)), and — as it grows — the
animation and HID surfaces that the rest of the system drives.

Scope is deliberately broad, because this engine sits between everything:
gestures arrive from the touch controller, animation state is consumed by the
renderer, and HID events leave for the host. That breadth is the reason the
requirements below are stricter here than anywhere else in the repository.

```
nautilus/
  include/nautilus/   public headers (cursor, wheel, scroll, ring, polar, polar_i, gesture)
  src/                implementations (C11, no heap)
  tests/              CTest suite mirroring the web tuning rig
  docs/               architecture decision record
```

## Scope (owner direction, 2026-10-21)

| Surface | Status |
|---|---|
| Touch models: cursor grid, ring decode, polar menu (float) | implemented, 3 tests (`test_cursor`, `test_ring`, `test_polar`) |
| Polar menu, integer twin (BAM16, no libm) | implemented, 2 tests (`test_polar_i`, `test_polar_i_no_alloc`) — same model, integer representation; see [Polar](#polar-two-representations-one-model) |
| Slider front-end: absolute position, runtime detents, hysteresis, velocity | implemented, 2 tests (`test_wheel`, `test_wheel_no_alloc`); **shipped inert** until the owner supplies the sensor's Slider Resolution — see [Wheel](#wheel) |
| Velocity staging: doubling gear ladder, ¾ hysteresis, carry, index mode, click cadence | implemented, 11 gates (`test_scroll` + the nine `scroll-*` gates of §7 + `scroll-no-alloc`); **every threshold is provisional and unmeasured** — see [Scroll](#scroll-velocity-staging) |
| Gestures: tap, long-press, drag, flick | implemented, 2 tests (`test_gesture`, `test_gesture_no_alloc`); **flick ships disabled** pending an owner-set threshold — see [Gestures](#gestures) |
| Animation: easing, timelines, transitions, interruptible state | **not implemented** |
| HID: event mapping for the consumer stack | **not implemented** |

Nautilus is expected to interact with every other engine: `gyrfalcon` renders
the states it produces, `noctilio` is coordinated through it for physical
controls, and `arachnid` instruments it. That is why the non-negotiables below
are non-negotiable.

## Non-negotiables

- **Deterministic per tick.** Input state advances on an explicit tick with an
  explicit delta, never on wall-clock time inside the library. Two runs with the
  same tick sequence produce the same state, on any host.
- **No heap.** Bounded, caller-owned state. A gesture that can fail to allocate
  is a gesture that breaks under memory pressure, which is exactly when a user
  is pressing harder.
- **No hidden globals.** State lives in a context the caller owns, so two
  panels (or a test) can exist in one process.
- **Modular seams.** Touch decode does not know about menus; menus do not know
  about animation; animation does not know about rendering. Each can be tested
  alone, which is the only way this grows without becoming a second monolith.
- **Integer math, or an explicit exception.** See the open decision below.
- **No vendor SDK code.** The IQS7222A transport arrives through the platform
  layer behind a shim; this library consumes samples, not I2C.

## Open decision: float

`AGENTS.md` names the integer-only surfaces (gesture, wheel and polar-i paths)
without settling the float question for ring decode; the open decision is
tracked as `kin-engines.nautilus-float-ring`. `docs/NAUTILUS_ARCHITECTURE.md`
still records the older "float is fine (per noctilio decision 4)" position,
and the code ships `cosf`, `sinf`, `atan2f` and `expf` in the ring decode and
the polar settle.

These cannot both be true, and the answer changes how the library is written:

- **Integer path** — fixed-point trig and a polynomial `exp`; bit-identical
  across toolchains; align with gyrfalcon. More work, harder tuning curve.
- **Float path** — keep libm, and amend `AGENTS.md` to say so explicitly;
  results then depend on the C library, so goldens need tolerances instead of
  exactness.

This must be settled before nautilus grows animation and HID surfaces, because
both will inherit the answer.

**Part of it is now answered in the other direction.** The polar model exists in
both representations: `nt_polar.h` (float degrees, `expf`) and `nt_polar_i.h`
(BAM16, Q16 alpha, no libm) — see [Polar](#polar-two-representations-one-model)
and decision 19. That does not settle the float question: it means a consumer
that cannot link libm at all now has the polar model available without it, while
the float twin stays the tuning reference and nothing forces a caller to
migrate. The question that remains open is which representation ring decode
takes, and whether the float surfaces stay in the library at all.

Two further surfaces already stand outside it. The gesture path is integer-only
(decision 11), and **`nt_wheel` is integer-only too and needs no trig at all**
— seam unwrap, detent quantisation, hysteresis and velocity are all exact
integer arithmetic, so the wheel does not inherit the float decision either
(decision 14). What it does inherit is a hardware fact: the IQS7222A **already
filters the slider position on-chip**, speed-dependently (§6.1), so `nt_wheel`
deliberately applies **no smoothing** of its own. A second low-pass would fight
the chip's curve and add a tick of lag on top of it.

## Gestures

`nt_gesture.h` classifies tap / long-press / drag / flick for the Touch Ring.
It is the one surface in this library that is integer-only end to end, and it
is the only one with a runtime no-heap gate (`test_gesture_no_alloc`).

### Input contract

One sample per logical tick — not a point, and not cursor/ring/polar state:

```c
typedef struct {
        int16_t dsteps; /* signed, host-unwrapped wheel steps since the last tick */
        uint8_t down;   /* 1 while the ring reports contact */
        uint8_t valid;  /* 0 = no sample this tick (transport gap) */
} nt_gesture_sample_t;

nt_gesture_event_t nt_gesture_tick(nt_gesture_t *g,
                                   const nt_gesture_sample_t *s,
                                   uint16_t dt_ticks);
```

- **The grid is the shared one.** `dsteps` is on the same 96-steps-per-turn
  grid as `nt_cursor` (`NT_WHEEL_RANGE`). The host owns the 0°/360° seam and
  hands over an already-unwrapped signed delta; nothing here unwraps a seam or
  converts pixels or degrees.
- **A delta beyond half a turn is clamped** to ±48 steps. Past half a turn the
  direction on a circular grid is ambiguous, so a seam-unaware caller cannot
  fabricate a flick out of a 0°/360° fold. The clamp is a defence, not a fix:
  the contract is that the delta arrives unwrapped.
- **`valid == 0` freezes the machine.** No time advances, so a bus gap
  fabricates neither a release nor a hold. On resync, call
  `nt_gesture_reset()`.
- **Time is ticks, never milliseconds.** `dt_ticks` is normally 1 at the 60 Hz
  tick fixed by `AGENTS.md` §2; `0` is treated as 1, and a coalesced 30 Hz host
  may pass 2 (the velocity window stores ticks, so a coalesced call is not a
  faster gesture). A port that changes the tick rate must retune, deliberately.
- **One contact per context.** `nt_gesture_t` is 26 caller-owned bytes, so
  routing contacts stays the host's job; two contexts can be interleaved in one
  process and do not interact. The ring has one contact today.

### Tunables

| Field | Shipped default | Meaning |
|---|---|---|
| `hold_ticks` | **30** (500 ms) | `LONG_PRESS` fires when `held_ticks >= hold_ticks` — the 30th held tick, exactly 500 ms, not one tick later. A release before it is a `TAP`. |
| `slop_steps` | **2** (7.5°) | Net displacement beyond slop turns the press into a `DRAG`, which can never become a `LONG_PRESS`. 2 steps ≈ 26 px of arc; 1 step is ordinary contact wobble. |
| `flick_min_steps` | **0 — disabled** | Minimum motion over the 6-tick velocity window (`NT_GESTURE_FLICK_WINDOW`, 100 ms). `0` is the disable sentinel: releases emit `DRAG_END` and never `FLICK`. |

`FLICK` is fully implemented and covered by the suite, but it ships **disabled**:
the threshold is a UX policy, not a derivation, and it is owner-gated
(`docs/GYRFALCON_NAUTILUS.md` O-N2 — "flick thresholds: named tunables, default
off; owner supplies numbers"). The proposed value, if that sign-off happens, is
**8** over the 6-tick window: 1.33 steps/tick = 80 steps/s = 300°/s at 60 Hz,
about 2.5× a deliberate detent-by-detent scroll (~120°/s), so ordinary scrolling
would not classify. Until then a caller that wants flick assigns
`flick_min_steps` explicitly — which is exactly what the tests do.

The release test is exact integer arithmetic, no division:

```
|sum_d| * NT_GESTURE_FLICK_WINDOW >= flick_min_steps * sum_dt
```

### Events

One event at most per call; `NT_GESTURE_NONE` is the zero value, so a zeroed
event means "nothing happened".

| Event | Emitted when | `dsteps` | `total_steps` | `window_ticks` | `held_ticks` |
|---|---|---|---|---|---|
| `NT_GESTURE_TAP` | release from a press | 0 | net drift (≤ slop) | 0 | duration |
| `NT_GESTURE_LONG_PRESS` | the hold is reached while still down, once | 0 | net drift at the threshold | 0 | exactly `hold_ticks` |
| `NT_GESTURE_DRAG` | any moving down sample, after slop was crossed | that sample's delta | net since down | 0 | duration |
| `NT_GESTURE_DRAG_END` | release from a drag, no flick | 0 | net since down | 0 | duration |
| `NT_GESTURE_FLICK` | release from a drag over the velocity threshold | signed window sum | net since down | ticks in the window | duration |

**Events classify; they do not replay motion.** The caller already applied the
per-tick delta, so a `DRAG`/`FLICK` `dsteps` must not be applied a second time.

Deliberate, documented behaviour — each one pinned by `test_gesture`:

- **Motion is evaluated before time.** A tick that both crosses slop and reaches
  the hold threshold is a `DRAG`, never a `LONG_PRESS`.
- **Movement past slop cancels a pending long press** (and the tap). `DRAG` never
  returns to `PRESS`, so a finger that wanders and comes back still drags.
- **`LONG_PRESS` latches.** Movement after it fires produces no `DRAG` and no
  `FLICK` until release.
- **The rising edge anchors the press.** Its `dsteps` is ignored, and it enters
  the velocity window as a zero-delta entry — which dilutes a first-sample flick
  slightly. Conservative on purpose.
- **A release sample's `dsteps` is ignored.** Motion must be reported on a down
  sample; a host that coalesces the last move into the release loses it.
- **A motionless tail kills a flick,** and so does a reversal.

### Limits

- **One contact, one axis.** The ring is a single-contact circular slider: there
  is no x/y to report and no second contact, so 2-D swipe and pinch are out of
  scope by hardware rather than by choice.
- **Not here:** long-press auto-repeat, double-tap, momentum/inertia, animation,
  HID usage mapping, tap-target selection. `FLICK` exposes enough velocity
  (`dsteps` over `window_ticks`) for a consumer to build momentum.
- **The float decision below is untouched.** Gestures are integer-only; ring
  decode and polar settle still use libm trig, and this module does not settle
  or depend on that question.

## Polar: two representations, one model

The polar menu is a model with two encodings of the same state:

| | `nt_polar.h` | `nt_polar_i.h` |
|---|---|---|
| angle unit | float degrees | BAM16 (65536 = one turn, 182 per degree) |
| damp | `1 - expf(-dt/1000 * stiff)` per call | pre-folded Q16 alpha, one 60 Hz tick per call |
| snap exactness | band of 0.1° | band of 18 BAM, then assigned exact |
| links libm | yes (`expf`) | **no** — no float, no `math.h`, no libm symbol at all |
| needs a tick clock | caller passes `dt_ms` | no: one tick per call, and the caller owns the hold window |

They are not two models. Same item-set window, same invisible seam, same
nearest-copy selection, same parked target `(1 - sel) * spacing`, same init
state (both angles on `+spacing`, `sel = 0`). The integer twin exists because a
consumer whose core is integer-only by invariant — `leafos`, `AGENTS.md` §2 —
could not call the float one, so it derived this in BAM16 for itself. The
derivation is now lifted here (decision 19), which makes nautilus the single
owner of the polar noun in both representations.

```c
void    nt_polar_i_init(nt_polar_i_t *m, int count, int32_t spacing_bam);
int32_t nt_polar_i_cycle(const nt_polar_i_t *m);
int32_t nt_polar_i_wrap(const nt_polar_i_t *m, int32_t a);
void    nt_polar_i_push(nt_polar_i_t *m, int32_t delta_bam);
void    nt_polar_i_push_steps(nt_polar_i_t *m, int32_t steps);
int32_t nt_polar_i_nearest(const nt_polar_i_t *m, int32_t phi_bam);
int32_t nt_polar_i_park_target(const nt_polar_i_t *m);
int     nt_polar_i_tick(nt_polar_i_t *m, int32_t target_bam); /* 1 = settled */
```

### What the integer twin guarantees, and why it is bit-exact

It is a **lift, not a redesign**: the arithmetic is the arithmetic four pinned
`leafos` polar scenes were rendered with, so their frame hashes must not move by
one bit. Every one of these is deliberate and pinned by `test_polar_i` to a
literal, not to a tolerance:

- **Wrap folds into `[-half, +half)`** where `half = cycle/2` — `+half` lands on
  `-half` (the seam), `-half` stays. Half a *window*, not half a turn.
- **Reselection keeps the LOWEST index on a tie** (strict `<`), so a command
  angle exactly between two items does not flicker.
- **Snap is strict**: `|delta| < snap_bam` snaps and assigns the target
  exactly; `|delta| == snap_bam` takes one more damp step.
- **The damp is a shift, not a divide**: `(int64)delta * alpha >> 16` floors a
  negative delta, so settling up takes one tick more than settling down over the
  same distance (14 vs 13 ticks for one spacing). `delta / 65536` would truncate
  and move every frame.
- **Steps → BAM truncates toward zero**: `steps * 65536 / 96` is `+682` / `-682`
  per step, symmetric about zero.
- **A full turn of the finger is not a full turn of the window**: 96 steps
  convert exactly to 65536 BAM, but the window is 6552, so `65536 mod 6552 = 16`
  — the command angle lands 16 BAM past where it started. That is the model (the
  labels repeat every window, not every turn), quoted as a test literal so it is
  not "fixed".

### The hold window is policy, not model

The float twin feeds its own target from a fingering timestamp. The integer
twin is **told** its target: `nt_polar_i_tick(m, target_bam)`. "Finger angle for
6 ticks after the last input, then the parked slot" is 100 ms of consumer policy
at 60 Hz, so there is no tick counter in `nt_polar_i_t` and two callers with
different hold windows can share one model. The reference rule, as a caller
implements it:

```c
if (tick - last_input < 6)  nt_polar_i_tick(&m, m.phi_cmd);
else                        nt_polar_i_tick(&m, nt_polar_i_park_target(&m));
```

### Storage and tunables

`nt_polar_i_t` is 32 bytes, 8 `int32_t` words, no pointers, no float members, so
a caller can hold it in an arena it already owns and overlay the type
(`NT_POLAR_I_CTX_WORDS` is derived from `sizeof`; the header's `_Static_assert`s
pin the word count and the alignment). `alpha_q16` (20116) and `snap_bam` (18)
are public fields with `NT_POLAR_I_*_DEFAULT` macros, the same precedent as
`nt_wheel`'s tunables: a live retune is a field write, and changing the factor
is a deliberate feel change.

## Wheel

`nt_wheel.h` turns the IQS7222A's **absolute `Slider Position`** into signed
steps on the shared grid. It is the layer the chip does not provide: circular
seam unwrap, detent quantisation, direction-reversal hysteresis, velocity. It is
integer-only end to end and has a runtime no-heap gate (`test_wheel_no_alloc`).

```c
void    nt_wheel_init(nt_wheel_t *w, int32_t period, int detents, int32_t reversal);
void    nt_wheel_init_defaults(nt_wheel_t *w);
int     nt_wheel_set_detents(nt_wheel_t *w, int detents);  /* runtime, rebases */
int     nt_wheel_set_period(nt_wheel_t *w, int32_t period); /* runtime, rebases */
void    nt_wheel_set_reversal(nt_wheel_t *w, int32_t reversal);
int     nt_wheel_push(nt_wheel_t *w, int32_t pos, int touching, unsigned dt_ticks);
int32_t nt_wheel_velocity(const nt_wheel_t *w);
int     nt_wheel_active(const nt_wheel_t *w);
```

### Two grids, one output

- **The artwork grid is fixed.** `NT_WHEEL_RANGE` (96 steps per turn, 3.75° per
  step) belongs to `nt_cursor` and the renderer, and this module never
  parameterises it. It emits **grid steps**, so one turn is one turn and
  `nt_cursor` stays the single source of truth for grid position
  (`nt_cursor_push_steps` is a one-line wrapper that avoids a float round-trip).
- **The detent grid is runtime.** `detents` is how many physical clicks fit in
  one revolution, changeable live per screen. One click is
  `NT_WHEEL_RANGE/detents` steps: 1 at 96, 4 at 24, 48 at 2. Changing it
  **rebases** — the physical position is kept, the quantiser is re-anchored, and
  nothing is emitted — so a live change produces no phantom step and the
  caller's cursor does not jump. The two grids can disagree about the current
  position by up to `NT_WHEEL_RANGE/detents - 1` steps, and that disagreement is
  absorbed by the re-anchor; emitting it would be the phantom step the rebase
  exists to prevent.
- **Non-divisors are honest.** A count that does not divide 96 (7, 10, 20, …)
  cannot be uniform: the clicks land 13 or 14 steps apart, still monotone, still
  96 over a turn, still drift-free. Whether to move to a divisor-rich grid
  (1440) to make arbitrary counts uniform is **OPEN** (decision 18) and is not
  done here.

### Three numbers, and where they come from

| Constant | Shipped | Provenance |
|---|---|---|
| `NT_WHEEL_DETENTS_DEFAULT` | `NT_WHEEL_RANGE` (96) | System-wide default: one click per grid step. Per-screen changes go through `nt_wheel_set_detents`. |
| `NT_WHEEL_PERIOD_DEFAULT` | **0** | `period` **is** the sensor's `Slider Resolution` (8-bit value × 16) — read from the same configuration that writes it. This library must never hold an independent copy, so there is no plausible placeholder: **0 means UNCONFIGURED**, the wheel is inert, and 0 is never divided by. |
| `NT_WHEEL_REVERSAL_DEFAULT` | **0** | Hysteresis in position units. 0 = **OFF**, following the flick precedent: a dead band is UX policy, not a derivation, so the owner supplies it. |

`nt_wheel_init_defaults()` therefore produces an **inert** wheel; a caller wakes
it with `nt_wheel_set_period()` and the resolution it read back from the chip.

### Deliberate behaviour

- **No smoothing, on purpose.** The chip filters the position by movement speed
  (Slow/Static Beta, Bottom Speed, Top Speed — datasheet §6.1). A software
  low-pass would fight that curve and add lag, so the module applies none.
- **No radius, no annulus, no hit test.** The slider is 1-D; "touching the
  centre hole" is an absence of touch (decision 16).
- **A seam is not a turn.** A raw delta beyond half a turn is folded by one
  turn, so crossing position 0 vs `period` never produces a multi-turn jump,
  however slow or fast the motion.
- **Hysteresis is symmetrical and load-bearing.** Travel against the established
  direction is swallowed until it exceeds `reversal`; when it does, only the
  excess past the threshold is credited. Returning the way you came must repay
  the dead band before anything counts, so a resting finger cannot creep the
  menu one step at a time. `reversal == 0` disables it; the tests prove both
  directions of that (a swallowed wiggle versus the same wiggle with the
  threshold off).
- **A release resets the gesture, not the position.** Direction, hysteresis and
  velocity are cleared; the accumulated position survives, and the next touch
  re-anchors without crediting the distance the finger travelled.
- **The click is not here.** A detent edge is *when* a click happens; playing it
  is a platform concern (reference: Apple's web player, gain 0.3, 50 ms minimum
  gap — decision 17).

### Limits

- `detents == 2` makes one click exactly half a turn, which a circular grid
  cannot resolve; `nt_cursor` keeps the shortest path, so the pair cancels.
  `detents == 1` is a full turn per click. Both are legal and documented, not
  useful defaults.
- **Not here:** momentum/inertia, animation, HID mapping, click audio, the I2C
  transport (a platform shim). Velocity is exposed in position units per tick
  over a 6-sample window for a caller's flick/acceleration test.
- **It does not decide the float question**, and it does not need trig at all.

## Scroll (velocity staging)

`nt_scroll.h` answers the question neither `nt_wheel` nor the polar model can:
**how far should the content move.** It is the layer between them and knows
about neither — no items, no sectors, no screens, no cursor. The contract is
`docs/NT_SCROLL.md`; this is what it does and how it is gated.

```c
void    nt_scroll_init(nt_scroll_t *s, int divisor, int model);
int     nt_scroll_push(nt_scroll_t *s, int steps, int32_t vel_pm,
                       int remaining_items, unsigned dt_ticks);
int     nt_scroll_out(const nt_scroll_t *s);      /* items this push */
int     nt_scroll_stage(const nt_scroll_t *s);
int     nt_scroll_gain(const nt_scroll_t *s);
int     nt_scroll_fast(const nt_scroll_t *s);
int     nt_scroll_click_ticks(const nt_scroll_t *s);
int32_t nt_scroll_gap_pm(const nt_scroll_t *s);
```

- **Velocity enters in permille of a revolution per tick**, `v_pm = velocity *
  1000 / period`. The caller divides because it already knows `period`; a
  threshold written in slider units would mean a different threshold on a
  different panel for the same finger.
- **A six-rung doubling ladder.** Stage k opens at `8 << (k-1)` v_pm (8, 16, 32,
  64, 128) and carries gain `1 << stage` (1, 2, 4, 8, 16, 32). Content speed is
  the product of two ladders, so it rises with the square of finger speed.
- **One gear per push, and the exit is at ¾ of the entry** (`v_pm * 4 < enter *
  3`). The first stops a spike from lurching from stage 0 to stage 5; the second
  stops a finger hovering on a threshold from chattering between two gears.
  Both are load-bearing and both are gated, the hysteresis one by running the
  same 200-push hover with the band on (0 stage changes) and off (200).
- **The carry keeps a slow turn exact.** `acc += steps * gain; out = acc /
  divisor; acc -= out * divisor`, held in Q8 so a fractional (CONTINUOUS)
  gain is not rounded away either. Rounding per push instead would make a
  96-detent wheel on a 12-item ring emit 0 items per detent forever.
- **Index mode is a hysteresis + dwell state machine**, entered at stage 3 with
  at least 32 remaining items and left after 12 pushes below stage 2. A short
  menu never collapses to a letter. The module reports *when*; the glyph is the
  renderer's problem.
- **The click cadence is reported, never played** (`click_ticks = max(2, 32 >>
  stage)`, `gap_pm` for pitch/gain). Audio is a platform concern (decision 17).

### Why super-linear, and not merely faster

A module that returned `steps * k` for a constant k would make content speed
*linear* in finger speed: double the finger and the list crosses in half the
time — so a 10 000-item catalogue still takes a minute to reach Z, and a finger
already at its comfortable maximum gains nothing more. That is the failure mode
of every "fast scroll" that cannot reach the end of a library. Here the gain
rises *with* the speed: gain doubles on the same ladder the entry thresholds
double on, so a finger at velocity v moves the content by ~v². Doubling the
finger's speed multiplies travel by ~4 (the gate measures exactly 4x at every
rung), and the *increment* between successive speeds grows too —
`scroll-superlinear` asserts that second difference, normalised against the
linear baseline, rather than merely asserting "faster moves more". The quadratic
is a property of the two ladders multiplying, not a fudge factor on the output.

### Gates

Eleven binaries under `tests/`, each registered under the gate name from the
contract, so `ctest -R scroll-hysteresis` runs the hysteresis gate and a red run
names the property that broke. All thresholds are **PROVISIONAL and unmeasured**
(`docs/NT_SCROLL.md` §8): they are set from the *shape* of the response, and the
ladder base and hysteresis ratio are public fields precisely so a retune is a
field write, not a rebuild.

| Gate | What it proves |
|---|---|
| `test_scroll` | storage (13 words / 52 B), init state, the slow turn (one detent = one item, from the first push), decay timer |
| `scroll-gain-ladder` | thresholds **measured** from behaviour are 8/16/32/64/128 and each is exactly 2x the previous; gain is `1 << stage` at every gear |
| `scroll-hysteresis` | 200-push hover on a threshold: **0** stage changes with the ¾ band, **200** with it disabled (both numbers printed); ¾ boundary probed per gear |
| `scroll-carries` | `divisor` steps = 1 item; 1 step x 960 pushes = 120 items (per-push rounding gives 0); no loss at a gear boundary; Q8 carry for CONTINUOUS |
| `scroll-superlinear` | doubling the finger's velocity at least quadruples the items; the normalised second difference beats the linear baseline (4/16/64/256/1024 at 8/16/32/64/128 v_pm) |
| `scroll-index-dwell` | DWELL-1 low pushes hold, the DWELL-th leaves, the band holds forever, a short list never enters, re-entry works |
| `scroll-one-gear-per-push` | INT32_MAX velocity still climbs 1-2-3-4-5, one gear per push, in both models, and downwards too |
| `scroll-click-cadence` | monotone non-increasing, never below `CLICK_MIN`, `gap_pm` consistent, and the floor is **reached** (32/16/8/4/2/2) |
| `scroll-determinism` | 600 pushes x 2 models: identical contexts byte for byte, init over garbage == init over zeros |
| `scroll-no-alloc` | the counting allocator sees a deliberate malloc (positive control) and **zero** across the whole model, both models |
| `scroll-contradiction-bounds` | divisor 0/negative/absurd, `remaining_items < 0`, `vel_pm` INT32_MIN, `dt_ticks` 0 and 0xFFFFFFFF, steps INT32_MAX/MIN, garbage public fields: clamped or inert, never a division by zero or a wrap |

### Limits

- **No budget at stage 0.** One detent is one item, so a 10 000-item list at a
  slow turn takes 10 000 detents. That is the 2001 behaviour and the reason the
  ladder exists; a caller that wants a floor rate should not raise the base
  gain, because that defeats the precision.
- **The list position is not here.** The module reports distance moved, never
  where the list is, so nothing can disagree about where it is.
- **No inertia after release.** The original was direct. If momentum is ever
  added it belongs in this module, not in the caller.
- **`divisor` is init-only.** Changing it live would need the carry (a remainder
  of the old divisor) rebased, the same "rebase, not snap" dance
  `nt_wheel_set_detents` documents. Re-init per screen instead.
- **It does not decide the float question**, and it needs no trig at all.

## Build

```sh
cmake --preset host-debug   && cmake --build --preset host-debug   && ctest --preset host-debug
cmake --preset host-release && cmake --build --preset host-release && ctest --preset host-release
```

Twenty CTest entries in each preset: seven core binaries, nine `scroll-*`
entries, three `*_no_alloc` binaries and `scroll-no-alloc` (`tests/CMakeLists.txt`).
Both lanes compile
the tests with `-UNDEBUG`, because a Release build defines `NDEBUG` and would
otherwise compile every assertion away — a test lane that measured nothing.

Tuning values (gains, detent window, snap curve) are developed on the
`/kin-ring` web lab and ported here when they settle — see
`docs/NAUTILUS_ARCHITECTURE.md`.
