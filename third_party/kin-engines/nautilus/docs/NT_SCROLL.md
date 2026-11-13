# NT_SCROLL — velocity staging, exponential gain, contextual index mode

Status: **implemented** in nautilus 0.5.0 (`nt_scroll.h` / `nt_scroll.c`; every
§7 gate plus the two additions is a CTest name). The contract below is
authoritative, and every threshold in it remains PROVISIONAL and unmeasured —
see §8. Contradictions found while implementing are recorded, not silently
resolved, in §9. INTEGER ONLY.

`nt_wheel` answers *how far the finger turned and how fast*. It does not answer
*how far the content should move*. That gap is this module: a rotary input that
feels precise when turned slowly and covers a library when spun hard.

Three behaviours, taken from the 2001 device this input is modelled on:

1. **A slow, light turn moves one item at a time.** No acceleration, no
   smoothing, no minimum delta: one detent is one item.
2. **A fast turn accelerates faster than the finger does.** The response is
   *super-linear*: scroll distance is the product of the finger's speed and a
   gain that itself rises with speed, so the speed curve is quadratic in the
   finger's velocity, not linear.
3. **Past a threshold the view stops being a list.** A long catalogue cannot be
   traversed item-by-item at any speed, so the view collapses to a single large
   index glyph (the initial of the range being crossed). This module reports
   *when* that happens; what it looks like is the renderer's problem.

## 1. Units, and why they are not detents

`nt_wheel_velocity` is in **slider position units per tick**, which depends on
the chip's `Slider Resolution`. A threshold expressed in those units would be a
different threshold on a different panel for the same finger.

So velocity enters this module as a **rate in permille of a revolution per
tick**: `v_pm = velocity * 1000 / period`. 1000 means "one full turn per tick".
The caller owns the division (it already knows `period`), and this module never
sees a hardware constant.

Ticks are the caller's tick. Nothing here reads a clock.

## 2. Stages: a doubling ladder with hysteresis

`stage` is an integer index into a doubling ladder. Entry thresholds and gains:

| stage | enter at `v_pm` ≥ | gain |
|---|---|---|
| 0 | — | 1 |
| 1 | 8 | 2 |
| 2 | 16 | 4 |
| 3 | 32 | 8 |
| 4 | 64 | 16 |
| 5 | 128 | 32 |

- Entry thresholds **double** and gains double with them, so content speed
  rises with the square of finger speed. That is the super-linear feel, and it
  is a property of the two ladders multiplying — not a tuning fudge.
- **Exit is at three quarters of entry** (`v_pm * 4 < enter * 3`): a finger
  hovering exactly on a threshold must not oscillate between two gears. This is
  the same reasoning as `nt_wheel`'s direction-reversal hysteresis, and it is
  equally load-bearing: `text-free` chatter at a threshold is a bug the user
  hears as stutter.
- Stage only ever moves **one step per push**. A velocity spike cannot skip a
  gear, because skipping would be a visible jump.
- **Decay is the caller's ticks**: after `NT_SCROLL_DECAY_TICKS` with no push,
  stage falls by one per push until 0. A push with `steps == 0` and no
  velocity still counts as time passing.

## 3. Steps accumulate in a carry, so no motion is lost

```
acc += steps * gain            /* gain = 1 << stage */
out  = acc / divisor           /* truncating toward zero */
acc -= out * divisor
```

`divisor` is the caller's steps-per-item (a 96-detent wheel driving a 12-item
ring is `divisor = 8`). The carry is why a slow turn is exact: at stage 0 every
detent moves exactly `1/divisor` of the way and nothing is rounded away, and
crossing a gear boundary mid-turn does not jump or drop a fraction. Rounding
`steps * gain` to whole items per push is the defect this module exists to
prevent — it is the same class of bug as a pixel-truncated pen.

## 4. Index mode: entry, dwell, exit

`fast` is a **hysteresis + dwell** state machine, not a threshold test:

- **enter** when `stage >= NT_SCROLL_INDEX_STAGE` **and** the caller says the
  remaining list is at least `NT_SCROLL_INDEX_MIN_ITEMS` long. A five-item menu
  must never collapse to a letter index — there is nothing to index.
