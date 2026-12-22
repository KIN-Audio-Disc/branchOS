//! The assets manifest and the pinned `/audio.index`, ported from the retired
//! `tools/kin_provision.py`.
//!
//! The manifest layout is pinned in `src/asset_store.h` (magic, version, entry
//! size, crc over the entries). The id rule is pica's (docs/AUDIO.md §4):
//! `id = int(sha256[0:8], 16)`, and 0 is reserved for "no audio".

use std::path::Path;

use json::Value;

use crate::jsonutil::{as_int_literal, get, get_str, py_repr_opt};
use crate::pack::{is_audio_extension, AUDIO_EXTENSIONS, ASSET_KEY_PREFIX};
use crate::{refuse, Res};

pub const INDEX_MAGIC: &[u8] = b"KAUD";
pub const INDEX_VERSION: u16 = 1;
pub const INDEX_HEADER_SIZE: usize = 16;
pub const INDEX_ENTRY_SIZE: usize = 40;
pub const INDEX_MAX_ENTRIES: usize = 512;
pub const SHA256_BYTES: usize = 32;

/// MP3 stays the default for a keyless legacy manifest and existing fixtures.
pub const DEFAULT_ASSET_EXT: &str = "mp3";

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Asset {
    pub id: u32,
    pub size: u32,
    pub sha256: String,
    pub key: String,
}

impl Asset {
    pub fn ext(&self) -> &str {
        match self.key.rfind('.') {
            Some(dot) => &self.key[dot + 1..],
            None => "",
        }
    }

    pub fn filename(&self) -> &str {
        self.key.strip_prefix(ASSET_KEY_PREFIX).unwrap_or(&self.key)
    }
}

/// Require `audio/<sha256>.<ext>` with ext from the ADR 0007 set.
///
/// Returns the extension. The digest must be the entry's own sha256, so a
/// mislabelled key cannot make a host read one asset's bytes for another id.
pub fn validate_asset_key(key: Option<&str>, digest: &str) -> Res<String> {
    let Some(key) = key else {
        return refuse(format!("key None is not 'audio/<sha256>.<ext>'"));
    };
    if !key.starts_with(ASSET_KEY_PREFIX) {
        return refuse(format!(
            "key {} is not 'audio/<sha256>.<ext>'",
            py_repr_opt(Some(key))
        ));
    }
    let rest = &key[ASSET_KEY_PREFIX.len()..];
    let (stem, ext) = match rest.rfind('.') {
        Some(dot) => (&rest[..dot], &rest[dot + 1..]),
        None => ("", ""),
    };
    if ext.is_empty() || stem != digest || !is_audio_extension(ext) {
        let allowed = AUDIO_EXTENSIONS.join(", ");
        return refuse(format!(
            "key {} is not 'audio/<sha256>.<ext>' (ext one of {allowed})",
            py_repr_opt(Some(key))
        ));
    }
    Ok(ext.to_string())
}

fn sha256_field(entry: &Value, index: usize) -> Res<String> {
    let Some(digest) = get_str(entry, "sha256") else {
        return refuse(format!(
            "assets[{index}]: sha256 must be {} hex characters",
            2 * SHA256_BYTES
        ));
    };
    if digest.len() != 2 * SHA256_BYTES {
        return refuse(format!(
            "assets[{index}]: sha256 must be {} hex characters",
            2 * SHA256_BYTES
        ));
    }
    if !digest
        .bytes()
        .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b) || (b'A'..=b'F').contains(&b))
    {
        return refuse(format!(
            "assets[{index}]: sha256 is not hexadecimal: {}",
            py_repr_opt(Some(&digest))
        ));
    }
    if digest != digest.to_lowercase() {
        return refuse(format!(
            "assets[{index}]: sha256 must be lowercase: {}",
            py_repr_opt(Some(&digest))
        ));
    }
    Ok(digest)
}

