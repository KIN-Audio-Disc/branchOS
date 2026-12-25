# Vendored library pins

The template is the device platform: it *consumes* seven pinned libraries —
leafOS, the five public `kin-*` family repositories, and WAMR. All are vendored
copies under `third_party/` at a pinned commit, verified byte-for-byte by
`tools/check_pins.py` (the `check-pins` leg of `make ci`).

The release table, the tracked-size line and the values inside the marked
`PIN:` spans are generated from `third_party/PINS.json` and the pin identity in
`tools/check_pins.py`. Do not edit those values by hand: run
`python3 tools/check_pins.py --write-doc` (or `--write` after a re-vendor).
A stale generated value fails `make check-pins` just like a modified vendored
file. The prose around them is hand-written and stays.

<!-- BEGIN GENERATED PIN TABLE -->
| Vendored tree | Source | Pin | Files | Manifest sha256 |
| --- | --- | --- | --- | --- |
| `third_party/leafos/` | `https://github.com/two1zero3/leafOS.git` | tag `v0.41.0`, commit `9d08d1a97e9ee6f429cbbb18687f99b632d114a8` | 283 | `136b6432cdf69e865088e2206aa875f0834a705f3c9dfeac28012ca039a34ba9` |
| `third_party/kin-graphics/` | `https://github.com/KIN-Audio-Disc/kin-graphics.git` | untagged commit `f81c2783cb62bfd5aab083fe9131992cd472a3e4` | 175 | `0fc7758711308b7111660d8136ec0aecc4cc860625c6d8b10dab2d98f91a842d` |
| `third_party/kin-audio/` | `https://github.com/KIN-Audio-Disc/kin-audio.git` | untagged commit `9c2b5663892bf67b1cac1d093fc8ec2c63ac1435` | 390 | `d18658c94c72c6b928a2dc531c05da3f299cc26ae624db79ac52ddc95c26c8de` |
| `third_party/kin-motion/` | `https://github.com/KIN-Audio-Disc/kin-motion.git` | untagged commit `e40812db6f265e3796aec06b6061c92cd14fb0c8` | 52 | `a4d54dfde7391179e74ddde0eae8a207cb7f515beb28adea53d34d0cb663daa4` |
| `third_party/kin-wireless/` | `https://github.com/KIN-Audio-Disc/kin-wireless.git` | untagged commit `41e4eb36b70677c6267d1d2f992e254021e0a608` | 96 | `476b4bdc77fa85edd0c27a116278fc93d357743ca1df0df13fb050ffe026b2a4` |
| `third_party/kin-system/` | `https://github.com/KIN-Audio-Disc/kin-system.git` | untagged commit `64f39f5c1d794c04772029e3ab39258a1e3fcb12` | 14 | `91a67b94de2925f5d1ce95bcc70dd8631269fd7379cb327f25ecfe0154591805` |
| `third_party/wamr/` | `https://github.com/wasm-micro-runtime/wasm-micro-runtime` | tag `WAMR-2.4.6`, commit `0fa421193212b3fb45c7f59ec53662cc2851fcc7` | 1895 | `b7440866ff1cd08284f24df68f85380d3dfcd69ffe1693688cbd0a31a06439f0` |
<!-- END GENERATED PIN TABLE -->

<!-- BEGIN GENERATED VENDORED SIZE -->
Tracked size: 38,036,796 bytes (36.27 MiB) — leafos 4,163,643, kin-graphics 2,512,225, kin-audio 9,962,277, kin-motion 394,735, kin-wireless 425,955, kin-system 84,958, wamr 20,493,003.
RTIC foundation: `rust/rtic/Cargo.lock` sha256 `d53697a0ace039be66b7c695d864dcc5891b3388fc131b666994e97c6928fadd` (rtic `2.4.0`).
<!-- END GENERATED VENDORED SIZE -->

The retired monorepo has been replaced by five public family repositories,
each pinned at the commit in the generated table above:
`kin-graphics` (`gyrfalcon`, `kdp`, `morpho`, `sepia`, `shared`), `kin-audio`
(`noctilio`, `pica`, `weaver`, `catalog`, `luscinia`), `kin-motion` (`nautilus`),
`kin-wireless` (`minible`, `miniuwb`) and `kin-system` (`arachnid`). Their trees
are vendored from tarballs fetched with
`gh api /repos/KIN-Audio-Disc/<family>/tarball/<sha>` (strip the one top-level
component), never as clones: a clone would bring a `.git` into the pinned tree.
`third_party/kin-engines/` remains only as a compatibility directory of
tracked symlinks into those five trees, so every existing CMake, host-test and
leafOS path keeps resolving; it is not a pin and holds no vendored bytes.

