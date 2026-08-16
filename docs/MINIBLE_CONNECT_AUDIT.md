# MINIBLE_CONNECT_AUDIT — why a fresh LE link dies right after connect

- Date: 2026-08-16 (repo HEAD `fea5b87`; BLE stack HEADs `7bba2a9`, `44cc98a`, `fea5b87`)
- Scope: read-only evidence audit, both codebases. No code changes.
- Symptom (from the dispatch + commit `44cc98a` message): the device advertises
  and the recovery loop self-heals, but two independent Bleak clients
  (`tools/ble_gatt_test.py`, `tools/ble_probe.py`) time out at
  `client.connect()` (~20 s) with `BleakError('disconnected')` — with no
  device-side trace: no HCI disconnect event, no `[L2CAP]` conn-param request
  (the CID-5 responder in `44cc98a` never logs), no HCI error. Earlier the same
  image class held probe links for minutes.

## Method

1. Read the full connect path in `ports/miniBLE/` (miniBLE.c, hci_mini.c,
   radio_mini.c, gatt_mini.c, conn_mini.c), `src/ble_mini_host.c`,
   `src/ble_recovery.c`, `src/ble_mini_kdp.c`, `src/app_runtime.c`
   (ble_task), and the two Python clients + `tools/ble_host.py`/
   `tools/arachnid.py`.
2. Verified the runtime framing against the Ambiq IPC driver
   (`vendor/ambiq-sdk-5.2.0/devices/am_devices_510L_radio.c`) — one H4 packet
   per RX callback (`ipc_rx_task` → `rxCb[RADIO](buf->data, buf->len)`,
   am_devices_510L_radio.c:541-543), packet type = first byte
   (`0x01` cmd / `0x02` ACL / `0x04` event / `0x05` ISO,
   am_devices_510L_radio.h:184-188).
3. Verified the host-side connect semantics against the pinned bleak 3.0.2
   (provisioned as `bleak==3.0.2`, tools/arachnid.py:681) — cloned tag
   `v3.0.2` of hbldh/bleak and read the CoreBluetooth backend.
4. `git log`/`git diff` of `ports/miniBLE` + `src/ble_mini_host.c` from the
   last known-good anchor (`da7c3be` P0 HIL PASS; `44b84c0` F-06/F-07).

---

## 1. Findings table

