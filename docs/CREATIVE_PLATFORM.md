# Creative music-player platform

This repository is now a staged music-player platform rather than a single BLE
demo. The default image is intentionally useful before the final display,
codec, microphones, storage, and USB product hardware exist.

## What works now

| Capability | State | Entry point |
| --- | --- | --- |
| Cortex-M55 RTOS | Builds | FreeRTOS 11.1.0, configured in `config/FreeRTOSConfig.h` |
| Native/VM boundary | Builds and is host-tested | `src/native_mailbox.*` |
| WASM engine | Builds | WAMR 2.4.5 fast interpreter with a fixed 224 KiB arena |
| WASM rollback | Implemented | A new module is validated and instantiated before the old one is unloaded |
| WASM hot reload | Implemented | `make WASM=path/to/sketch.wasm wasm-reload` over J-Link |
| GPU UI | Builds | NemaGFX, RGB565, 240×240, 30 Hz target |
| No-screen preview | Implemented | `make ui-preview`, then open the shown URL on a laptop or phone |
| Editable UI sketch | Included | `sketches/starter/sketch.c` |
| Song metadata index | Implemented and host-tested | `src/library_manager.*` |
| Audio service contracts | Implemented | `src/audio_service.*` |
| CMSIS-NN/heliaCORE | Builds and smoke-tested | Existing acceleration path remains available |

The J-Link browser mirror is a development transport, not the production
30 Hz display path. It reads the live RGB565 framebuffer and serves it as a
small web page. The future high-rate mirror should use TinyUSB vendor bulk
alongside UAC2.

## Bluetooth LE is in the default image

BLE is enabled by default (`AP510_ENABLE_BLE=ON`): the Cordio peripheral
advertises a KDP mirror service over the RPMsg transport to the installed CM4
controller. The BLE task starts after the scheduler, and a controller failure
is reported without taking down the creative runtime. The bond store, radio
tooling, and tests are all part of the repository.

## Hardware-dependent work still required

The following are architectural seams, not claims of working hardware support:

- **AUDA1777:** implement the board-specific I²C register setup, I²S pinmux,
  clocks, mute/power sequencing, and DMA backend. The current tree has no
  authoritative AUDA1777 register source or confirmed AP510DL pin assignment.
- **PDM microphones:** bind the Ambiq PDM HAL/NSX audio module to confirmed
  pins and DMA buffers, then feed its half/full callbacks into
  `native_mailbox_push_from_isr()`.
- **MP3 decode/encode:** choose and vendor codecs only after license, memory,
  quality, and Cortex-M55 performance measurements. The service requires both
  directions but does not pretend a codec is present.
- **USB Audio Class:** the AmbiqSuite TinyUSB snapshot and Apollo5 device
  controller source are in `third_party/tinyusb`. UAC2 descriptors, isochronous
  feedback/clock policy, and AP510DL USB PHY validation are intentionally
  build-gated.
- **Storage:** connect the fixed-size metadata index to the selected filesystem
  and media, then add ID3 parsing and a persistent journal.
- **Physical panel:** add the exact panel transport and timings after the
  240×240 part is selected. NemaGFX already renders the product-sized
  framebuffer independently of that choice.

## Runtime split

```text
IRQ / DMA handlers (native C, bounded)
        |
        v
fixed SPSC native mailbox
        |
        +--> priority 6 native audio task
        |      AUDA1777 I2S / PDM / USB audio / MP3
        |
        +--> priority 3 UI task at 30 Hz
        |      WAMR sketch -> capability API -> NemaGFX -> RGB565
        |
        +--> priority 1 library task
               storage scan / tags / index persistence
```

WASM never receives a peripheral address, DMA pointer, interrupt callback, or
unbounded allocation. Its initial API is deliberately tiny:

```c
player_clear(rgba);
player_fill_rect(x, y, width, height, rgba);
player_log_i32(value);
```

This API can grow toward p5-style drawing and player controls without weakening
the native boundary.

## Everyday creative loop

Install a WASM-capable Clang such as the WASI SDK and point `WASI_SDK_PATH` at
it. Then:

```sh
make build-debug
make flash

# Terminal 1: preview the live framebuffer
make ui-preview

# Terminal 2: edit, compile, and transactionally swap the UI
$EDITOR sketches/starter/sketch.c
make WASI_SDK_PATH=/path/to/wasi-sdk sketch
make WASM=sketches/starter/sketch.wasm wasm-reload
```

The firmware continues running its current module if upload validation,
checksum, linking, instantiation, `setup()`, or required `draw(i32)` lookup
fails.

## Memory model

Time-critical stacks, small state, and conventional `.data`/`.bss` stay in
DTCM. The 320 KiB FreeRTOS heap, WAMR arena, two 128 KiB WASM module slots,
J-Link upload mailbox, metadata index, and frame assets use Apollo510L shared
SRAM. The current Debug build remains below the existing MRAM and DTCM budgets.
