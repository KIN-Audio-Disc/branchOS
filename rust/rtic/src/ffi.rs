//! C ABI seam for the RTIC hardware-task runtime.
//!
//! Every call into C goes through the existing headers and is resolved by the
//! existing C objects. `native_mailbox_t` stays opaque here: the C mailbox and
//! its single-producer rule remain the authority (`src/native_mailbox.h`).
//! The four final C call-ins are `ap510_rtic_start`,
//! `ap510_rtic_native_mailbox`, `ap510_rtic_post_event` and
//! `ap510_rtic_usb_event`. Step 5a's tick-hook call-in is gone: there is no
//! tick hook and no divider (docs/RTIC_ADR.md). Integration 3 adds one
//! bounded C call target, `system_tasks_audio_decode`, to the existing native
//! IRQ 92 hand-off — not a fifth cadence.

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
/// `vendor/startup/startup_gcc.c:327-330`. The SOFTWARE3 handler is
/// weak-aliased to `am_default_isr` there (`:144`) and has no strong C
/// definition, so the Rust task becomes its vector target.
pub const NATIVE_IRQ: u16 = 92;
pub const USB_IRQ: u16 = 95;

/// `AM_HAL_STIMER_INT_COMPAREA` from `am_hal_stimer.h:86` is
/// `STIMER_STMINTSTAT_COMPAREA_Msk`, bit 0 on Apollo510L
/// (`vendor/ambiq-sdk-5.2.0/CMSIS/AmbiqMicro/Include/apollo510L.h:42006`).
pub const STIMER_INT_COMPAREA: u32 = 0x1;
/// `AM_HAL_STIMER_XTAL_32KHZ`: the clock configured by C at boot.
pub const STIMER_TICKS_PER_SECOND: u32 = 32768;
/// `AM_HAL_STIMER_MIN_DELTA` (`am_hal_stimer.h:152`).
pub const STIMER_MIN_DELTA: u32 = 4;

unsafe extern "C" {
    fn system_tasks_native_mailbox() -> *mut c_void;
    fn system_tasks_audio_service() -> *mut c_void;
    fn native_mailbox_push_from_isr(mailbox: *mut c_void, event: *const NativeEvent) -> bool;
    fn native_mailbox_pop(mailbox: *mut c_void, event: *mut NativeEvent) -> bool;
    fn audio_service_process_native_event(service: *mut c_void, event: *const NativeEvent);
    fn ui_source_tick(frame_number: u32);
    fn system_tasks_library_period_ms() -> u32;
    fn usb_medium_service();
    fn usb_msc_task();
    fn system_tasks_ble_housekeeping();
    fn system_tasks_usb_poll();
    fn system_tasks_audio_decode();
    fn am_hal_stimer_int_clear(ui32_interrupt: u32);
    fn am_hal_stimer_compare_delta_set(ui32_cmpr_instance: u32, ui32_delta: u32) -> u32;
}

static STARTED: AtomicBool = AtomicBool::new(false);
static UI_FRAMES: AtomicU32 = AtomicU32::new(0);
static LIBRARY_CALLS: AtomicU32 = AtomicU32::new(0);
static USB_CALLS: AtomicU32 = AtomicU32::new(0);
static BLE_POLLS: AtomicU32 = AtomicU32::new(0);
static CDC_POLLS: AtomicU32 = AtomicU32::new(0);
static AUDIO_DECODES: AtomicU32 = AtomicU32::new(0);

