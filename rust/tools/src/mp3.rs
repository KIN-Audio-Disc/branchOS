//! ID3 tags, the MPEG frame walk and the track number.
//!
//! ID3 is the owned `lib-id3` strict ingest engine (`id3::parse_id3`), the
//! text decoding is `lib-utf` (Latin-1, UTF-16LE/BE repair, UTF-8), and the
//! MP3 duration is walked frame by frame with the ISO/IEC 11172-3 /
//! 13818-3 Layer III tables — ported byte for byte from the retired
//! `tools/catalog_ingest.py`.

use crate::{refuse, Res};

/// The tag fields the catalogue master actually carries.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Tags {
    pub title: String,
    pub artist: String,
    pub album_artist: String,
    pub album: String,
    pub track: String,
    pub disc: String,
    pub year: String,
}

impl Tags {
    /// The album artist with the artist fallback (`tags.get("album_artist") or
    /// tags["artist"]` in the Python).
    pub fn album_artist_or_artist(&self) -> &str {
        if self.album_artist.is_empty() {
            &self.artist
        } else {
            &self.album_artist
        }
    }

    fn setdefault(&mut self, key: &str, value: String) {
        let slot = match key {
            "title" => &mut self.title,
            "artist" => &mut self.artist,
            "album_artist" => &mut self.album_artist,
            "album" => &mut self.album,
            "track" => &mut self.track,
            "disc" => &mut self.disc,
            "year" => &mut self.year,
            _ => return,
        };
        if slot.is_empty() {
            *slot = value;
        }
    }

}

// ---- UTF text decoding through lib-utf -------------------------------------

fn latin1_to_string(raw: &[u8]) -> String {
    let mut out = vec![0u8; raw.len() * 2];
    match utf::latin1_to_utf8(raw, &mut out) {
        Ok(written) => {
            out.truncate(written);
            String::from_utf8(out).unwrap_or_default()
        }
        Err(_) => String::new(),
    }
}

fn utf16_repair(raw: &[u8], endian: utf::Utf16Endian) -> String {
    let even = raw.len() - (raw.len() % 2);
    let mut out = vec![0u8; even * 3 + 4];
    let written = utf::utf16_to_utf8(
        &raw[..even],
        endian,
        utf::Utf16Mode::Repair,
        &mut out,
    )
    .unwrap_or(0);
    let mut text = String::from_utf8_lossy(&out[..written]).into_owned();
    if raw.len() % 2 == 1 {
        // Python's `errors="replace"` emits one U+FFFD for a trailing odd byte.
        text.push('\u{FFFD}');
    }
    text
}

fn utf8_repair(raw: &[u8]) -> String {
    if utf::utf8_validate(raw).is_ok() {
        return String::from_utf8_lossy(raw).into_owned();
    }
    let mut out = String::new();
    let mut pos = 0usize;
    while pos < raw.len() {
        match utf::utf8_decode_step(raw, pos) {
            Ok((ch, next)) => {
                out.push(ch);
                pos = next;
            }
            Err(_) => {
                out.push('\u{FFFD}');
                pos += 1;
            }
        }
    }
    out
}

/// Python `_decode_text(enc, raw)` over the owned `lib-utf`: decode per the
/// ID3 encoding byte with `errors="replace"`, take the first NUL-separated
/// value and strip it.
pub fn decode_id3_text(encoding: u8, raw: &[u8]) -> String {
    let text = match encoding {
        0 => latin1_to_string(raw),
        1 => {
            // Python's `utf-16` codec strips a leading BOM and picks its byte
            // order; without one it assumes the native (little) endianness.
            if raw.len() >= 2 && raw[0] == 0xFF && raw[1] == 0xFE {
                utf16_repair(&raw[2..], utf::Utf16Endian::Little)
            } else if raw.len() >= 2 && raw[0] == 0xFE && raw[1] == 0xFF {
                utf16_repair(&raw[2..], utf::Utf16Endian::Big)
            } else {
                utf16_repair(raw, utf::Utf16Endian::Little)
            }
        }
        2 => utf16_repair(raw, utf::Utf16Endian::Big),
        _ => utf8_repair(raw),
    };
    let first = text.split('\0').next().unwrap_or("");
    first.trim().to_string()
}

