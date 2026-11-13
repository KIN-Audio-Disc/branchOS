# HOUSEKEEPING — duplicate / doc / ring-constant / untracked census

Read-only census, 2026-10-17. No file was edited, moved, or deleted to produce
this (`git log`/`git show`/`git diff`/`grep`/`find`/`cmp` only).
Every claim cites `file:line`, a command, or a count; the rest is under OPEN.

Tree states at census time (counts below are only valid for these):

| Tree | HEAD / branch | Status |
|---|---|---|
| `FIRMWARE/AP510DL_TEMPLATE` | `0f69a4d` | clean (`git status -uall` empty; `git ls-files \| grep -c " 2"` = 0) |
| `FIRMWARE/KIN-v2` | `8e2d598` (was `aa7801d` at dispatch) | `M KIN_Apollo510D_Lite_Template, M gyrfalcon/*`, `?? docs/RASTER_MERGE_REPORT.md`, `?? gyrfalcon/ops/generated/ops_abi.h` |
| `KIN-v2/KIN_Apollo510D_Lite_Template` | branch `gyrfalcon-raster-merge` @ `decd62e` | `M src/gyrfalcon_core.h, src/gyrfalcon_prim.c, src/gyrfalcon_raster.c, tests/test_gyrfalcon_prim.c, tests/test_gyrfalcon_raster.c`; `?? .pi/extensions/colab-mcp-proxy/, docs/AUDIT_REPO-2026-09-16.md, docs/SMP_PAIRING_GAPS.md, python/, tools/raster_digest/` (4 at dispatch + 1 new) |
| `WEBSITE` | `6b91595` | not censused for dups (out of scope); ring + doc overlap only |

Tree movement since dispatch: `KIN-v2/gyrfalcon/` grew `CMakeLists.txt`,
`CMakePresets.json`, `build/`, `tools/`, `ops/` (counted below); the checkout
grew branch `gyrfalcon-raster-merge` + untracked `tools/raster_digest/`.
Outer `* 2*` count moved 23 → 25 (`+gyrfalcon/build/host-debug/libops_codec 2.a`,
`+gyrfalcon/build/host-release/.../LastTest 2.log`).

## 1. `* 2*` paths — headline: this is mostly `rmdir`, not a merge

`find <tree> -name "* 2*" | wc -l` (fresh, 2026-10-17):

| Tree | Total | Excluded (`third_party/`, `ghidra/`, any `build`/`.build`, `.venv/`, `.git/`, caches) | In-scope |
|---|---|---|---|
| `AP510DL_TEMPLATE` | 178 (≈ the "~177" in the brief) | 173 | **5** |
| `KIN-v2` outer (excl. nested checkout) | 25 | 24 | **1** |
| `KIN_Apollo510D_Lite_Template` checkout | 523 (= 459 `build/` + 54 `.venv/` + 6 `ios/.build` + 4 `ghidra/`) | 523 | **0** |

Classification (`cmp`/`diff -r -q` per path; empty dir = safe-delete
regardless of base content since deleting it destroys zero bytes):

| Tree | Empty-dir dup (safe `rmdir`) | Byte-identical file | Divergent | Unique-but-misnamed |
|---|---|---|---|---|
| AP510DL excl. | 160 | 4 | 8 | 1 |
| AP510DL in-scope | **5** | 0 | 0 | 0 |
| KIN-checkout excl. | 38 | 426 | 45 | 14 |
| OUTER excl. | 2 | 1 | 20 + 1 type-mismatch | 1 |
| OUTER in-scope | 0 | 0 | 0 | **1** |

Bytes (`find` + `getsize` sums over all `* 2*` paths; empty dirs hold 0 file
bytes — only a dir entry each):

