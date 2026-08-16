#!/usr/bin/env python3
"""The P2 connect-wedge discriminator — LL-only CoreBluetooth liveness probe.

Why this exists
---------------
The P2 HIL blocker is a Mac bluetoothd ATT stall: CoreBluetooth completes the
LL link (didConnectPeripheral fires) but no ATT traffic is ever sent by the
stack — the device's `[ATT] acl-in` print never fires, and the device's 20 s
CONN_STALE watchdog then tears the link down as `BleakError('disconnected')`
(docs/BLE_HIL_CONNECT_STATUS.md, docs/MAC_BLE_TOOLING.md §3/§6). The leading
hypothesis is that bluetoothd connects at the LL level but never drives ATT,
and every previous run was a silent hang because nothing on the Mac sampled
the link while it was happening.

This tool makes the next Mac run self-labelling. It talks to CoreBluetooth
DIRECTLY through pyobjc — deliberately NOT bleak: BleakClient.connect() awaits
the LL connect and then unconditionally runs _get_services()/discoverServices
(bleak 3.0.2 client.py:139-142, client.py:234, PeripheralDelegate.py:342-352
bare await), and there is no LL-only connect API in 3.0.2. A connect-only
probe therefore has to drive CBCentralManager/CBPeripheral itself, using the
same delegate pattern as bleak's CentralManagerDelegate/PeripheralDelegate.

The timeline
------------
- scan:          find the device by advertised name (default "KIN Media")
- connect:       connectPeripheral with NO discoverServices — a pure LL connect
- Phase A (0..8 s):   poll readRSSI + the stack MTU
                 (maximumWriteValueLengthForType_ + 3) every ~1 s
- Phase B (~8 s):     trigger ONE discovery: discoverServices_(None) — the ATT
                 trigger; if the stack sends ATT lazily, services come back
- Phase C (8..26 s):  keep polling RSSI/MTU; watch for didDisconnectPeripheral
                 (device watchdog 0x13 at 20 s) and delegate errors

The verdict (labels)
--------------------
- "LL-alive-ATT-dead": RSSI healthy all along + MTU stayed at 23 (the stack
  never completed its ATT MTU exchange) + no services -> stack-level ATT stall
  confirmed.
- "ATT-fine": MTU climbed > 23 or services were discovered -> the wedge is
  downstream/elsewhere (the reason cites exactly what happened).
- "LINK-DROPPED": RSSI reads failed or the link dropped early with no ATT ->
  controller/radio problem.
- "no-connect": the LL link itself never completed (scan miss or connect
  failure) — nothing to label.

Every step is an NDJSON event (Emitter from ble_host, the same record shape
the other tools emit) so the run survives the TCC bundle and can be re-read
after the fact.

Run it like the other tools — through the generated bundle, because a raw
python process is SIGABRTed by TCC on macOS:

    python tools/ble_host.py  # (no; see below)
    .venv/bin/python - <<'EOF'
    import sys, pathlib
    sys.path.insert(0, "tools")
    import ble_host
    events, timed_out = ble_host.run_via_bundle(
        ["--name", "KIN Media", "--jsonl", "/tmp/liveness.jsonl"],
        python=str(pathlib.Path(".venv/bin/python").resolve()),
        script=str(pathlib.Path("tools/ble_liveness.py").resolve()),
        timeout=120.0,
    )
    EOF

or simply, for a one-shot labelled verdict on the terminal:

    .venv/bin/python tools/ble_liveness.py --jsonl /tmp/liveness.jsonl

(the --jsonl form is what the bundle's tail reads; without a bundle a plain
run prints the same records to stdout).
"""

import argparse
import asyncio
import sys
import time
import weakref

import ble_ids  # noqa: E402  (tools/ dir is sys.path[0] when run as a script)

# The device's CONN_STALE watchdog (src/ble_recovery.h:56) tears the link down
# 20 s after connect with no ATT activity. The observation window must span it,
# hence the 26 s total: 8 s pre-discovery + 5 s discovery window + 13 s tail.
PHASE_A_DEFAULT_MS = 8000
PHASE_B_DEFAULT_MS = 5000
PHASE_C_DEFAULT_MS = 13000
TOTAL_RUN_MS = PHASE_A_DEFAULT_MS + PHASE_B_DEFAULT_MS + PHASE_C_DEFAULT_MS

