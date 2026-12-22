# tools — host-only generation and measurement

Never linked into firmware. The rules that matter here are in `AGENTS.md` §3
(the pin is one-way) and §7 (the gate); there is no "README rule 5".

## genops — the op surface is owned by the pinned engine

There is no `tools/genops` in this repo. The table is the generation spine, but
it lives with the library that defines the ops, in the pinned
`third_party/kin-graphics` submodule (`gyrfalcon/ops/ops.json` and the KDP
table). That family repo's own CI gate regenerates and checks the committed
artefacts; this repo consumes the result and never edits the submodule. The
compat symlinks under `third_party/kin-engines` keep old paths working but are
not a second authority. Moving the pin without that gate green is the drift
`AGENTS.md` §3 forbids.

What leafos keeps is a RECORD of what the pin claims, in
`docs/kin-engines-op-surface.json`. `scripts/gen-op-surface.mjs --check`
re-derives those four claims from the checked-out pin and fails by name on
drift; it checks the record, it does not generate ops. `scripts/gate.sh` runs
that row before configure and `tests/leafos-op-surface.test.mjs` is its
node-side proof. A table edit belongs in `kin-graphics`, not here.

## golden — capture and compare

- Capture frames from the software reference and from each backend (NemaP,
  browser/wasm, desktop).
- A backend is **admitted for an op only when its fixture matches the software
  reference byte for byte**. No tolerance windows: a tolerance is a drift you
  have agreed not to notice.
- Goldens are regenerated only by a deliberate, reviewed change.

The AS golden is a frozen exception: `tests/fixtures/as-wire-emit.golden.json`
was captured from a guest writer deleted in `afb4bcb`, and its generator and
byte-oracle test went with it. Nothing re-derives those bytes. Its live reader is
the release-only determinism row `tests/release/leafos-wasm.test.mjs`;
`tests/leafos-as-wire-golden.test.mjs` pins the corpus and its 15 writer / 6
graphics opcodes against the pinned op table. The bytes stay a historical v6
capture: its `0x0D` row is now the retired `rect_v6`, so the reader walks that
op with the old 13-byte layout but never claims a v7 decoder accepts the frame.
The newer unified `rect` and the v7 `text`/`text_shadow` rows are absent by
construction, not silently forgotten. Opcodes `0x09`,
`0x0a`, `0x0b`, `0x40`-`0x44`, `0xc0` and `0xc1` are absent by construction,
not an open gap in a writer that no longer exists.

## cost — the report

Emits the cost surface for a scene set: dirty lines, panel bytes, ops, touched
pixels, estimated cycles, audio margin, relative power. Used to answer "what did
this cost" honestly, and to keep `power_est` labelled *relative* until real
coefficients exist.

## textpreview — look at the sampler

`tools/textpreview` draws one line through `lk_text_draw` into a 240x240 plane
and writes it as a P6 PPM (no image library: PPM is a header and raw bytes, the
same reason `atlas.rgb` exists). It reads the REAL artefact — a generated
`sepia_metrics.h` and its `atlas.rgb` — by parsing the header's rows, so a
re-bake needs no rebuild and the row format has a second reader.

```
textpreview --metrics <out>/sepia_metrics.h --atlas <out>/atlas.rgb \
            --text "NOW PLAYING" --x 20 --y 130 --em 24 --angle 0 \
            --color 0 --out /tmp/now.ppm
```

It prints the layout's run count, the runs DRAWN (a space or an off-panel run is
not a draw), a per-run line (pen **and its Q8 fraction**, glyph, cell rect, em,
angle, palette slot), how many plane bytes changed, the coverage statistics
(ink, edge, mass, weight per em square) and the FNV-1a of the plane — the same
hash form the gates print, so a picture and a number can be compared.

Three more modes, all dependency-free (PPM out; convert with anything):

```
                        ... --tracking 64 --word 32 --align 1 --flags 2
   --measure     the optical-weight table: em 16/24/32/48 with the size bias
                 ON and OFF (ink, edge population, mean coverage, weight)
   --sheet F.ppm one comparison sheet: em 16/24/32/48/64 rows of one string, the
                 tracking series 0/+64/+128 q8, centred and right-aligned rows,
                 and the same 45-degree line with and without tracking
```

`--tracking` / `--word` are in **1/256 em** (64 = a quarter em = 8 px at
em 32), `--align` is 0 left / 1 centre / 2 right, and `--flags` bit0 trims the
first glyph's left bearing while bit1 disables the optical weight bias. Each
`--sheet` row is drawn on a zeroed plane and cropped into a stacked PPM with a
grey separator, and one `SHEETROW` line per row carries its parameters, ink
count, mass, weight and the FNV-1a of the band — so a reviewer has a picture
AND a number for every row.

Host-only, not a test, not in the library: it exists so a human can see whether
text is blurry, clipped, hollow, wrong-facing or right, instead of trusting a
hash. Convert the PPM with anything; nothing here depends on the converter.

## Rules

1. Host-only. `kin_enforce_splits()` fails the configure if a library links this.
2. Deterministic output: the same table produces byte-identical artefacts, so the
   regeneration gate means something.
3. No network access at build time.
