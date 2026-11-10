# BLE HIL connect status — findings & next steps (2026-08-16)

> **STATUS UPDATE (2026-08-17):** the controller-side investigation is CLOSED and
> POINTS AWAY from the CM4. `docs/CM4_ACL_RX_PRODUCER.md` locates the RX
> chain-record producer (`chain_data_enqueue @ 0x41f8c`) and proves it is
> structurally ungated: bit-9 (the 0x1106 drain trigger) is set in exactly one
> place in the binary, no host VSC/flag is read on the enqueue→drain→pump path,
> 0x1106 is not mask-gated, and 0xFC17 is verified NOT the ACL gate (third HCI
> table at 0x5c438; unused on the RX path). H1 (missing host enable) and H3
> (broken arm) are KILLED; H2's trigger is internal. The 2026-08-15 on-air MTU
> success (cbb592a) reconciles: the controller forwards inbound ACL with no arm
> command. **Step 2 of the old next-steps list is DONE; step 3 (send 0xFC17) is
> a no-go.**
>
> The remaining blocker was initially attributed to the Mac's bluetoothd (the
> ATT MTU exchange is stack-sent; the device-side `[ATT] acl-in` print
> apparently never fired — see `docs/MAC_BLE_TOOLING.md` §3 and
> `docs/MAC_BLE_HOST.md`).
>
> **CORRECTION (2026-08-17, live-verified): the P2 killer was the device's own
> CONN_STALE watchdog, not the Mac.** With the RTT pipeline fixed (a0f3dc0:
> TRIM ring + RdOff sync) the full mechanism is now captured: the Mac DOES send
> ATT every run (MTU 247 + 4 services; `[ATT] acl-in` fires on the device), yet
> `RECOVERY: CONN_STALE` fired at exactly T+20.000 s after the ATT exchange —
> because the MTU was the ONLY re-arm source (MINI_BLE_EVT_WRITE/READ were
> never emitted, recovery audit F1b), so every usable link was torn down ~20 s
> after its one-shot exchange; the Mac then reports CBErrorDomain Code=7 and
> the teardown LOOKS like a Mac/stack failure. Some earlier "no [ATT]"
> observations may also be casualties of the RTT silent-blackout. The fix:
> `on_link_healthy` DISARMS the stale killer (it exists only for half-open
> links), and gatt_mini now emits WRITE/READ activity (re-arm only for
> half-open links). Live-verified: link survived past 26 s with no CONN_STALE.
> Next: the full `make ble-hil-test` P2 exit (twice incl. pairing).

