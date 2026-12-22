//! Vectors for the ingest derivation, the index layout and the eMMC geometry
//! and block path — the parts `tests/test_audio_paths.py` did not isolate:
//! ID3 through `lib-id3`, the MPEG frame walk, release grouping, the JSONL
//! master rows, `/audio.index`, and `emmc_geometry.json` validation.

mod common;

use std::path::Path;

use common::*;
use host_tools::emmc::{self, load_geometry};
use host_tools::ingest::{self, Release, Track};
use host_tools::jsonutil::{as_int_literal, get, get_str};
use host_tools::manifest::{build_index, Asset};
use host_tools::mp3::{self, Tags};
use host_tools::pack::{AUDIO_CODEC_MP3, AUDIO_CODEC_WAV};
use host_tools::provision::sha256_hex;

fn quiet() -> impl FnMut(&str) {
    |_message: &str| {}
}

fn collect_log() -> Vec<String> {
    Vec::new()
}

fn write_mp3(dir: &TempDir, name: &str, bytes: &[u8]) {
    dir.write(name, bytes);
}

// ---- ID3 / lib-id3 vectors -------------------------------------------------

#[test]
fn read_tags_v23_latin1_and_utf16_and_v24_syncsafe() {
    // v2.3 with latin-1 TIT2, TPE1, TALB, TPE2, TRCK.
    let blob = synth_mp3(
        &[
            ("TIT2", "Blue in Green"),
            ("TPE1", "Miles Davis"),
            ("TALB", "Kind of Blue"),
            ("TPE2", "Miles Davis"),
            ("TRCK", "3/5"),
        ],
        40,
        1,
    );
    let tags = mp3::read_tags(&blob, "a.mp3").expect("tags");
    assert_eq!(tags.title, "Blue in Green");
    assert_eq!(tags.artist, "Miles Davis");
    assert_eq!(tags.album, "Kind of Blue");
    assert_eq!(tags.album_artist, "Miles Davis");
    assert_eq!(tags.track, "3/5");

    // UTF-16 with BOM (encoding 1) decodes through lib-utf.
    let mut payload: Vec<u8> = vec![1, 0xFF, 0xFE];
    for unit in "Tïtle".encode_utf16() {
        payload.extend_from_slice(&unit.to_le_bytes());
    }
    let mut frame = Vec::new();
    frame.extend_from_slice(b"TIT2");
    frame.extend_from_slice(&(payload.len() as u32).to_be_bytes());
    frame.extend_from_slice(&[0, 0]);
    frame.extend_from_slice(&payload);
    // v2.4 uses syncsafe frame sizes.
    let body_len = frame.len();
    let mut tag = b"ID3\x04\x00\x00".to_vec();
    tag.extend_from_slice(&[
        ((body_len >> 21) & 0x7F) as u8,
        ((body_len >> 14) & 0x7F) as u8,
        ((body_len >> 7) & 0x7F) as u8,
        (body_len & 0x7F) as u8,
    ]);
    tag.extend_from_slice(&frame);
    let mut blob = tag;
    blob.extend_from_slice(&mp3_frames(40, 2));
    let tags = mp3::read_tags(&blob, "utf16.mp3").expect("tags");
    assert_eq!(tags.title, "Tïtle");
}

#[test]
fn read_tags_nul_separated_values_take_the_first_and_trim() {
    let blob = synth_mp3(&[("TIT2", "  First\u{0}Second  ")], 40, 3);
    let tags = mp3::read_tags(&blob, "nul.mp3").expect("tags");
    assert_eq!(tags.title, "First");
}

#[test]
fn read_tags_v1_fallback_only_when_core_tags_are_incomplete() {
    // A bare MP3 with only an ID3v1 trailer.
    let mut blob = mp3_frames(40, 4);
    blob.extend_from_slice(&id3v1_tag(
        Some("V1 Title"),
        Some("V1 Artist"),
        Some("V1 Album"),
        Some(7),
    ));
    let tags = mp3::read_tags(&blob, "v1.mp3").expect("v1 tags");
    assert_eq!(tags.title, "V1 Title");
    assert_eq!(tags.artist, "V1 Artist");
    assert_eq!(tags.album, "V1 Album");
    assert_eq!(tags.track, "7");

    // When v2 states all three core tags, the v1 track number is NOT used:
    // the Python only consulted ID3v1 when title/artist/album were incomplete.
    let mut blob = synth_mp3(
        &[("TIT2", "T"), ("TPE1", "A"), ("TALB", "B")],
        40,
        5,
    );
    blob.extend_from_slice(&id3v1_tag(Some("Old"), Some("Old"), Some("Old"), Some(9)));
    let tags = mp3::read_tags(&blob, "mixed.mp3").expect("mixed tags");
    assert_eq!(tags.title, "T");
    assert_eq!(tags.track, "");
}

