# ASSETS — where the audio lives, and what resolves an id to it

Status: **the device side is implemented and host-tested; nothing here has run on
a board.** A 32-bit asset id resolves to `audio/<sha256>.<ext>` on the eMMC, a
missing asset is a named refusal, and a host tool now provisions the pack, the
manifest and the bytes. What is *not* proven is the medium: real eMMC read
timings, streaming latency and endurance are in §6, unmeasured.

## 1. The problem, in one line

The pack carries an id and nothing else. `audio_asset` in a record's fixed core —
and again in its `AUDIO` frame — is a `u32`, and pica's rule for it is a content
address, not a row number:

```
asset = int(sha256[0:8], 16)          # first four digest bytes, big-endian
0                                       # reserved: "no audio"
```

(kin-engines/pica `docs/AUDIO.md` §4.) So the firmware has a 32-bit number and
needs 7.4 MB of MP3. Three things are needed to close that gap, and this document
covers all three: a rule that turns the number into a *name* (§2), a manifest that
says which names exist and how long they are (§3), and a provisioning pass that
puts them on the media before the device boots (§4).

## 2. ONE KEY, TWO MEDIA

The key that names the bytes is the **same string** on the board's eMMC and in the
website's R2 bucket:

```
audio/<sha256>.<ext>    # eMMC: a path under /, in littlefs
                        # R2:   an object key, fetched over HTTPS
```

The extension is the codec's (ADR 0007 §2 / pica `CATALOG.md` §7.7):
mp3→`mp3`, wav→`wav`, flac→`flac`, aac→`aac`, opus→`opus`, vorbis→`ogg`,
alac→`m4a`. The manifest `key` stays the authority: the provisioner writes and
reads the file at that key, and the device probes the allowed extension set in
that fixed order because the frozen 40-byte `/audio.index` entry carries
`{id, size, sha256}` and no extension. `KIN_ASSET_PATH_MAX` remains 76
(`audio/` 6 + 64 hex + `.` + longest ext 4 + NUL).

Nothing maps one to the other. The id becomes that string through
`/audio.index`, and both sides derive it from the same manifest
(`kin-engines/pica/fixtures/catalog.assets.json`, whose `key` field is the string
itself):

| On the device | On R2 |
|---|---|
| `/audio.index` entry `{id, size, sha256}` | the manifest entry |
| littlefs path `audio/<64 hex>.<ext>` | object key `audio/<64 hex>.<ext>` |
| `src/asset_store.c` resolves id → path (`kin_asset_lookup`) | the store's catalogue resolves id → signed URL |

That is the whole reason the id is a digest prefix rather than a row number: a
row number would need a translation table on both sides, and a digest prefix
cannot be renamed without renaming the file.

The name is 74 characters (`6 + 64 + 4`), and `KIN_LFS_PATH_MAX` is 96
(`src/storage_lfs.h`): every path this tree builds or opens is bounded by a
constant, and `kin_lfs_stream_open` refuses anything longer
(`src/storage_lfs.c:848`).

Two host fixtures sit behind the claims in this document, and **neither is a live
catalogue** — a device reads `/catalog.pica`, and both files are committed host
data (docs/CATALOG.md §1):

| Fixture | What it is | What it proves here |
|---|---|---|
| `tests/host/fixtures/catalog.seed.pack` (676,908 B, sha `a3b960ea…`) | verbatim copy of pica 3.0.0's `fixtures/catalog.seed.pack` (wire v3, single 12-byte `AUDIO` frame) | ten **non-zero** ids that resolve to `audio/<sha256>.mp3`: the shipped catalogue fixture, mounted by the C reader tests |
| `tests/host/fixtures/catalog.none.pack` (361 B, sha `fe62651a…`) | pica 3.0.0 `picapack` wire v3 NONE pack (explicit NONE `AUDIO` frames) | `audio_asset == 0` in all three records: the "no audio" / nothing-provisioned branch, answered with `KIN_ASSET_ERR_ID_ZERO` |

