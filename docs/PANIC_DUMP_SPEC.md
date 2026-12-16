# Panic Dump — Crash Forensics on the Apollo510D Lite (M55 app)

Status: SPEC (read-only recon; no code was changed by this document)
Scope: capture a panic record on HardFault / ASSERT / recovery-watchdog-rearm,
persist it to a reserved eMMC region, replay it over RTT at next boot.
This closes the "console logs silently lost" class of failures for the
**no-debugger** case: the RTT ring's SKIP-mode blackout was fixed in `a0f3dc0`
(TRIM ring + RdOff sync, `src/segger_rtt.h:20-52`), but the ring is volatile —
this feature makes the RECORD survive reboots.

---

## 1. Region design

### 1.1 Where the reserved region lives

The eMMC is an ISSI IS21EF08G-JCLI 8 Gbit (1 GB) part on SDIO0, 8-bit wide,
512-byte blocks, synchronous transfers on the calling task
(`src/emmc_store.h:7-17`). Two reserved regions already exist at the **tail** of
the card, and the panic region extends that same pattern:

| Region | Blocks | Owner | Citation |
|---|---|---|---|
| FatFs volume | `[0, maxBlks-67)` | fs_storage | `src/fs_storage.c:12-17,89` |
| Panic dump (new) | `[maxBlks-67, maxBlks-1)` | panic_dump (new) | this spec §1.2 |
| Selftest signature | `maxBlks-1` | emmc_store selftest | `src/emmc_store.c:244-293`, `src/emmc_store.h:59-69` |

- Block size is fixed at 512 B (`src/emmc_store.c:196-209`, `src/emmc_store.h:14`).
- The volume stops `FS_RESERVED_TAIL_BLOCKS` short of the card end so the
  signature round-trip never lands on user data (`src/fs_storage.c:12-17`). The
  panic region rides the same seam: bump `FS_RESERVED_TAIL_BLOCKS` from 1 to 67
  and the volume simply shrinks by 66 more blocks — no volume re-format, no
  head-of-card collision with FAT structures.
- eMMC needs **no erase-before-write** for overwrite (unlike the raw-MRAM bond
  store, `src/bond_store.c:15-32`): the card's FTL absorbs rewrites and wear-
  levels across the whole 1 GB. Erase is only implied; the spec therefore
  **does not** copy the bond store's erase step (`src/bond_store.c:65-71`), only
  its magic/version/CRC/commit discipline.

### 1.2 Reservation math

- Max record = 256 B header + 32,768 B RTT ring tail (max ring size,
  `src/segger_rtt.h:18`) = 33,024 B = 64.5 sectors → **66 blocks (33,792 B)**.
- Alignment: block start `maxBlks-67` is 512-B aligned by construction; the
  header begins at offset 0 of that block, so header + tail are always
  sector-aligned for the DMA engine (4-byte-aligned buffer required,
  `src/emmc_store.c:196-209` — satisfied by a `__attribute__((aligned(16)))`
  page buffer in Shared SRAM, mirroring `src/emmc_store.c:253`).

### 1.3 Record format (v1, little-endian)

```
offset  size  field
0x000   4     magic     0x4B50414E "KPAN"
0x004   4     version   1
0x008   4     flags     bit0 soft(1)/hard(0), bit1 reset-after-capture
0x00C   4     reason    enum: 1=HARDFAULT 2=BUSFAULT 3=USAGEFAULT
                        4=MEMMANAGE 5=NMI 6=ASSERT
                        7=RECOVERY_CONN_STALE 8=RECOVERY_CONN_DROP
                        9=RECOVERY_ADV_VERIFY
0x010   4     seq       monotonically increasing, per-device
0x014   4     crc32     of bytes 0x000..record_len (stored last, see note)
0x018   4     record_len
0x01C   4     pc, lr, xpsr      (from stacked exception frame)
0x028   4     psp, msp
0x030   4     cfsr, hfsr, mmfar, bfar   (0 when n/a)
0x040   16    r0..r3 / r4..r11 (from stacked frame, 16 B + 32 B; see §2.2)
0x060   4     rtt_rd_off, rtt_wr_off, rtt_len, rtt_size
0x070   4     uptime_ms        (rtt_console_uptime_ms, src/segger_rtt.h:107-111)
0x074   24    health: conn_drops, controller_resets, conn_stale_resets,
               hci_wedges, conn_drop_streak, adv_verify_resets
               (src/ble_recovery.h:78-92)
0x08C   ...   reserved to 0x100
0x100   ...   ring tail payload (rtt_len bytes)
```

