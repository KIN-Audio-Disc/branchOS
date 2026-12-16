## Unreleased

### Removed

- **Deferred BLE cleanup closed 2026-12-07, as the follow-up to `1d5639f`.**
  The five unreferenced `patches/ble/neuralspot-ap510l-*.patch` files are
  removed: `git grep` found no basename reference in source, build, CI or
  tests, and both `.github/workflows/ci.yml` and `tools/sync_ble_deps.py`
  already provision the pinned snapshot with no patches. The Cordio
  compatibility shims deleted in `1d5639f` are no longer presented as live:
  the note under `## 2026-08-13` and the inline notes in
  `docs/CONSOLIDATION-2026-11-09.md` keep their historical text while dating
  and closing those mentions. `ports/cordio/{wsf_os.c,wsf_timer.c}` stay as
  host-test-only sources.

- **E6: the v2 creative path is deleted, and the adopted v4 guest is the
  default UI.** `src/ui_source_as.c` now ticks the core twice (60 Hz), then
  calls `creative_guest_tick()` (30 Hz), then quantises the panel — the
  ordering is the contract, because `lk_draw` resets the dirty set and the text
  seams, so a guest that ran before or inside the tick would have its work
  wiped with no error raised. `src/creative_as_bridge.{c,h}` (the ops-stream
  replay bridge), `src/creative_world.{c,h}` (the 64-byte World writer),
  the retired creative guest module and pin plus their derived
  `src/generated/creative_wasm.inc` are gone, so `tools/check_generated.py`
  derives 6 artefacts instead of 7 and `make size` records the change: MRAM
  image −11,984 B, Shared SRAM −158,048 B (the bridge struct's 177,063 B arena
  minus the guest's own 19,076 B; the 224 KiB WAMR pool moved to
  `src/creative_guest.c` and did not shrink), and DTCM static +24,032 B — the
  leafos sketch recorder that the guest's copy-out doors reference for the
  first time. `creative_as` was the gate's one red test and its subject is
  gone: `make ci` is 58/58 host tests plus 235 python tests, green.

- **The iOS Swift mirror client is deleted, not ported.**
  It was a macOS mirror-terminal experiment and KIN-CONNECT is the phone-facing
  path now, so there is no second client to keep in lockstep with the wire.
  `tools/gen_ble_ids.py` and `tools/gen_kdp_tables.py` lose their Swift
  emitters (no generator writes into a deleted directory); `tools/ble_ids.py`
  is still the single source of truth miniBLE and `ble_probe.py` read.
  The local KDP table and its fixture encoder have since been retired too:
  the pin-derived table is the only authority.
  `docs/KDP_IOS.md` and its references are gone. The iOS entry named
  in the older changelog notes below is that same deleted client.

### Changed

- **The template consumes KDP wire v8: leafOS `v0.36.0` and untagged
  kin-engines `a0d2c8e`.** `third_party/leafos/` is re-vendored from the
  release commit `af21121f940a40f775392cfab16e484949de313a` (not the later
  branch head) and `third_party/kin-engines/` from
  `a0d2c8e6950bcd8598f60e21da20c1f7dda5d19c` (gyrfalcon 0.13.0). The pin
  authority applies `transform` to text as well as geometry; no opcode was
  added or renumbered. `tools/check_generated.py --write` re-derives the
  v8 wire table, vectors, guest bytes and both door tables; the adopted guest
  is rebuilt from the exact release commit with `tools/update_guest_pin.mjs
  --template-only` so no WEBSITE path is written. The handshake moves to 79
  doors / ABI 524367 and the guest imports 29 doors (26 leafOS + 3 Albatross).
  Host fixtures, the version byte, the byte-level audit and the desktop
  client's text-under-transform anchor move with the pin; the generated v8
  table is cross-checked against `ops.json` rather than a typed 8.
  `make ci` is green (62/62 host CTest, 253 python tests) with MRAM 373,200 B,
  DTCM static 230,352 B and Shared SRAM 1,474,988 B — the existing approved
  `libleafos_core.a` `.bss` → `.sram_bss` mapping already covers the new bridge
  arenas, so no new memory model was introduced.

