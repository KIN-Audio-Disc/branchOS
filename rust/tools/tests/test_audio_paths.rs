//! Port of `tests/test_audio_paths.py`: host-side vectors for the single
//! AUDIO (0x000A) frame and `audio/<sha256>.<ext>`.
//!
//! Covers the consumer-side path handling of ADR 0007 §2 under pica 3.0:
//!   * the pica pack frame walk (`pack::parse_pack_audio`): one 12-byte AUDIO
//!     frame per record, all codecs plus NONE zeros, the retired 10-byte AUDIO
//!     payload and AUDIO2 (0x000B) frame refused with no fallback, repeated and
//!     malformed frames refused, asset/core agreement, and the v3 pack header
//!     (v2 packs refused by name);
//!   * asset key extension set and ext <-> codec agreement;
//!   * `manifest` (`kin-provision`) manifest key validation and
//!     extension-preserving copy/verify; `emmc` validate_manifest.

mod common;

use std::path::PathBuf;

use common::*;
use host_tools::ingest::{self, Release, Track};
use host_tools::jsonutil::{as_int_literal, get, get_str};
use host_tools::manifest::{self, build_index, load_manifest, validate_asset_key as provision_validate_asset_key, Asset};
use host_tools::mp3::Tags;
use host_tools::pack::{
    self, asset_key_for, parse_pack_audio, validate_asset_key, AUDIO_CODEC_AAC, AUDIO_CODEC_ALAC,
    AUDIO_CODEC_FLAC, AUDIO_CODEC_MP3, AUDIO_CODEC_NONE, AUDIO_CODEC_OPUS, AUDIO_CODEC_VORBIS,
    AUDIO_CODEC_WAV, FRAME_AUDIO, FRAME_AUDIO2_RETIRED,
};
use host_tools::provision::{collect_audio, read_pack, verify_tree, write_tree};

fn sha256_hex(data: &[u8]) -> String {
    host_tools::provision::sha256_hex(data)
}

fn audio_frame(codec: u16, channels: u8, bits: u8, rate: u32, asset: u32) -> Frame {
    (FRAME_AUDIO, audio_payload(codec, channels, bits, rate, asset))
}

fn track_mp3(digest: &str) -> Track {
    Track {
        source: PathBuf::from("a.mp3"),
        staged: PathBuf::from("stage.mp3"),
        digest: digest.to_string(),
        size: 10,
        duration: 1,
        rate: 44100,
        channels: 2,
        tags: Tags {
            title: "T".to_string(),
            artist: "A".to_string(),
            album: "B".to_string(),
            ..Tags::default()
        },
        number: 1,
        number_source: "test".to_string(),
        codec: AUDIO_CODEC_MP3,
        bits_per_sample: 16,
    }
}

// ---- AudioPackFrameTests ---------------------------------------------------

#[test]
fn single_audio_frame_all_codecs_and_none() {
    let mut records: Vec<Record> = vec![(
        0,
        0,
        vec![audio_frame(AUDIO_CODEC_NONE, 0, 0, 0, 0)],
    )];
    let mut expected: Vec<(u16, u8, u8, u32, u32)> = vec![(0, 0, 0, 0, 0)];
    for codec in 1u16..=7 {
        let asset = 0x1100_0000 + codec as u32;
        let bits = bits_for(codec);
        let channels = if codec == AUDIO_CODEC_WAV { 1 } else { 2 };
        let rate = if codec == AUDIO_CODEC_WAV { 48000 } else { 44100 };
        records.push((
            codec as u32,
            asset,
            vec![audio_frame(codec, channels, bits, rate, asset)],
        ));
        expected.push((codec, channels, bits, rate, asset));
    }
    let found = parse_pack_audio(&make_pack_v3(&records)).expect("parse pack");
    assert_eq!(found.len(), expected.len());
    for (record, (codec, channels, bits, rate, asset)) in found.iter().zip(expected.iter()) {
        let audio = record.audio.expect("audio frame");
        assert_eq!(audio.codec, *codec);
        assert_eq!(audio.channels, *channels);
        assert_eq!(audio.bits_per_sample, *bits);
        assert_eq!(audio.sample_rate, *rate);
        assert_eq!(audio.asset, *asset);
        if *codec != AUDIO_CODEC_NONE {
            let digest = "ab".repeat(32);
            assert_eq!(
                asset_key_for(*codec, &digest).unwrap(),
                format!("audio/{digest}.{}", ext_for(*codec))
            );
        }
    }
}

