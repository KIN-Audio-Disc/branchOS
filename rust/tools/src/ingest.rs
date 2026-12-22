//! `catalog-ingest`: turn a directory of audio files into the three inputs
//! provisioning needs, ported from the retired `tools/catalog_ingest.py`.
//!
//! What it produces, and who makes the bytes:
//!
//! - `<out>/catalog.pica`       the pica v3 pack, written by the vendored
//!   Rust `picauthor pack` on the `pica-master-jsonl` v1 master;
//! - `<out>/catalog.assets.json` the assets manifest, written by
//!   `picauthor manifest`;
//! - `<out>/audio/<sha256>.<ext>` the bytes, named by their own digest and
//!   the codec's extension (ADR 0007 §2);
//! - `<out>/catalog.img`         the littlefs image, written by `kin-provision
//!   --mode image` (unless `--no-image`).
//!
//! This tool's only job is the part no pica tool does: DERIVING a picauthor
//! master from a folder of music. ID3 is the owned `lib-id3` strict parser,
//! text decoding is `lib-utf`, digests are `lib-sha256`; the JSONL rows go
//! through `picauthor import`, so the pack's AUDIO frame ids and the
//! manifest's asset ids cannot disagree — both are `int(sha256[0:8], 16)`.
//! No SQLite, no `--db`, no Python anywhere in the chain.

use std::collections::{BTreeMap, HashSet};
use std::path::{Path, PathBuf};
use std::process::Command;

use json::Value;

use crate::jsonutil::{self as ju, py_list};
use crate::mp3::{self, Tags};
use crate::pack::{
    self, AUDIO_CODEC_MP3, AUDIO_CODEC_NONE,
};
use crate::pica;
use crate::provision::{self, KinProvisionArgs};
use crate::repo;
use crate::{refuse, Res};

// The pin's own export/transcode settings: one declared decoder configuration
// — "MP3 at 44.1 kHz stereo, the only decoder the device has" — so an ingest
// and a fetch cannot produce two kinds of bytes.
pub const CODEC: &str = "MP3";
pub const SAMPLE_RATE: u32 = 44100;
pub const CHANNELS: u32 = 2;
pub const BITRATE: &str = "128k";

/// Extensions we will hand to the packer as-is, and extensions we will only
/// take with `--transcode`. Anything else in the folder is not audio and is
/// skipped.
pub const TRANSCODE_EXTENSIONS: [&str; 9] = [
    "flac", "wav", "m4a", "aac", "ogg", "opus", "aiff", "aif", "wma",
];

fn is_mp3_extension(ext: &str) -> bool {
    ext == "mp3"
}

fn is_transcode_extension(ext: &str) -> bool {
    TRANSCODE_EXTENSIONS.contains(&ext)
}

fn extension_of(path: &Path) -> String {
    path.extension()
        .map(|e| e.to_string_lossy().to_ascii_lowercase())
        .unwrap_or_default()
}

/// A track staged for the catalogue.
#[derive(Clone, Debug)]
pub struct Track {
    pub source: PathBuf,
    pub staged: PathBuf,
    pub digest: String,
    pub size: u64,
    /// Whole seconds, Python `round()` (ties to even) of the frame walk.
    pub duration: i64,
    pub rate: u32,
    pub channels: u32,
    pub tags: Tags,
    pub number: i64,
    pub number_source: String,
    pub codec: u16,
    pub bits_per_sample: u8,
}

impl Track {
    pub fn asset_id(&self) -> u32 {
        u32::from_str_radix(&self.digest[..self.digest.len().min(8)], 16).unwrap_or(0)
    }

    pub fn asset_key(&self) -> String {
        pack::asset_key_for(self.codec, &self.digest).unwrap_or_default()
    }

    pub fn title(&self) -> &str {
        &self.tags.title
    }

    pub fn artist(&self) -> &str {
        &self.tags.artist
    }

    pub fn album_artist(&self) -> &str {
        self.tags.album_artist_or_artist()
    }

    pub fn album(&self) -> &str {
        &self.tags.album
    }
}

/// A release: one album under one album artist.
#[derive(Clone, Debug)]
pub struct Release {
    pub id: i64,
    pub title: String,
    pub album_artist: String,
    pub tracks: Vec<Track>,
}

impl Release {
    pub fn new(id: i64, title: String, album_artist: String, tracks: Vec<Track>) -> Self {
        Self {
            id,
            title,
            album_artist,
            tracks,
        }
    }
}