### The AUDIO frame (pica 3.0, wire v3)

pica 3.0's pack header carries wire version **3**; v2 packs are refused by name.
A record's decoder parameters come from exactly one `AUDIO` frame (`0x000A`)
with a 12-byte little-endian payload (ADR 0007 §2):

| Offset | Size | Field | Rule |
|---:|---:|---|---|
| 0 | 2 | `codec` u16 | 0 = NONE; 1 MP3, 2 WAV PCM, 3 FLAC, 4 AAC, 5 Opus, 6 Vorbis, 7 ALAC |
| 2 | 1 | `channels` u8 | 0 for NONE; 1..2 for codecs 1..7 |
| 3 | 1 | `bits_per_sample` u8 | 0 for NONE; legal bits per codec (table below) |
| 4 | 4 | `sample_rate` u32 | 0 for NONE; > 0 for codecs 1..7 |
| 8 | 4 | `asset` u32 | 0 for NONE; != 0 and == core `audio_asset` for codecs 1..7 |

| Codec | Value | `bits_per_sample` | Key extension |
|---|---:|---|---|
| NONE | 0 | 0 (all metadata zero) | — |
| MP3 | 1 | 16 | `.mp3` |
| WAV PCM | 2 | 8 / 16 / 24 / 32 | `.wav` |
| FLAC | 3 | 8 / 16 / 24 | `.flac` |
| AAC | 4 | 16 | `.aac` |
| Opus | 5 | 16 | `.opus` |
| Vorbis | 6 | 16 | `.ogg` |
| ALAC | 7 | 16 / 24 / 32 | `.m4a` |

The frame is non-repeatable: a second `AUDIO` frame in one record is refused.
Malformed or self-inconsistent fields — codec outside 0..7, a bit depth illegal
for the codec, zero rate or asset on codecs 1..7, NONE with non-zero metadata,
an asset not equal to the core `audio_asset` — are refused. The retired `0x000B`
frame and the old 10-byte `AUDIO` payload are refused by name; there is no
fallback or preference order. `rust/tools` `catalog-ingest`'s frame walk
(`pack::parse_pack_audio`) and its tests enforce all of this before an image is
published. Both committed fixtures are
wire v3 packs: `catalog.seed.pack` carries ten explicit 12-byte MP3 `AUDIO`
frames with non-zero ids, `catalog.none.pack` carries three explicit 12-byte
NONE frames with core `audio_asset` 0; the C reader and host walk mount and
parse both, and no v2 pack remains in the tree.

## 3. `/audio.index` — the device-side manifest

The pica fixtures/catalog.assets.json manifest is the authority, but a device cannot parse JSON,
and it cannot hold a lookup table in RAM for a 213-record catalogue. So the
provisioner compacts the manifest into one small file and the device reads
entries from it on demand.

16-byte header, then 40 bytes per entry, little-endian, pinned in
`src/asset_store.h` (the constants and three `_Static_assert`s at
`src/asset_store.h:122`):

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | magic `'K','A','U','D'` |
| 4 | 2 | version, `1` |
| 6 | 2 | entry size, `40` |
| 8 | 4 | count, `1..512` |
| 12 | 4 | CRC-32/IEEE over the entry bytes only |
| 16 | 40 × n | entries: `id u32`, `size u32`, `sha256[32]` |

Three rules make it decidable, and the device *refuses* rather than repairing
(`kin_asset_store_bind`, `src/asset_store.c:187`):

1. **the file is exactly `16 + 40 × count` bytes** — a tail is as wrong as a
   short file (`src/asset_store.c:243`);
2. **the CRC matches** — otherwise a flipped bit changes a size and the device
   would refuse the asset for the wrong reason;
