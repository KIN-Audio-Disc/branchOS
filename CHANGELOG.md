## Unreleased

### Changed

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
  (`gyrfalcon/ops/ops.json`), and `tests/vectors/kdp_v2_core.hex` is a
  byte-for-byte copy of that repository's vector which the encoder test must
  reproduce exactly. See [KDP](docs/KDP.md) §3.0.

### Added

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