fn id3v1_tag(title: Option<&str>, artist: Option<&str>, album: Option<&str>, track: Option<u8>) -> Vec<u8> {
    let mut block = vec![0u8; 128];
    block[0..3].copy_from_slice(b"TAG");
    let put = |block: &mut [u8], start: usize, text: Option<&str>| {
        if let Some(text) = text {
            let bytes = text.as_bytes();
            let len = bytes.len().min(30);
            block[start..start + len].copy_from_slice(&bytes[..len]);
        }
    };
    put(&mut block, 3, title);
    put(&mut block, 33, artist);
    put(&mut block, 63, album);
    if let Some(number) = track {
        block[125] = 0;
        block[126] = number;
    }
    block
}

// ---- MPEG frame walk -------------------------------------------------------

#[test]
fn mpeg_duration_walks_frames_and_reads_channels() {
    let blob = mp3_frames(39, 9);
    let (duration, rate, channels) = mp3::mpeg_duration(&blob, "a.mp3").expect("duration");
    assert_eq!(rate, 44100);
    assert_eq!(channels, 2);
    assert!((duration - 39.0 * 1152.0 / 44100.0).abs() < 1e-9);

    // Mode 3 = single channel (mono): rewrite the mode bits of every header.
    let mut mono = blob.clone();
    let length = 417usize;
    let mut at = 0usize;
    while at + 4 <= mono.len() {
        mono[at + 3] = (mono[at + 3] & 0x3F) | 0xC0;
        at += length;
    }
    let (_, rate, channels) = mp3::mpeg_duration(&mono, "mono.mp3").expect("mono duration");
    assert_eq!(rate, 44100);
    assert_eq!(channels, 1);
}

#[test]
fn mpeg_duration_skips_a_xing_header_frame() {
    // First frame carrying "Xing" in its payload contributes no samples.
    let mut frames = mp3_frames(2, 11);
    frames[10..14].copy_from_slice(b"Xing");
    let with_xing = {
        let mut blob = frames.clone();
        blob.extend_from_slice(&mp3_frames(38, 12));
        blob
    };
    let (xing_duration, _, _) = mp3::mpeg_duration(&with_xing, "xing.mp3").expect("xing");
    let plain = mp3_frames(40, 12);
    let (plain_duration, _, _) = mp3::mpeg_duration(&plain, "plain.mp3").expect("plain");
    assert!((plain_duration - xing_duration - 1152.0 / 44100.0).abs() < 1e-9);
}

#[test]
fn mpeg_duration_refuses_truncated_trailing_and_non_layer3() {
    // Truncated: cut one frame short so the last header claims bytes past EOF.
    let full = mp3_frames(3, 13);
    let truncated = &full[..full.len() - 10];
    let message = mp3::mpeg_duration(truncated, "trunc.mp3").unwrap_err();
    assert!(message.contains("trunc.mp3"), "got {message}");

    // Trailing bytes no frame header explains.
    let mut trailing = mp3_frames(2, 14);
    trailing.extend_from_slice(b"xy");
    let message = mp3::mpeg_duration(&trailing, "trail.mp3").unwrap_err();
    assert!(message.contains("left over"), "got {message}");

    // Layer II (layer bits 2 = 10) is refused by name.
    let mut layer2 = mp3_frames(2, 15);
    layer2[1] = (layer2[1] & 0xF9) | 0x04; // layer bits (header bits 18..17) = 10
    let message = mp3::mpeg_duration(&layer2, "layer2.mp3").unwrap_err();
    assert!(message.contains("Layer III"), "got {message}");

    // No MPEG header at all.
    let message = mp3::mpeg_duration(b"not audio", "none.mp3").unwrap_err();
    assert!(message.contains("no MPEG frame header"), "got {message}");
}

