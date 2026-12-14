# ADR 0002 — miniBLE and miniUWB are portable shared-stack engines

Status: accepted 2026-12-09.

## Context

The Apollo510D Lite defect was a state bug, not a radio bug: the first disconnect left a connection record behind, so the next `CONNECT_IND` found no slot and was refused. State that lives in a firmware image cannot be replayed on the host, which is where the defect was found. miniUWB has the same shape on the Spark/SR1120: deterministic sessions, roles and ranging must be provable without a radio attached.

## Decision

`minible` and `miniuwb` are first-class `kin-engines` shared-stack subsystems, not helpers of the firmware template. Each is a host-neutral C11 library with caller-owned POD state, a generated ABI authority, generated golden vectors and named refusals.

The ownership split is fixed:

- the engine owns host-neutral state, the ABI and frame bytes, event/action framing and refusal codes;
- `ap510dl-template` keeps the radio, SPI, I2C, CS, IRQ, HAL and board wiring, and maps engine actions onto the installed host/controller;
- no KDP op, leafOS door, wasm export or website surface carries these states. A consumer pins the engine; the engine never back-references a consumer.

## The miniBLE reconnect invariant

Disconnect releases the slot, emits `MB_ACT_ADV_RESTART` to re-arm advertising when the last link closes, and a second `CONNECT_IND` is accepted. The ordered case is in the `MB_EVT_DISCONNECT_IND` branch of `mb_lifecycle_step()` in `minible/src/minible_lifecycle.c` (clear slot and intent, then accept) and the `second_connection_after_disconnect` case in `minible/tests/test_connection_lifecycle.c`, which ends with `connect_accepts == 2` and slot 0 reused; `minible/docs/MINIBLE_ARCHITECTURE.md` §2 carries the sequence.

## Evidence, not hardware claims

miniUWB's six named golden regressions (`init_reset`, `anchor_tag_switch`, `session_start_stop`, `integer_tick_convergence`, `stale_timeout_refusal`, `command_framing`) are declared in `miniuwb/abi/abi.json` and executed by `miniuwb/tests/test_golden.c` with the corresponding `miniuwb/tests/fixtures/` files; the role, session, ranging, framing and recovery suites in `miniuwb/tests/` replay the same state machine. Host goldens prove the engine, not the SR1120. The unverified-hardware list in the `ap510dl-template` document `ap510dl-template/docs/SR1120.md` ("What remains unverified") stays intact: this decision neither clears an item nor moves that list.

## What this forbids

- putting link, bond, session or ranging state back into a consumer as a helper;
- opening a KDP, leafOS or website door for those states;
- reading host-green engines as SR1120 hardware verification.
