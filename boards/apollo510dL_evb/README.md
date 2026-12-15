# apollo510dL_evb

Built-in NSX board definition for the Apollo510L (`apollo510dL_evb`) target.

The Apollo510L is part of the Apollo330P / Apollo510L family (Cortex-M55,
thumbv8.1m-fpv5-hard, J-Link device `Apollo330P_510L`). It is served by the
`nsx-ambiqsuite` SDK provider, selected by
`cmake/nsx/nsx_sdk_providers.cmake`; the board fragment (`bsp.cmake`,
`soc.cmake`, `memory.cmake`) names the HAL/BSP locations relative to that
resolved SDK root. The exact vendored SDK payload path is **OPEN** (not yet
verified in this review). See [Hardware and flashing](../../docs/HARDWARE.md)
for the board, flash algorithm and memory map.