- **hold** for at least `NT_SCROLL_INDEX_DWELL` pushes once entered, regardless
  of speed. The view must not flicker back to a list between two fast flicks;
  a dwell is the difference between "designed" and "buggy".
- **exit** when `stage < NT_SCROLL_INDEX_STAGE - 1` for `NT_SCROLL_INDEX_DWELL`
  pushes *after* the dwell has elapsed.

The glyph to display is `index_of(out_delta)` — the module reports the range
entered, never the character. Selecting a glyph is font work, not model work.

## 5. Click cadence

The audible detent click is a **platform** concern (decision 17), so this module
does not play anything — but the cadence is model state, because it must stay
in step with the gain or the device sounds broken:

```
click_ticks = max(NT_SCROLL_CLICK_MIN, NT_SCROLL_CLICK_BASE >> stage)
gap_pm      = click_ticks * 1000 / NT_SCROLL_CLICK_BASE   /* for pitch/gain */
```

`gap_pm` lets a platform sharpen or brighten the click as the cadence shortens
without re-deriving the ladder. At stage 5 the click is `BASE >> 5` — the
"accelerating click" the original device is remembered for.

## 6. Verbs

```c
void     nt_scroll_init(nt_scroll_t *s, int divisor, int model);
int      nt_scroll_push(nt_scroll_t *s, int steps, int32_t vel_pm,
                        int remaining_items, unsigned dt_ticks);
int      nt_scroll_out(const nt_scroll_t *s);      /* items this push */
int      nt_scroll_stage(const nt_scroll_t *s);
int      nt_scroll_gain(const nt_scroll_t *s);
int      nt_scroll_fast(const nt_scroll_t *s);
int      nt_scroll_click_ticks(const nt_scroll_t *s);
int32_t  nt_scroll_gap_pm(const nt_scroll_t *s);
```

`model` selects the ladder shape (`NT_SCROLL_MODEL_STAGES` = the discrete gear
ladder above; `NT_SCROLL_MODEL_CONTINUOUS` = `gain` interpolated within a stage,
for a device with no audible click to mask the transition). Both are recorded
because the 2001 patents covered **both** "distinct stages or continuous
increments", and the choice is a feel decision, not a correctness one.

Storage is caller-owned, int32 only, no pointers, `NT_SCROLL_CTX_WORDS` words,
with `_Static_assert` tripwires — the same pattern as `nt_wheel`.

## 7. Gates

- `scroll-gain-ladder` — gain is exactly `1 << stage` at every stage, and the
  entry thresholds double. A linear ladder fails this.
- `scroll-hysteresis` — a velocity oscillating on a threshold produces **zero**
  stage changes over 200 pushes; with hysteresis disabled the same input
  produces churn. (Positive control: the test must show both numbers.)
- `scroll-carries` — `divisor` steps at stage 0 move exactly one item, and
  `1` step repeated `divisor` times moves exactly one item: no drift over 960
  pushes, no lost fraction at a gear boundary.
- `scroll-superlinear` — doubling the finger's velocity at least triples the
  items moved. The claim is *super-linear*, so the test asserts the second
  difference, not just "faster moves more".
- `scroll-index-dwell` — entering index mode and then dropping to stage 0 for
  `DWELL-1` pushes stays in index mode; the `DWELL`-th leaves it. A short list
  never enters.
- `scroll-one-gear-per-push` — a jump from stage 0 to stage 5 takes five pushes.
- `scroll-click-cadence` — `click_ticks` is monotone non-increasing in stage,
  never below `CLICK_MIN`, and `gap_pm` is consistent with it.
- `scroll-determinism` — two runs of the same `(steps, vel_pm, dt)` sequence
  produce identical context bytes; no wall clock, no RNG, no heap.

## 8. Open

- **Every threshold here is PROVISIONAL and NOT MEASURED.** They are set from
  the shape of the response (doubling, hysteresis at ¾, one gear per push), not
  from a finger on the IQS7222A. The ladder is runtime-configurable for exactly
  this reason; the defaults must not be quoted as tuned.
