# Consolidation 2026-11-09 — the two template lines, one tree

The KIN-v2 template line (`61d9114`, preserved at
`refs/preserve/kinv2/gyrfalcon-raster-merge`) is merged into this line. 2000
paths auto-merged; 29 conflicted; every one is resolved below with the side that
won and why. Nothing is deleted in this pass — superseded files are marked here
and removed by the item named against them.

> **Historical record, 2026-11-09; closure dated 2026-12-07.** Everything
below is kept as the state of that merge, not as current status. The Cordio
compatibility shims named below (`ports/cordio/ap510_ble_compat.c` and
`ports/cordio/nsx_ble_compat.h`) were deleted in `1d5639f` (2026-12-07); the
five `patches/ble/neuralspot-ap510l-*.patch` files were removed in its deferred
follow-up on the same date after `git grep` found no live reference.
`ports/cordio/{wsf_os.c,wsf_timer.c}` remain as host-test-only sources. Inline
notes below close each affected mention; the live BLE host is described in
`docs/BLUETOOTH.md`.

- Branch: `merge/kinv2-consolidation-2026-11-09` (main is untouched).
- Gate: `cmake -S tests/host -B build/host-tests -G Ninja && cmake --build
  build/host-tests && ctest --test-dir build/host-tests` → **59/59 passed** from
  a clean configure. The firmware image also configures and links:
  `cmake --preset gcc-debug && cmake --build build/gcc-debug` →
  `ap510dl_template.bin`, 236,468 B text (242,460 before the console swap
  below), `tools/check_symbols.py` OK, `tools/check_memory.py` OK (MRAM 11.9%,
  shared SRAM 82.4%), `tools/check_stack_usage.py` OK (largest frame 264 B).
- `git diff --diff-filter=D --name-only HEAD` (staged vs A) is empty: no file,
  directory or ref was deleted. Against the KIN-v2 parent the set is two Ghidra
  paths this line had already removed before the merge started — both directions
  pasted under "The deletion set against each parent" below.

## Review pass (same day, second run)