#[test]
fn none_frame_must_state_all_zero_metadata() {
    let asset = 0x1234_5678u32;
    let cases: [(&str, Vec<u8>, u32); 5] = [
        ("channels1", audio_payload(0, 1, 0, 0, 0), 0),
        ("bits16", audio_payload(0, 0, 16, 0, 0), 0),
        ("rate44100", audio_payload(0, 0, 0, 44100, 0), 0),
        ("asset_nonzero", audio_payload(0, 0, 0, 0, asset), asset),
        ("core_nonzero", audio_payload(0, 0, 0, 0, 0), asset),
    ];
    for (name, payload, core_asset) in cases {
        let pack = make_pack_v3(&[(9, core_asset, vec![(FRAME_AUDIO, payload)])]);
        assert!(
            parse_pack_audio(&pack).is_err(),
            "case {name} must be refused"
        );
    }
}

#[test]
fn retired_10_byte_audio_payload_refused() {
    let asset = 0x1234_5678u32;
    let payload = retired_audio_payload(AUDIO_CODEC_MP3 as u8, 2, 44100, asset);
    assert_eq!(payload.len(), 10);
    let pack = make_pack_v3(&[(9, asset, vec![(FRAME_AUDIO, payload)])]);
    let message = parse_pack_audio(&pack).unwrap_err();
    assert!(message.contains("10-byte"), "got {message}");
}

#[test]
fn retired_audio2_frame_refused() {
    let asset = 0x1234_5678u32;
    let payload = audio_payload(AUDIO_CODEC_MP3, 2, 16, 44100, asset);
    let pack = make_pack_v3(&[(9, asset, vec![(FRAME_AUDIO2_RETIRED, payload)])]);
    let message = parse_pack_audio(&pack).unwrap_err();
    assert!(message.contains("AUDIO2"), "got {message}");
}

#[test]
fn no_prefer_or_fallback_with_retired_frames() {
    let asset = 0x1234_5678u32;
    let good = audio_frame(AUDIO_CODEC_MP3, 2, 16, 44100, asset);
    let retired_10 = (
        FRAME_AUDIO,
        retired_audio_payload(AUDIO_CODEC_MP3 as u8, 2, 44100, asset),
    );
    let retired_000b = (
        0x000B,
        audio_payload(AUDIO_CODEC_MP3, 2, 16, 44100, asset),
    );
    let malformed = audio_frame(AUDIO_CODEC_MP3, 2, 8, 44100, asset);
    let cases: [(&str, Vec<Frame>); 4] = [
        ("new_and_old_10", vec![good.clone(), retired_10.clone()]),
        ("new_and_000b", vec![good.clone(), retired_000b.clone()]),
        (
            "old_10_and_000b",
            vec![retired_10.clone(), retired_000b.clone()],
        ),
        (
            "malformed_new_and_old_10",
            vec![malformed, retired_10.clone()],
        ),
    ];
    for (name, frames) in cases {
        let pack = make_pack_v3(&[(9, asset, frames)]);
        assert!(
            parse_pack_audio(&pack).is_err(),
            "case {name} must be refused"
        );
    }
}

#[test]
fn repeated_audio_frame_refused() {
    let asset = 0x1234_5678u32;
    let payload = audio_payload(AUDIO_CODEC_MP3, 2, 16, 44100, asset);
    let twice = vec![
        (FRAME_AUDIO, payload.clone()),
        (FRAME_AUDIO, payload.clone()),
    ];
    let disagree = vec![
        (FRAME_AUDIO, payload.clone()),
        audio_frame(AUDIO_CODEC_MP3, 1, 16, 44100, asset),
    ];
    for frames in [twice, disagree] {
        let pack = make_pack_v3(&[(9, asset, frames)]);
        assert!(parse_pack_audio(&pack).is_err());
    }
}

