# 2026-12-15 — BLE stage 3, `radio_init` status 2

## Setup

- Board: Apollo510D Lite EVB, on-board J-Link S/N `1160003512`, SWD 8000 kHz.
- Tool: `tools/arachnid.py` with `JLINK_ROOT=/Applications/SEGGER/JLink_V962`,
  `--elf build/gcc-debug/branchos --serial 1160003512`.
- Ghidra: project `ap510l_cm4` at
  `/Volumes/SanDisk/KIN/FIRMWARE/KIN-v2/KIN_Apollo510D_Lite_Template/ghidra`,
  active program `cm4_btdm_v1p4p0_raw.bin`, connected via GhidraMCP 5.17.0
  UDS bridge.
- Mac BLE window: **not measured this session** — no central-side trace was
  run, so the good/bad Mac variable is OPEN. All evidence below is device RTT,
  safe SRAM reads and controller-side RE.
- **Caveat:** the last recorded flashed image SHA is `ed90748c8c83…`; the
  current `build/gcc-debug/branchos.bin` is `0d78b3b107ea5…` (the Cordio
  cleanup rebuilt it without reflashing). Symbol cross-check below shows the
  diagnostic globals resolve to the same values the running firmware prints,
  so the BSS reads appear valid, but a reflash is needed before treating any
  new symbol address as authoritative.

## Commands and observed output

`arachnid diag --timeout 2 --tail 20`:

```
[DIAG] controller image: OK type=3 version=0x01040000 range=0x00594000..0x005fffff
[DIAG] init stage=3 (mini_ble_init) status=4294967294 radio_status=2 opmode_status=4294967295
[DIAG] g_mini_ble_health: advertising=0 hci_events=0 cmd_cmpl=0 ...
[DIAG] ipc: ipc_notify_calls=0 ipc_notify_failures=0 ipc_mbox_irq_calls=0 ipc_sync_responses=0 rss_opmode_req_status=4294967295
[DIAG] radio_mini: mpu_enable ret=0x00000000
[DIAG] radio_mini: radio_init ret=0x00000002
[DIAG] miniBLE init radio_mini_init failed ret=-1 enum=-2
[ARACHNID-DIAG] stage=3 radio=2 opmode=4294967295 adv=0
```

`arachnid capture --timeout 5` boot tail adds:

```
[DIAG] radio_mini: ipc_shm_init ret=0x00000000
[DIAG] radio_mini: mpu_attr_configure/mpu_region_clear/mpu_region_configure/dcache_invalidate/mpu_enable ret=0x00000000
[DIAG] radio_mini: radio_init ret=0x00000002
```

`arachnid mem 0x201a0338 24 --w 8` (live BSS, matches the printed diag):

```
201a0338  00 00 00 00 ff ff ff ff 02 00 00 00 fe ff ff ff
201a0348  03 00 00 00 00 00 00 00
```

→ `opmode_status=0xffffffff`, `radio_status=2`, `stage=3`, `status=-2`.

`arachnid mem 0x2019c830 16 --w 8`:

```
2019c830  00 00 00 00 00 01 00 00 00 00 00 00 00 00 00 00
```

→ `g_bIpcShmCfgCmp @ 0x2019c835 = 0` (no SHM-config response),
`g_eCurrentRssOpMode @ 0x2019c836 = 0` (still CP), and
`g_bIpcBound @ 0x2019c834 = 1` (see caveat below on this one flag).

`arachnid mem 0x20080100 32 --w 8` → all zero: no vring payload was ever
staged in shared RAM.

`arachnid mem 0x40034000 32 --w 8` and `0x4002F000` →
`pylink.errors.JLinkReadException: Unspecified error` for both IPC register
blocks. This is a probe access failure, **not** a controller verdict.

`arachnid cm4 0x3c1552 16` was deliberately **not** run: the on-firmware probe
is drained by `ble_mini_host_poll()`, which never starts because
`main.c:270-285` enters the fail loop after stage 3 would have to be awaited
with a BLE task that isn't running.

`arachnid capture --reset --timeout 8` hung after issuing the reset and
produced no stream; a following `capture --timeout 5` produced the boot tail
above. No conclusion is drawn from the hang.

