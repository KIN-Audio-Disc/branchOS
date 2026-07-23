# Hardware and flashing

## Supported target

| Property | Value |
| --- | --- |
| Board | Apollo510D Lite EVB |
| NSX board | `apollo510dL_evb` |
| NSX SoC | `apollo510L` |
| CPU | Arm Cortex-M55 |
| J-Link device fallback | `Cortex-M55` |
| Device-family flash algorithm | `Apollo330P_510L.FLM` |
| MRAM | 2 MiB |
| Application base | `0x00410000` |
| Application end | `0x0052ffff` |
| BLE OTA staging | `0x00530000..0x005b77ff` |
| BLE controller | `0x005b8000..0x005fffff` |
| ITM/SWO TPIU clock | 48 MHz |

The public J-Link device database may not contain an AP510L/AP510DLA-CBR entry.
The flash utility therefore connects as Cortex-M55, reads Ambiq identification
registers, and accepts only the expected vendor, family, Lite device type, and
2 MiB MRAM SKU unless an explicit bring-up override is supplied.

## Required host-side software

- SEGGER J-Link 9.62: Commander, SWO viewer, and GDB server
- Arm GNU Toolchain 15.2.Rel1, including `arm-none-eabi-gdb`
- Ambiq Apollo DFP 1.5.4 with `Flash/Apollo330P_510L.FLM`

Run `make setup-hardware` to validate the installation. When software is not in
its standard location, use:

```sh
make JLINK_ROOT=/path/to/JLink \
     ARM_PACK_ROOT=/path/to/pack/root \
     setup-hardware
```

`JLINK_LIB` may name the SEGGER runtime library explicitly when automatic
discovery cannot locate it.

## Flash safety model

Before the first erase, `tools/ap510l_flash.py` verifies:

- target identity and memory SKU;
- image vector-table plausibility;
- application address and partition bounds;
- exact FLM SHA-256;
- the expected FLM load layout and callable entry points.

It then powers the required BootROM memory domain, erases payload and stale
application sectors, programs the image, reads back the entire application
partition, and starts from the image vectors. A failure leaves the core halted
instead of attempting to execute a partial image.

The bootloader and BLE-reserved regions are never erased by normal application
flashing. The application partition is cleaned after the payload, so it must
not contain calibration or persistent user data.

Bluetooth bonds are kept outside that application partition in two atomic
1 KiB journal slots at `0x005b7800..0x005b7fff`. The controller provisioning
tool preserves and verifies those bytes when its final staging-sector erase
overlaps them. Production units should enable Ambiq debug/readout protection
because the journal contains peer key material.

## Board selection

If one probe is attached, normal commands select it automatically. If more than
one is present, supply the serial number:

```sh
make probes
make PROBE=123456789 flash
make PROBE=123456789 view
make PROBE=123456789 hil-test
```

The tooling deliberately fails on ambiguous probe selection.

## Hardware validation

`make flash` proves that the target was identified and storage matches the
expected payload. `make hil-test` additionally attaches SWO and requires both
the application self-test and Cordio's actual advertising-start event.
`make ble-hil-test` then uses the host BLE adapter to pair, subscribe, and
exercise the encrypted example GATT command. Use the latter after changes to
the stack, transport, security, or bond persistence.

## DFP clarification

The Device Family Pack contributes the flash algorithm used by this project.
It is not the source of the application HAL or a Bluetooth stack. The HAL/BSP
used at link time comes from the NSX-managed AmbiqSuite provider.
