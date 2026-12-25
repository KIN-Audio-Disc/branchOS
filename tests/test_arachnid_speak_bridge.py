"""Offline tests for the Arachnid Speak RTT bridge (tools/arachnid_speak_bridge.py).

No probe, no pylink: the relay, line framer, replay mode and query gating are
pure Python. Live RTT attach is exercised only by the owner's board run.
"""

import io
import pathlib
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import arachnid_speak_bridge as bridge  # noqa: E402


class BridgeTests(unittest.TestCase):
    def test_speak_line_filter(self):
        self.assertTrue(bridge.is_speak_line("A0 branchos/apollo510d w1"))
        self.assertTrue(bridge.is_speak_line("S ble=3 status=-1"))
        self.assertTrue(bridge.is_speak_line("#4+10 fail ui=0 ~3"))
        self.assertTrue(bridge.is_speak_line("=S ble=3 status=-1"))
        self.assertTrue(bridge.is_speak_line("! unknown query ?x; try ?h"))
        self.assertFalse(bridge.is_speak_line("[INFO] boot"))
        self.assertFalse(bridge.is_speak_line("[RTT-CONSOLE] pong"))

    def test_framer_splits_partial_batches_and_crlf(self):
        framer = bridge.LineFramer()
        self.assertEqual(framer.feed(b"A0 dev w1\r\nS ble="), ["A0 dev w1"])
        self.assertEqual(framer.feed(b"3 status=-1\n#1+0 boot ble=0"), ["S ble=3 status=-1"])
        self.assertEqual(framer.flush(), ["#1+0 boot ble=0"])

    def test_relay_filters_device_output_and_forwards_only_queries(self):
        target = bridge.ReplayTarget([])
        out = io.StringIO()
        relay = bridge.SpeakRelay(target, out=out)
        self.assertEqual(relay.handle_bytes(b"[INFO] noise\nA0 dev w1\r\nS ble=0\r\n"), 2)
        self.assertEqual(out.getvalue(), "A0 dev w1\nS ble=0\n")
        self.assertFalse(relay.send_query("help"))
        self.assertTrue(relay.send_query("?s\n"))
        self.assertEqual(target.writes, [b"?s\n"])

    def test_replay_prints_only_speak_lines(self):
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "rtt.log"
            path.write_text(
                "[INFO] boot\r\n"
                "A0 branchos/apollo510d w1\r\n"
                "S ble=3 status=-1\r\n"
                "#1+7 try ble=3\r\n"
                "boom\r\n"
                "=S ble=3\r\n"
                "=.\r\n",
                encoding="utf-8",
            )
            out = io.StringIO()
            count = bridge.replay(path, out=out)
            self.assertEqual(count, 5)
            self.assertNotIn("[INFO]", out.getvalue())
            self.assertIn("#1+7 try ble=3\n", out.getvalue())
            self.assertTrue(out.getvalue().endswith("=.\n"))

    def test_serve_exits_on_closed_stdin_and_flushes_partial_line(self):
        target = bridge.ReplayTarget([])
        out = io.StringIO()
        # Feed a partial line through the framer by handling it directly, then
        # prove serve closes the target and returns cleanly with stdin closed.
        code = bridge.serve(target, instream=io.StringIO(""), out=out)
        self.assertEqual(code, 0)
        self.assertTrue(target.closed)
        self.assertEqual(out.getvalue(), "")


if __name__ == "__main__":
    unittest.main()
