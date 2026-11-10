# KDP v2 — KIN Display Protocol, wire format v2

**Status:** **Shipped / live wire contract (2026-08-13).** v2 is implemented,
wired into the firmware image, and running: `KDP_VERSION 2U`
(`src/kdp_protocol.h:54`), encoder/transport/stream/uplink compiled in and
dispatched from `src/ble_peripheral.c` and `src/app_runtime.c`, v2 fixtures +
parity gate green, live desktop mirror and device→client uplink running.
The iOS mirror is the last client to land. This document remains the frozen
wire contract for the lockstep v2 move — device + desktop + iOS migrate
together; the v1 decoder dies in the same release. Desktop landed first, iOS
last.

KDP v2 is the wire half of Gyrfalcon (see [GYRFALCON.md](GYRFALCON.md)): a
**packet-loss-resistant, stateful-but-recoverable GPU instruction stream** over
BLE. The device sends the drawing commands a sketch issues — not the pixels
they produce — and receives input back. Read alongside
[KDP.md](KDP.md) (v1 record, kept for reference) and
[BLE_MIGRATION.md](BLE_MIGRATION.md) (the parity-gated precedent this follows).

---

## 1. Why v2

v1 is a stateless display list: robust, but it re-describes everything every
frame, has no object identity, no recovery, and no uplink. v2 keeps v1's
hard-won rules and adds the state model + recovery + bidirectional input that a
low-latency wireless render pipeline needs.

**Carried forward from v1 (frozen, unchanged):**

- Little-endian, fixed-width fields, RGB565 colours, signed 16-bit coordinates
  (may fall off-canvas; consumers clip).
- **Drop stale frames, never queue them** — latency bounded by one frame.
- **Degrade structurally, not by special case** — unknown ops skippable,
  missing resource draws nothing, incomplete frame discarded.
- **LOD resource pipeline** (`RES_DECLARE/CHUNK/COMMIT/EVICT`) with JPEG —
  progressive images, `RES_COMMIT` as the render barrier.
- **Glyph atlas convention** — atlas is a resource with `res == font_id`.
- **`TEXT` `(x,y)` is the top-left** of the run, on every consumer.
- Extension range `0xC0–0xFF` carries an explicit `u8` length so any decoder
  can step over ops it does not know.

**What v2 adds:**

1. **State + recovery.** Ops are grouped into sequence-numbered frames; a frame
   gap costs a checkpoint request, never a desync. Clients retain state
   (textures, glyph atlases, images by id) so a checkpoint is a replay of
   recent frames, not a state dump.
2. **Rich GPU-mapped primitives.** Gradient and triangle ops; state ops for
   blend mode and transform. Colours stay inline with draw ops (self-contained
   = loss-tolerant).
3. **Uplink.** Mirror clients send encoder position and button events back to
   the device, reliably, without desync. Input is a first-class channel.
4. **Radio levers.** 2M PHY, max MTU, tuned connection interval — see §3.7.

## 2. Design rules

