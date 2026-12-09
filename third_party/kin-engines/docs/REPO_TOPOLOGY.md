# KIN repository topology

Status: **decided 2026-10-16** — two libraries repositories plus two consumers.
Supersedes the "one monorepo" reading of `KIN-v2` and the website's ownership of
`packages/leafos`.

## 1. The four repositories

| Repository | Owns | Consumes | Never holds |
|---|---|---|---|
| **`leafos`** | the deterministic OS core · the sketch lifecycle contract · the SDK surface a sketch is written against | `kin-engines` (pinned) | device drivers, vendor SDKs, the wire, product UI |
| **`kin-engines`** | `gyrfalcon` (colour renderer + the op-table spec) · `nautilus` (input, animation, HID) · `noctilio` (audio DSP) · `arachnid` (debug, logging and statistics — logging core landed and host-gated, other legs reserved) | nothing — nothing back-references it | any OS state, any KIN product UI |
| **`ap510dl-template`** | the platform and the device application: drivers, transport, scheduler, vendor SDKs | `leafos` + `kin-engines` (pinned) | library sources — only pins |
| **`plentynights`** (website) | storefront, admin, and the browser emulator | `leafos` + `kin-engines` (pinned, built to wasm) | library sources — only pins |

Two consumers instead of one is not redundancy: they are the two places a
library is *proven* — the browser proves portability and determinism, the device
proves the deadline and the hardware.

## 2. The one edge that matters

`leafos` depends on `kin-engines`, and the entire surface of that dependency is
the **op table**. Everything else — `nautilus` events, `noctilio` audio — reaches
leafOS through a port, not an include.

To keep a two-repo split from becoming a drift source, the edge is a contract:

1. **`kin-engines` generates**: the primitive header, the wire codec for op
   payloads, and host bindings. Committed artefacts are verified by regeneration
   in its CI, so a table edit that was not propagated is a red build.
2. **`kin-engines` tags versions.** The op surface carries a version; the wire
   version is derived from it.
3. **`leafos` pins a commit** of this repository and is supposed to assert, in
   its own CI, that the op surface it compiles against matches the pin. A
   mismatch must fail there rather than on a device.

   **That assertion does not exist.** Measured 2026-11-09: a search of `leafos`
   for `GYRFALCON_VERSION`, `op_surface`, `WIRE_VERSION` and `genops` outside
   `third_party/` finds only prose (`docs/ABI.md:83`, `tools/README.md:5`,
   `scripts/gate.sh:12`). Under tag pinning a human read the tag against the
   version header, so nothing was checking anything and the hole was hidden.
   Commit pinning removes that human step, which makes the gap load-bearing
   rather than documented-for-later: **a leafos pin is currently a sha and an
   assertion-to-be.** Until the check exists, the pin record must carry the gate
   result it was measured at, and the reader of a pin must treat an unstated gate
   as unverified.
4. **Additions are non-breaking; changes are a version bump.** Removing or
   re-meaning an op is a breaking change and needs both repos in one planned
   step. This is the price of the split, stated once, up front.
5. **The edge is one-way.** No artefact of `kin-engines` may reference `leafos`.
   This is a convention, **not** an enforced check: this repository's workflow has
   no no-back-reference grep step (`docs/CI.md` §4 names the gap). The earlier
   claim that a grep gate enforces the rule was false.

Integration — leafOS + engines + platform together — **is gated nowhere, today.**
This document used to say it was gated in `ap510dl-template` "because it is the
only repo that is a leaf and can see everything". It does not see `leafos`.

**Measured 2026-11-10, `ap510dl-template` at `7aa5e93`:** the repository has no
link to `leafos` at all. There is no `.gitmodules`, tracked or on disk, and no
`submodule.*` entry in its git config. `git grep -niI leafos` over its 2197
tracked files returns two hits, both prose (`.pi/APPEND_SYSTEM.md:8`,
`CHANGELOG.md:139`). Nothing in `CMakeLists.txt`, any `*.cmake`, the top-level
`Makefile`, or any other build script (`.sh`, `.py`, `Makefile*`) names
`leafos`. Its only build-system reference to this repository is a
*sibling-path probe*, not a pin: `tests/host/CMakeLists.txt:52-56` looks for
`../kin-engines/pica/include` so `catalog_mount` can cross-check mirrored wire
constants at compile time, and prints "using the mirrored wire constants" when
that path is absent. A repo that cannot name `leafos` is not the place the three
are proven together, and no gate there would fail if `leafos` broke.

