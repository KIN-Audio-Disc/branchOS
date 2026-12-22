# CATALOG — mounting a pica pack on the device

**Status:** data path only. `src/catalog_mount.c` opens a pack that is already in
storage and hands a row draw its fields. There is no renderer, no quantization
and no UI here — the blit and the panel sink are later stages. Device color
policy has one owner, `site/docs/QUANTIZATION_AUTHORITY.md`; this read path
does not implement a second one.

pica 3.0.0's wire header is version **3**, frozen in pica's `docs/CATALOG.md`
(the format document; §7.6, §11.1). That document is the authority; this one
records what *this* repository does with it. The host ingest (`catalog-ingest`
in `rust/tools`), the provisioner (`kin-provision` / `provision-emmc` in the
same workspace), and the device reader (`src/catalog_mount.c`,
`KIN_CATALOG_VERSION` 3) validate v3 packs and refuse v2 packs by name
(`KIN_CATALOG_ERR_VERSION` on the device). The wire carries one
non-repeatable 12-byte `AUDIO` frame (`0x000A`); the retired 10-byte `AUDIO`
payload and the withdrawn `AUDIO2` (`0x000B`) id do not exist.

---

## 1. Where a pack comes from

**Nothing in this repository writes a pack byte.** A pack is produced by
pica's owned Rust tools, vendored at `third_party/kin-audio/pica/tools/rust`:
`picauthor` (the JSONL master authoring path: `seed`, `check`, `pack`,
`import`, `manifest`, …) and `picapack` (`pack`, `check`). Both run on the
`pica-master-jsonl` v1 master — SQLite and `--db` were dropped from the
authoring path (owner decision 2026-12-21, option C) and are refused by name.
Both own the determinism proof, and the vendored `picauthor` reproduces the
committed `fixtures/catalog.seed.pack` byte for byte (pinned by
`rust/tools/tests/test_cli.rs`).

What this repository owns is the **ingest** around them: the Rust host tools in
`rust/tools` (`catalog-ingest`, `kin-provision`, `provision-emmc`, over the
owned `kin-lib` rlibs — `lib-id3`, `lib-json`, `lib-sha256`, `lib-utf`,
`lib-deflate`). `catalog-ingest` takes a directory of audio, derives the
`pica-master-jsonl` v1 rows that both of pica's consumers read, runs the
vendored Rust `picauthor` on that master, then calls `kin-provision`:

```
music/**.mp3
   |  rust/tools catalog-ingest   (lib-id3 tags + frame-walked duration -> JSONL rows)
   v
master.jsonl (pica-master-jsonl v1)
   |-- picauthor import + check    (the one master, canonicalised)
   |-- picauthor pack              -> catalog.pica        (pica v3, the wire)
   |-- picauthor manifest          -> catalog.assets.json (the manifest)
   v
audio/<sha256>.<ext>               (the bytes, named by digest + codec ext)
   |  rust/tools kin-provision --mode image
   v
catalog.img (littlefs)  ->  MSC copy  ->  eMMC partition  ->  kin_catalog_mount
   ->  rows
```

There is no SQLite, no `--db` and no Python anywhere in that chain. The command,
and the whole of it:

```bash
make catalog-ingest MUSIC=~/Music OUT=build/catalog
# or: build/host-tools-rust/debug/catalog-ingest --music ~/Music --out build/catalog
```

`docs/ASSETS.md` §4.1.1 has the step-by-step table, the refusals and what is
unproven. §9 below is the summary of the same.

The template's own job remains the read side, and it is tested against **two**
real images, both committed DATA (like `tests/vectors/kdp_v8_core.hex`) and both
host fixtures only. Neither is a live catalogue: a device reads `/catalog.pica`
out of its own partition, and no fixture in this repository is shipped to one.