POLL_INTERVAL_S = 1.0
RSSI_READ_TIMEOUT_S = 2.0
DEFAULT_SCAN_TIMEOUT_S = 15.0

# The stack's MTU exchange never completed if this value never moves: 20-byte
# write payload + 3-byte ATT header is the pre-exchange floor.
MTU_DEFAULT = 23
WATCHDOG_S = 20.0
# A disconnect this far below the watchdog cannot be the device's orderly 20 s
# teardown — with no ATT evidence it points at the controller/radio instead.
EARLY_DISCONNECT_MARGIN_S = 5.0


def label_verdict(
    *,
    connected=True,
    mtu_samples=(),
    rssi_reads=0,
    rssi_failures=0,
    services_discovered=False,
    services=(),
    discovery_timed_out=False,
    discovery_error=None,
    disconnected=False,
    disconnect_t=None,
    watchdog_s=WATCHDOG_S,
):
    """Label a completed probe run from its collected evidence (pure, no BLE).

    Keyword arguments are exactly the evidence the runner records; tests drive
    this function directly with synthetic scenarios.

    Returns (label, reason) with one of the four labels documented in the
    module docstring. The reason cites the exact events behind the label.

    Evidence semantics:
      mtu_samples          every stack-MTU read (maximumWriteValueLength+3)
      rssi_reads/failures  readRSSI outcomes while the link was up
      services_discovered  the phase-B discoverServices callback returned
                           (even an empty table means ATT is flowing)
      services             the returned service UUID strings
      discovery_timed_out  discoverServices was triggered once and never
                           answered within the phase-B window
      discovery_error      discoverServices answered with an NSError (reported,
                           but not treated as ATT evidence on its own)
      disconnected         didDisconnectPeripheral fired before the run ended
      disconnect_t         seconds between LL connect and that teardown
    """
    mtu_max = max(mtu_samples) if mtu_samples else None

    if not connected:
        return "no-connect", "LL link never established; no liveness evidence collected"

    att_evidence = (mtu_max is not None and mtu_max > MTU_DEFAULT) or services_discovered
    if att_evidence:
        bits = []
        if mtu_max is not None and mtu_max > MTU_DEFAULT:
            bits.append(
                f"the stack's ATT MTU exchange completed: max mtu {mtu_max} "
                f"(>{MTU_DEFAULT}) across {len(mtu_samples)} samples"
            )
        if services_discovered:
            listed = ", ".join(str(s) for s in services[:8])
            more = f" (+{len(services) - 8} more)" if len(services) > 8 else ""
            bits.append(f"service discovery returned {len(services)} service(s): {listed}{more}")
        return "ATT-fine", "; ".join(bits)

    # No ATT evidence at all. Discriminate the two LL-side explanations.
    rssi_healthy = rssi_reads > 0 and rssi_failures < rssi_reads
    early_disconnect = (
        disconnected
        and disconnect_t is not None
        and disconnect_t < watchdog_s - EARLY_DISCONNECT_MARGIN_S
    )
    if not rssi_healthy or early_disconnect:
        bits = []
        if rssi_reads == 0 and rssi_failures == 0:
            bits.append("no RSSI liveness evidence (the link gave no LL-side readings)")
        elif not rssi_healthy:
            bits.append(f"RSSI reads failed ({rssi_reads} ok, {rssi_failures} failed)")
        if early_disconnect:
            bits.append(
                f"link dropped {disconnect_t:.1f}s after connect — before the "
                f"{watchdog_s:g}s device watchdog could have fired"
            )
        bits.append("with no ATT evidence (MTU never climbed, no services)")
        return "LINK-DROPPED", "; ".join(bits)

    # LL healthy the whole way and ATT never started — the wedge signature.
    bits = [
        f"RSSI healthy throughout ({rssi_reads} reads, {rssi_failures} failures)",
        f"MTU stayed at {MTU_DEFAULT} (max {mtu_max}) across {len(mtu_samples)} "
        "samples — the stack never completed its ATT MTU exchange",
        "no services discovered",
    ]
    if discovery_timed_out:
        bits.append("discovery was triggered once and never answered")
    if discovery_error:
        bits.append(f"discovery returned an error: {discovery_error}")
    if disconnected:
        bits.append(
            f"link torn down at {disconnect_t:.1f}s — the {watchdog_s:g}s "
            "device CONN_STALE watchdog signature"
        )
    else:
        bits.append("link still up at the end of the observation window")
    return "LL-alive-ATT-dead", "; ".join(bits)