Total sector math is unchanged by the header (66 blocks still covers it; worst
case 0x100 + 0x8000 = 33,024 B). CRC covers everything except itself; the
replay parser validates magic+version+crc and **skips** any record that fails
CRC — a torn write (power loss mid-write) must never wedge replay.

### 1.4 Multi-crash handling

N=1 for v1: a single slot, newest-wins. On capture, the new record overwrites
the slot in place (no erase needed on eMMC, §1.1). `seq` increments per
capture, so the replay banner shows crash count and the boot flusher can
distinguish "new record" from "old record re-flushed after a power-loss"
(see §8 Q4). N>1 (A/B slots or a small ring of records) is deferred: eMMC wear
is negligible even at 1 crash/hour (§6), and a single slot keeps the
capture/flush path minimal — the priority is surviving a reboot, not a crash
diary.

---

## 2. Capture path

### 2.1 What exists today

- The linked fault handlers are the **weak** infinite-loop spins:
  `HardFault_Handler` at `vendor/startup/startup_gcc.c:539-550`, with
  MemManage/BusFault/UsageFault aliased to it (`startup_gcc.c:57-59`), in the
  vector table at `startup_gcc.c:217-221`. No logging, no reset.
- `am_util_faultisr.c` (which captures fault context) is **not linked** —
  `CMakeLists.txt:183-184` builds only `startup_gcc.c` + `system_apollo510L.c`.
  So the spec must define capture from scratch.
- Fault status registers exist on the M55 and are readable from the handler:
  CFSR/HFSR/MMFAR/BFAR at `vendor/ambiq-sdk-5.2.0/CMSIS/ARM/Include/core_cm55.h:547-551`;
  CFSR sub-register bit layouts at `core_cm55.h:788-810` (the same semantics
  decoded by `vendor/ambiq-sdk-5.2.0/utils/am_util_faultisr.c:369-470`, which
  we are not linking, only citing for field meanings).
- There is **no project ASSERT macro** in `src/` (only host-test macros like
  `tests/test_miniBLE.c:65` and `_Static_assert` in `src/bond_store.c:31`,
  `src/bond_store_core.c:19-25`). The spec defines `AP510_ASSERT(cond)` (new
  `src/panic_dump.h`) that prints `[PANIC] ASSERT <file:line>` and falls into
  the same capture path; the definition point is a create for the worker.

### 2.2 What the handler saves, and where

**Where — the SRAM panic page (this is the honest budget):**

Map audit of `build/gcc-release-ble/branchos.map` (BLE image):

| Region | Extent | Used | Free |
|---|---|---|---|
| MCU_TCM (DTCM) | `0x20000000..0x2003bfff` (245,760 B, `vendor/linker/ap510l_ble.ld:11`) | `.bss` 0x37128 B at `0x20001660` ends ≈`0x20038528` (last TCM `.bss` symbol, map `.bss._metal`/`am_hal_usb` entries); `.data` 0x15f8 B; `.dtcm_text` 0x1c B | **≈14.6 KiB** (0x20038528→0x2003c000) |
| STACK/HEAP | 12 KiB / 4 KiB (`ap510l_ble.ld:13-14`) | — | must not touch |
| SHARED_SRAM | `0x20080000..0x2023ffff` (1,835,008 B, `ap510l_ble.ld:12`) | `.shared` 0x3720 B + `.sram_bss` 0x18d220 B end at `0x20210940` (map `.shared`/`.sram_bss` entries; incl. SDHC state 0x100, radio SHM 0x3020, ucHeap, display buffers, wasm 0x80000) | **≈189.7 KiB contiguous** (0x20210940→0x2023ffff) |

