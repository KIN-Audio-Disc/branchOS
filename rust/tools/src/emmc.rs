//! `provision-emmc`: put a provisioned littlefs image onto the board's MSC
//! LUN, in one command, ported from the retired `tools/provision_emmc.py`.
//!
//! The geometry is not restated here: every number comes from
//! `<build>/emmc_geometry.json`, which `CMakeLists.txt` writes from
//! `src/storage_emmc.h` at configure time — the same values the build compiles
//! in. If the image it builds is not exactly that many bytes, or the target is
//! too small, or the write does not read back to the same sha256, the run
//! stops with a named reason and exit 2.

use std::fs::{File, OpenOptions};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};

use json::Value;

use crate::jsonutil::{as_int_literal, get};
use crate::provision::{self, KinProvisionArgs};
use crate::repo;
use crate::{refuse, Res};

/// The pinned fixtures: the pack and the manifest are pica's, vendored into
/// `third_party/kin-audio`; the audio is the fixture set those entries name.
pub const DEFAULT_ERASE_BLOCKS: i64 = 32;
pub const ERASE_BYTE: u8 = 0xFF;
pub const CHUNK: usize = 1 << 20;

#[derive(Clone, Debug)]
pub struct Geometry {
    pub medium_block_bytes: u32,
    pub lfs_block_bytes: u32,
    pub partition_first_block: u64,
    pub partition_bytes: u64,
    pub partition_offset_bytes: u64,
    pub partition_lfs_blocks: u64,
    pub source: String,
    pub capacity_is_measured: bool,
    pub capacity_note: Option<String>,
}

/// Read `<build>/emmc_geometry.json` and check it is self-consistent.
///
/// The file is written by `CMakeLists.txt`, so it describes the build — not
/// what a particular board holds. Its own internal arithmetic is verified here
/// because a hand-edited or half-written file is exactly the case where a
/// provisioning pass would produce an image the firmware refuses to mount.
pub fn load_geometry(path: &Path) -> Res<Geometry> {
    if !path.is_file() {
        return refuse(format!(
            "no geometry at {} — configure a build first (cmake --preset gcc-debug), or \
             pass --geometry",
            path.display()
        ));
    }
    let text = std::fs::read_to_string(path).map_err(|error| {
        format!("cannot read the geometry at {}: {error}", path.display())
    })?;
    let document = json::parse(text.as_bytes()).map_err(|error| {
        format!(
            "cannot read the geometry at {}: invalid JSON ({})",
            path.display(),
            error.name()
        )
    })?;

    let required = [
        "medium_block_bytes",
        "lfs_block_bytes",
        "partition_first_block",
        "partition_bytes",
    ];
    let mut values: Vec<i64> = Vec::with_capacity(required.len());
    for key in required {
        match get(&document, key).and_then(as_int_literal) {
            Some(value) => values.push(value),
            None => {
                return refuse(format!(
                    "{}: '{key}' is missing or not a int",
                    path.display()
                ))
            }
        }
    }
    let page = values[0];
    let block = values[1];
    let first = values[2];
    let total = values[3];

    if page <= 0 || block <= 0 || total <= 0 {
        return refuse(format!(
            "{}: page/block/partition must be positive (page {page}, block {block})",
            path.display()
        ));
    }
    if block % page != 0 {
        return refuse(format!(
            "{}: littlefs block {block} is not a whole number of {page}-byte pages",
            path.display()
        ));
    }
    if total % block != 0 {
        return refuse(format!(
            "{}: partition {total} B is not a whole number of {block}-byte littlefs \
             blocks; the firmware would round it down and the image would not match",
            path.display()
        ));
    }
    let offset = first
        .checked_mul(page)
        .filter(|value| *value >= 0)
        .ok_or_else(|| {
            format!(
                "{}: partition_first_block({first}) * medium_block_bytes({page}) overflows",
                path.display()
            )
        })?;
    if let Some(declared) = get(&document, "partition_offset_bytes") {
        let matches = matches!(declared, Value::Number(_))
            && as_int_literal(declared) == Some(offset);
        if !matches {
            return refuse(format!(
                "{}: partition_offset_bytes disagrees with partition_first_block({first}) * \
                 medium_block_bytes({page}) = {offset}",
                path.display()
            ));
        }
    }
    let capacity_is_measured = matches!(get(&document, "capacity_is_measured"), Some(Value::Bool(true)));
    let capacity_note = match get(&document, "capacity_note") {
        Some(Value::String(text)) if !text.is_empty() => Some(text.clone()),
        _ => None,
    };
    Ok(Geometry {
        medium_block_bytes: page as u32,
        lfs_block_bytes: block as u32,
        partition_first_block: first as u64,
        partition_bytes: total as u64,
        partition_offset_bytes: offset as u64,
        partition_lfs_blocks: (total / block) as u64,
        source: path.display().to_string(),
        capacity_is_measured,
        capacity_note,
    })
}