- Whether the gain should apply to `steps` or to the *time* axis (i.e. accelerate
  the settle instead of the distance) is unresolved; distance is what the 2001
  device did.
- Inertia after release (a flick that keeps moving) is **not here and not
  planned**: the original was direct. If it is ever added it belongs in this
  module, not in the caller, or the two will disagree about where the list is.

## 9. Implementation notes — where this contract was wrong or underspecified

Recorded here (not silently resolved in code) so a reader of the contract and a
reader of the implementation cannot disagree. Each one states the choice made.

1. **§6 "int32 only / NT_SCROLL_CTX_WORDS words" vs §3's carry.** The carry and
   `steps * gain` genuinely need 64 bits, so both are `int64_t` — but only as
   LOCAL temporaries. Every stored field is an `int32_t`, and the carry is
   stored as its Q8 remainder, which is provably `< 256 * divisor` and therefore
   fits int32. The word overlay survives; no 64-bit member exists.
2. **§3's formula vs the CONTINUOUS model (§6).** A whole-item accumulator
   cannot express a fractional gain without rounding on every push, which is the
   very defect §3 forbids. The accumulator is therefore held in Q8
   (`acc_q8 += steps * gain_q8`, `out = acc_q8 / (256 * divisor)`), which is
   §3's formula with 256 multiplied through both sides: same `out`, same carry,
   still exact.
3. **§4 gives two dwell rules and only one counter can have them.** "Hold for at
   least DWELL pushes once entered, regardless of speed" and "exit when stage <
   INDEX_STAGE - 1 for DWELL pushes after the dwell has elapsed" are the same
   rule seen from both ends *because* the ladder moves one gear per push: the
   counter counts pushes whose RESULTING stage is below the band, and the
   minimum hold then follows from the gear rule. "Regardless of speed" is
   therefore true inside the band (stage == INDEX_STAGE - 1 holds it forever,
   gated) and false below it — it cannot be true there, or the exit could never
   happen.
4. **§4 names `index_of(out_delta)` but §6 provides no verb for it.** No verb was
   added: the caller applies its own glyph function to `nt_scroll_out()`.
5. **§7 `scroll-superlinear` cannot be satisfied as literally worded.** "Doubling
   the finger's velocity at least triples the items moved" only holds if the
   steps per push also double, because velocity is a rate — at a fixed tick a
   faster finger travels further. The gate therefore scales `steps` with
   `vel_pm` and says so. Separately, the plain equal-spacing second difference
   cannot be positive pointwise on a step ladder (it is negative just above a
   rung), so the gate asserts the geometric second difference normalised
   against the linear baseline's own value of the same expression.
6. **§2's decay and §2's exit rule collide at zero velocity.** Under the exit
   rule alone, `v_pm == 0` puts the finger below 3/4 of every threshold, so the
   stage would fall one gear per push immediately; §2 also says it falls only
   after DECAY_TICKS of *no push*. Resolution: a push with velocity or steps is
   active and uses the exit rule; a push with neither is time passing and uses
   the saturated decay counter, one gear per push once it is reached.
7. **§7's hysteresis gate needs a disabled-hysteresis control that §6's API has
   no way to select.** Rather than add a ninth verb or a `#ifdef`, the ratio is
   two public fields (`hyst_num`/`hyst_den`, default 3/4; 4/4 = off), following
   the `nt_wheel`/`nt_polar_i` "a tunable is a public field" precedent. Same
   treatment for the ladder base (`enter_pm`).
8. **No spelling for a live `divisor` change.** Changing it needs the carry
   rebased (it is a remainder of the old divisor), which is real work and a real
   decision — so it is init-only, and the README states "re-init per screen"
   instead of inventing a setter here.
9. **`version.h` does not exist.** The version lives in the umbrella header
   `include/nautilus/nautilus.h`, which `CMakeLists.txt` parses; bumped 0.4.0 ->
   0.5.0 there.
10. **There is no SIMD preset.** `CMakePresets.json` defines `host-debug` and
    `host-release` only; both are gated.