/// Python `str.casefold()` for the order keys: lowercase plus the common
/// full-fold expansions (`ß` → `ss`, Greek final sigma, the Latin ligatures).
pub fn casefold(text: &str) -> String {
    let lowered = text.to_lowercase();
    let mut out = String::with_capacity(lowered.len());
    for ch in lowered.chars() {
        match ch {
            'ß' => out.push_str("ss"),
            'ς' => out.push('\u{3C3}'),
            '\u{FB00}' => out.push_str("ff"),
            '\u{FB01}' => out.push_str("fi"),
            '\u{FB02}' => out.push_str("fl"),
            '\u{FB03}' => out.push_str("ffi"),
            '\u{FB04}' => out.push_str("ffl"),
            '\u{FB05}' | '\u{FB06}' => out.push_str("st"),
            other => out.push(other),
        }
    }
    out
}

fn describe(path: &Path, base: &Path) -> String {
    match path.strip_prefix(base) {
        Ok(relative) => relative.to_string_lossy().into_owned(),
        Err(_) => path.to_string_lossy().into_owned(),
    }
}

fn basename(path: &Path) -> String {
    path.file_name()
        .map(|name| name.to_string_lossy().into_owned())
        .unwrap_or_else(|| path.to_string_lossy().into_owned())
}

// ---- running commands ------------------------------------------------------

fn run(argv: &[String], what: &str) -> Res<String> {
    let program = argv
        .first()
        .ok_or_else(|| format!("{what}: empty command"))?;
    let output = Command::new(program)
        .args(&argv[1..])
        .output()
        .map_err(|error| format!("{what} failed: {error}"))?;
    if !output.status.success() {
        let stderr = String::from_utf8_lossy(&output.stderr).trim().to_string();
        let stdout = String::from_utf8_lossy(&output.stdout).trim().to_string();
        let detail = if !stderr.is_empty() { stderr } else { stdout };
        return refuse(format!(
            "{what} failed (exit {}):\n{detail}",
            output.status.code().unwrap_or(-1)
        ));
    }
    Ok(String::from_utf8_lossy(&output.stdout).into_owned())
}

fn on_path(name: &str) -> bool {
    let Some(paths) = std::env::var_os("PATH") else {
        return false;
    };
    std::env::split_paths(&paths).any(|dir| {
        let candidate = dir.join(name);
        std::fs::metadata(&candidate)
            .map(|meta| meta.is_file())
            .unwrap_or(false)
    })
}

// ---- deriving the catalogue ------------------------------------------------

fn walk_files(dir: &Path, out: &mut Vec<PathBuf>) -> std::io::Result<()> {
    let mut entries: Vec<_> = std::fs::read_dir(dir)?.filter_map(|e| e.ok()).collect();
    entries.sort_by_key(|entry| entry.file_name());
    for entry in entries {
        let path = entry.path();
        let file_type = entry.file_type()?;
        if file_type.is_dir() {
            walk_files(&path, out)?;
        } else if path.is_file() {
            out.push(path);
        }
    }
    Ok(())
}

/// Every audio file under `music`, sorted by path; refuses a folder that has
/// none, and refuses a non-MP3 unless `--transcode` was given (naming the
/// first few with the exact ffmpeg line that would convert them).
pub fn audio_files(music: &Path, transcode: bool) -> Res<Vec<PathBuf>> {
    if !music.is_dir() {
        return refuse(format!("--music is not a directory: {}", music.display()));
    }
    let mut all: Vec<PathBuf> = Vec::new();
    walk_files(music, &mut all)
        .map_err(|error| format!("cannot read {}: {error}", music.display()))?;
    all.sort_by_key(|path| path.to_string_lossy().into_owned());
    let mut found: Vec<PathBuf> = Vec::new();
    let mut ignored: Vec<PathBuf> = Vec::new();
    for path in all {
        if !path.is_file() {
            continue;
        }
        let suffix = extension_of(&path);
        let allowed = is_mp3_extension(&suffix) || (transcode && is_transcode_extension(&suffix));
        if allowed {
            found.push(path);
        } else if is_transcode_extension(&suffix) {
            ignored.push(path);
        }
    }
    if found.is_empty() {
        return refuse(format!("no audio files under {}", music.display()));
    }
    if !ignored.is_empty() {
        let names: Vec<String> = ignored
            .iter()
            .take(5)
            .map(|path| describe(path, music))
            .collect();
        let more = if ignored.len() > 5 { " ..." } else { "" };
        return refuse(format!(
            "{} file(s) the device cannot decode and --transcode was not given: {}{more}\n  \
             Convert them first (the pin's own setting):\n    ffmpeg -i IN -c:a libmp3lame \
             -b:a {BITRATE} -ar {SAMPLE_RATE} -ac {CHANNELS} OUT.mp3\n  or re-run with \
             --transcode to have this tool do exactly that.",
            ignored.len(),
            names.join(", ")
        ));
    }
    Ok(found)
}

