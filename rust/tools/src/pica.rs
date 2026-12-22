//! The vendored Rust pica tools (`picauthor` / `picapack`) and how the ingest
//! runs them.
//!
//! The retired Python chain shelled out to `picauthor.py --db … import`,
//! `picapack.py pack` and `audio_fetch.py manifest --db …` from
//! `../kin-engines/pica`. Those Python tools are gone: pica's tools are the
//! owned Rust workspace at `third_party/kin-audio/pica/tools/rust` on the
//! `pica-master-jsonl` v1 master (owner decision 2026-12-21, option C — SQLite
//! dropped, `.db` refused by name).
//!
//! This module resolves that workspace, materialises the workspace's
//! `kin-lib` path (`third_party/kin-lib` → the pinned sibling checkout, fail
//! closed when absent), builds the two release binaries with Cargo when they
//! are absent or stale (build products under `build/host-tools-rust/pica`,
//! never in the tracked tree) and runs them.

use std::path::{Path, PathBuf};
use std::process::Command;
use std::time::SystemTime;

use crate::{refuse, repo, Res};

/// The target directory for the vendored pica workspace's build products.
pub fn pica_target_dir(repo_root: &Path) -> PathBuf {
    repo_root
        .join("build")
        .join("host-tools-rust")
        .join("pica")
}

#[derive(Clone, Debug)]
pub struct PicaTools {
    pub pica_root: PathBuf,
    pub workspace: PathBuf,
    pub picauthor: PathBuf,
    pub picapack: PathBuf,
}

impl PicaTools {
    pub fn import_rows(&self, master: &Path, rows: &Path) -> Res<String> {
        self.run(
            &self.picauthor,
            &[
                "--master",
                &path_str(master),
                "import",
                &path_str(rows),
            ],
            "picauthor import (rows -> master)",
        )
    }

    pub fn check(&self, master: &Path) -> Res<String> {
        self.run(
            &self.picauthor,
            &["--master", &path_str(master), "check"],
            "picauthor check (master integrity gates)",
        )
    }

    pub fn pack(&self, master: &Path, out: &Path, budget: Option<u64>) -> Res<String> {
        let mut args: Vec<String> = vec![
            "--master".to_string(),
            path_str(master),
            "pack".to_string(),
            "-o".to_string(),
            path_str(out),
        ];
        if let Some(budget) = budget {
            args.push("--budget".to_string());
            args.push(budget.to_string());
        }
        self.run(
            &self.picauthor,
            &args.iter().map(String::as_str).collect::<Vec<_>>(),
            "picauthor pack (master -> pica v3 pack)",
        )
    }

    pub fn manifest(&self, master: &Path, out: &Path, artless: &[i64]) -> Res<String> {
        let mut args: Vec<String> = vec![
            "--master".to_string(),
            path_str(master),
            "manifest".to_string(),
            "--out".to_string(),
            path_str(out),
            "--no-art-write".to_string(),
        ];
        if !artless.is_empty() {
            let joined = artless
                .iter()
                .map(|id| id.to_string())
                .collect::<Vec<_>>()
                .join(",");
            args.push("--allow-missing-art".to_string());
            args.push(joined);
        }
        self.run(
            &self.picauthor,
            &args.iter().map(String::as_str).collect::<Vec<_>>(),
            "picauthor manifest (master -> catalog.assets.json)",
        )
    }

