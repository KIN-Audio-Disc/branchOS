//! Host round-trip for the C ABI: the Rust bridge is linked with C stubs that
//! reproduce the signatures of the owned C accessors and the vendored HAL.
//! The NVIC pend is faked and counted per IRQ line here; the NVIC-bound tasks
//! themselves are ARM-only and are checked by `cargo check`.

use std::ffi::c_void;
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::Mutex;

use ap510_rtic_pilot::ffi::{self, NativeEvent};

const CAPACITY: usize = 32;
// The full-mailbox drain plus the later one-event hand-off each dispatch;
// keep room for both in the recording array.
const DISPATCH_CAPACITY: usize = CAPACITY + 2;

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

/// NATIVE_EVENT_I2S_HALF (src/native_mailbox.h): the one I2S hand-off that
/// authorises a bounded decode in the native hardware task.
fn i2s_half_event() -> NativeEvent {
    NativeEvent {
        type_: 1,
        channel: 0,
        frames: 128,
        buffer: 0x2000_2000,
        timestamp: 7,
    }
}

static mut MAILBOX: TestMailbox = TestMailbox {
    events: [zero_event(); CAPACITY],
    write_index: 0,
    read_index: 0,
    dropped: 0,
};
// Dispatch order is recorded in caller storage; no allocator is involved.
static mut DISPATCHED: [NativeEvent; DISPATCH_CAPACITY] = [zero_event(); DISPATCH_CAPACITY];
static PUSH_ATTEMPTS: AtomicU32 = AtomicU32::new(0);
static POP_ATTEMPTS: AtomicU32 = AtomicU32::new(0);
static DISPATCH_COUNT: AtomicU32 = AtomicU32::new(0);
static NATIVE_PENDS: AtomicU32 = AtomicU32::new(0);
static USB_PENDS: AtomicU32 = AtomicU32::new(0);
static UNEXPECTED_PENDS: AtomicU32 = AtomicU32::new(0);
static UI_DISPATCHES: AtomicU32 = AtomicU32::new(0);
static LAST_UI_FRAME: AtomicU32 = AtomicU32::new(0);
static LIBRARY_SERVICES: AtomicU32 = AtomicU32::new(0);
static USB_TASKS: AtomicU32 = AtomicU32::new(0);
// Bounded transport poll accessors, called once by their owning RTIC task.
static BLE_HOUSEKEEPING: AtomicU32 = AtomicU32::new(0);
static CDC_POLLS_FROM_C: AtomicU32 = AtomicU32::new(0);
// Integration 3: the native hand-off must call exactly one bounded decode.
static AUDIO_DECODES_FROM_C: AtomicU32 = AtomicU32::new(0);
// Host mirrors of the C cadence authority and the HAL's public compares.
static LIBRARY_PERIOD_MS: AtomicU32 = AtomicU32::new(250);
static STIMER_CLEARS: AtomicU32 = AtomicU32::new(0);
static LAST_CLEAR_MASK: AtomicU32 = AtomicU32::new(0);
static STIMER_COMPARES: AtomicU32 = AtomicU32::new(0);
static LAST_COMPARE_INSTANCE: AtomicU32 = AtomicU32::new(u32::MAX);
static LAST_COMPARE_DELTA: AtomicU32 = AtomicU32::new(0);
// ffi's counters are global; serialise tests around them.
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
        ffi::USB_IRQ => {
            USB_PENDS.fetch_add(1, Ordering::SeqCst);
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
    assert!(n < DISPATCH_CAPACITY);
    unsafe { core::ptr::addr_of_mut!(DISPATCHED[n]).write(*event) };
}

#[no_mangle]
extern "C" fn ui_source_tick(frame_number: u32) {
    UI_DISPATCHES.fetch_add(1, Ordering::SeqCst);
    LAST_UI_FRAME.store(frame_number, Ordering::SeqCst);
}

#[no_mangle]
extern "C" fn system_tasks_library_period_ms() -> u32 {
    LIBRARY_PERIOD_MS.load(Ordering::SeqCst)
}

#[no_mangle]
extern "C" fn usb_medium_service() {
    LIBRARY_SERVICES.fetch_add(1, Ordering::SeqCst);
}

#[no_mangle]
extern "C" fn usb_msc_task() {
    USB_TASKS.fetch_add(1, Ordering::SeqCst);
}