| Class | AP510DL | KIN-checkout | OUTER |
|---|---|---|---|
| All `* 2*` file bytes on disk | 15,475 B | 30,267,288 B (~28.9 MiB) | 1,781,756 B (~1.7 MiB) |
| of which byte-identical + empty-dir (safe reclaim) | 1,647 B | 1,918,368 B (~1.8 MiB) | 0 B file content* |
| In-scope reclaimable | **0 B** (5 empty dirs) | n/a (nothing in scope) | **0 B** (1 dir, no files) |

\* OUTER identical class = 1 file of 0 content bytes in the classifier's
bucket (`gyrfalcon/build/host-debug/libops_codec 2.a` is divergent, 130520vs
130520 B — same size, differing bytes; `nox…/bench/libnoctilio 2.a` likewise
59904vs59904 B). Divergent same-size pairs are stale rebuilds, not copies.

### 1a. In-scope items (the only ones a cleaner may touch)

All 5 AP510DL dups are empty dirs whose base exists and is git-tracked; none
of the 6 is referenced by any tracked file (`git ls-files | grep -c " 2"` = 0).
Authority = the base, evidenced by `git log -1 -- <base>` date, not filename:

| Dup (`* 2`, 0 entries via `ls -A`) | Base exists, tracked | Base last commit (authority) |
|---|---|---|
| `AP510DL_TEMPLATE/patches/ble 2` | yes, 3 tracked paths | `c4098b9` 2026-07-25 |
| `AP510DL_TEMPLATE/platform/wasm 2` | yes, 4 tracked paths | `f789b21` 2026-10-16 |
| `AP510DL_TEMPLATE/ports/cordio 2` | yes, 4 tracked paths | `c4098b9` 2026-07-25 |
| `AP510DL_TEMPLATE/sketches/starter 2` | yes, 1 tracked path | `c4098b9` 2026-07-25 |
| `AP510DL_TEMPLATE/modules/nsx-ambiq-sdk/modules 2` | yes, 23 entries, 0 tracked (parent `modules/nsx-ambiq-sdk/` is generated per `modules/.gitignore:4`) | n/a — generated tree; base is the live one |

| Unique-but-misnamed (in-scope) | Evidence | Verdict |
|---|---|---|
| `KIN-v2/nautilus/build 2` (contains only empty `CMakeFiles/4.3.1`, `CMakeFiles/CMakeScratch`; `find … -type f \| wc -l` = 0; sibling `nautilus/build` does **not** exist) | rename, not delete. Suggested `build/` — **OPEN**: confirm no script references `build 2` first (`grep -rn "build 2" KIN-v2/nautilus` not run) |

### 1b. Divergent copies — authority

**Zero divergent copies are in scope.** All 74 divergent `* 2*` paths sit in
excluded dirs. The authority rule for every one of them is content + ignore
status, not filename/mtime: the base is authoritative because the `* 2*` copy
is unreferenced regenerable output. Evidence (applies to all 74):

- `.venv/` and `build*/`, `ios/KDPKit/.build/` are git-ignored
  (`git check-ignore -v`: `.gitignore:20:/.venv/`, `.gitignore:2:/build*/`,
  `.gitignore:3:ios/KDPKit/.build/` in the checkout).
- No live file references any `* 2*` artifact
  (`grep -rn "build 2\.ninja\|rules 2\.ninja\|compile_commands 2" build/ CMakeLists.txt Makefile` = empty).
- Sample content proofs: `.venv/…/filelock/version.py` vs `version 2.py`
  differ only in `__version__ '3.32.2'` vs `'3.32.0'`
  (`diff` lines 21–22) — the base matches the installed env, the dup is a
  stale install; `build/host-tests/build 2.ninja` (231,599 B) vs `build.ninja`
  (289,876 B) are two different configure generations — ninja only reads
  `build.ninja`.
- `.git/index 2` (both trees), `.git/modules/…/config 2`, `…/index 2`:
  git internals, never touch; base authoritative by definition.
- Same-size divergent pairs (`libnoctilio 2.a` 59904vs59904 B,
  `libops_codec 2.a` 130520vs130520 B, `le_audio_services.c 2.o` 40696vs40696 B,
  etc.): stale objects from a different build invocation — delete with the
  parent `build/` dir, never individually.