#[test]
fn track_number_and_source_vectors() {
    assert_eq!(mp3::parse_track_number("3/12", "x.mp3"), 3);
    assert_eq!(mp3::parse_track_number(" 7 ", "x.mp3"), 7);
    assert_eq!(mp3::parse_track_number("", "12 - song.mp3"), 12);
    assert_eq!(mp3::parse_track_number("0", "x.mp3"), 0);
    assert_eq!(mp3::parse_track_number("abc", "song.mp3"), 0);
    let tags = |track: &str| Tags {
        track: track.to_string(),
        ..Tags::default()
    };
    assert_eq!(mp3::track_number_source(&tags("3/12"), "x.mp3"), "TRCK tag");
    assert_eq!(mp3::track_number_source(&tags(""), "12 - song.mp3"), "filename prefix");
    assert_eq!(mp3::track_number_source(&tags(""), "song.mp3"), "file order");
}

// ---- audio_files / collect -------------------------------------------------

#[test]
fn audio_files_refuses_non_dirs_and_flags_transcodes() {
    let dir = TempDir::new("ingest-files");
    let missing = dir.join("nope");
    assert!(ingest::audio_files(&missing, false).is_err());

    let empty = dir.join("empty");
    std::fs::create_dir_all(&empty).unwrap();
    let message = ingest::audio_files(&empty, false).unwrap_err();
    assert!(message.contains("no audio files under"), "got {message}");

    let music = dir.join("music");
    std::fs::create_dir_all(music.join("sub")).unwrap();
    std::fs::write(music.join("a.mp3"), synth_mp3(&[("TIT2", "A")], 40, 1)).unwrap();
    std::fs::write(music.join("sub/b.MP3"), synth_mp3(&[("TIT2", "B")], 40, 2)).unwrap();
    std::fs::write(music.join("track.wav"), b"RIFF").unwrap();
    std::fs::write(music.join("notes.txt"), b"hello").unwrap();

    let message = ingest::audio_files(&music, false).unwrap_err();
    assert!(message.contains("track.wav"), "got {message}");
    assert!(message.contains("--transcode"), "got {message}");

    let found = ingest::audio_files(&music, true).expect("with transcode");
    let names: Vec<String> = found
        .iter()
        .map(|path| {
            path.strip_prefix(&music)
                .unwrap()
                .to_string_lossy()
                .into_owned()
        })
        .collect();
    // Sorted by path string: a.mp3, sub/b.MP3, track.wav.
    assert_eq!(names, vec!["a.mp3", "sub/b.MP3", "track.wav"]);
}

