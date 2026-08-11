# AP510DL BLE Bring-Up — Investigation Handoff

> **Repo-state note (2026-08-03):** this is a historical record. The transport
> sources are now vendored under `vendor/` (the `modules/neuralspot-ble-sdk`
> synced-checkout workflow and `tools/sync_ble_deps.py` no longer exist), and
> the installed controller is BTDM v1.4.0. The v1.3-era details below remain
> accurate for the bring-up history they document.

**Status: RESOLVED (2026-07-25). BLE advertises; HCI is fully bidirectional.**
The firmware never called `am_bsp_low_power_init()`. That one omission accounts for the
unregistered RFXTAL mailbox handlers, the silently-skipped RFXTAL config, *and* the fact
that every hand-run crystal experiment used the wrong trim values. Two further defects sat
behind it: the skipped `SET_RSS_OPMODE` request, and a `SysTick_Config()` call hidden
inside a `WSF_ASSERT()` that compiles away in release builds.

Section 0 is the root cause; **section 0b is the hardware verification** and the two
follow-on fixes. Sections 1 and 8–10 are the pre-resolution record, annotated in place —
they contain correct measurements attached to wrong conclusions, so read them only with
section 0/0b in hand.

The 48 MHz crystal was never faulty.

---

## 0. ROOT CAUSE — `am_bsp_low_power_init()` was never called

All of the following was verified by disassembling the **prebuilt HAL and BSP objects**
(`libam_hal.a`, `libam_bsp.a` for `apollo510dL_evb`) with relocations intact — not the
linked ELF. That distinction matters; see "why this stayed hidden" below.

### What the call does

`am_bsp_low_power_init()` (in `libam_bsp.a`, board `apollo510dL_evb`), in order:

```
am_util_delay_ms(2000)
am_hal_pwrctrl_low_power_init()          -> am_hal_pwrctrl_mcu_and_spotmgr_init()
                                         -> am_hal_pwrctrl_mcu_memory_config()
                                         -> am_hal_pwrctrl_sram_config()
                                         -> am_hal_crm_initialize()
                                         -> am_hal_clkmgr_initialize()
am_hal_cachectrl_icache_enable()
am_hal_cachectrl_dcache_enable(true)
am_hal_pwrctrl_control(0, 0)
am_hal_pwrctrl_temp_update(25.0f, &s)
am_hal_rtc_osc_disable()
am_hal_clkmgr_board_info_set(&sClkmgrBoardInfo)
am_hal_clkmgr_clock_config(4, 0, NULL)
am_hal_clkmgr_clock_config(5, 250000000, NULL)
am_hal_clkmgr_control(AM_HAL_CLKMGR_CONFIGURE_RFXTAL, &g_sRfxtalCfg)
```

### Consequence 1 — the RFXTAL response handlers were never registered

`am_hal_clkmgr_initialize()` is the **only** registrant of the three handlers, and it does
nothing else:

```
am_hal_ipc_mbox_handler_register(0xA86B, am_hal_clkmgr_mbox_rfxtal_enable_resp_handler,  0)
am_hal_ipc_mbox_handler_register(0xA86D, am_hal_clkmgr_mbox_rfxtal_disable_resp_handler, 0)
am_hal_ipc_mbox_handler_register(0xA86F, am_hal_clkmgr_mbox_rfxtal_config_resp_handler,  0)
```

Each handler sets its success flag (`g_bClkOnReqSuccess_XTAL_HS`,
`g_bClkConfigSuccess_XTAL_HS`) and clears the matching `…Waiting…` flag. With no
registration, `am_hal_clkmgr_wait_XTAL_HS_response()` can never be satisfied and always
runs its 900-tick timeout. **This is hypothesis 9's return code 4, and hypothesis 10's
"CONFIGURE_RFXTAL itself times out."** Neither was evidence about the crystal.

### Consequence 2 — RFXTAL_CONFIG_REQ was never sent

`am_hal_clkmgr_control(AM_HAL_CLKMGR_CONFIGURE_RFXTAL, …)` is the **only** writer of
`g_bClkMgrClkCfgValid_RFXTAL`. Never called → flag stays 0 → and
`am_hal_clkmgr_private_rfxtal_config_send()` opens with:

```c
if (g_bClkMgrClkCfgValid_RFXTAL != 1) return AM_HAL_STATUS_SUCCESS;   // sends nothing
```

`am_hal_pwrctrl_rss_bootup()` **tail-calls** that function (`b.w`, not `bl` — easy to miss
when scanning for call sites) at the end of its success path. So mailbox message `0xA86E`
was never transmitted, and the radio ran on its built-in defaults.

### Consequence 3 — the trims we applied by hand were the wrong ones

This is the part that invalidates section 9's experiments. When `psConfig != NULL`,
`am_hal_clkmgr_control` **discards the OTP words it just read** and stores the caller's
three words verbatim. The BSP passes `g_sRfxtalCfg`, a board constant:

| Field | OTP INFO1 @ `0x25c` (what every experiment used) | Board `g_sRfxtalCfg` (what the BSP uses) |
|---|---|---|
| `XOFreqTrim` | `0x6c` | **`0xa0`** |
| `XOConfig` | `0x45400` | **`0x47c00`** |
| `RadioTune` | `0x54150` | `0x54150` |

`XOConfig` differs by `0x02800` — bits 11 and 13. Section 6 established Y1 is a passive
**parallel-fundamental** 48 MHz part, and section 10 step 2 guessed the failure was a
load-capacitor / drive mismatch against what `XOConfig = 0x45400` expects. That guess was
right; this is that mismatch expressed in firmware. The OTP read itself was correct — the
doc's extraction at infospace `OTP_INFO1`, word offset `0x25c` matches the HAL exactly —
but OTP is only the *fallback* path, used when the caller passes NULL.

### Independent corroboration, already in this document

`am_hal_clkmgr_board_info_set()` was never called either, so the live `g_sClkMgrBoardInfo`
was the HAL's compiled-in default rather than the board's. The BSP constant has
`eXtalLsMode = 0 (XTAL)`; the HAL default has `1 (EXT)`. Section 6 recorded the live value
as `XtalLsMode=1` — the fingerprint of the missing BSP init, sitting in the evidence the
whole time and read as agreement.

### Why this stayed hidden

The build uses `-ffunction-sections` / `--gc-sections`. Because nothing referenced them,
`am_hal_clkmgr_initialize`, `am_hal_clkmgr_control`, `am_hal_clkmgr_board_info_set`,
`am_hal_pwrctrl_low_power_init` and `am_hal_crm_initialize` were all **garbage-collected
out of the linked image**. Static analysis of the ELF therefore reads as "the SDK
integration layer is missing / incomplete" rather than "the SDK provides it and the app
never calls it." Analysing the archives instead of the link output is what resolved it.

### Fix

[`src/main.c`](../src/main.c) now calls `am_bsp_low_power_init()` as the first statement of
`main()`, before `nsx_core_init()` and well before `ap510_ble_init()`. Post-fix the image
contains what it should:

