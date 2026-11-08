# Host tests

The firmware is in `src/`. These tests build it **on the host** —
`cmake --preset host-debug && ctest --preset host-debug` — and they link those same
sources rather than a copy of them (`CMakeLists.txt` here is the whole arrangement).
A host build is the only way to run most of this logic without a board, which is why
what these fixtures pin matters so much.

**A failing host test is a finding about the code or about the fixture, never an
invitation to loosen the assertion.** Three things in particular are pinned and
must stay pinned:

1. `tests/host/fixtures/catalog.seed.pack` — the frozen golden,
   1,103,671 B, sha256 `1224dbc8…1277`. It has no `AUDIO` frame at all and
   `audio_asset == 0` in every record, which is the pre-provisioning refusal.
2. `tests/host/fixtures/catalog.audio.pack` — a **verbatim** copy of pica's
   current pack, 676,888 B, sha256 `6d614fa0…5488`. Its ten records declare ten
   non-zero audio ids, so it is the image an id→bytes test has to use. If it
   stops matching pica's file, re-copy it and say so in the commit; do not
   re-pack it here.
3. The two `/audio.index` goldens in `tests/host/test_asset_store.c`: a 96-byte
   synthetic manifest (crc `0x173FDF68`) and the real 416-byte ten-entry
   manifest (crc `0xC1402DF8`). They are what makes a reader/writer disagreement
   fail here instead of on a device.

Neither pack is a live catalogue. A device reads `/catalog.pica` out of its own
partition; these files are host-only data (docs/CATALOG.md §1, docs/ASSETS.md §2).