class LivenessProbe:
    """One direct-CoreBluetooth connection with the three-phase observation.

    Deliberately not bleak (see module docstring): the connect is a pure LL
    connect — no discoverServices is issued until phase B, and the stack MTU
    is sampled the whole way so a bluetoothd that never drives ATT leaves a
    timestamped, labelled trace instead of a silent hang.
    """

    def __init__(self, emitter):
        self.emitter = emitter
        self.loop = asyncio.get_running_loop()

        self.central = None
        self.central_delegate = None
        self.peripheral = None
        self.peripheral_delegate = None

        self.state = None
        self.state_changed = asyncio.Event()
        self.candidates = {}

        self._connect_future = None
        self._rssi_future = None
        self._services_future = None

        self.connected = False
        self.connect_t = None  # monotonic at didConnectPeripheral
        self.disconnect_t = None  # seconds between connect and teardown
        self.disconnect_error = None

        # The evidence the verdict is drawn from.
        self.mtu_samples = []
        self.rssi_reads = 0
        self.rssi_failures = 0
        self.services = None  # None until the discovery callback fires
        self.services_error = None
        self.discovery_timed_out = False

    # -- thread hop ---------------------------------------------------------
    def post(self, callback, *args):
        """CoreBluetooth calls the delegate on its dispatch queue; hop back."""
        try:
            self.loop.call_soon_threadsafe(callback, *args)
        except RuntimeError:
            pass  # loop already closed while the radio thread finished up

    # -- CBCentralManagerDelegate callbacks (asyncio loop thread) -----------
    def on_state(self, state):
        self.state = state
        self.state_changed.set()

    def on_discover(self, peripheral, advertisement_data, rssi):
        uuid = str(peripheral.identifier().UUIDString())
        name = peripheral.name() or advertisement_data.get("kCBAdvDataLocalName")
        if name is not None:
            name = str(name)
        self.candidates[uuid] = {
            "peripheral": peripheral,
            "name": name,
            "rssi": int(rssi) if rssi is not None else None,
        }

    def on_connect(self, _central, _peripheral):
        self.connected = True
        self.connect_t = time.monotonic()
        if self._connect_future is not None and not self._connect_future.done():
            self._connect_future.set_result(True)

    def on_connect_failed(self, _central, _peripheral, error):
        if self._connect_future is not None and not self._connect_future.done():
            self._connect_future.set_exception(RuntimeError(f"failed to connect: {error}"))

    def on_disconnect(self, _central, _peripheral, error):
        self.connected = False
        if self.connect_t is not None:
            self.disconnect_t = time.monotonic() - self.connect_t
        self.disconnect_error = str(error) if error is not None else None
        # Unstick anything waiting on the dead link (mirrors bleak's
        # disconnect_callback, client.py:98-114).
        for future in (self._rssi_future, self._services_future):
            if future is not None and not future.done():
                future.set_exception(RuntimeError("disconnected"))

    # -- CBPeripheralDelegate callbacks (asyncio loop thread) ---------------
    def on_services(self, _peripheral, services, error):
        self.services_error = str(error) if error is not None else None
        if self._services_future is not None and not self._services_future.done():
            if error is not None:
                self._services_future.set_exception(
                    RuntimeError(f"discoverServices failed: {error}")
                )
            else:
                self._services_future.set_result(
                    [str(s.UUID().UUIDString()) for s in (services or [])]
                )

    def on_rssi(self, _peripheral, rssi, error):
        future = self._rssi_future
        self._rssi_future = None
        if future is None or future.done():
            return
        if error is not None:
            future.set_exception(RuntimeError(f"readRSSI failed: {error}"))
        else:
            future.set_result(int(rssi))

    # -- operations ---------------------------------------------------------
    async def start(self, ready_timeout=10.0):
        """Create the CBCentralManager and wait for PoweredOn (or raise)."""
        from CoreBluetooth import CBCentralManager
        from libdispatch import DISPATCH_QUEUE_SERIAL, dispatch_queue_create

        self.central_delegate, self.peripheral_delegate = _build_objc_delegates(self)
        queue = dispatch_queue_create(b"kin.ble-liveness", DISPATCH_QUEUE_SERIAL)
        self.central = CBCentralManager.alloc().initWithDelegate_queue_(
            self.central_delegate, queue
        )
        await asyncio.wait_for(self.state_changed.wait(), timeout=ready_timeout)

    async def scan_for(self, name, timeout):
        """Scan for the advertised name. Returns the candidate dict or None."""
        from CoreBluetooth import CBManagerStatePoweredOn

        if self.state != CBManagerStatePoweredOn:
            raise RuntimeError(f"Bluetooth not powered on (manager state {self.state})")
        self.central.scanForPeripheralsWithServices_options_(None, None)
        deadline = time.monotonic() + timeout
        try:
            while time.monotonic() < deadline:
                for candidate in self.candidates.values():
                    if candidate["name"] == name:
                        return candidate
                await asyncio.sleep(0.1)
            return None
        finally:
            self.central.stopScan()

    async def connect(self, candidate, timeout):
        """Pure LL connect — connectPeripheral and NOTHING else.

        The peripheral delegate is installed before connectPeripheral_ so no
        didConnectPeripheral can be missed (the same ordering the audit found
        sound in bleak, MAC_BLE_TOOLING.md §6). No discoverServices here: that
        is phase B's one and only ATT trigger.
        """
        self.peripheral = candidate["peripheral"]
        self.peripheral.setDelegate_(self.peripheral_delegate)
        future = self.loop.create_future()
        self._connect_future = future
        try:
            self.central.connectPeripheral_options_(self.peripheral, None)
            await asyncio.wait_for(future, timeout=timeout)
        finally:
            self._connect_future = None

    async def read_rssi(self):
        """One readRSSI round trip, bounded. Returns (rssi, error)."""
        if self.peripheral is None or not self.connected:
            return None, "not connected"
        future = self.loop.create_future()
        self._rssi_future = future
        try:
            self.peripheral.readRSSI()
            rssi = await asyncio.wait_for(future, timeout=RSSI_READ_TIMEOUT_S)
            return int(rssi), None
        except asyncio.TimeoutError:
            return None, f"no RSSI callback within {RSSI_READ_TIMEOUT_S:g}s"
        except Exception as error:  # noqa: BLE001  (any delegate error is evidence)
            return None, str(error)

    def read_mtu(self):
        """Synchronous stack-MTU read: maximumWriteValueLengthForType_ + 3."""
        if self.peripheral is None or not self.connected:
            return None
        try:
            from CoreBluetooth import CBCharacteristicWriteWithoutResponse

            return (
                self.peripheral.maximumWriteValueLengthForType_(
                    CBCharacteristicWriteWithoutResponse
                )
                + 3
            )
        except Exception:  # noqa: BLE001
            return None

    async def trigger_discovery(self, timeout):
        """The ONE ATT trigger: discoverServices_(None), bounded.

        Returns (services, error, timed_out). The callback firing at all — even
        with an error or an empty table — is ATT traffic and therefore decisive.
        """
        future = self.loop.create_future()
        self._services_future = future
        try:
            self.peripheral.discoverServices_(None)
            services = await asyncio.wait_for(future, timeout=timeout)
            return services, None, False
        except asyncio.TimeoutError:
            self.discovery_timed_out = True
            return None, None, True
        except Exception as error:  # noqa: BLE001
            return None, str(error), False
        finally:
            self._services_future = None