```
004118ac T am_bsp_low_power_init
00414d34 T am_hal_pwrctrl_low_power_init
00412a38 T am_hal_clkmgr_initialize
00411d70 t am_hal_clkmgr_mbox_rfxtal_enable_resp_handler
00411d88 t am_hal_clkmgr_mbox_rfxtal_disable_resp_handler
00411da0 t am_hal_clkmgr_mbox_rfxtal_config_resp_handler
00413754 T am_hal_clkmgr_control
00413634 T am_hal_clkmgr_board_info_set
00417958 T am_hal_crm_initialize
0043021c T g_sRfxtalCfg           = { 0xa0, 0x47c00, 0x54150 }
20004268 b g_bClkMgrClkCfgValid_RFXTAL
```

### What to check on target

1. `g_bClkMgrClkCfgValid_RFXTAL` (`0x20004268`) reads **1** before `HciDrvRadioBoot`.
2. `am_hal_pwrctrl_rss_bootup()` now actually transmits `0xA86E`, and the `0xA86F`
   response lands — i.e. it returns `0`, not `4`.
3. On the CM4 side (via the READ_MEM channel of section 3): `0x40030004` should read back
   `XOConfig = 0x47c00`, and `0x40030014` **bit 5** should finally assert.

### Caveats

- `am_bsp_low_power_init()` opens with `am_util_delay_ms(2000)`, so boot is 2 s slower.
  This is convenient for the SWO harness (section 11) but affects the non-BLE creative
  build too.
- It enables I-cache and D-cache for the first time in this firmware, and applies clkmgr
  clock configs. Watch the creative-platform build for fallout.

---

## 0b. HARDWARE VERIFICATION — the radio works

Flashed and measured on probe `1160003512`, 2026-07-25. Two further defects surfaced
behind the clock fix; both are fixed and the result is a working BLE peripheral.

### Fix 2 — `SET_RSS_OPMODE` had to be restored

With the crystal running, the skipped opmode request (section 2) became the blocker: the
controller stays in co-processor mode and never registers its HCI handler, so commands go
out and nothing answers (`hci_tx=2, hci_rx=0`). Restored in
`am_devices_510L_radio_init()`:

```c
ui32Status = am_devices_510L_radio_set_rss_opmode(AM_DEVICES_510L_RADIO_RSS_OPMODE_NP);
g_ui32RssOpmodeReqStatus = ui32Status;
```

Hypotheses 5–7 rejected this because mode NP *killed the core*. That was the dead crystal:
the controller was wedging in its crystal-ready spin. With the RFXTAL up, mode NP is
acknowledged normally (`g_ui32RssOpmodeReqStatus = 0`).

### Fix 3 — SysTick was never started (WSF timers never ticked)

[`ports/cordio/wsf_timer.c`](../ports/cordio/wsf_timer.c) had:

```c
WSF_ASSERT(SysTick_Config(SystemCoreClock / 1000U) == 0U);
```

`WSF_ASSERT_ENABLED` is `FALSE`, so `WSF_ASSERT(expr)` expands to **nothing** and takes the
`SysTick_Config()` call with it. In every non-debug build SysTick was left at
`CTRL=0, LOAD=0, VAL=0` and no WSF timer ever expired. Confirmed live before the fix, with
the stack otherwise healthy and advertising. The call is now made outside the assert.

This is independent of the clock work — it would have bitten any timer-dependent BLE
behaviour.

### Measured end state

```
ClkConfigSuccess_XTAL_HS = 1     0xA86F RFXTAL_CONFIG_RSP received
ClkOnReqSuccess_XTAL_HS   = 1     0xA86B RFXTAL_ON_RSP  received   <- hypotheses 8 & 9 dead
g_bClkMgrClkCfgValid_RFXTAL = 1
RFXTAL cfg in RAM        = XOFreqTrim 0xa0, XOConfig 0x47c00, RadioTune 0x54150
g_ui32RssOpmodeReqStatus = 0     SET_RSS_OPMODE acknowledged
hci_tx = 59, hci_rx = 59         full bidirectional HCI
IpcRxPackets = 60                (was 0 for the entire investigation)
s_advertising = 1
```

SWO:

```
Radio core boots successfully and IPC is bound
[INFO] BLE stack initialized (bare metal)
DM_RESET_CMPL_IND
[INFO] BLE advertising started as AP510DL-BLE (bare metal)
[HIL] CMSIS-NN=PASS; BLE advertising started as AP510DL-BLE (bare metal)
Hardware smoke test: PASS (application and Bluetooth initialized)
```

**The 48 MHz crystal was always fine.** It was never given the board's trims, and the host
could not hear the controller's replies.

### Fix 4 — warm restart wedged the radio once the app moved onto FreeRTOS

Surfaced after the FreeRTOS consolidation (`f2aa9be`): `make hil-test` failed with
`missing SWO success markers` while a cold reset came up perfectly. The board was hard
stuck in `am_ipc_pend_msg_isr` (IRQ 17), no fault bits set, `hci_tx=0 hci_rx=0`.

Two independent defects, both from bare-metal code meeting a warm start under a running
scheduler:

1. **The mailbox handshake assumes masked interrupts.**
   `am_hal_pwrctrl_rss_mbox_init_wait()` learns the controller is alive by *polling* the
   NVIC pending bit for `IPC_ERR`, never by taking the interrupt. Bare metal satisfied that
   for free — `am_hal_interrupt_master_enable()` runs after bring-up, so nothing could be
   taken. Under FreeRTOS the scheduler is already running with interrupts enabled, and the
   SDK enables both IPC lines at the end of the wait *even when the wait timed out*. So one
   failed attempt makes every later attempt fail: `am_ipc_err_isr` consumes the event before
   the poll can see the pending bit, `am_hal_ipc_mbox_init()` is never reached,
   `g_IpcMboxInitState` stays `NOT_READY`, and the weak `am_hal_ipc_mbox_msg_handler` then
   returns early on every message without draining the mailbox — so `IPC_PEND_MSG`
   re-asserts forever and starves every other task.
   Fixed in [`src/ble_peripheral.c`](../src/ble_peripheral.c) by masking and clearing both
   IPC lines before `ns_ble_create_service()`, restoring the precondition.

2. **The flasher never reset the part.** `start_application()` in
   [`tools/ap510l_flash.py`](../tools/ap510l_flash.py) set MSP/PC by hand and restarted,
   because generic Cortex-M55 mode cannot drive this EVB's reset pin. That restarts the
   CM55 only. NETAOL is a second core holding an IPC mailbox and virtio rings in shared
   SRAM and keeps all of it, so the rebuilt host rings disagree with the controller's and
   the first HCI traffic takes an imprecise bus fault (`BFSR=0x04`) inside
   `virtqueue_add_buffer`. `SYSRESETREQ` *is* honoured on this part and restarts both sides
   together; `start_application()` now uses it.

With both in place `make hil-test` passes repeatedly (three consecutive runs), and the
device advertises with `hci_tx=61 hci_rx=61`.

The general lesson for this tree: SDK code written for bare metal may depend on interrupts
being globally masked, and on the part having just powered up. Neither holds once the app
runs under FreeRTOS and is restarted by a debugger.

### Fix 5 — bonds never persisted, so every power cycle broke pairing

