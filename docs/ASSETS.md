# ASSETS — where the audio lives, and what resolves an id to it

Status: **the device side is implemented and host-tested; nothing here has run on
a board.** A 32-bit asset id resolves to `audio/<sha256>.mp3` on the eMMC, a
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
audio/<sha256>.mp3      # eMMC: a path under /, in littlefs
                        # R2:   an object key, fetched over HTTPS
```

Nothing maps one to the other. The id becomes that string through
`/audio.index`, and both sides derive it from the same manifest
(`kin-engines/pica/fixtures/catalog.assets.json`, whose `key` field is the string
itself):

| On the device | On R2 |
|---|---|
| `/audio.index` entry `{id, size, sha256}` | the manifest entry |
| littlefs path `audio/<64 hex>.mp3` | object key `audio/<64 hex>.mp3` |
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
| `tests/host/fixtures/catalog.seed.pack` (1,103,671 B, sha `1224dbc8…`) | frozen 16-release golden, no `AUDIO` frame at all | `audio_asset == 0` in all 165 records: the "no audio" / nothing-provisioned branch, answered with `KIN_ASSET_ERR_ID_ZERO` |
| `tests/host/fixtures/catalog.audio.pack` (676,888 B, sha `6d614fa0…`) | verbatim copy of pica's current pack | ten **non-zero** ids that resolve to `audio/<sha256>.mp3`: the catalogue that actually ships |

## 3. `/audio.index` — the device-side manifest

`fixtures/catalog.assets.json` is the authority, but a device cannot parse JSON,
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
entries of `tools/kin_provision.py`'s output for pica's current catalogue, built
in C from a transcription of `fixtures/catalog.assets.json`
(`tests/host/test_asset_store.c:308`). It is 416 bytes — `16 + 40 × 10`, exactly
what the provisioner prints — and its crc is pinned to the value the provisioner
computes for those entries (`0xC1402DF8`, `tests/host/test_asset_store.c:1005`).
So the two implementations of the format are held against each other on the
shipped data, not only on a synthetic pair.

## 4. Provisioning: `tools/kin_provision.py`

The device never writes these files. There is no writer for `/audio.index` and
none for `audio/`, exactly as there is no writer for `/catalog.pica`: the boot
path issues no medium write at all (docs/BOOT.md §4). Everything on the card
arrives through one host pass:

```
tools/kin_provision.py --pack PATH --manifest PATH --audio DIR --out PATH [--mode image|tree]
```

`--mode image` writes a littlefs image with the geometry the firmware mounts
(page 512, block 4096, erase 4096 — derived from `src/storage_emmc.h`'s
`KIN_EMMC_MEDIUM_BLOCK_BYTES` and `KIN_EMMC_LFS_BLOCK_BYTES`); `--mode tree`
writes the same three things as a directory tree, for inspection or for a copier
that understands littlefs. The tree is not a filesystem: a partition that has
never been formatted has no littlefs superblock for a tree to land in, so
transferring the tree onto a card still needs something that speaks littlefs.
`--bytes` sizes the image; the default is derived from the content plus one
megabyte of slack, rounded up to a block.

**The image is not written by Python.** The tool generates a small C program in
its work directory and compiles it against *this repository's*
`third_party/littlefs` and `src/storage_lfs.c`. So the image is formatted by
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
| the pack is not a pica v2 pack | `tools/kin_provision.py:225` |
| the pack's header CRC fails, or its `total_size` is not the file's size | `:237` |
| an id is not the first four bytes of its own sha256 | `:162` |
| an id is 0 | `:166` |
| two entries share an id or a digest | `load_manifest` |
| an asset the manifest names is missing from `--audio` | `:263` |
| an asset's size differs from the manifest's | `:270` |
| an asset hashes to a different digest | `:279` |
| the image is too small for the content (littlefs NOSPC) | `write_image` |
| the read-back does not reproduce what was written | `write_image` |

On the real ten-asset manifest, with pica's fixture pack and audio directory:

```
$ .venv/bin/python tools/kin_provision.py \
    --pack ../kin-engines/pica/fixtures/catalog.seed.pack \
    --manifest ../kin-engines/pica/fixtures/catalog.assets.json \
    --audio ../kin-engines/pica/fixtures/audio/mp3 \
    --out build/provision-demo/pack.img --expect-pack-bytes 676888
