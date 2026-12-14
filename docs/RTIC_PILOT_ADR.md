# ADR — RTIC 2 hardware-task pilot (`lane/rtic-pilot-v2`)

Status: accepted by the owner, 2026-12-14. Implemented here as steps 1–5b of
the staged pilot. This document is the authority for the pilot; the rules it
records are not restated in `docs/ARCHITECTURE.md`.

## Decision

1. **Full staged replacement** of the FreeRTOS scheduler with RTIC 2 in Rust.
   After step 5b no C task is created and no scheduler is started; FreeRTOS is
   still linked but idle until step 7 removes it **at link time only**. There
   is **no C/FreeRTOS fallback image** — one image, one direction of travel.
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
is different: the FreeRTOS ARM_CM55 port also defines a strong
`SysTick_Handler`, and the USB DCD defines a strong `am_usb_isr`. CMake
therefore uses `--wrap` **plus** `--defsym` so the vector references resolve to
the owned wrappers in `src/creative_runtime.c` and `src/usb_msc.c`:

- `--wrap=SysTick_Handler --defsym=SysTick_Handler=__wrap_SysTick_Handler`,
  with `__wrap_SysTick_Handler` calling RTIC's generated `SysTick` handler.
  With `--wrap` alone the startup's weak alias resolves to the FreeRTOS port,
  so the defsym is required; the port's handler is never called because no
  scheduler is started. Priority 5 is set in C to match the RTIC task.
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
- **Step 7** is now only the link-time removal of FreeRTOS (heap, hooks,
  archive and its `SysTick_Handler` wrap). No application logic remains to be
  moved.

No flashing, probe use, capture, deploy, push or tag was performed.
