# AUDIT — architectural duplication & drift (2026-08-16, all findings closed)

Repo-health (duplication axis): the wire-format layer was hand-mirrored across
C / Python / Swift / desktop in the KDP-style four-way duplication pattern; the
iOS port had rotted one protocol generation behind; the two BLE hosts kept
parallel counter/GATT semantics; and "what all tests means" differed between
`make ci`, `make test-suite`, and `ctest`. All seventeen findings from the
draft sweep (docs/AUDIT_ARCH_DRAFT.md, retained as the raw evidence dump) are
now closed. The single-source discipline is established: one table module +
generator + parity pins, and the human-discipline comments that caused the
drift are replaced by tests.

## Closure status

| F- | Finding | Closed by |
|----|---------|-----------|
| F-01 | iOS kit a v1/v2 hybrid (undecodable v2 streams) | `7c7aaa9` — transport constants + 6-byte header + version gate + END_FRAME CRC-16 verification |
| F-02 | KDP/catalog generator uncommitted, half-applied | `7c7aaa9` — kdp_table.py + gen_kdp_tables.py committed, idempotency pinned |
| F-03 | miniBLE never registers the …1004 uplink | `003f7bd` — characteristic + write handler + tests (54/54 miniBLE) |
| F-04 | Uplink opcode table in 4 places | `7c7aaa9` — kdp_uplink table through kdp_table.py |
| F-05 | g_mini_ble_health layout hand-mirrored in python | `e1d90db` (13-word struct + tolerant parser) — candidate for a generated layout map, low priority |
| F-06 | Device name in ≥8 files; KINView filtered the wrong name | `44b84c0` — tools/ble_ids.py single source |
| F-07 | UUIDs in ≥8 sites, miniBLE bytes group-reversed (wire bug) | `44b84c0` — byte-order fixed in one function, string↔bytes pinned |
| F-08 | CDC protocol one-sided + version never asserted | `fc9c556` — cdc_protocol.py, client-side version assert, grammar pins incl. negatives |
| F-09 | BLE_HOST default duplicated, Bluetooth.cmake stale | `1fa63c7` — comment fixed + 3-site agreement test |
| F-10 | run_suite.sh vs ctest can disagree | `2cd1789` — ctest is the single manifest, labels, guards |
| F-11 | kdp_v2 fixtures have no regeneration target | `7c7aaa9` — fixture tree regeneration pinned in KdpTableGeneratorTests |
| F-12 | notify-period constants mirrored C↔python | `1fa63c7` — 100U mirror added, parity pinned |
| F-13 | timestamp prefix 3×, one drifted | `1fa63c7` — one devtools.timestamp_prefix(), .mmm everywhere |
| F-14 | recovery counters in two parallel implementations | `e1d90db` (host-neutral ble_recovery.c) — cordio statics die with the cordio removal |
| F-15 | comment-paired conn parameters | `1fa63c7` — parity host test |
| F-16 | HIL marker strings 4+ copies | `1fa63c7` — hil_markers.py + src/hil_markers.h, equality pinned |
| F-17 | J-Link version pinned twice | `1fa63c7` — config/tool-versions.json is the pin |

## What remains open (tracked, not audit findings)

- **Cordio removal (P3)** — the migration parity bar (mirror-use-case vs full
  SMP-SC/bonding) is undecided; the mechanical deletion commit is ~half a day
  once the bar is set, and the pairing/reboot HIL proof needs the device link
  free. The repo sheds ~175k lines (~32%) when it lands.
- F-05's generated struct-layout map, if the health struct grows again.
- New v2 KDP ops (transform/gradient/triangle/blend) decoding in the iOS kit —
  the mirror-fidelity follow-up, transport-verified only so far.
