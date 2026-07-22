# Apollo510D Lite EVB board integration

This directory is the checked-in NeuralSPOT-X board definition for
`apollo510dL_evb`, targeting the Apollo510L SoC profile.

## Board facts

| Property | Value |
| --- | --- |
| NSX board name | `apollo510dL_evb` |
| NSX SoC name | `apollo510L` |
| Core | Arm Cortex-M55 with MVE |
| ABI | `thumbv8.1m-fpv5-hard` |
| J-Link family device | `Apollo330P_510L` |
| SDK provider | `nsx-ambiqsuite` |

Prebuilt Apollo510L HAL and board libraries are supplied by the synchronized
SDK provider under its `sdk/lib/<toolchain>/apollo510L/` tree.

## File responsibilities

| File | Purpose |
| --- | --- |
| `board.cmake` | Aggregates board targets, flags, and role fragments |
| `board.yaml` | Machine-readable board/SoC/provider metadata |
| `bsp.cmake` | Selects Ambiq BSP, MCU, and HAL paths |
| `debug.cmake` | Publishes debugger and SWO defaults |
| `memory.cmake` | Selects startup, system, and SBL linker inputs |
| `soc.cmake` | Loads the canonical Apollo510L architectural facts |
| `nsx-module.yaml` | NSX module identity, dependencies, and compatibility |

This directory is vendored to make the preview board profile reproducible. Keep
changes minimal and reconcile them with upstream NSX when the profile changes.
Application-specific policy belongs in the root project, not here.
