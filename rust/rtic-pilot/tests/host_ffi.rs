//! Host round-trip for the C ABI: the Rust bridge is linked with C stubs that
//! reproduce the signatures of src/native_mailbox.c and src/audio_service.c.
//! The NVIC-bound task itself is ARM-only and is checked by `cargo check`.

use std::ffi::c_void;
use std::sync::atomic::{AtomicU32, Ordering};

use ap510_rtic_pilot::ffi::{self, NativeEvent};

const CAPACITY: usize = 32;

#[repr(C)]
struct TestMailbox {
    events: [NativeEvent; CAPACITY],
    write_index: u32,
    read_index: u32,
    dropped: u32,
}

const fn zero_event() -> NativeEvent {
    NativeEvent {
        type_: 0,
        channel: 0,
        frames: 0,
        buffer: 0,
        timestamp: 0,
    }
}

static mut MAILBOX: TestMailbox = TestMailbox {
    events: [zero_event(); CAPACITY],
    write_index: 0,
    read_index: 0,
    dropped: 0,
};
static DISPATCHES: AtomicU32 = AtomicU32::new(0);

#[no_mangle]
extern "C" fn system_tasks_native_mailbox() -> *mut c_void {
    (&raw mut MAILBOX).cast()
}

#[no_mangle]
extern "C" fn system_tasks_audio_service() -> *mut c_void {
    // Opaque token: the stub below only counts dispatches.
    1usize as *mut c_void
}

#[no_mangle]
extern "C" fn native_mailbox_push_from_isr(
    mailbox: *mut c_void,
    event: *const NativeEvent,
) -> bool {
    if mailbox.is_null() || event.is_null() {
        return false;
    }
    unsafe {
        let mailbox = &mut *(mailbox as *mut TestMailbox);
        if mailbox.write_index.wrapping_sub(mailbox.read_index) as usize >= CAPACITY {
            mailbox.dropped += 1;
            return false;
        }
        let slot = (mailbox.write_index as usize) & (CAPACITY - 1);
        mailbox.events[slot] = *event;
        mailbox.write_index = mailbox.write_index.wrapping_add(1);
    }
    true
}

#[no_mangle]
extern "C" fn native_mailbox_pop(mailbox: *mut c_void, event: *mut NativeEvent) -> bool {
    if mailbox.is_null() || event.is_null() {
        return false;
    }
    unsafe {
        let mailbox = &mut *(mailbox as *mut TestMailbox);
        if mailbox.read_index == mailbox.write_index {
            return false;
        }
        let slot = (mailbox.read_index as usize) & (CAPACITY - 1);
        *event = mailbox.events[slot];
        mailbox.read_index = mailbox.read_index.wrapping_add(1);
    }
    true
}

#[no_mangle]
extern "C" fn audio_service_process_native_event(_service: *mut c_void, event: *const NativeEvent) {
    assert!(!event.is_null());
    DISPATCHES.fetch_add(1, Ordering::SeqCst);
}

#[test]
fn native_event_round_trip() {
    assert!(ffi::ap510_rtic_start());
    assert!(ffi::started());

    let event = NativeEvent {
        type_: 1,
        channel: 2,
        frames: 128,
        buffer: 0x2000_1000,
        timestamp: 42,
    };
    assert!(ffi::ap510_rtic_post_event(&event));

    // The C-visible accessor must return the same one mailbox.
    let mailbox = ffi::ap510_rtic_native_mailbox();
    assert!(!mailbox.is_null());
    let mut popped = zero_event();
    assert!(native_mailbox_pop(mailbox, &mut popped));
    assert_eq!(popped, event);

    // The Rust task body drains one event through the existing C service.
    assert!(ffi::ap510_rtic_post_event(&event));
    assert_eq!(ffi::drain_native_once(), 1);
    assert_eq!(DISPATCHES.load(Ordering::SeqCst), 1);
    assert_eq!(ffi::drain_native_once(), 0);

    ffi::ap510_rtic_ui_tick(7);
    assert_eq!(ffi::ui_ticks(), 7);
}
