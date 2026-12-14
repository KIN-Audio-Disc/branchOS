//! Host round-trip for the C ABI: the Rust bridge is linked with C stubs that
//! reproduce the signatures of src/native_mailbox.c and src/audio_service.c.
//! The NVIC pend is faked and counted here; the NVIC-bound task itself is
//! ARM-only and is checked by `cargo check`.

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

fn event_for(i: usize) -> NativeEvent {
    NativeEvent {
        type_: 100 + i as u32,
        channel: i as u8,
        frames: 128,
        buffer: 0x2000_1000 + i,
        timestamp: i as u32,
    }
}

static mut MAILBOX: TestMailbox = TestMailbox {
    events: [zero_event(); CAPACITY],
    write_index: 0,
    read_index: 0,
    dropped: 0,
};
// Dispatch order is recorded in caller storage; no allocator is involved.
static mut DISPATCHED: [NativeEvent; CAPACITY] = [zero_event(); CAPACITY];
static PENDS: AtomicU32 = AtomicU32::new(0);
static PUSH_ATTEMPTS: AtomicU32 = AtomicU32::new(0);
static POP_ATTEMPTS: AtomicU32 = AtomicU32::new(0);
static DISPATCH_COUNT: AtomicU32 = AtomicU32::new(0);

#[no_mangle]
extern "C" fn system_tasks_native_mailbox() -> *mut c_void {
    (&raw mut MAILBOX).cast()
}

#[no_mangle]
extern "C" fn system_tasks_audio_service() -> *mut c_void {
    // Opaque token: the stub below only records dispatches.
    1usize as *mut c_void
}

/// The host stand-in for cortex_m::peripheral::NVIC::pend. One call == one
/// pend request; no NVIC hardware is touched.
#[no_mangle]
extern "C" fn ap510_rtic_host_pend_nvic() {
    PENDS.fetch_add(1, Ordering::SeqCst);
}

#[no_mangle]
extern "C" fn native_mailbox_push_from_isr(
    mailbox: *mut c_void,
    event: *const NativeEvent,
) -> bool {
    PUSH_ATTEMPTS.fetch_add(1, Ordering::SeqCst);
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
    POP_ATTEMPTS.fetch_add(1, Ordering::SeqCst);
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
    let n = DISPATCH_COUNT.fetch_add(1, Ordering::SeqCst) as usize;
    assert!(n < CAPACITY);
    unsafe { core::ptr::addr_of_mut!(DISPATCHED[n]).write(*event) };
}

#[test]
fn native_hand_over_posts_pends_and_drains_to_empty() {
    assert!(ffi::ap510_rtic_start());
    assert!(ffi::started());

    // The bridge and the C accessor name the very same single mailbox: no
    // second producer queue and no second consumer queue exist in this test.
    let mailbox = ffi::ap510_rtic_native_mailbox();
    assert_eq!(mailbox, system_tasks_native_mailbox());

    let p0 = PENDS.load(Ordering::SeqCst);
    let s0 = PUSH_ATTEMPTS.load(Ordering::SeqCst);
    let d0 = DISPATCH_COUNT.load(Ordering::SeqCst);
    let pop0 = POP_ATTEMPTS.load(Ordering::SeqCst);

    // Every accepted event is pushed once and pends the NVIC line once.
    for i in 0..CAPACITY {
        assert!(ffi::ap510_rtic_post_event(&event_for(i)));
    }
    assert_eq!(PUSH_ATTEMPTS.load(Ordering::SeqCst) - s0, CAPACITY as u32);
    assert_eq!(PENDS.load(Ordering::SeqCst) - p0, CAPACITY as u32);

    // A full mailbox refuses the push: the refusal is reported and no pend
    // is attempted for it.
    assert!(!ffi::ap510_rtic_post_event(&event_for(CAPACITY)));
    assert_eq!(PUSH_ATTEMPTS.load(Ordering::SeqCst) - s0, CAPACITY as u32 + 1);
    assert_eq!(PENDS.load(Ordering::SeqCst) - p0, CAPACITY as u32);

    // One drain empties the queue in FIFO order, with exactly one extra pop
    // that observes emptiness — no polling, delay or second consumer.
    assert_eq!(ffi::drain_native_all(), CAPACITY as u32);
    assert_eq!(DISPATCH_COUNT.load(Ordering::SeqCst) - d0, CAPACITY as u32);
    assert_eq!(
        POP_ATTEMPTS.load(Ordering::SeqCst) - pop0,
        CAPACITY as u32 + 1
    );
    for i in 0..CAPACITY {
        assert_eq!(unsafe { DISPATCHED[i] }, event_for(i));
    }
    assert_eq!(ffi::drain_native_all(), 0);
    assert_eq!(DISPATCH_COUNT.load(Ordering::SeqCst) - d0, CAPACITY as u32);

    // A received event still round-trips through the C-visible accessor.
    let event = event_for(0);
    assert!(ffi::ap510_rtic_post_event(&event));
    let mut popped = zero_event();
    assert!(native_mailbox_pop(mailbox, &mut popped));
    assert_eq!(popped, event);
    assert_eq!(ffi::drain_native_all(), 0);

    ffi::ap510_rtic_ui_tick(7);
    assert_eq!(ffi::ui_ticks(), 7);
}