1. **One op model, two consumers.** The device GPU and the mirror decode the
   same op stream (extends v1's one-draw-call-two-consumers).
2. **Self-contained draw ops.** Colour travels with the op. A dropped op loses
   only that draw. State ops (clip, blend, transform) amortise across many
   draws and are cheap to re-sync.
3. **Frames are the recovery unit.** `frame_seq` + per-frame integrity marker;
   a gap ⇒ `RESYNC_REQUEST`; the device answers with a checkpoint frame. A
   checkpoint is "replay the last N frames of ops", not a state dump.
4. **Retained objects by id.** Images, glyph atlases, fonts persist on the
   client; draw ops reference them. Clients evict under memory pressure; the
   device re-sends on the next miss (v1 rule).
5. **Uplink never queues behind render backpressure.** Input is prioritized on
   the radio and on the device, so a busy renderer cannot delay a button press.
6. **The round mask is the compositor's concern.** The wire is a 240×240
   rectangle; every consumer applies the inscribed-circle mask at compositor
   time. KDP canvas stays `240×240` (`KDP_CANVAS_WIDTH/HEIGHT`).

## 3. Wire format

Little-endian throughout, as v1.

### 3.1 Transport framing (downlink, device → client)

BLE notification header, 6 bytes (~2.4% of a 247-byte ATT MTU):

```
u8 version        = 2
u8 frame_seq      increments per frame, wraps; a client seeing a different seq
                  discards any partial frame in hand (drop-stale, v1 rule)
u8 chunk_index    0-based position within the frame
u8 chunk_count    known up front; the encoder completes a frame before it ships
u8 flags          bit0 FINAL · bit1 CHECKPOINT · bit2 RESYNC (answer)
u8 reserved       = 0
```

- Render only on `FINAL`. A frame without trailing `END_FRAME` is incomplete
  and discarded.
- **`CHECKPOINT`** marks an absolute resync frame (periodic every 30 frames, or
  in answer to a `RESYNC_REQUEST`). It replays the last `KDP_CHECKPOINT_DEPTH`
  frames of ops (default 8) + the current frame, so a late join or a detected
  gap catches up in one frame.
- **`RESYNC`** marks a checkpoint sent in answer to a client request (client
  also gets one on connect, before any live frames).

### 3.2 Opcodes

Core range is the Gyrfalcon op set; lengths are fixed and frozen for v2 (same
rule as v1: never add to the core, never change a length, never reuse a retired
opcode — additions go to the extension range).

| Op | Name | Len | Payload |
|---|---|---:|---|
| `0x00` | `END_FRAME` | 2 | `u16` crc16 of the frame payload (excl. header) |
| `0x01` | `CLEAR` | 2 | `u16` colour |
| `0x02` | `RECT` | 10 | `i16` x, y · `u16` w, h, colour |
| `0x03` | `RECT_ROUND` | 11 | as `RECT` + `u8` r |
| `0x04` | `CIRCLE` | 8 | `i16` cx, cy · `u16` r, colour |
| `0x05` | `LINE` | 11 | `i16` x0, y0, x1, y1 · `u8` width · `u16` colour |
| `0x06` | `TEXT` | 9+n | `i16` x, y · `u8` font, size · `u16` colour · `u8` n · `u8[n]` utf8 |
| `0x07` | `BLIT` | 11 | `i16` x, y · `u16` w, h, res · `u8` alpha |
| `0x08` | `TRIANGLE` | 14 | `i16` x0,y0,x1,y1,x2,y2 · `u16` colour |
| `0x09` | `GRADIENT_LINEAR` | 10+3n | `i16` x0,y0,x1,y1 · `u8` n · stops `(u8 pos, u16 colour)` × n |
| `0x0A` | `GRADIENT_RADIAL` | 8+3n | `i16` cx,cy · `u16` r · `u8` n · stops × n |
| `0x40` | `CLIP` | 8 | `i16` x, y · `u16` w, h |
| `0x41` | `CLIP_RESET` | 0 | — |
| `0x42` | `BLEND_MODE` | 1 | `u8` mode (0 = SRC, 1 = SRC_OVER, 2 = SRC_IN, …) |
| `0x43` | `TRANSFORM` | 36 | 3×3 16.16 fixed matrix (18 × `i16`) |
| `0x44` | `TRANSFORM_RESET` | 0 | — |
| `0x80` | `RES_DECLARE` | 13 | `u16` res · `u8` kind, lod · `u16` w, h · `u8` fmt · `u32` bytes |
| `0x81` | `RES_CHUNK` | 8+n | `u16` res · `u32` offset · `u16` n · `u8[n]` data |
| `0x82` | `RES_COMMIT` | 6 | `u16` res · `u32` crc32 |
| `0x83` | `RES_EVICT` | 2 | `u16` res |
| `0x84` | `FONT_FACE` | 6+n | `u8` font, flags · `u16` weight · `u8` fallback · `u8` n · `char[n]` family |
| `0xC0`–`0xFF` | *extension* | 1+n | `u8` n · `u8[n]` payload |

Reserved for v2.1: `PATH`/Bézier as an extension op with draft layout
`i16 x0,y0 · u8 n · u8 kind (L/Q/C) · segment data` — pinned in the extension
range, safe for any v2 decoder to skip.

**Integrity:** `END_FRAME` carries a CRC-16 of the frame payload. A client
that computes a mismatch discards the frame and requests a checkpoint (it does
not try to repair partial state).

### 3.3 Resources

Unchanged pipeline from v1 (§4 of KDP.md): `RES_DECLARE`/`RES_CHUNK`/
`RES_COMMIT`/`RES_EVICT`, LOD 0 → full, JPEG for full-LOD covers, client rules
(highest committed LOD, never partial, missing draws nothing, evict under
pressure). Kinds: `IMAGE`, `GLYPH_ATLAS`. Formats: `RGB565`, `RGB565A`, `JPEG`,
`PNG` (JPEG/PNG decodable on device from v2.0 via the Gyrfalcon image module —
no more "declared but not decodable").

### 3.4 Uplink (client → device)

Two sub-channels over BLE ATT, chosen to match BLE semantics:

| Channel | BLE mechanism | Op | Payload | Reliability |
|---|---|---|---|---|
| Encoder state | Write Without Response (high-rate, lossy-ok) | `ENC_STATE` | `u8` enc · `i16` position (absolute) | self-healing: periodic + on-change resync, no ACK |
| Buttons | Write Request (reliable, ATT-level ACK) | `BTN_EVENT` | `u8` btn · `u8` state (down/up/click) · `u8` seq | per-write ACK + device echo (§3.5) |

- **Encoder = state-sync.** Absolute position, sent on change and periodically
  (≥4 Hz while changing). Drop one, the next corrects it. Mirrors the physical
  thumb-ring: a knob is a position, not an event.
  The position is a **free-running signed i16** — the ring has no ends. The
  desktop keeps its position inside the i16 range (wrapping mod 65536 is
  invisible on the dial: 65536 detents is exactly 4096 revolutions at
  resolution 16), so a long continuous scrub never pushes the truncated value
  across the boundary mid-stream, which would look like a huge opposite-
  direction jump on the device.
- **Item count is device-owned.** ENC_STATE carries only `[enc][i16 position]`
  — there is no count on the wire (frozen). The device publishes the size of
  its own list through `kin_input_set_item_count()` (track list, or a fixed
  demo count when no list exists) so selection wraps against what the panel
  actually shows. Selection is derived on the device as
  `position mod item_count` with a negative fix — a ring has no ends, and
  `kin_input_item_count()` is never the init default of 1 in the live path.
- **Buttons = event-stream.** Discrete, so each press is a sequenced event.
  `seq` wraps; the device echoes applied seqs back (§3.5) so the client can
  detect a lost write and replay.
- **Capability descriptor.** On connect the device sends `INPUT_DESC` (extension
  op, downlink): `u8` encoders · `u8` buttons · `u8` flags (virtual/physical) ·
  encoder resolution. The EVB's virtual inputs are configurable through this —
  number and type of buttons is a descriptor, not a firmware constant.

### 3.5 Input echo (no desync)

The device echoes its own input state to the client as a downlink extension op
`INPUT_STATE` (`u8` enc · `i16` position · `u8` pressed_mask · `u8` last_btn_seq
applied). The mirror renders the *device's* input state (so its virtual controls
match the panel) and this doubles as the button ACK channel. Remote input and
local input converge in the same input pipeline on the device, so the panel and
the mirror cannot disagree about what was pressed.