/// C-side BLE poll stub: one compare0 IRQ must reach this exactly once.
#[no_mangle]
extern "C" fn system_tasks_ble_housekeeping() {
    BLE_HOUSEKEEPING.fetch_add(1, Ordering::SeqCst);
}

/// C-side CDC poll stub: one USB completion IRQ must reach this exactly once.
#[no_mangle]
extern "C" fn system_tasks_usb_poll() {
    CDC_POLLS_FROM_C.fetch_add(1, Ordering::SeqCst);
}

/// C-side native decode stub: one I2S/native hand-off must reach this exactly
/// once. The image implementation calls audio_player_task(); the host FFI test
/// only counts the call boundary.
#[no_mangle]
extern "C" fn system_tasks_audio_decode() {
    AUDIO_DECODES_FROM_C.fetch_add(1, Ordering::SeqCst);
}

#[no_mangle]
extern "C" fn am_hal_stimer_int_clear(ui32_interrupt: u32) {
    LAST_CLEAR_MASK.store(ui32_interrupt, Ordering::SeqCst);
    STIMER_CLEARS.fetch_add(1, Ordering::SeqCst);
}

#[no_mangle]
extern "C" fn am_hal_stimer_compare_delta_set(ui32_cmpr_instance: u32, ui32_delta: u32) -> u32 {
    LAST_COMPARE_INSTANCE.store(ui32_cmpr_instance, Ordering::SeqCst);
    LAST_COMPARE_DELTA.store(ui32_delta, Ordering::SeqCst);
    STIMER_COMPARES.fetch_add(1, Ordering::SeqCst);
    0 // AM_HAL_STATUS_SUCCESS
}

fn reset_counts() {
    ffi::reset_for_host_tests();
    PUSH_ATTEMPTS.store(0, Ordering::SeqCst);
    POP_ATTEMPTS.store(0, Ordering::SeqCst);
    DISPATCH_COUNT.store(0, Ordering::SeqCst);
    NATIVE_PENDS.store(0, Ordering::SeqCst);
    USB_PENDS.store(0, Ordering::SeqCst);
    UNEXPECTED_PENDS.store(0, Ordering::SeqCst);
    UI_DISPATCHES.store(0, Ordering::SeqCst);
    LAST_UI_FRAME.store(0, Ordering::SeqCst);
    LIBRARY_SERVICES.store(0, Ordering::SeqCst);
    USB_TASKS.store(0, Ordering::SeqCst);
    BLE_HOUSEKEEPING.store(0, Ordering::SeqCst);
    CDC_POLLS_FROM_C.store(0, Ordering::SeqCst);
    AUDIO_DECODES_FROM_C.store(0, Ordering::SeqCst);
    STIMER_CLEARS.store(0, Ordering::SeqCst);
    LAST_CLEAR_MASK.store(0, Ordering::SeqCst);
    STIMER_COMPARES.store(0, Ordering::SeqCst);
    LAST_COMPARE_INSTANCE.store(u32::MAX, Ordering::SeqCst);
    LAST_COMPARE_DELTA.store(0, Ordering::SeqCst);
}

