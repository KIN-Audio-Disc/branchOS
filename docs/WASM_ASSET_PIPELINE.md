# King creative-loop ASSET PIPELINE — implementation spec

**Status:** SPEC (read-only recon; no code was changed by this document)
**Contract:** KIN WASM creative-loop asset pipeline — the "map out" for the
orchestrator. Five UX decisions are LOCKED (shared store, declarative manifest
sync, sync API + declarative preload, hybrid LRU+pin cache, failure +
observability) — this spec implements them, it does not relitigate them.

## 0. Goal

Close ROADMAP's "asset stuttering" item (`docs/ROADMAP.md:78`, Phase 2
"Progressive image loading: ultra-low-res → progressive enhancement over time
(eliminates asset stuttering)") with a single content-addressed eMMC asset
store feeding the WASM creative loop through a synchronous, deterministic
import surface — dev assets and product content share one
lookup/decode/cache path, KIN Sync auto-pushes manifest deltas over BLE with
zero explicit dev steps, and a missing/stale asset renders a loading
placeholder while the runtime auto-requests it.

## 1. Subsystem map (pipe, ownership)

```
INGESTION                         STORE                          WASM SURFACE              DECODE RESIDENCY            DRAW LOOP
┌────────────────────┐   ┌──────────────────────────┐   ┌─────────────────────┐   ┌───────────────────────┐   ┌──────────────────┐
│ BLE RES_* push     │   │ /MEDIA/ASSETS/<h[0:2]>/  │   │ player_api.h imports│   │ asset_decode_arena    │   │ display_service  │
│ (usb-kdp:          │──▶│   <hash>.img  (blob)     │──▶│ load_asset/asset_   │──▶│ 64 KiB Shared SRAM    │──▶│ begin_frame →    │
│  miniBLE …1004     │   │ /MEDIA/MANIFEST/         │   │ state/asset_size/   │   │ (kdp-device-media)    │   │ blit(handle) →   │
│  uplink write,     │   │   <sketch>/manifest.bin  │   │ preload/pin/evict/  │   │ JPEG: src/kdp_jpeg_   │   │ kdp_images_blit  │
│  ports/miniBLE/    │   │ /MEDIA/MANIFEST/         │   │ asset_list/         │   │ decode.c:567 → RGB565 │   │ + KDP wire BLIT  │
│  miniBLE.c:217-228)│   │   <sketch>/state.bin     │   │ asset_hash           │   │ store: kdp_images.c:  │   │ (display_service.│
├────────────────────┤   │ (storage-media:          │   │ (wasm-playground:    │   │ 10-35, 8 fixed slots  │   │ c:505-527, KDP_  │
│ MSC / library path │   │  src/asset_store.* new,  │   │  platform/wasm/      │   │ kdp_image_store_      │   │ V2.md §3.2 BLIT) │
│ (usb-kdp: remount  │   │  on fs_storage +         │   │  player_api.h,       │   │ register, no malloc)  │   │                  │
│  hook app_runtime. │   │  emmc_store — see §2)    │   │  src/wasm_engine.c   │   └───────────────────────┘   └──────────────────┘
│  c:634)            │   │                          │   │  import table)       │
├────────────────────┤   └──────────────────────────┘   └─────────────────────┘
│ Bundled asset blobs│        ▲ manifest delta / auto-request (kdp-device-media protocol, §4)
│ (wasm-playground:  │        │
│  sketches/, baked) │   ┌────┴───────────────────────────┐        MIRROR (kdp-clients)
└────────────────────┘   │ KIN Sync companion (desktop/   │   ┌───────────────────────────┐
                         │  kin_sync.c — CDC today; BLE    │   │ ASSET_STATUS ext op 0xC2  │
                         │  push over …1004 next)          │──▶│ badge overlay: missing/   │
                         └─────────────────────────────────┘   │ streaming/ready/stale     │
                                                               │ desktop kin_mirror.c +    │
                                                               │ ios/KDPKit (KDPProtocol,  │
                                                               │ KDPResources)              │
                                                               └───────────────────────────┘
```

