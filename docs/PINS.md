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
| `third_party/leafos/` | `https://github.com/two1zero3/leafOS.git` | tag `v0.40.1`, commit `1e5a97f58f4d40ac027d235bebd25696bebf2d2f` | 303 | `579893628d6e37f68ed9fce3a4ed279d482fa3ff60ad9c244d89f380d4460eaf` |
| `third_party/kin-graphics/` | `https://github.com/KIN-Audio-Disc/kin-graphics.git` | untagged commit `b67e1b858687e09cc37587de94b2c92ce4e6b12f` | 172 | `7f4249e7e70a16cd58f8fe51759195896437a54f0db4ea492b69e926f2b1515a` |
| `third_party/kin-audio/` | `https://github.com/KIN-Audio-Disc/kin-audio.git` | untagged commit `9c2b5663892bf67b1cac1d093fc8ec2c63ac1435` | 390 | `d18658c94c72c6b928a2dc531c05da3f299cc26ae624db79ac52ddc95c26c8de` |
| `third_party/kin-motion/` | `https://github.com/KIN-Audio-Disc/kin-motion.git` | untagged commit `e40812db6f265e3796aec06b6061c92cd14fb0c8` | 52 | `a4d54dfde7391179e74ddde0eae8a207cb7f515beb28adea53d34d0cb663daa4` |
| `third_party/kin-wireless/` | `https://github.com/KIN-Audio-Disc/kin-wireless.git` | untagged commit `62efc91e25ae5960a73245ea1ffdc9da2bd35266` | 71 | `66bc60c66651fa76a1fc56f1ca43af016c541cc2ed5e3dcdd4648aa8349f66fc` |
| `third_party/kin-system/` | `https://github.com/KIN-Audio-Disc/kin-system.git` | untagged commit `64f39f5c1d794c04772029e3ab39258a1e3fcb12` | 14 | `91a67b94de2925f5d1ce95bcc70dd8631269fd7379cb327f25ecfe0154591805` |
| `third_party/wamr/` | `https://github.com/wasm-micro-runtime/wasm-micro-runtime` | tag `WAMR-2.4.6`, commit `0fa421193212b3fb45c7f59ec53662cc2851fcc7` | 1895 | `b7440866ff1cd08284f24df68f85380d3dfcd69ffe1693688cbd0a31a06439f0` |
<!-- END GENERATED PIN TABLE -->

<!-- BEGIN GENERATED VENDORED SIZE -->
Tracked size: 38,642,552 bytes (36.85 MiB) — leafos 4,956,558, kin-graphics 2,462,159, kin-audio 9,962,277, kin-motion 394,735, kin-wireless 288,862, kin-system 84,958, wamr 20,493,003.
RTIC foundation: `rust/rtic/Cargo.lock` sha256 `9cc05701c35627ecef306d52fee324970178a139c0a3a27c6e91ce5cb8555b44` (rtic `2.4.0`).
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

The leafOS pin is the LOCAL untagged branch head
<!-- PIN:leafos.commit.short -->`1e5a97f`<!-- /PIN --> (28 commits past `v0.38.1`).
It carries 23 `state_core` fields, the lane-selective state door and handshake
524371; release goldens now refuse skipped cases and browse moves saturate.
The re-vendor used the manual steps below with
`check_pins.py --write --only leafos`; the guest bytes and pin were rebuilt from
that exact local commit by leafOS's `scripts/build-creative-guest.mjs` and
`scripts/gen-guest-pin.mjs`. See docs/GUEST_BINDING.md.

`leafos` at the pinned commit records `kin-engines` as a submodule at
`third_party/kin-engines` pinned to
`489f0b89c2a0c14a3a7cc995b3616fe3ca7d5318` (read from `git ls-tree HEAD
third_party/kin-engines` in the source tree). Its vendored `.gitmodules` still
names that retired monorepo URL: it is frozen historical vendored bytes, and
changing it would mean re-vendoring leafOS and regenerating its manifest, so it
is deliberately left untouched. That gitlink is leafOS's own local pin; this
template deliberately vendors the five public family pins instead, headed by
<!-- PIN:kin-graphics.commit -->`b67e1b858687e09cc37587de94b2c92ce4e6b12f`<!-- /PIN -->
for the KDP/gyrfalcon authority. `leafos` also records
`external/references/p5js` at
`da6bd6157c98b8b110f1000b9e119948cf81ca35`. Neither gitlink is materialised
inside the vendored leafos tree (that would duplicate 10 MiB);
`check_pins.py` skips gitlinks, and the trees sit side by side instead.

<!-- PIN:wamr.tag -->`WAMR-2.4.6`<!-- /PIN --> is the tag on the pinned upstream
commit. Its tree is vendored with
`git archive` from that commit, not from a checkout: 85 upstream text blobs
contain CRLF, and `third_party/wamr/** -text` in `.gitattributes` keeps git from
normalising them on the way into the index. The manifest therefore hashes the
upstream bytes, and a fresh checkout reproduces it exactly.

WAMR <!-- PIN:wamr.tag.version -->2.4.6<!-- /PIN --> AS-path timing is measured
by the one `[INFO] AS: ... draw_us=... cycles=...` boot line emitted on the first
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
commit `70306ed605794a612a6bb119c669acf997da970a`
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