Full divergent roster (path — `base_bytes` vs `dup_bytes`; all excluded):

AP510DL (8): `third_party/wamr/samples/sgx-ra/…/VerifyEvidence 2.csproj.nuget.dgspec.json` 2743vs2753;
`…/Debug/net8.0/VerifyEvidence 2.GeneratedMSBuildEditorConfig.editorconfig` 743vs745;
`…/VerifyEvidence 2.AssemblyInfoInputs.cache` 65vs65;
`…/VerifyEvidence 2.AssemblyInfo.cs` 994vs1000;
`…/VerifyEvidence 2.assets.cache` 162vs162;
`ghidra/ap510l_cm4.rep/user/~index 2.dat` 263vs59;
`ghidra/ap510l_cm4.rep/idata/~index 2.dat` 323vs191;
`.git/index 2` 293206vs8745.

KIN-checkout (45): `ios/KDPKit/.build/…/KDPTransport 2.dia` 268vs2588;
`…/KDPProtocol 2.dia` 268vs12592; `.venv/bin/virtualenv 2` 257vs310;
`.venv/…/python_discovery/_discovery 2.py` 22032vs16894;
`…/_specifier 2.py` 10457vs10416; `.venv/…/filelock/version 2.py` 522vs522;
`…/filelock/_lease 2.py` 15152vs14547; `…/filelock/_async 2.py` 6111vs5209;
`…/filelock/_async_read_write 2.py` 13325vs13971;
`.venv/…/virtualenv/version 2.py` 522vs522;
`.venv/…/colorlog/formatter 2.py` 9130vs8413;
`ghidra/…/user/~index 2.dat` 194vs59; `ghidra/…/idata/~index 2.dat` 261vs191;
`build/apollo510dL_evb/compile_commands 2.json` 4757198vs3884422;
`build/apollo510dL_evb/build 2.ninja` 4869304vs4057251;
`build/apollo510dL_evb/_nsx/nsx_cmsis_nn/libnsx_cmsis_nn 2.a` 25218vs154838;
`build/apollo510dL_evb/CMakeFiles/rules 2.ninja` 10987vs15849;
`build/gcc-release-ble/miniBLE/…/miniBLE.c 2.obj` 17472vs14008;
`…/le_audio_services.c 2.obj` 10688vs10688;
`build/host-tests-gcc/compile_commands 2.json` 180236vs180264;
`build/host-tests-gcc/build 2.ninja` 281629vs279374;
`build/host-tests-gcc/CMakeFiles/rules 2.ninja` 34143vs32144;
`build/gcc-release-ble-mini/compile_commands 2.json` 3253321vs3229432;
`build/gcc-release-ble-mini/build 2.ninja` 3359215vs3335350;
`build/gcc-release-ble-mini/miniBLE/libminiBLE 2.a` 134914vs129222;
`build/gcc-debug/compile_commands 2.json` 3300521vs4930251;
`build/gcc-debug/build 2.ninja` 3420663vs5053011;
`build/gcc-debug/CMakeFiles/rules 2.ninja` 11409vs10927;
`build/gcc-debug/miniBLE/libminiBLE 2.a` 410354vs405690;
`build/host-tests/build 2.ninja` 289876vs231599;
`build/host-tests/CMakeCache 2.txt` 15500vs15975;
`build/host-tests/CMakeFiles/rules 2.ninja` 32865vs29712;
`build/host-tests/CMakeFiles/CTestScript 2.cmake` 4451vs4455;
`build/host-tests/CMakeFiles/TargetDirectories 2.txt` 9657vs8930;
`build/host-tests/CMakeFiles/CMakeConfigureLog 2.yaml` 116563vs145533;
`build/host-tests/…/test_miniBLE.c 2.o` 897672vs693592;
`…/mini_cig.c 2.o` 49016vs49024; `…/gatt_mini.c 2.o` 190928vs172112;
`…/l2cap_classic.c 2.o` 122448vs122352; `…/smp_mini.c 2.o` 100464vs87192;
`…/le_audio_services.c 2.o` 40696vs40696; `…/mini_iso.c 2.o` 25120vs25136;
`…/hci_mini.c 2.o` 479232vs471904; `…/ble_mini_kdp.c 2.o` 6376vs6376;
`build/host-tests/Testing/Temporary/LastTest 2.log` 55772vs47508.