Decision: **the panic page lives in Shared SRAM** — a new `.panic (NOLOAD)`
linker section after `.sram_bss` in SHARED_SRAM (`ap510l_ble.ld:117-129`
pattern), **40 KiB (0xA000), 4 KiB-aligned** at ≈`0x20211000`. DTCM delta = 0
(all module state lives inside the page; the module keeps no TCM globals).
This respects the DTCM constraint (94%+ used, `config/memory-budgets.json`,
`tools/check_memory.py:14-20`); Shared SRAM has 4.7× the headroom needed.

**The RTT ring itself is reused as the record source, not copied blindly:**
the up ring is the 32 KiB NO_BLOCK_TRIM ring at `0x20001848` (map `.bss.aUp`
entries; `src/segger_rtt.c:14,35`, `src/segger_rtt.h:18`). Capture records
`(rd_off, wr_off)` and copies `len = (wr_off - rd_off) mod 32768` bytes of
tail into the page payload. Ring-walk semantics under TRIM (exact, for the
worker):
- Valid data = `[RdOff, WrOff)` circular, one-slot discipline: `WrOff == RdOff`
  unambiguously means **empty** because TRIM advances RdOff by
  `len - free` when overwriting (`src/segger_rtt.c:122-132`) — a full ring
  never collapses into the ambiguous state.
- Ordering: payload bytes are written, then WrOff published, then RdOff
  (`src/segger_rtt.c:84-89,126-132`). A capture that reads WrOff once and
  RdOff once can see a transient pair only if it races a concurrent writer
  (§8 Q3); the ring is single-writer per channel only by convention today.
- Capture in the **fault handler** is race-free (the CPU is stopped). Capture
  in the **BLE task** (soft panic) may race other tasks' printf — accepted for
  v1: CRC + `record_len` sanity bound the damage to a truncated tail, never
  a corrupted header (header is written last, then magic, then CRC).

**Context fields (confirmed present in the M55 handler path):**
stacked `{R0-R3,R12,LR,PC,XPSR}` from the exception frame (MSP for a
main-stack fault, PSP for a thread fault — the handler must pick the active
stack from the SPSEL bit of CONTROL), plus `CFSR/HFSR/MMFAR/BFAR`
(`core_cm55.h:547-551`) and reason code. For NMI, only the registers; for
ASSERT, `pc/lr` of the assert site + file/line string.

**Soft panic capture (recovery re-arm) — spec'd against current semantics:**
the recovery cause enum is unchanged (`CONN_DROP/ADV_VERIFY/CONN_STALE`,
`src/ble_recovery.h:72-75`), but `on_link_healthy` now **disarms** the
CONN_STALE deadline (`src/ble_recovery.c:45-60`; the +20 s connect window is
the only stale window for half-open links, `CONN_STALE_MS` at
`src/ble_recovery.h:56`). The record therefore fires only on a real
`AP510_BLE_RECOVERY_REARM` / `EXHAUSTED` action from
`ap510_ble_recovery_tick` (`src/ble_recovery.c:141-178`), at the single seam
`ble_mini_host_apply_recovery` (`src/ble_mini_host.c:154-170`), capturing
`last_cause` + the health counters (`src/ble_recovery.h:78-92`) + uptime.
These re-arms are **controller** re-arms, not CPU resets — the app keeps
running, so soft-panic capture is ordinary task context (see §3).

---

## 3. Flush path — who writes and when (the hard question, graded)

Facts that constrain the answer:

1. **The SDHC sync path is interrupt-independent.** `am_hal_card_block_write_sync`
   → `am_hal_card_block_rw` (`vendor/.../am_hal_card.c:3930-4029`, bASync=0) →
   `am_hal_sdhc_execute_cmd` (`vendor/.../am_hal_sdhc.c:1676-1775`), which
   disables SDHC interrupts (`am_hal_sdhc.c:1660-1666`), waits on the command
   via `am_hal_delay_us_status_check` — a **register-poll busy loop**
   (`am_hal_sdhc.c:632-650`, `am_hal_utils.c:254-293`) — and transfers data by
   polling `INTSTAT` with `am_hal_delay_us(5)` spins, no ISR involvement
   (`am_hal_sdhc.c:740-838`). It needs no scheduler, no locks, no IRQs.