3. **entries ascend strictly by id, no id is 0, and each id is its own digest's
   first four bytes, big-endian** (`src/asset_store.c:265`). Ascending order is
   what makes a lookup a binary search over the media instead of a walk; the
   id/digest agreement is AUDIO.md §4's rule, checked on the device instead of
   trusted from the host that wrote it.

Why a file and not a table in RAM: ten assets cost 416 bytes of media and 32
bytes of `.bss` (`kin_asset_store_t`, `src/asset_store.h:137`), and a look-up
opens the index, reads 40 bytes, and closes it. The alternative — the manifest
in `.bss` — grows with the catalogue and has to be re-provisioned when it
changes.

The wire format has a committed golden: `tests/host/test_asset_store.c:111` is a
96-byte `/audio.index` for two synthetic assets, written out byte for byte
(`crc 0x173FDF68`). The test binds a store to it and resolves both ids, so a
change on either side of the format — the tool's writer or the device's reader —
fails before any other check can pass for the wrong reason.

There is a second manifest in the same test, and it is the real one: the ten
entries of `kin-provision`'s output for pica's current catalogue, built
in C from a transcription of pica's fixtures/catalog.assets.json
(`tests/host/test_asset_store.c:308`). It is 416 bytes — `16 + 40 × 10`, exactly
what the provisioner prints — and its crc is pinned to the value the provisioner
computes for those entries (`0xC1402DF8`, `tests/host/test_asset_store.c:1005`).
So the two implementations of the format are held against each other on the
shipped data, not only on a synthetic pair.

## 4. Provisioning: `kin-provision` (`rust/tools`)

The device never writes these files. There is no writer for `/audio.index` and
none for the on-card audio/ tree, exactly as there is no writer for `/catalog.pica`: the boot
path issues no medium write at all (docs/BOOT.md §4). Everything on the card
arrives through one host pass:

```
kin-provision --pack PATH --manifest PATH --audio DIR --out PATH [--mode image|tree]
```

(The Rust host tool lives in `rust/tools`; `make host-tools` builds the three
binaries into `build/host-tools-rust/debug/`.)

`--mode image` writes a littlefs image with the geometry the firmware mounts
(page 512, block 4096, erase 4096 — derived from `src/storage_emmc.h`'s
`KIN_EMMC_MEDIUM_BLOCK_BYTES` and `KIN_EMMC_LFS_BLOCK_BYTES`); `--mode tree`
writes the same three things as a directory tree, for inspection or for a copier
that understands littlefs. The tree is not a filesystem: a partition that has
never been formatted has no littlefs superblock for a tree to land in, so
transferring the tree onto a card still needs something that speaks littlefs.
`--bytes` sizes the image; the default is derived from the content plus one
megabyte of slack, rounded up to a block.

**The image is not written by Rust either — littlefs is not re-implemented.**
The tool generates a small C program in its work directory and compiles it with
the host C compiler against *this repository's* `third_party/littlefs` and
`src/storage_lfs.c`. So the image is formatted by
`kin_lfs_format` and the pack is written by `kin_lfs_catalog_write` — the
firmware's own calls, including the read-only rule for the catalog — with the
audio files and the manifest written through the same littlefs. The image cannot
drift from the firmware's format, because it *is* the firmware's code, built for
the host.

### What it refuses

Each refusal exits nonzero with the reason on one line; none of them "fixes" its
input:

| Refusal | Where |
|---|---|
| the pack is not a pica v3 pack (v2 is refused by name) | `provision::read_pack` |
| the pack's header CRC fails, or its `total_size` is not the file's size | `provision::read_pack` |
| an id is not the first four bytes of its own sha256 | `manifest::load_manifest` |
| an id is 0 | `manifest::load_manifest` |
| two entries share an id or a digest | `manifest::load_manifest` |
| an asset the manifest names is missing from `--audio` | `provision::collect_audio` |
| an asset's size differs from the manifest's | `provision::collect_audio` |
| an asset hashes to a different digest | `provision::collect_audio` |
| the image is too small for the content (littlefs NOSPC) | `provision::write_image` |
| the read-back does not reproduce what was written | `provision::write_image` |

