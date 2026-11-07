# STORAGE — littlefs on a block device

**Status:** the filesystem layer, with a RAM block device in the host tests. The
eMMC binding, its partition, and the NSX `nsx-emmc` module are **a later
stage** (§7). Nothing here talks to a physical device.

`src/storage_lfs.c` mounts a littlefs image over a block-device vtable that
states its own geometry, holds a write-once `/catalog.pica` and an append-only
`/user.log`, and is built with no heap at all. The engine is vendored upstream
littlefs v2.9.3 — provenance, version pin and hashes in
`third_party/littlefs/README.md`.

For the read side of the catalog (`src/catalog_mount.c`, the pica v2 wire), see
[CATALOG](CATALOG.md). This document is about *where the bytes live*, not what
they mean.

---

## 1. What this stage is, and what it is not

| | |
|---|---|
| **In** | a block-device vtable with geometry; a RAM fake with erase-before-program and no in-place reprogram; littlefs v2.9.3 mounted with `LFS_NO_MALLOC`; two files with different write disciplines; a power-cut gate that fails every write and erase of a burst in turn |
| **Out** | the eMMC driver and its partition; `nsx-emmc` in `modules/`/`nsx.yml`; the production NAND layout; formatting on a real device; generating a catalog pack (that is pica's job, see [CATALOG](CATALOG.md) §1); any UI |

The vtable is the seam. A host test supplies a RAM fake; the later eMMC stage
supplies `nsx-emmc` behind the same four numbers. Nothing above
`kin_blockdev_io_t` changes when that happens.

## 2. Media

| Path | Media | Why |
|---|---|---|
| Test / EVB | **eMMC** (the module's, via `nsx-emmc`) | the board's bulk storage; byte-addressable program, block erase |
| Product | **ULP NAND** | cost and standby current at the device's price point |
| Host tests (this stage) | **RAM fake** | no device, no network, no toolchain; the fake models the rules that matter (§3) |

Both media are *page-program, block-erase* devices: a program writes a page and
may only clear bits within it, an erase returns a whole erase unit to 0xFF, and
a byte can only be programmed again after its block is erased. That is the
model the fake enforces and the model the layout is designed against — nothing
in `src/storage_lfs.c` assumes NOR byte-write semantics, and nothing assumes a
device that can be rewritten in place.

The absolute numbers in this document come from the RAM fake on a workstation.
They measure **littlefs' work**, not the media's: an eMMC page program is
hundreds of microseconds, and the mount timing in §4 is the host's 4 µs, not a
figure to plan a boot budget around.

## 3. Geometry and the block-device vtable

`kin_blockdev_io_t` (`src/storage_lfs.h:164`) is the same shape as the
read-only `kin_catalog_io_t` in `catalog_mount.h`, widened with write, erase and
a geometry:

| Field | Meaning | Host/tests | Note |
|---|---|---:|---|
| `read` | copy `len` bytes at absolute `addr` into the caller's buffer | 256-byte aligned | always page-aligned |
| `write` | program `len` bytes at `addr` | page-aligned, never spans a block | the range is erased; any value is legal (not a bit-clear-only interface) |
| `erase` | erase `[addr, addr+len)` | block-aligned, `len` = `block_size` | a device with a larger physical erase unit must round out — see below |
| `geom.capacity` | bytes addressable through the vtable | 262,144 | |
| `geom.block_size` | the logical littlefs block | 4,096 | one file head costs at least one block |
| `geom.page_size` | minimum program **and** read unit | 256 | littlefs `read_size` = `prog_size` |
| `geom.erase_size` | the media's erase granularity | 4,096 | checked against `block_size`, not assumed equal |

`src/storage_lfs.c:240` (`geometry_ok`) refuses a device that littlefs could
not drive correctly, before littlefs sees it:

- every field non-zero, no NULL callback;
- `capacity` a whole number of blocks, and at least 4 blocks (two metadata
  pairs plus a file);
- `page_size` divides `block_size`, `cache_size` is a whole number of pages and
  divides `block_size` — these are littlefs' own cache rules, and a device that
  cannot be served by the static caches is `KIN_LFS_ERR_GEOMETRY`, not an
  `LFS_ASSERT` halfway through a write;
- `block_size` and `erase_size` are whole multiples of one another.

**Erase granularity is the one place the two media differ meaningfully.** Here
`erase_size == block_size`, which is the easy case. A NAND part whose erase unit
is larger than the littlefs block (or an eMMC whose erase group is) must have
its binding round the range outward and keep every littlefs block inside one
erase group, because erasing a group takes its neighbours with it. That
constraint belongs to the binding stage and to the partition layout, not to this
one.

There is deliberately no `sync` in the vtable: `bd_sync`
(`src/storage_lfs.c:230`) is a no-op, because a successful `write` is already on
the media here. A backend **with** a write cache must flush it inside `write`
before returning — littlefs calls `cfg->sync` unconditionally, so the hook
exists and returns 0; it is not a place to defer durability to.

## 4. The littlefs configuration and what it costs

`configure()` (`src/storage_lfs.c:276`) maps geometry to `struct lfs_config`
field by field and supplies the three buffers littlefs would otherwise
allocate:

| `lfs_config` | Value | Where it comes from |
|---|---|---|
| `read_size` / `prog_size` | `geom.page_size` | the device |
| `block_size` | `geom.block_size` | the device |
| `block_count` | `capacity / block_size` | the device |
| `cache_size` | **256** | `KIN_LFS_CACHE_SIZE` (`src/storage_lfs.h:129`) |
| `lookahead_size` | **32** | `KIN_LFS_LOOKAHEAD_SIZE` (`src/storage_lfs.h:130`), one bit per block → 256 blocks of search |
| `block_cycles` | **500** | `src/storage_lfs.c:52` — littlefs relocates a metadata pair after this many erases |
| `read_buffer` / `prog_buffer` | statics | `src/storage_lfs.c:38-39` |
| `lookahead_buffer` | static | `src/storage_lfs.c:40` |
| `name_max`, `file_max`, `attr_max`, `metadata_max`, `inline_max` | 0 (defaults) | littlefs' own defaults, sized from the block |

### The SRAM bill

Measured, not estimated — the host column is printed by `test_storage_lfs.c`
(`kin_lfs_buffer_bytes()` + `sizeof(kin_lfs_t)`), the ARM column is
`arm-none-eabi-size` on `storage_lfs.o` and `sizeof(kin_lfs_t)` from an
`arm-none-eabi-gcc -Os` compile for Cortex-M55 (Arm GNU Toolchain 15.2.1):

| | Host (64-bit, test) | Cortex-M55 (`-Os`) |
|---|---:|---:|
| `s_read_buffer` + `s_prog_buffer` | 512 B | 512 B |
| `s_lookahead_buffer` | 32 B | 32 B |
| `s_catalog_file_buffer` | 256 B | 256 B |
| `s_log_file_buffer` | 256 B | 256 B |
| `s_scan_buffer` (one record's payload) | 248 B | 248 B |
| `s_owner` (the one-mount claim) | 8 B | 4 B |
| `kin_lfs_t` (`lfs_t` + `lfs_config` + the vtable copy) | 336 B | 252 B |
| **Total RAM** | **1,640 B** | **1,560 B** |
| Flash: `lfs.c` / `lfs_util.c` / `storage_lfs.c` | — | 18,530 + 128 + 3,988 B |

`sizeof(lfs_t)` is 128 B and `sizeof(struct lfs_config)` 84 B on Cortex-M55
(160 B and 120 B on a 64-bit host); the difference in the totals is pointers.
The buffers are static and shared, so
**one image is mounted at a time**: a second `kin_lfs_mount` while one is live
is `KIN_LFS_ERR_BUSY` (`src/storage_lfs.c:342`), not a corrupted pair, and the
static cost is paid once for the whole firmware regardless of device size.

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
  `s_catalog_file_buffer` (`src/storage_lfs.c:41`) and
  `s_log_file_buffer` (`src/storage_lfs.c:42`), one each so a burst in the log
  cannot alias the catalog's cache.

## 5. The two-file layout

| Path | Discipline | Enforced by |
|---|---|---|
| `/catalog.pica` | written **once**, read-only afterwards | `kin_lfs_catalog_write` (`src/storage_lfs.c:415`) stats the device's own directory first and opens with `LFS_O_EXCL`; there is no update, replace or truncate entry point. The rule lives on the media, so a remount does not forget it |
| `/user.log` | **append-only**, one framed record per call | `kin_lfs_log_append` (`src/storage_lfs.c:511`) opens with `LFS_O_APPEND`, writes, closes; there is no seek, overwrite or delete in the API |

A failed catalog write removes the partial file before returning. A short
catalog is worse than no catalog: a later mount would open it and hand a row
draw bytes that are not there.

Both disciplines are checked against the device, not against a flag:
`tests/host/test_storage_lfs.c` writes an 8 KiB catalog and re-reads it in three
uneven pieces across a block boundary (`:380`, `:399`), refuses the second
write (`:403`), refuses it again after a remount (`:417`), then appends five
records of 0/1/8/61/248 bytes and reads each one back byte-identical (`:479`).
The bytes stored are opaque to this layer: the fixtures are a `fill_pattern`
stream, not a pica pack, because producing one is pica's job ([CATALOG](CATALOG.md)
§1).

### `/user.log` record framing

| Offset | Size | Field |
|---:|---:|---|
| 0 | 2 | magic `0x4C4B` — bytes `'K','L'` on the wire |
| 2 | 2 | payload length, `<= 248` |
| 4 | 4 | CRC-32/IEEE (poly `0xEDB88320`, init/xor-out `0xFFFFFFFF`) of the payload only |
| 8 | n | payload |

Header 8 + payload 248 = 256 = `cache_size`, so **one record is one cache line
and one program**: an append cannot tear across a page boundary for a reason of
our own making.

The reader validates in this order — magic, then length against the framing
bound, then the CRC over exactly that many bytes (`log_scan`,
`src/storage_lfs.c:574`; `kin_lfs_log_read`, `src/storage_lfs.c:667`). A record
that fails any of them is **not exposed at all**: `kin_lfs_log_count` stops in
front of it and `kin_lfs_log_read` answers `KIN_LFS_ERR_RANGE` (a clean end) or
`KIN_LFS_ERR_TORN` (bytes that are not a frame), never a partial record.

### Measured, on the host RAM fake

| | |
|---|---:|
| Catalog image written | 8,192 B |
| Bytes the device was asked to program | 8,960 B (**+768 B, 9.4 %** — metadata, the file head, page rounding) |
| Write time | ≈40 µs (37–48 µs across host runs) |
| Mount time, 256 KiB image | best 4–5 µs, mean 4.5–5.8 µs (20 consecutive remounts, host) |
| Record overhead | 8 B per record, once |

The catalog figure is one pass; a real seeded pack is 1.1 MB ([CATALOG](CATALOG.md)
§1), which needs a device of that size — the 256 KiB fake deliberately does not
model it, and §2's media do.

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

1. Run one clean burst of 96 appends and count every mutation operation it
   costs, in order: **918 ops — 820 programs, 98 erases**.
2. For **every** N from 1 to 918: format the device, write the same catalog,
   replay the same burst with the Nth program or erase failing. The write that
   dies is **torn** — half of its bytes land before the failure — because a
   clean refusal is the easy case and a partial program is the one that
   happens. From that point the device is dead, as it is with the rail down.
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

Result — 918 of 918 cut points, 7,353 checks, **0 failures**, 7.5 s:

| | |
|---|---:|
| Cut points swept | 918 of 918 (820 programs, 98 erases) |
| Cuts that left a **half-programmed page** on the media | 820 |
| In-flight record absent at a clean end (`KIN_LFS_ERR_RANGE`) | 824 |
| In-flight record refused as torn (`KIN_LFS_ERR_TORN`) | 0 |
| Commit landed, error reported anyway | 94 |
| Torn bytes that ever became part of a file | **0 B** |

Two of those numbers deserve a sentence each, because they are the interesting
result and not a gap:

- **0 bytes of torn tail reached a file.** The half-programmed page is really
  on the media — the fake wrote it — but littlefs only moves a file's size in a
  metadata commit whose CRC either lands or does not, so the torn bytes are
  never inside the file at all. That is the property being bought: the file
  ends at the last good commit, and the reader never has to reason about the
  garbage behind it.
- **94 late commits.** The commit landed and the error came after it, so the
  caller was told the append failed while the record is present and whole. It
  reads back complete, which is why (c) is written as "not `KIN_LFS_OK` for the
  in-flight record" rather than "the count must equal the committed count": an
  error means *unknown*, not *absent*, and the on-media record is the authority.
  A caller that needs exactly-once must key on the payload, not on the return
  code.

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

## 7. Not in this stage

- **The eMMC binding.** `modules/**` and `nsx.yml` are untouched: `nsx-emmc` is
  not enabled, because the block device here is a RAM fake and enabling a module
  that no code binds to would be a claim the tree cannot back. The binding must
  supply `read`/`write`/`erase`, the four geometry numbers, and a `write` that
  is durable on return.
- **The partition.** Where the image lives, how big it is, and how it is
  reserved against the application image are flashing-tool and linker decisions
  ([HARDWARE](HARDWARE.md)), not filesystem ones.
- **Generating a catalog.** This repository never emits a pack
  ([CATALOG](CATALOG.md) §1). `kin_lfs_catalog_write` stores bytes; making them
  is pica's job.
- **Mount-time repair policy.** `kin_lfs_mount` does not format and does not
  repair: a corrupt image is `KIN_LFS_ERR_CORRUPT` and the caller decides. A
  boot policy for that decision belongs with the boot path.

## 8. Reproducing this

```
cd ~/Desktop/FIRMWARE/AP510DL_TEMPLATE
cmake --preset host-debug
cmake --build --preset host-debug
ctest --preset host-debug
```

`storage_lfs` prints its static buffer cost, the catalog write cost and the host
mount timing; `storage_powercut` prints the op mix and the sweep result. Both
are ordinary CTest tests in `tests/host/CMakeLists.txt`, so `make ci` runs them
with the rest of the host suite.

On this host the pair costs about 7.5 s, essentially all of it the power-cut
sweep — 918 formats and replays. That is the price of sweeping *every* cut
point instead of sampling; if it ever needs to come down, reduce
`BURST_RECORDS` in `tests/host/test_storage_powercut.c` (the sweep stays
exhaustive over whatever burst it is given) rather than sampling the range.
