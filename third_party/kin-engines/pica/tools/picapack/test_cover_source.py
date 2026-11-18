"""test_cover_source.py — cover_source decodes real vendored JPEGs.

Run: cd pica/tools/picapack && python3 -m unittest -v test_cover_source
Also discovered by the pica/tests gate when run from there via the
picapack module import path below.

Pins the contract of the real decoder:
* cover_source(sha, src_px) reads the vendored JPEG whose sha256 is
  `sha` (fixtures/cover/*.jpg), decodes it to RGB rows, centre-crops
  to square and resamples to src_px;
* box_downscale + quantise444 are unchanged: art_payload is exactly
  box_downscale(cover_source(sha, 2*edge), edge) quantised to RGB444;
* a malformed hash and a hash with no vendored JPEG are named
  PackError refusals, never invented pixels.
"""
import hashlib
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import picapack  # noqa: E402

COVER_DIR = os.path.normpath(os.path.join(
    HERE, "..", "..", "fixtures", "cover"))
SLUGS = ["a-love-supreme", "bitches-brew", "dummy", "innervisions",
         "london-calling", "ok-computer", "remain-in-light", "rumours",
         "the-low-end-theory", "vespertine"]


def sha_of(slug):
    with open(os.path.join(COVER_DIR, slug + ".jpg"), "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()


class CoverSourceTest(unittest.TestCase):
    def test_ten_vendored_masters_exist_and_are_jpegs(self):
        for slug in SLUGS:
            path = os.path.join(COVER_DIR, slug + ".jpg")
            self.assertTrue(os.path.isfile(path), path)
            with open(path, "rb") as fh:
                self.assertEqual(fh.read(2), b"\xff\xd8", slug)

    def test_cover_source_returns_square_rgb_rows(self):
        sha = sha_of("dummy")
        for src_px in (32, 104):
            rows = picapack.cover_source(sha, src_px)
            self.assertEqual(len(rows), src_px)
            for row in rows:
                self.assertEqual(len(row), src_px)
                for px in row:
                    self.assertEqual(len(px), 3)
                    self.assertTrue(all(0 <= v <= 255 for v in px))

    def test_cover_source_is_deterministic(self):
        sha = sha_of("rumours")
        self.assertEqual(picapack.cover_source(sha, 32),
                         picapack.cover_source(sha, 32))

    def test_cover_source_is_not_the_hash_band_standin(self):
        # The old stand-in produced at most 4 distinct colours. A real
        # sleeve produces hundreds at 104px; if this ever collapses to a
        # palette, the decoder has been replaced by the stand-in again.
        rows = picapack.cover_source(sha_of("innervisions"), 104)
        distinct = {px for row in rows for px in row}
        self.assertGreater(len(distinct), 100)

    def test_different_covers_give_different_rows(self):
        a = picapack.cover_source(sha_of("dummy"), 32)
        b = picapack.cover_source(sha_of("vespertine"), 32)
        self.assertNotEqual(a, b)

    def test_art_payload_is_box_and_quantise_of_cover_source(self):
        # The pipeline after cover_source is unchanged, exactly.
        sha = sha_of("ok-computer")
        for edge in (52, 176):
            want = picapack.box_downscale(
                picapack.cover_source(sha, edge * picapack.COVER_SRC_MULT),
                edge)
            payload = picapack.art_payload(sha, edge)
            self.assertEqual(len(payload), 2 * edge * edge)
            for i, row in enumerate(want):
                for j, (r, g, b) in enumerate(row):
                    p = payload[2 * (i * edge + j)] \
                        | (payload[2 * (i * edge + j) + 1] << 8)
                    self.assertEqual(
                        p, (picapack.quantise444(r) << 8)
                        | (picapack.quantise444(g) << 4)
                        | picapack.quantise444(b))

    def test_malformed_and_unknown_hashes_are_refused(self):
        with self.assertRaises(picapack.PackError):
            picapack.cover_source("not-a-hash", 32)
        with self.assertRaises(picapack.PackError) as caught:
            picapack.cover_source("ab" * 32, 32)
        self.assertIn("no vendored JPEG", str(caught.exception))

    # Pinned digests of cover_source(slug, 104), sha256 of the RGB
    # bytes in row-major order. These are the INDEPENDENT golden for
    # the decoder: they were validated against Pillow's libjpeg at
    # authoring time (all ten masters: max per-channel diff 3/255,
    # mean < 0.08, run 2026-11-15) and then committed as literals.
    # test_pack.py's pixel oracle imports picapack.cover_source, so
    # without this pin a decoder bug present when catalog.seed.pack
    # was generated would be self-consistent and pass there; with it,
    # any crop/channel/refinement change moves these digests and
    # fails here even if test_pack passes. Regenerating them requires
    # re-validating against an independent decoder, not just re-running
    # the packer.
    PINNED_104 = {
        "a-love-supreme": "12d93da78f3bd5ac9c7e3bdde3867ef1165757bb255a82aae34e4300780a3846",
        "bitches-brew": "062b3b713d39cff014ba3f1eea00627d1f946e00981d8f82e59d9f4833e20ff8",
        "dummy": "b8ec193416c2a84bf4201c5774602853c20492f0e1de69b54d88ef749c794d91",
        "innervisions": "eee0ea4db850a67143f66f84e0d9144a15434ee97e0707ee867615d1a7e2251e",
        "london-calling": "17b98cadeca1e2f299c82700e86a1858970906fef5100036d60d6a4b914ebb6d",
        "ok-computer": "bf3d67101db1757bee5f025940da9aca52c445db1020961ac26640f69ce0ebea",
        "remain-in-light": "4f7d4258bb5ad43d6e9ba51f132a26df8167a165373d0675ed6964637b38e717",
        "rumours": "8b42300a194549909cbd5c7245c6c61f2bca00b9388bdc3453da31951ad4ab6a",
        "the-low-end-theory": "cc67da1a1a654a1c28c2dc3773054a69bdaf4fce9c76eb022aca8c8f82656d77",
        "vespertine": "fefa81f85601232950aede88c8a06845b45993374a4771d8ec839cda4849530c",
    }

    def test_cover_source_output_is_pinned(self):
        for slug, want in self.PINNED_104.items():
            rows = picapack.cover_source(sha_of(slug), 104)
            got = hashlib.sha256(
                bytes(v for row in rows for px in row for v in px)
            ).hexdigest()
            self.assertEqual(got, want, slug)

    def test_pure_decoder_matches_pillow_when_available(self):
        # Pillow is an external oracle here (libjpeg), never the
        # production path: picapack._decode_jpeg is always pure, so
        # this test must call PIL directly, not picapack._decode_jpeg.
        try:
            from PIL import Image
            import io
        except ImportError:
            self.skipTest("Pillow not available")
        with open(os.path.join(COVER_DIR, "dummy.jpg"), "rb") as fh:
            data = fh.read()
        pure = picapack._decode_jpeg_pure(data)
        im = Image.open(io.BytesIO(data)).convert("RGB")
        w, h = im.size
        px = im.load()
        via_pillow = [[px[x, y] for x in range(w)] for y in range(h)]
        self.assertEqual((len(pure), len(pure[0])),
                         (len(via_pillow), len(via_pillow[0])))
        max_diff = 0
        total = 0
        n = 0
        for y in range(len(pure)):
            for x in range(len(pure[0])):
                for c in range(3):
                    d = abs(pure[y][x][c] - via_pillow[y][x][c])
                    max_diff = max(max_diff, d)
                    total += d
                    n += 1
        self.assertLessEqual(max_diff, 3)
        self.assertLess(total / n, 0.5)


if __name__ == "__main__":
    unittest.main()
