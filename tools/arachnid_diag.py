#!/usr/bin/env python3
"""Pure offline diagnostics for ARACHNID (tools/arachnid.py).
No J-Link, pylink, probe or BLE-host imports: every function here is
hardware-free and unit-testable. The probe-bound commands stay in
tools/arachnid.py, which imports these helpers and injects the ELF
symbol resolver (devtools.symbol_address) for the one check that needs
a build artifact (`is_ble_image`).
"""

import re

# Symbol lookup is supplied by the caller (tools/arachnid.py injects
# devtools.symbol_address). None means "no build artifact available", which
# never counts as a BLE image; the path check still works standalone.

_symbol_resolver = None


def set_symbol_resolver(resolver):
    """Install the ELF symbol resolver used by guard_decision/is_ble_image."""
    global _symbol_resolver
    _symbol_resolver = resolver


TICK_RE = re.compile(r"tick (\d+) ms")

HEALTH_VERDICTS = ("HEALTHY", "WEDGED", "CONN_DROP", "HALF_OPEN", "NOT_ADVERTISING")

# Halt-y commands the safe-SWD guard refuses on the BLE image (see
# guard_decision): halting the M55 wedges the CM4 radio, so only bp/wp
# bookkeeping actions (list/clear/clearall) are ever allowed there.

GUARDED_HALT_CMDS = ("halt", "step", "vcatch")

GUARDED_BP_ACTIONS = ("set", "soft", "cond")

GUARDED_WP_ACTIONS = ("set",)


def classify_capture_line(line):
    """Infer the NDJSON event kind for one RTT line (pure, testable).

    kinds: heartbeat (the frame-heartbeat tick line — the same
    'tick (digits) ms' pattern rtt_log's --reboots watches), [CM4RD]
    (on-firmware probe dump), [RTT-CONSOLE] (console echo), log (everything
    else).
    """
    if TICK_RE.search(line):
        return "heartbeat"
    if line.startswith("[CM4RD]"):
        return "[CM4RD]"
    if line.startswith("[RTT-CONSOLE]"):
        return "[RTT-CONSOLE]"
    return "log"


class TickRebootDetector:
    """Tick-regression reboot detection (pure, testable).

    rtt_log.py keeps this state machine inline in its main loop (there is no
    importable function today), so capture mirrors the exact semantics: a
    tick value falling by more than reset_margin_ms, with fresh lines either
    side, means the device reset itself. feed() returns (prev, new) on a
    reboot, else None.
    """

    def __init__(self, reset_margin_ms=3000):
        self.reset_margin_ms = reset_margin_ms
        self._prev = None
        self._seen = 0

    def feed(self, line):
        m = TICK_RE.search(line)
        if not m:
            return None
        tick = int(m.group(1))
        self._seen += 1
        prev = self._prev
        rebooted = prev is not None and prev - tick > self.reset_margin_ms and self._seen > 1
        self._prev = tick
        if rebooted:
            return (prev, tick)
        return None


def is_ble_image(elf, symbol_resolver=None):
    """True when the resolved ELF is the BLE firmware image (pure, testable).

    Detection: the ELF path names a BLE build (contains "ble", e.g.
    build/gcc-release-ble-miniBLE/ or build-ble/), or the image exports a
    BLE-only symbol (g_mini_ble_health, present in every miniBLE build).
    Resolution failure (no build yet) never counts as BLE.

    NOTE: since miniBLE became the default host, the default `make build`
    creative image also exports g_mini_ble_health and so is now correctly
    detected as a BLE image. It always had AP510_ENABLE_BLE=ON and a live
    CM4 radio; the guard simply used to miss it, because the cordio image
    exports hciEvtStats rather than g_mini_ble_health.
    """
    if "ble" in str(elf).lower():
        return True
    try:
        resolver = _symbol_resolver if symbol_resolver is None else symbol_resolver
        if resolver is None:
            return False
        resolver(elf, "g_mini_ble_health")
        return True
    except Exception:
        return False


