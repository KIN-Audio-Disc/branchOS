# Nautilus — architecture decision record

Nautilus is the KIN touch HID library: one home for the input models the
Touch Ring, the polar menu, and their tuning share. Sibling to `noctilio`
(audio DSP) in layout and discipline: standalone C11, CMake + Ninja,
CTest + `assert`, `include/nautilus/` + `src/` + `tests/` + `docs/`,
no vendor SDK code. Float is fine (per noctilio decision 4) for the ring and
the float polar model; the gesture path is integer-only (decision 11), so is the
slider/wheel path (decision 14), and the polar model additionally ships an
**integer twin** for consumers that cannot link libm (decision 19). No heap.

Related: `../gyrfalcon` (IQS7222A datasheet — the touch controller this
decodes), `../leafos` (panel renderer that will consume the polar menu
model), `../arachnid` (reserved, untouched).

---

## Foundation decisions

| # | Decision | Choice |
|---|----------|--------|
| 1 | Scope | Input MODELS only (cursor grid, channel decode, menu select/snap). Rendering lives in leafos; timing loops stay host-side. |
| 2 | Language / build | C11, CMake + Ninja, CTest + `assert` (same as noctilio). |
| 3 | Math | Float degrees, libm trig — **ring decode and the float polar model**. The gesture path is integer-only (decision 11) and so is the slider/wheel path (decision 14); the polar model is also available in integers (decision 19), so a no-libm consumer can use it without deciding this question. What remains open is which representation **ring decode** takes, and whether the float polar model stays. No heap, no statics. |
| 4 | Tuning rig | The `/kin-ring` web lab — values port here when they settle, never the reverse. |

## Module decisions

