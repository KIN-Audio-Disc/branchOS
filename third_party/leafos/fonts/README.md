# fonts — baked faces, committed as artefacts

Each face is a directory named after the face, holding verbatim copies of a
sepia bake. Faces are referenced from `styles/leafos.styles.json` by id,
never by path. Both `ppneuemontreal-book` and `ppneuemontreal-medium` are baked
and committed; the table records their hashes and `tests/leafos-styles.test.mjs`
re-hashes every face.

## ppneuemontreal-book — PP Neue Montreal Book (baked, T1)

Source (read-only; do not edit the source, copy from it):

- `OPEN`: the recorded bake source directory
  `kin-engines/sepia/tools/fontbake/out/book/` is not present in this
  workspace, so the source path cannot be verified here. The reproducible
  provenance in this tree is `fonts/ppneuemontreal-book/manifest.json`
  (input file and sha256) plus the regeneration line in `sepia_metrics.h`.
  The bake was made by `sepia/tools/fontbake/fontbake.py` 1.1.0 (msdf-atlas-gen 1.4.0,
  MSDFgen 1.13.0, fonttools 4.67.0) from `PPNeueMontreal-Book.otf`
  (sha256 `522baf3a…0759bfc0`, 99 codepoints:
  ascii-printable + U+00B7, U+2014, U+2019, U+00A9; GPOS kerning,
  2691 pairs).

Committed artefacts (the style table's `faces.pp-neue-montreal-book` records
their hashes; `tests/leafos-styles.test.mjs` re-hashes them):

| File | Bytes | sha256 |
|---|---|---|
| `sepia_metrics.h` | 92790 | `5252f892a2200c88dbf38863dbe60c90f4dc6534fd95a3ba62e6f233cc7dcf20` |
| `atlas.rgb` | 161472 | `b6af895aaa53b486500bde68b523b454d86e5974e26cd677e6d37c401ff3434d` |
| `atlas.json` | 32857 | `771841a59e2fad8ba4e727524b3dc8a8c6ac0997138540ba17a73ab785c64d23` |
| `manifest.json` | 2282 | (the bake's own record; hash-pinned by its contents) |

Not committed: `atlas.png` (a preview; the firmware reads `atlas.rgb`).

The atlas is the 232×232 **MSDF** (`manifest.json`: `bake.atlas.type`
`msdf`, 232×232, 8-bit RGB, no alpha, row-major, no header —
232·232·3 = 161472 B), not a bitmap font. The metrics header is the sepia
ABI record (`sepia_glyph_t`, 16 B; see `include/leafos/lk_text_metrics.h`).

## Licensing note (recorded, not hidden)

`OPEN`: this licence claim cites `docs/STYLE-SYSTEM.md` (KIN-AGENTS) §5, which
is not present in this workspace, so the citation cannot be verified here.
What the tree does record is the licence id in `styles/leafos.styles.json`
(`PangramPangram-PPNeueMontreal-commercial`): the PP Neue Montreal files are
understood to be Pangram Pangram's Free for Personal Use licence, whose terms
exclude public platforms and third-party access.

**Owner decision (2026-11-06):** this repository is private and the work is an
educational/personal context, so the owner has directed that the baked face
(metrics, MSDF atlas, manifest) IS committed here. That decision is recorded
rather than implied, because the licence does not grant it by default: the
committed artefact is a derivative of the typeface.

**Before any public or commercial distribution**, either buy the appropriate
Pangram Pangram licence or swap the face. Swapping is one line — the `face` id
in `styles/leafos.styles.json` — because no screen names a font path
(`OPEN`: the cited `docs/STYLE-SYSTEM.md` §3.2 is not in this workspace).
