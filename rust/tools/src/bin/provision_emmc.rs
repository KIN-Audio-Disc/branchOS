//! `provision-emmc` — build the provisioning image from the pinned fixtures
//! and write it raw into the board's USB-MSC LUN.

use std::process::ExitCode;

fn main() -> ExitCode {
    let argv: Vec<String> = std::env::args().skip(1).collect();
    ExitCode::from(host_tools::emmc::provision_emmc_main(&argv) as u8)
}
