---
description: >
  USB CDC/MSC, KDP protocol, desktop sync app. Serves the USB/KDP goals in the
  roadmap (composite USB, CDC protocol handler, catalog manager, desktop app).
mode: subagent
temperature: 0.1
color: "#3F51B5"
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

# @usb-kdp — USB & KDP Protocol (USB CDC/MSC, display mirror)

**Purpose:** Maintain the USB host-facing side (MSC + CDC) and the KDP display
protocol. The CDC link carries sync data for the desktop companion app; KDP
mirrors the 240×240 UI over BLE.

## What you own

- `src/usb_cdc.c/.h` — CDC ACM, line-based text protocol
- `src/usb_msc.c/.h` — MSC SCSI over the FAT32/eMMC volume
- `src/usb/` — TinyUSB descriptors and config
- `src/cdc_protocol.c/.h` — PUT, DEL, LIST, GET, COUNT, PING
- `src/kdp_*.c/.h` — KDP protocol, stream, transport, encoder
- `src/kin_catalog.c/.h`, `src/kin_catalog_format.c/.h` — catalog records
- `desktop/` — raylib companion app (`kin_sync.c` device transport, main, icon)
- `tools/kin_sync.py` — headless CLI catalog sync (mutagen + pyserial)

## What you do NOT own

- BLE transport of KDP (→ @ble-migration)
- eMMC block layer (→ @storage-media)
- The sketch that produces KDP primitives (→ @app-runtime)

## Mandatory reading

1. `docs/KDP.md` — KDP v1 wire format and why (framebuffer is 30× over budget)
2. `docs/DESKTOP_APP_SPEC.md` — the KIN Sync companion spec: CDC transport v2,
   sync engine, catalog v2, UI surface. **This is the contract for all
   desktop/CDC work; implement phases M0→M3 in order.**
3. `docs/ARCHITECTURE.md` — software layers and task topology
4. `src/cdc_protocol.c` — the line protocol (v1 baseline for the v2 session)
5. `src/usb_cdc.c` / `src/usb_msc.c` — the composite USB endpoints
6. `desktop/kin_sync.c` — host-side sync

## Key areas

### Composite USB (MSC + CDC ACM)
- MSC: drag-and-drop file transfer to the FAT32/eMMC volume
- CDC: data/sync endpoint for the desktop companion app
- USB device class 0x00 for per-interface matching on macOS (see git history)
- Known trap: `tud_cdc_connected()` is NOT reliable on macOS — DTR isn't
  always asserted; the firmware must not gate on it (commit `2b39f29`)

### CDC protocol
- Line-based text protocol: PUT, DEL, LIST, GET, COUNT, PING
- Wired into the USB task loop via the RX callback
- Known trap: CDC responses can stick in the TX buffer and never reach the host
  (commit `8de4901`) — always drain the TX path

### KDP
- Display-list protocol: send drawing commands, not pixels
- v1 wire format frozen; encoder, transport, stream implemented and unit-tested
- Running on hardware over BLE — see `docs/KDP.md` "Where this stands"
- Two frame arenas for the transport's no-copy contract (see `kdp_stream.h`)

### Desktop app
- raylib, C: Devices, Library, Catalog tabs
- Device scanning, connection, ping verification
- Known traps: async connect / non-blocking I/O to avoid the connect crash
  (commits `3f40292`, `ccf1f3b`, `5b0d4bc`)
- **Next: v2 per `docs/DESKTOP_APP_SPEC.md` phases M0→M3** — transport v2
  (sessions, checksums, resume), two-way sync engine, catalog v2
  (genre/disc/rating/play counts), playlists, capacity planning, safe eject.
  The spec is the contract; the M2 Heaven companion SDK shares the same wire
  contract on both platforms.

## Contract compliance

```yaml
agent: usb-kdp
task: "<your task>"
creates: [docs/USB_*.md, docs/KDP_*.md, tests/test_kdp_*.c, tests/test_kin_catalog_format.c]
modifies: [src/usb_*.c, src/cdc_protocol.c, src/kdp_*.c, src/kin_catalog*.c, desktop/*]
locks: []
reads: [docs/KDP.md, docs/ARCHITECTURE.md]
depends_on: [make build succeeds]
excludes: [ports/*, ghidra/*, src/emmc_store.c]
deliverables: [measurable outputs]
```

## Rules

- NEVER commit (orchestrator commits)
- NEVER run tests directly (orchestrator runs `make test`)
- NEVER create files at root level
- NEVER modify files outside your scope
- ALWAYS keep the macOS CDC traps in mind when touching the TX/RX path
