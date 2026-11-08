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
| 1 | Board power/clock bring-up — `am_bsp_low_power_init()` | `src/main.c:110` | nothing to do; RF crystal never starts |
| 2 | `nsx_core_init()` — runtime substrate | `src/main.c:115` | ITM + `nsx_core_fail_loop()` |
| 3 | ITM output on | `src/main.c:122` | — |
| 4 | CMSIS-NN smoke test | `src/main.c:128` | 1 s heartbeat loop, no runtime |
| 5 | *(BLE image only)* Cordio stack init | `src/main.c:138` | 30 s `[HIL]` report, then fail loop |
| 6 | **Storage: eMMC → littlefs → catalog** | `src/main.c:169` → `kin_storage_boot()` | **never fatal** — see §4 |
| 7 | `creative_runtime_start()` — NemaGFX, WAMR, services, FreeRTOS | `src/main.c:170` | `[FATAL] creative runtime stopped` |

Steps 1–4 are the existing sequence and are unchanged. Step 6 is new and sits
immediately before the runtime, because the catalog the UI draws from is on the
eMMC and bringing it up in one place is easier to reason about than hiding it
inside a service.

## 2. Which image runs step 6, and why only that one

There are two images and they do not share a boot order:

| Image | Build | Storage step | Why |
|---|---|---|---|
| Creative platform (default) | `AP510_ENABLE_BLE=OFF` | yes | the runtime needs the catalog |
| Preserved Cordio BLE | `AP510_ENABLE_BLE=ON` | **no** | that image exists to preserve radio bring-up timing; it does not touch SDIO |

The BLE image still *compiles* `src/storage_emmc.c` and links `ap510_emmc`; it
never calls into them, so the archive is not pulled out and the image contains
no storage or catalog symbols at all. Verified on the built image:

```
$ arm-none-eabi-nm build/gcc-release-ble/ap510dl_template | grep -c 'kin_catalog\|kin_storage\|nsx_emmc'
0
```

This is deliberate rather than an oversight: `nsx_emmc_init()` powers the eMMC
rails on and takes the SDIO interrupt line, and the BLE image's timing
assumptions are the thing it is preserving (`docs/BLE_BRINGUP_INVESTIGATION.md`).
When the BLE image needs the catalog, this is the decision to revisit.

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
happened; none of them is fatal, and `main()` prints them all. This is what a
**provisioned** image prints — a state this repository cannot yet produce (§4.1):

```
[INFO] storage: medium=nsx-emmc bind=KIN_EMMC_OK fs=KIN_LFS_OK catalog=KIN_CATALOG_OK (1103671 B, 4194304 B littlefs capacity)
[INFO] catalog: 165 records, 29 vocab, 2 roles, mounted from eMMC
[INFO] catalog: row 0 id=1 track=1 duration=459 s title="Part I - Acknowledgement"
```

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
  and the boot path does not either. A corrupt image stays corrupt until a
  provisioning pass rewrites it — and no such pass ships in this tree yet, so a
  bare card stays corrupt (§4.1). A device that silently reformatted the user's
  storage would be worse than one with no catalog.
- **Nothing half-valid is exposed.** `kin_catalog_mount` zeroes the mount before
  it reads a byte, so a refused mount leaves every reader with
  `KIN_CATALOG_ERR_UNMOUNTED` rather than a struct that points into garbage. The
  host test asserts this for the absent and corrupt cases.

### 4.1 What this tree cannot yet produce: a provisioned image

Every row of that table except the last one is a state of an image **somebody
provisioned**, and nothing in this repository can provision one. Stated with the
evidence:

- `kin_lfs_format` (`src/storage_lfs.c:358`) and `kin_lfs_catalog_write`
  (`src/storage_lfs.c:463`) have **no caller outside `src/storage_lfs.c` and the
  host tests**:

  ```
  $ grep -rn 'kin_lfs_format(\|kin_lfs_catalog_write(' --include=*.c --include=*.h src/ | grep -v '^src/storage_lfs'
  (no output)
  ```

  Nothing under `tools/` mentions `/catalog.pica` either, and there is no
  `provision`, `format` or `flash-catalog` target in the `Makefile` —
  `tools/ap510l_flash.py` programs the firmware image, not a filesystem image.