/// The sha256 of a file, streamed in 1 MiB chunks.
pub fn sha256_file(path: &Path) -> Res<String> {
    let mut file =
        File::open(path).map_err(|error| format!("{}: {error}", path.display()))?;
    let mut hasher = sha256::Sha256::new();
    let mut buffer = vec![0u8; CHUNK];
    loop {
        let got = file
            .read(&mut buffer)
            .map_err(|error| format!("{}: {error}", path.display()))?;
        if got == 0 {
            break;
        }
        hasher.update(&buffer[..got]);
    }
    Ok(provision::hex_lower(&hasher.finalize()))
}

/// The target's size in bytes, refusing one that cannot hold the partition.
pub fn target_bytes(handle: &mut File, path: &Path) -> Res<u64> {
    match handle.seek(SeekFrom::End(0)) {
        Ok(size) => {
            if size == 0 {
                return refuse(format!(
                    "{}: reports 0 bytes. On macOS use the raw node (/dev/rdiskN, not \
                     /dev/diskN) and check the drive is the board's MSC LUN",
                    path.display()
                ));
            }
            Ok(size)
        }
        Err(error) => refuse(format!(
            "{}: cannot seek to the end: {error}",
            path.display()
        )),
    }
}

/// Blank the superblock region, then write the image at `offset`.
pub fn write_image(
    handle: &mut File,
    image: &Path,
    offset: u64,
    size: u64,
    erase_blocks: i64,
    medium_block_bytes: u32,
    log: &mut dyn FnMut(&str),
) -> Res<u64> {
    let erase_bytes = (erase_blocks as i128) * (medium_block_bytes as i128);
    if erase_bytes > size as i128 {
        return refuse(format!(
            "--erased-blocks {erase_blocks} is {erase_bytes} B, larger than the {size} B \
             image; that would blank more than the partition"
        ));
    }
    let erase_bytes = erase_bytes.max(0) as u64;
    if erase_bytes > 0 {
        handle
            .seek(SeekFrom::Start(offset))
            .map_err(|error| format!("cannot seek to {offset}: {error}"))?;
        let blank = vec![ERASE_BYTE; std::cmp::min(CHUNK as u64, erase_bytes) as usize];
        let mut remaining = erase_bytes;
        while remaining > 0 {
            let take = std::cmp::min(blank.len() as u64, remaining) as usize;
            handle
                .write_all(&blank[..take])
                .map_err(|error| format!("cannot blank the partition front: {error}"))?;
            remaining -= take as u64;
        }
        handle
            .flush()
            .map_err(|error| format!("cannot flush the blanked region: {error}"))?;
        log(&format!(
            "provision_emmc: blanked the first {erase_bytes} B of the partition \
             ({erase_blocks} x {medium_block_bytes} B) to 0x{ERASE_BYTE:02X}"
        ));
    }

    let mut written: u64 = 0;
    handle
        .seek(SeekFrom::Start(offset))
        .map_err(|error| format!("cannot seek to {offset}: {error}"))?;
    let mut source =
        File::open(image).map_err(|error| format!("{}: {error}", image.display()))?;
    let mut buffer = vec![0u8; CHUNK];
    loop {
        let got = source
            .read(&mut buffer)
            .map_err(|error| format!("{}: {error}", image.display()))?;
        if got == 0 {
            break;
        }
        handle
            .write_all(&buffer[..got])
            .map_err(|error| format!("cannot write the image at {offset}: {error}"))?;
        written += got as u64;
    }
    handle
        .flush()
        .map_err(|error| format!("cannot flush the image: {error}"))?;
    handle
        .sync_all()
        .map_err(|error| format!("cannot fsync the target: {error}"))?;
    Ok(written)
}

