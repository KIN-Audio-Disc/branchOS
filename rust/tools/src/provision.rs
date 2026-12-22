//! `kin-provision`: the littlefs image / directory tree writer, ported from
//! the retired `tools/kin_provision.py`.
//!
//! What it writes (`--mode image` or `--mode tree`):
//!
//! - `/catalog.pica`  the pack verbatim, written ONCE by the firmware's own
//!   writer (`kin_lfs_catalog_write`, which refuses a second write);
//! - `/audio.index`   the manifest in the pinned 40-byte-per-entry format;
//! - `audio/<sha256>.<ext>` the bytes, named by the full digest plus the
//!   codec's extension (ADR 0007 §2).
//!
//! The image is not re-implemented here: the generated C helper is compiled
//! against THIS repository's `third_party/littlefs` and `src/storage_lfs.c`
//! and driven twice (write, then dump and byte-compare). Nothing is verified
//! by trust; `--mode tree` re-reads and re-hashes every file it wrote.

use std::path::{Path, PathBuf};
use std::process::Command;

use crate::manifest::{build_index, Asset};
use crate::pack::{PICA_HEADER_SIZE, PICA_MAGIC, PICA_VERSION};
use crate::repo;
use crate::{refuse, Res};

#[path = "provision_helper.rs"]
mod helper;

/// Geometry defaults mirror the board: `src/storage_emmc.h` states a 512-byte
/// medium block and a 4096-byte littlefs block; an image written with
/// different numbers is an image the firmware refuses to mount.
pub const PAGE_BYTES: u32 = 512;
pub const BLOCK_BYTES: u32 = 4096;
pub const ERASE_BYTES: u32 = 4096;
pub const COPY_CHUNK: usize = 1 << 16;

// ---- the pack --------------------------------------------------------------

/// Read the pack and refuse anything that is not a pica v3 image.
///
/// The header CRC is checked because a pack with a corrupt header is a pack
/// the device refuses at `kin_catalog_mount` — better to find that here, where
/// the message can say which check failed.
pub fn read_pack(path: &Path, expect_bytes: Option<u64>) -> Res<Vec<u8>> {
    if !path.is_file() {
        return refuse(format!("pack not found: {}", path.display()));
    }
    let data = std::fs::read(path)
        .map_err(|error| format!("pack is not readable: {}: {error}", path.display()))?;
    if data.len() < PICA_HEADER_SIZE {
        return refuse(format!(
            "pack is shorter than a pica header ({} B): {}",
            data.len(),
            path.display()
        ));
    }
    if &data[..4] != PICA_MAGIC {
        return refuse(format!(
            "pack does not start with b'PICA': {}",
            path.display()
        ));
    }
    let version = u16::from_le_bytes([data[4], data[5]]);
    let header_size = u16::from_le_bytes([data[6], data[7]]);
    if version != PICA_VERSION {
        return refuse(format!(
            "pack is pica v{version}; this tool reads v{PICA_VERSION} only"
        ));
    }
    if header_size as usize != PICA_HEADER_SIZE {
        return refuse(format!(
            "pack header_size is {header_size}; expected {PICA_HEADER_SIZE}"
        ));
    }
    let total_size = u32::from_le_bytes([data[36], data[37], data[38], data[39]]);
    if total_size as usize != data.len() {
        return refuse(format!(
            "pack declares {total_size} B but is {} B",
            data.len()
        ));
    }
    let declared_crc = u32::from_le_bytes([data[44], data[45], data[46], data[47]]);
    let actual_crc = deflate::crc32(&data[..44]);
    if declared_crc != actual_crc {
        return refuse(format!(
            "pack header CRC is 0x{declared_crc:08X}, computed 0x{actual_crc:08X}"
        ));
    }
    if let Some(expect) = expect_bytes {
        if data.len() as u64 != expect {
            return refuse(format!(
                "pack is {} B; --expect-pack-bytes said {expect} B",
                data.len()
            ));
        }
    }
    Ok(data)
}