## Controller-side evidence (live Ghidra, same session)

- `read_memory @ 0x5cf70` = `68 a8 00 00 69 a8 00 00 ff ff ff ff ff ff ff ff`:
  only `0xA868`/`0xA869`; slots 2–3 are `-1`.
- Byte search: `0xA86E`, `0xA86F`, `0xA870`, `0xA871` → **zero matches** in
  `cm4_btdm_v1p4p0_raw.bin` and also in the project's v1p3 program.
- `ipc_mailbox_dispatch @ 0x4d544`: table-driven; unknown signal goes to the
  fallback handler. `unknown_signal_noop @ 0x58336` is just `return;`.
- `radio_system_request_handler @ 0x57f6a` and `radio_set_rss_opmode @ 0x4dda0`
  decompile cleanly; the opmode path is real but is reached only after the
  failing wait.

## Follow-up after the static-SHM fix (flashed and re-captured)

`patches/ble/neuralspot-ap510l-static-shm.patch` plus
`AP510_NO_SHM_CONFIG_HANDSHAKE=1` were implemented, built (`make ci` green),
flashed and re-captured. The patch chain has since been retired: the patched
sources are first-party under `ports/miniBLE/transport/`. The handshake is now
demonstrably skipped:

```
[DIAG] ipc_init: static SHM config (no A870 handshake)
[DIAG] ipc_init: open ret=0
[DIAG] ipc_init: endpoint ret=0
[DIAG] ipc_init: bind=0 timeout_left=0
[DIAG] radio_init: ipc_init ret=0x00000002
```

No `[DIAG] ipc_write:` line ever appears, `ipc_notify_calls=0`, and
`rss_opmode_req_status=0xffffffff`: the opmode request is never reached. The
remaining timeout is the **RPMsg endpoint bind** (`g_bIpcBound` never becomes
true during `ipc_init()`), not the SHM config. Ghidra byte/string search on
`cm4_btdm_v1p4p0_raw.bin` finds **zero** occurrences of `"am_ipc"` or
`"rpmsg"`; the controller's mailbox signals are only `0xA868`/`0xA869` and
its H4TL path uses the fixed slot at `0x3c5e70`. It does not implement the
OpenAMP endpoint-binding protocol the SDK host expects.

The earlier `g_bIpcBound=1` byte was stale: after the clean reflash the bind
loop exits with `bind=0`, so no contradiction remains.

## Verdict

Two incompatibilities, in order:

1. **SHM config (`0xA870`/`0xA871`) — fixed.** The controller has no handler;
   the host now uses its locally configured SHM and skips the wait.
2. **RPMsg endpoint bind — unresolved and blocking.** The image has no
   `"am_ipc"` / `"rpmsg"` strings and never calls the host's bound callback.
   The static-vring/OpenAMP transport as a whole is not implemented by this
   controller; skipping the bind wait would only move the failure to HCI I/O.

This is not a timeout-budget problem. Raising either wait masks a protocol
mismatch.

## System-request trace and M55 slot probe (2026-12-15, later)

- `radio_system_request_handler @ 0x57f6a` (fresh decompile) builds a `0x1100`
  message through `ipc_msg_alloc(0x1100, 0, 0x206c, 2)` — `0x206c` is an
  immediate, not `&DAT_0000206c` — and calls `ipc_message_pump @ 0x1e624`.
  `ipc_module_lookup @ 0x4abb0` resolves the SYS opcode via a three-entry table
  whose literal pointer is at `0x4abd4` (`0x003c5cfc`, RS-TCM). The sole
  reference to the handler is dispatch entry `(0x57f6b, internal id 0x206a)`
  at `0x5cf04`: no direct caller and no host-facing register. See
  `docs/CM4_NAMED_FUNCTIONS.md` for the full opcode/state map.
- Hardware probe: a temporary read of `0x3c5e70`/`0x3c627c` in
  `radio_mini_init()` was flashed. The board stopped after `CMSIS-NN=PASS`
  with `LR=0xffffffe9` (HardFault). Adding an MPU region 7 for
  `0x003c0000..0x003cffff` did **not** help — the read still faulted. The
  probe was reverted and the known-good image reflashed.