The merge was reviewed rather than redone: `git merge-tree HEAD 61d9114d`
reproduces the conflict set independently (29 paths, 27 text + 2 binary PPM — the
earlier "23" counted only the 23 files this line had to restore after git applied
theirs' deletions), every restored file was compared against A blob-for-blob
(23/23 identical), and each resolution was checked against the policy. One was
wrong and is fixed here; the rest hold.

**Fixed — the console.** The staged `src/main.c` was A's whole file, so the live
console was ITM/SWO via `nsx_itm_printf_enable()`, not SEGGER RTT. The policy
says RTT wins. It is now RTT:

- `src/main.c:229` calls `debug_init()` before `nsx_core_init()`; the two
  `nsx_itm_printf_enable()` calls are gone. Both register the *same* global
  formatter callback (`am_util_stdio_printf_init`), so the last call wins:
  `debug_init()` installs `debug_stdio_callback` -> `SEGGER_RTT_Write(0, ...)`
  (`src/debug.c`), while `nsx_itm_printf_enable()` installed `am_hal_itm_print`
  (`modules/nsx-ambiq-sdk/modules/nsx-core/src/nsx_core_portable.c:58` ->
  `nsx_system_platform.c:110`).
- `CMakeLists.txt:251-252` adds `src/debug.c` + `src/segger_rtt.c`.
- `src/stdio_itm.c` stays in the target and in the tree. It is the `printf()`
  **override**, not a transport (`src/stdio_itm.c:12` calls
  `am_util_stdio_vprintf` and names no backend), and this link wraps newlib's
  `_write_r` with an inert stub (`-Wl,--wrap=_write_r` in the board flags;
  `modules/nsx-ambiq-sdk/modules/nsx-core/src/nsx_retarget.c:25`), so dropping
  the override would compile cleanly and boot **silent** — the exact failure a
  green build hides. Proof the ITM transport is gone: `arm-none-eabi-nm
  build/gcc-debug/ap510dl_template | grep -c am_hal_itm_print` → 0, while
  `SEGGER_RTT_Init`, `SEGGER_RTT_Write`, `debug_init` and `s_rtt_cb`
  (0x200023d0, SRAM) are all in the image.

No other resolution changed.

## The two decisions that decided most of the conflicts

**The wire.** The frame is `header(6) op* END_FRAME(u16 crc16)` and the CRC is
**CRC-16/CCITT-FALSE** over every payload byte after the six-byte header. That is
not a preference; it is computed:

- `kin-engines` (`gyrfalcon/ops/ops.json`, `wire.encoding.crc16`) states
  CCITT-FALSE, poly 0x1021, init 0xFFFF, known answer `CRC16("123456789") ==
  0x29B1`.
- `tests/vectors/kdp_v4_core.hex` (a verbatim copy of the kin-engines vector at
  v0.5.0) ends `... 00 0b 14`: END_FRAME with CRC `0x140B`. Computed over the 84
  payload bytes `[6:-3]` of that vector (header and END_FRAME+crc excluded):
  CCITT-FALSE **0x140B** (match), CRC-16/ARC **0x1930**
  (no match). Over the whole buffer including the header: neither matches, which
  is what fixes the CRC boundary at the six-byte header.
- The KIN-v2 line's `src/kdp_protocol.h`, `src/kdp_encoder.c`,
  `src/kdp_stream.c`, `desktop/kdp_decoder.c` and the retired v2 fixture
  generator all used **CRC-16/ARC** (reflected 0xA001, init 0,
  check 0xBB3D). That is a wire defect on that line, not a variant: those two CRC
  routines cannot both be the END_FRAME marker. A's side is the conformant one,
  so the CRC is resolved to A everywhere it appears.

**One six-byte header, not two.** `docs/KDP.md` §3.1 (the KIN-v2 line's own
spec, and the authority the contract names for the frozen opcode table) defines
one six-byte header per chunk: version, frame_seq, chunk_index, chunk_count,
flags, reserved. The encoder owns that header — that is what makes the CRC
boundary decidable and what the vector pins byte-for-byte — and the transport
rewrites `chunk_index`/`chunk_count`/`flags` per chunk as it slices. So
`kdp_stream_end_frame()` submits the ops **after** the encoded header
(`src/kdp_stream.c`, the `payload`/`full_length` pair), and the transport writes
the header once. A's 4-byte transport header is gone; B's 6-byte one is the wire.

## The 29 conflicted paths

| Path | Winner | Why |
|---|---|---|
| `.gitignore` | **union** | Additive on both sides (A: `ghidra/` untracked rule; B: `desktop/build/`, `.opencode/`, `opencode.json`, `*.wasm`, `/.mcp.json`). No pattern on either side contradicts the other, and dropping either would resurrect the noise it was added to stop. |
| `.pi/APPEND_SYSTEM.md` | **A** | Two *session deltas* cannot both be appended (duplicate headings, contradictory rules). A's describes this repository correctly — the platform that consumes `kin-engines`, `leafos` and `WEBSITE` — and its orchestration rules live in `KIN-AGENTS/docs/ORCHESTRATOR.md`. B's version repeats those rules and still states "agents never `git commit`", which the owner has since overridden. B's Ghidra/CM4-RE rules belong to the RE project, not this template. |
| `.pi/settings.json` | **union** | Harness wiring, not code: A's `KIN-AGENTS` package path plus B's two npm packages (`pi-subagents`, `pi-web-access`). Nothing to arbitrate. |
| `AGENTS.md` | **A + B's RTT tools** | A's J-Link section derives the tool set from the `Makefile` with an `awk` one-liner instead of listing it from memory, and names `JLinkSWOViewerCLExe`. B's version is the only one that names the PyLink RTT tools (`tools/rtt_log.py`, `tools/hil_test.py`) that SEGGER RTT brings, and RTT is the decided console — so the tool list is the union inside A's structure. |
| `CHANGELOG.md` | **union** | Both sides are history of two real lines. A's Unreleased entries keep the 2026-11 section; B's entries and its `## 2026-08-13` / `## Older history` sections follow, and the base's tail (which B's block ends by re-opening `### Added`) closes the file. A consolidation entry at the top of `## Unreleased` points here. |
| `CMakeLists.txt` | **A** | The two firmware builds are the same image expressed against two different worlds: A resolves everything through the NSX module registry (`nsx.yml`/`nsx.lock`, `modules/nsx-ambiq-sdk`, `boards/apollo510dL_evb`, `nsx::*` targets); B hand-rolls `vendor/ambiq-sdk-5.2.0` and defines its own `ap510::*` targets. Half of each does not configure at all (the merged file referenced `ap510::freertos` inside A's target set), and the contract's gate cannot prove a firmware configure. A's file is kept whole *and proven*: `cmake --preset gcc-debug` configures and links. Two of B's sources come with it because the console is B's (`src/debug.c` + `src/segger_rtt.c`, `CMakeLists.txt:251-252`). What B's firmware wiring wants — miniBLE transport target, `AP510_RENDERER_GYRFALCON`, `size-ble` — is **deferred**, not deleted; see "Deliberately left open" (1). |
| `Makefile` | **A** | `ci:` *is* the gate definition here (`check-versions check-dev-tools lock-check lint test build symbols size stack-usage`), and A's is the same list this line's `APPEND_SYSTEM.md` documents. B's `ci:` depends on `preflight`/`size-ble`, which pull B's build targets. A's `distclean` + `web-preview`/`web-test` targets are kept with it; `platform/web/` is still in the tree. |
| `docs/ARCHITECTURE.md` | **A + B's layer lines** | The layer diagram takes both sides (A's storage/NSX lines and B's miniBLE/USB lines are both true in the merged tree); the startup sequence takes A's, because A's is what `src/main.c` does. Two paragraphs state the decided console and runtime and how far the code has got, and the console paragraph was corrected in the review pass: RTT is live (`src/main.c:229`), `nsx_itm_printf_enable()` is not called anywhere in `src/` and is not in the image, and `src/stdio_itm.c` is recorded as the printf shim rather than as the ITM console. The source table is the union, with the superseded files marked in-line. |
| `docs/KDP.md` | **A (kept)** | Deleted on the KIN-v2 side, modified here. The v2-era live contract it arrived alongside has since been retired with the last v2-named client and fixtures; this document is now the live KDP contract, with the generated pin table as the authority for exact numbers. |
| `nsx.lock`, `nsx.yml` | **A (kept)** | Same modify/delete shape: the KIN-v2 line dropped the NSX registry entirely, this line bumped it. Since A's `CMakeLists.txt` is the build system that won, the registry it pins is the one that stays. B's `vendor/` tree arrives in the same merge and is unused by A's build — the two dependency worlds coexist without either being deleted. |
| `platform/wasm/player_api.h` | **union, and recorded as undecided against leafOS** | Both sides declare imports the merged `src/wasm_engine.c` registers: B publishes `blit` (`"(iiiiii)"` — exactly the signature A's own comment said the engine registers) and `resource_register`; A adds `PLAYER_EXPORT` plus the ring-input *exports* (`on_rotate`/`on_tap`/`on_hold`, `on_swipe` reserved). A's "text and blit are deliberately not declared" paragraph is narrowed to `text` (still undeclared, its guest-offset form is unsettled). **Neither side matches leafOS's bridge**: `leafos/include/leafos/leafos_wasm.h` funnels all input through one export, `lk_wasm_event(int32_t type, int32_t a, int32_t b, int32_t c)`, over `LK_EV_*` codes, and has no per-gesture handler and no `player` import module at all. Which side is "the" sketch ABI is therefore **not decided here** — the union loses nothing and the leafOS port must collapse A's handlers onto `lk_wasm_event`. Also note the header's provenance: it says it is generated by `tools/genops/genops.py` from `ops/ops.json`, and **neither path exists in this repository** (the generator is `kin-engines/gyrfalcon/tools/genops/genops.py`, and kin-engines' `abi.consumer_copy` check was deliberately removed, so nothing verifies this copy). The merged file is a hand-edit of that mirror; see "Deliberately left open" (5). |
| `src/audio_service.c` | **A** | Pure addition on A's side: `mp3` and the built-in AIC3204/I2S0 output backend, and `audio_service_hardware_ready()` tightened to require the output backend to report the codec initialised *and* the ring running. B's side is the older readiness rule (`codec.init != NULL || legacy_codec.init != NULL`), which would call a half-bound path ready. The AUDIO port is A's by the decided architecture (`i2s_out` + `aic3204_i2c`). |
| `src/audio_service.h` | **A** (+ one restored typedef) | Same conflict, plus the union of the state struct (`mp3`, `output`, `output_ctx` alongside B's `legacy_codec`). The `mp3_backend_t` typedef was lost in the merge's alignment; it is restored from A verbatim. |
| `src/display_service.c` | **A** (both hunks) | A's clamps are 64-bit (`int64_t x_end`) and saturate at the panel, so `x + width` cannot wrap for a guest value and drop a rect the mirror already encoded; B's clamps `width` against `INT32_MAX - x`. Same for the circle radius (`int64_t radius_squared` vs a magic `46340` clamp). B's Gyrfalcon renderer paths (`#if defined(AP510_RENDERER_GYRFALCON)`) arrived by auto-merge above and below these hunks and are kept. |
| `src/kdp_encoder.c` | **A** | One hunk, and it is the wire: A writes `END_FRAME`'s CRC over the bytes *after* the six-byte header; B computes it over the whole buffer from offset 0. A's is the definition the vector encodes (see the computation above), and `kdp_crc16()` is A's out-of-line CCITT-FALSE implementation. B's frozen-op emitters (`triangle`, `gradients`, `blend_mode`, `transform`) merged in cleanly and are kept — the encoder can emit the six ops this line's rasteriser does not draw, as the frozen table requires. |
| `src/kdp_encoder.h` | **A** | Documentation of the above (A names CCITT-FALSE and the header/END_FRAME geometry). B's declarations of the extra emitters arrived by auto-merge and are kept. |
| `src/kdp_protocol.h` | **merged, per the two decisions** | A's frame-header macros stay (`KDP_FRAME_HEADER_SIZE`, `KDP_FRAME_HDR_VERSION`…`_RESERVED` — the contract's lock keeps them because they agree with `KDP.md`, and the vector indexes exactly these offsets). The frozen opcode table and its payload-length walk come from B's `src/kdp_protocol_table.inc` (generated from the kin-engines op table; it agrees with A's hand-written walk on every shared op and adds TRIANGLE 0x08, GRADIENT_LINEAR 0x09, GRADIENT_RADIAL 0x0A, BLEND_MODE 0x42, TRANSFORM 0x43, TRANSFORM_RESET 0x44, INPUT_DESC 0xC0, INPUT_STATE 0xC1) — so the six ops exist in the encoder and the decoders even where the rasteriser refuses them. A's `uint16_t kdp_crc16(...)` declaration replaces B's `static inline` ARC: one implementation, out of line, in `src/kdp_encoder.c`. B's `KDP_CHECKPOINT_DEPTH`/`KDP_CHECKPOINT_INTERVAL`, `kdp_gradient_stop_t` and the CHECKPOINT/RESYNC chunk flags are additive and are kept (the merged stream, display service and sketches use them). `KDP_CHUNK_HEADER_SIZE` is 6 with B's six-field struct. |
| `src/kdp_stream.c` | **B** (superset) | B's stream is a strict superset of A's 159-line one: the same public API plus the cross-task lock, the drain watchdog, the checkpoint scheduler and arena bookkeeping (584 lines vs 159, function-for-function). A's `end_frame` body is subsumed by B's `mark_arena_in_flight`/`end_frame` pair. One change: the submit now passes `payload + KDP_FRAME_HEADER_SIZE` and the corresponding length, so the wire has one header (see "One six-byte header"). |
| `src/main.c` | **A's structure, B's console — and this is the one entry path** | `main()` has exactly one live path, and it is A's: with `AP510_ENABLE_BLE` (default OFF) `ap510_ble_init()`; otherwise `storage_boot()`, `assets_boot()`, then `creative_runtime_start()` (`src/main.c:287`). `app_runtime_start()` — B's entry — was **not called from anywhere** in the merged tree (`src/app_runtime.c:867` defined it; no caller outside its own header/duplicate) and `src/app_runtime.c` was not in the firmware target, so the merge could not boot two runtimes. Both files have since been removed; the live entry is `creative_runtime_start()` (`src/main.c:287`). The console within that path is B's (review pass): `debug_init()` at `src/main.c:229` instead of `nsx_itm_printf_enable()`, because RTT wins the console and both calls only set the same formatter callback. B's CMSIS-DSP and heliaAOT boot smoke tests were not grafted into `main()`: their modules (`src/cmsis_dsp_smoke.c`, `src/audio_cmd_aot_smoke.c`, `modules/audio_cmd_aot`) are not in A's firmware target, and a call to a module that is not linked is a link failure the host gate cannot see. Recorded, not dropped — see "Deliberately left open" (2). |
| `src/wasm_engine.c` | **B** (all three hunks) | B's `player_text`/`player_blit` route through `display_service_text`/`display_service_blit`, which rasterise on the panel *and* record the same op to the KDP stream — the merged `display_service.c` is B's and provides exactly that. A's side encoded to the wire only, and its `player_text` signature (`uint32_t utf8_offset` + a manual `wasm_runtime_validate_app_addr`) contradicts the comment directly above it, which says WAMR has already translated and bounds-checked the pointer: B's `const char *text` matches the registered `"(iiiii*~)"`. B's Gyrfalcon op imports (round rect, line, triangle, gradients, clip, blend, transform) come with it. The guest-value saturation A applies at the ABI boundary was restored on the new route (`saturate_u8(font_id)`, `saturate_u16(resource_id)`, `saturate_u8(alpha)`) so the panel and the mirror cannot disagree. |
| `tests/fixtures/kdp_v4/golden/frames_basic_f1.ppm`, `…/frames_state_f2.ppm` | **B (kept)** | Git reported these as `rename/delete` from `ghidra/ap510l_cm4.rep/…/db.*.gbf`, which is a similarity artefact: the goldens are 172,815-byte P6 images, not Ghidra database blobs. This line deleted the `ghidra/` tree before the merge (it is untracked on purpose now — `.gitignore`), and the KIN-v2 line added the goldens. Keep the goldens; the merge records no deletion because `ghidra/` was already gone on this side. |
| `tests/host/CMakeLists.txt` | **union, with B's labelled registration** | Both suites are real and neither subsumes the other: A's platform tests (aic3204 registers, I2S ring, catalog mount, storage lfs/powercut/NAND geometry/eMMC, asset store) and B's (kin_input, id3, miniBLE, audio, gyrfalcon, kdp v2 fixtures/race/checkpoints/resources, mixtape, CDC, RTT, wasm ABI). B's `kin_host_test(name exe labels)` helper is kept because `tests/run_suite.sh` derives its C set from ctest labels and hard-fails on an unlabelled test — so A's ten tests are registered through the same helper with category labels rather than via bare `add_test`, which would have duplicated names B already registered. `test_audio_pipeline` gains `i2s_out.c` and `aic3204_i2c.c`: it links this line's `audio_service.c`, whose output backend calls them. `test_wsf_os`'s target definition was lost in the hunk alignment and is restored verbatim from A. |
| `tests/test_kdp_encoder.c` | **A** (all three hunks) | These are the conformance assertions: `buffer[KDP_FRAME_HDR_*]`, the six-byte header counted in `kdp_encoder_length()`, and the END_FRAME size. Taking B's side would delete the vector test's own subject. B's additional cases merged in around them and are kept. This file reproduces `tests/vectors/kdp_v4_core.hex` byte-for-byte and passes. |
| `tests/test_kdp_transport.c` | **A's semantics, B's offsets** | A's hunk carries the `chunk_count`/`chunk_index` invariant test (an undersized caller buffer is refused rather than clipped); that behaviour is in the merged `src/kdp_transport.c`, which keeps A's guard *and* B's never-write-past-the-buffer clamp. The header assertions are B's, at the six-byte offsets (`chunk[0] == KDP_VERSION`, index at 2, count at 3, flags at 4, reserved at 5). The two `kdp_transport_submit` calls that had lost B's `flags` argument were given `0U`. |
| `tests/test_radio_tool.py` | **B** | Formatting only: the same SHA-256, split across lines. No behavioural difference. |
| `tools/static_analysis.py` | **A** | A replaced "synthesize a fake compile command for any `src/*.c` missing from the database" with a declared manifest (`config/optional-sources.json`) plus a hard failure for both directions: a source in no target, and a manifest entry that names a file that does not exist. B's synthesis makes coverage true by construction and therefore proves nothing; A's makes a source in no target a red gate, which is the property this merge needs. B's helper functions stay in the file (unused) rather than being deleted. |
| `tools/sync_ble_deps.py` | **A (kept)** | Deleted on the KIN-v2 side, modified here. It is the Cordio dependency sync for the transport that is superseded — but superseded is not deleted, and the file is the only record of how those vendored pieces were assembled. |

