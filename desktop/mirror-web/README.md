# KIN Connect Mirror

Chromium Web Bluetooth PWA for the branchOS KDP v8 display mirror. Software-only
offline portion; **no board, no live BLE claim, no flash/HIL**.

## Wire contract

| Item | Value | Authority |
|---|---|---|
| Advertised name | `KIN Media` | `src/ble_ids.h:21` |
| KDP service | `19b10000-0000-537e-4f6c-d104768a1214` | `src/ble_ids.h:26` |
| KDP chunk (notify) | `19b10000-1003-537e-4f6c-d104768a1214` | `src/ble_ids.h:45` |
| Uplink (write / write-no-rsp) | `19b10000-1004-537e-4f6c-d104768a1214` | `src/ble_ids.h:50` |
| Chunk header | 6 B: version, frame_seq, chunk_index, chunk_count, flags, reserved | `src/kdp_transport.c`, `docs/KDP.md` |
| Chunk payload | `ATT_MTU - 3 - 6` bytes | `src/kdp_stream.c` |
| END_FRAME CRC | CRC-16/CCITT-FALSE (`0x1021`, init `0xFFFF`), check `0x29B1` for `"123456789"` | `desktop/kdp_decoder.c` |
| Opcodes/lengths/offsets | Pin v8, 35 rows | `src/kdp_protocol_table.inc` |
| Uplink | `0x00` RESYNC, `0x01` ENC_STATE, `0x02` BTN_EVENT (4 B) | `src/kdp_uplink.h` |

`frame_seq` is authoritative for reassembly; there is no FINAL bit (a frame
completes when `chunk_index + 1 == chunk_count`). CHECKPOINT/RESYNC ride the
`FONT_FACE` signal op inside the CRC (`0x84`, font `0xFF`, flag bits `0x08` /
`0x10`). A checkpoint exempt from the stale-seq gate renders from a blank
canvas. Web Bluetooth does not expose negotiated ATT MTU — diagnostics show an
**inferred** MTU from observed notification lengths (`chunk.length + 3`).

## Files

- `index.html`, `styles.css`, `manifest.webmanifest`, `sw.js` — installable PWA shell.
- `src/wire.js` — pin-derived constants, CRC-16/CRC-32, chunk header, dialect op walk, command decode.
- `src/renderer.js` — port of `desktop/kdp_client.c` (240×240 RGB565 rasteriser, resources, fonts, clip/style/transform, round mask).
- `src/client.js` — port of `desktop/kdp_client.c` reassembly, history/checkpoint/resync and uplink encoding.
- `src/ble.js` — Web Bluetooth GATT subscribe/write.
- `src/main.js` — 30 Hz canvas present, virtual ring/button, diagnostics.
- `tests/` — Node golden tests (`node --test desktop/mirror-web/tests/*.test.mjs`).

## Serve locally

```sh
cd /Volumes/SanDisk/KIN/FIRMWARE/branchOS/desktop/mirror-web
python3 -m http.server 8123
# open http://localhost:8123 in Chromium (secure context)
```

## Verification status

`make ci` + `node --test desktop/mirror-web/tests/*.test.mjs` verify the
software path: committed KDP v8 fixtures decode byte-exact to the committed
240×240 golden PPMs, v8 conformance vectors pass CRC/op walk, chunk reassembly
and checkpoint/resync work across MTUs, and uplink messages round-trip.

**Live Chromium acceptance (real `KIN Media` advertising, notify stream,
virtual input echoed by the board) is NOT RUN**: blocked on
`branchos.kdp-ble-pipe` (owner board). No live BLE claim is made here.
