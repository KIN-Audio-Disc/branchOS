//! C ABI seam for the RTIC pilot.
//!
//! Every call into C goes through the existing headers and is resolved by the
//! existing C objects. `native_mailbox_t` stays opaque here: the C mailbox and
//! its single-producer rule remain the authority (`src/native_mailbox.h`).
//! The four `ap510_rtic_*` entries are the only functions the C half calls.
//! `ap510_rtic_tick_1ms` is a TEMPORARY step 5a bridge, not a timer design
//! (docs/RTIC_PILOT_ADR.md).

use core::ffi::c_void;
use core::sync::atomic::{AtomicBool, AtomicU32, Ordering};

/// Layout-compatible with `native_event_t` in `src/native_mailbox.h` for both
/// the Arm (32-bit) target and the host FFI test.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct NativeEvent {
    pub type_: u32,
    pub channel: u8,
    pub frames: u16,
    pub buffer: usize,
    pub timestamp: u32,
}

/// IRQ numbers proved by the vendored vector table:
/// `vendor/startup/startup_gcc.c:327-329`. All three handlers are weak-aliased
/// to `am_default_isr` there (`:141-143`) and none has a strong C definition.
pub const NATIVE_IRQ: u16 = 92;
pub const UI_IRQ: u16 = 93;
pub const LIBRARY_IRQ: u16 = 94;

unsafe extern "C" {
    fn system_tasks_native_mailbox() -> *mut c_void;
    fn system_tasks_audio_service() -> *mut c_void;
    fn native_mailbox_push_from_isr(mailbox: *mut c_void, event: *const NativeEvent) -> bool;
    fn native_mailbox_pop(mailbox: *mut c_void, event: *mut NativeEvent) -> bool;
    fn audio_service_process_native_event(service: *mut c_void, event: *const NativeEvent);
    fn ui_source_tick(frame_number: u32);
    fn creative_runtime_ui_frame_period_ms() -> u32;
    fn system_tasks_library_period_ms() -> u32;
    fn usb_medium_service();
}

static STARTED: AtomicBool = AtomicBool::new(false);

// Monotonic observability counters. The phase fields are the dividers; only
// the tick-hook ISR (or, on the host, one test thread) advances them.
static UI_TICKS: AtomicU32 = AtomicU32::new(0);
static LIBRARY_TICKS: AtomicU32 = AtomicU32::new(0);
static UI_PHASE: AtomicU32 = AtomicU32::new(0);
static LIBRARY_PHASE: AtomicU32 = AtomicU32::new(0);
static UI_FRAMES: AtomicU32 = AtomicU32::new(0);
static LIBRARY_CALLS: AtomicU32 = AtomicU32::new(0);

/// Pend the RTIC-bound `am_software0_isr` through RTIC's supported pend API.
/// In RTIC 2.4.0 `rtic::pend` is re-exported from `export` (`src/lib.rs:47`)
/// and calls `cortex_m::peripheral::NVIC::pend`
/// (`src/export/cortex_common.rs:13-17`).
#[cfg(all(target_arch = "arm", target_os = "none"))]
fn pend_nvic(irq: u16) {
    use crate::tasks::device::interrupt;

    let line = match irq {
        NATIVE_IRQ => interrupt::am_software0_isr,
        UI_IRQ => interrupt::am_software1_isr,
        LIBRARY_IRQ => interrupt::am_software2_isr,
        _ => unreachable!(),
    };
    rtic::pend(line);
}

// Host-only fake NVIC: supplied by `tests/host_ffi.rs`, which counts pends
// per IRQ line. No NVIC hardware is touched.
#[cfg(not(all(target_arch = "arm", target_os = "none")))]
unsafe extern "C" {
    fn ap510_rtic_host_pend_nvic(irq: u16);
}

#[cfg(not(all(target_arch = "arm", target_os = "none")))]
fn pend_nvic(irq: u16) {
    unsafe { ap510_rtic_host_pend_nvic(irq) };
}

/// Install the bridge. The C path still owns boot and the scheduler; this
/// only records that the C mailbox exists. It does not pend the RTIC IRQ or
/// add a second producer/consumer to the mailbox.
#[no_mangle]
pub extern "C" fn ap510_rtic_start() -> bool {
    if unsafe { system_tasks_native_mailbox() }.is_null() {
        return false;
    }
    STARTED.store(true, Ordering::SeqCst);
    true
}

/// The one existing `native_mailbox_t`, as a C pointer.
#[no_mangle]
pub extern "C" fn ap510_rtic_native_mailbox() -> *mut c_void {
    unsafe { system_tasks_native_mailbox() }
}

/// The one ISR hand-off: push to the existing single-producer mailbox, then
/// pend the RTIC hardware task *only* for an accepted push. A refusal is
/// reported to the caller as `false` and leaves the NVIC line untouched.
#[no_mangle]
pub extern "C" fn ap510_rtic_post_event(event: *const NativeEvent) -> bool {
    if event.is_null() {
        return false;
    }
    if !unsafe { native_mailbox_push_from_isr(system_tasks_native_mailbox(), event) } {
        return false;
    }
    pend_nvic(NATIVE_IRQ);
    true
}

