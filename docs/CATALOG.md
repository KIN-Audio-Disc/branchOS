# CATALOG — mounting a pica pack on the device

**Status:** data path only. `src/catalog_mount.c` opens a pack that is already in
storage and hands a row draw its fields. There is no renderer, no quantization
and no UI here — the blit and the panel sink are later stages. Device color
policy has one owner, `site/docs/QUANTIZATION_AUTHORITY.md`; this read path
does not implement a second one.

pica 3.0's wire header is version **3**, frozen in
`kin-engines/pica/docs/FORMAT_V2.md` (the format document). That document is the
authority; this one records what *this* repository does with it. The host
ingest (`tools/catalog_ingest.py`) and provisioner validate v3 packs and refuse
v2 by name; the device reader in `src/catalog_mount.c` still pins
`KIN_CATALOG_VERSION` 2 and the two committed fixtures are still v2 packs, so
moving the reader and fixtures to v3 is a separate cutover.

---

## 1. Where a pack comes from

**Nothing in this repository writes a pack byte.** A pack is produced in
`kin-engines/pica` by `tools/picapack/picapack.py` (deterministic master → pack)
or through the authoring path in `tools/picauthor/picauthor.py` (SQLite master →
JSONL review → pack). Both are host Python, both own the determinism proof.

What this repository owns is the **ingest** around them: `tools/catalog_ingest.py`
takes a directory of audio and derives the picauthor master that both of pica's
consumers read, then calls them, then calls `tools/kin_provision.py`:

```
music/**.mp3
   |  tools/catalog_ingest.py      (tags + frame-walked duration -> master rows)
   v
master.db (picauthor schema)
   |-- picapack.py pack            -> catalog.pica        (pica v3, the wire)
   |-- audio_fetch.py manifest     -> catalog.assets.json (the manifest)
   v
audio/<sha256>.<ext>               (the bytes, named by digest + codec ext)
   |  tools/kin_provision.py --mode image
   v
catalog.img (littlefs)  ->  MSC copy  ->  eMMC partition  ->  kin_catalog_mount
   ->  rows
```

The command, and the whole of it:

```bash
make catalog-ingest MUSIC=~/Music OUT=build/catalog
# or: python3 tools/catalog_ingest.py --music ~/Music --out build/catalog
```

`docs/ASSETS.md` §4.1.1 has the step-by-step table, the refusals and what is
unproven. §9 below is the summary of the same.

The template's own job remains the read side, and it is tested against **two**
real images, both committed DATA (like `tests/vectors/kdp_v8_core.hex`) and both
host fixtures only. Neither is a live catalogue: a device reads `/catalog.pica`
out of its own partition, and no fixture in this repository is shipped to one.

