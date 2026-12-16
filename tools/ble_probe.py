#!/usr/bin/env python3
"""ARACHNID BLE probe — the Mac-side connection, speed and packet test.

This is the half of the debugging story J-Link cannot reach. arachnid can halt
the core, read any address and stream RTT, but every one of those looks at the
device's *opinion* of the radio: s_connections, s_conn_drops, chunks queued. If
the link is half-open, or notifications are being dropped between the controller
and CoreBluetooth, the device's counters look perfect while the mirror is frozen.
Only a real GATT client on this Mac can tell you what actually arrived.

Three questions, one connection:

  connection  Can we find it, connect, discover the KDP service, and what did
              the link negotiate (MTU, RSSI, characteristic properties)? Each
              stage is timed, because "slow to connect" and "fails to connect"
              have completely different causes.

  speed       How fast do notifications actually arrive? ns_ble sends exactly
              one chunk per notify-timer expiry, so AP510_KDP_NOTIFY_PERIOD_MS
              is a hard throughput ceiling (4 ms -> 250 chunks/s). This measures
              what we get, and — more importantly — the LONGEST gap between
              notifications, which is the freeze the user actually feels when a
              checkpoint monopolises the stream.

  packets     Wire-level integrity, running the same state machine as
              desktop/kdp_client.c (docs/KDP.md §3.6): reassemble chunks
              into frames, verify the CRC-16/ARC, and count gaps, incomplete
              frames, wrap-aware stale drops and checkpoints. A silent stall
              shows up here as a stale-drop run, which is exactly the failure
              that froze the mirror at frame_seq 246 with every device-side
              counter reading healthy.

Plus an end-to-end latency probe: write RESYNC_REQUEST, time how long until the
first CHECKPOINT chunk comes back. That is command-to-pixel latency over the
real link, and it is non-destructive — a checkpoint is an ordinary periodic
event and asking for one is what the mirror client does after any glitch.

Runs INSIDE the generated app bundle (tools/ble_host.py) so macOS's TCC gate
lets CoreBluetooth run at all; results are emitted as newline-delimited JSON
because LaunchServices gives the caller no stdout. Import it directly — the
analysis classes are pure and bleak is imported lazily — or drive it through
`tools/arachnid.py ble`.
"""

import argparse
import asyncio
import pathlib
import re
import statistics
import sys
import time

import ble_ids  # noqa: E402  (tools/ dir is sys.path[0] when run as a script)

SERVICE_UUID = ble_ids.KDP_SERVICE_UUID
KDP_UUID = ble_ids.KDP_UUID
UPLINK_UUID = ble_ids.UPLINK_UUID
DEVICE_NAMES = ble_ids.DEVICE_NAMES

# src/kdp_protocol.h — the wire contract. KDP_VERSION aliases the generated
# KDP_WIRE_VERSION, so read that table instead of typing a second number: a
# pin bump moves the probe with the firmware, and a stale table is a failure.
_TABLE = (pathlib.Path(__file__).resolve().parents[1] / "src" / "kdp_protocol_table.inc").read_text(
    encoding="utf-8"
)
_VERSION = re.search(r"^#define\s+KDP_WIRE_VERSION\s+(\d+)U\s*$", _TABLE, re.MULTILINE)
if _VERSION is None:
    raise RuntimeError("src/kdp_protocol_table.inc: no KDP_WIRE_VERSION macro")
KDP_VERSION = int(_VERSION.group(1))
KDP_CHUNK_HEADER_SIZE = 6
# LEGACY, for reading pre-fix captures only: bit 0 of a chunk header's flags byte
# is the codec DIALECT (KDP_FLAG_EXTENSIONS), never FINAL. There is no FINAL
# flag on the wire; a frame is complete when chunk_index + 1 == chunk_count.
KDP_CHUNK_FLAG_FINAL = 0x01
KDP_OP_END_FRAME = 0x00
# The recovery signal is a real op: KDP_OP_FONT_FACE (0x84) with the reserved
# sync font id and sync bits in its defined flags field. It is the first op of
# a checkpoint payload, before END_FRAME and inside its CRC. Mirrors
# src/kdp_protocol.h and the generated KDP_OP_FONT_FACE_*_OFF macros.
KDP_OP_FONT_FACE = 0x84
KDP_SYNC_FONT_ID = 0xFF
FONT_FLAG_CHECKPOINT = 0x08
FONT_FLAG_RESYNC = 0x10
SYNC_FLAG_MASK = FONT_FLAG_CHECKPOINT | FONT_FLAG_RESYNC


