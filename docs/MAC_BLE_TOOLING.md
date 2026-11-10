# MAC_BLE_TOOLING — how the Mac-side BLE tools talk to the macOS Bluetooth stack

Status: 2026-08-16 (read-only audit; no code changed). Scope: every Mac BLE
client in this repo — `tools/arachnid.py gatt`, `tools/ble_gatt_test.py`,
`tools/ble_probe.py`, and the shared launcher `tools/ble_host.py` — down to
the CoreBluetooth layer. Companion to `docs/BLE_HIL_CONNECT_STATUS.md` and
`docs/MINIBLE_CONNECT_AUDIT.md`; this doc is the host/stack-side half and
answers the six questions of the P2 dispatch.

Bleak version pinned by the tooling is **3.0.2**, installed in the repo venv;
all bleak citations below are to the installed copy at
`.venv/lib/python3.12/site-packages/bleak/...` (provisioned by
`uv run --with bleak==3.0.2`, `tools/arachnid.py:681`).

---

## 1. Layer-by-layer path (arachnid gatt → radio)

| # | Layer | Code | file:line |
|---|---|---|---|
| 1 | CLI | `tools/arachnid.py gatt` → `cmd_gatt(args)` builds argv (`--name`, `--scan-timeout`, `--operation-timeout`, `--dump/--scan-only/--pair`) and commands `uv run --no-project --python … --with bleak==3.0.2 python tools/ble_gatt_test.py` | `tools/arachnid.py:645, 665-681` |
| 2 | TCC launcher | `ble_host.run_via_bundle()` → `ensure_bundle()` (writes `build/arachnid/Arachnid BLE Probe.app`, see §4) → `open -n -a <app> --args <cmd> --jsonl <log>` (LaunchServices; parent = launchd) | `tools/ble_host.py:335, 358` |
| 3 | Bundle shim | The bundle's executable is a constant `#!/bin/sh … exec "$@"` shim, so the Python process **is** the bundle's process (TCC responsible process) | `tools/ble_host.py:90-107` |
| 4 | Test script | `ble_gatt_test.exercise()`: `BleakScanner.find_device_by_name(name, timeout=scan_timeout)` (scan), then `async with BleakClient(device, pair=pair, timeout=operation_timeout)` | `tools/ble_gatt_test.py:103, 110, 130` |
| 5 | Bleak client | `BleakClient.__aenter__` → `connect()` → `self._backend.connect(self._pair_before_connect, **kwargs)` (CoreBluetooth backend) | `bleak/__init__.py:637-639, 651-660` |
| 6 | pyobjc delegate | `BleakClientCoreBluetooth.connect()`: builds `PeripheralDelegate` (`setDelegate_` on the CBPeripheral) → `manager.connect(...)` → `CBCentralManager.connectPeripheral_options_(peripheral, None)` | `bleak/backends/corebluetooth/client.py:88-142`; `PeripheralDelegate.py:292`; `CentralManagerDelegate.py:285-298` |
| 7 | CoreBluetooth / bluetoothd | The `CBCentralManager` (created at `CentralManagerDelegate.py:213-215` on a dedicated serial dispatch queue `"bleak.corebluetooth"`) drives LL connect through the macOS Bluetooth stack; `centralManager_didConnectPeripheral_` → `did_connect_peripheral` resolves the connect future | `CentralManagerDelegate.py:124-142, 364-368` |
| 8 | ATT discovery | `await self._get_services()` → `discover_services(None)` → `peripheral.discoverServices_(None)` → per-service `discoverCharacteristics_forService_(None, service)` → per-characteristic `discoverDescriptorsForCharacteristic_` | `client.py:142, 219-234`; `PeripheralDelegate.py:342-352, 354-364, 366-378` |
| 9 | Radio | bluetoothd serialises ATT PDUs into HCI ACL packets on the LL link. (The host-side doc `docs/BLE_TRANSPORT_HOST_SPEC.md` describes the device-internal CM55↔CM4 RPMsg hop that carries those HCI bytes once they arrive — not part of the Mac path.) | — |

`tools/arachnid.py ble` (`cmd_ble`, `tools/arachnid.py:805-832`) is the same
stack with `tools/ble_probe.py` as the payload (`run_via_bundle` at
`tools/arachnid.py:819`; `BleakClient` + `find_device_by_filter` at
`tools/ble_probe.py:420, 453`). The other Mac BLE tools
(`kdp_ble_bridge.py:225-251`, `kdp_live_capture.py:184-229`,
`ble_radio_health.py:194-243`) use the identical bleak CoreBluetooth path.

## 2. What EXACTLY the Mac side does at connect

