# BOOT — the boot order, and where the catalog comes from

**Status:** the boot sequence and the storage bring-up are implemented and
tested on the host (`tests/host/test_storage_emmc.c`, 6,286 checks, also clean under
AddressSanitizer/UndefinedBehaviorSanitizer as `make test-c` builds it). The medium
is the board's eMMC through the NSX `nsx-emmc` module. **Nothing in this
document has been run on hardware.** §5 lists exactly what that leaves unproven,
and it is a longer list than usual because an eMMC is a managed device: its
timings, its erase behaviour and its endurance are not visible from the host.

What this document covers: the order in which `main()` brings things up, what
each step refuses to do, what happens when storage is absent or damaged, and the
one thing that is *not* a boot failure — no catalog.

---

## 1. The boot order

`src/main.c` in order, with the storage step at 6:

| # | Step | Where | On failure |
|---:|---|---|---|
| 1 | Board power/clock bring-up — `am_bsp_low_power_init()` | `src/main.c:211` | nothing to do; RF crystal never starts |
| 2 | `nsx_core_init()` — runtime substrate | `src/main.c:216` | ITM + `nsx_core_fail_loop()` |
| 3 | ITM output on | `src/main.c:223` | — |
| 4 | CMSIS-NN smoke test | `src/main.c:229` | 1 s heartbeat loop, no runtime |
| 5 | miniBLE stack init (one scheduled image) | `src/main.c:265` | 30 s `[HIL]` report, then fail loop |
| 6 | **Storage: eMMC → littlefs → catalog and `/audio.index`** | `src/main.c:289` → `kin_storage_boot()` / `assets_boot()` | **never fatal** — see §4 |
| 7 | `creative_runtime_start()` — NemaGFX, WAMR, codec/I2S vtables, four RTIC hardware tasks | `src/main.c:293` | `[FATAL] creative runtime stopped` |

Steps 1–4 are the existing sequence and are unchanged. Step 6 sits immediately
before the runtime, because the catalog and audio manifest the UI/player use are
on the eMMC and bringing them up in one place is easier to reason about than
hiding it inside a service.

## 2. One image, one boot order

There is no BLE-only image and no second ELF: miniBLE, CDC, the bond journal,
NemaGFX, WAMR, the AIC3204/I2S vtables and littlefs playback are part of the
same `branchos` image. Consequently every boot runs the storage step;
there is no build with a different storage policy and no `AP510_ENABLE_BLE`
switch to check. `minible_engine`, TinyUSB and the miniBLE transport are linked
unconditionally; `AP510_UI_SOURCE` selects only which UI source draws and
`AP510_ENABLE_USB_MSC` only decides whether the LUN is exposed. The historical
two-image/boot-timing question is recorded in `docs/BLE_MIGRATION.md` and
superseded by integration 1 of `docs/RTIC_ADR.md`.

## 3. The medium, and what it reports

`src/storage_emmc.c` binds the storage block vtable (`kin_blockdev_io_t`,
`src/storage_lfs.h`) to the eMMC in three steps.

**1. `nsx_emmc_init()`** (`src/storage_emmc.c:82`) — the module's own defaults
verbatim: SDIO instance 0, 4-bit bus, 48 MHz, `enable = true`. The module powers
the `VCC_EMMC0`/`VCCQ_EMMC0` rails itself and waits 50 ms; without that call the
card detection hangs indefinitely on real hardware (the module's README
documents finding this empirically, and it is the reason the module exists
rather than a driver being copied in). The binding does **not** override the bus
width: the EVB is documented as 8-bit, but that is a hardware fact this tree
cannot verify without a probe, so the module's default is kept and recorded in
§5 as unproven.

**2. Discovery** (`src/storage_emmc.c:221`, `derive_geometry`) — the geometry is
derived from what the medium states, and the littlefs geometry follows from it:

| littlefs | Value on this board | Where it comes from |
|---|---|---|
| `read_size` / `prog_size` | **512 B** | the module's transfer unit (`nsx_emmc_block_read/write` move 512-byte blocks) |
| `cache_size` | **512 B** | derived from the page, `kin_lfs_cache_size_for` |
| `block_size` | **4096 B** | `KIN_EMMC_LFS_BLOCK_BYTES`, one erase call wide |
| `block_count` | partition bytes / 4096 | the partition knob, clipped to the medium |
| `erase_size` | **4096 B** | equal to `block_size` |

