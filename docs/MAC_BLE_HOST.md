# MAC_BLE_HOST — how the Mac sends/receives BLE, and the best paths for the P2 HIL central

Status: 2026-08-16 (tooling implemented: `tools/ble_liveness.py` + bounded discovery in `ble_probe`/`ble_gatt_test`). Synthesised from three evidence tracks: the CM4 controller RE
(`docs/CM4_ACL_RX_PRODUCER.md` — controller exonerated), the Mac-side tooling audit
(`docs/MAC_BLE_TOOLING.md` — client code clean), and web research on the macOS
Bluetooth stack (sources below). This doc answers the one question that remains:
**how does the Mac actually communicate with our device, and what is the most
reliable way to do it?**

## 1. The stack — one sentence per layer

```
App (arachnid gatt / bleak / KINView / any GUI)
  └─ CoreBluetooth framework         apps see CBCentralManager/CBPeripheral objects only
       └─ bluetoothd daemon          ATT/GATT client logic, MTU negotiation, discovery ALL live here
            └─ IOBluetooth kext      Apple's transport; PCIe pipe (M1 + recent Intel) or USB
                 └─ controller       speaks STANDARD HCI commands behind the Apple transport
                      └─ 2.4 GHz radio
```

Evidence: [ARCaneNibble M1 controller RE](https://arcanenibble.github.io/reverse-engineering-the-apple-m1-bluetooth-interface.html)
(standard HCI inside an Apple-specific PCIe pipe; no standard HCI/UART exposure to
userspace); [Colemancda IOBluetooth hacking](https://colemancda.github.io/2018/03/25/Hacking-IOBluetooth)
+ [HCITool](https://github.com/colemancda/HCITool) (synchronous raw HCI commands
possible with no special permissions; **no** userspace access to async events or
ACL pipes); Apple forums threads [73871](https://developer.apple.com/forums/thread/73871)
/ [665058](https://developer.apple.com/forums/thread/665058) (MTU is negotiated by
the stack automatically).

## 2. The three hard facts that shape every option

1. **ATT/GATT is opaque and owned by bluetoothd.** The app issues
   `discoverServices`, but *when and whether* bluetoothd transmits the ATT PDUs
   (MTU exchange first, then Read By Group Type) is invisible to the app. macOS
   has no public "request MTU from central" API and no hook into discovery
   timing. `maximumWriteValueLengthForType:` only *reads* the negotiated value
   (bleak `client.py:176-186`).
2. **The MTU exchange is the canary.** The stack sends it unconditionally at
   connect. Our device-side `[ATT] acl-in` print never fired → the MTU exchange
   itself never reached the radio → **the stall is at or below bluetoothd**
   (`docs/MAC_BLE_TOOLING.md` §3). Not the app, not bleak, not our tools.
3. **You cannot observe or replace the Mac's radio from userspace.** No monitor
   mode, no HCI event/ACL reads, no second usable adapter (macOS pins
   CoreBluetooth to the built-in controller; third-party USB dongles are ignored).

Consequence: **CoreBluetooth-on-Mac is a single opaque path.** If bluetoothd
(shared by every Mac client) wedges per-connection, every tool on this Mac fails
identically — which is exactly the observed signature — and no amount of Mac-side
app work can see or fix it.

## 3. What is ruled out (this session's closure)

- CM4 controller: exonerated — the RX chain-record producer `chain_data_enqueue @
  0x41f8c` is structurally ungated (bit-9 drain trigger set in exactly one place
  in the binary; no host VSC/flag read on the path; 0x1106 not mask-gated; 0xFC17
  verified NOT the gate; Cordio-era SDK init sent no data-path VSC; cbb592a's
  on-air MTU-both-ways reconciled). H1/H3 dead.
- Device firmware: clean (audit F-series; no ATT-path defect).
- Our client code / bleak 3.0.2: clean; the unbounded discovery wait and missing
  liveness probes only *hide* the stall, they don't cause it.

## 4. The tool menu (ranked for our goals: close P2, then permanent HIL)

| # | Path | What it proves / gives | Limits | Cost |
|---|---|---|---|---|
| 1 | **`tools/ble_liveness.py` — 3-phase LL-only probe; `ble_probe`/`ble_gatt_test` bounded-discovery + liveness events** | Converts the silent hang into labelled evidence: pure-LL connect (no `discoverServices` until phase B) polls RSSI/MTU every ~1 s, triggers one discovery, then watches for the 20 s watchdog teardown and emits a verdict — "LL-alive-ATT-dead" (RSSI healthy, MTU stuck at 23, no services ⇒ stack-level ATT stall), "ATT-fine" (MTU climbed or services returned), "LINK-DROPPED" (RSSI fails / early drop ⇒ controller/radio) | Evidence, not fix | done |
| 2 | **nRF Connect for Desktop (same Mac)** | Second independent CoreBluetooth client: fails same ⇒ stack wedge confirmed; succeeds ⇒ our clients' bug | Still CoreBluetooth | free app |
| 3 | **nRF52840 dongle + Wireshark sniffer** | **On-air truth**: does the Mac transmit ANY packet after connect? The definitive "are we sending?" instrument | ~$25 hardware; Nordic sniffer firmware | 1 day |
| 4 | **HCITool-style raw HCI** | `HCI Reset` / read controller state — the deepest reset short of reboot | Sync-only, no async/ACL view; resetting under bluetoothd is risky | free, small build |
| 5 | **bluez + USB dongle on Linux (VM/Pi/box)** | Fully independent BLE host: scriptable, `btmon`/Wireshark visibility on BOTH directions, no bluetoothd in the path. **The permanent HIL central.** | Setup effort; a second machine/VM owns the radio | dongle ~$10-25 |
| 6 | CoreBluetooth (keep) | Product clients (KINView mirror, sync) | opaquely wedged | free |

## 5. Recommendation

**For the P2 gate: stop trusting one opaque Mac path.** Do 1 + 2 now (30 min,
no hardware): the liveness probe makes the next Mac run self-labelling, and the
nRF Connect run answers "our code vs the stack" in one click. If both say
stack: the Mac itself needs the deep reset (reboot — clears kext/controller
state that `pkill bluetoothd` doesn't) or a sniffer (3) to watch what actually
transmits.

**For the permanent test harness: path 5 (bluez + dongle).** It is the only
option with a *different* host stack, full packet visibility, and no dependency
on a wedgable daemon — the industry-standard automated BLE central, and the
correct long-term target for `make ble-hil-test`. The sniffer (3) is worth
buying once either way: it closes "are we sending?" for good and serves every
future bring-up.

## 6. Open items / debts

- The `mtu_size` canary is now read at connect time and every ~1 s during a
  `tools/ble_liveness.py` run (`maximumWriteValueLengthForType:` + 3,
  `client.py:176-186`), and both clients emit post-connect `mtu`/`rssi`
  liveness events — a 23-stuck MTU with healthy RSSI is the earliest
  app-visible sign of the exact stall under diagnosis.
- The wedge is now self-labelling: `tools/ble_liveness.py` (pure LL connect,
  one phase-B discovery trigger, 26 s observation window spanning the 20 s
  watchdog) emits a JSONL timeline and a verdict — "LL-alive-ATT-dead",
  "ATT-fine", or "LINK-DROPPED" — so the next failing Mac run names its own
  failure instead of hanging.
- `ble_probe`/`ble_gatt_test` no longer hang in bleak's unbounded discovery
  wait (`PeripheralDelegate.py:342-352`): connect() is bounded by the tool's
  own deadline and emits a labelled `no-ATT-response` event with the elapsed
  time.
- The Mac's per-device state store (bluetoothd's own, not
  `/Library/Preferences/com.apple.Bluetooth` — that file does not exist on this
  OS) was never reset; reboot is the honest experiment.
