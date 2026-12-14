//! Host round-trip for the C ABI: the Rust bridge is linked with C stubs that
//! reproduce the signatures of src/native_mailbox.c, src/audio_service.c,
//! src/ui_source.c, src/usb_medium.c and the two cadence accessors.
//! The NVIC pend is faked and counted per IRQ line here; the NVIC-bound tasks
//! themselves are ARM-only and are checked by `cargo check`.

use std::ffi::c_void;
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::Mutex;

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
static PUSH_ATTEMPTS: AtomicU32 = AtomicU32::new(0);
static POP_ATTEMPTS: AtomicU32 = AtomicU32::new(0);
static DISPATCH_COUNT: AtomicU32 = AtomicU32::new(0);
static NATIVE_PENDS: AtomicU32 = AtomicU32::new(0);
static UI_PENDS: AtomicU32 = AtomicU32::new(0);
static LIBRARY_PENDS: AtomicU32 = AtomicU32::new(0);
static UNEXPECTED_PENDS: AtomicU32 = AtomicU32::new(0);
static UI_DISPATCHES: AtomicU32 = AtomicU32::new(0);
static LAST_UI_FRAME: AtomicU32 = AtomicU32::new(0);
static LIBRARY_SERVICES: AtomicU32 = AtomicU32::new(0);
// Host mirrors of the C cadence authorities; changing them must change the
// Rust divider, which proves Rust holds no second hardcoded cadence.
static UI_PERIOD_MS: AtomicU32 = AtomicU32::new(1000 / 30);
static LIBRARY_PERIOD_MS: AtomicU32 = AtomicU32::new(250);
// ffi's divider state is global; serialise the two tests around it.
static TEST_LOCK: Mutex<()> = Mutex::new(());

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
/// pend request on one proved IRQ line; no NVIC hardware is touched.
#[no_mangle]
extern "C" fn ap510_rtic_host_pend_nvic(irq: u16) {
    match irq {
        ffi::NATIVE_IRQ => {
            NATIVE_PENDS.fetch_add(1, Ordering::SeqCst);
        }
        ffi::UI_IRQ => {
            UI_PENDS.fetch_add(1, Ordering::SeqCst);
        }
        ffi::LIBRARY_IRQ => {
            LIBRARY_PENDS.fetch_add(1, Ordering::SeqCst);
        }
        _ => {
            UNEXPECTED_PENDS.fetch_add(1, Ordering::SeqCst);
        }
    }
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

#[no_mangle]
extern "C" fn ui_source_tick(frame_number: u32) {
    UI_DISPATCHES.fetch_add(1, Ordering::SeqCst);
    LAST_UI_FRAME.store(frame_number, Ordering::SeqCst);
}

#[no_mangle]
extern "C" fn creative_runtime_ui_frame_period_ms() -> u32 {
    UI_PERIOD_MS.load(Ordering::SeqCst)
}

#[no_mangle]
extern "C" fn system_tasks_library_period_ms() -> u32 {
    LIBRARY_PERIOD_MS.load(Ordering::SeqCst)
}

#[no_mangle]
extern "C" fn usb_medium_service() {
    LIBRARY_SERVICES.fetch_add(1, Ordering::SeqCst);
}

#[test]
fn native_hand_over_posts_pends_and_drains_to_empty() {
    let _guard = TEST_LOCK.lock().unwrap();
    ffi::reset_for_host_tests();
    assert!(ffi::ap510_rtic_start());
    assert!(ffi::started());

    // The bridge and the C accessor name the very same single mailbox: no
    // second producer queue and no second consumer queue exist in this test.
    let mailbox = ffi::ap510_rtic_native_mailbox();
    assert_eq!(mailbox, system_tasks_native_mailbox());

    let p0 = NATIVE_PENDS.load(Ordering::SeqCst);
    let s0 = PUSH_ATTEMPTS.load(Ordering::SeqCst);
    let d0 = DISPATCH_COUNT.load(Ordering::SeqCst);
    let pop0 = POP_ATTEMPTS.load(Ordering::SeqCst);

    // Every accepted event is pushed once and pends the NVIC line once.
    for i in 0..CAPACITY {
        assert!(ffi::ap510_rtic_post_event(&event_for(i)));
    }
    assert_eq!(PUSH_ATTEMPTS.load(Ordering::SeqCst) - s0, CAPACITY as u32);
    assert_eq!(NATIVE_PENDS.load(Ordering::SeqCst) - p0, CAPACITY as u32);

    // A full mailbox refuses the push: the refusal is reported and no pend
    // is attempted for it.
    assert!(!ffi::ap510_rtic_post_event(&event_for(CAPACITY)));
    assert_eq!(PUSH_ATTEMPTS.load(Ordering::SeqCst) - s0, CAPACITY as u32 + 1);
    assert_eq!(NATIVE_PENDS.load(Ordering::SeqCst) - p0, CAPACITY as u32);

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
    assert_eq!(UNEXPECTED_PENDS.load(Ordering::SeqCst), 0);
}

#[test]
fn tick_dividers_pend_only_on_boundaries_and_dispatch_once() {
    let _guard = TEST_LOCK.lock().unwrap();
    assert!(ffi::ap510_rtic_start());
    UI_PERIOD_MS.store(1000 / 30, Ordering::SeqCst); // 33, from the C accessor
    LIBRARY_PERIOD_MS.store(250, Ordering::SeqCst);
    ffi::reset_for_host_tests();

    let ui0 = UI_PENDS.load(Ordering::SeqCst);
    let lib0 = LIBRARY_PENDS.load(Ordering::SeqCst);
    let dispatch0 = UI_DISPATCHES.load(Ordering::SeqCst);

    // 32 one-millisecond ticks: no UI pend, no library pend, no dispatch.
    for _ in 0..32 {
        ffi::ap510_rtic_tick_1ms(1);
    }
    assert_eq!(UI_PENDS.load(Ordering::SeqCst) - ui0, 0);
    assert_eq!(LIBRARY_PENDS.load(Ordering::SeqCst) - lib0, 0);
    assert_eq!(ffi::ui_ticks(), 32);
    assert_eq!(ffi::ui_phase(), 32);
    assert_eq!(ffi::ui_frames(), 0);
    assert_eq!(UI_DISPATCHES.load(Ordering::SeqCst) - dispatch0, 0);

    // The 33rd tick is the boundary: one pend, phase wraps, still no dispatch
    // until the host executes the pended hardware task body once.
    ffi::ap510_rtic_tick_1ms(1);
    assert_eq!(UI_PENDS.load(Ordering::SeqCst) - ui0, 1);
    assert_eq!(LIBRARY_PENDS.load(Ordering::SeqCst) - lib0, 0);
    assert_eq!(ffi::ui_ticks(), 33);
    assert_eq!(ffi::ui_phase(), 0);
    assert_eq!(UI_DISPATCHES.load(Ordering::SeqCst) - dispatch0, 0);
    assert_eq!(ffi::ui_task_body(), 0);
    assert_eq!(ffi::ui_frames(), 1);
    assert_eq!(LAST_UI_FRAME.load(Ordering::SeqCst), 0);
    assert_eq!(UI_DISPATCHES.load(Ordering::SeqCst) - dispatch0, 1);

    // The next 32 ticks are intermediate again; tick 66 is the next pend.
    for _ in 0..32 {
        ffi::ap510_rtic_tick_1ms(1);
    }
    assert_eq!(UI_PENDS.load(Ordering::SeqCst) - ui0, 1);
    assert_eq!(UI_DISPATCHES.load(Ordering::SeqCst) - dispatch0, 1);
    ffi::ap510_rtic_tick_1ms(1);
    assert_eq!(UI_PENDS.load(Ordering::SeqCst) - ui0, 2);
    assert_eq!(ffi::ui_task_body(), 1);
    assert_eq!(ffi::ui_frames(), 2);
    assert_eq!(UI_DISPATCHES.load(Ordering::SeqCst) - dispatch0, 2);

    // Library: 249 ticks do nothing, tick 250 pends once, one body run calls
    // the existing usb_medium_service() stub exactly once.
    ffi::reset_for_host_tests();
    let lib0 = LIBRARY_PENDS.load(Ordering::SeqCst);
    for _ in 0..249 {
        ffi::ap510_rtic_tick_1ms(1);
    }
    assert_eq!(LIBRARY_PENDS.load(Ordering::SeqCst) - lib0, 0);
    assert_eq!(ffi::library_phase(), 249);
    assert_eq!(LIBRARY_SERVICES.load(Ordering::SeqCst), 0);
    ffi::ap510_rtic_tick_1ms(1);
    assert_eq!(LIBRARY_PENDS.load(Ordering::SeqCst) - lib0, 1);
    assert_eq!(ffi::library_phase(), 0);
    assert_eq!(ffi::library_ticks(), 250);
    assert_eq!(LIBRARY_SERVICES.load(Ordering::SeqCst), 0);
    ffi::library_task_body();
    assert_eq!(LIBRARY_SERVICES.load(Ordering::SeqCst), 1);
    assert_eq!(ffi::library_calls(), 1);

    // The periods really come from the C accessors: change them on the C side
    // and the boundaries move without touching Rust.
    UI_PERIOD_MS.store(9, Ordering::SeqCst);
    LIBRARY_PERIOD_MS.store(1000, Ordering::SeqCst);
    ffi::reset_for_host_tests();
    let ui0 = UI_PENDS.load(Ordering::SeqCst);
    for _ in 0..8 {
        ffi::ap510_rtic_tick_1ms(1);
    }
    assert_eq!(UI_PENDS.load(Ordering::SeqCst) - ui0, 0);
    ffi::ap510_rtic_tick_1ms(1);
    assert_eq!(UI_PENDS.load(Ordering::SeqCst) - ui0, 1);
    assert_eq!(ffi::ui_task_body(), 0);

    UI_PERIOD_MS.store(1000, Ordering::SeqCst);
    LIBRARY_PERIOD_MS.store(4, Ordering::SeqCst);
    ffi::reset_for_host_tests();
    let lib0 = LIBRARY_PENDS.load(Ordering::SeqCst);
    for _ in 0..3 {
        ffi::ap510_rtic_tick_1ms(1);
    }
    assert_eq!(LIBRARY_PENDS.load(Ordering::SeqCst) - lib0, 0);
    ffi::ap510_rtic_tick_1ms(1);
    assert_eq!(LIBRARY_PENDS.load(Ordering::SeqCst) - lib0, 1);
    ffi::library_task_body();
    assert_eq!(LIBRARY_SERVICES.load(Ordering::SeqCst), 2);

    assert_eq!(UNEXPECTED_PENDS.load(Ordering::SeqCst), 0);
}
