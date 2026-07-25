# Vendored third-party components

| Directory | Source | Version/pin | Purpose |
| --- | --- | --- | --- |
| `ThinkSi/` | AmbiqSuite 5.1.0 supplied with this project | Apollo510 NemaGFX archive and HAL | GPU rendering |
| `tinyusb/` | AmbiqSuite 5.1.0 supplied with this project | Ambiq Apollo5 snapshot | Future composite UAC2 + vendor transport |
| `wamr/` | Bytecode Alliance `wasm-micro-runtime` | WAMR 2.4.5, commit `25bd7eb63e828e4bd242cc9b38d260b4b31c6605` | Embedded WASM interpreter |

Each component retains its upstream/vendor license and notices. The WAMR and
TinyUSB trees include their license files. ThinkSi/Ambiq source files and
prebuilt libraries carry their applicable notices; redistribution must follow
the AmbiqSuite and Think Silicon terms supplied with the SDK.
