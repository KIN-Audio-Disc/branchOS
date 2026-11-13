# Hardware and flashing

## Supported target

| Property | Value |
| --- | --- |
| Board | Apollo510D Lite EVB |
| SoC | `apollo510L` |
| CPU | Arm Cortex-M55 |
| J-Link device fallback | `Cortex-M55` |
| Device-family flash algorithm | `Apollo330P_510L.FLM` |
| MRAM | 2 MiB |
| Application base | `0x00410000` |
| Application partition | `0x00410000..0x00522000` (1,122,304 B) |
| BLE OTA descriptor | `0x00520000` (free app page) |
| BLE OTA staging | `0x00522000..0x00590000` |
| BLE bond store | `0x00590000..0x00594000` |
| BLE controller | `0x00594000..0x005fffff` |
| ITM/SWO TPIU clock | 48 MHz |

The public J-Link device database may not contain an AP510L/AP510DLA-CBR entry.
The flash utility therefore connects as Cortex-M55, reads Ambiq identification
registers, and accepts only the expected vendor, family, Lite device type, and
2 MiB MRAM SKU unless an explicit bring-up override is supplied.

## Storage

| Part | Interface | Capacity | Role |
| --- | --- | --- | --- |
| ISSI `IS21EF08G-JCLI` | eMMC on SDIO0, 8-bit | 15307776 × 512 B = **7.84 GB** | Music, metadata, cover art |
| AP Memory `APS51216N` | PSRAM on MSPI0, x16 | 512 Mbit | Volatile scratch |
| MRAM (internal) | — | app partition `0x410000`–`0x520000`, BLE regions `0x520000`–`0x600000` | Firmware, bond store, BLE controller |

Part numbers are from `AP510DL/Design` (Altium) — `SDIO_IF.SchDoc` and
`MSPI0 - x16 - PSRAM.SchDoc`. Note the eMMC is **8 GB, not 8 Gbit**: the `08G`
in the part number is gigabytes, and the card reports 15307776 blocks of 512.

Bring-up lives in [`src/emmc_store.c`](../src/emmc_store.c). The BSP already
knows the wiring (`AM_BSP_SDIO_INSTANCE`, `AM_BSP_SDIO_BUS_WIDTH`), so nothing
restates the pin map.

**The sync transfer calls return a packed value, not a status.**
`am_hal_card_block_read_sync()` and `..._write_sync()` return

```
bits 31:16  blocks actually transferred
bits 15:0   AM_HAL_STATUS_*
```

so a successful single-block read returns `0x00010000`, not `0`. The header
documents this only as "generic or interface specific status", and the packing
is visible solely in `am_hal_sdhc_xfer_data()`, which ends with
`return (ui32BlkNum - ui32BlkCnt) << 16 | AM_HAL_STATUS_SUCCESS;`. Comparing the
whole word against `AM_HAL_STATUS_SUCCESS` rejects every successful transfer.
Check both halves — the status alone would let a short transfer through.

`emmc_store_selftest()` proves the data path at boot: it reads block 0, writes a
signature to the last block, and reads it back. The last block is reserved for
that, so a filesystem is created below it. This matters more than it sounds —
with `--gc-sections`, nothing else calls the transfer path, so without the
selftest it is not merely untested but not linked into the image at all.

## Required host-side software

- SEGGER J-Link 9.62: Commander, RTT client/viewer, and GDB server
- Arm GNU Toolchain 15.2.Rel1, including `arm-none-eabi-gdb`
- Ambiq Apollo DFP 1.6.0 with `Flash/Apollo330P_510L.FLM`

The DFP ships INSIDE the AmbiqSuite download, not from the Keil pack index:

```sh
# AmbiqSuite_5.2.0/AmbiqSuite_5.2.0/debugger_updates/*.pack is a zip
unzip -o AmbiqMicro.Apollo_DFP.1.6.0.pack Flash/Apollo330P_510L.FLM \
  -d "$HOME/.cache/arm/packs/AmbiqMicro/Apollo_DFP/1.6.0"
make setup-hardware      # validates the loader by sha256, not by presence
```

Measured 2026-11-17: `make flash` without it fails at argument resolution with
"Apollo DFP 1.6.0 Apollo510L flash loader not found". The vendor URLs guessable
from the pack name 404, and `pyocd pack install` leaves nothing behind even
though the index lists `AmbiqMicro.Apollo_DFP 1.6.0` — the SDK's own
`debugger_updates/` directory is the reliable source.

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
1 KiB journal slots at `0x00590000` and `0x00592000`. The bond-store reserve is
`0x00590000..0x00594000`. The controller provisioning tool preserves and
verifies those bytes when a staging erase would overlap them (defensive: the
current staging region ends exactly at the bond store, so a valid-size OTA
never touches it). Production units should enable Ambiq debug/readout
protection because the journal contains peer key material.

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
