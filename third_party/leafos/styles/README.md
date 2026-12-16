# styles — the LeafOS style surface (T1)

One declarative table, compiled to two artefacts. The table is the source;
the artefacts are never edited by hand.

| File | What | Consumer |
|---|---|---|
| `leafos.styles.json` | palette roles, type scale, metrics, motion | `tools/genstyles/genstyles.py` (input) |
| `../include/leafos/leafos_styles.h` | the same values as C macros + range asserts | firmware (T2 migration) |
| `styles.generated.mjs` | the same values as a JS module | the website |

```sh
python3 ../tools/genstyles/genstyles.py         # regenerate
python3 ../tools/genstyles/genstyles.py --check # the gate: fail if an artefact differs
python3 ../tools/genstyles/genstyles.py --selftest # prove --check fails after a deliberate edit
```

## One owner per concern

`OPEN`: the cited `docs/STYLE-SYSTEM.md` (KIN-AGENTS) §2 is not present in this
workspace, so the section number cannot be verified here. The rule as stated
locally is that the dependency direction is one-way, and each layer is
forbidden from naming the layer below's values:

| Rule | Meaning |
|---|---|
| styles never names a screen | Roles are `label`, `medallion`, `slice-band`, `scrim` — never a screen id, sector angle, or link. Angles belong to kestrel. |
| kestrel never names a colour or radius | Kestrel owns sector names, screen ids, links and the stack. It has no pixels: no colour, no em, no radius, no tick count. |
| leafos never invents a value | Screens choose style roles and kestrel ids. After T2, no pixel constant, colour literal, or duration lives in `src/` that a token does not name. |
| sepia never knows a screen | A face is glyph data + an MSDF atlas baked from a codepoint set (see `../fonts/README.md`). Faces are referenced by id, never by path. |
| the website mirrors | It pins the artefacts and re-uses the role names; `leafos-styles.test.mjs` asserts the JS mirror equals the C header value-by-value. |

## The four namespaces

- `palette` — exactly three slots (text 0 / base 1 / selection 2, the system
  colours in `leafos_core.h`); every role is one `(slot, alpha)` pair. Tints
  are blends, never a fourth colour.
- `type` — named steps (`label`, `label-small`, `title`, `body`, `value`),
  each a face id + `em_px` (bounded 6..32, asserted) + tracking (Q8) +
  optical flag. Both faces are **baked and committed**: `pp-neue-montreal-book`
  under `../fonts/ppneuemontreal-book/` and `pp-neue-montreal-medium` under
  `../fonts/ppneuemontreal-medium/` (`leafos.styles.json` lines 58-60, 113 and
  125; hashes re-checked by `../tests/leafos-styles.test.mjs`). `title` and
  `value` already use the medium face.
- `metrics` — appearance geometry (medallion, band, spikes, labels, rim,
  cover, aperture). Angles are decidegrees (tenths of a degree) so the table
  stays integer-only. Sector angles are NOT here — they are kestrel's.
- `motion` — durations in ticks (60 Hz), never milliseconds.

## Next stage

T2 (migration) moves the scattered constants — `src/radial.h` geometry,
`src/layers.c` alphas and em sizes, `src/input.c` tick counts — onto these
tokens, provable by the no-magic-number gate and by unchanged golden frames
(pure refactor: the frames must stay byte-identical).