| # | Severity | Evidence (file:line, verbatim) | One-line implication |
|---|---|---|---|
| F1 | **HIGH** | `src/ble_recovery.h:56` `#define AP510_BLE_RECOVERY_CONN_STALE_MS 20000U`; armed on EVERY connect — `src/ble_recovery.c:114-118` `rec->conn_stale_deadline = arm(now_ms, AP510_BLE_RECOVERY_CONN_STALE_MS);` — and the tick returns REARM — `src/ble_recovery.c:171-176` `if (rec->connections > 0U && deadline_passed(now_ms, rec->conn_stale_deadline)) { ... return AP510_BLE_RECOVERY_REARM; }` | The device itself tears down any link whose ATT exchange does not complete within 20 s. |
| F1a | HIGH | Teardown action: `src/ble_mini_host.c:158-164` `if (s_recovery.connections > 0U) { (void)mini_ble_force_disconnect(); } (void)mini_ble_adv_start(BLE_MINI_HOST_ADV_INTERVAL_MS);`; `ports/miniBLE/miniBLE.c:853-861` `mini_ble_force_disconnect()` sends `hci_disconnect(s_conns[i].handle, 0x13U)` (Remote User Terminated) | The ~20 s client-side `BleakError('disconnected')` is exactly the fingerprint of this watchdog firing: the central sees an orderly remote terminate ~20 s after LL connect. |
| F1b | HIGH | The countdown is only ever re-armed by `on_connected` (20 s) and `on_link_healthy` — `src/ble_recovery.c:125-131`; `on_link_healthy` fires only from `MINI_BLE_EVT_MTU_UPDATED` / `MINI_BLE_EVT_CCC_CHANGED` — `src/ble_mini_host.c:227-229, 279-282`. `MINI_BLE_EVT_WRITE`/`MINI_BLE_EVT_READ` (which call `on_link_activity`) are **never raised by ports/miniBLE** — grep: only the switch labels exist at `src/ble_mini_host.c:221-222`; gatt_mini write/read handlers never emit them. | Any connect whose ATT MTU request does not reach the host ⇒ link is killed by the device at exactly 20 s. There is no traffic-based reprieve. |
| F2 | MEDIUM | `ports/miniBLE/miniBLE.c:500-507` `case HCI_EVT_DISCONNECT: { if (len < 5) break; uint16_t ch = evt[2] \| (evt[3] << 8); conn_remove(ch);` — reads status into the handle under standard HCI framing `[code][plen][status][handle u16][reason]`. Contradicts the with-plen framing the LE-meta case requires (`miniBLE.c:412-414` "HCI event framing is [code][plen][payload...]"). The host test pins a no-plen layout instead: `tests/test_miniBLE.c:1583-1585` `uint8_t disc[] = {0x05, 0x13, 0x2A, 0x00, 0x00};` | A real (plen-framed) Disconnect Complete is misparsed → `conn_remove` misses → the `s_conns` entry stays `in_use` forever → `mini_ble_connected()` stuck true, KDP drain + recovery conn count stuck, and every CONN_STALE re-arm re-disconnects the phantom. Exactly the state commit `7bba2a9` described: "conn=1 opens=1 drops=0 with reset=1 stale=1". |
| F3 | LOW (dormant) | `ports/miniBLE/miniBLE.c:426-434` — for standard subevents 0x01/0x0A: `conn_add(ch, evt[6], evt + 7); ... app_evt.peer_addr_type = evt[6]; memcpy(app_evt.peer_addr, evt + 7, ...)` — under the STANDARD layout `evt[6]` is role, addr_type is `evt[7]`, address `evt[8..13]`. The repo model is pinned by `tests/test_miniBLE.c:1484-1489` (`conn_evt[6] = 0x01; /* peer addr type */`). | If the controller ever emits a standard-layout 0x01/0x0A, the registered peer identity is shifted garbage. Reportedly the controller only emits vendor 0x29 (`miniBLE.c:443-445`), so dormant — but the two layouts are mutually exclusive and only 0x29 is hardware-verified. |
| F4 | LOW (cleared w/ caveat) | `ports/miniBLE/miniBLE.c:443-462` — 0x29 vendor Connection-Complete: guard `if (len < 21) break;`, `ch = evt[4] \| (evt[5] << 8)`, `conn_add(ch, evt[7], evt + 8)`. Comment layout `[sub 0x29][00][handle u16][01][addr_type][addr 6][reserved 6][.if addr_type bit1: u32+u16 @0x12/0x16][interval u16][latency u16][timeout u16][SCA][FF][u16]` = 28 payload bytes / 31-byte frame (plen 0x1C). | Guard + extraction are self-consistent and read only up to `evt[13]`, so 21 is a safe minimum for the fields extracted; offsets coincide with the standard layout for handle/addr_type/addr. Caveats: layout is comment-only evidence (no in-repo Ghidra extract — `ghidra/function_export.csv` is from `ap510l_cm4_ble_v1p3_raw.bin`), and `hci_mini.c:96-127` trusts the transport's delivered length and never validates the plen byte. |
| F5 | MEDIUM (not current killer) | `ports/miniBLE/miniBLE.c:319-360` CID-5 responder; `ports/miniBLE/miniBLE.h:14` `#define MINI_BLE_SHIFT_WORKAROUND 1`; `miniBLE.c:345-346` `(void)hci_le_conn_update(conn_handle, imin, imax, lat, to, 0x0000, 0xFFFF);` | Present but silent (`[L2CAP]` never logs ⇒ no CID-5 request arrived). When it does fire under the workaround it sends 0x2013 — the parameter-bearing command the CM4 dispatcher reportedly misreads 2 bytes early (conn_mini.c:7-12) — so the applied update could be garbage. Keep as a "when it fires" hazard, not the observed killer. |
| F6 | LOW (latent) | `ports/miniBLE/gatt_mini.c:70` `static uint8_t s_attr_pool[MAX_ATTRS][16];` vs `ports/miniBLE/miniBLE.c:783-785` Command …1002 with `value_alloc = 20`; copy path `gatt_mini.c:541-545` `uint16_t copy = val_len < def->value_alloc ? val_len : def->value_alloc; memcpy(vbuf, val, copy);` | A 20-byte write overruns the 16-byte slot into the next attribute's storage. Post-discovery only (command stage), so not the connect killer; tests pass because write and echo readback overrun symmetrically. |
| F7 | INFO | LE-meta subevent demux completeness (see §3). `ports/miniBLE/miniBLE.c:492-495` default → `smp_mini_handle_le_meta`/`mini_iso_handle_le_meta`; `miniBLE.c:619` `g_mini_ble_health.hci_evt_dropped++` counts only top-level defaults — LE-meta subevent drops are NOT counted. | No dropped subevent obliges a host ACK in the peripheral role (LTK 0x09 is handled), so no "controller waits for an ack" stall is currently armed. But `hci_evt_dropped` under-reports; the vendor numbering (0x05=DL-Change, 0x06=PHY-Update) is HIL-derived (commit `cbb592a`), not spec-pinned. |
| F8 | INFO (cleared) | `ports/miniBLE/conn_mini.c:14-17` `#if defined(MINI_BLE_SHIFT_WORKAROUND) (void)conn_handle; #else ... hci_le_conn_update(...); hci_le_set_phy(...); hci_le_set_data_length(...);` — workaround is defined in `miniBLE.h:14`. | The connect-time 0x2013/0x2032/0x2022 burst is OFF in the shipping image; the central's CONNECT_REQ parameters stand (Cordio parity). The "peripheral blasts param updates" theory is cleared for the current image. |
| F9 | INFO (cleared) | ATT first-response path: `ports/miniBLE/gatt_mini.c:187-207` MTU-REQ handler → `rsp[3] = {ATT_OP_MTU_RSP, ...}` via `send_att_pkt` (`gatt_mini.c:172-180`), single L2CAP wrap, cap 247. Discovery response sizes for the current table (KDP 11×18=200 in FIND_INFO; 1-service elem in READ_BY_GRP) fit the post-exchange MTU. | No malformed-reply / static-buffer bug that could make the central drop fast on the current table. |
| F10 | INFO | `git log --oneline 44b84c0..HEAD -- ports/miniBLE src/ble_mini_host.c` → `fea5b87`, `44cc98a`, `7bba2a9`, `c759e91`, `ecf6e5c`, `1fa63c7` (+ earlier `e1d90db`, `cbb592a`, `003f7bd`, `44b84c0`). Connect-relevant deltas since the last known-good hold: `7bba2a9` (force_disconnect on CONN_STALE re-arm — the only change that can ACTIVELY kill a fresh link) and `44cc98a`/`fea5b87` (CID-5 responder + 0x05/0x06 absorption — passive). `44cc98a`'s own message: "nothing connect-level changed in firmware since the P1 pass". | No firmware change alters the LL connect or the ATT exchange itself; the failure predates `44cc98a`. The device-side suspect list is dominated by the recovery watchdog (F1) + disconnect misparse (F2), not by a connect-path regression. |
| H1 | **FACT** | bleak 3.0.2 `bleak/backends/corebluetooth/client.py:85-90` — `disconnect_callback` sets `BleakError("disconnected")` on all pending delegate futures; wired from `centralManager_didDisconnectPeripheral_error_` (`CentralManagerDelegate.py:166-180`); `connect()` = `await manager.connect(...)` then `await self._get_services()` (`client.py:120-127`). | `BleakError('disconnected')` PROVES `didConnectPeripheral` fired (LL link established) and then `didDisconnectPeripheral` fired while `connect()` (service discovery) was still pending. `didFailToConnect` would raise a different string (`'failed to connect: ...'`, `CentralManagerDelegate.py:146-159`). The failure point is pinned to "after LL connect, before/during discovery". |
| H2 | FACT | Shared failure stack: same bundle identity (`tools/ble_host.py`, `com.kin.arachnid.ble`), same `bleak==3.0.2` provisioned identically (`tools/arachnid.py:681` `uv_command(script, "bleak==3.0.2")`), same scan-then-connect flow (`ble_gatt_test.py:110,130`; `ble_probe.py:420,453-456`), no `use_cached` anywhere, fresh scan per run. | Both clients failing IDENTICALLY points at the shared CoreBluetooth stack (bluetoothd) or the radio environment — not the Python code, not per-client state. |
| H3 | INFO | Connect timeouts passed: `ble_gatt_test.py:130` `timeout=operation_timeout` (15 s default, `ble_gatt_test.py:273-277`); `ble_probe.py:453` `timeout=max(15.0, scan_timeout)`. | With `'disconnected'` the drop happened before either timer — the timers are not the killer; the ~20 s figure is the scan budget (20 s) plus the drop, or the device's own 20 s watchdog (F1). Timing must be measured, not guessed (see §5). |
| H4 | INFO | Device identity rotates per boot: `ports/miniBLE/miniBLE.c:612-630` `0xFC81` vendor BD-address set with `bd_addr[5] ^= rnd[0]` — "LSB rotates per boot so each power-cycle presents a fresh identity to the peer (CoreBluetooth keys on the BD address...)". | Both tools scan fresh each run, so a stale per-address cache is unlikely to be the shared artifact — but a fresh identity every power cycle makes CoreBluetooth treat the device as brand-new each time (no bond restore path). Environmental. |
| H5 | INFO | macOS radio state: bluetoothd wedge / Bluetooth toggle / interference affects every client regardless of device. Matches "links held earlier today, then all clients fail" with no firmware delta. | Prime host-side suspect for the *onset*; the device's CONN_STALE watchdog (F1) then converts "ATT exchange stalls" into an orderly 20 s teardown that produces exactly the observed `'disconnected'`. |