All five pins are untagged commit pins; `kdp-v0.0.1` is an older annotated tag,
not a pin. `kin-graphics`'s `docs/KDP_V0.0.1_ADR.md` records the historical
wire walks. `kdp/ops/ops.json` is the op-table authority and `gyrfalcon/ops/*`
is a byte-identical compatibility mirror, which `tools/check_generated.py`
reads from `kdp/ops/`.

The leafOS pin is the C-free v0.41.0 release commit
<!-- PIN:leafos.commit.short -->`9d08d1a`<!-- /PIN --> (pinned by commit from
the `release-v0.41.0` lane, the UI-framework tree; the owner tags v0.41.0 and
the cascade re-pins to the tag later). The tree carries the TypeScript guest
and the two published wasm artefacts under `dist/` (`leafos-core.wasm`
175,937 B, sha256 `117abed7…`, zero imports; `leafos-creative.wasm` 90,947 B,
sha256 `18afdfd…`, ABI 524374, 34 leafos + 6 albatross imports, 2/2 fixed
pages) and their three pin JSONs.
No C translation unit ships in it: branchOS compiles no native leafOS code and
instantiates the two wasm modules in WAMR instead (the pure-WAMR host,
`src/creative_guest.c`). The re-vendor used
`check_pins.py --write --only leafos --source leafos=<checkout>` and
`tools/check_generated.py --write`. See docs/GUEST_BINDING.md.

`leafos` at the pinned commit records the five family repositories and
`external/references/p5js` as gitlinks (`third_party/kin-graphics` is the same
<!-- PIN:kin-graphics.commit -->`f81c2783cb62bfd5aab083fe9131992cd472a3e4`<!-- /PIN -->
pin this repository vendors for the KDP/gyrfalcon authority). None of them is
materialised inside the vendored leafos tree (that would duplicate every family
tree); `check_pins.py` skips gitlinks, and the trees sit side by side instead.

<!-- PIN:wamr.tag -->`WAMR-2.4.6`<!-- /PIN --> is the tag on the pinned upstream
commit. Its tree is vendored with
`git archive` from that commit, not from a checkout: 85 upstream text blobs
contain CRLF, and `third_party/wamr/** -text` in `.gitattributes` keeps git from
normalising them on the way into the index. The manifest therefore hashes the
upstream bytes, and a fresh checkout reproduces it exactly.

WAMR <!-- PIN:wamr.tag.version -->2.4.6<!-- /PIN --> AS-path timing is measured
by the one `[INFO] AS: ... total_us=... cycles=...` boot line emitted on the first
presented frame by `src/ui_source_as.c` (counter in `src/as_timing.h`). Its
`budget_us=33300` is a **device** measurement of the 30 Hz panel present budget;
host tests only prove the instrumentation runs with a monotonic host clock and
must never be read as a device budget pass.

`third_party/PINS.json` is generated and holds, per library, the commit, the tag
(or nothing), the vendored path, the file count and a manifest: one
`<git-blob-sha>  <path>` line per file, sorted, plus the sha256 over those lines.
That one number summarises a whole tree and is greppable in a changelog.

## The owned codec crates (kin-lib, not vendored)

The MP3, ID3 and JPEG engines are not vendored trees: they are kin-lib's owned
`lib-mp3`, `lib-id3` and `lib-jpeg` crates, consumed through their `lib_*` C ABI
(ADR 0005). `rust/rtic/Cargo.toml` names them as path dependencies resolved at
`../../../kin-lib/crates/lib-<name>` — the sibling kin-lib checkout beside this
repository — with `default-features = false`, so the image still links one Rust
archive (`libap510_rtic.a`). The host tests link kin-lib's `libkincapi.a`
`lib-capi` facade from the same checkout. CI checks out kin-lib at the pinned
commit `838c89b368e9172c9ef751cabdf2e96ac67a826b`
(`.github/workflows/ci.yml`, "Check out the pinned sibling kin-lib"); a missing
kin-lib or cargo fails configure instead of falling back to a vendored codec.
The retired in-tree `dr_mp3`, `src/id3.c` and `src/kdp_jpeg_{decode,encode}.c`
copies are deleted.

## Why vendored, not a submodule

