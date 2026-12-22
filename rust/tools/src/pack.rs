//! The pica v3 wire constants, the asset key, and the pack frame walk.
//!
//! Ported from the retired `tools/catalog_ingest.py` (pica 3.0, ADR 0007 §2):
//! one AUDIO (`0x000A`) frame of 12 payload bytes per record, non-repeatable,
//! with every field validated against the codec table and the record's core
//! `audio_asset`. The retired AUDIO2 (`0x000B`) frame and the old 10-byte
//! AUDIO payload are refused by name with no fallback; a v2 pack header is
//! refused too. Unknown other frames are skipped by their declared size.

use crate::{jsonutil::py_repr_opt, refuse, Res};

pub const PICA_MAGIC: &[u8] = b"PICA";
pub const PICA_VERSION: u16 = 3;
pub const PICA_HEADER_SIZE: usize = 48;
pub const PICA_CORE_SIZE: usize = 36;
pub const PICA_RECORD_COUNT_OFF: usize = 16;
pub const PICA_RECORDS_OFF: usize = 32;
pub const PICA_TOTAL_SIZE_OFF: usize = 36;

pub const FRAME_AUDIO: u16 = 0x000A;
pub const AUDIO_PAYLOAD_LEN: usize = 12;
/// The retired AUDIO2 frame id: pica 3.0 has only AUDIO (0x000A, 12 bytes).
pub const FRAME_AUDIO2_RETIRED: u16 = 0x000B;

pub const AUDIO_CODEC_NONE: u16 = 0;
pub const AUDIO_CODEC_MP3: u16 = 1;
pub const AUDIO_CODEC_WAV: u16 = 2;
pub const AUDIO_CODEC_FLAC: u16 = 3;
pub const AUDIO_CODEC_AAC: u16 = 4;
pub const AUDIO_CODEC_OPUS: u16 = 5;
pub const AUDIO_CODEC_VORBIS: u16 = 6;
pub const AUDIO_CODEC_ALAC: u16 = 7;

pub const ASSET_KEY_PREFIX: &str = "audio/";

/// ADR 0007 §2 ext map; vorbis uses `.ogg` and alac `.m4a`.
pub fn audio_ext_by_codec(codec: u16) -> Option<&'static str> {
    match codec {
        AUDIO_CODEC_MP3 => Some("mp3"),
        AUDIO_CODEC_WAV => Some("wav"),
        AUDIO_CODEC_FLAC => Some("flac"),
        AUDIO_CODEC_AAC => Some("aac"),
        AUDIO_CODEC_OPUS => Some("opus"),
        AUDIO_CODEC_VORBIS => Some("ogg"),
        AUDIO_CODEC_ALAC => Some("m4a"),
        _ => None,
    }
}

/// The extension set, sorted the way Python's `", ".join(sorted(...))` prints it.
pub const AUDIO_EXTENSIONS: [&str; 7] = ["aac", "flac", "m4a", "mp3", "ogg", "opus", "wav"];

pub fn is_audio_extension(ext: &str) -> bool {
    AUDIO_EXTENSIONS.contains(&ext)
}

pub fn audio_bits_by_codec(codec: u16) -> Option<&'static [u8]> {
    match codec {
        AUDIO_CODEC_MP3 => Some(&[16]),
        AUDIO_CODEC_WAV => Some(&[8, 16, 24, 32]),
        AUDIO_CODEC_FLAC => Some(&[8, 16, 24]),
        AUDIO_CODEC_AAC => Some(&[16]),
        AUDIO_CODEC_OPUS => Some(&[16]),
        AUDIO_CODEC_VORBIS => Some(&[16]),
        AUDIO_CODEC_ALAC => Some(&[16, 24, 32]),
        _ => None,
    }
}

pub fn codec_name(codec: u16) -> String {
    match codec {
        AUDIO_CODEC_NONE => "NONE".to_string(),
        AUDIO_CODEC_MP3 => "MP3".to_string(),
        AUDIO_CODEC_WAV => "WAV".to_string(),
        AUDIO_CODEC_FLAC => "FLAC".to_string(),
        AUDIO_CODEC_AAC => "AAC".to_string(),
        AUDIO_CODEC_OPUS => "OPUS".to_string(),
        AUDIO_CODEC_VORBIS => "VORBIS".to_string(),
        AUDIO_CODEC_ALAC => "ALAC".to_string(),
        other => other.to_string(),
    }
}

/// The content-addressed key `audio/<sha256>.<ext>` for a codec value.
pub fn asset_key_for(codec: u16, sha256: &str) -> Res<String> {
    match audio_ext_by_codec(codec) {
        Some(ext) => Ok(format!("{ASSET_KEY_PREFIX}{sha256}.{ext}")),
        None => refuse(format!("codec {codec} has no audio asset extension")),
    }
}

