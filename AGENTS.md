# Project agent instructions

## J-Link hardware access

Any command that opens or controls a SEGGER J-Link USB probe must run outside
the sandbox with elevated hardware access. This includes:

- `JLinkExe`, `JLinkSWOViewerCLExe`, and `JLinkGDBServer*`
- PyLink-based flash, controller, and diagnostic scripts
- Make targets that invoke those tools, including `flash`, `run`, `view`,
  `hil-test`, `ble-hil-test`, and `ble-controller-check`

Never interpret a sandboxed J-Link connection failure as a probe or target
failure.

Read-only source inspection and USB/probe enumeration that do not open the
J-Link interface may remain sandboxed.
