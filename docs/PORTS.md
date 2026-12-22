# The platform port contract

Authoritative for: **which ports this template offers to `leafOS`, what each
one is, and what proves it.** If a section here and the code disagree, this
document is wrong and gets fixed in the same change — never silently
([OS_MODEL](../leafos/docs/OS_MODEL.md) states the same rule for its own docs).

`leafOS` is the OS: a pure integer state machine plus `gyrfalcon`, with **no
clock, no heap, no IO and no vendor SDK** ([OS_MODEL.md:19](../leafos/docs/OS_MODEL.md)).
Everything with a device on the other end of it is a *port*, and the ports live
here: "platform/ ticks · panel flush · input · audio · art · trace · mirror"
([OS_MODEL.md:25](../leafos/docs/OS_MODEL.md)). This repository is that
`platform/`.

## 0. The rule this document exists to keep

> **A port is present only when a file implements it and a named test proves
> it.** A port that has no test is a claim.

This workspace has paid for that rule three times. `tests/host/CMakeLists.txt`
is the manifest (audit F-10) and `ctest` is the gate, so every "proven by" row
below names a ctest **test name**, not a file path — the name is what
`ctest --test-dir build/host-tests` prints, and an unregistered test vanishes
without making anything red.

    cmake -S tests/host -B build/host-tests -G Ninja
    cmake --build build/host-tests
    ctest --test-dir build/host-tests

Three things are deliberately *not* in this document: the guest input ABI
(§7 — it is decided there and nowhere else), the list of bindings that have no
test (§8 — kept explicit so nobody reads this file as "all six are proved"), and
leafOS's internal contracts. Two repositories, two sets of docs; this one never
restates theirs, it cites the line.

## 1. `storage/littlefs` — persistence

**What the platform offers.** One littlefs instance over a block-device
vtable, with no heap: `kin_blockdev_io_t` (`src/storage_lfs.h:240-246`, geometry
at `:233-238`), `kin_lfs_format`/`mount`/`unmount`/`mounted`
(`:283-294`), the write-once catalog and append-only log
(`:305-350`), and the streaming primitive `kin_lfs_file_size` +
`kin_lfs_stream_open`/`seek`/`read`/`close` (`:386-407`). Implementation:
`src/storage_lfs.c`. The medium is bound in `src/storage_emmc.c` (eMMC through
`nsx-emmc`, geometry discovered from the medium, boot mount of the catalog).

Two rules are enforced against the device's own directory rather than by
convention: a second `kin_lfs_catalog_write` returns
`KIN_LFS_ERR_READONLY` (`src/storage_lfs.c:477-481`), and the log has no seek,
overwrite or delete (`src/storage_lfs.h:100-104`).

**What leafOS expects.** Nothing from this file's API — leafOS's core must not
have IO at all (`OS_MODEL.md:19`, `:31`) and no allocation after init
(`OS_MODEL.md:44`). What leafOS *does* own is one durable noun: the device save
state, the `LK01` blob, which is 46 bytes in a 64-byte static scratch
(`include/leafos/leafos_wasm.h:45-46`, authority row at `OS_MODEL.md:68`). The
core hands those bytes out; persisting them is this port's job.

**The binding.** One `kin_lfs_log_append` record per committed blob
(`src/storage_lfs.h:335`: the append returns `KIN_LFS_OK` only after the record
is committed), read back by index with `kin_lfs_log_read` (`:350`). A torn
record is `KIN_LFS_ERR_TORN` — absent, never half-valid (`src/storage_lfs.h:78`, `:140`), which is
the "bounded · sticky · observable" shape `OS_MODEL.md:52` asks for.

**Proven by.** `storage_lfs` (`tests/host/test_storage_lfs.c`),
`storage_powercut` (`tests/host/test_storage_powercut.c` — fails the Nth write of
a burst for every N and remounts), `storage_nand_geometry`
(`tests/host/test_storage_nand_geometry.c` — 4 KB page on a 128 KB block, the
product medium, mount/write/remount/read), `storage_emmc`
(`tests/host/test_storage_emmc.c` — the vtable bound to a stub medium with a
deliberate partition offset).

