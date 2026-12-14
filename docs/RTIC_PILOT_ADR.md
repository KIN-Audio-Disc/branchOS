# ADR — RTIC 2 hardware-task pilot (`lane/rtic-pilot-v2`)

Status: accepted by the owner, 2026-12-14. Implemented here as steps 1–3 of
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
   in Rust.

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
covers accept/refuse, one pend per accepted event and FIFO drain-to-empty. No
flash, capture or publish was performed.

## Dependency pin

`rtic = 2.4.0` (resolved from crates.io, `Cargo.lock`): the current RTIC 2
release with the `thumbv8main-backend` feature, which gives Cortex-M55 BASEPRI
ceilings for static hardware tasks and needs no executor. Dependency bytes are
pinned by the SHA-256 of `rust/rtic-pilot/Cargo.lock` inside the *existing*
pin authority (`third_party/PINS.json`, maintained by `tools/check_pins.py`);
there is no second pin file. `config/tool-versions.json` records the resolved
RTIC version and the reason.

## Owner-deferred forks

- **SysTick vs Ambiq CTimer** as the tick source after the scheduler hand-over.
- **Panic/fault parity** with the C fault path; the Rust panic handler holds.
- **Vendored crates vs lock-digest pins**: this step uses the lock digest;
  vendoring the Rust crates is a later decision, not a silent substitution.

No flashing, probe use, capture, deploy, push or tag was performed.
