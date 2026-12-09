# minible — the portable BLE engine

miniBLE is part of KIN's full shared stack. This engine is the host-neutral,
deterministic, allocation-free core of that stack: connection lifecycle, HCI
event normalization, the ATT/GATT numeric path, bond-event projection and
recovery **detectors**. It builds and proves itself on the host before any
firmware integration.

The primary defect it owns is the Apollo510D Lite second-connection failure:
the image left a connection slot occupied after the first disconnect, never
issued the advertising restart and refused the next `CONNECT_IND`. Here a
disconnect clears the slot, arms `MB_ACT_ADV_RESTART` and the next connect
reuses that slot. `tests/test_connection_lifecycle.c` has a case literally
named `second_connection_after_disconnect`.

## Contents

| Path | Role |
|---|---|
| `abi/abi.json` | the single authority for enums, limits, struct widths and golden bytes |
| `abi/generated/` | generated C header + `.inc` name tables (never hand-edited) |
| `include/minible/` | public ABI and module declarations; `minible_version.h` |
| `src/` | `minible_abi.c`, lifecycle, HCI, ATT, bond and recovery modules |
| `tests/` | CTest suite and generated fixtures under `fixtures/` |
| `tools/` | `gen_abi.py` and `gen_golden.py` (`--check` is the gate) |

## Host gates

```sh
python3 tools/gen_abi.py --check && python3 tools/gen_golden.py --check
cmake --preset host-debug --fresh && cmake --build --preset host-debug && ctest --preset host-debug --output-on-failure
cmake --preset host-release --fresh && cmake --build --preset host-release && ctest --preset host-release --output-on-failure
```

Both presets are C11 with `-Wall -Wextra -Werror`. The root gate names this
engine in `KIN_ALL_ENGINES`; CI has a dedicated path-filtered `minible` lane.

## Deliberately out of scope

Radio drivers and HAL, SMP/LE-Audio/BR-EDR exploration, FreeRTOS/WSF timers,
MRAM persistence and device identity stay in the firmware platform. This engine
never reads a clock, starts a timer, allocates, performs HCI I/O or touches a
live device. The recovery module returns an action; the caller supplies `now_ms`
and performs it.

Details: `docs/MINIBLE_ARCHITECTURE.md` and `docs/ABI.md`.
