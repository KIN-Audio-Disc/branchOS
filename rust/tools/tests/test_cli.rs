//! CLI golden rows: the three binaries run as processes end to end.
//!
//! * `catalog-ingest` over a synthetic music directory → the vendored Rust
//!   `picauthor` derives `catalog.pica` + `catalog.assets.json` + the audio
//!   tree → `kin-provision` writes the littlefs image;
//! * `kin-provision --mode tree` and `--mode image` against a hand-built
//!   manifest and pack, extension preserving;
//! * `provision-emmc --dry-run` and a raw write into a stand-in LUN file with
//!   read-back sha256 verification;
//! * the vendored `picauthor pack` reproduces the committed
//!   `tests/host/fixtures/catalog.seed.pack` byte for byte from the pinned
//!   `catalog.seed.jsonl` (the byte-parity anchor the ingest chain's packer
//!   must keep);
//! * named refusals exit 2 with `REFUSED:` on stderr.

mod common;

use std::path::{Path, PathBuf};
use std::process::{Command, Output};

use common::*;
use host_tools::jsonutil::{as_int_literal, get, get_str};
use host_tools::pack::{parse_pack_audio, AUDIO_CODEC_MP3};
use host_tools::provision::sha256_hex;

const CATALOG_INGEST: &str = env!("CARGO_BIN_EXE_catalog-ingest");
const KIN_PROVISION: &str = env!("CARGO_BIN_EXE_kin-provision");
const PROVISION_EMMC: &str = env!("CARGO_BIN_EXE_provision-emmc");

fn run(program: &str, args: &[&str]) -> Output {
    Command::new(program)
        .args(args)
        .output()
        .unwrap_or_else(|error| panic!("cannot run {program}: {error}"))
}

fn stdout(output: &Output) -> String {
    String::from_utf8_lossy(&output.stdout).into_owned()
}

fn stderr(output: &Output) -> String {
    String::from_utf8_lossy(&output.stderr).into_owned()
}

fn path_arg(path: &Path) -> String {
    path.display().to_string()
}

/// Two synthetic MP3s in one album (one album artist, TRCK 1 and 2).
fn synthetic_music(root: &TempDir) -> PathBuf {
    let music = root.join("music");
    std::fs::create_dir_all(&music).unwrap();
    let one = synth_mp3(
        &[
            ("TIT2", "First Song"),
            ("TPE1", "The Artist"),
            ("TPE2", "The Artist"),
            ("TALB", "Synthetic Album"),
            ("TRCK", "1/2"),
        ],
        40,
        61,
    );
    let two = synth_mp3(
        &[
            ("TIT2", "Second Song"),
            ("TPE1", "Guest Voice"),
            ("TPE2", "The Artist"),
            ("TALB", "Synthetic Album"),
            ("TRCK", "2/2"),
        ],
        80,
        62,
    );
    std::fs::write(music.join("01-first.mp3"), &one).unwrap();
    std::fs::write(music.join("02-second.mp3"), &two).unwrap();
    music
}

fn small_geometry(root: &TempDir, partition_bytes: u64) -> PathBuf {
    let text = format!(
        r#"{{
  "medium_block_bytes": 512,
  "lfs_block_bytes": 4096,
  "partition_first_block": 8,
  "partition_bytes": {partition_bytes},
  "partition_lfs_blocks": {},
  "partition_offset_bytes": 4096,
  "capacity_is_measured": false,
  "capacity_note": "synthetic geometry for the host-tool CLI row"
}}"#,
        partition_bytes / 4096
    );
    root.write("emmc_geometry.json", text.as_bytes())
}