- **The adopted leafOS guest moves to the 26-door committed tree `2b46d7d`.**
  `third_party/leafos/` is re-vendored from the untagged commit one past
  `v0.29.0`; the guest bytes and pin are rebuilt by leafOS's own scripts and
  `tools/check_generated.py --write` derives the byte array plus two door
  tables. The 81-door `leafos` handshake and ABI 65617 are unchanged. The
  shipped PLAYING page now also imports three `albatross` doors; the device has
  no noctilio transport, so `alb_as_media_duration` answers -1 (UNKNOWN),
  `alb_as_media_position` answers 0 (a pair the guest refuses) and
  `alb_as_toggle` answers -1 (`NO_AUTHORITY`). No third import module is bound.
  `tests/test_creative_guest.c` instantiates the module and asserts the exact
  23/3 split and all three names; `docs/GUEST_BINDING.md` records the surface.
  Verified 2026-12-04: `make check-pins`, `make test-c` (59/59), `make
  build-debug`.

- **Pinned `leafos` moves to `v0.12.25` (`676e5c8`), frame-neutral.**
  `third_party/leafos/` is re-vendored from tag `v0.12.25` (168 files, manifest
  sha256 `a31c3bf5efe25057c0d549b58d80912e5e91c2ad208f79429b363bcc138d34fe`,
  was `08fff83` / `e2318b46` at `v0.12.24`) and the pin moved in
  `tools/check_pins.py`, the one place that holds the identity. In that commit
  `pack.c`'s `snapshot_load` stops copying the 176×176 medallion through 30,976
  `lk_image_at` → `lk_image_put` round-trips — `pica` writes straight into the
  arena snapshot `radial.c` rotates — and the module-static art scratch shrinks
  from a medallion (61,952 B) to one 52×52 tile (5,408 B), i.e. −56,544 B of
  bss. No pixel moves, so no golden in this repository was re-baselined: the
  host gate is 57/57 and `tools/check_generated.py` still finds all four
  copied artefacts (`src/kdp_protocol_table.inc`, `platform/wasm/player_api.h`,
  both conformance vectors) byte-identical to the pin. The same edit restates
  the `kin-engines` row of [docs/PINS.md](docs/PINS.md), which had gone stale
  on the `4736769` pin, and that pin now matches the gitlink inside `leafos`
  again.

- **The two template lines are consolidated in one tree.** The KIN-v2 template
  line (`61d9114`) is merged into this line under the decided architecture — the
  template is the platform that supplies ports to `leafos`, with `kin-engines`
  as the renderer — and all 29 conflicted paths are resolved one by one. Nothing
  was deleted: the Cordio transport (`ports/cordio/`, `src/ble_peripheral.c`),
  the ITM console (`src/stdio_itm.c`) and both competing runtimes
  (`creative_runtime`, `app_runtime`) stay in the tree, marked superseded rather
  than removed, and `src/main.c` still has exactly one entry path. What won where,
  and why, is [docs/CONSOLIDATION-2026-11-09.md](docs/CONSOLIDATION-2026-11-09.md).

- **KDP v2 framing: the version is on the wire, and frames carry a CRC.** Every
  display list now starts with a 6-byte header (`version`, `frame_seq`,
  `chunk_index`, `chunk_count`, `flags`, `reserved`) and ends with `END_FRAME`
  carrying a CRC-16/CCITT-FALSE over the payload before it. Until now
  `KDP_VERSION` was a compile-time constant both ends had to agree on, so a
  mismatched client misparsed byte 0 of the first opcode and had no way to
  notice; now it can refuse the frame instead. `kdp_op_payload_length()` reports
  `END_FRAME` as 2 payload bytes, so decoders stay in step and the walk test
  covers it. `kdp_encoder_reset()` writes the header and advances `frame_seq`
  (`kdp_encoder_set_frame_seq()` to align it with the transport);
  `kdp_crc16()` is shared so encoder and client cannot disagree by one constant.
  The op table is not this repository's: it lives in `kin-engines`
  (`gyrfalcon/ops/ops.json`), and `tests/vectors/kdp_v4_core.hex` is a
  byte-for-byte copy of that repository's vector which the encoder test must
  reproduce exactly. See [KDP](docs/KDP.md) §3.

### Added

- **`leafos` and `kin-engines` are vendored at a pinned commit, with a
  byte-identity gate.** Until now the two libraries the platform consumes were
  consumed in name only: `src/kdp_protocol_table.inc` was a second hand-kept
  generator for the op table and `platform/wasm/player_api.h` a hand-edited
  mirror, so a green `make ci` said nothing about whether either library had
  moved. `third_party/leafos/` (tag `v0.12.24`, commit `08fff83`) and
  `third_party/kin-engines/` (commit `73564e5`) now hold the committed trees,
  `third_party/PINS.json` records each per-file git blob sha plus one sha256
  over the manifest, and `tools/check_pins.py` — the new `make check-pins` leg
  of `ci` — verifies them offline, failing by path on a modified, missing or
  extra file and by name on a pin whose recorded commit drifted. Vendored
  rather than a submodule, for the reason `nsx.lock` already gives: url +
  commit + vendored_at + content_hash is this repository's dialect, and no
  `.gitmodules` is added. 12.40 MiB tracked. See
  [docs/PINS.md](docs/PINS.md).

