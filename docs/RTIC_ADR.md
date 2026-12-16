# ADR — RTIC 2 hardware tasks (the runtime foundation)

Status: accepted by the owner, 2026-12-14; owner decision 2026-12-15 that
RTIC is the foundation, not a pilot. Integration 4 is the **FINAL STATE**
below; this document is the authority for the runtime and no other document
restates its decisions. Earlier stages are kept only as dated, explicitly
superseded history at the end.

## Owner decision — RTIC is the foundation (2026-12-15)

RTIC 2 is the scheduling foundation of branchOS, and therefore of the device
side of leafOS. There is no C/legacy-scheduler fallback image, no second
scheduler to choose from, and no "pilot" phase left. Rust is the integration
language for priorities, tick ownership and the FFI bridge; it is not, by this
decision alone, a rewrite target for C service algorithms.

The rename recorded in this change removes the last *names* of the pilot stage:
`rust/rtic/`, crate and CMake targets `ap510_rtic*`, this ADR, the `rtic_note`
in `config/tool-versions.json`, and the workspace doc-kind declaration in
`KIN-AGENTS/docs-kinds.json`. No ABI symbol, task vector, gate or C service
algorithm changed.

### Evidence that this is already the runtime

- `CMakeLists.txt:705-747` builds the pinned Rust crate with `--locked`, renames
  RTIC's generated `main`, and links the archive into the one `branchos` image.
- `src/system_tasks.c` calls `ap510_rtic_start()` on boot; the mailbox ABI is
  forced by `-Wl,-u` in `CMakeLists.txt`.
- `config/image-symbols.json:26,31-36` names the four hardware tasks and their
  C call targets; `:59-61` records `vApplicationTickHook`,
  `ap510_rtic_tick_1ms` and `xTaskCreate` as **removed authorities**.
- The FINAL STATE below already specifies "full staged replacement" with no C
  scheduler, one image and one direction of travel.

### Boundary

| Owner | Authority |
|---|---|
| RTIC (Rust) | NVIC priorities, BASEPRI ceilings, tick sources, event pends, static resources; no heap, no async |
| branchOS (C) | boot, drivers, bounded services, NemaGFX path, audio decode, wire emission |
| leafOS core | deterministic state, tick index, replay identity; **no scheduler and no wall clock** (`third_party/leafos/docs/OS_MODEL.md`) |
| DSP engine | primitive semantics and goldens (`docs/DSP_ENGINE.md`); backends execute |

`third_party/leafos/docs/OS_MODEL.md` puts time sources in `platform/`; the
SysTick RTIC task calls `ui_source_tick()` (`config/image-symbols.json:34`), so
leafOS already receives its tick from the scheduler. This decision makes that
relationship explicit: a leafOS port never starts a scheduler of its own.

## FINAL STATE (authoritative — integration 4, 2026-12-14)

### Runtime and task topology

1. **Full staged replacement** of the legacy scheduler with RTIC 2 in Rust.
   No C task is created, no scheduler is started, and the legacy scheduler archive is
   **unlinked** (the cutover was link-time only: no C service algorithm was
   rewritten). There is **no C/legacy-scheduler fallback image and no second BLE ELF** —
   one scheduled image, one direction of travel.
2. **Hardware tasks only.** NVIC-bound, run-to-completion. No async/await, no
   RTIC software tasks, no generated async executors, no futures. Chaining is by
   explicitly pended NVIC lines or by calling the existing C state machines.
   The four tasks are:
   - native mailbox hand-off — `am_software0_isr`, IRQ 92;
   - UI tick — `SysTick`, 30 Hz;
   - library/housekeeping — STimer compare0, IRQ 100, ~4 Hz;
   - USB completions — `am_software3_isr`, IRQ 95.
3. **No malloc/heap in the Rust half.** Static resources only. RTIC's static
   priorities compute BASEPRI ceilings; locks are taken in strict LIFO order.
   There is no `critical-section` free-for-all and no second consumer of the
   single-producer mailbox (`src/native_mailbox.h`). The C side uses the
   existing bounded nsx-core heap, not a scheduler heap.
4. **The C services stay C.** leafOS pixels, WAMR glue, miniBLE, DSP, KDP wire
   and generated pin tables are untouched; no C service algorithm is rewritten
   in Rust. `ui_source_tick()` and `usb_medium_service()` are still the C
   implementations. C owns both periods: `creative_runtime_ui_frame_period_ms()`
   and `system_tasks_library_period_ms()`.

Layer law: **leafOS owns the pixels, WASM glue translates, the scheduler owns
the machine.** HISTORICAL (pre-pilot stage): the older wording in `docs/ARCHITECTURE.md` named the legacy scheduler
as the scheduler; in the final state that role belongs to these RTIC hardware
tasks, without changing the boundary.

