//! C ABI seam for the RTIC pilot.
//!
//! Every call into C goes through the existing headers and is resolved by the
//! existing C objects. `native_mailbox_t` stays opaque here: the C mailbox and
//! its single-producer rule remain the authority (`src/native_mailbox.h`).
//! The four `ap510_rtic_*` entries are the only functions the C half calls.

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

unsafe extern "C" {
    fn system_tasks_native_mailbox() -> *mut c_void;
    fn system_tasks_audio_service() -> *mut c_void;
    fn native_mailbox_push_from_isr(mailbox: *mut c_void, event: *const NativeEvent) -> bool;
    fn native_mailbox_pop(mailbox: *mut c_void, event: *mut NativeEvent) -> bool;
    fn audio_service_process_native_event(service: *mut c_void, event: *const NativeEvent);
}

static STARTED: AtomicBool = AtomicBool::new(false);
static UI_TICKS: AtomicU32 = AtomicU32::new(0);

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

/// ISR path: hand one event to the existing single-producer mailbox. No C
/// producer is rewired to this entry in step 3.
#[no_mangle]
pub extern "C" fn ap510_rtic_post_event(event: *const NativeEvent) -> bool {
    if event.is_null() {
        return false;
    }
    unsafe { native_mailbox_push_from_isr(system_tasks_native_mailbox(), event) }
}

/// Accumulate UI ticks for the later leafOS hand-over; no timer is claimed.
#[no_mangle]
pub extern "C" fn ap510_rtic_ui_tick(ticks: u32) {
    UI_TICKS.fetch_add(ticks, Ordering::SeqCst);
}

/// Drain one event and dispatch it through the existing C audio service.
/// Shared by the hardware task and the host round-trip test.
pub fn drain_native_once() -> u32 {
    let mut event = NativeEvent {
        type_: 0,
        channel: 0,
        frames: 0,
        buffer: 0,
        timestamp: 0,
    };
    if unsafe { native_mailbox_pop(ap510_rtic_native_mailbox(), &mut event) } {
        unsafe { audio_service_process_native_event(system_tasks_audio_service(), &event) };
        1
    } else {
        0
    }
}

/// Test/observability helpers; no C entry point is added for these.
pub fn started() -> bool {
    STARTED.load(Ordering::SeqCst)
}

pub fn ui_ticks() -> u32 {
    UI_TICKS.load(Ordering::SeqCst)
}