def _build_objc_delegates(probe):
    """The pyobjc delegate classes bridging CoreBluetooth to asyncio.

    Same pattern as bleak's CentralManagerDelegate.py / PeripheralDelegate.py,
    minus everything the liveness probe does not need. The ObjC methods run on
    CoreBluetooth's dispatch queue and hop to the asyncio loop via probe.post.
    """
    import objc
    from Foundation import NSObject

    CBCentralManagerDelegate = objc.protocolNamed("CBCentralManagerDelegate")
    CBPeripheralDelegate = objc.protocolNamed("CBPeripheralDelegate")

    class ObjcCentralDelegate(NSObject, protocols=[CBCentralManagerDelegate]):
        def initWithPyDelegate_(self, py_delegate):
            self = objc.super(ObjcCentralDelegate, self).init()
            if self is None:
                return None
            self.py_delegate = py_delegate
            return self

        def centralManagerDidUpdateState_(self, central):
            delegate = self.py_delegate()
            if delegate is None:
                return
            delegate.post(delegate.on_state, central.state())

        def centralManager_didDiscoverPeripheral_advertisementData_RSSI_(
            self, central, peripheral, advertisementData, RSSI
        ):
            delegate = self.py_delegate()
            if delegate is None:
                return
            delegate.post(delegate.on_discover, peripheral, advertisementData, RSSI)

        def centralManager_didConnectPeripheral_(self, central, peripheral):
            delegate = self.py_delegate()
            if delegate is None:
                return
            delegate.post(delegate.on_connect, central, peripheral)

        def centralManager_didFailToConnectPeripheral_error_(self, central, peripheral, error):
            delegate = self.py_delegate()
            if delegate is None:
                return
            delegate.post(delegate.on_connect_failed, central, peripheral, error)

        def centralManager_didDisconnectPeripheral_error_(self, central, peripheral, error):
            delegate = self.py_delegate()
            if delegate is None:
                return
            delegate.post(delegate.on_disconnect, central, peripheral, error)

    class ObjcPeripheralDelegate(NSObject, protocols=[CBPeripheralDelegate]):
        def initWithPyDelegate_(self, py_delegate):
            self = objc.super(ObjcPeripheralDelegate, self).init()
            if self is None:
                return None
            self.py_delegate = py_delegate
            return self

        def peripheral_didDiscoverServices_(self, peripheral, error):
            delegate = self.py_delegate()
            if delegate is None:
                return
            delegate.post(
                delegate.on_services,
                peripheral,
                peripheral.services() if error is None else None,
                error,
            )

        def peripheral_didReadRSSI_error_(self, peripheral, rssi, error):
            delegate = self.py_delegate()
            if delegate is None:
                return
            delegate.post(delegate.on_rssi, peripheral, rssi, error)

    central_delegate = ObjcCentralDelegate.alloc().initWithPyDelegate_(weakref.ref(probe))
    peripheral_delegate = ObjcPeripheralDelegate.alloc().initWithPyDelegate_(weakref.ref(probe))
    return central_delegate, peripheral_delegate