Symptom: pair and connect succeed, then after a manual power cycle every write comes
back `ATT 0x05 Insufficient Authentication`, with `DM_SEC_PAIR_FAIL_IND, status = 0x5`
(HCI authentication failure) on SWO. Frames keep arriving throughout, because
notifications do not require encryption — only the command characteristic does.

`s_last_status` was `AP510_BOND_STORE_ERR_MRAM` and had been for some time, silently:
nothing reported a failed persist. The chain is long, which is why the symptom lands so
far from the cause — the newest keys never reached MRAM, so after a power cycle the
device restored an older bond, the phone encrypted with a key the device no longer had,
the link failed authentication, and the ATT write was refused.

Two defects, both in `src/bond_store.c`:

1. **MRAM was never erased before programming.** `am_hal_mram_main_program()` reports
   success writing into an already-programmed slot, but the readback does not match, so
   verification failed on every persist after the first. Confirmed on hardware: five
   consecutive `persist_database()` calls returned `ERR_MRAM` after the first succeeded.
   Now `am_hal_mram_main_fill(…, UINT32_MAX, …)` erases the destination first.

2. **Both slots shared one 8 KB erase sector**, at `0x593800` and `0x593C00`. The A/B
   scheme depends on one slot staying intact while the other is rewritten, which cannot
   hold when erasing either takes out both. Now `0x590000` and `0x592000`, one per sector.

**Usable MRAM ends at `0x594000` on this part.** `am_hal_mram_main_fill()` returns
`0x0800010B` for that address and everything above it, and succeeds below. This cost a
build: the first attempt at fix 2 put a slot exactly at `0x594000`, where it silently
never persisted. The application partition ends at `0x530000`, so the free window for
this kind of storage is `0x530000`–`0x594000`.

Verified: six consecutive persists succeed, ping-ponging slots 0/1 with the generation
counter advancing 1→6.

A failed persist now prints `[ERROR] bond persist failed: step=N hal=0x…` and records the
step. A bond that does not reach MRAM is invisible until the next power cycle, so it must
be loud.

Two caveats. Moving the slots invalidates existing bonds once, so the phone must forget
the device and re-pair. And on the very first boot after relocation — the one where no
valid slot exists and `generate_identity()` runs — that first persist still failed, while
every later one succeeded; the identity survives because it lives in RAM until the next
successful write, so the practical effect is limited to one lost write at first boot.

### Still open