- **Browser sketch host (`platform/web/`).** Runs a wasm sketch against the same
  `player` ABI the device implements under WAMR, so one sketch runs in a browser
  and on the device without a port. `raster.js` is a pure RGB565 240x240
  framebuffer whose `clear`/`fill_rect`/`circle` match the device's truncation
  and integer scanline rules (no anti-aliasing, and no auto-clear — the sketch
  owns its frame); `ring.js` is the Touch Ring electrode geometry, sized from
  the measured ratios (the display is 0.596 of the ring's outer diameter, the
  hole 0.627); `input.js` is the ring-input state machine; plus `host.js`,
  `serve.mjs` and `index.html`. Zero dependencies, no build step, and the server
  binds loopback only.
- **Ring input in the sketch ABI.** Optional exports a sketch may implement:
  `on_rotate(int32 steps)` (signed, 96 steps per turn, pre-unwrapped so a handler
  never sees the 0/360 seam), `on_tap()`, `on_hold()`. Delivered as exports
  rather than imports on purpose — a new import would break every sketch on the
  device until the firmware registered it. `on_swipe(dx, dy)` is reserved and
  deliberately not synthesised. `PLAYER_EXPORT` added to help declare them.
- `player_circle` declared in `platform/wasm/player_api.h`. The engine already
  registered it, but the header a sketch includes never exposed it.
- `sketches/blank/` — the blank sketch project: `setup` and `draw` that paint
  nothing.
- `web-preview` and `web-test` Make targets, plus a generic
  `sketches/%/sketch.wasm` rule, so the browser loop needs no J-Link and no ELF.
- KDP stream cross-task lock (`src/kdp_lock.c`): serialises the shared
  transport/arena state between the display producer task and the BLE notify
  consumer task. Firmware used a pre-pilot scheduler critical section; host tests use a
  pthread mutex (`KDP_LOCK_PTHREAD`). Fixes torn KDP chunks when rendering and
  BLE dispatch run on separate tasks.
- Threaded KDP race test (`test_kdp_race`): producer/consumer threads hammer
  the stream under the pthread lock and byte-verify every emitted chunk
  (frame_seq monotonicity, header consistency, payload equality, bounds).
- Audio player mono support: `audio_player_prepare_stereo()` upmixes mono MP3
  to interleaved stereo so the codec backend frame count always matches the
  sample layout (previously a mono file wrote `n` mono samples but reported
  `n` stereo frames, reading uninitialized stack memory at half rate).
- `test_audio_player` host test: pure upmix checks plus end-to-end decode→write
  against embedded mono/stereo MP3 bytes with a mock codec backend and FatFs
  stubs (`tests/host/stubs/ff.h` etc.).
- KIN Sync desktop companion spec v0.4 (`docs/DESKTOP_APP_SPEC.md`): SQLite
  library, filesystem layout, playlist format, ID3 write-back, device
  enumeration, first-run flow, concurrency model, acceptance criteria.
- Desktop companion P2 backlog section in `docs/ROADMAP.md` (gapless, lyrics,
  audiobook bookmarks, desktop EQ presets, duplicate detection, sleep timer,
  scrobble export, library backup, crossfade) so the spec's P2 pointer is
  truthful.
- On-device KDP media path: baked 5×7 glyph store (`src/kin_font.c`), RGB565 /
  RGB565A image decode with per-pixel alpha (`src/kdp_images.c`), and a
  RES_DECLARE → RES_CHUNK → RES_COMMIT resource sender with a deterministic LOD
  policy (`src/kdp_resource_sender.c`). TEXT and BLIT now rasterise on the panel
  *and* mirror (`display_service_text/blit`), closing the KDP.md §7 item-4 gap;
  the resource manager streams one op per frame behind live display frames.
- Host tests for the device-media wave: `test_kin_font` (golden glyph pixels),
  `test_blit_decode` (opaque/alpha/scale/clip + image store), and
  `test_kdp_resource_sender` (wire sequencing, pacing, CRC-32, LOD escalation).
