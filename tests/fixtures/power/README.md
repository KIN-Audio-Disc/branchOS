# Synthetic power fixture — not bench evidence

`arachnid.ndjson` and `bench.csv` are hand-written integers for parser and
integration math tests only. They are not a capture, not a measurement, and
must never be used to fill the committed `docs/power_budget.*` schemas. Every
value in these files is invented to make the arithmetic checkable; the report
tool's real inputs are a live Arachnid NDJSON stream and a bench CSV.
