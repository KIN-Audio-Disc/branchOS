# Vendored third-party components

| Directory | Source | Version/pin | Purpose |
| --- | --- | --- | --- |
| `leafos/` | `two1zero3/leafOS` | tag `v0.14.0`, commit `1e8093453f17b0aea2dbd2950eae48736b6a99d5` | The deterministic OS core the platform provides ports to |
| `kin-graphics/` | `KIN-Audio-Disc/kin-graphics` | commit `155f6c4d08fe10abdc2dda0f8bdb34d9adfec596` | Colour rasteriser (gyrfalcon), KDP op table, morpho, sepia and shared |
| `kin-audio/` | `KIN-Audio-Disc/kin-audio` | commit `9c2b5663892bf67b1cac1d093fc8ec2c63ac1435` | noctilio DSP, pica catalog/audio (Rust picapack/picauthor), weaver, luscinia; no Python codec tools |
| `kin-motion/` | `KIN-Audio-Disc/kin-motion` | commit `e40812db6f265e3796aec06b6061c92cd14fb0c8` | nautilus motion engine |
| `kin-wireless/` | `KIN-Audio-Disc/kin-wireless` | commit `62efc91e25ae5960a73245ea1ffdc9da2bd35266` | minible BLE host and miniuwb engine |
| `kin-system/` | `KIN-Audio-Disc/kin-system` | commit `64f39f5c1d794c04772029e3ab39258a1e3fcb12` | arachnid logging engine |
| `kin-engines/` | compatibility only | symlinks | Tracked symlinks into the five family trees above, preserving existing CMake/test paths; no vendored bytes |
| `ThinkSi/` | AmbiqSuite 5.1.0 supplied with this project | Apollo510 NemaGFX archive and HAL | GPU rendering |
| `tinyusb/` | AmbiqSuite 5.1.0 supplied with this project | Ambiq Apollo5 snapshot | Future composite UAC2 + vendor transport |
| `wamr/` | Bytecode Alliance `wasm-micro-runtime` | tag `WAMR-2.4.6`, commit `0fa421193212b3fb45c7f59ec53662cc2851fcc7` | Embedded WASM interpreter |

The codec engines are **not** vendored here: `lib-id3`, `lib-jpeg` and
`lib-mp3` are the owned kin-lib crates reached through the `lib_*` C ABI
(ADR 0005). They are path dependencies of `rust/rtic` (so the image still links
one Rust archive, `libap510_rtic.a`) and the host tests link kin-lib's
`libkincapi.a` facade; the sibling kin-lib checkout is pinned in CI at
`70306ed605794a612a6bb119c669acf997da970a`. The old vendored `dr_libs` copy
(`dr_mp3.h`) and the in-tree `src/id3.c`, `src/kdp_jpeg_{decode,encode}.c`
were removed with that cutover. See [../docs/PINS.md](../docs/PINS.md).

The branchOS Rust host tools (`rust/tools`: `catalog-ingest`, `kin-provision`,
`provision-emmc`) link the same sibling kin-lib crates by relative path
(`../../../kin-lib/crates/lib-{id3,json,sha256,utf,deflate}`). The pica tools
they call live in the pinned `kin-audio/` tree at
`third_party/kin-audio/pica/tools/rust` (`picauthor`, `picapack`), whose own
path dependencies expect `kin-lib` at `third_party/kin-lib`; `catalog-ingest`
materialises that relative symlink at run time from the sibling checkout
(gitignored, never tracked) and fails closed when it is missing. Build products
go under `build/host-tools-rust/`, never into `third_party/`.

The leafOS, five family and WAMR rows are *pinned* and byte-verified:
`third_party/PINS.json` records every file's git blob sha, `python3
tools/check_pins.py` (also the `make check-pins` leg of `ci`) checks them, and a
file in those trees is never edited here — change it upstream and re-vendor.
The `kin-engines/` row is only compatibility symlinks and is not a pin.
See [../docs/PINS.md](../docs/PINS.md).

Each component retains its upstream/vendor license and notices. The WAMR and
TinyUSB trees include their license files. ThinkSi/Ambiq source files and
prebuilt libraries carry their applicable notices; redistribution must follow
the AmbiqSuite and Think Silicon terms supplied with the SDK.
