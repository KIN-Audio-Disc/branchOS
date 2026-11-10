"""HIL smoke-test marker strings — single source (docs/AUDIT_ARCH_DRAFT.md F-16).

The firmware prints these substrings over RTT and tools/hil_test.py requires
them to declare the hardware smoke test PASS. The exact bytes are a wire
contract: both BLE hosts (src/ble_peripheral.c, src/ble_mini_host.c) emit
them via the mirrored macros in src/hil_markers.h, and tests/test_dev_tools.py
(HilMarkerTests) asserts the C header macros equal these strings, so neither
side can drift. Do not re-type either literal in a tool, test or fixture —
import this module.
"""

CMSIS_NN_PASS = "CMSIS-NN=PASS"
BLE_ADV_STARTED = "BLE advertising started as KIN Media (bare metal)"
