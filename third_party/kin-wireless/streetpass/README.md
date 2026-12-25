# streetpass — portable `kin-streetpass/1` engine (v0.1.0)

One CMake root => one `compile_commands.json`, like `minible` and `miniuwb`.
Host-first C11, allocation-free, integer/POD only: no HAL, radio, allocator,
clock read, float or logging of PII. `abi/abi.json` is the single authority for
enums, limits, struct widths and golden vectors; `abi/generated/` and
`tests/fixtures/` are derived by `tools/gen_abi.py` and `tools/gen_golden.py`
(both with `--check` CTest rows).

## Hardware reality

Installed Apollo510L BTDM v1.4.0 has **NO PAwR** (feature bit 5.2 = 0, no PAwR
HCI handlers; `0x2069`–`0x206C` are ISO/BIG commands, not PAwR;
`branchOS/docs/STATUS.md:179-187`). This engine and
its `branchOS/src/streetpass_adapter.c` consumer make **no on-device RF, HIL,
flash or power claim**. PaWr entry points return refusal 2
`PAWR_TRANSPORT_UNSUPPORTED`. Real PaWr needs a vendor-signed BLE 5.4 controller
and owner-run flash/HIL/RF.

## What is here

- `src/streetpass_codec.c` — reflected CRC-32 (`0xEDB88320`, init/final
  `0xFFFFFFFF`), COBS framing with trailing `0x00`, canonical critical-TLV
  Avatar encode/decode with strict UTF-8 and consent gating (birthday/region
  default OFF), deterministic `<=31 B` chunk fragmentation/reassembly keyed by
  `(pubkey_hash, avatar_digest, chunk_index, chunk_count)`, and legacy
  chunk-0-only `PARTIAL_PROFILE`.
- `src/streetpass_encounter.c` — pure `sp_event_t` state machine; dedupe by
  `(pubkey_hash, avatar_digest, transport)` keeping latest `seen_at_ticks` and
  highest-consent version, consent revocation on newer observations, named
  refusals `0..8`, no global IDs.
- `src/streetpass_store.c` — A/B generation + CRC-32 slot store modelled on
  `branchOS/src/bond_store_format.c`; `STORE_FULL` capacity refusal, replay-
  guarded commits and corrupt-slot fallback.

## Gate

```
cmake --preset host-debug
cmake --build --preset host-debug
ctest --preset host-debug --output-on-failure
```

The engine has 8 CTest rows (`abi`, `golden`, `codec`, `encounter`, `store`,
`abi-authority`, `golden-authority`, `generator-negative`). The repository root
gate (`kin-wireless/CMakeLists.txt`) runs this suite alongside `minible` and
`miniuwb`.
