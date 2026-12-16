---
kind: contract
---

# GPU engine and Nema backend boundary

This change is a **mapping manifest and a conformance gate only**. It adds no
renderer code, makes no GPU call, changes no pin and edits no vendored file.
The KDP wire stays the interface: 35 active wire op names are taken from the
vendored authority `third_party/kin-engines/kdp/ops/ops.json` (the ABI-only
`log_i32` row has no opcode and is not a wire op). This document does **not**
restate payloads, fields or domains — that table is the sole catalogue. The
manifest is `config/nema_op_map.json`, keyed by op **name**, never opcode.

## The boundary

- **Engine**: KDP owns all wire semantics — frame bracketing and CRC, the
  unified style/transform/clip/scope state, resource lifecycle, input
  classification and the three frame-carried TLV state records. These ops are
  `engine` in the manifest: no Nema symbol is claimed for them. `cd_disc` is
  `no-equivalent`: no vendored Nema primitive covers its grating/Fresnel/zone
  rule.
- **Backend**: NemaGFX is a *candidate* execution surface for the 15 raster
  ops with a declared function in the vendored SDK. A candidate is a name in a
  header, not an implementation, a call site or an admission.
- **Admission**: one engine, backends accepted only on golden evidence — the
  same rule as `docs/DSP_ENGINE.md` and
  `leafos/docs/ADR/0001-the-wire-is-the-interface.md:37-38`. A GPU backend
  takes over an op only where a golden proves byte-identical output.

## Canonical mapping (35 active ops)

Order and names follow `ops.json`. `headers` in the manifest are relative to
`third_party/ThinkSi/NemaGFX_SDK/include/tsi/`.

