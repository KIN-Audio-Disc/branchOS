# Documentation

The root [README](../README.md) is the project overview. Use these guides when
you are performing a specific task or need implementation detail.

In plain terms: **branchOS** is the firmware that boots the Apollo510D Lite
board. **RTIC 2** is the chief orchestrator (four hardware tasks, no C
scheduler), **leafOS** owns the screen and user experience, and **miniBLE** is
the sole BLE host with a first-party transport. FreeRTOS and Cordio/WSF are
retired. BLE hardware-in-the-loop is solved with the unchanged installed
controller; the next roadmap stop is LE Audio. Guides below describe current
checked-in behaviour; historical decisions are labelled as such.

Start with `make setup && make` for a software-only checkout (see
[Getting started](GETTING_STARTED.md)); flashing needs the EVB and J-Link.
Contributions follow [CONTRIBUTING.md](../CONTRIBUTING.md); code is under the
repository's [BSD 3-Clause license](../LICENSE) unless a file says otherwise.

| Guide | Read it when... |
| --- | --- |
| [Getting started](GETTING_STARTED.md) | You are setting up the repository or building for the first time |
| [Architecture](ARCHITECTURE.md) | You need to understand software layers, startup, memory, or dependencies |
| [Toolchain](TOOLCHAIN.md) | You are updating tools, lockfiles, build variants, or CI |
| [Hardware and flashing](HARDWARE.md) | You are connecting an EVB, configuring J-Link/DFP, or programming MRAM |
| [Bluetooth LE](BLUETOOTH.md) | You are provisioning, using, or validating the miniBLE host and first-party transport, or picking up the radio evidence trail |
| [CM4 dual-mode interface](CM4_DUAL_MODE_INTERFACE.md) | You need the installed controller's state machine, subsystem reachability, and the miniBLE/RTIC handoff before changing the BLE transport |
| [CM4 named-function map](CM4_NAMED_FUNCTIONS.md) | You are reading CM4 assembly or call graphs and want named IPC/message/system-request functions instead of `FUN_****` |
| [BLE ownership plan](BLE_OWNERSHIP_PLAN.md) | You need to know which BLE layers are ours today (host and transport first-party; controller is the vendor boundary) |
| [Debugging](DEBUGGING.md) | You need RTT channel 0 logs, GDB, editor support, or fault investigation (SWO is not functional on this board) |
| [Troubleshooting](TROUBLESHOOTING.md) | A setup, build, flash, or runtime step is failing |
| [Boot sequence](BOOT.md) | You need what the device does between reset and a mounted catalogue, and which states continue rather than halt |
| [Storage](STORAGE.md) | You are touching littlefs, the block vtable, geometry discovery, or the power-cut guarantees |
| [Assets](ASSETS.md) | You are resolving an audio asset id to bytes, or provisioning a device with the catalogue and its audio |
| [Port contract](PORTS.md) | You are adding or changing a platform port (storage, catalogue, art/audio store, audio output, transport) and need to know what proves it — or what the guest input ABI is |
| [Gates](GATES.md) | You want to know what `make ci` proves, and — more usefully — what it does not |
| [Catalogue and pack](CATALOG.md) | You are reading the `.pica` wire format the device mounts |
| [Audio format](AUDIO.md) | You are implementing or debugging the decoder side: the AUDIO frame, the id rule, the refusals |
| [Creative platform](CREATIVE_PLATFORM.md) | You are working on the WASM sketch runtime and its host ABI |
| [KDP streaming](KDP.md) | You are touching the wire protocol that mirrors a frame off the device |
| [Status](STATUS.md) | You need the current DONE / pending / historical subsystem truth, including the solved BLE HIL and the unrelated boot-log faults |
| [Roadmap](ROADMAP.md) | You are picking up the next planned piece of work — currently LE Audio |
| [RTIC ADR](RTIC_ADR.md) | You need the authoritative runtime/task-topology decision (RTIC 2 is the foundation, not a pilot) |
| [LE Audio (next stop)](BLE_LE_AUDIO_UNICAST.md) | You are wiring ISO/CIS + LC3 into the runtime data plane |
| [BLE migration history](BLE_MIGRATION.md) | You need the dated Cordio → miniBLE record; it is superseded, not current guidance |
| [Radio diagnostics](BLE_DIAG_REPORTS/2026-12-15-radio-status-2.md) | You want the captured stage-3 failure and the later HIL-success evidence |

Documentation should describe the current checked-in behavior, not an intended
future implementation. Update the relevant guide and `CHANGELOG.md` whenever a
user-visible workflow or hardware assumption changes.