def guard_decision(cmd, action, elf, force, health_checked, symbol_resolver=None):
    """Safe-SWD guard for halt-y commands on the BLE image (pure, testable).

    Returns (refused, reason). Refuses halt/step/bp-set/wp-set/vcatch on the
    BLE image unless --force or --health-checked was passed; the creative
    image and non-halting actions (bp list/clear/clearall, wp list/clear)
    pass through unchanged.
    """
    if force or health_checked:
        return False, None
    halting = (
        cmd in GUARDED_HALT_CMDS
        or (cmd == "bp" and action in GUARDED_BP_ACTIONS)
        or (cmd == "wp" and action in GUARDED_WP_ACTIONS)
    )
    if halting and is_ble_image(elf, symbol_resolver):
        return True, (
            f"{cmd} halts the M55, and the resolved ELF is the BLE image — "
            "GDB-halt + probe cycles wedge the CM4 radio "
            "(docs/BLE_RADIO_RECOVERY.md; DEBUG_TOOLING.md: 'Never GDB-halt + "
            "mailbox-probe a healthy device'). Run `arachnid health --recover` "
            "first; if it prints ARACHNID-HEALTH: OK, re-run with "
            "--health-checked. Pass --force to override anyway."
        )
    return False, None


DIAG_STAGE_NAMES = {
    0: "pre-init",
    1: "bond-store-init",
    2: "mb_init",
    3: "mini_ble_init",
    4: "tx-power",
    5: "adv_start",
    6: "ready",
}

# Exported boot globals (src/ble_mini_host.c) and the IPC counters the HIL
# FAIL line already reports. Each read degrades to -1 when its symbol is not
# in the flashed image, so `diag` never fails because an older build lacks one.

DIAG_GLOBAL_NAMES = (
    ("stage", "g_ble_mini_diag_stage"),
    ("status", "g_ble_mini_diag_status"),
    ("radio_status", "g_ble_mini_diag_radio_status"),
    ("opmode_status", "g_ble_mini_diag_opmode_status"),
)

IPC_DIAG_NAMES = (
    ("ipc_notify_calls", "g_ui32IpcNotifyCalls"),
    ("ipc_notify_failures", "g_ui32IpcNotifyFailures"),
    ("ipc_mbox_irq_calls", "g_ui32IpcMboxIrqCalls"),
    ("ipc_sync_responses", "g_ui32IpcSyncResponses"),
    ("rss_opmode_req_status", "g_ui32RssOpmodeReqStatus"),
)

DIAG_HEALTH_KEYS = (
    "advertising",
    "hci_events",
    "cmd_cmpl",
    "hci_err",
    "evt_dropped",
    "connections",
    "conn_drops",
    "conn_streak",
    "conn_resets",
    "stale_resets",
    "hci_wedges",
)


def format_diag_report(report, boot_tail=()):
    """Format the `arachnid diag` block from values already collected.

    Pure and testable: no probe, no symbol resolution, no BLE scan. Any field
    that is missing (an older image, an unreadable symbol) prints as -1. The
    last line is the machine-readable [ARACHNID-DIAG] summary CI can key off.
    """
    stage = report.get("stage", -1)
    status = report.get("status", -1)
    radio = report.get("radio_status", -1)
    opmode = report.get("opmode_status", -1)
    health = report.get("health") or {}
    ipc = report.get("ipc") or {}
    tail = list(boot_tail)
    stage_name = DIAG_STAGE_NAMES.get(stage, "unknown")

    lines = [
        "[DIAG] === arachnid BLE boot diagnostics ===",
        f"[DIAG] elf: {report.get('elf', -1)}",
        f"[DIAG] target: {report.get('target', -1)}",
        f"[DIAG] controller image: {report.get('controller', -1)}",
        f"[DIAG] init stage={stage} ({stage_name}) status={status} "
        f"radio_status={radio} opmode_status={opmode}",
        "[DIAG] g_mini_ble_health: "
        + " ".join(f"{key}={health.get(key, -1)}" for key in DIAG_HEALTH_KEYS),
        "[DIAG] ipc: " + " ".join(f"{key}={ipc.get(key, -1)}" for key, _n in IPC_DIAG_NAMES),
        f"[DIAG] rtt boot tail ({len(tail)} lines):",
    ]
    lines += [f"[DIAG]   {line}" for line in tail]
    lines.append(
        f"[ARACHNID-DIAG] stage={stage} radio={radio} opmode={opmode} "
        f"adv={health.get('advertising', -1)}"
    )
    return "\n".join(lines)


