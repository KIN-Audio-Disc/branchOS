"""Host-side tests for the P2 connect-wedge instrument (tools/ble_liveness.py).

Hardware-free: exercises the pure verdict-labelling heuristics, the CLI flags,
and the bounded-discovery deadline in the two clients
(tools/ble_gatt_test.py / tools/ble_probe.py) against synthetic evidence —
no live BLE anywhere (the live run needs the TCC bundle and a radio).

Run with: make test-python
"""

import asyncio
import pathlib
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import ble_gatt_test  # noqa: E402
import ble_host  # noqa: E402
import ble_liveness  # noqa: E402
import ble_probe  # noqa: E402


class VerdictLabelTests(unittest.TestCase):
    """label_verdict() — the pure heuristic that labels a completed run."""

    def test_ll_alive_att_dead_signature(self):
        """RSSI healthy + MTU stuck at 23 + no services + ~20s teardown is
        the exact wedge fingerprint: stack-level ATT stall."""
        label, reason = ble_liveness.label_verdict(
            mtu_samples=[23] * 10,
            rssi_reads=10,
            rssi_failures=0,
            services_discovered=False,
            disconnected=True,
            disconnect_t=20.4,
        )
        self.assertEqual(label, "LL-alive-ATT-dead")
        self.assertIn("RSSI healthy", reason)
        self.assertIn("MTU stayed at 23", reason)
        self.assertIn("20.4", reason)

    def test_link_up_all_window_without_att_is_still_the_wedge(self):
        label, reason = ble_liveness.label_verdict(
            mtu_samples=[23] * 20,
            rssi_reads=20,
            rssi_failures=0,
            services_discovered=False,
            discovery_timed_out=True,
        )
        self.assertEqual(label, "LL-alive-ATT-dead")
        self.assertIn("never answered", reason)
        self.assertIn("still up", reason)

    def test_mtu_climb_is_att_fine(self):
        label, reason = ble_liveness.label_verdict(
            mtu_samples=[23, 23, 247],
            rssi_reads=5,
            rssi_failures=0,
            services_discovered=False,
        )
        self.assertEqual(label, "ATT-fine")
        self.assertIn("247", reason)

    def test_services_discovered_is_att_fine(self):
        kdp = "19b10000-0000-537e-4f6c-d104768a1214"
        label, reason = ble_liveness.label_verdict(
            mtu_samples=[23] * 5,
            rssi_reads=5,
            rssi_failures=0,
            services_discovered=True,
            services=[kdp],
        )
        self.assertEqual(label, "ATT-fine")
        self.assertIn("1 service(s)", reason)
        self.assertIn(kdp, reason)

    def test_empty_service_table_still_counts_as_att_traffic(self):
        """The discovery callback firing at all — even with an empty table —
        means ATT PDUs are flowing, so it is ATT-fine evidence."""
        label, _ = ble_liveness.label_verdict(
            mtu_samples=[23] * 6,
            rssi_reads=6,
            rssi_failures=0,
            services_discovered=True,
            services=[],
        )
        self.assertEqual(label, "ATT-fine")

    def test_rssi_failures_read_as_link_dropped(self):
        label, reason = ble_liveness.label_verdict(
            mtu_samples=[23, 23],
            rssi_reads=0,
            rssi_failures=6,
            services_discovered=False,
        )
        self.assertEqual(label, "LINK-DROPPED")
        self.assertIn("RSSI reads failed", reason)
        self.assertIn("6 failed", reason)

    def test_early_disconnect_with_no_att_is_link_dropped(self):
        label, reason = ble_liveness.label_verdict(
            mtu_samples=[23, 23],
            rssi_reads=3,
            rssi_failures=0,
            services_discovered=False,
            disconnected=True,
            disconnect_t=4.2,
        )
        self.assertEqual(label, "LINK-DROPPED")
        self.assertIn("4.2", reason)
        self.assertIn("before the 20s device watchdog", reason)

    def test_watchdog_timing_disconnect_is_not_early(self):
        """A ~20s teardown is the device's orderly CONN_STALE watchdog, so with
        healthy RSSI and no ATT it must label the wedge, not LINK-DROPPED."""
        label, _ = ble_liveness.label_verdict(
            mtu_samples=[23] * 12,
            rssi_reads=12,
            rssi_failures=0,
            services_discovered=False,
            disconnected=True,
            disconnect_t=19.8,
        )
        self.assertEqual(label, "LL-alive-ATT-dead")

    def test_no_connect(self):
        label, reason = ble_liveness.label_verdict(connected=False)
        self.assertEqual(label, "no-connect")
        self.assertIn("never established", reason)

    def test_att_fine_outranks_link_dropped(self):
        """ATT evidence wins even when the RSSI side looks sick: MTU climbing
        proves the stack drives ATT, whatever else is wrong."""
        label, _ = ble_liveness.label_verdict(
            mtu_samples=[23, 247],
            rssi_reads=0,
            rssi_failures=4,
            services_discovered=False,
        )
        self.assertEqual(label, "ATT-fine")


