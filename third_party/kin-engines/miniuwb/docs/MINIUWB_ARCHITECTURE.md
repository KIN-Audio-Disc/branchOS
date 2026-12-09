# MINIUWB_ARCHITECTURE — decisions that must not be re-litigated

## 1. The ABI is the authority

`abi/abi.json` (schema 1, version 0.1.0) names every `MU_EVT_*`, `MU_ACT_*`,
`MU_STATE_*` and `MU_STATUS_*` constant, every limit, every struct width, the
command-frame byte map and six golden regressions. Enums are additive-only:
numbers never move, new names append. No `MB_*` name is reused from miniBLE.

`tools/gen_abi.py` alone writes `abi/generated/miniuwb_abi.h`,
`miniuwb_events.inc` and `miniuwb_status.inc`. `tools/gen_golden.py` alone
writes `tests/fixtures/*.golden.txt`. Both use `gen_abi.load()` to reject drift
before writing; `--check` compares in memory and writes nothing (not even a
bytecode cache). A generated file must never be edited by hand.

## 2. Ownership, no malloc, no clock

The caller owns `mu_engine_t` storage, all POD structs and all frame buffers,
and passes `now_ms` in every `mu_action_t`. The engine retains no host pointer,
calls no allocator and performs no clock, radio, SPI, float, ISR or callback
operation. That keeps a frame a pure function of an action and keeps the state
machine replayable from golden fixtures without hardware.

State is POD with fixed bounds: four sessions, eight peers, four convergence
samples, eight queued events. Overflow is a reported condition (`FULL` refusal
or `mu_health_t.flags` bit 0), never silent growth.

## 3. Deadlines wrap; order is signed-over-short-window

All timers are `uint32_t` milliseconds. `mu_ms_add` relies on unsigned wrap,
and `mu_ms_delta` reads the short signed window so both a near-maximum start
and a post-wrap tick reach the same deadline. A session expiring releases its
slot and emits `MU_EVT_TIMEOUT`; an observation at or after the deadline is
refused as `TIMEOUT`. Observations whose time goes backwards, or whose gap is
larger than `stale_ms`, emit `MU_EVT_STALE` and are refused as `STALE`.

## 4. Distance is projected, not measured

Four integer ticks are sorted; the median of the middle pair survives only if
the window spread is within `MU_CONVERGENCE_TOLERANCE_TICKS`. The engine then
computes `distance_q16_mm = (median * tick_mm_q16) >> 16` using a scale the
**host supplies**. One session emits at most one `MU_EVT_RANGING_DONE`. This is
integer arithmetic on caller data; the engine has no PHY, calibration, antenna
model or measured distance, and this document makes no accuracy claim.

## 5. Refusal taxonomy

`BAD_ARG` = null/zero/invalid argument; `STATE` = legal command in the wrong
state or role; `FULL` = bounded capacity reached; `BUSY` = live session blocks
role change or reset; `STALE` = unusable time ordering/gap; `TIMEOUT` =
deadline reached; `UNSUPPORTED` = unknown action or role code. They are stable
ABI values: a new refusal appends, never renumbers.

## 6. Verification boundary

Host-debug (sanitizers) and host-release CTest runs prove the engine without
hardware. The six golden regressions replay named action sequences and byte
vectors through the real encoder and dispatcher. Root `CMakeLists.txt` and CI
integration are intentionally NOT part of this package; that is a serialized
step for the orchestrator after these gates pass.