fn v2_key(frame_id: &str) -> Option<&'static str> {
    match frame_id {
        // ID3v2.2
        "TT2" => Some("title"),
        "TP1" => Some("artist"),
        "TP2" => Some("album_artist"),
        "TAL" => Some("album"),
        "TRK" => Some("track"),
        "TPA" => Some("disc"),
        "TYE" => Some("year"),
        // ID3v2.3 / v2.4
        "TIT2" => Some("title"),
        "TPE1" => Some("artist"),
        "TPE2" => Some("album_artist"),
        "TALB" => Some("album"),
        "TRCK" => Some("track"),
        "TPOS" => Some("disc"),
        "TDRC" => Some("year"),
        "TYER" => Some("year"),
        _ => None,
    }
}

fn v1_key(frame_id: &str) -> Option<&'static str> {
    match frame_id {
        "VTI2" => Some("title"),
        "VTP1" => Some("artist"),
        "VALB" => Some("album"),
        "VTRK" => Some("track"),
        "VYER" => Some("year"),
        _ => None,
    }
}

/// `lib-id3`'s strict ingest parser over a real on-disk ID3v2 tag.
///
/// `lib-id3` strict selects its version from the header pair it calls
/// `(2, major)` (its tests and `docs/ID3_ENGINE.md`: "strict admits exactly
/// the header pairs `(2,2)`, `(2,3)`, `(2,4)`"), while the ID3v2 wire header is
/// `ID3` + major + revision (`ID3\x03\x00` = v2.3). The two bytes are
/// translated here — bytes 3/4 become `(2, major)` — so a real v2.2/v2.3/v2.4
/// tag is walked by the owned engine with its named refusals; anything whose
/// major byte is outside 2..=4 is handed to the engine untouched, so it still
/// refuses with its own code (`UNSUPPORTED_VERSION` / `BAD_HEADER`).
fn parse_id3(blob: &[u8]) -> Result<id3::Document, id3::Refusal> {
    if blob.len() >= 10 && &blob[0..3] == b"ID3" && blob[3] != 2 && (2..=4).contains(&blob[3]) {
        let mut adapted = blob.to_vec();
        let major = adapted[3];
        adapted[3] = 2;
        adapted[4] = major;
        return id3::parse_id3(&adapted);
    }
    id3::parse_id3(blob)
}

/// Read the master's tag fields from ID3v2 (and, only when the three core
/// tags are incomplete, as the fallback the retired tool used, from ID3v1).
///
/// The ID3 walk is `lib-id3`'s strict ingest parser; every refusal it raises
/// is named and carries the engine's refusal code.
pub fn read_tags(blob: &[u8], name: &str) -> Res<Tags> {
    let document = parse_id3(blob).map_err(|refusal| format!("{name}: ID3 {}", refusal))?;
    let mut tags = Tags::default();
    for frame in &document.frames {
        // v1 frames are appended after the v2 frames by `parse_id3`.
        if v1_key(&frame.id).is_some() {
            continue;
        }
        if let Some(key) = v2_key(&frame.id) {
            let text = decode_id3_text(frame.encoding, &frame.value);
            tags.setdefault(key, text);
        }
    }
    let missing_core = tags.title.is_empty() || tags.album.is_empty() || tags.artist.is_empty();
    if missing_core {
        for frame in &document.frames {
            if let Some(key) = v1_key(&frame.id) {
                let text = decode_id3_text(frame.encoding, &frame.value);
                tags.setdefault(key, text);
            }
        }
    }
    Ok(tags)
}

// ---- MPEG frame walk -------------------------------------------------------

