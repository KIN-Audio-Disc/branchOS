// Shared vectors across the integration-test crates; not every crate uses
// every helper.
#![allow(dead_code)]

//! Shared vectors for the host-tool tests: the pica v3 pack builder from
//! `tests/test_audio_paths.py` and synthetic MP3/ID3 generators (valid Layer
//! III frames, no decoder needed — the duration walk reads headers only).

use std::path::{Path, PathBuf};

pub const EXT_BY_CODEC: [(u16, &str); 7] = [
    (1, "mp3"),
    (2, "wav"),
    (3, "flac"),
    (4, "aac"),
    (5, "opus"),
    (6, "ogg"),
    (7, "m4a"),
];

pub const BITS_BY_CODEC: [(u16, u8); 7] = [
    (1, 16),
    (2, 16),
    (3, 24),
    (4, 16),
    (5, 16),
    (6, 16),
    (7, 24),
];

pub fn ext_for(codec: u16) -> &'static str {
    EXT_BY_CODEC
        .iter()
        .find(|(c, _)| *c == codec)
        .map(|(_, ext)| *ext)
        .expect("known codec")
}

pub fn bits_for(codec: u16) -> u8 {
    BITS_BY_CODEC
        .iter()
        .find(|(c, _)| *c == codec)
        .map(|(_, bits)| *bits)
        .expect("known codec")
}

/// The pica 3.0 AUDIO (0x000A) payload: 12 bytes, little-endian.
pub fn audio_payload(codec: u16, channels: u8, bits: u8, rate: u32, asset: u32) -> Vec<u8> {
    let mut out = Vec::with_capacity(12);
    out.extend_from_slice(&codec.to_le_bytes());
    out.push(channels);
    out.push(bits);
    out.extend_from_slice(&rate.to_le_bytes());
    out.extend_from_slice(&asset.to_le_bytes());
    out
}

/// The retired 10-byte AUDIO payload; kept only to prove it is refused.
pub fn retired_audio_payload(codec: u8, channels: u8, rate: u32, asset: u32) -> Vec<u8> {
    let mut out = Vec::with_capacity(10);
    out.push(codec);
    out.push(channels);
    out.extend_from_slice(&rate.to_le_bytes());
    out.extend_from_slice(&asset.to_le_bytes());
    out
}

pub type Frame = (u16, Vec<u8>);
pub type Record = (u32, u32, Vec<Frame>);

/// A minimal pica pack carrying the given `(id, core, frames)`.
pub fn make_pack(records: &[Record], version: u16) -> Vec<u8> {
    let mut rec_blob: Vec<u8> = Vec::new();
    for (record_id, core_asset, frames) in records {
        let mut core = [0u8; 36];
        core[0..4].copy_from_slice(&record_id.to_le_bytes());
        core[30..34].copy_from_slice(&core_asset.to_le_bytes());
        core[34..36].copy_from_slice(&(frames.len() as u16).to_le_bytes());
        rec_blob.extend_from_slice(&core);
        for (fid, payload) in frames {
            rec_blob.extend_from_slice(&fid.to_le_bytes());
            rec_blob.extend_from_slice(&(payload.len() as u16).to_le_bytes());
            rec_blob.extend_from_slice(payload);
        }
    }
    let mut header = [0u8; 48];
    header[0..4].copy_from_slice(b"PICA");
    header[4..6].copy_from_slice(&version.to_le_bytes());
    header[6..8].copy_from_slice(&48u16.to_le_bytes());
    header[8..12].copy_from_slice(&0u32.to_le_bytes());
    header[12..16].copy_from_slice(&0u32.to_le_bytes());
    header[16..20].copy_from_slice(&(records.len() as u32).to_le_bytes());
    header[20..24].copy_from_slice(&48u32.to_le_bytes());
    header[24..28].copy_from_slice(&48u32.to_le_bytes());
    header[28..32].copy_from_slice(&48u32.to_le_bytes());
    header[32..36].copy_from_slice(&52u32.to_le_bytes());
    let total = 52u32 + rec_blob.len() as u32;
    header[36..40].copy_from_slice(&total.to_le_bytes());
    header[40..44].copy_from_slice(&0u32.to_le_bytes());
    let crc = deflate::crc32(&header[..44]);
    header[44..48].copy_from_slice(&crc.to_le_bytes());
    let mut out = header.to_vec();
    out.extend_from_slice(&0u32.to_le_bytes());
    out.extend_from_slice(&rec_blob);
    out
}