# The solved bring-up state (2026-12-16) is stage=6 ready with the same
# controller SHA 75fa468a... — stage=3 is the HISTORICAL A870/bind-timeout
# failure, not the expected outcome. Keep the decoding below pure so a saved
# log can be classified without a board.

DIAG_READY_STAGE = 6


def _diag_key_values(text):
    """Parse `key=value` tokens from one [DIAG] line into ints where possible."""
    fields = {}
    for token in text.split():
        if "=" not in token:
            continue
        key, value = token.split("=", 1)
        try:
            fields[key] = int(value, 0)
        except ValueError:
            fields[key] = value
    return fields


def _diag_logical_lines(text):
    """Join wrapped `[DIAG] ipc:` lines (docs wrap them for readability)."""
    current = None
    for line in text.splitlines():
        if not line.strip():
            continue
        if line[:1].isspace() and current is not None and "=" in line:
            current += " " + line.strip()
            continue
        if current is not None:
            yield current
        current = line
    if current is not None:
        yield current


def parse_diag_log(text):
    """Decode `[ARACHNID-DIAG]` / `[DIAG] …` lines from a saved report. Pure.

    No probe, no ELF, no symbol resolution, no BLE scan — this is the read-only
    counterpart of `cmd_diag`'s SRAM reads. Summary keys are normalised to the
    names `interpret_diag()` consumes. Fields that are absent stay absent, so
    a truncated or stale log can never look like a healthy board.
    """
    lines = list(_diag_logical_lines(text))
    fields = {}
    patterns = (
        r"\[DIAG\] init\s+(.*?)\s*$",
        r"\[DIAG\] g_mini_ble_health:\s*(.*?)\s*$",
        r"\[DIAG\] ipc:\s*(.*?)\s*$",
        r"\[ARACHNID-DIAG\]\s+(.*?)\s*$",
    )
    for pattern in patterns:
        match = next((m for line in lines if (m := re.match(pattern, line))), None)
        if not match:
            continue
        parsed = _diag_key_values(match.group(1))
        for short, canonical in (
            ("radio", "radio_status"),
            ("opmode", "opmode_status"),
            ("adv", "advertising"),
        ):
            if short in parsed:
                parsed[canonical] = parsed.pop(short)
        fields.update(parsed)
        if pattern == patterns[0]:
            name = re.search(r"stage=(-?\d+)\s+\(([^)]+)\)", match.group(1))
            if name:
                fields["stage_name"] = name.group(2)
    return fields