- A **bare eMMC has no littlefs superblock**, and step 2 of the boot sequence
  deliberately does not create one. So the first boot of an unprovisioned card
  always lands on the last row: `KIN_LFS_ERR_CORRUPT`, no mount, no catalog. The
  host test pins exactly that outcome on a blank medium
  (`tests/host/test_storage_emmc.c:753-762`, which prints
  `fs=KIN_LFS_ERR_CORRUPT`).
- Consequently **the boot path issues no medium write at all**: bind, mount, stat
  and read are the only calls it makes. Every write in the storage layer today
  happens in a host test.

Producing the first four rows needs a host-side provisioning pass — format the
partition, write a pack that pica produced, then hand the card to the device —
and that pass is not in this tree. It is a separate deliverable, not a gap in the
boot code: the boot code's job is to not brick a device when the image is
missing, and that is what it does.

The `nm` check that motivated this stage, on the default image:

```
$ arm-none-eabi-nm build/gcc-debug/ap510dl_template | grep kin_catalog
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
which is what keeps the whole family in the image.

## 5. What is unproven without hardware

This is the honest part. Everything below is a claim this tree cannot make yet,
and none of it is implied by the host test passing.

| Unproven | Why it cannot be shown on a host | What would show it |
|---|---|---|
| **Real eMMC timings** — init, 512-byte program, multi-block read | the host stub has no page-program time, no command latency, no busy signalling | a probe run with SWO timestamps around `nsx_emmc_init` and a single-block write |
| **Real mount time** | the 4–5 µs in `docs/STORAGE.md` §5 is the host RAM fake, not a card | timestamp `kin_storage_boot` on the device; the pack is 1.05 MiB and littlefs reads it lazily, so the mount should stay small — measure, do not assume |
| **Actual write endurance** | a RAM stub never wears out; the eMMC's erase-block size and wear-levelling are inside the controller | the module exposes no erase and no health data, so this is a vendor-datasheet question, not a measurement this tree can make |
| **Erase-group aliasing** | the binding's erase is a no-op, so there is no group to alias — but that also means nothing here proves the *device's* internal erase is aligned to what littlefs assumes | only a real power-cut test on hardware, or the module growing an erase/discard call |
| **Power cut on the real medium** | `tests/host/test_storage_emmc.c` sweeps 104 program cut points over a stub that models "program over programmed bytes, erase does nothing". It is evidence for the *logic*, not for the card's behaviour when its rail drops mid-program | a HIL rig that cuts `VCC_EMMC0` at random, repeatedly, and checks the catalog and log afterwards |
| **8-bit vs 4-bit bus** | the module defaults to 4-bit; the EVB is documented as 8-bit | one probe run with `bus_width = NSX_EMMC_BUS_WIDTH_8` and a comparison — until then the default stands |
| **`nsx-emmc`'s board table** | the module's own `CMakeLists.txt` refuses `apollo510dL_evb` outright, and its compatibility list names only `apollo510_evb`/`apollo510b_evb` | the module's authors adding this board; `CMakeLists.txt` explains why the app compiles the sources directly in the meantime |
| **A card smaller than the partition knob** | the stub reports a capacity; a real card that disagrees is a card we have not seen | read `block_count` back once CSD parsing exists in the module |

Until those are answered, the correct reading of "the storage path works" is:
**the translation, the geometry derivation, the refusal paths and the boot
policy are tested; the medium is not.**

One more gap is not about hardware at all and belongs next to these: this tree
cannot yet produce a **provisioned** image, so on real hardware the boot path can
only ever reach its "no image" outcome (§4.1). No amount of probing changes
that; it needs a provisioning pass that does not exist yet.

## 6. Reproducing the host evidence

```
cd ~/Desktop/FIRMWARE/AP510DL_TEMPLATE
cmake --preset host-debug && cmake --build --preset host-debug
ctest --preset host-debug -R storage_emmc --output-on-failure
```

The test prints the geometry the binding derived, the two refusals, the
no-op-erase round trip, the four boot outcomes (including the real 1.05 MiB pack
from `tests/host/fixtures/catalog.seed.pack`) and the power-cut sweep's op count
and result. It runs in ~0.2 s; the 96-record, both-geometry sweep in
`tests/host/test_storage_powercut.c` is the 13 s one and is unchanged.
