//! The RTIC 2 hardware tasks. No software tasks, no dispatchers, no futures.
//!
//! Final sources (docs/RTIC_ADR.md): the SysTick **exception** owns the
//! 30 Hz UI cadence, `am_stimer_cmpr0_isr` (IRQ 100) owns the 250 ms library
//! cadence, and `am_software3_isr` (IRQ 95) is pended once per USB completion.
//! `am_software0_isr` (IRQ 92) remains the native-mailbox hand-off. Step 5a's
//! tick-divider pends on SOFTWARE1/SOFTWARE2 are gone.
//!
//! RTIC 2.4.0 binds exceptions with `#[task(binds = SysTick, ...)]`: the pinned
//! macro crate recognises `SysTick` in `is_exception`
//! (`rtic-macros-2.4.0/src/codegen/bindings/cortex.rs:17-29`) and emits a
//! `#[no_mangle] unsafe fn SysTick()` hardware handler
//! (`src/codegen/hardware_tasks.rs:20-52`). No executor is generated.
//!
//! The vendors' startup declares the external handlers weak-aliased to
//! `am_default_isr` (`vendor/startup/startup_gcc.c:141-144, :327-330`); the
//! strong symbols here become their vector targets once linked. SysTick's
//! vector is redirected to the generated `SysTick` handler by the link-time
//! wrap in CMakeLists.txt because the vendor startup declares a weak
//! `SysTick_Handler` alias.

use rtic::export::interrupt::InterruptNumber;

pub mod device {
    use super::InterruptNumber;

    pub const NVIC_PRIO_BITS: u8 = 4;

    #[derive(Clone, Copy)]
    pub enum interrupt {
        am_software0_isr,
        am_stimer_cmpr0_isr,
        am_software3_isr,
    }

    unsafe impl InterruptNumber for interrupt {
        fn number(self) -> u16 {
            match self {
                interrupt::am_software0_isr => crate::ffi::NATIVE_IRQ,
                interrupt::am_stimer_cmpr0_isr => 100,
                interrupt::am_software3_isr => crate::ffi::USB_IRQ,
            }
        }
    }
}

#[rtic::app(device = crate::tasks::device, peripherals = false)]
mod app {
    #[shared]
    struct Shared {
        drained: u32,
        processed: u32,
    }

    #[local]
    struct Local {}

    #[init]
    fn init(_: init::Context) -> (Shared, Local) {
        (Shared { drained: 0, processed: 0 }, Local {})
    }

    #[task(binds = am_software0_isr, priority = 6, shared = [drained, processed])]
    fn native(mut cx: native::Context) {
        // One pend drains every queued event in mailbox order, then makes
        // exactly ONE bounded decode call (integration 3). The I2S ISR is the
        // only producer of these events; no fourth timer or software task is
        // added for audio. Counters are still updated inside the same strict
        // LIFO lock pair.
        cx.shared.drained.lock(|drained| {
            cx.shared.processed.lock(|processed| {
                let count = crate::ffi::native_task_body();
                *drained += count;
                *processed += count;
            });
        });
    }

    /// One SysTick exception == one UI tick. The period is configured in C
    /// from `creative_runtime_ui_frame_period_ms()`; the frame counter stays
    /// in Rust static state and `ui_source_tick()` stays C.
    #[task(binds = SysTick, priority = 5)]
    fn ui(_: ui::Context) {
        crate::ffi::ui_task_body();
    }

    /// Ambiq STimer compare0 at 250 ms. The C HAL accessor owns the period;
    /// the task clears/re-arms through the public HAL and calls the existing
    /// `usb_medium_service()` handshake. No service logic is copied.
    #[task(binds = am_stimer_cmpr0_isr, priority = 2)]
    fn library(_: library::Context) {
        crate::ffi::library_task_body();
    }

    /// USB completion: pended by `__wrap_am_usb_isr` after the vendored DCD
    /// handler has run. Calls `usb_msc_task()` and nothing else.
    #[task(binds = am_software3_isr, priority = 4)]
    fn usb(_: usb::Context) {
        crate::ffi::usb_task_body();
    }
}
