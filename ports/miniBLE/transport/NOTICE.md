# BLE transport notices

These sources were copied into the repository from the AmbiqSuite `test3`
tree at neuralSPOT revision `9eb45d1d48017e5ce9cfc7249a4f6ecad4fd40f5`, then
the six previously external patches were folded in. They are now first-party
build inputs: no sparse checkout or patch chain is needed.

Every source file retains its original copyright and SPDX header. Summary:

| Tree | Licence | Origin |
| --- | --- | --- |
| `open-amp/apps/ipc_service` | Apache-2.0 | OpenAMP ipc_service with Ambiq additions |
| `open-amp/lib/rpmsg`, `open-amp/libmetal` | BSD-3-Clause | OpenAMP rpmsg / libmetal |
| `open-amp/lib/virtio` | BSD-2-Clause | OpenAMP virtio |
| `radio/am_devices_510L_radio.*` | BSD-3-Clause | Ambiq Micro Apollo510L radio driver |

Local modifications (bare-metal poll/work, HCI diagnostics, PRIMASK mutex and
sleep shims, reciprocal `peer_bound`, static-SHM config) are project changes
under the repository's BSD-3-Clause licence, applied on top of those notices.
Upstream formatting is preserved deliberately, so this tree is outside the
repo's clang-format glob and its sources compile with `-w`; the byte pin in
`config/ble-artifacts.json` is what detects drift.

`ports/miniBLE/libmetal_baremetal/` remains the repo-owned system-header shim.
The CM4 controller binary is not part of this tree; see
`docs/BLE_OWNERSHIP_PLAN.md`.