- **No tool calls `discoverServices` itself.** Discovery is triggered
  implicitly by bleak: `BleakClient.connect()` awaits the LL connect and then
  unconditionally calls `await self._get_services()`
  (`client.py:139-142`). `_get_services` calls
  `self._delegate.discover_services(self._requested_services)`
  (`client.py:234`) → `peripheral.discoverServices_(services)`
  (`PeripheralDelegate.py:349`).
- **`discoverServices_(None)` — everything, no filter.** Neither tool passes
  the `services=` kwarg (`ble_gatt_test.py:130`, `ble_probe.py:453, 588`), so
  `_requested_services` is `None` (`client.py:76-81`) and bleak asks for all
  services, then all characteristics and descriptors of each
  (`PeripheralDelegate.py:361, 375`). The first app-issued ATT PDU is
  therefore **Read By Group Type (0x2800)**, not a narrowed query.
- **No explicit MTU exchange anywhere — genuinely absent.** There is no
  `setDesiredMTU`, `requestMtu`, or `setRequestedMTU` call in the repo tools
  or in bleak 3.0.2 (grep). The only MTU code is the read-only
  `mtu_size` property, which queries the stack's negotiated value:
  `peripheral.maximumWriteValueLengthForType_(CBCharacteristicWriteWithoutResponse) + 3`
  (`client.py:176-186`). It is used purely for reporting
  (`ble_gatt_test.py:139-140`, `ble_probe.py:468`,
  `kdp_ble_bridge.py:276`).
- **Connect options: `connectPeripheral_options_(peripheral, None)`** — no
  options dict, so no `CBConnectPeripheralOptionNotifyOnConnectionKey` and no
  other connection option (`CentralManagerDelegate.py:297`).
- **Writes/reads happen only after discovery completes**: `start_notify`
  (`ble_gatt_test.py:161`, `ble_probe.py:512`), DIS read
  (`ble_gatt_test.py:177`), Status read (`ble_gatt_test.py:187`), Command
  write+readback (`ble_gatt_test.py:201-202`), uplink write
  (`ble_probe.py:619`). Nothing is written or read immediately at
  `didConnectPeripheral`; the sequence is strictly LL connect → full GATT
  discovery → then I/O.
- **LL-connect timeout only**: the `timeout=` kwarg the tools pass bounds
  `manager.connect` (`CentralManagerDelegate.py:285-318`, `async_timeout` at
  `:298`). The service-discovery phase inside `connect()` is **unbounded**
  (`PeripheralDelegate.py:342-352` — bare `await future`).

## 3. Where ATT traffic originates (app, bleak, or bluetoothd)

Two distinct producers:

- **MTU exchange — bluetoothd/CoreBluetooth, automatic, not app-controlled.**
  On macOS/iOS the ATT MTU exchange is performed by the Bluetooth stack
  itself as part of connection setup; there is no public API for a central to
  request an MTU (unlike Android's `requestMtu`), and the app can only *read*
  the result via `maximumWriteValueLengthForType:`
  (`client.py:176-186`). Neither the tools nor bleak can trigger, delay, or
  suppress it. (Web-verified: Apple forums thread 73871 / 665058; btleplug
  issue #246.)
- **Service discovery — the app layer, via bleak.** The first ATT traffic the
  app controls is the Read By Group Type issued by bleak's `_get_services()`
  (`client.py:234` → `PeripheralDelegate.py:349`). The queueing order is:
  Python asyncio (bleak) → pyobjc CoreBluetooth framework (in the bundle's
  process, `CentralManagerDelegate.py:213-215`) → bluetoothd → HCI.
- **Consequence for the P2 blocker:** if the device-side `[ATT] acl-in`
  print never fires (`docs/BLE_HIL_CONNECT_STATUS.md:19-20`), then the MTU
  exchange — which the *stack* sends unconditionally on connect — also never
  reached the radio. That means the stall is at or below bluetoothd (or on
  the controller), **not** something the app can fix by calling a different
  CoreBluetooth API. The app-side contribution (discovery) comes later and
  never got a chance to matter. The device's 20 s CONN_STALE watchdog
  (`src/ble_recovery.h:56`, `src/ble_recovery.c:114-118, 171-176`) then
  produces the orderly `BleakError('disconnected')` the tools report
  (`client.py:98-114`; fingerprint documented in
  `docs/MINIBLE_CONNECT_AUDIT.md` F1/F1a/H1).

## 4. The TCC bundle

- **Generated, never committed.** `ensure_bundle()` (`tools/ble_host.py:196`)
  writes `build/arachnid/Arachnid BLE Probe.app` containing an Info.plist
  with `NSBluetoothAlwaysUsageDescription` and `LSBackgroundOnly: true`
  (`tools/ble_host.py:67-84`, bundle dir default `tools/ble_host.py:43-44`).
  Contents are rewritten only when they differ, to preserve TCC's per-path
  identity (`_write_if_changed`, `tools/ble_host.py:175-194`). Unit-pinned by
  `tests/test_arachnid.py:451-476`.
- **Unsigned, no entitlements, no sandbox.** There is no codesign step, no
  entitlements file, and no App Sandbox anywhere in the generation path
  (`tools/ble_host.py:67-134`). The only privacy-relevant plist key is
  `NSBluetoothAlwaysUsageDescription` (`tools/ble_host.py:84`); there is no
  `UIBackgroundModes` (no `bluetooth-central` background mode declared).
- **CoreBluetooth runs in-process, inside the bundle.** LaunchServices starts
  the app; the shim `exec`s the uv/python command (`tools/ble_host.py:90-107`),
  so pyobjc loads CoreBluetooth into the same process that TCC judges
  (`tools/ble_host.py:9-31` explains the "responsible process" rule and why
  the plist is the only fix that works).
- **Could a sandbox/permission suppress ATT after a successful connection?**
  Not via TCC — that gate fires once, at process start, as a SIGABRT when the
  usage string is missing (`tools/ble_host.py:12-25`), and the tools already
  route through the bundle (`tools/arachnid.py:688-703`). Not via App Sandbox
  (none applied). `wait_until_ready` raises clean errors for every
  non-PoweredOn state (`CentralManagerDelegate.py:220-262`) — those would
  surface as run failures, not as "connected then silent". So **no known
  permission in this bundle can suppress ATT between `didConnectPeripheral`
  and discovery**; if the stack is PoweredOn and the link completes, the
  remaining silent-drop surface is bluetoothd's ATT handling, not TCC/sandbox.
  (TCC *prompt* hangs are also distinguishable: they stall in
  `wait_until_ready` and end as a `run_via_bundle` timeout,
  `tools/arachnid.py:695-709`, never as `'disconnected'`.)
- **Output plumbing:** the bundle has no stdout, so probes emit NDJSON to a
  log file via `Emitter` (`tools/ble_host.py:302-333`) and the parent tails
  it (`tools/ble_host.py:358-375`).

## 5. What a fixed/robust client SHOULD do differently (per the code)

1. **Bound the discovery phase.** bleak 3.0.2 puts no timeout around
   `discoverServices`/`discoverCharacteristics` (`PeripheralDelegate.py:342-378`),
   so a bluetoothd that accepts the LL link but never forwards ATT leaves the
   tool hanging until the *device's* 20 s watchdog tears down
   (`docs/MINIBLE_CONNECT_AUDIT.md` F1). Wrap `connect()` + `_get_services()`
   in the tool's own deadline and emit a "no ATT response within N s" event
   (the Emitter already timestamps every stage, `tools/ble_host.py:302-333`).
2. **Use `mtu_size` as an ATT-liveness probe, not just a log field.** Read it
   immediately after connect (`client.py:176-186`): 23 (20+3) means the stack
   never completed the MTU exchange — the earliest app-visible sign of the
   exact stall under diagnosis. Currently only reported
   (`ble_probe.py:468`), never acted on.
3. **Keep one CBCentralManager across scan+connect.** Both tools already pass
   the scanned `BLEDevice`, whose `details` carry the scanner's manager
   (`client.py:58-74`; `scanner.py:164`). Avoid address-string connects,
   which allocate a second scanner/manager inside `connect()`
   (`client.py:92-100`).
4. **Consider `services={KDP_SERVICE_UUID}` on BleakClient** — narrows the
   discovery to a single filtered Read By Group Type (`client.py:76-81`)
   instead of `None` (`ble_gatt_test.py:130`). Smaller ATT surface; not a fix
   for a total-ATT stall.
5. **Keep `use_cached=False` semantics explicit.** Default is already False
   (`client.py:198-206`, `PeripheralDelegate.py:384-400`) and no tool passes
   it (grep); keep fresh reads so `didUpdateValue` is always a real ATT
   round-trip.
6. **Don't chase identifier caching.** bleak uses the CoreBluetooth UUID as
   the address (`scanner.py:164`) and never persists it; the device rotates
   its BD address every boot (`ports/miniBLE/miniBLE.c:612-630`, 0xFC81),
   so `retrievePeripheralsWithIdentifiers` would not help — fresh scans are
   correct.
7. **Add a post-connect RSSI probe.** `read_rssi` exists
   (`PeripheralDelegate.py:496-503`, `client.py:399-402`) but no tool calls it
   (grep). One RSSI read right after connect discriminates "LL alive, ATT
   dead" (RSSI succeeds, discovery stalls) from "controller dropped" — the
   exact fork in `docs/BLE_HIL_CONNECT_STATUS.md` §Next steps 1.
8. **Retry once on `'disconnected'`.** After the device's recovery teardown it
   re-advertises (`src/ble_mini_host.c:158-164`); a fresh scan+connect is
   cheap and is the natural next step instead of returning the error
   (`ble_probe.py:458-466`, `ble_gatt_test.py` failure path).
9. **Don't waste time on connect options.** `CBConnectPeripheralOptionNotifyOnConnectionKey`
   only controls background alerts (web-verified, Apple docs); there is no
   CoreBluetooth option that forces or accelerates ATT. `options=None`
   (`CentralManagerDelegate.py:297`) is not a defect.

## 6. Silent-failure places between didConnectPeripheral and ATT tx

- **Delegate wiring — verified sound.** The peripheral's delegate is set
  (`PeripheralDelegate.py:292`) before `connectPeripheral_` is called
  (`client.py:95-99` → `CentralManagerDelegate.py:297`), so no
  `didConnectPeripheral` can be missed.
- **`discoverServices` IS always called** (`client.py:142`), so the
  "peripheral.discoverServices never called" class of bug does not apply to
  bleak 3.0.2 — *but* the discovery future has **no timeout**
  (`PeripheralDelegate.py:342-352`), which is the true silent window: a stack
  that completes the LL link and then drops the ATT request produces **no
  callback and no error** on the Mac. The run only ends when the device's
  20 s watchdog disconnects (`client.py:98-114` raising
  `BleakError("disconnected")`), which is exactly the observed fingerprint
  (`docs/BLE_HIL_CONNECT_STATUS.md:19-20`; `docs/MINIBLE_CONNECT_AUDIT.md` H1).
- **No post-connect liveness anywhere.** Neither tool reads RSSI or checks
  MTU before/at discovery (grep: no `read_rssi`/`get_rssi` call in
  `tools/ble_gatt_test.py`/`tools/ble_probe.py`), so nothing on the Mac can
  detect the stall — it waits passively for the teardown.
- **`connectPeripheral_options_` passes `None`** (`CentralManagerDelegate.py:297`):
  harmless for ATT (option key is background-alert-only), noted for
  completeness.
- **Dual central managers per run.** The scanner allocates its own
  `CBCentralManager` (`scanner.py:92`, `CentralManagerDelegate.py:213-215`);
  a second one is only created for address-string connects (`client.py:92-100`),
  which these tools do not use. Not implicated, but any future "connect by
  address" helper inherits a second manager for free.
- **PoweredOn-but-wedged bluetoothd passes every check.** `wait_until_ready`
  only validates manager state (`CentralManagerDelegate.py:220-262`); a
  PoweredOn daemon that silently drops ATT is indistinguishable to the app
  from a healthy one until the watchdog teardown. This is the leading
  host-side hypothesis (`docs/MINIBLE_CONNECT_AUDIT.md` H5), and the
  `sudo pkill bluetoothd` control from `docs/BLE_HIL_CONNECT_STATUS.md`
  (environment notes) remains the cheapest discriminator.
- **MTU value as a canary.** `mtu_size` before discovery would read 23 if the
  stack's own MTU exchange never completed (`client.py:176-186`); currently
  it is logged after `connect()` returns (`ble_probe.py:468`) but a stack
  that never negotiates MTU is precisely the failure mode under diagnosis, so
  this value is the one app-visible number that would have shown the stall
  immediately.

## Bottom line

The Mac-side path is clean by construction: arachnid → TCC bundle →
ble_gatt_test/ble_probe → bleak 3.0.2 → pyobjc CoreBluetooth → bluetoothd →
HCI, with no explicit MTU call (the stack owns MTU), an unconditional
unfiltered `discoverServices_(None)` issued by bleak's `connect()`
(`client.py:142, 234`), and no post-connect liveness probe. The observed
failure — LL up, zero device-side ATT, ~20 s `'disconnected'` — is therefore
not attributable to anything the tools do or omit at the API level; the
app-visible evidence points to the ATT transaction never leaving bluetoothd
(or never being deliverable to the controller), with the device's 20 s
CONN_STALE watchdog doing the teardown. The one code-level weakness a fixed
client can address is the **unbounded discovery wait** (§5.1) and the missing
**MTU/RSSI liveness reads** (§5.2, §5.7), which would convert this silent
hang into an immediate, labelled diagnosis.
