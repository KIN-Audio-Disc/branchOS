"""Host-side tests for the single AUDIO (0x000A) frame and audio/<sha256>.<ext>.

Covers the consumer-side path handling of ADR 0007 §2 under pica 3.0:
  * the pica pack frame walk in tools/catalog_ingest.py: one 12-byte AUDIO
    frame per record, all codecs plus NONE zeros, the retired 10-byte AUDIO
    payload and AUDIO2 (0x000B) frame refused with no fallback, repeated and
    malformed frames refused, asset/core agreement, and the v3 pack header
    (v2 packs refused by name);
  * the asset key extension set and ext <-> codec agreement;
  * tools/kin_provision.py and tools/provision_emmc.py manifest key validation
    and extension-preserving copy/verify.
"""

import hashlib
import json
import pathlib
import struct
import sys
import tempfile
import unittest
import zlib

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import catalog_ingest  # noqa: E402
import kin_provision  # noqa: E402
import provision_emmc  # noqa: E402

EXT_BY_CODEC = {
    1: "mp3",
    2: "wav",
    3: "flac",
    4: "aac",
    5: "opus",
    6: "ogg",
    7: "m4a",
}
BITS_BY_CODEC = {
    1: 16,
    2: 16,
    3: 24,
    4: 16,
    5: 16,
    6: 16,
    7: 24,
}


def audio_payload(codec, channels, bits, rate, asset):
    """The pica 3.0 AUDIO (0x000A) payload: 12 bytes, little-endian."""
    return struct.pack("<HBBII", codec, channels, bits, rate, asset)


def retired_audio_payload(codec, channels, rate, asset, bits=0):
    """The retired 10-byte AUDIO payload; kept only to prove it is refused."""
    return struct.pack("<BBII", codec, channels, rate, asset)


def frame(frame_id, payload):
    return (frame_id, payload)


def make_pack(records, version=3):
    """A minimal pica pack carrying the given (id, core, frames)."""
    rec_blob = bytearray()
    for record_id, core_asset, frames in records:
        core = bytearray(36)
        struct.pack_into("<I", core, 0, record_id)
        struct.pack_into("<I", core, 30, core_asset)
        struct.pack_into("<H", core, 34, len(frames))
        rec_blob += core
        for fid, payload in frames:
            rec_blob += struct.pack("<HH", fid, len(payload)) + payload
    header = bytearray(48)
    header[0:4] = b"PICA"
    struct.pack_into("<HH", header, 4, version, 48)
    struct.pack_into("<HH", header, 8, 0, 0)  # vocab_count, role_count
    struct.pack_into("<I", header, 12, 0)  # string_count
    struct.pack_into("<I", header, 16, len(records))
    struct.pack_into("<I", header, 20, 48)  # vocab_off
    struct.pack_into("<I", header, 24, 48)  # roles_off
    struct.pack_into("<I", header, 28, 48)  # strings_off
    struct.pack_into("<I", header, 32, 52)  # records_off (after empty string table)
    total = 52 + len(rec_blob)
    struct.pack_into("<I", header, 36, total)
    struct.pack_into("<HH", header, 40, 0, 0)  # flags, reserved
    crc = zlib.crc32(bytes(header[:44])) & 0xFFFFFFFF
    struct.pack_into("<I", header, 44, crc)
    return bytes(header) + struct.pack("<I", 0) + bytes(rec_blob)