**Fixture A — `tests/host/fixtures/catalog.seed.pack`, the catalogue that
ships.** A **verbatim** copy of pica 3.0.0's `fixtures/catalog.seed.pack`
(kin-audio lane `pica-audio2` at `5da20cd`): 10 releases, 10 records, every
record carrying the single non-repeatable 12-byte `AUDIO` frame (`0x000A`:
codec 1 MP3, channels 2, bits_per_sample 16, sample_rate 44100) and a
**non-zero** audio asset id equal to the core's `audio_asset`.

| | |
|---|---|
| Bytes | 676,908 |
| SHA-256 | `a3b960ea810391a3520a70cfe535839f783cab0448122f60eb827ded7f62d70b` |
| Releases / records | 10 / 10 |
| Strings / vocabulary / roles | 49 / 23 / 2 |
| Release art entries | 10 |
| Record section | 1,150 B |
| `AUDIO` frames | **10 of 10**, explicit 12-byte v3 frames, all `asset != 0` |

This is the image an id→bytes test has to run against, because it is the only
one whose ids are real. `tests/host/test_asset_store.c` mounts it, reads a
record's `AUDIO` frame, and asks the store to resolve the id that record
declares — the same call a playback path makes, on ids nobody typed in by hand.

**Fixture B — `tests/host/fixtures/catalog.none.pack`, the pre-provisioning
refusal branch in v3 form.** Packed with pica 3.0.0's packer (originally the
now-retired Python packer in kin-audio lane `pica-audio2` at `5da20cd`;
the vendored Rust `picapack` reproduces it byte for byte) from the 3-record /
2-release master recorded below, whose tracks declare
`audio_codec: NONE` and `audio: 0`, with no cover rows. v3 emits an explicit
`NONE` `AUDIO` frame (codec 0, channels 0, bits_per_sample 0, sample_rate 0,
asset 0) on every record, and the core's `audio_asset` is 0 — the "refuse
playback, nothing was provisioned" state, answered with
`KIN_ASSET_ERR_ID_ZERO`. It also carries no release-art section
(`art_count == 0`).

| | |
|---|---|
| Bytes | 361 |
| SHA-256 | `fe62651a34806dfaab7e585e903e3bd2ad502375f12f9824010e8df4913194ee` |
| Releases / records | 2 / 3 |
| Strings / vocabulary / roles | 5 / 2 / 2 |
| Release art entries | 0 (no art gap) |
| Record section | 156 B |
| `AUDIO` frames | **3 of 3**, explicit 12-byte v3 `NONE` frames, core `asset == 0` |

