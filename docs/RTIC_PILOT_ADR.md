# ADR — RTIC 2 hardware-task pilot (`lane/rtic-pilot-v2`)

Status: accepted by the owner, 2026-12-14. Implemented here as steps 1–7 of
the staged pilot; step 7 completes the link-time cutover. This document is the
authority for the pilot; the rules it records are not restated in
`docs/ARCHITECTURE.md`.

## Decision

1. **Full staged replacement** of the FreeRTOS scheduler with RTIC 2 in Rust.
   After step 7 no C task is created, no scheduler is started, and the
   FreeRTOS archive is **unlinked** (step 7 is link-time removal only: no C
   service algorithm was rewritten). There is **no C/FreeRTOS fallback image**
   — one scheduled image, one direction of travel.
2. **Hardware tasks only.** NVIC-bound, run-to-completion. No async/await, no
   RTIC software tasks, no generated async executors, no futures. Chaining is
   by explicitly pended NVIC lines or by calling the existing C state machines.
3. **No malloc/heap in the Rust half.** Static resources only. RTIC's static
   priorities compute BASEPRI ceilings; locks are taken in strict LIFO order.
   There is no `critical-section` free-for-all and no second consumer of the
   single-producer mailbox (`src/native_mailbox.h`).
4. **The C services stay C.** leafOS pixels, WAMR glue, miniBLE, DSP, KDP wire
   and generated pin tables are untouched; no C service algorithm is rewritten
   in Rust. `ui_source_tick()` and `usb_medium_service()` are still the C
   implementations. C owns both periods: `creative_runtime_ui_frame_period_ms()`
   and `system_tasks_library_period_ms()`.

## Timer authority (owner decision, 2026-12-14 — FINAL, implemented in 5b)

These are the **only** three cadence sources in the final image:

- **SysTick** owns the 30 Hz leafOS UI cadence. C calls CMSIS `SysTick_Config`
  with `creative_runtime_ui_frame_period_ms()`; the RTIC task bound to the
  **exception** `SysTick` calls the existing `ui_source_tick()` with a frame
  counter held in Rust static state. There is no tick hook and no divider.
- **Ambiq STimer compare0** owns the ~4 Hz library/housekeeping cadence (250
  ms). C configures compare0 through the vendored `am_hal_stimer.h` public API
  using `system_tasks_library_period_ms()`; the RTIC task bound to
  `am_stimer_cmpr0_isr` (IRQ 100) clears and re-arms the compare through the
  same HAL and calls the existing `usb_medium_service()`.
- **USB is event-driven from its completion ISR.** The vendored Apollo5 DCD
  ISR is not edited: `--wrap=am_usb_isr` sends the vector to an owned wrapper,
  which runs the original handler and pends one RTIC task on
  `am_software3_isr` (IRQ 95). That task calls `usb_msc_task()` and nothing
  else. **There is no 1 kHz USB poll.**

**Correction to the earlier wording:** the final library timer is **STimer**,
not "CTimer". The vendored Apollo510 SDK 5.2.0 exposes
`vendor/ambiq-sdk-5.2.0/mcu/apollo510L/hal/am_hal_stimer.h`; there is no
`am_hal_ctimer.h` in that tree. `am_hal_ctimer` belongs to older Apollo2/3
trees. No raw-register timer driver was written and no vendored HAL source was
edited.

**Step 5a scaffolding is gone.** `configUSE_TICK_HOOK` is 0,
`vApplicationTickHook()`, `ap510_rtic_tick_1ms()` and their divider state do
not exist. No test depends on them. There is no fourth cadence authority.

### Why the link-time redirects exist

The vendored startup declares its handlers weak-aliased to `am_default_isr`
(`vendor/startup/startup_gcc.c:96,141-144,327-330`). Strong Rust handlers
override those aliases for STimer compare0, SOFTWARE0 and SOFTWARE3. SysTick
is different: the startup declares a weak `SysTick_Handler` alias, and the USB
DCD defines a strong `am_usb_isr`. (Before step 7 the FreeRTOS ARM_CM55 port
also defined a strong `SysTick_Handler`; that port is no longer linked.) CMake
therefore uses `--wrap` **plus** `--defsym` so the vector references resolve to
the owned wrappers in `src/creative_runtime.c` and `src/usb_msc.c`:

- `--wrap=SysTick_Handler --defsym=SysTick_Handler=__wrap_SysTick_Handler`,
  with `__wrap_SysTick_Handler` calling RTIC's generated `SysTick` handler.
  With `--wrap` alone the startup's weak alias can win the vector, so the
  defsym is required. The redirects remain necessary without a scheduler.
  Priority 5 is set in C to match the RTIC task.
- `--wrap=am_usb_isr --defsym=am_usb_isr=__wrap_am_usb_isr`, with
  `__wrap_am_usb_isr` calling `__real_am_usb_isr()` (the DCD handler, renamed
  to `am_usb_isr_dcd` in the built TinyUSB archive by objcopy — vendored source
  bytes are untouched) and then `ap510_rtic_usb_event()`. The local `__real_`
  definition avoids the defsym recursion that an undefined `__real_` reference
  would cause.

RTIC 2.4.0's exception syntax was read from the pinned crate, not guessed:
`rtic-macros-2.4.0/src/codegen/bindings/cortex.rs:17-29` recognises `SysTick`
as an exception and `src/codegen/hardware_tasks.rs:20-52` emits a
`#[no_mangle] unsafe fn SysTick()` handler. No executor is generated.

## History of the staged hand-over

Step 3 moved the `native` hand-off (priority 6, `am_software0_isr`, IRQ 92):
ISR producers push the unchanged `native_event_t` and pend only after an
accepted push; the hardware task drains the mailbox to empty through
`audio_service_process_native_event()`. Step 4 removed the polling FreeRTOS
`native` task.

Step 5a removed the FreeRTOS `ui` and `library` loops and proved SOFTWARE1/2
(IRQ 93/94) as temporary pends from a 1 ms `vApplicationTickHook` bridge. Step
5b deletes that bridge and binds the real sources directly; SOFTWARE1/2 are
no longer bound. The host FFI tests now prove each final source independently:
one SysTick dispatch, one STimer compare clear/re-arm/service, one USB pend
and one `usb_msc_task()` call, and the absence of the tick-hook entry.

Layer law: **leafOS owns the pixels, WASM glue translates, the scheduler owns
the machine.** The pre-pilot wording in `docs/ARCHITECTURE.md:31` named
FreeRTOS as the scheduler; in this lane that role has moved to RTIC, without
changing the boundary.

## Dependency pin

`rtic = 2.4.0` (resolved from crates.io, `Cargo.lock`): the current RTIC 2
release with the `thumbv8main-backend` feature, which gives Cortex-M55 BASEPRI
ceilings for static hardware tasks and needs no executor. Dependency bytes are
pinned by the SHA-256 of `rust/rtic-pilot/Cargo.lock` inside the *existing*
pin authority (`third_party/PINS.json`, maintained by `tools/check_pins.py`);
there is no second pin file. `config/tool-versions.json` records the resolved
RTIC version and the reason.

## Owner-deferred forks

- **SysTick vs Ambiq CTimer** — RESOLVED and implemented: SysTick + STimer
  compare0 as the FINAL hybrid above. The 5a tick hook no longer exists.
- **Panic/fault parity** with the C fault path; the Rust panic handler holds.
- **Vendored crates vs lock-digest pins**: this step uses the lock digest;
  vendoring the Rust crates is a later decision, not a silent substitution.
- **Step 7** was the link-time removal of FreeRTOS (heap, hooks, archive and
  its `SysTick_Handler` wrap) — COMPLETE below. No application logic remained
  to be moved.

## Step 7 — completion (link-time removal, 2026-12-14)

FreeRTOS is **unlinked** from the image: `nsx-freertos` is removed from the app
module list, and no `nsx::freertos` link remains on the executable,
`ap510_wamr` or `ap510_nemagfx`. The `nsx::freertos_config` interface is gone
and `config/FreeRTOSConfig.h` is deleted; no owned source includes
`FreeRTOS.h`/`task.h`, names a task-creation call, a scheduler call,
`pvPortMalloc`/`vPortFree`/`ucHeap`, or an application hook. The later bare-metal
BLE compatibility build described below was folded into this one image by
integration 1; the PRIMASK/CMSIS-DWT *mechanisms* it used are retained as the
one lock owner and the DWT millisecond clock, not as a second image.