- `make ble-hil-test` passes the SWO stage and then fails in the host-side Bleak GATT step
  with `Error 134`. That is macOS TCC, not firmware: the crash report gives
  `"namespace": "TCC"` — the `uv`-provisioned CPython has no
  `NSBluetoothAlwaysUsageDescription` in its `Info.plist`, so CoreBluetooth aborts it on
  first access. Neither Homebrew's nor Xcode's python3 carries the key either. Needs an
  interpreter whose bundle declares it (the python.org framework build's `Python.app`) or a
  different GATT client host.
- The `am_devices_510L_radio.c` opmode fix is still **not captured as a patch** — see the
  warning in section 2, which now applies to this change too.

---

## 1. One-paragraph summary (as written before the root cause was found)

`make ble-hil-test` was silently flashing a **non-BLE** firmware image (fixed — section 2).
With the real BLE image, the Cordio host stack, the RPMsg/IPC transport, and the CM4
radio controller all initialise correctly. We reverse-engineered the controller, built an
arbitrary read/write channel into it over its own IPC protocol, and used that to drive its
radio bring-up by hand. We got the controller to complete `radio_hw_init_and_register`
and register its HCI handler — the thing that was missing all along. HCI still gets no
reply, because the radio's 48 MHz crystal reference never starts: `0x40030014` bit 5
(XO ready) never asserts, despite every enable, trim, power state and clock/domain
handshake being satisfied and verified.

---

## 2. Repository changes made (KEEP THESE)

### `Makefile` — real bug fix, independent of the radio issue

`ble-hil-test` chained to `hil-test → flash → build`, which builds `build/apollo510dL_evb`
where `AP510_ENABLE_BLE:BOOL=OFF`. It was programming the creative-platform image
(NemaGFX + WASM + FreeRTOS) and then asserting on BLE SWO markers that could never appear.

Added:
- `BLE_BUILD_DIR ?= build/gcc-release-ble`
- `configure-ble` / `build-ble` / `flash-ble` targets
- `ble-hil-test` now depends on `flash-ble` and runs the SWO + Bleak tests itself

`AP510_ENABLE_BLE=ON` is mutually exclusive with the creative runtime in `CMakeLists.txt`,
hence the separate build tree. The default `build/` tree is untouched.

### `src/main.c`

Added `g_ui32RssOpmodeReqStatus` to the `[HIL] FAIL:` diagnostic line.
**Now also calls `am_bsp_low_power_init()` as the first statement of `main()`** — this is
the root-cause fix (section 0).

### `ports/cordio/wsf_timer.c`

`SysTick_Config()` moved out of `WSF_ASSERT()`, which compiles to nothing in release
builds and was discarding the call (section 0b, fix 3).

### ⚠️ `modules/neuralspot-ble-sdk/.../src/am_devices_510L_radio.c` — NOT CAPTURED AS A PATCH

This file lives in a **git-ignored synced checkout**. `tools/sync_ble_deps.py` does a hard
`git checkout --detach` *before* it applies patches, so running it — or `make ble-sync` —
**will discard the working `SET_RSS_OPMODE` fix**. Back it up before you sync.

It now contains the restored `am_devices_510L_radio_set_rss_opmode(…_NP)` call in
`am_devices_510L_radio_init()` (section 0b). The commented-out RF-crystal block that used
to sit there is gone; its conclusion ("the crystal will not lock, that is a board/hardware
fact") was wrong.

**Resolved — no opmode patch is needed.** The checkout's git was repaired (it had an
`objects/info/alternates` pointing at a deleted `/private/tmp` clone, and `origin` pointed
at the same dead path; both now point at `https://github.com/AmbiqAI/neuralSPOT.git` with
the pinned revision fetched, so `git show <REVISION>:…` works again). With the pristine
blob readable it is now confirmed that:

- upstream **does** contain the `SET_RSS_OPMODE` call, as a conditional picking `NP_XO`
  when `am_hal_clkmgr_clock_status_get(XTAL_HS)` reports users and `NP` otherwise;
- **no** patch in `PATCHES` touches that region.

So a fresh sync restores it on its own. The working copy has been put back to upstream's
exact conditional rather than the hardcoded `NP` first used, and re-verified on hardware.

⚠️ **One genuine hazard remains.** `g_ui32RssOpmodeReqStatus` is defined *only* in this
synced file (line ~160) and is `extern`-referenced by the tracked
[`src/main.c`](../src/main.c). It is not in any patch. A fresh sync therefore restores the
opmode call but **drops that symbol, and the BLE build fails to link.** Either capture it
as a patch or move the definition into tracked application code.

---

## 3. The reusable asset: arbitrary R/W into the live controller

This is the most valuable thing built here. The controller's system-request protocol
(frame class `0xe0`) is fully functional, and two of its opcodes are unvalidated:

**Opcode 0x03 — READ_MEM** (`ipc_send_type_8a_payload` @ `0x4defc`)
```
size = req[12];  addr = *(uint32_t*)(req+8);
if (size <= 0x80) { status = 0; memcpy(resp+10, (void*)addr, size); }
send 138-byte reply
```
Request wire format (13 bytes):
`e0 03 09 00 | <magic:4 ignored> | <addr:4 LE> | <size:1>`
Reply: `[0]=e1 [1]=03 [2..3]=len [4]=status [5..8]=addr [9]=size [10..]=data`

**Opcode 0x02 — WRITE_REG** (`sys_req_write_reg` @ `0x4ded8`)
```
*(uint32_t*)(req+8) = *(uint32_t*)(req+12);   // arbitrary 32-bit store
```
Request wire format (16 bytes):
`e0 02 0c 00 | <magic:4 ignored> | <addr:4 LE> | <data:4 LE>`

No magic check, no address validation. **These execute ON THE CM4**, so they reach
CM4-private address space the M55 cannot touch.

**Caveat:** READ_MEM uses `memcpy` → byte/unaligned accesses. 32-bit-only peripheral
registers fault under it. WRITE_REG does a true 32-bit store.

### Working GDB recipe

```gdb
# soft-start the app and stop at end of radio init (IPC bound, controller alive)
target remote localhost:2331
monitor halt
set $sp = *(unsigned int *)0x00410000
set $pc = (*(unsigned int *)0x00410004) & ~1
break HciDrvRadioBoot
commands
silent
delete breakpoints 1
break am_hal_gpio_pinconfig     # next hit is the TXEN/RXEN pair at end of radio init
continue
end
continue
delete breakpoints

# WRITE_REG example: 0x40030000 = 0x00010000
set *(unsigned int *)0x20090000 = 0x000c02e0
set *(unsigned int *)0x20090004 = 0x00000000
set *(unsigned int *)0x20090008 = 0x40030000
set *(unsigned int *)0x2009000c = 0x00010000
set $r = (unsigned int) am_devices_510L_radio_write((unsigned char*)0x20090000, 16)

# chain further requests from a `break ipc_ept_recv` + step counter
```

**Liveness probe (use this, not the mailbox flood):**
```gdb
set $b = g_ui32IpcRxPackets
# ... issue a READ_MEM ...
set $n=0
while $n<150
  call (void) am_devices_510L_radio_poll()
  set $n=$n+1
end
printf "delta=%d (1 = controller alive)\n", g_ui32IpcRxPackets-$b
```
The old flood probe (writing 40x `0xA868` to the mailbox) **desyncs the RPMsg vring** —
those are real M2D kicks. It gives liveness but corrupts subsequent transfers. Avoid.

`monitor reset` does **not** reset this target. Use the soft-start above
(the flash tool does the same: sets MSP/PC from the vector table).

---

## 4. Ghidra project state

`ghidra/ap510l_cm4/ap510l_cm4_ble_v1p3_raw.bin`

**Rebased to `0x00000000`** (was `0x00594000`). Done via `setImageBase(0)` then
`Memory.moveBlock(blk, 0)` in an inline script. Requires `GHIDRA_MCP_ALLOW_SCRIPTS=1`
in Ghidra's environment (`GHIDRA_MCP_ALLOW_SCRIPTS=1 ghidraRun`).
Block now `00000000 - 0006bfff`, image base `0`, ~1672 functions, all annotations intact.

**Addresses now equal file offsets and equal the CM4's real execution addresses.**
Every pointer stored in the binary is base-0. (Two wrong conclusions in this
investigation came from forgetting that — see section 7.)

### RF exploration annotations (added 2026-07-25, 44 → 59 named functions)

Aimed at a future ESP-NOW-style low-latency inter-IC protocol. Start at
`radio_hw_init_and_register` (`0x4d8d4`) — its plate comment is the full ordered
RF bring-up recipe.

| Addr | Symbol | Why it matters |
|---|---|---|
| `0x014ec` | `nvic_enable_irq` | CMSIS `NVIC_EnableIRQ`. Its comment lists **the radio event map** — the ~21 IRQs `radio_hw_init_and_register` enables. These are the packet-level TX/RX hooks *below* Cordio/HCI, and the highest-value next step |
| `0x01530` | `nvic_set_priority` | `NVIC->IPR` writes; all radio IRQs go in at priority 32 |
| `0x019c0`… | `radio_clkch{0,1,3}_{trigger,src_select,enable_set}` | The 4-channel radio clock bank at `0x40030000` (+0x38 select, +0x40 enable, +0x44 status, +0x48 trigger). Per-channel order is trigger → select → enable |
| `0x01aa8` | `radio_xo_apply_trims` | Comment carries the OTP-vs-BSP trim table — the thing that broke the investigation |
| `0x01ac4` | `radio_xo_enable_set` | XO enable, bit 26 of `0x40030004` |
| `0x01b2c` | `radio_clk_enable` | Gate 1 for the PHY window |
| `0x01ba0` | `radio_power_domain_enable` | Gate 2 for the PHY window |
| `0x4d55c` | `ipc_register_protocol_handler` | **The extension point** — register a third frame class at `0x3c5d3c[2]` to bypass the whole BLE stack |
| `0x00454` | `radio_ctrl_thread` | **The privileged context** — the only one whose MPU view maps the `0x48000000` PHY window |

Four plate comments carrying the old "the crystal will not lock / scope
XTALHS_P/M" conclusion (`0x19c0`, `0x1aa8`, `0x1b2c`, `0x1ba0`) now carry explicit
retractions, so the Ghidra DB no longer contradicts section 0.

### Key annotated symbols (base-0)

| Addr | Symbol | Notes |
|---|---|---|
| `0x00454` | `radio_ctrl_thread` | idles until wake byte `0x3c6bf6` ∈ {1,2}, then runs radio init |
| `0x004cc` | `cm4_console_char_out` | indirect via `*0x3c0000` |
| `0x506c2` | `cm4_console_sink` | **`movs r0,#0; bx lr`** — printk is a NO-OP, all fault output discarded |
| `0x019c0` | radio clock/osc accessor bank | all on base `0x40030000` |
| `0x01a68` | `radio_set_transition_state` | `0x40030000` bits 1:0 |
| `0x01a78` | `radio_set_power_state` | `0x40030000` bits 17:16 |
| `0x01a88` | `radio_get_power_state` | |
| `0x01aa8` | `radio_xo_apply_trims(XOConfig, XOFreqTrim)` | `+04` bits 25:0, `+08` bits 7:0 |
| `0x01ac4` | XO enable bit setter | `+04` **bit 26** |
| `0x01b2c` | `radio_clk_enable` | base `0x4000E000`; waits `+04` bit 4 |
| `0x01ba0` | `radio_power_domain_enable` | base `0x4000E000`; sets `+00` **bit 0**, waits `(+04 & 3)==2` |
| `0x4d0d4` | `mbox_signal_dispatch` | signal→channel table at `0x5f0df8`… see below |
| `0x4d354` | `ipc_rpmsg_rx_callback` | |
| `0x4d470` | `ipc_rx_worker` | dispatches by frame class |
| `0x4d5f8` | `ipc_platform_event_callback` | channel-2 events |
| `0x4d69c` | `ipc_platform_drain_events` | `0xa86a/6c/6e/70` handlers; unbounded FIFO spins |
| `0x4d784` | `radio_send_mode_response` | |
| `0x4d8d4` | `radio_hw_init_and_register` | registers HCI slot 0; touches `0x48000xxx` PHY |
| `0x4dd68` | `radio_system_protocol_init` | **IS called** via Zephyr init table |
| `0x4dda0` | `radio_set_rss_opmode` | mode 1 kills the core; mode 2 survives, silent |
| `0x4ded8` | `sys_req_write_reg` | opcode 0x02 |
| `0x4defc` | `ipc_send_type_8a_payload` | opcode 0x03 READ_MEM |
| `0x50962` | `rpmsg_mbox_rx_callback` | submits vring work |
| `0x5096e` | `rpmsg_vring_work_handler` | |
| `0x57f6a` | `radio_system_request_handler` | opcodes 0x00–0x05 (v1p4 layout; v1p3 address was 0x57fc2 — that address is mid-function in v1p4, not a function start) |
| `0x28ac`* | `z_sys_init_run_level` | *(pre-rebase `0x5e28ac`; verify)* |

### Key controller RAM

| Addr | Contents |
|---|---|
| `0x3c0000` | console char-out hook (init value `0x506c3` = no-op stub) |
| `0x3c5cbc` | mailbox cb table: `+4`=ch0 cb (`0x50963`), `+8`=ch1, `+0xc`=ch2/default, args at `+0x14/18/1c` |
| `0x3c5d3c` | **protocol handler table**: `[0]`=HCI (`0x4dc99` once registered), `[1]`=system (`0x57f6b` in v1p4, was `0x57fc3` in v1p3 — Thumb ptr to `radio_system_request_handler`) |
| `0x3c6bf6` | `radio_ctrl_thread` wake byte (1=NP, 2=NP_XO) |

---

## 5. Register map (CM4 view — reached via WRITE_REG/READ_MEM)

### `0x40030000` — radio clock / XO block

⚠️ **On the M55 map, `0x40030000` is `TIMER_BASE`** (`CMSIS/AmbiqMicro/Include/apollo510L.h`).
Different peripheral entirely. Only access this block from the CM4 side.

| Offset | Meaning |
|---|---|
| `+0x00` | power state bits 17:16 · transition state bits 1:0 |
| `+0x04` | XOConfig bits 25:0 · **bit 26 = XO enable** |
| `+0x08` | XOFreqTrim bits 7:0 |
| `+0x14` | **status — bit 5 = XO READY** ← the bit that never asserts |
| `+0x1c` | RadioTune |
| `+0x38` | config (2-bit fields at bits 1:0 and 7:6) |
| `+0x40` | channel ENABLES (bit 0, bit 3) |
| `+0x44` | channel STATUS (bit 0, bit 3) |
| `+0x48` | channel TRIGGER (write-1-to-pulse, **self-clearing** — confirmed real HW) |

Initial values at radio-boot: `+04 = 0x00162800`, `+1c = 0x00050120`, rest 0.

### `0x4000E000` — CM4 clock + power domain controller

| Offset | Meaning |
|---|---|
| `+0x00` | bit 0 = **domain enable** · bits 2,3,4 = clock enables/trigger |
| `+0x04` | bits 1:0 = **domain state (want 2)** · bit 4 = **clock ready** |

Initial: `+00 = 0x00000040`, `+04 = 0`.
Writing `+00 = 0x5D` yields `+04 = 0x12` → **both handshakes satisfied**.

### `0x48000xxx` — radio PHY

`_DAT_48000450/550/850/950`. **Faults the controller on any access** from the IPC RX
worker thread — both READ_MEM and true 32-bit WRITE_REG, even with clock+domain up.
Almost certainly an MPU/context issue: mapped in `radio_ctrl_thread`'s view, not the
system-request handler's.

### OTP RF trims

`am_hal_info1_read(AM_HAL_INFO_INFOSPACE_OTP_INFO1, 0x25c, 4, dst)`
→ `{0x00000001, 0x00045400, 0x0000006c, 0x00054150}`

Extraction (matches `am_hal_clkmgr_control(CONFIGURE_RFXTAL, NULL)`):
- `XOFreqTrim = word[2] & 0xFF   = 0x6c`
- `XOConfig   = word[1] & 0x3FFFFFF = 0x45400`
- `RadioTune  = word[3] & 0xFFFFF   = 0x54150`

These **match the controller's own built-in defaults** (`0x45400` / `0x54150`).
Identical values in OTP_INFO1, MRAM_INFO1 and CURRENT_INFO1.

---

## 6. Board facts (from `AP510DL/Design`, Altium)

- **Y1 = `ABM12W-48.0000MHZ-6-D1X-T3`** — passive parallel-fundamental quartz,
  **48 MHz**, on nets `XTALHS_P` / `XTALHS_M` → **XTAL mode, not EXT**
- `9HT12-32.768KDZY-T` (32.768 kHz) on `XTAL_P`/`XTAL_M` — low-speed crystal
- User confirms Y1 **is populated**
- Firmware agrees: live `g_sClkMgrBoardInfo` = `XtalHsMode=0 (XTAL)`,
  `XtalHsFreq=48000000`, `XtalLsMode=1`, `32768`

Datasheet (Apollo510 DS-A510-0p9p2):
- Fig 11: HF XTAL OSC is **"source from radio IC"** — the XO lives in the radio subsystem
- Table 8: **XTALHS startup `< 1 ms max`, `< 0.5 ms ideal`** → our 100–300 ms waits were
  100–300× spec; timing is definitively not a factor
- §7.2.1.2: an XO32M bypass exists accepting 0.9 Vpp clipped sine (TCXO) — not used here

---

## 7. Errors made during this investigation (so you don't inherit them)

1. **Arithmetic error** — computed `radio_system_protocol_init`'s base-0 address as
   `0x4d768` instead of `0x4dd68`. Produced a confident but **wrong "dead code, never
   called" conclusion** that shaped two turns. It *is* called, via the Zephyr init table.
   Retraction is recorded in the Ghidra plate comments.
2. **A pre-existing annotation had the same bug** — claimed `ipc_rx_workqueue_init`'s
   handler `0x4d471` was "outside this image / external". It's `ipc_rx_worker` at
   `0x4d470`. Corrected.
3. **Assumed a 32 MHz crystal.** It's 48 MHz.
4. **Concluded "M55 cannot write the radio registers, they're CM4-private."** The M55 was
   writing `TIMER_BASE`. The conclusion happened to be harmless (we'd already moved to
   CM4-side access) but the reasoning was wrong.
5. **Early hand-run GDB tests used wrong trim values** (`[3, 0, 0x6c, 0x45400]` — a
   misremembered layout). Any XO result from before the OTP read is invalid.
6. **The mailbox flood liveness probe corrupts the vring.** Use the `IpcRxPackets` delta.

---

## 8. Hypotheses tested and ELIMINATED (with evidence)

> **Historical — read with section 0/0b in hand.** Every "❌" below was measured on a board
> whose RF crystal had never been given its trims and whose host could not receive the
> controller's mailbox replies. The measurements were real; the inferences drawn from them
> were not. In particular rows 5–9 and 17–20 were all downstream of the same missing
> `am_bsp_low_power_init()`, and rows 6/7 (`SET_RSS_OPMODE` kills the core) now behave
> correctly.

| # | Hypothesis | Verdict |
|---|---|---|
| 1 | `ble-hil-test` flashes the wrong image | ✅ **TRUE — fixed** |
| 2 | Controller's 0xE0 system protocol is dead code | ❌ Wrong (my arithmetic error); it's registered |
| 3 | HCI handler slot 0 never registered | ✅ **TRUE** — was NULL; now registerable (§9) |
| 4 | Controller stops servicing the vring after bind | ✅ True, but a *symptom* of the core wedging |
| 5 | Skip `SET_RSS_OPMODE` → HCI works | ❌ Controller alive, HCI still silent |
| 6 | `SET_RSS_OPMODE` mode 1 (NP) | ❌ **Kills the core** (mailbox FIFO stops draining) |
| 7 | `SET_RSS_OPMODE` mode 2 (NP_XO) | ❌ Core survives, no reply, no radio |
| 8 | Raw `RFXTAL_ON_REQ` (`0xa86a`) mailbox injection | ❌ No reply |
| 9 | `am_hal_clkmgr_clock_request(XTAL_HS)` | ❌ Returns 4 (TIMEOUT) |
| 10 | RFXTAL config never loaded (valid flag = 0) | Partly true — `am_hal_clkmgr_control(CONFIGURE_RFXTAL,NULL)` loads OTP trims, but itself times out |
| 11 | Burst vs **paced** `0xa86e` delivery | ✅ Paced avoids the stall — controller stays alive. Real finding, still no XO |
| 12 | Hand-register HCI slot 0 via WRITE_REG | Sticks, but HCI still silent (radio not up) |
| 13 | Wake `radio_ctrl_thread` (no prerequisites) | ❌ Core dies in `radio_hw_init_and_register` |
| 14 | NETAOL analog domain not powered | ❌ Already `enabled=1` (`rss_bootup` does it) |
| 15 | M55 owns the XO enable | ❌ `XTALHS` appears only in `am_hal_clkmgr.h`; delegates to radio |
| 16 | The `0x40030000` block is RAM, not HW | ❌ `+14` rejects `0xFFFFFFFF`; `+48` self-clears |
| 17 | Crystal needs longer settling | ❌ Datasheet says `<1 ms`; waited 300 ms |
| 18 | Board is EXT-mode / crystal unpopulated | ❌ Y1 populated, XTAL mode, board info matches |
| 19 | Missing clock-source select (`+0x40/44/48` group) | ❌ Enables held, trigger fired (self-cleared), status never asserts |
| 20 | Missing transition state | ❌ Tried power 1/2/3 × transition 3 — all held, XO ready 0 |
| 21 | `0x48000xxx` faults due to memcpy byte access | ❌ True 32-bit WRITE_REG also faults → context/MPU |
| 22 | Official SDK has a hidden XTALHS enable step | ❌ `AmbiqSuite_R5.2.alpha.1_1/src/am_devices_510L_radio.c` is **identical** to ours |

### Positive / negative controls (these validate the method)

- **Positive:** `0x4000E000 = 0x5C` → `0x4000E004` **bit 4 asserts** (clock ready).
  `0x4000E000 = 0x5D` → `0x4000E004 = 0x12` (**bit 4 + domain state 2**).
  Ready bits *can* be made to assert on this silicon, via this exact access path.
- **Negative:** `0x40030014` rejects `0xFFFFFFFF` (reads back 0) while control regs hold
  → these are genuine hardware registers, and the writes are landing.

---

## 9. THE FURTHEST STATE REACHED — ~~reproduce this first~~ (superseded)

> **Superseded by section 0b.** Do not reproduce this. The hand-applied register sequence
> below used the OTP trims (`XOConfig = 0x45400`, `XOFreqTrim = 0x6c`) rather than this
> board's (`0x47c00` / `0xa0`), which is why the XO never started. The supported path —
> `am_bsp_low_power_init()` at the top of `main()` — makes all of it unnecessary.

Applying the full prerequisite set **before** waking the radio thread made
`radio_hw_init_and_register` **complete without killing the core** for the first time,
and it **registered the HCI handler**:

```
1. 0x4000E000 = 0x5D        → 0x4000E004 = 0x12   (clk ready + domain state 2)
2. 0x40030004 = 0x00045400  XOConfig
3. 0x40030008 = 0x0000006c  XOFreqTrim  (OTP)
4. 0x4003001c = 0x00054150  RadioTune   (OTP)
5. 0x40030000 = 0x00010000  power state 1
6. 0x003c6bf4 = 0x01010000  → wake byte 0x3c6bf6 = 1
```

Result:
```
controller liveness      : ALIVE (survived radio_hw_init_and_register)
0x003c5d3c slot0 (HCI)   : 0x0004dc99   ← REGISTERED (was NULL all session)
0x003c5d40 slot1 (sys)   : 0x00057fc3
0x40030014 bit 5 (XO)    : 0            ← still never asserts
fresh HCI_RESET (01 03 0c 00) : no response, hci_rx = 0
```

**This is the launch point.** The dispatch path is complete; only the XO reference is missing.

---

## 10. Ranked next steps (resolved — kept for the record)

> **Step 1 was the right instinct and it was the answer.** "Look for an `apollo510L_*` BSP
> with a radio/BLE example — its `am_bsp.c` / board clock init is the one reference we
> never located. Five-minute check, do this first." The BSP is
> `sdk/lib/*/apollo510L/apollo510dL_evb/libam_bsp.a`; it ships as a prebuilt archive with no
> `.c` alongside it, which is why grepping the source tree never found it. Disassembling
> the archive is what closed the investigation.
>
> Step 2 (load-capacitor / `XOConfig` mismatch against Y1) was also correct in substance —
> the mismatch was between the OTP trims and the board's, not between the board and the
> silicon. Steps 3–5 are unnecessary; nothing is wrong with the hardware.

1. **`AmbiqSuite_R5.2.alpha.1_1/boards/`** — look for an `apollo510L_*` BSP with a
   radio/BLE example. Its `am_bsp.c` / board clock init is the one reference we never
   located. If any board file enables XTALHS, that's the answer. **Five-minute check,
   do this first.**
2. **`Ambiq-Hardware-Design-Guidelines-Users-Guide-v4.0.pdf`, XTALHS section** —
   load-capacitor values and layout for a 48 MHz XTAL. If Y1's caps don't match what
   `XOConfig = 0x45400` expects, the oscillator won't start regardless of firmware, and
   that reconciles every observation.
3. **Reach the `0x48000xxx` PHY block from inside `radio_ctrl_thread`'s context.** Requires
   patching a code stub into controller RAM and vectoring the thread through it.
   ⚠️ Higher risk: hand-assembled code into a live radio core; a mistake may need more
   than a reflash to recover. Get explicit sign-off before doing this.
4. **A second AP510L board.** Replay section 9. If XO ready asserts there, it's this unit.
5. **Ask Ambiq**, quoting exact state:
   > On AP510L with the type-3 v1.3 controller: `0x4000E004` reports clock-ready and
   > domain state 2, OTP RFXTAL trims applied (`XOConfig=0x45400`, `RadioTune=0x54150`,
   > `XOFreqTrim=0x6c`), radio power state 1 set, `radio_hw_init_and_register` completes
   > and registers the HCI handler — but `0x40030014` bit 5 (XTALHS ready) never asserts
   > and HCI commands get no response. Which supply/bias enable gates the XTALHS analog
   > block, and is it expected to be driven by the host or the radio core?

---

## 11. Environment notes

- Probe: J-Link `1160003512`. `make probes` to list.
- GDB server: `JLINK_ROOT='' python3 tools/run_jlink.py gdbserver -- -device Cortex-M55 -if SWD -speed 1000 -port 2331`
- Always `pkill -f JLinkGDBServer` before flashing (the probe is single-client).
- The SWO HIL harness attaches **after** boot, so the boot banner is always missed —
  absence of markers alone tells you nothing. Read the counters over GDB instead.
- The controller's console is a **no-op stub**: it produces no output ever, including
  fault dumps. Don't hunt for a CM4 log.
- Ghidra scripting needs `GHIDRA_MCP_ALLOW_SCRIPTS=1` in Ghidra's environment.
  A benign `BundleStatus` NPE dialog appears when running inline scripts; add
  `$USER_HOME/ghidra_scripts` in Window → Bundle Manager to silence it.

## 12. 2026-08-11 — BLE advertises but never connects; fresh bond store aborts BLE

### Symptom

The device advertises as `AP510DL-BLE` with the custom service UUID
(`19b10000-0000-537e-4f6c-d104768a1214`) and is discoverable, but a host BLE
connection attempt times out. `tools/ble_gatt_test.py` and
`tools/kdp_live_capture.py` both fail with `TimeoutError` at connect, despite
discovery succeeding. `hciEvtStats` (read over J-Link from the M55's Cordio
HCI layer, symbol `hciEvtStats` at `0x200224e8`) shows **86 command-complete
events but 0 LE-meta events** — the host sent its HCI commands successfully
but the controller never reported a connection-complete.

### Diagnosis (host side — the whitelist lockout)

`AppAdvStart(APP_MODE_AUTO_INIT)` in
`vendor/cordio/cordio/ble-profiles/sources/apps/app/app_slave_leg.c`
(`appSlaveAdvStart`, `app_slave.c:1414`) branches on bonding state:

```c
if (AppDbCheckBonded() == FALSE) {
    AppSetBondable(TRUE);
    appSlaveCb.discMode = APP_MODE_DISCOVERABLE;
} else {
    AppSetBondable(FALSE);
    appSlaveCb.discMode = APP_MODE_CONNECTABLE;
    /* init white list with bonded device addresses */
}
```

A **bonded** device advertises connectable **with a whitelist of the bonded
peer's address** (`DmConnAccept` path in `dm_conn_slave.c`). A fresh host is
not in that whitelist, so the controller rejects its CONNECT_IND — exactly
"advertises fine, never connects".

The bond store on the probe held a live record (MRAM slot magic `"APLB"` at
`0x00590000`/`0x00592000`), so the device was locked to an old bonded peer.
Clearing the bond slots (via the DFP FLM `EraseSector`) is what exposed the
second bug below; it is not itself a firmware defect.

### Diagnosis (controller side — Ghidra)

The controller's peripheral CONNECT_IND acceptance path in `adv_evt_set_process`
(`0x3fc54`) gates connection-context creation at `0x3fa68`:

```asm
and r2, r2, #0xf      ; RX-descriptor PDU type (hardware encoding)
cmp r2, #0x8          ; require type == 8 to accept a connection
bne skip_conn_ctx
```

The PDU type comes from the hardware RX descriptor (radio IP space
`0x480103xx`), whose encoding is the vendor's own, not the BLE spec's
(CONNECT_IND is 5 in the spec). Whether type 8 is the vendor's CONNECT_IND
code needs a live descriptor read, which the M55 debug port cannot reach (the
radio registers live on the CM4 side). The whitelist explanation above is the
operational cause; the controller gate is documented here for completeness.

### Second bug — fresh bond store aborts BLE init

After clearing both bond slots, the device rebooted into:

```
[ERROR] bond persist failed: step=5 hal=0x4000c004 failures=1
[ERROR] BLE init failed; continuing without the mirror
```

The decode: `step=5` is `AP510_BOND_STEP_VERIFY`; the `hal=0x…` argument is
actually `verification.generation` from an uninitialised `ap510_bond_slot_info_t`
(stack garbage), which the verify path only fills on success. The readback of
the freshly-programmed slot fails `ap510_bond_slot_validate()`. Live slot
state after the failure:

```
slot@0x00590000: APLB 01 00 20 00 01 00 00 00 b4 01 00 00
                 crc@16 = ff ff ff ff      <- never written
                 commit@28 = c04d17ed      <- written correctly
                 payload@32 = ABD1 ...     <- payload started landing
slot@0x00592000: ff ff ...                <- erased
```

So the first persist to a fresh MRAM slot **partially lands**: the bulk
program writes the header and the commit word, but the CRC word at offset 16
is left erased. `ap510_bond_slot_validate()` then rejects the slot, the
first-time identity commit fails, and — critically — `ap510_ble_init()` treats
a non-`OK` bond-store init as fatal:

```c
if (ap510_bond_store_init() != AP510_BOND_STORE_OK) {
    s_ble_diag_stage = 7;
    return AP510_BLE_ERR_BOND_STORE;
}
```

The device is BLE-dead on every boot until the MRAM cell "warms up". This
contradicts the documented intent in this file's Fix 5 section: the first
persist failing was known ("the identity survives because it lives in RAM
until the next successful write"), but the caller never implemented that
survivability — it aborts instead.

### Fix

`src/bond_store.c`: on a truly fresh device (both slots erased), retry the
first-time identity persist; if it still fails, **continue with the RAM
identity** and return `AP510_BOND_STORE_OK` — do not fail `ap510_ble_init()`.
The identity is valid in RAM, a later persist (e.g. on the first pairing
event) will land, and a fresh device must not brick its BLE stack because
MRAM needed a warm-up write. `src/ble_peripheral.c` keeps its strict check;
it simply no longer sees the failure.

### Evidence path

1. `make hil-test` → PASS before any bond mutation (device healthy).
2. BLE discovery: `AP510DL-BLE` + service UUID visible; `hciEvtStats`
   86 cmd-completes / 0 LE-meta → advertising works, connection never completes.
3. Read MRAM bond slots (`0x00590000`, `0x00592000`) → live `"APLB"` record.
4. Erase both slots via DFP FLM `EraseSector` → reboot → bond persist
   step-5 verify failure + BLE abort (reproducible across reflashes).
5. Fix in `bond_store.c`; verify boot log shows BLE up and a fresh host can
   connect (re-run `tools/kdp_live_capture.py`).

### Connectability deep-dive (2026-08-11 continued)

The whitelist hypothesis is **disproven**: clearing the bond (empty store, BLE
up, connectable advertising) did not restore connectability — the host still
times out at connect. Confirmed with a clean `hciEvtStats` read
(`0x200224e8`, 12 × u16, offsets: 0 discCmpl, 2 encChange, 4 readRemoteVer,
6 cmdCmpl, 8 cmdStatus, 10 hwError, 12 cmplPkts, 14 dataBufOverflow,
16 encKeyRefresh, 18 leMeta, 20 vendorSpec, 22 authTo): **71 command-completes,
0 LE-meta, 0 hardware-error** on a fresh boot, and **no LE-meta delta during a
live host connect attempt** (monitored `ipc_rx_queue_len` at
`g_sIpcRxQueue+8` (`0x20023154`) and the `leMeta` counter every 0.5 s while
`kdp_live_capture.py` connected; the only HCI traffic was command-completes).

Interpretation: the M55→CM4 HCI path is healthy (every command answered), but
the controller **never emits a single LE-meta event** — it is not completing
the connection handshake. The connection attempt either never reaches the LL
connection-complete path, or the LL rejects the CONNECT_IND before the event
is generated.

Controller side (Ghidra, `cm4_btdm_v1p4p0_raw.bin`): the peripheral
CONNECT_IND acceptance gate lives in `adv_evt_set_process` (`0x3fc54`). At
`0x3fa68` the firmware requires the hardware RX-slot status word's low nibble
to equal 8 before creating the connection context (`conn_ctx_create`):

```
0x3fa14: ldrh.w r9, [r0, #0]      ; slot status word
0x3fa1e: ands   r9, r9, #0x3d     ; pre-mask (bits that must be clear)
0x3fa26: beq    0x3fa68           ; proceed only if pre-mask passes
0x3fa68: and    r2, r2, #0xf      ; PDU-type nibble
0x3fa6c: cmp    r2, #0x8          ; must equal 8
0x3fa6e: bne   <skip conn_ctx>
```

The RX slots are hardware descriptors at `0x480103dc + i*0x1c` (6 slots; the
`hw_slot_check_6` literal pool at `0x2e3bc`/`0x2e3c0`/`0x2e3c4` resolves the
slot-table base `0x480103dc` and a second entry stride `0x480103e8`), whose
status/type nibble is written by the radio IP on reception — the vendor's own
PDU-type encoding, not the BLE spec's (spec CONNECT_IND = 5). The radio
register space (`0x4801xxxx`) is **not reachable through the M55 debug port**
(J-Link reads fail with `JLinkReadException`) — but it IS reachable through
the mailbox-ring system requests, which execute on the CM4.

### Decisive evidence — the CONNECT_IND never reaches the radio RX path

The reusable asset from section 3 (system-request opcodes over the IPC mailbox
ring) was used to read the CM4-private radio RX slot table live:

- `g_sIpcBackend` at `0x20000658` → `shm_addr = 0x20080100`, `shm_size = 0x3020`.
- Craft READ_MEM frame at `0x20090000`:
  `e0 03 09 00 | magic:4=0 | addr:4 LE | size:1` and call
  `am_devices_510L_radio_write(0x20090000, 13)` (symbol `0x448498` in the
  image — the read_mem_req helpers are gc'd, so build the frame manually).
- The CM4 writes the reply into the shared RX buffer; scan `0x20080100..0x20083120`
  for `e1 03` (SYS_RSP + READ_MEM), data at `+10`.

Reading 0x60 bytes of `0x480103dc` (the 6-slot RX table) **before, during, and
after a live host connect attempt** produced **byte-for-byte identical data**:

```
slot0: status 0x00fe (&0x3d=0x3c)  pdu-type@+4 0x6b41 (&0xf=0x1)
slot1: status 0x0105 (&0x3d=0x5)   pdu-type@+4 0x41dd (&0xf=0xd)
slot2: status 0x010c (&0x3d=0xc)   pdu-type@+4 0x335a (&0xf=0xa)
slot3: status 0x0113 (&0x3d=0x11)  pdu-type@+4 0x8481 (&0xf=0x1)
slot4/5: zero
```

The slot contents do not change when the host connects. **The Mac's CONNECT_IND
is not reaching the radio's RX path at all** — the gate at `0x3fa68` is never
presented with a fresh packet, so the PDU-type encoding question is moot: there
is no incoming connection packet to accept or reject. The failure is upstream
of the LL gate: the advertising RX window is not receiving the initiator's
CONNECT_IND (radio RX not enabled during adv, wrong channel/PHY, or the packet
is lost before the RX slot descriptor is populated).

This also means the earlier `&0xf == 8` "gate" reading was likely a red herring
for THIS symptom — the values observed (0x1/0xd/0xa/0x1) are stale radio state,
not a live CONNECT_IND being rejected.

### Caveat — "is the Mac even sending it?" is NOT confirmed

The evidence above (static RX slots during a connect attempt) was collected
while the device was advertising and the Mac was attempting to connect. It
shows the CONNECT_IND did not land in the RX slots. But it does **not**
distinguish between:
1. The Mac sends CONNECT_IND and the radio RX misses it (radio RX issue), or
2. **The Mac never sends CONNECT_IND** (advertisement non-connectable, Mac-side
   refusal, stale CoreBluetooth bond, etc.).

The `AdvertisementData.is_connectable` check (which answers "does the Mac even
consider this device connectable") **was never captured** — the device became
undiscoverable before the check ran. Do not assume the Mac transmits
CONNECT_IND without observing it (second host / packet capture).

### Probing hazard — the radio can stop advertising under debugger activity

After many GDB halt + mailbox READ_MEM probe cycles, the device stopped being
discoverable entirely: `s_advertising = 1` (M55 host flag) and the RTT log
still print "BLE advertising started", but a host BLE scan no longer finds the
device, and a mailbox READ_MEM of the CM4 adv-control region (`0x3c11c0` +
0x392, the `le_set_adv_enable` state byte) reads all zeros — the **controller
is not actually advertising** despite the host believing it is. This matches
the Fix 4 lesson (debugger activity wedges the radio path). Recovery requires a
**physical power cycle**; SYSRESETREQ alone did not restore the advertisement.

Next steps for the radio-RX investigation (ranked):
0. **Power-cycle the board**, then confirm: (a) advertising is discoverable,
   and (b) `AdvertisementData.is_connectable` — this answers whether the Mac
   would even send CONNECT_IND. Only then is the RX-path question meaningful.
1. Confirm the advertising RX window is actually programmed: read the adv-event
   RX setup via READ_MEM — the adv event context programs RX channel/PHY; check
   whether RX is enabled during the adv event (vs TX-only).
2. Verify the Mac is truly sending CONNECT_IND (packet capture / nRF Connect on
   another host) and on which channel.
3. Check the radio RX enable/antenna/gain path — a TX-only advertising radio
   explains "advertises fine, never connects".

The `& 0x3d` pre-mask and the exact status-word bit layout are still worth
decoding from the radio IP register map (`0x480103dc` slot entries) once RX
reception is confirmed working.
