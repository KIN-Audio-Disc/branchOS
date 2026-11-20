# Vendored third-party components

| Directory | Source | Version/pin | Purpose |
| --- | --- | --- | --- |
| `leafos/` | `two1zero3/leafos` | tag `v0.12.28`, commit `07970a893508d90cef1483daaf63b2d623257b17` | The deterministic OS core the platform provides ports to |
| `kin-engines/` | `two1zero3/kin-engines` | tag `kdp-v0.0.1`, commit `31c188e449ef1c629e7ae0c5221562a0c99fb53c` | Colour rasteriser (gyrfalcon) and the KDP v0.0.1 protocol engine / wire op table |
| `ThinkSi/` | AmbiqSuite 5.1.0 supplied with this project | Apollo510 NemaGFX archive and HAL | GPU rendering |
| `tinyusb/` | AmbiqSuite 5.1.0 supplied with this project | Ambiq Apollo5 snapshot | Future composite UAC2 + vendor transport |
| `wamr/` | Bytecode Alliance `wasm-micro-runtime` | tag `WAMR-2.4.6`, commit `0fa421193212b3fb45c7f59ec53662cc2851fcc7` | Embedded WASM interpreter |

The first three rows are *pinned* and byte-verified: `third_party/PINS.json`
records every file's git blob sha, `python3 tools/check_pins.py` (also the
`make check-pins` leg of `ci`) checks them, and a file in those trees is never
edited here — change it upstream and re-vendor. See [../docs/PINS.md](../docs/PINS.md).

Each component retains its upstream/vendor license and notices. The WAMR and
TinyUSB trees include their license files. ThinkSi/Ambiq source files and
prebuilt libraries carry their applicable notices; redistribution must follow
the AmbiqSuite and Think Silicon terms supplied with the SDK.