#[test]
fn collect_derives_tracks_and_refuses_untagged_and_duplicates() {
    let dir = TempDir::new("ingest-collect");
    let music = dir.join("music");
    std::fs::create_dir_all(&music).unwrap();
    let a = synth_mp3(
        &[
            ("TIT2", "Alpha"),
            ("TPE1", "Artist One"),
            ("TALB", "Album One"),
            ("TRCK", "1"),
        ],
        40,
        21,
    );
    let b = synth_mp3(
        &[
            ("TIT2", "Beta"),
            ("TPE1", "Artist One"),
            ("TALB", "Album One"),
            ("TRCK", "2"),
        ],
        80,
        22,
    );
    std::fs::write(music.join("01-alpha.mp3"), &a).unwrap();
    std::fs::write(music.join("02-beta.mp3"), &b).unwrap();
    let staging = dir.join("staging");
    std::fs::create_dir_all(&staging).unwrap();
    let mut log = collect_log();
    let tracks = ingest::collect(&music, &staging, false, &mut |line| log.push(line.to_string()))
        .expect("collect");
    assert_eq!(tracks.len(), 2);
    assert_eq!(tracks[0].title(), "Alpha");
    assert_eq!(tracks[0].duration, 1);
    assert_eq!(tracks[0].rate, 44100);
    assert_eq!(tracks[0].channels, 2);
    assert_eq!(tracks[0].number, 1);
    assert_eq!(tracks[1].duration, 2);
    assert_eq!(tracks[1].number, 2);
    assert_eq!(tracks[0].asset_id(), {
        let digest = sha256_hex(&a);
        u32::from_str_radix(&digest[..8], 16).unwrap()
    });
    assert!(staging.join("audio/stage-000000.mp3").is_file());
    assert!(staging.join("audio/stage-000001.mp3").is_file());
    assert_eq!(log.len(), 2);
    assert!(log[0].contains("Alpha"));

    // Untagged MP3 is refused by name.
    let untagged = dir.join("untagged");
    std::fs::create_dir_all(&untagged).unwrap();
    std::fs::write(untagged.join("x.mp3"), mp3_frames(40, 23)).unwrap();
    let staging2 = dir.join("staging2");
    std::fs::create_dir_all(&staging2).unwrap();
    let message = ingest::collect(&untagged, &staging2, false, &mut quiet()).unwrap_err();
    assert!(message.contains("the tags state nothing"), "got {message}");

    // Two files with the same bytes are refused.
    let dup = dir.join("dup");
    std::fs::create_dir_all(&dup).unwrap();
    std::fs::write(dup.join("a.mp3"), &a).unwrap();
    std::fs::write(dup.join("b.mp3"), &a).unwrap();
    let staging3 = dir.join("staging3");
    std::fs::create_dir_all(&staging3).unwrap();
    let message = ingest::collect(&dup, &staging3, false, &mut quiet()).unwrap_err();
    assert!(message.contains("same bytes"), "got {message}");

    // A file shorter than one second is refused.
    let short = dir.join("short");
    std::fs::create_dir_all(&short).unwrap();
    std::fs::write(
        short.join("s.mp3"),
        synth_mp3(
            &[("TIT2", "S"), ("TPE1", "A"), ("TALB", "B")],
            2,
            24,
        ),
    )
    .unwrap();
    let staging4 = dir.join("staging4");
    std::fs::create_dir_all(&staging4).unwrap();
    let message = ingest::collect(&short, &staging4, false, &mut quiet()).unwrap_err();
    assert!(message.contains("duration rounds to 0 s"), "got {message}");
}

// ---- group_releases / rows_for --------------------------------------------

fn track(source: &str, artist: &str, album: &str, title: &str, track_tag: &str, seed: u8, frames: usize) -> Track {
    let blob = synth_mp3(
        &[
            ("TIT2", title),
            ("TPE1", artist),
            ("TALB", album),
            ("TRCK", track_tag),
        ],
        frames,
        seed,
    );
    let digest = sha256_hex(&blob);
    let name = Path::new(source)
        .file_name()
        .unwrap()
        .to_string_lossy()
        .into_owned();
    Track {
        source: std::path::PathBuf::from(source),
        staged: std::path::PathBuf::from("stage.mp3"),
        digest,
        size: blob.len() as u64,
        duration: frames as i64 / 39,
        rate: 44100,
        channels: 2,
        tags: Tags {
            title: title.to_string(),
            artist: artist.to_string(),
            album_artist: String::new(),
            album: album.to_string(),
            track: track_tag.to_string(),
            disc: String::new(),
            year: String::new(),
        },
        number: mp3::parse_track_number(track_tag, &name),
        number_source: mp3::track_number_source(
            &Tags {
                track: track_tag.to_string(),
                ..Tags::default()
            },
            &name,
        ),
        codec: AUDIO_CODEC_MP3,
        bits_per_sample: 16,
    }
}

#[test]
fn group_releases_numbers_tracks_and_logs_doubled_titles() {
    let tracks = vec![
        track("music/b.mp3", "Beta Band", "Same Title", "One", "", 31, 40),
        track("music/a.mp3", "alpha act", "Same Title", "Two", "", 32, 80),
        track("music/c.mp3", "Beta Band", "Another Album", "Three", "2", 33, 40),
        track("music/d.mp3", "Beta Band", "Another Album", "Four", "2", 34, 80),
    ];
    let mut log: Vec<String> = Vec::new();
    let releases = ingest::group_releases(tracks, &mut |line| log.push(line.to_string())).expect("group");
    assert_eq!(releases.len(), 3);
    // Ordered by casefolded album artist, then album.
    assert_eq!(releases[0].album_artist, "alpha act");
    assert_eq!(releases[0].title, "Same Title");
    assert_eq!(releases[1].album_artist, "Beta Band");
    assert_eq!(releases[1].title, "Another Album");
    assert_eq!(releases[2].album_artist, "Beta Band");
    assert_eq!(releases[2].title, "Same Title");
    // Unnumbered tracks get 1..n from file order.
    assert_eq!(releases[0].id, 1);
    assert_eq!(releases[0].tracks[0].number, 1);
    // Two tracks both claiming TRCK 2: the second becomes 3.
    let numbered: Vec<i64> = releases[1].tracks.iter().map(|t| t.number).collect();
    assert_eq!(numbered, vec![2, 3]);
    // The album title under two artists is the NOTE line.
    assert!(log.iter().any(|line| line.contains("Same Title") && line.contains("NOTE")));
}