async def run_probe(
    emitter,
    name,
    scan_timeout,
    phase_a_ms,
    phase_b_ms,
    no_att_trigger=False,
    probe_cls=LivenessProbe,
):
    """Scan, pure-LL connect, three observation phases, labelled verdict."""
    from CoreBluetooth import CBManagerStatePoweredOn

    probe = probe_cls(emitter)
    emitter.emit(
        "start",
        name=name,
        scan_timeout=scan_timeout,
        phase_a_ms=phase_a_ms,
        phase_b_ms=phase_b_ms,
        watchdog_s=WATCHDOG_S,
    )

    try:
        await probe.start()
    except asyncio.TimeoutError:
        emitter.emit(
            "error",
            message="CBCentralManager never became ready (TCC prompt hang?)",
        )
        return 1
    if probe.state != CBManagerStatePoweredOn:
        emitter.emit(
            "error",
            message=f"Bluetooth not powered on (manager state {probe.state})",
        )
        return 1

    began = time.monotonic()
    candidate = await probe.scan_for(name, scan_timeout)
    scan_ms = (time.monotonic() - began) * 1000.0
    if candidate is None:
        emitter.emit(
            "scan",
            found=False,
            elapsed_ms=round(scan_ms, 1),
            hint=(
                f"no advertisement matching {name!r} within {scan_timeout:g}s; "
                "a device that is already connected does not advertise"
            ),
        )
        emitter.emit(
            "verdict",
            label="no-connect",
            reason="scan found nothing; there was no link to observe",
        )
        return 0
    emitter.emit(
        "scan",
        found=True,
        name=candidate["name"],
        address=str(candidate["peripheral"].identifier().UUIDString()),
        rssi=candidate["rssi"],
        elapsed_ms=round(scan_ms, 1),
    )

    began = time.monotonic()
    try:
        await probe.connect(candidate, timeout=max(15.0, scan_timeout))
    except asyncio.TimeoutError:
        emitter.emit(
            "connect",
            ok=False,
            elapsed_ms=round((time.monotonic() - began) * 1000.0, 1),
            error=f"LL connect (connectPeripheral) timed out after {max(15.0, scan_timeout):g}s",
        )
        emitter.emit(
            "verdict",
            label="no-connect",
            reason="the LL link itself never completed (connectPeripheral timed out)",
        )
        return 0
    except Exception as error:  # noqa: BLE001
        emitter.emit(
            "connect",
            ok=False,
            elapsed_ms=round((time.monotonic() - began) * 1000.0, 1),
            error=repr(error),
        )
        emitter.emit(
            "verdict",
            label="no-connect",
            reason=f"the LL link itself never completed: {error}",
        )
        return 0
    connect_ms = (time.monotonic() - began) * 1000.0
    emitter.emit(
        "connect",
        ok=True,
        elapsed_ms=round(connect_ms, 1),
        mtu=probe.read_mtu(),
    )

    # Phases are anchored to the moment the LL link completed, because that is
    # what the device's 20 s CONN_STALE watchdog counts from.
    t0 = probe.connect_t
    phase_a_end = t0 + phase_a_ms / 1000.0
    phase_b_end = t0 + (phase_a_ms + phase_b_ms) / 1000.0
    # Phase C runs out the TOTAL budget from connect (26 s default: beyond the
    # 20 s watchdog). Do NOT anchor it to phase_b_end: discovery completes
    # early, so the old formula ended every run ~13-15 s total — never
    # spanning the watchdog it exists to watch.
    phase_c_end = t0 + TOTAL_RUN_MS / 1000.0

    async def poll(phase):
        rssi, rssi_error = await probe.read_rssi()
        mtu = probe.read_mtu()
        if rssi is not None:
            probe.rssi_reads += 1
        elif probe.connected:  # failures after the teardown are not LL evidence
            probe.rssi_failures += 1
        if mtu is not None:
            probe.mtu_samples.append(mtu)
        fields = {
            "phase": phase,
            "since_connect": round(time.monotonic() - t0, 1),
            "rssi": rssi,
            "mtu": mtu,
        }
        if rssi_error is not None:
            fields["rssi_error"] = rssi_error
        emitter.emit("liveness", **fields)

    # Phase A — pure LL observation: RSSI + MTU every ~1 s, no ATT at all.
    while time.monotonic() < phase_a_end and probe.disconnect_t is None:
        await poll("A")
        await asyncio.sleep(min(POLL_INTERVAL_S, max(0.05, phase_a_end - time.monotonic())))

    # Phase B — the single ATT trigger, awaited with its own bounded window
    # while the RSSI/MTU polling continues alongside. With --no-att-trigger
    # the link is held pure-LL for the whole window: the device's own
    # half-open CONN_STALE watchdog (20 s) is the expected teardown — the
    # device-side soft-panic / recovery path is what we are observing.
    if not no_att_trigger:
        emitter.emit("discovery-trigger", wait_ms=phase_b_ms)
        discovery_task = asyncio.create_task(probe.trigger_discovery(phase_b_ms / 1000.0))
        while (
            not discovery_task.done()
            and time.monotonic() < phase_b_end
            and probe.disconnect_t is None
        ):
            await poll("B")
            await asyncio.sleep(min(POLL_INTERVAL_S, max(0.05, phase_b_end - time.monotonic())))
        services, services_error, timed_out = await discovery_task
        if timed_out:
            emitter.emit("discovery-timeout", waited_ms=phase_b_ms)
        elif services_error is not None:
            emitter.emit("discovery-error", error=services_error)
        else:
            probe.services = services
            emitter.emit("services", count=len(services), uuids=services)
    else:
        # (no ATT ever requested; the link is held pure-LL for the whole
        # window — the device's half-open CONN_STALE watchdog is the
        # expected teardown, exercising the BLE soft-panic capture path.)
        emitter.emit("discovery-skipped", reason="no-att-trigger")

    # Phase C — keep polling across the watchdog window (20 s teardown lands
    # here when the link is wedged) until the window ends or the link drops.
    while time.monotonic() < phase_c_end and probe.disconnect_t is None:
        await poll("C")
        await asyncio.sleep(min(POLL_INTERVAL_S, max(0.05, phase_c_end - time.monotonic())))

    if probe.disconnect_t is not None:
        emitter.emit(
            "disconnect",
            since_connect_s=round(probe.disconnect_t, 2),
            error=probe.disconnect_error,
        )

    evidence = {
        "connected": probe.connect_t is not None,
        "mtu_samples": list(probe.mtu_samples),
        "rssi_reads": probe.rssi_reads,
        "rssi_failures": probe.rssi_failures,
        "services_discovered": probe.services is not None,
        "services": list(probe.services or []),
        "discovery_timed_out": probe.discovery_timed_out,
        "discovery_error": probe.services_error,
        "disconnected": probe.disconnect_t is not None,
        "disconnect_t": probe.disconnect_t,
    }
    label, reason = label_verdict(**evidence)
    emitter.emit(
        "verdict",
        label=label,
        reason=reason,
        mtu_max=max(probe.mtu_samples) if probe.mtu_samples else None,
        rssi_reads=probe.rssi_reads,
        rssi_failures=probe.rssi_failures,
        services=len(probe.services or []),
        disconnect_t=round(probe.disconnect_t, 2) if probe.disconnect_t is not None else None,
    )

    if probe.connected and probe.peripheral is not None:
        try:
            probe.central.cancelPeripheralConnection_(probe.peripheral)
        except Exception:  # noqa: BLE001  the run's evidence is already on disk
            pass
    return 0


