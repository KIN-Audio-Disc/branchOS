# Troubleshooting

## `make setup` reports a version mismatch

Run `make check-versions` and compare the result with
`config/tool-versions.json`. Use the exact pinned Arm and NSX versions; subtle
compiler or manifest differences can change generated files and binaries.

## `nsx` is not found

Install it with:

```sh
pipx install neuralspotx==0.7.8
pipx ensurepath
```

Restart the shell and rerun `make setup`.

## CMake cannot find SDK or board files

The generated module tree may not be synchronized. Run:

```sh
make sync
make configure
```

Do not download or edit individual files inside `modules/`.

## clangd cannot find headers

Generate the compilation database with `make configure`, then restart clangd.
Confirm `.clangd` points to `build/apollo510dL_evb`.

## J-Link executables are not found

Run `make setup-hardware`. If J-Link is installed outside the normal location:

```sh
make JLINK_ROOT=/path/to/JLink setup-hardware
```

## The DFP flash algorithm is missing

Install Ambiq Apollo DFP 1.5.4 and provide its pack root if necessary:

```sh
make ARM_PACK_ROOT=/path/to/pack/root setup-hardware
```

The expected file is `Apollo_DFP/1.5.4/Flash/Apollo330P_510L.FLM`. A loader for
the full Apollo510 is not interchangeable with the Lite device.

## Multiple probes were detected

List their serial numbers and choose one:

```sh
make probes
make PROBE=123456789 run
```

This is a safety feature; the scripts will not choose a board arbitrarily.

## Flashing succeeds but no initial banner appears

The SWO viewer attaches after programming and startup. Wait for the next uptime
heartbeat. If none appears, check the 48 MHz TPIU setting, probe selection, and
run `make PROBE=<serial> hil-test` for a bounded diagnostic.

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

## Can Cordio/BLE be enabled by adding a module?

No. The vendored Cordio integration intentionally rejects Apollo510L because
its IPC radio transport is not wired. Adding `nsx-cordio` or bypassing the
compatibility gate will not produce a valid BLE firmware.

## `radio_boot_status=2` with a type-3 v1.3 controller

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

The installed type-3 v1.3 controller uses the `0x00594000..0x005fffff` layout
and retains the public system-request packet format.

## Clean rebuild

`make clean` preserves configuration and removes compiled outputs. Use
`make distclean` only when configuration itself must be regenerated, then run
`make setup` again.
