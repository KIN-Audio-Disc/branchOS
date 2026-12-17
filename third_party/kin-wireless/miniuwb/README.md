# miniuwb — portable LE-UWB engine

`miniuwb` is a host-neutral C11 engine for the high-end Spark/SR1120 LE-UWB IC.
It owns **framing, state, roles, bounded sessions, bounded event delivery,
integer-tick convergence and refusals**. It does **not** own a radio, HAL, SPI,
allocator, clock read, float arithmetic, ISR or callback.

This engine is linked from the repository root
[`CMakeLists.txt:49`](../CMakeLists.txt#L49) (its `KIN_ALL_ENGINES` entry) and
has a dedicated CI job in `kin-engines:.github/workflows/gates.yml:145-175`.
Both host presets and the ABI/golden generator checks run in that job.

## Ownership split

| Side | Owns |
| --- | --- |
| Caller | `mu_engine_t` storage; every `mu_action_t` / `mu_event_t` / `mu_range_t`; every frame buffer; `now_ms` on each action; host projection scale via `mu_configure`. |
| Engine | Command frame encode/decode, `UNINIT → IDLE → ANCHOR/TAG → SHUTDOWN`, session slots, peer table, event ring, stale/timeout refusal, median-of-four tick convergence, one Q16 projection per session. |

No pointer is retained, nothing is allocated and no time is read: the caller
supplies `now_ms` with every call. Deadlines are `uint32_t` milliseconds and
wrap-safe (`(int32_t)(now - deadline) >= 0`).

## What a range result is

`MU_EVT_RANGING_DONE` reports **integer ticks** plus a `distance_q16_mm`
computed from the host-supplied tick scale (`tick_mm_q16`, default 262144).
It is an arithmetic projection of caller observations, not a measured distance
and not a claim about PHY accuracy. The engine has no radio and cannot make one.

## Refusals

`MU_STATUS_BAD_ARG` (null/zero/invalid argument), `STATE` (wrong state/role),
`FULL` (session, peer or sample capacity), `BUSY` (role/reset with live
sessions), `STALE` (backwards or too-old observation), `TIMEOUT` (wrap-safe
deadline expired, session released) and `UNSUPPORTED` (unknown action/role).
Event-ring overflow sets `mu_health_t.flags` bit 0; the primary event is still
returned to the caller.

## Layout and regeneration

- `abi/abi.json` — the single authority (schema 1, version 0.1.0, additive-only
  enums, limits, struct widths, framing and six named golden regressions).
- `tools/gen_abi.py`, `tools/gen_golden.py` — the **only** writers of
  `abi/generated/*` and `tests/fixtures/*.golden.txt`; `--check` proves no drift
  and writes nothing.
- `include/miniuwb/` — public façade, internal POD layout, modules and version.
- `src/` — ABI names, lifecycle/queue, framing, range convergence, recovery.
- `tests/` — eight suites plus six CTest golden regressions.

To regenerate and verify from the repository root:

```sh
python3 miniuwb/tools/gen_abi.py
python3 miniuwb/tools/gen_golden.py
python3 miniuwb/tools/gen_abi.py --check
python3 miniuwb/tools/gen_golden.py --check
```

Then, from `miniuwb/`:

```sh
cmake --preset host-debug --fresh && cmake --build --preset host-debug && ctest --preset host-debug --output-on-failure
cmake --preset host-release --fresh && cmake --build --preset host-release && ctest --preset host-release --output-on-failure
```

Host-debug enables ASan/UBSan; both presets compile C11 with warnings as errors.
See `docs/MINIUWB_ARCHITECTURE.md` for the invariants behind these choices.
