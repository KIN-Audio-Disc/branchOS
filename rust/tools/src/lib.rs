//! branchOS host tools — the catalog-ingest / provision / eMMC chain in Rust
//! over the owned `kin-lib` rlibs.
//!
//! Three binaries share this library:
//!
//! - `catalog-ingest` derives a picauthor JSONL master (`pica-master-jsonl` v1)
//!   from a directory of audio files (ID3 through `lib-id3`, digest through
//!   `lib-sha256`, text through `lib-utf`), then runs the vendored Rust
//!   `picauthor` (`import`/`check`/`pack`/`manifest`) from
//!   `third_party/kin-audio/pica/tools/rust` and finally `kin-provision
//!   --mode image`;
//! - `kin-provision` writes `/catalog.pica` once, `/audio.index` in the pinned
//!   40-byte entry format and `audio/<sha256>.<ext>` into a littlefs image
//!   (produced by compiling the generated C helper against the firmware's own
//!   `src/storage_lfs.c` and `third_party/littlefs`) or a directory tree;
//! - `provision-emmc` builds that image to the build's `emmc_geometry.json`
//!   and writes it raw into the board's USB-MSC LUN, verifying read-back.
//!
//! No SQLite, no `--db`, no Python anywhere in the chain.

pub mod emmc;
pub mod ingest;
pub mod jsonutil;
pub mod manifest;
pub mod mp3;
pub mod pack;
pub mod pica;
pub mod provision;
pub mod repo;

/// The refusal type every module returns: a named, human-readable reason.
pub type Res<T> = Result<T, String>;

/// Build a named refusal.
pub fn refuse<T>(message: impl Into<String>) -> Res<T> {
    Err(message.into())
}