def main_parser():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--name",
        default=ble_ids.DEVICE_NAME,
        help="advertised device name to scan for (default: %(default)s)",
    )
    parser.add_argument("--scan-timeout", type=float, default=DEFAULT_SCAN_TIMEOUT_S)
    parser.add_argument(
        "--phase-a-ms",
        type=int,
        default=PHASE_A_DEFAULT_MS,
        help="pre-discovery RSSI/MTU polling window in ms (default: %(default)s)",
    )
    parser.add_argument(
        "--no-att-trigger",
        action="store_true",
        help="hold the LL link WITHOUT any ATT/discovery for the whole run "
        "(the device's half-open 20 s CONN_STALE watchdog is the expected "
        "teardown — exercises the BLE soft-panic capture path)",
    )
    parser.add_argument(
        "--phase-b-ms",
        type=int,
        default=PHASE_B_DEFAULT_MS,
        help="bounded wait for the single discoverServices trigger in ms (default: %(default)s)",
    )
    parser.add_argument(
        "--jsonl",
        default=None,
        help="write NDJSON events here (required when run inside the "
        "tools/ble_host.py bundle, which has no stdout)",
    )
    return parser


def main(argv=None):
    args = main_parser().parse_args(argv)

    # Emitter is the NDJSON record writer shared by every bundle tool; import
    # lazily so the module imports (and its pure logic can be unit-tested)
    # without touching the tools directory layout.
    from ble_host import Emitter  # noqa: E402

    emitter = Emitter(args.jsonl)
    code = 1
    try:
        code = asyncio.run(
            run_probe(
                emitter,
                args.name,
                args.scan_timeout,
                args.phase_a_ms,
                args.phase_b_ms,
                args.no_att_trigger,
            )
        )
    except Exception as error:  # a crash must still terminate the caller's tail
        emitter.emit("error", message=repr(error))
    finally:
        emitter.emit("done", rc=code)
    return code


if __name__ == "__main__":
    sys.exit(main())