### 3.6 Recovery contract

1. Client keeps the last `KDP_CHECKPOINT_DEPTH` complete frames.
2. On a `frame_seq` gap, CRC mismatch, or incomplete frame: discard, request
   `RESYNC_REQUEST` (uplink control write), render nothing for that frame.
3. Device answers with a `CHECKPOINT|RESYNC` frame replaying recent ops.
4. Device emits a `CHECKPOINT` every 30 frames and one immediately on connect.
5. A late-joining client renders the first checkpoint, then live frames.

Worst-case recovery is one frame-time + one RTT; steady-state overhead is
~2.4% header + ~3% checkpoints.

#### 3.6.6 Sequence ordering — the rules that keep the mirror unstuck

`frame_seq` is **uint8_t** and the device increments it on every *submitted*
frame (`kdp_transport.c` `begin_frame`), so it wraps 255 → 0 roughly every
256 frames. Three rules follow, each of which was a live-mirror stall before
it was written down:

1. **The stale gate must be wrap-aware.** "Newer" is
   `(int8_t)(seq - last_completed_seq) > 0`, not `seq > last_completed_seq`.
   The naive form pins `last_completed_seq` at 255 at the first wrap and
   rejects every frame thereafter — permanently, because the gate only
   advances on a frame that passes it.