// ---- the assets on disk ----------------------------------------------------

/// Map each digest to its file, refusing anything the manifest does not
/// describe.
///
/// This is the check the device cannot make: it has no sha256 and no patience
/// for 62 MB. What the device does check is presence and length against the
/// same manifest (`kin_asset_lookup`), so the two halves together mean "the id
/// names bytes that were verified where verifying was affordable".
pub fn collect_audio(
    manifest_path: &Path,
    assets: &[Asset],
    audio_dir: &Path,
) -> Res<Vec<(String, PathBuf)>> {
    if !audio_dir.is_dir() {
        return refuse(format!(
            "audio directory not found: {}",
            audio_dir.display()
        ));
    }
    let manifest_name = manifest_path
        .file_name()
        .map(|n| n.to_string_lossy().into_owned())
        .unwrap_or_else(|| manifest_path.display().to_string());
    let mut sources: Vec<(String, PathBuf)> = Vec::new();
    for asset in assets {
        let candidate = audio_dir.join(asset.filename());
        if !candidate.is_file() {
            return refuse(format!(
                "asset {} ({}) is missing from {}: expected {}",
                asset.id,
                asset.key,
                audio_dir.display(),
                asset.filename()
            ));
        }
        let size = std::fs::metadata(&candidate)
            .map_err(|error| format!("{}: {error}", candidate.display()))?
            .len();
        if size != asset.size as u64 {
            return refuse(format!(
                "asset {} is {size} B on disk but the manifest ({manifest_name}) declares {} B",
                asset.id, asset.size
            ));
        }
        let bytes = std::fs::read(&candidate)
            .map_err(|error| format!("{}: {error}", candidate.display()))?;
        let actual = sha256_hex(&bytes);
        if actual != asset.sha256 {
            return refuse(format!(
                "asset {} hashes to {actual} on disk but the manifest declares {}: the file \
                 is not the bytes that were encoded",
                asset.id, asset.sha256
            ));
        }
        sources.push((asset.sha256.clone(), candidate));
    }
    Ok(sources)
}

pub fn sha256_hex(data: &[u8]) -> String {
    hex_lower(&sha256::digest(data))
}

pub fn hex_lower(bytes: &[u8]) -> String {
    let mut out = String::with_capacity(bytes.len() * 2);
    for byte in bytes {
        out.push_str(&format!("{byte:02x}"));
    }
    out
}

fn source_for<'a>(sources: &'a [(String, PathBuf)], digest: &str) -> Res<&'a PathBuf> {
    sources
        .iter()
        .find(|(sha, _)| sha == digest)
        .map(|(_, path)| path)
        .ok_or_else(|| format!("no source collected for sha256 {digest}"))
}

// ---- the output trees ------------------------------------------------------

/// Lay the three things out as a directory tree (the MSC-style copy).
pub fn write_tree(
    out_dir: &Path,
    pack: &[u8],
    index: &[u8],
    assets: &[Asset],
    sources: &[(String, PathBuf)],
) -> Res<()> {
    let audio_out = out_dir.join("audio");
    std::fs::create_dir_all(&audio_out)
        .map_err(|error| format!("cannot create {}: {error}", audio_out.display()))?;
    std::fs::write(out_dir.join("catalog.pica"), pack)
        .map_err(|error| format!("cannot write catalog.pica: {error}"))?;
    std::fs::write(out_dir.join("audio.index"), index)
        .map_err(|error| format!("cannot write audio.index: {error}"))?;
    for asset in assets {
        let source = source_for(sources, &asset.sha256)?;
        std::fs::copy(source, audio_out.join(asset.filename())).map_err(|error| {
            format!("cannot copy {}: {error}", audio_out.join(asset.filename()).display())
        })?;
    }
    Ok(())
}

