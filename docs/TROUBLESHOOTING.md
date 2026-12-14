# Troubleshooting

## `make setup` reports a version mismatch

Run `make check-versions` and compare the result with
`config/tool-versions.json`. Use the exact pinned Arm and host tool versions;
subtle compiler differences can change generated files and binaries.

## CMake cannot find SDK or board files

The vendored SDK lives under `vendor/`. If the build cannot find it, the
checkout may be incomplete — re-clone or restore `vendor/`, then run:

```sh
make configure
```

Do not edit files inside `vendor/` directly.

## clangd cannot find headers

Generate the compilation database with `make configure`, then restart clangd.
Confirm `.clangd` points to `build/gcc-debug`.

## J-Link executables are not found

Run `make setup-hardware`. If J-Link is installed outside the normal location:

```sh
make JLINK_ROOT=/path/to/JLink setup-hardware
```

## The DFP flash algorithm is missing

Install Ambiq Apollo DFP 1.6.0 and provide its pack root if necessary:

```sh
make ARM_PACK_ROOT=/path/to/pack/root setup-hardware
```

The expected file is `Apollo_DFP/1.6.0/Flash/Apollo330P_510L.FLM`. A loader for
the full Apollo510 is not interchangeable with the Lite device.

## Multiple probes were detected

List their serial numbers and choose one:

```sh
make probes
make PROBE=123456789 run
```

This is a safety feature; the scripts will not choose a board arbitrarily.

## Flashing succeeds but no initial banner appears

The RTT viewer attaches after programming and startup. Wait for the next uptime
heartbeat. If none appears, check the probe selection, and run
`make PROBE=<serial> hil-test` for a bounded diagnostic.

## `ble-hil-test` fails with "missing SWO success markers: application, bluetooth"

**Status (2026-08-08):** RESOLVED by the RTT migration (`57710fe`). Debug
output moved from SWO/ITM to SEGGER RTT channel 0 (`debug_init()` in
`src/debug.c`), and the HIL gates read RTT markers via `tools/rtt_log.py`.
The historical SWO root cause is kept below for context.

Root cause (verified 2026-08-07 with J-Link 1160003512 on the v1.4.0 image):

- The app never enables SWO/ITM. `main()` calls only `am_bsp_low_power_init()`;
  `am_bsp_debug_printf_enable()` is never called, and the BSP's
  `g_ePrintInterface` defaults to `AM_BSP_PRINT_IF_NONE`. `printf()` output
  therefore goes nowhere, so the SWO harness can never see the
  `CMSIS-NN smoke test: PASS` or `[HIL] ... BLE advertising started` markers.
- This predates the vendor migration (the pre-`4250fec` firmware had the same
  `[HIL]` heartbeat code and no SWO enable), so the SWO stage of
  `ble-hil-test` is broken-by-design on this repo lineage, not a regression.
- Simply calling `am_bsp_debug_printf_enable()` at boot is NOT safe: it calls
  `am_hal_dcu_swo_enable()`, which requires the Crypto block to be powered AND
  idle (`PWRCTRL->DEVPWRSTATUS_b.PWRSTCRYPTO==1` && `CRYPTO->HOSTCCISIDLE`).
  At early boot the power-up has not settled, the check fails, and the BSP
  falls into `while(1)` — a hard boot hang (observed PC frozen at the SWO
  enable path polling `0x4000C000`).
- The HAL build historically excluded `am_hal_tpiu.c` ("CMSIS version
  conflict"). With the current ARMCM55 CMSIS headers TPIU builds cleanly, so
  the exclusion can be removed (done in CMakeLists.txt) — but that alone does
  not enable SWO.

**Why RTT instead of fixing SWO:** making SWO work would require powering the
Crypto block and waiting for the status bit (or calling the BSP enable after
the PMU settles) before `am_bsp_debug_printf_enable()`, plus a timeout instead
of the BSP's `while(1)`. RTT is pure SRAM — no TPIU, no Crypto power gate, no
`while(1)` — and is read directly by the J-Link. If RTT markers are missing,
verify BLE bring-up with `make ble-controller-check` and the GDB counter reads
described in section 11 of the historical BLE bring-up investigation.

## Firmware does not boot

Confirm that the board has a compatible Ambiq secondary bootloader and that the
application is linked at `0x00410000`. Then use the Debug preset and GDB. Do not
change the linker origin merely to make a flash tool accept the image.

## `make ci` fails only in static analysis

Rebuild the normal target first so `compile_commands.json` is current:

```sh
make configure
make
make static-analysis
```

## miniBLE is missing from the image

miniBLE is shipped unconditionally in the one scheduled image: there is no
`AP510_ENABLE_BLE` toggle and no separate BLE ELF to select. If its symbols are
absent, run `make symbols` (manifest `config/image-symbols.json`) and rebuild
the single `ap510dl_template` target. A missing or incompatible CM4 controller
(check `make ble-controller-check`) fails boot with a `[HIL] FAIL` report before
the RTIC tasks start; see `docs/RTIC_PILOT_ADR.md` for the final one-image state.

## `radio_boot_status=2` with a type-3 v1.4 controller

The public Apollo510L transport maps RPMsg memory as write-back cacheable.
OpenAMP must therefore be compiled with `VIRTIO_USE_DCACHE`; otherwise endpoint
discovery can succeed immediately after the initial whole-cache invalidation,
but the subsequent `SET_RSS_OPMODE` response is not visible to the M55 and the
synchronous request times out with status 2.

The project enables OpenAMP cache maintenance for both vrings and RPMsg
payloads. It does not bypass the mode request or suppress HCI failures:
`make ble-hil-test` still requires Cordio to complete reset and start real
advertising.

If the same status remains after rebuilding, confirm the controller metadata:

```sh
make ble-controller-check
```

The installed type-3 v1.4 controller uses the `0x00594000..0x005fffff` layout
and retains the public system-request packet format.

## Clean rebuild

`make clean` preserves configuration and removes compiled outputs. Use
`make distclean` only when configuration itself must be regenerated, then run
`make setup` again.