#[test]
fn native_hand_over_posts_pends_and_drains_to_empty() {
    let _guard = TEST_LOCK.lock().unwrap();
    reset_counts();
    assert!(ffi::ap510_rtic_start());
    assert!(ffi::started());

    // The bridge and the C accessor name the very same single mailbox: no
    // second producer queue and no second consumer queue exist in this test.
    let mailbox = ffi::ap510_rtic_native_mailbox();
    assert_eq!(mailbox, system_tasks_native_mailbox());

    // Every accepted event is pushed once and pends the NVIC line once.
    for i in 0..CAPACITY {
        assert!(ffi::ap510_rtic_post_event(&event_for(i)));
    }
    assert_eq!(PUSH_ATTEMPTS.load(Ordering::SeqCst), CAPACITY as u32);
    assert_eq!(NATIVE_PENDS.load(Ordering::SeqCst), CAPACITY as u32);

    // A full mailbox refuses the push: no pend is attempted for it.
    assert!(!ffi::ap510_rtic_post_event(&event_for(CAPACITY)));
    assert_eq!(PUSH_ATTEMPTS.load(Ordering::SeqCst), CAPACITY as u32 + 1);
    assert_eq!(NATIVE_PENDS.load(Ordering::SeqCst), CAPACITY as u32);

    // One drain empties the queue in FIFO order, with exactly one extra pop
    // that observes emptiness — no polling or second consumer.
    assert_eq!(ffi::drain_native_all(), CAPACITY as u32);
    assert_eq!(DISPATCH_COUNT.load(Ordering::SeqCst), CAPACITY as u32);
    assert_eq!(POP_ATTEMPTS.load(Ordering::SeqCst), CAPACITY as u32 + 1);
    for i in 0..CAPACITY {
        assert_eq!(unsafe { DISPATCHED[i] }, event_for(i));
    }
    assert_eq!(ffi::drain_native_all(), 0);
    assert_eq!(DISPATCH_COUNT.load(Ordering::SeqCst), CAPACITY as u32);

    // A received event still round-trips through the C-visible accessor.
    let event = event_for(0);
    assert!(ffi::ap510_rtic_post_event(&event));
    let mut popped = zero_event();
    assert!(native_mailbox_pop(mailbox, &mut popped));
    assert_eq!(popped, event);
    assert_eq!(ffi::drain_native_all(), 0);
    // Draining alone never decodes: the decode is owned by the native task
    // body, and an empty pend is not a hand-off.
    assert_eq!(AUDIO_DECODES_FROM_C.load(Ordering::SeqCst), 0);
    assert_eq!(ffi::audio_decodes(), 0);
    let pends_before = NATIVE_PENDS.load(Ordering::SeqCst);
    let dispatched_before = DISPATCH_COUNT.load(Ordering::SeqCst);
    let pops_before = POP_ATTEMPTS.load(Ordering::SeqCst);
    assert_eq!(ffi::native_task_body(), 0);
    assert_eq!(POP_ATTEMPTS.load(Ordering::SeqCst), pops_before + 1);
    assert_eq!(DISPATCH_COUNT.load(Ordering::SeqCst), dispatched_before);
    assert_eq!(AUDIO_DECODES_FROM_C.load(Ordering::SeqCst), 0);
    assert_eq!(ffi::audio_decodes(), 0);
    assert_eq!(NATIVE_PENDS.load(Ordering::SeqCst), pends_before);

    // One posted I2S half hand-off pends the native line once, dispatches the
    // event once and calls the existing C decode accessor exactly once.
    let handoff = i2s_half_event();
    assert!(ffi::ap510_rtic_post_event(&handoff));
    assert_eq!(NATIVE_PENDS.load(Ordering::SeqCst), pends_before + 1);
    assert_eq!(ffi::native_task_body(), 1);
    assert_eq!(DISPATCH_COUNT.load(Ordering::SeqCst), dispatched_before + 1);
    assert_eq!(unsafe { DISPATCHED[dispatched_before as usize] }, handoff);
    assert_eq!(AUDIO_DECODES_FROM_C.load(Ordering::SeqCst), 1);
    assert_eq!(ffi::audio_decodes(), 1);

    // A second pend with nothing in the mailbox must not repeat the decode.
    assert_eq!(ffi::native_task_body(), 0);
    assert_eq!(AUDIO_DECODES_FROM_C.load(Ordering::SeqCst), 1);
    assert_eq!(ffi::audio_decodes(), 1);
    assert_eq!(UNEXPECTED_PENDS.load(Ordering::SeqCst), 0);
}

#[test]
fn systick_exception_dispatches_one_ui_frame() {
    let _guard = TEST_LOCK.lock().unwrap();
    reset_counts();
    assert!(ffi::ap510_rtic_start());

    // One SysTick exception runs the bound task once: one ui_source_tick call,
    // one Rust frame counter advance, no pend and no divider state.
    assert_eq!(ffi::ui_task_body(), 0);
    assert_eq!(UI_DISPATCHES.load(Ordering::SeqCst), 1);
    assert_eq!(LAST_UI_FRAME.load(Ordering::SeqCst), 0);
    assert_eq!(ffi::ui_frames(), 1);
    assert_eq!(NATIVE_PENDS.load(Ordering::SeqCst), 0);
    assert_eq!(USB_PENDS.load(Ordering::SeqCst), 0);

    // The next exception advances exactly one frame; the period is configured
    // by C, not by a second Rust divider.
    assert_eq!(ffi::ui_task_body(), 1);
    assert_eq!(UI_DISPATCHES.load(Ordering::SeqCst), 2);
    assert_eq!(LAST_UI_FRAME.load(Ordering::SeqCst), 1);
    assert_eq!(ffi::ui_frames(), 2);
    assert_eq!(UNEXPECTED_PENDS.load(Ordering::SeqCst), 0);
}