/// Re-read every file that was written and prove it is what was asked for.
pub fn verify_tree(out_dir: &Path, pack: &[u8], index: &[u8], assets: &[Asset]) -> Res<u64> {
    let mut total: u64 = 0;
    let catalog = out_dir.join("catalog.pica");
    if !catalog.is_file() || std::fs::read(&catalog).map_err(|e| e.to_string())? != pack {
        return refuse(format!(
            "read-back: {} does not reproduce the pack",
            catalog.display()
        ));
    }
    let index_path = out_dir.join("audio.index");
    if !index_path.is_file() || std::fs::read(&index_path).map_err(|e| e.to_string())? != index {
        return refuse(format!(
            "read-back: {} does not reproduce the manifest",
            index_path.display()
        ));
    }
    for asset in assets {
        let path = out_dir.join(&asset.key);
        if !path.is_file() {
            return refuse(format!("read-back: {} is missing", path.display()));
        }
        let bytes = std::fs::read(&path).map_err(|error| format!("{}: {error}", path.display()))?;
        let digest = sha256_hex(&bytes);
        if bytes.len() as u64 != asset.size as u64 || digest != asset.sha256 {
            return refuse(format!(
                "read-back: {} is {} B / {digest}, expected {} B / {}",
                asset.filename(),
                bytes.len(),
                asset.size,
                asset.sha256
            ));
        }
        total += bytes.len() as u64;
    }
    Ok(total)
}

// ---- the littlefs image ----------------------------------------------------

/// A size for the image: what goes in, plus metadata, rounded up to a block.
pub fn image_capacity(content_bytes: u64, files: u64, block_bytes: u32) -> u64 {
    let block = block_bytes as u64;
    let slack = std::cmp::max(1u64 << 20, (files + 8) * block * 2);
    let total = content_bytes + slack;
    ((total + block - 1) / block) * block
}

/// Generate and compile the writer/reader helper for this littlefs geometry.
pub fn compile_helper(work_dir: &Path, page_bytes: u32, cc: &str) -> Res<PathBuf> {
    let repo = repo::absolute_repo_root()?;
    let littlefs = repo.join("third_party").join("littlefs");
    let source = work_dir.join("kin_provision_helper.c");
    let binary = work_dir.join("kin_provision_helper");
    std::fs::write(&source, helper::HELPER_SOURCE)
        .map_err(|error| format!("cannot write {}: {error}", source.display()))?;
    if !littlefs.join("lfs.c").is_file() {
        return refuse(format!(
            "vendored littlefs is missing: {}",
            littlefs.display()
        ));
    }
    let output = Command::new(cc)
        .arg("-O2")
        .arg("-std=c11")
        .arg("-o")
        .arg(&binary)
        .arg(&source)
        .arg(repo.join("src").join("storage_lfs.c"))
        .arg(littlefs.join("lfs.c"))
        .arg(littlefs.join("lfs_util.c"))
        .arg("-I")
        .arg(repo.join("src"))
        .arg("-I")
        .arg(&littlefs)
        .arg("-DLFS_NO_MALLOC=1")
        .arg(format!("-DKIN_LFS_MAX_PAGE_SIZE={page_bytes}"))
        .output()
        .map_err(|error| format!("cannot run the C compiler {cc:?}: {error}"))?;
    if !output.status.success() {
        let stderr = String::from_utf8_lossy(&output.stderr);
        return refuse(format!(
            "cannot build the host writer (the image is written by the firmware's own \
             storage layer, so a C compiler is required):\n{}",
            stderr.trim()
        ));
    }
    Ok(binary)
}