## 2. `catalog_mount` — the catalogue the device is given

**What the platform offers.** A bounded, windowed reader for a pica v3 pack
(`KIN_CATALOG_VERSION` 3; v2 packs are refused with `KIN_CATALOG_ERR_VERSION`):
`kin_catalog_io_t` (`src/catalog_mount.h:198-202` — read + capacity, and
deliberately no write or erase), `kin_catalog_mount`/`unmount` (`:236`, `:239`),
and row/string access by index (`:273-285`). The wire constants are mirrored
from pica — including the single 12-byte `AUDIO` frame (`0x000A`) — and
`_Static_assert`ed against pica's own header whenever it is on the include path
(`src/catalog_mount.h:86-166`); the host build probes for it
(`tests/host/CMakeLists.txt:243-260`), and when present the configure line
reports it. Absent a pica header, the mirrored constants are the authority.

Implementation: `src/catalog_mount.c` — the mount, the row decode and the string
table, with no write path in it at all.

**What leafOS expects.** leafOS never decodes a catalogue: it holds **ids**
only, and "art and resources | `platform/` art store" is the authority row
(`OS_MODEL.md:69`), with `platform/` named as the owner of "art" and "mirror"
(`OS_MODEL.md:25`). The pack format itself lives in the library that owns it
([docs/README.md](README.md)) — this repository reads it and never restates
it.

**The binding.** `kin_catalog_row_at` fills a `kin_catalog_row_t` with the
record's element/label/art ids in the pack's own number space
(`src/catalog_mount.h:251-262`); those ids are what a leafOS app would address.
The audio half of the same pack is resolved by §3, so one pack yields both id
spaces.

**Proven by.** `catalog_mount` (`tests/host/test_catalog_mount.c` — two
committed wire-v3 fixtures, the shipped seed pack with ten explicit 12-byte MP3
`AUDIO` frames and the NONE pack with core `audio_asset` 0, each exercising a
different branch). Cross-checked by `asset_store` (which mounts the seed pack
and takes an id from the pack rather than inventing one) and by `storage_emmc`
(the boot-time mount of a real pack through the real reader).

## 3. `asset_store` — the art/audio store

**What the platform offers.** An id → bytes resolver over §1's stream
primitive: `kin_asset_store_bind` / `kin_asset_manifest_count` /
`kin_asset_lookup` / `kin_asset_verify` / `kin_asset_read_begin` / `read` /
`read_end` (`src/asset_store.h:199-255`), with `/audio.index` fixed at a 16-byte
header plus 40-byte entries (`src/asset_store.h:122-124`) and the content key
`audio/<64 lowercase hex>.mp3` (`src/asset_store.h:1-20`). Implementation:
`src/asset_store.c`; it calls **no** littlefs function directly — storage access
is the `kin_lfs_*` API (`src/asset_store.h:20-25`), which is what makes the same
module run over the host RAM fake and over eMMC.

The art half of the same port — cover images addressed by the pack's art ids —
is `src/cover_art.c`.

**What leafOS expects.** Ids, no pointers, no tables in RAM: "a sketch never
holds device memory and never sees a device pointer" and "LOD policy (which
level, when to escalate, when to stop) is a port concern"
([ABI.md:55-63](../leafos/docs/ABI.md)); the authority row is the same
`OS_MODEL.md:69`. leafOS's core therefore never learns a path — it learns that
id 0 means "no audio" and that a refusal is named.

**The binding.** `id` → `kin_asset_t` (digest, size, stream length) by binary
search over the on-media manifest, then a streamed read through the caller's
page-sized buffer (`kin_asset_stream_buffer_bytes`, `src/asset_store.h:184`).
Every refusal is a named status — `KIN_ASSET_ERR_NO_INDEX`, `_ID_ZERO`,
`_UNKNOWN`, `_NOENT`, `_SIZE`, `_BUFFER`, `_RANGE`, `_IO`
(`src/asset_store.h:57-67`) — and the name is what the device prints
(`kin_asset_status_name`), so the panel and a log cannot disagree.

