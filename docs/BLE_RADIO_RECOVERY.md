# AP510DL BLE Radio Recovery — Invisible-Advertising Wedge

> **Date:** 2026-08-11 (continuation of the session documented in
> `BLE_BRINGUP_INVESTIGATION.md` §12)
> **Probe:** J-Link `1160003512`, board `AP510DLA-CBR`
> **Build:** `build/gcc-release/ap510dl_template.bin` (unified creative + BLE
> FreeRTOS image), controller BTDM v1.4.0 installed at `0x00594000`
>
> **Status: the device is advertising again.** The invisible-radio wedge is a
> *controller runtime state* — not a Mac cache problem, not a transport
> problem, and not a corrupted controller image. A clean `SYSRESETREQ`
> restores advertising, verified twice this session. The device currently
> advertises as **`KIN Media`** with the custom service UUID
> `19b10000-0000-537e-4f6c-d104768a1214` at RSSI ≈ −58 dBm and is discoverable
> from the host Mac.
>
> **2026-08-12 addendum — preventive recovery landed.** The host firmware now
> re-arms the controller itself on the CONN_DROP signature (see §6.1), and the
> desktop app auto-reconnects with backoff (see §6.2), so the wedge no longer
> needs a manual power cycle to clear. The RTT heartbeat and
> `ble_radio_health.py` report the new counters (`drop`, `streak`, `reset`).
>
> **2026-08-12 addendum 2 — the half-open connection (§6.3).** A third wedge
> form was found live: the peer disappears and the controller never reports it,
> so `s_connections` stays 1, advertising is never re-armed, and *neither*
> §6.1 watchdog can run — both are gated on the controller reporting link loss.
> A two-stage connection-stale watchdog (probe the peer, then reset) closes it,
> self-healing in ~30 s. New counter `stale`; new health-tool verdict
> `HALF_OPEN`.

---

## 1. Executive summary

The symptom that opened this session — host Mac reports a fully healthy BLE
bring-up (`[BLE-DIAG]` all green, `BLE advertising started as AP510DL-BLE`,
controller adv-enable byte `0x3c1552` = 1) while no BLE scanner can see the
device — is a **silent TX failure inside the CM4 controller's link layer**:

- The controller's LL *software* advertising machinery is fully armed:
  adv-enable latch = 1, adv slot state = 2 ("started"), the LL event node is
  allocated and sitting in the software timer queue with a live deadline.
- But the radio never emits: the host Mac (whose Bluetooth is demonstrably
  healthy — it sees 55+ surrounding devices) does not receive a single ADV
  packet.
- The failure is inside the controller between the LL event dispatch and the
  radio TX path. The `0x4801xxxx` radio-IP window that would show the TX
  descriptor is not reliably reachable via the mailbox READ_MEM channel on
  this boot (the documented §5 MPU/context limitation), so the exact faulting
  stage was not observed; the runtime fingerprint is documented in §5 below.

**Recovery (verified twice): a full `SYSRESETREQ`** — the same reset the flash
tool issues at the end of `start_application()` — restores the radio to
transmitting. Advertising comes back within seconds and persists through
failed connection attempts. A physical power-off (USB unplug, ≥5 s) is the
belt-and-braces version and should be used whenever a reset alone does not
restore the advertisement.

The wedge is **reproducible by debugger activity** (GDB halt + mailbox
READ_MEM cycles — the documented §12 hazard) and was observed once after an
abrupt connection termination; it is not a permanent fault, not a Mac-side
filter, and not a corrupt controller image (H4 unnecessary).

---

## 2. Verdicts on H1–H4

### H1 — macOS BLE cache / blacklist: ❌ DISPROVEN

The Mac's Bluetooth is healthy: `system_profiler` shows it ON, and a 20 s
active bleak scan saw **55 devices** including "Andreas's iPhone", multiple
Samsung TVs/soundbars, Hue lamps, etc. — all within normal RSSI ranges. The
AP510DL was **absent from that scan while the radio was silent**, and
**present (as `KIN Media`, service UUID `19b10000…`, RSSI −52) after the
recovery reset**.

CoreBluetooth does not blacklist scan results; a cached/failed device still
surfaces in discovery. The device's presence/absence in scan results tracks
the radio's actual TX state, not the Mac's cache. A second-host check
(nRF Connect / LightBlue on the iPhone) remains a worthwhile cross-check, but
the Mac-side evidence is conclusive: when the radio emits, the Mac sees it.

### H2 — RPMsg vring / IPC transport desync: ❌ DISPROVEN as the invisible-radio cause

- Transport config intact: `g_sIpcBackend.shm_addr = 0x20080100`,
  `shm_size = 0x3020`, `buffer_size = 704`.
- HCI flows **both ways** throughout: `hciEvtStats` (`0x200240e8` — note: the
  symbol **moved** from the previously recorded `0x200224e8`) showed
  **134 → 274 command-completes** across the session, including the HCI
  driver's 10 s watchdog heartbeat (`HciReadLocalVerInfoCmd`, ~1 per 10 s,
  `ENABLE_BLE_HEARTBEAT` in `hci_drv_510L_radio.c`). `leMeta` stayed 0 — the
  LL never produced connection/adv-report meta events, but that is a
  *controller* behavior, not a transport failure.
- The mailbox **READ_MEM reply channel** does degrade under repeated
  halt-drain cycles (the §12 hazard: replies go stale, then stop fresh), which
  can look like a transport problem. That is a probe artifact, not the radio
  cause: after a clean reset the channel works again.
- A desynced vring would stop commands from reaching the controller; it did
  not (adv-enable byte was set, cmd-completes flowed). Rejected.

### H3 — Controller advertising TX path wedged: ✅ CONFIRMED as the locus

This is where the wedge lives. Evidence in §4–§5. The LL believes it is
advertising; the radio does not transmit.

### H4 — Controller image needs re-install: ❌ NOT NEEDED

The installed image validates (type 3, v1.4.0, range `0x00594000–0x005fffff`)
and — decisively — a **plain `SYSRESETREQ` restores advertising**. A corrupt
image would not recover on reset. Re-installing the OTA is therefore not
indicated for this symptom. (The earlier manual OTA-install failure at the
reset-register write is a separate tooling issue; keep it in mind only if the
image itself is ever implicated.)

---

## 3. The recovery procedure (verified)

**When the device is invisible but the RTT log says `BLE advertising started`:**

