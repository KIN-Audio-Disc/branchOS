# Perceived-latency architecture

Goal: lowest achievable *perceived* latency on three paths — input→display
(the tactile path), state parity (device ↔ phone mirror), and audio. This
document records the budget, the levers, and the decision taken 2026-08-14.

**The master clock is the 33 ms frame tick.** `DISPLAY_TARGET_FPS 30U`
(`src/display_service.h:14`) → `UI_FRAME_PERIOD_MS` → a FreeRTOS software timer
(`g_frame_timer`, `frame_timer_callback` → `vTaskNotifyGiveFromISR`
`src/app_runtime.c`) that wakes `display_task` (priority 5). Every visual
update is quantised to that tick, so it dominates input→display latency and
sets the floor on mirror latency.

## Budget (measured against the actual pipeline)

| Path | Chain | Contributors |
|---|---|---|
| Input → display | input → `kin_input_*` state → next 30 Hz tick → `render_frame()` → `display_service_present()` → panel | BLE conn interval 15–30 ms (`s_connection_config.connIntervalMin=12/Max=24` ×1.25 ms, `src/ble_peripheral.c:192`) **+ 0–33 ms frame quantisation** |
| State parity (mirror) | `present()` → KDP encode (~200 B) → notify (`AP510_KDP_NOTIFY_PERIOD_MS 10U`) → conn event → phone decode | one frame (33 ms) + one conn interval (15–30 ms) ≈ 50–65 ms one-way |
| Audio | `audio_task` (pri 6) I2S → decode → codec, 2.67 ms/event (`src/app_runtime.c:176-191`) | underrun-bound, not latency-bound |

Task priority `audio(6) > display(5) > ble(4)` (`src/app_runtime.c:50-60`):
audio may preempt render, render may preempt BLE. Correct ordering.

## 1. Input → display (priority)

There is no physical thumb-ring yet — `src/kin_input.h`: *"Until the real
machined encoder exists, the phone is the encoder."* The current path is
phone → BLE → `ble_task` → `kin_input_handle_message` → next frame tick.

Dominant cost is **frame quantisation** (avg 16.5 ms, worst 33 ms) on top of the
BLE round-trip. Levers, in impact order:

1. **Event-driven re-render (chosen).** A detent wakes the display task
   immediately (`vTaskNotifyGiveFromISR`), decoupling input from the 30 Hz
   tick. Collapses the 33 ms quantisation to ~0 for a detent. Requires a
   tearing/rate-limit strategy (§Implementation).
2. **60 Hz frame rate.** Halves quantisation everywhere (input *and* mirror) at
   2× render + KDP + power. Blocked on confirming the 240×240 panel can refresh
   at 60 Hz — do not promise it before that is known.
3. **Interrupt-driven quadrature** (when the encoder ships). EXTI on both pins
   vs polling; polling at 1 kHz adds ≤1 ms + debounce. Debounce ~1–5 ms is the
   irremovable floor. Haptic-per-detent masks up to ~30 ms, so fire the motor
   *before* the pixel moves — a hardware/UX pairing, not software.

## 2. State parity (device ↔ mirror)

Convergence is already solved correctly: `kin_input`'s absolute `0x05 STATE`
message is idempotent + self-healing + coalescable with `seq` gating
(`src/kin_input.h`), which fixed the "ring loses steps" bug *by design*.
Agreement matters more than raw speed here.

Raw mirror latency floor is *frame rate + BLE interval*, and is already near
minimal: the connection interval is at Apple's 15 ms floor, and the KDP notify
cadence (10 ms) sub-divides the frame period so a frame flushes within one
connection event of encoding. Remaining levers: **2M PHY** (halves air time;
`hci_le_set_phy` 0x2032 encoder exists in `ports/miniBLE/hci_mini.c`) and
**coalescing** (send latest frame, drop intermediates — already the design).

Do not chase sub-frame mirror sync: a mirror one frame + one conn-interval
behind *is* the correct design. Tighter means rendering the mirror before the
panel, which is backwards.

## 3. Audio

For an offline music player, audio latency is a non-goal; **underrun is the
enemy.** `audio_task` at pri 6 with a 2.67 ms I2S budget is the right shape.
Only track-change/seek → first-sound matters, and <100 ms is fine. Do not shrink
buffers for latency — that invites underruns.

## Cross-cutting

Keep the WASM sketch thin. `wasm_engine_tick()` runs on `display_task` inside
the 33 ms budget; a heavy sketch inflates every path above. DSP/decode stay
native (heliaAOT / CMSIS-DSP); the sketch is state machine + draw calls. The
`render_frame` heartbeat log (`src/app_runtime.c`) already surfaces render cost
as the one silent budget inflator.

## Decision (2026-08-14)

**Event-driven re-render (input-priority).** Chosen over 60 Hz (panel max
refresh unknown) and over a doc-only pause.

### Implementation sketch (schedule after the P0 BLE build-switch lands)

The mechanism is encoder-agnostic, so it can be built against the *phone*
encoder today and automatically serves the future physical encoder — both land
in the same `kin_input` state (`kin_input_set_encoder_position` /
`kin_input_set_pressed`, `src/kin_input.h`).

1. **Seam.** After `kin_input` applies a change (new detent / press edge),
   signal the renderer: a `kin_input` "dirty" callback, or a task notification
   to `g_display_task_handle` from the write site.
2. **Wake.** `display_task` waits on `ulTaskNotifyTake` for *either* the frame
   timer *or* the input edge; the 30 Hz timer remains the backstop (idle
   re-render, KDP resource pacing).
3. **Rate-limit / tearing.** Coalesce: render at most once per
   `UI_FRAME_PERIOD_MS` (a fast spin already coalesces to "latest state wins").
   Tearing strategy: accept it for the simple rect/circle UI (RGB565, no
   vsync), or render into a back buffer and blit on the frame timer — decide
   once the panel's scanout/TE availability is known.
4. **Haptics hook.** When the physical encoder + haptic motor exist, trigger the
   detent haptic *before* the re-render so the motor precedes the pixel — the
   crisp-feel pairing (§1.3).

The item count stays display-task-owned (`sync_input_item_count`,
`src/app_runtime.c`); the input edge only adds an early wake, it does not
introduce a second writer of selection/position.