#[test]
fn malformed_audio_fields_refused() {
    let asset = 0x1234_5678u32;
    let good = audio_payload(AUDIO_CODEC_MP3, 2, 16, 44100, asset);
    let bad_payloads: Vec<(&str, Vec<u8>)> = vec![
        ("short", good[..good.len() - 1].to_vec()),
        ("long", [good.as_slice(), &[0u8]].concat()),
        ("codec8", audio_payload(8, 2, 16, 44100, asset)),
        ("codec65535", audio_payload(65535, 2, 16, 44100, asset)),
        ("channels0", audio_payload(1, 0, 16, 44100, asset)),
        ("channels3", audio_payload(1, 3, 16, 44100, asset)),
        ("mp3_bits8", audio_payload(1, 2, 8, 44100, asset)),
        ("wav_bits12", audio_payload(2, 2, 12, 44100, asset)),
        ("flac_bits32", audio_payload(3, 2, 32, 44100, asset)),
        ("aac_bits24", audio_payload(4, 2, 24, 44100, asset)),
        ("opus_bits8", audio_payload(5, 2, 8, 44100, asset)),
        ("vorbis_bits24", audio_payload(6, 2, 24, 44100, asset)),
        ("alac_bits8", audio_payload(7, 2, 8, 44100, asset)),
        ("rate0", audio_payload(1, 2, 16, 0, asset)),
        ("asset0", audio_payload(1, 2, 16, 44100, 0)),
        ("asset_mismatch", audio_payload(1, 2, 16, 44100, asset + 1)),
    ];
    for (name, payload) in bad_payloads {
        let pack = make_pack_v3(&[(9, asset, vec![(FRAME_AUDIO, payload)])]);
        assert!(
            parse_pack_audio(&pack).is_err(),
            "case {name} must be refused"
        );
    }
}

#[test]
fn unknown_frames_are_skipped_by_size() {
    let asset = 0x1234_5678u32;
    let frames = vec![
        (0x0007, b"tags".to_vec()),
        audio_frame(AUDIO_CODEC_FLAC, 2, 24, 96000, asset),
        (0x0008, b"user".to_vec()),
    ];
    let found = parse_pack_audio(&make_pack_v3(&[(4, asset, frames)])).expect("parse");
    let audio = found[0].audio.expect("audio");
    assert_eq!(audio.codec, AUDIO_CODEC_FLAC);
    assert_eq!(audio.bits_per_sample, 24);
}

#[test]
fn record_without_audio_frames_reports_none() {
    let found = parse_pack_audio(&make_pack_v3(&[(1, 0, vec![])])).expect("parse");
    assert!(found[0].audio.is_none());
}

#[test]
fn v2_pack_header_refused_by_name() {
    let asset = 0x1234_5678u32;
    let frames = vec![audio_frame(AUDIO_CODEC_MP3, 2, 16, 44100, asset)];
    let pack = make_pack(&[(9, asset, frames)], 2);
    let message = parse_pack_audio(&pack).unwrap_err();
    assert!(message.contains("v2"), "got {message}");
    assert!(message.contains("version 2"), "got {message}");
}

#[test]
fn bad_magic_version_and_header_size_refused() {
    let asset = 0x1234_5678u32;
    let frames = vec![audio_frame(AUDIO_CODEC_MP3, 2, 16, 44100, asset)];
    let good = make_pack_v3(&[(9, asset, frames)]);
    let mut magic = good.clone();
    magic[0..4].copy_from_slice(b"XICA");
    let mut version4 = good.clone();
    version4[4..6].copy_from_slice(&4u16.to_le_bytes());
    let mut header40 = good.clone();
    header40[6..8].copy_from_slice(&40u16.to_le_bytes());
    for (name, pack) in [
        ("magic", magic),
        ("version4", version4),
        ("header40", header40),
    ] {
        assert!(
            parse_pack_audio(&pack).is_err(),
            "case {name} must be refused"
        );
    }
}