#[test]
fn rows_for_emits_the_master_rows_in_order() {
    let mut second = track("music/b.mp3", "Guest", "Record", "Second", "2", 42, 80);
    // Same album artist (TPE2) puts both recording artists in ONE release.
    second.tags.album_artist = "Alpha".to_string();
    let tracks = vec![
        track("music/a.mp3", "Alpha", "Record", "First", "1", 41, 40),
        second,
    ];
    let releases = ingest::group_releases(tracks, &mut quiet()).expect("group");
    let rows = ingest::rows_for(&releases);
    let tables: Vec<String> = rows
        .iter()
        .map(|row| get_str(row, "table").expect("table"))
        .collect();
    // artists first (Alpha, Guest), then assets, then release + recording +
    // release_track per track.
    assert_eq!(
        tables,
        vec![
            "artist",
            "artist",
            "asset",
            "asset",
            "release",
            "recording",
            "release_track",
            "recording",
            "release_track"
        ]
    );
    let artist_names: Vec<String> = rows[..2]
        .iter()
        .map(|row| get_str(get(row, "row").unwrap(), "name").unwrap())
        .collect();
    assert_eq!(artist_names, vec!["Alpha", "Guest"]);
    let release = get(get(&rows[4], "row").unwrap(), "id").unwrap();
    assert_eq!(as_int_literal(release), Some(1));
    let first_recording = get(&rows[5], "row").unwrap();
    assert_eq!(as_int_literal(get(first_recording, "artist_id").unwrap()), Some(1));
    assert_eq!(get_str(first_recording, "audio_codec").as_deref(), Some("MP3"));
    assert_eq!(as_int_literal(get(first_recording, "audio_sample_rate").unwrap()), Some(44100));
    assert_eq!(as_int_literal(get(first_recording, "audio_channels").unwrap()), Some(2));
    assert_eq!(as_int_literal(get(first_recording, "duration_s").unwrap()), Some(1));
    let second_recording = get(&rows[7], "row").unwrap();
    assert_eq!(as_int_literal(get(second_recording, "artist_id").unwrap()), Some(2));
    let first_track = get(&rows[6], "row").unwrap();
    assert_eq!(as_int_literal(get(first_track, "release_id").unwrap()), Some(1));
    assert_eq!(as_int_literal(get(first_track, "recording_id").unwrap()), Some(1));
    assert_eq!(as_int_literal(get(first_track, "track_no").unwrap()), Some(1));
}

#[test]
fn write_rows_writes_the_jsonl_v1_header() {
    let dir = TempDir::new("ingest-rows");
    let track = track("music/a.mp3", "Alpha", "Record", "First", "1", 51, 40);
    let releases = vec![Release::new(
        1,
        "Record".to_string(),
        "Alpha".to_string(),
        vec![track],
    )];
    let rows = ingest::rows_for(&releases);
    let path = dir.join("rows.jsonl");
    ingest::write_rows(&path, &rows).expect("write rows");
    let text = std::fs::read_to_string(&path).unwrap();
    let lines: Vec<&str> = text.lines().collect();
    assert_eq!(lines[0], "{\"format\": \"pica-master-jsonl\", \"version\": 1}");
    assert_eq!(lines.len(), rows.len() + 1);
    // Every row line parses as JSON with the picauthor master shape.
    for line in &lines[1..] {
        let value = json::parse(line.as_bytes()).expect("valid JSON line");
        assert!(get_str(&value, "table").is_some());
        assert!(matches!(get(&value, "row"), Some(json::Value::Object(_))));
    }
}

// ---- /audio.index ----------------------------------------------------------