**Proven by.** `asset_store` (`tests/host/test_asset_store.c`),
`cover_art` (`tests/test_cover_art.c`).

## 4. `i2s_out` — the audio output path

**What the platform offers.** The clock arithmetic and the DMA ring, both
hardware-free by construction (`src/i2s_out.h:1-20`): the sample-rate plan
`i2s_out_plan_clock` / `i2s_out_plan_clock_integer_only` (`:152-157`), the
register words `i2s_out_register_values` (`:175`) and `i2s_out_build_config`
(`:185`), the four-function HAL boundary (`:196-211`), and the runtime
`i2s_out_init`/`start`/`stop`/`write`/`dma_event`/`ready`/`queued_frames`/
`free_frames`/`underruns`/`frames_silenced`/`half_buffer` (`:236-263`).
Implementation: `src/i2s_out.c` — the plan, the register words and the ring;
the HAL vtable is the only hardware in it. Geometry is stated, not implied:
48 kHz, 2 channels, 16 bit (`:39-41`), a 128-frame DMA half (`:46`), a
1024-frame application ring (`:50`).

**What leafOS expects.** Audio is a port and `leafOS` has no audio at all: its
`HAL ports` row lists `port_audio_push` among ports for which "no such module
exists in the tree" ([LEAFOS.md:184-189](../leafos/docs/LEAFOS.md)), and the
cost field `audio_margin` is documented as "no audio path yet"
([LEAFOS.md:105](../leafos/docs/LEAFOS.md)). So the expectation today is one
number — the DMA deadline headroom — and nothing else. This port is **ahead of**
leafOS, and this document says so rather than implying a consumer exists.

**The binding.** `audio_service.c`'s built-in output backend calls
`i2s_out_write` with interleaved stereo frames and reads readiness from
`i2s_out_ready`; the codec half is §5. DMA completion arrives as
`NATIVE_EVENT_I2S_HALF`/`_FULL` and is delivered through the existing bounded
mailbox names (`i2s_out_dma_event`, `src/i2s_out.h:256`), so the ring has one
ISR-side writer and one task-side reader and no new transport.

**Proven by.** `i2s_ring` (`tests/host/test_i2s_ring.c` — the 48 kHz plan is
exact through the NCO, the integer-only ladder cannot reach 48 kHz, ring wrap
and order, short write when full, underrun counted and silenced, the
`audio_service` binder and its readiness rule), `audio_pipeline`
(`tests/test_audio_pipeline.c` — the service driving this backend).

## 5. `aic3204` — the codec

**What the platform offers.** The codec is programmed, never abstracted: a
fixed ordered register sequence replayed byte for byte through a **two-function**
hardware boundary, `aic3204_i2c_hal_t` = `select_page` + `write_reg`
(`src/aic3204_i2c.h:120-128`), driven by `aic3204_i2c_run_sequence` /
`aic3204_i2c_init` (`:150-159`). The divider planning is separate and pure
(`aic3204_plan_dividers`, `:184`), and the applied image can be decoded back for
review (`aic3204_decode_image`, `aic3204_image_fs_hz`,
`aic3204_image_resource_class`, `:212-219`). Implementation:
`src/aic3204_i2c.c`; the tone path is `src/aic3204_dsp.c`,
`src/aic3204_peq.c`, `src/aic3204_djm_eq.c`.

**What leafOS expects.** The same as §4: nothing yet. `LEAFOS.md:184-189`
records that no audio module exists, so this port's contract with leafOS is
future work, not a binding that can be described as present.