NemaGFX no longer allocates from a scheduler heap. `src/nema_custom_malloc.h`
maps `NEMA_CUSTOM_MALLOC`/`NEMA_CUSTOM_FREE` to `malloc`/`free`, whose named
authority is nsx-core's bounded `_sbrk`
(`modules/nsx-ambiq-sdk/modules/nsx-core/src/sbrk.c`) and the `__HeapBase` /
`__HeapLimit` window exported by the Apollo510L linker script. CMake compiles
that source directly into both executables; the BLE image already used it for
libmetal allocation. The Rust half still has no allocator. Firmware KDP locks
now use the same PRIMASK nesting implementation as the BLE image
(`ports/miniBLE/kdp_lock_baremetal.c`); the host `KDP_LOCK_PTHREAD` mutex path
is unchanged, so the race test still exercises a real mutex. C service
algorithms are untouched. The vendored NemaGFX port takes its existing
`BAREMETAL` guard from `cmake/NemaGFX.cmake` (no `third_party/**` edit).
`platform/wasm/wamr/{platform_internal.h,wamr_platform.c}` is the owned bare-
metal WAMR platform layer: single-owner tokens instead of OS handles, the
CMSIS/DWT tick instead of a scheduler tick, and the same bounded nsx-core heap
for runtime metadata; WASM linear memory still comes from its static arena.

Final pilot source list: `rust/rtic-pilot/src/{lib,ffi,tasks,panic}.rs` (the
four static hardware tasks — native IRQ 92, SysTick, STimer compare0 IRQ 100,
USB IRQ 95); `src/creative_runtime.c` (SysTick wrapper and both timer periods);
`src/system_tasks.c` (service init, STimer accessor, RTIC bridge start);
`src/usb_msc.c` (USB ISR wrapper); `src/kdp_lock.c` (PRIMASK);
`src/nema_custom_malloc.h` (bounded nsx-core heap); `src/audio_player.c`,
`src/system_tasks.h` and `src/kdp_stream.h` (seam comments only); plus the
owned bare-metal WAMR platform layer above. `config/image-symbols.json` names
the final required RTIC vectors, bridge ABI, task call targets and heap
authority; `make symbols` proved 25 required symbols present and 4 recorded
gaps still absent. The recorded gate: `make ci` exit 0 with 64/64 host CTest
rows and 5/5 Rust host-FFI tests; default and USB-MSC/BLE compatibility
images link; `cargo check --locked --target thumbv8m.main-none-eabihf` green.

**Remaining gate: hardware verification by the owner only.** No flashing,
probe use, capture, deploy, push or tag was performed by this agent.


## Integration 1 — one scheduled image (owner decision, stage 1)

**One image, no fallback.** `AP510_ENABLE_BLE` is deleted from CMake and from
the build aliases. miniBLE (`ports/miniBLE`, `cmake/Bluetooth.cmake`, the pinned
`minible_engine`), the MRAM bond journal, KDP uplink, NemaGFX, WAMR, leafOS UI,
audio/DSP and KDP are all compiled and linked into `ap510dl_template`. The
CMake fatal that forced `AP510_UI_SOURCE=legacy` for BLE is gone; the UI choice
now selects only *which* UI source draws. `make build-ble` and
`make build-ble-miniBLE` are aliases onto the same gcc-debug image, so gate
names do not break and no second ELF is produced.

**One lock owner.** `src/kdp_lock.c` is the only firmware implementation of
`kdp_lock_init/acquire/release` (PRIMASK with a nesting depth).
`ports/miniBLE/kdp_lock_baremetal.c` is no longer a target source; its bytes
stay as the historical reference. `make build-ble-miniBLE` counts the three
`kdp_lock_*` definitions in the ELF and fails unless there is exactly one
owner; the host `KDP_LOCK_PTHREAD` mutex path is untouched.

