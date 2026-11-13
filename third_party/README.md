# Vendored third-party components

| Directory | Source | Version/pin | Purpose |
| --- | --- | --- | --- |
| `leafos/` | `two1zero3/leafos` | tag `v0.12.24`, commit `08fff83b41cc685d30b42de505bc2ca5158c30a3` | The deterministic OS core the platform provides ports to |
| `kin-engines/` | `two1zero3/kin-engines` | commit `73564e50021d2f8fcab8e5d83d0611d7959690f7` (untagged) | Colour rasteriser (gyrfalcon) and the KDP wire op table |
| `ThinkSi/` | AmbiqSuite 5.1.0 supplied with this project | Apollo510 NemaGFX archive and HAL | GPU rendering |
| `tinyusb/` | AmbiqSuite 5.1.0 supplied with this project | Ambiq Apollo5 snapshot | Future composite UAC2 + vendor transport |
| `wamr/` | Bytecode Alliance `wasm-micro-runtime` | WAMR 2.4.5, commit `25bd7eb63e828e4bd242cc9b38d260b4b31c6605` | Embedded WASM interpreter |

The first two rows are *pinned* and byte-verified: `third_party/PINS.json`
records every file's git blob sha, `python3 tools/check_pins.py` (also the
`make check-pins` leg of `ci`) checks them, and a file in those trees is never
edited here — change it upstream and re-vendor. See [../docs/PINS.md](../docs/PINS.md).

Each component retains its upstream/vendor license and notices. The WAMR and
TinyUSB trees include their license files. ThinkSi/Ambiq source files and
prebuilt libraries carry their applicable notices; redistribution must follow
the AmbiqSuite and Think Silicon terms supplied with the SDK.