**The binding.** `audio_service_init` supplies the two I2C primitives from the
board's I2C driver and calls `aic3204_i2c_init`; `AIC3204_MCLK_HZ` (12 MHz,
`src/aic3204_i2c.h:45`) is the same clock §4's register words program on
`I2S0_MCLK_OUT`, and the codec's DAC modulator limits (`:52-53`) are what the
divider plan is searched against. The live output init then calls
`aic3204_eq_apply_preset()` (`src/audio_eq.c`) with the id chosen by
`audio_service_set_output_eq_preset()`: one authority (`src/audio_dsp.c`) and
one register-frame builder, no second EQ curve. That shared clock is still the
whole coupling between §4 and §5, and it is a constant on both sides rather
than a negotiated value.

**Proven by.** `aic3204_regs` (`tests/host/test_aic3204_regs.c` — the sequence
replayed in order against a fake I2C, decoded into a register file, the divider
tables checked against the arithmetic, a failed write stopping the sequence,
unreachable rates reported not hidden), `audio_dsp`
(`tests/test_audio_dsp.c` — PEQ/DJM coefficient builders), `audio_pipeline`
(`tests/test_audio_pipeline.c` — the codec as the service's output backend),
`audio_eq_wiring` (`tests/host/test_audio_eq_wiring.c` — known preset frames,
unknown id with zero writes, byte-identical re-apply, live init emitting the
same frames with the AUDA1777 backend still bound). Register-level proof only:
no hardware or audible claim.

## 6. `ble_mini_host` — the transport (KDP mirror + input uplink)

**What the platform offers.** `ble_mini_host_init` and `ble_mini_host_poll`
(`src/ble_mini_host.h:30`, `:37`), over the miniBLE stack in `ports/miniBLE/`
(HCI/GATT/SMP/LE-Audio), the KDP drain `src/ble_mini_kdp.c`, the stream
`src/kdp_stream.c` / `src/kdp_transport.c`, the uplink decoder
`src/kdp_uplink.c`, and the device input authority `src/kin_input.c`. The
advertised identity is single-sourced: `BLE_MINI_HOST_NAME` is
`AP510_BLE_DEVICE_NAME` = `"KIN Media"` (`src/ble_mini_host.h:15`,
`src/ble_ids.h:26`), advertised every 100 ms
(`src/ble_mini_host.h:16`).

**What leafOS expects.** The `mirror` port (`OS_MODEL.md:25`) and no more: the
KDP/BLE display transport is listed among the things that do not exist in
leafOS's tree ([LEAFOS.md:189](../leafos/docs/LEAFOS.md)). leafOS's own mirror
surface is stated on its side — `lk_sketch_frame()` returns "the bytes of the
last CLOSED segment — the KDP / mirror surface"
([leafos_sketch.h:229-234](../leafos/include/leafos/leafos_sketch.h)) — so this
port is ahead of leafOS too, and §8 records the one thing that is *not* bound
between them.

**The binding.** Out: one KDP frame encoded by `kdp_stream` is drained in a
single `ble_mini_kdp_drain` pass as ATT Handle Value Notifications on the KDP
chunk characteristic, with a never-drop gate when there is no subscriber and
back-pressure that keeps the remainder. In: `KDP_UPLINK_OP_ENC_STATE` (absolute
i16 position) and `KDP_UPLINK_OP_BTN_EVENT` (down/up/click + seq) decoded by
`kdp_uplink_apply` into `kin_input`'s absolute position and press latch
(`src/kdp_uplink.h:37-57`, `:126-137`), and the `INPUT_DESC` / `INPUT_STATE`
extension payloads echo the applied state back (`:157-170`). The KDP downlink
opcodes are frozen in `src/kdp_protocol_table.inc:60-61`.

**Proven by.** `miniBLE` (`tests/test_miniBLE.c` — HCI/GATT/SMP plus the P1
transport gates: `kdp_batched_notify` drives a real multi-chunk KDP frame to
notifications in one pass, with the no-subscriber and TX-ring-full phases;
`uplink_opcode_length_table` and `uplink_char_write_dispatch` land ENC_STATE and
BTN_EVENT in `kin_input`), `ble_mini_engine_adapter`
(`tests/host/test_ble_mini_engine_adapter.c` — miniBLE event translation,
second-CONNECT_IND acceptance and bond projection through the pinned engine),
`bond_store_format` and `bond_store_host` (`tests/test_bond_store_format.c`,
`tests/test_bond_store_host.c` — the frozen MRAM record).

**Not proven.** `src/ble_mini_host.c` itself — the glue that owns the init
ordering, the event→bond-store/recovery mapping and the re-advertise-on-
disconnect rule — has **no test**; see §8.1.

## 7. The guest input ABI — DECIDED: per-gesture exports

The merge left this open on purpose (`docs/CONSOLIDATION-2026-11-09.md:102`,
"Deliberately left open" (6)): the template's guest header exports
`on_rotate`/`on_tap`/`on_hold`, and leafOS's wasm bridge exposes one entry point,
`lk_wasm_event(int32_t type, int32_t a, int32_t b, int32_t c)` over `LK_EV_*`
codes. **They are not two candidates for one seam. They are the same input
stream at two different boundaries, and the sketch boundary is the export set.**

### 7.1 The evidence

| Claim | Evidence |
| --- | --- |
| The **sketch** receives gestures as exports, and that is leafOS's contract, not the template's preference | `leafos/runtime/README.md:15` ("Deliver input — queued events drain in order immediately before `draw`; gestures arrive as **exports** (`on_rotate`/`on_tap`/`on_hold`)"), `leafos/docs/ABI.md:21-31` (the lifecycle table), `leafos/docs/ABI.md:33-41` ("Why input is exports, not imports": imports resolve at instantiation, so a new import breaks every shipped sketch; an absent export is skipped), `leafos/docs/OS_MODEL.md:16-18` (the layer diagram: `sketch … imports = op table (generated) ▲ exports = setup/draw/on_*`) |
| `lk_wasm_event` is the **core module's** export, consumed by its *host* — not the sketch's ABI | `leafos/include/leafos/leafos_wasm.h:14-15` ("The export list is minimal on purpose: tick / input in, framebuffer / cost out"), its declaration at `:63-72` (`lk_wasm_init` + `lk_wasm_event` as `LK_WASM_EXPORT`), its implementation at `leafos/src/wasm_bridge.c:172-180` (queues an `lk_event` for the next tick), and every call site in the tree is a host harness: `leafos/tests/leafos.test.mjs:845` (`wasm.lk_wasm_event(EV_ROTATE, 1, 0, 0)`), `:2082`, `leafos/tests/release/leafos-wasm.test.mjs`, `leafos/tests/artifact/leafos-wasm.test.mjs`, `leafos/tests/leafos-dashboard.test.mjs:47` — no sketch and no `leafos/src/` module calls it. (`LEAFOS.md:38` advertises a browser host at `apps/store/src/lib/leafos/panelHost.ts`; that path is not in the leafos tree today — `apps/` holds only a README — so it is named as leafOS's own doc claim, not counted as evidence here.) |
| The `LK_EV_*` codes carry **kernel meaning**, which the sketch contract says must not reach a sketch | `leafos/include/leafos/leafos_core_events.h:27-78`: `LK_EV_TAP`'s `a` is a *target id* (0 toggles the transport, 1 next screen, 2 previous), `LK_EV_LONGPRESS`'s `a` is the same target id — and `leafos/docs/ABI.md:37-39`: "gesture *meaning* stays the sketch's business, never the kernel's". Handing `LK_EV_*` to a sketch would hand it the kernel's meaning. |
| The template already implements and tests the export set on a real host | `platform/wasm/player_api.h:24-54` (the export set + the optionality rule), `platform/web/host.js:159-169` (resolve by name, skip when absent), `platform/web/host.test.mjs:296-310` (a sketch implementing all three is called; the assertions are `1000+steps`, `2000`, `3000`), `:425-432` (a sketch implementing none loads and runs) |
| The KDP wire vocabulary is compatible with host-side classification, which is what the export set needs | `src/kdp_uplink.h:37-57`: the client sends an **absolute** encoder position and discrete button events; `src/kin_input.h:18-22` and `:165-166` hold that state. Nothing on the wire is a classified gesture — the classification is the device's, which is exactly the split leafOS's own host makes (`leafos/host/sim_input.h:84-104`: `LK_EV_TAP` / hold derived from press level) |

### 7.2 The decision

**The sketch ABI is leafOS's export set:** `draw(i32)` required, `setup()`,
`on_rotate(int32)`, `on_tap()`, `on_hold()` optional, `on_swipe(int32,int32)`
reserved and never synthesised. The platform classifies the gesture (from the
absolute position + press level the KDP uplink and the thumb-ring both produce)
and calls the matching export by name, skipping any the sketch does not
implement. `LK_EV_*` stays what it is: leafOS's *internal* event vocabulary,
`lk_wasm_event()` its entry point when leafOS's **core** is the wasm module.

The mapping is one row per gesture and no new vocabulary:
`LK_EV_ROTATE(a)` → `on_rotate(a)`, `LK_EV_TAP` → `on_tap()`,
`LK_EV_LONGPRESS` → `on_hold()`. `LK_EV_WHEEL_POS` and `LK_EV_SWIPE` have no
sketch export today (`on_swipe` is reserved), and that is a *state* of the
export set, not a second ABI.

### 7.3 What each option would have cost, and why this one

Choosing the export set:

- **In leafOS: 0 lines.** Its sketch contract already states it
  (`runtime/README.md:15`, `ABI.md:21-41`); no leafOS document has to move.
- **In the firmware: the missing binding, ~80-120 lines.** `src/wasm_engine.c`
  resolves exactly two exports today, `setup` and `draw`
  (`src/wasm_engine.c:626-627`), and calls only `draw`
  (`src/wasm_engine.c:692-711`). Three `wasm_runtime_lookup_function` calls, a
  stored handle each, three thin entry points and a tap/hold classifier (the
  threshold lives at `platform/web/input.js:37`, `HOLD_THRESHOLD_MS`; the
  threshold crossing at `platform/web/input.js:176-189`).
- **In sketches: 0 lines.** They already implement these names against
  `platform/wasm/player_api.h`.

Choosing `lk_wasm_event` as the *sketch* ABI:

- **In leafOS: a contract change this change is forbidden to make** (the port
  contract's locks: no leafOS edit), because `runtime/README.md:15`,
  `docs/ABI.md:21-41` and `OS_MODEL.md:18` all state exports.
- **In every sketch: a rewrite.** A sketch would have to stop importing the
  `player` ops (`platform/wasm/player_api.h:12-104`) and implement the core's
  own surface instead — `lk_wasm_init`/`lk_wasm_tick`/`lk_wasm_frame`
  (`leafos_wasm.h:66-76`) — i.e. the guest becomes leafOS, and the 240×240
  RGB222 57,600-byte frame plus the 172,800-byte work buffer
  (`leafos_wasm.h:39-47`) become the device's guest output instead of
  `player_*` calls onto NemaGFX.
- **The int16 saturation would become the sketch's.** `lk_wasm_event` saturates
  `a`/`b`/`c` to `int16_t` (`wasm_bridge.c:156-180`); `on_rotate` takes an
  `int32_t` (`player_api.h:39`). That is not a blocker, but it is a wire limit
  the export set does not have.

### 7.4 The sentence, so this is not re-litigated

> The sketch ABI is leafOS's export set (`setup`/`draw`/`on_rotate`/`on_tap`/
> `on_hold`, `on_swipe` reserved); `lk_wasm_event(type,a,b,c)` over `LK_EV_*` is
> the *core module's* entry point when leafOS itself is the wasm guest, and it is
> not a competing sketch ABI — the platform maps `LK_EV_ROTATE`/`TAP`/
> `LONGPRESS` onto `on_rotate`/`on_tap`/`on_hold` and keeps `LK_EV_*` out of a
> sketch's hands. Evidence: `leafos/runtime/README.md:15`,
> `leafos/docs/ABI.md:33-41`, `leafos/include/leafos/leafos_wasm.h:63-71`,
> `leafos/include/leafos/leafos_core_events.h:32-40`.

If a future change wants the core to be the guest, it is a **new named
decision with its own port contract** — not a silent re-use of
`lk_wasm_event` at the sketch boundary.

## 8. Bindings that have no test (explicit)

Listed so this document cannot be read as "all of the above is proved".

**8.1 `src/ble_mini_host.c` — the transport glue.** No test exists, and none is
cheap: it is HAL-bound at the top (`src/ble_mini_host.c:24-40` pulls
`am_devices_510L_radio.h`, `radio_mini.h`, `miniBLE.h`, `panic_dump.h` and
`ap510_baremetal_tick_ms()`), and its bond-store dependency writes fixed MRAM addresses
(`src/bond_store.c:26-40`, dereferenced at `:44-49`), so a host link would
dereference an unmapped pointer. What *is* proved is everything under it —
`miniBLE`, `ble_recovery`, `bond_store_format`, `bond_store_host` (§6). The
unproved part is the glue's own rules: init ordering (bond restore before
advertising, `src/ble_mini_host.c:345-374`), the event→bond-store mapping
(`:275-325`), re-advertise on disconnect (`:259-274`), and the LTK reply from
the persisted store (`:326-343`). Making this testable needs a slot-vtable
refactor of the bond store — a design change, out of scope here, recorded rather
than pretended.

**8.2 The device-side guest input dispatch.** It does not exist, so no test can
prove it: `src/wasm_engine.c:626-627` resolves `setup` and `draw` only, while
`platform/wasm/player_api.h:24-54` states the handler set as if the host looked
it up. The only dispatcher in the tree is the browser host
(`platform/web/host.js:159-169`), proved by the **node** suite
(`platform/web/host.test.mjs:296-310`, `:425-432`) — outside the `ctest` gate.
This is the migration cost in §7.3, named as a gap rather than a port that is
"present".

**8.3 The mirror source.** Today the KDP stream is fed by
`display_service` recording ops at draw time; leafOS's stated mirror surface is
`lk_sketch_frame()` (`leafos_sketch.h:229-234`). Re-pointing the stream at
leafOS's closed segment is a port binding **that cannot be written before
leafOS runs on the device**; recorded here so the two stay one decision.

**8.4 `catalog_mount`'s pica cross-check is compile-time only.** The
`_Static_assert`s (`src/catalog_mount.h:86-166`) are live exactly when pica's
header is on the include path (`tests/host/CMakeLists.txt:243-260`). In this
tree the pinned `third_party/kin-audio/pica` header is pica 2.x and is not on
that path, so the configure line reports `pica header not found; using the
mirrored wire constants`; there is no runtime assertion, and a host build
without a pica 3.0.0 header falls back to the mirrored constants. Not fixed
here — it is a build-configuration fact, not a port defect.

## 9. What this contract does not cover

- **Panel flush, ticks and input as hardware**: the template's panel path is
  `src/display_service.c` and the tick was the legacy scheduler's; neither is a port leafOS
  consumes yet (§8.3), so neither is claimed.
- **Trace**: the console port is SEGGER RTT (`src/debug.c` +
  `src/segger_rtt.c`, proved by `rtt_ring` and `rtt_unblock`); leafOS's `trace`
  row (`OS_MODEL.md:25`) is satisfied by it, and this document does not restate
  the console story that `docs/ARCHITECTURE.md` already states.
- **The guest import surface**: what a sketch may *call* is the op table's
  business (`platform/wasm/player_api.h`), pinned by `wasm_abi` and
  `port_contract`. §7 decides the input *direction* only.