2. **eMMC init happens only in `library_task`** (`src/app_runtime.c:589-601`:
   `emmc_store_init` then `fs_storage_mount`), well after the scheduler starts.
   A boot-time HardFault (pre-init) cannot write the card at all.
3. **There is no mutex around `emmc_store_write`** (`src/emmc_store.c:223-238`);
   it is single-writer by task convention today (library_task owns storage,
   `src/app_runtime.c:56`).
4. **The fault itself can be inside the SDHC/data path** — precedent: the
   virtio imprecise bus fault (`BFSR=0x04`) during BLE bring-up
   (`docs/BLE_BRINGUP_INVESTIGATION.md:245-251`). Re-entering the driver from
   the fault handler mid-operation would corrupt `pSDHCState`.
5. **SRAM survives SYSRESETREQ.** `SYSRESETREQ` is honoured and restarts both
   cores together, and stale Shared-SRAM state demonstrably survives a reset
   (the bring-up fix relies on init re-building the rings, not on SRAM being
   cleared — `docs/BLE_BRINGUP_INVESTIGATION.md:245-251`). A **power cycle
   clears all SRAM** (volatile, both TCM and Shared) — that cost is explicit:
   a crash followed by power loss loses the record (unless it was already
   flushed).

Graded options:

- **(a) Inline in the fault handler.** Mechanically possible (fact 1), but
  rejected as the primary path: pre-init faults can't flush (fact 2), the
  fault may be *inside* the driver (fact 4), and there is no way to take the
  storage ownership convention into a handler (fact 3).
- **(b) Lace into the recovery re-arm before reset.** Applies only to soft
  panics (fact 5: these are controller re-arms, no CPU reset,
  `src/ble_mini_host.c:154-170`). Correct context, but it is BLE-task → eMMC
  cross-task access (fact 3), and it forks the flush logic from the hard-fault
  path.
- **(c) Park-and-flush in a minimal context — RECOMMENDED.** Every capture
  (hard or soft) writes only the SRAM panic page (§2.2) and sets a pending
  flag. One flusher — **`library_task`, the task that owns eMMC init** —
  drains the page: at boot for hard faults/ASSERT (right after
  `emmc_store_init`, `src/app_runtime.c:597`), and on its next loop iteration
  for soft panics. Single writer, single seam, no driver re-entrancy, no
  cross-task eMMC, works pre-init (page survives, flush deferred to boot).
- **(d) SRAM page + boot-time flush only.** This is option (c) restricted to
  the boot seam; it adds latency for soft panics (record invisible until a
  later reboot) without any win, since library_task is already looping.

**Recommendation: (c).** Justification: the driver is provably safe to call
from *a task* (facts 1-3) but not from *a fault handler* (facts 2,4); the
panic page survives SYSRESETREQ (fact 5) so a boot flush is always possible;
and funnelling both panic classes through one flusher in the storage-owning
task (fact 3) removes the only real correctness risk left (concurrent eMMC
writers). The fault handler does a bounded `memcpy` (≤33 KiB, TCM→Shared SRAM)
and returns to `while(1)` or `NVIC_SystemReset` (§8 Q2) — it never touches the
card.

---

## 4. Boot replay

- **Where:** in `main()` after `debug_init()` (which runs `SEGGER_RTT_Init`,
  `src/debug.c:25-28`) and after the platform banner (`src/main.c:30-37`),
  before the smoke tests (`src/main.c:40-67`). Replay = read the pending flag
  from the SRAM page; if set, print the banner and optional dump lines, then
  clear the flag (sentinel/consumed semantics: magic kept, pending bit + seq
  cleared — the record is replayed **exactly once**; the eMMC copy is left
  intact as the durable artifact).
- **Banner (single line):**
  ```
  [PANIC] seq=7 reason=HARDFAULT pc=0x0041a2f4 lr=0x0041a2f5 xpsr=0x01000000 cfsr=0x00020000 hfsr=0x40000000 rtt=4096/32768 uptime=123456ms ble=CONN_STALE:3
  ```
  plus optional dump lines (registers, CFSR bit decode per
  `am_util_faultisr.c:369-470` semantics, ring-tail hex) — all lines start
  `[PANIC]` so `tools/rtt_log.py` fail-fast (`--fail-fast-pattern`,
  `tools/rtt_log.py:84-92`; defaults at `rtt_log.py:26`) can match them, and
  a CI gate can assert exactly one `[PANIC]` banner per boot.
