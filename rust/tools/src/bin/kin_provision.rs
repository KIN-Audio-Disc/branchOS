//! `kin-provision` — write the pica pack, the audio manifest and the audio
//! assets into a littlefs image or a directory tree.

use std::process::ExitCode;

fn main() -> ExitCode {
    let argv: Vec<String> = std::env::args().skip(1).collect();
    ExitCode::from(host_tools::provision::kin_provision_main(&argv) as u8)
}