2. **A `CHECKPOINT` is never subject to the stale gate.** It carries absolute
   state and ends with its own CRC, so rendering one can never corrupt the
   canvas whatever its seq says — and it is the *only* route back from a
   desynchronised sequence. Dropping it discards the exact frame that would
   restore agreement.

3. **A long stale run requests a checkpoint.** After
   `KDP_V2_STALE_RESYNC_THRESHOLD` (128) consecutive rejections the client
   sets `resync_pending`. Nothing else notices a stale run — no gap, no CRC
   failure, no incomplete frame — so without this the stall is *silent* and
   every status counter reads healthy while the mirror is frozen.

**The device must not restart `frame_seq` mid-stream.** `kdp_stream_set_mtu()`
re-initialises the transport and is called on *both* `CONNECTED` and
`MTU_UPDATED`, so it carries the sequence across the re-init rather than
letting the memset restart it at 0. An MTU change resizes chunks; it does not
start a new stream. A backwards jump under a live client costs up to ~127
frozen frames even with rules 1–3 in place.

**Failure signature to recognise:** `presented` frozen at a fixed number,
`chunks` climbing, `synced=yes`, `incomplete=0`, `resync=0`. Everything looks
healthy because the client is not failing — it is *refusing*. The end-to-end
regression is `tests/test_kdp_device_to_client.c`, which drives the device's
own encoder/transport/checkpoint scheduler into the real client past the wrap;
single-sided tests cannot see any of this.

### 3.7 Radio levers

- Negotiate **LE 2M PHY** on connect (controller supports it — RE features
  bitmap `0xFF 79 FF FF BE 19 00 00`), fall back to 1M.
- Max ATT MTU 247 / data length extension, connection interval 15–30 ms,
  latency 0, supervision timeout 600 (existing `ble_peripheral.c` config,
  unchanged).
- KDP chunks on the existing notify characteristic (`…1003`); uplink writes on
  a new write characteristic (`…1004`); input echo rides the same notify stream.

Bandwidth budget (30 fps): render ~200 B/frame = 48 kbit/s; checkpoints ~6
kB/s; uplink encoder ~100 B/s; buttons negligible. Still ~10× inside a 2M-PHY
link.

**The bandwidth budget is not the binding constraint — the notify cadence is.**
ns-ble sends exactly **one chunk per notify-timer expiry**
(`ns_ble_handle_indication_timer_expired` restarts the timer after a single
`AttsHandleValueNtf`), so `AP510_KDP_NOTIFY_PERIOD_MS` is a hard throughput
ceiling of `1000/period` chunks per second regardless of what the radio could
carry. Two constants therefore set how responsive the mirror feels:

| Constant | Current | Effect |
|---|---|---|
| `AP510_KDP_NOTIFY_PERIOD_MS` (10) | 10 ms | 100 chunks/s ceiling; a ~39-chunk checkpoint drains in ~390 ms |
| `KDP_CHECKPOINT_INTERVAL` (90) | 90 frames | one checkpoint per ~3 s at 30 fps |

