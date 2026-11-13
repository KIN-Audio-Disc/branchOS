# tools — host-only generation and measurement

Never linked into firmware. `README.md` rule 5.

## genops — the single source of the op surface

The op table is the generation spine of the whole project. One table produces:

| Output | Consumer |
|---|---|
| the primitive header | `leafos::core`, `leafos::vfx`, apps |
| the wasm import surface | the sketch SDK |
| the KDP v2 encoder/decoder | `platform/` transport |
| host bindings | browser, desktop, iOS |
| the ABI tables printed into docs | humans |

**Regeneration is a gate.** CI regenerates and fails if the committed artefacts
differ, so a table edit that was not propagated is a red build rather than a
silent divergence. This is the mechanism that makes the class of bug we kept
finding — header says one thing, wire does another, one host disagrees with the
other — impossible rather than merely discouraged.

The table lives with the library that defines the ops (`gyrfalcon/`); this tool
is the runner, so the dependency points at the source of truth, not away from it.

## golden — capture and compare

- Capture frames from the software reference and from each backend (NemaP,
  browser/wasm, desktop).
- A backend is **admitted for an op only when its fixture matches the software
  reference byte for byte**. No tolerance windows: a tolerance is a drift you
  have agreed not to notice.
- Goldens are regenerated only by a deliberate, reviewed change.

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

## radialpreview — look at the pie menu

`tools/radialpreview` renders the polar-OS skeleton (`src/radial.c`,
`docs/RADIAL_OS.md` §3) through the same real artefact `textpreview` reads, and
writes one PPM per frame plus a 5 x 3 contact sheet:

```
radialpreview --metrics out/book/sepia_metrics.h --atlas out/book/atlas.rgb               --out /tmp/radial      # /tmp/radial-sheet.ppm + /tmp/radial-*.ppm
```

The frames are the ones the contract asks to be seen: n = 3/6/8/12/16 at em 12,
the same ring at em 16 (where labels stop fitting), n = 16 at em 10, a RADIAL
label ring, a **rotated** ring (one detent + three damp ticks, so the grid is
caught between two parks), two **index-mode** frames, and a ring with a
different item selected.

Every frame prints, beside its picture:

| field | meaning |
|---|---|
| `hash` | FNV-1a of the packed 240x240 RGB222 frame (the gates' hash form) |
| `draw` | wall-clock milliseconds for that frame's band draws |
| `ink`, `r2` | inked pixels and the radius² range they occupy |
| `beyond_118` | ink past the bezel's radius (c_ring's documented 1 px rounding) |
| `aperture_out` | ink the 120 px aperture would clip — must be 0 |
| `label_spill` | label pixels standing in a NEIGHBOUR sector's wedge (collisions) |
| `widest_label`, `chord@75` | the fit, as two numbers the same units |

`widest_label` and `label_spill` are measured over **every** sector's label,
including the selected one. That one is drawn in BASE ink (`label_colour`,
`src/radial.c:795`), which is black on the probe's black plane, so the probe
points BASE at TEXT while it measures and restores it afterwards: the run's
extent is what is being measured, and it does not depend on the ink. Before
that fix the widest number silently omitted the one word the shell always
draws (n = 3 reported 17 px for a 21 px word).

It is how the label-orientation decision in `RADIAL_OS.md` §10 was measured (and
how the upside-down-lower-half bug was found: the first sheet was half mirrored).

### `--sheet` — the label / selection-carrier comparison

The additive mode. It writes the same frames as above (when `--out` is also
given) and then a full comparison matrix to `/tmp/radialsheet/`:

```
radialpreview --metrics out/book/sepia_metrics.h --atlas out/book/atlas.rgb \
              --sheet                       # /tmp/radialsheet/
              [--sheet-dir DIR]             # somewhere else
              [--accent N]                  # one triple only (refuses a rejected one)
```

The matrix is **n ∈ {3, 8, 12, 16} × bisector at 12/3/6/9 o'clock × label
{none, tangent, radial} × carrier {wedge, needle, tick}**, i.e. 144 cells, one
PPM each, plus:

| file | what it is |
|---|---|
| `a<accent>_n<n>_b<clock>_l<label>_c<carrier>.ppm` | one cell, 240x240 |
| `sheet_a<accent>_n<n>_l<label>.ppm` | 960x720 contact sheet: columns = the four bisector positions, rows = the three carriers |
| `nolabel_1to1.ppm` | 960x240, n = 3/8/12/16 with **no words in the ring**, the bezel tick carrying the selection — the artefact that decides whether the ring needs words at all |

`l<none>` is a position, not a flag: the hub keeps its word and the ring draws
none. `radial` and `tangent` are the library's two label modes
(`radial.h:123-124`).

**The carriers.** `wedge` is the shipped one (`sector_ink`, `src/radial.c:654`);
`tick` is the shipped bezel tick (`band_bezel`, `src/radial.c:1110`) with no
wedge; `needle` is drawn by the tool on top of the base ring (r 94..104 at the
selected bisector). "No wedge" is done with the public token setters — the
SELECTION slot is pointed at BASE for the fill pass only — so the tool gets a
carrier it could not express otherwise **without editing `src/`**, and the base
ring at the selection is repainted in TEXT ink for the label pass so the
selected word stays legible.

**The accent triples** are three candidate Looks, each channel a level of the
RGB222 lattice (0/85/170/255) because a colour the quantiser must move is a
colour the sheet would be lying about. `kin` is the shipped default
(`0x50,0x8C,0xFF`) snapped onto that lattice. Each triple's sRGB contrast ratios
are computed **in integer** and printed before anything is drawn; a triple whose
mark pair (accent on base) is under 3:1, or whose text pairs (ring text on base,
selected label on accent) are under 4.5:1, is **REJECTED and emits nothing**.

**The columns.** One `CELL` row per frame:

| field | meaning |
|---|---|
| `bis`, `bam`, `err` | the requested clock position, the bisector the grid can actually put there, and the residual in BAM. The sectors are fixed (`lk_radial_angle`), so only a multiple of 4 reaches 3 o'clock exactly; the error is printed, not hidden |
| `hash` | FNV-1a of the packed frame (the gates' hash form) |
| `dirty` | `c_dirty_lines()` after **one detent's** ITEM|BEZEL redraw over the frame already on the plane — the partial-flush bus cost |
| `changed` | pixels that differ across that detent, both states composed on a clean plane |
| `item_rows` | rows those pixels occupy **inside the item band** (r 46..104) — the memos' "one sector / one adjacent pair" figure. A bezel tick scores 0 here by construction: it paints nothing in the ring |
| `carrier_rows` | the rows the carrier **alone** occupies at one selection — the memos' per-carrier figure, measured |
| `widest`, `chord`, `fit`, `spacing` | widest label in px, its chord at r = 75, `widest*100/chord`, and `spacing_bam` |
| `spill`, `ink`, `aperture_out` | as in the legacy rows; `aperture_out` must stay 0 |

`dirty` is the same 237 rows for every carrier — a turn repaints the whole ring,
which spans 237 of the panel's 240 rows (the committed `radial-budget` gate
reports the same 237 for its turn) — so a carrier cannot be chosen on dirty-line
cost. `changed`/`item_rows`/`carrier_rows` are the numbers that separate them,
and the PPM is the one that decides legibility.

## Rules

1. Host-only. `kin_enforce_splits()` fails the configure if a library links this.
2. Deterministic output: the same table produces byte-identical artefacts, so the
   regeneration gate means something.
3. No network access at build time.