class CliFlagTests(unittest.TestCase):
    """The liveness probe's flags, parsed without a radio."""

    def test_defaults(self):
        args = ble_liveness.main_parser().parse_args([])
        self.assertEqual(args.name, "KIN Media")
        self.assertEqual(args.phase_a_ms, 8000)
        self.assertEqual(args.phase_b_ms, 5000)
        self.assertEqual(args.scan_timeout, 15.0)
        self.assertIsNone(args.jsonl)

    def test_flags_are_accepted(self):
        args = ble_liveness.main_parser().parse_args(
            [
                "--name",
                "AP510DL-BLE",
                "--scan-timeout",
                "9.5",
                "--phase-a-ms",
                "3000",
                "--phase-b-ms",
                "4000",
                "--jsonl",
                "/tmp/liveness.jsonl",
            ]
        )
        self.assertEqual(args.name, "AP510DL-BLE")
        self.assertEqual(args.scan_timeout, 9.5)
        self.assertEqual(args.phase_a_ms, 3000)
        self.assertEqual(args.phase_b_ms, 4000)
        self.assertEqual(args.jsonl, "/tmp/liveness.jsonl")


class BoundedConnectTests(unittest.TestCase):
    """connect_bounded() in both clients: a stack that accepts the LL link but
    never drives ATT must end as a labelled no-ATT-response event instead of
    hanging (scout §5.1). The client is a fake whose connect() never returns."""

    def test_gatt_test_emits_no_att_response_and_raises(self):
        async def scenario():
            emitted = []

            class FakeReport:
                def no_att_response(self, elapsed_ms, timeout, message):
                    emitted.append((elapsed_ms, timeout, message))

            class FakeClient:
                async def connect(self):
                    await asyncio.sleep(60)

                async def disconnect(self):
                    pass

            with self.assertRaises(RuntimeError) as ctx:
                await ble_gatt_test.connect_bounded(FakeClient(), 0.05, FakeReport())
            self.assertIn("no-ATT-response", str(ctx.exception))
            self.assertEqual(len(emitted), 1)
            elapsed_ms, timeout, message = emitted[0]
            self.assertGreater(elapsed_ms, 0.0)
            self.assertEqual(timeout, 0.05)
            self.assertIn("0.05s", message)

        asyncio.run(scenario())

    def test_probe_emits_no_att_response_and_raises(self):
        async def scenario():
            events = []

            class FakeEmitter:
                def emit(self, kind, **fields):
                    events.append((kind, fields))

            class FakeClient:
                async def connect(self):
                    await asyncio.sleep(60)

                async def disconnect(self):
                    pass

            with self.assertRaises(RuntimeError) as ctx:
                await ble_probe.connect_bounded(FakeClient(), 0.05, FakeEmitter())
            self.assertIn("no-ATT-response", str(ctx.exception))
            kinds = [kind for kind, _ in events]
            self.assertIn("no-ATT-response", kinds)
            fields = dict(events[kinds.index("no-ATT-response")][1])
            self.assertEqual(fields["timeout"], 0.05)
            self.assertGreater(fields["elapsed_ms"], 0.0)

        asyncio.run(scenario())

    def test_successful_connect_returns_elapsed(self):
        async def scenario():
            class FakeClient:
                async def connect(self):
                    pass

                async def disconnect(self):
                    pass

            class FakeEmitter:
                def emit(self, *_args, **_kwargs):
                    pass

            elapsed_ms = await ble_probe.connect_bounded(FakeClient(), 5.0, FakeEmitter())
            self.assertGreaterEqual(elapsed_ms, 0.0)

        asyncio.run(scenario())


class VerdictEventRoundTripTests(unittest.TestCase):
    """The verdict survives the Emitter/read_events JSONL round trip that the
    TCC bundle's tail depends on."""

    def test_verdict_and_done_survive_the_log(self):
        with tempfile.TemporaryDirectory() as directory:
            log = pathlib.Path(directory) / "run.jsonl"
            emitter = ble_host.Emitter(log)
            emitter.emit(
                "verdict",
                label="LL-alive-ATT-dead",
                reason="RSSI healthy; MTU stayed at 23; no services",
                mtu_max=23,
                rssi_reads=8,
                rssi_failures=0,
                services=0,
                disconnect_t=20.4,
            )
            emitter.emit("done", rc=0)
            emitter.handle.close()

            events = ble_host.read_events(log)
            verdict = ble_host.find_event(events, "verdict")
            self.assertIsNotNone(verdict)
            self.assertEqual(verdict["label"], "LL-alive-ATT-dead")
            self.assertEqual(verdict["mtu_max"], 23)
            self.assertEqual(verdict["disconnect_t"], 20.4)
            self.assertTrue(ble_host.is_terminal_event(events[-1]))
            self.assertEqual(events[-1]["rc"], 0)


if __name__ == "__main__":
    unittest.main()
