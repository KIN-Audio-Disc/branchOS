# StreetPass adapter (Phase 1, offline-first)

`src/streetpass_adapter.h` / `src/streetpass_adapter.c` expose the portable
`kin-streetpass/1` codec, encounter state machine and A/B generation peer store
from `FIRMWARE/kin-wireless/streetpass/` behind a transport-neutral interface.
There is no radio, HCI, pin or wire access in the adapter.

## Hardware boundary — PAwR absence

`docs/STATUS.md:179-187` records that the installed Apollo510L BTDM v1.4.0 has
**NO PAwR**: LE feature bit 5.2 = 0 and no PAwR HCI handlers
(extended/periodic adv and BIG/ISO are present; `0x2069`–`0x206C` are ISO/BIG
system-table commands, not PAwR). Therefore:

- `streetpass_adapter_pawr_open()` and `streetpass_adapter_submit()` with
  `transport = SP_TRANSPORT_PAW_R` (1) always return refusal 2
  `PAWR_TRANSPORT_UNSUPPORTED` without touching the controller.
- Phase 1 claims **no on-device RF, HIL, flash, battery or power result**.
- Real PaWr needs a vendor-signed BLE 5.4 controller plus owner-run
  flash/HIL/RF work (`KIN-AGENTS/docs/ADR/0010-streetpass-pawr.md` §10).

## Transports in Phase 1

| `transport` | Name | Adapter behaviour |
|---|---|---|
| 1 | `SP_TRANSPORT_PAW_R` | Refusal 2 `PAWR_TRANSPORT_UNSUPPORTED`, no RF |
| 2 | `SP_TRANSPORT_PERIODIC_ADV_LITE` | Portable chunk/frame path; chunk-0-only legacy fallback names refusal 6 `PARTIAL_PROFILE` |
| 3 | `SP_TRANSPORT_OFFLINE_FILE` | Host-side offline file path for `.kin` / `SHARE-BUNDLE` `user.delta.json` bytes (`"streetpass_avatar_hex"`), or raw COBS Avatar bytes |

The offline extractor is **not** a `.kin` container parser: the share bundle
and `manifest.json` stay the authority, `noNewGlobalId` holds, no second
profile/history DB is created, and birthday/region PII is never logged.

## Consent and refusals

Birthday (bit3) and region (bit4) default OFF; every field is gated by its own
consent bit at encode and receive time. All 9 named refusals (`0..8`) from
ADR 0010 §7 are surfaced through `streetpass_adapter_refusal_name()` and the
`refusals[]` output array; none is swallowed or translated into silent `NONE`.

## Gate

`make ci` registers two host CTest rows (`streetpass_adapter`,
`streetpass_offline_file`) alongside the 71 baseline rows (73 total).