def sync_flags_from_payload(payload):
    """Read the op-level recovery signal from the start of a frame payload."""
    if len(payload) <= 2 or payload[0] != KDP_OP_FONT_FACE or payload[1] != KDP_SYNC_FONT_ID:
        return 0
    return payload[2] & SYNC_FLAG_MASK


# src/kdp_uplink.h
UPLINK_RESYNC_REQUEST = 0x00

# KDP notify period (AP510_KDP_NOTIFY_PERIOD_MS). One chunk leaves per timer
# expiry, so this is the ceiling the measured rate is judged against. Pinned
# against the firmware constant by tests/test_arachnid.py
# (ConnectionParameterParityTests): judging a measurement against a ceiling the
# device is not using produces a confidently wrong verdict.
NOTIFY_PERIOD_MS = 10.0

# Status notify period (AP510_STATUS_NOTIFY_PERIOD_MS) — the applied-state echo
# cadence on the Status characteristic. Same pin (ConnectionParameterParityTests).
STATUS_NOTIFY_PERIOD_MS = 100.0

# The device renders at 30 Hz (src/app_runtime.c display task). A mostly-static
# UI fits in one chunk per frame, so ~30 notifications/s is the SOURCE rate, not
# a slow link — see speed_verdict.
DISPLAY_HZ = 30.0

# A gap only reads as a freeze once it costs several frames. At 30 Hz one frame
# is 33 ms, so a 50 ms threshold would flag ordinary pacing; 100 ms is ~3 frames
# missed, which is visible as a hitch rather than as jitter.
STALL_THRESHOLD_MS = 100.0

# A gap this long is not pacing under any interpretation — it is the stream
# stopping. Reported as its own event, live, so it can be correlated with a
# device-side capture rather than only showing up in the end-of-run summary.
STALL_EVENT_MS = 1000.0


def crc16_arc(data):
    """CRC-16/ARC — reflected poly 0xA001, init 0, no final XOR.

    Frozen for KDP (src/kdp_protocol.h kdp_crc16). Check value for
    b"123456789" is 0xBB3D; the unit suite pins that.
    """
    crc = 0x0000
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc & 0xFFFF


def seq_delta(seq, previous):
    """Wrap-aware signed distance, i.e. C's (int8_t)(seq - previous).

    frame_seq is a uint8_t and wraps 255 -> 0 every 256 frames. Comparing it
    with `>` instead of this is precisely the bug that froze the mirror at 246:
    after the wrap every new frame looks older than the last one, forever.
    """
    delta = (seq - previous) & 0xFF
    return delta - 256 if delta >= 128 else delta


def parse_chunk_header(data):
    """(header dict, payload) or (None, None) when the chunk is unusable."""
    if len(data) < KDP_CHUNK_HEADER_SIZE:
        return None, None
    version, frame_seq, chunk_index, chunk_count, flags, reserved = data[:KDP_CHUNK_HEADER_SIZE]
    header = {
        "version": version,
        "frame_seq": frame_seq,
        "chunk_index": chunk_index,
        "chunk_count": chunk_count,
        "flags": flags,
        "reserved": reserved,
    }
    return header, bytes(data[KDP_CHUNK_HEADER_SIZE:])