#[test]
fn build_index_is_the_pinned_40_byte_layout_sorted_by_id() {
    let digest_a = sha256_hex(b"index-a");
    let digest_b = sha256_hex(b"index-b");
    let id_a = u32::from_str_radix(&digest_a[..8], 16).unwrap();
    let id_b = u32::from_str_radix(&digest_b[..8], 16).unwrap();
    let mut assets = vec![
        Asset {
            id: id_a,
            size: 111,
            sha256: digest_a.clone(),
            key: format!("audio/{digest_a}.mp3"),
        },
        Asset {
            id: id_b,
            size: 222,
            sha256: digest_b.clone(),
            key: format!("audio/{digest_b}.wav"),
        },
    ];
    assets.sort_by_key(|asset| asset.id);
    let index = build_index(&assets);
    assert_eq!(index.len(), 16 + 40 * 2);
    assert_eq!(&index[0..4], b"KAUD");
    assert_eq!(u16::from_le_bytes([index[4], index[5]]), 1);
    assert_eq!(u16::from_le_bytes([index[6], index[7]]), 40);
    assert_eq!(u32::from_le_bytes([index[8], index[9], index[10], index[11]]), 2);
    let crc = u32::from_le_bytes([index[12], index[13], index[14], index[15]]);
    assert_eq!(crc, deflate::crc32(&index[16..]));
    for (position, asset) in assets.iter().enumerate() {
        let at = 16 + position * 40;
        assert_eq!(
            u32::from_le_bytes([index[at], index[at + 1], index[at + 2], index[at + 3]]),
            asset.id
        );
        assert_eq!(
            u32::from_le_bytes([index[at + 4], index[at + 5], index[at + 6], index[at + 7]]),
            asset.size
        );
        assert_eq!(
            host_tools::provision::hex_lower(&index[at + 8..at + 40]),
            asset.sha256
        );
    }
}

// ---- emmc geometry and the raw block path ---------------------------------

fn geometry_json(page: i64, block: i64, first: i64, total: i64, offset: Option<i64>) -> String {
    let offset_field = match offset {
        Some(value) => format!(r#", "partition_offset_bytes": {value}"#),
        None => String::new(),
    };
    format!(
        r#"{{
  "medium_block_bytes": {page},
  "lfs_block_bytes": {block},
  "partition_first_block": {first},
  "partition_bytes": {total},
  "capacity_is_measured": false,
  "capacity_note": "synthetic"{offset_field}
}}"#
    )
}

#[test]
fn load_geometry_accepts_the_board_arithmetic() {
    let dir = TempDir::new("emmc-geometry");
    let path = dir.write("emmc_geometry.json", geometry_json(512, 4096, 8, 8 * 4096 * 4, None).as_bytes());
    let geometry = load_geometry(&path).expect("geometry");
    assert_eq!(geometry.medium_block_bytes, 512);
    assert_eq!(geometry.lfs_block_bytes, 4096);
    assert_eq!(geometry.partition_first_block, 8);
    assert_eq!(geometry.partition_bytes, 131_072);
    assert_eq!(geometry.partition_offset_bytes, 8 * 512);
    assert_eq!(geometry.partition_lfs_blocks, 32);
    assert!(!geometry.capacity_is_measured);
    assert_eq!(geometry.capacity_note.as_deref(), Some("synthetic"));
}