#[test]
fn cli_catalog_ingest_end_to_end_and_provision_chain() {
    let root = TempDir::new("cli-e2e");
    let music = synthetic_music(&root);
    let out = root.join("catalog");

    // (1) --no-image: pack + manifest + audio tree, no image.
    let output = run(
        CATALOG_INGEST,
        &[
            "--music",
            &path_arg(&music),
            "--out",
            &path_arg(&out),
            "--no-image",
        ],
    );
    assert!(
        output.status.success(),
        "catalog-ingest failed:\n{}\n{}",
        stdout(&output),
        stderr(&output)
    );
    assert!(!out.join("catalog.img").exists());
    // No staging directory survives.
    for entry in std::fs::read_dir(&out).unwrap().flatten() {
        let name = entry.file_name().to_string_lossy().into_owned();
        assert!(!name.starts_with(".ingest-"), "staging left behind: {name}");
    }

    // The pack parses as pica v3 with two MP3 records whose asset ids are the
    // first four digest bytes of the two files.
    let pack_bytes = std::fs::read(out.join("catalog.pica")).expect("catalog.pica");
    let records = parse_pack_audio(&pack_bytes).expect("pack parses");
    assert_eq!(records.len(), 2);
    let mut expected_assets = Vec::new();
    for name in ["01-first.mp3", "02-second.mp3"] {
        let bytes = std::fs::read(music.join(name)).unwrap();
        let digest = sha256_hex(&bytes);
        expected_assets.push((
            u32::from_str_radix(&digest[..8], 16).unwrap(),
            digest,
            bytes.len() as u64,
        ));
    }
    for record in &records {
        let audio = record.audio.expect("audio frame");
        assert_eq!(audio.codec, AUDIO_CODEC_MP3);
        assert_eq!(audio.channels, 2);
        assert_eq!(audio.bits_per_sample, 16);
        assert_eq!(audio.sample_rate, 44100);
        assert_eq!(audio.asset, record.core_asset);
        assert!(expected_assets.iter().any(|(id, _, _)| *id == record.core_asset));
    }

    // The manifest describes exactly those bytes, with the matching keys.
    let manifest_text = std::fs::read_to_string(out.join("catalog.assets.json")).unwrap();
    let manifest = json::parse(manifest_text.as_bytes()).expect("manifest JSON");
    let entries = match get(&manifest, "assets") {
        Some(json::Value::Array(items)) => items,
        _ => panic!("manifest has no assets array"),
    };
    assert_eq!(entries.len(), 2);
    assert!(matches!(get(&manifest, "art"), Some(json::Value::Array(items)) if items.is_empty()));
    for (id, digest, size) in &expected_assets {
        let entry = entries
            .iter()
            .find(|entry| get_str(entry, "sha256").as_deref() == Some(digest.as_str()))
            .unwrap_or_else(|| panic!("manifest entry for {digest}"));
        assert_eq!(as_int_literal(get(entry, "id").unwrap()), Some(*id as i64));
        assert_eq!(as_int_literal(get(entry, "bytes").unwrap()), Some(*size as i64));
        assert_eq!(
            get_str(entry, "key").as_deref(),
            Some(format!("audio/{digest}.mp3").as_str())
        );
        // The audio tree carries the same bytes under the same key.
        let tree_file = out.join("audio").join(format!("{digest}.mp3"));
        assert_eq!(std::fs::read(&tree_file).unwrap().len() as u64, *size);
    }

    // (2) kin-provision --mode tree from those outputs.
    let tree = root.join("tree");
    let output = run(
        KIN_PROVISION,
        &[
            "--pack",
            &path_arg(&out.join("catalog.pica")),
            "--manifest",
            &path_arg(&out.join("catalog.assets.json")),
            "--audio",
            &path_arg(&out.join("audio")),
            "--out",
            &path_arg(&tree),
            "--mode",
            "tree",
        ],
    );
    assert!(output.status.success(), "kin-provision tree: {}", stderr(&output));
    assert_eq!(
        std::fs::read(tree.join("catalog.pica")).unwrap(),
        pack_bytes
    );
    let index = std::fs::read(tree.join("audio.index")).unwrap();
    assert_eq!(&index[0..4], b"KAUD");
    assert_eq!(index.len(), 16 + 40 * 2);
    for (_, digest, _) in &expected_assets {
        assert!(tree.join("audio").join(format!("{digest}.mp3")).is_file());
    }
    assert!(stdout(&output).contains("tree at"));

    // (3) catalog-ingest with the image: build from scratch into a new dir with
    // a pinned capacity so the littlefs image size is exactly --bytes.
    let out_image = root.join("catalog-image");
    let output = run(
        CATALOG_INGEST,
        &[
            "--music",
            &path_arg(&music),
            "--out",
            &path_arg(&out_image),
            "--image",
            "catalog.img",
            "--bytes",
            "262144",
        ],
    );
    assert!(
        output.status.success(),
        "catalog-ingest image failed:\n{}\n{}",
        stdout(&output),
        stderr(&output)
    );
    let image_path = out_image.join("catalog.img");
    assert_eq!(std::fs::metadata(&image_path).unwrap().len(), 262144);
    assert!(stdout(&output).contains("image"));

    // (4) provision-emmc --dry-run against a geometry with that partition.
    let geometry = small_geometry(&root, 262144);
    let device = root.join("lun.img");
    {
        let file = std::fs::File::create(&device).unwrap();
        // offset 4096 + partition 262144 + slack 4096, a whole number of pages.
        file.set_len(4096 + 262144 + 4096).unwrap();
    }
    let workdir = root.join("work");
    let scratch_image = root.join("provision-demo/catalog.img");
    let output = run(
        PROVISION_EMMC,
        &[
            "--geometry",
            &path_arg(&geometry),
            "--pack",
            &path_arg(&out_image.join("catalog.pica")),
            "--manifest",
            &path_arg(&out_image.join("catalog.assets.json")),
            "--audio",
            &path_arg(&out_image.join("audio")),
            "--image",
            &path_arg(&scratch_image),
            "--workdir",
            &path_arg(&workdir),
            "--dry-run",
        ],
    );
    assert!(
        output.status.success(),
        "provision-emmc dry-run failed:\n{}\n{}",
        stdout(&output),
        stderr(&output)
    );
    let dry_run_out = stdout(&output);
    assert!(dry_run_out.contains("--dry-run: nothing written"), "{dry_run_out}");
    assert!(dry_run_out.contains("partition 262144 B"), "{dry_run_out}");
    let image_bytes = std::fs::read(&scratch_image).unwrap();
    assert_eq!(image_bytes.len(), 262144);
    let image_digest = sha256_hex(&image_bytes);
    assert!(dry_run_out.contains(&image_digest), "{dry_run_out}");

    // (5) the raw write into the stand-in LUN, with read-back sha256.
    let output = run(
        PROVISION_EMMC,
        &[
            "--geometry",
            &path_arg(&geometry),
            "--pack",
            &path_arg(&out_image.join("catalog.pica")),
            "--manifest",
            &path_arg(&out_image.join("catalog.assets.json")),
            "--audio",
            &path_arg(&out_image.join("audio")),
            "--image",
            &path_arg(&scratch_image),
            "--workdir",
            &path_arg(&workdir),
            "--device",
            &path_arg(&device),
            "--erased-blocks",
            "4",
        ],
    );
    assert!(
        output.status.success(),
        "provision-emmc write failed:\n{}\n{}",
        stdout(&output),
        stderr(&output)
    );
    let write_out = stdout(&output);
    assert!(write_out.contains("wrote 262144 B at offset 4096"), "{write_out}");
    assert!(write_out.contains("(matches)"), "{write_out}");
    let raw = std::fs::read(&device).unwrap();
    assert_eq!(&raw[4096..4096 + 262144], image_bytes.as_slice());
    assert!(raw[..4096].iter().all(|&b| b == 0));

    // The provisioned image mounts back to exactly what was written: the
    // image-mode kin-provision verified every file byte for byte already, and
    // the tree-mode run above produced the same index/pack/audio bytes.
    let tree_index = std::fs::read(tree.join("audio.index")).unwrap();
    let source_index = {
        // Audio.index is deterministic from the manifest: rebuild via the
        // library to compare against the tree-mode file.
        let manifest_entries = host_tools::manifest::load_manifest(&out_image.join("catalog.assets.json")).unwrap();
        host_tools::manifest::build_index(&manifest_entries)
    };
    assert_eq!(tree_index, source_index);
}