- Ghidra instruction search for `0x2008xxxx` operands in the CM4 image found
  zero matches; no host-SRAM alias of the slot is evident in the controller.

### Why the read hard-faults (exact cause)

Re-running the probe and reading the Cortex-M55 fault state gave:

```
CFSR @ 0xE000ED28 = 0x00008200   (BFSR.PRECISERR + BFARVALID)
HFSR @ 0xE000ED2C = 0x40000000   (FORCED — no BusFault handler, escalated)
BFAR @ 0xE000ED38 = 0x003c5e70
MMFAR@ 0xE000ED34 = 0x003c5e70
LR    = 0xffffffe9                (EXC_RETURN to HardFault_Handler)
```

`arm-none-eabi-addr2line` on the stacked PC `0x043785c` resolves to
`ports/miniBLE/radio_mini.c:95`, and the disassembly is
`ldr.w r3, [r3, #0xe70]` — the exact load of `0x003c5e70`. This is a
**precise bus fault on a data load at an unmapped M55 address**, escalated to
HardFault because the BusFault handler is not enabled. It is not a cache, MPU
permission or alignment problem: BFAR names the address, and remapping it via
MPU region 7 changed nothing.

Consequence: `docs/PANIC_DUMP_SPEC.md:387` labels `0x003C0000` as the M55
physical range for CM4 RS-TCM, but on this silicon the M55 bus has no window
there. That table describes the CM4-side view; a host CPU access faults.

## Next actions (owner-gated)

1. **Escalation:** the two available paths are both closed — OpenAMP/RPMsg is
   not implemented by this controller, and the RE fixed slot is not
   host-accessible. An owner decision is needed: source/flash a controller
   image that implements the SDK's RPMsg bind, or accept LE down on this
   board, or supply the exact host/controller pairing that previously worked.
2. Do not substitute a timeout increase or a bind-skip hack: neither creates
   a data channel.
3. Keep `make ci` green and re-run this same `diag`/capture sequence after any
   controller or transport change.

## Fresh re-test (2026-12-16) — corrected root cause

**Correction to the earlier verdict:** "v1p4 has no OpenAMP/RPMsg bind" is too
strong. Ambiq's validated Apollo510dL Zephyr configuration uses the *same*
static-vring OpenAMP endpoint-bind path as branchOS:

- `ambiqzephyr v4.3.0-ambiq-v1.1.1`,
  `boards/ambiq/apollo510dL_evb/apollo510dL_evb.dts`: `chosen zephyr,bt-hci-ipc
  = &ipc0`, `bt_hci_ipc0 { bt-hci-ipc-name = "am_ipc" }` (our endpoint name is
  correct), `sram_ipc: memory@0x2023d000 { reg = <0x2023d000 0x3000> }` inside
  the `SRAM_NO_CACHE` region 0x20200000..0x2023ffff, and `&ipc0 {
  memory-region = <&sram_ipc>; status = "okay" }`.
- `dts/arm/ambiq/ambiq_apollo510L.dtsi`: `mbox@0x40034000` (IRQ 17/18), channels
  0/1 for IPC tx/rx and 2/3 for RSS vendor requests, `zephyr,buffer-size =
  <704>` (our `RPMSG_BUFFER_SIZE` is also 704).
- `drivers/bluetooth/hci/ipc.c:bt_ipc_open()`: open_instance → register_endpoint
  → wait on bound semaphore; identical shape to our `ipc_init()`.
- `soc/ambiq/apollo5x/rss_mgr/am_rss_mgr.c:am_rss_mgr_ipc_shm_config()` sends
  the 5-word request `{0xA870, 3, shm_addr, shm_size, 704}` on vendor channel 2
  *before* any vring traffic. `drivers/bluetooth/hci/apollox_ipc_support.c`:
  `bt_hci_transport_setup()` performs RSS enable → SHM config → RFXTAL push,
  and `bt_ipc_setup()` then sends SYS RFTRIM, SYS opmode NP and VS HCI
  0xFC80/0xFC81/0xFC82/0xFC83.

BranchOS skipped that SHM-config request (`AP510_NO_SHM_CONFIG_HANDSHAKE`) at
the time of the capture below, so the controller was never told where our
vrings live. The host side has since been corrected (see the final section).
`register_ept_on_host()`
caches `"am_ipc"` until a remote NS announcement arrives; it never does:
`bind=0 timeout_left=0` → `radio_init ret=0x00000002`. The bind timeout is
**downstream** of the missing configuration, not the root cause.

