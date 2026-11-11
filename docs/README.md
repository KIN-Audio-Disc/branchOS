# Documentation

The root [README](../README.md) is the project overview. Use these guides when
you are performing a specific task or need implementation detail.

| Guide | Read it when... |
| --- | --- |
| [Getting started](GETTING_STARTED.md) | You are setting up the repository or building for the first time |
| [Architecture](ARCHITECTURE.md) | You need to understand software layers, startup, memory, or dependencies |
| [Toolchain](TOOLCHAIN.md) | You are updating tools, lockfiles, build variants, or CI |
| [Hardware and flashing](HARDWARE.md) | You are connecting an EVB, configuring J-Link/DFP, or programming MRAM |
| [Bluetooth LE](BLUETOOTH.md) | You are syncing, provisioning, using, or validating the bare-metal BLE stack |
| [Debugging](DEBUGGING.md) | You need SWO logs, GDB, editor support, or fault investigation |
| [Troubleshooting](TROUBLESHOOTING.md) | A setup, build, flash, or runtime step is failing |
| [Boot sequence](BOOT.md) | You need what the device does between reset and a mounted catalogue, and which states continue rather than halt |
| [Storage](STORAGE.md) | You are touching littlefs, the block vtable, geometry discovery, or the power-cut guarantees |
| [Assets](ASSETS.md) | You are resolving an audio asset id to bytes, or provisioning a device with the catalogue and its audio |
| [Port contract](PORTS.md) | You are adding or changing a platform port (storage, catalogue, art/audio store, audio output, transport) and need to know what proves it — or what the guest input ABI is |
| [Gates](GATES.md) | You want to know what `make ci` proves, and — more usefully — what it does not |
| [Catalogue and pack](../pica/docs/FORMAT_V2.md) | You are reading the `.pica` wire format the device mounts (the format lives in the library it belongs to) |
| [Audio format](AUDIO.md) | You are implementing or debugging the decoder side: the AUDIO frame, the id rule, the refusals |
| [Creative platform](CREATIVE_PLATFORM.md) | You are working on the WASM sketch runtime and its host ABI |
| [KDP streaming](KDP.md) | You are touching the wire protocol that mirrors a frame off the device |
| [BLE bring-up investigation](BLE_BRINGUP_INVESTIGATION.md) | You are picking up the radio work and want the evidence trail, not just the conclusion |

Documentation should describe the current checked-in behavior, not an intended
future implementation. Update the relevant guide and `CHANGELOG.md` whenever a
user-visible workflow or hardware assumption changes.