class AudioPackFrameTests(unittest.TestCase):
    def test_single_audio_frame_all_codecs_and_none(self):
        records = [
            (
                0,
                0,
                [
                    frame(
                        catalog_ingest.FRAME_AUDIO,
                        audio_payload(catalog_ingest.AUDIO_CODEC_NONE, 0, 0, 0, 0),
                    )
                ],
            )
        ]
        expected = [(0, 0, 0, 0, 0)]
        for codec in range(1, 8):
            asset = 0x11000000 + codec
            bits = BITS_BY_CODEC[codec]
            channels = 1 if codec == 2 else 2
            rate = 48000 if codec == 2 else 44100
            frames = [
                (
                    catalog_ingest.FRAME_AUDIO,
                    audio_payload(codec, channels, bits, rate, asset),
                )
            ]
            records.append((codec, asset, frames))
            expected.append((codec, channels, bits, rate, asset))
        found = catalog_ingest.parse_pack_audio(make_pack(records))
        self.assertEqual(len(found), len(expected))
        for record, (codec, channels, bits, rate, asset) in zip(found, expected, strict=True):
            self.assertEqual(record.audio.codec, codec)
            self.assertEqual(record.audio.channels, channels)
            self.assertEqual(record.audio.bits_per_sample, bits)
            self.assertEqual(record.audio.sample_rate, rate)
            self.assertEqual(record.audio.asset, asset)
            if codec != catalog_ingest.AUDIO_CODEC_NONE:
                self.assertEqual(
                    catalog_ingest.asset_key_for(codec, "ab" * 32),
                    f"audio/{'ab' * 32}.{EXT_BY_CODEC[codec]}",
                )

    def test_none_frame_must_state_all_zero_metadata(self):
        asset = 0x12345678
        cases = {
            "channels1": (audio_payload(0, 1, 0, 0, 0), 0),
            "bits16": (audio_payload(0, 0, 16, 0, 0), 0),
            "rate44100": (audio_payload(0, 0, 0, 44100, 0), 0),
            "asset_nonzero": (audio_payload(0, 0, 0, 0, asset), asset),
            "core_nonzero": (audio_payload(0, 0, 0, 0, 0), asset),
        }
        for name, (payload, core_asset) in cases.items():
            with self.subTest(name=name):
                with self.assertRaises(catalog_ingest.IngestError):
                    catalog_ingest.parse_pack_audio(
                        make_pack([(9, core_asset, [frame(catalog_ingest.FRAME_AUDIO, payload)])])
                    )

    def test_retired_10_byte_audio_payload_refused(self):
        asset = 0x12345678
        payload = retired_audio_payload(catalog_ingest.AUDIO_CODEC_MP3, 2, 44100, asset)
        self.assertEqual(len(payload), 10)
        with self.assertRaises(catalog_ingest.IngestError) as caught:
            catalog_ingest.parse_pack_audio(
                make_pack([(9, asset, [frame(catalog_ingest.FRAME_AUDIO, payload)])])
            )
        self.assertIn("10-byte", str(caught.exception))

    def test_retired_audio2_frame_refused(self):
        asset = 0x12345678
        payload = audio_payload(catalog_ingest.AUDIO_CODEC_MP3, 2, 16, 44100, asset)
        with self.assertRaises(catalog_ingest.IngestError) as caught:
            catalog_ingest.parse_pack_audio(make_pack([(9, asset, [frame(0x000B, payload)])]))
        self.assertIn("AUDIO2", str(caught.exception))

    def test_no_prefer_or_fallback_with_retired_frames(self):
        asset = 0x12345678
        good = frame(
            catalog_ingest.FRAME_AUDIO,
            audio_payload(catalog_ingest.AUDIO_CODEC_MP3, 2, 16, 44100, asset),
        )
        retired_10 = frame(
            catalog_ingest.FRAME_AUDIO,
            retired_audio_payload(catalog_ingest.AUDIO_CODEC_MP3, 2, 44100, asset),
        )
        retired_000b = frame(
            0x000B,
            audio_payload(catalog_ingest.AUDIO_CODEC_MP3, 2, 16, 44100, asset),
        )
        cases = {
            "new_and_old_10": [good, retired_10],
            "new_and_000b": [good, retired_000b],
            "old_10_and_000b": [retired_10, retired_000b],
            "malformed_new_and_old_10": [
                frame(
                    catalog_ingest.FRAME_AUDIO,
                    audio_payload(catalog_ingest.AUDIO_CODEC_MP3, 2, 8, 44100, asset),
                ),
                retired_10,
            ],
        }
        for name, frames in cases.items():
            with self.subTest(name=name):
                with self.assertRaises(catalog_ingest.IngestError):
                    catalog_ingest.parse_pack_audio(make_pack([(9, asset, frames)]))

    def test_repeated_audio_frame_refused(self):
        asset = 0x12345678
        payload = audio_payload(catalog_ingest.AUDIO_CODEC_MP3, 2, 16, 44100, asset)
        # Same payload twice, and two valid frames that disagree: both refused.
        twice = [
            frame(catalog_ingest.FRAME_AUDIO, payload),
            frame(catalog_ingest.FRAME_AUDIO, payload),
        ]
        for frames in (
            twice,
            [
                frame(catalog_ingest.FRAME_AUDIO, payload),
                frame(
                    catalog_ingest.FRAME_AUDIO,
                    audio_payload(catalog_ingest.AUDIO_CODEC_MP3, 1, 16, 44100, asset),
                ),
            ],
        ):
            with self.assertRaises(catalog_ingest.IngestError):
                catalog_ingest.parse_pack_audio(make_pack([(9, asset, frames)]))

    def test_malformed_audio_fields_refused(self):
        asset = 0x12345678
        bad_payloads = {
            "short": audio_payload(1, 2, 16, 44100, asset)[:-1],
            "long": audio_payload(1, 2, 16, 44100, asset) + b"\x00",
            "codec8": audio_payload(8, 2, 16, 44100, asset),
            "codec65535": audio_payload(65535, 2, 16, 44100, asset),
            "channels0": audio_payload(1, 0, 16, 44100, asset),
            "channels3": audio_payload(1, 3, 16, 44100, asset),
            "mp3_bits8": audio_payload(1, 2, 8, 44100, asset),
            "wav_bits12": audio_payload(2, 2, 12, 44100, asset),
            "flac_bits32": audio_payload(3, 2, 32, 44100, asset),
            "aac_bits24": audio_payload(4, 2, 24, 44100, asset),
            "opus_bits8": audio_payload(5, 2, 8, 44100, asset),
            "vorbis_bits24": audio_payload(6, 2, 24, 44100, asset),
            "alac_bits8": audio_payload(7, 2, 8, 44100, asset),
            "rate0": audio_payload(1, 2, 16, 0, asset),
            "asset0": audio_payload(1, 2, 16, 44100, 0),
            "asset_mismatch": audio_payload(1, 2, 16, 44100, asset + 1),
        }
        for name, payload in bad_payloads.items():
            with self.subTest(name=name):
                frames = [frame(catalog_ingest.FRAME_AUDIO, payload)]
                with self.assertRaises(catalog_ingest.IngestError):
                    catalog_ingest.parse_pack_audio(make_pack([(9, asset, frames)]))

    def test_unknown_frames_are_skipped_by_size(self):
        asset = 0x12345678
        frames = [
            frame(0x0007, b"tags"),
            frame(
                catalog_ingest.FRAME_AUDIO,
                audio_payload(catalog_ingest.AUDIO_CODEC_FLAC, 2, 24, 96000, asset),
            ),
            frame(0x0008, b"user"),
        ]
        found = catalog_ingest.parse_pack_audio(make_pack([(4, asset, frames)]))
        self.assertEqual(found[0].audio.codec, catalog_ingest.AUDIO_CODEC_FLAC)
        self.assertEqual(found[0].audio.bits_per_sample, 24)

    def test_record_without_audio_frames_reports_none(self):
        found = catalog_ingest.parse_pack_audio(make_pack([(1, 0, [])]))
        self.assertIsNone(found[0].audio)

    def test_v2_pack_header_refused_by_name(self):
        asset = 0x12345678
        frames = [
            frame(
                catalog_ingest.FRAME_AUDIO,
                audio_payload(catalog_ingest.AUDIO_CODEC_MP3, 2, 16, 44100, asset),
            )
        ]
        pack = make_pack([(9, asset, frames)], version=2)
        with self.assertRaises(catalog_ingest.IngestError) as caught:
            catalog_ingest.parse_pack_audio(pack)
        message = str(caught.exception)
        self.assertIn("v2", message)
        self.assertIn("version 2", message)

    def test_bad_magic_version_and_header_size_refused(self):
        asset = 0x12345678
        frames = [
            frame(
                catalog_ingest.FRAME_AUDIO,
                audio_payload(catalog_ingest.AUDIO_CODEC_MP3, 2, 16, 44100, asset),
            )
        ]
        good = make_pack([(9, asset, frames)])
        cases = {
            "magic": b"XICA" + good[4:],
            "version4": good[:4] + struct.pack("<H", 4) + good[6:],
            "header40": good[:6] + struct.pack("<H", 40) + good[8:],
        }
        for name, pack in cases.items():
            with self.subTest(name=name):
                with self.assertRaises(catalog_ingest.IngestError):
                    catalog_ingest.parse_pack_audio(pack)

    def test_pinned_seed_fixture_is_v3_and_parses(self):
        # The committed catalog.seed.pack fixture is pica 3.0's v3 pack: ten
        # records, one explicit 12-byte AUDIO frame each (MP3 16-bit stereo
        # 44.1 kHz), non-zero asset equal to the core.
        pack = (ROOT / "tests" / "host" / "fixtures" / "catalog.seed.pack").read_bytes()
        self.assertEqual(struct.unpack_from("<H", pack, 4)[0], 3)
        self.assertEqual(
            hashlib.sha256(pack).hexdigest(),
            "a3b960ea810391a3520a70cfe535839f783cab0448122f60eb827ded7f62d70b",
        )
        found = catalog_ingest.parse_pack_audio(pack)
        self.assertEqual(len(found), 10)
        for record in found:
            self.assertIsNotNone(record.audio)
            self.assertEqual(record.audio.codec, catalog_ingest.AUDIO_CODEC_MP3)
            self.assertEqual(record.audio.channels, 2)
            self.assertEqual(record.audio.bits_per_sample, 16)
            self.assertEqual(record.audio.sample_rate, 44100)
            self.assertNotEqual(record.audio.asset, 0)
            self.assertEqual(record.audio.asset, record.core_asset)

    def test_pinned_none_fixture_is_v3_and_declares_none(self):
        # The second committed fixture is the pre-provisioning refusal branch
        # in v3 form: explicit NONE AUDIO frames and core audio_asset 0.
        pack = (ROOT / "tests" / "host" / "fixtures" / "catalog.none.pack").read_bytes()
        self.assertEqual(struct.unpack_from("<H", pack, 4)[0], 3)
        self.assertEqual(
            hashlib.sha256(pack).hexdigest(),
            "fe62651a34806dfaab7e585e903e3bd2ad502375f12f9824010e8df4913194ee",
        )
        found = catalog_ingest.parse_pack_audio(pack)
        self.assertEqual(len(found), 3)
        for record in found:
            self.assertIsNotNone(record.audio)
            self.assertEqual(record.audio.codec, catalog_ingest.AUDIO_CODEC_NONE)
            self.assertEqual(record.audio.channels, 0)
            self.assertEqual(record.audio.bits_per_sample, 0)
            self.assertEqual(record.audio.sample_rate, 0)
            self.assertEqual(record.audio.asset, 0)
            self.assertEqual(record.core_asset, 0)