/// Write the image with the compiled helper, then read every file back out.
#[allow(clippy::too_many_arguments)]
pub fn write_image(
    image: &Path,
    work_dir: &Path,
    staging: &Path,
    assets: &[Asset],
    capacity: u64,
    page_bytes: u32,
    block_bytes: u32,
    erase_bytes: u32,
    cc: &str,
) -> Res<u64> {
    let mut order: Vec<String> = vec!["/catalog.pica".into(), "/audio.index".into()];
    for asset in assets {
        order.push(asset.key.clone());
    }
    let list_path = work_dir.join("image.list");
    let mut list = String::new();
    for lfs_path in &order {
        list.push_str(lfs_path);
        list.push('\t');
        list.push_str(&staging_source(staging, lfs_path));
        list.push('\n');
    }
    std::fs::write(&list_path, list)
        .map_err(|error| format!("cannot write {}: {error}", list_path.display()))?;
    let helper = compile_helper(work_dir, page_bytes, cc)?;
    if image.exists() {
        let _ = std::fs::remove_file(image);
    }

    let run = |mode: &str, out_dir: Option<&Path>| -> Res<std::process::Output> {
        let mut command = Command::new(&helper);
        command
            .arg(mode)
            .arg(image)
            .arg(page_bytes.to_string())
            .arg(block_bytes.to_string())
            .arg(erase_bytes.to_string())
            .arg(capacity.to_string())
            .arg(&list_path);
        if let Some(dir) = out_dir {
            command.arg(dir);
        }
        command
            .output()
            .map_err(|error| format!("cannot run the host writer: {error}"))
    };

    let written = run("write", None)?;
    if !written.status.success() {
        let stderr = String::from_utf8_lossy(&written.stderr).trim().to_string();
        if stderr.contains("too small") || stderr.contains("short write") {
            return refuse(format!(
                "the image is too small for {} files; raise --bytes above {capacity} B\n\
                 the writer said: {stderr}",
                order.len()
            ));
        }
        return refuse(format!("the image writer failed:\n{stderr}"));
    }

    let dump_dir = work_dir.join("readback");
    if dump_dir.exists() {
        std::fs::remove_dir_all(&dump_dir)
            .map_err(|error| format!("cannot clear {}: {error}", dump_dir.display()))?;
    }
    std::fs::create_dir_all(&dump_dir)
        .map_err(|error| format!("cannot create {}: {error}", dump_dir.display()))?;
    let read_back = run("dump", Some(&dump_dir))?;
    if !read_back.status.success() {
        let stderr = String::from_utf8_lossy(&read_back.stderr).trim().to_string();
        return refuse(format!("the image could not be read back:\n{stderr}"));
    }

    let mut total: u64 = 0;
    for lfs_path in &order {
        let dumped = dump_dir.join(dump_name(lfs_path));
        let source = PathBuf::from(staging_source(staging, lfs_path));
        if !dumped.is_file() {
            return refuse(format!("read-back: the image did not return {lfs_path}"));
        }
        let expected = std::fs::read(&source)
            .map_err(|error| format!("{}: {error}", source.display()))?;
        let actual = std::fs::read(&dumped)
            .map_err(|error| format!("{}: {error}", dumped.display()))?;
        if actual != expected {
            return refuse(format!(
                "read-back: {lfs_path} is {} B in the image but {} B were written; the two \
                 do not match byte for byte",
                actual.len(),
                expected.len()
            ));
        }
        total += actual.len() as u64;
    }
    Ok(total)
}

fn dump_name(lfs_path: &str) -> String {
    lfs_path.trim_start_matches('/').replace('/', "-")
}

fn staging_source(staging: &Path, lfs_path: &str) -> String {
    if lfs_path == "/catalog.pica" {
        return staging.join("catalog.pica").display().to_string();
    }
    if lfs_path == "/audio.index" {
        return staging.join("audio.index").display().to_string();
    }
    staging
        .join(lfs_path.trim_start_matches('/'))
        .display()
        .to_string()
}

// ---- the command -----------------------------------------------------------

#[derive(Clone, Debug)]
pub struct KinProvisionArgs {
    pub pack: PathBuf,
    pub manifest: PathBuf,
    pub audio: PathBuf,
    pub out: PathBuf,
    pub mode: String,
    pub bytes: u64,
    pub page: u32,
    pub block: u32,
    pub erase: u32,
    pub expect_pack_bytes: Option<u64>,
    pub cc: String,
    pub workdir: Option<PathBuf>,
}

const USAGE: &str = "\
usage: kin-provision --pack PACK --manifest MANIFEST --audio DIR --out PATH
                     [--mode image|tree] [--bytes N] [--page N] [--block N]
                     [--erase N] [--expect-pack-bytes N] [--cc CC] [--workdir DIR]