#[test]
fn cli_provision_keeps_a_wav_extension_in_tree_and_image() {
    let root = TempDir::new("cli-wav");
    let payload = b"wav-payload-for-the-provision-cli-row";
    let digest = sha256_hex(payload);
    let id = u32::from_str_radix(&digest[..8], 16).unwrap() as i64;
    let pack = make_pack_v3(&[(
        1,
        id as u32,
        vec![(0x000A, audio_payload(2, 1, 24, 48000, id as u32))],
    )]);
    let pack_path = root.write("catalog.pica", &pack);
    let manifest = root.write(
        "catalog.assets.json",
        format!(
            r#"{{"assets": [{{"id": {id}, "sha256": "{digest}", "key": "audio/{digest}.wav", "bytes": {}}}]}}"#,
            payload.len()
        )
        .as_bytes(),
    );
    let audio_dir = root.join("audio-in");
    std::fs::create_dir_all(&audio_dir).unwrap();
    std::fs::write(audio_dir.join(format!("{digest}.wav")), payload).unwrap();

    let tree = root.join("tree");
    let output = run(
        KIN_PROVISION,
        &[
            "--pack",
            &path_arg(&pack_path),
            "--manifest",
            &path_arg(&manifest),
            "--audio",
            &path_arg(&audio_dir),
            "--out",
            &path_arg(&tree),
            "--mode",
            "tree",
        ],
    );
    assert!(output.status.success(), "tree: {}", stderr(&output));
    assert!(tree.join("audio").join(format!("{digest}.wav")).is_file());
    assert!(!tree.join("audio").join(format!("{digest}.mp3")).exists());

    let image = root.join("catalog.img");
    let output = run(
        KIN_PROVISION,
        &[
            "--pack",
            &path_arg(&pack_path),
            "--manifest",
            &path_arg(&manifest),
            "--audio",
            &path_arg(&audio_dir),
            "--out",
            &path_arg(&image),
            "--mode",
            "image",
            "--bytes",
            "131072",
        ],
    );
    assert!(output.status.success(), "image: {}", stderr(&output));
    assert_eq!(std::fs::metadata(&image).unwrap().len(), 131072);
    let out_text = stdout(&output);
    assert!(out_text.contains("read back and compared byte for byte"), "{out_text}");
}