## 2. Device-side blocking-candidate shortlist (ordered)

1. **CONN_STALE 20 s watchdog + `mini_ble_force_disconnect()` (F1/F1a/F1b)** —
   armed on every `MINI_BLE_EVT_CONNECTED`; re-armed only by an ATT MTU
   exchange or CCC write; `MINI_BLE_EVT_WRITE/READ` (the only traffic
   re-arms) are never emitted by the stack. A link whose ATT exchange stalls
   for any reason is actively terminated by the device at exactly 20 s with
   reason 0x13 — the client-side ~20 s `'disconnected'` fingerprint.
2. **HCI Disconnect Complete misparse (F2)** — `ch = evt[2] | (evt[3] << 8)`
   under standard plen framing yields `status | handle_lo<<8`; `conn_remove`
   misses, the phantom `s_conns` entry persists, and the recovery loop keeps
   tearing down / re-advertising a link the device believes is open. This is
   the "device never reports the close" state `7bba2a9` observed.
3. **CM4 controller binary (unversioned variable)** — the controller firmware
   (`artifacts/radio/cm4_btdm_v1p4p0_ota.bin`, `am_devices_510L_radio.c`) is
   flashed/loaded outside this repo's git. The 0x29 subevent layout and the
   subevent numbering are HIL-derived, comment-only evidence (F4/F7); a
   controller-state or image difference between the "held links" window and
   now is not visible to git.

