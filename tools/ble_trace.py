#!/usr/bin/env python3
"""Verbose Mac-side BLE trace — every LivenessProbe callback logged + timed.

Subclasses ble_liveness.LivenessProbe (the proven raw-pyobjc CoreBluetooth
probe) and logs every delegate callback with a monotonic timestamp, so the
exact failure point of the P2 no-ATT wedge is visible: cb-state, cb-discover
(+rssi), connect/fail(+error)/disconnect(+error), p-services(+error),
p-rssi, plus the run's mtu polls. Correlate with the device's unfiltered
RTT (tools/rtt_log.py --no-reset): device [ATT] acl-in absent while
discoverServices was issued => ATT died between CoreBluetooth and the
radio (bluetoothd/controller), i.e. Mac-side.

Usage:
  tools/ble_trace.py [--name KIN Media] [--jsonl /tmp/bt.jsonl]
"""

import argparse
import json
import sys
import time

from ble_liveness import LivenessProbe, run_probe  # noqa: E402


class TraceEmitter:
    """NDJSON + stdout emitter that timestamps with a shared t0."""

    def __init__(self, path, t0):
        self.file = open(path, "w", buffering=1)
        self.t0 = t0

    def emit(self, event, **fields):
        row = {"t": round(time.monotonic() - self.t0, 3), "event": event}
        row.update(fields)
        print(json.dumps(row), flush=True)
        self.file.write(json.dumps(row) + "\n")

    def close(self):
        self.file.close()


class TraceProbe(LivenessProbe):
    """LivenessProbe with every delegate callback logged."""

    def __init__(self, emitter):
        super().__init__(emitter)
        self._trace = emitter

    def on_state(self, state):
        self._trace.emit("cb-state", state=state)
        super().on_state(state)

    def on_discover(self, peripheral, advertisement_data, rssi):
        nm = peripheral.name() or advertisement_data.get("kCBAdvDataLocalName")
        self._trace.emit(
            "cb-discover",
            name=str(nm or ""),
            uuid=str(peripheral.identifier().UUIDString()),
            rssi=int(rssi) if rssi is not None else None,
        )
        super().on_discover(peripheral, advertisement_data, rssi)

    def on_connect(self, central, peripheral):
        self._trace.emit("cb-did-connect", uuid=str(peripheral.identifier().UUIDString()))
        super().on_connect(central, peripheral)

    def on_connect_failed(self, central, peripheral, error):
        self._trace.emit(
            "cb-did-fail-connect", uuid=str(peripheral.identifier().UUIDString()), error=str(error)
        )
        super().on_connect_failed(central, peripheral, error)

    def on_disconnect(self, central, peripheral, error):
        self._trace.emit("cb-did-disconnect", error=str(error))
        super().on_disconnect(central, peripheral, error)

    def on_services(self, peripheral, services, error):
        svcs = [str(s.UUID().UUIDString()) for s in (services or [])]
        self._trace.emit(
            "p-did-discover-services",
            count=len(svcs),
            uuids=svcs[:8],
            error=str(error) if error else None,
        )
        super().on_services(peripheral, services, error)

    def on_rssi(self, peripheral, rssi, error):
        self._trace.emit(
            "p-rssi",
            rssi=int(rssi) if rssi is not None else None,
            error=str(error) if error else None,
        )
        super().on_rssi(peripheral, rssi, error)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--name", default="KIN Media")
    ap.add_argument("--scan-timeout", type=float, default=20.0)
    ap.add_argument("--phase-a-ms", type=int, default=8000)
    ap.add_argument("--phase-b-ms", type=int, default=5000)
    ap.add_argument("--jsonl", default="/tmp/ble_trace.jsonl")
    ap.add_argument(
        "--require",
        metavar="LABEL",
        default=None,
        help="exit 2 unless the final verdict label equals LABEL "
        "(e.g. --require att-fine for the HIL gate); the run itself always "
        "exits 0 so the verdict is the gate's pass/fail",
    )
    args = ap.parse_args()

    t0 = time.monotonic()
    import asyncio

    result = [1]

    async def drive():
        emit = TraceEmitter(args.jsonl, t0)
        try:
            code = await run_probe(
                emit,
                args.name,
                args.scan_timeout,
                args.phase_a_ms,
                args.phase_b_ms,
                probe_cls=TraceProbe,
            )
            result[0] = code
        finally:
            emit.close()

    asyncio.run(drive())
    if args.require is not None:
        # The probe's rc is not the gate verdict: read the last emitted
        # verdict label from the JSONL and gate on it.
        label = None
        try:
            with open(args.jsonl) as fh:
                for line in fh:
                    rec = json.loads(line)
                    if rec.get("event") == "verdict":
                        label = rec.get("label")
        except OSError:
            pass
        if (label or "").lower() != (args.require or "").lower():
            print(f"ble_trace: gate FAIL: verdict={label!r} != {args.require!r}", file=sys.stderr)
            return 2
        print(f"ble_trace: gate PASS: verdict={label!r}")
    return result[0]


if __name__ == "__main__":
    sys.exit(main())
