# Synthetic power fixtures — not bench evidence

`arachnid.ndjson` and `bench.csv` are hand-written integers for the generic
parser and integration math tests only.

`ppk2_cell_emulation.csv`, `ppk2_rail.csv`, `ppk2_cell_rtt.ndjson` and
`ppk2_rail_rtt.ndjson` are a synthetic dual-run pair: a ~1.2 V cell-terminal
capture and a 1.8 V system-rail capture with the same scenario id, decoded
seconds and firmware identity. `ppk2_parser_expected.json` byte-pins the
parser's canonicalised output. Every value in these files is invented to make
the arithmetic checkable; none is a capture, a measurement or evidence, and
none may fill the committed `docs/power_budget.*` schemas.