";

pub fn parse_args(argv: &[String]) -> Result<KinProvisionArgs, String> {
    let mut args = KinProvisionArgs {
        pack: PathBuf::new(),
        manifest: PathBuf::new(),
        audio: PathBuf::new(),
        out: PathBuf::new(),
        mode: "image".to_string(),
        bytes: 0,
        page: PAGE_BYTES,
        block: BLOCK_BYTES,
        erase: ERASE_BYTES,
        expect_pack_bytes: None,
        cc: "cc".to_string(),
        workdir: None,
    };
    let mut have_pack = false;
    let mut have_manifest = false;
    let mut have_audio = false;
    let mut have_out = false;
    let mut index = 0usize;
    while index < argv.len() {
        let arg = argv[index].clone();
        let (name, inline) = match arg.split_once('=') {
            Some((name, value)) if name.starts_with("--") => {
                (name.to_string(), Some(value.to_string()))
            }
            _ => (arg.clone(), None),
        };
        let value_for = |inline: &Option<String>, argv: &[String], index: &mut usize| -> Result<String, String> {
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
            "--pack" => {
                args.pack = PathBuf::from(value_for!());
                have_pack = true;
            }
            "--manifest" => {
                args.manifest = PathBuf::from(value_for!());
                have_manifest = true;
            }
            "--audio" => {
                args.audio = PathBuf::from(value_for!());
                have_audio = true;
            }
            "--out" => {
                args.out = PathBuf::from(value_for!());
                have_out = true;
            }
            "--mode" => {
                let mode = value_for!();
                if mode != "image" && mode != "tree" {
                    return Err(format!(
                        "argument --mode: invalid choice: {mode:?} (choose from 'image', 'tree')"
                    ));
                }
                args.mode = mode;
            }
            "--bytes" => {
                args.bytes = value_for!()
                    .parse::<u64>()
                    .map_err(|_| format!("argument --bytes: invalid int value"))?;
            }
            "--page" => {
                args.page = value_for!()
                    .parse::<u32>()
                    .map_err(|_| format!("argument --page: invalid int value"))?;
            }
            "--block" => {
                args.block = value_for!()
                    .parse::<u32>()
                    .map_err(|_| format!("argument --block: invalid int value"))?;
            }
            "--erase" => {
                args.erase = value_for!()
                    .parse::<u32>()
                    .map_err(|_| format!("argument --erase: invalid int value"))?;
            }
            "--expect-pack-bytes" => {
                args.expect_pack_bytes = Some(
                    value_for!()
                        .parse::<u64>()
                        .map_err(|_| format!("argument --expect-pack-bytes: invalid int value"))?,
                );
            }
            "--cc" => {
                args.cc = value_for!();
            }
            "--workdir" => {
                args.workdir = Some(PathBuf::from(value_for!()));
            }
            other => {
                return Err(format!("unrecognized arguments: {other}"));
            }
        }
        index += 1;
    }
    let mut missing: Vec<&str> = Vec::new();
    if !have_pack {
        missing.push("--pack");
    }
    if !have_manifest {
        missing.push("--manifest");
    }
    if !have_audio {
        missing.push("--audio");
    }
    if !have_out {
        missing.push("--out");
    }
    if !missing.is_empty() {
        return Err(format!(
            "the following arguments are required: {}",
            missing.join(", ")
        ));
    }
    Ok(args)
}