**Fixture A — `tests/host/fixtures/catalog.seed.pack`, the frozen golden.** A
16-release pack with release art (`FORMAT_V2.md` §7.5) from the ART AMENDMENT
working tree. It exists so the mount's counts and section offsets are pinned
against a fixed image; a golden must not move every time the catalogue is
re-authored, or every authoring change would become a silent read-path change.
See [Provenance and ordering](#provenance-and-ordering) for what "deliberately
behind" costs.

| | |
|---|---|
| Bytes | 1,103,671 |
| SHA-256 | `1224dbc812bcdc496295d8f5ebd610d9859b05f78d711662bb8afdb636a91277` |
| Releases | 16 |
| Records | 165 |
| Strings | 261 |
| Vocabulary / credit roles | 29 / 2 |
| Release art entries | 16 |
| `AUDIO` frames | **0 of 165** (census: `tests/host/test_catalog_mount.c:326`) |
| `audio_asset` in the core | **0 in all 165** |

Those last two rows are the branch it is kept for. A record with no `AUDIO` frame
states nothing, so its audio state is `codec = NONE` (pica `docs/AUDIO.md` §4) and
its id is `0`, which the store answers with `KIN_ASSET_ERR_ID_ZERO`. That is the
state a device is in before `kin_provision.py` runs — and it is proved against a
real image instead of a synthetic one.

**Fixture B — `tests/host/fixtures/catalog.audio.pack`, the catalogue that
ships.** A **verbatim** copy of `kin-engines/pica/fixtures/catalog.seed.pack`
(`cp`, not a re-pack and not a tool run in this repo): 10 releases, 10 records,
every record carrying an `AUDIO` frame (MP3, 44.1 kHz, stereo) and a **non-zero**
audio asset id that agrees with the core's.

| | |
|---|---|
| Bytes | 676,888 |
| SHA-256 | `6d614fa0013e71f17923197dd34d224413d56566c8334e3c79d8cba0c6745488` |
| Releases / records | 10 / 10 |
| Strings / vocabulary / roles | 49 / 23 / 2 |
| Release art entries | 10 |
| Record section | 1,130 B |
| `AUDIO` frames | **10 of 10**, all `asset != 0` |

This is the image an id→bytes test has to run against, because it is the only one
whose ids are real. `tests/host/test_asset_store.c:865` mounts it, reads a
record's `AUDIO` frame, and asks the store to resolve the id that record declares
— the same call a playback path makes, on ids nobody typed in by hand.

Why two fixtures and not one: the branches are different and both matter.
Fixture A proves the pre-provisioning refusal (`codec NONE`, `asset 0` → refuse
playback, `KIN_ASSET_ERR_ID_ZERO`); fixture B proves a real id resolves to
`audio/<sha256>.mp3` (the extension set is ADR 0007 §2's codec map). Replacing A with B would delete the refusal's only
real-image test; keeping only A would leave resolution untested against the
catalogue that ships.

Both are committed **DATA**, not toolchain output: the mount must be tested
against the wire and not against a re-implementation of it. Git treats both
fixtures as binary (`* text=auto` detects the NUL bytes and applies no eol
conversion), so a checkout is byte-identical — which is also why `cp` is the
correct way to add fixture B: no packing step, no chance of a different image.

Section layout of fixture A, as the mount reads it:

| Section | Offset | Bytes |
|---|---:|---:|
| header | 0 | 48 |
| vocabulary table | 48 | 272 |
| credit-role table | 320 | 18 |
| string table | 338 | 8,485 |
| release art (table 580 + pixels 1,077,760) | 8,823 | 1,078,340 |
| record section | 1,087,163 | 16,508 |

Note the shape of that bill: the 165 records cost 16 KB and the 16 covers cost
1.05 MB. Art is a release attribute, stored once per release, and it is the
reason the image is large — not the music.

### Provenance and ordering

The fixtures are `committed data`, not a mirror of pica's tree. Stated with
measurements, because a golden that silently disagrees with the authority repo is
worse than no golden:

| | fixture A (frozen golden) | fixture B (= pica, today) |
|---|---|---|
| file | `catalog.seed.pack` | `catalog.audio.pack` |
| bytes | 1,103,671 B | 676,888 B |
| SHA-256 | `1224dbc8…` | `6d614fa0…` |
| releases / records | 16 / 165 | 10 / 10 |
| release art (`FORMAT_V2.md` §7.5) | present, 16 entries | present, 10 entries |
| audio: `AUDIO` frame | none (no frame at all) | one per record, all ten |
| audio: asset ids | all `0` (pre-audio era) | **10 non-zero**, content-addressed |
| audio bytes | none | 56.7 MB, referenced as `audio/<sha256>.mp3` (v2 fixture with the legacy 10-byte `AUDIO` frame; v3 packs use ADR 0007 §2's ext map) |

The seed fixture predates the audio work: measured, it carries no `AUDIO` frame
at all, so its records state `codec = NONE` and `audio_asset = 0` — the "refuse
playback, nothing is provisioned" state, **not** "MP3 with a zero id" (an earlier
draft of this section claimed the latter; the census printed by
`test_catalog_mount` is the authority, and the header comment of that test now
says what it measures). Both of those fields are refusals a device must produce
before `kin_provision.py` runs, which is why the golden is kept rather than
refreshed, and why the audio-carrying path got a **second** fixture (§1, fixture
B) instead of a replacement.

**Ordering condition.** pica's art amendment (§7.5, `src/art.c`, `docs/ART.md`
and the re-packed seeded pack) must be committed **no later than this change**.
If pica instead drops or reshapes that amendment, the numbers above and the
section table are wrong and the fixture must be re-derived.

The reader itself is not pinned to either revision: an image with no art gap
reports `art_count == 0`, and records are located from `records_off`, never from
the art table — which is the same forward compatibility pica's §10 describes
for an older reader meeting a newer image. So both packs mount; only the
reported counts differ.

Re-derive fixture B (the copyable one) and re-run the gate:

```bash
cp ../kin-engines/pica/fixtures/catalog.seed.pack \
   tests/host/fixtures/catalog.audio.pack
shasum -a 256 tests/host/fixtures/catalog.audio.pack
# 6d614fa0013e71f17923197dd34d224413d56566c8334e3c79d8cba0c6745488
```

Fixture A is **not** reproducible from pica's tree today: it is the art-amendment
image, and pica's own `fixtures/catalog.seed.pack` has since moved on. It is only
re-derived by running pica's packer at that revision, which is a deliberate
change to a golden and not a copy.

`tests/host/test_catalog_mount.c` pins both images by size
(`check(pack_size == 1103671u, ...)` and `check(audio_size == 676888u, ...)`), so
a swapped fixture fails the gate instead of quietly changing what the numbers in
this document mean.

---

## 2. What the storage vtable must provide

`src/catalog_mount.h:110-114` — `kin_catalog_io_t`:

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
   first row costs **1,207 bytes in 539 calls** (measured, §5) — every call is
   2 or 4 bytes of header, table length or core field. A vtable that opens an
   SPI transaction per call will be slow; one that serves from a cache line or
   a memory-mapped window is the right shape. This is a property of the
   vtable's implementation, not of the mount, and the mount does not care which
   it is.

Because the pack is addressed only through this vtable, the *same* code runs
over internal flash, external QSPI and a RAM fake. The host test binds a RAM
fake and never a file (`tests/host/test_catalog_mount.c:21-58`); there is no
`#ifdef` anywhere between them.

---

## 3. Mounting

`kin_catalog_mount(kin_catalog_io_t io, uint32_t base, kin_catalog_t *cat)`
(`src/catalog_mount.c:213-333`) validates before it exposes anything:

1. the device is at least header-sized at `base`;
2. magic is `PICA`;
3. version is 2;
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
first (`src/catalog_mount.c:230-232`), so a refused mount cannot leak a
half-validated state into a later read: every reader below reports
`KIN_CATALOG_ERR_UNMOUNTED` rather than reading whatever the device holds.

### Refusal statuses

| Status | Meaning |
|---|---|
| `KIN_CATALOG_ERR_IO` (-1) | the device's `read` returned nonzero |
| `KIN_CATALOG_ERR_ARG` (-2) | NULL vtable, NULL `read`/`capacity`, NULL out with cap != 0 |
| `KIN_CATALOG_ERR_MAGIC` (-3) | not a pack: magic bytes wrong |
| `KIN_CATALOG_ERR_VERSION` (-4) | a pack, but not v2 |
| `KIN_CATALOG_ERR_HEADER` (-5) | header size, flags, reserved or a count lies |
| `KIN_CATALOG_ERR_TRUNCATED` (-6) | the device is shorter than the image claims |
| `KIN_CATALOG_ERR_BOUNDS` (-7) | section offsets out of order, or a section runs past its neighbour |
| `KIN_CATALOG_ERR_CRC` (-8) | header CRC mismatch |
| `KIN_CATALOG_ERR_EMPTY` (-9) | well-formed, but zero records |
| `KIN_CATALOG_ERR_UNMOUNTED` (-10) | nothing mounted: no record is reachable |
| `KIN_CATALOG_ERR_SMALL` (-11) | caller buffer too small; nothing was written |
| `KIN_CATALOG_ERR_MISSING` (-12) | no such record index or string id |

`kin_catalog_status_name()` (`src/catalog_mount.c:172-204`) returns these as
stable strings for logs and test output, and never returns NULL.

---

## 4. Reading a row

`kin_catalog_row_at()` / `kin_catalog_first_row()` (`src/catalog_mount.c:402-482`)
expose the fixed core (FORMAT_V2.md §6) — what every row draw needs and nothing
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
`kin_catalog_t` is **80 bytes** of offsets and counts for a 1,103,671-byte pack;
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
catalog_mount: mount state = 80 bytes for a 1103671-byte pack
catalog_mount: mount+first_row read 1207 of 1103671 bytes in 539 vtable calls
```

1,207 bytes is 0.11% of the image: the mount reads the header, the string-table
lengths, and one record core. It never reads the art section, never reads the
frame payloads, and never reads a record it was not asked for.

---

## 6. pica's header, consumed not vendored

`src/catalog_mount.h` mirrors the v2 constants it needs (magic, version, header
size, core size, art entry geometry) so the mount builds with no pica checkout
at all. When `pica/pica.h` **is** on the include path — the submodule, or the
sibling `kin-engines/pica/include` that `tests/host/CMakeLists.txt` probes for —
the header is included and every mirrored value is `_Static_assert`ed against
pica's. Drift on pica's side becomes a build failure here instead of a silent
misparse.

**Every assert is guarded by the macro it compares against**
(`src/catalog_mount.h:62-98`), which is what makes the check safe against any
pica revision rather than only the one in pica's working tree. pica's committed
header declares the magic, version, header size and core size — those four are
always cross-checked. It does **not** declare `PICA_ART_ENTRY_SIZE`,
`PICA_ART_DESC_SIZE` or `PICA_ART_KIND_COUNT` (the art amendment is uncommitted,
§1 above), so those three asserts compile only when pica declares them; an
unguarded version of this header fails to build against a clean pica checkout.

Nothing in pica is edited and no submodule pointer is touched: this is a
consumer relationship in one direction only.

---

## 7. What this stage deliberately does not do

- **No release art pixels.** The mount reports `art_count` (16) and the table's
  position, but nothing decodes RGB444 yet. `pica_release_art_at` is the
  reference for that accessor when a blit needs it.
- **No frames beyond the core.** `ARTIST`, `CREDIT`, `LABEL`, `RELEASED`,
  `ISRC`/`ISWC`, `TAGS`, `USER` are all skippable today; the core plus two
  strings is what a row draw needs.
- **No packer of its own.** The pack is pica's: `tools/catalog_ingest.py`
  derives the master and calls `picapack.py`, so there is one packer in the
  workspace and it lives in the pin. See §1 and §9.
- **No release art ingest.** A folder of music has no sleeves, and the packer's
  cover channel is a hash-derived stand-in, so an ingested pack has
  `art_count == 0` and a device draws its text placeholder.
- **No render, no UI; quantization is not owned here.** SUPERSEDED by
  `site/docs/QUANTIZATION_AUTHORITY.md`: the earlier text read "No dither, no
  render, no UI. Dithering is the blit's single pass, and the blit is not this
  stage." The mount still does no rendering, but "no dither" and "the blit's
  single pass" are no longer live claims. One gyrfalcon quantizer emits RGB565
  from RGB888 using blue noise; branchOS owns the panel sink, not color policy.
- **Not yet in the firmware image.** `src/catalog_mount.c` is wired into the
  host test target only (`tests/host/CMakeLists.txt`). Adding it to
  `branchos` is a one-line `target_sources` change once a caller exists;
  it is not done here because the ARM build cannot be verified in this change.

---

## 8. Verification

```bash
cmake --preset host-debug && cmake --build --preset host-debug && ctest --preset host-debug
```

`host-debug` configures `tests/host` with the native compiler, no ARM toolchain
and no hardware (`CMakePresets.json`). The catalog test is `catalog_mount`
(`tests/host/test_catalog_mount.c`): 271 checks over both fixtures, the refusals
and the RAM fake, printing what it measured so the numbers in §1 and §5 can be
re-derived from a transcript rather than trusted. It pins fixture A (165 records,
16 art entries, 1,207 bytes read for mount + first row) and fixture B (10
records, 10 art entries, ten non-zero audio ids), and it walks every record of
both to report the audio census quoted in §1.

The ingest path has its own gate, which is a real run rather than a unit test:

```bash
make catalog-ingest MUSIC=~/Music OUT=build/catalog
```

It ends by verifying its own output three ways: the pack is re-read with pica's
own wire walker (`picapack.record_audio`, imported from the pin rather than
reimplemented here) and every record must carry a non-zero audio id that was
actually ingested; the manifest's asset set must equal the audio tree's, id for
id and key for key; and `tools/kin_provision.py` re-reads the finished image and
compares it byte for byte against what it staged.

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

1. `tools/catalog_ingest.py` has never been run on a real music library. It has
   been run on synthetic MP3s (single and multi-release, with and without track
   tags, a compilation split across two artists) and on a tagged FLAC through
   `--transcode`, and its refusals were exercised on a missing tag, a
   non-MP3 without `--transcode`, a truncated MP3 and a duplicated digest.
2. The MSC path is unproven on hardware: every run here wrote an image to a
   file. No board was flashed and no card was written (`docs/ASSETS.md` §6).
3. `tools/kin_provision.py` was exercised with resources this change generated,
   not **only** with the pinned fixtures. Both remain valid, and the fixture
   numbers in §1 are unchanged.
4. No device has mounted an ingested pack. The mount is proven against the two
   committed fixtures; an ingested pack is proven to be the same wire (re-read
   with pica's own walker) but not to boot.