/// Accept `audio/<sha256>.<ext>`, and ext agrees with `codec` when given.
///
/// `key` is the manifest entry's `key` member as `Option<&str>`: a missing or
/// non-string key is refused with the same wording the Python used for
/// anything that is not a string.
pub fn validate_asset_key(key: Option<&str>, sha256: &str, codec: Option<u16>) -> Res<String> {
    let Some(key) = key else {
        return refuse(format!(
            "manifest key None is not 'audio/<sha256>.<ext>'"
        ));
    };
    if !key.starts_with(ASSET_KEY_PREFIX) {
        return refuse(format!(
            "manifest key {} is not 'audio/<sha256>.<ext>'",
            py_repr_opt(Some(key))
        ));
    }
    let rest = &key[ASSET_KEY_PREFIX.len()..];
    let (stem, ext) = match rest.rfind('.') {
        Some(dot) => (&rest[..dot], &rest[dot + 1..]),
        None => ("", ""),
    };
    if ext.is_empty() || stem != sha256 || !is_audio_extension(ext) {
        let allowed = AUDIO_EXTENSIONS.join(", ");
        return refuse(format!(
            "manifest key {} is not 'audio/<sha256>.<ext>' (ext one of {allowed})",
            py_repr_opt(Some(key))
        ));
    }
    if let Some(codec) = codec {
        let Some(want) = audio_ext_by_codec(codec) else {
            return refuse(format!("codec {codec} has no audio asset extension"));
        };
        if ext != want {
            return refuse(format!(
                "manifest key {} has extension .{ext} but codec {} uses .{want}",
                py_repr_opt(Some(key)),
                codec_name(codec)
            ));
        }
    }
    Ok(ext.to_string())
}

/// The AUDIO descriptor parsed from one record's single `0x000A` frame.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct AudioParams {
    pub codec: u16,
    pub channels: u8,
    pub bits_per_sample: u8,
    pub sample_rate: u32,
    pub asset: u32,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PackRecordAudio {
    pub record_id: u32,
    pub core_asset: u32,
    pub audio: Option<AudioParams>,
}

fn le_u16(data: &[u8], at: usize) -> u16 {
    u16::from_le_bytes([data[at], data[at + 1]])
}

fn le_u32(data: &[u8], at: usize) -> u32 {
    u32::from_le_bytes([data[at], data[at + 1], data[at + 2], data[at + 3]])
}

/// Parse one record's single AUDIO (0x000A) frame per pica 3.0.
///
/// The payload is 12 bytes: codec u16 LE (0 NONE, 1..7 codecs), channels u8,
/// bits_per_sample u8, sample_rate u32 LE and asset u32 LE. Codec NONE states
/// all-zero metadata; codecs 1..7 carry 1..2 channels, a codec-legal bit depth,
/// a non-zero rate and a non-zero asset equal to the record's core audio_asset.
/// Repeated frames are refused by the walker before this is called; the retired
/// AUDIO2 (0x000B) frame and the old 10-byte AUDIO payload are refused, never
/// skipped or fallen back from.
fn parse_audio_frame(
    record_id: u32,
    core_asset: u32,
    audio: Option<(usize, &[u8])>,
) -> Res<Option<AudioParams>> {
    let Some((size, payload)) = audio else {
        return Ok(None);
    };
    if size != AUDIO_PAYLOAD_LEN {
        return refuse(format!(
            "record {record_id} carries an AUDIO frame of {size} payload bytes, want \
             {AUDIO_PAYLOAD_LEN} (the legacy 10-byte AUDIO frame is retired)"
        ));
    }
    let codec = le_u16(payload, 0);
    let channels = payload[2];
    let bits = payload[3];
    let rate = le_u32(payload, 4);
    let asset = le_u32(payload, 8);
    if codec == AUDIO_CODEC_NONE {
        if channels != 0 || bits != 0 || rate != 0 || asset != 0 {
            return refuse(format!(
                "record {record_id}: AUDIO NONE must state all-zero metadata \
                 (channels={channels}, bits={bits}, sample_rate={rate}, asset={asset})"
            ));
        }
        if core_asset != 0 {
            return refuse(format!(
                "record {record_id}: AUDIO NONE asset 0 != core audio_asset {core_asset}"
            ));
        }
        return Ok(Some(AudioParams {
            codec: AUDIO_CODEC_NONE,
            channels: 0,
            bits_per_sample: 0,
            sample_rate: 0,
            asset: 0,
        }));
    }
    let Some(legal_bits) = audio_bits_by_codec(codec) else {
        return refuse(format!(
            "record {record_id}: AUDIO codec {codec} is outside 0..7"
        ));
    };
    if channels != 1 && channels != 2 {
        return refuse(format!(
            "record {record_id}: AUDIO channels {channels} is not 1 or 2"
        ));
    }
    if !legal_bits.contains(&bits) {
        let want: Vec<String> = legal_bits.iter().map(|b| b.to_string()).collect();
        return refuse(format!(
            "record {record_id}: AUDIO bits_per_sample {bits} is illegal for codec {} \
             (want {})",
            codec_name(codec),
            want.join("/")
        ));
    }
    if rate == 0 {
        return refuse(format!("record {record_id}: AUDIO sample_rate is 0"));
    }
    if asset == 0 {
        return refuse(format!(
            "record {record_id}: AUDIO asset 0 is not allowed for codec {}",
            codec_name(codec)
        ));
    }
    if asset != core_asset {
        return refuse(format!(
            "record {record_id}: AUDIO asset {asset} != core audio_asset {core_asset}"
        ));
    }
    Ok(Some(AudioParams {
        codec,
        channels,
        bits_per_sample: bits,
        sample_rate: rate,
        asset,
    }))
}