OUTER (21): `noctilio/build/bench/libnoctilio 2.a` 59904vs59904;
`noctilio/build/verify/libnoctilio 2.a` 161464vs160064;
`noctilio/build/verify/build 2.ninja` 65455vs63436;
`noctilio/build/verify/CMakeFiles/rules 2.ninja` 15367vs14728;
`noctilio/build/verify/…/LastTest 2.log` 16406vs15537;
`noctilio/build/host-debug/libnoctilio 2.a` 161592vs160208;
`noctilio/build/host-debug/build 2.ninja` 71874vs65290;
`noctilio/build/host-debug/CMakeFiles/rules 2.ninja` 16956vs15363;
`…/test_format.c 2.o` 10408vs7760; `…/test_gain.c 2.o` 13584vs10784;
`…/test_pan.c 2.o` 9312vs7544;
`noctilio/build/host-debug/…/LastTest 2.log` 17391vs15697;
`noctilio/build/asan/libnoctilio 2.a` 657072vs652776;
`noctilio/build/asan/build 2.ninja` 67998vs65895;
`noctilio/build/asan/CMakeFiles/rules 2.ninja` 15365vs14726;
`noctilio/apps/CassettePlayer/.build/debug 2` (type-mismatch: dir vs file);
`gyrfalcon/build/host-release/…/LastTest 2.log` 1817vs1817;
`gyrfalcon/build/host-debug/libops_codec 2.a` 130520vs130520;
`.git/index 2` 16338vs10344;
`.git/modules/KIN_Apollo510D_Lite_Template/config 2` 569vs57;
`.git/modules/KIN_Apollo510D_Lite_Template/index 2` 529360vs293848.

Unique-but-misnamed in excluded dirs (16, rename-or-ignore — all regenerable,
no action needed): AP510DL `ghidra/…/user/~journal 2.dat` (no base);
KIN-checkout 4 × `ios/KDPKit/.build/…/KDP* 2.swift-*` (Swift index shards),
`ghidra/…/user/~journal 2.dat`, 6 × `build/*/Testing/Temporary/LastTest 2.tmp*`,
2 × `CTestCheckpoint 2.txt`, `build/host-tests/CMakeFiles/CMakeScratch 2`;
OUTER `noctilio/build/asan/…/LastTest 2.tmpc81c5`.

## 2. Doc-consolidation map (nothing edited)

Live `KIN-v2/docs/` is now 7 files (brief listed 4; `+HARDWARE.md` 19l,
`+GYRFALCON_BLEND_MIGRATION.md` 356l, `+RASTER_MERGE_REPORT.md` 294l untracked)
plus `notion/README.md`; `leafos/docs/` = `OS_MODEL.md` 114l, `KERNEL.md` 87l,
`ABI.md` 85l, `ADR/0001-the-wire-is-the-interface.md` 65l (all untracked).
Checkout `docs/` = 42 files; `WEBSITE/docs/` = 18 + `archive/` + `evidence-2026-10-09/`.