#[test]
fn stimer_compare_dispatches_one_library_call() {
    let _guard = TEST_LOCK.lock().unwrap();
    reset_counts();
    LIBRARY_PERIOD_MS.store(250, Ordering::SeqCst);
    assert!(ffi::ap510_rtic_start());

    // One compare0 IRQ clears the HAL interrupt, re-arms compare0 from the
    // C-owned period and calls the existing service exactly once.
    ffi::library_task_body();
    assert_eq!(LAST_CLEAR_MASK.load(Ordering::SeqCst), ffi::STIMER_INT_COMPAREA);
    assert_eq!(STIMER_CLEARS.load(Ordering::SeqCst), 1);
    assert_eq!(LAST_COMPARE_INSTANCE.load(Ordering::SeqCst), 0);
    assert_eq!(LAST_COMPARE_DELTA.load(Ordering::SeqCst), 8192); // 250 ms * 32768
    assert_eq!(STIMER_COMPARES.load(Ordering::SeqCst), 1);
    assert_eq!(LIBRARY_SERVICES.load(Ordering::SeqCst), 1);
    // The 4 Hz library task is the one BLE housekeeping source: one compare
    // IRQ -> one bounded poll pass, never a loop or a second timer.
    assert_eq!(BLE_HOUSEKEEPING.load(Ordering::SeqCst), 1);
    assert_eq!(ffi::ble_polls(), 1);
    assert_eq!(ffi::library_calls(), 1);
    assert_eq!(USB_PENDS.load(Ordering::SeqCst), 0);

    // Moving the C period moves the re-arm without touching Rust.
    LIBRARY_PERIOD_MS.store(100, Ordering::SeqCst);
    ffi::library_task_body();
    assert_eq!(LAST_COMPARE_DELTA.load(Ordering::SeqCst), 3276);
    assert_eq!(LIBRARY_SERVICES.load(Ordering::SeqCst), 2);
    assert_eq!(BLE_HOUSEKEEPING.load(Ordering::SeqCst), 2);
    assert_eq!(ffi::ble_polls(), 2);

    // A zero period is refused by the C setup; the task still uses the HAL's
    // minimum delta rather than writing a compare of zero.
    LIBRARY_PERIOD_MS.store(0, Ordering::SeqCst);
    ffi::library_task_body();
    assert_eq!(LAST_COMPARE_DELTA.load(Ordering::SeqCst), ffi::STIMER_MIN_DELTA);
    assert_eq!(LIBRARY_SERVICES.load(Ordering::SeqCst), 3);
    assert_eq!(BLE_HOUSEKEEPING.load(Ordering::SeqCst), 3);
    LIBRARY_PERIOD_MS.store(250, Ordering::SeqCst);
    assert_eq!(UNEXPECTED_PENDS.load(Ordering::SeqCst), 0);
}

#[test]
fn usb_wrap_pends_once_and_task_calls_usb_msc_once() {
    let _guard = TEST_LOCK.lock().unwrap();
    reset_counts();
    assert!(ffi::ap510_rtic_start());

    // __wrap_am_usb_isr -> one pend, and nothing else in the ISR half.
    ffi::ap510_rtic_usb_event();
    assert_eq!(USB_PENDS.load(Ordering::SeqCst), 1);
    assert_eq!(USB_TASKS.load(Ordering::SeqCst), 0);
    assert_eq!(NATIVE_PENDS.load(Ordering::SeqCst), 0);

    // One pended hardware task runs tud_task() through the existing C service
    // exactly once; it does not clear an STimer or pend another line.
    ffi::usb_task_body();
    assert_eq!(USB_TASKS.load(Ordering::SeqCst), 1);
    // One USB completion -> one bounded CDC FIFO drain, not a polling loop.
    assert_eq!(CDC_POLLS_FROM_C.load(Ordering::SeqCst), 1);
    assert_eq!(ffi::cdc_polls(), 1);
    assert_eq!(ffi::usb_calls(), 1);
    assert_eq!(LIBRARY_SERVICES.load(Ordering::SeqCst), 0);
    assert_eq!(STIMER_CLEARS.load(Ordering::SeqCst), 0);
    assert_eq!(UNEXPECTED_PENDS.load(Ordering::SeqCst), 0);
}