#[test]
fn pinned_seed_fixture_is_v3_and_parses() {
    // The committed catalog.seed.pack fixture is pica 3.0's v3 pack: ten
    // records, one explicit 12-byte AUDIO frame each (MP3 16-bit stereo
    // 44.1 kHz), non-zero asset equal to the core.
    let path = repo_root().join("tests/host/fixtures/catalog.seed.pack");
    let pack = std::fs::read(&path).expect("seed fixture");
    assert_eq!(u16::from_le_bytes([pack[4], pack[5]]), 3);
    assert_eq!(
        sha256_hex(&pack),
        "a3b960ea810391a3520a70cfe535839f783cab0448122f60eb827ded7f62d70b"
    );
    let found = parse_pack_audio(&pack).expect("parse");
    assert_eq!(found.len(), 10);
    for record in &found {
        let audio = record.audio.expect("audio frame");
        assert_eq!(audio.codec, AUDIO_CODEC_MP3);
        assert_eq!(audio.channels, 2);
        assert_eq!(audio.bits_per_sample, 16);
        assert_eq!(audio.sample_rate, 44100);
        assert_ne!(audio.asset, 0);
        assert_eq!(audio.asset, record.core_asset);
    }
}

#[test]
fn pinned_none_fixture_is_v3_and_declares_none() {
    // The second committed fixture is the pre-provisioning refusal branch
    // in v3 form: explicit NONE AUDIO frames and core audio_asset 0.
    let path = repo_root().join("tests/host/fixtures/catalog.none.pack");
    let pack = std::fs::read(&path).expect("none fixture");
    assert_eq!(u16::from_le_bytes([pack[4], pack[5]]), 3);
    assert_eq!(
        sha256_hex(&pack),
        "fe62651a34806dfaab7e585e903e3bd2ad502375f12f9824010e8df4913194ee"
    );
    let found = parse_pack_audio(&pack).expect("parse");
    assert_eq!(found.len(), 3);
    for record in &found {
        let audio = record.audio.expect("audio frame");
        assert_eq!(audio.codec, AUDIO_CODEC_NONE);
        assert_eq!(audio.channels, 0);
        assert_eq!(audio.bits_per_sample, 0);
        assert_eq!(audio.sample_rate, 0);
        assert_eq!(audio.asset, 0);
        assert_eq!(record.core_asset, 0);
    }
}

// ---- AssetKeyTests ---------------------------------------------------------

#[test]
fn key_ext_map_per_codec() {
    let digest = sha256_hex(b"asset-key-test");
    for codec in 1u16..=7 {
        let ext = ext_for(codec);
        let key = asset_key_for(codec, &digest).unwrap();
        assert_eq!(key, format!("audio/{digest}.{ext}"));
        assert_eq!(
            validate_asset_key(Some(&key), &digest, Some(codec)).unwrap(),
            ext
        );
        assert_eq!(validate_asset_key(Some(&key), &digest, None).unwrap(), ext);
        assert_eq!(provision_validate_asset_key(Some(&key), &digest).unwrap(), ext);
    }
}

#[test]
fn ext_codec_agreement_and_bad_keys() {
    let digest = sha256_hex(b"asset-key-test");
    assert!(validate_asset_key(
        Some(&format!("audio/{digest}.wav")),
        &digest,
        Some(AUDIO_CODEC_MP3)
    )
    .is_err());
    assert!(validate_asset_key(
        Some(&format!("audio/{digest}.mp3")),
        &digest,
        Some(AUDIO_CODEC_WAV)
    )
    .is_err());
    let bad_keys = [
        format!("music/{digest}.mp3"),
        format!("audio/{digest}.ogg2"),
        format!("audio/{digest}.mp3x"),
        format!("audio/{}.mp3", digest.to_uppercase()),
        format!("audio/{}.mp3", "0".repeat(64)),
        format!("audio/{digest}"),
        format!("audio/{digest}.tar.mp3"),
        format!("audio/{digest}.MP3"),
    ];
    for key in bad_keys {
        assert!(
            validate_asset_key(Some(&key), &digest, Some(1)).is_err(),
            "pack validate must refuse {key}"
        );
        assert!(
            provision_validate_asset_key(Some(&key), &digest).is_err(),
            "provision validate must refuse {key}"
        );
    }
}

