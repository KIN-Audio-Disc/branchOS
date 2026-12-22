# KIN — machine model (as built)

> What the emulator actually models today, read from the tree. The machine itself
> is not built: every field below is either a constant in C or marked in §9
> **Not built**. Architecture: [`LEAFOS.md`](./LEAFOS.md). The datasheet-level
> target machine (SiFli / Ambiq / Sharp parts, Noctilio audio, bench power) is
> aspirational and lives only in §9 — no code depends on it.
>
> A claim is real only if a file in this repo implements it; otherwise it is
> `OPEN` and listed in §9. Never a plausible-looking number.

## 1. What is actually modelled

Three things exist as code:

- the **profiles** (the retired C tick TU): `LK_PROFILE_KIN_BASE` and
  `LK_PROFILE_KIN_PRO`, type in `include/leafos/leafos_core.h`;
- the **panel geometry** (`gyrfalcon/include/leafos_gfx_color.h` colour,
  `gyrfalcon/include/leafos_gfx.h` mono);
- the **registry blob** (the retired C save TU) and the **input event set**
  (`include/leafos/leafos_core_events.h`).

`cpu_mhz` / `audio_khz` are data rows; the only consumer that branches on the
profile is the cost estimate (the retired C cost TU, `kin-pro` budgets
tighter). No audio, no radio, no SoC is modelled.

## 2. Profiles

the retired C tick TU defines the two live rows (fields per
`include/leafos/leafos_core.h`):

| Field         | `LK_PROFILE_KIN_BASE` | `LK_PROFILE_KIN_PRO` |
| ------------- | --------------------- | -------------------- |
| `name`        | `kin-base`            | `kin-pro`            |
| `tick_hz`     | 60                    | 60                   |
| `panel_w`/`h` | 240 × 240             | 240 × 240            |
| `cpu_mhz`     | 240                   | 250                  |
| `audio_khz`   | 48                    | 192                  |

Behaviour is identical across profiles; only the cost report differs. `lk_init`
defaults to `kin-base` when handed a NULL profile.

## 3. Panel

### 3a. Mono (1-bit) path

`gyrfalcon/include/leafos_gfx.h`: a 1-bpp canvas, `stride = (w + 7) / 8`,
`lk_paint` ON / OFF / PATTERN / DITHER (level 0..16). The Bayer 4×4 writer this
API once described is no longer live policy: the single quantizer is
consulted at `site/docs/QUANTIZATION_AUTHORITY.md` (gyrfalcon-owned; the
implementation and pin cascade are still pending). `gfx_stats`
reports `dirty_lines`, `panel_bytes`, `gfx_ops`, `touched_pixels`. The scenes
render at 128 × 128 (`gyrfalcon/tests/scenes.h`: stride 16, 2,048 B
frame). `panel_bytes == dirty_lines × stride` (asserted in
`gyrfalcon/tests/test_main.c`).

### 3b. Colour (V1) path

`gyrfalcon/include/leafos_gfx_color.h` is the V1 render target:

| Field        | Value                                                          |
| ------------ | -------------------------------------------------------------- |
| Resolution   | 240 × 240                                                      |
| Pixel format | RGB222, one byte per pixel, low 6 bits `rrggbb` (`lk_rgb222`)  |
| Stride       | 240 B/line; frame 57,600 B; RGB888 work buffer 172,800 B       |
| Shape        | round aperture: pixel shows iff `(x-120)² + (y-120)² ≤ 120²`   |
| Frame writer | `c_quantize_frame`: exact `(v·3+127)/255` snap; the Bayer 4×4 option is legacy policy, superseded by `site/docs/QUANTIZATION_AUTHORITY.md` |

The geometry, stride, low-6-bit RGB222 packing, exact-level snap and export
list above are ABI facts and stay stable until an owner-gated wire/pin change;
`site/docs/QUANTIZATION_AUTHORITY.md` settles which quantizer supplies the
policy, not the frame's shape.

The flusher is **line-only**: `panel_bytes == dirty_lines × 240` (one MSB+LSB
line-pair per changed line, the retired C cost TU). There is no region
update. Colour goldens (five scenes, raw-RGB222 FNV-1a + two-buffer determinism)
are pinned in `gyrfalcon/tests/test_color.c`.

The device art derivatives mirror this format (`workers/processing/src/index.ts`):
`kin/240-rgb222/<base>.bin` (240×240 RGB222, 57,600 B) and
`kin/128-mono/<base>.bin` (128×128 1-bit, 2,048 B), both inscribed-circle masked.

## 4. Registry blob