Status of the P2 HIL exit ("new LE link survives connect and GATT discovery,
twice incl. pairing"): **NOT GREEN — blocked on inbound-ACL delivery.** This
doc is the handoff so a future session can pick up cold. The two evidence
reports it synthesises are `docs/MINIBLE_CONNECT_AUDIT.md` (host + client
code audit, scout) and `docs/CM4_ACL_PATH_GHIDRA.md` (controller RE,
ghidra-evidence, addresses verified live).

## The observed failure

- `tools/arachnid.py gatt` (and `ble_probe.py`): scan finds the device,
  connect begins, then `BleakError('disconnected')` after ~20 s.
- bleak 3.0.2 semantics pin the point: `'disconnected'` is raised only from
  `didDisconnectPeripheral` — the LL link DID connect and was dropped while
  service discovery was pending (`didFailToConnect` would say otherwise).
- Device side during the attempt: `opens=1`, `conn=1`, HCI events flow
  (`evt` climbs, `err=0`), the vendor 0x29 Connection-Complete registers the
  link, but **no inbound ATT ever reaches the host** — the `[ATT] acl-in`
  debug print (added `21060ba`) never fires; no MTU, no `[L2CAP]`.
- The ~20 s client error is our OWN teardown: the CONN_STALE watchdog
  (`src/ble_recovery.c`, 20 s) fires on every link whose ATT exchange doesn't
  complete (nothing re-arms it: `MINI_BLE_EVT_WRITE/READ` are never emitted
  by the stack) and disconnects with reason 0x13. The watchdog is doing its
  job; the ATT exchange never starting is the disease.

## What is ruled out (audited clean)

- miniBLE host RX plumbing end-to-end: `radio_mini` forwards H4 verbatim
  (MODULE_RADIO callback), the vendor driver demuxes IPC types correctly
  (ACL = 0x02 ≤ RADIO_END), `hci_mini`'s ACL demux is correct, and
  `gatt_mini`'s first-response shapes fit the current table (F9).
- Connect-time param/PHY/DLE burst: OFF (`MINI_BLE_SHIFT_WORKAROUND=1`,
  Cordio parity), so it can't be the killer; the CID-5 conn-param responder
  is present but the central sends no request (never fires).
- No ack-owing LE-meta subevent is unhandled; the 0x29 guard/extraction is
  self-consistent.
- **On-air historical fact:** commit `cbb592a` (2026-08-15) recorded "ATT MTU
  exchange completes both ways, discovery answered with valid elements" on
  this exact transport; the remaining failure that day was called host-side
  ("CoreBluetooth stops after MTU"). Nothing transport-level changed since.
- macOS Bluetooth stack restart (`sudo pkill bluetoothd`) did NOT change the
  outcome — host-stack wedge is possible but no longer the leading theory.

## The controller RE result (CM4_ACL_PATH_GHIDRA.md, addresses live-verified)

- CM4→host funnel: `msg_pump_1100` → `req_handler_invoke` (vtable
  `0x3c111c`) → `h4tl_write @ 0x4e0cc` → `transport_write`. HCI events flow
  (TX half proven alive).
- **ACL exits as 0x1106 messages produced SOLELY by `queue_drain_to_msg @
  0x4204c` from the chain list `0x3c1738`** (record `+7==0x02` = ACL branch).
- **Data-path VSC 0xFC17 exists** (writes conn ctx `+0x10d` + a 14-byte path
  buffer) — dispatch table + cfg-byte reader unidentified; **miniBLE (and
  the vendor SDK drivers) send none of 0xFC13–0xFC17.**
- `conn_establish` (`0x25acc`, matches cbb592a's citation) fires the
  0x29/0x1103 flow but has **no per-handle ACL RX arm** — the arm lives in
  the unidentified chain-record producer (where LL RX ACL joins `0x3c1738`).
- Subevent numbering is vendor-specific: PHY notify rides event 0x1102 (not
  LE-meta 0x06), conn-param-update = vendor subevent 0x0c. Don't assume the
  standard map.
- Verdict: H1 (missing host enable) / H2 (controller waits for a trigger) /
  H3 (broken arm) not fully discriminated — the discriminating seam is the
  RX chain-record producer.

## Already landed in this session (keep)

- `7bba2a9` recovery tears down the half-open link before re-advertising
  (was: phantom slot left occupied).
- `44cc98a` CID-5 (LE conn-param request) responder + 0x05/0x06 subevent
  absorption; `fea5b87` merged the empty cases.
- `21060ba` HCI Disconnect Complete now parses plen-framed ([code][plen]
  [status][handle][reason]) — kills the phantom-slot bug; host test updated
  to the same framing; `[ATT] acl-in` observability print added.
- HIL/host legs run through the venv (pylink); GCC-parity CI compiler
  selection fixed; verbose timestamped boot capture via `make view` works.

## Next steps (ordered — pick up here)

1. **Second central control (30 s, discriminates the fork):** connect from
   iOS KINView (or any phone BLE tool) with the device RTT open + the
   `[ATT]` print in the image. Phone completes discovery ⇒ device forwards
   ACL ⇒ the failure collapses back to this Mac's BLE host (deeper than
   bluetoothd: pairing/keychain/bundle state) — pursue host-side. Phone
   stalls identically ⇒ controller-side ⇒ step 2.
2. **Continue the RE on the identified seam:** find where LL RX ACL payload
   enters chain `0x3c1738` (the 0x1106 producer) via xrefs to
   `queue_drain_to_msg`'s reader + `conn_establish`'s post-0x29 flow; decode
   the 0xFC17 cfg-byte reader + third HCI table. Deliverable: either the
   arm condition (→ the missing host enable, then send it in
   `radio_mini_init`/connect) or a controller defect at an address (→ the
   board/controller investigation, `docs/BLE_RADIO_RECOVERY.md` wedge tools).
3. **If 0xFC17 is the enable:** implement + verify — send the data-path VSC
   at connect (payload per the RE), re-run the §6 timing fingerprint
   (`[ATT]` appears ⇒ inbound path live), then the full
   `make ble-hil-test` twice incl. pairing for the P2 exit.
4. **Housekeeping when the gate finally passes:** record the P2-exit in
   `docs/BLE_MIGRATION.md` §P2, refresh `docs/STATUS.md`, and validate the
   0xFC13–0xFC17 gap claim against the real controller.

## Environment notes

- Device: EVB connected, flashed with the current miniBLE image (build
  `gcc-release-ble`), advertising as KIN Media. J-Link: make targets need
  `JLINK_ROOT=/Applications/SEGGER/JLink_V962`.
- macOS Bluetooth stack restart requires `sudo pkill bluetoothd` (wipe
  pairing state with `sudo defaults delete /Library/Preferences/com.apple.
  Bluetooth` if retrying the host-side theory).
