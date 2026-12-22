# Creative music-player platform

This repository is now a staged music-player platform rather than a single BLE
demo. The default image is intentionally useful before the final display,
codec, microphones, storage, and USB product hardware exist.

## What works now

| Capability | State | Entry point |
| --- | --- | --- |
| Cortex-M55 RTIC runtime | Builds | Four RTIC 2 hardware tasks: native IRQ 92, UI SysTick 30 Hz, library STimer compare0 4 Hz, USB IRQ 95 (`docs/RTIC_ADR.md`) |
| Native/VM boundary | Builds and is host-tested | `src/native_mailbox.*` |
| WASM engine | Builds | WAMR 2.4.6 fast interpreter with a fixed 224 KiB arena |
| WASM rollback | Implemented | A new module is validated and instantiated before the old one is unloaded |
| WASM hot reload | Implemented | `make WASM=path/to/sketch.wasm wasm-reload` over J-Link |
| GPU UI | Builds | NemaGFX, RGB565, 240×240, 30 Hz target |
| No-screen preview | Implemented | `make ui-preview`, then open the shown URL on a laptop or phone |
| Editable UI sketch | Included | `sketches/starter/sketch.c` |
| Song metadata index | Implemented and host-tested | `src/library_manager.*` |
| Audio service contracts | Implemented | `src/audio_service.*` |
| CMSIS-NN/heliaCORE | Builds and smoke-tested | Existing acceleration path remains available |

The panel is an RGB565 sink on the live NemaGFX path; Gyrfalcon is opt-in.
Color policy is not a branchOS decision: one gyrfalcon quantizer emits RGB565
from RGB888 with blue noise, and leafOS RGB222 bytes are not decoded here.
Authority: `site/docs/QUANTIZATION_AUTHORITY.md`.

The J-Link browser mirror is a development transport, not the production
30 Hz display path. It reads the live RGB565 framebuffer and serves it as a
small web page. The future high-rate mirror should use TinyUSB vendor bulk
alongside UAC2.

## Bluetooth LE ships in the one scheduled image

miniBLE is compiled and linked into the same image as the UI, audio and CDC —
there is no toggle and no second BLE ELF. It advertises the KDP mirror service
over the RPMsg transport to the installed CM4 controller, restores bonds from
the MRAM journal, and is polled by the STimer compare0 (4 Hz) hardware task. A
controller failure is reported by `[HIL] FAIL` during boot before the runtime
starts. Radio tooling and tests remain part of the repository; the historical
migration notes in `docs/BLE_MIGRATION.md` are superseded by the final state in
`docs/RTIC_ADR.md`.

## Hardware-dependent work still required

The following are architectural seams, not claims of working hardware support:

- **AUDA1777:** implement the board-specific I²C register setup, I²S pinmux,
  clocks, mute/power sequencing, and DMA backend. The current tree has no
  authoritative AUDA1777 register source or confirmed branchOS board pin assignment.
- **PDM microphones:** bind the Ambiq PDM HAL/NSX audio module to confirmed
  pins and DMA buffers, then feed its half/full callbacks into
  `native_mailbox_push_from_isr()`.
- **MP3 encode and DSP chain:** the owned lib-mp3 C ABI (ADR 0005) is linked
  and driven one bounded call per native hand-off from littlefs `/audio.index`;
  encoding, FIR/limiter/mixer stages and device-cycle timing remain unproven
  hardware work.
- **USB Audio Class:** the AmbiqSuite TinyUSB snapshot and Apollo5 device
  controller source are in `third_party/tinyusb`. UAC2 descriptors, isochronous
  feedback/clock policy, and board USB PHY validation are intentionally
  build-gated.
- **Storage:** eMMC/littlefs and `/audio.index` are mounted at boot; ID3 parsing
  (owned lib-id3 C ABI, ADR 0005, host-proven) and a persistent journal remain
  unproven on hardware.
- **Physical panel:** add the exact panel transport and timings after the
  240×240 part is selected. NemaGFX already renders the product-sized
  framebuffer independently of that choice.

## Runtime split

```text
RTIC hardware tasks (run-to-completion, four sources only)
  +-- native mailbox hand-off (SOFTWARE0, IRQ 92)
  |      ISR producers -> fixed SPSC mailbox -> one bounded decode per hand-off
  |      /audio.index -> kin_asset_lookup -> lib-mp3 -> codec vtable -> I2S0 DMA
  +-- UI tick (SysTick, 30 Hz)
  |      UI source tick -> WAMR sketch -> capability API -> NemaGFX -> RGB565
  +-- library/housekeeping (STimer compare0, 4 Hz)
  |      service scan / miniBLE poll / CDC and USB medium ownership
  +-- USB completions (SOFTWARE3, IRQ 95)
         TinyUSB CDC + MSC completion work
```

No C task is created and no scheduler heap is used; the only Rust-side state is
static. Hardware details and the one-image decision live in `docs/RTIC_ADR.md`.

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
DTCM. The bounded nsx-core heap (no RTIC allocator), WAMR arena, two 128 KiB
WASM module slots, J-Link upload mailbox, metadata index and frame assets use
Apollo510L shared SRAM; the leafOS bridge, miniBLE/transport archives and the
I2S ring are placed in the shared SRAM `.sram_bss` window. The current Debug
build remains below the existing MRAM and DTCM budgets.
