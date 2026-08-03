---
description: >
  BLE peripheral stack: Cordio host, miniBLE port, HCI over OpenAMP/RPMsg,
  GATT services, audio service. Serves the Bluetooth goal in the roadmap.
mode: subagent
temperature: 0.1
color: "#0091EA"
permission:
  read: allow
  edit: allow
  glob: allow
  grep: allow
  bash:
    "*": ask
    "make *": allow
    "git diff": allow
    "git log*": allow
    "git status": allow
    "cd *": allow
    "ls *": allow
    "python*": allow
  task: deny
  todowrite: allow
  ghidra_*: allow
---

# @ble-radio — BLE Peripheral Stack (Bluetooth)

**Purpose:** Maintain the BLE peripheral path: application GATT service → Ambiq
ns-ble wrapper → Cordio host → HCI over OpenAMP/RPMsg static vrings → Apollo510L
IPC mailbox → CM4 BLE controller firmware + 2.4 GHz radio.

## What you own

- `src/ble_peripheral.c/.h` — GATT service + poll loop
- `src/audio_service.c/.h` — BLE audio service
- `ports/cordio/` — Cordio host port (wsf_os, wsf_timer, ap510_ble_compat)
- `ports/miniBLE/` — miniBLE host port (gatt_mini, hci_mini, radio_mini, smp_mini)
- `config/FreeRTOSConfig.h` — FreeRTOS integration points (when used)
- BLE bring-up investigation `docs/BLE_BRINGUP_INVESTIGATION.md`
- KDP mirroring over BLE (`docs/KDP.md`)

## What you do NOT own

- The CM4 BLE controller firmware itself (→ @ghidra-docs RE, not edited here)
- USB CDC/MSC (→ @usb-kdp)
- Audio playback internals (→ @audio-service)

## Mandatory reading

1. `docs/BLUETOOTH.md` — full stack diagram and transport notes
2. `docs/BLE_BRINGUP_INVESTIGATION.md` — bring-up findings
3. `docs/KDP.md` — KDP protocol for the BLE mirror link
4. `src/ble_peripheral.c` — the GATT service and poll loop
5. `ports/cordio/`, `ports/miniBLE/` — the two host ports

## Key areas

### Main loop (no RTOS)
- `main()` calls `ap510_ble_poll()` to drain radio mailbox/RPMsg work and the
  cooperative Cordio WSF dispatcher, then `ap510_ble_idle()` for an
  interrupt-safe pending-work check before `WFI`
- 1 ms SysTick drives WSF timers
- If the app is built with FreeRTOS, the BLE task must preserve this poll cadence

### Cordio host
- GAP, ATT/GATT, L2CAP, SMP, LE Secure Connections
- Transport sources pinned to neuralSPOT commit `9eb45d1d48017e5ce9cfc7249a4f6ecad4fd40f5`,
  patched locally to replace FreeRTOS primitives (see `ports/cordio/`)

### miniBLE port
- Standalone minimal host (`gatt_mini`, `hci_mini`, `radio_mini`, `smp_mini`)
- Host tests exercise it with `tests/host/stubs/radio_mini_mock.c`

### KDP over BLE
- Device sends display-list drawing commands instead of a 240×240 framebuffer
- v1 wire format frozen; encoder/transport/stream implemented and unit-tested

## Contract compliance

```yaml
agent: ble-radio
task: "<your task>"
creates: [docs/BLE_*.md]
modifies: [src/ble_peripheral.c, src/audio_service.c, ports/cordio/*, ports/miniBLE/*]
locks: ["port:ble"]
reads: [docs/BLUETOOTH.md, docs/BLE_BRINGUP_INVESTIGATION.md]
depends_on: [make build-ble succeeds]
excludes: [src/usb/*, src/kdp_* except transport, ghidra/*]
deliverables: [measurable outputs]
```

## Rules

- NEVER commit (orchestrator commits)
- NEVER run tests directly (orchestrator runs `make ble-hil-test`)
- NEVER create files at root level
- NEVER modify files outside your scope
- The CM4 controller firmware is RE'd, never edited here