/// Hash what the medium actually returns, not what we meant to write.
pub fn read_back_digest(handle: &mut File, offset: u64, size: u64) -> Res<String> {
    handle
        .seek(SeekFrom::Start(offset))
        .map_err(|error| format!("cannot seek to {offset}: {error}"))?;
    let mut hasher = sha256::Sha256::new();
    let mut remaining = size;
    let mut buffer = vec![0u8; CHUNK];
    while remaining > 0 {
        let want = std::cmp::min(CHUNK as u64, remaining) as usize;
        let got = handle
            .read(&mut buffer[..want])
            .map_err(|error| format!("read-back failed: {error}"))?;
        if got == 0 {
            break;
        }
        hasher.update(&buffer[..got]);
        remaining -= got as u64;
    }
    if remaining > 0 {
        return refuse(format!(
            "the medium returned {} B of {size}; the write did not land",
            size - remaining
        ));
    }
    Ok(provision::hex_lower(&hasher.finalize()))
}

#[derive(Clone, Debug)]
pub struct EmmcArgs {
    pub geometry: PathBuf,
    pub device: Option<PathBuf>,
    pub image: PathBuf,
    pub pack: PathBuf,
    pub manifest: PathBuf,
    pub audio: PathBuf,
    pub expect_pack_bytes: Option<u64>,
    pub erased_blocks: i64,
    pub dry_run: bool,
    pub workdir: Option<PathBuf>,
}

const USAGE: &str = "\
usage: provision-emmc [--geometry FILE] [--device /dev/rdiskN] [--image FILE]
                      [--pack PACK] [--manifest MANIFEST] [--audio DIR]
                      [--expect-pack-bytes N] [--erased-blocks N] [--dry-run]
                      [--workdir DIR]
";

pub fn parse_args(argv: &[String], repo_root: &Path) -> Result<EmmcArgs, String> {
    let fixtures = repo_root
        .join("third_party")
        .join("kin-audio")
        .join("pica")
        .join("fixtures");
    let mut args = EmmcArgs {
        geometry: repo_root
            .join("build")
            .join("gcc-debug")
            .join("emmc_geometry.json"),
        device: None,
        image: repo_root
            .join("build")
            .join("provision-demo")
            .join("catalog.img"),
        pack: fixtures.join("catalog.seed.pack"),
        manifest: fixtures.join("catalog.assets.json"),
        audio: fixtures.join("audio").join("mp3"),
        expect_pack_bytes: None,
        erased_blocks: DEFAULT_ERASE_BLOCKS,
        dry_run: false,
        workdir: None,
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
            "--geometry" => args.geometry = PathBuf::from(value_for!()),
            "--device" => args.device = Some(PathBuf::from(value_for!())),
            "--image" => args.image = PathBuf::from(value_for!()),
            "--pack" => args.pack = PathBuf::from(value_for!()),
            "--manifest" => args.manifest = PathBuf::from(value_for!()),
            "--audio" => args.audio = PathBuf::from(value_for!()),
            "--expect-pack-bytes" => {
                args.expect_pack_bytes = Some(
                    value_for!()
                        .parse::<u64>()
                        .map_err(|_| "argument --expect-pack-bytes: invalid int value".to_string())?,
                );
            }
            "--erased-blocks" => {
                args.erased_blocks = value_for!()
                    .parse::<i64>()
                    .map_err(|_| "argument --erased-blocks: invalid int value".to_string())?;
                if args.erased_blocks < 0 {
                    return Err("argument --erased-blocks: must be >= 0".to_string());
                }
            }
            "--dry-run" => args.dry_run = true,
            "--workdir" => args.workdir = Some(PathBuf::from(value_for!())),
            other => return Err(format!("unrecognized arguments: {other}")),
        }
        index += 1;
    }
    Ok(args)
}

pub fn provision_emmc_main(argv: &[String]) -> i32 {
    let repo_root = match repo::absolute_repo_root() {
        Ok(root) => root,
        Err(message) => {
            eprintln!("provision_emmc: REFUSED: {message}");
            return 2;
        }
    };
    let args = match parse_args(argv, &repo_root) {
        Ok(args) => args,
        Err(message) if message == "HELP" => {
            eprint!("{USAGE}");
            return 0;
        }
        Err(message) => {
            eprintln!("provision-emmc: error: {message}");
            eprint!("{USAGE}");
            return 2;
        }
    };
    match run(&args) {
        Ok(()) => 0,
        Err(message) => {
            eprintln!("provision_emmc: REFUSED: {message}");
            2
        }
    }
}