Why two fixtures and not one: the branches are different and both matter.
Fixture A proves a real id resolves to `audio/<sha256>.mp3` (the extension set
is ADR 0007 §2's codec map) and that every record carries exactly one 12-byte
`AUDIO` frame whose asset agrees with the core. Fixture B proves the
pre-provisioning refusal (`codec NONE`, `asset 0` → refuse playback,
`KIN_ASSET_ERR_ID_ZERO`) against a real image. The v3 seed pack has only
non-zero audio records, so it cannot carry the refusal branch; the second
fixture is generated by pica's own packer rather than hand-built, so a swapped
pack is caught by the pinned size/sha256 and by `parse_pack_audio`.

Both are committed **DATA**, not toolchain output: the mount must be tested
against the wire and not against a re-implementation of it. Git treats both
fixtures as binary (`* text=auto` detects the NUL bytes and applies no eol
conversion), so a checkout is byte-identical — which is also why `cp` is the
correct way to copy the seed fixture: no packing step, no chance of a different
image.

Section layout of fixture A, as the mount reads it:

| Section | Offset | Bytes |
|---|---:|---:|
| header | 0 | 48 |
| vocabulary table | 48 | 209 |
| credit-role table | 257 | 18 |
| string table | 275 | 1,519 |
| release art (table 364 + pixels 673,600) | 1,794 | 673,964 |
| record section | 675,758 | 1,150 |

Note the shape of that bill: the 10 records cost 1,150 B and the 10 covers cost
674 KB. Art is a release attribute, stored once per release, and it is the
reason the image is 676,908 B — not the music.

### Provenance and ordering

The fixtures are `committed data`, not a mirror of pica's tree. Stated with
measurements, because a golden that silently disagrees with the authority repo is
worse than no golden:

| | fixture A (= pica 3.0.0's seed pack) | fixture B (v3 NONE pack) |
|---|---|---|
| file | `catalog.seed.pack` | `catalog.none.pack` |
| bytes | 676,908 B | 361 B |
| SHA-256 | `a3b960ea…` | `fe62651a…` |
| releases / records | 10 / 10 | 2 / 3 |
| wire version | 3 | 3 |
| release art (`CATALOG.md` §7.5) | present, 10 entries | none (no gap) |
| audio: `AUDIO` frame | one 12-byte frame per record | one explicit 12-byte `NONE` frame per record |
| audio: asset ids | **10 non-zero**, content-addressed, equal to core | all `0`, core `audio_asset` `0` |
| provenance | verbatim copy of pica 3.0.0 `fixtures/catalog.seed.pack` | packed by pica's packer from the master below |

The v3 wire has **one** `AUDIO` frame (`0x000A`, non-repeatable, 12-byte
payload: codec u16 LE 0 NONE, 1 MP3, 2 WAV PCM, 3 FLAC, 4 AAC, 5 Opus,
6 Vorbis, 7 ALAC; channels u8; bits_per_sample u8; sample_rate u32 bare Hz;
asset u32) and no second audio frame. `0x000B` (the withdrawn `AUDIO2` draft)
is unregistered and burned; a v2 pack header is refused by name
(`KIN_CATALOG_ERR_VERSION` in `src/catalog_mount.c`, `PICA_ERR_VERSION` in
pica, and by `rust/tools`' `catalog-ingest` pack walk). The old 10-byte MP3-only `AUDIO`
payload is retired. Legal bit widths per codec are the §7.6 table: MP3 16;
WAV 8/16/24/32; FLAC 8/16/24; AAC 16; Opus 16; Vorbis 16; ALAC 16/24/32.
Codecs 1..7 require channels 1..2, a legal bit depth, rate > 0, asset != 0 and
asset == core `audio_asset`; NONE requires all fields zero and core
`audio_asset` 0. A repeated or malformed frame is refused with no fallback.

Re-derive fixture A (the verbatim one) and re-run the gate:

```bash
cp <kin-audio-lane>/pica/fixtures/catalog.seed.pack \
   tests/host/fixtures/catalog.seed.pack
shasum -a 256 tests/host/fixtures/catalog.seed.pack
# a3b960ea810391a3520a70cfe535839f783cab0448122f60eb827ded7f62d70b
```

Re-derive fixture B with pica 3.0.0's packer from this NONE master:

```json
{
  "format_version": 2,
  "vocabulary": ["ambient", "demo"],
  "roles": ["PRODUCER", "WRITER"],
  "releases": [
    { "id": 1, "title": "No Audio One" },
    { "id": 2, "title": "No Audio Two" }
  ],
  "tracks": [
    { "id": 1, "title": "Nothing Yet", "line": "No One",
      "track_no": 1, "duration_s": 10, "album_id": 1, "artist_id": 11,
      "audio_codec": "NONE", "audio": 0 },
    { "id": 2, "title": "Still Nothing", "line": "No One",
      "track_no": 2, "duration_s": 20, "album_id": 1, "artist_id": 11,
      "audio_codec": "NONE", "audio": 0 },
    { "id": 3, "title": "Nothing Else", "line": "Somebody",
      "track_no": 1, "duration_s": 30, "album_id": 2, "artist_id": 12,
      "audio_codec": "NONE", "audio": 0 }
  ]
}
```

```bash
# the vendored Rust packer (built on the first catalog-ingest run; see
# third_party/kin-audio/pica/tools/rust/README.md)
build/host-tools-rust/pica/release/picapack pack \
   master.none.json -o tests/host/fixtures/catalog.none.pack
shasum -a 256 tests/host/fixtures/catalog.none.pack
# fe62651a34806dfaab7e585e903e3bd2ad502375f12f9824010e8df4913194ee
```

`tests/host/test_catalog_mount.c` pins both images by size
(`check(pack_size == 676908u, ...)` and `check(none_size == 361u, ...)`), so a
swapped fixture fails the gate instead of quietly changing what the numbers in
this document mean.

---

## 2. What the storage vtable must provide

`src/catalog_mount.h:198-202` — `kin_catalog_io_t`:

```c
typedef struct kin_catalog_io {
  int (*read)(void *ctx, uint32_t addr, uint8_t *out, uint32_t len);
  uint32_t (*capacity)(void *ctx);
  void *ctx;
} kin_catalog_io_t;
```

This is the V1 `kin_flash_io_t` shape reduced to the two calls a reader makes.
`write`, `erase` and `erase_size` are deliberately **absent**: the mount is
read-only, and a vtable that cannot write is a vtable that cannot corrupt the
pack.

What an implementation must honour:

1. **Absolute addressing.** `addr` is a device address, not an image offset. The
   mount adds its own `base`, so the same pack works at address 0 (a RAM fake),
   at a partition offset, or in external QSPI.
2. **Bounds honesty.** `capacity` must be the real addressable size. The mount
   checks every read against both the validated image size and `capacity`, and
   refuses rather than probing.
3. **Failure is nonzero.** A failed read returns nonzero and the mount stops
   with `KIN_CATALOG_ERR_IO`; it never retries and never invents bytes.
4. **Small reads must be cheap.** Mounting the seeded pack plus reading its
   first row costs **363 bytes in 116 calls** (measured, §5) — every call is
   2 or 4 bytes of header, table length or core field. A vtable that opens an
   SPI transaction per call will be slow; one that serves from a cache line or
   a memory-mapped window is the right shape. This is a property of the
   vtable's implementation, not of the mount, and the mount does not care which
   it is.

Because the pack is addressed only through this vtable, the *same* code runs
over internal flash, external QSPI and a RAM fake. The host test binds a RAM
fake and never a file (`tests/host/test_catalog_mount.c`); there is no `#ifdef`
anywhere between them.

---

## 3. Mounting

`kin_catalog_mount(kin_catalog_io_t io, uint32_t base, kin_catalog_t *cat)`
(`src/catalog_mount.c:214-332`) validates before it exposes anything:

1. the device is at least header-sized at `base`;
2. magic is `PICA`;
3. version is 3 (a v2 pack is refused with `KIN_CATALOG_ERR_VERSION`);
4. header size is 48;
5. header CRC32 over bytes `[0, 44)`;
6. `flags` and `reserved` are zero;
7. `vocab_off == 48` and the sections are ordered
   (`vocab < roles < strings < records`);
8. the declared image size fits inside the device's capacity;
9. the string table's own `u32` count prefix agrees with the header, and every
   entry walks to an end inside the record section;
10. the release art table's count fits the gap it lives in.

On success `*cat` holds offsets and counts. On **any** refusal `*cat` is zeroed
first (`src/catalog_mount.c:231-233`), so a refused mount cannot leak a
half-validated state into a later read: every reader below reports
`KIN_CATALOG_ERR_UNMOUNTED` rather than reading whatever the device holds.

### Refusal statuses

| Status | Meaning |
|---|---|
| `KIN_CATALOG_ERR_IO` (-1) | the device's `read` returned nonzero |
| `KIN_CATALOG_ERR_ARG` (-2) | NULL vtable, NULL `read`/`capacity`, NULL out with cap != 0 |
| `KIN_CATALOG_ERR_MAGIC` (-3) | not a pack: magic bytes wrong |
| `KIN_CATALOG_ERR_VERSION` (-4) | a pack, but not v3 (including a v2 pack) |
| `KIN_CATALOG_ERR_HEADER` (-5) | header size, flags, reserved or a count lies |
| `KIN_CATALOG_ERR_TRUNCATED` (-6) | the device is shorter than the image claims |
| `KIN_CATALOG_ERR_BOUNDS` (-7) | section offsets out of order, or a section runs past its neighbour |
| `KIN_CATALOG_ERR_CRC` (-8) | header CRC mismatch |
| `KIN_CATALOG_ERR_EMPTY` (-9) | well-formed, but zero records |
| `KIN_CATALOG_ERR_UNMOUNTED` (-10) | nothing mounted: no record is reachable |
| `KIN_CATALOG_ERR_SMALL` (-11) | caller buffer too small; nothing was written |
| `KIN_CATALOG_ERR_MISSING` (-12) | no such record index or string id |

`kin_catalog_status_name()` (`src/catalog_mount.c:173-205`) returns these as
stable strings for logs and test output, and never returns NULL.

---

## 4. Reading a row

`kin_catalog_row_at()` / `kin_catalog_first_row()` (`src/catalog_mount.c:401-479`)
expose the fixed core (`CATALOG.md` §6) — what every row draw needs and nothing
more:

| Field | Source | Note |
|---|---|---|
| `id` | core +0 | recording id |
| `track_no` | core +12 | position within the release |
| `duration_s` | core +14 | whole seconds |
| `album_id` | core +18 | the release this track belongs to |
| `title` | string `title_sid` | **canonical UTF-8** |
| `line` | string `line_sid` | **the ASCII fold** |

The line is the fold on purpose: the line is what a narrow font blits, and
folding belongs on the write side where it is stored once rather than on every
device that draws it.

**No whole-pack read.** Records are variable length, so resolving record *n*
walks *n* cores and their frame headers — each frame is skipped by its `u16`
size, which is the format's forward-compatibility rule and also why an unknown
frame id is never an error. Nothing is buffered beyond one 36-byte core.
`kin_catalog_t` is **80 bytes** of offsets and counts for a 676,908-byte pack;
the mount's only mutable state is `window`/`window_end`, the byte extent of the
record it last resolved, so a caller can re-read that record's frames without
walking again. It is a pair of offsets, not a copy.

Text discipline, the same as every accessor in this family:

- a `cap` that is too small returns `KIN_CATALOG_ERR_SMALL`, writes **not one
  byte**, and still reports the needed length so the caller can size and retry;
- `cap == 0` with a NULL buffer is the length query;
- the mount never returns a pointer into the pack, and never allocates.

---

## 5. Purity and the measured budget

`src/catalog_mount.c` contains no `malloc`, no `float` or `double`, no RNG, no
clock read, no stdio, and **no libc call at all** — not even `memset`; the mount
is zeroed by an explicit byte loop. The only includes are `catalog_mount.h`,
`<stddef.h>` and `<stdint.h>`. Grep for it:

```bash
grep -nE 'malloc|calloc|realloc|float|double|rand|clock|stdio|printf|memset|memcpy' \
  src/catalog_mount.c src/catalog_mount.h
```

Measured on the seeded pack (`./build/host-debug/tests/host/test_catalog_mount`):

```
catalog_mount: mount state = 80 bytes for a 676908-byte pack
catalog_mount: mount+first_row read 363 of 676908 bytes in 116 vtable calls
```

363 bytes is 0.054% of the image: the mount reads the header, the string-table
lengths, and one record core. It never reads the art section, never reads the
frame payloads, and never reads a record it was not asked for.

---

## 6. pica's header, consumed not vendored

`src/catalog_mount.h` mirrors the v3 constants it needs (magic, version 3,
header size, core size, the AUDIO frame id/payload size/codec enum, and the art
entry geometry) so the mount builds with no pica checkout at all. When
`pica/pica.h` **is** on the include path — the submodule, or the sibling
`kin-engines/pica/include` that `tests/host/CMakeLists.txt` probes for — the
header is included and every mirrored value is `_Static_assert`ed against
pica's. Drift on pica's side becomes a build failure here instead of a silent
misparse.

**Every assert is guarded by the macro it compares against**
(`src/catalog_mount.h:86-166`), which is what makes the check safe against any
pica revision rather than only the one in pica's working tree. pica 3.0.0's
header declares the magic, version, header size, core size, `PICA_FRAME_AUDIO`,
`PICA_AUDIO_PAYLOAD_SIZE`, the codec enum and the art geometry — all of them
are cross-checked when that header is present. The in-repo
`third_party/kin-audio/pica` pin is still pica 2.x and is deliberately not on
the include path; absent a pica header, the constants in `src/catalog_mount.h`
are the authority, and the version/AUDIO asserts were verified against pica
3.0.0's `include/pica/pica.h`.

Nothing in pica is edited and no submodule pointer is touched: this is a
consumer relationship in one direction only.

---

## 7. What this stage deliberately does not do

- **No release art pixels.** The mount reports `art_count` (10 for the seed
  pack, 0 for the NONE pack) and the table's position, but nothing decodes
  RGB444 yet. `pica_release_art_at` is the reference for that accessor when a
  blit needs it.
- **No frames beyond the core.** `ARTIST`, `CREDIT`, `LABEL`, `RELEASED`,
  `ISRC`/`ISWC`, `TAGS`, `USER` and `AUDIO` are all skipped by their declared
  size here; the core plus two strings is what a row draw needs. The 12-byte
  `AUDIO` payload is the decoder's parameter set and is parsed by pica's
  `pica_audio_at` / `rust/tools` `catalog-ingest`'s pack walk, not by this row
  reader.
- **No packer of its own.** The pack is pica's: `catalog-ingest` derives the
  JSONL master and calls the vendored Rust `picauthor`, so there is one packer
  in the workspace and it lives in the pin. See §1 and §9.
- **No release art ingest.** A folder of music has no sleeves, and the packer's
  cover channel is a hash-derived stand-in, so an ingested pack has
  `art_count == 0` and a device draws its text placeholder.
- **No render, no UI; quantization is not owned here.** SUPERSEDED by
  `site/docs/QUANTIZATION_AUTHORITY.md`: the earlier text read "No dither, no
  render, no UI. Dithering is the blit's single pass, and the blit is not this
  stage." The mount still does no rendering, but "no dither" and "the blit's
  single pass" are no longer live claims. One gyrfalcon quantizer emits RGB565
  from RGB888 using blue noise; branchOS owns the panel sink, not color policy.
- **In the firmware image.** `src/catalog_mount.c` is listed in the firmware
  target (`CMakeLists.txt`) and the boot path calls `kin_catalog_mount`
  (`src/storage_emmc.c`); the host tests link the same source.

---

## 8. Verification

```bash
cmake --preset host-debug && cmake --build --preset host-debug && ctest --preset host-debug
```

`host-debug` configures `tests/host` with the native compiler, no ARM toolchain
and no hardware (`CMakePresets.json`). The catalog test is `catalog_mount`
(`tests/host/test_catalog_mount.c`): 122 checks over both fixtures, the refusals
(including a v2 header refused with `KIN_CATALOG_ERR_VERSION`) and the RAM fake,
printing what it measured so the numbers in §1 and §5 can be re-derived from a
transcript rather than trusted. It pins fixture A (10 records, 10 art entries,
363 bytes read for mount + first row, ten non-zero audio ids with explicit
12-byte `AUDIO` frames) and fixture B (3 records, 0 art entries, explicit NONE
`AUDIO` frames with core `audio_asset` 0), and it walks every record of both to
report the audio census quoted in §1.

The ingest path has its own gate, which is a real run rather than a unit test:

```bash
make catalog-ingest MUSIC=~/Music OUT=build/catalog
```

It ends by verifying its own output three ways: the pack is re-read with the
pica 3.0 reader contract (`pack::parse_pack_audio` in `rust/tools`, the vectors
ported from the retired Python audio-path suite) and every record must carry
a non-zero audio id that was actually ingested; the manifest's asset set must
equal the audio tree's, id for id and key for key; and `kin-provision` re-reads
the finished image through the firmware's own `storage_lfs.c` and compares it
byte for byte against what it staged. `make test-host-tools` (part of
`make test`) runs those vectors and the CLI golden rows.

---

## 9. The KINCAT dialect is retired; ingest survives

**Deleted.** `src/kin_catalog.c`, `src/kin_catalog.h`,
`src/kin_catalog_format.c`, `src/kin_catalog_format.h`, `src/track_list.c`,
`src/track_list.h` and `tools/catalog_format.py` — the pre-port catalog store,
its 32-byte-header/320-byte-record wire format and the track list built over it.
Nothing in either image linked them (0 `T` symbols for `kin_catalog_open`,
`track_list_`, `player_state_`, `coverflow_ui_`, `transition_engine_`,
`cdc_protocol_`), so this deleted files nothing linked, and no byte on the KDP
wire moved.

**Kept, deliberately.** `src/catalog_mount.c` — despite the name it is the PICA
mount and it is in the image (the boot path calls `kin_catalog_mount` from
`src/storage_emmc.c`). The pica read path, `src/audio_service.c`, `src/i2s_out.c`,
the aic3204 drivers, `src/storage_emmc.c` and `src/usb_medium.c` are untouched.

**The CDC catalog command surface went with it.** `PUT`, `DEL`, `LIST`, `GET`,
`TRACKS`, `COUNT`, `SCAN`, `RESCAN` and `PLAY <id>` in `src/cdc_protocol.c` all
went through the store, so they are retired rather than left pointing at a file
that no longer exists. What remains is transport + playback + the `MIXTAPE-*`
layer, which still compiles and is still host-tested (`test_cdc_mixtape`,
`test_cdc_protocol`). `tools/cdc_protocol.py` and `src/cdc_protocol_ids.h` are
unchanged: the command NAMES stay in the single source, the device just no
longer dispatches the catalog ones — a client that sends them gets `ERR unknown
command`, which `tests/test_cdc_protocol.c` now pins.

**Consumers that cannot build and are named, not hidden.**
`config/optional-sources.json` now records, for `src/player_state.c`,
`src/coverflow_ui.c` and `src/app_runtime.c`, that they reference the deleted
`track_list.h`/`kin_catalog.h` and therefore cannot be built — the pre-port UI
layer that the leafOS port replaces. They are in no target, so nothing links
them; they are listed so the next reader does not wire a file that cannot build.
Their host tests (`test_track_list`, `test_player_state`,
`test_kin_catalog_format`) were retired with them.

**What is unproven, stated rather than implied.**

1. `rust/tools`' `catalog-ingest` has never been run on a real music library.
   It has been run on synthetic MP3s (single and multi-release, with and
   without track tags) and its refusals are exercised in
   `rust/tools/tests/test_ingest.rs` and `tests/test_cli.rs` on a missing tag,
   a non-MP3 without `--transcode`, a truncated MP3 and a duplicated digest.
   The `--transcode` path shells out to `ffmpeg` exactly as the retired Python
   tool did and is not covered by the host test suite (the gate has no ffmpeg
   dependency).
2. The MSC path is unproven on hardware: every run here wrote an image to a
   file. No board was flashed and no card was written (`docs/ASSETS.md` §6).
3. `kin-provision` was exercised with resources the ingest generated, not
   **only** with the pinned fixtures. Both remain valid, and the fixture
   numbers in §1 are the v3 pins above.
4. No device has mounted an ingested pack. The mount is proven against the two
   committed fixtures; an ingested pack is proven to be the same wire (re-read
   with pica's own walker) but not to boot.