#[test]
fn catalog_check_pack_and_manifest_ext_codec() {
    let digest = "11".repeat(32);
    let asset_id = u32::from_str_radix(&digest[..8], 16).unwrap();
    let pack = make_pack_v3(&[(
        1,
        asset_id,
        vec![audio_frame(1, 2, 16, 44100, asset_id)],
    )]);
    let mp3_track = track_mp3(&digest);
    let dir = TempDir::new("audio-paths-check");
    let pack_path = dir.write("catalog.pica", &pack);
    ingest::check_pack(&pack_path, &[mp3_track.clone()]).expect("mp3 pack check");
    let manifest_path = dir.join("catalog.assets.json");
    std::fs::write(
        &manifest_path,
        format!(
            r#"{{"assets": [{{"id": {asset_id}, "sha256": "{digest}", "key": "audio/{digest}.mp3"}}]}}"#
        ),
    )
    .expect("write manifest");
    ingest::check_manifest(&manifest_path, &[mp3_track.clone()]).expect("mp3 manifest check");
    // A WAV key for an MP3 track violates ext<->codec agreement.
    std::fs::write(
        &manifest_path,
        format!(
            r#"{{"assets": [{{"id": {asset_id}, "sha256": "{digest}", "key": "audio/{digest}.wav"}}]}}"#
        ),
    )
    .expect("write manifest");
    assert!(ingest::check_manifest(&manifest_path, &[mp3_track.clone()]).is_err());

    // Non-MP3 track: single AUDIO frame and the matching .wav key.
    let wav_track = Track {
        source: PathBuf::from("a.wav"),
        staged: PathBuf::from("stage.wav"),
        digest: digest.clone(),
        size: 10,
        duration: 1,
        rate: 48000,
        channels: 1,
        tags: Tags {
            title: "T".to_string(),
            artist: "A".to_string(),
            album: "B".to_string(),
            ..Tags::default()
        },
        number: 1,
        number_source: "test".to_string(),
        codec: AUDIO_CODEC_WAV,
        bits_per_sample: 24,
    };
    let wav_pack = make_pack_v3(&[(1, asset_id, vec![audio_frame(2, 1, 24, 48000, asset_id)])]);
    let wav_pack_path = dir.write("wav.pica", &wav_pack);
    ingest::check_pack(&wav_pack_path, &[wav_track.clone()]).expect("wav pack check");
    assert_eq!(wav_track.asset_key(), format!("audio/{digest}.wav"));
    std::fs::write(
        &manifest_path,
        format!(
            r#"{{"assets": [{{"id": {asset_id}, "sha256": "{digest}", "key": "audio/{digest}.wav"}}]}}"#
        ),
    )
    .expect("write manifest");
    ingest::check_manifest(&manifest_path, &[wav_track.clone()]).expect("wav manifest check");
    let releases = vec![Release::new(
        1,
        "B".to_string(),
        "A".to_string(),
        vec![wav_track],
    )];
    let rows = ingest::rows_for(&releases);
    let asset_rows: Vec<&json::Value> = rows
        .iter()
        .filter(|row| get_str(row, "table").as_deref() == Some("asset"))
        .map(|row| get(row, "row").expect("row"))
        .collect();
    let recording_rows: Vec<&json::Value> = rows
        .iter()
        .filter(|row| get_str(row, "table").as_deref() == Some("recording"))
        .map(|row| get(row, "row").expect("row"))
        .collect();
    assert_eq!(
        get_str(asset_rows[0], "path").as_deref(),
        Some(format!("audio/{digest}.wav").as_str())
    );
    assert_eq!(
        get_str(recording_rows[0], "audio_codec").as_deref(),
        Some("WAV")
    );
    assert_eq!(
        as_int_literal(get(recording_rows[0], "duration_s").unwrap()),
        Some(1)
    );
}

// ---- ProvisionKeyTests -----------------------------------------------------