**Poll cadence: existing sources only.** There is no new timer, no new IRQ
owner and no pend added by this stage.

* **STimer compare0 (library, 4 Hz)** calls
  `system_tasks_ble_housekeeping()` from the existing RTIC `library` task:
  one `mini_ble_poll()` and one `ble_mini_host_poll()` per 250 ms. The accessor
  is bounded by construction: one pass of the vendored driver's fixed
  10-entry IPC RX ring (`am_devices_510L_radio.c:173`), at most 8 recovery
  actions (`src/ble_mini_host.c:121`) and at most 4 KDP chunks
  (`src/ble_mini_kdp.h:22`). Native IRQ 92 stays the *mailbox* hand-off; the
  radio does not own it, so no IRQ ownership changed.
* **USB completion (IRQ 95)** calls `system_tasks_usb_poll()` once per pend
  from the existing RTIC `usb` task: one `tud_task()` pass plus one TinyUSB
  CDC FIFO drain, bounded by `CFG_TUD_CDC_RX_BUFSIZE=512`
  (`src/usb/tusb_config.h:72`).
* **SysTick (30 Hz)** remains the UI/input source; `kin_input.c` is now always
  in the image for the AS/leafOS UI sources.

`main.c` still initializes miniBLE before the bridge is installed, preserving
the 30-line `[HIL] FAIL` report and boot fail loop; the old
`while(1){mini_ble_poll(); ble_mini_host_poll(); mini_ble_idle();}` is gone.
No hardware task blocks.

**CDC path.** `src/cdc_protocol.c` is unchanged and is linked into the image.
Its transport is the existing TinyUSB CDC-ACM interface already described by
`src/usb/usb_descriptors.c`: `CFG_TUD_CDC=1` (`src/usb/tusb_config.h:56`), and
`src/usb_cdc.c` supplies `usb_cdc_write`/`set_rx_callback`. The stack is now
compiled unconditionally (`ap510_tinyusb`); `AP510_ENABLE_USB_MSC` only decides
whether the LUN is exposed. `src/cdc_firmware_adapter.c` supplies the protocol
module's backends at its existing boundary: STORAGE from the one eMMC
partition geometry, player state for STATUS, and protocol-defined ERR_IO /
empty results for the MIXTAPE and playback operations that have no board
binding yet. No second FAT driver, no fake persistence and no new protocol
bytes were added. Audio decode and mixtape persistence remain unwired
hardware work; integration 2 below closes the I2S/codec gaps and leaves the
Kestrel gap for stage 3.

**Memory.** The transport state does not fit in the fixed 240 KiB TCM beside
the UI/WAMR arenas. CMake's owned linker-script rewrite moves only the ZERO
INITIALISED bss of the leafOS bridge, the miniBLE/transport archives, the
bond/KDP objects and (from integration 2) `audio_board_bindings.c.obj`'s I2S
ring into the existing `SHARED_SRAM .sram_bss` window, which `startup_gcc.c`
already zeroes. No vendored source or attribute was edited and the memory
budgets are unchanged.

## Integration 2 — live AIC3204/I2S binding (owner ruling: full scheduled image)

The owner explicitly authorised the previously gated public-HAL I2S/IOM path.
This stage is build/wiring only; the hardware leg remains the owner's only
unrun gate.

**HAL sources now linked.** The vendored
`vendor/ambiq-sdk-5.2.0/mcu/apollo510L/hal/am_hal_i2s.c` is compiled unchanged
into `ap510dl_template` with the SDK's public include paths (source-scoped, so
no other target source changes header order). The prebuilt `libam_hal.a` stays
linked for IOM/I2C, GPIO, CRM, clock and power HAL functions. The owned anchor
named `am_hal_i2s` in `src/audio_board_bindings.c` is a function-pointer table
to the HAL calls the binding uses — Ambiq exports no object with that exact
name — and `tools/check_symbols.py` proves it survives `--gc-sections`.

