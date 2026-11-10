# KIN-ASR v2.2 — Frontier Build Specification

**Read this file completely before writing any code.**

**v2.2 (2026-08-14) — data revision.** §11.2 was rewritten end to end. v2.1's data plan
was inherited from v1.0 and never audited; it was the last section of the spec still
reasoning in *hours* rather than in *evidence*. The changes that alter what gets built:

| # | v2.1 said | v2.2 says | Why |
|---|---|---|---|
| 5 | Layer 2 target **50 000 h**, committed in advance | **A data ladder** (§11.2.4) — 1 k → 3 k → 10 k → 30 k h, stop at the first rung where WER flattens | A strategically selected **5%** subset beat a full 100 k-h corpus by up to **36.8% relative WER** on target domains, for capacity-constrained CTC models ([arXiv:2603.05819](https://arxiv.org/abs/2603.05819)). At 1.5 M params the training set is a budget, not a reservoir. |
| 6 | Layer 2 = Libri-Light audiobooks + VoxPopuli parliament | Layer 2 = **Emilia-YODAS** (92 200 h EN, CC BY 4.0, podcasts/talk shows/interviews) + Libriheavy for read speech | v2.1 §11.2.2 named domain mismatch as "the real data risk" and then named no fix. Neither v2.1 source resembles note dictation. This one does, and it is cleaner licensing besides. |
| 7 | Variety was implicit | **§11.2.3 coverage table** — style, accent/L1, acoustic condition, speaker — with a named source and a named eval set per bucket | The strongest public model scores **19.7% on EdAcc against 2.7% on test-clean** ([arXiv:2303.18110](https://arxiv.org/abs/2303.18110)). Unspecified coverage is coverage that silently does not happen. |
| 8 | Eval = test-clean | **§11.2.10 eval suite** — 11 sets, per-bucket WER, note-style set is the gate | Every failure in §20.2 was ultimately measured against one number on one corpus. |

Also in v2.2: contamination gates (§11.2.8), Layer 4 raised with duration and
speaker-embedding checks (§11.2.7), ablations **D1–D3**.

**§11.2 was then audited on the same two axes as v2.0, and revised again.** The audit
found the section's structure sound and its evidence handling not — most importantly that
row 5's citation was measured at **99 M parameters**, not at a scale comparable to ours,
and that the first draft said otherwise. The ladder now rests on that paper's Table 2
(random 5% ≈ full corpus), which transfers downward far better than its selection
headline. Corrections that change what gets built:

| # | First v2.2 draft said | Now | Why |
|---|---|---|---|
| 9 | CORAAL is per-use-agreement, evaluation only → AAE coverage is an unfillable gap | **CORAAL is CC BY-NC-SA 4.0, free, and a training source** | The constraint was fabricated. It foreclosed the fix for the spec's own worst-documented bias (§11.2.3). |
| 10 | "Stop at the first rung where the WER curve flattens" | **Confirm one rung past any plateau**; a plateau may be *capacity*, not data | OLMoASR's 74 M curve plateaus over 4× and then improves 1.5% again. |
| 11 | Run §11.2.4 steps 1–4 ourselves (3–6 days) | **Take Granary's published manifests**; re-transcription is **13–16 days** | RTFx 145.5 × 172 200 h × two passes ÷ 8 GPUs. The draft's estimate only held by not doing the work it specified. |
| 12 | Simulate "the device's own microphone response" | **BLOCKED — no microphone is specified anywhere**; parameterised stand-in until one is | An augmentation was written against a component that does not exist (OQ29). |

Plus: Earnings-22 is CC BY-SA 4.0 (not "unverified"), Common Voice left HuggingFace in
October 2025, six corpora sit on both the training and eval lists with no gate excluding
their test splits, and no text normaliser was pinned. Full trail in §20.5.

**v2.2 trainability pass.** Training cost was made a first-class design axis. Changes
that alter what gets built:

| # | Was | Now | Why |
|---|---|---|---|
| 13 | C6: frame-level KL is mandatory | **C6 amended — frame-KL is ablation-gated (KD1)**; sequence distillation stays locked | §11.3 concedes Teacher B needs an encoder no one has released (causal, 160 ms lookahead, **12.5 Hz**). An unbounded project was gating the build to enable one loss term. |
| 14 | Teacher A: "Whisper large-v3 or Parakeet TDT" | **Parakeet TDT 0.6B v3 is the default**, Whisper the fallback | RTFx **3330 vs 146** at **6.32% vs 7.44%** WER — 23× faster *and* more accurate. Pseudo-labelling: 12.3 days → ~13 h. §11.2.5's correlated-error rule already pointed here. |
| 15 | §13 said pseudo-label + curate = 3–6 days | **Three priced routes**; ladder rungs **warm-started**; critical path **~21 days vs ~45** | The 3–6 days was the pre-audit figure; the correction reached the changelog in this revision but never reached §13's own table. |
| 16 | §13 had no storage line | **~19.8 TB decoded, ~5–10 TB download**, arithmetic shown | Sharded streaming is mandatory, not stylistic: the decoded corpus does not fit on ordinary hardware. |

| 17 | §13's day figures read as GPU estimates | **They are dataloader estimates** — one D2 epoch is 7.85 PFLOP ≈ **4 min on one A100** | 2–4 days on 8× A100 implies ~5 000 epochs. Precomputed int8 mel (288 GB at D2) replaces per-epoch decode+mel of 1.15 TB. |
| 18 | Teacher B's cost was "2–4 days" of training | **A live teacher forward is ~67× the student's whole fwd+bwd**; cache **top-8 logits (14.4 GB at D2)** | A ~315 M teacher makes the loop ~98.5% teacher. §13's per-rung figures were never consistent with C6 as written. |
| 19 | Student runs specified as 8× A100 | **One job per GPU, eight at once**, for everything in §16.1 | DDP all-reduce is 6 MB/step against a microsecond step. §16.1's **14 ablations** had no budget line at all. |
| 20 | §11.1 said "retrain from scratch" without qualification | **Loss-composition changes retrain; ladder rungs warm-start**; steps 3–4 marked KD1-gated | §13's schedule depends on the distinction and §11.1 did not draw it. |

Also recorded in §13: why discrete speech tokenizers (SpeechTokenizer, WavTokenizer) do
**not** reduce any of these costs, so the question is not reopened. And a standing
instruction — **measure per-step time and dataloader wait before optimising anything**;
every figure in §13 is derived rather than observed, which is how "3–6 days" survived two
audits.

**v2.1 (2026-08-14) — post-audit revision.** v2.0 was audited against the literature
and by execution before any of it was built. Both audits found the architecture sound
and the core arithmetic exact, and found four load-bearing mistakes on top of it. This
revision fixes them. The changes that alter what gets built:

| # | v2.0 said | v2.1 says | Why |
|---|---|---|---|
| 1 | Stage-C lookahead 160 ms | Lookahead on the **last block only** | Right context through stacked causal convs is **additive**. Four blocks × 2 frames = 640 ms, measured by autograd. C10 was violated by 2.7×. |
| 2 | int4 via `arm_fully_connected_s4`, per-tensor | int4 via `arm_convolve_1x1_s4_fast`, **per-channel** | The same pinned header exposes per-channel int4. v2.0 accepted the worst granularity available for 83% of the model. |
| 3 | Phase-1 float gate 9%, back-solved from a ~1% int4 budget | **Phase 1 measures and sets the targets** | The ~1% figure is Nemotron-**0.6B** (0.17 pp, block-wise 4.5 bpw Q4_K). Extrapolating it across 400× in model size is unsound. |
| 4 | `s ← a·s + b·v`, single `state_shift` | `s ← a·s + (1−a)·b·v` | The v2.0 recurrence overflows int32 above `a = 0.998062`; the training clamp allowed 0.9995. The struct could not express the fix. |

Everything else is correction, not redirection. Full audit trail in §20.

Standalone, offline, adaptive English speech-to-text for the Ambiq Apollo510D Lite.
Gated note-style dictation with on-device speaker adaptation and user-corrected
vocabulary learning.

**Status of v1.0.** `KIN-ASR-v1.0-spec-final.md` remains valid as the record of the
2026-08 decision set and as the source of truth for every section this document does
not supersede. Sections carried forward unchanged are listed in §17. Where the two
disagree, **this document wins**.

**Governing objective.** Maximum accuracy per stored byte. The NVM budget is the
binding constraint on this silicon; compute is not (§10.4). Every architectural
decision below trades compute for weights wherever that trade is available.

---

## 0. Prime directives

Carried from v1.0 with two amendments (3′ and 8, new).

1. **Never invent a kernel name or signature.** Every `arm_*` call must be checked
   against the pinned `Include/arm_nnfunctions.h` before use. v1.0 §4 lists the
   verified subset and remains authoritative.
2. **No dynamic allocation after init.** No `malloc`, `free`, `new`, VLA, or
   `alloca` in any file under `src/`. CI-enforced.
3. **Phase gates are hard.** Do not begin Phase N+1 until Phase N's acceptance
   criteria are met and recorded in `reports/`.
   **3′ (amended).** Exactly two hand-written MVE kernels are authorized (§5.2).
   A third requires a written amendment to this spec. Each authorized kernel ships
   with its own bit-exactness test vectors and a scalar reference implementation
   compiled in debug builds.
4. **Every number in this spec is a hypothesis until measured on target.**
   This applies with full force to §7's accuracy targets, which are extrapolations,
   not results.
5. **The reference implementation is Python.** The C build must be bit-exact against
   it, layer by layer. This survives the move to a recurrent state (§6.3) because
   every nonlinearity in the recurrence is a lookup table.
6. **Adaptation must never make things worse.** At cold start the adapter is a
   passthrough. A user who never speaks gets identical accuracy to baseline.
7. **Phonetic first, correct later.** Unknown words are rendered as the system's
   best phonetic guess. The user teaches correct spellings over time.
8. **(New) Every trained weight must earn its byte.** Any block, head, or table
   that cannot be shown to improve WER by more than the same bytes spent on
   encoder depth is removed. §16 is the ordered list of what goes first.

---

## 1. Locked constraints

These are decided. They are not open questions and are not to be relitigated during
implementation. Changing one requires a spec amendment with a recorded rationale.

| # | Constraint | Value | Rationale |
|---|---|---|---|
| C1 | Neural weights + quantization constants | **≤ 1 020 KiB** (target 958 KiB) | Fills the §10.1 NVM headroom. Accuracy-first inside a fixed 2 MB image. |
| C2 | Trainable parameters | **1 524 646** (hard ceiling 1.60 M) | Falls out of C1 at the §10.1 int4/int8 mix. Verified against the built model, not hand-derived. |
| C3 | Hand-written MVE kernels | **exactly 2** (§5.2) | Buys the recurrence and the int4 rotation; nothing else. |
| C4 | Everything else maps to verified `ns-cmsis-nn` | mandatory | v1.0 §4 API surface. Prime directive 1. |
| C5 | Arithmetic | **integer only**, float API disabled | Unchanged from v1.0. |
| C6 | Distillation | **sequence pseudo-labels mandatory; frame-level KL ablation-gated (KD1)** | §11.3. **Amended v2.2.** Sequence distillation is the largest accuracy-per-parameter lever and stays locked. Frame-level KL requires Teacher B, and §11.3 concedes no pretrained encoder outputs at 12.5 Hz — so it is an encoder-modification project of unbounded duration sitting on the critical path to enable one loss term. It must earn its cost before it gates the build. |
| C7 | Encoder recurrence | **gated diagonal SSM** (§6.3), not SVDF | Reverses v1.0 §16. See §2.2. |
| C8 | Primary decoder | **CTC + pruned n-gram shallow fusion** | §8. Transducer is an evaluated alternative (A4), not a baseline. |
| C9 | Vocabulary | **512 tokens** (1 blank + 511 unigram wordpieces) | Preserves v1.0 §7.4, §8 machinery. |
| C10 | Algorithmic latency | **≤ 250 ms** (25 ms frame + 160 ms lookahead on the **final Stage-C block only** + margin) | Spends part of the 500 ms streaming budget on accuracy. Lookahead compounds across stacked blocks — see §6.4. |
| C11 | Bit-exactness | Python integer reference ≡ C, every layer | Prime directive 5. Applies to the custom kernels. |
| C12 | Training compute | Colab = development and ablations only | Real runs off-Colab (§13). |
| C13 | Feature front end | 80 mel bins (was 64) | Standard for ASR; matches teacher feature space (§11.3). |

**What "lowest weights for maximum intelligence" resolved to.** Not a smaller model
than v1.0 — the *same* ~1 MB, spent far better. v1.0's full model was ~872 KiB of
neural weights built from SVDF blocks trained on pseudo-labels. v2.0 spends ~955 KiB
on a gated-SSM encoder trained with full two-teacher distillation and int4 QAT. The
weight budget is flat; the expected accuracy is not.

---

## 2. Evidence base (2026)

Everything in this section is external evidence, gathered 2026-08-14. It justifies
the reversals in §1. It is not itself a measurement on our target — see prime
directive 4.

### 2.1 What a ~1 MB model can be expected to do

The relevant reference point for tiny specialized ASR is the Moonshine work: at
**27 M parameters**, monolingual models trained on a balanced mix of human-labeled,
pseudo-labeled, and synthetic data reach error rates **~48% lower than a comparably
sized Whisper Tiny**, outperform the 9× larger Whisper Small, and in most cases match
the 28× larger Whisper Medium
([Flavors of Moonshine, arXiv:2509.02523](https://arxiv.org/abs/2509.02523v1)).

Two things follow. First, the *data recipe* — not the parameter count — is what
separates a good tiny model from a bad one. Second, we are an order of magnitude
below Moonshine at ~1.5 M parameters, so we should expect materially worse absolute
WER and should not pretend otherwise. §15 sets targets accordingly.

On the deployment side, quantization-plus-fusion work on streaming ASR reports
holding **within ~1% absolute WER of the full-precision baseline** using int4
k-quant with mixed precision and operator fusion
([Pushing the Limits of On-Device Streaming ASR, arXiv:2604.14493](https://arxiv.org/abs/2604.14493)).
Sensory's production Cortex-M55 work is the existence proof for our size class:
quantization and Helium optimization took a TrulyNatural model from **17 MB to
1.6 MB**, with configurations documented from 1 MB down to 40 KB
([Arm / Sensory case study](https://armkeil.blob.core.windows.net/developer/Files/pdf/case-study/sensorys-trulyhandsfree-and-arms-cortex-m55.pdf)).
A ~1 MB ASR model on this class of part is not speculative.

### 2.2 Why SVDF is replaced (reversing v1.0 §16)

v1.0 §16 put "Mamba/SSM" out of scope. That was the right call for v1.0's risk
posture and is the wrong call now, for a specific reason: **SVDF already is a state
space model** — a diagonal, non-selective, finite-impulse-response one. Its
recurrence is a length-`m` ring buffer per unit followed by a learned temporal
combination. Adopting a gated diagonal SSM is therefore not a new paradigm; it is
removing three restrictions from a block we already build.

The gains are concrete, and two of them are memory, not accuracy:

- **State cost.** SVDF state is `d × m` per block (v1.0 budgeted 96 KiB of SRAM).
  A diagonal SSM state is `d × N` with `N` = 4–8, not `m` = 16–40. §10.3 shows the
  drop to ~46 KiB.
- **Effective memory.** A decaying pole has unbounded receptive field; an FIR window
  is capped at `m` frames.
- **Selectivity.** Input-dependent decay is the change that moved SSMs from
  competitive to state-of-the-art
  ([Gated DeltaNet, ICLR 2025](https://openreview.net/pdf?id=r8H7xhYPwz);
  [Samba-ASR, arXiv:2501.02832](https://arxiv.org/pdf/2501.02832)).
  Mamba encoders for streaming ASR with controllable lookahead are established
  ([Mamba for Streaming ASR with Unimodal Aggregation, arXiv:2410.00070](https://arxiv.org/pdf/2410.00070)).

We take the **Mamba-2 simplification: scalar decay per head**, not per channel. It is
cheaper, it quantizes far better (one Q15 value per head per frame instead of `d`),
and Mamba-2 is interpretable as an xLSTM variant with tied input and forget gates
— i.e. the simplification is principled, not just a shortcut. We do **not** take the
delta-rule / matrix-state line (Gated DeltaNet-2 and successors): a `d × d` state is
unaffordable in 2 MB of SRAM, and the delta rule's advantage is associative recall
over long contexts, which is not the bottleneck in note dictation.

### 2.3 Why int4 with rotation

Rotation-based quantization (QuaRot, SpinQuant) multiplies weights and activations by
a Hadamard matrix so that outliers are spread across channels, reducing kurtosis and
making low-bit quantization far less lossy
([QuaRot, arXiv:2404.00456](https://arxiv.org/html/2404.00456);
[SpinQuant, arXiv:2405.16406](https://arxiv.org/pdf/2405.16406)).
For ASR specifically, 4-bit Conformers with **native** quantization-aware training —
integer ops in the training loop, not post-hoc — have been shown lossless at 5× size
reduction with mixed 4/8-bit weights
([4-bit Conformer with Native QAT, Interspeech 2022](https://www.isca-archive.org/interspeech_2022/ding22c_interspeech.pdf)).

Two consequences, both binding on us: QAT must be native and int4 must come **last**
in the training sequence (v1.0 §11.3 already had this right, and it is preserved).
Rotation is authorized as custom kernel #2 but is **gated on ablation Q1** (§16.1) —
if it does not buy ≥ 0.3% absolute WER it is dropped and the kernel budget goes
unspent.

**What we do NOT know, stated plainly (v2.1).** v2.0 carried a chain — "int4 costs
~1% absolute, so a 9% float model lands at 10–11%, so the 12% target has margin." That
chain is broken and has been removed. The ~1% figure is
[arXiv:2604.14493](https://arxiv.org/abs/2604.14493), which is NVIDIA Nemotron-**0.6B**:
600 M parameters, 2.47 GB → 0.67 GB, 8.03% → 8.20% (0.17 pp), using **Q4_K** — a
block-wise format at an effective 4.5 bits per weight, not per-tensor int4. Three
independent reasons it does not transfer to us:

1. **400× the parameters.** A 1.5 M model has no redundancy to absorb quantization
   damage; a 600 M model has a great deal.
2. **A different number format.** Q4_K's super-blocks of 8×32 weights are far finer
   than per-tensor, and finer even than the per-channel scheme §11.4 now adopts.
3. **The wrong direction on the scaling law.** Low-bit degradation grows as model size
   falls and as tokens-per-parameter rises
   ([arXiv:2411.17691](https://arxiv.org/abs/2411.17691)). v2.1's §11.2 pushed ~62 000 h
   through 1.5 M parameters, which *maximizes* that ratio.

That last point deserves to be stated as a design tension rather than buried: **C6
(distill hard) and the int4 constraint push against each other**, and the more
successful the distillation, the more quantization may cost. v2.0 held both as
independent wins and never noticed. Phase 1 now measures the interaction directly
(§3, probe P1) before any large-corpus compute is committed.

**v2.2 does not dissolve this tension, and an earlier draft of §11.2 wrongly claimed it
did.** The data ladder (§11.2.4) reduces *unique hours*; this scaling law is in *training
tokens*. Cutting the corpus while holding training steps fixed leaves tokens unchanged
and simply repeats each hour more often. The two quantities are only equal if step count
falls with corpus size, which is not what the ladder specifies. **P1 remains the only
thing that settles this**, exactly as v2.1 had it — see §11.2's closing paragraph for the
retraction in full.

### 2.4 Why full distillation

Distil-Whisper established the pattern: large-scale pseudo-labelling with a
WER-based filter against ground truth
([arXiv:2311.00430](https://arxiv.org/pdf/2311.00430)); uDistil-Whisper showed the
filtering can be done **label-free** in low-data regimes
([arXiv:2407.01257](https://arxiv.org/pdf/2407.01257)); and distilling a *streaming
transducer* directly from Whisper is a demonstrated recipe
([arXiv:2409.13499](https://arxiv.org/pdf/2409.13499)). Adaptive self-distillation
work reports students matching or exceeding the teacher on some sets
([ASKD-Whisper, arXiv:2601.19919](https://arxiv.org/html/2601.19919)).

The catch that shapes §11.3: an encoder-decoder teacher has no frame alignment, so it
can supply sequence-level supervision but **not** frame-level KL. That is why we use
two teachers, not one.

**Teacher A is Parakeet TDT, not Whisper — and the reason is now twofold (v2.2).**
§11.2.5's correlated-error constraint already ruled out a Whisper-family Teacher A if it
is to filter Emilia, whose shipped transcripts *are* Whisper large-v3 output. Throughput
points the same way and much harder: on the Open ASR Leaderboard,
`parakeet-tdt-0.6b-v3` runs at **RTFx 3330 with 6.32% WER** against `whisper-large-v3`
at **RTFx 146 with 7.44%** — roughly **23× faster and more accurate**
([leaderboard](https://huggingface.co/blog/open-asr-leaderboard)). Over the 172 200 h
pool on 8 GPUs, two passes, that is **~13 hours instead of 12.3 days**. Regime note, per
§20.3: RTFx is measured on leaderboard hardware and batching over short-form audio, so
long-form throughput will differ — but not by a factor that changes the decision.

**Frame-level KL is deferred, not deleted (C6 amended, v2.2).** Distil-Whisper,
uDistil-Whisper and arXiv:2409.13499 all establish *sequence*-level distillation; none of
them establishes that a 1.5 M student additionally needs frame-level KL, and §11.3's own
analysis shows Teacher B cannot be assembled from any released checkpoint. Running the
early ladder rungs on CTC + sequence pseudo-labels + §8.4 intermediate CTC takes an
open-ended research task off the critical path and costs nothing if ablation **KD1**
later says the KL term is worth building. This is the §20.3 rule applied to schedule
rather than to citations: measure the load-bearing assumption before spending on it.

Licensing, which is load-bearing for a shipped product: Whisper weights are **MIT**;
NVIDIA Parakeet TDT weights are **CC-BY-4.0**, commercial use permitted with
attribution ([nvidia/parakeet-tdt-0.6b-v3](https://huggingface.co/nvidia/parakeet-tdt-0.6b-v3)).
CC-BY attribution obligations attach to the *model*, and whether they propagate to a
distilled student is a question for counsel, not for this spec. **Action: legal sign-off
on teacher choice before the Phase-2 corpus run**, recorded in `reports/`.

### 2.5 Why CTC stays primary

Transducers beat CTC, but modestly at small scale: 35.6% vs 36.8% WER on a
Libri-Light-10h low-resource comparison, and transducers are harder to train with a
larger memory footprint
([overview of ASR methods](https://www.sciencedirect.com/science/article/pii/S0167639324001225);
[An Overview of Transducer Models for ASR](https://www.assemblyai.com/blog/an-overview-of-transducer-models-for-asr)).
At our budget a transducer head costs ~280 K parameters (§8.3) — 18% of C2 — which
buys roughly two Stage-C blocks instead. CTC also produces the frame alignment that
v1.0 §7.5.1 confidence scoring, §8.1 timestamps, and §8.6 endpointing all depend on.

CTC stays. The transducer is ablation A4.

---

## 3. Phase gates

Three gates, restructured. Phase 0 is unchanged from v1.0 §2 and **must still pass**
before anything here proceeds — with two additions.

### Phase 0 — Feasibility (unchanged, plus 0.4 and 0.5)

v1.0 §2 Phase 0.1–0.3 stand as written. Gate criterion unchanged: **> 150 MMAC/s at
boost → proceed**; 80–150 → reduced model only; < 80 → stop.

**0.4 (v2.1 — a correctness gate, not a performance one).** Hand-write
`kin_glr_scan_s16` (§5.2.1) against the Stage-C shape (`d` 224, `N` 8, `h` 14) and
verify it against `kin_glr_scan_ref.c` bit-exactly, including `vqrdmulhq` rounding
semantics and int32 state headroom over 3 750 frames (5 minutes at 12.5 Hz).
Output → `reports/phase0_glr.md`.

**Do not benchmark it against `arm_svdf_s8`.** v2.0 asked for that comparison and
expected a win, but the comparison is meaningless in both directions:

- It sets the GLR *recurrence* (2·d·N = 3 584 MACs) against only SVDF's *time*
  portion (d·m = 6 144), while `arm_svdf_s8` computes an entire block — feature
  matmul, time combination, and all. Whole block against whole block, GLR is
  **~163.5 K MACs/frame against SVDF's ~117 K**: the replacement is roughly **40%
  more** compute and more parameters. It is justified by memory and modelling, not
  speed, and §2.2 says so.
- The scans total **0.73 of 36.7 MMAC/s — 2% of compute.** Kernel #1's speed is
  irrelevant to RTF. What matters is that it exists at all, because no CMSIS-NN op
  performs a gated diagonal recurrence.

The gate is: it is bit-exact, and the state does not saturate.

**0.5 (new) — FWHT microbenchmark.** Measure a 224-point fast Walsh-Hadamard
transform on int8 with int16 intermediates. Output → `reports/phase0_fwht.md`.
This informs, but does not decide, ablation Q1.

### Phase 1 — Float reference and architecture validation

**No quantization work in this phase.** The purpose is to find out whether the
architecture can reach the accuracy that justifies building it.

Deliverables:

- PyTorch float32 streaming student, exactly the §6 topology.
- Chunked-scan implementation validated bit-for-bit against a sequential reference
  (§12, Cell 6) — this is the float analogue of prime directive 5.
- Tokenizer (512 unigram wordpieces) trained and frozen.
- Two-teacher distillation pipeline running end to end on ladder rung D0 (§11.2.4).
- **The §11.2.10 evaluation suite, complete**, greedy and beam — not test-clean alone.
- **The internal note-style eval set built and frozen** (§11.2.7), including its
  real-recorded portion. Nothing downstream can be evaluated honestly without it, and
  §11.2.4's selection anchors on a held-out slice of it.
- **The §11.2.3 coverage report** for whatever the selection actually produced.

**Gate (v2.1 — measurement, not threshold).** There is no numeric pass mark; see §7 for
why one cannot be honestly set in advance. Phase 1 passes when it has **produced and
recorded** the following, and a human has made a go/no-go call against them:

- Float32 causal student beam WER across the **full §11.2.10 suite**, per-bucket and
  worst-bucket, not just the mean → `reports/phase1_float.md`.
- **Probe P1 — the int4 interaction.** Quantize the Phase-1 model to the §11.4 scheme
  and report the actual WER delta. Run it at ladder rungs D0 (≈1 k h) and D2 (≈10 k h)
  to measure whether degradation grows with tokens-per-parameter as §2.3 warns. This is
  a few GPU-hours and it gates 3–6 GPU-**days** of pseudo-labelling — run it before
  committing to any rung past D2.
- **Gate D — the data ladder** (§11.2.4). Report the WER curve across rungs and stop at
  the knee. Committing to a rung the curve has not justified is the v2.1 failure this
  gate exists to prevent.
- **Probe P2 — the causal penalty on our model.** Same model trained with 0 ms and with
  the §6.4 lookahead. Tells us what the lookahead is buying and whether §16.1 A6 is
  worth its latency.
- **Gate A5 (promoted from ablation).** State-dimension sweep N ∈ {4, 8, 16, 32}
  at Stage C. See §16.1 — this is a Phase-1 gate now, not an optional ablation.
- **Gate S3 — CTC feasibility.** Measured 1st-percentile ratio of output frames to
  target tokens across Layers 1–4 (§8.4). If this approaches 1.0, C9 or the frame rate
  must change before anything else is built.

The old failure mode this replaces: v2.0 would have declared Phase 1 passed at 8.9% and
failed at 9.1%, on a threshold imported from a 600 M model.

### Phase 2 — Quantization, export, and on-target bring-up

- Native QAT: int8 activations and conv/recurrence weights.
- int4 QAT on dense projections **last** (§11.4).
- Ablation Q1 (rotation) run and decided.
- Integer NumPy reference; C executor bit-exact against it, every layer.
- Both custom kernels tested against scalar references.
- RTF, SRAM, and NVM measured on target against §10 and §15.

### Phase 3 — Adaptation, decoder, and product surface

Everything in v1.0 §7 (adaptation Levels 1–5), §8 (output format, ITN), and §10 (UX)
plus the §9.4 drift guard, the §8.2 n-gram fusion, and ablation A4 (transducer).

---

## 4. Repository layout delta

Additive to v1.0 §3.

```
python/
├─ model/
│  ├─ glr.py                    ← gated linear-recurrence block (float + chunked scan)
│  └─ scan_ref.py               ← sequential reference; parity test target
├─ distill/
│  ├─ pseudo_label.py           ← Teacher A: sequence-level transcription + filtering
│  ├─ frame_teacher.py          ← Teacher B: CTC teacher retargeted to our tokenizer
│  └─ losses.py                 ← CTC + KL + hidden matching
├─ quant/
│  ├─ lsq.py                    ← learned step size, native integer QAT
│  └─ rotate.py                 ← Hadamard rotation fold (ablation Q1)
└─ notebooks/
   └─ kin_asr_dev.ipynb         ← §12, mirrored from this spec

src/
├─ kernels/
│  ├─ kin_glr_scan.c            ← custom MVE kernel #1
│  ├─ kin_glr_scan_ref.c        ← scalar reference, debug builds only
│  ├─ kin_fwht.c                ← custom MVE kernel #2 (conditional on Q1)
│  └─ kin_fwht_ref.c
└─ (everything else per v1.0 §3)
```

---

## 5. Kernel surface

### 5.1 Verified `ns-cmsis-nn`

v1.0 §4 stands in full and is authoritative: the two-context Ambiq wrapper
divergence (§4.1), `arm_fully_connected_s4` / `_s8` (§4.3), the activation and
elementwise table (§4.4), the do-not-use list (§4.5), and the compile-time guard
(§4.6).

**`arm_svdf_s8` and `arm_svdf_state_s16_s8` are no longer used.** They move from
"verified subset" to "available but unused". v1.0 §4.2 is retained for reference in
case ablation A1 (revert to SVDF) is ever exercised.

### 5.2 Authorized custom kernels

Two, per C3. Both are elementwise or butterfly — neither is a matmul, so neither
duplicates work `ns-cmsis-nn` already does well.

#### 5.2.1 Kernel #1 — `kin_glr_scan_s16` (unconditional)

The gated diagonal recurrence. This is the kernel that makes §6.3 possible.

```c
typedef struct {
    int32_t d;            /* channels                                     */
    int32_t n_state;      /* N, state slots per channel (4 or 8)          */
    int32_t n_head;       /* h, heads; d % h == 0                         */
    int32_t out_mult;     /* output requant multiplier                    */
    int32_t out_shift;    /* output requant shift                         */
    int32_t out_offset;   /* output zero-point (0; symmetric)             */
    int32_t out_min;      /* -128                                         */
    int32_t out_max;      /* +127                                         */
} kin_glr_params;

/* Per frame. Channel c belongs to head g = c / (d / n_head).
 * State layout is [N][d] — slot-major — see the vectorization note.
 *
 *   for n in [0, N):
 *       s[n][c] = vqrdmulh( s[n][c], a_q31[g] )                 /* decay   */
 *               + vqrdmulh( (int32_t)b[n] * v[c] << 16,
 *                           one_minus_a_q31[g] )                /* input   */
 *   acc     = sum_n (int64_t)cc[n] * s[n][c]
 *   y[c]    = requant_sat8( acc, out_mult, out_shift, out_offset )
 *
 * a, b, cc are Q15 as produced by the §6.3 LUTs; a and (1-a) are promoted to
 * Q31 at export. State is int32 and persists across frames.
 *
 * `vqrdmulh(x, m)` denotes exactly what Helium's vqrdmulhq_s32 computes:
 *   sat32( round_half_up( (int64_t)x * m / 2^31 ) )
 * This is the arithmetic the reference implements — NOT an idealized
 * round-half-away-from-zero shift. C11 demands bit-exactness against real
 * hardware, so the contract is written in terms of the real instruction.
 */
arm_cmsis_nn_status kin_glr_scan_s16(const kin_glr_params *p,
                                     const int8_t  *v,       /* [d]      */
                                     const int32_t *a,       /* [h]  Q31 */
                                     const int32_t *one_ma,  /* [h]  Q31, = 2^31 - a */
                                     const int16_t *b,       /* [N]  Q15 */
                                     const int16_t *cc,      /* [N]  Q15 */
                                     int32_t       *state,   /* [N][d]   */
                                     int8_t        *y);      /* [d]      */
```

**v2.1: the `(1−a)` input scaling is not cosmetic — it is what makes §15's
"state never saturates int32" a theorem instead of a hope.** v2.0's form
`s ← a·s + b·v` has steady state `s∞ = b_q15·v/(1−a)`, which overflows int32 when
`1/(1−a) > 2^31/(32767·127) = 516`, i.e. above **`a = 0.998062`**. v2.0's own training
clamp allowed `a ≤ 0.9995` — 3.9× past the rail — and simulating v2.0's arithmetic over
a 5-minute recording confirms overflow at `a ≥ 0.999`. `L_state_range` is a soft penalty
and cannot guarantee anything on out-of-distribution input.

v2.0's struct could not express the fix: `state_shift` was forced to 15 (because `a` is
Q15, any other shift rescales the decay itself and destroys the recurrence), so there
was no way to attenuate the input term independently. The standard Mamba/GLA
discretization `s ← a·s + (1−a)·b·v` bounds `|s| ≤ b_q15·127` **regardless of `a`** —
measured at ~650× headroom across the full clamp range — and costs one extra Q31
constant per head. `state_shift` is therefore deleted from the struct.

**Vectorization.** State is `[N][d]`, slot-major, so 4 consecutive channels at fixed
`n` are contiguous and load with `vldrwq_s32`. Lanes are channels; the decay and input
terms are element-wise `vqrdmulhq_s32`. The readout `sum_n cc[n]·s[n][c]` accumulates
across `N` **in registers** with `N` unrolled — it is a per-lane accumulation over
separate loads, not a cross-lane reduction. No data-dependent branching.

*(v2.0 said `[d][N]` and named `vmlaldavq`. Both were wrong and mutually inconsistent:
`[d][N]` makes a fixed-`n` channel gather stride-`N`, requiring
`vldrwq_gather_offset`; and `vmlaldavq` is a cross-lane horizontal reduction, named one
sentence after "no horizontal reduction across channels". Prime directive 1 forbids
inventing kernel signatures — v2.0 violated it on the one unconditionally authorized
kernel.)*

**Determinism.** `a[g]` comes from a 256-entry LUT applied to the decay projection
output (§6.3), never a runtime `exp`. The LUT's upper bound is set from state headroom,
not from a float clamp. Every operation is exact integer arithmetic. Prime directive 5
holds — but `kin_glr_scan_ref.c` must encode `vqrdmulhq` semantics, not the idealized
formula, or the reference and the kernel will disagree by construction.

`kin_glr_scan_ref.c` implements the same contract in scalar C with no intrinsics and
is compiled into debug builds; `tests/unit/test_glr.c` asserts bit-equality of the
two over the exported test vectors.

#### 5.2.2 Kernel #2 — `kin_fwht_s8` (conditional on ablation Q1)

In-place fast Walsh-Hadamard transform, radix-2, for the int4 rotation scheme.

```c
/* len must be a power of two. Weights are rotated offline by the same
 * transform, so this applies R^T to the activation vector.
 * Intermediates are int16; output is requantized to int8 with a fixed
 * 1/sqrt(len) scale folded into out_mult.
 */
arm_cmsis_nn_status kin_fwht_s8(int32_t len,
                                int32_t out_mult, int32_t out_shift,
                                const int8_t *x,   /* [len] */
                                int16_t      *tmp, /* [len] scratch */
                                int8_t       *y);  /* [len] */
```

**v2.1: use full Hadamards, not blocking.** v2.0 asserted that "our widths (128, 192,
224) are not powers of two" and therefore blocked the transform into power-of-two
sub-blocks. The premise is false. Hadamard matrices exist at every order divisible by 4
that has a known construction, and both of ours do — constructed and verified exactly
orthogonal:

```
H192 = H12 ⊗ H16   (192×192, entries ±1, H·Hᵀ = 192·I)
H224 = H28 ⊗ H8    (224×224, entries ±1, H·Hᵀ = 224·I)
H128 = Sylvester   (128×128)
```

Blocking was not *incorrect* — a block-diagonal of orthogonal blocks is orthogonal, so
the `W→WR` / `Rᵀx` fold still inverts exactly. It was simply weaker: an outlier landing
in the 32- or 64-wide tail block is spread across far fewer channels, measuring
**1.38× (192) and 1.82× (224) higher int4 error** than the full transform. The whole
point of rotation is outlier suppression, so accepting a 1.8× worse tail defeats it.

Kernel #2 therefore implements the Sylvester radix-2 FWHT for 128, and the general
`H_p ⊗ H_2^k` factorization for 192 and 224 (a `p`-point dense stage of ±1 accumulates,
then `k` radix-2 butterfly stages). The offline rotation must use the identical
construction.

**If Q1 fails, this file is deleted and C3's second slot stays unspent.** Do not
repurpose it without a spec amendment.

---

## 6. Model architecture

### 6.1 Front end

v1.0 §5 carried forward with one change (C13): **80 mel bins, not 64**.

```
sample rate     16 000 Hz, mono, signed PCM16
frame length    400 samples (25 ms)
frame hop       160 samples (10 ms)
FFT             512-point real
mel bins        80
output          int8, symmetric, zero-point 0
```

Pipeline unchanged: DC block → optional pre-emphasis → Hann → real FFT → int32 power
→ 80 triangular mel bands → PCEN → slow CMVN (v1.0 §7.1) → symmetric int8.
The PCEN fixed-point formulation, the LUT-plus-piecewise-linear power approximation,
and the log-mel fallback all carry forward verbatim.

The extra 16 bands cost ~25% more mel-accumulation work and change the stem's
frequency reduction from 64→32→16 to 80→40→20. Everything downstream is unaffected.

### 6.2 Stem

Input `[1, 80, T, 1]` int8.

| Layer | Op | Kernel | Stride | Out ch | Weights | API |
|---|---|---|---|---|---|---|
| S0 | Conv2D | 5×5 | freq 2, time 2 | 32 | int8 per-ch | `arm_convolve_wrapper_s8` |
| S1 | DWConv2D | 5×3 | freq 2, time 1 | 32 | int8 | `arm_depthwise_conv_wrapper_s8` |
| S2 | FC (640→128) | — | — | 128 | **int8** | `arm_fully_connected_s8` |

SAME padding, causal on time. 80→40→20 mel bins. S2 projects 20×32 = 640 → 128.
Output: `[1, 1, T/2, 128]` at 50 Hz.

S2 is int8, not int4. It sits directly on the feature distribution where
quantization error is least recoverable, and it is only 82 K parameters.

### 6.3 Core block — gated linear recurrence (GLR)

This replaces v1.0 §6.1. One block, applied identically in all three stages.

```
x  (d, int8)
 ├─► static affine norm                   (BatchNorm folded offline — see §11.5)
 ├─► causal depthwise Conv1D, kernel 4     int8              [local FIR memory]
 ├─► in-proj  d → 2d                       int4  → (v, z)
 ├─► b-proj   d → N                        int8  → b   (Q15 via LUT)
 ├─► c-proj   d → N                        int8  → cc  (Q15 via LUT)
 ├─► a-proj   d → h                        int8  → decay logits
 │      └─► 256-entry LUT → a ∈ (0,1) Q15, one scalar per head
 ├─► kin_glr_scan_s16(v, a, b, cc, state)  → r   (d, int8)   [long IIR memory]
 ├─► gate:  r ⊙ hard_sigmoid(z)            `arm_elementwise_mul_s8`
 ├─► out-proj u → d                        int4
 └─► residual add                          (matching scale/zero-point)
```

**What each piece is for.** The depthwise conv is short, exact, local memory —
phoneme-scale. The recurrence is long, decaying, global memory — word- and
phrase-scale. The `z` gate is input-dependent output gating (v1.0's block already
had this; it is preserved). The per-head scalar decay `a` is the selectivity: the
model chooses, per frame per head, how much of the past to keep.

**Relationship to v1.0.** The depthwise conv, the hard-sigmoid gate, the int4 dense
projections, and the residual are all unchanged. Only the SVDF is replaced, and it
is replaced by a strictly more general operator with less state.

### 6.4 Encoder stages

| | Stage A | Stage B | Stage C |
|---|---|---|---|
| Rate | 50 Hz | 25 Hz | 12.5 Hz |
| Blocks | 3 | 4 | 4 |
| `d_model` | 128 | 192 | 224 |
| State slots `N` | 4 | 4 | 8 |
| Heads `h` | 8 | 12 | 14 |
| Head dim | 16 | 16 | 16 |
| DW kernel | 4 | 4 | 4 |
| State dtype | int32 | int32 | int32 |
| Lookahead | 0 | 0 | **2 frames, final block only (160 ms)** |

All widths are multiples of 16; head dim is fixed at 16 so every head maps to one
MVE int8 vector or four int32 lanes.

**Downsamplers.** Causal DW Conv1D kernel 5 stride 2 (int8) → pointwise (int4) →
Hard-Swish. A→B 128→192, B→C 192→224. Channel shuffle in Stage B remains an offline
weight permutation.

**Lookahead (C10) — read this carefully, v2.0 got it wrong.**

**Lookahead compounds across stacked blocks.** Block 1's output at time `t` depends on
its input through `t+2`; block 2's output at `t` depends on block 1 through `t+2`, hence
on the input through `t+4`. Four Stage-C blocks each with 2 frames of right context see
**8 frames = 640 ms**, not 160 ms. This was measured structurally by autograd on the
built model (nonzero gradient = real dependency), against a causal baseline:

| Config | Last mel frame depended on | Lookahead vs causal |
|---|---:|---:|
| `lookahead=0`, 4 blocks | 160 | 0 ms |
| `lookahead=2`, **1 block** | 176 | **160 ms** |
| `lookahead=2`, 4 blocks (**v2.0 as written**) | 224 | **640 ms** |
| `lookahead=4`, 4 blocks (v2.0's ablation A6) | 288 | 1 280 ms |

Each block adds exactly 16 mel frames = 2 Stage-C frames = 160 ms. v2.0 computed one
block and reported it as the whole stage, blowing C10 by 2.7× and §15's hard limit by
1.66×. v2.0's own SRAM table gave this away — its "2 KiB delay buffer" only balances
for four buffering blocks (4 × 2 × 224 = 1 792 B); one block is 448 B. The latency
claim and the memory table contradicted each other in the shipped document.

**v2.1 rule: the lookahead lives on the final Stage-C block only.** Blocks C0–C2 are
strictly causal; C3 buffers 2 frames. Total right context = 2 frames = 160 ms.
Total algorithmic latency: 25 ms frame + 160 ms lookahead + requantization ≈ **≤ 250 ms**,
which is what C10 always intended.

Stages A and B stay strictly causal so the frame-rate-dominant compute stays online.

**Anything that changes Stage-C depth must re-derive this number.** Ablation A2 (block
repetition) is safe *only* because the repeated applications are causal and the single
lookahead block runs last — if that ordering changes, A2 costs 160 ms per extra
lookahead application. §16.1 states the latency cost of every ablation for this reason.

There is no separate Bridge stage. v1.0's Bridge was a rank-2 SVDF widening layer;
the last Stage-C block subsumes it.

### 6.5 Adaptation injection point

Unchanged in structure from v1.0 §6.3, retargeted to the new width:

```
stem output x  (128-dim, int8, 50 Hz)
  ├─► speaker archetype bias       (v1.0 §7.2, vectors widen 96 → 128)
  ├─► rank-8 bottleneck adapter    (v1.0 §7.3, W1 96×4 → 128×4, W2 8×96 → 8×128)
  └─► into Stage A
```

Both passthrough at cold start. Adapter state grows from ~4.8 KiB to ~6.3 KiB SRAM.

### 6.6 Parameter budget

| Section | Shape | Params |
|---|---|---:|
| Stem S0 | Conv2D 5×5, 1→32 | 832 |
| Stem S1 | DWConv2D 5×3, 32 | 512 |
| Stem S2 | FC 640→128 | 82 048 |
| Stage A | 3 × GLR(d=128, N=4, h=8) | 156 312 |
| A→B | DW k5 (+bias) + PW 128→192 | 25 536 |
| Stage B | 4 × GLR(d=192, N=4, h=12) | 463 152 |
| B→C | DW k5 (+bias) + PW 192→224 | 44 384 |
| Stage C | 4 × GLR(d=224, N=8, h=14) | 635 320 |
| CTC head | FC 224→512 | 115 200 |
| Aux heads | FC 224→6 (endpoint + prosody) | 1 350 |
| **Total** | | **1 524 646** |

Per-block GLR parameter count, for checking:
`d·k + d + d·2d + 2·d·N + d·h + h + d·d + 2d` — e.g. Stage C, `d`=224, `N`=8, `h`=14:
`896 + 224 + 100 352 + 3 584 + 3 136 + 14 + 50 176 + 448 = 158 830` per block.

The trailing `2d` is the BatchNorm affine (§11.5), which folds into the depthwise
convolution's scale and bias at export — it is counted here but does not appear as a
separate tensor in NVM, so the storage figures in §10.1 are marginally conservative.

Within C2's 1.60 M ceiling with 75 K of headroom.

**v2.1 correction.** v2.0's table read 1 524 326 and claimed to be "verified arithmetic
… Cell 7's assertion checks the built model against it." Both halves were false. The
two downsampler rows omitted the depthwise-conv biases (`nn.Conv1d` defaults to
`bias=True`): 128 + 192 = **320 parameters**. And Cell 7's only assertion was
`n_par <= 1_600_000`, a ceiling check that compares against nothing — which is exactly
why a 320-parameter error survived in a table labelled "verified".

Cell 7 now asserts `n_par == 1_524_646` exactly (§12). A table that claims verification
must be verified by something.

---

## 7. Accuracy targets — deliberately unset until Phase 1

**There is no published streaming or causal ASR result at 1–2 M parameters on
LibriSpeech.** The audit searched for one specifically and found none. That is the
honest state of the evidence, and it means v2.0's targets were not conservative or
optimistic — they were **unfalsifiable**, which is a worse property for a document
whose prime directive 4 says every number is a hypothesis until measured.

v2.1 therefore does not set an accuracy target. **Phase 1 sets it** (§3).

### 7.1 What the literature does anchor

| Reference point | Params | Condition | WER |
|---|---:|---|---:|
| Conformer | 5 M | full-context, test-clean | 2.94% |
| Moonshine v2 Tiny | 33.6 M | streaming | 4.49% |
| Streaming CTC ([arXiv:2312.17279](https://arxiv.org/abs/2312.17279)) | 114 M | test-other, **0 ms lookahead** | 10.6% |
| same | 114 M | test-other, 240 ms lookahead | 8.8% |

Two things to read off this. The **causal penalty is severe even at 114 M** — 10.6% vs
8.8% on the same model for lookahead alone, which is why §6.4 keeps a lookahead at all.
And the nearest small-model anchor (5 M, 2.94%) is *full-context*, so it bounds nothing
about our regime except from below.

We are 3.3× below the smallest anchor, causal, and int4. Extrapolating a number into
that gap and calling it a target would be inventing evidence.

### 7.2 How Phase 1 sets the target

Phase 1 produces one number: the float32 causal student's beam WER on test-clean and
test-other, trained on the full §11.2 recipe. Everything downstream is derived from
that measurement, not from a prior:

- **Product targets** (cold and adapted, all three §15 conditions) are set from it and
  recorded in `reports/phase1_float.md` as a spec amendment.
- **The int4 budget** is measured, not assumed — probe P1 (§3) quantizes the Phase-1
  model and reports the actual delta on *this* architecture at *this* scale.
- **The go/no-go** is a product judgement made against a real number, by a human.

The cost of this honesty is that Phase 1 no longer has a mechanical pass/fail gate.
That is the correct trade: v2.0's 9% gate would have passed or failed for reasons
unrelated to whether the product is viable, because the 9% was derived from a 600 M
model's quantization behaviour (§2.3).

**What still holds regardless of the number.** Degradation of more than 1 absolute
point from adaptation remains a defect (prime directive 6, §9.1). Endpoint deletion
rate < 1%. Beam beats greedy by ≥ 10% relative. n-gram fusion improves WER by ≥ 8%
relative (§8.2). These are all *relative* criteria and none of them need an absolute
target to be meaningful.

---

## 8. Decoder

### 8.1 CTC prefix beam search

Carried forward from v1.0 unchanged, including per-word confidence as the beam gap
(v1.0 §7.5.1), timestamps at 80 ms resolution (v1.0 §8.1), endpointing from the
3-class aux head (v1.0 §8.6), and the correction-trie and dynamic-vocabulary biases
(v1.0 §7.4, §7.5).

### 8.2 N-gram shallow fusion (new — replaces the ad-hoc bigram)

v1.0 §7.4's token-pair frequency table is a hand-rolled bigram. v2.0 formalizes it:
a **pruned back-off n-gram over the 512-token vocabulary**, trained offline on note-
style text, fused into the beam score:

```
score(prefix + t) = log P_ctc(t | x) + λ_lm · log P_ngram(t | prefix) + β · |prefix|
```

`λ_lm` and the insertion bonus `β` are tuned on a held-out set and frozen at export.
Budget: 80 KiB target / 140 KiB hard limit, unchanged from v1.0 §9.1. The learned
dynamic vocabulary (v1.0 §7.4) stays, but now applies as an *additive bias on top of*
the static n-gram rather than as the language model itself.

This is the highest accuracy-per-byte change in the document that is not the
architecture itself, and it costs no trained parameters.

### 8.3 Transducer head — ablation A4, not baseline

For the record, so it is not re-derived later. A stateless transducer with 2-token
context at vocabulary 512 costs approximately:

| Component | Params |
|---|---:|
| Predictor embedding (512 × 96, two context slots) | 98 304 |
| Encoder projection 224 → 192 | 43 008 |
| Predictor projection 192 → 192 | 36 864 |
| Joint output 192 → 512 | 98 304 |
| **Total** | **~276 480** |

That is 18% of C2 — roughly two Stage-C blocks. Evaluate it in Phase 3 against
spending the same bytes on depth, **and against §8.4, which attacks the same weakness
for free**. Expected gain from the transducer is ~0.7–1.1 pp absolute (~10–13%
relative), measured on the same encoder with both decoders across the full latency range
([arXiv:2312.17279](https://arxiv.org/abs/2312.17279) — this replaces v2.0's citations
here, which were a vendor blog and a 10-hour low-resource comparison; the conclusion was
right but the evidence was weak).

### 8.4 Self-conditioned / intermediate CTC (new in v2.1 — do this before A4)

Missing from v2.0 entirely, and it is close to free.

Self-conditioned CTC ([arXiv:2104.02724](https://arxiv.org/abs/2104.02724), Interspeech
2021) adds auxiliary CTC losses at intermediate encoder layers and feeds the
intermediate posteriors *forward* into subsequent layers. That conditioning is what
relaxes CTC's conditional-independence assumption — the exact weakness §8.3 spends
276 K parameters (18% of C2) to fix.

- **NVM cost ≈ 0.** The intermediate head shares the existing 224→512 CTC head. Only
  the projection from the tap point differs, and the tap can be placed at Stage C's
  input where the width already matches.
- **Runtime cost** is one extra head evaluation per tapped layer at 12.5 Hz — trivial
  against §10.4's compute headroom.
- **Training cost** is the `λ_ic` term already added to §11.3's loss.
- Reported results at LibriSpeech-100h: 6.9% test-clean / 19.7% test-other with "little
  computational overhead".

**Ranking (v2.1): §8.4 above §8.3/A4.** Free beats 18% of the parameter budget, and if
§8.4 captures most of the conditional-independence gain, A4 may never need to run at
all. Tap points are a Phase-1 sweep: after Stage B, after Stage C block 1, or both.

### 8.5 CTC feasibility at 12.5 Hz with a 512-token vocabulary

**This must be measured before C9 or the frame rate is locked.** The 80 ms frame rate
is well established on its own (Fast Conformer, NEST, and arXiv:2312.17279's streaming
CTC results all use 8× subsampling). What is *not* established is 80 ms combined with a
deliberately **small** vocabulary, which lengthens token sequences for the same speech.

Rough arithmetic — this is an estimate, not a citation: ≈2.7 words/s × ~2.0–2.3
tokens/word ⇒ ~5.5–6.2 tokens/s against 12.5 frames/s. That is a mean ratio of only
**~2:1**, and for a fast speaker at 4.5 words/s it approaches **~1.25:1** — at or past
the point where CTC has no valid alignment. §16.2 step 6 (vocabulary 512 → 384) makes
this *worse* for a 14 KiB saving and must not be applied before this is measured.

Two required actions:

1. **Phase-1 gate S3** (§3): report the **1st-percentile** ratio of output frames to
   target tokens across Layers 1–4. Not the mean — the mean is comfortable and the tail
   is what breaks.
2. **`assert (olen >= tlen).all()`** in the training loop (§12 Cell 8). Without it,
   `zero_infinity=True` silently zeroes every infeasible utterance and the damage is
   invisible.

---

## 9. Adaptation

v1.0 §7 carries forward in full — Levels 1–5, persistence, reset, the NVM block
layout — with the width changes in §6.5 and **one new mandatory addition**.

### 9.1 Drift guard (new, mandatory)

**The problem.** v1.0 §7.3's backward pass is not backpropagation. `target = EMA of
stem outputs during confident frames` and `error = adapter_output − target` is a
local target-propagation rule with a self-generated target — structurally, test-time
adaptation by confidence. Its documented failure mode is **confirmation drift**: the
model moves toward what it already believes, confidence rises, accuracy falls. The
confidence gate that selects training frames is the *same* signal that forms the
target, so the loop is closed on itself.

Prime directive 6 says adaptation must never make things worse. Nothing in v1.0
structurally guarantees that. This does.

**The mechanism.**

```c
#define DRIFT_AUDIT_FRAMES   256      /* frozen at export */
#define DRIFT_CHECK_INTERVAL 64       /* adapter updates between audits */
#define DRIFT_TOLERANCE      3        /* max allowed CTC loss increase, Q4 */

typedef struct {
    int8_t   audit_feat[DRIFT_AUDIT_FRAMES][128];  /* NVM, frozen stem outputs */
    uint16_t audit_tokens[64];                     /* NVM, reference token seq  */
    int16_t  baseline_loss;                        /* NVM, loss at cold start   */
    int16_t  best_loss;                            /* SRAM                      */
    int8_t   snapshot_W1_fast[512];                /* SRAM, last known-good     */
    int8_t   snapshot_W1_slow[512];
    int8_t   snapshot_W2[1024];
    uint16_t updates_since_check;
} adapt_drift_state_t;
```

Every `DRIFT_CHECK_INTERVAL` adapter updates, run the frozen audit features through
the adapter and the encoder, score the CTC loss against the frozen reference tokens,
and:

- **loss ≤ best_loss** → accept; snapshot the current weights; `best_loss = loss`.
- **best_loss < loss ≤ best_loss + DRIFT_TOLERANCE** → accept, do not snapshot.
- **loss > best_loss + DRIFT_TOLERANCE** → **revert** to the snapshot, halve both
  learning-rate shifts (`>>7 → >>8`, `>>10 → >>11`), and emit
  `ASR_EVENT_ADAPTING` with a negative confidence so the application can log it.

The audit set is 256 frames of stem output — 32 KiB of NVM — captured from a diverse
held-out speaker sample at export time. It is never updated on device.

**Acceptance criterion (new).** In a 100-session simulation with adversarially noisy
input, adapted WER must never exceed cold-start WER by more than 1 absolute point.
This is the test that makes prime directive 6 real rather than aspirational.

### 9.2 Per-tensor adaptive shift (new, minor)

Instead of fixed `>>7` / `>>10`, track an EMA of gradient magnitude per matrix and
move the shift by ±1 to hold updates in a target range:

```c
typedef struct {
    uint16_t grad_ema[3];    /* one per weight matrix, Q8 */
    int8_t   shift[3];       /* current shift, clamped [5, 14] */
} adapt_lr_state_t;          /* 9 B */
```

Nine bytes buys most of what Adam's per-parameter normalization provides, at integer
cost. The dual-speed split (fast = session/room/mic, slow = identity/vocal tract) is
preserved — only the step size adapts, not the two-timescale structure.

---

## 10. Budgets

### 10.1 NVM

| Component | Target | Hard limit |
|---|---:|---:|
| Neural weights (int4/int8 mix) | 870 KiB | 930 KiB |
| Quantization constants (bias, mult, shift, weight sums) | 88 KiB | 110 KiB |
| **Neural subtotal (C1)** | **958 KiB** | **1 020 KiB** |
| Archetype corrections + classifier | 5 KiB | 8 KiB |
| Drift audit set (§9.1) | 32 KiB | 36 KiB |
| Vocabulary and strings | 12 KiB | 20 KiB |
| N-gram LM (§8.2) | 80 KiB | 140 KiB |
| ITN rules table | 6 KiB | 12 KiB |
| Frontend constants and LUTs | 14 KiB | 22 KiB |
| Executor, decoder, formatter code | 200 KiB | 290 KiB |
| Audio, board, RTOS, application | 400 KiB | 550 KiB |
| Boot, metadata, reserve | 150 KiB | 240 KiB |
| Adaptation + corrections persistence | 12 KiB | 16 KiB |
| **Total** | **~1 869 KiB** | **2 048 KiB** |

**On the hard-limit column.** These are *per-component ceilings for negotiation*, not a
budget — they sum to 2 354 KiB against a 2 048 KiB part and are not simultaneously
achievable. Exactly one component may sit at its hard limit at a time, and only by
taking the space from another. The Total row's hard limit (2 048 KiB) is the only one
that is absolute. v2.0 presented the column without this caveat, which invited reading
it as available headroom.

Link with `-ffunction-sections -fdata-sections -Wl,--gc-sections` and LTO,
per v1.0 §13.

**Weight storage derivation** (this is the arithmetic behind C1 → C2):

| Precision | Applies to | Params | Bytes |
|---|---|---:|---:|
| int4 (per-channel) | in-proj + out-proj + downsampler pointwise **weights** | 1 259 520 | 629 760 |
| int8 | Stem convs, S2, all DW convs (incl. downsamplers), b/c/a projections, CTC head, aux head | 257 408 | 257 408 |
| | **Weight total** | **1 516 928** | **887 168 B = 866.4 KiB** |
| int32 | Biases — these are *constants*, not weights | 3 622 | 14 488 B = 14.1 KiB |
| — | BatchNorm affine (folds into DW conv scale/bias at export) | 4 096 | 0 |
| | **Parameter total** | **1 524 646** | |

**v2.1 correction.** v2.0's int4 row was a *residual*, not a count — it was computed as
`total − int8` and therefore silently absorbed every parameter the int8 row forgot. The
true int4 set is 1 259 520; v2.0 overstated it by 7 462. Three separate errors:
the int8 row's own description said "all DW convs" but its number excluded the two
downsampler depthwise convs (1 920); the aux head (1 350) and BatchNorm affines (4 096)
appeared in neither row; and 3 622 biases were counted as int8 weight bytes when they
export as int32 constants and belong in the row below.

Net effect on C1 is **none, and in the safe direction** — the true figure is 866.4 KiB
against v2.0's claimed 870 KiB, so the spec was 3.6 KB conservative. The headline
survived; the derivation behind it did not. It is corrected here so that the next
person who reduces the model can recompute from it.

The int8 set is chosen by sensitivity, not size: anything that touches the feature
distribution directly (stem), anything that produces a *control* signal rather than a
feature (b, c, a projections — these become Q15 coefficients where a single LSB of
error compounds through the recurrence), and the output head.

### 10.2 SRAM

| Component | Target | v1.0 |
|---|---:|---:|
| Audio capture buffer | 16 KiB | 16 KiB |
| FFT / mel / PCEN workspace | 28 KiB | 24 KiB |
| CMVN state | 0.6 KiB | 0.5 KiB |
| Feature ring | 8 KiB | 8 KiB |
| **Recurrent state (all stages)** | **46 KiB** | **96 KiB** |
| Convolution histories | 8 KiB | 16 KiB |
| Stage-C lookahead delay buffer (final block only, §6.4) | 0.5 KiB | — |
| Activation ping-pong arena | 64 KiB | 64 KiB |
| Shared `cmsis_nn_context` scratch | 96 KiB | 96 KiB |
| Adapter state + gradients | 6.3 KiB | 5 KiB |
| Drift snapshot (§9.1) | 2 KiB | — |
| Archetype runtime | 0.1 KiB | 0.1 KiB |
| Decoder beams + text buffers | 96 KiB | 80 KiB |
| Dynamic vocab + correction trie | 6.2 KiB | 6.2 KiB |
| Sentence output + confidence arrays | 6 KiB | 6 KiB |
| **ASR working set** | **~385 KiB** | ~418 KiB |

Recurrent state derivation: `(3·128·4 + 4·192·4 + 4·224·8) = 1 536 + 3 072 + 7 168
= 11 776` int32 = 46 KiB. The 50 KiB saved against v1.0's SVDF state is spent on a
wider decoder beam (§16.2, ablation A3).

Place recurrent state and conv histories in DTCM.

### 10.3 Compute

| Section | MMAC/s |
|---|---:|
| Stem (S0 + S1 + S2) | 6.2 |
| Stage A (3 blocks @ 50 Hz) | 7.8 |
| A→B downsampler | 0.6 |
| Stage B (4 blocks @ 25 Hz) | 11.5 |
| B→C downsampler | 0.6 |
| Stage C (4 blocks @ 12.5 Hz) | 7.9 |
| Recurrence scans (all stages) | 0.4 |
| CTC head | 1.4 |
| **Total** | **~36.4** |

### 10.4 The binding constraint

Against the Phase-0 gate of 150 MMAC/s at boost, §10.3 gives **RTF ≈ 0.24** — half
the 0.5 target and a quarter of the 1.0 floor.

**We are memory-bound, not compute-bound.** This is the central fact of the design
and it dictates §16's priorities: any change that converts spare compute into fewer
stored bytes is a win, and any change that spends bytes to save compute is a defect.
Ablation A2 (block repetition) is the direct exploitation of this.

The spare compute is spent on: a wider decoder beam, the §8.2 n-gram fusion, and the
§9.1 drift audit — none of which cost trained parameters.

---

## 11. Training

### 11.1 Sequence

Ordering matters and is load-bearing. Steps 9–11 in particular must stay last
(v1.0 §11.3 had this right).

1. Float32 causal student, §6 topology, CTC only, LibriSpeech-960. **Sanity gate.**
2. Add the curated Layer-2 selection at ladder rung D0/D1 (§11.2.4). Retrain from
   scratch. **v2.2: "add the pseudo-labeled corpus" is no longer a single step** — it is
   a ladder whose rungs are climbed only as long as the WER curve rewards it.

   **Retrain-from-scratch applies to a change in loss composition, not to a change in
   data volume.** D0 is trained from scratch; **every later rung warm-starts from the
   previous rung's checkpoint**, because the architecture and the loss are identical and
   only the corpus grew. Steps 3, 4, 6 and 7 add loss terms and *do* retrain. Stated here
   because §13's schedule depends on it and the earlier wording did not distinguish the
   two cases.
3. Add frame-level KL from Teacher B (§11.3). Retrain from scratch. **Conditional as of
   v2.2 (amended C6): run only if ablation KD1 promotes it.** If KD1 declines, steps 3
   and 4 are skipped and the sequence continues at step 5 — the §11.3 baseline loss is
   then the final training objective.
4. Add hidden-state matching. **Also KD1-gated** — it matches against Teacher B's
   hidden states and cannot exist without it. **Phase-1 gate: §3 — the measurement gate,
   not a threshold.** v2.1 still carried "≤ 9% test-clean" here after §7 had withdrawn it;
   that number is derived from a 600 M model and does not apply (§2.3).
5. Speaker clustering → 16 archetypes; compute correction vectors.
6. Speaker-adversarial loss (gradient reversal) after the §6.5 injection point.
7. Insert rank-8 adapter, near-zero init, magnitude constraint; train end to end.
8. Channel and state-slot pruning; re-tighten to §6.6 shapes.
9. **BatchNorm freeze and fold** (§11.5). **v2.1: this moved from step 11 to step 9.**
   v2.0 folded the normalizer *after* quantizing, which is backwards — folding a
   per-channel affine into the depthwise convs changes the per-channel weight ranges the
   LSQ step sizes were just fitted to, invalidating them. Standard practice is
   fold-then-quantize ([arXiv:2106.08295](https://arxiv.org/abs/2106.08295)). v2.0
   called its ordering "load-bearing" and had this one inverted.
10. **Native QAT**: int8 activations, int8 conv/recurrence/control weights (LSQ).
11. **Native QAT**: int4 dense projections, per-channel (§11.4). Rotation ablation Q1
    decided here, after per-channel scaling is in place.
12. Export bit-exact reference vectors.
13. Sequence-level fine-tune through the embedded decoder, including adapter
    forward and backward arithmetic.

### 11.2 Data

**v2.2 inverts the governing principle.** v1.0 and v2.1 both treated the training set as
a reservoir to be filled: v1.0 targeted 20 000 h of pseudo-labels, v2.1 raised it to
50 000 h, and the stated reason was §2.1's finding that *the data mix, not the parameter
count, sets the ceiling for tiny models*. That premise is right and the conclusion drawn
from it was backwards. "The mix matters" is an argument for **choosing**, not for adding.

The 2026 evidence points that way, but **every piece of it was measured 50–70× above our
parameter count**, and the v2.2 audit caught the first draft of this section stating
otherwise. Regimes are given here because §20.3 requires it and because the gap is the
whole story:

| Finding | Regime it was measured in | Source |
|---|---|---|
| At a fixed 5% budget, MMR-selected data scored **7.9% vs random's 12.5%** on LS-test-clean — the **best of four** targets (others −26.8%, −12.1%, **−8.4%**) | **Conformer-Small, 99 M params** (Large: 107 M). Targets all read or prepared speech | [arXiv:2603.05819](https://arxiv.org/abs/2603.05819) |
| **Random 5% ≈ the full corpus**: 12.5 / 23.5 / 37.1 / 10.7 against 12.5 / 23.2 / 36.6 / 11.0 | same, Table 2 | *ibid.* |
| 3 M h → 1 M h by text-heuristic filtering alone; matches Whisper at equal parameter count | open ASR at Whisper scale | OLMoASR, [arXiv:2508.20869](https://arxiv.org/abs/2508.20869) |
| Segmentation + two-pass inference + hallucination filtering + punctuation restoration reaches equal accuracy on **~50% less data** | **14 k h vs 23.5 k h, two languages, 120 M params** | Granary, [arXiv:2505.13404](https://arxiv.org/abs/2505.13404) |

**The second row is what this section rests on, not the first.** The 36.8% headline is a
selection result: it says a *clever* 5% beats a *random* 5%, at 99 M parameters, with its
best case on read audiobook speech — the style §11.2 exists to de-emphasise. Whether that
cleverness survives a 66× reduction in capacity is unknown (ablation **D3**, OQ25), and
the paper cannot help: its own small-vs-large contrast spans 8% in parameters, so it
contains no scaling evidence at all.

The Table 2 row is the robust one and it needs no selection method to hold: **5% of the
corpus, chosen at random, matched the full corpus on all four test sets.** That is a
statement about the marginal value of hours, it is the claim the ladder in §11.2.4
actually depends on, and it is far more likely to transfer downward than a claim about
embedding quality.

**So: hours are an output of §11.2.4, not an input.** No number in this section is a
target. The pool is large and cheap; what gets trained on is chosen, measured, and
re-chosen. The one quantity that is *fixed in advance* is the **variety** the selection
must cover (§11.2.3) — because with 1.5 M parameters you cannot afford unbalanced
variety, and coverage is the thing that silently fails to happen if nobody specifies it.

**What this does *not* buy: an int4 argument.** The first draft claimed selecting rather
than accumulating "improves the int4 outlook and the WER outlook at the same time."
That conflates two different quantities. §2.3's scaling law
([arXiv:2411.17691](https://arxiv.org/abs/2411.17691)) is in **training tokens**, and
cutting *unique hours* while training the same number of steps changes tokens not at all
— it changes how often each hour repeats. OLMoASR's own filtering ablation holds tokens
constant precisely because the two differ. Fewer unique hours at equal steps may even
hurt, by raising repetition. The int4 interaction stays exactly where §3 put it: measured
by probe P1, not argued for here.

Mini-batches continue to contain multiple utterances per speaker for speaker-invariant
learning (v1.0 §11.1, unchanged).

#### 11.2.1 The pool

**How these were checked, stated precisely because the first draft overstated it.** Every
*hour count* comes from a machine-readable artefact — a release JSON, a dataset card's
structured fields, or the HF datasets API — and every one of those reproduced exactly
under audit. The *licences* were read from prose, and two were wrong: the first draft
recorded Earnings-22 as "unverified" when
[`earnings22/LICENSE.md`](https://github.com/revdotcom/speech-datasets/blob/main/earnings22/LICENSE.md)
states CC BY-SA 4.0 (the check queried the repo *root*, which has no licence file and
returns 404), and it recorded CORAAL as access-restricted when it is freely downloadable
(§11.2.3). The draft nonetheless claimed *"every hour count and licence was verified
against the primary source"* — a §20.3 violation in the section that cites §20.3. The
pattern is worth keeping: **machine-readable figures were exact; every error was in a
prose licence statement.** Treat the licence column as needing re-checking at use time.

**Availability is separate from licence, and it moves.** See the access column — three
entries changed distribution channel during 2025–26 and one of them is load-bearing.

| Corpus | EN hours | Licence | Access (checked 2026-08-14) | Speaking style | Role |
|---|---:|---|---|---|---|
| **Emilia-YODAS EN** | **92 200** | **CC BY 4.0** | HF `amphion/Emilia-Dataset` | podcasts, talk shows, interviews, debates, sports commentary — in the wild | **the spontaneous-speech spine** |
| Libriheavy | 50 000 (500 / 5 k / 50 k subsets) | CC BY 4.0 | manifests only (49 GB); audio from Libri-Light | read audiobook, **with punctuation and casing** | replaces raw Libri-Light |
| Emilia EN (original) | 46 800 | CC BY-NC 4.0 | HF, same repo | as Emilia-YODAS | research-only extension |
| People's Speech | ~30 000 | CC-BY 4.0 / CC-BY-SA 4.0 | HF `MLCommons/peoples_speech` | Archive.org: talks, hearings, lectures — diverse and genuinely noisy | variety + acoustic realism |
| VoxPopuli EN | 24 100 unlabelled (v2) / **543 transcribed** | CC0 | GitHub `facebookresearch/voxpopuli` | European Parliament — formal, heavily L2 | non-native coverage only |
| GigaSpeech | 10 000 | ambiguous — see §11.2.9 | HF, gated | audiobook / podcast / YouTube | research-only |
| SPGISpeech | 5 000 | non-commercial | Kensho, registration | financial calls, orated | research-only |
| Common Voice 26.0 EN | **2 784.9 validated** (3 780.9 total) | CC0 | ⚠️ **not on HuggingFace** — see below | read sentences, mean clip **5.27 s** | **speaker and accent variety** — 100 172 distinct speakers |
| LibriSpeech | 960 | CC BY 4.0 | OpenSLR SLR12, HF | read audiobook | anchor, and the historical eval set |
| TED-LIUM 3 | 452 | CC BY-NC-ND 3.0 | ⚠️ OpenSLR SLR51 and `LIUM/tedlium` both dead — mirrors only | prepared talks | research-only |
| Earnings-22 | 119 | **CC BY-SA 4.0** (`earnings22/LICENSE.md`) | GitHub `revdotcom/speech-datasets` | earnings calls, many accents | eval |
| **AMI** | 100 | CC BY 4.0 | HF `edinburghcstr/ami` | **spontaneous meetings, overlapping speech** | in-domain-adjacent + eval |
| EARS | 100 (107 speakers, 48 kHz anechoic) | CC-NC 4.0 | ⚠️ 107 per-speaker GitHub release zips | 7 reading styles, 22 emotional styles, freeform, non-verbals | **augmentation source** (§11.2.6) |
| ICSI | ~72 | CC BY 4.0 | ⚠️ `edinburghcstr/icsi` 401 — mirrors only | spontaneous meetings | in-domain-adjacent |
| **EdAcc** | 40 (62 speakers, 25 accents, 29 L1s) | CC BY-SA | HF `edinburghcstr/edacc` | **dyadic conversation, accented** | **eval — accent stress test** |
| **CORAAL** | 150+ (220+ interviews) | **CC BY-NC-SA 4.0** | **free, no agreement** — `bezzam/coraal` | sociolinguistic interviews, African American English | **training *and* eval** (§11.2.3) |
| CV Spontaneous 4.0 EN | 17.6 total / 7.8 validated, 609 speakers | CC0 | via Mozilla Data Collective | genuinely spontaneous | eval seed for §11.2.7 |

**Common Voice moved off HuggingFace and this is the pool's single biggest availability
risk.** Every `mozilla-foundation/common_voice_*` repo now reports `usedStorage: 0` with a
README stating that *effective October 2025 the datasets are exclusively available through
[Mozilla Data Collective](https://datacollective.mozillafoundation.org)*. The 26.0 release
is real and the figures above come from Mozilla's own release JSON — what changed is the
channel, not the corpus. Two routes, and the choice is a real trade:

- **Mozilla Data Collective** — official, current (26.0), requires an account and
  accepting platform terms. Preferred; the data itself remains CC0.
- **Community mirrors** (e.g. `fsicoli/common_voice_22_0`, ungated, ~936 GB) — cap at
  **22.0**, and provenance is unverified. Acceptable as a fallback, but record the mirror
  and its revision hash in the run manifest (§13), because "Common Voice" without a
  version and a source is no longer a reproducible statement.

This matters out of proportion to its 2 785 h: Common Voice is the named source for **six
of the fourteen coverage buckets** in §11.2.3, and it is irreplaceable for speaker breadth
at 100 172 speakers. Resolve the access path in Phase 1, before selection runs.

Five changes from v2.1's list that matter:

1. **Emilia-YODAS replaces Libri-Light as the bulk source.** v2.1's Layer 2 was LibriVox
   audiobooks and parliamentary speech — §11.2.9 already flagged that as the real risk,
   but named no fix. Emilia-YODAS is the fix: 92 200 h of English podcast and talk-show
   speech, **CC BY 4.0**, which is both closer to the product domain than anything v2.1
   listed and cleaner licensing than most of what v2.1 listed.
2. **Libriheavy replaces Libri-Light** where read speech is still wanted. Same underlying
   LibriVox audio, but with punctuation, casing and text context already aligned, which
   §8's ITN path and any future casing work need and Libri-Light does not provide.
3. **Common Voice's real value is 100 172 speakers, not its hours.** Its 2 784.9 h are
   5.27-second read sentences — nearly worthless as style data and close to irreplaceable
   as speaker/accent coverage. v2.1 listed it as a generic hours contributor at
   "~3 000+", which is both slightly wrong and the wrong reason to want it.
4. **AMI, ICSI, EdAcc and CV-Spontaneous are new.** Together they are only ~230 h, which
   is exactly why v2.1 (thinking in hours) had no reason to include them. Thinking in
   coverage, they are the only real spontaneous conversational English in the pool, and
   the only accent stress test.
5. **CORAAL is in the pool as a training source, not just an eval set (corrected).** The
   first v2.2 draft asserted it "requires per-use agreement rather than blanket
   redistribution" and therefore confined it to evaluation. That is wrong: CORAAL is
   **CC BY-NC-SA 4.0, free, and directly downloadable**, and under §11.2.9's research-use
   decision NC-SA is *less* restrictive than TED-LIUM 3's BY-NC-**ND**, which the draft
   had already placed in the training pool without hesitation. The error mattered because
   it was the sole basis for calling the AAE coverage gap unfillable — see §11.2.3.

#### 11.2.2 What the corpora do *not* give us

Stated plainly, because these gaps drive §11.2.6 and §11.2.7 and are invisible in an
hours column:

- **No note-style dictation exists as a public corpus.** Nothing in the pool is one
  person dictating fragmentary notes to a device. AMI/ICSI are the nearest neighbours
  (spontaneous, self-correcting, disfluent) and they are multi-party and far-field.
  This gap is why Layer 4 is synthetic and why §11.2.7 raises it.
- **Style and codec are confounded across the pool.** LibriSpeech and Libriheavy are
  clean; Emilia-YODAS and People's Speech are lossily compressed web audio at assorted
  bitrates. Trained naively, the model can learn *compressed ⇒ conversational* and then
  fail on exactly our case: clean, close-mic, conversational. §11.2.6 breaks this
  correlation deliberately.
- **Emilia is filtered for audio quality.** It was built for speech *generation*, so its
  pipeline applies DNSMOS filtering and segments to short single-speaker utterances.
  That makes it cleaner than in-the-wild audio actually is, and it means its distribution
  of segment lengths is not ours.
- **Emilia's transcripts are already Whisper pseudo-labels.** Running our Teacher A over
  them produces a pseudo-label of a pseudo-label. See §11.2.5.
- **VoxPopuli's English is 543 transcribed hours, not tens of thousands.** The large
  number is unlabelled audio. v2.1's phrasing implied otherwise.

#### 11.2.3 Variety is a specified axis, not a hope

This is the part v1.0 and v2.1 both left implicit. Four axes, each with a coverage
requirement, each with a named source and a named eval set. **A selection run that
cannot report this table is not finished.**

| Axis | Bucket | Source in the pool | Eval set |
|---|---|---|---|
| **Speaking style** | read prose | LibriSpeech, Libriheavy | test-clean |
| | prepared monologue | TED-LIUM, People's Speech | TED-LIUM test |
| | spontaneous monologue | Emilia-YODAS, podcasts | Emilia held-out |
| | spontaneous dialogue | AMI, ICSI, EdAcc | AMI, EdAcc |
| | **note dictation** | **Layer 4 only** (§11.2.7) | internal note set |
| **Accent / L1** | L1 US, UK, AU/NZ, IE | Common Voice, Emilia-YODAS | CV test, EdAcc |
| | L1 Indian, African, Caribbean | Common Voice, EdAcc | **EdAcc** |
| | L2 European | VoxPopuli | VoxPopuli test |
| | L2 East / South-East Asian | Common Voice, EdAcc | EdAcc |
| | **AAE and regional US varieties** | **CORAAL** (150+ h, CC BY-NC-SA) | **CORAAL held-out** |
| **Acoustic condition** | close-mic clean | LibriSpeech, EARS | test-clean |
| | room reverb | §11.2.6 RIR | augmented dev |
| | additive noise, SNR −5…+30 dB | §11.2.6 MUSAN/DNS | augmented dev |
| | far-field / overlapped | AMI (IHM and SDM) | AMI SDM |
| | lossy codec | Emilia-YODAS, People's Speech | augmented dev |
| **Speaker** | gender balance | Common Voice, EARS metadata | per-bucket WER |
| | age spread | Common Voice, EARS metadata | per-bucket WER |
| | speaking rate | §11.2.6 speed perturbation | per-bucket WER |

**Two admissions the table is designed to force into the open.**

*Accent is not a footnote.* The strongest published model measured on EdAcc — trained on
680 000 h — scores **19.7% WER against 2.7% on US-English clean read speech**
([arXiv:2303.18110](https://arxiv.org/abs/2303.18110)), a 7.3× gap, with the worst
results on Indian, Jamaican and Nigerian English. A 1.5 M model will not do better than
that gap; it will do worse. If accent coverage is not a selection constraint it will be
a shipped defect, and the only reason v2.1 would not have caught it is that v2.1
measured one number on one corpus.

*AAE and regional US varieties are a gap this spec can actually close, and an earlier
draft wrongly declared it unfillable.* The foundational measurement is **0.35 WER for
Black speakers against 0.19 for white speakers** across five commercial systems, traced
to the acoustic model rather than the LM
([PNAS 2020](https://www.pnas.org/doi/abs/10.1073/pnas.1915768117)) — and that study was
itself conducted *on CORAAL*, whose own recommendation is to train on AAE data.

The draft asserted CORAAL "requires per-use agreement rather than blanket redistribution"
and confined it to evaluation. The ORAAL project states the opposite: CORAAL is
**CC BY-NC-SA 4.0**, *"available for free"* and directly downloadable, with 220+
sociolinguistic interviews from speakers born between 1888 and 2005. Under §11.2.9's
research-use decision it is straightforwardly usable for **training**.

This is a more consequential error than a wrong licence field, because it was the sole
premise for three downstream decisions: the coverage table marked the row unfillable,
OQ27 asked whether a training-usable source exists while naming the one that does, and
§20.4 recorded the gap as an honest limitation of v2.2 when it was an unchecked
assumption. **A fabricated constraint is worse than an acknowledged gap** — the gap
invites a fix, the constraint forecloses it. §15 still carries per-variety WER reporting,
but now as a check on work done rather than as a memorial to work declined.

**The mixture ratios are a hyperparameter, not a default.** Sample the selected pool as
a temperature-weighted mixture over the style buckets rather than uniformly over hours,
or the 92 200 h source drowns the 230 h ones. Initial proposal — spontaneous 40%, read
25%, prepared 15%, note-style Layer 4 15%, dialogue 5% — is a **starting point for
ablation D1 (§16.1), not a decision.**

#### 11.2.4 Selection — how the pool becomes a training set

**Steps 1–4 are a download, not a build.** NVIDIA publishes
[`nvidia/Granary`](https://huggingface.co/datasets/nvidia/Granary) — English ASR manifests
over YODAS, YouTube-Commons, VoxPopuli and Libri-Light, ungated, ~47.7 GB — with the audio
in `espnet/yodas-granary`, and the `NeMo-speech-data-processor` config maps stage-for-stage
onto steps 1–4 and 7. **Take the manifests.** Re-running the pipeline ourselves costs
~12 days of 8-GPU inference (§13) to reproduce a public artefact. Run steps 1–4 only for
sources Granary does not cover, and only after checking that it does not.

Granary does **not** cover steps 5 and 6. Those are ours.

1. **Segment.** VAD plus forced alignment into utterances. Match our own length
   distribution — §12 Cell 3 filters rather than crops for the same reason. **Preserve
   leading and trailing silence margins** — see §11.2.6's endpointer note; naive VAD
   trimming destroys the only training signal the §8.6 endpointer has.
2. **Two-pass pseudo-label** with Teacher A, with language-ID verification. Discard
   anything not confidently English.
3. **Hallucination filter.** Drop repeated n-grams, garbage tokens, and the known
   filler-phrase set ("thanks for watching", subtitle credits, and similar). This is
   not optional on YouTube-derived audio; it is where most of the label noise lives.
4. **Punctuation and capitalisation restoration** on segments that lack it, so Layer 2
   text matches Libriheavy's convention and the §8 ITN path sees one convention.
5. **Embedding-based selection against an anchor set.** The published method is
   **Maximal Marginal Relevance** — not facility location or a submodular objective, which
   an earlier draft left ambiguous by describing the goal without naming the algorithm.
   Concretely, as measured in [arXiv:2603.05819](https://arxiv.org/abs/2603.05819):
   λ = 0.7 balancing relevance against diversity, k-means with k = 200 over the candidate
   pool, WavLM speaker embeddings reduced to 256-d by random projection, SBERT
   `all-MiniLM-L12-v2` for semantics, and late fusion across the three embedding axes.
   **No code was released**, so this is a reimplementation, not an import — budget for it.
   The anchor set is a **held-out slice** of the internal note-style eval set (§11.2.7)
   plus AMI/ICSI; see §11.2.8 gate 4 for why it must not be the eval slice itself.
   Relevance without the diversity term collapses the selection onto one speaking style,
   which is the failure this whole section exists to avoid — the λ term is half the method,
   not a refinement.
6. **Balance to §11.2.3.** Re-weight so no coverage bucket is starved. A bucket the
   selector empties is a bucket that will fail at eval.
7. **Emit sharded webdataset tars** with a manifest hash (§13).

**Deduplicate the pool before any of this.** Emilia-YODAS and Granary's English portion
are both derived from YODAS2 — the same YouTube pool — so treating them as independent
sources double-counts hours and leaks across any split built from both. Dedup by source
video ID where published. **Emilia's released segment schema is
`{text, start, end, language, dnsmos}` and carries neither a video ID nor a speaker ID**,
so this may not be executable against Emilia as distributed; if it is not, prefer Granary's
manifests over Emilia-YODAS for the overlapping material rather than accepting an unknown
overlap. This also blocks speaker-disjoint splitting within Emilia (§11.2.8 gate 5).

**The data ladder replaces the hour target.** Train the same architecture at each rung
and record every eval set in §11.2.10:

| Rung | Selected hours | Purpose |
|---|---:|---|
| D0 | ~1 000 | Phase-1 sanity; also probe P1's small arm |
| D1 | ~3 000 | first real WER reading |
| D2 | ~10 000 | probe P1's large arm; expected knee |
| D3 | ~30 000 | run **only if D2 → D3 is still improving** |
| D4 | 60 000+ | run only if D3 said to |

**The stopping rule is not "stop at the first flattening", and an earlier draft said it
was.** OLMoASR's own scaling curve — measured at **74 M params**, the smallest in this
section's evidence base — is not monotonic-then-flat. WER improves 0.9% from 50 k → 220 k
hours, then **plateaus across a 4× range** (220 k → 880 k), then improves a further 1.5%
at 1 M. A first-flattening rule stops at 220 k and forfeits the largest single gain in the
curve. So:

> **Confirm one rung past any apparent plateau before stopping.** A flat segment is
> evidence, not proof. Stop only when two consecutive rungs fail to improve.

**And a plateau may not be about data at all.** OLMoASR's authors read theirs as possibly
*capacity* saturation — *"this may be due to OLMoASR-74M being too small"* — which is the
strongest argument against this section's thesis and belongs on the page rather than in a
footnote. At 1.5 M parameters, 50× smaller again, capacity saturation is *more* likely,
not less. That cuts both ways and the ambiguity is real: if our curve flattens early we
will not be able to tell "the data stopped helping" from "the model ran out of room", and
those imply opposite responses — stop spending on data, versus spend the §6.6 parameter
headroom. **Read the ladder alongside gate A5 and ablation A2**, both of which change
capacity at near-zero NVM cost; if a rung plateaus, try more capacity before concluding
the data is exhausted.

What survives from v2.1's withdrawal is the important part: v2.1 committed to rung D4 in
advance, before a single WER number existed. That commitment stays withdrawn.

#### 11.2.5 Pseudo-label quality

- **Where ground truth exists, filter by WER against it** (Distil-Whisper's rule).
  Carried forward from v2.1 unchanged.
- **Where it does not**, discard utterances where two teachers disagree above a
  threshold, or where the teacher's own sequence score falls below a percentile cut.
  Carried forward.
- **Do not pseudo-label a pseudo-label without saying so.** Emilia's transcripts are
  Whisper output. Re-running Teacher A over Emilia audio compounds two error
  distributions and the combined error is not measurable from either alone. Either use
  Emilia's shipped transcripts as-is and treat them as one teacher's opinion, or
  re-transcribe from audio and **discard the shipped text entirely** — do not average them.
- **The real constraint is correlated error, not "never cross-filter" (corrected).** An
  earlier draft ended the rule above with "and do not use one to filter the other", which
  contradicts the two-teacher disagreement rule two bullets earlier — that rule *is*
  cross-filtering, and it is sound. What breaks it is **shared error modes**: two
  Whisper-family teachers agree on their own hallucinations, so agreement stops being
  evidence and the filter passes exactly the utterances it should catch. So the constraint
  is: **cross-filtering is legitimate iff the two labellers fail independently.** Since
  Emilia's shipped text is Whisper large-v3, this pins a §11.3 decision that looked
  unrelated — **Teacher A must not be Whisper-family** if it is to filter Emilia, which
  points at Parakeet TDT (CC-BY-4.0, already listed there) rather than Whisper. Record
  which teacher labelled what in the manifest; provenance is what makes this checkable.
- **Record the teacher's WER on our own eval sets before using it.** A teacher's label
  quality on read audiobooks tells us nothing about its label quality on the
  conversational audio that is now the bulk of the pool. Teacher A's EdAcc and AMI WER
  is an upper bound on what the student can learn there.

#### 11.2.6 Augmentation, and the device chain

v1.0 §11.1 Layer 3 carries forward in full — speed perturbation 0.85–1.15× (still the
highest-priority single augmentation), pitch ±2–3 semitones, RIR convolution, MUSAN +
DNS additive noise at −5…+30 dB, gain, hard clipping, band-limiting, SpecAugment.
Three additions, all of which exist because §11.2.2 named a specific problem:

1. **Decorrelate codec from style.** Apply lossy codec simulation (Opus, MP3, AAC at
   assorted bitrates) to the *clean* corpora, and prefer high-bitrate segments from the
   web corpora, so that compression artefacts and speaking style vary independently. Left
   alone, they are almost perfectly correlated across the pool, and the model will learn
   the shortcut.
2. **Normalize the sample-rate path.** Everything trains at 16 kHz mono (§6.1), and every
   corpus arrives at a different native rate — 48 kHz (EARS), 24 kHz (YODAS2), 16 kHz
   (LibriSpeech), 8 kHz-origin content inside People's Speech. Resample **through one
   resampler with one filter configuration**, recorded in the manifest. Different
   resamplers leave different transition-band and aliasing signatures, and a model this
   small will learn a resampler signature as readily as it learns a codec one — the same
   shortcut as item 1, from a different direction. Content that originated at 8 kHz stays
   band-limited after upsampling; label it rather than pretending it is wideband.
3. **Microphone-chain simulation — BLOCKED, and honestly so.** An earlier draft instructed
   "apply the device's own microphone response and noise floor". **No microphone is
   specified anywhere in this project**: v1.0 §5 and §6.1 both begin at the digital
   samples, `boards/` is empty, and `src/audio_service.h` defines `pdm_backend_t` as an
   unpopulated vtable. The augmentation cannot be written as stated, and specifying an
   augmentation against an unchosen component is how a plan acquires a dependency nobody
   is tracking.
   - **Unblocking needs**, from whoever selects the part: PDM MEMS microphone part number,
     frequency response, sensitivity, self-noise / equivalent input noise, AOP, and the
     PDM-to-PCM decimation filter response.
   - **Until then**, use a *parameterised* stand-in rather than nothing: randomised
     first-order high-pass between 50–150 Hz, gentle HF tilt of ±3 dB above 4 kHz, and an
     additive noise floor swept across the range typical of MEMS parts. This buys
     robustness to *whatever* mic is chosen, which is the right thing to train for while
     the choice is open, and it is strictly better than training on studio-clean audio.
   - Re-derive item 3 as a fixed response once the part exists. Tracked as **OQ29**.
4. **EARS as a controlled style source.** 107 speakers × 7 reading styles × 22 emotional
   styles × freeform, anechoic at 48 kHz with speaker metadata. Anechoic means the room
   is *ours* to choose, so EARS is the cleanest way to generate matched pairs that vary
   one axis at a time — the same speaker loud vs whisper, fast vs slow, in the same
   simulated room. Useful for the §11.2.3 speaker-axis buckets and for §9's adaptation
   work. **CC-NC 4.0**, so it falls under §11.2.9, and it ships as **107 separate
   per-speaker release archives** rather than one download — budget the fetch.
5. **Preserve silence for the endpointer.** The §8.6 endpointer and the 3-class aux head
   learn from leading and trailing silence and from intra-utterance pauses. §11.2.4 step 1
   is a VAD pipeline whose default behaviour is to delete exactly that. Retain a
   randomised 0.3–1.0 s margin either side of each segment, and keep a held-out slice with
   natural pause structure intact. An endpointer trained on tightly-cropped segments has
   never seen the signal it is asked to detect.

#### 11.2.7 Layer 4 — the only in-domain data there is

**Raise the target from 1 000 h and treat it as the highest-value hours in the build,
not the smallest line in the table.** The domain-mismatch analysis and the fact that no
public corpus contains note dictation both converge on Layer 4 being where the marginal
hour is worth most. v2.1 targeted 1 000 h of Layer 4 against 50 000 h of Layer 2; the
ratio should be closer to one order of magnitude than two. (An earlier draft also cited
the 36.8% result here; that citation is withdrawn — its target domains were LibriSpeech,
Common Voice and TED-LIUM, none of them note-style, so it says nothing about Layer 4.)

Open TTS (F5-TTS, Fish Speech, Coqui XTTS) over hand-written templates, per v1.0 §11.1,
with these requirements:

- **Templates must contain what dictation actually contains:** sentence fragments,
  self-corrections ("no wait, Tuesday"), hesitations, trailing off, numbers, dates,
  times, names, units, and foreign words embedded in English — the §8 ITN surface and
  the `byte_fallback` case from §12 Cell 4 both need to appear in training, not only in
  the tokenizer.
- **Voice diversity is the point.** Sample TTS speakers to cover the §11.2.3 accent and
  speaker buckets deliberately. Synthetic data inherits the TTS model's speaker
  distribution, which is narrower than any of the real corpora — left unmanaged this
  makes Layer 4 the *least* varied layer at the exact place it needs to be the most.
- **Run it through Layer 3**, including the §11.2.6 device chain. Unaugmented TTS is the
  most acoustically unrealistic audio in the build.
- **TTS speakers used in training must not appear in the note-style eval set**, and the
  eval set should include real recorded dictation from real people, however few hours.
  An eval set that is also synthetic measures how well we fit the TTS model.

**Known risks — and the first draft named the wrong one as primary.** It cited vocoder
overfitting alone. The literature on training ASR with synthetic speech
([arXiv:2407.17997](https://arxiv.org/abs/2407.17997)) finds the vocoder is *not* the main
factor — even Griffin–Lim "does not strongly degrade the utilization". The two that
dominate are:

1. **Phoneme duration distribution.** TTS durations are more regular than human ones, and
   this is not a cosmetic difference here: **gate S3 (§8.5) measures the 1st-percentile
   ratio of output frames to target tokens across Layers 1–4**, and §16.2's vocabulary
   reduction is blocked on it. At a 15% Layer-4 share, synthetic durations shift an
   *architecture* gate. Report S3 with and without Layer 4, and treat divergence between
   the two as a finding, not noise.
2. **Speaker-embedding overfit.** The student can key on the TTS speaker representation
   rather than on speech. This is what the voice-diversity requirement above is actually
   defending against, and why it is a requirement rather than a nicety.

**One factor runs in our favour and belongs on the page:** frame-synchronous systems —
CTC's family, which §2.5 already commits to — degrade *less* under synthetic training data
than attention-based encoder-decoders do. The architecture choice made for latency and
memory reasons happens to reduce the risk that Layer 4 carries.

Mitigations remain the augmentation chain above and the 15% mixture cap (§11.2.3). The
check is unchanged and is the one that matters: WER on the **real-recorded** portion of
the note-style eval set must improve when Layer 4 grows. If it does not, Layer 4 is
teaching the model about TTS. Ablation **D2** (§16.1).

#### 11.2.8 Contamination and leakage — gates, not advice

Every item here is a **check to be run and recorded**, not a caution.

1. **The n-gram LM (§8.2) must not be trained on web text.** The Pile contains nearly
   two-thirds of each of the four LibriSpeech evaluation sets and about a third of the
   Common Voice English evaluation sets
   ([arXiv:2505.22251](https://arxiv.org/abs/2505.22251)). An n-gram trained on a
   Pile-derived corpus and fused into the decoder inflates test-clean directly, and §7
   is about to set the entire project's targets off exactly that number.
2. **Six corpora are on both the training list and the eval list — exclude their official
   test splits by name.** LibriSpeech, Common Voice, VoxPopuli, TED-LIUM, GigaSpeech and
   AMI all appear in §11.2.1 and again in §11.2.10. This is the most likely contamination
   route in the whole plan and the first draft had no gate for it, having gone looking for
   subtle lineage overlap while the obvious one sat in two of its own tables. It is made
   worse by §11.2.4 step 5: selection runs *toward* an anchor set, so utterances
   resembling the eval data are chosen **preferentially**. Filter official test and dev
   splits out of the candidate pool **before** step 5, by utterance ID, and assert the
   emptiness of the intersection in the manifest.
3. **LibriVox lineage overlaps three ways.** LibriSpeech, Libri-Light and Libriheavy
   share source audio, and People's Speech draws from Archive.org, which also hosts
   LibriVox. **Verify book-level and speaker-level exclusion of LibriSpeech dev/test
   from every training source; do not assume the corpus authors did it.** This one *is*
   executable: Libri-Light lays out audio as `speakerID/book_name/`, ships `duplicate.tar`
   and `duplicates.json`, and Libriheavy's cut IDs carry both fields.
4. **Emilia-YODAS and Granary EN are the same YouTube pool** (both YODAS2). Dedup by
   source video ID before selection, not after — **but see §11.2.4**: Emilia's released
   schema publishes no video or speaker ID, so this may be unexecutable as distributed,
   which is a reason to prefer Granary's manifests for the overlapping material.
5. **Freeze the eval sets before the first selection run.** §11.2.4 step 5 selects
   *toward* an anchor set. If the anchor set and the eval set are the same utterances,
   the selection has read the test. Anchor on a held-out slice, evaluate on another.
6. **Speaker-disjoint splits everywhere**, including Layer 4's TTS voices. Note this is
   **not achievable inside Emilia** as distributed, for the reason in gate 4 — treat
   Emilia as one undifferentiated block rather than claiming a speaker-disjoint split of
   it, and do not draw an eval slice from it.
7. **Record the manifest hash of every eval set in `reports/<run-id>/config.json`**
   (§13), together with the corpus version and, for mirrored sources, the mirror's
   revision hash. An eval number whose data cannot be reconstructed did not happen.

#### 11.2.9 Corpus licensing — KIN is research/personal use

**Decision recorded 2026-08-14: KIN-ASR is not a commercial product.** The pool above is
usable as listed. This subsection exists so the constraint is visible rather than latent.

| Status | Corpora | Hours |
|---|---|---:|
| **Commercially clean** | Emilia-YODAS (CC BY 4.0), Libriheavy (CC BY 4.0), LibriSpeech (CC BY 4.0), Common Voice (CC0), VoxPopuli (CC0), People's Speech (CC-BY / CC-BY-SA), AMI (CC BY 4.0), ICSI (CC BY 4.0), **Earnings-22 (CC BY-SA 4.0)** | ~176 800 |
| **Non-commercial** | Emilia original (CC BY-NC 4.0), GigaSpeech (disputed), SPGISpeech (Kensho agreement needed), TED-LIUM 3 (**CC BY-NC-ND**), EARS (CC-NC 4.0), **CORAAL (CC BY-NC-SA 4.0)** | ~62 500 |

**Two entries moved between columns after the v2.2 audit**, both because a licence was
read from prose rather than from a licence file — see §11.2.1 on why that was the one
column that kept producing errors:

- **Earnings-22 is CC BY-SA 4.0.** The draft filed it "unverified — no licence stated in
  `revdotcom/speech-datasets`". The licence sits at `earnings22/LICENSE.md`; the check
  queried the repo *root*, which has none and returns 404.
- **CORAAL is CC BY-NC-SA 4.0 and freely downloadable.** The draft filed it under
  "per-use agreement, evaluation only", which described no real restriction.

**Basis of the clean total**, since two of the entries are easy to inflate and §20.3
applies: 92 200 (Emilia-YODAS) + 50 000 (Libriheavy) + 30 000 (People's Speech) + 2 785
(Common Voice) + **543 (VoxPopuli *transcribed*, not the 24 100 h unlabelled)** + 172
(AMI + ICSI) + 119 (Earnings-22) = **175 819 h**, plus LibriSpeech's 960 h, which is
**already inside Libriheavy** and so is counted once, for **~176 800 h**. Non-commercial:
46 800 + 10 000 + 5 000 + 452 + 100 + ~150 (CORAAL) ≈ **62 500 h**.

**v2.2 improves the commercial position substantially and by accident.** v2.1's Layer 1
was ~19 600 h of which 15 452 h were non-commercial; a commercial pivot would have cut it
to roughly 4 000 h. Choosing Emilia-YODAS and Libriheavy for domain and label-quality
reasons happens to move ~176 700 h into the clean column, and **every corpus that is now
load-bearing is CC BY 4.0 or CC0.** The non-commercial set has become optional rather
than structural. That is worth protecting: prefer a clean corpus when the choice is
close, so this property does not quietly erode.

Sharpest remaining cases, unchanged from v2.1: TED-LIUM 3 is **ND** (no derivatives),
a stronger bar than NC, and a distilled acoustic model is plausibly a derivative.
GigaSpeech is genuinely ambiguous — its HF card lists Apache-2.0 while its user
agreement says non-commercial research and education only.

**If the commercial question is ever reopened it is a data question first and a teacher
question second.** v2.0's §2.4 action item gated legal sign-off on *teacher models*,
where the position is fine, and left the corpora ungated.

#### 11.2.10 The evaluation suite

**No single number describes this model.** §7 hands target-setting to Phase 1, and Phase 1
cannot set an honest target from test-clean alone — that is the number every one of the
failures in §20.2 was ultimately measured against. Every run reports this table.

| Set | Hours | Measures | Notes |
|---|---:|---|---|
| LibriSpeech test-clean | 5.4 | read speech, historical comparability | **contamination-checked** (§11.2.8) |
| LibriSpeech test-other | 5.1 | read speech, harder acoustics | |
| **Internal note-style** | build it | **the product** | real recordings + held-out synthetic, reported separately |
| **EdAcc** | 40 dev+test | **accent robustness** | expect the largest gap; 19.7% for a 680 k-h model |
| **AMI** (IHM) | ~9 test | spontaneous dialogue, disfluency | |
| Common Voice test | ~27 | speaker and accent breadth | |
| VoxPopuli test | ~5 | non-native English | |
| TED-LIUM test | ~2.6 | prepared monologue | |
| Earnings-22 | 119 | accented long-form | CC BY-SA 4.0 |
| **CORAAL** held-out | ~10 | **African American English** | the §11.2.3 variety gap, now measurable *and* trainable |
| GigaSpeech test | ~40 | mixed-domain | |
| SPGISpeech test | ~39 | orated financial | **required for leaderboard comparability** |
| Augmented dev | derived | noise, reverb, codec, far-field | from §11.2.6, one axis at a time |

**Comparability requires the exact suite, and the draft's was not it.** The Open ASR
Leaderboard's English composite is eight sets — LibriSpeech clean/other, Common Voice,
VoxPopuli, TED-LIUM, GigaSpeech, **SPGISpeech** and AMI
([arXiv:2510.06961](https://arxiv.org/abs/2510.06961)). The draft dropped SPGISpeech and
added Common Voice's own split, so its "first eight" did not form the composite and no
number computed from it would have been comparable to a published one. SPGISpeech is
restored for that reason alone. Everything past the composite — CORAAL, EdAcc, the
note-style set, augmented dev — is ours, and is where the decisions actually get made.

**Text normalisation must be pinned or none of these numbers mean anything.** The draft
specified none, and §12 Cell 9 computes bare `jiwer` WER after `.lower()`. WER is not
comparable across sources without a fixed normaliser: casing, punctuation, numbers,
contractions and filler markup all differ per corpus, and Libriheavy and Granary
deliberately *restore* punctuation LibriSpeech never had. Use the leaderboard's
normaliser (`open_asr_leaderboard/normalizer`), pin its version in the run manifest, and
apply it identically to hypothesis and reference. The note-style set needs its **own**
convention — self-corrections, hesitations and partial words are the content there, and a
normaliser that deletes them measures the wrong thing. Tracked as **OQ30**.

**Reporting rules:**

- **Per-bucket WER, not just the mean**, along the §11.2.3 axes. A mean hides exactly
  the failure this section exists to prevent.
- **The note-style set is the gate.** test-clean is a sanity check and a comparability
  anchor. If they disagree, the note-style set wins — it is the only one measuring the
  product.
- **Report the worst bucket alongside the mean** in every §15 acceptance check.
  A model that is excellent on average and unusable for one accent group has not passed.

#### 11.2.11 Two dependencies this section creates and does not satisfy

Both were found by the v2.2 audit, both sit outside §11.2's own boundaries, and both would
otherwise have surfaced late and expensively.

**1. Nothing here supplies long-form training data.** §15 accepts the model on a
**5-minute recording** with no overflow and no state saturation, and §6.3's recurrence
carries state across the entire utterance — there is no attention window to reset it. But
every corpus in §11.2.1 is distributed as short segments, Emilia's are short by
construction, and §11.2.4 step 1 shortens whatever is left. A model trained only on ~15 s
utterances has never seen the state trajectory it is accepted on, and `L_state_range`
(§11.3) would be regularising a regime that never occurred in training. **Concatenate
same-speaker segments with natural pauses into multi-minute training utterances for a
portion of each rung**, and report WER as a function of position within a long recording,
not only in aggregate. AMI and CORAAL are the only naturally long-form sources in the pool
and both are small. Tracked as **OQ31**.

**2. The tokenizer must freeze before the corpus it is meant to fit exists.** §3 makes the
512-piece unigram tokenizer a Phase-1 deliverable while §11.2.4 makes the corpus an
outcome of measurement — so the tokenizer gets fitted to text the ladder may then change.
Not cosmetic: piece inventory sets gate **S3**'s frames-to-tokens ratio (§8.5), which
gates §16.2's vocabulary reduction, and `byte_fallback` (§12 Cell 4) consumes ~256 of the
511 slots before a single word piece is learned. Refitting later invalidates S3 **and**
forces Teacher B retraining, since Teacher B is defined by our vocabulary (§11.3).
**Fit the tokenizer on a fixed, declared text sample** — a stratified draw across the
§11.2.3 style buckets, sized and hashed into the manifest — rather than on whatever rung
D0 happened to select, and re-check S3 if ablation D1 moves the mixture. Tracked as
**OQ32**.

### 11.3 Two-teacher distillation (C6)

An encoder-decoder teacher cannot supply frame-aligned targets. So:

- **Teacher A (sequence). Default: Parakeet TDT 0.6B v3** (CC-BY-4.0), subject to the
  §2.4 legal sign-off. Produces pseudo-transcripts for Layer 2. No alignment required.
  Whisper large-v3 (MIT) is the fallback only. Parakeet is chosen on two independent
  grounds — §11.2.5's correlated-error constraint, and **RTFx 3330 vs 146 at lower WER**
  (§2.4), which is what turns pseudo-labelling from a 12.3-day line item into a 13-hour
  one. Most of the pool ships with transcripts already, so this cost applies only to the
  genuinely unlabelled residue after §11.2.4's Granary reuse.
- **Teacher B (frame). Ablation-gated as of v2.2 — do not build this first.** A large
  CTC model **retargeted to our 512-token vocabulary** — take a strong pretrained speech
  encoder, attach a fresh 512-way CTC head, and fine-tune on Layer 1 until it converges.
  This is the only way to get frame posteriors in the student's own output space. It is
  trained once and frozen.

  **Why it is gated.** The two paragraphs below establish that Teacher B cannot be
  assembled from anything released: it must be *causal with the student's 160 ms
  lookahead*, and it must emit at **12.5 Hz**, which no pretrained encoder does. That is
  an encoder-surgery project of unknown duration, and §13's "2–4 days" only ever costed
  the fine-tuning, never the surgery. Under amended C6 the early ladder rungs train
  without it and ablation **KD1** (§16.1) decides whether the frame-KL and hidden-matching
  terms earn their cost. If KD1 says yes, this becomes the schedule's long pole and should
  be started in parallel the moment it is promoted — not before.

  **Teacher B must be causal, with the student's lookahead (v2.1).** v2.0 said only
  "it runs at our 12.5 Hz output rate so frames align 1:1", and that is wrong twice
  over. Matching frame *rate* is not frame *alignment*: CTC alignments are not unique,
  and a full-context teacher's spikes systematically **lead** a causal student's,
  because a causal student physically cannot emit as early. Frame-level KL between them
  penalizes exactly the emission delay the student needs, so the loss fights the model
  instead of teaching it. Alignment disagreement is a documented CTC-distillation
  failure mode ([arXiv:2406.07909](https://arxiv.org/abs/2406.07909)). Train Teacher B
  with the same causality and the same 160 ms lookahead as the student.

  Second problem v2.0 glossed: **no standard pretrained encoder outputs at 12.5 Hz.**
  wav2vec2/HuBERT/WavLM are 50 Hz, FastConformer is 25 Hz. Reaching 80 ms needs extra
  subsampling, which is not "attach a head and fine-tune" — it changes the encoder.
  Open question 18 half-noticed this and understated it.

Loss — **baseline**, and this is what the early rungs actually train (C6, amended):

```
L = L_CTC(pseudo-labels)
  + λ_ic  · L_intermediate_CTC                      [§8.4]
  + λ_ep  · L_endpoint
  + λ_sr  · L_state_range
  + λ_si  · L_speaker_invariance
```

**Added only if ablation KD1 promotes Teacher B:**

```
  + λ_kd  · τ² · KL( student ‖ teacher_B ; τ )      [blank-masked, see below]
  + λ_hid · CosDist( proj(student_stage_C) , teacher_B_hidden )
```

Note what survives the deferral: `L_intermediate_CTC` (§8.4) is *also* a frame-level
signal in the student's own output space, self-generated and free. It is the closest
cheap substitute for the KL term, which is part of why KD1 is worth measuring rather
than assuming — ablation IC ranks above this for the same reason.

Starting coefficients: `λ_kd = 1.0` (a **ceiling** to tune down, not a default),
`λ_hid = 0.5`, `λ_ic = 0.3`, `λ_ep = 0.1`, `λ_sr = 0.02`, `λ_si = 0.05`, `τ = 2.0`.

Three v2.1 corrections to the loss bookkeeping:

1. **`τ²` is now explicit.** Gradients from a temperature-`τ` KD term scale as `1/τ²`,
   so v2.0's unscaled `λ_kd = 1.0` at `τ = 2.0` was effectively ~0.25 relative to CTC —
   a factor of 4 the document did not intend and did not state.
2. **The KL is blank-masked.** Peaky CTC posteriors are >90% blank; an unmasked KL
   spends most of its capacity matching blank probability rather than content.
3. **Hidden matching is cosine, not MSE.** MSE through an unconstrained, not-exported
   projection has a degenerate solution — the projection shrinks to satisfy the loss
   while the encoder learns nothing. This is the standard failure of hidden-state KD.
   Cosine distance on normalized vectors removes the scale degree of freedom.

`L_state_range` (carried from v1.0 §11.2, retargeted) now penalizes **recurrent
state** approaching the int32 rails and decay values `a` pinned at 0 or 1 — both are
the failure modes that break the §5.2.1 kernel's fixed-shift arithmetic.

`proj` in the hidden-matching term is a linear map from our 224-d Stage-C output to
the teacher's hidden width. It is a training-only parameter and is **not exported**.

### 11.4 Quantization rules

v1.0 §11.4 carries forward, amended:

- Symmetric activations, zero-point 0.
- **Per-output-channel scales everywhere, including int4 (v2.1).** v2.0 routed the int4
  dense projections — 83% of all parameters — through `arm_fully_connected_s4`, which
  takes `cmsis_nn_per_tensor_quant_params`. That is the coarsest granularity available
  and it was chosen by default, not by measurement. The **same pinned header** exposes
  `arm_convolve_1x1_s4_fast`, which takes `cmsis_nn_per_channel_quant_params`, and whose
  constraints (stride 1, padding 0, filter `[C_OUT,1,1,C_IN]`, two int4 nibbles per
  byte) describe a per-frame dense projection exactly. Every production int4 scheme uses
  finer-than-tensor scales — including Q4_K, the format behind v2.0's own headline
  citation, which uses super-blocks of 8×32. Route all int4 projections through
  `arm_convolve_1x1_s4_fast` with per-output-channel scales. Re-price §10.1 for the
  extra scale vector (a few KiB) and run ablation Q1 only *after* this change, since
  rotation and per-channel scaling address the same problem and their benefits are not
  additive.
- Residual branches share scale and zero-point exactly.
- Fold affine norms offline. No runtime division.
- **Native QAT with learned step sizes (LSQ)**, not post-training quantization.
  This is the difference between ~1% and ~4% absolute WER cost at int4 (§2.3).
- int4 applies **only** to in-proj, out-proj, and downsampler pointwise layers.
- The b/c/a control projections are int8 and are never demoted, regardless of
  ablation pressure. Their outputs become Q15 coefficients inside the recurrence
  where a single LSB compounds over time.
- Adapter output quantization fixed at export; weight range constrained in training.

**Escape hatch, unchanged in spirit from v1.0:** keep any layer at int8 if int4
costs more than 2 absolute WER on that layer alone.

### 11.5 Normalization — the one real trap

§6.3 says "static affine norm (folded offline)". A folded affine is not a
normalizer during training; the network will not converge without one, and RMSNorm
and LayerNorm are data-dependent and therefore **not foldable**.

The resolution: **train with `BatchNorm1d` over (batch, time) with length masking**,
which folds exactly into a static affine at export. Three consequences that must be
handled or the model will train well and deploy badly:

1. Batch statistics during training are computed over full utterances; at inference
   the model is streaming and causal. Mitigate with step 9 of §11.1 — freeze the
   running statistics and fine-tune the rest for a short schedule *before* quantizing.
2. Length masking must be correct or padding frames poison the statistics. Assert
   this in a unit test, not by inspection.
3. **Frozen BN statistics fight the entire adaptation premise (v2.1).** The product
   exists to adapt to new speakers, rooms, and microphones — deliberate distribution
   shift — under frozen running statistics, which is the textbook BatchNorm failure
   mode. The standard remedy, re-estimating BN statistics at test time, is impossible
   in an integer no-malloc build. And the §6.5 rank-8 stem adapter cannot correct
   per-block BN mis-centring in the 11 blocks downstream of it. This interacts directly
   with prime directive 6 and the §9.1 drift guard, and v2.0 mentioned it nowhere.
   Tracked as open question 22.

**BatchNorm is a forced choice here, not the field's choice.** NVIDIA's cache-aware
streaming FastConformer-CTC recipe uses `conv_norm_type: layer_norm`; streaming ASR has
largely moved away from BatchNorm. Our foldability constraint is what forces it. One
alternative is worth an ablation because it dissolves the constraint rather than working
around it:

**Dynamic Tanh** — `γ·tanh(αx) + β` ([arXiv:2503.10622](https://arxiv.org/abs/2503.10622),
CVPR 2025) — is data-independent and elementwise. No running statistics, therefore no
train/inference statistic gap (fixes 1), no length-masking hazard (fixes 2), no
adaptation conflict (fixes 3), and no DDP synchronization question. This design already
routes every nonlinearity through a LUT, so it costs one more 256-entry table and the
same `2d` affine parameters BatchNorm already spends. Weight standardization is a second
foldable-by-construction option.

**Caveat: no published DyT-in-ASR result was found.** Promising and structurally
well-matched, untested in domain. This is ablation N1 (§16.1), not a locked decision.

---

## 12. First training run — Google Colab

**Scope (C12).** This is the development and ablation vehicle, not the production
run. It exists to prove the data → features → model → CTC → export path end to end,
cheaply, before anything expensive is committed. Runs on a free-tier T4 in roughly
one to two hours at the configuration below. §13 covers the real run.

Mirrored to `python/notebooks/kin_asr_dev.ipynb`. The spec is the source of truth;
regenerate the notebook from here, not the other way round.

### Cell 0 — Environment

```python
import subprocess, sys, torch
print(subprocess.run(["nvidia-smi","--query-gpu=name,memory.total",
                      "--format=csv,noheader"], capture_output=True, text=True).stdout)
print("torch", torch.__version__, "cuda", torch.cuda.is_available())
assert torch.cuda.is_available(), "Runtime > Change runtime type > GPU"
```

### Cell 1 — Dependencies

```python
# torchcodec is REQUIRED: torchaudio >= 2.9 delegates `load` to TorchCodec and
# declares no dependency on it, so without this every train_ds[i] raises ImportError.
# Pin the torch/torchaudio pair — a bare install resolves a mismatched combination.
!pip -q install torch==2.13.0 torchaudio==2.11.0 torchcodec==0.16.0 \
                sentencepiece jiwer datasets
```

Restart the runtime after this cell if pip changed `torch` — Cell 0 imports and asserts
on `torch` *before* this cell installs anything. (`soundfile` was in v2.0's list and is
dead weight: torchaudio 2.11 documents `backend` as unused by the TorchCodec decoder.)

### Cell 2 — Configuration

Every number here maps to a §6 table. Change them only through this dict.

```python
from dataclasses import dataclass, field

@dataclass
class Cfg:
    # --- front end (§6.1) ---
    sample_rate: int = 16_000
    n_mels:      int = 80
    win_length:  int = 400          # 25 ms
    hop_length:  int = 160          # 10 ms
    n_fft:       int = 512
    # --- topology (§6.2, §6.4) ---
    stem_ch:     int = 32
    d_a: int = 128;  blocks_a: int = 3;  n_state_a: int = 4
    d_b: int = 192;  blocks_b: int = 4;  n_state_b: int = 4
    d_c: int = 224;  blocks_c: int = 4;  n_state_c: int = 8
    head_dim:    int = 16
    conv_k:      int = 4
    vocab:       int = 512          # includes blank at index 0 (§C9)
    lookahead_c: int = 2            # §6.4, Stage C only
    # --- dev-run training ---
    batch:       int = 8
    lr:          float = 3e-3
    steps:       int = 4000
    warmup:      int = 400
    crop_s:      float = 12.0
    chunk:       int = 16           # scan chunk length (§12 Cell 6)
    amp:         bool = True

cfg = Cfg()
```

### Cell 3 — Data

`train-clean-100` only. The dev run is about plumbing, not accuracy.

```python
import os, torch, torchaudio, random
from torch.utils.data import Dataset, DataLoader

ROOT = "/content/data"
os.makedirs(ROOT, exist_ok=True)      # torchaudio does NOT create this; without it
                                      # the first dataset construction FileNotFoundErrors
train_ds = torchaudio.datasets.LIBRISPEECH(ROOT, url="train-clean-100", download=True)
dev_ds   = torchaudio.datasets.LIBRISPEECH(ROOT, url="dev-clean",       download=True)

class Utts(Dataset):
    """v2.1: FILTER by length, never crop.

    v2.0 cropped a random `crop_s` window out of the audio and returned the FULL
    transcript with it. Every word outside the window became an unalignable CTC
    target, and Cell 8's zero_infinity=True zeroed the resulting infinite losses
    instead of raising — so the corruption was invisible. train-clean-100's mean
    utterance is 12.69 s against a 12.0 s crop, so the MAJORITY of the training set
    was affected. That is the real cause of the "WER won't fall below ~0.8" symptom
    v2.0's Cell 9 attributed to a saturating recurrence.

    v2.2: the length filter is rewritten. v2.1 computed
        ds.get_metadata(i)[1] * ds.get_metadata(i)[2]
    intending sample_rate x num_frames. LIBRISPEECH.get_metadata returns
        (path, sample_rate, transcript, speaker_id, chapter_id, utterance_id)
    so [2] is the TRANSCRIPT. `16000 * "chapter one"` is string repetition, and the
    following `str <= int` raises TypeError on the first item. There is no frame
    count anywhere in that tuple, so no index fixes it -- the duration has to come
    from the file header. `hasattr(ds, "get_metadata")` is True, so v2.1's
    working fallback was unreachable.
    """
    def __init__(self, ds, cfg):
        import soundfile as sf
        self.ds, self.cfg = ds, cfg
        self.max_n = int(cfg.crop_s * cfg.sample_rate)
        self.idx = []
        for i in range(len(ds)):
            path, sr = ds.get_metadata(i)[0], ds.get_metadata(i)[1]
            assert sr == cfg.sample_rate, f"{path}: {sr} != {cfg.sample_rate}"
            if sf.info(path).frames <= self.max_n:   # header read, no decode
                self.idx.append(i)
        assert self.idx, "filter kept nothing -- check crop_s against the corpus"
        print(f"kept {len(self.idx)}/{len(ds)} utterances <= {cfg.crop_s}s")
    def __len__(self):  return len(self.idx)
    def __getitem__(self, k):
        wav, sr, text, *_ = self.ds[self.idx[k]]
        assert sr == self.cfg.sample_rate
        return wav.squeeze(0), text.lower()

def collate(batch):
    wavs, texts = zip(*batch)
    n = max(w.numel() for w in wavs)
    x = torch.zeros(len(wavs), n)
    lens = torch.tensor([w.numel() for w in wavs])
    for i, w in enumerate(wavs): x[i, :w.numel()] = w
    return x, lens, list(texts)
```

### Cell 4 — Tokenizer

512 unigram wordpieces, trained once and frozen. Index 0 is reserved for the CTC
blank so the exported table matches v1.0 §8.5's continuation-marker convention.

```python
import sentencepiece as spm, os

if not os.path.exists("/content/kin512.model"):
    with open("/content/lm_text.txt", "w") as f:
        for i in range(len(train_ds)):
            f.write(train_ds[i][2].lower() + "\n")
    spm.SentencePieceTrainer.train(
        input="/content/lm_text.txt", model_prefix="/content/kin512",
        vocab_size=cfg.vocab - 1, model_type="unigram",
        character_coverage=1.0, bos_id=-1, eos_id=-1, unk_id=0,
        byte_fallback=True,        # v2.1 — see note below
        user_defined_symbols=[])

sp = spm.SentencePieceProcessor(model_file="/content/kin512.model")
BLANK = 0
def encode(t): return [i + 1 for i in sp.encode(t)]   # shift past blank
def decode(ids): return sp.decode([i - 1 for i in ids if i > 0])

assert sp.get_piece_size() == cfg.vocab - 1            # 511 pieces -> classes 1..511
```

**The index arithmetic is correct** — `vocab_size=511` + `unk_id=0` + the `+1` shift
gives exactly 512 classes with blank at 0, verified by round-trip. There is no
off-by-one.

**But v2.0 had a semantic gap.** With `unk_id=0` and no byte fallback, `<unk>` becomes
an *emittable* class that renders as `⁇`. That directly contradicts prime directive 7
("the system never drops, skips, or substitutes unknown acoustic content — it always
emits its best guess") and v1.0 §7.5.2's promise that a user can correct a flagged word
to `café`, `naïve`, or `résumé` and have it stored verbatim. A tokenizer that cannot
*represent* those strings cannot store them.

`byte_fallback=True` fixes it: unknown characters decompose into byte pieces rather
than collapsing to `⁇`, so any UTF-8 string is representable. Cost is ~256 byte pieces
against a 511-piece budget, which is significant at this vocabulary size — **measure the
piece-count trade in Phase 1** alongside gate S3 (§8.5). If it proves too expensive,
the alternative is to keep `<unk>` non-emittable (mask it in the decoder) and handle
foreign spellings entirely through the v1.0 §7.5 correction trie, which stores raw
UTF-8 outside the token space.

### Cell 5 — Features

Float mel for training. The deployed front end is the fixed-point pipeline in §6.1;
the parity test between the two is a Phase-2 deliverable, not a dev-run concern.

```python
import torchaudio.transforms as T

class LogMel(torch.nn.Module):
    def __init__(self, cfg):
        super().__init__()
        self.mel = T.MelSpectrogram(cfg.sample_rate, n_fft=cfg.n_fft,
                                    win_length=cfg.win_length, hop_length=cfg.hop_length,
                                    n_mels=cfg.n_mels, power=2.0)
        self.spec_aug = torch.nn.Sequential(
            T.FrequencyMasking(20), T.TimeMasking(60), T.TimeMasking(60))
    def forward(self, wav, train=True):
        m = torch.log(self.mel(wav) + 1e-6)                 # (B, n_mels, T)
        m = (m - m.mean(dim=(1, 2), keepdim=True)) / (m.std(dim=(1, 2), keepdim=True) + 1e-5)
        return self.spec_aug(m) if train else m
```

### Cell 6 — The recurrence, and its reference

This is the cell that matters. `glr_ref` is the definition; `glr_scan` is the fast
version; they must agree. The same relationship holds later between
`kin_glr_scan_ref.c` and `kin_glr_scan_s16` (§5.2.1) — this cell is where that
discipline starts.

```python
import torch, torch.nn.functional as F

def glr_ref(v, a, b, c):
    """Sequential definition. v (B,T,D), a (B,T,H), b/c (B,T,N).
    v2.1: s <- a*s + (1-a)*b*v, matching the §5.2.1 kernel contract."""
    B, T, D = v.shape; H = a.shape[-1]; N = b.shape[-1]; hd = D // H
    s = v.new_zeros(B, H, hd, N); out = []
    for t in range(T):
        at = a[:, t][:, :, None, None]                       # (B,H,1,1)
        vt = v[:, t].view(B, H, hd)[..., None]               # (B,H,hd,1)
        s = at * s + (1 - at) * vt * b[:, t][:, None, None, :]
        out.append((s * c[:, t][:, None, None, :]).sum(-1).reshape(B, D))
    return torch.stack(out, 1)

def glr_scan(v, a, b, c, chunk=16):
    """Chunked equivalent of glr_ref.

    v2.1: the causal mask is applied in the LOG domain, BEFORE exp. v2.0
    exponentiated the full L x L difference and masked afterwards -- but for k > t
    the exponent is POSITIVE, so with small `a` the intermediate overflowed
    (a=0.02, chunk=24 -> inf) and inf*0 = NaN quietly poisoned the output. The
    default chunk=16 was safe, but cfg.chunk is an exposed tunable and raising it
    to 24 for speed would have produced NaN with no error -- GradScaler absorbs
    them as skipped steps, so training would simply stop improving.
    """
    B, T, D = v.shape; H = a.shape[-1]; N = b.shape[-1]; hd = D // H
    pad = (-T) % chunk
    if pad:
        v = F.pad(v, (0, 0, 0, pad)); b = F.pad(b, (0, 0, 0, pad))
        c = F.pad(c, (0, 0, 0, pad)); a = F.pad(a, (0, 0, 0, pad), value=1.0)
    L, S = chunk, v.shape[1] // chunk
    v = v.view(B, S, L, H, hd); a = a.view(B, S, L, H)
    b = b.view(B, S, L, N);     c = c.view(B, S, L, N)
    v = v * (1.0 - a).unsqueeze(-1)                    # (1-a) input scaling

    cla   = torch.log(a.clamp_min(1e-6)).cumsum(dim=2)                 # (B,S,L,H)
    tril  = torch.ones(L, L, device=v.device, dtype=torch.bool).tril()
    d_log = cla.unsqueeze(3) - cla.unsqueeze(2)                        # (B,S,Lt,Lk,H)
    d_log = d_log.masked_fill(~tril[None, None, :, :, None], float('-inf'))
    dec   = torch.exp(d_log)                           # exp(-inf) = 0, no NaN
    G     = dec * torch.einsum('bsln,bskn->bslk', c, b).unsqueeze(-1)
    y     = torch.einsum('bstkh,bskhd->bsthd', G, v)                   # intra-chunk

    s = v.new_zeros(B, H, hd, N)
    A_end = torch.exp(cla[:, :, -1, :])                                # (B,S,H)
    outs = []
    for i in range(S):
        A_t = torch.exp(cla[:, i])                                     # (B,L,H)
        outs.append(y[:, i] + torch.einsum('bln,bhdn,blh->blhd', c[:, i], s, A_t))
        w = torch.exp(cla[:, i, -1:, :] - cla[:, i])                   # decay k -> end
        s = s * A_end[:, i][:, :, None, None] \
          + torch.einsum('blhd,bln,blh->bhdn', v[:, i], b[:, i], w)
    return torch.stack(outs, 1).reshape(B, S * L, D)[:, :T]

# Parity check -- run this every time you touch either function.
# v2.1: v2.0's test used a in [0.49, 0.99], which never entered the failure region.
# Small `a` is exactly what a short-memory head learns, so it must be covered.
torch.manual_seed(0)
for T_, ch, alo, ahi in [(61, 16, 0.49, 0.9900),      # v2.0's original case
                         (61, 16, 0.02, 0.0500),      # short-memory head
                         (64, 32, 0.02, 0.0500),      # chunk that overflowed in v2.0
                         (15, 16, 0.02, 0.9995),      # full clamp range, T < chunk
                         ( 1, 16, 0.50, 0.9000)]:     # degenerate T=1
    _v = torch.randn(2, T_, 32); _a = torch.rand(2, T_, 2) * (ahi - alo) + alo
    _b = torch.randn(2, T_, 4) * 0.3; _c = torch.randn(2, T_, 4) * 0.3
    _r, _s = glr_ref(_v, _a, _b, _c), glr_scan(_v, _a, _b, _c, ch)
    assert torch.isfinite(_s).all(), f"non-finite: T={T_} chunk={ch} a<={ahi}"
    assert torch.allclose(_r, _s, atol=1e-4), f"parity fail: T={T_} chunk={ch}"
print("scan parity OK (incl. small-a and the chunk=32 case that used to NaN)")
```

**Executed against v2.0's version of this cell**, the original assertion passes at
`max abs diff = 3.58e-07` — the chunked scan was mathematically correct. The two
changes above are the `(1−a)` form (§5.2.1) and the overflow fix, neither of which
was a defect in the parity result.

### Cell 7 — Model

```python
import torch.nn as nn

class GLRBlock(nn.Module):
    """§6.3. BatchNorm here is deliberate and foldable — see §11.5."""
    def __init__(self, d, n_state, head_dim, conv_k, lookahead=0):
        super().__init__()
        self.d, self.N, self.H = d, n_state, d // head_dim
        self.k, self.la = conv_k, lookahead
        self.norm     = nn.BatchNorm1d(d)
        self.dw       = nn.Conv1d(d, d, conv_k, groups=d, bias=True)
        self.in_proj  = nn.Linear(d, 2 * d, bias=False)
        self.b_proj   = nn.Linear(d, n_state, bias=False)
        self.c_proj   = nn.Linear(d, n_state, bias=False)
        self.a_proj   = nn.Linear(d, self.H, bias=True)
        self.out_proj = nn.Linear(d, d, bias=False)
        nn.init.constant_(self.a_proj.bias, 2.0)   # start near a ~ 0.88: long memory

    def forward(self, x, chunk):                    # x (B,T,D)
        r = x
        x = self.norm(x.transpose(1, 2))
        left = self.k - 1 - self.la
        x = F.pad(x, (left, self.la))               # causal, plus Stage-C lookahead
        x = self.dw(x).transpose(1, 2)
        v, z = self.in_proj(x).chunk(2, dim=-1)
        a = torch.sigmoid(self.a_proj(x)).clamp(0.02, 0.9995)   # LUT at export
        y = glr_scan(v, a, self.b_proj(x), self.c_proj(x), chunk)
        return r + self.out_proj(y * torch.sigmoid(z))

class Downsample(nn.Module):
    def __init__(self, d_in, d_out):
        super().__init__()
        self.dw = nn.Conv1d(d_in, d_in, 5, stride=2, groups=d_in)
        self.pw = nn.Linear(d_in, d_out, bias=True)
    def forward(self, x):
        x = self.dw(F.pad(x.transpose(1, 2), (4, 0))).transpose(1, 2)
        return F.hardswish(self.pw(x))

class KinASR(nn.Module):
    def __init__(self, cfg):
        super().__init__()
        self.cfg = cfg
        self.s0 = nn.Conv2d(1, cfg.stem_ch, (5, 5), stride=(2, 2), padding=(2, 0))
        self.s1 = nn.Conv2d(cfg.stem_ch, cfg.stem_ch, (5, 3), stride=(2, 1),
                            padding=(2, 0), groups=cfg.stem_ch)
        self.s2 = nn.Linear((cfg.n_mels // 4) * cfg.stem_ch, cfg.d_a)
        mk = lambda d, n, la=0: GLRBlock(d, n, cfg.head_dim, cfg.conv_k, la)
        self.a  = nn.ModuleList(mk(cfg.d_a, cfg.n_state_a) for _ in range(cfg.blocks_a))
        self.ab = Downsample(cfg.d_a, cfg.d_b)
        self.b  = nn.ModuleList(mk(cfg.d_b, cfg.n_state_b) for _ in range(cfg.blocks_b))
        self.bc = Downsample(cfg.d_b, cfg.d_c)
        # v2.1: lookahead on the FINAL Stage-C block only. Right context through
        # stacked causal convs is ADDITIVE -- v2.0 put it on all four blocks, which
        # is 640 ms, not 160 ms, and breaks locked constraint C10. See §6.4.
        self.c  = nn.ModuleList(mk(cfg.d_c, cfg.n_state_c,
                                   cfg.lookahead_c if i == cfg.blocks_c - 1 else 0)
                                for i in range(cfg.blocks_c))
        self.ctc = nn.Linear(cfg.d_c, cfg.vocab)
        self.aux = nn.Linear(cfg.d_c, 6)            # endpoint (3) + prosody (3)

    def forward(self, mel):                          # mel (B, n_mels, T)
        k = self.cfg.conv_k
        x = F.pad(mel.unsqueeze(1), (4, 0))          # causal on time
        x = F.relu(self.s0(x))
        x = F.relu(self.s1(F.pad(x, (2, 0))))        # (B, C, F', T')
        x = self.s2(x.permute(0, 3, 1, 2).flatten(2))
        for blk in self.a: x = blk(x, self.cfg.chunk)
        x = self.ab(x)
        for blk in self.b: x = blk(x, self.cfg.chunk)
        x = self.bc(x)
        for blk in self.c: x = blk(x, self.cfg.chunk)
        return self.ctc(x), self.aux(x)

model = KinASR(cfg).cuda()
n_par = sum(p.numel() for p in model.parameters())
print(f"parameters: {n_par:,}   (§6.6 target 1,524,646 / C2 ceiling 1,600,000)")
# v2.1: assert EXACT equality, not just the ceiling. v2.0 asserted only <= 1.6M,
# which compares against nothing -- which is how a 320-parameter error survived in
# a table labelled "verified arithmetic". If you change §6.6, change this together.
assert n_par == 1_524_646, f"§6.6 says 1,524,646, model has {n_par:,}"
assert n_par <= 1_600_000, "over C2 — trim before training, not after"
```

### Cell 8 — Training loop

```python
from torch.utils.data import DataLoader

feat = LogMel(cfg).cuda()
loader = DataLoader(Utts(train_ds, cfg), batch_size=cfg.batch, shuffle=True,
                    num_workers=2, collate_fn=collate, drop_last=True)
opt   = torch.optim.AdamW(model.parameters(), lr=cfg.lr, weight_decay=0.01,
                          betas=(0.9, 0.98))
sched = torch.optim.lr_scheduler.OneCycleLR(opt, cfg.lr, total_steps=cfg.steps,
                                            pct_start=cfg.warmup / cfg.steps)
scaler = torch.amp.GradScaler("cuda", enabled=cfg.amp)
ctc_loss = nn.CTCLoss(blank=BLANK, zero_infinity=True)

step, it = 0, iter(loader)
while step < cfg.steps:
    try:                 wav, wlen, texts = next(it)
    except StopIteration: it = iter(loader); continue
    wav = wav.cuda()
    tgt  = [torch.tensor(encode(t)) for t in texts]
    tlen = torch.tensor([len(t) for t in tgt])
    with torch.amp.autocast("cuda", enabled=cfg.amp):
        mel = feat(wav, train=True)
        logits, _ = model(mel)
        # 8x total time reduction: stem stride 2, then two downsamplers (2 x 2 x 2).
        # v2.0's comment said "4x" while the code divided by 8; the code was right.
        # That one wrong comment was aimed straight at Cell 9's debugging note.
        olen = torch.div(torch.div(wlen, cfg.hop_length, rounding_mode='floor'),
                         8, rounding_mode='floor').clamp(min=1)
        # v2.1 (§8.5): CTC has no valid alignment when olen < tlen. zero_infinity=True
        # would silently zero those losses instead of raising, hiding the damage.
        assert (olen >= tlen).all(), (
            f"CTC infeasible: min(olen-tlen)={int((olen-tlen).min())}. "
            "At 12.5 Hz with a 512-token vocab this is a real risk -- see §8.5 gate S3.")
        lp = logits.log_softmax(-1).transpose(0, 1)
        loss = ctc_loss(lp.float(), torch.cat(tgt).cuda(), olen.cuda(), tlen)
    opt.zero_grad(set_to_none=True)
    scaler.scale(loss).backward()
    scaler.unscale_(opt); torch.nn.utils.clip_grad_norm_(model.parameters(), 5.0)
    scaler.step(opt); scaler.update(); sched.step()
    if step % 100 == 0: print(f"{step:5d}  loss {loss.item():.3f}")
    step += 1
```

### Cell 9 — Greedy decode and WER

```python
import jiwer

@torch.no_grad()
def evaluate(n=200):
    model.eval(); hyps, refs = [], []
    for i in range(n):
        wav, sr, text, *_ = dev_ds[i]
        logits, _ = model(feat(wav.cuda(), train=False))
        ids = logits.argmax(-1)[0].tolist()
        out, prev = [], -1
        for t in ids:                              # CTC collapse
            if t != prev and t != BLANK: out.append(t)
            prev = t
        hyps.append(decode(out)); refs.append(text.lower())
    model.train()
    return jiwer.wer(refs, hyps)

print(f"greedy WER (dev-clean, 200 utts): {evaluate():.3f}")
```

**Read this number correctly.** On `train-clean-100` for 4 000 steps with no
distillation, expect roughly 0.35–0.55. That is not a result — it is a plumbing check.

Debug order if it is worse, **most likely cause first**:

1. **Label/audio mismatch.** The single most likely cause. v2.0 cropped audio without
   cropping the transcript; `Utts` filters instead (Cell 3). If you reintroduce
   cropping, crop on utterance boundaries or with alignments.
2. **CTC infeasibility** — `olen < tlen`. The Cell 8 assertion now catches this, but
   check the downsampling factor is 8, not 4.
3. **Tokenizer round-trip** — `decode(encode(t)) == t` on a sample.
4. **Only then, the recurrence.** Inspect the distribution of `a`. v2.0 listed this
   *first*, which would have sent you to the model when the bug was in the data
   loader — the failure it describes and the failure it was most likely to encounter
   were not the same thing.

### Cell 10 — Export hooks

```python
import json, numpy as np

torch.save({"cfg": cfg.__dict__, "model": model.state_dict()}, "/content/kin_dev.pt")

report = {"total_params": n_par, "budget_c2": 1_600_000,
          "per_module": {n: sum(p.numel() for p in m.parameters(recurse=False))
                         for n, m in model.named_modules()}}
json.dump(report, open("/content/memory_report.json", "w"), indent=2)

# Golden vectors for the eventual integer reference (§5.2.1, prime directive 5).
# v2.1: `x` is ALREADY a mel spectrogram, so it goes straight into the model.
# v2.0 passed it through `feat` a second time, producing a 4-D tensor and a
# RuntimeError from conv2d on a 5-D input.
model.eval()
with torch.no_grad():
    x = torch.randn(1, cfg.n_mels, 400).cuda()
    logits, aux = model(x)
np.savez("/content/golden_dev.npz", mel=x.cpu().numpy(),
         logits=logits.cpu().numpy(), aux=aux.cpu().numpy())
print("wrote kin_dev.pt, memory_report.json, golden_dev.npz")
```

Copy all three to Drive before the runtime recycles.

### 12.1 What this run does and does not establish

**Does:** the topology builds and fits C2; the chunked scan matches its reference;
CTC aligns at the intended frame rate; the parameter report matches §6.6; the export
path produces golden vectors.

**Does not:** anything about accuracy, quantization, streaming behaviour, adaptation,
or on-target performance. Do not quote Cell 9's number as a result.

**v2.2 — and it says nothing about data.** Cell 3 loads `train-clean-100` because it is
the smallest thing that exercises the pipeline, and `train-clean-100` is read audiobook
speech: the single least representative slice of §11.2's pool for a note-dictation
product. That is the correct choice for a plumbing test and the wrong choice for any
conclusion. Ablation **D3** — does embedding-based selection beat random sampling at
equal hours — is the first data experiment that means anything, and it needs a
heterogeneous pool, so it runs off-Colab from the start.

---

## 13. Scale-out — the real training run

Off-Colab, per C12. Colab's session limits and single-GPU ceiling make the §11.1
sequence impractical there past step 2.

**Shape of the run.**

| Stage | Data | Hardware | Wall clock (est.) |
|---|---|---|---|
| **Acquire + shard** 🆕 | pool → webdataset tars | network + CPU | **network-bound, days** — see storage below |
| Pseudo-label + curate (§11.2.4 steps 1–4) | pool → candidates | 8× GPU + CPU | **~1 h** taking Granary's manifests · **1–4 days** re-transcribing with Parakeet TDT · *13–16 days with Whisper large-v3* |
| **Embedding + selection** (§11.2.4 step 5) | candidates → rung | 1–2 GPU | ~1 day |
| Student steps 1–4, **first rung** (D0) | Layers 1–4 | 8× A100/H100 | 2–4 days |
| Student, **each later rung**, warm-started 🆕 | D1…D4 | 8× A100/H100 | **1–2 days per rung** |
| Steps 5–8 (adaptation, pruning) | subset | 1–2 GPU | 2–3 days |
| Steps 9–11 (QAT) | subset | 1–2 GPU | 3–5 days |
| **§16.1 ablations** 🆕 | 14 of them, at D0 scale | **1 GPU each, run concurrently** | **off the critical path if parallelised** — see below |
| *Teacher B (§11.3) — **only if KD1 promotes it*** | Layer 1, ~12 000 h | 4–8× A100/H100 | *2–4 days **plus** the 12.5 Hz encoder work, which is unbounded* |

These are order-of-magnitude figures for planning, not commitments.

**Critical path.** Frame-KL deferred, Granary reused, rungs warm-started:
1 + 4 + (4 × 2) + 3 + 5 ≈ **21 GPU-days**. The same plan with Whisper pseudo-labelling,
cold-started rungs and Teacher B on the critical path: 14 + 1 + 4 + (5 × 4) + 3 + 5 ≈
**47 days**, plus an encoder problem with no known duration.

Read the two columns carefully, because they do not say what the obvious guess says.
**The teacher was never the expensive part.** Inference is only ~12 of those 47 days, and
Granary or Parakeet removes almost all of it — but deleting pseudo-labelling *entirely*
still leaves ~33 days. The ladder is the cost and Teacher B is the risk. Note also that
the three routes differ in **inference**, while steps 1–4 also carry VAD, forced
alignment, hallucination filtering and punctuation restoration over the whole pool; with
Parakeet the inference stops dominating and that curation becomes the floor. Only the
Granary route escapes it, which is why §11.2.4 says take the manifests.

**Rungs are warm-started, not retrained.** The ladder varies data volume, not
architecture (§11.2.4), so each rung continues from the previous rung's checkpoint. Only
D0 pays full training. This is what makes the §11.2.4 stopping rule — *confirm one rung
past any apparent plateau* — affordable rather than a doubling.

**Storage, which v2.1 did not price at all.** 172 200 h of 16 kHz mono PCM16 is
172 200 × 3600 × 32 000 B = **~19.8 TB decoded**. Compressed download is source-dependent
(Emilia-YODAS ships mp3, Libriheavy flac) and lands around **5–10 TB** — an estimate, not
a verified figure. Two consequences: the sharded-streaming requirement below is
**mandatory, not stylistic**, and a materialized decoded tree is not merely bad practice,
it does not fit on ordinary hardware.

**These are dataloader estimates, not compute estimates — and that is the finding.**
From §10.3, inference is 36.4 MMAC/s = 72.8 MFLOP per second of audio; training is
forward+backward ≈ 3× ≈ **218 MFLOP per second of audio**. At rung D2 (10 000 h =
3.6 × 10⁷ s) one epoch is **7.85 PFLOP**. An A100 at even 10% MFU — generous, since the
§6.3 recurrence scan is sequential over time — is ~31 TFLOP/s, giving **~4 minutes per
epoch on a single GPU**. "2–4 days on 8× A100" is 384–768 GPU-hours, i.e. ~5 000–10 000
epochs. Nobody trains 5 000 epochs. The only step count in this document is `cfg.steps`
in §12 Cell 8, and nothing says what it should be.

Assumptions named per §20.3: the 3× factor is the standard fwd+bwd approximation, and
10% MFU is *assumed, not measured*. The conclusion is robust to both — at 5% MFU it is
still 8 minutes per epoch. **The GPU is not the constraint; audio decode, resampling,
augmentation and mel extraction are.** Four consequences, in order of size:

1. **Precompute the mel, once.** 100 Hz × 80 bins × int8 = 8 KB/s → **288 GB at D2**,
   which fits a single node's local NVMe, against re-decoding and re-mel-ing 1.15 TB of
   PCM16 every epoch. The saving is the eliminated CPU work, not the bytes. **Cost, stated
   plainly:** §11.2.6's waveform-domain augmentation (noise, reverb, codec, resampler,
   mic chain) must be baked in *before* the mel, so store **K pre-augmented variants** per
   utterance and sample among them per epoch, keeping SpecAugment online in the feature
   domain. This trades per-epoch augmentation diversity for throughput; **K is a
   hyperparameter and must be ablated, not assumed.**
2. **Cache Teacher B's logits if KD1 ever promotes it.** §11.3's teacher is a ~315 M
   pretrained encoder — ~200× the student — so a live teacher forward is **~67× the
   student's entire fwd+bwd cost**, making the training loop ~98.5% teacher. That is why
   §13's per-rung figures were never consistent with C6 as originally written. Full
   cached logits at D2 are 512 × 12.5 Hz × 3.6 × 10⁷ s × 2 B = **461 GB**; **top-8
   sparsified (value + index) is 14.4 GB**. Run the teacher once, not every epoch.
3. **Do not put a 1.5 M-parameter model on 8 GPUs.** DDP all-reduce is 6 MB per step
   against a step whose compute is microseconds — that is paying communication to do
   almost no work. Use **one job per GPU, eight jobs at once**. The student's own rungs
   are sequential and cannot use this, but everything in §16.1 can.
4. **§16.1's 14 ablations had no budget line at all.** That was the largest *uncounted*
   GPU cost in the plan; A5 alone is a 4-point sweep. At D0 scale with one GPU each they
   parallelise almost perfectly and leave the critical path unchanged.

**Measure before optimising any of this.** Every figure above is derived, not observed.
§12's notebook already builds the model — instrument per-step time and dataloader
throughput there and replace this table with measured numbers. Optimising against
placeholders is exactly how "3–6 days" survived two audits.

**Why discrete speech tokenizers do not help here (v2.2).** Storing SpeechTokenizer or
WavTokenizer codes instead of audio would cut that 19.8 TB by ~500×, and it is the one
place a neural codec touches a real KIN cost. It is nonetheless rejected: §11.2.6's
augmentation — noise, reverb, codec simulation, resampler normalisation, the device chain
— all operate on **waveforms**, so pre-tokenizing bakes one fixed augmentation draw in
permanently and forfeits per-epoch resampling. Codecs are also the wrong tool for the
other two jobs: they emit audio tokens, not text, so they cannot replace Teacher A's
pseudo-transcripts (§11.2.4 step 4 needs punctuation and capitalisation); and their codes
live in their own codebook, not our 512-token space, so they cannot supply Teacher B's KL
either — while running at 40–75 Hz, the same rates §11.3 already rejects as not 12.5 Hz.
The Interspeech 2024 discrete-units challenge is the direct evidence: every top ASR system
used SSL k-means tokens, **none used a neural codec**, and codec systems won the TTS
tracks instead
([Chang et al. 2024](https://www.isca-archive.org/interspeech_2024/chang24b_interspeech.pdf)).

**Requirements on the training code**, all of which the Colab notebook should be
written to satisfy from the start so nothing is rewritten later:

- Checkpoint every N steps with full optimizer and scheduler state; resume must be
  exact.
- Data as sharded webdataset/tar, streamed — never a materialized directory tree.
- DDP with gradient accumulation; the effective batch, not the per-GPU batch, is the
  hyperparameter.
- Every run writes `reports/<run-id>/config.json` with the resolved `Cfg`, the git
  SHA, and the data manifest hash. A run that cannot be reproduced from its report
  did not happen.
- Ablations (§16.1) run at reduced scale on Layer 1 only, ranked, and only the
  winner promoted to the full corpus. **One GPU per ablation, run concurrently** — not
  one ablation across all GPUs.
- **Instrument from step one:** per-step wall time, dataloader wait time, and achieved
  MFU written to `reports/<run-id>/perf.json`. A run that cannot say whether it was
  GPU-bound or input-bound cannot be optimised, and §13's own estimates were wrong for
  precisely that reason.
- Features are precomputed to sharded int8 mel with **K augmentation variants** per
  utterance; the training loop reads tensors and applies only feature-domain
  augmentation.

---

## 14. Export

v1.0 §12 carries forward. Artifacts unchanged, plus:

- `glr_params.{c,h}` — per-block `kin_glr_params`, decay LUTs, Q15 coefficient
  scales.
- `rotation.{c,h}` — Hadamard blocking descriptors. Emitted only if Q1 passes.
- `drift_audit.{c,h}` — the frozen §9.1 audit features and reference tokens.

`operator_report.json` gains a `custom_kernel` field. Any layer that lands on a
custom kernel without being one of the two authorized in §5.2 is a build defect and
fails CI.

---

## 15. Acceptance criteria

v1.0 §9.4 carries forward. Amended and added:

**Correctness**
- Bit-exact against the Python integer reference, every layer, including both custom
  kernels against their scalar references.
- `glr_scan` ≡ `glr_ref` to 1e-4 in float; `kin_glr_scan_s16` ≡ `kin_glr_scan_ref`
  exactly in integer.
- 5-minute recording, no overflow or overrun. Recurrent state never saturates int32.
- Zero dynamic allocation after init.
- Adapter passthrough at init ± 1 LSB; reset restores cold-start exactly.
- **(New) Drift guard**: 100-session adversarial simulation, adapted WER never
  exceeds cold-start WER by more than 1 absolute point (§9.1).

**Performance**

| Metric | Target | Hard limit |
|---|---|---|
| RTF at boost clock | < 0.35 | < 1.0 |
| Algorithmic latency **measured by autograd, not derived** (§6.4) | ≤ 250 ms | ≤ 400 ms |
| Streaming text lag | < 500 ms | < 2 s |
| Tail latency after stop | < 1 s | < 3 s |
| Neural weights + constants (C1) | ≤ 958 KiB | ≤ 1 020 KiB |
| Total NVM image | ≤ 1 869 KiB | ≤ 2 048 KiB |
| ASR working set | ≤ 385 KiB | ≤ 512 KiB |

**Accuracy** — §7 sets the numbers; **§11.2.10 sets what gets reported.** Per condition,
cold and adapted, never averaged. Added in v2.2:

- **The internal note-style set is the acceptance gate.** test-clean is a comparability
  anchor. Where they disagree, the note-style number decides — it is the only one
  measuring the product.
- **Worst-bucket WER is reported alongside the mean**, along every §11.2.3 axis. A model
  that is excellent on average and unusable for one accent group has not passed.
- **Per-variety WER is reported even where coverage is a known gap** (§11.2.3, AAE and
  regional US varieties). An unmeasured gap becomes a shipped defect; a measured one is
  at least a decision.

**Decoder** — v1.0 §9.4 carries forward, plus: n-gram shallow fusion (§8.2) improves
WER by ≥ 8% relative over no LM at the RTF target.

---

## 16. Ablation and reduction order

### 16.1 Decision ablations — run these, in this order

These have answers we do not have yet. Each is a gate, not an optimization.

| ID | Question | Latency cost | Decide by |
|---|---|---|---|
| **D1** 🆕 | **Mixture ratios** over the §11.2.3 style buckets. The proposed 40/25/15/15/5 is a starting point, not a decision, and it is the highest-leverage untested number in the build. | none | **Phase 1**, at rung D1 |
| **D2** 🆕 | **Is Layer 4 teaching speech or teaching the vocoder?** Grow Layer 4 and watch WER on the *real-recorded* portion of the note-style set (§11.2.7). If it does not improve, Layer 4 is fitting TTS. | none | Phase 1 |
| **D3** 🆕 | **Does embedding-based selection (§11.2.4 step 5) beat random sampling at equal hours?** Cheap, and it validates or kills the mechanism the whole data plan rests on. | none | **Phase 1, first** |
| **KD1** 🆕 | **Does frame-level KL earn Teacher B?** Train a rung with the §11.3 baseline loss, then with `λ_kd` and `λ_hid` added using a *proxy* teacher (any 25 Hz CTC model, frame-rate mismatch and all) to bound the upside. Only a clear win justifies building the real 12.5 Hz causal Teacher B. **This gate is why C6 was amended.** | none | **Phase 1, before any Teacher B work** |
| **A5** ⬆ | **State dimension.** Sweep `N` ∈ {4, 8, 16, 32} at Stage C. **Promoted to a Phase-1 gate** — see below. Stage-C N 8→32 ≈ +43 K params ≈ 21 KiB. | none | **Phase 1 gate** |
| **S3** ⬆ | CTC feasibility at 12.5 Hz × 512 tokens (§8.5). 1st-percentile frames/tokens. | none | **Phase 1 gate** |
| **P1** | int4 damage on *this* model at 1 k h and 12 k h (§2.3, §3). | none | **Phase 1 gate** |
| **IC** | Self-conditioned / intermediate CTC tap points (§8.4): after Stage B, after C0, or both. | none | Phase 1. **Rank above A4.** |
| **N1** | Dynamic Tanh in place of BatchNorm (§11.5). Dissolves three failure modes; untested in ASR. | none | Phase 1 |
| **Q1** | Does Hadamard rotation buy ≥ 0.3% absolute WER at int4, **on top of per-channel scaling**? | none | Phase 2, after step 11. If no: delete `kin_fwht.c`, leave C3 slot 2 unspent. |
| **A2** | Stage-C block repetition (4 weight sets applied 8×) vs 4 blocks once. +7.9 MMAC/s, +28 KiB SRAM, **zero NVM**. | **none, but only if the lookahead block stays last** (§6.4) | Phase 1. Strong prior in favour — §10.4 says compute is free. |
| **A3** | Does the SRAM freed vs v1.0 buy more as decoder beam width or as A2's extra state? | none | Phase 3 |
| **A4** | Stateless transducer head (276 K params) vs two more Stage-C blocks. | none | Phase 3, **after IC**. Expected +0.7–1.1 pp; measure against IC's ~free gain. |
| **A6** | Lookahead on 2 Stage-C blocks instead of 1. | **+160 ms → 320 ms total** | Phase 1, gated on P2 |

**D3 runs first among the data ablations, and the v2.2 audit weakened its prior.** The
result it tests was measured at **99 M parameters** — 66× ours — and the paper offers no
scaling evidence, so "selection beats random" is a hypothesis at our size, not a finding
being applied. If it fails, §11.2.4 step 5 reduces to filtering plus balancing, which is
still worth doing. **The ladder survives either way**: it rests on the same paper's
Table 2, where random 5% matched the full corpus on all four test sets — a claim about the
marginal value of hours that needs no selection method. Measuring the load-bearing
assumption before spending on it is the whole point of §20.3. Note D3 must also be
*built*: no code was released, so step 5 is a reimplementation (§11.2.4).

**A5 is promoted because v2.0 contained a contradiction.** Mamba-2 accepts scalar-
per-head decay *in exchange for* a large state — the published models use N = 64 or 128,
against Mamba-1's 16. v2.0 took the restriction and then set N = 4/8, which is 8–32×
below Mamba-2 and 2–4× below Mamba-1, and justified it on **SRAM** — the very axis
§10.4 argues is not binding. Because `b` and `cc` are shared across heads, `N` is
literally the rank of the time-mixing kernel sitting on top of a pure exponential decay:
N = 4 is a rank-4 long-term memory. Supporting evidence is from the LM domain rather
than ASR ([arXiv:2402.18668](https://arxiv.org/abs/2402.18668): "the larger the
recurrent state size, the better recall"), so this is a measurement, not a foregone
conclusion — but it must be measured, not assumed away.

**A6 is restated.** v2.0 described it as "lookahead 2 → 4 frames (320 ms latency, still
inside budget)". With lookahead on all four blocks that would have been **1 280 ms**.
Under the §6.4 rule the honest version of the same experiment is *a second lookahead
block*, which costs 160 ms. Run it only if probe P2 shows the first 160 ms earned its
latency.

**Budget (v2.2).** There are **14 ablations** here and §13 priced none of them until this
revision. They run at **D0 scale, one GPU per job, concurrently** — a 1.5 M-parameter
model gains nothing from data-parallel scaling (§13), so eight ablations on eight GPUs
finishes in the time one ablation would take on eight. Note that A5 is a 4-point sweep and
D1 is a mixture-ratio search, so the *job* count exceeds the row count. KD1 runs before
any Teacher B work begins; D3 runs first among the data ablations.

### 16.2 Reduction order — if NVM or compute is exceeded

Apply in this order. Rationale: shed the things whose accuracy contribution is
smallest per byte, and never shed the things §10.4 says are free.

1. Stage-C `N` 8 → 4.
2. Stage-B blocks 4 → 3.
3. Stage-C width 224 → 208.
4. N-gram LM successors per token (80 → 60 KiB).
5. Stage-B width 192 → 176.
6. Vocabulary 512 → 384. **Blocked on gate S3 (§8.5)** — this shortens nothing and
   *lengthens* token sequences, pushing the frames-to-tokens ratio toward CTC
   infeasibility, for a 14 KiB saving. Do not apply before S3 is measured.
7. Beam width 6 → 4.
8. Archetypes 16 → 8.
9. Drift audit set 256 → 128 frames.
10. Adapter rank 8 → 4 (remove slow group).
11. Correction trie 512 → 256 nodes.
12. ITN scope (drop measurements, keep numbers/times/dates).

**Do not remove:** the gated recurrence itself; int8 on the b/c/a control
projections; native QAT; two-teacher distillation; the §9.1 drift guard; prefix beam
decoding; the 12.5 Hz stage; confidence scoring; the correction API; adaptation
Levels 1–2.

---

## 17. Carried forward from v1.0 unchanged

These sections of `KIN-ASR-v1.0-spec-final.md` remain authoritative in full. Do not
duplicate them here; read them there.

| v1.0 § | Content |
|---|---|
| §2 Phase 0 | Feasibility gates 0.1–0.3 (plus §3 additions here) |
| §3 | Repository layout (plus §4 additions here) |
| §4 | `ns-cmsis-nn` API surface, except §4.2 SVDF (now unused) |
| §5 | Frontend pipeline (except 64 → 80 mel bins, C13) |
| §7.1–7.2 | CMVN and speaker archetypes (vectors widen 96 → 128) |
| §7.3–7.7 | Adapter, dynamic vocabulary, correction learning, reset, persistence |
| §8 | Output format, ITN, capitalization, word boundaries, endpointing |
| §10 | User experience, display contract, correction flow |
| §11.1 L3 | Augmentation table — **extended, not replaced**, by §11.2.6 |
| §11.5 | ITN development and test suite |
| §12 | Export artifacts |
| §13 | Build configuration |
| §17 | Adaptation and learning timeline |

---

## 18. Out of scope

Removed from v1.0's list (now **in** scope): SSM / gated linear recurrence.

Still out of scope: learned raw-waveform frontends; self-attention of any kind (KV
cache in 2 MB SRAM for minutes of dictation is a non-starter); delta-rule or
matrix-state recurrence (§2.2); mixture-of-experts (memory-bound part, wrong axis);
autoregressive neural LMs; floating-point inference; greedy character CTC; off-chip
memory; always-on operation; multi-user speaker identification; neural punctuation;
neural ITN; any language other than English.

---

## 19. Open questions

v1.0 §18's list carries forward except items 3, 4, and 9 (obsoleted by the move off
SVDF and by ablation A5). New:

16. Does BatchNorm-folding survive the streaming train/inference mismatch, or does
    §11.1 step 9 need a longer schedule than expected? (See also OQ22 and ablation N1.)
17. ~~What is the real int32 headroom on recurrent state?~~ **ANSWERED, 2026-08-14.**
    v2.0's form overflows above `a = 0.998062` and its training clamp allowed 0.9995
    — 3.9× past the rail. Resolved structurally by the `(1−a)` discretization in
    §5.2.1, which bounds the state independently of `a` with ~650× headroom. The
    question was answerable from v2.0's own numbers and should not have shipped open.
18. Teacher B retargeting: is fine-tuning a fresh 512-way CTC head on Layer 1 enough,
    or does the teacher need its encoder unfrozen?
19. Does the drift guard's 256-frame audit set generalize across speakers, or does it
    need to be per-archetype?
20. Legal: do CC-BY-4.0 attribution obligations propagate from teacher to distilled
    student? (§2.4 — counsel, not engineering.)
21. Does Stage-C lookahead interact badly with the endpointer's 200 ms trailing
    buffer, or do they compose?
22. **(v2.1)** Frozen BatchNorm statistics vs the adaptation premise (§11.5). The
    product's whole purpose is adapting to distribution shift; frozen BN statistics
    are the textbook failure mode under exactly that, and the standard remedy —
    re-estimating statistics at test time — is impossible in an integer no-malloc
    build. The §6.5 rank-8 stem adapter cannot correct per-block mis-centring in the
    11 blocks downstream. Interacts with prime directive 6 and §9.1. Ablation N1
    (Dynamic Tanh) dissolves this rather than mitigating it.
23. **(v2.1)** Does `byte_fallback` cost more in piece budget than it buys in
    representability at 511 pieces (§12 Cell 4)? The alternative is a non-emittable
    `<unk>` plus correction-trie-only handling of foreign spellings.
24. **(v2.1)** Teacher B needs an encoder that outputs at 12.5 Hz, and no standard
    pretrained speech encoder does (wav2vec2/HuBERT/WavLM are 50 Hz, FastConformer
    25 Hz). Is added subsampling plus fine-tuning sufficient, or does Teacher B need
    to be trained from scratch at our rate? This subsumes and sharpens OQ18.
25. **(v2.2, sharpened by the audit)** Does the selection result transfer down to 1.5 M
    parameters? It was measured on **Conformer-Small at 99 M** — a **66× extrapolation
    downward**, not the modest one the first draft implied — and that paper's own
    small-vs-large contrast spans just 8% in parameters (99 M vs 107 M), so it carries
    **no scaling evidence at all**. Its four target domains are also read or prepared
    speech, with the headline 36.8% on read audiobook, the style §11.2 exists to
    de-emphasise; the weakest domain was 8.4%. Ablation **D3** decides it. The ladder
    itself does *not* wait on this — it rests on the same paper's Table 2 (random 5% ≈
    full corpus), which needs no selection method to hold.
26. **(v2.2)** How much real-recorded note-style audio is enough for the eval set to be
    trustworthy? It is the gate in §11.2.10 and the anchor in §11.2.4, so its own
    variance bounds every number derived from it — and it is the one dataset nobody can
    download.
27. ~~**(v2.2)** AAE and regional US varieties are an unfilled coverage gap; CORAAL is
    evaluation-only under a per-use agreement.~~ **WITHDRAWN, 2026-08-14 — the premise was
    false.** CORAAL is CC BY-NC-SA 4.0, free and directly downloadable, and under §11.2.9's
    research-use decision it is usable for **training**. The question asked whether a
    training-usable source exists while naming the one that does. What remains is ordinary
    work, not an open question: ~150 h against 92 200 h of Emilia-YODAS is a mixture-ratio
    problem for **D1**, and per-variety WER reporting is now a §15 requirement.
28. **(v2.2)** Emilia is DNSMOS-filtered and segmented for speech *generation*. Does its
    utterance-length and audio-quality distribution bias the student, and should the
    §11.2.6 augmentation chain deliberately re-roughen it?
29. **(v2.2 audit)** **No microphone is specified for this product.** §11.2.6 item 3
    cannot be written as intended, §6.1 and v1.0 §5 both start at the digital samples, and
    `src/audio_service.h`'s `pdm_backend_t` is an empty vtable. Needs: part number,
    frequency response, sensitivity, self-noise, AOP, and the PDM→PCM decimation response.
    A hardware decision blocking a training decision, surfaced nowhere else in the spec.
30. **(v2.2 audit)** Which text normaliser? None was specified and §12 Cell 9 uses bare
    `jiwer` after `.lower()`, so every WER in §11.2.10 is incomparable across sources until
    it is pinned — and the note-style set needs its own convention, since self-corrections
    and hesitations are content there, not noise (§11.2.10).
31. **(v2.2 audit)** Nothing in §11.2 supplies **long-form** training data, yet §15 accepts
    the model on a 5-minute recording and §6.3's state persists across the whole utterance.
    Does segment-concatenation suffice, or does the recurrence need genuinely long sources
    — of which the pool has almost none? (§11.2.11)
32. **(v2.2 audit)** The 512-piece tokenizer must freeze **before** the ladder decides the
    corpus, and it sets gate S3, which gates §16.2. What text is it fitted to, and does
    refitting after D1 moves the mixture force Teacher B retraining? (§11.2.11)

---

## 20. Audit trail

v2.0 was audited on 2026-08-14, before any of it was built, along two independent
axes: **research validity** (targets and methods against the 2025–2026 literature) and
**executability** (whether the plan can actually be carried out, with the notebook code
executed rather than read). Reports:

- `scratchpad/audit_research.md`
- `scratchpad/audit_executability.md`

### 20.1 What the audits confirmed

Recorded because knowing what survived scrutiny is as useful as knowing what did not:

- **The architecture.** Both audits independently concluded the encoder design is
  sound and that none of the defects found were architectural.
- **§6.6 / §10.2 / §10.3 arithmetic** reproduces exactly. Recurrent state 46 KiB
  exactly; compute recomputed at 36.72 vs 36.4 MMAC/s claimed.
- **Cell 6's chunked scan is mathematically correct.** The parity assertion, never run
  when v2.0 shipped, passes at `3.58e-07` against a `1e-4` tolerance.
- **Cell 4's tokenizer index arithmetic is correct.** No off-by-one.
- **The `ns-cmsis-nn` API surface is real** — verified against the pinned 347 KB
  header. Two-context wrappers, `arm_fully_connected_s4`, version macros all present.
  int4 has a genuine MVE fast path, and every width in this model hits it with zero
  tail spill.
- **Teacher licensing** is as §2.4 states (Whisper MIT, Parakeet TDT CC-BY-4.0).
- **Both 2026 arXiv citations are real papers** that say what they were cited for.

### 20.2 The four load-bearing mistakes

Each was a *reasoning* failure of a distinct and recognizable kind, worth naming so the
pattern is visible next time:

1. **Composition ignored.** Lookahead was computed for one block and reported for a
   stack of four. The spec's own SRAM table already assumed the compounding version, so
   the document contradicted itself and shipped anyway.
2. **Default accepted as decision.** int4 went per-tensor because
   `arm_fully_connected_s4` is the obvious symbol, while per-channel int4 sat in the
   same header. 83% of the model got the worst available granularity by default.
3. **Evidence transplanted across regimes.** A quantization margin measured on a 600 M
   model in a different number format was used to derive a gate for a 1.5 M model —
   and the two headline design levers turned out to push against each other, which the
   derivation concealed rather than revealed.
4. **A claim of verification that verified nothing.** §6.6 called itself "verified
   arithmetic … Cell 7's assertion checks the built model against it", where the
   assertion compared against a ceiling, not the table. The label created the
   confidence; nothing created the correctness.

### 20.3 Standing rule

**Any number in this spec that is derived rather than measured must name what it was
derived from, and any claim of verification must name the check that performs it.**
All four failures above would have been caught by that rule at writing time.

**Extended after the v2.2 data audit (§20.5), because the rule as written was not enough
— §11.2 obeyed its letter and still transplanted a result across a 66× gap:**

> **A citation must name the regime it was measured in** — parameter count, corpus, test
> set, and baseline — **and a prose claim about a licence or a capability must be traced
> to the file that states it**, not to a summary of it.
>
> Naming a regime wrongly is worse than omitting it: a stated regime is one the reader
> stops checking.

### 20.4 The v2.2 data revision — a fifth pattern

The v2.1 audit ran along two axes, research validity and executability, and **neither
looked hard at §11.2**, because the data plan was inherited from v1.0 rather than
introduced by v2.0 and so did not present as a change to audit. It was the last section
still reasoning in hours.

The failure it contained is a distinct fifth pattern, worth naming alongside §20.2's four:

5. **The right premise, inverted.** §2.1 established that *the data mix* sets the ceiling
   for tiny models. v2.1 read that and raised the hour target from 20 000 to 50 000 —
   turning an argument about **composition** into an argument about **volume**, which is
   very nearly its opposite. v2.1 §11.2.2 then correctly identified domain mismatch as
   "the real data risk", proposed no fix, and left the 50 000 h target standing directly
   above it. The document diagnosed itself and did not act.

What makes this the same family as the other four: in every case a real finding was
carried one inferential step too far, or one step in the wrong direction, and the step
was never written down where it could be checked. §20.3's rule covers derived *numbers*.
The v2.2 addition is that it covers derived **conclusions** too — if a section acts on a
citation, it must state what the citation measured and in what regime, so that the gap
between the evidence and the action is visible on the page. §11.2's opening table is
written that way deliberately: three findings, each with its regime named, and the one
closest to our regime weighted heaviest and marked as such.

### 20.5 The v2.2 data audit — pattern 3, one section later

§11.2 was audited on the same two axes as v2.0 immediately after it was written. The
architecture of the section held; the evidence handling did not.

**Pattern 3 recurred inside the section that added pattern 5.** The first draft called
[arXiv:2603.05819](https://arxiv.org/abs/2603.05819) "the closest match to our situation …
a **capacity-constrained CTC model**, which is precisely what 1.5 M parameters buys." The
models are **Conformer-Small at 99 M and Conformer-Large at 107 M** — 66× our size — and
the 36.8% figure is the best of four read/prepared-speech domains, against a random-5%
baseline rather than the full corpus. §20.3's rule requires naming the regime a number
came from. The draft named it, and named it wrong, which is worse than omitting it: a
stated regime is one a reader stops checking.

The conclusion survived on **different evidence** — the same paper's Table 2, where random
5% matched the full corpus on all four sets. That result needs no selection method and
transfers downward far more comfortably. **The section reached a defensible position by an
indefensible route**, which is exactly the failure mode a citation-regime column is
supposed to prevent and did not.

**Three more, each a distinct kind:**

- **A fabricated constraint.** CORAAL was recorded as requiring a per-use agreement and
  therefore confined to evaluation. It is CC BY-NC-SA 4.0 and freely downloadable. That
  single unchecked sentence marked the AAE coverage row unfillable, generated an open
  question asking for a source it had just named, and got written up in §20.4 as an honest
  limitation. **A fabricated constraint is worse than an acknowledged gap** — a gap invites
  a fix; a constraint forecloses one, and looks like rigour while doing it.
- **A verification claim that verified less than it said.** §11.2.1 asserted that every
  hour count *and licence* was "verified against the primary source". The hour counts were,
  exactly — every one reproduced. Two licences were wrong, including Earnings-22, filed
  "unverified" because the check queried a repo root rather than the subdirectory holding
  the licence. This is §20.2 pattern 4 repeating at a smaller scale, and §20.3's second
  clause exists specifically to catch it.
- **A stopping rule contradicted by the evidence it cited.** "Stop at the first rung where
  the WER curve flattens" — but OLMoASR's 74 M curve improves, plateaus across a 4× range,
  then improves 1.5% again. The rule stops at the plateau and forfeits the largest gain in
  the curve. The authors also read their plateau as possible *capacity* saturation, which
  is the strongest available argument against §11.2's thesis and appeared nowhere in the
  draft that cited the paper approvingly.

**The diagnostic pattern across all of it:** every figure taken from a machine-readable
artefact — release JSONs, dataset APIs, table rows — was exact. Every error came from a
**prose** claim: a licence sentence, an abstract's summary, a curve described rather than
plotted. Structured data was read; prose was skimmed and paraphrased into fact.

**Standing rule, added to §20.3:** *a citation must name the regime it was measured in —
parameter count, corpus, test set, and baseline — and prose licence or capability claims
must be traced to the file that states them, not to a summary of it.*

**What v2.2 still does not fix, recorded honestly:**

- Nothing in §11.2 has been measured. It replaces a committed plan with a **ladder and
  three ablations** (D1–D3), which is a better-shaped bet, not a validated one.
- The internal note-style eval set — the gate in §11.2.10 and the anchor in §11.2.4 —
  does not exist, has no build spec, and cannot be downloaded. It is the largest unpriced
  item in the plan (OQ26).
- **No microphone exists to design §11.2.6 against** (OQ29), no text normaliser is pinned
  (OQ30), nothing supplies long-form training data (OQ31), and the tokenizer must freeze
  before the corpus it should fit (OQ32). All four were invisible until the audit.
- Common Voice's access path is unresolved (§11.2.1) and it is the named source for six of
  fourteen coverage buckets.
