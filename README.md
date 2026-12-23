# branchOS

**branchOS is the firmware that turns an Ambiq Apollo510D Lite board into a small,
creative music player.** It boots the board, draws a 240×240 interface, plays songs from
a catalogue, and mirrors that interface to a computer or phone over Bluetooth LE.

It exists for two audiences at once: if you are curious about what a pocket music device
can do, the sections below explain it in plain language; if you build embedded systems,
every claim here points at the code, the pin files and the gate that checks it.

## What you can do with it

- **Build and test without a board.** `make setup && make` compiles the firmware; `make
  ci` runs the host tests, lint, image build and memory checks on a laptop or in the
  checked-in dev container.
- **Play from a catalogue.** eMMC/littlefs storage, a song metadata index and the
  owned kin-lib codecs (`lib-mp3`, `lib-id3`, `lib-jpeg`) feed the audio service and
  cover art; host ingest runs the Rust `picauthor`/`picapack`. The image builds and
  the host side is tested; microphone, panel and power timing on real hardware remain
  unproven work (see [STATUS](docs/STATUS.md)).
- **Draw and change the UI live.** NemaGFX renders the 240×240 RGB565 framebuffer. `make
  ui-preview` serves the live framebuffer to a browser on another device; `make
  wasm-reload` swaps in a rebuilt sketch transactionally over J-Link.
- **Take the display wireless.** miniBLE is the single Bluetooth LE host in the one
  scheduled image. It advertises the KDP mirror service so a companion app can see the
  display, and keeps bonds in an MRAM journal. The installed CM4 controller and LE Audio
  are described in [Bluetooth LE](docs/BLUETOOTH.md).

## How it fits the KIN family

branchOS owns the hardware: RTIC tasks, drivers and the WAMR sandbox. The other
repositories supply the layers above it and the libraries it consumes:

- [leafOS](../leafOS) owns UI state and pixels (polar-native UI framework, Shape A
  state model); its C-free tree and `dist/leafos-{core,creative}.wasm` arrive here
  vendored and branchOS hosts them through WAMR — no leafOS C is compiled
  (`AP510_UI_SOURCE=leafos` is refused).
- [kin-graphics](../kin-graphics) supplies the display protocol (KDP), renderer and font
  tools.
- [kin-audio](../kin-audio) supplies playback, queue and catalogue engines.
- [kin-motion](../kin-motion) supplies wheel, ring and scroll input models.
- [kin-wireless](../kin-wireless) supplies the portable BLE and LE-UWB engines.
- [kin-system](../kin-system) supplies the arachnid debug/logging engine.

## Quick start

Software-only work needs Python 3.10+, Git 2.30+, CMake 3.24+, Ninja 1.11+ and the
pinned Arm GNU Toolchain 15.2.Rel1. On Apple Silicon, install the prerequisites with
`make bootstrap-macos`; a dev container is also provided. Then:

```sh
make setup && make          # configure and build the firmware image
make test                   # host C, Rust and Python tests, no board needed
make help                   # the full command list
```

Hardware work additionally needs SEGGER J-Link 9.62 and Ambiq Apollo DFP 1.6.0, a board
with a compatible secondary bootloader, and the CM4 BTDM v1.4 controller already
installed on the chip:

```sh
make setup-hardware
make run                    # build, flash, verify, attach the RTT console
make PROBE=123456789 run    # select a probe explicitly when several are attached
```

The starter sketch lives at `sketches/starter/sketch.c`. The full walkthrough is
[Getting started](docs/GETTING_STARTED.md); the runtime and creative loop are in
[Creative platform](docs/CREATIVE_PLATFORM.md).

## Engineering facts worth knowing

- Four RTIC 2 hardware tasks own the machine: native mailbox hand-off (IRQ 92), UI tick
  (SysTick, 30 Hz), library/USB housekeeping (STimer compare0, 4 Hz) and USB completions
  (IRQ 95). There is no C scheduler and no fallback scheduler image; [RTIC
  ADR](docs/RTIC_ADR.md) is the authority.
- The KDP wire is pinned from `kin-graphics` at `KDP_VERSION`, currently **8**. Gyrfalcon
  is an opt-in software-rasteriser rollback behind `AP510_RENDERER_GYRFALCON` (default
  OFF); NemaGFX is the live panel path. branchOS owns the RGB565 panel sink, not colour
  policy.
- WAMR 2.4.6 is the only runtime: one module pool hosts the pinned leafOS core
  wasm (zero imports, 57 linear-memory pages) and the creative guest, and the
  generated `state_host` codec comes from the KIN-AGENTS contract emitter (drift
  gate in `make check-generated`). The pool is still 224 KiB — sizing it for the
  57-page core is an OPEN item ([STATUS](docs/STATUS.md)). Hot reload validates and
  instantiates the new module before the old one is unloaded. USB-C is MSC + CDC.
- The application links at `0x00410000`; `0x00400000..0x0040ffff` is reserved for the
  bootloader. `make flash` uses the pinned Apollo DFP 1.6.0 `Apollo330P_510L.FLM`
  algorithm and verifies its SHA-256 and layout.
- Tool versions come from `config/tool-versions.json`. Vendored pins are recorded in
  `third_party/PINS.json` and rendered into [PINS](docs/PINS.md): leafOS tag `v0.41.0`
  (commit `9d08d1a`), the five family commits (`f81c278`, `9c2b566`, `e40812d`,
  `62efc91`, `64f39f5`) and WAMR tag `WAMR-2.4.6`. The generated
  pin values have one writer — `python3 tools/check_pins.py --write-doc` / `--write` —
  and a stale value fails `make check-pins`.

## Proof

`make ci` is the local quality gate: it checks tool versions, vendored pins and
generated files, runs lint, host C/Python/Rust tests, links the image, then checks
symbols, memory budgets and stack use. It proves the source and host-side behaviour are
consistent with the recorded contracts. It does **not** claim a hardware run:
[GATES](docs/GATES.md) lists what each step proves and what it deliberately leaves open.

## Licence

AGPL-3.0 for original code — see [LICENSE](LICENSE) and [NOTICE](NOTICE). Vendored trees
under `third_party/` and `vendor/` (AmbiqSuite, WAMR, CMSIS and others) keep their own
licences; AGPL-3.0 does not replace them. Apollo and Ambiq are trademarks of Ambiq
Micro, Inc.; this is not an official Ambiq product.