class AssetKeyTests(unittest.TestCase):
    def setUp(self):
        self.digest = hashlib.sha256(b"asset-key-test").hexdigest()

    def test_key_ext_map_per_codec(self):
        for codec, ext in EXT_BY_CODEC.items():
            key = catalog_ingest.asset_key_for(codec, self.digest)
            self.assertEqual(key, f"audio/{self.digest}.{ext}")
            self.assertEqual(catalog_ingest.validate_asset_key(key, self.digest, codec), ext)
            self.assertEqual(catalog_ingest.validate_asset_key(key, self.digest), ext)
            self.assertEqual(kin_provision.validate_asset_key(key, self.digest), ext)

    def test_ext_codec_agreement_and_bad_keys(self):
        # ext/codec disagreement
        with self.assertRaises(catalog_ingest.IngestError):
            catalog_ingest.validate_asset_key(
                f"audio/{self.digest}.wav", self.digest, catalog_ingest.AUDIO_CODEC_MP3
            )
        with self.assertRaises(catalog_ingest.IngestError):
            catalog_ingest.validate_asset_key(
                f"audio/{self.digest}.mp3", self.digest, catalog_ingest.AUDIO_CODEC_WAV
            )
        bad_keys = [
            f"music/{self.digest}.mp3",
            f"audio/{self.digest}.ogg2",
            f"audio/{self.digest}.mp3x",
            f"audio/{self.digest.upper()}.mp3",
            f"audio/{'0' * 64}.mp3",
            f"audio/{self.digest}",
            f"audio/{self.digest}.tar.mp3",
            f"audio/{self.digest}.MP3",
        ]
        for key in bad_keys:
            with self.subTest(key=key):
                with self.assertRaises(catalog_ingest.IngestError):
                    catalog_ingest.validate_asset_key(key, self.digest, 1)
                with self.assertRaises(kin_provision.ProvisionError):
                    kin_provision.validate_asset_key(key, self.digest)

    def test_catalog_check_pack_and_manifest_ext_codec(self):
        digest = "11" * 32
        asset_id = int(digest[:8], 16)
        pack = make_pack(
            [
                (
                    1,
                    asset_id,
                    [
                        frame(
                            catalog_ingest.FRAME_AUDIO,
                            audio_payload(1, 2, 16, 44100, asset_id),
                        )
                    ],
                )
            ]
        )
        mp3_track = catalog_ingest.Track(
            source=pathlib.Path("a.mp3"),
            staged=pathlib.Path("stage.mp3"),
            digest=digest,
            size=10,
            duration=1.0,
            rate=44100,
            channels=2,
            tags={"title": "T", "artist": "A", "album": "B"},
            number=1,
            source_of_number="test",
        )
        with tempfile.TemporaryDirectory() as directory:
            pack_path = pathlib.Path(directory) / "catalog.pica"
            pack_path.write_bytes(pack)
            catalog_ingest._check_pack(pack_path, [mp3_track])
            manifest = pathlib.Path(directory) / "catalog.assets.json"
            manifest.write_text(
                json.dumps(
                    {
                        "assets": [
                            {
                                "id": asset_id,
                                "sha256": digest,
                                "key": f"audio/{digest}.mp3",
                            }
                        ]
                    }
                ),
                encoding="utf-8",
            )
            catalog_ingest._check_manifest(manifest, [mp3_track])
            # A WAV key for an MP3 track violates ext<->codec agreement.
            manifest.write_text(
                json.dumps(
                    {
                        "assets": [
                            {
                                "id": asset_id,
                                "sha256": digest,
                                "key": f"audio/{digest}.wav",
                            }
                        ]
                    }
                ),
                encoding="utf-8",
            )
            with self.assertRaises(catalog_ingest.IngestError):
                catalog_ingest._check_manifest(manifest, [mp3_track])

        # Non-MP3 track: single AUDIO frame and the matching .wav key.
        wav_track = catalog_ingest.Track(
            source=pathlib.Path("a.wav"),
            staged=pathlib.Path("stage.wav"),
            digest=digest,
            size=10,
            duration=1.0,
            rate=48000,
            channels=1,
            tags={"title": "T", "artist": "A", "album": "B"},
            number=1,
            source_of_number="test",
            codec=catalog_ingest.AUDIO_CODEC_WAV,
            bits_per_sample=24,
        )
        wav_pack = make_pack(
            [
                (
                    1,
                    asset_id,
                    [
                        frame(
                            catalog_ingest.FRAME_AUDIO,
                            audio_payload(2, 1, 24, 48000, asset_id),
                        )
                    ],
                )
            ]
        )
        with tempfile.TemporaryDirectory() as directory:
            pack_path = pathlib.Path(directory) / "catalog.pica"
            pack_path.write_bytes(wav_pack)
            catalog_ingest._check_pack(pack_path, [wav_track])
            self.assertEqual(wav_track.asset_key, f"audio/{digest}.wav")
            manifest = pathlib.Path(directory) / "catalog.assets.json"
            manifest.write_text(
                json.dumps(
                    {
                        "assets": [
                            {
                                "id": asset_id,
                                "sha256": digest,
                                "key": f"audio/{digest}.wav",
                            }
                        ]
                    }
                ),
                encoding="utf-8",
            )
            catalog_ingest._check_manifest(manifest, [wav_track])
            rows = catalog_ingest.rows_for(
                [
                    {
                        "id": 1,
                        "title": "B",
                        "album_artist": "A",
                        "tracks": [wav_track],
                    }
                ]
            )
            asset_rows = [row["row"] for row in rows if row["table"] == "asset"]
            recording_rows = [row["row"] for row in rows if row["table"] == "recording"]
            self.assertEqual(asset_rows[0]["path"], f"audio/{digest}.wav")
            self.assertEqual(recording_rows[0]["audio_codec"], "WAV")


class ProvisionKeyTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.directory.name)

    def tearDown(self):
        self.directory.cleanup()

    def _manifest(self, entries):
        path = self.root / "catalog.assets.json"
        path.write_text(json.dumps({"assets": entries}), encoding="utf-8")
        return path

    def _entry(self, index, ext, payload=None):
        if payload is None:
            payload = f"audio-bytes-{index}-{ext}".encode()
        digest = hashlib.sha256(payload).hexdigest()
        return {
            "id": int(digest[:8], 16),
            "sha256": digest,
            "key": f"audio/{digest}.{ext}",
            "bytes": len(payload),
            "_digest": digest,
            "_payload": payload,
        }

    def test_load_manifest_accepts_ext_set_and_preserves_keys(self):
        entries = []
        for codec in range(1, 8):
            ext = EXT_BY_CODEC[codec]
            entry = self._entry(codec, ext)
            entries.append(entry)
        public = [{k: v for k, v in e.items() if not k.startswith("_")} for e in entries]
        manifest = self._manifest(public)
        assets = kin_provision.load_manifest(manifest)
        self.assertEqual(len(assets), 7)
        by_sha = {asset.sha256: asset for asset in assets}
        for entry in entries:
            asset = by_sha[entry["_digest"]]
            self.assertEqual(asset.key, entry["key"])
            self.assertEqual(asset.ext, entry["key"].rsplit(".", 1)[1])
            self.assertEqual(asset.filename, f"{entry['_digest']}.{asset.ext}")

    def test_load_manifest_rejects_bad_keys_and_defaults_legacy_mp3(self):
        base = self._entry(1, "mp3")
        digest = base["_digest"]
        bad_keys = [
            f"music/{digest}.mp3",
            f"audio/{digest}.mp3x",
            f"audio/{digest}.ogg2",
            f"audio/{'0' * 64}.mp3",
            f"audio/{digest.upper()}.mp3",
        ]
        for key in bad_keys:
            with self.subTest(key=key):
                entry = {k: v for k, v in base.items() if not k.startswith("_")}
                entry["key"] = key
                manifest = self._manifest([entry])
                with self.assertRaises(kin_provision.ProvisionError):
                    kin_provision.load_manifest(manifest)
        legacy = {k: v for k, v in base.items() if k not in ("_digest", "_payload", "key")}
        manifest = self._manifest([legacy])
        assets = kin_provision.load_manifest(manifest)
        self.assertEqual(assets[0].key, f"audio/{digest}.mp3")

    def test_read_pack_accepts_v3_and_refuses_v2(self):
        asset = 0x12345678
        records = [
            (
                1,
                asset,
                [
                    frame(
                        catalog_ingest.FRAME_AUDIO,
                        audio_payload(catalog_ingest.AUDIO_CODEC_MP3, 2, 16, 44100, asset),
                    )
                ],
            )
        ]
        v3 = self.root / "v3.pack"
        v3.write_bytes(make_pack(records, version=3))
        self.assertEqual(kin_provision.read_pack(v3, None), v3.read_bytes())
        v2 = self.root / "v2.pack"
        v2.write_bytes(make_pack(records, version=2))
        with self.assertRaises(kin_provision.ProvisionError) as caught:
            kin_provision.read_pack(v2, None)
        self.assertIn("v2", str(caught.exception))

    def test_collect_write_and_verify_use_manifest_extension(self):
        entry = self._entry(2, "wav", b"wav-payload-bytes")
        public = {k: v for k, v in entry.items() if not k.startswith("_")}
        manifest = self._manifest([public])
        audio_dir = self.root / "audio-in"
        audio_dir.mkdir()
        (audio_dir / f"{entry['_digest']}.wav").write_bytes(entry["_payload"])
        assets = kin_provision.load_manifest(manifest)
        sources = kin_provision.collect_audio(manifest, assets, audio_dir)
        self.assertEqual(sources[entry["_digest"]].name, f"{entry['_digest']}.wav")
        pack = b"PICA" + b"\x00" * 44  # opaque bytes for tree layout only
        index = kin_provision.build_index(assets)
        out = self.root / "tree"
        kin_provision.write_tree(out, pack, index, assets, sources)
        self.assertTrue((out / "audio" / f"{entry['_digest']}.wav").is_file())
        self.assertFalse((out / "audio" / f"{entry['_digest']}.mp3").exists())
        self.assertEqual(
            kin_provision.verify_tree(out, pack, index, assets), len(entry["_payload"])
        )
        # A manifest naming .wav must not silently read the .mp3 file.
        audio_dir2 = self.root / "audio-wrong"
        audio_dir2.mkdir()
        (audio_dir2 / f"{entry['_digest']}.mp3").write_bytes(entry["_payload"])
        with self.assertRaises(kin_provision.ProvisionError):
            kin_provision.collect_audio(manifest, assets, audio_dir2)

    def test_provision_emmc_validates_manifest_keys(self):
        entry = self._entry(3, "flac", b"flac-bytes")
        public = {k: v for k, v in entry.items() if not k.startswith("_")}
        manifest = self._manifest([public])
        assets = provision_emmc.validate_manifest(manifest)
        self.assertEqual(assets[0].key, public["key"])
        public["key"] = f"audio/{entry['_digest']}.wavx"
        manifest = self._manifest([public])
        with self.assertRaises(provision_emmc.ProvisionError):
            provision_emmc.validate_manifest(manifest)


if __name__ == "__main__":
    unittest.main()