#[test]
fn temporary_tick_hook_entry_is_gone() {
    // Compile-time source inspection: step 5a's bridge must not survive as a
    // fourth cadence authority. Step 7 deleted the scheduler config itself,
    // so the absence check is a runtime path check, not an include_str!.
    const SYSTEM_TASKS: &str = include_str!("../../../src/system_tasks.c");
    const BRIDGE_H: &str = include_str!("../../../rust/rtic-pilot/include/rtic_bridge.h");
    const FFI_RS: &str = include_str!("../src/ffi.rs");
    const KDP_LOCK: &str = include_str!("../../../src/kdp_lock.c");
    const NEMA_MALLOC: &str = include_str!("../../../src/nema_custom_malloc.h");
    const ADAPTER: &str = include_str!("../../../src/cdc_firmware_adapter.c");
    const CMAKE: &str = include_str!("../../../CMakeLists.txt");

    let scheduler_config =
        concat!(env!("CARGO_MANIFEST_DIR"), "/../../config/FreeRTOSConfig.h");
    assert!(!std::path::Path::new(scheduler_config).exists());
    assert!(!SYSTEM_TASKS.contains("vApplicationTickHook"));
    assert!(!SYSTEM_TASKS.contains("vApplicationMallocFailedHook"));
    assert!(!SYSTEM_TASKS.contains("ucHeap"));
    assert!(!BRIDGE_H.contains("ap510_rtic_tick_1ms"));
    assert!(!FFI_RS.contains("ap510_rtic_tick_1ms"));
    assert!(KDP_LOCK.contains("__disable_irq"));
    assert!(!KDP_LOCK.contains("taskENTER_CRITICAL"));
    assert!(NEMA_MALLOC.contains("malloc(size)"));
    assert!(!NEMA_MALLOC.contains("pvPortMalloc"));

    // Integration 1: the poll accessors contain exactly one bounded call each
    // and no blocking loop; the vendored FIFO drains are called from an
    // existing hardware task, never from a new timer or software task.
    assert_eq!(SYSTEM_TASKS.matches("    mini_ble_poll();\n").count(), 1);
    assert_eq!(SYSTEM_TASKS.matches("    ble_mini_host_poll();\n").count(), 1);
    assert_eq!(SYSTEM_TASKS.matches("    usb_cdc_task();\n").count(), 1);
    // Integration 3: one bounded decode accessor, one call to the real player.
    assert_eq!(
        SYSTEM_TASKS.matches("    audio_player_task();\n").count(),
        1
    );
    assert_eq!(SYSTEM_TASKS.matches("void system_tasks_audio_decode(void)").count(), 1);
    assert!(!SYSTEM_TASKS.contains("while (1)"));
    assert!(!SYSTEM_TASKS.contains("while(1)"));

    // Integration 3: the CDC adapter calls the real player API and defines
    // none of it. CMake compiles the one owner into the image and forces the
    // decode symbol past --gc-sections; config/image-symbols.json requires it.
    for duplicate in [
        "void audio_player_init(void)",
        "bool audio_player_load(",
        "bool audio_player_play(void)",
        "void audio_player_stop(void)",
        "void audio_player_pause(void)",
        "void audio_player_resume(void)",
        "bool audio_player_seek(",
        "audio_player_state_t audio_player_state(void)",
        "bool audio_player_info(",
        "void audio_player_set_volume(",
        "uint32_t audio_player_position_ms(void)",
        "void audio_player_task(void)",
    ] {
        assert!(!ADAPTER.contains(duplicate), "duplicate player API: {duplicate}");
    }
    assert!(ADAPTER.contains("audio_player_init();"));
    assert!(ADAPTER.contains("audio_player_stop();"));
    assert!(CMAKE.contains("src/audio_player.c"));
    assert!(CMAKE.contains("-Wl,-u,audio_player_task"));
}