    /// Run a command, refusing with its own words if it fails.
    pub fn run(&self, binary: &Path, args: &[&str], what: &str) -> Res<String> {
        let output = Command::new(binary)
            .args(args)
            .output()
            .map_err(|error| format!("{what}: cannot run {}: {error}", binary.display()))?;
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
}

fn path_str(path: &Path) -> String {
    path.display().to_string()
}

/// Resolve the pica Rust tools at `<pica_root>/tools/rust`, make sure their
/// `kin-lib` path dependency resolves, and build `picauthor` / `picapack` with
/// Cargo when they are absent or older than the workspace sources.
pub fn resolve(pica_root: &Path, repo_root: &Path) -> Res<PicaTools> {
    let workspace = pica_root.join("tools").join("rust");
    let cargo_toml = workspace.join("Cargo.toml");
    if !cargo_toml.is_file() {
        return refuse(format!(
            "the pinned pica Rust tools are not at {}: {} is missing. Point --pica at a \
             kin-audio/pica checkout (the vendored copy is \
             third_party/kin-audio/pica).",
            pica_root.display(),
            cargo_toml.display()
        ));
    }
    repo::ensure_pica_kin_lib(pica_root, repo_root)?;

    let target_dir = pica_target_dir(repo_root);
    // A release build: the debug picauthor takes ~27 s to pack the seeded
    // catalog (its fold/table walk is unoptimised), the release one ~1.5 s.
    let binaries = [
        target_dir.join("release").join("picauthor"),
        target_dir.join("release").join("picapack"),
    ];
    // Concurrent invocations (parallel host tests, or a second tool run while
    // the first is building) must not race: one builds under a lock and the
    // others wait, then re-check the binaries instead of running a second
    // cargo or observing a half-replaced artifact.
    let _lock = BuildLock::acquire(&target_dir)?;
    if needs_build(&workspace, &binaries)? {
        build(&workspace, &target_dir)?;
    }
    for binary in &binaries {
        if !binary.is_file() {
            return refuse(format!(
                "building the pica Rust tools at {} produced no {}",
                workspace.display(),
                binary.display()
            ));
        }
    }
    Ok(PicaTools {
        pica_root: pica_root.to_path_buf(),
        workspace,
        picauthor: binaries[0].clone(),
        picapack: binaries[1].clone(),
    })
}

fn needs_build(workspace: &Path, binaries: &[PathBuf]) -> Res<bool> {
    let mut newest_build: Option<SystemTime> = None;
    for binary in binaries {
        let meta = match std::fs::metadata(binary) {
            Ok(meta) => meta,
            Err(_) => return Ok(true),
        };
        let modified = meta.modified().unwrap_or(SystemTime::UNIX_EPOCH);
        newest_build = Some(match newest_build {
            Some(current) if current <= modified => modified,
            _ => modified,
        });
    }
    let Some(built_at) = newest_build else {
        return Ok(true);
    };
    let mut sources = vec![workspace.join("Cargo.toml"), workspace.join("Cargo.lock")];
    let src = workspace.join("src");
    if let Ok(entries) = std::fs::read_dir(&src) {
        for entry in entries.flatten() {
            sources.push(entry.path());
        }
    }
    for path in sources {
        if let Ok(meta) = std::fs::metadata(&path) {
            if let Ok(modified) = meta.modified() {
                if modified > built_at {
                    return Ok(true);
                }
            }
        }
    }
    Ok(false)
}

fn build(workspace: &Path, target_dir: &Path) -> Res<()> {
    let cargo = std::env::var("CARGO").unwrap_or_else(|_| "cargo".to_string());
    let output = Command::new(&cargo)
        .arg("build")
        .arg("--locked")
        .arg("--release")
        .arg("--quiet")
        .arg("--bin")
        .arg("picauthor")
        .arg("--bin")
        .arg("picapack")
        .current_dir(workspace)
        .env("CARGO_TARGET_DIR", target_dir)
        .output()
        .map_err(|error| format!("cannot run cargo at {}: {error}", workspace.display()))?;
    if !output.status.success() {
        let stderr = String::from_utf8_lossy(&output.stderr);
        let stdout = String::from_utf8_lossy(&output.stdout);
        let detail = if stderr.trim().is_empty() {
            stdout.trim().to_string()
        } else {
            stderr.trim().to_string()
        };
        return refuse(format!(
            "cargo could not build the pica Rust tools at {}:\n{detail}",
            workspace.display()
        ));
    }
    Ok(())
}

/// Advisory lock around the vendored pica build (`std` only: an exclusive
/// lock file next to the target directory). The lock is released on drop.
struct BuildLock {
    path: PathBuf,
}

impl BuildLock {
    fn acquire(target_dir: &Path) -> Res<Self> {
        std::fs::create_dir_all(target_dir).map_err(|error| {
            format!(
                "cannot create the pica tools target directory {}: {error}",
                target_dir.display()
            )
        })?;
        let path = target_dir.join(".build.lock");
        let mut waited = 0u64;
        loop {
            match std::fs::OpenOptions::new()
                .write(true)
                .create_new(true)
                .open(&path)
            {
                Ok(_) => return Ok(Self { path }),
                Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => {
                    // A stale lock from a killed run is cleared after a long
                    // wait only if its owner is clearly gone; a live build on
                    // this machine takes a few seconds.
                    if waited > 300_000 {
                        return refuse(format!(
                            "timed out waiting for the pica tools build lock {}",
                            path.display()
                        ));
                    }
                    std::thread::sleep(std::time::Duration::from_millis(50));
                    waited += 50;
                }
                Err(error) => {
                    return refuse(format!(
                        "cannot create the pica tools build lock {}: {error}",
                        path.display()
                    ));
                }
            }
        }
    }
}

impl Drop for BuildLock {
    fn drop(&mut self) {
        let _ = std::fs::remove_file(&self.path);
    }
}
