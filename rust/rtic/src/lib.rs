//! RTIC 2 hardware-task bridge.
//!
//! The Rust half owns no allocator and no C service algorithm. It exposes the
//! four C entry points in `ffi`, and on the ARM target instantiates the
//! NVIC-bound hardware task in `tasks`. Host tests compile the same `ffi`
//! module against C stubs, so the ABI is exercised on every `make ci`.
#![cfg_attr(target_os = "none", no_std)]
#![allow(non_camel_case_types)]

pub mod ffi;

// ADR 0005: the owned codec C ABI lives in this ONE Rust staticlib. No Rust
// code here calls these crates; the `extern crate ... as _` keeps their
// objects in the archive so C consumers (lib_mp3_*, lib_jpeg_*, lib_id3_*)
// resolve from it. CMakeLists.txt also pins them with -Wl,-u past
// --gc-sections.
extern crate id3 as _;
extern crate jpeg as _;
extern crate mp3 as _;

#[cfg(target_os = "none")]
mod panic;

// Hardware tasks exist only in the image. A host test binary must never
// generate RTIC's `#[no_mangle] main` (it would collide with the test harness).
#[cfg(all(target_arch = "arm", target_os = "none"))]
mod tasks;