- **Interaction with the RTT fix:** replay is just another `SEGGER_RTT_Write`
  after init. The TRIM ring (`src/segger_rtt.c:93-132`) plus the tool-side
  RdOff sync (`tools/rtt_log.py:221`) already guarantee the replay line is
  never dropped and survives until overwritten — a late-attaching J-Link still
  finds it. No new RTT mechanics are needed.

---

## 5. Config gate

- Knob: macro `AP510_ENABLE_PANIC_DUMP` (name mirrors `AP510_ENABLE_USB_MSC` /
  `AP510_ENABLE_NEMAGFX` usage in `src/main.c:33-35`).
- Defaults: **ON** in debug and HIL builds; **OFF** in release (release keeps
  the `.panic` page reserved — the section is NOLOAD and costs nothing when
  the feature is compiled out — but links no capture/flush code).
- The eMMC reservation is unconditional (66 blocks + 1 signature block are
  always excluded from the volume, `src/fs_storage.c:17`), so images built
  with different knob values never disagree about the medium layout.

---

## 6. Memory + wear budget

- **SRAM delta:** DTCM +0 (page and all state in Shared SRAM; no TCM statics).
  Shared SRAM +40 KiB (of ≈189.7 KiB free): new free ≈149.7 KiB, still far
  under the 1,835,008 B budget (`config/memory-budgets.json`,
  `tools/check_memory.py:74-95`). The RTT rings stay put at 64 KiB TCM
  (`src/segger_rtt.h:20-26`).
- **eMMC write volume per crash:** 1 write of ≤66 sectors (33,792 B); typical
  ring tail is a few KB, so a typical record is ~2-8 KB. Flush volume is
  identical whether the crash was hard or soft.
- **Endurance:** eMMC FTL wear-levels across the whole 1 GB. Worst plausible
  case — 1 crash/hour for 10 years = 87,600 records × 33 KB ≈ 2.9 GB ≈ 2.9
  full-device P/E over a decade, i.e. ~0.03% of a 3K-cycle-class part's
  rating. The dedicated 66-block slot sees 87,600 rewrites, but that is the
  FTL's problem to level, and even a naive 3K-cycle limit on the slot is
  ~7 years at 1 crash/hour before the slot wears — and the FTL moves the
  logical blocks long before then. Negligible; no wear-leveling logic in
  firmware.

---

## 7. Test plan

**Host tests (pure logic, no hardware) — new `tests/test_panic_dump.c` and
`tests/test_panic_replay.c` (worker creates):**
1. Ring-walk: given (WrOff, RdOff, size) over the TRIM semantics of
   `src/segger_rtt.c:122-132`, assert tail extraction (wrap case, empty case
   WrOff==RdOff, full-ish case with one free slot) matches a golden byte
   sequence.
2. Record format: serialize a header (all reason codes, soft and hard) and
   CRC; assert golden bytes and that a flipped byte fails CRC.
3. Replay parser: feed a fixture record → assert the exact `[PANIC]` banner
   line and dump lines; assert consumed/sentinel clears; assert a torn record
   (bad CRC) is skipped, not fatal.
4. Multi-crash: seq increments; N=1 newest-wins overwrite semantics.

**Not host-testable:** the real eMMC write (SDHC hardware, DMA cache rules —
buffers below `SSRAM_BASEADDR` need no maintenance, `src/emmc_store.c:157-177`),
card init timing (`src/app_runtime.c:597`), and SYSRESETREQ SRAM retention.

**HIL (`make hil-test`, `docs/README.md`):**
1. Force a fault via a test hook (e.g. `AP510_ASSERT` in a debug build) →
   assert exactly one `[PANIC]` banner on the next boot's RTT log
   (`tools/rtt_log.py --fail-fast`, `tools/rtt_log.py:84-92`).
2. Trigger a recovery re-arm (stale-link scenario) → assert the soft-panic
   record flushes without a reboot and the banner appears at next boot.