/// Walk a pica v3 pack's records and parse each record's AUDIO frame.
///
/// Mirrors the pica 3.0 reader contract: one AUDIO (0x000A) frame of 12 payload
/// bytes per record, non-repeatable, with the fields validated against
/// `AUDIO_BITS_BY_CODEC` and the record's core audio_asset. The retired AUDIO2
/// (0x000B) frame and the old 10-byte AUDIO payload are refused by name with no
/// fallback; a v2 pack header is refused too. Unknown other frames are skipped
/// by their declared size.
pub fn parse_pack_audio(image: &[u8]) -> Res<Vec<PackRecordAudio>> {
    if image.len() < PICA_HEADER_SIZE {
        return refuse(format!(
            "not a pica pack: {} bytes is shorter than the header",
            image.len()
        ));
    }
    if &image[..4] != PICA_MAGIC {
        return refuse("not a pica pack: magic is not PICA");
    }
    let version = le_u16(image, 4);
    let header_size = le_u16(image, 6);
    if version != PICA_VERSION || header_size as usize != PICA_HEADER_SIZE {
        if version == 2 {
            return refuse(format!(
                "not a pica v3 pack: v2 packs are refused (version {version}, header size \
                 {header_size})"
            ));
        }
        return refuse(format!(
            "not a pica v3 pack: version {version}, header size {header_size}"
        ));
    }
    let record_count = le_u32(image, PICA_RECORD_COUNT_OFF);
    let records_off = le_u32(image, PICA_RECORDS_OFF) as usize;
    let total_size = le_u32(image, PICA_TOTAL_SIZE_OFF) as usize;
    if total_size > image.len() || total_size < PICA_HEADER_SIZE || records_off > total_size {
        return refuse(format!(
            "pica pack header states total_size {total_size} / records_off {records_off}, \
             outside the {}-byte image",
            image.len()
        ));
    }

    let mut out = Vec::new();
    let mut at = records_off;
    for _ in 0..record_count {
        if at + PICA_CORE_SIZE > total_size {
            return refuse(format!(
                "record section ends at {}, past {total_size}",
                at + PICA_CORE_SIZE
            ));
        }
        let record_id = le_u32(image, at);
        let core_asset = le_u32(image, at + 30);
        let frame_count = le_u16(image, at + 34);
        at += PICA_CORE_SIZE;
        let mut audio: Option<(usize, &[u8])> = None;
        for _ in 0..frame_count {
            if at + 4 > total_size {
                return refuse(format!(
                    "record {record_id}: frame header runs past the pack end"
                ));
            }
            let frame_id = le_u16(image, at);
            let size = le_u16(image, at + 2) as usize;
            let payload_at = at + 4;
            if payload_at + size > total_size {
                return refuse(format!(
                    "record {record_id}: frame 0x{frame_id:04X} size {size} runs past the pack end"
                ));
            }
            let payload = &image[payload_at..payload_at + size];
            if frame_id == FRAME_AUDIO {
                if audio.is_some() {
                    return refuse(format!(
                        "record {record_id} carries more than one AUDIO frame"
                    ));
                }
                audio = Some((size, payload));
            } else if frame_id == FRAME_AUDIO2_RETIRED {
                return refuse(format!(
                    "record {record_id} carries the retired AUDIO2 (0x000B) frame; use a \
                     single AUDIO (0x000A) frame of {AUDIO_PAYLOAD_LEN} bytes"
                ));
            }
            at = payload_at + size;
        }
        out.push(PackRecordAudio {
            record_id,
            core_asset,
            audio: parse_audio_frame(record_id, core_asset, audio)?,
        });
    }
    Ok(out)
}