fn transcode(source: &Path, target: &Path) -> Res<()> {
    if !on_path("ffmpeg") {
        return refuse(format!(
            "{}: --transcode needs ffmpeg on PATH and it is not there. Convert by hand: \
             ffmpeg -i '{}' -c:a libmp3lame -b:a {BITRATE} -ar {SAMPLE_RATE} -ac {CHANNELS} \
             '{}'",
            basename(source),
            source.display(),
            basename(target)
        ));
    }
    let argv: Vec<String> = vec![
        "ffmpeg".to_string(),
        "-v".to_string(),
        "error".to_string(),
        "-y".to_string(),
        "-i".to_string(),
        source.display().to_string(),
        "-c:a".to_string(),
        "libmp3lame".to_string(),
        "-b:a".to_string(),
        BITRATE.to_string(),
        "-ar".to_string(),
        SAMPLE_RATE.to_string(),
        "-ac".to_string(),
        CHANNELS.to_string(),
        "-map_metadata".to_string(),
        "0".to_string(),
        "-id3v2_version".to_string(),
        "3".to_string(),
        target.display().to_string(),
    ];
    run(
        &argv,
        &format!("ffmpeg could not transcode {}", basename(source)),
    )?;
    let size = std::fs::metadata(target).map(|m| m.len()).unwrap_or(0);
    if size == 0 {
        return refuse(format!(
            "ffmpeg produced no bytes for {}",
            basename(source)
        ));
    }
    Ok(())
}

/// Derive the tracks: stage each file, read the tags from the MP3 THAT SHIPS,
/// walk the frames for the duration, digest the bytes.
pub fn collect(
    music: &Path,
    staging: &Path,
    do_transcode: bool,
    log: &mut dyn FnMut(&str),
) -> Res<Vec<Track>> {
    let mut tracks: Vec<Track> = Vec::new();
    let audio_dir = staging.join("audio");
    std::fs::create_dir_all(&audio_dir)
        .map_err(|error| format!("cannot create {}: {error}", audio_dir.display()))?;
    for (index, source) in audio_files(music, do_transcode)?.iter().enumerate() {
        let relative = describe(source, music);
        // One staging name per track: two tracks must never share a path, or
        // the second copy would overwrite the first track's bytes.
        let staged = audio_dir.join(format!("stage-{index:06}.mp3"));
        let transcoded = !is_mp3_extension(&extension_of(source));
        if transcoded {
            transcode(source, &staged)?;
        } else {
            std::fs::copy(source, &staged).map_err(|error| {
                format!("cannot stage {} to {}: {error}", source.display(), staged.display())
            })?;
        }
        // The tags are read from the MP3 THAT SHIPS, not from the source: for
        // a transcoded file the source has no ID3 frames at all, and
        // `ffmpeg -map_metadata 0 -id3v2_version 3` is what turns them into
        // the ID3 tag this reads.
        let final_bytes = std::fs::read(&staged)
            .map_err(|error| format!("cannot read {}: {error}", staged.display()))?;
        let tags = mp3::read_tags(&final_bytes, &relative)?;
        let missing: Vec<&str> = ["title", "artist", "album"]
            .into_iter()
            .filter(|key| match *key {
                "title" => tags.title.is_empty(),
                "artist" => tags.artist.is_empty(),
                "album" => tags.album.is_empty(),
                _ => false,
            })
            .collect();
        if !missing.is_empty() {
            let how = if transcoded {
                "the source's own metadata did not survive the transcode"
            } else {
                "the tags state nothing"
            };
            return refuse(format!(
                "{relative}: {how} for {} needed. A catalogue row is derived from the \
                 recording's own metadata, not from its filename: tag the file (or fix the \
                 tags) and re-run.",
                missing.join("/")
            ));
        }
        let name = basename(source);
        let (duration, rate, channels) = mp3::mpeg_duration(&final_bytes, &name)?;
        let seconds = duration.round_ties_even() as i64;
        if seconds < 1 {
            return refuse(format!(
                "{relative}: duration rounds to {seconds} s; a record with an empty duration \
                 is refused by the packer"
            ));
        }
        let digest = provision::sha256_hex(&final_bytes);
        if u32::from_str_radix(&digest[..8], 16).unwrap_or(0) == 0 {
            return refuse(format!(
                "{relative}: sha256 begins 00000000, which names asset id 0 — reserved for \
                 'no audio' (docs/AUDIO.md §4 in pica)"
            ));
        }
        let number = mp3::parse_track_number(&tags.track, &name);
        let number_source = mp3::track_number_source(&tags, &name);
        log(&format!(
            "  {relative}: {} / {} / {} ({seconds} s, {rate} Hz, {channels} ch) -> {}",
            tags.artist,
            tags.album,
            tags.title,
            &digest[..12]
        ));
        tracks.push(Track {
            source: source.clone(),
            staged,
            digest,
            size: final_bytes.len() as u64,
            duration: seconds,
            rate,
            channels,
            tags,
            number,
            number_source,
            codec: AUDIO_CODEC_MP3,
            bits_per_sample: 16,
        });
    }
    let mut seen: Vec<(String, String)> = Vec::new();
    for track in &tracks {
        if let Some((_, first)) = seen.iter().find(|(sha, _)| *sha == track.digest) {
            return refuse(format!(
                "{} and {first} are the same bytes (sha256 {}); the manifest refuses two rows \
                 for one content address",
                describe(&track.source, music),
                track.digest
            ));
        }
        seen.push((track.digest.clone(), describe(&track.source, music)));
    }
    Ok(tracks)
}