| # | Decision | Choice |
|---|----------|--------|
| 5 | Cursor grid | 96 steps/turn, 8px per step; shortest-path unwrap on the seam; absolute position updates even when emission is gated, so artwork rotation never drifts from firmware input. |
| 6 | Ring decode | Triangular channel model measured from `PCB_WHEEL_PATTERN_2` (full-scale head quadrant, linear tail taper); circular-centroid estimate. Known ~26° centroid bias at head centres — bounded (<30°) and monotonic, documented in `test_ring`, not hidden. |
| 7 | Polar loop | Rotation lives in ONE item-set window (count × spacing); labels repeat every cycle, so the wrap jump is invisible — 1-2-3-1-2-3 with no full turn. |
| 8 | Settle | One exponential damp toward a live target (stiffness 22/s, snap-exact under 0.1°). Tracking and release share it — no modes, no magnets, no debounce. |
| 9 | Gesture input | The recognizer observes the **transport stream**, not a point: `{dsteps, down, valid}` per tick, where `dsteps` is the signed host-unwrapped delta on the shared 96-step grid. None of `nt_cursor`, `nt_ring` or `nt_polar` carries the press lifecycle tap/long-press are defined by; the cursor is a pixel-fed scroll model that gates its first step; the polar menu is a consumer of motion, not a producer. The host owns the 0°/360° seam, so a delta past half a turn is clamped (±48) rather than guessed. |
| 10 | Gesture time | An explicit integer tick delta. `nt_gesture_tick(g, s, dt_ticks)`; `dt_ticks` is normally 1 at the 60 Hz tick fixed by `AGENTS.md` §2, 0 is treated as 1, and a coalesced 30 Hz host passes 2. No wall clock, no milliseconds in the API. The flick window stores the per-sample ticks, so a coalesced call is not a faster gesture. `nt_polar_step(dt_ms)` is a pre-existing exception, not the precedent. |
| 11 | Gesture math | Integer only: no libm, no heap, no file-scope mutable state, no fractional type, no RNG. Every threshold is an exact integer comparison — the flick test multiplies the window sum by the window length instead of dividing — so there is no division and no tolerance in the goldens. This does **not** decide decision 3. |
| 12 | Gesture context | One caller-owned context per contact, 26 bytes, no globals: two contexts interleave in one process and cannot see each other. Events classify, they do not replay motion — the caller already applied the per-tick delta, so an event carries `total_steps` (net) and, for a flick, the window sum, never a second copy of the motion. |
| 13 | Gesture scope | Four gestures, one state machine, one file. Tap / long-press / drag / flick; the exit order is gap-freeze, then release, then motion *before* time, so a tick that both crosses slop and reaches the hold threshold is a drag. Movement past slop cancels a pending long press, a fired long press latches until release, and the hold boundary is `held >= hold_ticks` (the 30th tick = 500 ms). FLICK is implemented and tested but **shipped disabled** (`flick_min_steps = 0`) because its threshold is owner-gated (O-N2), not derivable. |
| 14 | Wheel input | `nt_wheel` consumes the **IQS7222A's finished `Slider Position`**, not channels: the chip's Slider UI (datasheet §6) is a 4-element self-capacitive slider that reports an interpolated 1-D position `0..Slider Resolution`, and it **already filters that position on-chip** by speed (Slow/Static Beta, Bottom Speed, Top Speed — §6.1). So the module deliberately does **no** smoothing of its own: a second low-pass would fight the chip's curve and add a tick of lag on top of it. What is missing from the chip is the circular layer, and that is the whole module: shortest-arc seam unwrap, detent quantisation, direction-reversal hysteresis, velocity. Integer-only (no trig, no libm, no heap, no globals), so it does **not** inherit decision 3's open float question. It emits signed steps on the fixed `NT_WHEEL_RANGE` grid so `nt_cursor` stays the single source of truth for grid position; `detents` (physical clicks per revolution) is a **runtime** value, because the owner wants the feel to change per screen and live. A detent or period change **rebases** the quantiser — keeps the physical position, re-anchors, emits nothing — rather than snapping, and the absorbed grid disagreement (at most `NT_WHEEL_RANGE/detents - 1` steps) is documented in the header. |
| 15 | Ring decode redundancy | The IQS7222A performs the 4-channel slider decode on-chip and reports a finished position, so its slider UI makes `nt_ring`'s own 4-channel circular-centroid decode (decision 6) **redundant for this hardware**. Whether to **delete `nt_ring` is left OPEN** for the owner: this change neither deletes nor modifies it, and `nt_wheel` does not depend on it. Until that is decided both surfaces exist and neither is authoritative. |
| 16 | No radius | The slider is **one-dimensional**. There is no `(x, y)`, no annulus, no radius and no `withinWheel` hit test anywhere in this library — "touching the centre hole" is simply an absence of touch (Busy low). A radial model would be invented geometry, not measured geometry. |
| 17 | Click source | **Detent edges are the click source; the click itself is a platform concern.** `nt_wheel` reports the step and never plays anything — audio output is the platform layer's, behind the same shim as the sensor transport. Reference behaviour to reproduce there: Apple's web player fetches a click sample and plays it at **gain 0.3** with a **50 ms minimum gap** between clicks, so a fast spin cannot machine-gun the sample. |
| 18 | Detent uniformity vs. grid range | **OPEN, owner.** `NT_WHEEL_RANGE` is 96 (fixed, shared with `nt_cursor` and the ring artwork). Detent counts that divide 96 are uniform; counts that do not (7, 10, 20, ...) cannot be, and `nt_wheel` carries the remainder so the result is monotone but non-uniform. Making arbitrary counts uniform requires a divisor-rich grid (96 -> 1440 divides by 2,3,4,5,6,8,9,10,12,...), which is a one-constant change in this library but a real change to the artwork and firmware contract. **NOT decided here and NOT implemented in this change. Do not modify `NT_WHEEL_RANGE`.** |
| 19 | Two representations, one polar model | The polar model ships **twice**: `nt_polar.h` (float degrees, `expf`, `dt_ms` per call) and `nt_polar_i.h` (BAM16 angles, Q16 per-tick alpha, no libm, no float, no heap). Decision 3 is **not** settled by this — what is settled is that a consumer whose core is integer-only by invariant (`leafos`, `AGENTS.md` §2) does not have to re-derive the polar noun in its own tree to get it. That re-derivation existed (`lk_polar_*` in leafos `src/tick.c`) and four polar scenes pinned frame hashes on it, so the port is a **lift**: same expressions, same tie-breaks, same shift direction, same init state, verified identical against the original over 800 000 `(cmd, phi, sel)` states before it was accepted. Concretely, and not to be "improved": wrap folds into `[-half, +half)` with `half = cycle/2`; reselection keeps the **lowest** index on a tie (strict `<`); snap is strict, so `|delta| == snap` moves once more, and arrival assigns the target **exactly**; the damp is `(int64)delta * alpha >> 16`, an **arithmetic shift** (floor), because a truncating divide moves the settle curve by one BAM and changes frames; steps->BAM is `steps * 65536 / 96`, truncating toward zero. The **hold window is policy and stays out**: the integer twin is *told* its target each tick, so there is no tick counter in its context and two callers can hold different windows over the same model. Storage is 8 `int32_t` words with word alignment so a consumer can overlay it on arena words (the `nt_wheel_t` pattern), pinned by `_Static_assert`. Both representations share the model: item-set window, invisible seam, `(1 - sel) * spacing` parking, init parked on `+spacing` with `sel = 0`. Neither is deprecated; the float twin remains the tuning reference. |

