# The leafOS song catalog — format, reader, and backend contract

> **Boundary:** this file specifies the song-catalog format; the retired C catalog TU reads the pica pack descriptor, a different in-tree catalog notion. The canonical device playback split is `site/docs/AUDIO_PLAYBACK_STATE.md`; leafOS names an asset id, while the device resolves bytes.

> **Status: specification. Nothing in this tree implements it.** the retired C layer TU is
> a stub file: the four layer bodies keep their visibility check and a documented
> contract, and paint nothing (the retired C layer TU). Every layout below therefore
> feeds a contract, not code. The format is frozen by *this* file until a version
> bump; the two places it bites first are `record_stride` and the size table, so
> both are stated as arithmetic a reader can redo with a calculator.
>
> **Three corrections to an earlier draft of this document, all structural.** (1) The
> catalog is **not** memory-mapped bytes that a pointer can address: it is a file on
> expandable storage, read through a caller-supplied `read()` (§4.1). A music player
> has to grow, and a resident index cannot. (2) Images are stored **undithered** in a
> format richer than the panel, and the frame writer applies the quantizer at blit
> (§3.6, now a superseded strategy) — which is only meaningful because a richer
> source retains the precision the panel lacks. The live policy is gyrfalcon's
> single blue-noise quantizer at `site/docs/QUANTIZATION_AUTHORITY.md`; no bytes
> change here. (3) Text is stored **twice per string**: the canonical
> UTF-8 the library was normalised to, and an ASCII *fold* computed by the producer
> for a panel that has 96 glyphs and no way to grow them at run time (§3.3, and O19
> in §10, resolved). The earlier draft's ASCII-only rule is withdrawn: forcing
> transliteration at the producer silently mangles a music library.
>
> Vocabulary: determinism rules D1–D6 are in [`LEAFOS.md`](./LEAFOS.md) §3; open
> questions O8 and O9 are in [`KIN_SPEC.md`](./KIN_SPEC.md) §9. This document
> continues that series at **O10** — it invents no parallel numbering, and until
> `KIN_SPEC.md`'s index lists them, this file is the index for O10–O24.

## 1. Why this exists

LIBRARY and NOWPLAY have a layout and nothing to draw. The layout is written down
in the stub contracts — eight crate rows at `y = 60 + i*12` with the accent box at
`x 52..188` (the retired C layer TU), a NOWPLAY bar at `x 20..220, y 150`
(the retired C layer TU), `"library"` plus an ART line at `y=30/44`
(the retired C layer TU) — and every one of those bodies returns immediately after
its visibility check. The only row identity that exists today is
`lk_crate.ids[LK_CRATE_MAX][LK_ARTID_LEN]`: 32 handles of 12 bytes holding the
literal strings `ART0`..`ART7` (`include/leafos/leafos_core_registry.h:103`, seeded
at the retired C registry TU). That is a placeholder for a catalog, not one.

The drawing primitives already exist and were each proven on their own:

| Primitive | Where | What it gives the catalog |
|---|---|---|
| 6x8 ASCII text | `gyrfalcon/include/gyrfalcon_color.h:385` (`c_text`) | one 6-px cell per byte; 5x7 ink in a 6x8 cell (`gyrfalcon/src/font_6x8.c:11-13`) — and ASCII 32..127 is the *entire* repertoire, which is why §3.3 stores a drawable fold beside every canonical string |
| true-colour blit | `gyrfalcon/include/gyrfalcon_color.h:419` (`c_image`) | packed RGB222, stride-aware, **1:1 only — no scaling anywhere in the engine** |
| work-buffer writer | `gyrfalcon/include/gyrfalcon_color.h:443` (`c_quantize_frame`) | legacy Bayer 4x4 pass (superseded by `site/docs/QUANTIZATION_AUTHORITY.md`), exact levels snap, panel coordinates |
| cover binding | `include/leafos/leafos_core.h:296` (`lk_cover_bind`), `:310` (`lk_cover_blit_rows`) | a pointer, a stride, a row range — never a copy |
| the draw site | the retired C draw TU; screen rows at the retired C draw TU (`k_screen_cover[3] = {0,1,1}`) | where a blitted image lands: between the wash and the layers |

What is missing is the **catalog model**: identity, ordering, text, images of
several sizes, and the contract that serves them. The web consumer already
normalises the metadata and already bakes the derivative, so this is a format and
contract problem, not an integration problem: `KIN_RGB222 = 240`
(`services/processing/src/contract.ts:35`), `packRgb222` with the inscribed-circle
mask (`services/processing/src/kin.ts:4`, `:56-72`), `quantiseChannel`
(`services/processing/src/kin.ts:44`) proven byte-identical to the V1 packer for
every (value, dither cell) at `tests/processing-v3.test.mjs:37`, emitted as
`kin/240-rgb222/<base>.bin` (`services/processing/src/pipeline.ts:151-152`, key set
at `services/processing/src/contract.ts:102-106`).

**One format, one reader, two storages.** The device reads the file from removable
storage; the emulator has the same bytes in memory after one fetch. Both go through
the same read abstraction (§4.1), so there is one code path and one set of hashes —
the discipline the cover surface adopted for a single image
(`include/leafos/leafos_core.h:220-233`, the retired C draw TU), extended to a file
that is far larger than any RAM this machine has.

## 2. Domain model

One catalog **entry** is one release in v1. Deliberately narrow.

| Field | Type | Required | Meaning / source |
|---|---|---|---|
| `id` | u32 | **REQUIRED**, strictly increasing down the file | the backend's stable release id; unchanged across refreshes |
| `title` | UTF-8 bytes, 1..63, whole code points | **REQUIRED**, non-empty | the title in canonical form — what any string comparison or future search key reads, **never drawn** on today's panel |
| `title_fold` | ASCII bytes, 1..63 | **REQUIRED** whenever `title` is non-empty | the folded display form of `title` (§3.3); the only caption any draw path reads |
| `line` | UTF-8 bytes, 0..63 | optional | the secondary line in canonical form: artist / label / year, pre-joined |
| `line_fold` | ASCII bytes, 0..63 | optional, `0` = no cells | the folded form of `line`; `0` renders as nothing, exactly like an absent line |
| `track_no` | u16 | optional, `0` = none | position when the entry is a track; `0` for a release |
| `duration_s` | u16 | optional, `0` = unknown | the entry's runtime in seconds |
| images | zero or one payload per declared size | optional per size | §3.2, §3.4 |

**Why `title` is required and emptiness is refused.** "Never a blank row, never a
guess" is only structural if a record cannot exist without a name. A producer with
no title is not stuck: the consumer's release model already defaults a missing
title to `Untitled`, so the normalisation exists upstream of the format. The same
argument applies to the fold, in one direction only: a non-empty `title` **must**
carry a non-empty `title_fold` (§3.3), because a row with no drawable caption is a
blank row wearing a record.

**Why the secondary line is one string and not three fields.** It is displayed as
one line and the consumer already composes it that way — joining year and label
with `·`, U+00B7, **two bytes**, both ≥ 0x80. That single fact is the whole reason
this format stores a fold: the device font has 96 glyphs, ASCII 32..127
(`gyrfalcon/src/font_6x8.c:11-13`, `:17`), `LK_FONT_6X8` is the only enumerator
(`gyrfalcon/include/gyrfalcon.h:37`) and `c_text` substitutes `?` for any byte
outside that range (`gyrfalcon/src/ctext.c:22-23`). A canonical `·` is therefore
**two question marks** on the panel, and no amount of UTF-8 in the file changes
that. What the panel gets is `line_fold` (`1979 / Label`), and §3.3 makes the fold
a read-time-checked property instead of a hope (§9 `catalog-fold-complete`).

**Why store the canonical string at all, if nothing can draw it.** Because the
bytes that must survive are the ones the library actually contains, and the fold is
lossy by construction: two distinct titles can fold to the same ASCII. Forward
compatibility is the main argument for paying the bytes now — the day a wider font
exists, the renderer switches to the canonical string with **no format change**, and
the fold degrades to the fallback (§6.4). The reverse fix is not available: a
producer that transliterated into the only field would have thrown away the
original, and no later font can recover it.

**Omissions, each deliberate:**

- **No genres, no ratings, no credits.** Nothing on the panel shows them, and per
  record they are dead flash multiplied by the record count — the quantity §3.9
  proves is the dominant one.
- **No file paths, no URLs.** Art is addressed by offset into this file. Naming
  bytes is the platform's job (`docs/OS_MODEL.md` §4: art and resources belong to
  the platform, the core holds identifiers).
- **No playlists.** A playlist is a *selection over ids* — state, and immutability
  is what makes a catalog safe to stream and safe to replace atomically. State does
  not belong in the catalog: it lives in a **separate user image** (§14), not in the
  frozen 46-byte LK01 settings blob and not here.
- **No tracklist in v1.** `track_no` plus a distinct `id` expresses a track entry
  additively, so a tracklist is more records, not a new format.

**Truncation is a byte window over the fold, because one fold byte is one cell.**
`c_text` advances exactly 6 px per byte and substitutes `?` for anything ≥ 0x80
(`gyrfalcon/src/ctext.c:7-40`), so *cells == bytes* — **for the fold, and for the
fold only**, which is exact rather than approximate because the fold is ASCII by
construction (§3.3). It does **not** hold for the canonical string, and the two
counts must never be confused again: `Café del Mar` is 13 canonical bytes but 12
cells, `1998 · Circa` is 13 canonical bytes but 12 cells, and a 4-byte code point is
one character that no cell can hold at all. Every "Cells" number below is
a count of **fold** cells; no canonical byte length is ever measured against a
window.

| Surface | Window | Cells | Arithmetic |
|---|---|---|---|
| LIBRARY row label | `x 68..188` | **20** | image column 12 px at `x 52`, 4 px gutter, accent box right edge 188: `(188 - 68 + 1) / 6 = 20.17` |
| LIBRARY header line (`y=44`) | `x 8..232` | 37 → use **32** | `(232 - 8 + 1) / 6 = 37.5`; 5 cells held back for the indicator layer |
| NOWPLAY title / line | `x 20..220` | **33** | the bar's own inset (the retired C layer TU): `(220 - 20 + 1) / 6 = 33.5` |
| crate grid cell (not built) | 48 px cell, 4 px inset | **6** | `(48 - 8) / 6 = 6.67` |

The rule: **truncate to the longest prefix that fits, never wrap, never reflow.**
No ellipsis in v1 — a marker costs a cell and needs its own rule at 0 and 1 cells,
and the accent box already shows the eye where a row ends. A truncated row is a pure
function of `(fold, cells)`, so it is hashable. Truncation of the *canonical* string
is a different operation with a different rule — never split a code point (§3.3) —
and it never influences layout, because layout is arithmetic on fold cells.

## 3. The file format

One file, one namespace of **file-relative** u32 offsets, four regions:

```
[0 .. header_len)   header + size table + crc32
[off_strings ..)    string table   (str_bytes bytes)
[off_records ..)    record table   (record_count * record_stride bytes)
[off_images ..)     payloads       (compressed or stored image bytes)
                    ... up to total_len
```

Everything is little-endian and is written and read field by field, exactly as
the retired C save TU does it, so no struct layout, packing pragma or ABI assumption
leaks into the format.

### 3.1 Header

| Off | Size | Field | Value / meaning |
|---|---|---|---|
| 0 | 4 | `magic` | `4c 4b 43 54` = `LKCT` |
| 4 | 2 | `version` | `1`; any other value is refused, newer **and** older |
| 6 | 2 | `header_len` | `pad4(40 + 6*size_count + 4)` |
| 8 | 4 | `total_len` | bytes in the whole file, crc included |
| 12 | 4 | `record_count` | `n` |
| 16 | 4 | `record_stride` | `32 + 16*size_count` — redundant on purpose, and checked |
| 20 | 4 | `off_strings` | first byte of the string table |
| 24 | 4 | `str_bytes` | string table length |
| 28 | 4 | `off_records` | first byte of the record table |
| 32 | 4 | `off_images` | first payload byte |
| 36 | 1 | `size_count` | `1..4` |
| 37 | 1 | `fold_version` | **which fold algorithm produced every fold in this file** — §3.3 |
| 38 | 2 | `reserved0` | `0` |
| 40 | 6·n | **size table** | §3.2 |
| … | pad | `0` | to a 4-byte boundary |
| `header_len-4` | 4 | `crc32` | over the whole file with these four bytes read as zero |

`header_len` is 52 / 56 / **64** / 68 for `size_count` = 1 / 2 / 3 / 4 — unchanged
by the fold, because `fold_version` was carved out of `reserved0` inside the fixed
40-byte prologue rather than appended — so a whole header is at most **68 bytes**,
one read (§4.1). `size_count` is capped at 4 because `record_stride` then tops out
at 96 B, which bounds both the window read (§4.2) and the record arithmetic; four
tiers is more than the panel has surfaces.

**`fold_version` is the one field that makes the fold a format contract rather than
a producer's opinion.** It is a `u8` in the fixed prologue: `1` is the algorithm
specified in §3.3, `2..254` are reserved for later revisions of that algorithm,
and `0` and `255` are refused at `attach` (code `-5`). It exists because the fold
is *derived* data — the same canonical string folded by version 1 and version 2 may
differ, byte for byte, and then two blobs built from identical input would not be
identical artefacts (§8). Recording the version makes the fold reproducible from
`(canonical string, fold_version)` alone, which is the only form a deterministic
bake can take. Note the asymmetry, which is deliberate: a reader that has never
heard of version 7 can still **draw** a version-7 blob, because every fold is ASCII
by construction and the glyph set is ASCII — so a version bump is a producer-side
revision, never a firmware update. The version is a *provenance* record, not a
capability negotiation, and `lk_catalog_fold_version` (§5) reports it so a host can
tell which algorithm to re-run.

The CRC covers the whole file, images included, because a torn write does not
respect sections. It is the same polynomial and the same `0xFFFFFFFF` conditioning as
the retired C save TU (`crc_step`), fed with the CRC field itself as four zero bytes —
a two-call update, not a second algorithm. It doubles as the file's identity (§4.4).

### 3.2 Size table — a set, not a choice

`size_count` entries of 6 bytes, ordered by **(w, h) ascending**, so index 0 is
always the smallest tier and `size_count-1` the largest.