/// Group into releases by (album artist, album), ordered deterministically.
pub fn group_releases(tracks: Vec<Track>, log: &mut dyn FnMut(&str)) -> Res<Vec<Release>> {
    let mut by_key: Vec<((String, String), Vec<Track>)> = Vec::new();
    for track in tracks {
        let key = (track.album_artist().to_string(), track.album().to_string());
        match by_key.iter_mut().find(|(existing, _)| *existing == key) {
            Some((_, group)) => group.push(track),
            None => by_key.push((key, vec![track])),
        }
    }
    let mut titles: BTreeMap<String, usize> = BTreeMap::new();
    for ((_, album), _) in &by_key {
        *titles.entry(album.clone()).or_insert(0) += 1;
    }
    by_key.sort_by(|((artist_a, album_a), _), ((artist_b, album_b), _)| {
        (casefold(artist_a), casefold(album_a)).cmp(&(casefold(artist_b), casefold(album_b)))
    });
    let mut releases: Vec<Release> = Vec::new();
    for (order, ((album_artist, album), mut group)) in by_key.into_iter().enumerate() {
        group.sort_by(|a, b| {
            (
                a.number,
                casefold(&describe(&a.source, Path::new("/"))),
            )
                .cmp(&(b.number, casefold(&describe(&b.source, Path::new("/")))))
        });
        let mut numbered: BTreeMap<i64, Track> = BTreeMap::new();
        for mut track in group {
            let mut number = if track.number != 0 {
                track.number
            } else {
                numbered.len() as i64 + 1
            };
            while numbered.contains_key(&number) {
                number += 1;
            }
            track.number = number;
            numbered.insert(number, track);
        }
        releases.push(Release {
            id: order as i64 + 1,
            title: album,
            album_artist,
            tracks: numbered.into_values().collect(),
        });
    }
    if let Some(max) = titles.values().copied().max() {
        if max > 1 {
            let doubled: Vec<String> = titles
                .iter()
                .filter(|(_, count)| **count > 1)
                .map(|(name, _)| name.clone())
                .collect();
            let shown: Vec<String> = doubled.iter().take(3).cloned().collect();
            let more = if doubled.len() > 3 { " ..." } else { "" };
            log(&format!(
                "  NOTE: {} album title(s) appear under more than one artist, so they became \
                 separate releases: {}{more}",
                doubled.len(),
                shown.join(", ")
            ));
        }
    }
    Ok(releases)
}

fn row(table: &str, members: Vec<(&str, Value)>) -> Value {
    // Python `json.dumps(row, sort_keys=True)`: the outer keys sort as
    // "row" < "table", the inner row keys are inserted already sorted.
    ju::object(vec![
        ("row", ju::object(members)),
        ("table", ju::str_value(table)),
    ])
}

/// The picauthor master rows (the ONE format both pin consumers read).
pub fn rows_for(releases: &[Release]) -> Vec<Value> {
    let mut artists: Vec<(String, i64)> = Vec::new();
    let mut rows: Vec<Value> = Vec::new();
    for release in releases {
        for track in &release.tracks {
            for name in [track.artist(), release.album_artist.as_str()] {
                if !artists.iter().any(|(existing, _)| existing == name) {
                    let id = artists.len() as i64 + 1;
                    artists.push((name.to_string(), id));
                }
            }
        }
    }
    let artist_id = |name: &str| -> i64 {
        artists
            .iter()
            .find(|(existing, _)| existing == name)
            .map(|(_, id)| *id)
            .unwrap_or(0)
    };
    for (name, ident) in &artists {
        rows.push(row(
            "artist",
            vec![("id", ju::int(*ident)), ("name", ju::str_value(name))],
        ));
    }
    for release in releases {
        for track in &release.tracks {
            rows.push(row(
                "asset",
                vec![
                    ("bytes", ju::int(track.size as i64)),
                    ("path", ju::str_value(&track.asset_key())),
                    ("sha256", ju::str_value(&track.digest)),
                ],
            ));
        }
    }
    let mut recording_id = 0i64;
    let mut track_id = 0i64;
    for release in releases {
        rows.push(row(
            "release",
            vec![
                ("id", ju::int(release.id)),
                ("title", ju::str_value(&release.title)),
            ],
        ));
        for track in &release.tracks {
            recording_id += 1;
            track_id += 1;
            rows.push(row(
                "recording",
                vec![
                    ("artist_id", ju::int(artist_id(track.artist()))),
                    ("audio_channels", ju::int(track.channels as i64)),
                    ("audio_codec", ju::str_value(&pack::codec_name(track.codec))),
                    ("audio_sample_rate", ju::int(track.rate as i64)),
                    ("audio_sha256", ju::str_value(&track.digest)),
                    ("duration_s", ju::int(track.duration)),
                    ("id", ju::int(recording_id)),
                    ("title", ju::str_value(track.title())),
                ],
            ));
            rows.push(row(
                "release_track",
                vec![
                    ("id", ju::int(track_id)),
                    ("recording_id", ju::int(recording_id)),
                    ("release_id", ju::int(release.id)),
                    ("track_no", ju::int(track.number)),
                ],
            ));
        }
    }
    rows
}