the retired C save TU writes the `LK01` sketch: magic `LK01` (4) |
version `u16` | payload length `u32` | 32-byte payload | CRC-32 (4) = **46 B**.
`lk_load` refuses (negative, core untouched) on bad magic, newer-than-known
version, length mismatch, short input, or CRC mismatch, and clamps the crate
fields. The frame is never saved — it is redrawn from state.

The payload holds tick, PRNG, screen/prev, playing, volume, selection, motion
(`pos_steps`, `smooth_q16`), held ticks, and crate count/selection. The blob is a
**closed set**: every field is a member of `lk_registry`
(`include/leafos/leafos_core_registry.h`) by construction, so host-only
state has no place in it. The size budget is still `OPEN` (O8 below); the 46-byte
sketch fits the assumed ≤ 4 KB.

## 5. Input

The core owns the vocabulary (`include/leafos/leafos_core_events.h`):
`LK_EV_ROTATE` (host-unwrapped signed delta), `LK_EV_TAP` (`a = 0` play/pause,
`a = 1`/`2` screen step), `LK_EV_LONGPRESS`, `LK_EV_SWIPE` (with a flick flag),
`LK_EV_TICK_HOLD`. The 0°/360° **seam is host-owned**
(`host/sim_input.h`): the core only adds, never wraps.

Both host maps live in that shim: the browser simulator (wheel / click / `P` / `1`
/ `2`) and the IQS7222C slider outputs. The IQS7222C register detail there is
A-era and needs re-deriving from the C datasheet before firmware depends on it
(noted inline). Gesture _meanings_ are stubbed in the core
(the retired C input TU) — see [`LEAFOS.md`](./LEAFOS.md) §9.

## 6. Cost

the retired C cost TU fills the `lk_cost` struct every tick; the browser
displays it (`apps/store/src/lib/leafos/panelView.ts`). Fields: `dirty_lines`,
`panel_bytes`, `gfx_ops`, `touched_pixels`, `cycles_est`, `audio_margin`,
`power_est`. `cycles_est` is an integer per-pixel + per-op estimate scaled by
profile; `audio_margin` is a working-set sketch (no audio path exists);
`power_est` is a **relative** score until bench coefficients exist (O9).

## 7. Power

`OPEN` in full — nothing measured. `power_est` is a relative score
(dirty lines + playing) and is labelled as such everywhere it surfaces. Any
mAh figure or SoC current is §9.

## 8. Test commands

- `npm run build && npm test` — cmake build + `ctest` over `leafos` (12-scene
  determinism runner) and, via `add_subdirectory`, `gyrfalcon` (10
  native golden frames + 5 colour goldens).
- `npm test` — `node --test tests/*.test.mjs` from `package.json`: the flat
  node suite, including `tests/leafos-text-runs.test.mjs` and
  `tests/leafos-abi.test.mjs`. The native-vs-wasm determinism gate
  (`tests/release/leafos-wasm.test.mjs`) is release-only; the source ↔ artefact
  gate (`tests/artifact/leafos-wasm.test.mjs`) is a path-filtered push lane.
- `./scripts/gate.sh --clean-first` — the enforced host gate: forced host
  configure, clean build, ctest, the node suite, generated-record checks and
  release parity. It has no skip path; there is no `scripts/test.sh`, `pnpm
  test` or `pnpm check` here.
- No `npm run wasm`: the C core rebuild lane is retired (`CMakeLists.txt`
  refuses `LEAFOS_CORE_WASM=ON`). `dist/leafos-core.wasm` is the pinned release
  artefact; the AS World is the build authority and the asc guest is rebuilt by
  `node scripts/build-creative-guest.mjs`.

## 9. Not built — aspirational machine + open questions

Everything here is a target or an unverified datasheet claim. No code depends on
it; nothing below is a defect in the emulator as it stands.

**Unbuilt subsystems:** the HAL ports (panel flush / audio push / input poll /
ticks); Noctilio audio (decode, voices, time-stretch, DMA deadlines); the RTOS
priority model; record/replay from device traces; the KDP / BLE display
transport; a device cross-compile. `audio_margin` and `power_est` are sketches,
not measurements.

**Aspirational hardware (datasheet-level, not modelled):** the SiFli
SF32LB52x and Ambiq Apollo510D Lite SoCs; the Sharp LS013B7DH03 (128×128 1-bit)
and LS012B7DD06 (240×240 64-colour) panel datasheets; the TI TLV320AIC3204 codec;
the IQS7222C touch controller register map. Only the panel _geometry_ above is
realised in code.

**Open questions:** O8 — the registry blob size budget and NVS/flash layout;
O9 — the power coefficients (§7). Both block only future work, never a current
test.
</content>
</invoke>