kin_provision: pack 676888 B, manifest 416 B, 10 assets 56683742 B, 57361046 B of content
kin_provision: image capacity 58413056 B (derived; use --bytes to override)
kin_provision: image at build/provision-demo/pack.img (58413056 B), 57361046 B read back and compared byte for byte
```

2.4 s on this host for 56.7 MB of audio. Two numbers fall out of that, and both
matter to the firmware:

* **the partition has to hold 56.7 MB of audio.** `KIN_EMMC_PARTITION_BYTES`
  defaults to 4 MiB (`src/storage_emmc.h`), which holds the pack and the log and
  *not* the shipped ten assets. A card provisioned with this set needs at least
  58,413,056 B, i.e. `-DKIN_EMMC_PARTITION_BYTES=58413056` (the image size, a
  whole number of 4 KiB blocks: 14,261). With the 4 MiB default every asset
  lookup is `KIN_ASSET_ERR_NOENT`, which is the honest answer to "the bytes are
  not on this card", not a bug.
* **the manifest is 416 bytes for ten assets** — `16 + 40 × 10`, which is what a
  catalogue of 213 records with audio would cost as `16 + 40 × 213 = 8,536 B`.

The pass ends at a file on a host. **Nothing in this tree writes that file onto
the card**: `tools/ap510l_flash.py` programs the firmware image through J-Link,
not a filesystem image, and there is no raw block writer over SDIO and no MSC
export in this template. Building the image and delivering it are two different
jobs, and only the first one is done (docs/BOOT.md §4.1, §5).

### Verification is a read-back, not a checksum of what we meant to write

`--mode tree` re-opens every file it wrote and re-hashes it.
`--mode image` mounts the image again through the same compiled helper, streams
every file back out, and compares the bytes against the staging tree
(`tools/kin_provision.py:695`). A writer that silently truncated a file, or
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
   format, not a transcript: it needs a partition holding 58,413,056 B (§4), and
   **no board has printed it** (§6);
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

**What the firmware does not yet do** is call `kin_asset_lookup` from a playback
queue: `src/catalog_mount.h`'s row struct carries no `audio_asset` field, so the
pack's id is not exposed above the catalog reader in this tree. The gate exists
and is exercised at boot; the call site belongs to the playback stage, and this
document does not claim it exists.

## 6. What is unproven without hardware

Nothing in §4 or §5 ran on a board. The host suite proves the translation, the
refusals and the format; it cannot prove the medium.

| Unproven | Why a host cannot show it | What would settle it (or what did) |
|---|---|---|
| **Real eMMC read timings** for a 7.4 MB asset | the host RAM fake has no command latency and no busy signalling | a probe with SWO timestamps around a streaming read of one asset |
| **Streaming latency** — whether one 512-byte page per read keeps a decoder fed | a host loop returns in microseconds; an eMMC read is a command round trip plus transfer, and the decoder's buffer budget is not measured here | the playback stage's own timing, with a real decoder and a real card |
| **Throughput**, i.e. how much of 44.1 kHz stereo 128 kbps (16 KiB/s) a page-at-a-time read actually sustains | nothing in this tree measures bytes per second on the device | a HIL run: `kin_asset_read` in a loop with timestamps |
| **Endurance** — how a provisioned card ages | a RAM fake never wears out, and the module exposes no erase or health data | vendor datasheet plus a long-running device; not measurable here |
| **A tuned image size** — whether 58.4 MB is right for the card actually fitted | `nsx-emmc` v0.0.1 does not parse the card's CSD, so capacity is a build knob (docs/BOOT.md §3) | the module reporting `block_count`, then re-provisioning at the reported size |
| **That the committed test pack carries asset ids** | `tests/host/fixtures/catalog.seed.pack` (1,103,671 B, 165 records) predates the `AUDIO` frame: measured, it carries **no** `AUDIO` frame at all, and `audio_asset == 0` in all 165 (core offset 30, pica `docs/FORMAT_V2.md` §6) | **settled — no hardware needed.** `tests/host/fixtures/catalog.audio.pack` is a verbatim copy of pica's current pack (676,888 B, sha `6d614fa0…`), and its ten records declare exactly the ten manifest ids: `tests/host/test_catalog_mount.c:510` walks every record, `tests/host/test_asset_store.c:865` resolves one of them to bytes |

Until the rest are answered the correct reading is: **the id rule, the manifest
format, the refusal paths, the streaming read and the provisioning pass are
implemented and tested on a host; the medium is not.**

## 7. Reproducing this

```
cd ~/Desktop/FIRMWARE/AP510DL_TEMPLATE
cmake --preset host-debug && cmake --build --preset host-debug
ctest --preset host-debug -R asset_store --output-on-failure     # 135 checks
.venv/bin/python tools/kin_provision.py --pack ... --manifest ... --audio ... --out ...
```

The test prints the manifest geometry, the RAM the store adds (`32 B` plus the
caller's page-sized buffer), the two fixture assets it provisions and resolves,
and every refusal above by name. Part B then does the same against the catalogue
that ships: it mounts `tests/host/fixtures/catalog.audio.pack`, reads a record's
`AUDIO` frame, writes the 416-byte ten-entry manifest the provisioner writes,
provisions the smallest of the ten assets at its declared 2,109,902 B, resolves
that record's id and reads every byte back. The provisioning run prints the
content it staged, the capacity it derived and the bytes it read back and
compared.