class ChunkAudit:
    """Wire-level integrity accounting for the live KDP notify stream.

    Deliberately runs the same state machine as desktop/kdp_client.c so the
    numbers are comparable with the mirror's own stats: if the mirror says
    incomplete=0 and this says incomplete=0, the loss is not on the air. Where
    they disagree, the bug is in one of the two implementations, and that is a
    finding rather than a nuisance.
    """

    def __init__(self):
        self.chunks = 0
        self.bytes = 0
        self.bad_version = 0
        self.short_chunks = 0
        self.frames_complete = 0
        self.frames_incomplete = 0
        self.frames_crc_mismatch = 0
        self.frames_superseded = 0
        self.chunk_gaps = 0
        self.gaps_detected = 0
        self.stale_dropped = 0
        self.stale_streak = 0
        self.worst_stale_streak = 0
        self.checkpoints = 0
        self.resync_flags = 0
        self.frame_sync_flags = 0
        self.frame_bytes = []
        self.last_completed_seq = None
        self.first_checkpoint_at = None
        self._reset_frame()

    def _reset_frame(self):
        self.frame_pending = False
        self.frame_seq = None
        self.chunk_count = 0
        self.next_chunk_index = 0
        self.frame_gapped = False
        self.frame_sync_flags = 0
        self.buffer = bytearray()

    def feed(self, data, now=None):
        """Feed one notification. Returns a short event name for tracing."""
        self.chunks += 1
        self.bytes += len(data)
        header, payload = parse_chunk_header(data)
        if header is None:
            self.short_chunks += 1
            return "short"
        if header["version"] != KDP_VERSION:
            self.bad_version += 1
            return "bad-version"

        seq = header["frame_seq"]
        # The header's flags byte is dialect-only. The signal is the first op
        # of the payload; later chunks inherit it from frame_sync_flags.
        payload_sync = sync_flags_from_payload(payload) if header["chunk_index"] == 0 else 0
        frame_sync = payload_sync
        if self.frame_pending and seq == self.frame_seq:
            frame_sync |= self.frame_sync_flags
        checkpoint = bool(frame_sync & FONT_FLAG_CHECKPOINT)
        if payload_sync & FONT_FLAG_RESYNC:
            self.resync_flags += 1

        # The stale gate, with the checkpoint exemption the mirror needs: a
        # checkpoint is absolute state and the ONLY recovery path, so dropping
        # one as "old" throws away the frame that would unstick the stream.
        if (
            not checkpoint
            and self.last_completed_seq is not None
            and seq_delta(seq, self.last_completed_seq) <= 0
        ):
            self.stale_dropped += 1
            self.stale_streak += 1
            self.worst_stale_streak = max(self.worst_stale_streak, self.stale_streak)
            return "stale"
        self.stale_streak = 0

        if not self.frame_pending or seq != self.frame_seq:
            if self.frame_pending:
                # A newer frame arrived before this one finished; the partial is
                # discarded. Normal at low MTU, pathological in bulk.
                self.frames_superseded += 1
            self._reset_frame()
            self.frame_pending = True
            self.frame_seq = seq
            self.chunk_count = header["chunk_count"]
            self.next_chunk_index = 0
            self.frame_sync_flags = payload_sync

        if header["chunk_index"] != self.next_chunk_index:
            self.chunk_gaps += 1
            self.frame_gapped = True
        self.next_chunk_index = header["chunk_index"] + 1
        self.frame_sync_flags |= payload_sync
        self.buffer.extend(payload)

        if self.next_chunk_index == self.chunk_count:
            return self._finish_frame(seq, now)
        return "chunk"

    def _finish_frame(self, seq, now):
        self.frame_pending = False
        previous = self.last_completed_seq
        self.last_completed_seq = seq
        if previous is not None and seq_delta(seq, previous) > 1:
            # Whole frames vanished between these two — the device shipped
            # them and nothing arrived.
            self.gaps_detected += 1

        if self.frame_gapped or self.next_chunk_index != self.chunk_count:
            self.frames_incomplete += 1
            return "incomplete"

        payload = bytes(self.buffer)
        # The encoder appends END_FRAME + u16 LE CRC over everything before it.
        if len(payload) < 3 or payload[-3] != KDP_OP_END_FRAME:
            self.frames_incomplete += 1
            return "no-end-frame"
        expected = payload[-2] | (payload[-1] << 8)
        if crc16_arc(payload[:-3]) != expected:
            self.frames_crc_mismatch += 1
            return "crc"

        self.frames_complete += 1
        self.frame_bytes.append(len(payload))
        if sync_flags_from_payload(payload) & FONT_FLAG_CHECKPOINT:
            self.checkpoints += 1
            if self.first_checkpoint_at is None:
                self.first_checkpoint_at = now
            return "checkpoint"
        return "frame"

    def summary(self):
        return {
            "chunks": self.chunks,
            "bytes": self.bytes,
            "frames_complete": self.frames_complete,
            "frames_incomplete": self.frames_incomplete,
            "frames_crc_mismatch": self.frames_crc_mismatch,
            "frames_superseded": self.frames_superseded,
            "chunk_gaps": self.chunk_gaps,
            "gaps_detected": self.gaps_detected,
            "stale_dropped": self.stale_dropped,
            "worst_stale_streak": self.worst_stale_streak,
            "checkpoints": self.checkpoints,
            "resync_flags": self.resync_flags,
            "bad_version": self.bad_version,
            "short_chunks": self.short_chunks,
            "mean_frame_bytes": (
                round(statistics.fmean(self.frame_bytes), 1) if self.frame_bytes else 0.0
            ),
        }