## 3. LE-meta subevent demux completeness (0x00–0x0F, vendor numbering per miniBLE.c)

| Subevent | miniBLE.c handling | Notes |
|---|---|---|
| 0x00 | default → smp/iso hooks, dropped | no host ack owed |
| 0x01 / 0x0A | handled `miniBLE.c:421-439` (conn complete / enhanced) | extraction uses vendor-shifted offsets (F3); controller reportedly emits neither |
| 0x02 Advertising Report | default → dropped | peripheral role never scans; harmless |
| 0x03 Connection Update Complete | default → dropped | informational; central-role event, controller may send it to the peripheral after an LL update — no ack owed |
| 0x04 Remote Features Complete | default → dropped | informational |
| 0x05 (vendor Data Length Change) | absorbed no-op `miniBLE.c:467` | HIL-observed (cbb592a) |
| 0x06 (vendor PHY Update) | absorbed no-op `miniBLE.c:465-466` | if the vendor numbering is wrong and this is really a Remote Conn Param Request, the host would owe a 0x2020/0x2021 reply — see F7 caveat |
| 0x07, 0x08 | default → smp/iso hooks | 0x08 = SMP read-local-P256 path in the standard map; not wired |
| 0x09 (vendor LTK Request) | handled `miniBLE.c:469-487` (reply / neg-reply) | the only ack-owing subevent; handled |
| 0x0B–0x0F | default → smp (0x0E DHKey) / iso (0x1A-0x1C) hooks | 0x0E consumed by smp_mini.c:509-520; rest dropped |

No unhandled subevent that the controller expects a host ack for is currently
armed for the peripheral role. `hci_evt_dropped` (miniBLE.c:619) under-counts:
LE-meta subevent drops never increment it.

## 4. Host-side (mac) candidate shortlist

1. **bluetoothd / CoreBluetooth stack wedge (H1/H2/H5)** — every client on
   the Mac fails identically at the same stage (LL connect OK, drop while
   discovery pending), with no device-side trace and no firmware delta since
   links held. Restart the daemon / toggle Bluetooth as the control.