**Re-tested, not assumed.** Ghidra (saved v1p4 program):
`ipc_mailbox_dispatch @0x4d544` compares each popped FIFO word against four
signal words; pointer cell `0x4d540` → table `0x5cf70` =
`{0xA868, 0xA869, 0xffffffff, 0xffffffff}`. Byte search for `70 a8 00 00` in
v1p4 is zero; `ipc_signal_handler_register @0x4d4f4` accepts only indices 0–3.
So v1p4 has **no 0xA870/0xA871 receiver** — the Zephyr prerequisite cannot be
met by this image. A scan of the image found no hardcoded copy of Zephyr's
`0x2023d000` SHM address either.

**Live, read-only (J-Link 1160003512, 2026-12-16):** `CM55IPC->STATUS
@0x40034008 = 0x00010001` (M2DEMPTY and D2MEMPTY both set — neither FIFO ever
held a word); `NVIC->ISER[0] @0xE000E100 = 0x80060000` (IRQ 17 IPC_PEND_MSG and
IRQ 18 IPC_ERR enabled); `ISPR @0xE000E200 = 0x01000000` (no IPC IRQ pending);
`g_radio_mini_shm @0x201af600 = 0x00000004` (host vdev DRIVER_OK, no vring
traffic); `0x2023d000` is untouched. `arachnid diag` still reports
`ipc_notify_calls=0`, `ipc_mbox_irq_calls=0`, `radio_status=2`.

**Verdict:** no host-only change can make v1p4 learn a SHM address it has no
receiver for. Removing the A870 handshake exposed the mismatch but did not
cause it, and restoring the request alone cannot fix a controller with no
handler. Note the live image SHA differs from the current build SHA
(`36b40089…`), but the firmware prints its own counters, so the counter values
are self-consistent.

**Ranked owner options (agent cannot flash):**

1. **Recommended — change the controller pairing.** Supply a BTDM image that
   implements the A870/A871 SHM-config channel with 704-byte buffer size (the
   pairing validated by Ambiq Zephyr v1.1.1). Owner command:
   `make PROBE=1160003512 BLE_CONTROLLER_OTA=/path/to/<signed-ota>.bin ble-controller-install`,
   then `make PROBE=1160003512 flash-ble` and re-run `arachnid diag`.
2. **Approve the host-side companion change first.** Restore the 5-word A870
   request before `ipc_service_open_instance()` (fail-closed, 500 ms wait
   unchanged) and align `bound_cb`/`ept_cb` with upstream Zephyr; regenerate
   `config/ble-artifacts.json` and re-run gates. This is *preparatory*: with
   v1p4 unchanged it will still time out, but it is required before option 1
   can work.
3. **Accept LE down on this EVB** and continue the roadmap on USB/KDP and
   host-tested miniBLE, or move HIL to an external HCI controller.

**No timeout increase, bind-skip, flash, reset capture or register write was
performed in this re-test; `make ci`, the site gate (44/44) and `git diff
--check` were green before and after the documentation update.**

## Host-side A870 preparation (owner-approved, later)

The host now sends the full five-word request
`{0xA870, 3, shm_addr, shm_size, RPMSG_BUFFER_SIZE}` before
`ipc_service_open_instance()`, matching Zephyr v4.3.0-ambiq-v1.1.1. The
`AP510_NO_SHM_CONFIG_HANDSHAKE` shortcut was removed from `ipc_init()` and
`ipc_reinit()` and from `cmake/Bluetooth.cmake`; the 500 ms response wait is
unchanged. `config/ble-artifacts.json` was regenerated for the 132 pinned
transport files. This makes the host ready for a controller with an A870
receiver. The earlier conclusion that the installed image has none is now
**retracted** by SDK evidence below; HIL remains blocked only pending the
owner flashing the official image.

## Official CEVA SDK evidence (2026-12-16, supersedes the "no A870" verdict)