The owner decided this on 2026-11-13 (F1). The reason is already in this
repository: `nsx.lock` records, per module, `url` + `commit` + `vendored_at` +
`content_hash`. A vendored copy with a recorded commit and a hash is the dialect
this repo speaks, and it keeps the property that matters here — a clone builds
with no network, and the platform can say out loud whether the OS core it embeds
has moved. A submodule would make a green `make ci` depend on whether `git
submodule update` happened to run, and this repository has never had a
`.gitmodules` (`git log --all -- .gitmodules` is empty); it does not gain one
here.

## How the check works

    python3 tools/check_pins.py             # verify: offline, no git, no network
    python3 tools/check_pins.py --check     # explicit spelling of that verification
    python3 tools/check_pins.py --check-doc  # verify docs/PINS.md's generated fields only
    python3 tools/check_pins.py --write      # regenerate PINS.json and the doc from the sources
    python3 tools/check_pins.py --write-doc  # regenerate the doc's fields from the manifest
    python3 tools/check_pins.py --selftest   # prove a one-byte doc drift fails

Verification reads only `third_party/PINS.json`, the vendored bytes and the
generated fields in `docs/PINS.md`. For each file it recomputes git's blob sha
(`sha1(b"blob <len>\0" + bytes)`) and compares against the manifest, then checks
the manifest's own sha256. It fails, naming the path, on a **modified** file, a
**missing** file and an **extra** file, and it fails by name if a recorded commit
in `PINS.json` differs from the pin identity in the tool or if a generated value
in `docs/PINS.md` is stale — so a hand-edited hash cannot pass. It is
content-only: file modes (the executable bit) are not part of the manifest. A
symlink is hashed as its git blob (the target path bytes), never followed.
The tracked-size line sums the git blob lengths of those same verified bytes.

`--write` is the only mode that touches git: for the git-sourced pins (leafos,
wamr) it reads `git ls-tree -r <commit>` from the source repository (default
`/Volumes/KIN/FIRMWARE/<name>`, override with `--source leafos=/path`), writing
the manifest from what that commit contains — not from whatever the working
tree holds. The five tarball-sourced family pins have no `.git`, so their
manifest is read from the vendored tree itself; use
`--only kin-graphics --only kin-audio --only kin-motion --only kin-wireless
--only kin-system` to re-manifest just those trees and carry the other pins
through unchanged. Either way it regenerates the doc's generated fields from
the manifest, then verifies everything before exiting. `--write-doc` does the
doc half offline; `--selftest` mutates only a scratch copy of the doc.

## How to update a pin

1. In the source repository, land the change and note the new commit.
2. Edit the commit (and tag, if any) in the `PINS` table of
   `tools/check_pins.py`.
3. Re-vendor the tree, tracked files only, in the vendored directory. For a
   git-sourced pin:

       rm -rf third_party/leafos
       mkdir -p third_party/leafos
       git -C /Volumes/KIN/FIRMWARE/leafOS archive <commit> | tar -x -C third_party/leafos

   For a family pin, download the tarball at the pinned SHA and strip its
   single top-level component (no `.git` is fetched):

       rm -rf third_party/kin-graphics
       mkdir -p third_party/kin-graphics
       gh api /repos/KIN-Audio-Disc/kin-graphics/tarball/<sha> \
           | tar -xz --strip-components=1 -C third_party/kin-graphics

4. Regenerate the manifest and the generated doc fields, and take the tree with
   them in one commit:

       python3 tools/check_pins.py --write

   Add `--only <family>` flags when only family pins moved, so leafOS and WAMR
   are carried through byte-for-byte.

5. Commit `third_party/<name>/`, `third_party/PINS.json`,
   `docs/PINS.md` and `tools/check_pins.py` together — they are one pin, and a
   commit that carries only some of them fails `make check-pins` for everyone
   else.

## The one hard rule

**Never edit a file under `third_party/leafos/`, the five
`third_party/kin-<family>/` trees or `third_party/wamr/`.** A local patch is
invisible upstream, breaks the pin, and is lost the next time the tree is
re-vendored. `third_party/kin-engines/` is only compatibility symlinks: do not
retarget or add files there to work around an upstream change. Change it
upstream, then re-vendor and update the pin. If a patch really must exist
before upstream can take it, put it in `patches/` as a reviewable diff against
the pin — never in the vendored bytes.

Stray editor or OS droppings (`__pycache__/`, `.DS_Store`) inside a vendored
tree are *extra files* and fail the check: delete them, do not exempt them.