3. Power-cycle after a crash **before** flush → assert no banner (documented
   power-loss cost) and that a subsequent crash still produces a banner.
4. `tools/check_memory.py` on the built ELF → assert DTCM usage unchanged and
   Shared SRAM within budget (`tools/check_memory.py:74-95`).

---

## 8. Open questions (flagged, not silently decided)

- **Q1 — CM4/NETAOL visibility of top Shared SRAM (0x20210940+).** The M55
  map ends at 0x20210940 and the CM4's RE'd addresses (`0x3c5e70`, `0x40034000`
  etc., `docs/BLE_TRANSPORT_SPEC.md:96,181`) are CM4-local, so no collision is
  visible — but the full CM4 map is RE territory. **Before** the page address
  is final, check the `ap510l_cm4` Ghidra project (LOCK: single-writer) for
  any CM4 stack/heap in that window. Fallback if found: shrink the page to the
  DTCM sliver (≈14.6 KiB — header-only + offsets-into-ring, no tail copy) or
  move `.sram_bss` below the page.
- **Q2 — reset after hard-fault capture: halt (`while(1)`) vs
  `NVIC_SystemReset`.** Recommend reset (device recovers, SRAM survives per
  §3 fact 5, `docs/BLE_BRINGUP_INVESTIGATION.md:245-251`), but a boot-looping
  fault would re-capture and re-flush every boot — needs a "flushed once this
  boot" latch or a min-boot-time guard. Or orchestrator keeps halt for HIL
  (J-Link attached) and reset for field images.
- **Q3 — RTT ring write is not locked** across tasks (`src/segger_rtt.c:53-132`
  has no mutex). A BLE-task soft-panic capture racing another task's printf
  can snapshot a torn ring. Accept for v1 (CRC bounds it) or add a
  write-lock to `SEGGER_RTT_Write`.
- **Q4 — seq persistence across power loss.** SRAM `seq` dies with the page;
  the durable seq must be read back from the eMMC record at flush time
  (boot reads slot, takes `seq+1`). Decide whether a power-loss *between*
  capture and flush reuses or skips a seq number.
- **Q5 — ASSERT definition point.** None exists in `src/` (only
  `_Static_assert` and host-test macros). Proposed: `AP510_ASSERT` in new
  `src/panic_dump.h`, compiled only under `AP510_ENABLE_PANIC_DUMP`. Confirm
  the orchestrator wants no ASSERT in release (it becomes a NOP).

---

## Exclusions

- No code changes, no new files other than this spec (worker may create only
  `docs/PANIC_DUMP_SPEC.md` per the dispatch contract; all `src/` files named
  above are *proposals for the implementation phase*, not created here).
- No J-Link/probe changes, no git operations, no eMMC writes, no Ghidra
  project edits.
- Locked resources (single-writer) identified for the worker: the
  `ap510l_cm4` Ghidra project (Q1 check), the J-Link probe during HIL replay
  verification, and the `display_service.c` text/blit tap — none are touched
  by this spec.

### Q1 resolution (2026-08-16) — does the CM4 BLE controller use M55 Shared SRAM at 0x20210940+?

Status: **NO COLLISION** (verified against the live `ap510l_cm4` Ghidra project, program
`cm4_btdm_v1p4p0_raw.bin`, single `ram` space 0x0–0x6bfff, 442 368 B; READ-ONLY evidence,
no RE edits). The `0x20210940` panic page is clear of any CM4 usage. Evidence:

**(a) CM4 physical RAM map (block-by-block; M55-view addresses per
`Apollo510-Lite-Series-Datasheet.pdf` Table 4, p.33)**