def interpret_diag(report):
    """Classify a diag report offline (pure).

    Accepts either the nested dict `format_diag_report()` consumes (with
    `health` / `ipc` sub-dicts) or the flat dict from `parse_diag_log()`.
    `-1` means a symbol was absent, not a hardware reading, so it is treated
    as unknown rather than as a failure. Returns a dict with the decoded fields,
    per-signal OK flags, the A870 handshake evidence and an overall verdict:
    READY (solved state), FAIL (a real bad reading or the historical stage=3),
    or UNKNOWN (not enough evidence to classify).
    """
    health = report.get("health") or {}
    ipc = report.get("ipc") or {}
    merged = dict(report)
    merged.update(health)
    merged.update(ipc)

    def number(key):
        try:
            return int(merged.get(key, -1))
        except (TypeError, ValueError):
            return -1

    stage = number("stage")
    status = number("status")
    radio = number("radio_status")
    opmode = number("opmode_status")
    adv = number("advertising")
    notify = number("ipc_notify_calls")
    sync = number("ipc_sync_responses")
    opmode_req = number("rss_opmode_req_status")

    # stage=6 already means "init returned 0"; status=-1 here means the
    # field was not captured (a summary-only log), not a board failure.
    init_ready = stage == DIAG_READY_STAGE and status in (0, -1)
    radio_ok = radio == 0
    opmode_ok = opmode == 0
    advertising_ok = adv == 1
    a870_configured = None
    if all(value >= 0 for value in (notify, sync, opmode_req)):
        a870_configured = notify >= 1 and sync >= 1 and opmode_req == 0

    if init_ready and radio_ok and opmode_ok and advertising_ok and a870_configured is not False:
        verdict = "READY"
    elif (
        stage == 3
        or (status != -1 and status != 0)
        or (radio != -1 and radio != 0)
        or (opmode != -1 and opmode != 0)
        or (adv != -1 and adv != 1)
        or a870_configured is False
    ):
        verdict = "FAIL"
    else:
        verdict = "UNKNOWN"

    return {
        "stage": stage,
        "stage_name": str(merged.get("stage_name") or DIAG_STAGE_NAMES.get(stage, "unknown")),
        "status": status,
        "radio_status": radio,
        "opmode_status": opmode,
        "advertising": adv,
        "ipc_notify_calls": notify,
        "ipc_sync_responses": sync,
        "rss_opmode_req_status": opmode_req,
        "init_ready": init_ready,
        "radio_ok": radio_ok,
        "opmode_ok": opmode_ok,
        "advertising_ok": advertising_ok,
        "a870_configured": a870_configured,
        "verdict": verdict,
    }


def format_diag_interpretation(info):
    """Render `interpret_diag()` as read-only [DIAG-EXPLAIN] lines. Pure."""
    a870 = {True: "observed", False: "absent", None: "unknown"}[info["a870_configured"]]
    lines = [
        f"[DIAG-EXPLAIN] verdict={info['verdict']} stage={info['stage']}({info['stage_name']}) "
        f"init={'OK' if info['init_ready'] else 'FAIL'} "
        f"radio={info['radio_status']} opmode={info['opmode_status']} "
        f"adv={info['advertising']} a870={a870} sync={info['ipc_sync_responses']}",
    ]
    if info["verdict"] == "READY":
        a870_note = (
            "the five-word A870/A871 SHM-config handshake was seen (ipc_sync_responses>0). "
            if info["a870_configured"] is True
            else "A870 handshake counters were not captured; confirm them in a fresh diag report. "
        )
        lines.append(
            "[DIAG-EXPLAIN] stage=6 ready: init returned 0; radio and RSS opmode "
            "requests were both answered (0); advertising=1; "
            + a870_note
            + "This is the solved state — stage=3 is historical, not expected."
        )
    elif info["stage"] == 3:
        lines.append(
            "[DIAG-EXPLAIN] stage=3 mini_ble_init: historical A870/SHM-config "
            "bind-timeout failure (2026-12-15). Fixed by the five-word "
            "{0xA870, 3, shm_addr, shm_size, 704} host request with the same "
            "controller SHA 75fa468a...; no controller OTA was needed."
        )
    else:
        lines.append(
            "[DIAG-EXPLAIN] stage/status/radio/opmode are missing or inconsistent; "
            "read the RTT tail and re-run diag on the board before concluding."
        )
    return "\n".join(lines)


def health_verdict_line(output):
    """Machine-readable verdict for `arachnid health` (pure, testable).

    Scans the health report for its verdict token and emits ARACHNID-HEALTH:
    OK only for a fully healthy radio; every other verdict (WEDGED /
    CONN_DROP / HALF_OPEN / NOT_ADVERTISING) and any empty output reads FAIL.
    CI and the safe-SWD guard's --health-checked flow key off this line.
    """
    verdict = None
    for line in output.splitlines():
        match = re.search(r"\b(" + "|".join(HEALTH_VERDICTS) + r")\b", line)
        if match:
            verdict = match.group(1)
    return f"ARACHNID-HEALTH: {'OK' if verdict == 'HEALTHY' else 'FAIL'}"