**Owner per box** (repo agent split): BLE/MSC/CDC transports = **usb-kdp**;
RES_*/asset wire protocol, image decode, glyph store, resource sender =
**kdp-device-media**; eMMC layout, FAT admin, catalog/library index =
**storage-media**; WASM import surface, sketch SDK, `display_service` taps =
**wasm-playground**; desktop raylib + iOS KDPKit mirrors = **kdp-clients**.

**Reuse, don't invent (the contract's core ask):** the resident-decode
machinery the RES_* path already uses is `src/kdp_images.c:10-35` (fixed 8-slot
store, `kdp_image_store_register/lookup/evict`, keeps the caller's pointer —
`src/kdp_images.h:30,48-56`), the JPEG decoder `kdp_jpeg_decode()`
(`src/kdp_jpeg_decode.c:567`), the glyph store `src/kin_font.c` (baked 5x7
face, `src/kin_font.h:3-20`), and the wire streamer `kdp_resource_manager_tick`
paced one op per frame behind live frames (`src/kdp_resource_sender.h:52-66`,
`src/display_service.c:551`). The pipeline's decode step registers into
`kdp_image_store` exactly like `src/cover_art.c:132,224` does today (decode →
register → BLIT), and `display_service_blit` (`src/display_service.c:505-527`)
already renders it to panel + KDP wire. The pipeline adds only: persistence
(eMMC), naming (content hash), lifecycle (LRU/pin), and the manifest/request
protocol.

**What exists that constrains the design (cited):**
- No malloc anywhere (`docs/ROADMAP.md`, Hard constraints); all sketch-facing
  state is static/stack (`docs/CREATIVE_PLATFORM.md` "Memory model": WAMR 224
  KiB arena `src/wasm_engine.c:27`, two 128 KiB module slots, Shared SRAM for
  frame assets).
- WASM imports are declared in `platform/wasm/player_api.h:8`
  (`PLAYER_IMPORT`) and registered in the `g_player_symbols` table
  (`src/wasm_engine.c:443-468`); WAMR bounds-checks guest pointers via `'*~'`
  (see `player_text` at `src/wasm_engine.c:73-96`).
- KDP core opcodes + lengths are FROZEN (`src/kdp_protocol.h:89-100`); only the
  extension range `0xC0–0xFF` (explicit u8 length) is open (`docs/KDP_V2.md
  §3.2`), generated from `tools/kdp_table.py` (`src/kdp_protocol.h:94-101`,
  regen `tools/gen_kdp_tables.py`).
- Uplink (client→device) is a separate space on the …1004 write characteristic
  (`ports/miniBLE/miniBLE.c:819`, write cb `uplink_write` at `:217-228`),
  decoded by `src/kdp_uplink.c` — today only
  `RESYNC_REQUEST/ENC_STATE/BTN_EVENT` (`src/kdp_uplink.h:24-31`). This is the
  seam the reverse-direction asset push/request rides.
- eMMC block layer `src/emmc_store.c` (512 B blocks, synchronous, DMA, cache
  maintenance at `:157-177`); FAT volume mounted by `fs_storage_mount`
  (`src/fs_storage.c:147`), volume stops short of the tail reserved blocks
  (`src/fs_storage.c:12-17`; tail now also holds panic dump + selftest
  signature per `docs/PANIC_DUMP_SPEC.md §1.1`).
- Single-writer convention: `library_task` owns all storage
  (`src/app_runtime.c:56`, init at `:589-601`; MSC remount+rescan at `:634`).
  A BLE task may never touch FatFs directly — same discipline the panic dump
  chose (`docs/PANIC_DUMP_SPEC.md §3`, option c).
- Mirror clients: desktop decoder pins `INPUT_DESC 0xC0`/`INPUT_STATE 0xC1`
  (`desktop/kdp_v2_decoder.h:112-114`); iOS KDPKit implements LOD commit gating
  (`docs/KDP_IOS.md`, KDPResources).