class RateMeter:
    """Notification cadence — throughput plus the stalls hiding inside it.

    The average is the least interesting number here. A stream that averages
    200 chunks/s while stopping dead for 400 ms once a second is a stream the
    user calls "laggy", and only the gap distribution shows it.
    """

    def __init__(self):
        self.stamps = []
        self.sizes = []

    def mark(self, size, now):
        self.stamps.append(now)
        self.sizes.append(size)

    def gaps_ms(self):
        return [(b - a) * 1000.0 for a, b in zip(self.stamps, self.stamps[1:], strict=False)]

    def summary(self, duration):
        count = len(self.stamps)
        total = sum(self.sizes)
        gaps = self.gaps_ms()
        result = {
            "duration_s": round(duration, 3),
            "notifications": count,
            "bytes": total,
            "notifications_per_s": round(count / duration, 1) if duration > 0 else 0.0,
            "kbytes_per_s": round(total / duration / 1000.0, 2) if duration > 0 else 0.0,
            "mean_notification_bytes": round(total / count, 1) if count else 0.0,
            "ceiling_per_s": round(1000.0 / NOTIFY_PERIOD_MS, 1),
        }
        if gaps:
            ordered = sorted(gaps)
            p95 = ordered[min(len(ordered) - 1, int(0.95 * len(ordered)))]
            result.update(
                {
                    "gap_median_ms": round(statistics.median(ordered), 2),
                    "gap_p95_ms": round(p95, 2),
                    "gap_max_ms": round(max(gaps), 2),
                    # The share of wall-clock spent inside gaps long enough to
                    # read as a freeze rather than as pacing.
                    "stalled_fraction": round(
                        sum(g for g in gaps if g >= STALL_THRESHOLD_MS) / (duration * 1000.0),
                        4,
                    ),
                }
            )
        return result