**Where integration is gated today, checked rather than assumed.** The
`leafos` ↔ `kin-engines` half is real, and it is gated in `leafos` itself:
`leafos/scripts/gate.sh` regenerates and checks the screen table, then configures
and builds `leafos` against its pinned submodule — `third_party/kin-engines` at
`6433944`, which `leafos/CMakeLists.txt:88-96` refuses to configure without —
and runs ctest. That is a **host** gate over two of the three pieces. The
website is not a second one: it consumes a published wasm artefact
(`apps/store/static/leafos-core.pin.json`), so it builds neither library from
source. The platform is in neither gate.

So the three-way integration is gated **nowhere yet**, and the consequence is
one sentence: a wire change can compile here, pass `leafos`'s host gate, and
still fail on the device, because no repository's gate compiles `leafos` and the
platform against a single pin of this one. Building that gate belongs with
whoever lands the successor to the retired checkout in §4 — naming a repository
that does not exist yet would be this same error in a new place.

## 3. Dependency direction (the rule that would have prevented today's mess)

```
kin-engines          (gyrfalcon · nautilus · noctilio · arachnid)
     ▲  pinned
   leafos            (deterministic core, ports, SDK)
     ▲  pinned
ap510dl-template  ·  plentynights      (platform/device  ·  website/emulator)
```

Nobody above holds a copy of anything below. A library source file appearing in a
consumer is a defect, not a convenience — it is exactly how `WEBSITE/packages/`
came to own the only real implementation of leafOS while the repo that declared
itself canonical stayed empty.

## 4. What each current location becomes

| Now | Becomes |
|---|---|
| `KIN-v2/leafos/` (the split skeleton) | the seed of the **`leafos`** repository |
| `KIN-v2/{gyrfalcon,nautilus,noctilio,arachnid}/` | the **`kin-engines`** repository — `KIN-v2` is renamed to it |
| `WEBSITE/packages/leafos/` (12 C sources — the only real implementation) | **promoted** into `leafos`, then deleted from the website |
| `WEBSITE/packages/gyrfalcon/` (13 C sources — a second engine) | adjudicated against upstream `gyrfalcon_{core,raster,prim,compositor}` (whose ops *are* the KDP v2 wire); one survives, the other's unique parts are folded in, the loser is deleted |
| `KIN-v2/KIN_Apollo510D_Lite_Template/` (a current checkout of upstream, unregistered submodule) | becomes the **platform pin** inside whatever umbrella remains, or is dropped in favour of the canonical checkout |
| `FIRMWARE/AP510DL_TEMPLATE/` (diverged: ahead 5 / behind 150) | its 5 commits are **re-landed against current upstream** (`bc1ce66`), then this checkout is retired |
| the website | consumes built wasm artefacts from the two pins; holds no library source |

## 5. Rules worth enforcing from day one

1. **No library source in a consumer.** A CI check in each consumer greps for
   library-owned paths and fails.
2. **No back-reference.** No `kin-engines` artefact names `leafos`. Unenforced;
   see §2.5 and `docs/CI.md` §4.
3. **Generated or it did not happen.** The op surface and the wire exist only as
   generated artefacts, verified by regeneration.
4. **Pins, not branches.** A consumer pins a **commit**: normally the one a
   release tag names, otherwise a commit whose gate was measured green and which
   the pin record names together with that measurement. A branch pointer is not a
   version, and neither is `HEAD`. The rule is against *floating*, not against
   untagged shas — a sha is the strongest anti-floating statement available,
   because it cannot be re-pointed the way a tag can.