fn run(args: &EmmcArgs) -> Res<()> {
    let geometry = load_geometry(&args.geometry)?;
    crate::manifest::load_manifest(&args.manifest)
        .map_err(|error| format!("manifest {}: {error}", args.manifest.display()))?;
    let page = geometry.medium_block_bytes;
    let block = geometry.lfs_block_bytes;
    let offset = geometry.partition_offset_bytes;
    let total = geometry.partition_bytes;
    println!(
        "provision_emmc: geometry from {}: partition {total} B at medium block {} (offset \
         {offset} B), page {page}, block {block}, {} littlefs blocks",
        geometry.source, geometry.partition_first_block, geometry.partition_lfs_blocks
    );
    if !geometry.capacity_is_measured {
        if let Some(note) = &geometry.capacity_note {
            println!("provision_emmc: capacity note: {note}");
        }
    }

    if let Some(parent) = args.image.parent() {
        if !parent.as_os_str().is_empty() {
            std::fs::create_dir_all(parent)
                .map_err(|error| format!("cannot create {}: {error}", parent.display()))?;
        }
    }
    let image_args = KinProvisionArgs {
        pack: args.pack.clone(),
        manifest: args.manifest.clone(),
        audio: args.audio.clone(),
        out: args.image.clone(),
        mode: "image".to_string(),
        bytes: geometry.partition_bytes,
        page,
        block,
        erase: block,
        expect_pack_bytes: args.expect_pack_bytes,
        cc: "cc".to_string(),
        workdir: args.workdir.clone(),
    };
    print!(
        "provision_emmc: kin-provision --pack {} --manifest {} --audio {} --out {} --mode \
         image --bytes {} --page {} --block {} --erase {}",
        args.pack.display(),
        args.manifest.display(),
        args.audio.display(),
        args.image.display(),
        geometry.partition_bytes,
        page,
        block,
        block
    );
    if let Some(expect) = args.expect_pack_bytes {
        print!(" --expect-pack-bytes {expect}");
    }
    if let Some(workdir) = &args.workdir {
        print!(" --workdir {}", workdir.display());
    }
    println!();
    let mut log = |line: &str| println!("{line}");
    provision::run_kin_provision(&image_args, &mut log)
        .map_err(|error| format!("{error}\nkin_provision refused; nothing was written"))?;

    let size = std::fs::metadata(&args.image)
        .map_err(|error| format!("{}: {error}", args.image.display()))?
        .len();
    if size != geometry.partition_bytes {
        return refuse(format!(
            "the image is {size} B but the partition is {} B; writing it would leave the \
             tail of the partition holding a previous image",
            geometry.partition_bytes
        ));
    }
    let image_digest = sha256_file(&args.image)?;
    println!(
        "provision_emmc: image {} ({size} B) sha256 {image_digest}",
        args.image.display()
    );

    if args.dry_run {
        println!("provision_emmc: --dry-run: nothing written");
        return Ok(());
    }
    let Some(device) = &args.device else {
        return refuse(
            "no --device given; write the image with --device /dev/rdiskN, or use --dry-run",
        );
    };
    if !device.exists() {
        return refuse(format!("{} does not exist", device.display()));
    }

    let mut handle = OpenOptions::new()
        .read(true)
        .write(true)
        .open(device)
        .map_err(|error| format!("cannot open {}: {error}", device.display()))?;
    let available = target_bytes(&mut handle, device)?;
    if offset + total > available {
        return refuse(format!(
            "{} is {available} B but the partition needs {} B (offset {offset} + partition \
             {total}); this is not the board's LUN, or the drive is smaller than the \
             geometry this build mounts",
            device.display(),
            offset + total
        ));
    }
    if available % page as u64 != 0 {
        return refuse(format!(
            "{} is {available} B, not a whole number of {page}-byte blocks; refusing to \
             write a block device whose size the geometry cannot describe",
            device.display()
        ));
    }
    println!(
        "provision_emmc: target {} {available} B; partition is {}..{} B of it",
        device.display(),
        offset,
        offset + total - 1
    );
    let written = write_image(
        &mut handle,
        &args.image,
        offset,
        size,
        args.erased_blocks,
        page,
        &mut log,
    )?;
    println!("provision_emmc: wrote {written} B at offset {offset} — sha256 {image_digest}");
    let medium_digest = read_back_digest(&mut handle, offset, size)?;

    if medium_digest != image_digest {
        return refuse(format!(
            "read-back sha256 {medium_digest} does not match the image's {image_digest}; the \
             medium did not take the bytes"
        ));
    }
    println!("provision_emmc: read back {size} B — sha256 {medium_digest} (matches)");
    println!(
        "provision_emmc: done. Eject the drive and power-cycle the board: boot mounts this \
         image (docs/ASSETS.md §4)"
    );
    Ok(())
}