- `resource_register` WASM host import (`src/wasm_engine.c`, `platform/wasm/
  player_api.h`): sketches can declare multi-LOD RGB565 resources with guest
  payload pointers; the host validates the WASM addresses, copies payloads into
  a static arena (safe across hot reload), registers the chain with the
  resource manager, and seeds the on-device image store so `blit()` draws on
  the panel. The starter sketch (`sketches/starter/sketch.c`) now registers a
  16×16 → 32×32 two-LOD logo and draws it, demonstrating the full
  DECLARE → CHUNK → COMMIT → LOD-escalate flow to a connected client.
- Client-side resource rendering: the (since deleted) iOS mirror client
  (`KDPResources.swift`, `KDPCanvas.swift`) and `desktop/kin_mirror.c` accumulated RES_DECLARE /
  RES_CHUNK / RES_COMMIT / RES_EVICT, verify the IEEE CRC-32 renderability
  barrier (`KDPCRC32`, `crc32_ieee` — same algorithm as the device's
  `kdp_resource_sender_crc32`), and draw BLIT of a committed RGB565/RGB565A
  resource. A BLIT of an unavailable resource still draws nothing, matching the
  device rule. Desktop mirror also fixes the RGB565A alpha-plane offset and
  splits pool blocks so multiple LODs can stay resident during escalation.
- `test_kin_mirror_resource` host test: end-to-end resource accumulation,
  CRC-gated COMMIT, and BLIT rendering through the desktop mirror TU.
  `test_kin_mirror_resource.c` exercises the frozen wire layout.

### Changed

- **KDP v2 wire (lockstep)**: `src/kdp_protocol.h` version 2 — 6-byte chunk
  header (version/frame_seq/chunk_index/chunk_count/flags/reserved), END_FRAME
  carries a CRC-16/ARC integrity marker, new core ops TRIANGLE,
  GRADIENT_LINEAR, GRADIENT_RADIAL, BLEND_MODE, TRANSFORM (3×3 16.16 fixed),
  TRANSFORM_RESET; retained v1 draw ops unchanged. Transport/stream add
  checkpoint/recovery: periodic CHECKPOINT every 30 frames, immediate on
  connect, RESYNC answers to client requests, 8-frame replay depth
  (`KDP_CHECKPOINT_DEPTH`). New `src/kdp_uplink.{c,h}` decodes the uplink
  (ENC_STATE absolute encoder state-sync, BTN_EVENT sequenced button events,
  RESYNC_REQUEST). Contract: `docs/KDP.md`.
- **Gyrfalcon graphics stack (layers 0–2)**: `src/gyrfalcon_core/raster/prim`
  — 16.16 fixed-point core, span software rasterisers (rect, rounded rect,
  circle, line, triangle, linear/radial gradient, glyph blit, RGB565A blit),
  and the KDP-v2-mirroring primitive op surface with `gfx_state_t`
  (clip/blend/transform), static arenas, no malloc. Host-tested and proven
  pixel-identical against the KDP v2 golden corpus. Contract:
  `docs/GYRFALCON.md`; replaces NemaGFX once parity is proven (P4 gate).
- **Desktop KDP client**: `desktop/kdp_decoder.{c,h}` (freestanding wire
  walk), `desktop/kdp_client.{c,h}` (mirror runtime: reassembly,
  checkpoint/resync, retained resources, fixed-point Gyrfalcon-mapped
  rasteriser, uplink), raylib Mirror tab with round mask + virtual
  encoder/button, `desktop/kin_replay.c` headless PPM renderer. The original
  version-suffixed filenames were renamed; the wire behaviour is unchanged.
- **KDP conformance inputs + parity gate**: `tests/vectors/kdp_v4_*.hex`
  (from the pin), `tests/fixtures/kdp_v4/golden/` (10 committed PPMs; the
  binary fixture corpus and its generator have since been retired),
  `tools/kdp_parity.py` (pixel-parity runner),
  `test_gyrfalcon_core/raster/prim`, `test_kdp_client_resource`.
- v1-era wire tests ported to the newer wire (`test_kdp_transport`,
  `test_kdp_race`, `test_kdp_encoder` — full opcode walk, checkpoint
  validation); `test_kin_mirror_resource` retired with the v1 API and the
  fixture test retired with its corpus.