/// Run `kin-provision` in-process (also the library entry `provision-emmc`
/// calls so the image is built by the same code, not a second tool).
pub fn run_kin_provision(args: &KinProvisionArgs, log: &mut dyn FnMut(&str)) -> Res<()> {
    let assets = crate::manifest::load_manifest(&args.manifest)?;
    let pack = read_pack(&args.pack, args.expect_pack_bytes)?;
    let sources = collect_audio(&args.manifest, &assets, &args.audio)?;
    let index = build_index(&assets);
    let audio_bytes: u64 = assets.iter().map(|asset| asset.size as u64).sum();
    let content = pack.len() as u64 + index.len() as u64 + audio_bytes;
    log(&format!(
        "kin_provision: pack {} B, manifest {} B, {} assets {} B, {content} B of content",
        pack.len(),
        index.len(),
        assets.len(),
        audio_bytes
    ));

    let out = &args.out;
    if args.mode == "tree" {
        if out.exists() {
            std::fs::remove_dir_all(out)
                .map_err(|error| format!("cannot clear {}: {error}", out.display()))?;
        }
        write_tree(out, &pack, &index, &assets, &sources)?;
        let total = verify_tree(out, &pack, &index, &assets)?;
        log(&format!(
            "kin_provision: tree at {} verified, {total} B of audio read back",
            out.display()
        ));
        return Ok(());
    }

    let capacity = if args.bytes != 0 {
        args.bytes
    } else {
        let derived = image_capacity(content, (assets.len() + 2) as u64, args.block);
        log(&format!(
            "kin_provision: image capacity {derived} B (derived; use --bytes to override)"
        ));
        derived
    };

    let (work_dir, temporary) = match &args.workdir {
        Some(dir) => {
            std::fs::create_dir_all(dir)
                .map_err(|error| format!("cannot create {}: {error}", dir.display()))?;
            (dir.clone(), false)
        }
        None => {
            let base = std::env::temp_dir();
            let unique = format!(
                "kin_provision.{}-{}",
                std::process::id(),
                std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .map(|d| d.as_nanos())
                    .unwrap_or(0)
            );
            let dir = base.join(unique);
            std::fs::create_dir_all(&dir).map_err(|error| {
                format!("cannot create a scratch directory {}: {error}", dir.display())
            })?;
            (dir, true)
        }
    };
    let work_dir = std::fs::canonicalize(&work_dir)
        .map_err(|error| format!("cannot resolve {}: {error}", work_dir.display()))?;
    let result = (|| -> Res<()> {
        let staging = work_dir.join("stage");
        if staging.exists() {
            std::fs::remove_dir_all(&staging)
                .map_err(|error| format!("cannot clear {}: {error}", staging.display()))?;
        }
        write_tree(&staging, &pack, &index, &assets, &sources)?;
        if let Some(parent) = out.parent() {
            if !parent.as_os_str().is_empty() {
                std::fs::create_dir_all(parent)
                    .map_err(|error| format!("cannot create {}: {error}", parent.display()))?;
            }
        }
        let total = write_image(
            out,
            &work_dir,
            &staging,
            &assets,
            capacity,
            args.page,
            args.block,
            args.erase,
            &args.cc,
        )?;
        let image_size = std::fs::metadata(out).map(|m| m.len()).unwrap_or(0);
        log(&format!(
            "kin_provision: image at {} ({image_size} B), {total} B read back and compared \
             byte for byte",
            out.display()
        ));
        log(&format!(
            "kin_provision: mount it with the geometry it was written with (page {}, block \
             {}, erase {}) — the eMMC binding derives exactly that",
            args.page, args.block, args.erase
        ));
        Ok(())
    })();
    if temporary {
        let _ = std::fs::remove_dir_all(&work_dir);
    }
    result
}

/// The `kin-provision` binary entry point (exit codes as the Python tool: 0
/// success, 2 refusal, 2 argument error).
pub fn kin_provision_main(argv: &[String]) -> i32 {
    let args = match parse_args(argv) {
        Ok(args) => args,
        Err(message) if message == "HELP" => {
            eprint!("{USAGE}");
            return 0;
        }
        Err(message) => {
            eprintln!("kin-provision: error: {message}");
            eprint!("{USAGE}");
            return 2;
        }
    };
    let mut log = |line: &str| println!("{line}");
    match run_kin_provision(&args, &mut log) {
        Ok(()) => 0,
        Err(message) => {
            eprintln!("kin_provision: REFUSED: {message}");
            2
        }
    }
}

