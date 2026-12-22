# STORAGE — littlefs on a block device

**Status:** the filesystem layer, with a RAM block device in the host tests and
the board's eMMC behind the same vtable in the firmware. `src/storage_emmc.c`
binds the vtable to the medium through the NSX `nsx-emmc` module, discovers the
geometry from what the medium reports, and runs the boot-time mount of the
catalog — [BOOT](BOOT.md) is the boot order, the discovery rules and the list of
what is still unproven without a probe. Nothing in this document has been run on
hardware; §2 and §7 say which numbers are measurements and which are not.

`src/storage_lfs.c` mounts a littlefs image over a block-device vtable that
states its own geometry, holds a write-once `/catalog.pica` and an append-only
`/user.log`, and is built with no heap at all. `cache_size` is derived from the
device's page (§4), so the same code mounts on the host fake's 256 B pages and
on a 4 KiB-page NAND part. The engine is vendored upstream littlefs v2.9.3 —
provenance, version pin and hashes in `third_party/littlefs/README.md`.

For the read side of the catalog (`src/catalog_mount.c`, still pinned to the
pica v2 wire) and the pica 3.0 wire v3 with its single 12-byte `AUDIO` frame,
see [CATALOG](CATALOG.md). This document is about *where the bytes live*, not what
they mean.

---

## 1. What this stage is, and what it is not