- **Gyrfalcon on-device render path (P2 A/B swap)**: `AP510_RENDERER_GYRFALCON`
  build flag (default OFF = current NemaGFX behaviour) switches
  `display_service` onto the Gyrfalcon rasteriser. New
  `src/gyrfalcon_compositor.{c,h}` (layer 3): frame assembly + inscribed-circle
  round mask (compositor rule of GYRFALCON.md §3 / KDP.md §3.2 note 6),
  host-tested pixel-identical to the golden corpus. New WASM host imports
  `fill_rounded_rect`, `line`, `triangle`, `linear_gradient`, `radial_gradient`,
  `clip`, `clip_reset`, `blend_mode`, `transform`, `transform_reset` — routed
  to Gyrfalcon when active, encoded-to-wire-only on the NemaGFX path (never
  fail the sketch). Boot log prints `NemaGFX` / `Gyrfalcon-software`
  truthfully.
- **KDP v2 live uplink (firmware)**: new GATT write characteristic `…1004`
  (WRITE + WRITE_NO_RSP, encrypted) drives `kdp_uplink` decode — ENC_STATE
  (write-without-response, encoder authority in `kin_input`), BTN_EVENT
  (write-with-response, same press semantics as the physical ring),
  RESYNC_REQUEST → `kdp_stream_request_resync()`. Device emits INPUT_DESC
  (0xC0) on connect + INPUT_STATE (0xC1) every frame (encoder position,
  pressed mask, last applied button seq) so mirror input and panel cannot
  desync.
- **KDP v2 live mirror path (desktop)**: `desktop/kin_live.{c,h}` parses the
  6-byte v2 chunk header (drops bad chunks cleanly), flushes the client's
  pending uplink (encoder state, unacked buttons, resync) over the socket;
  `tools/kdp_ble_bridge.py` discovers `…1004`, writes ENC_STATE/BTN_EVENT with
  the correct ATT write mode per opcode, degrades to downlink-only without a
  device. Fixture-fed live path renders byte-identical to `kin_replay`.
- `app_runtime.c`: rendering moved off the BLE task onto a dedicated
  `display_task` (prio 5) driven by a pre-pilot scheduler frame timer; `ble_task` (prio 4)
  now only dispatches Cordio and drains KDP. Audio draining runs on the
  `audio_task` (prio 6), which now calls `audio_player_task()`. USB task
  demoted to prio 2.
- `audio_player.c`: decode→write path always produces interleaved stereo
  (`audio_player_prepare_stereo`) before the F32 conversion, volume ramp, and
  codec write; frame count passed to `write()` is now the true stereo frame
  count.
- AGENTS.md and docs/STATUS.md refreshed with live CM4 RE progress: 1737
  functions, 685 custom-named, ~1036 `FUN_*` placeholders, 61 tags; noted the
  live Ghidra project location (sibling dir) vs the stale repo snapshot.
- `wasm_engine.c` text/blit host imports route through `display_service_text`
  / `display_service_blit` instead of encoding only, so sketches render on the
  panel and the mirror identically.

### Fixed

- KDP mirror corruption on the split display/BLE task design: transport state
  (frame pointer, offset, chunk_index, active, frame_seq) and arena
  `in_flight` flags are now read/written under one lock.
- Mono MP3 playback wrote uninitialized stack memory and played at half rate;
  now upmixed to stereo and correctly framed.
- `test_kdp_race` flake (~7.5% false positive): the frame_seq monotonic check
  misread legitimate >127 forward jumps of the drop-stale transport as
  regressions. Removed the invalid ±127 window check; the byte-level checks
  (chunk_count, index order, payload equality, bounds, final flag) remain the
  lock-correctness proof. 30/30 hammered runs now pass.
- SWO bring-up on the EVB: `swo_debug_enable()` now powers OTP *before* Crypto
  (the DCU SWO enable fails otherwise, matching `am_bsp_itm_printf_enable()`),
  routes the SWO pin with an explicit FNCSEL=5 pincfg (the SDK's
  `g_AM_BSP_GPIO_ITM_SWO` compiled to a zeroed BSS struct because
  `AM_HAL_PIN_28_SWO` is defined 0 in `am_hal_pin.h`), and unlocks the
  CoreSight TPIU before `am_hal_itm_enable()` so the ACPR baud scaler is
  writable. `ble_task` re-runs the enable after BLE/radio bring-up, which can
  drop the debug power domain. Boot diagnostics (`swo_debug_diag_*`) expose
  the failing step/status for probe-side bring-up debugging.