pub fn make_pack_v3(records: &[Record]) -> Vec<u8> {
    make_pack(records, 3)
}

/// A synthetic ID3v2.3 tag with latin-1 text frames, no padding.
pub fn id3v23_tag(frames: &[(&str, &str)]) -> Vec<u8> {
    let mut body: Vec<u8> = Vec::new();
    for (id, text) in frames {
        let mut payload = vec![0u8]; // encoding 0 = latin-1
        payload.extend_from_slice(text.as_bytes());
        body.extend_from_slice(id.as_bytes());
        body.extend_from_slice(&(payload.len() as u32).to_be_bytes());
        body.extend_from_slice(&[0, 0]);
        body.extend_from_slice(&payload);
    }
    let size = body.len();
    let mut out = b"ID3\x03\x00\x00".to_vec();
    out.extend_from_slice(&[
        ((size >> 21) & 0x7F) as u8,
        ((size >> 14) & 0x7F) as u8,
        ((size >> 7) & 0x7F) as u8,
        (size & 0x7F) as u8,
    ]);
    out.extend_from_slice(&body);
    out
}

/// `count` MPEG1 Layer III frames, 128 kbps, 44.1 kHz, stereo, no padding.
/// 39 frames = 1.0188 s → 1 s; 77 frames = 2.011 s → 2 s.
pub fn mp3_frames(count: usize, seed: u8) -> Vec<u8> {
    let header = [0xFFu8, 0xFB, 0x90, 0x00];
    let length = 144 * 128_000 / 44_100; // 417 bytes
    let mut out = Vec::with_capacity(count * length);
    for frame in 0..count {
        out.extend_from_slice(&header);
        let mut body = vec![0u8; length - 4];
        // Vary one payload byte per frame so two tracks never share a digest.
        let slot = frame % (length - 4);
        body[slot] = (seed.wrapping_add(frame as u8)) | 1;
        out.extend_from_slice(&body);
    }
    out
}

pub fn synth_mp3(tags: &[(&str, &str)], frames: usize, seed: u8) -> Vec<u8> {
    let mut out = id3v23_tag(tags);
    out.extend_from_slice(&mp3_frames(frames, seed));
    out
}

/// A scratch directory removed on drop.
pub struct TempDir {
    pub path: PathBuf,
}

impl TempDir {
    pub fn new(prefix: &str) -> Self {
        let base = std::env::temp_dir();
        let unique = format!(
            "{prefix}.{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map(|d| d.as_nanos())
                .unwrap_or(0)
        );
        let path = base.join(unique);
        std::fs::create_dir_all(&path).expect("create temp dir");
        Self { path }
    }

    pub fn join(&self, name: &str) -> PathBuf {
        self.path.join(name)
    }

    pub fn write(&self, name: &str, bytes: &[u8]) -> PathBuf {
        let target = self.path.join(name);
        if let Some(parent) = target.parent() {
            std::fs::create_dir_all(parent).expect("create parent");
        }
        std::fs::write(&target, bytes).expect("write temp file");
        target
    }

    pub fn read(&self, name: &str) -> Vec<u8> {
        std::fs::read(self.path.join(name)).expect("read temp file")
    }

    pub fn exists(&self, name: &str) -> bool {
        self.path.join(name).exists()
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.path);
    }
}

/// The repository root from the integration-test crate's manifest dir
/// (`rust/tools` → the checkout root).
pub fn repo_root() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR"))
        .parent()
        .and_then(|p| p.parent())
        .expect("repo root")
        .to_path_buf()
}