## 2. API contract

### 2.1 eMMC layout (storage-media)

FAT volume root (`fs_storage`), new directories:

```
/MEDIA/ASSETS/<hh>/<hash>.img     content-addressed blob (sharded 1 byte → ≤256 dirs)
/MEDIA/MANIFEST/<sketch_id>/manifest.bin   declared assets (name + hash + dims + format)
/MEDIA/MANIFEST/<sketch_id>/state.bin      durable per-asset sync status (missing/streaming/ready/stale)
```

- Blob name = content hash of the payload; identical bytes never stored twice
  regardless of which sketch or which side ingested them — the one-path lookup
  of decision 1.
- `/MEDIA/LIBRARY/` product content (mixtape art, covers) lands here via the
  MSC/library scan path and is indexed by the same hash walk (blob names are
  hashes everywhere, so ingestion is the only difference).
- Metadata index in RAM is a fixed table (no malloc):
  `{ name[32], hash[16], handle(u16), byte_len(u32), format, w, h, state,
  pinned }`, sized `ASSET_STORE_MAX_ENTRIES = 64` (proposal; see Q3) in Shared
  SRAM (`.sram_bss`, mirroring `src/wasm_engine.c:41-42` pattern).
- Reserved-region accounting unchanged: the volume keeps stopping at the
  panic/selftest tail (`docs/PANIC_DUMP_SPEC.md §1.1`); the asset store only
  consumes FAT free space (`fs_storage_free_bytes`, `src/fs_storage.h:32-33`).
  No change to `fs_storage.c`/`emmc_store.c`.

### 2.2 Manifest schema (deterministic binary TLV — no JSON parser, no malloc)

`manifest.bin`, little-endian:

```
offset  size  field
0x00    4     magic "KAM1"
0x04    2     version (1)
0x06    2     entry_count (≤ 64)
entry ×N:
0x00    1     name_len (≤ 32)
0x01    32    name (zero-padded)
0x21    16    content_hash
0x31    4     byte_len
0x35    2     width
0x37    2     height
0x39    1     format      (KDP_RES_FMT_RGB565=0, RGB565A=1, JPEG=2, PNG=3 — src/kdp_protocol.h:109-113)
0x3A    1     lod_count   (1..4, KDP_LOD_MAX=3 → 4 levels, src/kdp_protocol.h:116-119)
0x3B    pad
```

`state.bin`: magic "KAS1", per entry `{ hash[16], u8 state }` — written only by
`library_task` (the storage owner), so the BLE task stages and the library task
persists (Q8).

### 2.3 WASM imports (exact, `player_api.h` style)

Additions to `platform/wasm/player_api.h` (style-matched to
`player_resource_register`, `player_api.h:33-50`) and to `g_player_symbols`
(`src/wasm_engine.c:443-468`):