- **Critical boot hang fixed**: `printf()` now uses a bounded ITM print
  callback (`swo_debug_itm_print`) instead of the HAL's `am_hal_itm_print()`,
  which busy-waits forever in `am_hal_itm_stimulus_reg_byte_write()` when the
  trace output is not flowing — the app previously hung at the very first
  printf and never reached the scheduler. The app now boots and runs at 30 fps
  (verified on the EVB: `g_frame_count` advancing). A strong `_write()`
  retarget also routes newlib printf paths to ITM.
- `swo_debug_enable()` now holds `DEMCR.TRCENA` on (the low-power init path
  clears it, which silently stops the ITM→TPIU trace) and ungates the ETM
  trace clock (`CLKGEN_MISC_ETMTRACECLKCLKGATEEN`) that
  `am_hal_pwrctrl_low_power_init()` enables for low power.
- `hil_swo_test.py` now resets the board before launching the SWO viewer so
  the whole boot (including the app's SWO enable and success markers) runs
  under the viewer instead of missing the boot-time output.
- **BLE bring-up fixed on hardware**: `ns_malloc`/`ns_free` in
  `ports/cordio/nsx_ble_compat.h` now map to `pvPortMalloc`/`vPortFree`
  (legacy scheduler heap) instead of newlib `malloc`/`free`. On this bare-metal
  target `_sbrk` is unconfigured, so `malloc` returned NULL and every
  `ns_ble_create_characteristic()` failed (BLE init stopped at the first
  characteristic with status 1). With the legacy-scheduler heap mapping, BLE init
  succeeds and the device advertises (`s_advertising=1`, all 10 HIL
  heartbeats sent) — verified on the EVB via the probe.
  > **Historical — closed 2026-12-07 (`1d5639f`).**
  > `ports/cordio/nsx_ble_compat.h` and the Cordio transport that used it were
  > deleted in `1d5639f`. The bring-up result above is kept as the record of
  > that earlier work, not as current status; `docs/BLUETOOTH.md` is the live
  > host summary.
- BLE init diagnostics (`ap510_ble_diag_stage/status`): probe-readable stage
  + status of the failing `ap510_ble_init()` step when SWO is unavailable.

## 2026-08-13

### Added

- **ARACHNID debug framework** (`3b43563`, `24bceaa`, `80bafeb`, `0fe011e`,
  `bc32b3b`, `477b998`): unified BLE + RTT + J-Link console direction — probe
  and device logs correlated from one console (`make arachnid`).
- **Project-local pi orchestrator harness** (`.pi/`, `a314d05`, `32b3443`):
  tracked agent definitions and orchestrator extensions.
- LSP tooling for agents: clangd diagnostics + auto-LSP on C edits
  (`75833ca`) and host-tests compile DB export.

### Changed

- **miniBLE migration direction**: miniBLE replaces Cordio as the BLE runtime
  host; the register-level RPMsg HCI transport in `radio_mini.c` is flagged the
  highest risk and needs hardware validation before the swap.
- Lint cleanup: `format-check` and `python-lint` green (`d957fc3`).

### Fixed

- **BLE connection-stale watchdog** (`bba270b`, `fbde13d`): the "~25 second"
  mirror death was our own watchdog; it now recovers the half-open connection.
  Advertising-verify watchdog re-arms after healthy teardown (`1243b9e`).
- Advertising re-armed when it stops, not only after a disconnect (`3f0e54a`);
  deaf controller detected by evidence (`9ec776b`).
- Notify period restored to 10 ms (`f43cdee`) — 4 ms wedges the controller,
  measured on hardware.
- **KDP drain-blockage fix** (`6aa3e54`): a frame nobody is draining is a
  blockage, not an in-flight frame; undeliverable checkpoints are abandoned
  after `KDP_STREAM_DRAIN_STALL_FRAMES` (30) so live frames and history
  recording resume.
- Mirror-freeze fixes: sequence disagreement (`c44594e`), wrap-aware stale
  gate at `frame_seq` 255 (`234bf4a`), checkpoint re-arm loop (`c502327`),
  checkpoint priority (`bb15975`), and one encoder resolution for both ends
  (`6f9efee`).

---

## Older history (pre-2026-08)

### Added

- heliaAOT ahead-of-time model compilation: `models/audio_cmd_int8.tflite`
  (tiny int8 audio-feature classifier fixture) compiles to deterministic
  static C in `modules/audio_cmd_aot/` via `make model-aot` — no
  interpreter, no runtime model payload, static arenas only. The generated
  module links the vendored ns-cmsis-nn kernels (`nsx::cmsis_nn`) and runs
  its compiler-embedded golden-data test case at boot and in the sanitized
  host suite (`test_audio_cmd_aot`, incl. a two-run determinism check).
- `lock-check` quality gate: verifies `requirements-dev.txt` still matches
  a fresh pip-compile resolve of `requirements-dev.in`.

### Changed

- CMSIS-NN default groups now include `fullyconnected`, `softmax`, and
  `nnsupport` (heliaAOT model kernels) alongside `activation`.
- `update-python-lock` refreshes unpinned transitive dependencies
  (`--upgrade`); refreshed the lock (colorlog, filelock, python-discovery,
  virtualenv).
- Ruff lint/format scope now covers `models/`.
- Pre-commit hooks exclude the generated `modules/audio_cmd_aot/` from
  whitespace fixups so it stays byte-identical to heliaAOT output.

### Fixed

- Pre-commit gate: `lock-check` hook referenced a missing Makefile target;
  implemented the target so the hook passes.
- detect-secrets false positive on the BLE 128-bit service UUID base
  (marked with an allowlist pragma).

### Added

- Host C and Python unit tests plus a hardware-in-the-loop SWO smoke target.
- CI checks for formatting, static analysis, clean firmware builds, tests, and
  memory budgets.
- Root CMake Debug and Release presets with compile-command export.
- J-Link GDB server workflow and verified host-tool version manifest.
- BSD-3-Clause project license and contribution guidance.
- Apple Silicon bootstrap, software-only dev container, and checked-in editor
  tasks/debug configuration.
- Hash-locked developer tools, Ruff, clang-tidy, pre-commit hooks, sanitized
  CTest tests, coverage reporting, static stack-frame checks, and SPDX SBOMs.
- Tests for developer-tool discovery, memory parsing, stack records, versions,
  and SWO heartbeat recognition.
- Task-focused getting-started, architecture, toolchain, hardware, debugging,
  troubleshooting, support, and security documentation.
- GitHub issue forms, pull-request checklist, repository attributes, and a
  capability/limitations matrix for new users.
- Complete no-RTOS Bluetooth LE peripheral integration: Cordio host and SMP,
  cooperative WSF scheduler/timers, OpenAMP/RPMsg Apollo510L transport, custom
  GATT service, notifications, encrypted commands, LE Secure Connections, and
  persistent bonding with PUF-seeded identity keys and atomic dual-slot MRAM
  snapshots.
- Reproducible pinned BLE dependency synchronization and an explicit signed
  CM4 controller validation/provisioning tool with host-side tests and bond
  journal preservation across overlapping staging-sector erases.
- Sanitized host tests for the cooperative WSF scheduler/timers and a pinned,
  cross-platform BLE GATT hardware test covering discovery, pairing,
  notifications, and encrypted command read/write.

### Changed

- **`ghidra/` is no longer tracked.** The Ghidra project database is analysis
  state, not source, and it had been producing modified/deleted noise in every
  `git status` for months. Removed from the index with `--cached` (the files
  remain on disk) and added to `.gitignore`. History still holds the earlier
  versions.
- Removed 449 stale conflict-copy duplicates (`name 2.ext` and friends) that had
  accumulated across `third_party/`, `src/`, `ghidra/`, `docs/`, `tools/`,
  `cmake/` and `tests/`. Only files with a canonical sibling were removed, and
  only when byte-identical to it or provably older and a subset of it; anything
  newer than its sibling was kept and reported. Nothing tracked was touched.

- Corrected the C-runtime stack configuration from 4096 words to 1024 words
  (4 KiB).
- Flashing now verifies target identity, vector-table validity, partition
  bounds, supported DFP selection, and full readback before execution.
- Flashing now pins the Lite FLM by SHA-256 and validated layout, refuses
  ambiguous probe selection, cleans stale application sectors, verifies the
  complete application partition, and leaves failed partial images halted.
- Probe selection now carries through flashing, SWO viewing, and hardware
  smoke tests.
- Core initialization errors now stop with a diagnostic instead of being
  ignored.
- Software setup no longer requires hardware tooling. A separate hardware
  doctor validates Commander, SWO, the cross-debugger, GDB server, and DFP.
- NSX synchronization/configuration/builds are frozen by default; dependency
  updates require the explicit `make update-lock` workflow.
- CI pins third-party actions and the Arm archive checksum, rejects lock drift,
  builds Debug and Release presets, and publishes coverage and an SBOM.
- Reorganized the root README as a concise project front door with detailed
  workflows moved into focused guides.
- Application linking and flashing now stop at `0x00530000`, protecting BLE
  OTA staging, controller metadata, and the installed controller image.

### Fixed

- **Browser host audit: eight defects fixed, plus the stall guard the input seam
  actually needed.** Releasing the pointer outside the ring element used to wedge
  input permanently — `pointerDown` early-returns while pressed and only the
  element saw `pointerup` — so the host now captures the pointer and also
  listens for `pointerup`/`pointercancel` on `window`, with a 10 s stuck-press
  timeout as defence in depth. `unwrapDelta` folded before testing, so its
  ambiguity check could only ever fire at exactly +/-48 steps: a raw difference
  beyond half a turn still returned a sign-inverted short-arc value (`rawDelta`
  60 -> -36), and dropping every delta beyond half a turn is not the fix either,
  because a seam crossing arrives as exactly that (95 -> 0 has raw difference
  -95 and folds to the +1 the seam test expects). The fold is now documented as
  the physical interpretation — at the pointer's sampling rate a fingertip
  cannot turn 180 degrees between two samples, so beyond half a turn can only be
  the seam crossing — and a new `STALL_GAP_MS` guard re-anchors and emits nothing
  when a sample arrives after a gap long enough for real half-turn motion to be
  plausible, which is the one case where the fold could name a wrong direction.
  Rotation now requires the sample to fall inside the electrode annulus
  (`RING_INNER_R`..`RING_OUTER_R`), so a drag through the centre no longer emits
  a spurious +/-44-step jump out of the atan2 singularity. A second pointer can
  no longer fold into or end an in-flight press. `raster.circle` clamps the
  radius and pre-clips rows, so one huge radius no longer hangs the tab.
  The event queue evicts the oldest *rotate* under pressure, so a rotation burst
  can no longer push out a pending hold or tap. `serve.mjs` tests containment
  with `path.relative` instead of a string prefix and re-checks symlinks through
  `realpath`, returns a quiet 400 on a malformed escape, and no longer discloses
  exception text in a 500. A trapping `draw` reports through `onError` and the
  loop stops after ten consecutive failures instead of spinning at 30 Hz
  forever. The README no longer claims the host sits above Gyrfalcon or that
  LeafOS is built on it — it implements this repo's own `player` ABI and shares
  the concept only. Hysteresis, deadband and gesture meaning are deliberately
  untouched: that is the UX designer's call.

- **Device-path audit: six defects fixed, three of them with tests that fail
  against the old code.** `display_service_circle` took an unclamped guest
  `radius`: past ~46340 the squared compare was signed-overflow UB, and the
  software-fallback loop is O(radius^2), so `player_circle(x, y, 50000, c)`
  starved every task below the UI. The radius is now clamped to the panel
  diagonal (480) *before* the KDP mirror is emitted, so panel and mirror agree,
  and the squared compares are 64-bit. `display_service_fill_rect` summed
  `x + width` in `int32_t`, which wraps for guest values and dropped the rect
  locally while the mirror had already emitted it; now 64-bit and saturated.
  `kdp_transport_next_chunk` derived the header's `chunk_count` from
  `payload_capacity` but clamped payloads to `out_capacity - HEADER`, so an
  undersized buffer made a frame take more chunks than the header claimed and
  `chunk_index` ran past `chunk_count` toward `0xFF`; it now refuses to emit
  rather than lying, with the frozen v1 wire format unchanged. The `player_*`
  entry points truncated guest `int32` to the wire type, so `(int16_t)70000`
  wrapped and panel and mirror rasterised different values — `wasm_engine` now
  saturates at that boundary (`saturate_i16/u16/u8`). `kdp_encoder_reserve`
  dereferenced unconditionally where `kdp_encode_extension` NULL-checked, so
  every encode path was one NULL away from a fault. `library_manager` copied
  48-byte text fields by struct assignment with no NUL enforcement, so a
  full-width producer made later `%s`/`strcmp` over-read past the array.
  `native_mailbox.h` now states the single-producer requirement explicitly: at
  most one ISR may call `push_from_isr`, and a second producer needs a new
  protocol, not another call site. Verified clean: the sandbox address
  validator, KDP bounds, arena lifetime, and the WAMR rollback path. Note
  `display_service.c` and `wasm_engine.c` need the NemaGFX/Ambiq headers to
  build, so those two fixes are arithmetic-only and read-verified; everything
  else passes the sanitised host suite (8/8, ASan+UBSan).

- NeuralSPOT-X version validation now handles pipx-generated shebangs that pass
  interpreter flags, including the Ubuntu CI installation layout.
