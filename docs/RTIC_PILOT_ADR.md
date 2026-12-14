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

FreeRTOS is **unlinked** from both build configurations: `nsx-freertos` is
removed from the app module list, and no `nsx::freertos` link remains on the
executable, `ap510_wamr` or `ap510_nemagfx`. The `nsx::freertos_config`
interface is gone and `config/FreeRTOSConfig.h` is deleted; no owned source
includes `FreeRTOS.h`/`task.h`, names a task-creation call, a scheduler call,
`pvPortMalloc`/`vPortFree`/`ucHeap`, or an application hook. One scheduled
image remains; the BLE compatibility build is still bare metal and keeps its
own PRIMASK/CMSIS-DWT path unchanged.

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