fn entry(index: usize, ext: &str, payload: Option<&[u8]>) -> (String, Vec<u8>, String) {
    let owned = format!("audio-bytes-{index}-{ext}").into_bytes();
    let bytes = payload.unwrap_or(&owned).to_vec();
    let digest = sha256_hex(&bytes);
    let key = format!("audio/{digest}.{ext}");
    (digest, bytes, key)
}

fn write_manifest(dir: &TempDir, entries: &[String]) -> std::path::PathBuf {
    let path = dir.join("catalog.assets.json");
    std::fs::write(&path, format!("{{\"assets\": [{}]}}", entries.join(", "))).expect("manifest");
    path
}

fn entry_json(digest: &str, bytes: &[u8], key: Option<&str>) -> String {
    let id = u32::from_str_radix(&digest[..8], 16).unwrap();
    match key {
        Some(key) => format!(
            r#"{{"id": {id}, "sha256": "{digest}", "key": "{key}", "bytes": {}}}"#,
            bytes.len()
        ),
        None => format!(
            r#"{{"id": {id}, "sha256": "{digest}", "bytes": {}}}"#,
            bytes.len()
        ),
    }
}

#[test]
fn load_manifest_accepts_ext_set_and_preserves_keys() {
    let dir = TempDir::new("audio-paths-manifest");
    let mut entries = Vec::new();
    let mut expected = Vec::new();
    for codec in 1u16..=7 {
        let ext = ext_for(codec);
        let (digest, bytes, key) = entry(codec as usize, ext, None);
        entries.push(entry_json(&digest, &bytes, Some(&key)));
        expected.push((digest, key, ext.to_string(), bytes.len()));
    }
    let manifest = write_manifest(&dir, &entries);
    let assets = load_manifest(&manifest).expect("load manifest");
    assert_eq!(assets.len(), 7);
    for (digest, key, ext, len) in expected {
        let asset = assets
            .iter()
            .find(|asset| asset.sha256 == digest)
            .expect("asset present");
        assert_eq!(asset.key, key);
        assert_eq!(asset.ext(), ext);
        assert_eq!(asset.filename(), format!("{digest}.{ext}"));
        assert_eq!(asset.size as usize, len);
    }
}

#[test]
fn load_manifest_rejects_bad_keys_and_defaults_legacy_mp3() {
    let dir = TempDir::new("audio-paths-badkeys");
    let (digest, bytes, base_key) = entry(1, "mp3", None);
    let bad_keys = [
        format!("music/{digest}.mp3"),
        format!("audio/{digest}.mp3x"),
        format!("audio/{digest}.ogg2"),
        format!("audio/{}.mp3", "0".repeat(64)),
        format!("audio/{}.mp3", digest.to_uppercase()),
    ];
    for key in bad_keys {
        let manifest = write_manifest(&dir, &[entry_json(&digest, &bytes, Some(&key))]);
        assert!(
            load_manifest(&manifest).is_err(),
            "key {key} must be refused"
        );
    }
    let manifest = write_manifest(&dir, &[entry_json(&digest, &bytes, None)]);
    let assets = load_manifest(&manifest).expect("legacy manifest");
    assert_eq!(assets[0].key, base_key);
}

#[test]
fn read_pack_accepts_v3_and_refuses_v2() {
    let dir = TempDir::new("audio-paths-pack");
    let asset = 0x1234_5678u32;
    let records = vec![(1u32, asset, vec![audio_frame(1, 2, 16, 44100, asset)])];
    let v3_path = dir.write("v3.pack", &make_pack(&records, 3));
    let v3_bytes = dir.read("v3.pack");
    assert_eq!(read_pack(&v3_path, None).expect("v3 pack"), v3_bytes);
    let v2_path = dir.write("v2.pack", &make_pack(&records, 2));
    let message = read_pack(&v2_path, None).unwrap_err();
    assert!(message.contains("v2"), "got {message}");
}