5. **The op table is the only cross-repo API.** If two repos need to agree about
   something else, it is either a port (leafOS's problem) or it belongs in the
   platform.

## 6. The inventory result (2026-10-16, read-only audit)

### The two template checkouts are diverged, and the objects do not overlap

| | `FIRMWARE/AP510DL_TEMPLATE` | `KIN-v2/KIN_Apollo510D_Lite_Template` |
|---|---|---|
| HEAD | `0f69a4d` (Oct-16), 21 commits | `bc1ce66` (Sep-16), **228 commits** |
| vs origin | its own `origin/main` ref is **stale (Aug-14)**; diverged | **in sync** at fetch time |
| Contains | KDP **v1**, `creative_runtime`, Cordio BLE, `stdio_itm` | KDP **v2**, four-layer Gyrfalcon, `app_runtime`, `ble_mini_host`, `segger_rtt`, Cordio removed, panic forensics |
| Local work | clean | **4 untracked files of its own** (`docs/AUDIT_REPO-2026-09-16.md`, `docs/SMP_PAIRING_GAPS.md`, `python/`, `.pi/extensions/colab-mcp-proxy/`) |

Shared root `a5ecfaf`; neither HEAD is provably an ancestor of the other locally, because the
two object stores do not overlap at the tips and a fetch was out of scope. What is certain:
the **KIN checkout is the live line**, and the **AP510DL working copy holds the only copy of
five commits** — the entire `platform/web/` browser sketch host plus today's audit fixes.

**Rescue list (never delete, re-land onto the live line):**
`f789b21` (browser sketch host: `platform/web/*`, `serve.mjs`, `PLAYER_EXPORT`),
`54be1e9` (untrack the `ghidra/` RE database), `3af6399` (changelog), `fac78f0` (six device-path
fixes), `0f69a4d` (eight browser-host fixes + the input stall guard).

### `src/` dispositions (34 modules, from the audit)

| Verdict | Modules |
|---|---|
| Take the KIN copy — newer | `display_service` (616L Gyrfalcon path vs 234L), `wasm_engine` (682L + `wasm_engine_abi.h`), `audio_service` (AIC3204), `bond_store` (+ host-neutral `bond_store_core`), `library_manager`, `main.c` |
| Take KIN **v2** — v1 superseded | `kdp_encoder`, `kdp_protocol.h`, `kdp_stream`, `kdp_transport` |
| Promote to `leafos` | `native_mailbox` — OS IPC primitive, portable, no HAL |
| Delete — superseded | `creative_runtime` (→`app_runtime`), `ble_peripheral` + `stdio_itm` + `ports/` + `patches/` (Cordio is gone) |
| Vendor glue | `nema_custom_malloc.h`, `cmake/{NemaGFX,WAMR,TinyUSB,Bluetooth}.cmake` |
| Keep in place | `boards/`, `config/`, `cmake/`, `tools/`, `tests/`, `docs/` (rewrite `KDP.md` v1), `sketches/`, `third_party/`, `modules/` (generated) |
| Junk — delete after verifying untracked | **177 remaining `* 2*` duplicate paths** (`third_party/wamr/** 2`, and empty `platform/wasm 2`, `ports/cordio 2`, `patches/ble 2`, `sketches/starter 2`) |

### Gyrfalcon: two *independent* engines, compared before adoption

Zero shared symbols. The website's is a **1-bit/128×128 Sharp LS013 canvas** (`lk_canvas`,
`lk_paint`, `gfx_disc`, `gfx_ring`) plus a separate RGB222 colour path; upstream's is the
**RGB565 four-layer engine whose ops mirror the KDP v2 wire 1:1**. Feature-wise upstream is
strictly richer except in four areas the website owns: **dirty-line/cost instrumentation**,
**ordered dither + RGB222 + 1-bit formats**, **BAM16 trig with disc/ring/outline ops**, and
**paletted blit**. Adoption is therefore a merge, not a choice — but it is held open until the
semantic comparison lands (span-generator byte-identity, colour/blend/dither conventions across
all four implementations including the device and the JS host, and the font/glyph path). If the
rasterisers disagree on a single bit, adopting upstream invalidates the website's goldens and
changes what the mirror shows, so that comparison decides the merge, not the feature table.

## 7. Open

- **Where the umbrella lives**, if one is wanted at all: a thin repo holding the
  four pins plus integration gates, or no umbrella and let `ap510dl-template` be
  the integration point. Leaning to no umbrella until the split has bedded in.
- **How the website consumes built artefacts** — submodule + build step, or
  committed `.wasm` per pin. The "zero dependencies, no build step" goal for the
  browser host pushes toward committed artefacts with a byte-drift gate.
- **Which files from the KIN checkout's 4 untracked entries are wanted** before
  that checkout is retired.