**Vtable owners (one TU, `src/audio_board_bindings.c`).** The `i2s_out_hal_t`
(`configure`/`start`/`stop`/`submit`) maps the host-proven `i2s_out_config_t`
onto `am_hal_i2s_config_t` and calls the public I2S DMA API; the
`aic3204_i2c_hal_t` (`select_page`/`write_reg`) uses IOM0 blocking PIO writes
at 400 kHz. Boot installs both through `audio_board_bindings_install()` from
`system_tasks_start()` (`src/system_tasks.c`), immediately after
`audio_service_init()` and before the display/bridge start. A failed HAL step
is a named `[WARN]`, never a fake-ready service. The host suite exercises the
same install helper with recording fakes (`tests/host/test_i2s_ring.c`).

**No new cadence.** I2S0_IRQn = 44 (`apollo510L.h:124`) is distinct from the
four fixed sources: SysTick (exception), STimer compare0 (IRQ 100), native
SOFTWARE0 (IRQ 92) and USB SOFTWARE3 (IRQ 95). IOM0 is blocking PIO only — no
IOM IRQ is enabled. The one strong `am_dspi2s0_isr` refills the completed ring
half via `i2s_out_dma_event()` and posts one existing NATIVE_EVENT_I2S_HALF or
NATIVE_EVENT_I2S_FULL; `ap510_rtic_post_event()` pends the existing native
task. No timer, scheduler, software task, allocator or new pend source was
added. `src/aic3204.c` remains out of the image: it owns a second 46.875 kHz
FIFO and I2S0 ISR that would conflict with the live 48 kHz ring and its single
IRQ 44 producer; the owner authorisation was used for its public-HAL call
order and pin constants, which the binding follows.

**Remaining gaps.** `config/image-symbols.json` now requires `i2s_out_init`,
`aic3204_i2c_init` and `am_hal_i2s`, and still records `kestrel_view_home`
(stage 3). `audio_player_task` is recorded as absent: `cdc_firmware_adapter.c`
owns the player API symbols in the image, so compiling `audio_player.c` there
would duplicate them, and no existing hardware task calls the decode loop.
The codec nRESET pin and bit-phase/channel-order measurements also remain
owner hardware work; no register value was guessed to fill them.

## Integration 3 — final subsystem gaps (owner ruling: full scheduled image)

**Kestrel retirement.** `kestrel_view_home` is removed from `known_absent`
without adding a symbol. Kestrel was retired upstream; navigation belongs to
leafOS (its ring), as `docs/PINS.md:30` and `docs/ARCHITECTURE.md:99` already
record for the navigation model deleted 2026-11-17. A shim named after a
retired authority would be a false proof, so the gap is closed by retiring the
claim, not by manufacturing an entry point.

**Decode ownership.** `src/audio_player.c` is now compiled into the one image
and is the ONLY definition of `audio_player_init/load/play/stop/pause/resume/
seek/state/info/set_volume/position/task/prepare_stereo/bind_codec`.
`src/cdc_firmware_adapter.c` keeps the CDC line-protocol backends (STORAGE and
the transport-specific MIXTAPE refusals) but defines none of those symbols: its
STATUS/PAUSE/STOP/NEXT/PREV/SEEK/VOLUME paths call the real player through
`src/cdc_protocol.c`, which still owns every reply byte. No reply or status is
fabricated. `cdc_firmware_adapter_init()` calls the real player init before
`cdc_protocol_init()`, and the codec backend is bound after that so init cannot
clear the binding.

**Codec binding.** `audio_board_bindings_player_codec()`
(`src/audio_board_bindings.c`) fills an `aic3204_backend_t` whose init/start/
stop/write forward to the ONE output vtable installed at boot. It is not a
cast: `aic3204_backend_t` has `set_volume_db_q8` where
`aic3204_output_backend_t` has `ready` (`src/audio_service.h:39-54,83-90`).
`system_tasks_start()` binds that view through `audio_player_bind_codec()`
(`src/system_tasks.c`), so each decoded buffer reaches the live I2S ring
through the existing non-blocking `i2s_out_write()`. The player applies its
Q8 gain before `write()`; no second volume stage is invented.