A live frame may never supersede an in-flight checkpoint (§3.6, enforced in
`kdp_stream.c`), so every checkpoint is a window in which the mirror shows
nothing new: ~390 ms out of every ~3 s — **the mirror is frozen ~13% of the
time**, which reads as general unresponsiveness rather than as a stall.

Lowering the period further was **measured on air** and is not available: at
4 ms (250 chunks/s, freeze ~5%) the stream **wedged the CM4 BTDM core 3/3
sessions** (10–11 controller resets each — `docs/BLE_RADIO_RECOVERY.md` §6.5).
Working theory: IPC TX pool exhaustion — `h4tl_write` drops an HCI event on
`-ENOBUFS` with no retry. The period is pinned at 10 ms until that
controller-side fault is understood. `ns_ble_send_value()` has no back-pressure,
so a period the radio cannot drain silently loses chunks → incomplete frames +
resync churn.

**The ceiling dies with ns-ble (2026-08-14 decision).** miniBLE owns the notify
path, so P1 requires it to drain **multiple chunks per connection event**
(instead of one per timer expiry) and to add **back-pressure** (throttle, not
silently drop, when the radio cannot drain). A checkpoint must drain in one
connection event, not ~39 timer expiries. See `docs/LATENCY.md`.

### 3.8 Virtual encoder sensitivity (desktop ↔ device agreement)

The device reports `INPUT_DESC … encoder_resolution` = **16 detents per
revolution** (`KDP_UPLINK_DESC_ENCODER_RESOLUTION`), matching the physical
thumb-ring. The desktop maps input to detents so one detent moves the
selection by exactly one item:

- **Scroll wheel notch → 1 detent** (one item per notch; 3 detents felt too
  aggressive on hardware).
- **Drag → 1 detent per 6 px** (a deliberate scrub; a full ring sweep ≈ 96 px
  ≈ one physical revolution).
- Both paths accumulate fractional detents — `GetMouseWheelMove()` returns
  fractional values under macOS smooth scrolling / momentum, and
  `GetMouseDelta()` is a per-frame delta. Truncating either makes slow
  movement dead (always 0) or jumpy (whole detents at once); keeping the
  remainder means a full notch lands exactly its detents whether it arrives in
  one frame or several.

Sending raw pixel deltas (1 px = 1 detent) made the wheel wildly
oversensitive — a 20 px drag was more than a full revolution.

**One resolution, one angle.** The dial visualisation divides the position by
the *same* `encoder_resolution`, so one dial turn = one ring turn = 16 items.
That only holds if there is exactly one value in play: the client seeds
`input_resolution` with `KDP_V2_ENCODER_RESOLUTION_DEFAULT`, which must equal
the device's `KDP_UPLINK_DESC_ENCODER_RESOLUTION` (asserted in
`tests/test_kdp_device_to_client.c`), and `INPUT_DESC` then *confirms* it
rather than repairing it. A second, different fallback is not a cosmetic
default — it is a dial that turns at the wrong ratio for every frame before
the descriptor arrives, and forever if the descriptor is ever missed. A 1024
placeholder against the device's 16 made the desktop dial turn 64× slower
than the ring.

**The device is authoritative.** `ENC_STATE` is absolute state-sync and the
device echoes what it applied (§3.5), so outside a gesture the desktop adopts
the echoed position whenever the two disagree. Without that, any divergence —
a dropped uplink write, a reconnect that reset the device's position, the
physical ring turned on the device — persists forever, because the local
position free-runs. Adopting is safe precisely because the message is absolute
rather than incremental: re-sending the device's own value is a no-op on the
device.

### 3.9 The drain watchdog — a frame nobody reads is a blockage

§3.6 establishes that a live frame must never supersede an in-flight
checkpoint. That rule is correct while the checkpoint is being sent, and a trap
when nothing is sending it.

Nothing pumps `kdp_stream_next_chunk()` except the GATT notify callback, and
`ns_ble` only starts that callback's timer when a client writes the CCC to
enable notifications. So between "advertising" and "a client actually
subscribed" — which includes the entire time the device sits idle on a desk —
the transport holds a checkpoint that cannot go anywhere, and every frame the
device draws is dropped in its favour. Measured on hardware:

