# littlefs — vendored

Upstream: <https://github.com/littlefs-project/littlefs>, tag **v2.9.3**.
Licence: **BSD-3-Clause** (`LICENSE.md` in this directory, and the SPDX header
on every source file).

Nothing in this directory has been edited. If a change is ever needed it goes
into `patches/` at the repository root, with a note here saying what it changes
and why — the same rule the Cordio ports follow.

## Version

`lfs.h` is the authority, not this file:

| | |
|---|---|
| `LFS_VERSION` | `0x00020009` → **2.9** (`lfs.h:24-26`) |
| `LFS_DISK_VERSION` | `0x00020001` → **2.1** on disk (`lfs.h:31-33`) |

The on-disk version is what a newer littlefs will read. Pinning it matters: a
device formatted by a later 2.x still mounts here as long as the disk version
stays 2.1, and the `LFS_VERSION` bump is what tells us when that stopped being
true.

## Provenance

Fetched as the upstream release tarball and copied verbatim:

    https://github.com/littlefs-project/littlefs/archive/refs/tags/v2.9.3.tar.gz
    sha256 9cf2e7db673ea27d967a54cdafe8f55a7ffe27c63a2070ff7424fadd559cad67

| File | sha256 |
| --- | --- |
| `lfs.c` | `4a221443c1936be4d41d8f400cd2fd055695196acadef35fcb227eb7e90f6db5` |
| `lfs.h` | `37cefbc6983f19ada481bda913199d917cbb8c82d53a43dca369d62f669c64e6` |
| `lfs_util.c` | `f2fbde533670560434bd9f5a547174cc7c5a4670a02c47b4bd85180dced8b2ec` |
| `lfs_util.h` | `03e912a6e9894c9d10c61f5da22b89ebe0bb778af67972d7b67a5f160731bf72` |
| `LICENSE.md` | `0cb4ff1daf5fdc1359c6a6ee3116092f08fc100c9d58b1b77ab17bfd801f856d` |

`cmp` against the unpacked tarball is clean for all five. Upstream's
`DESIGN.md`, `SPEC.md`, `benches/`, `runners/`, `tests/` and its own `Makefile`
are **not** vendored: they are documents and harnesses for people working on
littlefs, not files this firmware compiles or ships. `DESIGN.md` upstream is
the document to read before changing the engine; the parts that matter for
using it are summarised in `docs/STORAGE.md` §6.

## Why this is the right engine here (docs/STORAGE.md §6)

- **Power-loss resilience is the product requirement, and it is structural, not
  a repair pass.** A metadata update is committed as a new entry carrying a
  CRC and a sequence number; the commit point is one program. A write that dies
  halfway is discarded on the next mount because its CRC cannot verify, and the
  previous entry is still intact. Nothing is ever rewritten in place. The host
  test `tests/host/test_storage_powercut.c` fails the Nth program or erase of a
  burst for every N and remounts.
- **Wear levelling.** Metadata pairs relocate after `block_cycles` erase
  cycles, so the block holding a hot file's metadata is not the block that gets
  burned. Set to 500 in `src/storage_lfs.c`.
- **No heap when configured.** Built with `LFS_NO_MALLOC`, `lfs_malloc()`
  returns `NULL` (`lfs_util.h`), every cache comes from a caller buffer, and
  the configuration is a link-time fact rather than a convention: `nm` on the
  built library shows no `malloc`/`free` reference at all. See
  `docs/STORAGE.md` §4 for the measured SRAM bill.
- **No OS, no clock, no float, no stdio.** It needs `memcpy`/`memset`/`memcmp`
  and a block device, and nothing else.
- **Bounded RAM independent of device size.** `cache_size` and
  `lookahead_size` are the whole story; a 4 KiB or a 4 GiB device costs the
  same.

## How this tree is compiled

Both build files (`CMakeLists.txt` for the firmware, `tests/host/CMakeLists.txt`
for the host) define the same configuration, because lfs.h and lfs.c must agree
on it:

| Define | Why |
| --- | --- |
| `LFS_NO_MALLOC=1` | every buffer is static in `src/storage_lfs.c`; `lfs_file_open()` does not even exist in this configuration |
| `LFS_NO_DEBUG=1` | no `LFS_DEBUG` printf path |
| `LFS_NO_WARN=1` | no `LFS_WARN` printf path |
| `LFS_NO_ERROR=1` | no `LFS_ERROR` printf path |

`LFS_READONLY`, `LFS_THREADSAFE`, `LFS_MULTIVERSION` and `LFS_NO_ASSERT` are
deliberately **not** defined: the write path is the point of this stage, there
is one caller and no lock, the disk version is fixed by this pin, and a failed
assertion during bring-up is information.