/// Write the derived rows as a `pica-master-jsonl` v1 file for `picauthor
/// import`. picauthor canonicalises the master it keeps.
pub fn write_rows(path: &Path, rows: &[Value]) -> Res<()> {
    let mut text = String::from("{\"format\": \"pica-master-jsonl\", \"version\": 1}\n");
    for row in rows {
        text.push_str(&json::to_string(row));
        text.push('\n');
    }
    std::fs::write(path, text).map_err(|error| format!("cannot write {}: {error}", path.display()))
}

// ---- checks on the pin's output -------------------------------------------

/// Walk the pack's single AUDIO frame and require every ingested id.
pub fn check_pack(pack_path: &Path, tracks: &[Track]) -> Res<()> {
    let image = std::fs::read(pack_path)
        .map_err(|error| format!("cannot read {}: {error}", pack_path.display()))?;
    let found = pack::parse_pack_audio(&image)?;
    if found.len() != tracks.len() {
        return refuse(format!(
            "the pack holds {} record(s) but {} track(s) were ingested; a partial catalogue \
             is never published",
            found.len(),
            tracks.len()
        ));
    }
    let mut seen: HashSet<u32> = HashSet::new();
    for record in &found {
        let record_id = record.record_id;
        let core_asset = record.core_asset;
        if core_asset == 0 {
            return refuse(format!(
                "record {record_id} carries audio id 0 ('no audio') after ingest"
            ));
        }
        let Some(track) = tracks.iter().find(|track| track.asset_id() == core_asset) else {
            return refuse(format!(
                "record {record_id} names asset {core_asset}, which was not ingested"
            ));
        };
        if !seen.insert(core_asset) {
            return refuse(format!("record {record_id} repeats asset id {core_asset}"));
        }
        let Some(audio) = record.audio else {
            return refuse(format!(
                "record {record_id} carries no playable AUDIO parameters"
            ));
        };
        if audio.codec == AUDIO_CODEC_NONE {
            return refuse(format!(
                "record {record_id} carries no playable AUDIO parameters"
            ));
        }
        if audio.codec != track.codec {
            return refuse(format!(
                "record {record_id}: pack states codec {} but the track is {}",
                pack::codec_name(audio.codec),
                pack::codec_name(track.codec)
            ));
        }
        if audio.asset != core_asset {
            return refuse(format!(
                "record {record_id}: audio frame asset {} != core id {core_asset}",
                audio.asset
            ));
        }
        if (audio.channels != 1 && audio.channels != 2) || audio.sample_rate == 0 {
            return refuse(format!(
                "record {record_id}: audio frame states {} ch at {} Hz",
                audio.channels, audio.sample_rate
            ));
        }
    }
    Ok(())
}