## Tuning table (web-rig values, 2026-10-09)

| Knob | Web | Nautilus default |
|---|---|---|
| wheel gain | 0.04°/px | `gain_wheel = 0.04` |
| drag gain | 0.06°/px | `gain_drag = 0.06` |
| damp | stiffness 22/s, settle threshold 0.1° | `stiff`, `settle_deg`, `nt_polar_step` |
| release debounce | 35ms | host-side |
| damp | stiffness 22/s, settle threshold 0.1° | `stiff`, `settle_deg`, `nt_polar_step` |
| menu spacing | 24° (web; lib takes any) | struct field |
| cursor grid | 96 steps, 8px/step | `NT_WHEEL_RANGE`, `NT_WHEEL_PX_PER_STEP` |
| gesture hold | 500 ms | `hold_ticks = 30` (60 Hz ticks; fires when `held >= 30`) |
| gesture slop | — | `slop_steps = 2` steps (7.5°; 1 step is contact wobble, 3 is deliberate) |
| gesture flick | — | `flick_min_steps = 0` — **disabled pending an owner number** (O-N2). Proposed: 8 over `NT_GESTURE_FLICK_WINDOW = 6` ticks = 1.33 steps/tick = 300°/s, ~2.5× a detent-by-detent scroll |
| gesture velocity window | — | `NT_GESTURE_FLICK_WINDOW = 6` samples = 100 ms; long enough to smooth one-tick jitter, short enough that a stopped finger kills the flick |
| wheel period | — | `NT_WHEEL_PERIOD_DEFAULT = 0` — **UNCONFIGURED, owner supplies.** `period` IS the sensor's Slider Resolution (IQS7222A `Resolution` = 8-bit value × 16); it is read from the same configuration that writes it, and this library must never hold an independent copy. An unconfigured wheel is inert, never a division by zero |
| wheel detents | — | `NT_WHEEL_DETENTS_DEFAULT = NT_WHEEL_RANGE` (96, i.e. one grid step per click). Runtime per screen via `nt_wheel_set_detents`; counts dividing 96 are uniform, others are monotone but non-uniform (decision 18, OPEN) |
| wheel hysteresis | — | `NT_WHEEL_REVERSAL_DEFAULT = 0` — **OFF**, following the flick precedent: a dead band is UX policy, not a derivation, so the owner supplies the number |
| wheel velocity window | — | `NT_WHEEL_VEL_WINDOW = 6` samples = 100 ms, the same window as the gesture flick test |
| polar (integer twin) spacing | 12° | caller-supplied `spacing_bam` (`2184` BAM for the home menu); the window is `count * spacing` |
| polar (integer twin) damp | stiffness 22/s @ 60 Hz, pre-folded | `alpha_q16 = 20116` — `1 - exp(-22/60)` in Q16, one tick per call |
| polar (integer twin) snap | 0.1° | `snap_bam = 18` (`65536/3600` truncated); STRICT, then assigned exact |
| polar (integer twin) hold window | 100 ms | **caller's**, not the library's: 6 ticks at 60 Hz, applied by passing `phi_cmd` vs `nt_polar_i_park_target()` to `nt_polar_i_tick` |

## Gesture decisions: what was rejected

- **2-D touch points.** The hardware is a single-contact circular slider — one
  contact, one axis. An `(x, y)` API would force the platform to project an
  angle onto a Cartesian plane for nautilus to re-derive the angle from. The
  seam-unwrapped delta is the quantity both ends already compute.
- **Coupling to the cursor, ring or polar state.** The cursor divides by
  `NT_WHEEL_PX_PER_STEP`, truncates a fraction and gates its first whole step,
  so using it as the gesture source would silently drop the first step of a
  press. The polar menu consumes motion; attaching a recognizer to it would make
  the recognizer menu-specific and break the seam rule ("touch decode does not
  know about menus").
- **One file per gesture.** Tap and long-press are the same press in two
  durations, and the highest-risk cases — tap turning into drag, drag turning
  into flick, long-press cancelled by movement — cross gesture boundaries. One
  machine with per-state transition tables is testable; four files would have
  duplicated the driver and hidden the interactions.
- **A sample-count flick threshold.** Velocity is steps per tick, so the window
  stores ticks. A count threshold would call a slow three-sample drag a flick.
- **Replaying motion on events.** The caller owns the deltas; an event that
  carried them again would invite double-application.