## Also changed, outside the 29 (the merge made these necessary)

- `src/kdp_transport.c` — B's six-byte header (it had auto-merged to a 6-byte
  write on a 4-byte constant, which would have written two bytes into the
  payload) plus A's `chunk_count` guard.
- `src/kdp_stream.c` — the header strip described above.
- `desktop/kdp_decoder.c` — `kdp_decode_crc16()` is now CRC-16/CCITT-FALSE. Without
  this the mirror cannot agree with the device on any frame; it is the KIN-v2
  line's ARC that was wrong, not the decoder's structure.
- `tests/test_kdp_client_resource.c` — the test's own reference CRC and its
  known-answer self-check (`0xBB3D` → `0x29B1`), for the same reason.
- `tests/test_kdp_race.c`, `tests/test_kdp_resource_sender.c` — the expected
  payloads now exclude the encoder's six-byte header, which is what
  `kdp_stream_end_frame()` puts on the wire; the sizes, chunk counts and offsets
  follow from that.
- `src/aic3204.h` and `src/aic3204_i2c.h` — both defined `AIC3204_OK` /
  `AIC3204_ERR_*` / `aic3204_status_t` with identical members, so any TU that
  includes both (B's `test_audio_pipeline` does) failed to compile. Each copy is
  now guarded by `AP510_AIC3204_STATUS_T`; the enumerators are unchanged.
- `cmake/Bluetooth.cmake`, `cmake/NemaGFX.cmake`, `cmake/TinyUSB.cmake`,
  `cmake/WAMR.cmake` — auto-merged to B's versions, which link `ap510::*` targets
  that only B's `CMakeLists.txt` defines; with A's build system kept, the
  firmware configure failed on `ap510::freertos`. Restored to A's, except
  `WAMR.cmake`, which gains the `nsx-core` API include path because
  `platform/wasm/wamr/wamr_platform.c` is now B's and allocates the WAMR heap
  from the NSX arena (`nsx_mem.h`). Resolved through `modules/nsx-ambiq-sdk/`,
  not B's `vendor/` copy.
- `CMakeLists.txt` — the firmware target gains `src/kdp_lock.c`,
  `src/kdp_resource_sender.c`, `src/kdp_images.c`, `src/kin_font.c`: the merged
  `display_service.c`, `kdp_stream.c` and `wasm_engine.c` call them and the link
  is the proof.

## Kept and restored (the merge would have deleted these)

Git applies a deletion when only one side changed the file, so the merge staged
23 deletions of this line's files. All are restored byte-for-byte from this
line's tip, because the contract says nothing is deleted and the two locks say
`ports/cordio/*`, `src/ble_peripheral.c` and `src/stdio_itm.c` are superseded,
not removed:

`boards/apollo510dL_evb/{README.md,board.cmake,board.yaml,bsp.cmake,debug.cmake,memory.cmake,nsx-module.yaml,soc.cmake}`,
`patches/ble/neuralspot-ap510l-{baremetal,hci-diagnostics,v1p3-nvds}.patch`,
`ports/cordio/{ap510_ble_compat.c,nsx_ble_compat.h,wsf_os.c,wsf_timer.c}`,
`src/{ble_peripheral.c,ble_peripheral.h,creative_runtime.c,creative_runtime.h,stdio_itm.c}`,
`tests/{test_wsf_os.c,test_wsf_timer.c}`, `tools/hil_swo_test.py`.

**Closed 2026-12-07:** this list is the 2026-11-09 restore record, not the
present tree. The two shims in it were deleted by `1d5639f`, and all five
`patches/ble/neuralspot-ap510l-*.patch` files were removed in that commit's
deferred follow-up. Only `ports/cordio/{wsf_os.c,wsf_timer.c}` from these rows
survive, as host tests.

## The deletion set against each parent (the proof)

Both directions, pasted rather than summarised, because "nothing is deleted" is a
claim about a direction and only one direction was stated above:

```
$ git diff --diff-filter=D --name-only HEAD^1 HEAD     # vs this line (7aa5e93)
                                                        # (no output: 0 paths)
$ git diff --diff-filter=D --name-only HEAD^2 HEAD     # vs the KIN-v2 line (61d9114)
ghidra/ap510l_cm4.gpr
ghidra/read_lowmem_callback.jlink
```

Zero against this line. Two against the KIN-v2 line, and they are **not** a
merge-resolution deletion — this merge removed nothing to make itself clean.
Both paths are in the merge base (`77b59c5`), this line deleted all 25 paths
under `ghidra/` 17 commits before its tip in `54be1e9` ("Stop tracking
ghidra/ (reverse-engineering database, not source)", 25 deletions + the
`.gitignore` rule now at `.gitignore:89` `ghidra/`), and the KIN-v2 line never
touched either path after the base (`git diff --name-only 77b59c5 HEAD^2 --
ghidra/ap510l_cm4.gpr ghidra/read_lowmem_callback.jlink` is empty; its other
`ghidra/` edits are the CSV exports it added). Git's
only-one-side-changed rule therefore applies A's deletion, exactly as it applies
any other file this line deleted before the merge started. Their contents on the
KIN-v2 side: `ap510l_cm4.gpr` is 0 bytes, `read_lowmem_callback.jlink` is 45.

Kept deleted rather than restored deliberately: they are entries in a Ghidra
project database, this line's `.gitignore` excludes `ghidra/`, and restoring
25 binary RE files to satisfy a one-directional reading of "nothing is deleted"
would put back a tree the owner removed on purpose. **Question for the owner:**
if those two are wanted back, say so and they come back from
`refs/preserve/kinv2/gyrfalcon-raster-merge` in one commit — it is not a merge
side effect and nothing here depends on them.

## Superseded, with the item that removes each

| Superseded | Replaced by | Removed by |
|---|---|---|
| `ports/cordio/{wsf_os.c,wsf_timer.c,ap510_ble_compat.c,nsx_ble_compat.h}` | the TRANSPORT slot is **ble_mini_host** (`src/ble_mini_host.c`, `src/ble_mini_kdp.c`, `src/ble_recovery.c`) | queue item 2(c): its own gated commit once `ble_mini_host` is wired into the firmware target and boots. Its host tests (`test_wsf_os`, `test_wsf_timer`) stay registered until then — a superseded path that stops being tested cannot be revived. |
| `src/ble_peripheral.c`, `src/ble_peripheral.h` | as above | as above |
| `src/stdio_itm.c` | SEGGER RTT: `src/debug.c` + `src/segger_rtt.c` (**done** — the transport is RTT as of the review pass) | the file itself stays until its `printf()` override moves into `debug.c`; it is no longer a transport and no longer names one in code |
| `src/creative_runtime.c`, `src/creative_runtime.h` | leafOS | queue item 2(c), **after** a leafOS port boots. This is the live runtime today. |
| `src/app_runtime.c`, `src/app_runtime.h` | leafOS | as above. Removed since this review; no longer in the tree. |
| `src/aic3204.c`, `src/aic3204.h`, `src/audio_player.c`, `src/audio_dsp.c`, `src/aic3204_{dsp,peq,djm_eq}.c` | the AUDIO port is **`src/i2s_out.c` + `src/aic3204_i2c.c`** | **flagged, not decided.** Two codec driver families now coexist and both build (the enum guard above is what lets them). Only one can own the codec; retiring B's family touches its own tests, so it belongs to the audio step of the port, not to this pass. |

The `ports/cordio/{wsf_os.c,wsf_timer.c,ap510_ble_compat.c,nsx_ble_compat.h}`
row is **closed 2026-12-07**: the two shims were deleted in `1d5639f`, leaving
`wsf_os.c` and `wsf_timer.c` as the only paths in that row still in the tree
(host tests only). The queue-item wording in the row is the 2026-11-09 plan.

## Deliberately left open

1. **The firmware target still wires A's Cordio stack** behind `AP510_ENABLE_BLE`
   (`CMakeLists.txt`: `ap510_ble_stack` + `-include ports/cordio/nsx_ble_compat.h`),
   which is not the decided transport. The BLE configuration **does** configure
   (`cmake -DAP510_ENABLE_BLE=ON -DCMAKE_TOOLCHAIN_FILE=cmake/nsx/toolchains/
   arm-none-eabi-gcc.cmake`), and it stops at exactly one translation unit:

   ```
   FAILED: CMakeFiles/ap510dl_template.dir/src/ble_peripheral.c.obj
   src/ble_peripheral.c:123:5: error: implicit declaration of function
     'ap510_bond_store_handle_event'; did you mean 'ap510_bond_store_handle_evt'?
   ```

   The merged `src/bond_store.h:55` is B's (`ap510_bond_store_handle_evt(const
   ap510_bond_evt_t *)`); A's header declared `ap510_bond_store_handle_event(const
   ns_ble_event_t *)`. Only B modified that header relative to the merge base, so
   the merge took B's — correctly, since B's store is the live one. A's superseded
   `src/ble_peripheral.c` is therefore stale against it. **Not fixed here:** the
   caller is the file the policy says is superseded-and-marked, and a compat shim
   would make a dead transport look live. Resolving that conflict toward
   `ble_mini_host` inside *this* tree would mean B's miniBLE target set
   (`ap510::board_flags`/`ap510::hal`/`ap510::bsp`/`ap510::freertos`, `vendor/`
   paths) sitting inside A's NSX target set; that is the next gated commit. The
   default image (`AP510_ENABLE_BLE=OFF`) does not compile this file and is green.
   Item: transport swap, queue item 2(c).
   **Closed 2026-12-07:** the `-include ports/cordio/nsx_ble_compat.h` wiring
   and the shim itself were removed in `1d5639f`; `CMakeLists.txt:20` now
   selects the miniBLE application behind `AP510_ENABLE_BLE`. This item is
   retained as the 2026-11-09 diagnosis, not as current wiring.
2. **B's boot smoke tests are not called from `main()`** (`cmsis_dsp_smoke`,
   `audio_cmd_aot_smoke`): their modules are not in A's firmware target, so a
   call would be an unproven link. Restore them when those modules join the
   image.
3. **`tools/static_analysis.py` will flag sources in no target.** The merge
   brought ~60 `src/*.c` from the KIN-v2 line (gyrfalcon, mixtape, transition,
   `app_runtime`, USB, …) that A's firmware target and the host suites do not all
   reference. That rule is A's and is deliberately strict, so
   `config/optional-sources.json` needs the list of intentionally-unbuilt
   sources before `make ci` is honest again. Not touched here: deciding which of
   those files are *meant* to be in the image is the port's job.
4. **The KIN-v2 line's committed fixtures carried ARC CRCs.** That binary
   fixture corpus and its generator were removed once the pin-derived vectors
   and golden PPMs became the only conformance inputs; the ARC reading is kept
   here as the record of why the CRC was unified on CCITT-FALSE. The surviving
   golden PPMs are raster output and carry no CRC.
5. **`platform/wasm/player_api.h` cannot be regenerated here.** It says it is
   generated by `tools/genops/genops.py` from `ops/ops.json`; neither exists in
   this repository (they live in `kin-engines/gyrfalcon/`). The file is a
   hand-edited mirror, and the union above is a hand edit.
6. **The sketch/player ABI versus leafOS** — recorded under the
   `platform/wasm/player_api.h` row: three named gesture exports on A's side, no
   input exports on B's, and `lk_wasm_event(type, a, b, c)` in leafOS. This merge
   keeps both sides rather than inventing a third.
7. **Working-tree noise, not part of the merge:** 101 untracked paths, left
   untracked on purpose and enumerated so nobody has to guess (`git status
   --porcelain | grep '^??'` → 91 + 10):
   - **91 conflict copies named `<name> 2.<ext>`** — 70 in `src/`, 14 in `docs/`,
     2 in `tests/`, 2 in `.pi/`, 1 each in `tools/`, `config/`, `artifacts/`
     (e.g. `src/aic3204 2.c`, `docs/KDP 2.md`, `tests/test_wsf_os 2.c`). They
     are duplicates of files that are in the tree under their real names, sit in
     neither parent, and staging them would add 91 files nobody read. Left alone.
   - **10 entries under `cmake/nsx/`** — `modules.cmake`,
     `nsx_app_bootstrap.cmake`, `nsx_board_table.cmake`, `nsx_helpers.cmake`,
     `nsx_sdk_providers.cmake`, `nsx_toolchain_flags.cmake`, `README.md`,
     `packages/`, `segger/`. Generated NSX build glue; the 3 `toolchains/*.cmake`
     files are the only tracked ones. This is the one group with real
     consequences — see item 8.
8. **The firmware configure depends on two trees that are not in the commit.**
   Reproduced by exporting the staged merge result and configuring it as a fresh
   checkout would (`git checkout-index -a --prefix=/tmp/ap510check/` →
   4,102 files, then `cmake -S . -B build/check -G Ninja
   -DCMAKE_TOOLCHAIN_FILE=cmake/nsx/toolchains/arm-none-eabi-gcc.cmake`):

   ```
   CMake Error at CMakeLists.txt:69 (include):
     include could not find requested file:
       /tmp/ap510check/cmake/nsx/modules.cmake
   CMake Error at CMakeLists.txt:132 (file):
     file failed to open for reading (No such file or directory):
       .../modules/nsx-ambiq-sdk/modules/nsx-core/src/apollo510L/gcc/linker_script_sbl.ld
   ```

   `cmake/nsx/` holds generated NSX glue (`modules.cmake`, `nsx_app_bootstrap.cmake`,
   … ): only the three `toolchains/*.cmake` files are tracked, and
   `git log --all -- cmake/nsx/modules.cmake` is empty. `modules/nsx-ambiq-sdk/`
   is deliberately ignored (`.gitignore`: `/modules/nsx-ambiq-sdk/`) and is a
   local NSX checkout — 0 files tracked under it — and the linker script the
   firmware links with (`NSX_LINKER_SCRIPT`, `CMakeLists.txt:132-143`) is read
   out of that checkout. Both are on this machine, which is why
   `cmake --preset gcc-debug` works here. The **host gate does not need either**
   (`tests/host` configured from a clean `build/host-tests` and passed 59/59).
   **Not fixed here:** committing 10 generated files plus re-vendoring the NSX
   SDK takes ownership of glue nobody in this pass read, and `cmake/.gitignore`
   (`/nsx/nsx-cmake/` only) shows the intent was that the glue is committed. It
   is the owner's packaging decision for this template, not a merge side-effect —
   and it was true of A's tip before the merge as well.