| CM4 address space | M55 physical range | Block | Evidence |
|---|---|---|---|
| 0x0–0x6bfff (image/code/rodata) | 0x0059'4000–0x005F'FFFF | NVM–M41 "NVM for Cortex-M4 Firmware" (510D: BR/EDR+BLE). Image = 0x6c000 B, exactly fills the partition (0x594000+0x6c000=0x600000; datasheet §Table 4) | `get_current_program_info` (`memory_size` 442 368 = 0x6c000) |
| 0x3c0000–0x3cffff (private RAM: stack, heap, globals, dispatch tables, transport slots) | 0x003C'0000–0x003C'FFFF | **RS TCM RAM — Radio subsystem TCM RAM (64 kB)**, a block **separate** from System SRAM | datasheet Table 4 p.33; `read_memory @ 0x0` = `18 95 3c 00` → vector-table initial SP = **0x003c9518**; data tables at 0x5cf90/0x5ed68 hold RS-TCM base **0x003ca934** |
| 0x40034000–0x400343FF (BT IPC mailbox D2M/M2D FIFO) | 0x4003'4000–0x4003'43FF | peripheral `BT IPC Mailbox` (not RAM) | datasheet Table 5 p.34; `docs/BLE_TRANSPORT_SPEC.md` §3.3 |
| System SRAM (host↔CM4 SHM window) | 0x2008'0000–0x2023'FFFF (1.75 MB) | System SRAM — used by CM4 **only** for the host-configured IPC shared-memory window placed at the **base** | `am_devices_510L_radio.c` SHM-config handshake; `docs/BLE_BRINGUP_INVESTIGATION.md:927` `g_sIpcBackend.shm_addr=0x20080100, shm_size=0x3020` (both cores share this buffer at the same numeric base, `:932`) |

> **Correction (2026-12-15):** the `0x003C0000` column above is the **CM4-side**
> address view, not an M55-accessible window. A live M55 load from `0x003c5e70`
> produces a precise BusFault (`CFSR=0x8200`, `BFAR=0x003c5e70`) escalated to
> HardFault, and mapping an MPU region over `0x003c0000..0x003cffff` does not
> help. See `docs/BLE_DIAG_REPORTS/2026-12-15-radio-status-2.md`.

Key conclusion for Q1: the CM4's **own** stack/heap/data is in the **RS TCM RAM**
(0x3c0000, M55 0x003C0000) — a physically **distinct** 64 kB SRAM block, *not* System SRAM.
The only CM4 use of System SRAM (0x20080000+) is a small host-provisioned window at the
**base** (0x20080100, ~0x3020 B), ~1.4 MiB below the panic page. Maximum CM4 RAM address
touched is **0x3ca934** (table bases) / **0x3c9518** (stack top) — both inside the 64 kB RS
TCM block, nowhere near 0x20210940.

**(b) Collision verdict for 0x20210940+ — NO collision**

- Byte-scan of the whole CM4 image: the exact LE bytes of **0x20210940 → 0 occurrences**;
  the **0x20210940–0x20212000 window → 0 occurrences** of any 32-bit word. No CM4 reference
  to the panic page or the 0x20200000–0x20220000 range as an address literal.
- The only 0x2020xxxx–0x2023xxxx-looking words in the image are Thumb-2 instruction
  encodings (low16 = 0xf8xx STR.W/LDR.W, or ASCII like 0x20202020) plus a handful of
  **uncross-referenced** data words at the very **top** of System SRAM (0x2023bf0c / 0x2023c000,
  at image 0x02399c / 0x05e770; no xrefs, and both are *above* 0x20210940, outside the page).
- The RE'd firmware's transport lives in RS TCM (`docs/BLE_TRANSPORT_SPEC.md` §2: payload
  0x3c5e7c, shared slot 0x3c5e70; §1.2 it does **not** even implement the SHM-config
  handshake). Neither the RS-TCM model nor the live base-anchored System-SRAM vring model
  touches 0x20210940+.

**(c) Residual / next step if more certainty is ever needed**

The verdict rests on (1) the datasheet block separation (RS TCM vs System SRAM) and (2) the
binary showing no reference to the panic window. The one residual item not provable from the
binary alone is the **live** firmware's System-SRAM footprint (the pre-RE Cordio/OpenAMP
path). It is anchored at the base (0x20080100, `BLE_BRINGUP_INVESTIGATION.md:927`), but a
one-time **J-Link/M55 debug read of System SRAM 0x20210940–0x20240000 at idle and mid-traffic**
would confirm zero CM4 writes there. Recommend keeping `apollo510l_ble.ld`'s `SHARED_SRAM`
LENGTH as-is (datasheet end 0x2023FFFF; `0x20210940` is ~190 kB *below* the true top, so the
page sits comfortably inside the region with headroom above).