/// Pend the RTIC-bound `am_software0_isr` / `am_software3_isr` through RTIC's
/// supported pend API. In RTIC 2.4.0 `rtic::pend` is re-exported from
/// `export` (`src/lib.rs:47`) and calls `cortex_m::peripheral::NVIC::pend`
/// (`src/export/cortex_common.rs:13-17`).
#[cfg(all(target_arch = "arm", target_os = "none"))]
fn pend_nvic(irq: u16) {
    use crate::tasks::device::interrupt;

    let line = match irq {
        NATIVE_IRQ => interrupt::am_software0_isr,
        USB_IRQ => interrupt::am_software3_isr,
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

/// Install the bridge. The C path still owns boot; this only records that the
/// C mailbox exists. It does not pend an RTIC IRQ or add a second
/// producer/consumer to the mailbox.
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

/// Final USB source: `__wrap_am_usb_isr` runs the vendored DCD handler first,
/// then calls this entry; one call pends one `am_software3_isr` hardware task
/// and nothing else. There is no 1 kHz poll and no legacy scheduler `usb_task`.
#[no_mangle]
pub extern "C" fn ap510_rtic_usb_event() {
    pend_nvic(USB_IRQ);
}

/// The SysTick exception's RTIC task body. The frame counter is Rust static
/// state; the frame contents stay in the C UI source. Called directly by the
/// exception-bound task (no pend and no divider).
pub fn ui_task_body() -> u32 {
    let frame_number = UI_FRAMES.fetch_add(1, Ordering::SeqCst);
    unsafe { ui_source_tick(frame_number) };
    frame_number
}

/// The STimer compare0 RTIC task body. Clear the compare interrupt exactly as
/// the HAL requires, re-arm from the C-owned period through the HAL's public
/// API, then call the existing ownership handshake. No service logic is
/// copied and no STimer register is touched here.
pub fn library_task_body() {
    unsafe { am_hal_stimer_int_clear(STIMER_INT_COMPAREA) };
    let period_ms = unsafe { system_tasks_library_period_ms() };
    let mut delta = (period_ms.wrapping_mul(STIMER_TICKS_PER_SECOND)) / 1000;
    if delta < STIMER_MIN_DELTA {
        delta = STIMER_MIN_DELTA;
    }
    unsafe { am_hal_stimer_compare_delta_set(0, delta) };
    unsafe { usb_medium_service() };
    // The 4 Hz housekeeping source is the ONLY BLE poller. One compare0 IRQ
    // means one bounded poll pass; no new timer is armed for the radio.
    unsafe { system_tasks_ble_housekeeping() };
    BLE_POLLS.fetch_add(1, Ordering::SeqCst);
    LIBRARY_CALLS.fetch_add(1, Ordering::SeqCst);
}

/// The USB hardware task body: one `tud_task()` pass and one bounded CDC
/// FIFO drain, both from the existing USB completion pend (IRQ 95).
pub fn usb_task_body() {
    unsafe { usb_msc_task() };
    unsafe { system_tasks_usb_poll() };
    USB_CALLS.fetch_add(1, Ordering::SeqCst);
    CDC_POLLS.fetch_add(1, Ordering::SeqCst);
}

/// Number of bounded BLE/CDC poll passes; observability only, never a cadence.
pub fn ble_polls() -> u32 {
    BLE_POLLS.load(Ordering::SeqCst)
}

pub fn cdc_polls() -> u32 {
    CDC_POLLS.load(Ordering::SeqCst)
}

/// The native (I2S hand-off) hardware task body: one drain of the existing
/// mailbox and exactly one bounded decode call. dr_mp3 is capped at
/// AUDIO_PLAYER_BUFFER_FRAMES frames per call (src/audio_player.h) and the
/// codec write is the non-blocking I2S ring write; no loop, timer, pend or
/// software task is added here.
pub fn native_task_body() -> u32 {
    let count = drain_native_all();
    // A hand-off is the authority: an empty pend is not a decode request.
    // One pend with at least one event gets exactly one bounded decode; no
    // event means no decode and no second cadence.
    if count > 0 {
        // The native RTIC task reaches the DSP engine facade through the C
        // audio owner (system_tasks_audio_decode -> audio_player_task ->
        // dsp_engine_gain_stereo_f32); Rust decodes and gains nothing itself.
        unsafe { system_tasks_audio_decode() };
        AUDIO_DECODES.fetch_add(1, Ordering::SeqCst);
    }
    count
}

/// Count of bounded decode calls; observability only, never a cadence.
pub fn audio_decodes() -> u32 {
    AUDIO_DECODES.load(Ordering::SeqCst)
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

pub fn ui_frames() -> u32 {
    UI_FRAMES.load(Ordering::SeqCst)
}

pub fn library_calls() -> u32 {
    LIBRARY_CALLS.load(Ordering::SeqCst)
}

pub fn usb_calls() -> u32 {
    USB_CALLS.load(Ordering::SeqCst)
}

/// Host-test-only reset. Never compiled into the image.
#[cfg(not(all(target_arch = "arm", target_os = "none")))]
pub fn reset_for_host_tests() {
    UI_FRAMES.store(0, Ordering::SeqCst);
    LIBRARY_CALLS.store(0, Ordering::SeqCst);
    USB_CALLS.store(0, Ordering::SeqCst);
    BLE_POLLS.store(0, Ordering::SeqCst);
    CDC_POLLS.store(0, Ordering::SeqCst);
    AUDIO_DECODES.store(0, Ordering::SeqCst);
}