/// TEMPORARY step 5a cadence bridge. One 1 ms FreeRTOS tick from
/// `vApplicationTickHook()` enters here; both dividers are advanced and their
/// NVIC lines are pended ONLY on their boundary. The UI period is read from
/// C (`creative_runtime_ui_frame_period_ms`) and the library period from C
/// (`system_tasks_library_period_ms`), so Rust holds no second cadence
/// authority. A single combined entry keeps the ABI at four C call-ins.
/// Step 5b deletes this entry when SysTick, Ambiq CTimer and the USB completion
/// ISR become the final sources and FreeRTOS is removed.
#[no_mangle]
pub extern "C" fn ap510_rtic_tick_1ms(ticks: u32) {
    UI_TICKS.fetch_add(ticks, Ordering::SeqCst);
    LIBRARY_TICKS.fetch_add(ticks, Ordering::SeqCst);

    let ui_period = unsafe { creative_runtime_ui_frame_period_ms() };
    if advance_divider(&UI_PHASE, ticks, ui_period) {
        pend_nvic(UI_IRQ);
    }

    let library_period = unsafe { system_tasks_library_period_ms() };
    if advance_divider(&LIBRARY_PHASE, ticks, library_period) {
        pend_nvic(LIBRARY_IRQ);
    }
}

/// Single-caller phase accumulator: a boundary consumes exactly one period.
/// A zero period from C is ignored rather than dividing by zero.
fn advance_divider(phase: &AtomicU32, ticks: u32, period_ms: u32) -> bool {
    if period_ms == 0 {
        return false;
    }
    let before = phase.fetch_add(ticks, Ordering::SeqCst);
    let total = before.wrapping_add(ticks);
    if total >= period_ms {
        phase.store(total % period_ms, Ordering::SeqCst);
        true
    } else {
        false
    }
}

/// The UI hardware task's body, shared with the host pend test. The frame
/// counter is Rust static state; the frame contents stay in the C UI source.
pub fn ui_task_body() -> u32 {
    let frame_number = UI_FRAMES.fetch_add(1, Ordering::SeqCst);
    unsafe { ui_source_tick(frame_number) };
    frame_number
}

/// The library hardware task's body. No service logic is copied: the only
/// call is the existing `usb_medium_service()` ownership handshake.
pub fn library_task_body() {
    unsafe { usb_medium_service() };
    LIBRARY_CALLS.fetch_add(1, Ordering::SeqCst);
}

/// Drain the mailbox to empty on one pend, dispatching in FIFO order through
/// the existing C audio service. An empty pend costs one failed pop and does
/// nothing else. Shared by the hardware task and the host round-trip test.
pub fn drain_native_all() -> u32 {
    let mailbox = ap510_rtic_native_mailbox();
    let service = unsafe { system_tasks_audio_service() };
    let mut count = 0;
    loop {
        let mut event = NativeEvent {
            type_: 0,
            channel: 0,
            frames: 0,
            buffer: 0,
            timestamp: 0,
        };
        if !unsafe { native_mailbox_pop(mailbox, &mut event) } {
            break;
        }
        unsafe { audio_service_process_native_event(service, &event) };
        count += 1;
    }
    count
}

/// Test/observability helpers; no C entry point is added for these.
pub fn started() -> bool {
    STARTED.load(Ordering::SeqCst)
}

pub fn ui_ticks() -> u32 {
    UI_TICKS.load(Ordering::SeqCst)
}

pub fn library_ticks() -> u32 {
    LIBRARY_TICKS.load(Ordering::SeqCst)
}

pub fn ui_phase() -> u32 {
    UI_PHASE.load(Ordering::SeqCst)
}

pub fn library_phase() -> u32 {
    LIBRARY_PHASE.load(Ordering::SeqCst)
}

pub fn ui_frames() -> u32 {
    UI_FRAMES.load(Ordering::SeqCst)
}

pub fn library_calls() -> u32 {
    LIBRARY_CALLS.load(Ordering::SeqCst)
}

/// Host-test-only reset. Never compiled into the image; the tick hook is the
/// only writer of the divider state in firmware.
#[cfg(not(all(target_arch = "arm", target_os = "none")))]
pub fn reset_for_host_tests() {
    UI_TICKS.store(0, Ordering::SeqCst);
    LIBRARY_TICKS.store(0, Ordering::SeqCst);
    UI_PHASE.store(0, Ordering::SeqCst);
    LIBRARY_PHASE.store(0, Ordering::SeqCst);
    UI_FRAMES.store(0, Ordering::SeqCst);
    LIBRARY_CALLS.store(0, Ordering::SeqCst);
}