What the medium actually reports today, stated plainly:

- **block size: 512 B.** Not queried — it is a constant of the module's API. The
  binding falls back to `KIN_EMMC_MEDIUM_BLOCK_BYTES` when the medium states
  nothing, which is what happens today.
- **capacity: not reported.** `nsx-emmc` v0.0.1 leaves `nsx_emmc_config_t.
  block_count` at 0; the module's README lists "card capacity introspection
  (CSD/EXT-CSD parsing)" as not yet implemented. So the partition size is a
  build knob, `KIN_EMMC_PARTITION_BYTES` (default 4 MiB), and the binding takes
  the **smaller** of that and the medium's own figure when a future module
  revision reports one. A card smaller than the build expected shrinks the
  filesystem instead of reading past the end of the card.
- **partition offset: `KIN_EMMC_PARTITION_FIRST_BLOCK`** (default 0). Address 0
  of the vtable is that medium block, so a leading reserved area is expressible
  without touching code. The host test is built with it set to 8 and asserts
  that the first 8 medium blocks are still `0xFF` after a format
  (`tests/host/test_storage_emmc.c`, "the medium blocks before the partition are
  untouched").

**3. Refusals, in two places and for two different reasons.**

- `derive_geometry` refuses what the binding cannot express:
  `KIN_EMMC_ERR_GEOMETRY` for a partition below four littlefs blocks (two
  metadata pairs and a file), for a capacity that is not a whole number of
  blocks, and for arithmetic that would overflow.
- `kin_lfs_mount` refuses what littlefs cannot be driven with:
  `KIN_LFS_ERR_GEOMETRY` for a page larger than this build's static caches, and
  for any other inconsistency in the geometry (`geometry_ok`,
  `src/storage_lfs.c`). The binding deliberately does **not** re-check those:
  one guard, on the values littlefs is actually given. A medium stating an 8 KiB
  page is the worked example — it binds, it reports 8192, and the mount refuses
  it with a named status rather than a silent 4 KiB cache
  (`tests/host/test_storage_emmc.c`, "a page the static caches cannot serve is
  refused by the guard").

**Erase is a no-op on this medium, and that is a decision.** `nsx_emmc.h` has
`block_read` and `block_write` and no erase command at all, so there is nothing
to call; and an eMMC is a managed device whose controller owns the erase blocks
and the wear levelling, so a host-side "erase" would free nothing while writing
a block of `0xFF` through the FTL would cost a full block program on every
littlefs erase. What makes a stale block lose is the metadata pair's revision
counter, not the erased pattern (`third_party/littlefs/lfs.c:1110-1131`,
`lfs_dir_fetchmatch`), so littlefs does not need the pattern. `docs/STORAGE.md`
§7 carries the argument and the test that backs it; §5 below carries what it
does **not** cover.

## 4. When storage is absent or damaged: boot continues

`kin_storage_boot()` (`src/storage_emmc.c:452`) is the whole sequence — bind,
mount, stat the catalog, mount the pack — and it returns `KIN_EMMC_OK` for every
outcome a device can survive. The three status fields say what actually
happened; none of them is fatal, and `main()` prints them all.

These are the **formats** `main()` prints, filled in with what the committed
test pack and the default 4 MiB partition give: `printf` at `src/main.c:65`,
`:83`, `:87`, and the values parsed out of `tests/host/fixtures/catalog.seed.pack`
(676,908 B, pica wire v3; header says 10 records, 23 vocabulary entries, 2
credit roles; row 0 is id 1, track 1, 463 s, title "Part I - Acknowledgement").
**No board has printed them** — nothing in this tree has run on hardware
(docs/ASSETS.md §6):

```
[INFO] storage: medium=nsx-emmc bind=KIN_EMMC_OK fs=KIN_LFS_OK catalog=KIN_CATALOG_OK (676908 B, 4194304 B littlefs capacity)
[INFO] catalog: 10 records, 23 vocab, 2 roles, mounted from eMMC
[INFO] catalog: row 0 id=1 track=1 duration=463 s title="Part I - Acknowledgement"
```

`assets_boot()` adds up to two more lines, and those have never been printed by
anything at all — not a board and not a host test (`docs/ASSETS.md` §5 is the
only description of them). Their shape, from `src/main.c:161` and `:194`, is:

```
[INFO] assets: 10 of 10 resolve, 512 B stream buffer, 416 B manifest
[INFO] assets: id <lowest id> <size> B "audio/<sha256>.mp3", first 64 B read
```

They require three things at once, and the image in the block above has none of
them — the host test writes the pack and nothing else, into a 4 MiB partition: a
`/audio.index` in the image, a partition big enough for the files it names (the
shipped ten assets are 56,683,742 B, so 58,413,056 B — the 4 MiB default cannot
be the partition that prints these lines, docs/ASSETS.md §4), and the files
present at their declared sizes. On that image the same code prints instead:

```
[WARN] assets: manifest unavailable (KIN_ASSET_ERR_NO_INDEX); playback of every record is refused
```

and once the manifest is written but the audio is not, it prints the manifest
line with zero resolved plus the two refusals that follow from it
(`src/main.c:161`, `:166`, `:179` — the verify pass names the entry, then the
lookup for the lowest id names it again):

```
[INFO] assets: 0 of 10 resolve, 512 B stream buffer, 416 B manifest
[WARN] assets: id 712310944 is KIN_ASSET_ERR_NOENT; playback of that record is refused
[WARN] assets: id 712310944 does not resolve (KIN_ASSET_ERR_NOENT)
```

The catalog and the audio manifest are independent: the shipped seed pack's
ten records all carry a non-zero `audio_asset` (core offset 30, pica `CATALOG.md`
§6) and an agreeing explicit 12-byte `AUDIO` frame, while the audio lines above
are driven by `/audio.index` and would read the same whatever the pack said.
The separate `tests/host/fixtures/catalog.none.pack` fixture covers the
NONE/asset-0 refusal state (docs/ASSETS.md §6, docs/CATALOG.md §1).

| Situation | `bind_status` | `fs_status` | `catalog_status` | Boot | Reachable today? |
|---|---|---|---|---|---|
| everything present | `KIN_EMMC_OK` | `KIN_LFS_OK` | `KIN_CATALOG_OK` | catalog mounted | only after a provisioning pass (§4.1) |
| no card / card does not come up | `KIN_EMMC_ERR_MEDIUM` | `KIN_LFS_ERR_NOFS` | `KIN_CATALOG_ERR_UNMOUNTED` | continues | yes |
| image formatted, never provisioned | `KIN_EMMC_OK` | `KIN_LFS_ERR_NOENT` | `KIN_CATALOG_ERR_MISSING` | continues | only after a provisioning pass (§4.1) |
| image present, no catalog file | `KIN_EMMC_OK` | `KIN_LFS_ERR_NOENT` | `KIN_CATALOG_ERR_MISSING` | continues | only after a provisioning pass (§4.1) |
| catalog file present, not a pack | `KIN_EMMC_OK` | `KIN_LFS_OK` | `KIN_CATALOG_ERR_MAGIC` (or `_CRC`, `_BOUNDS`, …) | continues | only after a provisioning pass (§4.1) |
| image corrupt / blank | `KIN_EMMC_OK` | `KIN_LFS_ERR_CORRUPT` | `KIN_CATALOG_ERR_UNMOUNTED` | continues | **yes — this is every first boot of a bare card** |

Two rules hold across the table:

- **Nothing is repaired.** `kin_lfs_mount` does not format and does not repair,
  and the boot path does not either. A corrupt image stays corrupt until it is
  provisioned again — and provisioning is a host pass, not a boot action (§4.1).
  A device that silently reformatted the user's storage would be worse than one
  with no catalog.
- **Nothing half-valid is exposed.** `kin_catalog_mount` zeroes the mount before
  it reads a byte, so a refused mount leaves every reader with
  `KIN_CATALOG_ERR_UNMOUNTED` rather than a struct that points into garbage. The
  host test asserts this for the absent and corrupt cases.

### 4.1 What a provisioned image is, and what builds one

Every row of that table except the last one is a state of an image **somebody
provisioned**, and `kin-provision` (in `rust/tools`) now builds such an image on
a host. Stated with the evidence:

- `kin_lfs_format` (`src/storage_lfs.c:362`) and `kin_lfs_catalog_write`
  (`src/storage_lfs.c:467`) still have **no caller in the firmware**:

  ```
  $ grep -rn 'kin_lfs_format(\|kin_lfs_catalog_write(' --include=*.c --include=*.h src/ | grep -v '^src/storage_lfs'
  (no output)
  ```

  Their one caller is the host writer `kin-provision` generates and compiles at
  run time (`HELPER_SOURCE` in `rust/tools/src/provision_helper.rs`): the image
  is formatted by `kin_lfs_format` and the pack is written by
  `kin_lfs_catalog_write`, so the provisioning pass uses the firmware's own
  writer, read-only rule included, rather than a re-implementation
  ([ASSETS](ASSETS.md) §4).
- A **bare eMMC has no littlefs superblock**, and step 2 of the boot sequence
  deliberately does not create one. So the first boot of an unprovisioned card
  always lands on the last row: `KIN_LFS_ERR_CORRUPT`, no mount, no catalog. The
  host test pins exactly that outcome on a blank medium
  (`tests/host/test_storage_emmc.c:753-762`, which prints
  `fs=KIN_LFS_ERR_CORRUPT`).
- Consequently **the boot path issues no medium write at all**: bind, mount, stat,
  read and stream are the only calls it makes. Every write in the storage layer
  happens in a host test or in the provisioning tool.

What is still missing is the last mile, and it is not a boot-code gap: the tool
produces a **file** — a littlefs image, or a directory tree — and nothing in this
tree writes that file onto the card. `tools/ap510l_flash.py` programs the
firmware image through J-Link, not a filesystem image; there is no raw block
writer over SDIO and no MSC export in this template. So the order of operations
on real hardware is: run the provisioner on a host, deliver the image to the
eMMC by a means that does not exist here yet, then boot — and §5 records that as
unproven rather than as done.

The `nm` check that motivated this stage, on the default image:

```
$ arm-none-eabi-nm build/gcc-debug/branchos | grep kin_catalog
0041163a T kin_catalog_first_row
00411108 T kin_catalog_mount
004114e2 T kin_catalog_row_at
00411024 T kin_catalog_status_name
004113a8 T kin_catalog_string_at
004110f8 T kin_catalog_unmount
```

Before this change the same command returned **0 symbols**: `src/catalog_mount.c`
was in the executable's source list but nothing referenced it, so
`--gc-sections` removed all of it. `kin_storage_boot` now calls
`kin_catalog_mount`, and `storage_boot` in `main.c` calls `kin_catalog_first_row`,
which is what keeps the whole family in the image. The same rule now covers the
audio side (`config/image-symbols.json`, `docs/ASSETS.md` §5).

### 4.2 The audio manifest at boot: what resolves, and what does not

`assets_boot()` (`src/main.c:135`) runs straight after `storage_boot()`
(`src/main.c:271`) and asks the card a different question than the catalog does.
The catalog says what may be **drawn**; the manifest says what may be **heard**,
and a card can carry the first without the second — a pack whose records name
assets that were never provisioned is a real state, and it must be a named
refusal at boot rather than silence at the first play.

| Step | Call | What a refusal means |
|---|---|---|
| 1 | `kin_asset_store_bind` (`src/main.c:148`) | no `/audio.index`, or a manifest that is not the pinned format (`KIN_ASSET_ERR_NO_INDEX`, `KIN_ASSET_ERR_INDEX`). Every record's audio is refused |
| 2 | `kin_asset_verify` (`:155`) | the walk itself failed; per-entry verdicts are `KIN_ASSET_ERR_NOENT` / `_SIZE` for a manifest entry whose file is gone or is not the length declared |
| 3 | `kin_asset_lookup` (`:177`) | the lowest id does not resolve — the same call, and the same statuses, a playback path gets |
| 4 | `kin_asset_read_begin` / `_read` / `_end` (`:183`, `:186`, `:187`) | the bytes are not readable even though the entry is: 64 bytes are read, which is one page of stream through the caller's buffer |

None of the four halts the boot and none is silent: each prints the status name.
The report is bounded work — the index is 416 B for the ten shipped assets and
the probe reads 64 bytes, so boot does not walk 56 MB of MP3 (and this build has
no sha256 to verify it with anyway). `docs/ASSETS.md` §5 is the table of statuses
and what a playback caller should do with each.

## 5. What is unproven without hardware

This is the honest part. Everything below is a claim this tree cannot make yet,
and none of it is implied by the host test passing.

| Unproven | Why it cannot be shown on a host | What would show it |
|---|---|---|
| **Real eMMC timings** — init, 512-byte program, multi-block read | the host stub has no page-program time, no command latency, no busy signalling | a probe run with SWO timestamps around `nsx_emmc_init` and a single-block write |
| **Real mount time** | the 4–5 µs in `docs/STORAGE.md` §5 is the host RAM fake, not a card | timestamp `kin_storage_boot` on the device; the pack is 676,908 B and littlefs reads it lazily, so the mount should stay small — measure, do not assume |
| **Actual write endurance** | a RAM stub never wears out; the eMMC's erase-block size and wear-levelling are inside the controller | the module exposes no erase and no health data, so this is a vendor-datasheet question, not a measurement this tree can make |
| **Erase-group aliasing** | the binding's erase is a no-op, so there is no group to alias — but that also means nothing here proves the *device's* internal erase is aligned to what littlefs assumes | only a real power-cut test on hardware, or the module growing an erase/discard call |
| **Power cut on the real medium** | `tests/host/test_storage_emmc.c` sweeps 104 program cut points over a stub that models "program over programmed bytes, erase does nothing". It is evidence for the *logic*, not for the card's behaviour when its rail drops mid-program | a HIL rig that cuts `VCC_EMMC0` at random, repeatedly, and checks the catalog and log afterwards |
| **8-bit vs 4-bit bus** | the module defaults to 4-bit; the EVB is documented as 8-bit | one probe run with `bus_width = NSX_EMMC_BUS_WIDTH_8` and a comparison — until then the default stands |
| **`nsx-emmc`'s board table** | the module's own `CMakeLists.txt` refuses `apollo510dL_evb` outright, and its compatibility list names only `apollo510_evb`/`apollo510b_evb` | the module's authors adding this board; `CMakeLists.txt` explains why the app compiles the sources directly in the meantime |
| **A card smaller than the partition knob** | the stub reports a capacity; a real card that disagrees is a card we have not seen | read `block_count` back once CSD parsing exists in the module |
| **Reading a 7.4 MB asset at playback speed** | `src/asset_store.c` streams a page per read on a host loop that returns in microseconds; an eMMC read is a command round trip plus transfer, and no decoder is in the loop here | the playback stage's own timing on a probe: bytes per second from `kin_asset_read`, and whether 44.1 kHz stereo keeps up ([ASSETS](ASSETS.md) §6) |
| **Delivering the provisioned image to the card** | `provision-emmc` (rust/tools) writes the image raw at the partition offset through the USB-MSC LUN when `AP510_ENABLE_USB_MSC=ON`; it has been run against a file stand-in for the LUN, never a board, so the real card's behaviour is unmeasured | one run against the real LUN and a mount of what it wrote — a `block_count` read back afterwards would prove the right card too |

Until those are answered, the correct reading of "the storage path works" is:
**the translation, the geometry derivation, the refusal paths and the boot
policy are tested; the medium is not.**

One more gap is not about hardware at all and belongs next to these: the tree
can *build* a provisioned image (`kin-provision`, §4.1) and `provision-emmc`
writes it raw to the MSC LUN when `AP510_ENABLE_USB_MSC=ON`, but the board end
of that delivery path has not been exercised here — the write is verified
against a file stand-in. No amount of probing changes that; it needs one run on
the board, not a measurement.

## 6. Reproducing the host evidence

```
cd /Volumes/KIN/FIRMWARE/branchOS
cmake --preset host-debug && cmake --build --preset host-debug
ctest --preset host-debug -R storage_emmc --output-on-failure
```

The test prints the geometry the binding derived, the two refusals, the
no-op-erase round trip, the four boot outcomes (including the real 676,908-byte
pack from `tests/host/fixtures/catalog.seed.pack`) and the power-cut sweep's op count
and result. It runs in ~0.2 s; the 96-record, both-geometry sweep in
`tests/host/test_storage_powercut.c` is now split into two CTest rows by
geometry (`storage_powercut_p256`, `storage_powercut_p4k`), each sweeping every
cut point of its own geometry, with `storage_powercut_union` verifying the
partition. `BURST_RECORDS` and `MAX_OPS` are unchanged. The audio
side has its own test and its own tool run:

```
ctest --preset host-debug -R asset_store --output-on-failure
build/host-tools-rust/debug/kin-provision --pack ... --manifest ... --audio ... --out ...
```