| Live doc | Duplicates (same claim, second home) | Canonical home (recommendation) |
|---|---|---|
| `KIN-v2/docs/ARCHITECTURE.md` 35l — "topology decided 2026-10-16, two libraries + two consumers" | Checkout `docs/ARCHITECTURE.md` (8-system inventory table, "canonical inventory") and `WEBSITE/docs/ARCHITECTURE.md` (SvelteKit/Stripe/D1) describe **different** architectures under the same filename — title collision, not content overlap | Keep all three; rename is **OPEN** (e.g. `ARCHITECTURE_FIRMWARE_LIBS.md` here). Canonical for the split decision: `KIN-v2/docs/REPO_TOPOLOGY.md` §1–§5 |
| `KIN-v2/docs/REPO_TOPOLOGY.md` 141l §6 "two template checkouts diverged, objects do not overlap" | Checkout `docs/STATUS.md`, `ROADMAP.md`; WEBSITE `ARCHITECTURE.md` → Libraries (animal-named `packages/`, rename log 2026-10-09) | `REPO_TOPOLOGY.md` canonical for the split; per-system status stays in checkout `STATUS.md`/`ROADMAP.md` |
| `KIN-v2/docs/DISPLAY.md` 187l (working format/packings/flush/dither) | Checkout `docs/GYRFALCON.md` 186l ("One op model, four consumers", KDP v2 = wire) + `CREATIVE_PLATFORM.md`; WEBSITE `KIN_SPEC.md` §3a–§3c (panels) + `GYRFALCON_NAUTILUS.md` 108l (p5-verbs direction 2026-10-13) | **Conflict to adjudicate, not a merge**: `DISPLAY.md`'s contract vs `GYRFALCON.md`'s NemaP-accelerated stack vs `GYRFALCON_NAUTILUS.md`'s "no engine added to firmware". Canonical home **OPEN** — needs the gyrfalcon-raster-merge decision first |
| `KIN-v2/docs/GYRFALCON_MERGE.md` 127l (adopt upstream 4-layer stack) + `GYRFALCON_BLEND_MIGRATION.md` 356l (blend census) + `RASTER_MERGE_REPORT.md` 294l (digest-verified, "5 px figure does not reproduce" §2) | Checkout `docs/GYRFALCON.md` (design contract 2026-08-12); live merge work in `src/gyrfalcon_{core,raster,prim}*` on branch `gyrfalcon-raster-merge` | Merge specs live here until the branch lands, then **archive** into checkout `docs/GYRFALCON.md` as the parity proof; `RASTER_MERGE_REPORT.md` should be committed, not left untracked |
| `KIN-v2/docs/HARDWARE.md` 19l (emulator-goldens → EVK → SiFli; NemaGFX rollback lever "per the Apollo template's `docs/GYRFALCON.md`") | Checkout `docs/HARDWARE.md` (Apollo510D Lite EVB table: `0x00410000…`, MRAM 2 MiB, eMMC 7.84 GB) | Complementary, not duplicate: keep both; the EVB table is canonical in the checkout |
| `leafos/docs/OS_MODEL.md` + `KERNEL.md` + `ABI.md` + `ADR/0001` (untracked; tick/input/screens/layers, "the wire is the interface", fixed-point) | WEBSITE `docs/LEAFOS.md` 291l (emulator/testbed, fixed tick, determinism) + `LEAFOS_SDK.md` 220l (browser simulator as-built) + `tests/leafos-abi.test.mjs`; `ARCHITECTURE.md` admits "the website came to own the only real implementation of leafOS" | Direction is stated in-tree (promote `WEBSITE/packages/leafos`, not re-write); until the split lands the **implementation** canonical home is `WEBSITE/packages/leafos/`, the **model** canonical home is `leafos/docs/`. Commit `leafos/docs/` first — a canonical home that is untracked is not canonical |

## 3. Ring-ratio constants — every definition and assertion

Zero hits in `KIN-v2` outer and the KIN checkout
(`grep -rn MEASURED_HOLE_RATIO|MEASURED_GAP_RATIO|RING_INNER_R|RING_OUTER_R`
with only `--exclude-dir=.git`, minus `build/`/`.venv/` noise = empty;
`platform/web*` does not exist in the checkout — only `platform/wasm/`;
`grep -rn "399" src/ tools/ desktop/ tests/ docs/ models/` = hash/address
false positives only, e.g. `docs/MAC_BLE_TOOLING.md:174`). A re-measurement
touches exactly two source trees:

