# ADR — RTIC 2 hardware-task pilot (`lane/rtic-pilot-v2`)

Status: accepted by the owner, 2026-12-14. Implemented here as steps 1–5a of
the staged pilot. This document is the authority for the pilot; the rules it
records are not restated in `docs/ARCHITECTURE.md`.

## Decision

1. **Full staged replacement** of the FreeRTOS scheduler with RTIC 2 in Rust.
   The final removal of FreeRTOS is a later step: this dispatch keeps every
   FreeRTOS task and the device boots through `creative_runtime_start()`.
   There is **no C/FreeRTOS fallback image** to fall back to — one image, one
   direction of travel.
2. **Hardware tasks only.** NVIC-bound, run-to-completion. No async/await, no
   RTIC software tasks, no generated async executors, no futures. Chaining is
   by explicitly pended NVIC lines or by calling the existing C state machines.
3. **No malloc/heap in the Rust half.** Static resources only. RTIC's static
   priorities compute BASEPRI ceilings; locks are taken in strict LIFO order.
   There is no `critical-section` free-for-all and no second consumer of the
   single-producer mailbox (`src/native_mailbox.h`).
4. **The C services stay C.** leafOS pixels, WAMR glue, miniBLE, DSP, KDP wire
   and generated pin tables are untouched; no C service algorithm is rewritten
   in Rust. Step 5a adds only period/service accessors and removes the two C
   task loops; `ui_source_tick()` and `usb_medium_service()` are still the C
   implementations.

## Timer authority (owner decision, 2026-12-14 — FINAL)

The refined hybrid is the **final** timer design and the only authority for
where cadences come from after the staged replacement:

- **SysTick** owns the 30 Hz leafOS UI cadence.
- **Ambiq CTimer** owns the ~4 Hz library/housekeeping cadence (250 ms).
- **USB becomes event-driven from its completion ISR.** There is no 1 kHz
  USB poll in the final image.

**Step 5a does not implement this design.** It keeps the image green with a
**TEMPORARY FreeRTOS tick-hook cadence bridge**: `vApplicationTickHook()`
(`src/system_tasks.c`) forwards one 1 ms tick to `ap510_rtic_tick_1ms()` in the
Rust bridge, which folds it into two dividers whose periods are read from the
C accessors (`creative_runtime_ui_frame_period_ms()`,
`system_tasks_library_period_ms()`). USB remains a FreeRTOS 1 ms task for now,
and `creative_runtime_start()` still calls `vTaskStartScheduler()` for it.

The tick hook, `configUSE_TICK_HOOK 1` and `ap510_rtic_tick_1ms` are
**bridge scaffolding, not the final timer sources**. Step 5b **must delete
this bridge before FreeRTOS is removed** and install the three final sources
above: SysTick, Ambiq CTimer and the USB completion ISR. No CTimer driver and
no USB task removal are part of step 5a. Do not mistake the temporary bridge
for the hybrid design or leave it behind as a fourth cadence authority.

Layer law: **leafOS owns the pixels, WASM glue translates, the scheduler owns
the machine.** The pre-pilot wording in `docs/ARCHITECTURE.md:31` named
FreeRTOS as the scheduler; in this lane that role moves to RTIC as tasks are
moved, without changing the boundary.

## First task moved

`native`, priority 6: the AUDA1777 / PDM / USB completion hand-off. Its RTIC
hardware task is bound to the unused `SOFTWARE0` NVIC line (IRQ 92, symbol
`am_software0_isr`, weak-aliased to `am_default_isr` by the vendor startup).
The task drains the existing `native_mailbox_t` with the C
`native_mailbox_pop()` and dispatches through the existing
`audio_service_process_native_event()`; no service logic is reimplemented.

Step 3 is a seam: the bridge and the NVIC-bound task are compiled and the
board still boots through the C path. The line is not pended and no producer is
rewired while the FreeRTOS `native` task still drains the mailbox — one
producer, one consumer, as `src/native_mailbox.h` requires. RTIC's generated
`main` symbol is renamed at link time so it stays inert; C `main()` remains
the entry point until the scheduler hand-over.

Step 4 landed: the polling FreeRTOS `native` task is gone; both ISR producers
hand their events to `ap510_rtic_post_event()`, which pushes the unchanged
`native_event_t` and pends `am_software0_isr` through `rtic::pend` only after an
accepted push. The priority-6 hardware task drains the mailbox to empty in
order under the same LIFO locks; an empty pend is a no-op. The host FFI test
covers accept/refuse, one pend per accepted event and FIFO drain-to-empty.

Step 5a landed: the FreeRTOS `ui` and `library` task loops are gone. Two more
unused NVIC lines, `am_software1_isr` (SOFTWARE1, IRQ 93) and
`am_software2_isr` (SOFTWARE2, IRQ 94), are proved by the vendored vector table
(`vendor/startup/startup_gcc.c:142-143,327-329`) and forced into the image at
link time. The priority-5 UI hardware task pends once per UI divider boundary
(one 1 ms tick divided by the C-owned 30 Hz period) and calls the existing
`ui_source_tick()` with a frame counter held in Rust static state. The
priority-2 library hardware task pends once per C-owned 250 ms boundary and
calls the existing `usb_medium_service()` through the C seam; no service logic
is copied. One combined tick entry (`ap510_rtic_tick_1ms`) was chosen over two
per-task tick entries so the C ABI still has exactly four call-ins and only one
place decides which NVIC lines fire. The host FFI test proves 32 ticks pend no
UI task, the 33rd pends exactly one, 249 ticks pend no library task, the 250th
pends exactly one, frame/library counters advance once per executed task body,
and moving the C periods moves the boundaries. No flash, capture or publish
was performed.

## Dependency pin

`rtic = 2.4.0` (resolved from crates.io, `Cargo.lock`): the current RTIC 2
release with the `thumbv8main-backend` feature, which gives Cortex-M55 BASEPRI
ceilings for static hardware tasks and needs no executor. Dependency bytes are
pinned by the SHA-256 of `rust/rtic-pilot/Cargo.lock` inside the *existing*
pin authority (`third_party/PINS.json`, maintained by `tools/check_pins.py`);
there is no second pin file. `config/tool-versions.json` records the resolved
RTIC version and the reason.

## Owner-deferred forks

- **SysTick vs Ambiq CTimer** — RESOLVED by the owner as the FINAL hybrid
  above; step 5a's tick hook is temporary scaffolding, not that decision's
  implementation. Step 5b must replace it before FreeRTOS is removed.
- **Panic/fault parity** with the C fault path; the Rust panic handler holds.
- **Vendored crates vs lock-digest pins**: this step uses the lock digest;
  vendoring the Rust crates is a later decision, not a silent substitution.

No flashing, probe use, capture, deploy, push or tag was performed.