```c
/* Asset store access (see docs/WASM_ASSET_PIPELINE.md). Synchronous and
 * deterministic: no async, no futures, no malloc. Handles are stable u16 ids
 * into the on-device asset table; blit() draws a handle like a resource id.
 * A handle whose asset is not resident draws the built-in 'loading'
 * placeholder (see asset_state). */

/* Asset sync/decoded state, returned by asset_state. */
#define ASSET_STATE_READY    0  /* decoded, resident, drawable */
#define ASSET_STATE_LOADING  1  /* declared/known, streaming or decoding; draw placeholder */
#define ASSET_STATE_MISSING  2  /* not on eMMC and not being streamed; auto-request armed */
#define ASSET_STATE_STALE    3  /* hash on disk != manifest hash; auto-request armed */

PLAYER_IMPORT("player", "asset_load")
int32_t asset_load(const char *name, int32_t name_len);   /* → handle ≥ 0, or -1 (bad args/table full) */

PLAYER_IMPORT("player", "asset_state")
int32_t asset_state(int32_t handle);                      /* → ASSET_STATE_* (LOADING on a not-yet-ready known asset) */

PLAYER_IMPORT("player", "asset_size")
int32_t asset_size(int32_t handle, int32_t *width, int32_t *height); /* → 0 ok; dims may be declared-not-decoded while LOADING */

PLAYER_IMPORT("player", "asset_preload")
void asset_preload(const char *const *names, int32_t count); /* warm the cache: ensure on-disk blobs are decoded+resident */

PLAYER_IMPORT("player", "asset_pin")
void asset_pin(int32_t handle);      /* must-stay-resident; exempt from LRU eviction */
PLAYER_IMPORT("player", "asset_unpin")
void asset_unpin(int32_t handle);
PLAYER_IMPORT("player", "asset_evict")
void asset_evict(int32_t handle);    /* drop from decode residency (blob stays on eMMC) */

PLAYER_IMPORT("player", "asset_list")
int32_t asset_list(char *out, int32_t out_capacity);      /* "name,state,name,state,…" → bytes written (0 if too small) */

PLAYER_IMPORT("player", "asset_hash")
int32_t asset_hash(int32_t handle, uint8_t *out_hash);    /* 16-byte content hash → 0 ok, -1 bad handle */
```