| # | File:line | Kind |
|---|---|---|
| 1 | `FIRMWARE/AP510DL_TEMPLATE/platform/web/ring.js:18` `export const MEASURED_HOLE_RATIO = 250 / 399;` | definition |
| 2 | `FIRMWARE/AP510DL_TEMPLATE/platform/web/ring.js:21` `export const MEASURED_GAP_RATIO = 0.02;` | definition |
| 3 | `FIRMWARE/AP510DL_TEMPLATE/platform/web/ring.js:107` `const gap = MEASURED_GAP_RATIO * od;` | use |
| 4 | `FIRMWARE/AP510DL_TEMPLATE/platform/web/input.js:57-58` `export const RING_INNER_R = 64;` / `export const RING_OUTER_R = 252;` | definitions (px at the host canvas scale, not ratios) |
| 5 | `FIRMWARE/AP510DL_TEMPLATE/platform/web/input.js:111` `if (r2 < RING_INNER_R² \|\| r2 > RING_OUTER_R²)` | use (dead-zone gate) |
| 6 | `FIRMWARE/AP510DL_TEMPLATE/platform/web/host.test.mjs:267-268` `assert.equal(MEASURED_HOLE_RATIO, 250 / 399); assert.equal(MEASURED_GAP_RATIO, 0.02);` | assertions (imports at :31-32, :53-54; relational check at :626) |
| 7 | `FIRMWARE/AP510DL_TEMPLATE/platform/web/host.test.mjs:274` `const gap = MEASURED_GAP_RATIO * 200;` | use |
| 8 | `FIRMWARE/AP510DL_TEMPLATE/CHANGELOG.md:110` `` (`RING_INNER_R`..`RING_OUTER_R`) `` | prose mention (drag-through-centre fix) |
| 9 | `WEBSITE/apps/store/src/lib/ring/geometry.ts:29` `export const MEASURED_HOLE_RATIO = 250 / 399;` (comment :28 "measured ≈ 250/399") | definition |
| 10 | `WEBSITE/apps/store/src/lib/ring/geometry.ts:32` `export const MEASURED_GAP_RATIO = 0.02;` (comment :31 "measured ≈ 2%") | definition |
| 11 | `WEBSITE/apps/store/src/routes/kin/+page.svelte:10,28-30,33,36,318` import + `RING_RO = 470; RING_RH = RING_RO * MEASURED_HOLE_RATIO; RING_GAP = MEASURED_GAP_RATIO * 2 * RING_RO` + stroke-width use | uses |
| 12 | `WEBSITE/tests/leafos-abi.test.mjs:152-154` `RING_RO = 470; RING_RH = RING_RO * (250 / 399); RING_GAP = 0.02 * 2 * RING_RO` (+ uses :158, :161, :167-168, :172, :177) | **hard-coded literals, not imports** — the stale-constant hideout; update here too |
| 13 | `WEBSITE/apps/store/.svelte-kit/output/…/kin/_page.svelte.js:25-26,72-73` | generated build output of #11 — do not hand-edit, rebuild |