2. **Radio environment / coexistence (H5)** — another peripheral, RF noise,
   or Mac power state changing between "held" and "dies" windows; the device
   is provably still advertising (scans find it).
3. **Per-boot BD-address rotation (H4)** — each power cycle presents a fresh
   identity to CoreBluetooth; harmless for fresh scans but rules out any
   cached-bond/address behavior as a helper.

## 5. Cleared (verified, no defect found)

- **0x29 vendor Connection-Complete guard + field extraction** (F4): the
  `len < 21` minimum is safe for the fields read (handle, addr_type, addr;
  max index evt[13]); extraction matches the documented vendor layout
  `[sub 0x29][00][handle][01][addr_type][addr 6][reserved 6]…`.
- **ATT MTU request/response + discovery response shapes** (F9): correct PDU
  shapes, single L2CAP wrap, sizes fit MTU 247 for the current table.
- **Connect-time param/PHY/DLE burst** (F8): OFF under
  `MINI_BLE_SHIFT_WORKAROUND=1` — the peripheral keeps the CONNECT_REQ params.
- **Subevent ack obligations** (§3): none armed except LTK (handled).
- **Client-side state** (H2/H3): no `use_cached`, fresh scan per run, timeouts
  are not the killer, TCC would SIGABRT not raise `'disconnected'`.
- **CID-5 silence as the killer**: no `[L2CAP]` request ever arrives
  (commit `44cc98a` "Live finding: the central sends NO 0x12") — the responder
  is present but not exercised.

## 6. Sharpest next experiment (no sniffer needed)

**Primary — timing fingerprint + device counters in one run:**
run `make flash-ble` then, simultaneously, `tools/rtt_log.py --no-reset` on
the device and `tools/arachnid.py gatt` (or `ble_gatt_test.py --jsonl /tmp/g.jsonl`).
Read the connect event's `elapsed_ms` (the JSONL already timestamps every
stage, `tools/ble_host.py` Emitter) and the `[BLE-HEALTH]` deltas:

- `opens=0` → the 0x29 demux/registration is broken (device-side, contradicts
  cbb592a's on-air evidence) — inspect `[HCI]`/health counters.
- `opens=1`, no MTU_UPDATED, then `[BLE] RECOVERY: CONN_STALE` at ~20 s and
  `elapsed_ms ≈ 20.0` → the device's watchdog killed the link because the ATT
  MTU request never reached the host → inbound-ACL or ATT handling is dead
  (device-side). Next probe: does `g_mini_ble_health.hci_events` climb during
  the attempt, and does `[L2CAP]` ever print?
- `opens=1` AND `MTU_UPDATED` printed yet still `'disconnected'` → inbound ATT
  is fine; the killer is post-MTU (device responses or host stack) → run the
  host control below.
- `opens=1` and **no device-side lines at all** with `elapsed_ms ≪ 20` → the
  drop originated on the Mac → restart the stack
  (`sudo pkill -f bluetoothd` — macOS relaunches it) and retry.

**Secondary — second central control:** connect from iOS KINView or a phone
BLE tool while the device RTT is open. Phone holds the link ⇒ device is
healthy, Mac host is the wedge. Phone also dies right after connect ⇒
device/controller-level (watch `[BLE-HEALTH]` + RECOVERY lines).

**Tertiary — LL hold without GATT:** a minimal CoreBluetooth connect that
never calls `discoverServices` (or monkeypatch `BleakClient._get_services`
to no-op). Link holds ⇒ the ATT exchange is the failure surface; link dies at
~20 s with no ATT traffic ⇒ the device's CONN_STALE watchdog (F1) is confirmed
as the teardown agent.

**Worth running:** `ble_gatt_test --pair` (only informative once `connect()`
survives) and `ble_probe --mode scan --connect-check` (already the minimal
connect; same failure expected).

## 7. Bottom line

The client-side `BleakError('disconnected')` is hard evidence that the LL
link *did* connect and was then dropped while service discovery was pending
(H1). The device-side code contains one mechanism that actively drops exactly
such links on a fixed timer — the 20 s CONN_STALE watchdog (F1) — and one
parse bug (F2) that keeps the device believing a dead link is open, which is
what the recovery loop "self-heals" around. The onset of the failure has no
corresponding firmware delta (F10, H5), so the *trigger* is most plausibly
host-side (bluetoothd/radio environment); the *20 s orderly teardown* the
clients observe is most plausibly the device's own watchdog. The timing
fingerprint experiment in §6 discriminates the two in one run.