/// The manifest must describe exactly the bytes that were ingested.
pub fn check_manifest(manifest_path: &Path, tracks: &[Track]) -> Res<()> {
    let name = manifest_path
        .file_name()
        .map(|n| n.to_string_lossy().into_owned())
        .unwrap_or_else(|| manifest_path.display().to_string());
    let text = std::fs::read_to_string(manifest_path)
        .map_err(|error| format!("{name} is not readable: {error}"))?;
    let document = json::parse(text.as_bytes())
        .map_err(|error| format!("{name} is not JSON: {}", error.name()))?;
    let entries = match ju::get(&document, "assets") {
        Some(Value::Array(items)) => items,
        _ => return refuse(format!("{name} has no 'assets' array")),
    };
    let mut described: Vec<(String, &Value)> = Vec::new();
    for (index, entry) in entries.iter().enumerate() {
        let Some(digest) = ju::get_str(entry, "sha256") else {
            return refuse(format!("{name}: assets[{index}] has no sha256 string"));
        };
        // Python dict comprehension: a repeated digest keeps the last entry.
        described.retain(|(existing, _)| *existing != digest);
        described.push((digest, entry));
    }
    let mut ingested: Vec<(String, &Track)> = Vec::new();
    for track in tracks {
        if !ingested.iter().any(|(digest, _)| *digest == track.digest) {
            ingested.push((track.digest.clone(), track));
        }
    }
    let mut missing: Vec<String> = ingested
        .iter()
        .filter(|(digest, _)| !described.iter().any(|(d, _)| d == digest))
        .map(|(digest, _)| digest.clone())
        .collect();
    let mut extra: Vec<String> = described
        .iter()
        .filter(|(digest, _)| !ingested.iter().any(|(d, _)| d == digest))
        .map(|(digest, _)| digest.clone())
        .collect();
    if !missing.is_empty() || !extra.is_empty() {
        missing.sort();
        extra.sort();
        return refuse(format!(
            "{name} disagrees with the audio tree: missing {}, extra {}",
            py_list(&missing),
            py_list(&extra)
        ));
    }
    for (digest, track) in &ingested {
        let entry = described
            .iter()
            .find(|(d, _)| d == digest)
            .map(|(_, entry)| *entry)
            .ok_or_else(|| format!("{name}: assets entry for {digest} vanished"))?;
        let Some(id) = ju::get(entry, "id").and_then(ju::as_int_literal) else {
            return refuse(format!(
                "{}: manifest entry for {} has no integer id",
                name,
                &digest[..12]
            ));
        };
        if id != track.asset_id() as i64 {
            return refuse(format!(
                "{}: manifest id {id} != {}",
                &digest[..12],
                track.asset_id()
            ));
        }
        let key = ju::get(entry, "key").and_then(|value| match value {
            Value::String(text) => Some(text.as_str()),
            _ => None,
        });
        pack::validate_asset_key(key, digest, Some(track.codec))?;
    }
    Ok(())
}

// ---- publishing ------------------------------------------------------------

fn size_str(path: &Path) -> String {
    let size = std::fs::metadata(path).map(|m| m.len()).unwrap_or(0);
    format!("{size} B")
}

fn size_dir(path: &Path) -> String {
    let mut total: u64 = 0;
    if let Ok(entries) = std::fs::read_dir(path) {
        for entry in entries.flatten() {
            if let Ok(meta) = entry.metadata() {
                if meta.is_file() {
                    total += meta.len();
                }
            }
        }
    }
    format!("{total} B")
}

/// Move the finished artefacts into `--out`; nothing partial can survive.
fn publish(staging: &Path, out: &Path, image: Option<&str>, keep: bool) -> Res<()> {
    let target_audio = out.join("audio");
    if target_audio.exists() {
        std::fs::remove_dir_all(&target_audio)
            .map_err(|error| format!("cannot clear {}: {error}", target_audio.display()))?;
    }
    std::fs::rename(staging.join("audio"), &target_audio)
        .map_err(|error| format!("cannot move audio into {}: {error}", target_audio.display()))?;
    for name in ["catalog.pica", "catalog.assets.json"] {
        let from = staging.join(name);
        let to = out.join(name);
        std::fs::rename(&from, &to)
            .map_err(|error| format!("cannot move {} to {}: {error}", from.display(), to.display()))?;
    }
    if let Some(image) = image {
        let from = staging.join(image);
        if from.is_file() {
            std::fs::rename(&from, out.join(image)).map_err(|error| {
                format!("cannot move {} to {}: {error}", from.display(), out.join(image).display())
            })?;
        }
    }
    if keep {
        for name in ["master.jsonl"] {
            let from = staging.join(name);
            if from.is_file() {
                std::fs::rename(&from, out.join(name)).map_err(|error| {
                    format!("cannot move {} to {}: {error}", from.display(), out.join(name).display())
                })?;
            }
        }
    }
    std::fs::remove_dir_all(staging).map_err(|error| {
        format!("cannot remove staging {}: {error}", staging.display())
    })?;
    Ok(())
}

// ---- the command -----------------------------------------------------------

#[derive(Clone, Debug)]
pub struct IngestArgs {
    pub music: PathBuf,
    pub out: PathBuf,
    pub pica: PathBuf,
    pub transcode: bool,
    pub budget: Option<u64>,
    pub no_image: bool,
    pub image: String,
    pub bytes: u64,
    pub keep_master: bool,
    pub quiet: bool,
}

pub fn default_pica(repo_root: &Path) -> PathBuf {
    repo_root
        .join("third_party")
        .join("kin-audio")
        .join("pica")
}

const USAGE: &str = "\
usage: catalog-ingest --music DIR --out DIR [--pica DIR] [--transcode]
                      [--budget N] [--no-image] [--image NAME] [--bytes N]
                      [--keep-master] [--quiet]

Ingest a directory of audio into the three inputs provisioning needs: a pica
v3 pack, catalog.assets.json and audio/<sha256>.<ext>.

Example:
  catalog-ingest --music ~/Music --out build/catalog

Then, without --no-image, it writes the littlefs image with kin-provision.
";