**Decode cadence and bound.** `system_tasks_audio_decode()`
(`src/system_tasks.c`) is the only new C accessor; the native RTIC task
(`rust/rtic-pilot/src/tasks.rs`) calls `ffi::native_task_body()`, which drains
the mailbox and then calls it exactly once per I2S hand-off. One call executes
`drmp3_read_pcm_frames_s16(..., AUDIO_PLAYER_BUFFER_FRAMES, ...)` — at most 256
frames — followed by one bounded `i2s_out_write` (ring free space caps at 1024
frames, `src/i2s_out.h:50`). There is no loop around the decode, no new timer,
no pend and no software task: the only cadences remain SysTick 30 Hz,
STimer compare0 4 Hz, native IRQ 92 and USB IRQ 95. Host tests assert one
write call of 256 frames per hand-off; the device-cycle measurement itself
remains part of the owner's hardware gate.

**Storage honesty (integration 3).** The one image mounts littlefs
(`src/main.c`, `src/storage_emmc.c`), not FAT. At that stage the player's load
was a named refusal; binding the mounted audio manifest to this decoder was
the remaining playback-stage decision and was not faked there.

## Integration 4 — littlefs audio playback (owner ruling: full scheduled image)

**Manifest resolution.** `audio_player_load()` no longer refuses in the
image. `src/audio_player.c` parses the documented `audio/<64 hex>.mp3` key
(`docs/AUDIO.md` §4): the first eight hex digits are the big-endian id and the
whole path must be 64 hex digits plus `.mp3`. That id goes to
`kin_asset_lookup()` against the boot-validated `/audio.index`, and the path the
manifest returns must equal the caller's path before any byte is read. The
manifest is the authority; nothing guesses a file order and nothing loads the
first asset. A malformed path, an id the manifest does not name, a file the
image lacks, a file of the wrong size and a device read refusal are each a
NAMED `AUDIO_PLAYER_ERR_*` printed by name and exposed through
`audio_player_last_status()`; the underlying `kin_asset_status_name()` is
printed alongside it. No refusal was weakened to silence.

**Decoder source.** `asset_on_read/on_seek/on_tell()` are dr_mp3's three
callbacks over `kin_asset_read_begin/read/read_end` and the reader's public
littlefs offset (`kin_lfs_stream_seek`). Reads are exact or refused, `seek`
clamps to the manifest size, and `tell` reports the same offset. The only
buffer is the boot store's one device page (4 KiB static sized for a 512 B
need); no whole MP3 is materialised, no allocator, timer, scheduler, FAT
driver or second mount is added. dr_mp3's bounded 256-frame decode and the
non-blocking codec vtable write in `audio_player_task()` are unchanged.

**Boot binding.** `main.c` mounts and binds `/audio.index` in `assets_boot()`
before the runtime starts. `kin_asset_store_boot()` exposes the FIRST
successful bind (a borrowed pointer, not a second store), and
`system_tasks_start()` calls `audio_player_bind_asset_store()` with it before
`cdc_firmware_adapter_init()` initialises the player. The codec binding still
follows init. The final playback chain is therefore
**littlefs (one eMMC image) → `/audio.index` → id/path gate → dr_mp3 streams
through the one-page reader → existing `aic3204_backend_t` vtable → I2S0 DMA
ring**. CDC still owns every reply byte; native IRQ 92 still supplies the one
decode cadence.

**Proof and gates.** The host FatFs path is untouched for non-image builds.
`AP510_AUDIO_PLAYER_HOST_DUAL` compiles both backends into the existing
`test_audio_player` row: a real `kin_lfs_format`/mount over the RAM block device
provisions a three-entry golden manifest, one real MP3, one absent file and one
short file; the test asserts bit-exact 256-frame delivery to the codec and the
named refusals. `config/image-symbols.json` requires 46 symbols, including
`kin_asset_store_boot` and `audio_player_bind_asset_store`; `known_absent` is
EMPTY — `make symbols` fails if either direction drifts. `make ci` stays at 64
host CTest rows and 5 Rust FFI tests; `make static-analysis`, `make
format-check` and `cargo check --locked --target thumbv8m.main-none-eabihf`
are green. No flash, probe, publish or tag was performed. **The only unrun gate
is owner hardware verification** (codec nRESET, bit phase/channel order,
eMMC/decoder timing).
