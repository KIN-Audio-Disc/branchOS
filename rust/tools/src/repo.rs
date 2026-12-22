//! Repository paths and the vendored pica workspace's kin-lib resolution.
//!
//! The Rust binaries are built from the checkout they serve, so the repository
//! root is the grandparent of `CARGO_MANIFEST_DIR` (`rust/tools` → repo root);
//! `KIN_REPO_ROOT` overrides it for a binary moved elsewhere.
//!
//! The vendored pica workspace (`third_party/kin-audio/pica/tools/rust`) links
//! the sibling `kin-lib` rlibs by relative path — from `tools/rust` four `..`
//! levels land on `third_party`, so it expects `third_party/kin-lib`. That is
//! the one workspace-convention symlink this repository materialises at run
//! time (`branchOS.worktrees/kin-lib` is the same convention for the lane
//! worktree of `rust/rtic`): the target is derived from the real sibling
//! `kin-lib` checkout so a normal checkout and a lane worktree both resolve.
//! A missing checkout fails closed with the pin that would satisfy it.

use std::path::{Path, PathBuf};

use crate::{refuse, Res};

/// The kin-lib pin CI checks out beside the repository (`.github/workflows/ci.yml`).
pub const KIN_LIB_PIN: &str = "838c89b368e9172c9ef751cabdf2e96ac67a826b";

/// The repository root: `KIN_REPO_ROOT` when set, else the grandparent of the
/// Cargo manifest directory (`rust/tools` → the checkout root).
pub fn repo_root() -> PathBuf {
    if let Ok(value) = std::env::var("KIN_REPO_ROOT") {
        if !value.is_empty() {
            return PathBuf::from(value);
        }
    }
    let manifest = Path::new(env!("CARGO_MANIFEST_DIR"));
    manifest
        .parent()
        .and_then(|p| p.parent())
        .map(Path::to_path_buf)
        .unwrap_or_else(|| manifest.to_path_buf())
}

/// The repository root, made absolute and symlink-resolved when it exists.
pub fn absolute_repo_root() -> Res<PathBuf> {
    let root = repo_root();
    match std::fs::canonicalize(&root) {
        Ok(path) => Ok(path),
        Err(_) => std::path::absolute(&root)
            .map_err(|error| format!("cannot resolve the repository root {}: {error}", root.display())),
    }
}

fn has_kin_lib(path: &Path) -> bool {
    path.join("Cargo.toml").is_file() && path.join("crates/lib-id3/Cargo.toml").is_file()
}

/// Resolve the `kin-lib` directory a pica tools/rust workspace expects:
/// `<pica_root>/../../kin-lib`. For the vendored copy that is
/// `third_party/kin-lib`; if it is missing, materialise it as a relative
/// symlink to the real sibling checkout (`KINLIB_DIR`, else
/// `<repo>/../kin-lib`). Fails closed with a named reason when neither exists.
pub fn ensure_pica_kin_lib(pica_root: &Path, repo_root: &Path) -> Res<PathBuf> {
    let expected = pica_root
        .parent()
        .and_then(|p| p.parent())
        .map(|p| p.join("kin-lib"))
        .ok_or_else(|| {
            format!(
                "pica root {} has no ../../kin-lib parent; point --pica at a kin-audio/pica checkout",
                pica_root.display()
            )
        })?;
    if has_kin_lib(&expected) {
        return Ok(expected);
    }

    let vendored = repo_root
        .join("third_party")
        .join("kin-audio")
        .join("pica");
    let same_place = normalize(&expected) == normalize(&vendored.join("..").join("..").join("kin-lib"));
    if !same_place {
        return refuse(format!(
            "the pica Rust workspace needs the sibling kin-lib checkout at {} \
             (../../../../kin-lib from pica/tools/rust), and it is not there. Clone \
             kin-lib at {KIN_LIB_PIN} beside the repository (../kin-lib) or set \
             KINLIB_DIR=<checkout>.",
            expected.display()
        ));
    }

    // Locate the real sibling checkout: KINLIB_DIR first, then ../kin-lib.
    let mut sources: Vec<PathBuf> = Vec::new();
    if let Ok(value) = std::env::var("KINLIB_DIR") {
        if !value.is_empty() {
            sources.push(PathBuf::from(value));
        }
    }
    if let Some(parent) = repo_root.parent() {
        sources.push(parent.join("kin-lib"));
    }
    let source = sources.into_iter().find(|candidate| has_kin_lib(candidate));

    let Some(source) = source else {
        return refuse(format!(
            "the pica Rust workspace needs kin-lib at {} (its tools/rust path deps) and no \
             sibling checkout was found. Clone kin-lib at {KIN_LIB_PIN} beside this repository \
             (so ../kin-lib exists), or set KINLIB_DIR=<checkout>.",
            expected.display()
        ));
    };

    let target_abs = normalize(&expected);
    let source_abs = std::fs::canonicalize(&source).unwrap_or_else(|_| normalize(&source));
    let parent = target_abs
        .parent()
        .ok_or_else(|| format!("{} has no parent directory", target_abs.display()))?;
    std::fs::create_dir_all(parent)
        .map_err(|error| format!("cannot create {}: {error}", parent.display()))?;
    let relative = relative_path(parent, &source_abs);

    match std::fs::symlink_metadata(&expected) {
        Ok(meta) => {
            if meta.file_type().is_symlink() {
                // Replace a dangling or stale link with the resolved target.
                let _ = std::fs::remove_file(&expected);
            } else {
                return refuse(format!(
                    "{} exists and is not a kin-lib workspace (no Cargo.toml / crates/lib-id3); \
                     remove it or point KINLIB_DIR at a kin-lib checkout",
                    expected.display()
                ));
            }
        }
        Err(_) => {}
    }
    std::os::unix::fs::symlink(&relative, &expected).map_err(|error| {
        format!(
            "cannot link the pica workspace's kin-lib at {} -> {}: {error}",
            expected.display(),
            relative.display()
        )
    })?;
    if !has_kin_lib(&expected) {
        return refuse(format!(
            "linked {} -> {} but it is not a kin-lib workspace (no Cargo.toml / crates/lib-id3)",
            expected.display(),
            relative.display()
        ));
    }
    Ok(expected)
}

fn normalize(path: &Path) -> PathBuf {
    std::fs::canonicalize(path).unwrap_or_else(|_| {
        let mut out = PathBuf::new();
        for component in path.components() {
            match component {
                std::path::Component::ParentDir => {
                    out.pop();
                }
                std::path::Component::CurDir => {}
                other => out.push(other.as_os_str()),
            }
        }
        out
    })
}

/// The relative path from directory `from` to `to` (both absolute).
fn relative_path(from: &Path, to: &Path) -> PathBuf {
    let from_parts: Vec<_> = from.components().collect();
    let to_parts: Vec<_> = to.components().collect();
    let common = from_parts
        .iter()
        .zip(to_parts.iter())
        .take_while(|(a, b)| a == b)
        .count();
    let mut out = PathBuf::new();
    for _ in common..from_parts.len() {
        out.push("..");
    }
    for part in &to_parts[common..] {
        out.push(part.as_os_str());
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn relative_path_walks_up_then_in() {
        assert_eq!(
            relative_path(Path::new("/a/b/c"), Path::new("/a/kin-lib")),
            PathBuf::from("../../kin-lib")
        );
        assert_eq!(
            relative_path(Path::new("/a/b/c"), Path::new("/a/b/c/d/kin-lib")),
            PathBuf::from("d/kin-lib")
        );
    }
}