pub fn parse_args(argv: &[String], repo_root: &Path) -> Result<IngestArgs, String> {
    let mut music: Option<PathBuf> = None;
    let mut out: Option<PathBuf> = None;
    let mut args = IngestArgs {
        music: PathBuf::new(),
        out: PathBuf::new(),
        pica: default_pica(repo_root),
        transcode: false,
        budget: None,
        no_image: false,
        image: "catalog.img".to_string(),
        bytes: 0,
        keep_master: false,
        quiet: false,
    };
    let mut index = 0usize;
    while index < argv.len() {
        let arg = argv[index].clone();
        let (name, inline) = match arg.split_once('=') {
            Some((name, value)) if name.starts_with("--") => {
                (name.to_string(), Some(value.to_string()))
            }
            _ => (arg.clone(), None),
        };
        let value_for =
            |inline: &Option<String>, argv: &[String], index: &mut usize| -> Result<String, String> {
                match inline {
                    Some(text) => Ok(text.clone()),
                    None => {
                        *index += 1;
                        argv.get(*index)
                            .cloned()
                            .ok_or_else(|| format!("argument {arg}: expected one argument"))
                    }
                }
            };
        macro_rules! value_for {
            () => {
                value_for(&inline, argv, &mut index)?
            };
        }
        match name.as_str() {
            "-h" | "--help" => return Err("HELP".to_string()),
            "--music" => music = Some(PathBuf::from(value_for!())),
            "--out" => out = Some(PathBuf::from(value_for!())),
            "--pica" => args.pica = PathBuf::from(value_for!()),
            "--transcode" => args.transcode = true,
            "--budget" => {
                let parsed = value_for!()
                    .parse::<i64>()
                    .map_err(|_| format!("argument --budget: invalid int value"))?;
                args.budget = if parsed > 0 { Some(parsed as u64) } else { None };
            }
            "--no-image" => args.no_image = true,
            "--image" => args.image = value_for!(),
            "--bytes" => {
                args.bytes = value_for!()
                    .parse::<u64>()
                    .map_err(|_| format!("argument --bytes: invalid int value"))?;
            }
            "--keep-master" => args.keep_master = true,
            "--quiet" => args.quiet = true,
            other => return Err(format!("unrecognized arguments: {other}")),
        }
        index += 1;
    }
    let mut missing: Vec<&str> = Vec::new();
    if music.is_none() {
        missing.push("--music");
    }
    if out.is_none() {
        missing.push("--out");
    }
    if !missing.is_empty() {
        return Err(format!(
            "the following arguments are required: {}",
            missing.join(", ")
        ));
    }
    args.music = music.unwrap_or_default();
    args.out = out.unwrap_or_default();
    Ok(args)
}

fn make_staging_dir(out: &Path) -> Res<PathBuf> {
    let pid = std::process::id();
    for attempt in 0..1000u32 {
        let nanos = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_nanos())
            .unwrap_or(0);
        let candidate = out.join(format!(".ingest-{pid}-{nanos}-{attempt}"));
        match std::fs::create_dir(&candidate) {
            Ok(()) => return Ok(candidate),
            Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(error) => {
                return refuse(format!(
                    "cannot create a staging directory in {}: {error}",
                    out.display()
                ))
            }
        }
    }
    refuse(format!(
        "cannot create a staging directory in {}",
        out.display()
    ))
}

