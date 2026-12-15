# Documentation

The root [README](../README.md) is the project overview. Use these guides when
you are performing a specific task or need implementation detail.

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
| [Bluetooth LE](BLUETOOTH.md) | You are syncing, provisioning, using, or validating the bare-metal BLE stack, or picking up the radio evidence trail |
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
| [Status](STATUS.md) | You need the current DONE / pending / historical subsystem truth |
| [Roadmap](ROADMAP.md) | You are picking up the next planned piece of work |
| [RTIC pilot ADR](RTIC_PILOT_ADR.md) | You need the authoritative runtime/task-topology decision |

Documentation should describe the current checked-in behavior, not an intended
future implementation. Update the relevant guide and `CHANGELOG.md` whenever a
user-visible workflow or hardware assumption changes.