Note: no `RING_INNER_R`/`RING_OUTER_R` equivalent exists in WEBSITE
(`grep` over `apps/ packages/ workers/ scripts/ migrations/` = only #9–#13);
the px-scale dead-zone constants (64/252) live only in the AP510DL host.

## 4. Untracked paths in the KIN checkout — triage

(`git status --porcelain=v1`: 4 at dispatch + new `?? tools/raster_digest/`.)

| Path | Size | Recoverable from history? | Evidence | Verdict |
|---|---|---|---|---|
| `docs/AUDIT_REPO-2026-09-16.md` 416l/24,995 B | **No** — `git log --all -- docs/AUDIT_REPO-2026-09-16.md` empty; absent from `AP510DL_TEMPLATE/docs/`; unreferenced by any tracked file (`grep -rln` hits only itself) | Read-only 5-shard audit vs `cbad14e` ("`main` is red in CI… 7 consecutive pushes"); sibling tracked audits `AUDIT_2026-08-13.md`, `AUDIT_ARCH-2026-08-16.md` cover different dates/scopes | **KEEP — commit**. Unique evidence, cites file:line per its header |
| `docs/SMP_PAIRING_GAPS.md` 241l/18,951 B | **No** — same `git log --all` emptiness; absent from AP510DL_TEMPLATE; answers dispatch (a)–(d) per its own §4 (unverified — see OPEN) | Scoped to tracked `docs/BLE_MIGRATION.md` §P2 items 2–4 vs committed miniBLE SMP/GATT/bond-store code at `cbad14e` | **KEEP — commit** (or fold into `BLE_MIGRATION.md` §P2; do not drop — the pairing analysis exists nowhere else) |
| `python/` (6 paths: 3 empty dirs `quant/`, `distill/`, `model/` + `notebooks/kin_asr_dev.ipynb` 27,811 B, 25 cells) | **No** — `git log --all -- python/` and `-- "*kin_asr_dev*"` both empty; no `python/` in AP510DL_TEMPLATE; `git ls-files \| grep -c "^python/"` = 0 | Notebook: "KIN-ASR v2.2 — Development Notebook", Colab/`nvidia-smi`/torch, "Every number here maps to a §6 table" — pairs with tracked `KIN-ASR-v1.0-spec-final.md`, `KIN-ASR-v2.2-spec.md`. Dev/ablation vehicle per its own Cell 0 (unverified execution — see OPEN) | **KEEP notebook, drop empty dirs**: commit `python/notebooks/kin_asr_dev.ipynb` (+ a `python/README.md` or `.gitkeep` stating the `quant/distill/model` plan if the layout is intentional); empty dirs are not tracked by git anyway |
| `.pi/extensions/colab-mcp-proxy/` (`index.ts` only) | **No** (local-only by design) | WS→Colab MCP WebSocket bridge ("eliminates the stdio connection failures"); only reference is the untracked audit doc; tracked `.pi/` has 25 files (`agents/`, `extensions/agent-board|ask|orchestrator.ts`, `settings.json`) with no proxy entry | **OPEN, lean DELETE**: machine-local tool config, not repo source — unless the team standardises on it, in which case commit + register alongside the other three `extensions/*.ts`. No tracked consumer breaks either way |
| (new, 5th) `tools/raster_digest/digest_engine.c` 154l | n/a — working file of the active branch | Header: "ENGINE side" digest driver for `GYRFALCON_MERGE.md` item 2, twin of the `/tmp`-only website driver; verbatim outputs feed `KIN-v2/docs/RASTER_MERGE_REPORT.md` | **KEEP — commit on the branch**; it is the proof behind the merge report |

## OPEN (could not verify — no inference offered)

1. Whether `grep -rn "build 2" KIN-v2/nautilus` or any CMake file references
   `nautilus/build 2` (rename pre-condition for §1a).
2. Whether `docs/SMP_PAIRING_GAPS.md` §4 actually answers (a)–(d) correctly
   (content audit, not a census task).
3. Whether `python/notebooks/kin_asr_dev.ipynb` executes clean (needs GPU
   Colab; census only read its JSON: 25 cells, kernelspec python3).
4. Canonical home for the display/gyrfalcon contract (§2, DISPLAY row) —
   blocked on the `gyrfalcon-raster-merge` landing, which is in flight.
5. `KIN-v2/docs/ARCHITECTURE.md` vs same-named docs in the other two trees —
   three same-named different-scoped files; rename needs an owner decision.
6. This census is a snapshot of moving trees (see status table); re-run
   `find <tree> -name "* 2*" | wc -l` and `git status --porcelain=v1` before
   acting — expected drift: `gyrfalcon/build/`, `gyrfalcon-raster-merge`.
