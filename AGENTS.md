# Project agent instructions

## J-Link hardware access

Any command that opens or controls a SEGGER J-Link USB probe must run outside
the sandbox with elevated hardware access. This includes:

- `JLinkExe`, `JLinkSWOViewerCLExe`, and `JLinkGDBServer*`
- PyLink-based flash, controller, and diagnostic scripts (`tools/ap510l_flash.py`,
  `tools/ap510l_radio.py`, `tools/wasm_hot_reload.py`, `tools/ui_preview.py`)
- Make targets that invoke those tools or `tools/run_jlink.py` /
  `tools/hil_swo_test.py`. Derive that set from the tree, never from memory:

  ```
  awk '/^[a-z][a-z0-9 -]*:/{t=$1} /run_jlink|ap510l_flash|ap510l_radio|hil_swo_test|wasm_hot_reload|ui_preview/{print t}' Makefile
  ```

Never interpret a sandboxed J-Link connection failure as a probe or target
failure.

Read-only source inspection and USB/probe enumeration that do not open the
J-Link interface may remain sandboxed.