All of them live in `rust/tools/src/{provision,manifest}.rs` and are pinned by
the vectors in `rust/tools/tests/test_audio_paths.rs`.

On the real ten-asset manifest, with pica's fixture pack and audio directory:

```
$ build/host-tools-rust/debug/kin-provision \
    --pack third_party/kin-audio/pica/fixtures/catalog.seed.pack \
    --manifest third_party/kin-audio/pica/fixtures/catalog.assets.json \
    --audio third_party/kin-audio/pica/fixtures/audio/mp3 \
    --out build/provision-demo/pack.img --expect-pack-bytes 676908
kin_provision: pack 676908 B, manifest 416 B, 10 assets 56683742 B, 57361066 B of content
kin_provision: image capacity 58413056 B (derived; use --bytes to override)
kin_provision: image at build/provision-demo/pack.img (58413056 B), 57361066 B read back and compared byte for byte
```

That run let the capacity be derived (58,413,056 B, just over the content); the
delivery path does not — it passes `--bytes` from the build's geometry so the
image is exactly the partition (§4.1).

2.4 s on this host for 56.7 MB of audio. Two numbers fall out of that, and both
matter to the firmware:

* **the partition has to hold 56.7 MB of audio.** The ten assets are
  56,683,742 B and their content — pack, manifest, audio — is 57,361,066 B, so
  the partition must be at least that. `KIN_EMMC_PARTITION_BYTES`
  (`src/storage_emmc.h`) therefore defaults to **67,108,864 B = 64 MiB = 16,384
  littlefs blocks**, an eighth of the fitted 8 Gbit card, which holds that
  content with room for the log and a second pack. The 4 MiB it used to be held
  the pack and the log and *not* the shipped ten assets, so a card provisioned
  with this set answered every asset lookup with `KIN_ASSET_ERR_NOENT` — the
  honest answer to "the bytes are not on this card", which is why the default
  moved rather than the content shrinking. The knob is a CMake option, not a
  source edit: `-DAP510_EMMC_PARTITION_BYTES=<n>` (§4.1).
* **the manifest is 416 bytes for ten assets** — `16 + 40 × 10`, which is what a
  catalogue of 213 records with audio would cost as `16 + 40 × 213 = 8,536 B`.

### 4.1 The chain onto the card, and the one command

A catalogue reaches the device as four links, and only the last one needs a
board:

```
 pica fixtures            kin-provision --mode image (rust/tools)  the MSC LUN
 catalog.seed.pack   ->   littlefs image, formatted and written  ->  raw blocks at
 catalog.assets.json      by the firmware's own kin_lfs_format /      partition offset 0
 audio/<sha256>.<ext>     kin_lfs_catalog_write, for the exact        (/dev/rdiskN)
 /catalog.pica, /audio.index, audio/<sha256>.<ext> geometry the build mounts
```

Those three inputs also come from your OWN folder of music, which is the ingest
path (§4.1.1):

```
music/**.mp3  ->  catalog-ingest (rust/tools)  ->  catalog.pica + catalog.assets.json
                  audio/<sha256>.<ext>         ->  kin-provision --mode image
```

The geometry is one number, in one place. `src/storage_emmc.h` owns it
(`KIN_EMMC_PARTITION_BYTES`, `KIN_EMMC_PARTITION_FIRST_BLOCK`,
`KIN_EMMC_MEDIUM_BLOCK_BYTES`, `KIN_EMMC_LFS_BLOCK_BYTES`); CMakeLists.txt turns
the two layout knobs into compile definitions **and** writes the resolved values
to `<build>/emmc_geometry.json`; and `provision-emmc` (rust/tools) reads that
file rather than restating a page size. So the image the host writes, the partition
the firmware mounts (`derive_geometry`, `src/storage_emmc.c`) and the LUN a USB
host sees (`src/usb_medium.c`) are the same four numbers by construction.