The legacy scheduler is now fully retired: the vendored scheduler tree was removed
after the cutover (the generated scheduler module name survives only where
it is unlinked from the image). The `known_absent` legacy-scheduler symbols in
`config/image-symbols.json` stay as regression guards, and all older documents
that discuss the legacy scheduler are historical, not live contracts.

### Timer authority (owner decision — FINAL, implemented in step 5b)

These are the **only** cadence sources in the final image:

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
DCD defines a strong `am_usb_isr`. (Before step 7 the legacy scheduler ARM_CM55 port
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

### One image: miniBLE, CDC, bond store and lock owner

`AP510_ENABLE_BLE` is deleted from CMake and from the build aliases. miniBLE
(`ports/miniBLE`, `cmake/Bluetooth.cmake`, the pinned `minible_engine`), the
MRAM bond journal, KDP uplink, NemaGFX, WAMR, leafOS UI, audio/DSP and KDP are
all compiled and linked into `branchos`. The CMake fatal that forced
`AP510_UI_SOURCE=legacy` for BLE is gone; the UI choice now selects only
*which* UI source draws. `make build-ble` and `make build-ble-miniBLE` are
aliases onto the same gcc-debug image, so gate names do not break and no second
ELF is produced.

`src/kdp_lock.c` is the only firmware implementation of
`kdp_lock_init/acquire/release` (PRIMASK with a nesting depth).
No second KDP lock implementation remains in the tree. The BLE build alias counts the three
`kdp_lock_*` definitions in the ELF and fails unless there is exactly one
owner; the host `KDP_LOCK_PTHREAD` mutex path is untouched.

Poll cadence uses existing sources only — no new timer, IRQ owner or pend:
- STimer compare0 (4 Hz) calls `system_tasks_ble_housekeeping()` from the
  library task: one `mini_ble_poll()` and one `ble_mini_host_poll()` per 250 ms,
  bounded by the driver's 10-entry IPC RX ring, at most 8 recovery actions and
  at most 4 KDP chunks. Native IRQ 92 stays the mailbox hand-off.
- USB completion (IRQ 95) calls `system_tasks_usb_poll()` once per pend: one
  `tud_task()` pass plus one CDC FIFO drain bounded by
  `CFG_TUD_CDC_RX_BUFSIZE=512`.
- SysTick (30 Hz) remains the UI/input source; `kin_input.c` is always in the
  image.

`main.c` initializes miniBLE before the bridge is installed, preserving the
30-line `[HIL] FAIL` report and boot fail loop; no hardware task blocks. CDC
uses the TinyUSB CDC-ACM interface from `src/usb/usb_descriptors.c`
(`CFG_TUD_CDC=1`) with `src/usb_cdc.c` supplying `usb_cdc_write`/`set_rx_callback`.
The stack is compiled unconditionally (`ap510_tinyusb`); `AP510_ENABLE_USB_MSC`
only decides whether the LUN is exposed. `src/cdc_protocol.c` still owns every
reply byte; `src/cdc_firmware_adapter.c` supplies the protocol backends by
calling the real player in `src/audio_player.c`.

The transport state does not fit in the fixed 240 KiB TCM beside the UI/WAMR
arenas. CMake's owned linker-script rewrite moves only the ZERO INITIALISED bss
of the leafOS bridge, the miniBLE/transport archives, the bond/KDP objects and
`audio_board_bindings.c.obj`'s I2S ring into the existing `SHARED_SRAM
.sram_bss` window, which `startup_gcc.c` already zeroes. No vendored source or
attribute was edited and the memory budgets are unchanged.

### AIC3204/I2S output binding

The owner authorised the previously gated public-HAL I2S/IOM path. The
vendored `vendor/ambiq-sdk-5.2.0/mcu/apollo510L/hal/am_hal_i2s.c` is compiled
unchanged into the image with the SDK's public include paths. The prebuilt
`libam_hal.a` stays linked for IOM/I2C, GPIO, CRM, clock and power HAL calls.
The owned anchor named `am_hal_i2s` in `src/audio_board_bindings.c` is a
function-pointer table to the HAL calls the binding uses — Ambiq exports no
object with that exact name — and `tools/check_symbols.py` proves it survives
`--gc-sections`.

One TU (`src/audio_board_bindings.c`) owns both vtables: `i2s_out_hal_t`
(`configure`/`start`/`stop`/`submit`) maps the host-proven `i2s_out_config_t`
onto `am_hal_i2s_config_t`; `aic3204_i2c_hal_t` (`select_page`/`write_reg`) uses
IOM0 blocking PIO writes at 400 kHz. Boot installs them through
`audio_board_bindings_install()` from `system_tasks_start()`, immediately after
`audio_service_init()` and before display/bridge start. A failed HAL step is a
named `[WARN]`, never a fake-ready service. I2S0_IRQn = 44 is distinct from the
four cadence sources; IOM0 is blocking PIO only. The one strong
`am_dspi2s0_isr` refills the completed ring half and posts one
`NATIVE_EVENT_I2S_HALF` or `NATIVE_EVENT_I2S_FULL`; `ap510_rtic_post_event()`
pends the native task. `src/aic3204.c` remains out of the image: it owns a
second 46.875 kHz FIFO and I2S0 ISR that would conflict with the live 48 kHz
ring and its single IRQ 44 producer; only its call order and pin constants were
used as the board reference.

### Decode ownership and littlefs playback

`src/audio_player.c` is compiled into the one image and is the ONLY definition
of `audio_player_init/load/play/stop/pause/resume/seek/state/info/set_volume/
position/task/prepare_stereo/bind_codec`. `src/cdc_firmware_adapter.c` keeps the
CDC line-protocol backends but defines none of those symbols. The codec
backend view from `audio_board_bindings_player_codec()` is typed, not a cast:
`aic3204_backend_t` has `set_volume_db_q8` where `aic3204_output_backend_t` has
`ready` (`src/audio_service.h:39-54,83-90`). `system_tasks_start()` binds it
through `audio_player_bind_codec()`; the player applies its Q8 gain before the
non-blocking `i2s_out_write()`.

`audio_player_load()` parses the documented `audio/<64 hex>.mp3` key from
`docs/AUDIO.md` §4: the first eight hex digits are the big-endian id and the
whole path must be 64 hex digits plus `.mp3`. That id goes to
`kin_asset_lookup()` against the boot-validated `/audio.index`, and the returned
path must equal the caller's before any byte is read. A malformed path, an id
the manifest does not name, an absent file, a wrong-sized file and a device
read refusal are each a named `AUDIO_PLAYER_ERR_*`, with
`kin_asset_status_name()` printed alongside. dr_mp3's
`asset_on_read/on_seek/on_tell()` callbacks run over `kin_asset_read_begin/read/
read_end` and the reader's littlefs offset (`kin_lfs_stream_seek`). The only
buffer is the boot store's one 4 KiB device page; no whole MP3 is materialised
and no allocator, FAT driver or second mount is added.

`main.c` mounts and binds `/audio.index` in `assets_boot()` before the runtime
starts; `kin_asset_store_boot()` exposes the FIRST successful bind (a borrowed
pointer, not a second store), and `system_tasks_start()` calls
`audio_player_bind_asset_store()` before `cdc_firmware_adapter_init()`. The
final playback chain is therefore **littlefs (one eMMC image) → `/audio.index`
→ `kin_asset_lookup` id/path gate → dr_mp3 through the one-page reader →
existing `aic3204_backend_t` vtable → I2S0 DMA ring**. The native RTIC task
(`rust/rtic/src/tasks.rs`) calls `ffi::native_task_body()`, which drains
the mailbox and calls `system_tasks_audio_decode()` exactly once per hand-off:
one `drmp3_read_pcm_frames_s16(..., AUDIO_PLAYER_BUFFER_FRAMES, ...)` (at most
256 frames) followed by one bounded `i2s_out_write` (ring free space caps at
1024 frames, `src/i2s_out.h:50`). There is no decode loop, new timer or software
task.

### Gates and manifest (FINAL)

`config/image-symbols.json` requires **46 required symbols and three
intentional named absences that must stay absent** — `vApplicationTickHook`,
`ap510_rtic_tick_1ms` and `xTaskCreate`. `make symbols` fails in either
direction: a required symbol disappearing, or a named absence appearing in the
ELF. In integration 4 the `known_absent` list was empty; the three named guards
were added deliberately afterwards and supersede that empty-list row.

`make ci` is green at 64 host CTest rows (63 C executables plus the
`power_report` Python row) and 5 Rust host-FFI tests; `make static-analysis`,
`make format-check` and `cargo check --locked --target thumbv8m.main-none-eabihf`
are green. `AP510_AUDIO_PLAYER_HOST_DUAL` compiles both player backends into
`test_audio_player` to assert bit-exact 256-frame delivery and the named
refusals. `make check-pins` reads the single pin authority. **The only unrun
gate is owner hardware verification** (codec nRESET, bit phase/channel order,
eMMC/decoder timing, panel timing). No flashing, probe use, capture, deploy,
push or tag was performed by this agent.

### Dependency pin

`rtic = 2.4.0` (resolved from crates.io, `Cargo.lock`): the current RTIC 2
release with the `thumbv8main-backend` feature, which gives Cortex-M55 BASEPRI
ceilings for static hardware tasks and needs no executor. Dependency bytes are
pinned by the SHA-256 of `rust/rtic/Cargo.lock` inside the *existing*
pin authority (`third_party/PINS.json`, maintained by `tools/check_pins.py`);
there is no second pin file. `config/tool-versions.json` records the resolved
RTIC version and the reason.

### Owner-deferred forks

- **SysTick vs Ambiq CTimer** — RESOLVED and implemented: SysTick + STimer
  compare0 as the FINAL hybrid above. The 5a tick hook no longer exists.
- **Panic/fault parity** with the C fault path; the Rust panic handler holds.
- **Vendored crates vs lock-digest pins**: this step uses the lock digest;
  vendoring the Rust crates is a later decision, not a silent substitution.
- **Step 7** was the link-time removal of the legacy scheduler (heap, hooks, archive and
  its `SysTick_Handler` wrap) — COMPLETE. No application logic remained to be
  moved.
- **NemaGFX/WAMR allocation.** NemaGFX takes its existing `BAREMETAL` guard from
  `cmake/NemaGFX.cmake`; `NEMA_CUSTOM_MALLOC`/`NEMA_CUSTOM_FREE` map to the
  bounded nsx-core `_sbrk` heap (`modules/nsx-ambiq-sdk/modules/nsx-core/src/sbrk.c`)
  and the linker's `__HeapBase`/`__HeapLimit` window. The Rust half has no
  allocator. `platform/wasm/wamr/{platform_internal.h,wamr_platform.c}` is the
  owned bare-metal WAMR platform layer: single-owner tokens instead of OS
  handles and the CMSIS/DWT tick instead of a scheduler tick; WASM linear
  memory still comes from its static arena.

## Superseded stages (historical — not current state)

### Step 7 — link-time removal (2026-12-14; superseded by integration 1)

The scheduler module was removed from the app module list; no scheduler link
remained on the executable, `ap510_wamr` or `ap510_nemagfx`. The
legacy scheduler config interface was removed and the old scheduler config
header was not replaced; no owned source included the legacy scheduler
headers (`task.h`), named a task-creation call or a scheduler call,
`pvPortMalloc`/`vPortFree`/`ucHeap`, or an application hook. At this stage the
manifest recorded 25 required symbols and 4 gaps still absent; that row is
superseded by the final 46-symbol/three-named-absence contract above. The
bare-metal BLE compatibility mechanism mentioned here was folded into the one
image by integration 1: PRIMASK/CMSIS-DWT mechanisms survive as the one lock
owner and the DWT millisecond clock, not as a second image.

### History of the staged hand-over (2026-12-14; superseded by integrations 1–4)

Step 3 moved the native hand-off (priority 6, `am_software0_isr`, IRQ 92):
ISR producers pushed `native_event_t` and pended only after an accepted push.
Step 4 removed the polling legacy-scheduler `native` task. Step 5a removed the
legacy-scheduler `ui` and `library` loops and proved SOFTWARE1/2 (IRQ 93/94) as
temporary pends from a 1 ms tick-hook bridge; step 5b deleted that bridge and
bound the real sources directly. SOFTWARE1/2 are no longer bound. Those steps
are why the final state has four hardware tasks and no tick hook.

### Integration 1 — one scheduled image (2026-12-14; superseded by integrations 2–4)

One image, no fallback: `AP510_ENABLE_BLE` was deleted, miniBLE/CDC/bond
storage were linked into `branchos`, and the three `kdp_lock_*`
definitions were reduced to one owner. Poll cadences were bound to existing
sources, `main.c` stopped the old bare-metal `while(1)` poll loop, and CDC
reused the TinyUSB CDC-ACM interface. At that stage audio decode and mixtape
persistence were still unwired hardware work; integrations 2–4 closed the
I2S/codec and playback gaps.

### Integration 2 — live AIC3204/I2S binding (2026-12-14; superseded by integrations 3–4)

The public-HAL I2S/IOM path was authorised, `am_hal_i2s.c` was compiled into
the image and the two vtables were installed at boot. At that stage
`kestrel_view_home` and `audio_player_task` were still recorded as absent and
the codec nRESET/bit-phase measurements remained owner hardware work. The
absences were retired or closed by integration 3; the binding itself is part
of the final state above.

### Integration 3 — final subsystem gaps (2026-12-14; superseded by integration 4)

`kestrel_view_home` was removed from `known_absent` because kestrel was retired
upstream and navigation belongs to leafOS's ring; no shim was manufactured.
`src/audio_player.c` became the only owner of the player API, and the typed
codec view was bound. At that stage the player's load was still a named refusal
because littlefs `/audio.index` had not yet been bound; integration 4 closed
that gap.

### Integration 4 — littlefs audio playback (2026-12-14; FINAL STATE)

The manifest id/path gate, one-page dr_mp3 streaming, `/audio.index` boot
binding and bounded decode per native hand-off were landed. That integration's
gate record is superseded only in its manifest row: the final state requires
46 symbols and three intentional named absences, as stated above.
