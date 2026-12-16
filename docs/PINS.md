# Vendored library pins

The template is the device platform: it *consumes* three libraries. All are
vendored copies under `third_party/` at a pinned commit, verified byte-for-byte
by `tools/check_pins.py` (the `check-pins` leg of `make ci`).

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
| `third_party/kin-engines/` | `https://github.com/KIN-Audio-Disc/kin-graphics.git` | untagged commit `efdffd090a16e591ed1f97a84a5fc9d50c343eac` | 608 | `3966d759c1c47ce681f48114faa389c651f593547273bc315d2a45f0652a6c71` |
| `third_party/wamr/` | `https://github.com/wasm-micro-runtime/wasm-micro-runtime` | tag `WAMR-2.4.6`, commit `0fa421193212b3fb45c7f59ec53662cc2851fcc7` | 1895 | `b7440866ff1cd08284f24df68f85380d3dfcd69ffe1693688cbd0a31a06439f0` |
<!-- END GENERATED PIN TABLE -->

<!-- BEGIN GENERATED VENDORED SIZE -->
Tracked size: 37,779,776 bytes (36.03 MiB) — leafos 4,956,558, kin-engines 12,330,215, wamr 20,493,003.
RTIC foundation: `rust/rtic/Cargo.lock` sha256 `31f95336b947b6f9457daae47f52d6148e2f4605d790d9fe9da05c648aaba5b4` (rtic `2.4.0`).
<!-- END GENERATED VENDORED SIZE -->

The vendored `kin-engines` tree came from the old monorepo, which had no single
successor: its source cell now names `kin-graphics` because this pin's authority
is the KDP/gyrfalcon display core (`site/docs/ADR/0003-family-repos.md`). The
pinned commit is still the old monorepo commit, not a `kin-graphics` tag; moving
it is an owner-authorised release cascade, not a document edit.

`kin-engines` has thirteen engine directories (`gyrfalcon`,
`nautilus`, `noctilio`, `morpho`, `weaver`, `sepia`, `luscinia`,
`pica`, `arachnid`, `catalog`, the protocol engine `kdp`, `minible` and
`miniuwb`); `kestrel` was
retired upstream and only some are
reachable from leafos, but the whole *tracked* tree is well under the point
where a subset would be worth the divergence, so all of it is vendored: what
leafos's own `.gitmodules` pins is the whole repository, and a subset would
mean a manifest that no longer answers "is this the commit?".

The pinned commit is untagged; `kdp-v0.0.1` is an older annotated tag, not the
pin. The source tree's `docs/KDP_V0.0.1_ADR.md` records the historical wire
walks. `kdp/ops/ops.json` is the op-table authority and `gyrfalcon/ops/*` is a
byte-identical compatibility mirror, which `tools/check_generated.py` reads
from `kdp/ops/`.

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
third_party/kin-engines` in the source tree). That gitlink is leafOS's own
local pin; this template deliberately vendors the separate untagged authority
<!-- PIN:kin-engines.commit -->`efdffd090a16e591ed1f97a84a5fc9d50c343eac`<!-- /PIN -->
with the arachnid wrap and pica bounds fixes plus the `minible` and
`miniuwb` host-neutral engines. `leafos` also records
`external/references/p5js` at
`da6bd6157c98b8b110f1000b9e119948cf81ca35`. Neither gitlink is materialised
inside the vendored leafos tree (that would duplicate 10 MiB);
`check_pins.py` skips gitlinks, and the two trees sit side by side instead.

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

`--write` is the only mode that touches git: it reads `git ls-tree -r <commit>`
from each source repository (default `/Volumes/KIN/FIRMWARE/<name>`, override with
`--source leafos=/path`), writes the manifest from what that commit contains —
not from whatever the working tree holds — regenerates the doc's generated
fields from that manifest, then verifies everything before exiting. `--write-doc`
does the doc half offline; `--selftest` mutates only a scratch copy of the doc.

## How to update a pin

1. In the source repository, land the change and note the new commit.
2. Edit the commit (and tag, if any) in the `PINS` table of
   `tools/check_pins.py`.
3. Re-vendor the tree, tracked files only, in the vendored directory:

       rm -rf third_party/leafos
       mkdir -p third_party/leafos
       git -C /Volumes/KIN/FIRMWARE/leafOS archive <commit> | tar -x -C third_party/leafos

4. Regenerate the manifest and the generated doc fields, and take the tree with
   them in one commit:

       python3 tools/check_pins.py --write

5. Commit `third_party/<name>/`, `third_party/PINS.json`,
   `docs/PINS.md` and `tools/check_pins.py` together — they are one pin, and a
   commit that carries only some of them fails `make check-pins` for everyone
   else.

## The one hard rule

**Never edit a file under `third_party/leafos/`, `third_party/kin-engines/` or
`third_party/wamr/`.** A local patch is invisible upstream, breaks the pin, and
is lost the next time the tree is re-vendored. Change it upstream, then
re-vendor and update the pin. If a patch really must exist before upstream can take it,
put it in `patches/` as a reviewable diff against the pin — never in the
vendored bytes.

Stray editor or OS droppings (`__pycache__/`, `.DS_Store`) inside a vendored
tree are *extra files* and fail the check: delete them, do not exempt them.