Owner supplied `AmbiqSuiteC 5.2.0 SDK [CEVA Version]` at
`/Volumes/SanDisk/KIN/FIRMWARE/_archive/AmbiqSuiteC_5.2.0` (`VERSION.txt` =
`release_sdk5p2p0-66487dd10`). It contains:

- `devices/am_devices_510L_radio.c:660-727` —
  `ipc_shm_buf_size_configurable_check()` returns true for **any BTDM image**
  (and BLE-only newer than v1.2.0), so the request must be five words with
  `g_sIpcBackend.buffer_size` in word 4. Lines 733-751 implement exactly the
  request we now send. BLE-only v1.2.0 and older use four words with a fixed
  704-byte buffer.
- `tools/apollo510L_scripts/firmware_updates/cm4_btdm_updates/history.txt` —
  v1.2.0 is tagged "Zephyr version v4.3"; v1.4.0 (07-Jul-2026) explicitly
  includes "Set the timeout for waiting IPC share memory configuration".
  A controller with no SHM-config receiver would have no such timeout to set.
- Official signed OTA for BTDM v1.4.0:
  `tools/apollo510L_scripts/firmware_updates/cm4_btdm_updates/btdm_v1p4/cm4_btdm_v1p4p0_ota.bin`,
  442,676 bytes, SHA-256 `2e8ebc8237e36b4886f29e876d86f212d9210c8ee78720fba88a5bfc5fb6b433`.
  Its J-Link script stages the container at `0x500000` and triggers the
  bootrom OTA; no custom key handling is needed.

The installed raw image (SHA `75fa468a…`) is not byte-identical to the SDK
OTA at simple offsets; the OTA is a container, so this does not prove which
source it came from. What it does prove is that an **official BTDM v1.4 OTA is
available** and matches the Zephyr/SDK host contract. The next experiment is
to flash that image with our now-correct five-word host, then re-run diag.

Owner-gated command (not yet run):

```sh
make PROBE=1160003512 \
  BLE_CONTROLLER_OTA=/Volumes/SanDisk/KIN/FIRMWARE/_archive/AmbiqSuiteC_5.2.0/tools/apollo510L_scripts/firmware_updates/cm4_btdm_updates/btdm_v1p4/cm4_btdm_v1p4p0_ota.bin \
  ble-controller-install
make PROBE=1160003512 flash-ble
JLINK_ROOT=/Applications/SEGGER/JLink_V962 .venv/bin/python \
  tools/arachnid.py --elf build/gcc-debug/branchos --serial 1160003512 \
  diag --timeout 2 --tail 20
```

No flash, reset or register write has been performed for this step.

## HIL success (2026-12-16) — same controller, corrected host

Owner approved flashing. The official BTDM v1.4 OTA was staged, but the
controller bytes were **unchanged**: post-extract SHA-256 is still
`75fa468a4540aaa68ead5069a30a7a86f3835df3d9a63014caeb059c23bf6c9c`.
The image that fixed HIL was the host build we flashed immediately after:
`build/gcc-debug/branchos.bin` SHA-256
`c10aa7cf3f687cfe1c02a819a8eb95e196b54c76dc0ad8b72378ab31e17d9857`,
containing the five-word A870 request and no static-SHM shortcut.

Read-only `arachnid diag` after that flash:

```text
[DIAG] init stage=6 (ready) status=0 radio_status=0 opmode_status=0
[DIAG] g_mini_ble_health: advertising=1 hci_events=14 cmd_cmpl=14 hci_err=0
[DIAG] ipc: ipc_notify_calls=16 ipc_notify_failures=0 ipc_mbox_irq_calls=17
           ipc_sync_responses=1 rss_opmode_req_status=0
[HIL] CMSIS-NN=PASS; BLE advertising started as KIN Media (bare metal)
[ARACHNID-DIAG] stage=6 radio=0 opmode=0 adv=1
```

**Verdict:** the controller always supported A870; the root cause was the
host handshake (skipped/four-word), not a missing receiver or a bad controller
image. No controller replacement is needed. The earlier "no A870 handler"
conclusion is definitively retracted.

Unrelated board faults remain in the same boot log and are outside this BLE
fix: storage/catalog unmounted, AIC3204/I2S not bound, display/GPU init failed,
and the creative runtime stopped. BLE itself is healthy and advertising.