1. **Try the software reset first** — `SYSRESETREQ` restarts both cores and
   the radio subsystem together:

   ```python
   import pylink
   from pylink.enums import JLinkInterfaces
   j = pylink.JLink(); j.open(1160003512)
   j.set_tif(JLinkInterfaces.SWD); j.connect("Cortex-M55", speed=8000)
   j.memory_write32(0xE000ED0C, [0x05FA0004])   # SCB AIRCR, VECTKEY | SYSRESETREQ
   j.close()
   ```

   Equivalently: `JLINK_ROOT=/Applications/SEGGER/JLink_V962 .venv/bin/python -u tools/ap510l_flash.py --serial 1160003512 build/gcc-release/ap510dl_template.bin` (the flash tool ends with the same SYSRESETREQ), or `tools/rtt_log.py` **without** `--no-reset` (note: that reset path was flaky in this session; the pylink one-liner above was reliable).

   Wait ~6–8 s for boot (bring-up is ~2 s slower due to
   `am_bsp_low_power_init()`'s 2 s delay), then scan:
   `BLE advertising started as AP510DL-BLE` in RTT and the device visible as
   **`KIN Media`** from the Mac.

2. **If a reset does not restore the advertisement**, do a **full physical
   power-off**: disconnect USB and the J-Link debug connection, wait ≥5 s,
   re-power. This drops every power domain including the radio subsystem and
   clears all SRAM (the debugger/on-board probe must not hold the target in a
   retained state). §12's hazard note said a power cycle was required for its
   wedge; this session's wedge cleared with SYSRESETREQ alone, but the
   physical power-off is the most thorough recovery.

3. **Do not keep probing with GDB halt + mailbox READ_MEM cycles while the
   device is healthy** — each probe cycle risks re-wedging the radio (§5 of
   `BLE_BRINGUP_INVESTIGATION.md` §12). Read-only J-Link memory reads of M55
   SRAM are safe; the mailbox READ_MEM channel is the risky one.

---

## 4. What "healthy" and "wedged" look like (live evidence)

### Host side (M55, direct J-Link reads — safe)

| State | Healthy | Wedged (invisible) |
|---|---|---|
| RTT | `[BLE-DIAG]` green, heartbeats print every 1 s | **identical** — the host cannot tell |
| `s_advertising` | 1 | 1 |
| `hciEvtStats@0x200240e8` cmdCmpl (byte 6) | incrementing (~1 per 10 s from the watchdog + boot commands) | incrementing |
| `leMeta` (byte 18) | 0 (no connections/adv reports) | 0 |

The M55 side is **identical** in both states. You cannot diagnose the wedge
from the host.

### Controller side (CM4, via mailbox READ_MEM — the risky channel)

| Address | Field | Healthy (this session, post-reset; inferred from LL arming) | Wedged (observed) |
|---|---|---|---|
| `0x3c1552` | adv-enable latch (`ll_global + 0x392`) | 1 | **1** |
| `0x3c128c` | adv slot 0 state (`slot0 + 0xcc`) | 2 (started) | **2** |
| `0x3c1574` | LL event table entry 0 | non-NULL | **non-NULL (`0x3c59dc`)** |
| `0x3c1754` | LL timer queue head | node linked | **node linked (next=prev=`0x3c59dc`)** |
| `0x3c59dc+4` | LL event deadline | advances | **advances slowly (~49 ms over 3 s — the LL timer ISR is running)** |
| `0x3c1244` | adv slot 0 ctx ptr (`slot0+0x84`) | non-NULL | **non-NULL (`0x3c4678`)** |
| `0x3c16e8` | per-set ctx table | NULL | **NULL — and this is NORMAL for legacy adv** |

Key decoding (from the v1.4.0 controller RE, live Ghidra project
`ap510l_cm4`):

- `le_set_adv_enable` (`0x21844`) sets the latch `0x3c1552 = 1`, then calls
  `ll_evt_program_setup` (`0x308fc`) which allocates the LL event node
  (stored in the table at `0x3c1574`), builds the radio event descriptor in
  the `0x48010000` window, schedules it via `ll_timer_schedule`
  (`0x424d0`, queue head `0x3c1754`), and sets slot state `0x3c128c = 2`.
- `le_set_adv_params` (`0x214ec`) — the *legacy* LE_SET_ADV_PARAMS handler —
  does **not** call `adv_set_create` (`0x3fe0c`). `adv_set_create` (which
  allocates the 0x134-byte per-set ctx and stores it in the `0x3c16e8`
  table) is only on the **extended-advertising** path. So a NULL `0x3c16e8`
  table is expected for this Cordio legacy-adv configuration — it is **not**
  the wedge.
- The wedge fingerprint is therefore: **all LL software state is armed, the
  timer ISR is alive, but the radio never transmits.** The failure sits
  between the event dispatch and the radio TX (TX descriptor build /
  radio-IP programming / RF path). The `0x4801xxxx` TX descriptor area
  (`0x48010484 + ch*0x30`) is not reliably readable via READ_MEM on this boot
  (a probe there faulted the CM4's IPC worker — the §5 MPU/context
  limitation), so the exact faulting stage was not captured this session.

---

## 5. Why a "healthy bring-up" can still be a silent radio

The host-side "advertising started" (ADV_STARTED, `s_advertising = 1`) only
means the controller **accepted** LE_SET_ADV_ENABLE and returned success. The
controller's LL then owns the radio entirely; the M55 has no visibility into
whether ADV packets are actually going on the air. When the LL's TX path
silently stops (wedge), the host keeps reporting "advertising started"
forever. This is the same gap documented in §12 of
`BLE_BRINGUP_INVESTIGATION.md` ("the host cannot tell").

The wedge is triggered by debugger probing (GDB halt + mailbox READ_MEM
cycles — reproduced at session start: the device was invisible and my earlier
probes degraded the READ_MEM channel further) and was observed once following
an abrupt connection termination (`DM_CONN_CLOSE_IND reason 0x13` followed by
a host-side advertising restart; the restarted advertisement was silent). It
does **not** recur on every connection attempt — two later timeout-style
connect attempts left advertising intact.

---

## 6. Remaining blockers (honest statement)

1. **Connectability is flaky.** Advertising works, but a host connection
   attempt mostly times out (20 s `TimeoutError`), and once completed
   (`Negotiated MTU 247` then `DM_CONN_CLOSE_IND reason 0x13` — the remote
   dropped it, consistent with the known macOS TCC issue for Python bleak,
   documented in `BLE_BRINGUP_INVESTIGATION.md` §0b). The §12 "CONNECT_IND
   never reaches the radio RX path" finding was measured on a wedged boot;
   on a healthy boot the link *can* complete. The connection path deserves its
   own investigation with a TCC-permitted client (e.g. python.org framework
   Python, or an iOS nRF Connect) rather than being conflated with the
   advertising wedge.
   **Update 2026-08-12 (§6.4):** the TCC-permitted client now exists
   (`tools/arachnid.py ble`), and with it the connection path reproduces on
   demand: LE encryption times out (`CBErrorDomain Code=15`), the CM4 controller
   stops answering IPC, and the device is left advertising-in-name-only. The
   tooling half of this blocker is closed; the controller fault is not.
2. **The wedge is re-triggerable by debugger probing.** Any future
   READ_MEM/mailbox investigation must budget for a SYSRESETREQ recovery at
   the end and must not interpret a degraded READ_MEM channel as a target
   failure.
3. **Advertising output power/RSSI is variable** (observed −52 to −99 dBm at
   ~1–2 m). Worth checking whether the controller's TX-power setting is being
   applied consistently; not investigated this session.

---

## 6.1 Preventive device-side recovery (CONN_DROP auto re-arm) — 2026-08-12

The wedge needs a power cycle because, when the radio dies silently, the host
*has no visibility into the radio* — the M55 state is byte-identical healthy vs
wedged. But the host **can** see the connection lifecycle, and the wedge was
observed right after an abrupt connection termination followed by an
advertising restart.

**Detector:** `src/ble_peripheral.c` now classifies every connection. A
connection that opens and closes **without ever negotiating MTU or enabling
CCC** is the CONN_DROP signature (the "connect drops mid-discovery" complaint).
Two of those in a row (`AP510_CONN_DROP_RESET_STREAK`), with the radio idle,
trigger a controller-level re-arm.

**Recovery:** `DmDevReset()` — an HCI Reset, not a power cycle. It
re-initialises the controller LL/radio and, via the ns-ble
`DM_RESET_CMPL_IND` handler, automatically restarts advertising with the same
service data (`ns_ble_generic_advSetup` → `AppAdvStart`). The M55 application
keeps running: no reboot, no USB re-enumeration, no audio/display glitch. This
is the same recovery class as the SYSRESETREQ the health tool issues, scoped
to the BLE controller.

**Second detector — advertising-verify watchdog.** The wedge is also triggered
by an abrupt teardown of a HEALTHY connection: the framework re-arms
advertising from `DM_CONN_CLOSE_IND`, but the controller answers the second
`LE_SET_ADV_ENABLE` with a non-success status (or silently), leaving the device
invisible while the framework believes it is advertising. The host-visible
signature is simply: after a DISCONNECTED, `ADV_STARTED(SUCCESS)` never
arrives. On every disconnect the host arms a 2 s timer; if it expires with
`s_advertising` still false, it issues the same `DmDevReset()` re-arm. This
covers the healthy-connection teardown case the CONN_DROP streak cannot see
(a healthy connection resets the streak by design). Both paths share the
`controller_resets` counter, so the heartbeat shows the total re-arms.

**Guard rails:**
- A healthy connection (MTU negotiated or CCC enabled) resets the streak, so
  normal connect/disconnect cycles never re-arm the radio.
- The re-arm only fires when `s_connections == 0` (radio fully idle), so a
  healthy multi-connection session is never torn down.
- The verify watchdog is cancelled by any CONNECTED or successful ADV_STARTED,
  so it never fires while advertising is legitimately off (connected) or back.
- Counters `s_conn_drops`, `s_conn_drop_streak`, `s_controller_resets` are
  exposed (`ap510_ble_conn_drops()` etc.), printed in `[BLE-DIAG]` and the
  once-per-second RTT heartbeat (`… ble conn N / drop N / streak N / reset N`),
  and readable by `ble_radio_health.py --elf …` if needed.

**Expected evidence:** repeated connect/disconnect cycles that used to wedge
now show a non-zero `reset` counter in the heartbeat, then a HEALTHY verdict
from `tools/ble_radio_health.py` across the whole cycle — no power cycle in
between.

## 6.2 App-side auto-reconnect (bridge restart with backoff) — 2026-08-12

The macOS side contributes to the flakiness too (fresh scanners suddenly see
nothing until `sudo pkill bluetoothd`; the known bleak TCC issue). The desktop
app now recovers from both:

- **Bridge detects link loss.** `tools/kdp_ble_bridge.py` no longer keeps a
  dead link alive: its diagnostic loop checks `client.is_connected` and closes
  the socket when the link is really gone, so the app sees `STATE
  socket-closed` instead of a stale "connected". The authority is
  `is_connected`, **not** a failing `get_rssi()` — macOS `readRSSI` is flaky on
  a perfectly healthy link, and treating a poll failure as link loss tore down
  working mirrors (the first version of this fix did exactly that).
- **Mirror auto-reconnects.** `desktop/kin_mirror.c` restarts the bridge
  process (fresh scan → connect → subscribe) on `STATE socket-closed` with
  backoff 1 s → 2 s → 4 s, then shows DISCONNECTED. A healthy link resets the
  backoff. The device-side §6.1 re-arm and the app-side retry compose: a
  wedged radio re-arms itself after two CONN_DROPs, and the next app retry
  connects to the freshly re-armed controller — no power cycle, no user
  action.

## 6.3 The half-open connection — the wedge form both watchdogs miss — 2026-08-12

**Observed live**, with `--elf build/gcc-debug/ap510dl_template`:

```
s_connections             = 1     <- device thinks a connection is STILL open
s_advertising             = 1
g_ns_ble_conn_open_count  = 1
g_ns_ble_conn_close_count = 0     <- DM_CONN_CLOSE_IND NEVER fired
```

User flow: connected, mirrored for a while, then "boom my KIN disconnected".
The macOS side dropped the link — but **the device never saw the close**. The
controller's link layer still believes the connection is up, so:

- No `DM_CONN_CLOSE_IND` → no `NS_BLE_EVENT_DISCONNECTED`.
- `s_connections` stays 1, so advertising is never re-armed (a connection
  legitimately supersedes advertising).
- `ble_radio_health.py` reports **WEDGED**: `host_adv=1` but nothing on air.
- Only a power cycle recovers it.

**Why §6.1's two watchdogs cannot catch this.** Both are ultimately gated on
the controller reporting link loss: the CONN_DROP re-arm only fires when
`s_connections` reaches 0, and the advertising-verify timer is *armed from*
`NS_BLE_EVENT_DISCONNECTED`. Neither event ever arrives. This is the wedge in
**connection-held** form — the controller LL stuck believing the link is alive
— as opposed to the silent-advertising form §6.1 addresses.

**Not a config bug.** `s_connection_config.supervisionTimeout = 600` (6 s) is
set, and `ns_ble_apply_connection_update_config()` copies the same value into
`ns_ble_default_UpdateCfg.supTimeout`, so no later connection-update path
widens or clears it (verified in `vendor/nsx-ambiq-sdk/.../ns_ble.c:299-311`).
The controller simply does not act on the timeout in this state. The host
therefore must not wait for the controller — it has to decide for itself.

### The connection-stale watchdog (`src/ble_peripheral.c`)

**The hard part is that silence is not evidence.** A mirror the user left open
and untouched sends nothing upward for minutes, and every host-visible liveness
signal available (MTU update, CCC change, connection update, uplink writes) is
negotiation- or interaction-driven. Downlink traffic proves nothing either:
KDP notifications are fire-and-forget, and Cordio raises
`ATTS_HANDLE_VALUE_CNF` for a notification the moment it hands the PDU to
L2CAP, not when the peer acknowledges it (`atts_ind.c`, `attsIndCback`). A
watchdog that reset on silence alone would tear down healthy idle mirrors —
which is why the naive "no traffic for N seconds → reset" design is wrong.

So silence is a **suspicion**, not a verdict, and the watchdog runs in two
stages:

| Stage | Trigger | Action |
|---|---|---|
| 1 | `AP510_CONN_STALE_MS` (20 s) with no liveness evidence | `DmConnUpdate()` — probe the peer |
| 2 | `AP510_CONN_PROBE_MS` (10 s) with no answer | `DmDevReset()` — half-open confirmed |

Stage 1 re-requests the connection parameters already in force. That starts an
LL connection-parameter procedure the peer **must** answer; accept *or* reject
both produce `DM_CONN_UPDATE_IND` → `NS_BLE_EVENT_CONN_UPDATED`, which proves
the link is real. It costs one LL control PDU, changes nothing about the link,
and never touches the application. A quiet-but-alive mirror therefore survives
indefinitely — it answers the probe, the countdown re-arms, and the only cost
is one LL PDU per 20 s of genuine idleness.

Stage 2 issues the same `DmDevReset()` controller re-arm the other two paths
use; the ns-ble `DM_RESET_CMPL_IND` handler restarts advertising, and the
client's reconnect backoff (§6.2) does the rest. Worst case from peer
disappearance to a visible device is **STALE + PROBE ≈ 30 s**, against "needs a
power cycle" before.

**Liveness signals that re-arm the countdown** (`conn_stale_note_activity()`):
`NS_BLE_EVENT_MTU_UPDATED`, `CCC_CHANGED`, `CONN_UPDATED`,
`DATA_LENGTH_UPDATED`, `PHY_UPDATED`, `SECURITY_UPDATED`, plus any write on
the command or uplink characteristic (so ENC_STATE, BTN_EVENT and
RESYNC_REQUEST all count). A write feeds the watchdog even when the message
itself is malformed and gets dropped — it arrived over the air, and that is all
liveness depends on.

**Choosing 20 s + 10 s.** The floor is set by not wanting a probe storm on a
long idle mirror; the ceiling by how long a user will stare at a device that
has silently vanished. 20 s of silence on a link the user is actively using
essentially never happens (the KDP mirror negotiates and the user interacts),
so in practice the probe only runs on genuinely idle links, where it is free.
10 s for the answer is many multiples of the 15–30 ms connection interval and
of the 6 s supervision timeout, so a merely slow peer is never mistaken for an
absent one.

**Guard rails:**
- The stale timer is armed only on `CONNECTED` and stopped when `s_connections`
  reaches 0 — it can never fire on an idle, advertising device.
- Stage 2 clears `s_connections` itself. `dmConnReset()` does synthesize a
  disconnect-complete per in-use CCB, so a reset that *completes* also produces
  a `DISCONNECTED` — but the premise here is a misbehaving controller, and if
  the reset never completes, a stuck `s_connections = 1` would disable every
  "radio idle" guard for the rest of the boot. The two are idempotent: the
  `DISCONNECTED` branch is guarded on `s_connections != 0` and becomes a no-op.
- Stage 2 then arms the advertising-verify timer, so a reset that does not
  bring advertising back is caught too.

### Advertising-verify is no longer one-shot

Related hole, closed in the same change: `adv_verify_timeout()` issued its
`DmDevReset()` and then armed nothing. If the reset's own advertising restart
also failed, no further check ever ran and the device stayed dark until a power
cycle — the exact outcome the watchdog exists to prevent. It now re-arms at
`AP510_ADV_VERIFY_RETRY_MS` (5 s) after a reset; a `CONNECTED` or a successful
`ADV_STARTED` cancels it as before, so a recovery that works stops the loop on
the very next event.

### Reading it from the host

`ap510_ble_conn_stale_resets()` counts the subset of `s_controller_resets`
caused by this path, so the half-open form is distinguishable from the
silent-advertising one. It appears in `[BLE-DIAG]`, in the once-per-second RTT
heartbeat (`… reset N (stale N)`), and in `tools/ble_radio_health.py`, which
now also reads `s_connections` and reports a new verdict:

```
HALF_OPEN   — invisible while the device still believes a connection is open
```

The health tool deliberately does **not** SYSRESETREQ a `HALF_OPEN` device even
under `--recover`: the device-side watchdog clears it within ~30 s, and a
host-side reset would destroy the evidence that it did. Watch `stale=` climb
instead.

---

## 6.4 The Mac-side probe — closing the "no TCC-permitted client" blocker — 2026-08-12

§6 blocker 1 asked for "its own investigation with a TCC-permitted client". This
is that client, and the reason one was so hard to get is worth writing down,
because every previous attempt misdiagnosed it as a permission the user had
forgotten to grant.

### It was never a permission

Every BLE tool in this repo — `ble_radio_health.py`, `kdp_ble_bridge.py`, a bare
`BleakScanner.discover()` — died identically when launched from an agent or
editor shell:

```
Process:   Python
Exception: EXC_CRASH (SIGABRT)
Namespace: TCC
Details:   This app has crashed because it attempted to access privacy-sensitive
           data without a usage description. The app's Info.plist must contain
           an NSBluetoothAlwaysUsageDescription key ...
```

Read the namespace: `TCC`, not a bleak error, not a CoreBluetooth error. macOS
resolves Bluetooth access against the **responsible process** — the nearest
ancestor app bundle — and when that bundle's `Info.plist` has no
`NSBluetoothAlwaysUsageDescription`, CoreBluetooth **aborts the process instead
of prompting**. There is nothing to allow: the app never appears in System
Settings → Privacy & Security → Bluetooth, because it never got as far as
asking. Time spent hunting for the right checkbox is time wasted.

Confirmed directly:

```
$ /usr/libexec/PlistBuddy -c "Print" ".../claude-code/2.1.222/claude.app/Contents/Info.plist"
    NSMicrophoneUsageDescription   = ...
    NSAppleEventsUsageDescription  = ...
    NSLocalNetworkUsageDescription = ...
    (no NSBluetoothAlwaysUsageDescription)
```

Patching that plist is not the fix either. The bundle is signed with a hardened
runtime and sealed resources, so an edit breaks the signature, and the next
update of the host app erases it regardless.

### The fix: change which bundle is responsible

`tools/ble_host.py` generates a small app bundle that *does* carry the usage
description, and starts it through LaunchServices (`open -n -a`). LaunchServices
makes launchd the parent, so the bundle becomes **its own responsible process**
and inherits nothing from the calling shell. CoreBluetooth then runs with a
valid TCC identity and macOS prompts once, normally, for "Arachnid BLE Probe".

The bundle is build output (`build/arachnid/`), regenerated whenever its
contents would differ, and never committed. Because `open` provides no stdout,
the probe writes newline-delimited JSON that the caller tails — which also means
every run leaves a log that outlives the process.

`ble_radio_health.py` now routes its scan and connect-check through this path
automatically (`ble_host.direct_bluetooth_would_abort()`), so the tool that
exists to diagnose the radio no longer dies before printing a line.

### What the probe measures

`tools/arachnid.py ble` — one connection, three questions, no J-Link required:

| Section | Question | Key numbers |
| --- | --- | --- |
| connection | found, connected, discovered? | scan/connect ms, ATT MTU, RSSI, characteristic properties |
| speed | do notifications arrive at the configured rate? | notifications/s vs the `AP510_KDP_NOTIFY_PERIOD_MS` ceiling, kB/s, gap median/p95/**max** |
| packets | is the wire intact? | complete/incomplete frames, CRC-16/ARC failures, seq gaps, wrap-aware stale runs, checkpoints |
| latency | command-to-pixel | `RESYNC_REQUEST` written → first `CHECKPOINT` chunk back |

The gap **maximum** matters more than the average. A stream averaging 200
chunks/s while stopping dead for 400 ms once a second is a stream the user calls
laggy, and only the gap distribution shows it; `stalled_fraction` reports the
share of wall-clock spent inside gaps ≥50 ms.

The packet audit deliberately runs the same state machine as
`desktop/kdp_v2_client.c`, so its counters are directly comparable with the
mirror's own. Agreement localises a fault to the air; disagreement means one of
the two implementations is wrong, which is a finding rather than a nuisance.

### The reproduction the probe found on its first day

The wedge is not intermittent. It is **the second connection**, every time:

| Run | Result |
| --- | --- |
| 1 (immediately after a reset) | `connect ok in 856 ms, MTU 247` — 25 s, 718 frames, `CLEAN`, zero loss |
| 2 (reconnect, no reset) | `connect FAILED: CBErrorDomain Code=15 "Failed to encrypt the connection, the connection has timed out unexpectedly."` |
| 3 | `scan NOT FOUND` — the device is gone until a SYSRESETREQ |

Run 1 in full, which is also the first on-air confirmation that the KDP v2
sequence fixes hold up on real hardware:

```
speed    SOURCE_LIMITED: 30.3/s of 250.0/s ceiling, 4.53 kB/s over 25.002 s
         gaps median 30.11 ms, p95 60.07 ms, worst 64.01 ms (stalled 0.0% of the time)
packets  CLEAN: 718 frames (8 checkpoints) from 758 chunks, 113246 B
         incomplete=0 crc=0 gaps=0 chunk_gaps=0 stale=0 (worst run 0) superseded=0
```

Device side over RTT during run 2's failure:

```
DM_CONN_CLOSE_IND, reason = 0x16
The peer device is unresponsive, opcode 0x05     <- CM4 stopped answering IPC
set_rftrim_req ui32Status = 0x02                 <- RF trim FAILED on re-init
CM4 Image Type:    0x03 (BTDM)                   <- radio core re-initialising
Radio core boots successfully and IPC is bound
The peer device is unresponsive, opcode 0x05     <- and again, in a loop
```

`reset=0` throughout: this is **not** `DmDevReset()` from any of our watchdogs.
The Ambiq layer is re-installing the radio core on its own, the re-init's
`set_rftrim_req` returns `0x02`, and the loop never converges.

### The chain

1. **Bond persistence is unreliable** (§7). The MRAM bond store is rewritten on
   every connection: generation went 46 → 55 across nine attempts in one
   session, one valid record for peer `F4:D4:88:89:18:9B` — this Mac's own
   Bluetooth controller address.
2. macOS therefore reconnects presenting an LTK the device no longer matches.
3. LE encryption start goes unanswered and times out — `CBErrorDomain Code=15`.
4. The failed encryption procedure **wedges the CM4 BTDM controller**: it stops
   answering IPC (`opcode 0x05`).
5. The M55 re-initialises the radio core; `set_rftrim_req` fails with `0x02`;
   the device is invisible until a full reset.

That is a complete explanation for "it connects once, then stalls, disconnects
and needs a power cycle". Steps 1 and 4 are both unfixed.

**Workaround for testing, and what it costs.** Removing the Mac's stored pairing
(System Settings → Bluetooth → KIN Media → Forget This Device) stops macOS
attempting encryption on connect, so step 2 never happens. Measured after
unpairing: three consecutive 10 s sessions with no reset between them, all
`CLEAN` — 283 frames each, zero incomplete/CRC/gap/stale/superseded.

But the downlink is only half the mirror. The uplink characteristic (…1004)
inherits the command characteristic's encryption policy, so on an unbonded link
it rejects every write:

```
latency  UPLINK REFUSED: BleakGATTProtocolError(15, 'GATT Protocol Error: Insufficient Encryption')
```

The screen mirrors perfectly and the encoder and buttons do nothing. Unpairing
is a diagnostic tool for isolating the downlink, not a configuration to ship or
to leave in place while using KIN Sync.

**And it is not a cure.** A fourth session after those three clean ones wedged
anyway, on a link with no bond and therefore no encryption step at all:
`Negotiated MTU 247`, then `The peer device is unresponsive, opcode 0x05` and
the same non-converging radio-core reboot loop. So the failed encryption in step
3 is *a* reliable trigger for the controller wedge, not its only one. The
underlying fault is in the CM4 BTDM controller's IPC responsiveness: the vendor
driver (`vendor/ambiq-sdk-5.2.0/devices/am_devices_510L_radio.c:1381`) simply
times out after 1000 ms waiting for a response the controller never sends.

## 6.5 The controller-liveness watchdog — why no event could ever work — 2026-08-13

§6.4 proposed clearing `s_advertising` when the controller resets. That was
implemented, and then measured, and the measurement showed the idea was only
half right — worth recording, because the reasoning generalises.

### Attempt 1: clear the flag on `NS_BLE_EVENT_RESET_COMPLETE` / `HW_ERROR`

Correct as far as it goes, and it does fire — a completed controller reset no
longer leaves a stale flag. But against the actual wedge it never ran, and the
device sat at `host_adv=1, conns=0, reset=0` exactly as before.

Reading Cordio explains why. `hciCmdTimeout()`
(`vendor/cordio/.../hci/ambiq/hci_cmd.c:183`) is the whole recovery path:

```c
void hciCmdTimeout(wsfMsgHdr_t *pMsg)
{
  HciDrvRadioShutdown();
  HciDrvRadioBoot(0);
  DmDevReset();
}
```

It raises **no** `HW_ERROR`. It reboots the radio core and issues a reset — and
when the CM4 is deaf, that reset is unanswered too, so ten seconds later the
same timeout fires and does it all again. That loop is the repeating

```
CM4 Image Type:    0x03 (BTDM)
Radio core boots successfully and IPC is bound
The peer device is unresponsive, opcode 0x05
set_rftrim_req ui32Status = 0x02
```

in the RTT log. `DM_RESET_CMPL_IND` never arrives, so
`NS_BLE_EVENT_RESET_COMPLETE` never arrives, so the handler never runs. The
10 s cadence comes from `HCI_CMD_TIMEOUT` (`hci_cmd.c:45`); the commands being
timed out are the driver's own idle heartbeat, `HciReadLocalVerInfoCmd()` every
10 s (`hci_drv_510L_radio.c` `BLE_HEARTBEAT`).

**The general point:** every watchdog in `ble_peripheral.c` before this one was
driven by an event the controller sends us. A controller that has stopped
talking cannot send the event announcing that it stopped talking. No arrangement
of event handlers can detect this, ever.

### Attempt 2: sample evidence only a live controller can produce

`hciEvtGetStats()->numCmdCmplEvt` increments when the controller answers a
command, and the driver's heartbeat guarantees commands keep being asked even
on a completely idle link. A counter that has not moved in 30 s (three
heartbeats) means the controller is not answering — regardless of what any flag
says, and with no cooperation required from it.

`hci_alive_timeout()` polls it every 10 s on a free-running timer — the only
timer in the file that is never cancelled, precisely because the condition it
detects would cancel it. On a stall it corrects `s_advertising`, arms the
advertising-verify path, and counts the wedge. Live:

```
[BLE] HCI-ALIVE: no command-complete for 30000 ms — controller unresponsive (adv flag was 1, conns=0)
[BLE] ADV-VERIFY: advertising did not restart after disconnect — re-arming controller (DmDevReset, attempt 1/6)
```

`adv flag was 1` is the bug being caught in the act.

### Bounded retries

The retry added in §6.3 had no limit, which is fine when resets converge and
useless when they cannot. Six consecutive failures (~30 s) is now the cap, after
which the device says

```
[BLE] ADV-VERIFY: N resets did not restore advertising — controller is unresponsive, power cycle required
```

and stops. A successful `ADV_STARTED` clears the counter, so it only ever counts
consecutive failures. Hammering `DmDevReset()` at a deaf CM4 does not recover
it; it just keeps restarting the radio bring-up underneath the vendor's own
identical loop.

### What this does and does not achieve

It does **not** repair the controller. Nothing on the M55 can, short of
SYSRESETREQ — deliberately left to the host tools rather than taken
automatically. What it achieves is that the device stops lying about its state.
The same physical fault that used to report

```
WEDGED | host_adv=1 diag_stage=0 conns=0 drop=0 streak=0 reset=0 stale=0
```

— advertising according to the host, invisible to every scanner, no watchdog
running, nothing in the log — now reports

```
NOT_ADVERTISING | host_adv=0 ... reset=2 stale=0 hciwedge=1
  -> the CM4 stopped answering HCI commands; no host-side reset recovers this
     form. Power cycle the device.
```

`ap510_ble_hci_wedges()` is the counter; it appears in `ble_radio_health.py` as
`hciwedge=`.

### The notify-period experiment — confirmed, 2026-08-13

§6.5 predicted that if the wedge is IPC TX pool exhaustion, lowering sustained
notify pressure should reduce it. Tested directly: three 90 s continuous
sessions per arm, identical apart from `AP510_KDP_NOTIFY_PERIOD_MS`, each from a
fresh SYSRESETREQ, driven by `tools/arachnid.py ble` with the device counters
read over J-Link before and after.

| Notify period | Wedged | `s_controller_resets` | Chunks delivered |
| --- | --- | --- | --- |
| **4 ms** | **3 / 3** | 10, 11, 10 | 741, 735, 731 |
| **10 ms** | **0 / 3** | 0, 0, 0 | 533, 504, 614 |

Unambiguous, and the 4 ms arm is remarkably repeatable — it dies after ~735
chunks every single time. "Wedged" here means the CM4 ceased answering IPC
entirely: `hciwedge` incremented, no `DmDevReset` recovered it, physical power
cycle required.

`AP510_KDP_NOTIFY_PERIOD_MS` is therefore back to **10 ms**. Trading a third of
the frame budget for a fault that needs the user to unplug the device is not a
trade worth making. The freeze this reintroduces is ~13%, not the original ~39%,
because `KDP_CHECKPOINT_INTERVAL` stays at 90.

Worth being precise about the mechanism, because it is not simply "more data".
The device renders at 30 Hz and a typical live frame is one chunk, so the
*delivered* rate is ~30 chunks/s in both arms — the notify timer is nowhere near
saturated either way. What changes is how often the timer fires and pokes the
transport: 250 times a second versus 100. So the pressure that matters appears
to be the poll/wakeup rate against the IPC layer, not payload throughput. That
fits the `-ENOBUFS`-with-no-retry path below better than a bandwidth story does.

**A second, independent fault remains.** Neither arm survives a long session
intact: a 20 s run at 10 ms is `CLEAN` with 0% stalled, but 45–90 s runs stall
for 7–12 s around the ~25 s mark and end `LOSSY` or with the connection dropped
(`BleakError('disconnected')`). Whatever happens at ~25 s is not the notify
period and is still unexplained. The most useful next measurement is an RTT
capture spanning one of those stalls on a still-connected link; both attempts
here lost the device before the stall.

### The correlated capture — 2026-08-13

Both logs on one clock at last: `ble_probe.py` now stamps every event with
epoch `wall` time and emits a `stall` event the moment the stream resumes after
a gap ≥1 s, and the RTT capture prefixes each device line with the same clock.
What it showed was not what §6.5 was looking for.

```
411.6  [INFO] BLE up; KDP mirror advertising
412.2  frame  660: kdp drop 0 / complete 0 / cp-drop  567, ble conn 0   <- DISCONNECTED
413.8  frame  690: kdp drop 0 / complete 0 / cp-drop  597, ble conn 0
414.8  ns_ble_generic_CccCback  /  webbleStopTimer
415.4  frame  720: kdp drop 0 / complete 0 / cp-drop  626, ble conn 1   <- connected
417.0  frame  750: kdp drop 0 / complete 0 / cp-drop  656, ble conn 1
...
423.4  Negotiated MTU 247                                              <- 8 s after connect
...
431.3  frame 1020: kdp drop 0 / complete 0 / cp-drop  925, ble conn 1
431.9  CM4 Image Type: 0x03 (BTDM)                                     <- controller re-init
433.2  Radio core boots successfully and IPC is bound
434.2  The peer device is unresponsive, opcode 0x05
434.2  set_rftrim_req ui32Status = 0x02
434.5  DM_CONN_CLOSE_IND, reason = 0x16
```

**`complete` is 0 for the entire 19-second connection**, while `cp-drop`
advances by exactly 30 per heartbeat — one per rendered frame, without a single
exception, for the whole capture. `kdp drop` stays 0 throughout.

> **Correction (same day).** The first reading of this capture — "the device
> completed no frame transmissions, so the stream was jammed and the controller
> death is downstream" — was wrong about the *connection*, and the log itself
> says so: `webbleStartTimer` appears **zero** times in the whole capture, and
> `webbleStopTimer` four times. ns_ble only starts the notify timer when a
> client writes the CCC to enable notifications, so this client never
> subscribed — its connect failed during discovery (`BleakError('disconnected')`
> at 18 s). With no subscriber there is nothing to drain the stream, so
> `complete 0` here is expected, not mysterious. Check `webbleStartTimer` before
> reading anything into `complete` on a capture like this.
>
> The finding that *did* survive is the one visible before the client arrived
> at all, below.

The jam predates the client entirely — `cp-drop` is already climbing at the
full frame rate at 412.2 with `ble conn 0`, before anything connected. Nothing
pumps `kdp_stream_next_chunk()` except the notify callback, so with no
subscriber the connect checkpoint sat in flight forever and `kdp_stream.c`
dutifully refused to let live frames supersede it — dropping every frame the
device drew, permanently, and with it every call to `history_record()`. **This
was a real bug and is now fixed** (`KDP_STREAM_DRAIN_STALL_FRAMES`, docs/KDP_V2.md
§3.9): a frame nobody is draining is a blockage, not an in-flight frame. On the
device, idle `cp-drop` went from climbing at 30/s to a flat `0`.

What that fix does *not* explain is why connecting a subscriber failed to drain
a checkpoint on the boots where one did subscribe, when the same firmware drains
it in seconds on a good boot — 100 chunks/s against a
~9 KiB checkpoint is a few seconds even at the 23-byte minimum MTU, and this had
eight of them before the MTU even moved.

Note also `Negotiated MTU 247` arriving **8 s** after the connection opened.
`kdp_stream_set_mtu()` re-initialises the transport, and `ble_peripheral.c`
calls it on both CONNECTED and MTU_UPDATED, so a late MTU update lands squarely
on top of a checkpoint that is mid-drain. Whether that is the jam or merely
adjacent to it is the next thing to establish.

So the ~25 s "stall" is very likely not a radio phenomenon at all: it is the
KDP transport entering a state where a checkpoint is permanently in flight and
`frames_completed` never advances. That is a device-side bug, it is visible in
one line of the existing heartbeat (`complete 0` with `cp-drop` climbing), and
it is worth checking before any more time goes into the controller.

**And 10 ms is a large reduction, not a cure.** Do not over-read the 0/3: it
holds for the tested workload, long continuous sessions from a fresh reset.
Under a different one — repeated short connect/disconnect cycles — a 10 ms
build was subsequently observed to wedge as well (`hciwedge=1`). The notify
period is a strong contributing factor and 4 ms is clearly unusable, but the
controller fault is still reachable at 10 ms and remains the real bug.

### Still open

The controller fault itself. From the CM4 image (`artifacts/radio/`,
RivieraWaves on Zephyr with OpenAMP `ipc_service`): `h4tl_write` →
`h4tl_buf_write` → `transport_write`, and `transport_buf_alloc` returns
`-ENOBUFS` after a **single** attempt unless the caller passed `K_FOREVER`.
`h4tl_write` then logs `rwip_h4tl_write err %d` and **drops the packet** — no
retry, no queue. A momentarily empty IPC TX pool therefore loses an HCI event
permanently, which is precisely what the M55 sees as "unresponsive". The
neighbouring strings `ipc_service_release_rx_buffer failed with ret %d`,
`h4tl_rx: ipc release failed %d` and `unexpected buffer held counter` point at
buffer-release accounting on the same pool. Unproven, but it is the mechanism
the binary supports, and it predicts that lowering sustained notify pressure
(`AP510_KDP_NOTIFY_PERIOD_MS`) reduces the wedge rate — a cheap experiment now
that `tools/arachnid.py ble` can measure both sides.

### Two instrumentation traps this exposed

1. **`s_advertising` is not evidence.** In the earlier half-open form the health
   tool read `host_adv=1` with nothing on air and `reset=0` — the flag was set
   and the radio was dead. Same lesson as §6.3: only a scan is authoritative,
   which is exactly what this probe adds.
2. **`s_ble_diag_stage` stays 0 on the bare-metal advertising path.** The
   `[BLE-DIAG]` report prints before advertising starts and nothing advances the
   stage afterwards, so `diag_stage=0` means "not instrumented", not "init
   failed". Do not read it as a fault.

### Fixed here: advertising never restarted after a clean disconnect

`ADV_STARTED` stops the advertising-verify timer and nothing restarted it, so
the watchdog only ever covered the window between `DISCONNECTED` and the
advertising restart. Once advertising came back and later stopped for any other
reason, `s_advertising` went false with nothing scheduled to notice, and the
device stayed dark. Measured live as `NOT_ADVERTISING | host_adv=0 conns=0
reset=0` after a clean, fully successful session.

`NS_BLE_EVENT_ADV_STOPPED` now arms the verify timer when no connection is open.
The guard matters: `adv_verify_timeout()` additionally requires
`s_connections == 0` before resetting, because advertising legitimately stops
when a connection supersedes it, and if `ADV_STOPPED` is delivered before
`CONNECTED` the watchdog would otherwise `DmDevReset()` a healthy link two
seconds in.

---

## 6.6 The "~25 second" death was our own watchdog — 2026-08-13

Every long session died at roughly the same point. It was blamed on the
controller, on the notify period, on the KDP transport. It was the
connection-stale watchdog from §6.3, and the constant names it:
`AP510_CONN_STALE_MS = 20000`.

The evidence, once probe and device logs shared a clock:

```
281.670  webbleStartTimer                     <- client enabled notifications
301.690  [BLE] CONN-STALE: no link activity for 20000 ms — probing peer
                                                 (DmConnUpdate connId=1)
301.742  webbleStopTimer                      <- the connection is gone
301.939  [INFO] BLE advertising started as KIN Media
```

Twenty seconds after the client subscribed, to the tick.

### Why it fired on a perfectly healthy link

§6.3 listed the liveness signals — MTU, CCC, connection update, uplink writes —
and every one of them is **inbound and interaction-driven**. A mirror that
connects, subscribes and then simply watches produces none of them. That is not
an edge case; it is the normal case, because KIN Sync only writes uplink when
the user turns the ring. So a 30 fps session with 2000 frames in flight looked
exactly like a dead peer, and the watchdog probed it with `DmConnUpdate` — which
on this controller ended the link.

§6.3 explicitly warned against this ("must not kill a legitimately
quiet-but-alive mirror") and then did it anyway, because the signals it chose
could not see downlink-only traffic.

### The fix: ask the controller, not the peer

HCI **Number Of Completed Packets** is reported when a data PDU has been
transmitted *and acknowledged by the peer's link layer*. A peer that has
vanished stops acknowledging, the controller's buffers fill, and the counter
stops. It is direct proof of the peer, and it arrives without the peer choosing
to send anything.

`conn_stale_timeout()` now checks it before probing (stage 0). Crucially it has
to be completed-packets, not "we sent notifications": notifications are
fire-and-forget, `ATTS_HANDLE_VALUE_CNF` fires when the PDU reaches L2CAP, and
the device streams into a void just as happily as into a client.

The same mistake was in the §6.5 controller-liveness watchdog, and the fix
surfaced it: command-completes only advance when the link is idle, because
Ambiq's benign heartbeat is restarted by RX activity. A healthy 80-second
session logged `HCI-ALIVE: no command-complete for 30000 ms ... (conns=1)` while
streaming perfectly. It now sums command-complete, command-status,
completed-packets and LE meta events — a controller producing any of them is not
deaf.

### Measured

| | before | after |
| --- | --- | --- |
| 20 s session | clean | clean |
| 80 s session | died at ~25 s | **CLEAN** — 2297 frames, 2422 chunks, 0 loss |
| 120 s session | never survived | **CLEAN** — 3449 frames, 3634 chunks, 0 loss, 0% stalled, no watchdog fired |

Both long runs: `incomplete=0 crc=0 gaps=0 chunk_gaps=0 stale=0 superseded=0`,
worst gap 91 ms, and a normal `DM_CONN_CLOSE_IND reason 0x13` (remote user
terminated) at the end — the client hanging up, not the device giving up.

### The lesson worth keeping

Three watchdogs in `ble_peripheral.c` have now been wrong in the same way: they
inferred a fault from the *absence* of a signal that a healthy system is not
obliged to produce. Advertising-verify trusted `s_advertising`, which a
controller reset invalidates silently. HCI-alive trusted command-completes,
which a busy link does not generate. Connection-stale trusted inbound ATT
traffic, which a watching mirror never sends.

The rule that came out of it: **a watchdog must key on evidence the healthy
system cannot avoid producing.** Completed-packets, `chunks_emitted`, event
counters — things that advance as a side effect of working. Silence is never
evidence.

### Still not fixed

The CM4 controller wedge. Reconnecting after a long session still fails
sometimes, and `ble_radio_health` reports `hciwedge=1` with `reset=0 stale=0` —
no watchdog involved, the controller has simply stopped answering, and only a
power cycle recovers it. `hci_watch` (scratchpad) caught the shape: after a
disconnect, `LE Set Adv Params (0x2006)` goes unanswered for the full 10 s
`HCI_CMD_TIMEOUT`, and the vendor RF-trim command `0xFC80` then times out too,
so the radio reboot never converges. That is §6.5's open item.

---

## 7. Secondary finding — bond persistence is broken in this build

Every boot this session logged:

```
[ERROR] bond persist failed: step=6 hal=0x4000c004 failures=1
[WARN] bond first-time persist attempt 1/3 failed (MRAM warm-up)
...
[WARN] bond first-time persist still failing; identity kept in RAM, will retry on the next persist
```

Live MRAM at slot A (`0x00590000`): magic `"APLB"` + header written, commit
word `0xc04d17ed` at `+0x1c` written, but **CRC at `+0x10..0x1c` left erased**
(`ff ff ff ff`). Slot B fully erased. The persist flow in `src/bond_store.c`
now individually reprograms the CRC word after the bulk pass (the §12 fix),
yet the CRC still does not land — `ap510_bond_slot_validate()` rejects the
slot every time, so **bonds never persist** (they survive only in RAM until
the next boot). The §12 "continue with RAM identity" fix keeps BLE alive, so
this does **not** block advertising, and the two slots are in application MRAM
well below the controller image — but it is a real regression worth a
dedicated investigation (why does `am_hal_mram_main_words_program` to
`dest+0x10` not land while the commit write to `dest+0x1c` does?).

---

## 8. Exact next probes (if the wedge investigation continues)

1. **Control read of a healthy TX path.** On a freshly-reset, advertising
   board, read the radio TX descriptor area `0x48010484` via READ_MEM
   *before* the channel degrades (single probe, `monitor go` + drain). If it
   returns programmed descriptors, compare against the wedged state to locate
   the exact failing stage. Do this with a SYSRESETREQ recovery budgeted.
2. **Connectability from a TCC-permitted client** (python.org framework
   Python, `NSBluetoothAlwaysUsageDescription` present, or iOS nRF Connect):
   determine whether the flaky connect is a Mac TCC artifact or a real
   controller issue.
3. **TX power / RSSI stability:** read the controller's TX power config
   (`vendor_set_tx_power_cfg` path) and compare against the `+4 dBm` host
   setting; check whether RSSI variance tracks advertising interval or is
   random.

---

## 9. Session log (evidence trail)

1. 20 s Mac scan → 55 devices, AP510DL absent (radio silent). Mac BLE healthy.
2. RTT capture → fresh boot, bring-up fully healthy, `BLE advertising
   started`, bond persist failing at step 6.
3. Verified `[BLE-DIAG]` hardcoded addresses all match this build's ELF
   (report is genuine). `hciEvtStats`/`g_sIpcRxQueue` addresses were stale.
4. `hciEvtStats@0x200240e8` → cmdCmpl 134→274, leMeta 0; watchdog heartbeat
   identified (`HciReadLocalVerInfoCmd`, 10 s timer).
5. Mailbox READ_MEM of CM4 LL state → the §4 table (latch 1, slot state 2,
   event node queued, deadline advancing, per-set table NULL = normal).
6. READ_MEM probes of `0x4801xxxx` faulted/desynced the reply channel
   (documented hazard); cmdCmpl froze; channel recovered after reset.
7. `SYSRESETREQ` → device visible as `KIN Media` @ −52/−54, stable across two
   scans. Connection attempt negotiated MTU 247 then dropped
   (`DM_CONN_CLOSE_IND 0x13`); host restarted advertising; device went
   invisible again (6 scans).
8. Second `SYSRESETREQ` → device visible again. Two timeout-style connect
   attempts left advertising intact (14–17 detections, RSSI −58 to −65).
9. Final state: **device advertising**, stable.