**Loading-placeholder semantics (locked decision 3):** `asset_load` returns
immediately and deterministically; `asset_state()==LOADING/MISSING/STALE`
means a later `player_blit(x,y,w,h,handle,alpha)` draws the built-in
placeholder pattern instead of the asset — implemented inside the blit path by
registering a static 16×16 placeholder into `kdp_image_store` under the handle
while non-READY (`src/kdp_images.c:10-35`; the "draws nothing" rule at
`src/display_service.c:525-527` is deliberately upgraded to "draws the
placeholder", never a blank). `preload(assets)` at `setup()`/scene mount warms
the store so the hot loop misses nothing. No async/futures anywhere.

### 2.4 LRU/pin eviction policy + decode residency budget

Style-matched to `docs/PANIC_DUMP_SPEC.md §2.2/§6` (audited numbers, not vibes):

| Budget | Value | Basis |
|---|---|---|
| Decode residency arena (Shared SRAM, `.sram_bss`) | 64 KiB (0x10000), 4 KiB-aligned | 240×240 RGB565 = 112.5 KiB does not fit in one entry; arena holds 2× (160×160) or 1× (240×120) hero + 8 thumbnails. Post-panic-page Shared SRAM free ≈149.7 KiB (`docs/PANIC_DUMP_SPEC.md §6`), arena ≈43% of it |
| Max resident entries | 16 (of `ASSET_STORE_MAX_ENTRIES` 64) | 64 KiB / 16 = 4 KiB median entry |
| LRU | automatic, touched on blit; evicts least-recently-used non-pinned entry on arena pressure | decision 4 |
| pin() | max 8 pinned; pinned entries are never evicted and survive reloads of the sketch module | decision 4 |
| eMMC blob budget | unbounded within FAT free space; warned when `fs_storage_free_bytes() < 64 MiB` | `src/fs_storage.h:32-33` |

Decode residency = decode JPEG/PNG → RGB565 into the arena (reusing
`kdp_jpeg_decode`, `src/kdp_jpeg_decode.c:567`) then `kdp_image_store_register`
(keeps the arena pointer, `src/kdp_images.h:48-56`). The WASM resource-payload
arena (`WASM_RESOURCE_MAX_LOD_BYTES 4096` × 4, `src/wasm_engine.c:385-388`)
stays untouched — sketches keep declaring their own LOD payloads for wire
streaming; the asset store is a separate, larger residency.

## 3. Protocol extension (kdp-device-media + usb-kdp)

### 3.1 Auto-push: manifest delta (client→device)

- On connect, the device sends its asset state via a new downlink **extension**
  op (extension range is the sanctioned addition path, `docs/KDP_V2.md §3.2`,
  `src/kdp_protocol.h:97-99`):
  - `0xC2 ASSET_STATUS`: `u8 count` · per asset `u8 name_len · name[n] · u16
    handle · u8 state`. (0xC0/0xC1 taken: `desktop/kdp_v2_decoder.h:112-114`.)
- KIN Sync (desktop, `desktop/kin_sync.c` — today a CDC transport; BLE push
  rides the existing …1004 write characteristic,
  `ports/miniBLE/miniBLE.c:819`) diffs `ASSET_STATUS` against the sketch's
  `manifest.bin`, and pushes each new/changed blob **reusing the
  RES_DECLARE/CHUNK/COMMIT/LOD vocabulary in the reverse direction** via four
  new uplink opcodes (`src/kdp_uplink.h:24-31` space, decoded by
  `kdp_uplink_decode` `src/kdp_uplink.c:17-69`, lengths in
  `kdp_uplink_message_length` `:101`):
  - `0x03 ASSET_DECLARE` — `u8 name_len · name[32] · u8 format · u8 lod ·
    u16 w · u16 h · u32 bytes`
  - `0x04 ASSET_CHUNK` — `u8 name_len · name[32] · u32 offset · u8 n ·
    data[n]` (n ≤ 240, matching `KDP_RESOURCE_SENDER_MAX_CHUNK`,
    `src/kdp_resource_sender.h:103`)
  - `0x05 ASSET_COMMIT` — `u8 name_len · name[32] · u16 crc16` (reuse
    `kdp_crc16`, `src/kdp_protocol.h:140-156`)
  - `0x06 ASSET_ABORT` — `u8 name_len · name[32]`
- Device side: the BLE task decodes these (`uplink_write`,
  `ports/miniBLE/miniBLE.c:217-228`) into a static staging arena;
  **`library_task` drains the arena to `/MEDIA/ASSETS/<hh>/<hash>.img` and
  updates `state.bin`** — the storage single-writer rule (`src/app_runtime.c:56`,
  `docs/PANIC_DUMP_SPEC.md §3`) is preserved: BLE never touches FatFs. CRC16 +
  `byte_len` sanity bound a torn push (same discipline as the panic record,
  `docs/PANIC_DUMP_SPEC.md §1.3`).
- LOD escalation is reused as-is: the manifest may carry LOD 0..3 per asset;
  the push streams LOD 0 first and escalates (the existing policy machinery,
  `src/kdp_resource_sender.h:52-66`, is the client-side pacing model for the
  companion's push loop).

### 3.2 Auto-request: missing/stale asset (device→client)

- When `asset_state()` first reports `MISSING`/`STALE` (or `preload` finds a
  manifest hash not on disk), the runtime arms an auto-request: a downlink
  extension op
  - `0xC3 ASSET_REQUEST`: `u8 count` · per asset `u8 name_len · name[n]`.
- KIN Sync answers by starting the §3.1 push for those names. Until the asset
  commits, `blit(handle)` draws the placeholder (§2.3). The request is re-armed
  at most once per asset per connect (no request storm), and the mirror's
  `ASSET_STATUS` badge shows the live state (§4).

## 4. Mirror badge (kdp-clients)

- **Frame metadata, not a side channel:** `ASSET_STATUS` (0xC2) rides the
  existing notify stream inside the sequence-numbered frame (`docs/KDP_V2.md
  §3.1` framing; the extension length byte keeps old decoders skippable).
  Per-asset `{name, handle, state}` maps 1:1 to the `BLIT` ops already in the
  frame (`desktop/kdp_v2_decoder.h` BLIT `res` field,
  `src/display_service.c:505-527` records BLIT on every renderer).
- **Desktop (raylib):** `desktop/kin_mirror.c` keeps a `(handle → state)` map
  filled from 0xC2; for each BLIT whose handle is non-READY it draws the
  placeholder pattern and a status chip (coloured dot +
  `missing/streaming/ready/stale`) at the blit rect corner. Decoder additions
  in `desktop/kdp_v2_decoder.h/.c` (EXT 0xC2/0xC3, `data`/`data_len` already
  carried, `desktop/kdp_v2_decoder.h:215-217`).
- **iOS:** `ios/KDPKit/Sources/KDPKit/KDPProtocol.swift` gains the two
  extension ops (byte-exact port discipline per `docs/KDP_IOS.md`);
  `KDPResources.swift` already tracks commit state — extend it with the status
  map; `KINView.swift` `MirrorCanvasView` overlays the same chip with SwiftUI.
  The glyph-atlas caveat (`docs/KDP_IOS.md`, "atlas ↔ font_id not on the wire")
  is unchanged.

## 5. Phasing (numbered, owner, files, tests, gate)

| # | Phase | Owner | Files (creates/modifies) | Tests | Gate ("phase complete") |
|---|---|---|---|---|---|
| 1 | **Storage core** | storage-media | create `src/asset_store.c/h`, `src/asset_manifest.c/h`, `tests/test_asset_store.c`, `tests/test_asset_manifest.c` | host: manifest golden bytes + torn-record skip; blob round-trip via FatFs admin on host; hash-dedup (same bytes, one blob) | `make test` green; `tools/check_memory.py` shows the RAM index table within Shared SRAM budget; no change to `fs_storage.c`/`emmc_store.c` |
| 2 | **WASM imports** | wasm-playground | modify `platform/wasm/player_api.h`, `src/wasm_engine.c` (import table + handlers), `tests/test_wasm_abi.c` (ABI pin, mirrors the 16-byte LOD descriptor precedent), `sketches/starter/sketch.c` (demo `preload`+`blit(handle)`) | host: `make sketch` + ABI static asserts; host ABI test; placeholder state returns for unknown names | sketch builds with `WASI_SDK_PATH`, hot-reloads (`make WASM=… wasm-reload`), ABI test green |
| 3 | **Dev ingestion (RES_* manifest sync + auto-request)** | usb-kdp + kdp-device-media + storage-media | modify `src/kdp_uplink.h/.c` (0x03–0x06), `tools/kdp_table.py` + `tools/gen_kdp_tables.py` + regenerated table (EXT 0xC2/0xC3), `ports/miniBLE/miniBLE.c` (uplink write path), `desktop/kin_sync.c` (delta push), `tools/kin_sync.py` | kdp fixtures regenerated + parity gate (`tools/kdp_parity.py`); host test for `kdp_uplink_decode` of the new opcodes; HIL: push an asset over BLE → blob present on eMMC after library-task drain | fixtures + parity green; `ble-hil-test` push/commit round-trip passes; BLE task never calls FatFs (assert in HIL log) |
| 4 | **Placeholder / LRU / pin** | kdp-device-media | create `src/asset_cache.c/h`, `tests/test_asset_cache.c`; modify `src/wasm_engine.c` (asset_state wiring), `src/display_service.c` (blit-by-handle placeholder tap) | host: LRU eviction order; pin immunity; evict; placeholder drawn for MISSING; arena budget enforcement | host tests green; `check_memory.py` ≤ 64 KiB arena; panel shows placeholder until push commits |
| 5 | **Mirror badge** | kdp-clients | modify `desktop/kdp_v2_decoder.h/.c`, `desktop/kin_mirror.c`; `ios/KDPKit/KDPProtocol.swift`, `KDPResources.swift`; `ios/KINView/KINView.swift` | fixture corpus with 0xC2/0xC3; desktop renders badge pixel-identically; `swift test` in `ios/KDPKit` | `tools/kdp_parity.py` green; desktop fixture render matches; iOS kit tests green |
| 6 | **Product ingestion (MSC)** | usb-kdp + storage-media | modify `src/app_runtime.c` (library-task rescan hook at `:634` — extend scan to `/MEDIA/ASSETS` + `/MEDIA/LIBRARY`), create `src/asset_library_scan.c/h` + `tests/test_asset_library_scan.c`; `desktop/kin_sync.c` library path | host scan-index test; HIL: drag-drop blob over MSC, unplug → `asset_list` shows it, `blit(handle)` draws it | `make test` + HIL remount test green; product path and dev path share one `asset_list` view |

Order rationale: storage-core (P1) first so every later phase has a store;
WASM imports (P2) so sketches can drive it; dev ingestion (P3) so the loop
actually fills the store; placeholder/LRU/pin (P4) so misses are graceful;
badge (P5) so misses are visible; MSC (P6) last because it only adds a second
ingestion path to the finished store.

## 6. Open questions (flagged for the orchestrator — none silently decided)

- **Q1 — Manifest location:** sibling `manifest.bin` (recommended: the WASM
  reload path is size/CRC-bound — `wasm_engine_reload_begin/commit`,
  `src/wasm_engine.c:518-552` — and embedding changes the module CRC + the
  J-Link mailbox ABI) vs inside the `.wasm` bundle (single-file sketches, but
  touches the frozen reload ABI).
- **Q2 — Content hash function:** CRC-32/IEEE (already on-device:
  `wasm_engine_crc32`, `src/wasm_engine.c:481`; `kdp_resource_sender_crc32`,
  `src/kdp_resource_sender.h:121`) is 32-bit — collision risk in a shared 1 GB
  store. SHA-256 is not in the tree; adding a deterministic no-malloc SHA-256
  (~2–4 KiB) vs CRC32+byte_len vs 64-bit truncation — orchestrator decides.
- **Q3 — LRU budget numbers:** 64 KiB arena / 16 entries / 8 pinned above are
  proposals; needs a real sketch's asset set measured before freezing.
- **Q4 — pin() across reboot:** SRAM-only (lost on power cycle, simplest,
  consistent with "frame assets use Shared SRAM",
  `docs/CREATIVE_PLATFORM.md` memory model) vs durable pin list in `state.bin`.
- **Q5 — load_asset return convention:** handle-based (recommended:
  `blit(handle)` reuses `display_service_blit` + KDP wire streaming and needs
  no guest output buffer) vs guest-provided pixel buffer output.
- **Q6 — name ↔ u16 wire id mapping:** names are 32 B in the manifest; the
  wire (BLIT) carries u16 `res`. The RAM index maps name→handle; confirm
  handle == resource id for KDP BLIT.
- **Q7 — BLE push throughput:** downlink notify cadence is capped at 100
  chunks/s (`AP510_KDP_NOTIFY_PERIOD_MS`, `docs/KDP_V2.md §3.7`); uplink
  pushes are ATT-write paced — a full-res JPEG may take minutes. Acceptable
  for the dev loop; flag if product content must push over BLE.
- **Q8 — BLE→library task drain:** staging arena size and back-pressure (drop
  push vs pause) when the library task is busy scanning; recommend pause +
  `ASSET_STATUS` STREAMING so the badge stays honest.

## Exclusions

- No code changes; this document is the spec only.
- **`docs/PANIC_DUMP_SPEC.md` and the in-flight panic-dump implementation are
  untouched** — the asset store only cites its region table and memory-budget
  style; it never modifies the reserved tail blocks or the panic page.
- No J-Link/probe changes, no git operations, no eMMC writes, no Ghidra
  project edits.
- Locked single-writer resources noted for the workers: `display_service.c`
  text/blit tap (Phase 4 adds a placeholder tap — coordinate, do not rewrite
  `display_service_blit`), the `ap510l_cm4` Ghidra project (not consulted; the
  64 KiB arena sits in the post-panic-page Shared SRAM window already verified
  collision-free, `docs/PANIC_DUMP_SPEC.md §8` Q1 resolution), the J-Link
  probe (only used as-is by `make hil-test`), and the KDP core wire table
  (frozen — only the extension + uplink spaces, via `tools/gen_kdp_tables.py`).
