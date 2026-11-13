# Hardware bringup

Order: emulator goldens first, EVK second, SiFli prototype third. No
library touches hardware before its host suite is green.

## AP510DLite EVK (first)

- Ambiq Apollo510 Lite starting point:
  `KIN_Apollo510D_Lite_Template/` (CMake, JLink `connect.jlink`).
- AmbiqSuite BSPs: `~/Downloads/SparkFun_Apollo3_AmbioSuite…zip`
  (Apollo3-era; verify against the Apollo510 SDK before use).
- Toolchain already installed: `arm-none-eabi-gcc`, `cmake`, `ninja`.

## SiFli prototype (second)

- SDK + datasheet staged under `/private/tmp/kinv/` (`SiFli-SDK/`,
  `sifli-ds.pdf`) — relocate into `platform/sifli/` when bringup starts.
- Gyrfalcon is the renderer; NemaGFX stays a rollback lever until the
  panel confirms (per the Apollo template's `docs/GYRFALCON.md`).
