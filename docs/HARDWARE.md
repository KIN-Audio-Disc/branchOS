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
| BLE OTA staging | `0x00530000..0x005937ff` |
| BLE controller | `0x00594000..0x005fffff` |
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

## Audio codec and I2S0

| Property | Value |
| --- | --- |
| Codec | TLV320AIC3204 |
| Codec I2C address (7-bit) | `0x18` |
| Codec MCLK | 12 MHz, from `I2S0_MCLK_OUT` (HFRC 48 MHz / 4) |
| I2S0 role | master: BCLK, WCLK and SDATA are outputs |
| Format | 16-bit stereo, standard I2S framing, 32 sclk per frame |
| Sample rate | 48 000 Hz exact (NCO fractional divider); 46 875 Hz on the integer-only tap ladder |
| Output | headphone drivers HPL/HPR, DAC routed at 0 dB |

The codec is programmed by a fixed I2C register sequence and the I2S0 clock
plan is integer arithmetic; both are proven on the host and neither touches a
pin in the test. See [`docs/AUDIO.md`](AUDIO.md) for the register table, the
clock derivation, the ring/event contract, and the list of things that are
still unproven without hardware.

Two hardware facts are deliberately *not* stated here because this repository
does not establish them: which AP510DL pads carry the codec's I2C bus, MCLK,
BCLK, WCLK and SDATA, and what the analog output is wired to. The driver
reaches the hardware only through `aic3204_i2c_hal_t` and `i2s_out_hal_t`, so
those pin assignments belong in a HAL implementation, not in this document.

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
1 KiB journal slots at `0x00593800..0x00593fff`. The controller provisioning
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
