# StreetPass adapter and PAwR transport

`src/streetpass_adapter.h` / `src/streetpass_adapter.c` expose the portable
`kin-streetpass/1` codec, encounter state machine and A/B generation peer store
from `FIRMWARE/kin-wireless/streetpass/` behind a transport-neutral interface.
There is no radio, HCI, pin or wire access in the adapter itself.

## Controller boundary — PAwR is present

`docs/STATUS.md` records the corrected controller evidence: the installed
Apollo510L BTDM v1.4.0 implements BLE 5.4 PAwR in both roles. The LE feature
bitmap `FF 79 FF FF BE 19 00 00` has byte 5 = `0x19`, setting bits 43
(advertiser) and 44 (scanner); the host LE command table at `0x5bca8` maps
`0x2082`–`0x2086` to the PAwR handlers (`0x22b60`, `0x2474c`, `0x247c8`,
`0x25f8c`, `0x22800`). The earlier "bit 5.2 = 0 / no handlers" reading checked
bit 42 and the ISO/BIG table (`0x2069`–`0x206C`), not PAwR.

The adapter remains radio-free and has an explicit binding switch:

- unbound (`streetpass_adapter_init` default): `streetpass_adapter_pawr_open()`
  and `streetpass_adapter_submit(transport=1)` return refusal 2
  `PAWR_TRANSPORT_UNSUPPORTED`, no controller call;
- bound (`streetpass_pawr_init`): PaWr opens and transport=1 flows through the
  portable encounter state machine;
- `src/streetpass_pawr_minible.c` binds the ops table to the miniBLE PAwR
  commands (`mini_ble_pawr_*`), whose host encoders/parsers are covered by
  `tests/test_miniBLE.c`.

Phase 1 host tests and the software build still make **no on-device RF, HIL,
flash, battery or power claim**; owner-run flash/RTT is what proves the radio.

## Transports

| `transport` | Name | Behaviour |
|---|---|---|
| 1 | `SP_TRANSPORT_PAW_R` | Refusal 2 when unbound; when bound, PAwR subevent broadcast / sync + response-slot reassembly of full `kin-streetpass/1` chunks |
| 2 | `SP_TRANSPORT_PERIODIC_ADV_LITE` | Portable chunk/frame path; chunk-0-only legacy fallback names refusal 6 `PARTIAL_PROFILE` |
| 3 | `SP_TRANSPORT_OFFLINE_FILE` | Host-side offline file path for `.kin` / `SHARE-BUNDLE` `user.delta.json` bytes (`"streetpass_avatar_hex"`), or raw COBS Avatar bytes |

The offline extractor is **not** a `.kin` container parser: the share bundle
and `manifest.json` stay the authority, `noNewGlobalId` holds, no second
profile/history DB is created, and birthday/region PII is never logged.

## PAwR firmware surface

`src/streetpass_pawr.c` is the injectable broadcaster/scanner core (profile →
chunks → PAwR subevents; incoming report/response bytes → delivery on
transport=1). `src/streetpass_pawr_console.c` is the RTT console surface wired
to the miniBLE event callback and weak console hook:

- `pawr adv` — broadcast the local Avatar chunks on a PAwR periodic train;
- `pawr scan <aa:bb:cc:dd:ee:ff> [sid]` — sync to a peer train, receive
  subevents and answer one response slot with local chunks;
- `pawr off`, `pawr status` — stop or print mode, sync handle, counters.

The console prints HCI/event outcomes to RTT channel 0; it does not claim a
radio result until the owner flashes the image and runs it on the board.

## Consent and refusals

Birthday (bit3) and region (bit4) default OFF; every field is gated by its own
consent bit at encode and receive time. All 9 named refusals (`0..8`) from
ADR 0010 §7 are surfaced through `streetpass_adapter_refusal_name()` and the
`refusals[]` output array; none is swallowed or translated into silent `NONE`.

## Gate

`make ci` registers three host CTest rows (`streetpass_adapter`,
`streetpass_offline_file`, `streetpass_pawr`), and `tests/test_miniBLE.c`
covers PAwR HCI encoders and LE Meta event decoding.