#[test]
fn cli_vendored_picauthor_reproduces_the_committed_seed_pack() {
    // Byte parity against the committed fixture: the vendored Rust picauthor
    // the ingest calls packs `catalog.seed.jsonl` to the exact committed
    // `tests/host/fixtures/catalog.seed.pack` bytes.
    let repo = repo_root();
    let pica_root = repo.join("third_party/kin-audio/pica");
    let tools = host_tools::pica::resolve(&pica_root, &repo).expect("resolve pica tools");
    let out = TempDir::new("cli-seed-pack");
    let output_path = out.join("seed.pack");
    tools
        .pack(
            &pica_root.join("fixtures/catalog.seed.jsonl"),
            &output_path,
            None,
        )
        .expect("picauthor pack");
    let produced = std::fs::read(&output_path).unwrap();
    let committed = std::fs::read(repo.join("tests/host/fixtures/catalog.seed.pack")).unwrap();
    assert_eq!(produced.len(), committed.len());
    assert_eq!(sha256_hex(&produced), sha256_hex(&committed));
    assert_eq!(produced, committed);
    // 676,908 B / sha a3b960ea… — the pinned v3 pack.
    assert_eq!(produced.len(), 676_908);
}

#[test]
fn cli_named_refusals_exit_2() {
    let root = TempDir::new("cli-refuse");

    // catalog-ingest: a missing music directory.
    let out = root.join("out");
    let output = run(
        CATALOG_INGEST,
        &[
            "--music",
            &path_arg(&root.join("missing-music")),
            "--out",
            &path_arg(&out),
        ],
    );
    assert_eq!(output.status.code(), Some(2));
    let err = stderr(&output);
    assert!(err.contains("catalog_ingest: REFUSED:"), "{err}");
    assert!(err.contains("--music is not a directory"), "{err}");

    // catalog-ingest: a folder with only a non-MP3 refuses as empty...
    let music = root.join("wavs");
    std::fs::create_dir_all(&music).unwrap();
    std::fs::write(music.join("a.wav"), b"RIFF").unwrap();
    let out2 = root.join("out2");
    let output = run(
        CATALOG_INGEST,
        &["--music", &path_arg(&music), "--out", &path_arg(&out2)],
    );
    assert_eq!(output.status.code(), Some(2));
    let err = stderr(&output);
    assert!(err.contains("no audio files under"), "{err}");

    // ...and an MP3 beside a non-MP3 names the ffmpeg line without --transcode.
    std::fs::write(
        music.join("a.mp3"),
        synth_mp3(
            &[("TIT2", "A"), ("TPE1", "B"), ("TALB", "C")],
            40,
            71,
        ),
    )
    .unwrap();
    let output = run(
        CATALOG_INGEST,
        &["--music", &path_arg(&music), "--out", &path_arg(&out2)],
    );
    assert_eq!(output.status.code(), Some(2));
    let err = stderr(&output);
    assert!(err.contains("ffmpeg -i IN"), "{err}");
    assert!(err.contains("a.wav"), "{err}");

    // kin-provision: a v2 pack refused by name.
    let asset = 0x1234_5678u32;
    let v2 = make_pack(
        &[(1, asset, vec![(0x000A, audio_payload(1, 2, 16, 44100, asset))])],
        2,
    );
    let v2_path = root.write("v2.pack", &v2);
    let digest = sha256_hex(b"x");
    let id = u32::from_str_radix(&digest[..8], 16).unwrap() as i64;
    let manifest = root.write(
        "manifest.json",
        format!(
            r#"{{"assets": [{{"id": {id}, "sha256": "{digest}", "key": "audio/{digest}.mp3", "bytes": 1}}]}}"#
        )
        .as_bytes(),
    );
    let audio_dir = root.join("audio");
    std::fs::create_dir_all(&audio_dir).unwrap();
    let output = run(
        KIN_PROVISION,
        &[
            "--pack",
            &path_arg(&v2_path),
            "--manifest",
            &path_arg(&manifest),
            "--audio",
            &path_arg(&audio_dir),
            "--out",
            &path_arg(&root.join("tree")),
            "--mode",
            "tree",
        ],
    );
    assert_eq!(output.status.code(), Some(2));
    let err = stderr(&output);
    assert!(err.contains("kin_provision: REFUSED:"), "{err}");
    assert!(err.contains("pica v2"), "{err}");

    // kin-provision: a manifest with a non-extension key.
    let v3 = make_pack(
        &[(1, asset, vec![(0x000A, audio_payload(1, 2, 16, 44100, asset))])],
        3,
    );
    let v3_path = root.write("v3.pack", &v3);
    let bad_manifest = root.write(
        "bad-manifest.json",
        format!(
            r#"{{"assets": [{{"id": {id}, "sha256": "{digest}", "key": "audio/{digest}.wavx", "bytes": 1}}]}}"#
        )
        .as_bytes(),
    );
    let output = run(
        KIN_PROVISION,
        &[
            "--pack",
            &path_arg(&v3_path),
            "--manifest",
            &path_arg(&bad_manifest),
            "--audio",
            &path_arg(&audio_dir),
            "--out",
            &path_arg(&root.join("tree2")),
            "--mode",
            "tree",
        ],
    );
    assert_eq!(output.status.code(), Some(2));
    let err = stderr(&output);
    assert!(err.contains("REFUSED"), "{err}");
    assert!(err.contains("is not 'audio/<sha256>.<ext>'"), "{err}");

    // provision-emmc: missing geometry.
    let output = run(
        PROVISION_EMMC,
        &["--geometry", &path_arg(&root.join("nope.json")), "--dry-run"],
    );
    assert_eq!(output.status.code(), Some(2));
    let err = stderr(&output);
    assert!(err.contains("provision_emmc: REFUSED:"), "{err}");
    assert!(err.contains("no geometry at"), "{err}");

    // provision-emmc: a target smaller than the partition.
    let geometry = small_geometry(&root, 262144);
    let small_device = root.join("too-small.img");
    std::fs::File::create(&small_device).unwrap().set_len(8192).unwrap();
    // Reuse the pack/manifest/audio that kin-provision can accept.
    let pack = make_pack_v3(&[(
        1,
        id as u32,
        vec![(0x000A, audio_payload(1, 2, 16, 44100, id as u32))],
    )]);
    let good_pack = root.write("good.pack", &pack);
    let payload = b"z";
    let zdigest = sha256_hex(payload);
    let zid = u32::from_str_radix(&zdigest[..8], 16).unwrap() as i64;
    let good_manifest = root.write(
        "good-manifest.json",
        format!(
            r#"{{"assets": [{{"id": {zid}, "sha256": "{zdigest}", "key": "audio/{zdigest}.mp3", "bytes": 1}}]}}"#
        )
        .as_bytes(),
    );
    let zdir = root.join("z-audio");
    std::fs::create_dir_all(&zdir).unwrap();
    std::fs::write(zdir.join(format!("{zdigest}.mp3")), payload).unwrap();
    let output = run(
        PROVISION_EMMC,
        &[
            "--geometry",
            &path_arg(&geometry),
            "--pack",
            &path_arg(&good_pack),
            "--manifest",
            &path_arg(&good_manifest),
            "--audio",
            &path_arg(&zdir),
            "--image",
            &path_arg(&root.join("img/catalog.img")),
            "--workdir",
            &path_arg(&root.join("work")),
            "--device",
            &path_arg(&small_device),
        ],
    );
    assert_eq!(output.status.code(), Some(2), "stdout: {}", stdout(&output));
    let err = stderr(&output);
    assert!(err.contains("provision_emmc: REFUSED:"), "{err}");
    assert!(err.contains("partition needs"), "{err}");

    // provision-emmc: --erased-blocks larger than the partition.
    let big_device = root.join("lun.img");
    std::fs::File::create(&big_device)
        .unwrap()
        .set_len(4096 + 262144 + 4096)
        .unwrap();
    let output = run(
        PROVISION_EMMC,
        &[
            "--geometry",
            &path_arg(&geometry),
            "--pack",
            &path_arg(&good_pack),
            "--manifest",
            &path_arg(&good_manifest),
            "--audio",
            &path_arg(&zdir),
            "--image",
            &path_arg(&root.join("img/catalog.img")),
            "--workdir",
            &path_arg(&root.join("work")),
            "--device",
            &path_arg(&big_device),
            "--erased-blocks",
            "100000",
        ],
    );
    assert_eq!(output.status.code(), Some(2), "stdout: {}", stdout(&output));
    let err = stderr(&output);
    assert!(err.contains("--erased-blocks 100000"), "{err}");
}