| KDP op | mode | Nema symbol(s) / engine reason | fidelity |
|---|---|---|---|
| `end_frame` | engine | Frame control and CRC-16 writer owned by the KDP engine; Nema has no frame/CRC op. | n/a |
| `clear` | nema | `nema_clear` (`NemaGFX/nema_graphics.h`) | golden-required |
| `style` | engine | Unified 18-byte pen/blend/ink state owned by the KDP engine; draw candidates consume it, none replaces it. | n/a |
| `rect` | nema | `nema_fill_rect` (`NemaGFX/nema_graphics.h`) | golden-required |
| `line` | nema | `nema_draw_line` (`NemaGFX/nema_graphics.h`) | golden-required |
| `triangle` | nema | `nema_fill_triangle` (`NemaGFX/nema_graphics.h`) | golden-required |
| `gradient_linear` | nema | `nema_set_gradient` (`NemaGFX/nema_graphics.h`) | golden-required |
| `gradient_radial` | nema | `nema_vg_paint_set_grad_linear`, `nema_vg_paint_set_grad_radial` (`NemaVG/nema_vg_paint.h`) | golden-required |
| `cd_disc` | no-equivalent | No vendored Nema primitive for the CD data-side integer Stam grating, radial Fresnel coat and fixed zone fill. | n/a |
| `clip` | engine | Frame-scoped clip rectangle and its push/pop unwind are KDP canvas state, not a Nema draw verb. | n/a |
| `clip_reset` | engine | Clears KDP-owned clip state; no pixel and no Nema equivalent to the KDP clip stack. | n/a |
| `transform` | engine | 3x3 16.16 affine canvas state plus the wire's named transform refusals belong to the KDP engine. | n/a |
| `transform_reset` | engine | Restores the KDP-owned identity canvas state; no pixel and no Nema verb. | n/a |
| `push` | engine | Opens a KDP executor state scope (pen, blend, clip, transform, shadow); no single Nema symbol. | n/a |
| `pop` | engine | Closes a KDP executor state scope and restores exactly what push saved; no single Nema symbol. | n/a |
| `ring` | nema | `nema_draw_circle` (`NemaGFX/nema_graphics.h`) | golden-required |
| `arc` | nema | `nema_raster_stroked_arc_aa` (`NemaGFX/nema_raster.h`) | golden-required |
| `ellipse` | nema | `nema_vg_draw_ellipse` (`NemaVG/nema_vg.h`) | golden-required |
| `polygon` | nema | `nema_fill_triangle_fan_f` (`NemaGFX/nema_provisional.h`) | golden-required |
| `curve` | nema | `nema_vg_path_set_shape` (`NemaVG/nema_vg_path.h`), `nema_vg_draw_path` (`NemaVG/nema_vg.h`) | golden-required |
| `res_declare` | engine | Resource/LOD declaration is a KDP lifecycle op; a Nema texture bind is draw-time, not a wire resource owner. | n/a |
| `res_chunk` | engine | KDP resource payload transfer with contiguity enforcement; no Nema vertex. | n/a |
| `res_commit` | engine | KDP resource commit and CRC ownership; no Nema vertex. | n/a |
| `res_evict` | engine | KDP resource lifetime and eviction ownership; no Nema vertex. | n/a |
| `font_face` | engine | Font-face metadata announcement belongs to the KDP engine; not a Nema font bind or glyph call. | n/a |
| `input_desc` | engine | Input hardware description belongs to the host; the KDP executor reports it unsupported and writes no pixel. | n/a |
| `input_state` | engine | Input state belongs to the host; the KDP executor reports it unsupported and writes no pixel. | n/a |
| `text` | nema | `nema_print` (`NemaGFX/nema_font.h`) | golden-required |
| `text_shadow` | engine | Pinned 12-byte Sepia shadow state owned by the KDP engine; the text draw carries no shadow field. | n/a |
| `point` | nema | `nema_raster_pixel` (`NemaGFX/nema_raster.h`) | golden-required |
| `coverage_blit` | nema | `nema_bind_src_tex`, `nema_blit` (`NemaGFX/nema_graphics.h`) | golden-required |
| `image` | nema | `nema_blit_rect_fit`, `nema_blit_rotate_pivot` (`NemaGFX/nema_graphics.h`) | golden-required |
| `state_core` | engine | Frame-carried core TLV state record; core-owned data, no pixel and no Nema verb. | n/a |
| `state_host` | engine | Frame-carried shell TLV state record; shell-owned opaque words, no pixel and no Nema verb. | n/a |
| `motion_state` | engine | Frame-carried core motion/transition TLV record; honest Q16 readback, no pixel effect and no Nema verb. | n/a |

Counts: 35 active ops = 15 `nema` + 19 `engine` + 1 `no-equivalent`.

## Why no op is `exact`

There is no device capture. The conformance checker refuses `fidelity:
"exact"` by name and requires every raster candidate to stay
`golden-required`. Candidate symbols are only checked for existence as
function declarations in the vendored headers listed in the manifest; that
proves a callable name, not equal pixels. No op has been admitted to a GPU
backend and no mirror claim of byte-exactness is valid. A device pixel golden
requires an **owner-performed flash and capture** (`#hardware.flash` in
`KIN-AGENTS/constraints.json`); an agent never drives the probe. Until such a
fixture exists and a differential golden proves byte identity, the status is
`PIXEL GOLDEN PENDING — mapping conformance only`.

## Gate

```
cd /Volumes/SanDisk/KIN/FIRMWARE/branchOS
python3 tools/check_nema_mapping.py
ctest --test-dir build/host-tests -R nema-mapping -V
```

`tools/check_nema_mapping.py` (stdlib only) compares the manifest key set with
the ordered active names from `ops.json` by name, resolves every claimed
symbol to a declaration in its listed vendored header, rejects `exact`, and
checks a pinned FNV-1a/32 over the canonical manifest, ordered names and
resolved symbols. The CTest row `nema-mapping` is registered beside the
`power_report` Python gate in `tests/host/CMakeLists.txt`. A pin drift is a
failure, not a re-pin.