#[test]
fn collect_write_and_verify_use_manifest_extension() {
    let dir = TempDir::new("audio-paths-tree");
    let payload = b"wav-payload-bytes";
    let (digest, bytes, key) = entry(2, "wav", Some(payload));
    let manifest = write_manifest(&dir, &[entry_json(&digest, &bytes, Some(&key))]);
    let audio_dir = dir.join("audio-in");
    std::fs::create_dir_all(&audio_dir).expect("audio dir");
    std::fs::write(audio_dir.join(format!("{digest}.wav")), &bytes).expect("wav asset");
    let assets = load_manifest(&manifest).expect("manifest");
    let sources = collect_audio(&manifest, &assets, &audio_dir).expect("collect");
    let collected = sources
        .iter()
        .find(|(sha, _)| sha == &digest)
        .expect("collected");
    assert_eq!(collected.1.file_name().unwrap().to_string_lossy(), format!("{digest}.wav"));

    let pack: &[u8] = b"PICA-opaque-bytes";
    let index = build_index(&assets);
    let out = dir.join("tree");
    write_tree(&out, pack, &index, &assets, &sources).expect("write tree");
    assert!(out.join("audio").join(format!("{digest}.wav")).is_file());
    assert!(!out.join("audio").join(format!("{digest}.mp3")).exists());
    assert_eq!(
        verify_tree(&out, pack, &index, &assets).expect("verify"),
        payload.len() as u64
    );

    // A manifest naming .wav must not silently read the .mp3 file.
    let audio_dir2 = dir.join("audio-wrong");
    std::fs::create_dir_all(&audio_dir2).expect("audio dir");
    std::fs::write(audio_dir2.join(format!("{digest}.mp3")), &bytes).expect("wrong asset");
    assert!(collect_audio(&manifest, &assets, &audio_dir2).is_err());
}

#[test]
fn provision_emmc_validates_manifest_keys() {
    let dir = TempDir::new("audio-paths-emmc");
    let (digest, bytes, key) = entry(3, "flac", Some(b"flac-bytes"));
    let manifest = write_manifest(&dir, &[entry_json(&digest, &bytes, Some(&key))]);
    let assets = load_manifest(&manifest).expect("manifest");
    assert_eq!(assets[0].key, key);
    let bad_key = format!("audio/{digest}.wavx");
    let manifest = write_manifest(&dir, &[entry_json(&digest, &bytes, Some(&bad_key))]);
    assert!(load_manifest(&manifest).is_err());
}

// Keep the imported constants referenced so the codec table is pinned here.
#[test]
fn codec_constants_match_the_extension_table() {
    let codecs = [
        (AUDIO_CODEC_MP3, "mp3"),
        (AUDIO_CODEC_WAV, "wav"),
        (AUDIO_CODEC_FLAC, "flac"),
        (AUDIO_CODEC_AAC, "aac"),
        (AUDIO_CODEC_OPUS, "opus"),
        (AUDIO_CODEC_VORBIS, "ogg"),
        (AUDIO_CODEC_ALAC, "m4a"),
    ];
    for (codec, ext) in codecs {
        assert_eq!(pack::audio_ext_by_codec(codec), Some(ext));
        assert!(pack::is_audio_extension(ext));
        assert_eq!(pack::codec_name(codec), codec_name_of(codec));
    }
    assert_eq!(pack::audio_ext_by_codec(0), None);
    assert_eq!(pack::audio_ext_by_codec(8), None);
    assert_eq!(manifest::INDEX_ENTRY_SIZE, 40);
    assert_eq!(manifest::INDEX_HEADER_SIZE, 16);
    let _ = Asset {
        id: 1,
        size: 1,
        sha256: "00".repeat(32),
        key: format!("audio/{}.mp3", "00".repeat(32)),
    };
}

fn codec_name_of(codec: u16) -> &'static str {
    match codec {
        AUDIO_CODEC_MP3 => "MP3",
        AUDIO_CODEC_WAV => "WAV",
        AUDIO_CODEC_FLAC => "FLAC",
        AUDIO_CODEC_AAC => "AAC",
        AUDIO_CODEC_OPUS => "OPUS",
        AUDIO_CODEC_VORBIS => "VORBIS",
        AUDIO_CODEC_ALAC => "ALAC",
        _ => "?",
    }
}
