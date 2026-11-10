/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef HIL_MARKERS_H
#define HIL_MARKERS_H

/*
 * HIL smoke-test marker strings — single source shared by both BLE hosts
 * (src/ble_peripheral.c, src/ble_mini_host.c) with tools/hil_markers.py
 * (docs/AUDIT_ARCH_DRAFT.md F-16). tools/hil_test.py requires both substrings
 * in the RTT stream, and the emitted bytes are a hard contract pinned by
 * tests/test_dev_tools.py (HilMarkerTests) against the python module — the
 * macros and the python strings must stay byte-identical.
 */
#define HIL_MARKER_CMSIS_NN_PASS "CMSIS-NN=PASS"
#define HIL_MARKER_BLE_ADV_STARTED "BLE advertising started as KIN Media (bare metal)"

#endif