def format_gatt_event(event):
    """Reprint a ble_gatt_test event as the line it would have printed itself.

    The bundle swallows stdout, so this is how a bundled run stays readable —
    and it is a straight replay, not a summary, so the two paths are diffable.
    """
    kind = event.get("event")
    if kind == "stage":
        return f"stage={event.get('stage')}: PASS {event.get('message')}"
    if kind == "note":
        return event.get("message")
    if kind == "services":
        lines = ["  -- discovered services --"]
        for svc in event.get("services") or []:
            lines.append(f"    svc {svc.get('uuid')} handle={svc.get('handle')}")
            for ch in svc.get("characteristics") or []:
                lines.append(
                    f"      ch {ch.get('uuid')} handle={ch.get('handle')} "
                    f"props={ch.get('properties')}"
                )
        return "\n".join(lines)
    if kind == "summary":
        return event.get("message")
    if kind == "error":
        return f"BLE GATT test: FAIL: {event.get('message')}"
    return None


def format_ble_event(event):
    """One probe event as a human line, or None to stay quiet.

    Pure so the unit suite can pin the report format without a radio.
    """
    kind = event.get("event")
    if kind == "scan":
        if not event.get("found"):
            return f"scan     NOT FOUND after {event.get('elapsed_ms', 0):.0f} ms\n" + (
                f"         {event['hint']}" if event.get("hint") else ""
            )
        rssi = event.get("rssi")
        rssi_text = f", rssi {rssi} dBm" if rssi is not None else ""
        return (
            f"scan     found {event.get('name')!r} in "
            f"{event.get('elapsed_ms', 0):.0f} ms{rssi_text}"
        )
    if kind == "connect":
        if not event.get("ok"):
            return (
                f"connect  FAILED after {event.get('elapsed_ms', 0):.0f} ms: {event.get('error')}"
            )
        return f"connect  ok in {event.get('elapsed_ms', 0):.0f} ms, ATT MTU {event.get('mtu')}"
    if kind == "gatt":
        return (
            f"gatt     service={event.get('service_present')} "
            f"kdp(1003)={event.get('kdp_notify')} "
            f"uplink(1004)={event.get('uplink_write')} "
            f"chars={event.get('characteristics')}"
        )
    if kind == "subscribe":
        return f"notify   subscribed in {event.get('elapsed_ms', 0):.0f} ms"
    if kind == "speed":
        return (
            f"speed    {event.get('verdict')}: {event.get('notifications_per_s')}/s "
            f"of {event.get('ceiling_per_s')}/s ceiling, "
            f"{event.get('kbytes_per_s')} kB/s over {event.get('duration_s')} s\n"
            f"         gaps median {event.get('gap_median_ms')} ms, "
            f"p95 {event.get('gap_p95_ms')} ms, worst {event.get('gap_max_ms')} ms "
            f"(stalled {100.0 * (event.get('stalled_fraction') or 0.0):.1f}% of the time)"
        )
    if kind == "packets":
        return (
            f"packets  {event.get('verdict')}: {event.get('frames_complete')} frames "
            f"({event.get('checkpoints')} checkpoints) from {event.get('chunks')} chunks, "
            f"{event.get('bytes')} B\n"
            f"         incomplete={event.get('frames_incomplete')} "
            f"crc={event.get('frames_crc_mismatch')} "
            f"gaps={event.get('gaps_detected')} "
            f"chunk_gaps={event.get('chunk_gaps')} "
            f"stale={event.get('stale_dropped')} "
            f"(worst run {event.get('worst_stale_streak')}) "
            f"superseded={event.get('frames_superseded')}"
        )
    if kind == "latency":
        if event.get("write_failed"):
            return (
                f"latency  UPLINK REFUSED: {event.get('error')}\n"
                f"         the mirror can receive but not be controlled "
                f"(…1004 requires encryption)"
            )
        if not event.get("probes"):
            return f"latency  no round trip ({event.get('note', 'unknown')})"
        return (
            f"latency  resync->checkpoint min {event.get('min_ms')} ms, "
            f"median {event.get('median_ms')} ms, max {event.get('max_ms')} ms "
            f"({event.get('probes')} probes)"
        )
    if kind == "error":
        return f"ERROR    {event.get('message')}"
    return None
