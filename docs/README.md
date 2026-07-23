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

Documentation should describe the current checked-in behavior, not an intended
future implementation. Update the relevant guide and `CHANGELOG.md` whenever a
user-visible workflow or hardware assumption changes.