/// Read the assets manifest, enforce the id rule, and return it sorted by id.
///
/// The device checks the same two things when it binds the manifest
/// (`kin_asset_store_bind`), so a manifest that gets past this tool and past
/// that check cannot disagree with itself.
pub fn load_manifest(path: &Path) -> Res<Vec<Asset>> {
    if !path.is_file() {
        return refuse(format!("manifest not found: {}", path.display()));
    }
    let text = std::fs::read_to_string(path)
        .map_err(|error| format!("manifest is not readable: {}: {error}", path.display()))?;
    let document = json::parse(text.as_bytes())
        .map_err(|error| format!("manifest is not JSON: {}: {}", path.display(), error.name()))?;
    let entries = match get(&document, "assets") {
        Some(Value::Array(items)) => items,
        _ => {
            return refuse(format!(
                "manifest has no 'assets' array: {}",
                path.display()
            ))
        }
    };

    let mut assets: Vec<Asset> = Vec::new();
    let mut seen_ids: Vec<u32> = Vec::new();
    let mut seen_digests: Vec<String> = Vec::new();
    for (index, entry) in entries.iter().enumerate() {
        if !matches!(entry, Value::Object(_)) {
            return refuse(format!("assets[{index}] is not an object"));
        }
        let digest = sha256_field(entry, index)?;

        let declared_id = match get(entry, "id").and_then(as_int_literal) {
            Some(value) => value,
            None => return refuse(format!("assets[{index}]: id must be an integer")),
        };
        let derived_id = u32::from_str_radix(&digest[..8], 16).unwrap_or(0) as i64;
        if declared_id != derived_id {
            return refuse(format!(
                "assets[{index}]: id {declared_id} is not the first four bytes of its sha256 \
                 ({derived_id})"
            ));
        }
        if declared_id == 0 {
            return refuse(format!("assets[{index}]: id 0 is reserved for 'no audio'"));
        }
        if declared_id < 0 || declared_id > u32::MAX as i64 {
            return refuse(format!(
                "assets[{index}]: id {declared_id} is outside the 32-bit index field"
            ));
        }

        let size = match get(entry, "bytes").and_then(as_int_literal) {
            Some(value) if value > 0 => value,
            _ => {
                return refuse(format!(
                    "assets[{index}]: bytes must be a positive integer"
                ))
            }
        };
        if size > u32::MAX as i64 {
            return refuse(format!(
                "assets[{index}]: bytes {size} is outside the 32-bit index field"
            ));
        }

        let key = match get(entry, "key") {
            None | Some(Value::Null) => format!("{ASSET_KEY_PREFIX}{digest}.{DEFAULT_ASSET_EXT}"),
            Some(Value::String(text)) => {
                validate_asset_key(Some(text), &digest)?;
                text.clone()
            }
            Some(other) => {
                return refuse(format!(
                    "key {} is not 'audio/<sha256>.<ext>'",
                    json::to_string(other)
                ))
            }
        };

        let id = declared_id as u32;
        if seen_ids.contains(&id) {
            return refuse(format!("assets[{index}]: id {id} is used twice"));
        }
        if seen_digests.contains(&digest) {
            return refuse(format!("assets[{index}]: sha256 {digest} appears twice"));
        }
        seen_ids.push(id);
        seen_digests.push(digest.clone());
        assets.push(Asset {
            id,
            size: size as u32,
            sha256: digest,
            key,
        });
    }

    if assets.is_empty() {
        return refuse(format!("manifest declares no assets: {}", path.display()));
    }
    if assets.len() > INDEX_MAX_ENTRIES {
        return refuse(format!(
            "manifest declares {} assets; the index holds {INDEX_MAX_ENTRIES}",
            assets.len()
        ));
    }
    // Ascending by id is part of the format: the device binary-searches it.
    assets.sort_by_key(|asset| asset.id);
    Ok(assets)
}

/// The `/audio.index` bytes for these assets, in the pinned layout:
/// 16-byte header (`KAUD`, version u16, entry size u16, count u32, crc u32)
/// then one 40-byte entry per asset (`id` u32, `bytes` u32, 32-byte sha256),
/// the CRC over the entries only.
pub fn build_index(assets: &[Asset]) -> Vec<u8> {
    let mut entries = Vec::with_capacity(INDEX_ENTRY_SIZE * assets.len());
    for asset in assets {
        entries.extend_from_slice(&asset.id.to_le_bytes());
        entries.extend_from_slice(&asset.size.to_le_bytes());
        let raw = hex_digest(&asset.sha256);
        entries.extend_from_slice(&raw);
    }
    let crc = deflate::crc32(&entries);
    let mut header = Vec::with_capacity(INDEX_HEADER_SIZE);
    header.extend_from_slice(INDEX_MAGIC);
    header.extend_from_slice(&INDEX_VERSION.to_le_bytes());
    header.extend_from_slice(&(INDEX_ENTRY_SIZE as u16).to_le_bytes());
    header.extend_from_slice(&(assets.len() as u32).to_le_bytes());
    header.extend_from_slice(&crc.to_le_bytes());
    debug_assert_eq!(header.len(), INDEX_HEADER_SIZE);
    debug_assert_eq!(entries.len(), INDEX_ENTRY_SIZE * assets.len());
    let mut out = header;
    out.extend_from_slice(&entries);
    out
}

/// Decode a 64-character lowercase hex digest into its 32 bytes.
pub fn hex_digest(digest: &str) -> [u8; SHA256_BYTES] {
    let mut out = [0u8; SHA256_BYTES];
    let bytes = digest.as_bytes();
    for (index, slot) in out.iter_mut().enumerate() {
        let hi = hex_value(bytes.get(index * 2).copied().unwrap_or(0));
        let lo = hex_value(bytes.get(index * 2 + 1).copied().unwrap_or(0));
        *slot = (hi << 4) | lo;
    }
    out
}

fn hex_value(byte: u8) -> u8 {
    match byte {
        b'0'..=b'9' => byte - b'0',
        b'a'..=b'f' => byte - b'a' + 10,
        b'A'..=b'F' => byte - b'A' + 10,
        _ => 0,
    }
}
