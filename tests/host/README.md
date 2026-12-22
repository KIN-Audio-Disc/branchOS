# Host tests

The firmware is in `src/`. These tests build it **on the host** —
`cmake --preset host-debug && ctest --preset host-debug` — and they link those same
sources rather than a copy of them (`CMakeLists.txt` here is the whole arrangement).
A host build is the only way to run most of this logic without a board, which is why
what these fixtures pin matters so much.

**A failing host test is a finding about the code or about the fixture, never an
invitation to loosen the assertion.** Three things in particular are pinned and
must stay pinned:

1. `tests/host/fixtures/catalog.seed.pack` — a **verbatim** copy of pica
   3.0.0's pack, 676,908 B, sha256 `a3b960ea…d70b`, wire v3. Its ten records
   each carry the single non-repeatable 12-byte `AUDIO` frame (`0x000A`) and ten
   non-zero audio ids, so it is the image an id→bytes test has to use. If it
   stops matching pica's file, re-copy it and say so in the commit; do not
   re-pack it here.
2. `tests/host/fixtures/catalog.none.pack` — the pre-provisioning refusal
   branch in v3 form, 361 B, sha256 `fe62651a…94ee`, packed with pica 3.0.0's
   pica's packer (the vendored Rust `picapack` reproduces it byte for byte) from
   the master recorded in docs/CATALOG.md §1. Every record
   carries an explicit 12-byte `NONE` `AUDIO` frame and `audio_asset == 0`.
3. The two `/audio.index` goldens in `tests/host/test_asset_store.c`: a 96-byte
   synthetic manifest (crc `0x173FDF68`) and the real 416-byte ten-entry
   manifest (crc `0xC1402DF8`). They are what makes a reader/writer disagreement
   fail here instead of on a device.

Neither pack is a live catalogue. A device reads `/catalog.pica` out of its own
partition; these files are host-only data (docs/CATALOG.md §1, docs/ASSETS.md §2).