/// The Layer III bitrate table, kbit/s. Index 0 is "free", 15 is bad.
const BITRATES_MPEG1: [u32; 16] = [
    0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0,
];
const BITRATES_MPEG2: [u32; 16] = [
    0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0,
];

fn sample_rate(version_id: u32, rate_index: u32) -> Option<u32> {
    let table: &[u32; 3] = match version_id {
        3 => &[44100, 48000, 32000],
        2 => &[22050, 24000, 16000],
        0 => &[11025, 12000, 8000],
        _ => return None,
    };
    table.get(rate_index as usize).copied()
}

fn syncsafe(data: &[u8]) -> usize {
    let mut value = 0usize;
    for &byte in data {
        value = (value << 7) | ((byte & 0x7F) as usize);
    }
    value
}

/// `(start, end)` of the MPEG stream inside the file, past the tags.
pub fn audio_bounds(blob: &[u8]) -> (usize, usize) {
    let mut start = 0usize;
    if blob.len() >= 10 && &blob[..3] == b"ID3" {
        let size = syncsafe(&blob[6..10]);
        start = 10 + size;
        if blob[5] & 0x10 != 0 {
            start += 10; // footer present
        }
    }
    let mut end = blob.len();
    if end >= 128 && end - 128 > start && &blob[end - 128..end - 125] == b"TAG" {
        end -= 128;
    }
    if end >= 32 && end - 32 > start && &blob[end - 32..end - 24] == b"APETAGEX" {
        end -= 32;
    }
    (start, end)
}