def speed_verdict(summary, packets=None):
    """Judge the measured cadence — against the source as well as the ceiling.

    Comparing the rate to AP510_KDP_NOTIFY_PERIOD_MS alone is misleading, and
    the first live run proved it: 30.5 chunks/s against a 250/s ceiling looks
    like a link running at 12% of capacity, when in fact the device was
    shipping every frame its 30 Hz UI produced and the transport was idle.

    So a low rate is only "SLOW" when something was actually held up. Pass the
    packet summary and the distinction is free: if nothing was superseded,
    dropped or stale, the client received literally everything the device sent,
    and the limit is the source, not the radio.
    """
    rate = summary.get("notifications_per_s", 0.0)
    ceiling = summary.get("ceiling_per_s", 0.0)
    if summary.get("notifications", 0) < 10:
        return "NO_STREAM"
    # STALLING outranks AT_CEILING. A stream can average its full theoretical
    # rate and still stop dead for half a second, and the freeze is the thing
    # the user actually sees — reporting "at ceiling" for it hides the fault
    # behind a healthy-looking number.
    if summary.get("gap_max_ms", 0.0) >= 250.0:
        return "STALLING"
    if ceiling and rate >= 0.8 * ceiling:
        return "AT_CEILING"
    frames = packets.get("frames_complete", 0) if packets is not None else 0
    if frames > 0:
        # Proportional, not absolute. A single dropped frame in 700 is noise on
        # a radio link, and treating it as proof the link is the bottleneck
        # reported a stream running at exactly its 30 Hz source rate, with a
        # 90 ms worst gap and 0% stalled, as SLOW. Backlog means a meaningful
        # share of frames could not get through.
        held_up = (
            packets.get("frames_superseded", 0)
            + packets.get("stale_dropped", 0)
            + packets.get("gaps_detected", 0)
        )
        if (held_up <= max(1, frames // 20)) and rate <= 1.5 * DISPLAY_HZ:
            return "SOURCE_LIMITED"
    if ceiling and rate < 0.4 * ceiling:
        return "SLOW"
    return "OK"


def packet_verdict(summary):
    """Judge wire integrity. Order matters: report the worst thing first."""
    if summary.get("chunks", 0) == 0:
        return "NO_TRAFFIC"
    if summary.get("bad_version", 0) or summary.get("short_chunks", 0):
        return "MALFORMED"
    if summary.get("frames_crc_mismatch", 0):
        return "CORRUPT"
    # A long stale run is the silent stall: no gap, no CRC error, no incomplete
    # frame, every counter healthy, and the mirror frozen (docs/KDP.md §3.6.6).
    if summary.get("worst_stale_streak", 0) >= 128:
        return "STALLED"
    # LOSSY outranks NO_FRAMES deliberately. Frames arriving damaged and frames
    # never arriving have different causes, and "no frames" said about a stream
    # that is visibly shipping broken ones sends you looking in the wrong place.
    if summary.get("gaps_detected", 0) or summary.get("frames_incomplete", 0):
        return "LOSSY"
    if summary.get("frames_complete", 0) == 0:
        return "NO_FRAMES"
    return "CLEAN"


# The event writer lives in ble_host beside read_events, its reader, so the
# record shape has exactly one definition. Re-exported here because this module
# is the one that emits.
from ble_host import Emitter  # noqa: E402


async def find_device(timeout):
    from bleak import BleakScanner

    found = {}

    def matches(device, adv):
        name = device.name or adv.local_name or ""
        services = [s.lower() for s in (adv.service_uuids or [])]
        if name in DEVICE_NAMES or SERVICE_UUID.lower() in services:
            found.setdefault("device", device)
            found.setdefault("adv", adv)
            return True
        return False

    device = await BleakScanner.find_device_by_filter(matches, timeout=timeout)
    return device, found.get("adv")


async def connect_bounded(client, timeout, emitter):
    """BleakClient.connect() with the tool's own deadline on the whole thing.

    Bleak 3.0.2 awaits the LL connect and then unconditionally runs the full
    GATT discovery with no timeout of its own (client.py:139-142,
    PeripheralDelegate.py:342-352 bare await) — the silent window of the P2
    wedge. Bounding connect() turns "stack accepted the LL link but never
    drove ATT" into a labelled no-ATT-response event after `timeout` seconds
    instead of a hang until the device's 20 s CONN_STALE watchdog tears the
    link down. Returns the connect elapsed time in ms.
    """
    began = time.monotonic()
    try:
        async with asyncio.timeout(timeout):
            await client.connect()
    except TimeoutError:
        elapsed_ms = (time.monotonic() - began) * 1000.0
        message = (
            f"no-ATT-response: connect() (LL link + GATT discovery) did not "
            f"complete within {timeout:g}s (elapsed {elapsed_ms:.0f} ms)"
        )
        emitter.emit(
            "no-ATT-response",
            elapsed_ms=round(elapsed_ms, 1),
            timeout=timeout,
            message=message,
        )
        try:
            await client.disconnect()
        except Exception:
            pass
        raise RuntimeError(message) from None
    return (time.monotonic() - began) * 1000.0


async def run_tests(emitter, duration, scan_timeout, latency_probes):
    from bleak import BleakClient

    emitter.emit("start", duration_s=duration)

    began = time.monotonic()
    device, adv = await find_device(scan_timeout)
    scan_ms = (time.monotonic() - began) * 1000.0
    if device is None:
        emitter.emit(
            "scan",
            found=False,
            elapsed_ms=round(scan_ms, 1),
            hint=(
                "No advertising KIN. A device that is already connected does "
                "not advertise — quit KIN Sync (or any other client holding "
                "the link) and retry."
            ),
        )
        return 2
    emitter.emit(
        "scan",
        found=True,
        name=device.name,
        address=str(device.address),
        rssi=getattr(adv, "rssi", None),
        elapsed_ms=round(scan_ms, 1),
    )

    client = BleakClient(device, timeout=max(15.0, scan_timeout))
    began = time.monotonic()
    try:
        connect_ms = await connect_bounded(client, max(15.0, scan_timeout), emitter)
    except Exception as error:
        emitter.emit(
            "connect",
            ok=False,
            elapsed_ms=round((time.monotonic() - began) * 1000.0, 1),
            error=repr(error),
        )
        return 3

    try:
        emitter.emit("connect", ok=True, elapsed_ms=round(connect_ms, 1), mtu=client.mtu_size)

        # Post-discovery liveness (scout §5.2/5.7) — informational only:
        # discovery has already completed inside connect(), so this documents
        # the negotiated link for the log and does NOT diagnose the
        # pre-discovery stall.
        try:
            rssi = await asyncio.wait_for(client.get_rssi(), timeout=5.0)
            emitter.emit("liveness", mtu=client.mtu_size, rssi=rssi)
        except Exception as error:
            emitter.emit("liveness", mtu=client.mtu_size, rssi=None, rssi_error=repr(error))

        services = {str(s.uuid).lower(): s for s in client.services}
        characteristics = {
            str(c.uuid).lower(): c for s in client.services for c in s.characteristics
        }
        kdp = characteristics.get(KDP_UUID)
        uplink = characteristics.get(UPLINK_UUID)
        emitter.emit(
            "gatt",
            service_present=SERVICE_UUID in services,
            kdp_notify=kdp is not None,
            kdp_properties=list(kdp.properties) if kdp else [],
            uplink_write=uplink is not None,
            uplink_properties=list(uplink.properties) if uplink else [],
            characteristics=len(characteristics),
        )
        if kdp is None:
            emitter.emit("error", message="KDP notify characteristic (…1003) absent")
            return 4

        audit = ChunkAudit()
        meter = RateMeter()

        def on_notify(_sender, data):
            now = time.monotonic()
            # Announce a stall as soon as the stream comes back, with the
            # wall-clock window it covered. A summary at the end tells you a
            # stall happened; only this tells you WHEN, which is what makes a
            # simultaneous RTT capture on the device interpretable.
            if meter.stamps:
                gap_ms = (now - meter.stamps[-1]) * 1000.0
                if gap_ms >= STALL_EVENT_MS:
                    emitter.emit(
                        "stall",
                        gap_ms=round(gap_ms, 1),
                        chunks_before=audit.chunks,
                        frames_before=audit.frames_complete,
                        began_wall=round(time.time() - (gap_ms / 1000.0), 3),
                    )
            meter.mark(len(data), now)
            audit.feed(data, now)

        began = time.monotonic()
        await client.start_notify(kdp, on_notify)
        subscribe_ms = (time.monotonic() - began) * 1000.0
        emitter.emit("subscribe", ok=True, elapsed_ms=round(subscribe_ms, 1))

        began = time.monotonic()
        await asyncio.sleep(duration)
        elapsed = time.monotonic() - began

        # Integrity first: the speed verdict needs it to tell a slow link from
        # an idle source.
        packets = audit.summary()
        speed = meter.summary(elapsed)
        emitter.emit("speed", verdict=speed_verdict(speed, packets), **speed)
        emitter.emit("packets", verdict=packet_verdict(packets), **packets)

        if uplink is not None and latency_probes > 0:
            latencies, write_error = await measure_resync_latency(
                client, uplink, audit, latency_probes
            )
            if latencies:
                emitter.emit(
                    "latency",
                    probes=len(latencies),
                    min_ms=round(min(latencies), 1),
                    median_ms=round(statistics.median(latencies), 1),
                    max_ms=round(max(latencies), 1),
                )
            elif write_error is not None:
                # A rejected uplink write is a finding, not a missing datapoint:
                # the uplink characteristic inherits the command
                # characteristic's encryption policy, so an unbonded link can
                # mirror the screen perfectly and still accept no input at all.
                emitter.emit("latency", probes=0, write_failed=True, error=write_error)
            else:
                emitter.emit("latency", probes=0, note="no checkpoint returned within timeout")

        await client.stop_notify(kdp)
    finally:
        try:
            await client.disconnect()
        except Exception:
            pass
    return 0


async def run_scan(emitter, scan_timeout, connect_check):
    """Scan-only mode, for callers that just need presence/connectability.

    This is what ble_radio_health needs: it pairs the device's own opinion of
    the radio (read over J-Link) with what the air actually shows, and the
    disagreement between the two is the whole diagnosis.
    """
    from bleak import BleakClient

    began = time.monotonic()
    device, adv = await find_device(scan_timeout)
    elapsed_ms = round((time.monotonic() - began) * 1000.0, 1)
    if device is None:
        emitter.emit("scan", found=False, elapsed_ms=elapsed_ms)
        return 2

    services = [s.lower() for s in (getattr(adv, "service_uuids", None) or [])]
    emitter.emit(
        "scan",
        found=True,
        name=device.name,
        address=str(device.address),
        rssi=getattr(adv, "rssi", None),
        services=services,
        elapsed_ms=elapsed_ms,
    )
    if not connect_check:
        return 0

    # Connectable is a separate question from visible: the CONN_DROP wedge
    # advertises perfectly and then drops the link before discovery.
    client = BleakClient(device, timeout=max(10.0, scan_timeout))
    try:
        await connect_bounded(client, max(10.0, scan_timeout), emitter)
        discovered = any(str(s.uuid).lower() == SERVICE_UUID for s in client.services)
        emitter.emit("connect_check", connectable=bool(client.is_connected and discovered))
    except Exception as error:
        emitter.emit("connect_check", connectable=False, error=repr(error))
    finally:
        try:
            await client.disconnect()
        except Exception:
            pass
    return 0


async def measure_resync_latency(client, uplink, audit, probes, timeout=3.0):
    """Command-to-pixel: RESYNC_REQUEST out, first CHECKPOINT chunk back.

    Non-destructive — the device emits checkpoints periodically anyway, and
    asking for one is exactly what the mirror does after any glitch.

    Returns (latencies_ms, write_error). The error is reported rather than
    swallowed: "no round trip" and "the device refused the write" look
    identical in the timings and have completely different causes.
    """
    response = "write" in uplink.properties
    latencies = []
    for _ in range(probes):
        before = audit.checkpoints
        began = time.monotonic()
        try:
            await client.write_gatt_char(uplink, bytes([UPLINK_RESYNC_REQUEST]), response=response)
        except Exception as error:
            return latencies, repr(error)
        deadline = began + timeout
        while time.monotonic() < deadline:
            if audit.checkpoints > before:
                latencies.append((time.monotonic() - began) * 1000.0)
                break
            await asyncio.sleep(0.002)
        await asyncio.sleep(0.25)
    return latencies, None


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--jsonl", default=None, help="write events here (default: stdout)")
    parser.add_argument("--mode", choices=("test", "scan"), default="test")
    parser.add_argument("--duration", type=float, default=5.0, help="capture seconds")
    parser.add_argument("--scan-timeout", type=float, default=12.0)
    parser.add_argument("--latency-probes", type=int, default=5)
    parser.add_argument("--connect-check", action="store_true", help="scan mode: also connect")
    args = parser.parse_args(argv)

    emitter = Emitter(args.jsonl)
    code = 1
    try:
        if args.mode == "scan":
            code = asyncio.run(run_scan(emitter, args.scan_timeout, args.connect_check))
        else:
            code = asyncio.run(
                run_tests(emitter, args.duration, args.scan_timeout, args.latency_probes)
            )
    except Exception as error:  # a crash must still terminate the caller's tail
        emitter.emit("error", message=repr(error))
    finally:
        emitter.emit("done", rc=code)
    return code


if __name__ == "__main__":
    sys.exit(main())