```
[INFO] frame 660: kdp drop 0 / complete 0 / cp-drop 567, ble conn 0
[INFO] frame 690: kdp drop 0 / complete 0 / cp-drop 597, ble conn 0
```

`cp-drop` climbing by exactly 30 per second, one per rendered frame without a
single exception, from four seconds after boot, unbounded.

The dropped pixels are not the damage — nobody is watching. The damage is that
`history_record()` only runs for frames that are actually **submitted**. A
stream jammed this way stops recording history, so the checkpoint a client
eventually receives replays state frozen at the moment of the jam rather than
anything recent: the mirror connects and shows a stale screen.

**The rule.** `kdp_transport_t.chunks_emitted` is monotonic and advances only
when something actually takes a chunk, which makes it the one available answer
to "is anybody reading this stream?". (`chunk_index` cannot serve: it restarts
at 0 every frame, so a stream that submits a frame per tick and sends nothing
looks identical to one draining perfectly.) If it has not moved for
`KDP_STREAM_DRAIN_STALL_FRAMES` — 30, one second at 30 fps — then:

1. periodic checkpoints stop being scheduled at all (a checkpoint that cannot
   be delivered costs every live frame behind it, so the cheapest fix is not to
   create it); and
2. a checkpoint already in flight is **abandoned** on the next frame, letting
   live frames — and history recording — resume.

An explicitly requested checkpoint (connect, resync) is still always built:
those exist precisely because a client is arriving. It just cannot jam the
stream any more.

The abandoned checkpoint is deliberately **not** re-armed. Re-arming would queue
a replacement that stalls identically, once per frame, forever. Instead the
re-arm happens when the drain *resumes* — the moment a subscriber appears is
exactly when a checkpoint is owed, and that subscriber has no absolute state.

One second is safe against a slow-but-live link: the notify timer fires every
`AP510_KDP_NOTIFY_PERIOD_MS` and takes a chunk on every expiry, and
`ns_ble_send_value()` has no back-pressure to stall it. A full second of zero
chunks means nobody is listening, not that the link is busy.

Measured, 200 frames rendered with nothing draining:

| | frames dropped for a checkpoint |
| --- | --- |
| before | 199 (every frame, unbounded) |
| after | 29 (the stall threshold, then it stops) |

`kdp_stream_frames_abandoned_undrained()` counts the abandonments. It is
expected to tick over whenever the device runs with no subscriber; climbing
while a client is connected and streaming means chunks are not reaching the
notify path, which is a different bug.

## 4. Versioning

- `KDP_VERSION` → `2`. The v1 opcode table is retained in KDP.md as reference
  only; the shipped decoder is v2-only (lockstep).
- `kdp_op_payload_length()` in `src/kdp_protocol.h` is the shared walk — every
  port must match it exactly (v1 rule, unchanged).
- New/changed files:
  - `src/kdp_protocol.h` — v2 opcodes + length table
  - `src/kdp_encoder.c` — v2 ops (gradient, triangle, transform, blend)
  - `src/kdp_transport.c` — 6-byte header, checkpoint/resync
  - `src/kdp_stream.c` — frame arenas, checkpoint scheduler
  - `src/kdp_uplink.c/.h` (new) — encoder/button decode → input pipeline
  - `desktop/` — v2 decoder + mirror (first client)
  - `ios/KDPKit` — v2 decoder (last client, after desktop parity)

## 5. Acceptance criteria (non-negotiable)

- A dropped chunk costs one frame; a detected gap costs one checkpoint round
  trip; never a silent desync.
- Encoder round-trips byte-exact against fixtures (`tests/fixtures/kdp_v2/`).
- Desktop mirror renders fixtures pixel-identically to the device software
  rasteriser before any iOS work starts.
- Uplink: 1000 simulated button presses, zero lost under load; encoder state
  converges after a drop within one resync period.
- `make test` green under ASan/UBSan; `ble-hil-test` green at the parity gate.