| | |
|---|---|
| **In** | a block-device vtable with geometry; the eMMC behind it through the NSX `nsx-emmc` module (`src/storage_emmc.c`, [BOOT](BOOT.md)); a RAM fake with erase-before-program and no in-place reprogram; littlefs v2.9.3 mounted with `LFS_NO_MALLOC`; `cache_size` derived from the device's page; two files with different write disciplines; a power-cut gate that sweeps every write and erase of a burst at **both** fake geometries (256 B pages and 4 KiB pages) |
| **Out** | the production partition layout (a flashing-tool and linker decision); formatting on a real device; generating a catalog pack (that is pica's job, see [CATALOG](CATALOG.md) §1); any UI |

The vtable is the seam. A host test supplies a RAM fake; `src/storage_emmc.c`
supplies the eMMC behind the same four numbers. Nothing above
`kin_blockdev_io_t` changes when that happens — which is what makes the same
power-cut gate meaningful for both.

## 2. Media

| Path | Media | Why |
|---|---|---|
| Test / EVB | **eMMC** (the module's `IS21EF08G`, via `nsx-emmc`) | the board's bulk storage; a managed device — any-value program, controller-owned erase |
| Product | **ULP NAND** | cost and standby current at the device's price point |
| Host tests (this stage) | **RAM fake** | no device, no network, no toolchain; the fake models the rules that matter (§3) |

Both media are *page-program, block-erase* devices: a program writes a page and
may only clear bits within it, an erase returns a whole erase unit to 0xFF, and
a byte can only be programmed again after its block is erased. That is the
model the fake enforces and the model the layout is designed against — nothing
in `src/storage_lfs.c` assumes NOR byte-write semantics, and nothing assumes a
device that can be rewritten in place.

The **eMMC** is the exception that proves the vtable is the right seam: it is a
managed device, so a program may land over programmed bytes and its controller
owns erasure, and `src/storage_emmc.c` reports erase as a success without
touching the card. That is a real semantic difference, not a shortcut, and §7
carries the argument, the test that backs it, and what it does not cover.

The two page sizes this stage is proved at are 256 B (the host fake) and 4 KiB
on 128 KiB blocks (the ULP NAND shape, §3). Nothing in the layer is sized by
256 any more: `cache_size` follows the device's page (§4), and the record's own
staging buffer stays 256 B because the *record format* is 256 B, not because a
cache line is (§5).

The absolute numbers in this document come from the RAM fake on a workstation.
They measure **littlefs' work**, not the media's: an eMMC page program is
hundreds of microseconds, and the mount timing in §5 is the host's 4 µs, not a
figure to plan a boot budget around.

## 3. Geometry and the block-device vtable

`kin_blockdev_io_t` (`src/storage_lfs.h:240`) is the same shape as the
read-only `kin_catalog_io_t` in `catalog_mount.h`, widened with write, erase and
a geometry:

| Field | Meaning | Note |
|---|---|---|
| `read` | copy `len` bytes at absolute `addr` into the caller's buffer | always page-aligned |
| `write` | program `len` bytes at `addr` | page-aligned, never spans a block; the range is erased; any value is legal (not a bit-clear-only interface) |
| `erase` | erase `[addr, addr+len)` | block-aligned, `len` = `block_size`; a device with a larger physical erase unit must round out — see below |
| `geom.capacity` | bytes addressable through the vtable | |
| `geom.block_size` | the logical littlefs block | one file head costs at least one block |
| `geom.page_size` | minimum program **and** read unit | littlefs `read_size` = `prog_size` = `cache_size` |
| `geom.erase_size` | the media's erase granularity | checked against `block_size`, not assumed equal |

Two geometries are exercised, and the tests name both:

| | Host fake (256 B pages) | ULP NAND shape (4 KiB pages) |
|---|---:|---:|
| `geom.capacity` | 262,144 B (64 blocks) | 2,097,152 B (16 blocks) |
| `geom.block_size` | 4,096 B | 131,072 B |
| `geom.page_size` | 256 B | 4,096 B |
| `geom.erase_size` | 4,096 B | 131,072 B |
| derived `cache_size` (§4) | 256 B | 4,096 B |
| exercised by | `test_storage_lfs.c`, `test_storage_powercut.c`, `test_storage_nand_geometry.c` | `test_storage_nand_geometry.c`, `test_storage_powercut.c` |

`src/storage_lfs.c:271` (`geometry_ok`) refuses a device that littlefs could
not drive correctly, before littlefs sees it:

- every field non-zero, no NULL callback;
- `capacity` a whole number of blocks, and at least 4 blocks (two metadata
  pairs plus a file);
- `page_size` divides `block_size`;
- the derived `cache_size` is a whole number of pages and a factor of
  `block_size` — littlefs' own cache rules (`lfs.c`, `lfs_init`), checked on the
  value `configure()` actually installs rather than on a constant;
- a page **larger than the static caches** is refused, because the derived
  cache would then be *smaller than one page* — the configuration littlefs
  cannot be driven with. That is a refusal, not a clamp: a device stating 8 KiB
  pages on a 4 KiB build is `KIN_LFS_ERR_GEOMETRY`, never a silent 4 KiB cache
  behind its back;
- `block_size` is at least 128 B (littlefs' ctz arithmetic), and `block_size`
  and `erase_size` are whole multiples of one another.

What used to be refused here, wrongly, was a 4 KiB-page device: the cache rule
was written against a fixed 256-byte cache, and `256 % 4096` is not a cache that
divides anything. `test_storage_nand_geometry.c` is the regression test for
exactly that shape.

**Erase granularity is the one place the three media differ meaningfully.** Here
`erase_size == block_size`, which is the easy case. A NAND part whose erase unit
is larger than the littlefs block must have its binding round the range outward
and keep every littlefs block inside one erase group, because erasing a group
takes its neighbours with it — that constraint belongs to the NAND binding and
the partition layout. The eMMC goes the other way: its erase is a no-op (§7),
so the erase granularity littlefs sees is `block_size` and nothing outside the
binding has to know.

There is deliberately no `sync` in the vtable: `bd_sync`
(`src/storage_lfs.c:257`) is a no-op, because a successful `write` is already on
the media here. A backend **with** a write cache must flush it inside `write`
before returning — littlefs calls `cfg->sync` unconditionally, so the hook
exists and returns 0; it is not a place to defer durability to.

## 4. The littlefs configuration and what it costs

`configure()` (`src/storage_lfs.c:328`) maps geometry to `struct lfs_config`
field by field and supplies the three buffers littlefs would otherwise
allocate:

| `lfs_config` | Value | Where it comes from |
|---|---|---|
| `read_size` / `prog_size` | `geom.page_size` | the device |
| `block_size` | `geom.block_size` | the device |
| `block_count` | `capacity / block_size` | the device |
| `cache_size` | `geom.page_size` (**derived**, not fixed) | `kin_lfs_cache_size_for` (`src/storage_lfs.h:200`, `src/storage_lfs.c:70`), installed at `src/storage_lfs.c:339` |
| `lookahead_size` | **32** | `KIN_LFS_LOOKAHEAD_SIZE` (`src/storage_lfs.h:189`), one bit per block → 256 blocks of search |
| `block_cycles` | **500** | `src/storage_lfs.c:68` — littlefs relocates a metadata pair after this many erases |
| `read_buffer` / `prog_buffer` | statics, one page each | `src/storage_lfs.c:48-49` |
| `lookahead_buffer` | static | `src/storage_lfs.c:50` |
| `name_max`, `file_max`, `attr_max`, `metadata_max`, `inline_max` | 0 (defaults) | littlefs' own defaults, sized from the block |

### `cache_size` is derived from the device, not fixed at 256

`kin_lfs_cache_size_for(page_size)` returns the device's page size, or `0` when
the page is larger than the build's `KIN_LFS_MAX_PAGE_SIZE`. `configure()`
installs the first; `geometry_ok` (`src/storage_lfs.c:271`) refuses on the
second. Both call the same function, so the number that is checked and the
number littlefs is given cannot disagree.

| Device page | Derived `cache_size` | Why that value |
|---:|---:|---|
| 256 B (host fake) | 256 B | page = cache; the record's 256 B staging buffer happens to be one cache line here, which is a coincidence of this geometry, not a rule |
| 4 KiB (ULP NAND) | 4,096 B | page = cache: littlefs' own minimum legal value (`cache_size % prog_size == 0`, `block_size % cache_size == 0`) |
| > `KIN_LFS_MAX_PAGE_SIZE` | — | refused: the cache would be smaller than one page |

The alternative — a *documented whole multiple* of the page — is deliberately
not taken: a larger cache buys nothing littlefs does not already do (it gathers
a page's worth before programming either way) and costs another page of SRAM per
multiple. One page is the smallest cache that satisfies every `LFS_ASSERT` in
`lfs_init`, so it is the value used.

The static caches are therefore sized by the *build*, not by the attached
device: `KIN_LFS_MAX_PAGE_SIZE`, default 4096, set through
`AP510_LFS_MAX_PAGE_SIZE` in `CMakeLists.txt` and `tests/host/CMakeLists.txt`.

### The SRAM bill

Measured, not estimated. The host columns are printed by `test_storage_lfs.c`
and `test_storage_nand_geometry.c` (`kin_lfs_buffer_bytes()` +
`sizeof(kin_lfs_t)`); the ARM columns are `arm-none-eabi-size` on
`storage_lfs.o` (`.bss` = the buffers + `s_owner`) plus `sizeof(kin_lfs_t)` from
an `arm-none-eabi-gcc -Os -mcpu=cortex-m55` compile (Arm GNU Toolchain
15.2.Rel1, 15.2.1):

| | 256 B-page build, host | 256 B-page build, M55 | 4 KiB-page build, host | 4 KiB-page build, M55 |
|---|---:|---:|---:|---:|
| `s_read_buffer` + `s_prog_buffer` | 512 B | 512 B | 8,192 B | 8,192 B |
| `s_lookahead_buffer` | 32 B | 32 B | 32 B | 32 B |
| `s_catalog_file_buffer` | 256 B | 256 B | 4,096 B | 4,096 B |
| `s_log_file_buffer` | 256 B | 256 B | 4,096 B | 4,096 B |
| `s_record_buffer` (one framed record) | 256 B | 256 B | 256 B | 256 B |
| `s_owner` (the one-mount claim) | 8 B | 4 B | 8 B | 4 B |
| `kin_lfs_t` (`lfs_t` + `lfs_config` + the vtable copy) | 336 B | 252 B | 336 B | 252 B |
| **Total RAM** | **1,656 B** | **1,568 B** | **17,016 B** | **16,928 B** |
| Flash: `lfs.c` / `lfs_util.c` / `storage_lfs.c` | — | 18,490 + 128 + 4,060 B | — | 18,490 + 128 + 4,056 B |

`sizeof(lfs_t)` is 128 B and `sizeof(struct lfs_config)` 84 B on Cortex-M55
(160 B and 120 B on a 64-bit host); the difference in the totals is pointers.
`kin_lfs_buffer_bytes()` reports the five buffers only — 1,312 B for a
256 B-page build, 16,672 B for a 4 KiB-page build — which is the number the two
storage tests print.

The buffers are static and shared, so
**one image is mounted at a time**: a second `kin_lfs_mount` while one is live
is `KIN_LFS_ERR_BUSY` (`src/storage_lfs.c:404`), not a corrupted pair, and the
static cost is paid once for the whole firmware regardless of device size. It
does grow with `KIN_LFS_MAX_PAGE_SIZE`, which is why the knob exists: a build
that only ever mounts the 256-byte-page fake sets it to 256 and pays 1,568 B
instead of 16,928 B.

**No heap.** `LFS_NO_MALLOC` is a build definition on both build files
(`CMakeLists.txt`, `tests/host/CMakeLists.txt`), and the consequences are facts
that can be checked rather than conventions:

- `lfs_malloc()` returns `NULL` (`third_party/littlefs/lfs_util.h`), so a file
  opened **without** a caller buffer fails `lfs_file_opencfg()` with
  `LFS_ERR_NOMEM` — asserted at run time in `test_storage_lfs.c`;
- `lfs_file_open()`, the convenience wrapper that would take that path, is not
  declared and not compiled under `LFS_NO_MALLOC`. `nm` on the built library
  shows no `lfs_file_open` symbol and no `malloc`/`free` reference at all;
- every open file is given a cache through `lfs_file_opencfg`:
  `s_catalog_file_buffer` (`src/storage_lfs.c:51`) and
  `s_log_file_buffer` (`src/storage_lfs.c:52`), one each so a burst in the log
  cannot alias the catalog's cache. Both are one device page wide.

## 5. The layout: four paths, three disciplines

| Path | Discipline | Enforced by |
|---|---|---|
| `/catalog.pica` | written **once**, read-only afterwards | `kin_lfs_catalog_write` (`src/storage_lfs.c:467`) stats the device's own directory first and opens with `LFS_O_EXCL`; there is no update, replace or truncate entry point. The rule lives on the media, so a remount does not forget it |
| `/user.log` | **append-only**, one framed record per call | `kin_lfs_log_append` (`src/storage_lfs.c:563`) opens with `LFS_O_APPEND`, writes, closes; there is no seek, overwrite or delete in the API |
| `/audio.index` | **read-only on the device**: no writer exists in the firmware | `src/asset_store.c` only ever opens it `LFS_O_RDONLY` through `kin_lfs_stream_open`; the host provisioner writes it (`tools/kin_provision.py`), and `kin_asset_store_bind` validates the whole file before anything can be resolved through it ([ASSETS](ASSETS.md) §3) |
| `audio/<sha256>.<ext>` | **read-only on the device**: no writer exists in the firmware | same: the ext is the codec's (ADR 0007 §2 from the single 12-byte `AUDIO` `0x000A` frame: mp3/wav/flac/aac/opus/ogg/m4a), the store probes that set in fixed order, and `kin_asset_lookup` refuses a file whose size is not the manifest's ([ASSETS](ASSETS.md) §3) |

A failed catalog write removes the partial file before returning. A short
catalog is worse than no catalog: a later mount would open it and hand a row
draw bytes that are not there.

Both disciplines are checked against the device, not against a flag:
`tests/host/test_storage_lfs.c` writes an 8 KiB catalog and re-reads it in three
uneven pieces across a block boundary (`:424`, `:426`), refuses the second
write (`:433`), refuses it again after a remount (`:447`), then appends five
records of 0/1/8/61/248 bytes and reads each one back byte-identical (`:500`).
`tests/host/test_storage_nand_geometry.c` repeats the whole sequence at 4 KiB
pages and 128 KiB blocks, including a read straddling a page boundary and a
remount. The bytes stored are opaque to this layer: the fixtures are a
`fill_pattern` stream, not a pica pack, because producing one is pica's job
([CATALOG](CATALOG.md) §1).

### `/user.log` record framing

| Offset | Size | Field |
|---:|---:|---|
| 0 | 2 | magic `0x4C4B` — bytes `'K','L'` on the wire |
| 2 | 2 | payload length, `<= 248` |
| 4 | 4 | CRC-32/IEEE (poly `0xEDB88320`, init/xor-out `0xFFFFFFFF`) of the payload only |
| 8 | n | payload |

Header 8 + payload 248 = 256 = `KIN_LFS_RECORD_STAGING_SIZE`
(`src/storage_lfs.h:194`), the module's own staging buffer. The record is
assembled in that buffer and handed to littlefs in **one** `lfs_file_write`
(`src/storage_lfs.c:602`), so the framing is the same 256 bytes whatever the
device's page size is: the record layout is a property of the format, not of
`cache_size` (which used to be the same 256, and is not any more — §4).

A 256-byte record fits inside one page on any device this template targets
(page ≥ 256 B), so an append still cannot tear across a page boundary for a
reason of our own making. On a hypothetical smaller page it would span two
programs and nothing worse: the file's size only moves in a metadata commit whose
CRC either lands or does not (§6).

The reader validates in this order — magic, then length against the framing
bound, then the CRC over exactly that many bytes (`log_scan`,
`src/storage_lfs.c:630`; `kin_lfs_log_read`, `src/storage_lfs.c:723`). A record
that fails any of them is **not exposed at all**: `kin_lfs_log_count` stops in
front of it and `kin_lfs_log_read` answers `KIN_LFS_ERR_RANGE` (a clean end) or
`KIN_LFS_ERR_TORN` (bytes that are not a frame), never a partial record.

### Measured, on the host RAM fake

| | |
|---|---:|
| Catalog image written | 8,192 B |
| Bytes the device was asked to program | 8,960 B (**+768 B, 9.4 %** — metadata, the file head, page rounding) |
| Write time | ≈35 µs (35–48 µs across host runs) |
| Mount time, 256 KiB image | best 4–5 µs, mean 4.5–5.8 µs (20 consecutive remounts, host) |
| Record overhead | 8 B per record, once |

The catalog figure is one pass; a real seeded pack is 1.1 MB ([CATALOG](CATALOG.md)
§1), which needs a device of that size — the 256 KiB fake deliberately does not
model it, and §2's media do.

### The audio side: a stream primitive, and one page of caller RAM

The two files above have fixed names and fixed disciplines, which is why they get
their own entry points. The audio side is different in both respects: the path is
chosen by a manifest the caller read, and the file is megabytes long, so nothing
about it can live in a static buffer. What it gets instead is the generic
read-only primitive at the bottom of `src/storage_lfs.h`:

| Call | What it guarantees |
|---|---|
| `kin_lfs_file_size` (`src/storage_lfs.c:831`) | the directory entry's size, in bytes; `KIN_LFS_ERR_NOENT` / `KIN_LFS_ERR_TYPE`. No buffer, no file data |
| `kin_lfs_stream_open` (`:848`) | opens `path` **read-only** with the caller's buffer as littlefs' file cache. `cap < cache_size` is `KIN_LFS_ERR_SMALL` and opens nothing |
| `kin_lfs_stream_seek` (`:895`) | positions the next read; past the end is `KIN_LFS_ERR_RANGE` |
| `kin_lfs_stream_read` (`:911`) | exactly `len` bytes or **not one byte**: a length that does not fit between `pos` and `size` is `KIN_LFS_ERR_RANGE` |
| `kin_lfs_stream_close` (`:933`) | idempotent |

The buffer is the point. Under `LFS_NO_MALLOC` a file's cache must come from
somewhere, and `lfs_file_opencfg` zeroes `cache_size` bytes of it on open
(`third_party/littlefs/lfs.c:38-41`), so a buffer smaller than one device page
is a buffer littlefs would write past — refused before the open, not trusted.
The size is `kin_lfs_stream_buffer_bytes(fs)` = `cache_size` = the page: 512 B
on the eMMC binding, 256 B on the suite's fake. **That is the whole RAM cost of
streaming a 7.4 MB asset** — one page, one open file, no read-ahead beyond it.

Nothing in `src/asset_store.c` calls littlefs. The store resolves ids and reads
bytes through these five calls, so the same code runs over the RAM fake in
`tests/host/test_asset_store.c` and over the board's eMMC with no `#ifdef`, and
the geometry lives in exactly one place (§3, §7).

## 6. Why littlefs, and what the power-cut gate proves

Three engines were plausible: a raw append log with a compaction pass, a
fixed-size slot table, and littlefs. A raw log needs a rewrite-in-place
compaction step — the shape of V1's `flush_directory`, which erased and rewrote
a directory in place with no shadow copy — and that is exactly the window this
stage exists to close; it is **not** copied here. A slot table bounds the number
of entries and has no answer for a torn header. littlefs makes the commit point
one program with a CRC and a sequence number, so a torn commit is *invalid*
rather than *reinterpreted*, and its metadata pairs wear-level without a repair
pass.

The gate is `tests/host/test_storage_powercut.c`, and it is exhaustive rather
than sampled:

1. Per geometry, run one clean burst of 96 appends and count every mutation
   operation it costs, in order: **918 ops** at 256-byte pages (820 programs,
   98 erases) and **305 ops** at 4 KiB pages (224 programs, 81 erases). The page
   is the unit littlefs programs through, so the two sweeps do not share cut
   points, and a sweep at one geometry is not evidence for the other.
2. For **every** N from 1 to that count: format the device, write the same
   catalog, replay the same burst with the Nth program or erase failing. The
   write that dies is **torn** — half of its bytes land before the failure —
   because a clean refusal is the easy case and a partial program is the one
   that happens. From that point the device is dead, as it is with the rail
   down.
3. Wipe the `kin_lfs_t` with `memset` instead of unmounting. A power cut does
   not give littlefs a chance to write anything on the way out, and a clean
   unmount would.
4. Restore power and remount. Assert:
   - **(a)** the filesystem mounts;
   - **(b)** every record whose append returned `KIN_LFS_OK` before the cut is
     present, whole, in order — plus the read-only catalog is byte-identical;
   - **(c)** the record in flight is **absent**, not half-valid: `log_read` must
     not return `KIN_LFS_OK` for it;
   - and the first append after recovery commits, so the result is a filesystem
     that works again rather than one that merely reads.

Result — 918 of 918 and 305 of 305 cut points, 9,810 checks, **0 failures**,
13.1 s (13.1–13.4 s across host runs):

| | 256 B pages | 4 KiB pages |
|---|---:|---:|
| Geometry | 64 × 4 KiB blocks | 16 × 128 KiB blocks |
| `cache_size` (§4) | 256 B | 4,096 B |
| Clean burst of 96 appends | 918 ops (820 programs, 98 erases) | 305 ops (224 programs, 81 erases) |
| Cut points swept | **918 of 918** | **305 of 305** |
| Cuts that left a **half-programmed page** on the media | 820 | 224 |
| In-flight record absent at a clean end (`KIN_LFS_ERR_RANGE`) | 824 | 209 |
| In-flight record refused as torn (`KIN_LFS_ERR_TORN`) | 0 | 0 |
| Commit landed, error reported anyway | 94 | 96 |
| Torn bytes that ever became part of a file | **0 B** | **0 B** |
| Checks in this sweep | 7,357 | 2,453 |

Each column is one full sweep with its own op count and its own assertion
count; 9,810 is their sum. Fewer ops at 4 KiB pages is expected — a program is a
whole page, so littlefs has fewer, larger writes to make — but the property
being tested is the same, and it is not implied by the other geometry.

Two of those numbers deserve a sentence each, because they are the interesting
result and not a gap:

- **0 bytes of torn tail reached a file, at either geometry.** The
  half-programmed page is really on the media — the fake wrote it — but littlefs
  only moves a file's size in a metadata commit whose CRC either lands or does
  not, so the torn bytes are never inside the file at all. That is the property
  being bought: the file ends at the last good commit, and the reader never has
  to reason about the garbage behind it.
- **94 and 96 late commits.** The commit landed and the error came after it, so
  the caller was told the append failed while the record is present and whole.
  It reads back complete, which is why (c) is written as "not `KIN_LFS_OK` for
  the in-flight record" rather than "the count must equal the committed count":
  an error means *unknown*, not *absent*, and the on-media record is the
  authority. A caller that needs exactly-once must key on the payload, not on
  the return code.

The framing CRC is the second line and is tested directly: a frame with a wrong
CRC, and a frame whose body is shorter than its own header claims, are both
absent in `test_storage_lfs.c` — `KIN_LFS_ERR_TORN`, and nothing behind them is
exposed either.

### What the gate does not prove

- **Not the media.** A RAM fake has no page-program time, no read-disturb, no
  bad blocks, no write cache, no erase-group aliasing. It models ordering and
  durability, not physics.
- **Not a transient error.** Every cut is permanent: once the Nth op fails, the
  device stays dead for the rest of the burst. A one-off write error that the
  device recovers from mid-burst is a different (and harder) case — the media's
  retry and bad-block policy is the eMMC/NAND binding stage's problem.
- **Not a full device.** Neither the sweep nor `test_storage_lfs.c` fills the
  filesystem, so out-of-space handling is exercised only where littlefs'
  compaction hits it incidentally.

## 7. The eMMC binding, and what is still out of scope

`src/storage_emmc.c` is the other side of the seam. It is small because littlefs
asks for the right things: `lfs_bd_read`'s bypass condition and `lfs_bd_flush`
only ever call the vtable with an offset and a length that are whole multiples
of `read_size`/`prog_size`, and the binding sets both to the medium's own block
size. So a request is already a whole number of 512-byte eMMC blocks and the
translation is bounds, alignment and the partition offset — not a bounce buffer.

### Geometry is discovered, then validated by the guard that already existed

`kin_storage_emmc_bind` asks the medium (`api->init`) what it is and derives the
four numbers from the answer; [BOOT](BOOT.md) §3 has the table and what the
module does and does not report today (512-byte blocks; **no** capacity, because
`nsx-emmc` v0.0.1 does not parse the card's CSD — so the partition size is the
build knob `KIN_EMMC_PARTITION_BYTES`, clipped to the medium when a future
revision does report one).

The refusals are split on purpose:

| Refusal | Where | Status |
|---|---|---|
| a logical block under 128 B (littlefs' ctz arithmetic), medium capacity arithmetic overflow, a partition below four littlefs blocks, a page wider than the whole partition | `derive_geometry`, `src/storage_emmc.c:221` | `KIN_EMMC_ERR_GEOMETRY` |
| a page this build's static caches cannot serve; page/block/erase inconsistency | `geometry_ok`, `src/storage_lfs.c:271` | `KIN_LFS_ERR_GEOMETRY` |

A capacity that is **not** a whole number of littlefs blocks is not on that
list, and is not a refusal: it is rounded **down** — the division at
`src/storage_emmc.c:243` and the re-quantisation at `:247` — because the tail of
the partition is not the filesystem's to describe. That is the same rule the
medium's own smaller capacity follows: a card that reports less than the build
knob shrinks the filesystem rather than being rejected. What is refused is a
partition too small to be a filesystem at all (fewer than four blocks: two
metadata pairs and a file), and a page wider than the whole partition. The
rounding is pinned by `tests/host/test_storage_emmc.c` ("a non-multiple capacity
binds rather than being refused"): 263,680 B reported becomes a 262,144 B
partition, 1,536 B of tail is dropped, and the tail is not addressable.

One guard decides whether littlefs can be driven, and it is the one that already
existed — the binding reports and does not judge. A medium stating an 8 KiB page
binds, reports 8192, and is refused at mount rather than silently given a 4 KiB
cache (`tests/host/test_storage_emmc.c`, "a page the static caches cannot serve
is refused by the guard").

### Erase is a no-op on this medium

`nsx_emmc.h` has `block_read` and `block_write` and no erase command, so the
binding has nothing to call; and an eMMC is a managed device whose controller
owns the erase blocks and the wear levelling. Writing a block of `0xFF` through
the FTL instead would cost a full block program on every littlefs erase — more
wear, not less — and would not free anything on the medium.

What makes that safe is **not** the erased pattern. `lfs_dir_fetchmatch` reads
the revision from offset 0 of both blocks of a metadata pair and keeps the
greater one (`third_party/littlefs/lfs.c:1110-1131`), and a commit is only
believed if its tag chain and CRC verify (`lfs.c:1173-1215`). Revisions are
monotonic per pair across relocations, so the stale bytes a no-op erase leaves
behind carry lower revisions and lose.

That argument is tested rather than asserted.
`tests/host/test_storage_emmc.c` runs the whole storage stack over a stub whose
erase returns 0 and leaves the old bytes in place, and sweeps a power cut across
every program of a 40-record burst (104 cut points, torn half-programs
included). Result: 104 of 104 cut points, the catalog byte-identical every time,
every verified record whole and in order, and the first append after recovery
commits. The same file also remounts over that medium after a catalog write and
five appends and reads everything back byte-identical.

**This is not the same gate as §6 and does not replace it.** §6 sweeps two
erase-modelling geometries with 918 and 305 cut points; §7's sweep asks the same
property of the medium the product actually uses, where erase does nothing. Both
run; neither implies the other.

### Still not in this stage

- **The production partition layout.** Where the image lives, how big it is, and
  how it is reserved are flashing-tool and linker decisions
  ([HARDWARE](HARDWARE.md)), not filesystem ones. The binding exposes exactly
  two knobs — `KIN_EMMC_PARTITION_FIRST_BLOCK` and `KIN_EMMC_PARTITION_BYTES` —
  and the host test is built with the first set to 8 so that "address 0 of the
  vtable is medium block 8" is asserted rather than read. The second knob has a
  floor the audio side sets: the shipped ten assets are 56,683,742 B, so a card
  carrying them needs `KIN_EMMC_PARTITION_BYTES=58413056` and the 4 MiB default
  holds only the pack and the log ([ASSETS](ASSETS.md) §4).
- **Writing the audio files from the firmware.** `src/storage_lfs.c` has no
  generic file writer, because nothing on the device writes audio: the pack, the
  manifest and the bytes arrive in one host pass ([ASSETS](ASSETS.md) §4). The
  stream primitive added for reading is read-only by construction — there is no
  `kin_lfs_stream_write` and no `O_CREAT` outside `kin_lfs_catalog_write`.
- **Generating a catalog.** This repository never emits a pack
  ([CATALOG](CATALOG.md) §1). `kin_lfs_catalog_write` stores bytes; making them
  is pica's job. The boot path consumes a pack that pica produced
  (`tests/host/fixtures/catalog.seed.pack`).
- **Real eMMC behaviour of any kind.** Timings, mount time, endurance,
  erase-group aliasing and the 8-bit bus are all unproven without a probe, and
  [BOOT](BOOT.md) §5 lists each one with what would settle it.

## 8. Reproducing this

```
cd /Volumes/KIN/FIRMWARE/branchOS
cmake --preset host-debug
cmake --build --preset host-debug
ctest --preset host-debug
```

`storage_lfs` prints its static buffer cost, the catalog write cost and the host
mount timing; `asset_store` prints the manifest geometry, the RAM the store adds
and every refusal by name ([ASSETS](ASSETS.md) §7); `storage_powercut_p256` and
`storage_powercut_p4k` each print their geometry's sweep (op mix, cut points
and result); `storage_powercut_union` proves the two rows cover every cut
point of the original single-process sweep. The binary also accepts a geometry
index (`0` or `1`), `--list` and `--counts`; no argument still runs both
geometries in one process. `storage_nand_geometry` prints the derived
`cache_size` and the work it did at 256 B and at 4 KiB pages; `storage_emmc` prints the geometry
the binding derived from the medium, both refusals, the no-op-erase round trip,
the boot outcomes (including the real 1.05 MiB pack) and the cut sweep on the
no-op-erase medium. All are ordinary CTest tests in
`tests/host/CMakeLists.txt`, so `make ci` runs them with the rest of the host
suite.

On this host the two power-cut rows cost about 19 s of `ctest -j 4` wall time
(918 + 305 formats and replays, 33 s of CPU), essentially all of the storage
quartet. Splitting by geometry lets `-j 4` overlap them; sweeping *every* cut
point at *both* geometries is still the price, not sampling. If it ever needs
to come down, reduce `BURST_RECORDS` in
`tests/host/test_storage_powercut.c` (the sweep stays exhaustive over whatever
burst it is given) rather than sampling the range or dropping a geometry.

A build that must not pay the 4 KiB-page SRAM bill can lower the maximum page it
serves — the two tests then report the 4 KiB cases as skipped, which is honest
about what was not proved:

```
cmake -S . -B build/host-page256 -G Ninja -DAP510_HOST_TESTS=ON \
      -DCMAKE_BUILD_TYPE=Debug -DAP510_LFS_MAX_PAGE_SIZE=256
```
