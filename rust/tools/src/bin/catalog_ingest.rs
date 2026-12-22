//! `catalog-ingest` — derive a picauthor JSONL master from a directory of
//! audio files and run the vendored Rust `picauthor` on it, then
//! `kin-provision --mode image`.

use std::process::ExitCode;

fn main() -> ExitCode {
    let argv: Vec<String> = std::env::args().skip(1).collect();
    ExitCode::from(host_tools::ingest::catalog_ingest_main(&argv) as u8)
}