#[test]
fn load_geometry_refuses_inconsistent_files() {
    let dir = TempDir::new("emmc-geometry-bad");
    let missing = dir.join("nope.json");
    let message = load_geometry(&missing).unwrap_err();
    assert!(message.contains("no geometry at"), "got {message}");

    let bad_json = dir.write("bad.json", b"{not json");
    assert!(load_geometry(&bad_json).is_err());

    let no_key = dir.write("nokey.json", br#"{"medium_block_bytes": 512}"#);
    let message = load_geometry(&no_key).unwrap_err();
    assert!(message.contains("'lfs_block_bytes'"), "got {message}");

    let non_int = dir.write(
        "nonint.json",
        br#"{"medium_block_bytes": 512, "lfs_block_bytes": 4096, "partition_first_block": 0, "partition_bytes": "x"}"#,
    );
    assert!(load_geometry(&non_int).is_err());

    let non_positive = dir.write("neg.json", geometry_json(512, 4096, 0, 0, None).as_bytes());
    assert!(load_geometry(&non_positive).is_err());

    let block_misaligned = dir.write("block.json", geometry_json(512, 4096, 0, 4096 * 4, None).as_bytes());
    assert_eq!(load_geometry(&block_misaligned).unwrap().partition_lfs_blocks, 4);
    let block_odd = dir.write("block-odd.json", geometry_json(300, 4000, 0, 4000 * 4, None).as_bytes());
    assert!(load_geometry(&block_odd).is_err());

    let total_misaligned = dir.write("total.json", geometry_json(512, 4096, 0, 4096 * 4 + 512, None).as_bytes());
    let message = load_geometry(&total_misaligned).unwrap_err();
    assert!(message.contains("whole number of 4096-byte"), "got {message}");

    let offset_ok = dir.write("offset-ok.json", geometry_json(512, 4096, 8, 4096 * 4, Some(4096)).as_bytes());
    assert_eq!(load_geometry(&offset_ok).unwrap().partition_offset_bytes, 4096);
    let offset_bad = dir.write("offset-bad.json", geometry_json(512, 4096, 8, 4096 * 4, Some(4097)).as_bytes());
    let message = load_geometry(&offset_bad).unwrap_err();
    assert!(message.contains("partition_offset_bytes disagrees"), "got {message}");
}

#[test]
fn emmc_raw_write_blanks_the_front_writes_at_offset_and_reads_back() {
    let dir = TempDir::new("emmc-write");
    let image_bytes: Vec<u8> = (0..(4096 * 4)).map(|i| (i % 251) as u8).collect();
    let image = dir.write("catalog.img", &image_bytes);
    let device_path = dir.join("lun.img");
    let total_device = 8u64 * 4096;
    let file = std::fs::File::create(&device_path).unwrap();
    file.set_len(total_device).unwrap();
    drop(file);

    let offset = 8u64 * 512; // partition_first_block 8 * page 512
    let mut handle = std::fs::OpenOptions::new()
        .read(true)
        .write(true)
        .open(&device_path)
        .unwrap();
    let available = emmc::target_bytes(&mut handle, &device_path).expect("target bytes");
    assert_eq!(available, total_device);
    let mut lines: Vec<String> = Vec::new();
    let written = emmc::write_image(
        &mut handle,
        &image,
        offset,
        image_bytes.len() as u64,
        2,
        512,
        &mut |line| lines.push(line.to_string()),
    )
    .expect("write image");
    assert_eq!(written, image_bytes.len() as u64);
    assert!(lines.iter().any(|line| line.contains("blanked the first 1024 B")));

    let medium = std::fs::read(&device_path).unwrap();
    // Nothing before the partition offset was touched.
    assert!(medium[..offset as usize].iter().all(|&b| b == 0));
    // The first 2 blocks (1024 B) of the partition were blanked, then the
    // image was written over the whole partition.
    assert_eq!(
        &medium[offset as usize..offset as usize + image_bytes.len()],
        image_bytes.as_slice()
    );
    let digest = emmc::read_back_digest(&mut handle, offset, image_bytes.len() as u64).expect("read back");
    assert_eq!(digest, sha256_hex(&image_bytes));
    // The tail of the partition after the image keeps its blanked bytes.
    // The rest of the target outside the partition is untouched.
    assert!(medium[offset as usize + image_bytes.len()..].iter().all(|&b| b == 0));
}

#[test]
fn emmc_erase_more_than_the_partition_is_refused() {
    let dir = TempDir::new("emmc-erase");
    let image_bytes = vec![0u8; 4096];
    let image = dir.write("catalog.img", &image_bytes);
    let device_path = dir.join("lun.img");
    std::fs::File::create(&device_path)
        .unwrap()
        .set_len(4096 * 4)
        .unwrap();
    let mut handle = std::fs::OpenOptions::new()
        .read(true)
        .write(true)
        .open(&device_path)
        .unwrap();
    let message = emmc::write_image(
        &mut handle,
        &image,
        0,
        image_bytes.len() as u64,
        9,
        512,
        &mut quiet(),
    )
    .unwrap_err();
    assert!(message.contains("--erased-blocks 9"), "got {message}");
}

// Keep the extension constant exercised from a second module.
#[test]
fn wav_codec_key_round_trips() {
    let digest = sha256_hex(b"wav-key");
    assert_eq!(
        host_tools::pack::asset_key_for(AUDIO_CODEC_WAV, &digest).unwrap(),
        format!("audio/{digest}.wav")
    );
}