| Off | Size | Field | Meaning |
|---|---|---|---|
| 0 | 2 | `w` | payload width in pixels |
| 2 | 2 | `h` | payload height in pixels |
| 4 | 1 | `format` | pixel encoding, §3.2.1 |
| 5 | 1 | `flags` | bit0 = the producer baked the circle mask into **every** payload at this size; bit1 = **definitely opaque** (every payload byte's reserved bits are zero, so a byte hash is meaningful); bits 2..7 reserved, must be 0 |

Three facts force a *set* rather than one chosen size:

1. **The renderer cannot scale.** `c_image` blits 1:1 from packed bytes with a
   stride (`gyrfalcon/include/gyrfalcon_color.h:419`, `gyrfalcon/src/cblit.c:103`).
   There is no resize and no filter anywhere in the engine. A consumer that wants a
   size the file does not carry has exactly two honest answers — draw a placeholder,
   or draw nothing — and both require knowing the size is absent, which is what a
   declared table gives it.
2. **A row image is bounded by the row pitch.** LIBRARY rows are 12 px apart
   (the retired C layer TU). A row image taller than 12 px overlaps the next row, so the
   row tier is ≤ 12x12 or the layout changes (O15).
3. **Cost is dominated by the largest tier, so membership must vary per record.** A
   240x240 face is 57,600 B at RGB222 and 172,800 B at RGB888 *before* compression.
   Every record carrying the largest tier is an owner decision (O10), and the format
   must permit "a full face for the featured few, a row thumb for all" in one file
   (§3.9).

A declared size is a **claim**, and the reader enforces it: every present descriptor
at index *i* must match size *i*'s geometry and byte arithmetic, and must not
contradict its flags. A claim nobody checks is a comment.

#### 3.2.1 Formats — the source must out-resolve the panel

Storing undithered and dithering at blit (§3.6) is only possible if the stored image
carries **more precision than the panel**. The frame writer's exact-level snap rule
(retained by the gyrfalcon-owned policy at `site/docs/QUANTIZATION_AUTHORITY.md`,
which supersedes the Bayer matrix named here) still applies: a value already
representable in the target is emitted exactly and never dithered — `gyrfalcon/src/rgb222.c:16-18` ("exact levels still snap
(`v*3 % 255 == 0` ⇒ no spread)") and `:79-82` ("an exact level stores 16, which no
cell reaches"). An RGB222 source is by definition exactly a panel level, so it has
no residual to dither with and strategy (B) would silently behave like (A) with
extra steps. Hence `format` must be able to name formats **richer than the panel**:

| id | format | bits/px | bytes/px | 240x240 raw | note |
|---|---|---|---|---|---|
| 0 | RGB222 | 6 | 1 | 57,600 | panel-native; the degenerate case, legal forever |
| 1 | RGB444 | 12 | 1.5 | 86,400 | requires `w*h` even (see below) |
| 2 | RGB565 | 16 | 2 | 115,200 | same packing the engine already emits (`gyrfalcon/include/gyrfalcon_color.h:98`, `:124`) |
| 3 | RGB888 | 24 | 3 | 172,800 | the work-buffer representation verbatim |
| 4..255 | — | — | — | — | reserved: an unknown format refuses the file |

`raw_len` must equal `w*h*bytes_per_pixel` **exactly**, so for `format 1` the rule is
`(w*h*12) % 8 == 0`, i.e. `w*h` even — true for every tier this document recommends
(12x12 = 144, 48x48 = 2,304, 240x240 = 57,600) and refused otherwise. `bytes/px` is
derived from `format`, never stored, so it cannot disagree with itself.

Richer is not free. The break-even rule falls straight out of the arithmetic: a
richer source must compress **better by at least the bpp ratio** just to tie the
panel-native source:

| stored format | bytes/px vs RGB222 | ratio gain needed to tie | estimated gain from removing baked dither |
|---|---|---|---|
| RGB444 | 1.5x | **+50%** | 1.5x–2x (ESTIMATE) |
| RGB565 | 2x | +100% | 1.5x–2x (ESTIMATE) |
| RGB888 | 3x | +200% | 1.5x–2x (ESTIMATE) |

So the estimate says **RGB444 is the only richer format that plausibly pays for
itself at 240x240**, and RGB565/RGB888 need more than removing dither noise is
estimated to buy. That is a *hypothesis*, not a result: the `catalog-decode-roundtrip`
gate (§9) reports bytes, and the format field makes the choice a producer parameter
rather than a format change. Recommendation in O17.

Format is **per declared size**, so precision can be mixed per tier for free: the row
and grid tiers stay RGB222 (a 12x12 RGB444 payload is 216 B and the extra precision
is invisible next to text), while the face tier uses the richest format that
measures well.

### 3.3 String table

NUL-terminated, offset-addressed, and always prefixed with a single `0x00` so
`off_strings` names the canonical empty string. **Four strings per record**, in this
fixed order and no other: `title` (canonical UTF-8), `title_fold` (ASCII),
`line` (canonical UTF-8), `line_fold` (ASCII).

- `line_len == 0` is legal and means "no line"; its `line_off` is `off_strings`,
  and its `line_fold_off` is `off_strings` too. There is no NULL string pointer in
  the format, so no caller has to test one.
- Strings appear in **record order, title then title-fold then line then
  line-fold**, NUL-terminated, no padding, no deduplication: the table is a pure
  function of the records (§8), and `title_off` is monotone, which is one cheap
  check. No deduplication has a visible consequence that must not surprise a
  reader of a dump: **a pure-ASCII title stores its fold as a second, identical
  copy** (§3.8 shows exactly this). That is the price of a table whose every offset
  is a prefix sum instead of a search.
- `title_len` 1..63 **bytes of UTF-8**, a whole number of code points, therefore 1
  to 63 code points depending on the script. `title_fold_len` 1..63 **ASCII bytes**.
  `line_len` 0..63 canonical bytes, `line_fold_len` 0..63 ASCII bytes. 63 is not
  arbitrary: the widest window in §2 is 33 *fold* cells, so the storage cap is
  always wider than any display window and truncation is always a *display*
  decision — the file never pre-truncates, so a future wider window needs no
  re-bake. The two caps are independent (bytes of one encoding each), and neither
  is a cell count for the canonical field.
- **Why not fixed-width:** a fixed 64-byte field wastes the difference on every
  short title and still needs a sentinel for the empty line. **Why not one
  length-prefixed block:** a prefix buys nothing once the terminator is required,
  and it makes the section opaque to a reader that wants one string (the reader
  walks at most 63 bytes, once per visible row).

**What the reader checks, and what it does not.** Read-time checks are the ones that
need no table: every `title`/`line` byte is **well-formed UTF-8** (a lead byte
introduces exactly the continuation bytes the code point needs, no surrogate, no
overlong, nothing above U+10FFFF), the string ends on a code-point boundary at
`off + len` with the NUL right after it, and it contains **no code point below
U+0020** (a caption is one line, and a raw `\n` would either draw as a box or split
a row's arithmetic). Every `*_fold` byte is **< 0x80**. The one check that would
need a table — that the canonical string is **NFC** — is a *producer* obligation,
enforced by a host gate (§9 `catalog-structure`) and never on the device, so no
firmware carries normalisation data. NFC is required because it is what lets
identity and search compare canonical strings bytewise, with no table on either
side.

#### 3.3.1 The fold algorithm — a named, versioned part of the format

Two implementations must produce **byte-identical folds**, so the algorithm is a
contract, not a producer's judgement call. Fold **version 1**:

1. decode the canonical string as UTF-8 (already validated above);
2. **NFKD** — compatibility decomposition, per a **pinned** Unicode data version
   (version 1 pins Unicode 15.0.0; changing the pin is a fold-version bump, because
   two Unicode releases can decompose the same input differently);
3. **drop combining marks**: every code point of general category `Mn` or `Me`.
   `Mc` is *not* dropped — those are spacing marks that carry a vowel, and deleting
   them changes the name rather than folding it;
4. **map the remaining non-ASCII code points through a fixed table**, one row per
   code point, published alongside the producer. Version 1 maps U+00B7 to `/` (the
   case §2 depends on) and a small set of dashes, quotes and ellipses to their ASCII
   look-alikes. **This document fixes the algorithm, not the table's contents** —
   the table is data that ships with the version, and the version id is what makes a
   blob's bytes reproducible;
5. **any code point the table does not map becomes `?`**;
6. ASCII `0x20..0x7E` passes through **unchanged — v1 applies no case mapping at
   all**. (`0x7F`, DEL, is not an ASCII graphic and falls to rule 5 like any other
   unmapped code point.) Case rules are the classic locale trap (`i`/`I`, `ß`/`SS`, the Turkish
   dotless i), and the glyph set has both cases, so there is nothing to buy by
   touching them.

The result is ASCII by construction, therefore one byte per cell (§2), and idempotent
(`fold(fold(s)) == fold(s)`), which the gates assert.

**The fold is produced by the producer, never the device.** Firmware must not carry
a transliteration or decomposition table, for three reasons in descending order of
weight: (i) **every grammar change would become a firmware update** — the pin is a
commit in another repository (`README.md:34-50`) and a table revision must not
wait for a pin bump; (ii)
**auditability** — a fold computed at bake time appears in the diff of the blob as
text, and a reviewer reads it; a fold computed on the panel is invisible until it is
wrong on a screen; (iii) **flash** — a covered NFKD table is thousands of bytes to
tens of kilobytes depending on coverage (ESTIMATE: 8 KiB is a realistic floor for a
practical subset against §4.5's 13,456 B of total headroom, before any mapping
table), against 0 B for a reader that only ever checks `byte < 0x80`.

**Determinism and no locale dependence.** The fold is a pure function of
`(canonical string, fold_version)`: no ICU, no `setlocale`, no locale-sensitive case
rules, no floating point, no dependence on the host's Unicode tables at run time.
Both inputs are in the file (the string and the header's `fold_version`), so a gate
can recompute any fold in any blob.

**What reads what — the rule that keeps the two fields from being confused.**

- **Every draw path reads the fold.** Today that is not a preference but the whole
  of the glyph set: `font_6x8[96][6]`, ASCII 32..127, `LK_FONT_6X8` the only
  enumerator (`gyrfalcon/src/font_6x8.c:17`, `gyrfalcon/include/gyrfalcon.h:37`,
  `gyrfalcon/src/ctext.c:20-23`). A UTF-8 string on its own cannot be drawn — there
  are no glyphs for it — so a design that stored only UTF-8 would push boxes or
  nothing onto the panel. §6 states the rule once and refers back here.
- **Identity and search read the canonical string, never the fold.** Two records
  that fold to the same ASCII stay distinct records: `id` is the identity and the
  sort key (§3.4), and any string-keyed index (a host-side search, O13) keys on the
  NFC canonical form. Nothing keys on the fold, and a producer must not use it as a
  uniqueness or dedup key — that is what "no deduplication" costs.
- **The canonical field is what makes a wider font a renderer change, not a format
  change.** When a font with more glyphs exists, the draw path switches from
  `title_fold` to `title` and the fold degrades to the fallback for the glyphs the
  new font also lacks — with no version bump, no re-bake and no new field. Paying
  the bytes today is what buys that, and it is the main argument for paying them.

**The empty-fold rule, one rule for both strings.** `*_fold_len == 0` means "this
fold has no cells" and is legal exactly where an empty caption is already legal:

- **on `line` it is legal**, and renders identically to `line_len == 0` — nothing on
  that row, no placeholder (§6.3). A line whose fold is empty is a line nobody can
  draw, and "nothing" is the truthful rendering.
- **on `title` it is a refusal** (code `-3`, read-time), because a record must never
  draw as a blank row (§2, §6.4) — the one place where the format spends a check to
  keep a layout promise. Fold version 1 guarantees a producer can always satisfy
  this: every unmapped code point becomes `?`. The input that produces an empty fold
  from a non-empty canonical is a string of nothing but combining marks — and no NFC
  rule forbids that (a lone combining mark has no base to compose with), so the
  refusal is a real check rather than a theoretical one. A producer that meets it
  substitutes a visible cell (`?` is the natural choice); it must not ship the empty
  fold, and a reader that receives one refuses the record.
- a `*_fold_len > 0` beside a zero canonical length is also a refusal (code `-3`):
  a fold with nothing to fold is a corrupt record, not a shorthand.

**Truncation never splits a code point.** The 63-byte canonical cap is applied at a
code-point boundary, and the read-time well-formedness check makes a blob that ends
mid-sequence a refusal rather than a replacement character. The fold's cap is
independent of the canonical cap and needs no such rule, because the fold is ASCII:
**bytes == cells**, so a 63-byte fold cap is a 63-cell cap. Copying either string
into a fixed array (§5, `LK_CAT_TEXT_MAX`) applies the same rule at the shorter
length: canonical at a code-point boundary, fold at a byte.

### 3.4 Record table and image descriptors

`record_stride = 32 + 16*size_count`; records are contiguous and sorted, and every
field is explicitly sized. The **base record is 32 bytes**, up from 20: the fold adds
12 bytes, six per string (a `u32` offset and a `u16` length each), and the base stays
a multiple of 4 so every field is naturally aligned — `u32` on a 4-byte offset, `u16`
on a 2-byte one — with no packing rule and no padding inside the record.

| Off | Size | Field | Notes |
|---|---|---|---|
| 0 | 4 | `id` | **strictly increasing** down the table |
| 4 | 4 | `title_off` | canonical UTF-8 offset; `byte at title_off + title_len == 0` is checked |
| 8 | 2 | `title_len` | 1..63 bytes of UTF-8, whole code points |
| 10 | 2 | `title_fold_len` | 1..63 ASCII bytes — never 0 beside a non-empty title (§3.3) |
| 12 | 4 | `title_fold_off` | fold offset; ASCII |
| 16 | 4 | `line_off` | canonical UTF-8 offset, or `off_strings` for the empty line |
| 20 | 2 | `line_len` | 0..63 bytes of UTF-8, whole code points |
| 22 | 2 | `line_fold_len` | 0..63 ASCII bytes; `0` = no cells to draw (§3.3) |
| 24 | 4 | `line_fold_off` | fold offset, or `off_strings` |
| 28 | 2 | `track_no` | `0` = not a track |
| 30 | 2 | `duration_s` | `0` = unknown |
| 32 + 16·i | 16 | `image[i]` | descriptor for size-table index *i* |

Read it as **two 12-byte string blocks and an 8-byte tail**: bytes `4..15` are one
string pair and `16..27` the other, each `off | len | fold_len | fold_off`, so a
reader that resolves one string resolves its fold in the same window and never needs
a second pass. Four strings per record is what the fold costs; §3.9 prices it.

Descriptor, 16 bytes:

| Off | Size | Field | Notes |
|---|---|---|---|
| 0 | 4 | `img_off` | payload offset; **`0` is the only absent marker** |
| 4 | 4 | `comp_len` | bytes of payload at `img_off` |
| 8 | 4 | `raw_len` | decoded byte count — **required even for a lossless codec** |
| 12 | 1 | `codec` | `0` = stored raw; §3.5 |
| 13 | 1 | `flags` | bit0 = circle mask baked into *this* payload; bit1 = opaque; bits 2..7 must be 0; must not contradict the size row |
| 14 | 2 | `reserved` | `0` in v1; recommended to carry a payload CRC16 before v1 freezes (O22) |

`img_off == 0` is unambiguous because a valid payload can never sit at offset 0: the
header occupies `[0, header_len)`. Absent means **all** descriptor fields are zero;
`img_off == 0` with `comp_len != 0` is a refusal, not a lenient case.

`raw_len` is the decode bound and the only validation a consumer has without trusting
the encoder — it must equal `w*h*bytes_per_pixel(format)` for the declared size, and
the size-table gate asserts exactly that (§9). It is *not* a checksum: see O22.

Resolving record *i* is one multiply-add against the header, never a scan and never a
parse:

```
off = off_records + (uint64_t)i * record_stride      /* 64-bit, then narrowed (§3.7) */
```

`id` strictly increasing is the sortedness property itself, not a side effect of it:
it is what makes the streamed binary search of §4.6 possible, and it is the reason a
producer that iterates a hash map produces a blob the reader refuses.

### 3.5 Payloads and codecs

Payloads live in `[off_images, total_len)`, ordered by `(record, size)` ascending,
each starting on a **4-byte boundary**, no deduplication (two identical faces are
stored twice; dedup would break monotonicity and make the file a function of
iteration order — §8).

| codec | name | status |
|---|---|---|
| 0 | stored raw | **v1, required** — the degenerate case, legal forever |
| 1 | palette + RLE | reserved |
| 2 | LZSS, 4 KiB window | reserved, **recommended** (O16) |
| 3 | streaming entropy (Huffman/rANS) | reserved |
| 4..255 | — | reserved; an unknown codec makes that image a miss, not a crash |

**Decode is row-streaming, and that is why the row-granular blit mattered.**
`lk_cover_blit_rows` already blits a row *range* from a pointer with a stride
(`include/leafos/leafos_core.h:300-310`, the retired C draw TU), so the decoder emits
one line at a time:

```
decode line (source format)  ->  expand to RGB888  ->  blit one line into `work`
```

Peak decode cost is **one line plus decoder state, never one image**. A decoded
240x240 frame is 57,600 B at RGB222 and 172,800 B at RGB888, against 13,456 B of
headroom (§4.5) — a whole-image buffer is not an optimisation to defer, it is
impossible.

**Decoder candidates, state and ratio — every ratio here is an ESTIMATE; no codec
exists in this tree, so there is nothing to measure:**

| codec | decoder state | est. ratio (RGB222, dithered) | est. ratio (RGB444, undithered) | est. code |
|---|---|---|---|---|
| 0 stored | 0 B | 1.0x | 1.0x | 0 B |
| 1 palette+RLE | 64 B palette + 8 B | 1.2–1.6x | 1.8–2.5x | ~120 B |
| 2 LZSS 4 KiB | 4,096 B ring + 32 B | 1.8–2.4x | 2.6–3.6x | ~300 B |
| 3 entropy | ~1,024 B tables + 32 B | 2.2–3.0x | 3.2–4.8x | ~800–1,500 B |

Recommended first real codec: **2 (LZSS, 4 KiB window)**. It is the only candidate
whose decoder is small enough to audit as firmware (one byte-oriented loop, no tables
to build, bounded work per output byte), whose state is a flat ring that needs no
initialisation, and whose format lets the *encoder* restrict match distance so the
*decoder* needs no 64 KiB window. It streams a line trivially: output is produced in
order. Codec 1 costs less state but loses on the material it would be asked to carry.
Codec 3 buys the best ratio and charges the most audit surface; it is the natural
second step once the round-trip gate can compare it against 2 on committed fixtures.

### 3.6 Strategy (B): keep images undithered, dither at blit (superseded)

**Historical strategy, kept for the format arithmetic it motivated. It is
superseded as live policy by gyrfalcon's blue-noise quantizer at
`site/docs/QUANTIZATION_AUTHORITY.md` (implementation and pin propagation are
still pending).** The Bayer pass named below is no longer the live dither matrix;
leafOS keeps the RGB888 work buffer, the RGB222 ABI view, frame doors and arena.

This **was** a decision, not an option. Its consequences are easy to get wrong, so all
three are stated:

1. **The source must out-resolve the panel** — hence the richer formats in §3.2.1.
   Storing RGB222 and "dithering at blit" would be a no-op: every stored value is an
   exact panel level, `c_quantize_frame`'s exact-level snap emits it verbatim and
   never spreads it (`gyrfalcon/src/rgb222.c:16-18`, `:79-82`), and (B) would degrade
   into (A) with extra steps.
2. **The blit path was: decode line → expand to RGB888 → `work` → the then-existing
   Bayer pass** (historical; see `site/docs/QUANTIZATION_AUTHORITY.md` for the live
   policy). `c_quantize_frame` (`gyrfalcon/include/gyrfalcon_color.h:443`) already runs
   once per frame over the whole work buffer at *panel* coordinates, so the dither is
   applied exactly once, at the end of the frame, to everything on screen.
3. **This needs a renderer primitive that does not exist.** `c_image` consumes packed
   RGB222 only (`gyrfalcon/include/gyrfalcon_color.h:419`,
   `gyrfalcon/src/cblit.c:5-10`), so nothing can put an RGB444/RGB565/RGB888 source
   into the work buffer today. The missing primitive is `c_image888`-shaped: a
   true-colour source, no alpha, expanded to RGB888 and drawn through the same
   `c_plot` path so the clip stack, the round aperture, dirty lines and the counters
   stay shared instead of duplicated.

   **Cost, and where it lands.** One verb: three unpack cases (444, 565, 888) plus the
   existing per-pixel `c_plot` loop — an estimated 100–150 lines plus a golden scene
   and a parity entry (ESTIMATE). It is **not part of this repository**: `gyrfalcon` is
   a submodule pinned to the latest commit whose gyrfalcon gate is green
   (`README.md:34-50`), so the primitive is a small task in the renderer's own
   repository, then a pin bump and a `leafos` change to call it. Until that lands,
   only `format 0` is drawable and the richer tiers are an exact-match miss (§6.5)
   that draws nothing — which is a correct, visible behaviour rather than a
   wrong-pixels one.

**Why (B) should compress better than (A), stated as a mechanism rather than a
number.** (A) bakes high-frequency noise into every payload. Ordered Bayer dither is
*periodic*, so a flat area still matches (worked from the real quantiser: channel 100
gives `q3 = 300`, base level 1, remainder 45, and the cell rounds up only when
`45 + t >= 255`, i.e. for `t ∈ {221, 238, 255}` — 3 of the 16 cells, a repeating 4x4
tile). The damage is at **gradients and detail**, where the threshold crossing shifts
every tile and matches collapse to 4 bytes, whereas the undithered gradient is long
runs of one level. Under (B) the noise is added once at the end, after decode, so it
never enters the compressed stream at all. Estimated gain **1.5x–2x** at equal bpp
(ESTIMATE); the size of the win must be measured by the round-trip gate, and §3.2.1's
break-even table says what it has to beat per format.

**One simplification (B) buys for free.** Under (A) an image carries its own dither
phase, so two abutting images of the same source colour can seam, and an image's
pixels depend on the blit origin modulo 4. Under (B) the dither is applied once at
panel coordinates, so image placement no longer affects pixel values. The layouts in
§6 are therefore free to move; they are no longer constrained to 4-pixel origins.

### 3.7 Alignment and representability

- Every section offset and every payload offset is a multiple of **4**; the string
  table is padded to that boundary and payloads are padded between themselves.
- **Why 4:** the device target is 32-bit and unaligned word loads are a fault or a
  slow path depending on the part, so an aligned `u32` is directly loadable. It also
  means the record table can be read as words by a dump tool without a realignment
  pass.
- **The 32-bit trap.** `long` is 32-bit on the ILP32 target and pointers are 32-bit
  in wasm32, while the host build is LP64. Every offset here is `u32`; every size
  computation that could exceed 32 bits (`record_count * record_stride`, `i *
  stride`, `w * h * bytes_per_pixel`, `off + comp_len`, `start * stride`) is
  evaluated in **64 bits** and proved representable before it is narrowed. The
  motivating defect is real and lives in the pin: a `gyrfalcon` rect path widened its
  derived coordinates to `long` to stop overflow at extreme origins, passed every
  host gate — on LP64 `long` is 64 bits — and overflowed on the device exactly as
  before (`third_party/kin-engines/CHANGELOG.md:427-436`; the rule restated twice:
  `third_party/kin-engines/luscinia/docs/LUSCINIA_ARCHITECTURE.md:275-280` §14.2 and
  `third_party/kin-engines/sepia/docs/SEPIA_ARCHITECTURE.md:343-350` §15.1). The
  correct form is visible in the pin at
  `third_party/kin-engines/gyrfalcon/src/prims_rect.c:27-48`, and this repo already
  follows it where it matters (the retired C draw TU intersects in `int64_t`,
  the retired C draw TU refuses a row offset that `size_t` cannot represent).
- `size_count` is 1..4 and `version` is u16 but validated ≤ 255, so no in-band value
  needs a widening.
- Offsets are u32, which caps one file at 4 GiB. That is not a limit worth widening
  for: see §4.3 for how many records that permits.

### 3.8 Worked example: a three-release file

`size_count = 3` — `(12,12)`, `(48,48)`, `(240,240)`, all `format 0` (panel-native), all
`flags = 0x03` (mask baked, bytes opaque), `fold_version = 1`, and
`record_stride = 32 + 16*3 = 80`. Release 1001 has a row thumb and a grid image but no
face; 1002 has a row thumb and a face but no grid image; 1003 has only a row thumb.
Every payload is `codec 0` (stored), so `comp_len == raw_len` throughout and the
skeleton is honest.

Two releases are pure ASCII, so their folds are byte-identical **copies** of their
canonicals — the no-deduplication rule (§3.3, §8) visible in a dump, on purpose. The
third carries the two cases that actually need a fold: `Café del Mar` is 13 canonical
bytes (`é` = `c3 a9`) and folds to `Cafe del Mar`, 12 bytes and 12 cells;
`1998 · Circa` is 13 canonical bytes (`·` = `c2 b7`) and folds to
`1998 / Circa`, 12 bytes and 12 cells. Neither canonical byte count is a cell count
(§2), and the dump shows exactly why: a code point would be a cell; a byte would not.

```

0000  4c 4b 43 54 01 00 40 00 80 ed 00 00 03 00 00 00  LKCT..@.........
0010  50 00 00 00 40 00 00 00 9d 00 00 00 e0 00 00 00  P...@...........
0020  d0 01 00 00 03 01 00 00 0c 00 0c 00 00 03 30 00  ..............0.
0030  30 00 00 03 f0 00 f0 00 00 03 00 00 88 ba 1a 31  0..............1
0040  00 42 6c 75 65 20 4c 69 6e 65 73 00 42 6c 75 65  .Blue Lines.Blue
0050  20 4c 69 6e 65 73 00 31 39 39 31 20 2f 20 57 69   Lines.1991 / Wi
0060  6c 64 20 42 75 6e 63 68 00 31 39 39 31 20 2f 20  ld Bunch.1991 / 
0070  57 69 6c 64 20 42 75 6e 63 68 00 43 61 66 c3 a9  Wild Bunch.Caf..
0080  20 64 65 6c 20 4d 61 72 00 43 61 66 65 20 64 65   del Mar.Cafe de
0090  6c 20 4d 61 72 00 31 39 39 38 20 c2 b7 20 43 69  l Mar.1998 .. Ci
00a0  72 63 61 00 31 39 39 38 20 2f 20 43 69 72 63 61  rca.1998 / Circa
00b0  00 44 75 6d 6d 79 00 44 75 6d 6d 79 00 31 39 39  .Dummy.Dummy.199
00c0  34 20 2f 20 47 6f 21 20 42 65 61 74 00 31 39 39  4 / Go! Beat.199
00d0  34 20 2f 20 47 6f 21 20 42 65 61 74 00 00 00 00  4 / Go! Beat....
00e0  e9 03 00 00 41 00 00 00 0a 00 0a 00 4c 00 00 00  ....A.......L...
00f0  57 00 00 00 11 00 11 00 69 00 00 00 01 00 00 00  W.......i.......
0100  d0 01 00 00 90 00 00 00 90 00 00 00 00 03 00 00  ................
0110  60 02 00 00 00 09 00 00 00 09 00 00 00 03 00 00  `...............
0120  00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00  ................
0130  ea 03 00 00 7b 00 00 00 0d 00 0c 00 89 00 00 00  ....{...........
0140  96 00 00 00 0d 00 0c 00 a4 00 00 00 01 00 00 00  ................
0150  60 0b 00 00 90 00 00 00 90 00 00 00 00 03 00 00  `...............
0160  00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00  ................
0170  f0 0b 00 00 00 e1 00 00 00 e1 00 00 00 03 00 00  ................
0180  eb 03 00 00 b1 00 00 00 05 00 05 00 b7 00 00 00  ................
0190  bd 00 00 00 0f 00 0f 00 cd 00 00 00 00 00 00 00  ................
01a0  f0 ec 00 00 90 00 00 00 90 00 00 00 00 03 00 00  ................
01b0  00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00  ................
01c0  00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00  ................
01d0  24 24 24 24 24 24 24 24 24 24 24 24 24 24 24 24  $$$$$$$$$$$$$$$$
```

Annotated (decimal unless marked; hex where the dump is easier to follow):

| Byte span | Region | Reading |
|---|---|---|
| 0..3 | `magic` | `LKCT` |
| 4..5 / 6..7 | `version` / `header_len` | `1` / `64` |
| 8..11 | `total_len` | 60,800 = `0x0000ED80` |
| 12..15 / 16..19 | `record_count` / `record_stride` | 3 / 80 |
| 20..23 / 24..27 | `off_strings` / `str_bytes` | 64 / 157 |
| 28..31 / 32..35 | `off_records` / `off_images` | 224 (`0xE0`) / 464 (`0x1D0`) |
| 36 / 37 / 38..39 | `size_count` / `fold_version` / `reserved0` | 3 / **1** / `00 00` |
| 40..57 | size table | `(12,12)` `(48,48)` `(240,240)`, each `fmt 0, flags 03` |
| 58..59 | pad | `00 00` |
| 60..63 | `crc32` | `88 ba 1a 31` = `0x311ABA88` |
| 64 | canonical empty string | `00` — the `line_off` and `line_fold_off` of a missing line |
| 65..75 | `"Blue Lines\0"` | `title_off` of 1001 (11 bytes, ASCII) |
| 76..86 | `"Blue Lines\0"` | `title_fold_off` of 1001 — the fold stored as a second copy |
| 87..104 | `"1991 / Wild Bunch\0"` | `line_off` of 1001 (18 bytes, ASCII) |
| 105..122 | `"1991 / Wild Bunch\0"` | `line_fold_off` of 1001 |
| 123..136 | `"Café del Mar\0"` | `title_off` of 1002 (14 bytes; `c3 a9` is one code point) |
| 137..149 | `"Cafe del Mar\0"` | `title_fold_off` of 1002 (13 bytes: 12 cells + NUL) |
| 150..163 | `"1998 · Circa\0"` | `line_off` of 1002 (14 bytes; `c2 b7` is one code point) |
| 164..176 | `"1998 / Circa\0"` | `line_fold_off` of 1002 (13 bytes: 12 cells + NUL) |
| 177..182 | `"Dummy\0"` | `title_off` of 1003 (6 bytes) |
| 183..188 | `"Dummy\0"` | `title_fold_off` of 1003 |
| 189..204 | `"1994 / Go! Beat\0"` | `line_off` of 1003 (16 bytes) |
| 205..220 | `"1994 / Go! Beat\0"` | `line_fold_off` of 1003 |
| 221..223 | pad | `00 00 00`, strings to the 4-byte boundary |
| 224..303 | record 1001 | `id=1001`, `title_off=65 len 10`, `title_fold_off=76 len 10`, `line_off=87 len 17`, `line_fold_off=105 len 17`, `track 1`, `dur 0` |
| 256..271 | 1001 `image[0]` | `off=464, comp=144, raw=144, codec 0, flags 03` |
| 272..287 | 1001 `image[1]` | `off=608, comp=2304, raw=2304` |
| 288..303 | 1001 `image[2]` | **all zero — no 240x240 face** |
| 304..383 | record 1002 | `id=1002`, `title_off=123 len 13`, `title_fold_off=137 len 12`, `line_off=150 len 13`, `line_fold_off=164 len 12` |
| 336..351 | 1002 `image[0]` | `off=2912, comp=144, raw=144` — row thumb |
| 352..367 | 1002 `image[1]` | **all zero — no 48x48 image** |
| 368..383 | 1002 `image[2]` | `off=3056, comp=57600, raw=57600` — the one full face |
| 384..463 | record 1003 | `id=1003`, `title_off=177 len 5`, `title_fold_off=183 len 5`, `line_off=189 len 15`, `line_fold_off=205 len 15` |
| 464..607 | payload | 1001 row thumb, 12x12 = 144 B (`$` fill in the dump) |
| 608..2911 | payload | 1001 grid image, 48x48 = 2,304 B |
| 2912..3055 | payload | 1002 row thumb, 144 B |
| 3056..60655 | payload | 1002 face, 240x240 = 57,600 B |
| 60656..60799 | payload | 1003 row thumb, 144 B |

Every payload offset is a multiple of 4 (464, 608, 2,912, 3,056, 60,656), payloads
ascend in `(record, size)` order, and the three zeroed descriptors are the only absent
markers in the file. Note what four strings per record do to the arithmetic a reader
should redo by hand: `str_bytes` goes 75 → 157, of which **+77** is the six fold copies
with their terminators (matching the canonical strings plus one `\0` each) and **+5** is
the longer fixture caption that replaced `Mezzanine` / `1998 / Circa`; `off_records` goes
140 → 224 and the record table 204 → 240 bytes. Every payload offset then moves by the
same **+120** — 84 of string table (82 padded to 4) plus 36 of record table — and that
is the whole of the fold's effect on the image region: a uniform shift, not a
rearrangement. Relative order, alignment and sizes are untouched, which is why §3.7's
4-byte rule and the `(record, size)` ordering survive a change in how many strings a
record carries.

### 3.9 Budget arithmetic

**Index cost per record** (`record_stride`), index only, with the ASCII-only draft's
numbers beside it so the fold's real delta is visible rather than asserted:

| `size_count` | stride | (ASCII-only draft) | 1,000 records | 10,000 records | 100,000 records | Δ at 100,000 |
|---|---|---|---|---|---|---|
| 1 | 48 B | 36 B | 48,000 B | 480,000 B | 4,800,000 B | **+1,200,000 B** |
| 2 | 64 B | 52 B | 64,000 B | 640,000 B | 6,400,000 B | +1,200,000 B |
| 3 | 80 B | 68 B | 80,000 B | 800,000 B | 8,000,000 B | +1,200,000 B |
| 4 | 96 B | 84 B | 96,000 B | 960,000 B | 9,600,000 B | +1,200,000 B |

The fold costs **+12 B per record at every tier** — six per string, a `u32` fold offset
and a `u16` fold length for the title and the same again for the line (§3.4) — which is
+33% of the one-tier stride and +14% of the four-tier stride, exactly **+1,200,000 B per
100,000 records**. That is 4.8–9.6 MB at 100,000 records — inside a single 4 GiB
collection (§4.3) with room to spare — and it is **written once and never resident**
(§4.2), which is the whole point of streaming it. The index is the *small* half of the
fold's cost: the string table is the other half, and unlike the index it is not fixed
per record (§3.8 shows both halves).

**One 240x240 face, compiled.** Raw is 57,600 B (RGB222), 86,400 B (RGB444),
115,200 B (RGB565), 172,800 B (RGB888). Ratios are ESTIMATES:

| stored format | assumed ratio | bytes/record | ×500 | ×5,000 |
|---|---|---|---|---|
| RGB222, stored (codec 0) | 1.0x | 57,600 | 28,800,000 | 288,000,000 |
| RGB222, dithered (A) | 2.0x | 28,800 | 14,400,000 | 144,000,000 |
| RGB444, undithered (B) | 3.0x | 28,800 | 14,400,000 | 144,000,000 |
| RGB444, undithered (B) | 3.6x | 24,000 | 12,000,000 | 120,000,000 |
| RGB565, undithered (B) | 3.0x | 38,400 | 19,200,000 | 192,000,000 |
| RGB888, undithered (B) | 4.8x | 36,000 | 18,000,000 | 180,000,000 |

The break-even of §3.2.1 is visible in the first four rows: RGB444 at 3.0x ties
RGB222-at-2.0x exactly, because `1.5 / (3.0/2.0) = 1`. Everything richer than RGB444
needs a ratio the estimate does not promise.

**The realistic mix** — `size_count = 3` `(12, 48, 240)`, row tier RGB222, grid tier
RGB222, face tier RGB444 undithered; every record gets a 12x12 (144 B) and a 48x48
(2,304 B), and **20 featured records** also get a face. Strings at ~76 B/record — an
ESTIMATE, not a measurement of any real collection: 20-byte title + 20-byte title fold +
16-byte line + 16-byte line fold + 4 terminators. The fold half of that estimate
assumes a Latin-script library whose folds are about as long as their canonicals, which
is the honest assumption for the target and the wrong one for a CJK library (a 20-byte
canonical is ~7 CJK code points and folds to ~7 bytes, so the string table would be
*smaller*, not larger — the fold never costs more than the canonical it mirrors, up to
the mapping table's multi-character expansions).

| Component | 500 records | 2,000 records | 10,000 records |
|---|---|---|---|
| header + size table | 64 B | 64 B | 64 B |
| string table | 38,000 B | 152,000 B | 760,000 B |
| record table (80 B each) | 40,000 B | 160,000 B | 800,000 B |
| row thumbs (144 B each) | 72,000 B | 288,000 B | 1,440,000 B |
| grid images (2,304 B each) | 1,152,000 B | 4,608,000 B | 23,040,000 B |
| faces (20 featured at 28,800 B) | 576,000 B | 576,000 B | 576,000 B |
| **total** | **1,878,064 B** | **5,784,064 B** | **26,616,064 B** |

Read the table for what dominates. The 48x48 grid tier — not the faces — is the
largest line from 500 records up (61% at 500, 87% at 10,000), because it is the only
tier that is both large and universal. The record count is the dominant variable
precisely because every tier above the row thumb is multiplied by it, which makes
"how many records must the format be sized for" an owner decision (O10) rather than
an implementation detail. For contrast: 500 stored RGB888 faces would be
86,400,000 B, and 500 row thumbs are 72,000 B — a factor of 1,200.

**What the fold actually adds to the mix, in one line.** The two rows it touches go
from 19,000 → 38,000 B and 34,000 → 40,000 B at 500 records, i.e. from 53,000 to
78,000 B, against 1,152,000 B of grid images in the same file: **+25,000 B, or +1.3%
of the total**. That is the whole bill for storing every caption twice, and it is why
O19 was decidable on the merits rather than on the byte count — the bytes were never
the argument, the alternative (mangled titles plus a firmware table) was.

**Cheap companions stay cheap, and there is no substitute for them.** A 12x12 thumb
is 144 B in RGB222 and 216 B in RGB444; a 24x24 is 576 B / 864 B. Keeping a small
tier beside a compressed face is far cheaper than decoding the face to derive one,
because **the renderer has no scaler**: a row thumb cannot be produced from the face
at draw time at any price (`gyrfalcon/include/gyrfalcon_color.h:419` is 1:1). Every
size an interface needs is either in the file or absent; there is no third
possibility, which is the entire argument for a declared size table.

## 4. The device model

### 4.1 The catalog is a file, and every access goes through `read()`

The catalog is **not** memory-mapped and the core must never assume it can take a
pointer to the whole file. On the device it is a file on removable storage; in the
emulator it is the fetched bytes in memory. One abstraction covers both:

```c
/* Returns 0 only when exactly `len` bytes were read; non-zero for short or
 * failed. Pure with respect to core state, may block (the port decides how),
 * must not re-enter the core. */
typedef int (*lk_cat_read_fn)(void *ctx, uint32_t off, void *dst, uint32_t len);

typedef struct {
  void *ctx;
  lk_cat_read_fn read;
} lk_cat_io;
```

The emulator's implementation is a bounds-checked `memcpy`; the device's is a
storage read. The format does not know which. **Every** catalog access — header,
record window, string, descriptor, payload block — goes through this pointer, which
is why the same code and the same hashes serve both hosts (§9 `catalog-parity`).

What this costs: the zero-copy property is gone for the whole file. The pointer
discipline the cover surface adopted (`include/leafos/leafos_core.h:220-233`) still
holds where it can — **no image is ever copied whole into RAM**, and no index is
resident — but the reader does copy bounded regions into small buffers, enumerated
and summed in §4.5.

Read counts per operation, from the layout (all bounded by the header):

| Operation | Reads | Bytes |
|---|---|---|
| `attach` | 2 (header, then 1 byte of the string table) | ≤ 69 |
| one 8-record window | 1 (records) + ≤ 32 (strings: four per row) | ≤ 768 + 32×64 |
| one row (title, title fold, line, line fold) | 4 | ≤ 256 |
| one image descriptor | 1 (the record containing `image[i]`) | ≤ 96 |
| `find` by id | `ceil(log2 n)` (binary search) | ≤ 17 × 96 |
| one face, per decoded line | 1 block read per `LK_CAT_RDBUF` consumed | ≤ payload bytes |

### 4.2 No resident index; a window is one read

A library of thousands of records cannot keep its record table in RAM. The LIBRARY
window is **8 records** (the retired C layer TU: eight rows), so a screen reads exactly

```
read(ctx, off_records + (uint64_t)start * record_stride,
     win, 8 * record_stride)
```

— one read, `8 × record_stride` bytes:

| `size_count` | `record_stride` | one window |
|---|---|---|
| 1 | 48 B | 384 B |
| 2 | 64 B | 512 B |
| 3 | 80 B | 640 B |
| 4 | 96 B | 768 B |

768 B is the worst case, and it still fits the 1,024-byte read buffer (§4.5) with
256 B to spare — so the fold's +96 B on a four-tier window did not force a second
read, which was the constraint that mattered. The two extra string reads per row are
the real cost: resolving a row is now four bounded reads instead of two (§4.1), and
that is why §6 resolves a window's rows once and draws from the resolved array.

**Seeking is arithmetic, never a scan.** Going to record 500,000 is one multiply-add
and one read; going to 500,001 reads the same 8-record window (or one read of the
next 8). The record table therefore does **not** need to be resident, and — for
plain windowing — does not even need to be sorted. It is sorted anyway, because
search (§4.6) cannot work otherwise, and because sortedness is what makes a streamed
binary search possible at all.

The eight records are copied out of the shared read buffer into a dedicated
`cat_win` array before any string is fetched, because the string reads would
otherwise clobber the records (§4.5).

### 4.3 The u32 offset ceiling, honestly

Offsets are `u32`, so one file tops out at 2³² = **4,294,967,296 bytes**. How many
records that permits, at a few assumed per-record payload sizes:

| assumed bytes/record | records that fit |
|---|---|
| 1 KiB (row thumb only: 144 + index 80 + strings 76 ≈ 300 B, so even 1 KiB is generous) | 4,194,303 |
| 4 KiB | 1,048,575 |
| 20 KiB (one RGB444 face at 3x plus both small tiers) | 209,715 |
| 100 KiB | 41,942 |
| 200 KiB (one RGB888 face at ~1.4x, i.e. badly compressed) | 20,971 |

So the ceiling is fine for libraries in the tens of thousands with per-record faces,
and fine for four million records of thumbs. **The scaling answer is not u64 offsets**
— that doubles every offset field and every index for headroom nothing needs. The
answer is **multi-catalog**: one file per collection or per card, each with its own
4 GiB (O21).

### 4.4 Identity, and what happens when storage changes

A catalog's identity is the triple **`(version, record_count, crc32)`** — all three
are in the header, so one read establishes identity.

- **Two catalogs that look identical are the same catalog.** Re-attaching it is a
  no-op: the handle is unchanged and `cat_generation` does not advance. The honest
  caveat: a 32-bit CRC collides (1 in 2³² for a given pair), so "identical" is a
  32-bit claim. The *artefact* identity is the FNV-1a 64 whole-file hash the golden
  gate computes (§8); the CRC is the device's cheap identity, chosen because reading
  1.8 MB to answer "did the card change" is not something a power-on path should do.
- **A different identity** rebinds the handle and increments `cat_generation`, so a
  host can tell that the thing under it changed.
- **A card swapped mid-session** must never render stale offsets. The first
  short/failed read sets a **sticky** `cat_fault` flag, the window is dropped (LIBRARY
  and NOWPLAY draw no catalog content: no rows, no text, no images), and **refuse,
  do not repair** applies (`docs/KERNEL.md` §6): the only way out is a fresh
  `lk_catalog_attach`, which re-reads the header and either rebinds or fails. A
  partially read record is never rendered as if it were real (§9
  `catalog-io-failure`).
- The save blob's selection is clamped to `cat_count` on attach, because the catalog
  can change between boots and `LK01` cannot know
  (the retired C save TU); `crate count` is a `u8` clamped to `LK_CRATE_MAX` (32), so
  a catalog larger than 32 entries cannot round-trip its selection through `LK01` as
  it stands. That is a format fact that constrains O10.

### 4.5 Peak RAM — the headline budget

The headroom is arithmetic, not an estimate:
`245,760 − 1,904 − 172,800 − 57,600 = 13,456 B`
(`LK_CORE_ARENA_BYTES`, `include/leafos/leafos_core.h:85`; `sizeof(lk_core) = 1,904`
on the host build, before this slice; work 172,800 and fb 57,600 per
`gyrfalcon/include/gyrfalcon_color.h:63-64`). Peak catalog cost, with codec 2 and the
largest size set:

| Item | Bytes | Sizing rule |
|---|---|---|
| catalog handle in `lk_core` | 80 | io ctx + read fn (16 on LP64, 8 on the device), 4 section offsets, count, stride, version, `fold_version`, size_count, generation, window start/count, **and the size table copied at attach** (4 x 6 B) — so a per-row size lookup is not I/O, and `lk_catalog_fold_version` is a field read. `fold_version` is one byte and lands in existing padding: the handle does not grow |
| shared read buffer `LK_CAT_RDBUF` | 1,024 | ≥ header 68, ≥ window 768, ≥ text field 64, ≥ block read |
| record window `cat_win` | 768 | `8 × record_stride_max` (8 × 96) |
| resolved rows (caller array) | 1,472 | `8 × sizeof(lk_cat_row)` ≈ 8 × 184 — the fold is why this line grew: the row carries four 40-byte arrays (canonical and fold for each of two strings), not two |
| decoder state (codec 2) | 4,128 | 4,096 ring + 32 |
| decode line (RGB888) | 720 | `240 × 3` — one line, never one image |
| **peak total** | **8,192** | **60.9% of 13,456** |
| **remaining** | **5,264** | 39.1% |

It fits, and the margin is real but thin: swapping codec 2 for codec 3 drops the
peak to 5,120 B (leaving 8,336 B) and codec 1 drops it to 4,136 B (leaving
9,320 B), which is one more reason the codec is an open decision (O16) and not an
implementation detail. Note what the fold did and did not cost here: it added
**+768 B** — 96 of record window plus 672 of resolved rows (800 → 1,472) — and **0 B of
firmware table**, because the fold is
computed at bake time (§3.3) — a device-side fold would have consumed an estimated
8 KiB on its own (§3.3.1), which is more than the entire remaining headroom and
would have made the RAM budget the argument instead of the string quality. Two rules
keep the budget honest:

- The decoder working set and both buffers must be **members of `lk_core`**, carved
  from the caller's arena by `lk_init` — never file-scope statics. The precedent and
  the reason are in `include/leafos/leafos_core.h:194-197`: two cores in one process
  must not share a wheel, and the same holds for a ring buffer (D3/D5).
- the retired C draw TU is the enforcement point: `sizeof(lk_core) + work + fb <=
  LK_CORE_ARENA_BYTES` is a `_Static_assert`, so a field added here that outgrows the
  arena is a build failure, not a NULL core in the field. The 1,024 + 768 + 4,128 +
  720 of buffers are not part of `sizeof(lk_core)` unless they are made members, and
  if they are, **that assert is what proves the sum** — this is the paragraph to
  check first when a field is added.

There is one RAM fact this budget does **not** cover, and it is the largest one:
a decoded 240x240 plane (57,600 B at RGB222) cannot be resident at all. §4.7.

### 4.6 Search

With a streamed record table there are exactly two honest answers:

1. **No on-device search.** The wheel, an 8-row window and a curated crate of tens
   fit the hardware that exists; a keyboard does not (`host/sim_input.h` has wheel,
   tap, hold, swipe — no text entry).
2. **A streamed binary search** over the sorted record table: `ceil(log2 n)` record
   reads of `record_stride` bytes each. For 10,000 records that is 14 reads and
   ≤ 1,344 bytes; for 100,000 it is 17 reads and ≤ 1,632 bytes. No index, no cache,
   no RAM. A search *keyed on text* would compare **canonical NFC strings**, never
   folds (§3.3) — the fold is not injective, so two releases that differ only by an
   accent would collide — but neither is on the device in v1: `lk_catalog_find`
   keys on `id` only.

Both are recorded as a decision (O13) because they are different products. What is
*not* optional is the sortedness §3.4 requires: a binary search over a streamed table
is only possible because the producer sorted by a documented key (`id`). Sorting "in
the file" is therefore load-bearing for search, not a tidiness preference — and
sorting *on attach* is impossible now, because there is no resident index to sort.

### 4.7 The frame budget a decoded face cannot meet

This is a consequence of streaming that must be stated rather than discovered. A
240x240 face at RGB444 and 3x compression is ~28,800 B. `lk_draw` repaints the whole
frame every tick (the retired C draw TU), so a face blitted from the file is a face
**decoded from the file every tick**:

- 28,800 B × 60 Hz = **1,728,000 B/s** sustained from removable storage, per face on
  screen;
- with 1,024-byte block reads, **~29 storage I/Os per frame, 1,690 per second**.

Neither is a number this machine can pay, and a resident decoded plane (57,600 B at
RGB222) is 4.3x the entire headroom. So the format's decode is a **once-per-change**
operation — on screen entry, selection change, or catalog rebind — and the decoded
result must be retained *outside* the catalog code. Three candidate mechanisms, with
what each needs:

| Mechanism | What it needs | Fits today? |
|---|---|---|
| resident decoded plane in the arena | 57,600 B | **no** — 4.3x the headroom |
| resident compressed payload for the current face | ~28,800 B | **no** — 5,264 B free |
| retain the face in `work` and stop repainting that rect | a draw-policy change: the backdrop wash (the retired C draw TU) must skip the face rect, and every overlay drawn on top must be **idempotent** (identical pixels every tick) | **yes** — `work` is persistent memory, so no new RAM and no new engine verb; the risk is an overlay that blends |

Recommendation: the third, with the idempotence requirement made a gate once the
layers exist, and the decision recorded as O14. Until it is settled the honest
behaviour is **no full-bleed face at all** — NOWPLAY draws its wash and its text and
the tier is a miss (§6.5) — because the alternatives are a per-frame decode the
machine cannot pay or a resident plane it does not have. This document therefore
**does not promise 60 Hz full-bleed faces**, and says so rather than leaving a
reader to discover it.

## 5. The C API — history

**Status: history.** This is the unimplemented C-core API proposal, kept with
the format it was written beside; it is not a live authoring surface. The
AS-only tree authors library facts in the one World, and the canonical rows
stay in kin-engines/catalog (`docs/ADR/0001-the-wire-is-the-interface.md`).
The names below are the historical record of that proposal.

House style of `include/leafos/leafos_core.h`: total functions, integer only, no
allocation, NULL-safe, bounded.

```c
#define LK_CAT_ROWS 8          /* LIBRARY rows (the retired C layer TU)                */
#define LK_CAT_TEXT_MAX 40     /* 33 cells + NUL + margin for a wider window    */

typedef struct {
  uint32_t index, id;
  uint16_t title_len, title_fold_len;  /* canonical bytes / ASCII bytes (§3.3)   */
  uint16_t line_len, line_fold_len;    /* 0 = absent / 0 = no cells to draw     */
  uint16_t track_no, duration_s;       /* 0 = absent                            */
  uint8_t  n_images;                   /* == size_count                         */
  uint8_t  _pad;
  char     title_utf8[LK_CAT_TEXT_MAX]; /* canonical: identity + host search    */
  char     title[LK_CAT_TEXT_MAX];      /* the FOLD: what every draw path reads */
  char     line_utf8[LK_CAT_TEXT_MAX];  /* canonical, a prefix                  */
  char     line[LK_CAT_TEXT_MAX];       /* the fold; `fit` applies to this one  */
} lk_cat_row;

typedef struct {
  uint32_t off, comp_len, raw_len;  /* off == 0 means absent                  */
  uint8_t  codec, flags;
  uint16_t w, h;                    /* copied from the size table             */
  uint8_t  format;                  /* copied from the size table             */
} lk_cat_image;

int      lk_catalog_attach(lk_core *c, const lk_cat_io *io);
void     lk_catalog_detach(lk_core *c);
int      lk_catalog_attached(const lk_core *c);
int      lk_catalog_faulted(const lk_core *c);
uint32_t lk_catalog_count(const lk_core *c);
uint32_t lk_catalog_generation(const lk_core *c);
int      lk_catalog_fold_version(const lk_core *c);
int      lk_catalog_size_index(const lk_core *c, int w, int h);   /* -1 = none */
int      lk_catalog_size(const lk_core *c, int size, int *w, int *h,
                         int *format, int *flags);
int      lk_catalog_row(lk_core *c, uint32_t index, lk_cat_row *out);
int      lk_catalog_window(lk_core *c, uint32_t start, uint32_t count,
                           lk_cat_row *out);
int      lk_catalog_image(lk_core *c, uint32_t index, int size,
                          lk_cat_image *out);
int      lk_catalog_image_line(lk_core *c, uint32_t index, int size, int row,
                               int x, int y);
int      lk_catalog_find(lk_core *c, uint32_t id, uint32_t *out_index);
int      lk_catalog_verify(lk_core *c);
int      lk_catalog_fit(const char *s, uint32_t len, uint32_t cells,
                        char *out, uint32_t out_bytes);
```

**Both strings are in the row, and which one a layer reads is not a judgement call.**
`title`/`line` are the *folds*; `title_utf8`/`line_utf8` are the canonicals. The
naming is deliberately blunt so that a draw site cannot reach for the wrong one by
accident: **every layer reads the fold** (§6), because it is the only form the glyph
set can express, while the canonical is carried for identity comparison, host-side
search (O13) and the future font switch (§6.4). A layer that draws a canonical
string today draws `?` boxes or nothing — the exact failure this struct exists to
make hard. `sizeof(lk_cat_row)` is ≈ 184 B on the host build (2 × u32, 6 × u16, 2 ×
u8, then four 40-byte arrays, padded to 4); the four arrays are why §4.5's
resolved-row line is 1,472 B rather than 800 B.

**The canonical arrays hold a *prefix*, deliberately.** Each is copied to at most
`LK_CAT_TEXT_MAX - 1` bytes, **cut at a code-point boundary** (§3.3) so the prefix is
always valid UTF-8; a 63-byte canonical does not fit in 39. Nothing load-bearing is
lost: record identity is `id` and sortedness is on `id` (§3.4), so a host that needs
the whole canonical string reads the record and then the string through `lk_cat_io`
— one bounded read of at most 63 bytes. The lengths reported in the struct are the
lengths **actually copied**, not the lengths in the file, so `title_len <= 39` holds
here while the record may claim up to 63 — one more reason a consumer compares `id`s
and never strings.

**`lk_catalog_fit` takes fold bytes only.** `len` is a byte count and every byte is
one cell (§2), so handing it a canonical string would silently draw `?`s; there is
no width table in the firmware and, per §3.3, there must never be one. The layers
call it with the fold and the window's cell count from §2, and that is the whole of
the text-fitting contract.

Every function is **total**:

| Function | Success | Absent / no-op | Refusal |
|---|---|---|---|
| `attach` | `0`: handle bound, `cat_generation`++ when identity changed | same identity → `0`, nothing changes | negative (§5.1), previous handle intact |
| `detach` | handle zeroed, **no I/O** | NULL core no-ops | — |
| `attached` / `faulted` / `count` / `generation` | value | unbound → `0` | NULL → `0` |
| `fold_version` | the header's `fold_version` (≥ 1) | unbound → `0` | NULL → `0` |
| `size_index` | index ≥ 0 | no such size → `-1` | NULL → `-1` |
| `size` | `0`, outs filled | out of range → `-1` | NULL → `-1` |
| `row` | `0`, `out` filled | `index >= count` → `1`, nothing written | read fault → `-2`, sticky fault set |
| `window` | rows written (0..8) | past the end → fewer rows, `0` when none | read fault → `-2`, nothing drawn |
| `image` | `0`, descriptor copied | absent → `1`, `off = 0` | NULL / bad index → `-1` |
| `image_line` | rows blitted (`0..1`) | absent → `0`, nothing drawn | `-1` unknown size, `-2` decode refused |
| `find` | `0`, `*out_index` set | not present → `1` | NULL → `-1`, fault → `-2` |
| `verify` | `0`, CRC matches | unbound → `1` | `-12` mismatch, `-2` read fault |
| `fit` | cells copied + NUL | `cells == 0` or `out_bytes <= 1` → `0` | NULL → `-1` |

`lk_catalog_window(c, start, count, out)` has no capacity parameter: `count`
clamps to `LK_CAT_ROWS`, `out` is a caller array of at least `LK_CAT_ROWS` entries,
and the return is the number written — so a window running off the end simply returns
fewer. No cap parameter, because the window is one screen by definition.

**`lk_catalog_image_line` is the only draw path**, because there is no pointer to
hand out: the file may be on a card, and even in the emulator the image is
compressed. The earlier draft's `lk_catalog_cover(c, index, size, out_ptr,
out_stride)` is **withdrawn** — it assumed memory-mapped bytes, and returning a
pointer into a streamed file is not a thing that can be done correctly. The one
degenerate case it served (a stored, contiguous payload) is still reachable by
`lk_catalog_image` + one `read`, and a memory-backed `lk_cat_io` makes that as cheap
as the old pointer anyway.

**No function ever reads more than `LK_CAT_RDBUF` per call**, so the worst case per
API call is bounded and independent of the record count and of the file size.

### 5.1 What "refuse" means, precisely

Three levels, each with its own refusal, and none of them repairs anything:

| Level | When | On refusal |
|---|---|---|
| **the file** (`attach`) | header, identity, size table, section arithmetic | negative code, **nothing bound, previous handle intact** — the same failure-atomic rule as `lk_load` (the retired C save TU) and the same "a rejection must not bind, and must not silently unbind either" rule as `lk_cover_bind` (the retired C medallion TU) |
| **the window** (`row`, `window`, `find`) | one record's fields — string bounds, NUL at `off+len`, UTF-8 well-formedness, ASCII-only folds, the empty-fold rule and the `-3` cases of §3.3, descriptor arithmetic, `raw_len`, alignment, sortedness within the window | the whole window is refused: nothing is written, nothing is drawn, `cat_fault` set for an I/O failure; a *content* refusal returns `-3` (bad field) or `-4` (bad descriptor) and the caller draws no catalog content |
| **the image** (`image_line`) | codec known, `comp_len`/`raw_len` bounds, decode progressing, mask flag legal for the blit | negative, no pixels for that line; lines already blitted stay (which is the argument for O22) |

`attach` codes: `-1` NULL core or NULL `lk_cat_io`; `-2` read failed or short;
`-3` bad magic; `-4` unknown version; `-5` `header_len`/`record_stride`/`size_count`/
`fold_version` inconsistent; `-6` `total_len` smaller than the header or the sections it claims;
`-7` section out of range, overlapping or out of order (checked in 64 bits); `-8`
`record_count == 0`; `-9` string table missing its leading `0x00`; `-10` size entry
invalid (zero dimension, unknown `format`, reserved flag bit); `-11` `bytes_per_pixel`
does not divide `w*h`; `-12` CRC mismatch (only from `verify`).

Eleven distinguishable refusals (codes `-2..-12`) is deliberate: a producer debugging a bake needs to
know *which* invariant it broke, and each code is one assertion in the structural
gate (§9).

**`attach` cannot validate the whole file, and does not pretend to.** It reads 109
bytes and can prove everything the header implies: bounds, strides, section order,
size-table legality. It cannot see inside the record table without reading all of it,
so per-record validity is enforced **when the record is read** — window by window,
each window refused as a unit. `lk_catalog_verify` is the whole-file pass (one
sequential stream through the CRC, ~1.8 MB for the §3.9 500-record mix; an ESTIMATE
of a few hundred milliseconds from removable storage, unmeasured) and is a boot or
host-triggered check, never part of the draw path.

## 6. Render contract

The layers paint nothing today. This section is the mapping a body must implement,
and it is the only place that depends on the retired C layer TU's numbers. Under the
historical strategy (B) the dither is applied once by the frame writer (§3.6,
superseded by `site/docs/QUANTIZATION_AUTHORITY.md`), so image placement no
longer constrains pixel values and none of these origins has to be 4-aligned.

**One rule stands above every table below: every screen draws the fold.** Each text
source named here is the fold field of `lk_cat_row` (§5) — `title` or `line`, never
`title_utf8` or `line_utf8` — because the glyph set is ASCII 32..127 and no other
string can reach the panel (§3.3). Stated once here and referred to as "the fold"
below. The switch point, when it arrives, is renderer-side and costs no format
change: a font wider than `LK_FONT_6X8` makes the draw site read `title_utf8`, and
the fold degrades to the fallback for whatever the new font also lacks — no version
bump, no re-bake, no new field.

### 6.1 LIBRARY — eight rows, `y = 60 + i*12`

| Element | Geometry | Source | When absent |
|---|---|---|---|
| row image | `(52, 60 + 12i)`, `12x12` at 1:1 | the size index whose `(w,h)` is `(12,12)` | the column stays background; **the label still starts at `x=68`** (uniform layout, no reflow) |
| row label | `(68, 60 + 12i + 2)`, 20 cells | `title` (the fold), already truncated by `lk_catalog_fit` | impossible — `title` is required (§2) and its fold is non-empty by contract (§3.3) |
| accent box | `x 52..188` on row `selection - cat_win_start` | `lk_selection` (`include/leafos/leafos_core.h:270`) | the box still draws; there is no "no selection" state |
| header `"library"` | `(8, 30)`, 6x8 | literal | — |
| header ART line | `(8, 44)`, 32 cells | the **selected** row's `line` (the fold) | falls back to the crate handle (`ART0..7`, the retired C registry TU) |

The row band is 12 px and the image is 12 px, so the image *is* the row: it cannot
overlap its neighbour and needs no band clip — one `lk_catalog_image_line` per row,
or one blit of 12 lines. If the declared row tier is larger than 12x12 the layout
**must** change and this table is wrong; that is O15, stated as a decision rather
than an oversight.

Unbound behaviour: with no catalog attached (or faulted), LIBRARY draws today's
`ART0..7` labels from the crate array, so every existing frame stays byte-identical
when nothing is attached — the guarantee cover art made for its unbound case
(the retired C draw TU).

### 6.2 Crate grid — not built

No body exists for a grid view. The contract this document owes it: a 48 px cell, 4 px
inset, a `48x48` image at `(cell_x + 4, cell_y + 4)`, and a 6-cell text band under it
(§2). The 48x48 tier exists in the format so that adding the look does not change the
file.

### 6.3 NOWPLAY — bar at `y=150`, text band

| Element | Geometry | Source | When absent |
|---|---|---|---|
| face | `(0,0)`, 240x240, line-streamed | the `(240,240)` tier of the selected record | nothing is blitted: the backdrop wash shows (the retired C draw TU early-outs), text still draws |
| title | `(20, 190)`, 33 cells | `title` (the fold) | — (required, and its fold is non-empty) |
| line | `(20, 202)`, 33 cells | `line` (the fold) | nothing on that row; no placeholder — this covers both `line_len == 0` and `line_fold_len == 0` (§3.3) |
| progress trough | `x 20..220`, `y 150` | literal | — |
| progress fill | `x 20 .. 20 + (fill_q16 * 200 >> 16)` | `duration_s` and the tick index | `duration_s == 0` ⇒ **trough only, zero fill**, no invented half-bar |

The fill is integer arithmetic and the clock is the tick index, never a wall clock
(D1): with `elapsed = tick - play_start_tick` and `dur = duration_s`,
`fill_q16 = (elapsed * 65536) / (dur * LK_TICK_HZ)`, clamped to `[0, 65536]`.

### 6.4 Rules that hold on every surface

- **Never a blank row.** Structural: `title_len >= 1` is a read-time condition
  (§5.1), so a row without text cannot be rendered — and `title_fold_len >= 1` is the
  second half of the same guarantee, because a present-but-undrawable caption is a
  blank row in every sense a viewer can see. `line_fold_len == 0` beside a non-empty
  `line` is legal and draws nothing (§3.3).
- **Draw the fold, never the canonical.** Every text element above reads the fold
  (§3.3, and the rule stated at the head of this section); no draw path touches the
  canonical fields, and no layer needs a width table because the fold is ASCII and
  one byte is one cell.
- **Never a guess.** An absent image is background — not a placeholder disc, not a
  scaled 48, not a neighbour's face. The engine cannot scale, so a wrong-size blit is
  the only alternative to a hole, and a hole is honest.
- **Absent means zero.** `duration_s == 0`, `track_no == 0`, `img_off == 0`,
  `line_len == 0`, `line_fold_len == 0`: each has exactly one documented rendering
  above.
- Every plot goes through `c_plot`, so the clip stack, the round aperture and the
  dirty-line mask stay the shared path, not a second rasteriser
  (`gyrfalcon/include/gyrfalcon_color.h:404-417`).

### 6.5 Exact-match resolution — the miss is explicit

A consumer resolves a size **by table index**, or by pixel dimensions through
`lk_catalog_size_index`, and gets either that tier or a miss:

| Request | `size_index` | `image` | Drawn |
|---|---|---|---|
| `(12,12)` declared, payload present | index 0 | `0`, descriptor | the 12x12 blit |
| `(12,12)` declared, payload absent | index 0 | `1`, `off = 0` | nothing; the column stays background |
| `(12,12)` **not declared** | `-1` | `-1` | nothing; the layout keeps its geometry |
| `(96,96)` never declared | `-1` | `-1` | nothing |
| `(12,12)` declared with an unknown `format` | refused at `attach`, code `-10` | — | the whole file is refused |

There is **no nearest-neighbour substitution, no scaling and no format conversion** —
the engine has no filter and the format has no implicit second choice. A consumer that
asks for `(96,96)` where none exists is told so, and draws its hole. A placeholder
shape is deliberately not specified: it would need its own token and its own gate, and
"no ink" is a truthful answer that costs nothing.

## 7. The backend contract

Implementation-independent: what the server must serve, whatever it is built from.

1. **One file per collection**, `application/octet-stream`, at a stable path, with the
   body length equal to `total_len`. A partial body is not a smaller catalog: it fails
   `-6` and binds nothing.
2. **Identity is stable across refreshes.** `id` is the release's identity and never
   changes for the same release; `title` and `line` may. Records are emitted in
   ascending `id` (§3.4), so a release whose `id` sorts last appends one record and
   moves nothing, while an insertion in the middle shifts every later index by one.
   Keeping a selection pinned to the same *release* across such a refresh is the
   host's business — the format promises indices, not stability of position.
3. **Images are baked with the existing quantiser, not re-encoded.** An RGB222 tier
   *is* the existing derivative byte for byte — 240x240, inscribed-circle masked,
   produced at `services/processing/src/pipeline.ts:151-152` by `packRgb222`
   (`services/processing/src/kin.ts:56-72`), whose quantiser is proven byte-identical
   to the V1 packer for every value and dither cell at
   `tests/processing-v3.test.mjs:37`. Smaller tiers are the **same packer at a smaller
   `size`** — `packRgb222(src, size)` is size-generic and applies the same inscribed
   mask scaled to `size/2` (`services/processing/src/kin.ts:58-59`) — so a 48x48 tier
   is `packRgb222(square(48), 48)`. This repository does not re-specify that pipeline;
   it consumes its output.
   The **face tier under (B)** needs one extra producer mode: the same crop and resize
   with the dither step removed, quantised to the declared `format` (RGB444 for the
   recommended set) — `quantiseChannel`'s spread is exactly what must not run, because
   under (B) the dither belongs to the frame writer, not to the bake. That is a
   producer parameter, not a new derivative key, and its bytes are what the
   round-trip gate measures.
4. **A validator the consumer can compare.** `ETag` is the header's `crc32` and
   `total_len` as lowercase hex, `"<crc32>-<len>"`. It is a pure function of the
   bytes, so two servers serving identical content serve an identical validator and a
   consumer can decide whether to transfer before transferring. The same `crc32` rides
   inside the file, so an attached device can be asked what it holds without a
   full re-read (§4.4).
5. **Sizes are declared, not implied by the request.** The server chooses the size set
   (O11) and the format per tier (O17) and writes both into the header; a consumer
   never assumes a tier exists. A tier is declared only if at least one record has a
   payload at it, and a record without one writes zeros in that descriptor.
6. **Estimates are labelled.** Any published size for a collection is either measured
   from the file it describes or labelled an estimate. A fabricated byte count is
   worse than none.
7. **The fold is computed by the backend, and it is part of what the file *is*.**
   Every `title` and `line` is served as canonical NFC UTF-8 (§3.3), and every one
   ships its fold computed by the algorithm of §3.3.1 at the `fold_version` recorded
   in the header — never left to a consumer, never recomputed downstream, never
   patched by hand. Two producers serving the same collection must serve
   byte-identical folds, because a blob's identity is its CRC (§4.4) and a fold
   difference changes the identity of an otherwise identical library. The mapping
   table and its Unicode pin travel with the producer version, not with this
   document — which is precisely why `fold_version` is in the header (§3.1) and why
   revising the algorithm is not a firmware change (§3.3.1).

## 8. Determinism

**The same input produces byte-identical files.** That is stronger than "the same
pixels", and every rule that makes it true is an ordering rule, because everything
else is arithmetic:

| Rule | Why it is needed |
|---|---|
| records ascend by `id` | a hash map's iteration order must never reach an artefact, and §4.6's binary search needs the order |
| strings in record order — title, title fold, line, line fold | makes `title_off` a function of the record list, and every fold offset a fixed displacement inside its record's four strings |
| no deduplication | dedup makes offsets depend on what was seen before — and would make an identical fold share a canonical's bytes, so a producer that dedups serves a different file than one that does not |
| the fold is a **pure function of `(canonical string, fold_version)`** | the fold is derived data, so anyone holding the file and the header must be able to recompute it exactly; a mapping-table change is a version bump (§3.3.1), never a silent byte difference in the same version |
| payloads in `(record, size)` order, 4-byte aligned | makes every `img_off` a prefix sum, not a search |
| padding bytes are `0` | a golden hash covers them |
| size table in ascending `(w, h)` | a producer that emits tiers in request order still yields one file |
| codec parameters are fixed and published | window size and effort are the only place a codec could reintroduce freedom |

**The read abstraction must be deterministic too.** The *bytes* read must be a
function of the access pattern and the file, never of cache state: two runs of the
same input log must issue the same read sequence and get the same bytes. A cache
would change the sequence (not the result) — which is allowed only if it changes no
observable behaviour, and the parity gate is what checks that.

Image bytes inherit the quantiser's determinism (`services/processing/src/kin.ts:44`
is integer-only; `packRgb222` is a pure loop), so a byte-identical input image yields
byte-identical payloads, and under the historical (B) the dither is applied by the
engine's own integer pass at panel coordinates (`gyrfalcon/src/rgb222.c:66-82`),
which is deterministic by construction (D5); the live quantizer policy is at
`site/docs/QUANTIZATION_AUTHORITY.md`.

**What a golden hash covers:** the whole file, every byte from the magic to the last
payload byte, hashed with the same FNV-1a 64 the frame hash uses
(`uint64_t lk_frame_hash`, `include/leafos/leafos_core.h:264`), read through the same
`lk_cat_io` the device would use. That range now includes **both strings of every
record**, so the fold is under the hash exactly as deeply as the images are: a
one-byte fold difference — a table revision applied without a version bump, a locale
difference between two producer hosts, a `?` where a `/` belonged — fails
`catalog-golden` on the same line a moved payload would. The invariant the pair of
fields gives the hash is worth stating plainly: **`(canonical bytes, fold_version)`
determines the fold bytes, so the golden hash covers derived data without the gate
needing to know how the derivation works.**

**What a named gate covers instead**, because one hash says only "something moved":
that the record count matches the source, that every offset resolves inside the file,
that the CRC matches, that every declared image is present at its declared size and
format, that every absent one is zero, and that a window at offset *N* equals the
same records read sequentially. The hash answers "did this change"; the gates answer
"is this well-formed"; a file can pass either one while failing the other.

## 9. Gate plan

Eighteen gates, each answering a different question. Each has a stated failure
condition, because "it passes" is only evidence if a mutation makes it fail
(`tests/README.md` rule 1).

| Gate | Question | FAILS when |
|---|---|---|
| `catalog-golden` | is this the same file as last time? | any byte differs from the committed hash — a string, an offset, a pad byte, an image byte, a codec parameter |
| `catalog-structure` | does every offset resolve? | any field points outside its section, sections overlap or are out of order, a record points past the end, `record_stride` disagrees with `size_count`, the string table misses its leading `0x00`, a string has no NUL at `off+len`, a canonical string is not well-formed UTF-8 or not NFC, a canonical string contains a code point below U+0020, or the `fold_version` in the header names an algorithm the producer cannot reproduce. Each refusal code `-3..-11` is provoked by exactly one hand-crafted file and must return **its own** code with the previous handle untouched |
| `catalog-size-table` | do declared sizes match their payloads? | any size has `w == 0`/`h == 0`; any present payload has `raw_len != w*h*bytes_per_pixel(format)`; `bytes_per_pixel` does not divide `w*h`; a payload is unaligned or resolves outside `[off_images, total_len)`; an unknown `format` or a reserved flag bit is accepted instead of refused; a descriptor contradicts its size row |
| `catalog-sparse` | are absences explicit? | any absent descriptor has a nonzero field (`img_off == 0` with `comp_len != 0`); a reader dereferences offset 0; a hole produces ink or a decode attempt |
| `catalog-exact-match` | does a miss stay a miss? | a request for a size absent from the table produces any ink, any decode, or any frame difference — i.e. a wrong-size blit, a nearest-neighbour substitution, or a format conversion appears |
| `catalog-decode-roundtrip` | does decode reproduce the source? | encode → decode ≠ the raw payload for any declared codec and format, on any committed fixture. Codec 0 is the trivial case and is still in the table |
| `catalog-corruption` | is a bad payload rejected, not drawn? | a truncated payload (`comp_len` cut) or a mutated payload is drawn, crashes, or leaves garbage: the assertion is that the **rejection** happens — nothing bound, nothing blitted, `image_line` negative, the frame hash equal to the no-image frame |
| `catalog-streaming` | is the line path a second implementation? | a line-by-line decode differs by one byte from a whole-buffer decode of the same payload, at several `LK_CAT_RDBUF` block sizes and with reads deliberately split across block boundaries |
| `catalog-io-failure` | does a short read draw nothing? | a `read` that fails or returns fewer bytes than asked at any point — mid-window, mid-string, mid-payload — renders a partially-read record as if it were real. The required behaviour: refuse, set the sticky fault, draw no catalog content, and stay deterministic |
| `catalog-seek` | is a window at *N* the same as the slice? | the 8 records read at `off_records + N*stride` differ from records `N..N+7` of a sequential read of the whole table; also covers `find` at every boundary (first, last, missing, duplicate) |
| `catalog-swap` | does a rebind invalidate everything? | attaching catalog B leaves any offset, window or generation from A observable; a swapped card renders stale offsets instead of faulting; re-attaching A's identity is not treated as the same catalog |
| `catalog-budget` | does the state fit? | `sizeof(lk_core) + work + fb > LK_CORE_ARENA_BYTES` (already a build failure at the retired C draw TU), or peak decode state + buffers + rows exceeds the 13,456 B budget of §4.5, or a fixture file exceeds the flash budget line for its record count |
| `catalog-truncation` | does text stay in its window? | a 63-byte fold in a 20-cell row draws more than 20 cells, wraps, or lands one pixel outside `x 68..188`; asserted on the dirty-line mask (no line outside the row band changes) as well as the ink bbox |
| `catalog-fold-determinism` | is the fold the one the algorithm names? | folding a fixture's canonical string at the header's `fold_version` gives a different byte sequence on two runs, two hosts, or two producer builds; or the same string folds differently under `LC_ALL=C` and under a UTF-8 locale (no ICU, no locale-sensitive case rules — §3.3.1); or a blob whose `fold_version` disagrees with the version that actually produced its folds is accepted, and a host re-folding it at the recorded version cannot reproduce the bytes. A different version **may** produce different bytes; the gate asserts that the difference is *recorded*, not that it is impossible |
| `catalog-fold-nosplit` | does truncation leave valid text? | cutting a canonical string to any prefix length 1..63 leaves a byte sequence that is not well-formed UTF-8 — a dangling lead byte or a truncated continuation — for any fixture containing 2-, 3- or 4-byte code points; or a stored canonical whose last code point runs past `off + len` (so the NUL lands mid-sequence) is read instead of refused with `-3`; or copying into `lk_cat_row`'s 39-byte cap splits a code point |
| `catalog-fold-complete` | does every string have a documented fold? | a canonically non-empty `title` arrives with `title_fold_len == 0` and is *not* refused (the empty-fold rule, §3.3), or any fold byte ≥ 0x80 is accepted, or a `*_fold_len` claims bytes the table does not hold, or a fold is left with anything but its `0x00` after its last byte — i.e. an uninitialised or stale byte reaches a `char` array that a layer would draw. The `line` case is asserted in both directions: `line_fold_len == 0` beside a non-empty `line` is legal and draws nothing |
| `catalog-missing-field` | does absent render as documented? | an absent thumb reserves no column, an absent `duration_s` produces a nonzero fill, an absent line produces ink on its row, or a placeholder shape appears anywhere |
| `catalog-parity` | do device and emulator agree? | the same file, attached through a `memcpy` reader and through a failing/partial reader, from the same input log, yields different frame hashes for LIBRARY or NOWPLAY — the failure mode a 32-bit offset, an alignment assumption or a read-boundary bug produces and an LP64 host never sees (§3.7) |

## 10. Open decisions

Each: the question, the case both ways, and a recommendation. None blocks writing the
format down; all of them block freezing v1.

One entry below is **RESOLVED** rather than deleted, and it stays numbered in place:
O19. A decision is only reviewable next to the argument that lost, and the bytes that
argument explains — a fold offset and length beside every canonical string — would
look arbitrary without it. The numbering of everything else is unchanged, so an old
reference to O22 still lands on the checksum question.

**O10 — Catalog scope: the record count the format is sized for.** A curated crate of
tens, or a library of thousands? *For thousands:* the format scales arithmetically
(§4.3 allows 200k records with per-record faces), and storage is expandable — that is
the premise of §4. *Against:* §3.9 shows records × tiers dominates bytes, `LK01`'s
`crate count` is a `u8` clamped to 32 (the retired C save TU) so selection cannot
round-trip past 32, and there is no text-entry input in the tree
(`host/sim_input.h` has wheel, tap, hold, swipe). *Recommendation:* size the format
for **100,000** (nothing in it changes), but ship v1 with a curated crate and treat
"a library of thousands" as a product decision that also requires the `LK01` selection
fields to be widened. **This is the decision that sets every other budget.**

**O11 — Which sizes/format tiers ship by default.** *Starter set:* 12x12 RGB222 row
(144 B), 48x48 RGB222 grid (2,304 B), 240x240 RGB444 undithered face (86,400 B raw).
96x96 RGB222 (9,216 B) held in reserve for a look that needs it. *For fewer tiers:*
every tier multiplies the record count. *For more:* a look that needs an undeclared
size cannot be served at all, because the engine cannot scale. *Recommendation:* the
three above; add 96x96 only when a committed design uses it.

**O12 — Are size sets per file, per record, or both?** *Per file* (v1): one
`record_stride` for the table, 16 bytes per record per declared tier regardless of
presence — 80 B at three tiers (32 base + 16 per tier), 800,000 B at 10,000 records. *Per record:* a variable
stride, or a presence mask plus a fixed universe; it saves index bytes only where whole
tiers are missing and costs a per-record stride plus a second validation shape.
*Recommendation:* **per file** for v1 — the index is 80 KB per 1,000 records against
megabytes of payload (§3.9), so the flexibility is not worth a second layout, and
absent-at-the-descriptor level already covers the common case.

**O13 — Does on-device search exist?** *Nothing:* the wheel plus an 8-row window plus a
curated crate fit the hardware that exists. *Streamed binary search:* `ceil(log2 n)`
record reads per query — 14 reads / 1,344 B at 10,000 records, 17 / 1,632 B at 100,000
(§4.6) — which is cheap enough that the answer is really about *input*, not cost.
*Recommendation:* **no free-text search in v1**; expose `lk_catalog_find` for a host to
drive (a browser-side index, a phone, a knob-driven alphabet jump later), and keep the
record table sorted so a search can be added without a format change.

**O14 — How does a decoded face survive more than one frame?** §4.7: re-decoding a
28,800 B payload every tick is 1.7 MB/s and ~29 storage I/Os per frame, which the
machine cannot pay, and no decoded plane fits (57,600 B vs 13,456 B). *Candidates:*
(a) retain the face rect in `work` and stop repainting it — cheap, needs an idempotent
overlay rule; (b) a renderer "static plane" that the frame writer does not requantise
— the clean version of (a), but a change in the pinned engine; (c) re-decode on entry
only and accept a fixed image until the screen changes — needs (a) or (b) to be true.
*Recommendation:* (a) now, (b) as the proper fix when the layers exist, and **do not
claim 60 Hz full-bleed faces** until one of them lands.

**O15 — The row pitch: 12 px rows with 12x12 images, or taller rows and fewer
visible?** At 8 rows starting `y = 60`: pitch 12 ends at 152; pitch 16 at 188 (still 8
rows); pitch 20 at 220 (8 rows, inside the aperture chord); pitch 24 ends at 252, which
**does not fit**, so 24x24 row images cost a visible row (7). *For taller:* a 24 px row
is far more legible and a 24x24 thumb is 576 B. *Against:* it changes the documented
LIBRARY ledger (the retired C layer TU), the text row, and §2's cell arithmetic.
*Recommendation:* keep 12 px for v1; if legibility is the complaint, move the pitch to
16 and keep 12x12 images — 4 px of leading for zero flash and no new tier.

**O16 — The codec.** See §3.5: codec 0 (stored) is required; 1 palette+RLE, 2 LZSS
4 KiB, 3 entropy are reserved, with state costs of 72 / 4,128 / 1,056 B and estimated
ratios of 1.8–2.5x / 2.6–3.6x / 3.2–4.8x on RGB444 source. *Recommendation:* **codec 2**
— smallest auditable decoder with a real ratio, and its 4,128 B of state is the
largest single line in §4.5, which is the honest price of the ratio.

**O17 — Which stored format per tier, now that (B) is chosen?** §3.2.1's break-even:
RGB444 needs a 1.5x ratio to tie RGB222, RGB565 needs 2x, RGB888 needs 3x, and the
estimated dither-removal gain is 1.5–2x. *Recommendation:* **RGB222 for the 12x12 and
48x48 tiers** (precision is invisible next to text and the index stays cheap) and
**RGB444 undithered for the 240x240 face**, then let `catalog-decode-roundtrip` report
bytes per format on real fixtures and move the face tier up only if the measured ratio
beats the break-even — RGB565 needs +100%, which the estimate does not promise.

**O18 — Size table: an enum fixed by this specification, or free-form per file?**
*Fixed enum:* a consumer knows `12/48/96/240` at compile time and validation is
trivial, but a look cannot ship a size this document never imagined. *Free-form* (what
§3.2 specifies): the engine is dimension-agnostic, so every consumer can handle an
unseen `(w,h)`; the cost is validation, which the size-table gate already pays.
*Recommendation:* **free-form**, with the recommended set in O11 as a recommendation
rather than a constraint.

**O19 — RESOLVED: ASCII-only titles, or UTF-8 with a folded display form?**
**Decision: store both, per string — the canonical UTF-8 *and* a producer-computed
ASCII fold — from v1.** Each string carries a canonical offset+length and a fold
offset+length (§3.3, §3.4); the header carries a `fold_version` naming the algorithm
that produced every fold in the file (§3.1, §3.3.1); every draw path reads the fold,
and the canonical is carried for identity, search and a future font (§6). The
ASCII-only rule the earlier draft recommended is **withdrawn**, and the read-time
`< 0x80` check it implied no longer exists for canonical strings — the fold is
checked ASCII instead.

*The owner's reason, which overrides the byte argument.* Forcing transliteration at
the producer silently mangles a music library that will absolutely contain non-ASCII
artist and release names. A `/`-for-`·` substitution is a lossy guess about someone
else's name, made at the one point in the pipeline where nothing downstream can
notice it, and it is unrecoverable afterwards: the original bytes are gone before the
file exists.

*The counter-argument the earlier draft made is kept, because it is true and
load-bearing.* The renderer has exactly one font — `font_6x8[96][6]`, ASCII 32..127,
`LK_FONT_6X8` the only enumerator (`gyrfalcon/src/font_6x8.c:17`,
`gyrfalcon/include/gyrfalcon.h:37`, `gyrfalcon/src/ctext.c:20-23`). A UTF-8 string
alone cannot be drawn today; there are no glyphs for it. Any design that stored
**only** UTF-8 pushes boxes or nothing onto the panel. That is exactly why the format
stores both and why the draw paths read the fold — it is not a reason to store only
ASCII, and it never was: it is a reason to have something drawable *beside* the
canonical.

*Residual cost, itemised as cost:*

- **(i) +12 B per record of index** — six per string — i.e. `record_stride`
  36/52/68/84 → 48/64/80/96 B, which is **+1,200,000 B per 100,000 records** at every
  tier (§3.9). +33% of the one-tier stride, +14% of the four-tier stride.
- **(ii) the string table roughly doubles** for Latin text: +77 B in the three-record
  worked example (§3.8) and +25,000 B, or +1.3% of the file, in the 500-record mix
  (§3.9). This is the *smaller* half of the cost, and it is the half that a
  non-Latin library makes cheaper, not dearer (§3.9).
- **(iii) RAM**: `lk_cat_row` carries four strings instead of two, so resolved rows go
  800 → 1,472 B and §4.5's peak goes 7,424 → **8,192 B** (60.9% of the 13,456 B
  headroom), leaving 5,264 B instead of 6,032 B.
- **(iv) a standing obligation.** The fold algorithm is now part of the format
  contract (§3.3.1), its mapping table is a versioned published artefact, and a table
  or Unicode-pin revision therefore needs a `fold_version` bump, a producer release
  and a re-bake of every blob already in the field. That is the price of never putting
  a transliteration table in firmware, and it is paid by the producer, not by the
  panel.

**O20 — One collection per file, or several?** *One:* the file is the unit of
replacement, so swapping a crate swaps one file and one CRC; navigation state stays in
the save blob; and §4.3's u32 ceiling is per collection, which is plenty.
*Several:* one transfer, cross-collection search — at the cost of a collection table, a
per-record collection field (2 B × records) and a rule for what "replace crate 3" means
when the transfer replaces the file. *Recommendation:* **one per file** in v1, with the
path as the collection identity. Multi-catalogue is additive (another header section),
so deciding it later costs nothing today.

**O21 — Is one 4 GiB file enough, or is the answer many files?** §4.3 gives 200k
records with a per-record RGB444 face in one file, and 4M records of thumbs. *u64
offsets:* doubles every offset field and every index for headroom nothing needs on a
device whose storage will be tens of GB at most. *Recommendation:* **keep u32 and
scale by multiple catalogues** (one file per card or per collection). If a single
collection ever needs more than 4 GiB, that is a product answer — split it — not a
format answer.

**O22 — Does each payload carry its own checksum?** *For:* a streamed decode that fails
mid-face cannot un-draw the lines already blitted, so knowing *before* the first line
is worth something; the file CRC detects it only through a full `verify` pass.
*Against:* 4 B per image. *Recommendation:* the descriptor's **`reserved` u16 becomes a
CRC16-CCITT over the compressed payload before v1 freezes** — zero index cost (the
bytes are already there), turning a mid-face failure into a `-2` before a pixel is
touched. A u32 would need a 20-byte descriptor and change `record_stride`: the wrong
trade.

**O23 — Do the window records and the resolved rows both live in the arena?** §4.5
counts 768 B for the raw window and 1,472 B for the caller's resolved rows. The raw
window must be resident (it is the read target); the resolved rows may be a caller
array on the stack (~1,472 B) or a member (1,472 B of the 5,264 B left). *Recommendation:*
caller array, matching every other "no hidden storage" rule in the tree, and revisit
only if a target's stack is measured to be the binding constraint — which is a
measurement nobody has taken.

**O24 — What does the fold do with a script that has no ASCII equivalent?** O19 settles
*that* there is a fold; it does not settle what the fold should contain when there is
nothing to fold to. For a Latin-script name the algorithm is mostly a copy, and for
accented Latin it is a decomposition plus a small table (§3.3.1). For **CJK, Arabic,
Hebrew and Devanagari** there is no such path: NFKD decomposes them not at all (or
into more of the same script), the mapping table has nothing to map, and version 1's
catch-all turns every unmapped code point into `?`. A twelve-character Japanese title
therefore draws as `????????????` — twelve truthful cells of "cannot render" and zero
cells of information. Three policies are real trades; a fourth is a trap:

- **Drop to `?`** (what §3.3.1 already specifies). Cheap, deterministic, table-free,
  and honest: the character count survives, which is more than nothing, and the cell
  count is stable across records. It is also the only policy with no per-script work
  and no opinion about anyone's name. Cost: a screen that says nothing useful, and a
  library of such records is a wall of question marks.
- **Transliterate to a Latin approximation** (a romanisation table per script). Puts
  information on the screen and keeps rows distinguishable. Costs the largest table by
  far, makes every entry an aesthetic and political choice — Hepburn versus Kunrei
  for Japanese is a preference imposed on an artist, not a derivation — and grows
  without bound per script, since transliterating Chinese is not a per-character map.
  It also moves a great deal of judgement into the audited contract of §3.3.1, where
  every change becomes a version bump and a re-bake (§10, O19(iv)).
- **A producer-supplied per-record override** — an optional title-fold override the
  producer may fill with a human-authored caption ("the artist's own Latin title"),
  falling back to the mechanical fold when absent. The only policy that is both honest
  and useful: a person, not a table, decides. Costs a field — a `u32` offset and a
  `u16` length is all it needs, because `off == 0` is already the format's absent
  marker; that is 6 B, which breaks §3.4's 4-alignment, so it lands as **8 B: base
  record 32 → 40 and stride 56/72/88/104** (+8 B per record on top of O19's 12) —
  plus the one thing this format has so far avoided: a string that is **not**
  recomputable from `(canonical, version)`, so the golden hash would cover authored
  data with no derivation behind it, and the override would need its own determinism
  rule and its own gate. (NFC still applies to it, so byte-equality remains a valid
  comparison.)
- A fourth, not recommended: **store the non-Latin title in the fold field as UTF-8
  and accept `?` at draw time** — that is exactly the design O19 rejected, wearing the
  other field's name, and it makes `fold_version` a lie.

*Recommendation:* **ship v1 on the `?` rule.** It is what §3.3.1 already says, so
deciding for it changes no byte and adds no field; it keeps the firmware table-free and
the contract small. Then make the real decision with evidence rather than now: if O10's
target library turns out to be non-Latin by more than a rounding error — a measurement
of the actual collection, not an argument about it — the **per-record override** is the
answer, because a romanisation table on a 96-glyph panel is a large permanent
obligation for a caption a curator can type once. Until such a fixture exists, adding
the field would be paying 8 B per record and a determinism exception for a screen
nobody has seen.

## 12. The mounted catalog (v0.14.0) — pica v2 over a memory window

§1–§11 describe the **v1** file this document froze. The device catalog is a
**pica v2** image now (`kin-engines/pica`, pinned at kin-engines `5f4993e`), and
`pica/docs/FORMAT_V2.md` is the wire authority — this section records what
leafOS does with it, not what the wire is.

**One parser, and it is the pin's.** the retired C catalog TU is the only translation unit
in this repo that includes `<pica/pica.h>`. The mount calls `pica_open`; the
release list calls `pica_record_at` and `pica_string_fold`; the tile and the
medallion call `pica_release_art_at`. There is no second decoder, no byte
arithmetic over the image and no copy of the format in leafOS — a wire change
arrives here as a pin bump and a compile error, which is the point.

**The window is bounded.** A host writes the image past `lk_wasm_heap_base()`
and calls `lk_wasm_pack_bind(ptr, len)`; the bytes stay the host's and the core
keeps a pointer plus a length. Nothing is copied in. Measured on the shipped
1,382,037-byte image — 20 releases over 213 records at the `5f4993e` pin; it
was 1,103,671 B for 16 releases at `619ce71` — with
`tests/test_pack_bind.c --gate mount`:

| what | bytes | note |
|---|---|---|
| mount (open + release enumeration) | 42,116 | 3.0% of the image — the header, the folded-name tables and one linear pass over the record section |
| the current release's MEDALLION | 61,976 | taken once at the mount, into the medallion snapshot |
| one TILE, drawn | 5,432 | 5,408 B of pixels + 24 B of table; the per-frame cost is the visible tiles only |
| the transport's queue fill (§13) | 3,013,112 | **not** a draw and **not** the mount's window: weaver's loader walks the record section twice, and it is paid once per release selection (see `lk_pack_load_reads`) |

The record pass is linear **because `pica_record_at` is not**: it walks from
`records_off` on every call, so asking it for all 213 records in one sweep reads
1,506,556 B (measured: the transport's two-pass fill is 3,013,112 B,
`tests/test_pack_bind.c --gate mount`) — more than the image. the retired C catalog TU
therefore advances a CATALOG CURSOR (`pica_record_end` gives the next record's
offset; a one-record view of the catalog lets `pica_record_at` parse it). pica
still reads and validates every byte; the cursor only says where this step's
record section starts.

**BROWSE enumerates RELEASES, not records.** A pica image has no release table:
a release is the set of records sharing `album_id`, and art is addressed by
release (§7.5). So the mount deduplicates `album_id` into an ascending list (20
for the shipped image, over 213 records) and `lk_browse_draw` reads THAT list
when a pack is mounted — 20 cells, nine on screen, the viewport following the
cursor.

**The grid's row count is armed, and that is not decoration.** Every INPUT path
resolves against `crate.count`, not against the render's list: the pointer tap
rejects `cell >= c->reg.crate.count` (the retired C input TU), the absolute
select repeats the bound (`:515-519`), and the wheel clamps its selection to it
(`:107-113`). A mount that left the demo eight in place therefore painted
sixteen cells and made cells 8..15 **untappable and unselectable** — a second
half-grid whose releases could never become current and whose medallions could
never reach PLAYING. Measured both ways on one probe: with the count at 8,
`reachable: 0..7 Y, 8..15 n`; with it armed to the release count,
`20/20 Y`. So
`lk_pack_mount` arms `crate.count` to the release count and `lk_pack_unmount`
restores the crate's own and clamps a cursor that no longer has a cell under it
(the retired C catalog TU mount/unmount). Gates: `pack-reach` (all 20 by index, a pointer
tap on the ninth drawn tile, and the unmounted grid refusing cell 8 again) and
`browse-pack` (a tap on cell 12 selects release 12 and opens PLAYING).

**One persisted byte, named.** `crate.count` IS in the save blob
(the retired C save TU, offset 37), so a save taken while a catalog is mounted records
20 rows, and a resume without the catalog would show that many placeholder
cells. On the device the pack is the catalog in flash and is remounted at boot,
so the two agree. `PACKSTATE` (`tests/test_core.c`) states the claim exactly:
the mounted blob differs from the plain core's in byte 37 **and in no other
byte** (46 bytes total, `LK_SAVE_LEN` 32), and after the unmount the two blobs
are byte-identical. The transport's queue is deliberately NOT in that blob:
the retired C catalog TU static-asserts `LK_SAVE_LEN == 32` so a queue byte cannot creep
into the wire.

**The grid cell** is the same 52 px tile as before: the placeholder ink first
(so a release with no art has something to fall back TO), then the release's
TILE art 1:1, then — for the cursor cell — a 1 px SELECTION frame, then a BASE
caption band with the folded title. No scaler: an artefact larger than the cell
is not drawn rather than cropped or shrunk (`FORMAT_V2.md` §8).

**Dither is one pass, at the blit.** The wire is RGB444, undithered. A tile
pixel is quantised with `lk_color_quant_px` at its PANEL coordinate as it is
painted, so the matrix is the frame's, not the pack's; the Bayer matrix named by
the historical strategy (§3.6) is no longer live policy — see
`site/docs/QUANTIZATION_AUTHORITY.md`. The medallion is
quantised once into the medallion snapshot at 176x176 — the same pipeline, the
same matrix and the same exact-level snap the host-bound cover gets
(the retired C medallion TU `lk_cover_resample`) — and the end-of-frame pass leaves those exact
levels alone. Both artefacts are read per release, never per record.

**The caption is the lead track's title, and that is a wire limit.**
`pica_rec_t` has `title_sid` (a track) and `line_sid` (the artist line) and no
release-title field exists anywhere in v2, and none of the 20 Discogs release
titles is in the shipped image's string table (`A Love Supreme`, `Abbey Road`,
`Kind Of Blue`, … — verified absent). A tile therefore captions the release
with the folded title of its lowest-`track_no` record. `OPEN` for the owner:
either the wire grows a release name (a format change, an owner sign-off, a new
pin) or the grid keeps showing a track where an album belongs.

**Refusals are named.** `lk_pack_mount` returns `LK_PACK_OK` or one of
`LK_PACK_ERR_MAGIC` / `_VERSION` / `_CRC` / `_BOUNDS` (truncated) / `_IO` /
`_NO_ART` / `_EMPTY` / `_TOO_MANY` / `_ARG` (`include/leafos/leafos_pack.h`,
printed by `lk_pack_status_name`), and a refused mount writes NOTHING: the
previous mount keeps drawing, an unmounted core stays unmounted, and the frame
is byte-identical to the frame before the attempt. The panel shows the class
through `lk_refuse(LK_REASON_PACK)`; a host logs the specific code.

**A release with no art falls back, never blanks.** A missing or malformed
descriptor makes `pica_release_art_at` refuse (`PICA_ERR_MISSING` /
`PICA_ERR_CRC`), which is a value here: the tile keeps its placeholder ink and
its caption, and the medallion falls through to the host-bound cover and then to
the BASE disc + rim + pip.

**What is deliberately not here.** A scaler (the renderer has none), art in the
record section (v2 moved it to the release), a per-frame copy of the image, and
a second dither. the retired C catalog TU owns one 61,952 B decode buffer — a buffer, not
state: pica fills it immediately before the frame that reads it and no refusal
path reads it.

## 13. PLAYING's transport is a queue (v0.15.0) — weaver over the same catalog

§12 mounted the catalog. This section is what the mount was for on the
transport side: **NEXT and PREV walk the TRACKS of the release you are on;
a ONE-TRACK release steps to the neighbouring release.**

Before this the transport arithmetic was
`sel = (sel + 1) % crate.count` (the retired C input TU, `playing_next_prev`).
`crate.count` is BROWSE's **row count** — one row per RELEASE (§12) — so a
press moved the user to a different **album**, and on the last release it
wrapped to the first. There was no track transport at all; the grid cursor was
doing a playlist's job, and the grid cursor is the wrong noun for it (it
persists in the save blob and it is what the medallion shows).

**The queue is the pin's.** `weaver` (kin-engines, same pin) is a fixed-capacity
(64), no-heap, integer-only queue of `(release_id, track_no)` entries with a
playback cursor and three repeat modes; its wire and semantics are
`weaver/docs/FORMAT.md`. the retired C catalog TU is the only translation unit that includes
`<weaver/weaver.h>`, exactly as it is the only one that includes
`<pica/pica.h>` — and that is structural, not stylistic: weaver's loaders read
the catalog **through pica** (`weaver/src/load_pica.c` calls `pica_record_at`
and nothing else), so the order the transport walks is the pin's parser's
answer, not a second enumeration written here.

**One loader, one trigger.** `queue_load_current` (the retired C catalog TU) loads the
release `lk_pack_current` names, via `weaver_load_release`, which returns the
records sharing that `album_id` **sorted by `track_no`**. It is called:

| when | why |
|---|---|
| at the end of `lk_pack_mount` | a mounted catalog has a transport from the first frame |
| in `lk_pack_tick`, when the current release changed | every selection path (cell tap, absolute select, wheel) reaches the queue through the same door, at the same moment the medallion re-snapshots |
| from NEXT/PREV only on a ONE-TRACK release | with more than one track they move the queue's cursor and leave the release alone; a one-track cursor cannot move, so the BROWSE cursor steps and this same trigger loads the neighbour |

On a refusal (`WEAVER_ERR_MISSING` / `_FULL`) the queue is **cleared**, not
left as it was: weaver's loaders are failure-atomic for an owner that already
holds a queue, and holding the previous release's tracks under the new
release's medallion would play the wrong album. An empty queue makes NEXT/PREV
refuse with `NO RECORDS`.

**Three outcomes, each named** (the retired C input TU, `playing_next_prev`):

| outcome | return | what the user sees |
|---|---|---|
| moved | `0` | seek restarts at 0, the flash and the touch scrim arm |
| empty queue | `-1` | `NO RECORDS` — no catalog, or a release the pin cannot enumerate |
| repeat OFF at an end | `-1` | `END OF QUEUE` — weaver parks the cursor (`WEAVER_END` writes nothing), so the entry that was playing keeps playing |

**Repeat.** The mode is the queue's (`WEAVER_REPEAT_OFF` / `_ALL` / `_ONE`,
mirrored as `LK_QUEUE_REPEAT_*` and static-asserted against weaver's numbers).
It defaults to **ALL**, which is the behaviour the old modulo had — the walk
wraps — now scoped to one release; `REPEAT_OFF` (stop at the edge and say so) is
a mode change, not a surprise. The mode survives a release change and a mount,
because a load is not a settings reset (`weaver.h`).

**The queue is state, not settings.** It lives in the arena, in the mounted
catalog's region (`leafos_pack.h`, `LK_PACK_ARENA_BYTES`) — 460 B, per core, so
two cores in one process cannot share a transport. It is **not** in the LK01
save blob: the blob is 46 bytes and frozen, the queue is a projection of a
catalog a resume cannot replay (a mount names memory), and the retired C catalog TU
static-asserts `LK_SAVE_LEN == 32` so a queue byte cannot creep into the wire.
`PACKSTATE` (`tests/test_core.c`) still finds exactly one differing payload
byte between a mounted and an unmounted core — offset 37, `crate.count`.

**The cost, measured, and it is not free.** weaver's loader walks the whole
record section **twice** (a count pass, then a fill), through `pica_record_at`,
which re-walks from `records_off` on every call. On the shipped 213-record image
one fill reads **3,013,112 B** of window (`tests/test_pack_bind.c --gate mount`,
reported by `lk_pack_load_reads`) — 2.2x the image, for a 3-track release.
It is paid on a SELECTION, never in a draw or a frame, and it is the pin's
documented choice (`weaver/src/load_pica.c`: "a full catalog scan is
O(record_count^2) — 165 records at load time, chosen over a second parser and
over a heap"). It is also why `lk_pack_art_reads` no longer includes those bytes:
the loader has its own counter, so "a draw's cost" still means a draw's cost.

**And the module is past ONE page, said out loud.** This change links weaver into
`dist/leafos-core.wasm`: **72,628 B**, up 2,624 from 70,004. That is 110.8% of
the 65,536 B page the earlier builds were reviewed against, so the artefact is
**not** a one-page module and has not been since the mounted catalog went in
(70,004 B = 106.8%). The declared budget is restated at **two pages,
131,072 B**, of which this artefact is 55.4%. The C build script that used to
print the exact bytes, the page count and the percentage is retired with the
product C sources: the AS World is the build authority and the pinned artefact
is what the release publishes.

**Gates.** `test_weaver_queue` (`tests/test_weaver_queue.c`) mounts the pinned
fixture and pins each claim: the mount loads release 0 (album 1 of the fixture:
three tracks) in `track_no` order; three NEXTs with repeat ALL return to track 1
and never leave the release; with repeat OFF, NEXT at the last track and PREV at
the first each refuse, park, and report `END OF QUEUE`; moving the grid to
another release loads *that* release (17 tracks) and keeps the mode; with no
pack mounted NEXT/PREV refuse with `NO RECORDS` and move no selection; and the
NEXT/PREV drive all of it. `tests/test_core.c` pins the unmounted
side of the contract in the transport and scrim scenes.

## 14. User state is its own image (v0.15.0) — LIKED, playlists, history

Everything up to here describes the **catalog**: immutable, addressable, safe to
replace. §13 ended by pointing at the one thing the catalog cannot carry — an
ORDER the user chose — and left the transport's queue in the arena, re-derived
per mount. This section is the other half: **user state is persisted, in its own
image, at its own address.**

**Why not the save blob.** The LK01 settings blob (the retired C save TU) is 46 bytes:
magic `LK01` | version u16 | payload length u32 | a 32-byte payload of settings |
crc32. It is FROZEN — a resume restores registry state, never where the finger
was — and it is settings-shaped. A like, a playlist and a listening session are
none of those things, and `LK_SAVE_LEN` stays **32** (46 with head and crc).
the retired C user TU static-asserts that number, the retired C catalog TU already did, and
`tests/test_core.c` (`USERSTATE`) proves the claim the other way round: fill the
user image as far as one core can and the 46 settings bytes are **byte-identical**.

**The image.** `include/leafos/leafos_user.h` owns the contract; the retired C user TU
implements it. Little-endian, written and read FIELD BY FIELD — never a struct
cast at a wire — over a **caller buffer**:

| Region | Offset | Bytes | Shape |
|---|---|---|---|
| LIKED | 0 | 32 | bitset over **record index**, 256 records |
| playlists | 32 | 3,232 | 8 x 404: name 16 \| count u16 \| live u8 \| pad u8 \| 64 entries x 6 |
| history | 3,264 | 1,536 | 64 x 24: start_s u32 \| end_s u32 \| first 6 \| last 6 \| flags u8 \| pad 3 |

Payload **4,800 B**; image = head 10 + payload 4,800 + crc 4 = **4,814 B**. A
`_Static_assert` pins the size, every region offset and every record size, so a
field that moves a region is a build error rather than a silent format change.
The state lives in the arena tail's THIRD region (`leafos_core.h`
`lk_user_mem`, `LK_USER_ARENA_BYTES` = 4,864): `sizeof(lk_core)` does not move,
the `text-raster-headroom` figure does not move, and the retired C user TU is the only TU
that asserts the arena end to end (struct + work + fb + snapshot + pack + user).

**LIKED is over RECORD index, not crate row.** `playing_liked` (leafos_core.h)
is one bit per CRATE ROW — 32 bits of live session state, a picture of the BROWSE
grid. A persisted like has to name something that outlives a mount, and the only
stable noun the catalog gives is the RECORD index (`pica_record_at`). The bound is
**256 records** (32 B, the shipped image is 213 records): a toggle at or past the
bound is `LK_USER_ERR_RANGE`, never a wrap onto a record that exists. The two are
deliberately NOT merged in this stage — the PLAYING hold still writes
`playing_liked`, and no UI exists to reconcile them.

**A playlist is a weaver queue's entry list.** An entry is **6 bytes** —
`release_id` u32 LE then `track_no` u16 LE — which is weaver's entry byte for
byte (the retired C user TU static-asserts both against `WEAVER_ENTRY_BYTES`, and that the
64-entry capacity *is* `WEAVER_CAPACITY`). Playing a playlist is
`lk_playlist_load(post, queue)`: it REPLACES a caller-supplied `weaver_queue_t`
through weaver's own `weaver_append`, in the playlist's order, so **there is one
ordering concept and no second cursor**. repeat, shuffle and seed are kept (a load
is not a settings reset — the rule §13's release change follows), and a refusal
leaves the caller's queue exactly as it was (built in a local, assigned on
success). The ops and their refusals: `create` (`LK_USER_ERR_DUP` for a name
already in use, `LK_USER_ERR_FULL` for a ninth slot, a name longer than the
16-byte field truncates), `delete`, `append` (`LK_USER_ERR_FULL` at 64),
`remove`, `move` (the set preserved exactly). Src: the retired C user TU — and it is the
**second** TU that includes `<weaver/weaver.h>`; the retired C catalog TU's header comment
still says it is the only one, one sentence stale, because this stage's contract
excluded that file.

**History needs a clock and the core has none** (AGENTS.md §2: the tick IS the
clock; a wall-clock read is a host job). So the host supplies epoch seconds
through `lk_time_set(epoch_s)`, and the model does five things that are each a
refusal instead of a guess:

| situation | what happens |
|---|---|
| epoch past u32 | **saturates** to `UINT32_MAX` — a clock past 2106 is the latest second this image can hold, never a wrap into 1970 |
| epoch before 1970 | `LK_USER_ERR_RANGE`, nothing written |
| a reading EARLIER than the last | `LK_USER_ERR_STALE`, nothing written — a clock correction must not reorder history |
| a session with NO host time | recorded `untimed = 1` with `start_s = end_s = 0`. The zero means **UNKNOWN**, and the flag is what says so; it is never stamped epoch 0 |
| an OPEN session | not in the history at all — it has no end, so it is not a record |

The epoch NOW is **derived, not read**: a reading stores the epoch AND the tick
index it arrived at, and the core answers with `time_s + (tick - time_tick)/60`.
That is why one `lk_time_set` is enough for a long session and why a session's end
is the derived clock at the closing tick rather than `start + 1800`.

**The session boundary, and the number in it.** A session ends after **30
minutes with no playback advance**. The core measures it on its own clock — a
tick-count gap — so the rule is stated twice and converted once:

```
LK_USER_SESSION_GAP_S      1800     the rule, in seconds
LK_USER_SESSION_GAP_TICKS  108000   1800 s x LK_TICK_HZ (60)
```

the retired C user TU static-asserts the second is exactly the first times `LK_TICK_HZ`:
the gap is **converted at the fixed tick rate**, never assumed to be a round
number of ticks. The host clock observes the same boundary — a reading at least
`LK_USER_SESSION_GAP_S` past the epoch of the **last playback advance** closes the
session (a core that was not ticking still had time pass), and the end recorded
is `last advance + 1800 s`: the rule applied at the last evidence, not a duration
invented for a session nobody watched. Note what that rejects, because both are
plausible-looking and both are wrong: recording the **reading that noticed** would
let a host polled an hour late stretch a 30-minute session to an hour, and
recording the **previous reading** would let a host polled once a second shorten
it to a second. The two observers agree to within a tick.

**A session that opened before any host time still ends.** Its start has no epoch
to measure from, so the **first** accepted reading ANCHORS it — once; a host that
keeps polling must not restart the clock, which is exactly the bug this rule had
before the anchoring flag existed — and the gap runs from there. Anchoring gives
the BOUNDARY a reference; it does not make the session timed, so the record stays
`untimed = 1` with 0/0. Without it, an untimed session could only ever be ended by
the tick gap, i.e. never on a host whose display sleeps (the tick stops), and it
would never appear in HISTORY at all.

**PLAYING's cursor is observed, not duplicated.** `lk_user_tick` (called from
`lk_tick`, next to `lk_pack_tick`) compares the transport's playback position with
the one it last saw; a change IS a playback advance, so NEXT/PREV feed the model
without the host calling `lk_playback_advance` as well. It draws nothing, so a
frame stays a pure function of state (D5).

**Refusals are named, and they write nothing.** `lk_user_save` uses pica's and
weaver's size-query idiom (`out == NULL && cap == 0` answers the size and writes
not one byte; a short buffer is `LK_USER_ERR_SMALL` with the size reported).
`lk_user_load` validates in this order — **magic**, **version**, **payload
length**, **crc32**, then every field against its own region (a playlist count
past 64, a `live` flag that is not 0/1, a session flag bit this build does not
know, an untimed session that claims epochs, a hole in the session list) — and
commits field by field only after all of it. A refused load leaves the core
byte-identical, which `tests/test_user_image.c` proves by re-saving around every
refusal, including one with a **valid crc** so the FIELD check is what refuses.
A load REPLACES the image (a resume, not a merge) and **drops an open session**
rather than stamping it with an end the image never carried; the host clock is
live state and is not in the image at all.

**Stable bytes.** `save` twice without a change is byte-identical, and
`save -> load -> save` is byte-identical: history is written in AGE order (oldest
first) rather than in ring-slot order, so the image is a function of the sessions
and not of where the ring happened to wrap.

**The wasm surface, and the module is bigger for it.** Seventeen new entries on
`dist/leafos-core.wasm` (97 exports before, 114 after): `lk_wasm_user_size` / `_save` / `_load` / `_blob` (the
image through a 4,814-byte scratch), `lk_wasm_time_set(lo, hi)` / `_known` /
`_lo`, `lk_wasm_liked` / `_toggle`, `lk_wasm_playlist_create` / `_delete` /
`_append` / `_len` / `_count`, `lk_wasm_playback_advance`, and
`lk_wasm_history_count` / `_field`. The settings-blob exports
(`lk_wasm_save` / `_load` / `_blob` / `_blob_len`) are **untouched**: still 46
bytes through a 64-byte scratch, and the module's user scratch is a different
address. The artefact is **80,522 B**, up **7,894** from 72,628 (61.4% of the
declared two-page 131,072 B budget, and 122.9% of one page — it has not been a
one-page module since the mounted catalog went in, §13).

**Nothing draws.** There is no PLAYLIST screen and no HISTORY screen yet; this
stage is the model and its persistence. Every entry is state-only, so every
committed frame hash is unchanged — `tests/test_core.c` (`USERSTATE`) fills the
image and asserts the frame hash is byte-identical across it (no tick in between:
the frame depends on the tick index, so a tick would prove nothing).

**Gates.** `test_user_image` (`ctest`, 25 named cases) pins the layout and the
byte budget, the size query, `SMALL`, every load refusal with "a refusal writes
nothing" proved by snapshot, the LIKED bound and its idempotence under
save -> load, every playlist op and refusal, the playlist -> weaver load (order
kept, repeat and seed kept), clock saturation / monotonicity, the UNTIMED path
(0/0 epochs, not epoch 0), the 30-minute gap driven in ticks (one short keeps it
open, the 108000th closes it), the host-clock view of the same gap — including a
single **unpolled** reading an hour later (the end is still `last advance + 1800 s`,
not the reading that noticed) and an **untimed** session that the first reading
anchors and a later one ends — and the 64-session ring. `tests/test_core.c` pins blob-and-frame isolation and
`tests/leafos-user.test.mjs` pins the module: the two images stay two, a save/load
round trip survives a re-init, a refused load writes nothing, and filling the
image moves no frame byte.