/// `(duration_seconds, sample_rate, channels)` from the frame headers alone.
///
/// Walks every frame instead of trusting a header's claim: a truncated file
/// states a duration it does not have, and a duration that does not match the
/// bytes is worse than a refusal. The Xing/Info frame carries no audio, so it
/// is skipped rather than counted as 26 ms of silence nobody hears.
pub fn mpeg_duration(blob: &[u8], name: &str) -> Res<(f64, u32, u32)> {
    let (start, end) = audio_bounds(blob);
    let mut at = start;
    // Find the first sync after the tags (some encoders leave padding).
    while at + 4 <= end {
        if blob[at] == 0xFF && (blob[at + 1] & 0xE0) == 0xE0 {
            break;
        }
        at += 1;
    }
    if at + 4 > end {
        return refuse(format!(
            "{name}: no MPEG frame header after the ID3 tag; not an MP3"
        ));
    }
    let first = at;
    let mut samples: u64 = 0;
    let mut rate: u32 = 0;
    let mut channels: u32 = 0;
    let mut frames: u64 = 0;
    while at + 4 <= end {
        let header = u32::from_be_bytes([blob[at], blob[at + 1], blob[at + 2], blob[at + 3]]);
        if (header >> 21) & 0x7FF != 0x7FF {
            return refuse(format!(
                "{name}: lost frame sync at byte {at} of {end} ({frames} frame(s) read); the \
                 file is truncated or not MPEG audio"
            ));
        }
        let version_id = (header >> 19) & 0x3;
        let layer = (header >> 17) & 0x3;
        let bitrate_index = (header >> 12) & 0xF;
        let rate_index = (header >> 10) & 0x3;
        let padding = (header >> 9) & 0x1;
        let mode = (header >> 6) & 0x3;
        if version_id == 1 || layer != 1 {
            return refuse(format!(
                "{name}: frame at byte {at} is not MPEG Layer III (version bits \
                 {version_id}, layer bits {layer}); the device decodes Layer III only, so \
                 this is not an MP3 it can play"
            ));
        }
        if bitrate_index == 0 || bitrate_index == 15 || rate_index == 3 {
            return refuse(format!(
                "{name}: frame at byte {at} states no usable bitrate/rate"
            ));
        }
        let mpeg1 = version_id == 3;
        let bitrate = if mpeg1 {
            BITRATES_MPEG1[bitrate_index as usize] * 1000
        } else {
            BITRATES_MPEG2[bitrate_index as usize] * 1000
        };
        let Some(sample_rate) = sample_rate(version_id, rate_index) else {
            return refuse(format!(
                "{name}: frame at byte {at} states no usable bitrate/rate"
            ));
        };
        if rate == 0 {
            rate = sample_rate;
        } else if sample_rate != rate {
            return refuse(format!(
                "{name}: sample rate changes mid-file ({rate} -> {sample_rate} Hz); a \
                 catalogue row states one rate per recording"
            ));
        }
        if at == first {
            channels = if mode == 3 { 1 } else { 2 };
        }
        let frame_samples: u64 = if mpeg1 { 1152 } else { 576 };
        let length = (if mpeg1 { 144u32 } else { 72u32 }) * bitrate / sample_rate + padding;
        if length < 4 {
            return refuse(format!(
                "{name}: frame at byte {at} computes a {length}-byte length"
            ));
        }
        // The first frame of a VBR stream is often a Xing/Info header: same
        // size, no audio. Skip its samples, keep its length.
        let payload_end = (at + 40).min(blob.len());
        let payload = &blob[(at + 4).min(payload_end)..payload_end];
        let is_header_frame = at == first
            && (contains_bytes(payload, b"Xing") || contains_bytes(payload, b"Info"));
        if !is_header_frame {
            samples += frame_samples;
        }
        at += length as usize;
        frames += 1;
    }
    if frames == 0 {
        return refuse(format!("{name}: no MPEG frames"));
    }
    if samples == 0 {
        return refuse(format!(
            "{name}: only a Xing/Info header frame, no audio frames"
        ));
    }
    // The walk must account for the whole stream. A truncated file states a
    // duration it does not hold (the last frame header claims bytes past EOF),
    // and trailing bytes no frame header explains mean the stream is not what
    // the headers say.
    if at != end {
        let where_ = if at > end {
            "past the end of the file"
        } else {
            "left over"
        };
        let delta = (end as i64 - at as i64).abs();
        return refuse(format!(
            "{name}: the frame walk finished at byte {at} of {end} ({delta} byte(s) \
             {where_}); the file is truncated or carries trailing data no frame header \
             explains, so its duration cannot be derived. Re-encode it: ffmpeg -i IN -c:a \
             libmp3lame -b:a 128k -ar 44100 -ac 2 OUT.mp3"
        ));
    }
    Ok((samples as f64 / rate as f64, rate, channels))
}

fn contains_bytes(haystack: &[u8], needle: &[u8]) -> bool {
    if needle.is_empty() {
        return true;
    }
    haystack
        .windows(needle.len())
        .any(|window| window == needle)
}

/// TRCK is `n` or `n/total`; the filename prefix is a last resort.
pub fn parse_track_number(raw: &str, name: &str) -> i64 {
    let text = raw.split('/').next().unwrap_or("").trim();
    if is_ascii_digits(text) && text.parse::<i64>().unwrap_or(0) > 0 {
        return text.parse::<i64>().unwrap_or(0);
    }
    let digits: String = name.chars().take_while(|c| c.is_ascii_digit()).collect();
    if !digits.is_empty() && digits.parse::<i64>().unwrap_or(0) > 0 {
        return digits.parse::<i64>().unwrap_or(0);
    }
    0
}

pub fn track_number_source(tags: &Tags, name: &str) -> String {
    let text = tags.track.split('/').next().unwrap_or("").trim();
    if is_ascii_digits(text) && text.parse::<i64>().unwrap_or(0) > 0 {
        return "TRCK tag".to_string();
    }
    if name.chars().next().map(|c| c.is_ascii_digit()).unwrap_or(false) {
        return "filename prefix".to_string();
    }
    "file order".to_string()
}

fn is_ascii_digits(text: &str) -> bool {
    !text.is_empty() && text.bytes().all(|b| b.is_ascii_digit())
}
