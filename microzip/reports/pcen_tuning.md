# PCEN, restored — in the log domain, and tuned on what it is for

`reports/frontend_decision.md` records why PCEN was removed: the literal §5
formula, in fixed point, collapsed **92% of its output to exactly zero**. That
was a real measurement and it still stands. What follows does not undo that
decision; it takes the same two things PCEN does and computes them where this
frontend is already exact.

## The reformulation

§5's PCEN is

```
M_t = (1-s)·M_{t-1} + s·E_t
Y_t = (E_t / (eps + M_t)^alpha + delta)^r - delta^r
```

Two operations, both hostile to integers: a **per-bin division** and a
**fractional power**. Take the logarithm first and both become operations the
frontend already performs exactly:

| PCEN term | log domain | cost here |
|---|---|---|
| AGC `E / (eps+M)^alpha` | `log E − alpha·log M` | a multiply and a subtract |
| compression `(·+δ)^r − δ^r` | soft knee | a compare and a shift |

The smoother `M` is the per-bin running mean the frontend already maintained,
so **PCEN adds no state and no table** — it is three constants and six lines in
`frontend.c`.

```
centred = logmel − (mean · ALPHA_Q8) >> 8      alpha = 1.0 → 256
mean   += (logmel − mean) >> CMN_SHIFT         CMN_SHIFT = PCEN's s
y       = (centred · GAIN) >> SHIFT
|y|     = |y| > KNEE ? KNEE + ((|y| − KNEE) >> COMPRESS) : |y|
```

`ALPHA_Q8 = 256` with the knee disabled reproduces the previous log-mel + CMN
output **bit for bit**. That is deliberate: the old behaviour is a point in the
new parameter space, so this could be landed without taking anything on faith,
and `tests/host/test_frontend.c` holds C and Python to the same answer either
way (0/2560 bins mismatched).

## What it was tuned against

The previous constants were swept on one metric — how much of the int8 range
the features used. That is necessary and nowhere near sufficient for a portable
device with a MEMS mic. `tools/pcen_sweep.py` measures three things over real
LibriSpeech audio, 180 parameter combinations, one FFT pass:

| metric | what it means |
|---|---|
| **drift** | mean \|feature delta\| for the same clip at −18 dB and +12 dB. Level invariance is PCEN's entire purpose: a talker at arm's length and at 2 m must not look like two different corpora. |
| **d′** | separability of speech frames from noise-only frames, in standard deviations, using the statistic a gate head keys on. This is "eliminate silence and noise accurately" as a number. |
| range use | std, clipped %, nonzero % — the old criteria, kept so a winner cannot quietly wreck them. |

Ranked by drift/d′, because a frontend that is not level invariant costs
accuracy on every recording made at a different distance, and no threshold
downstream recovers it.

## Result

| | drift | d′ | std | clipped | nonzero |
|---|---:|---:|---:|---:|---:|
| shipped log-mel + CMN | 22.29 | 2.10 | 34.6 | 0.12% | 92.8% |
| **PCEN, chosen** | **15.87** | **2.17** | 26.4 | **0.00%** | 92.9% |

`ALPHA_Q8 = 256`, `KNEE = 32`, `COMPRESS_SHIFT = 1`, `CMN_SHIFT = 5`.

**29% less level sensitivity, slightly better speech/noise separation, and
clipping eliminated.**

## The finding the sweep was not set up to produce

**alpha wants to stay at full AGC.** Every combination with `alpha < 256`
ranked below its `alpha = 256` twin.

The reason is worth writing down, because it corrects how the old frontend was
described: subtracting a per-bin running *log* level **is** PCEN's AGC with
alpha = 1. The frontend that was called "log-mel + CMN" already had PCEN's
first half and nobody had noticed. What it was genuinely missing was the
**compression**, and that is where all of the level invariance comes from —
loud frames are exactly the ones the knee acts on.

So the honest summary is not "PCEN was added back". It is: the AGC half was
already there under another name, the compression half was missing, and putting
it back is worth 29% on the metric that matters for a handheld device.

`CMN_SHIFT` moved 6 → 5, a ~0.3 s adaptation window instead of ~0.6 s. That is
PCEN's `s`, and the faster smoother is what makes the AGC track a talker who
turns their head.

## What this is not

This is **log-domain PCEN**, a documented variant, not the literal §5
expression. It gives the same two behaviours; it does not give the same
arithmetic, and a paper's PCEN constants will not transfer to these three.
§5's own fallback clause is what permits this, and the numbers above are the
argument for it.

One consequence must not be lost: **features changed, so any model trained on
the old ones is invalid.** That is exactly the failure that put PCEN in
`frontend_decision.md` in the first place — a device running one frontend
against a model trained on another. The CTC model is being trained on these
features from the start; the KWS checkpoint predates them and would need a
retrain before it means anything again.
