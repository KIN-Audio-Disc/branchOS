# Vendored library pins

The template is the device platform: it *consumes* two libraries. Both are
vendored copies under `third_party/` at a pinned commit, verified byte-for-byte
by `tools/check_pins.py` (the `check-pins` leg of `make ci`).

| Vendored tree | Source | Pin | Files | Manifest sha256 |
| --- | --- | --- | --- | --- |
| `third_party/leafos/` | `https://github.com/two1zero3/leafos.git` | tag `v0.12.24`, commit `08fff83b41cc685d30b42de505bc2ca5158c30a3` | 168 | `e2318b465d215d52679d3c9bdbc69a62e17aa8bc71f75774d016b048bdac1732` |
| `third_party/kin-engines/` | `https://github.com/two1zero3/kin-engines.git` | untagged, commit `73564e50021d2f8fcab8e5d83d0611d7959690f7` | 406 | `6cf0c05b4082a874261f1992a070b98d96c8b7d264cd8b51891d623691edd3df` |

Tracked size: 13,005,321 bytes (12.40 MiB) — leafos 4,214,273, kin-engines
8,791,048. `kin-engines` has ten engine directories (`gyrfalcon`, `nautilus`,
`noctilio`, `morpho`, `weaver`, `kestrel`, `sepia`, `luscinia`, `pica`,
`arachnid`) and only some are reachable from leafos, but the whole *tracked*
tree is well under the point where a subset would be worth the divergence, so
all of it is vendored: what leafos's own `.gitmodules` pins is the whole
repository, and a subset would mean a manifest that no longer answers "is this
the commit?".

`leafos` records `kin-engines` as a submodule at `third_party/kin-engines`
pinned to `73564e5` — the same commit vendored here. That gitlink is *not*
materialised inside the leafos tree (it would duplicate 8.4 MiB); `check_pins.py`
skips gitlinks, and the two trees sit side by side instead.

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

    python3 tools/check_pins.py            # verify: offline, no git, no network
    python3 tools/check_pins.py --write    # regenerate PINS.json from the sources

Verification reads only `third_party/PINS.json` and the vendored bytes. For each
file it recomputes git's blob sha (`sha1(b"blob <len>\0" + bytes)`) and compares
against the manifest, then checks the manifest's own sha256. It fails, naming the
path, on a **modified** file, a **missing** file and an **extra** file, and it
fails by name if a recorded commit in `PINS.json` differs from the pin identity
in the tool — so a hand-edited hash cannot pass. It is content-only: file modes
(the executable bit) are not part of the manifest.

`--write` is the only mode that touches git: it reads `git ls-tree -r <commit>`
from each source repository (default `~/Desktop/FIRMWARE/<name>`, override with
`--source leafos=/path`), writes the manifest from what that commit contains —
not from whatever the working tree holds — then verifies the vendored tree
against it before exiting.

## How to update a pin

1. In the source repository, land the change and note the new commit.
2. Edit the commit (and tag, if any) in the `PINS` table of
   `tools/check_pins.py`.
3. Re-vendor the tree, tracked files only, in the vendored directory:

       rm -rf third_party/leafos
       mkdir -p third_party/leafos
       git -C ~/Desktop/FIRMWARE/leafos archive <commit> | tar -x -C third_party/leafos

4. Regenerate the manifest and take the tree with it, in one commit:

       python3 tools/check_pins.py --write

5. Commit `third_party/<name>/`, `third_party/PINS.json` and
   `tools/check_pins.py` together — they are one pin, and a commit that carries
   only some of them fails `make check-pins` for everyone else.

## The one hard rule

**Never edit a file under `third_party/leafos/` or `third_party/kin-engines/`.**
A local patch is invisible upstream, breaks the pin, and is lost the next time
the tree is re-vendored. Change it in `leafos` or `kin-engines`, then re-vendor
and update the pin. If a patch really must exist before upstream can take it,
put it in `patches/` as a reviewable diff against the pin — never in the
vendored bytes.

Stray editor or OS droppings (`__pycache__/`, `.DS_Store`) inside a vendored
tree are *extra files* and fail the check: delete them, do not exempt them.