**The one command, with the pinned fixtures as defaults:**

```
build/host-tools-rust/debug/provision-emmc --device /dev/rdiskN
```

It builds the image with `kin-provision --mode image` (in process — the same
library function) using `third_party/kin-audio/pica/fixtures/catalog.seed.pack`,
its sibling catalog.assets.json and its audio/mp3 tree (override with
`--pack/--manifest/--audio`), holds the result to
`<build>/emmc_geometry.json`, blanks the first 16 KiB of the partition to 0xFF
(the two littlefs metadata pairs live there), writes the image at the partition
offset as **raw blocks** — macOS cannot mount littlefs, so there is no
filesystem in this path — and then reads the region back and compares sha256.
A run prints the geometry and where it came from, the image digest, the bytes
written and the digest read off the medium; a mismatch is exit 2, not a warning.

Refused, with the reason named: a missing/stale geometry file; a partition that
is not a whole number of littlefs blocks; an image whose size is not exactly the
partition; a target too small for `offset + partition` ("this is not the board's
LUN"); a target that is not a whole number of medium blocks; and a read-back
digest that differs. Without a board the same command is exercisable:
`--device build/provision-demo/lun.img` (a file stands in for the raw LUN) or
`--dry-run` (build, verify, write nothing).

Measured on this host, 2026-11-13, with the defaults above:

```
kin_provision: pack 676908 B, manifest 416 B, 10 assets 56683742 B, 57361066 B of content
provision_emmc: geometry ... partition 67108864 B at medium block 0 (offset 0 B),
                page 512, block 4096, 16384 littlefs blocks
provision_emmc: image build/provision-demo/catalog.img (67108864 B) sha256 b5cef7b9…
provision_emmc: wrote 67108864 B at offset 0 — sha256 b5cef7b9…
provision_emmc: read back 67108864 B — sha256 b5cef7b9… (matches)
```

That run used a file target. **The board end is unproven** — see §6.

### 4.1.1 Ingest: a folder of music, one command

```
make catalog-ingest MUSIC=~/Music OUT=build/catalog
# equivalently:
build/host-tools-rust/debug/catalog-ingest --music ~/Music --out build/catalog
```

`catalog-ingest` (Rust, `rust/tools`) reads the folder, derives one picauthor
JSONL master (`pica-master-jsonl` v1) from the files' own tags, and then hands
**every format decision to the vendored Rust pica tools**
(`third_party/kin-audio/pica/tools/rust`) — it writes no second packer and no
second manifest, and there is no SQLite, no `--db` and no Python in the chain:

| Step | Who writes the bytes |
|---|---|
| tags (`lib-id3`) + frame-walked duration from each MP3 | `catalog-ingest` (the only part no pica tool does) |
| rows (JSONL) -> `master.jsonl` | vendored `picauthor --master M import`, then `check` |
| `master.jsonl` -> `catalog.pica` | vendored `picauthor --master M pack -o catalog.pica` |
| `master.jsonl` -> `catalog.assets.json` | vendored `picauthor --master M manifest --no-art-write --allow-missing-art <ids>` |
| `audio/<sha256>.<ext>` | a copy (or an ffmpeg transcode) of the source bytes, named by their digest and the codec's extension |
| pack + manifest + audio -> `catalog.img` | `kin-provision --mode image` |

The manifest is **generated, not invented**: `picauthor manifest` derives it
from the master, and the pack comes from the same master through
`picauthor pack`. One master, two consumers, so a record's `AUDIO` frame asset
id and the manifest's asset id cannot disagree — both are
`int(sha256[0:8], 16)` (`master::content_asset_id`, pica `docs/AUDIO.md` §4).
The vendored `picauthor` reproduces the committed
`third_party/kin-audio/pica/fixtures/catalog.seed.pack` byte for byte, which is
the byte-parity anchor `rust/tools/tests/test_cli.rs` pins.

What it refuses, by name, leaving `--out` exactly as it found it (everything is
built in a scratch directory beside it and moved in only after the image
verified): a non-MP3 without `--transcode` (the device decodes minimp3 only, so
the refusal prints the ffmpeg line that would convert it); a file whose tags
state no title/artist/album; an MP3 whose frames cannot be walked to exactly the
end of the stream (a truncated file states a duration it does not hold); a
digest of `00000000` (asset id 0 is "no audio"); the same digest twice; two
tracks claiming one track number.

Determinism holds end to end: re-running on the same folder produced a
byte-identical pack (`4d1c5da9…`), manifest and image.

**Cover art is not ingested.** A music folder has no release sleeves, and the
packer's cover channel is a hash-derived stand-in rather than a sleeve (pica's
`cover_source`: "hash-derived stand-in, not a sleeve"). Every release is
therefore passed to the manifest as deliberately artless
(`--allow-missing-art`, the pin's own stated-decision flag): the pack carries
`art_count == 0` and a device renders its text placeholder. Real art is an
authoring job for `picauthor art-publish`, not an ingest job.

**Unproven:** this has been run on synthetic MP3s (and on a tagged FLAC through
`--transcode`), not on a real music library; the MSC copy of a fresh image is
unproven on hardware (§6); and `kin-provision` is exercised here with
resources it just generated rather than only the pinned fixtures.

### 4.2 Mass storage has its own build option

MSC used to be reachable only under `AP510_ENABLE_USB_AUDIO`, an option whose
name says audio and whose CMake path is a `message(FATAL_ERROR)` stub for the
UAC2 work. A host drive does not need UAC2, so it has its own switch:

```
cmake -S . -B build/leafos-msc -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/nsx/toolchains/arm-none-eabi-gcc.cmake" \
  -DAP510_UI_SOURCE=leafos -DAP510_ENABLE_USB_MSC=ON
cmake --build build/leafos-msc
```

`AP510_ENABLE_USB_AUDIO` is unchanged and still refuses to configure; turning
both on fails in that stub, on purpose. `AP510_ENABLE_USB_MSC=OFF` (the default)
builds no TinyUSB object, creates no USB task and leaves the boot log untouched.

### Verification is a read-back, not a checksum of what we meant to write

`--mode tree` re-opens every file it wrote and re-hashes it.
`--mode image` mounts the image again through the same compiled helper, streams
every file back out, and compares the bytes against the staging tree
(`provision::write_image` in `rust/tools/src/provision.rs`). A writer that
silently truncated a file, or
littlefs losing a block, fails the run rather than the boot.

What the device does with the manifest afterwards is the other half of the same
check: `kin_asset_verify` stats every entry at boot (§5), so presence and length
are checked on the medium that will be read, not just on the one that was
written.

## 5. Boot, and the refusals a playback path sees

`assets_boot()` (`src/main.c:135`) runs immediately after `storage_boot()`
(`src/main.c:271`) and does four things, all of them bounded:

1. **bind** — `kin_asset_store_bind` validates `/audio.index` completely and
   leaves the store unbound on any refusal (`src/main.c:148`);
2. **verify** — `kin_asset_verify` stats every entry and reports how many resolve
   (`src/main.c:155`). The line for a card carrying all ten assets is
   `assets: 10 of 10 resolve, 512 B stream buffer, 416 B manifest` — that is the
   format, not a transcript: it needs a partition holding the 57,361,066 B of
   content — the 64 MiB default does (§4) — and **no board has printed it** (§6);
3. **resolve one** — `kin_asset_lookup` on the lowest id, which is the same call
   a playback path makes (`src/main.c:177`);
4. **read the first 64 bytes** — `kin_asset_read_begin` / `kin_asset_read` /
   `kin_asset_read_end` (`src/main.c:183`, `:186`, `:187`), which is the difference between "the
   directory entry exists" and "the bytes come back".
None of the four halts, and none of them is silent. Each refusal is a name on
the console — `KIN_ASSET_ERR_NO_INDEX`, `KIN_ASSET_ERR_INDEX`,
`KIN_ASSET_ERR_NOENT`, `KIN_ASSET_ERR_SIZE`, … — and the store's statuses are
what a caller above gets:

| State | Status | Meaning |
|---|---|---|
| id 0 in a record | `KIN_ASSET_ERR_ID_ZERO` | AUDIO.md §4: the record states it has no audio. Refuse playback |
| id not in `/audio.index` | `KIN_ASSET_ERR_UNKNOWN` | the manifest does not describe these bytes |
| id in the manifest, file absent | `KIN_ASSET_ERR_NOENT` | the card was provisioned and lost a file |
| file present, wrong length | `KIN_ASSET_ERR_SIZE` | the bytes are not the ones the manifest describes |
| no `/audio.index` | `KIN_ASSET_ERR_NO_INDEX` | nothing was provisioned |
| manifest malformed | `KIN_ASSET_ERR_INDEX` | magic, version, entry size, count, size, CRC, order, id/digest |
| buffer below one page | `KIN_ASSET_ERR_BUFFER` | the caller's buffer is smaller than the file cache littlefs needs |

The three the boot path exists to surface are the middle three: an id that does
not resolve, names no file, or names a file of the wrong length. Those are the
states that would otherwise become silence at the moment of playback, and they
are `file:line`-checkable ahead of time —
`tests/host/test_asset_store.c:663` (UNKNOWN), `:667` (NOENT), `:680` (SIZE) — and
again on the real catalogue at `:1024` (NOENT before provisioning), `:1033` (the
record's own id resolving) and `:1073`/`:1080` (SIZE on a zero-byte and on a
1,000-byte file). `:994` is the state before the provisioner has ever run: the
pack declares audio, the card has no `/audio.index`, and the answer is
`KIN_ASSET_ERR_NO_INDEX` — a name, not a silent zero.

**The playback stage now makes that call.** `main.c` mounts littlefs and binds
`/audio.index` before the RTIC runtime starts; `system_tasks_start()` hands the
boot store to `audio_player_bind_asset_store()`. `audio_player_load()` parses
the `audio/<64 hex>.<ext>` key (the ADR 0007 §2 extension set), passes its big-endian id to `kin_asset_lookup()`,
and refuses playback unless the returned path matches and the file length is
exact. The owned **lib-mp3** C ABI (`lib_mp3_*`, ADR 0005) then streams through
the one-page reader into the AIC3204 codec vtable and the I2S0 DMA ring — one
bounded decode per native IRQ 92 hand-off.
`src/catalog_mount.h` still has no `audio_asset` field; the playback path reads
the manifest directly rather than guessing a catalog row order.

## 6. What is unproven without hardware

Nothing in §4 or §5 ran on a board. The host suite proves the translation, the
refusals, the format, the image and the raw write path; it cannot prove the
medium or the USB link.

**What a flash can prove, and nothing before it can:**

1. that the Apollo510L USB device port enumerates at all (the TinyUSB Apollo5
   DCD is vendored and links — `build/leafos-msc` is 28 KB larger than the same
   image without it — but the board PHY was never validated against it, which is
   what cmake/TinyUSB.cmake's FATAL_ERROR says about the audio path);
2. that a host mounts the LUN and reads the size the firmware reports: the drive
   must show 67,108,864 B (64 MiB), not the whole 8 Gbit card, which is the
   claim `tud_msc_capacity_cb` now makes from `usb_medium_geometry()`;
3. that a write through the LUN lands where the firmware reads: the boot report
   line `storage: medium=nsx-emmc bind=KIN_EMMC_OK fs=KIN_LFS_OK catalog=…`
   after provisioning is the first evidence the two ends agree;
4. that the ownership handshake runs: `medium: host owns the volume; filesystem
   unmounted` on attach, and `medium: host writes acknowledged; filesystem
   remounted` on release, once, without the device wedging on littlefs'
   single-image caches;
5. that an eject/replug cycle leaves the image intact — the host's own cache is
   flushed at eject, and the firmware's remount is what has to agree with it;
   nothing on a host can exercise that ordering;
6. the eMMC's real capacity, which the module still does not report (`nsx-emmc`
   leaves `block_count` at 0), so the partition remains a build option.

| Unproven | Why a host cannot show it | What would settle it (or what did) |
|---|---|---|
| **Real eMMC read timings** for a 7.4 MB asset | the host RAM fake has no command latency and no busy signalling | a probe with SWO timestamps around a streaming read of one asset |
| **Streaming latency** — whether one 512-byte page per read keeps a decoder fed | a host loop returns in microseconds; an eMMC read is a command round trip plus transfer, and the decoder's buffer budget is not measured here | the playback stage's own timing, with a real decoder and a real card |
| **Throughput**, i.e. how much of 44.1 kHz stereo 128 kbps (16 KiB/s) a page-at-a-time read actually sustains | nothing in this tree measures bytes per second on the device | a HIL run: `kin_asset_read` in a loop with timestamps |
| **Endurance** — how a provisioned card ages | a RAM fake never wears out, and the module exposes no erase or health data | vendor datasheet plus a long-running device; not measurable here |
| **A tuned image size** — whether 64 MiB is right for the card actually fitted | `nsx-emmc` v0.0.1 does not parse the card's CSD, so capacity is a build knob (docs/BOOT.md §3), and `usb_medium_geometry().measured_blocks` is 0 on this board by design rather than by accident | the module reporting `block_count` (then the derivation already takes the smaller of the two), and re-provisioning at the reported size |
| **That the committed test pack carries asset ids** | `tests/host/fixtures/catalog.seed.pack` (676,908 B, 10 records, pica wire v3) carries one explicit 12-byte `AUDIO` frame per record with a non-zero `asset` equal to the core's (core offset 30, pica `CATALOG.md` §6) | **settled — no hardware needed.** The ten records declare exactly the ten manifest ids: `tests/host/test_catalog_mount.c` walks every record, `tests/host/test_asset_store.c` resolves one of them to bytes; `tests/host/fixtures/catalog.none.pack` (361 B) covers the NONE/asset-0 refusal |

Until the rest are answered the correct reading is: **the id rule, the manifest
format, the refusal paths, the streaming read and the provisioning pass are
implemented and tested on a host; the medium is not.**

## 7. Reproducing this

```
cd /Volumes/KIN/FIRMWARE/branchOS
cmake --preset host-debug && cmake --build --preset host-debug
ctest --preset host-debug -R asset_store --output-on-failure     # 195 checks
make host-tools                                                   # the three Rust host binaries
build/host-tools-rust/debug/kin-provision --pack ... --manifest ... --audio ... --out ...
build/host-tools-rust/debug/provision-emmc --dry-run              # image + digest, no write
build/host-tools-rust/debug/provision-emmc --device /dev/rdiskN  # the delivery, needs the board
```

The test prints the manifest geometry, the RAM the store adds (`32 B` plus the
caller's page-sized buffer), the two fixture assets it provisions and resolves,
and every refusal above by name. Part B then does the same against the catalogue
that ships: it mounts `tests/host/fixtures/catalog.seed.pack`, reads a record's
12-byte v3 `AUDIO` frame, writes the 416-byte ten-entry manifest the provisioner writes,
provisions the smallest of the ten assets at its declared 2,109,902 B, resolves
that record's id and reads every byte back. The provisioning run prints the
content it staged, the capacity it derived and the bytes it read back and
compared.