/// The body of the run: everything up to the image, all in `staging`.
fn ingest_into(
    args: &IngestArgs,
    repo_root: &Path,
    staging: &Path,
    log: &mut dyn FnMut(&str),
) -> Res<(usize, usize, Option<String>)> {
    let pica_root = if args.pica.is_absolute() {
        args.pica.clone()
    } else {
        std::path::absolute(&args.pica)
            .map_err(|error| format!("cannot resolve --pica {}: {error}", args.pica.display()))?
    };
    let pica_root = std::fs::canonicalize(&pica_root).unwrap_or(pica_root);
    let tools = pica::resolve(&pica_root, repo_root)?;

    log(&format!(
        "catalog_ingest: reading {}",
        args.music.display()
    ));
    let tracks = collect(&args.music, staging, args.transcode, log)?;
    let track_count = tracks.len();
    let releases = group_releases(tracks.clone(), log)?;
    let distinct: HashSet<&str> = tracks.iter().map(|t| t.digest.as_str()).collect();
    log(&format!(
        "catalog_ingest: {track_count} track(s) in {} release(s); {} distinct content \
         address(es)",
        releases.len(),
        distinct.len()
    ));

    let rows = rows_for(&releases);
    let rows_path = staging.join("rows.jsonl");
    write_rows(&rows_path, &rows)?;

    let master = staging.join("master.jsonl");
    log("catalog_ingest: picauthor import -> master.jsonl");
    tools.import_rows(&master, &rows_path)?;

    log("catalog_ingest: picauthor check");
    tools.check(&master)?;

    let pack = staging.join("catalog.pica");
    log("catalog_ingest: picauthor pack -> catalog.pica");
    let packer_out = tools.pack(&master, &pack, args.budget)?;
    for line in packer_out.lines() {
        let trimmed = line.trim();
        if trimmed.contains("audio") || trimmed.contains("total") {
            log(&format!("  {trimmed}"));
        }
    }

    let manifest = staging.join("catalog.assets.json");
    log("catalog_ingest: picauthor manifest -> catalog.assets.json");
    let artless: Vec<i64> = releases.iter().map(|release| release.id).collect();
    tools.manifest(&master, &manifest, &artless)?;

    let audio_dir = staging.join("audio");
    for track in &tracks {
        let ext = pack::audio_ext_by_codec(track.codec)
            .ok_or_else(|| format!("codec {} has no audio asset extension", track.codec))?;
        let target = audio_dir.join(format!("{}.{ext}", track.digest));
        std::fs::rename(&track.staged, &target).map_err(|error| {
            format!(
                "cannot move {} to {}: {error}",
                track.staged.display(),
                target.display()
            )
        })?;
    }

    check_pack(&pack, &tracks)?;
    check_manifest(&manifest, &tracks)?;

    let mut image_name: Option<String> = None;
    if !args.no_image {
        image_name = Some(args.image.clone());
        let image_path = staging.join(&args.image);
        log("catalog_ingest: kin_provision --mode image");
        let provision_args = KinProvisionArgs {
            pack: pack.clone(),
            manifest: manifest.clone(),
            audio: audio_dir.clone(),
            out: image_path,
            mode: "image".to_string(),
            bytes: args.bytes,
            page: provision::PAGE_BYTES,
            block: provision::BLOCK_BYTES,
            erase: provision::ERASE_BYTES,
            expect_pack_bytes: None,
            cc: "cc".to_string(),
            workdir: None,
        };
        let mut provision_log = |line: &str| log(&format!("  {}", line.trim()));
        provision::run_kin_provision(&provision_args, &mut provision_log)?;
    }
    Ok((track_count, releases.len(), image_name))
}


/// The `catalog-ingest` binary entry point. Exit codes as the retired tool:
/// 0 success, 2 refusal or argument error.
pub fn catalog_ingest_main(argv: &[String]) -> i32 {
    let repo_root = match repo::absolute_repo_root() {
        Ok(root) => root,
        Err(message) => {
            eprintln!("catalog_ingest: REFUSED: {message}");
            return 2;
        }
    };
    let args = match parse_args(argv, &repo_root) {
        Ok(args) => args,
        Err(message) if message == "HELP" => {
            print!("{USAGE}");
            return 0;
        }
        Err(message) => {
            eprintln!("catalog-ingest: error: {message}");
            eprint!("{USAGE}");
            return 2;
        }
    };
    match run_ingest(&args, &repo_root) {
        Ok(()) => 0,
        Err(message) => {
            eprintln!("catalog_ingest: REFUSED: {message}");
            2
        }
    }
}

fn run_ingest(args: &IngestArgs, repo_root: &Path) -> Res<()> {
    let out = &args.out;
    std::fs::create_dir_all(out)
        .map_err(|error| format!("cannot create {}: {error}", out.display()))?;
    let staging = make_staging_dir(out)?;
    let quiet = args.quiet;
    let mut log = move |message: &str| {
        if !quiet {
            println!("{message}");
        }
    };
    match ingest_into(args, repo_root, &staging, &mut log) {
        Ok((track_count, release_count, image_name)) => {
            publish(&staging, out, image_name.as_deref(), args.keep_master)?;
            let pack = out.join("catalog.pica");
            let manifest = out.join("catalog.assets.json");
            let audio = out.join("audio");
            let pack_digest = std::fs::read(&pack)
                .map(|bytes| provision::sha256_hex(&bytes))
                .unwrap_or_default();
            let mut summary = vec![
                format!(
                    "catalog_ingest: {track_count} track(s), {release_count} release(s)"
                ),
                format!(
                    "  pack     {} ({}, sha256 {pack_digest})",
                    pack.display(),
                    size_str(&pack)
                ),
                format!("  manifest {} ({})", manifest.display(), size_str(&manifest)),
                format!("  audio    {} ({track_count} file(s), {})", audio.display(), size_dir(&audio)),
            ];
            if let Some(image) = image_name {
                let image_path = out.join(&image);
                summary.push(format!("  image    {} ({})", image_path.display(), size_str(&image_path)));
                summary.push(
                    "  next: copy the image through the MSC path (docs/CATALOG.md §8) and \
                     mount it; the device reads /catalog.pica through src/catalog_mount.c at \
                     boot"
                        .to_string(),
                );
            }
            println!("{}", summary.join("\n"));
            Ok(())
        }
        Err(message) => {
            let _ = std::fs::remove_dir_all(&staging);
            Err(message)
        }
    }
}
