//! The RTIC 2 hardware tasks. No software tasks, no dispatchers, no futures.
//!
//! `SOFTWARE0/1/2` (IRQs 92/93/94) are unused by the C image: the vendor
//! startup declares each handler weak-aliased to `am_default_isr`
//! (`vendor/startup/startup_gcc.c:141-143`) and lists them at `:327-329`.
//! The strong symbols generated here become the vector targets once a line is
//! pended. RTIC derives the BASEPRI ceilings from the static priorities below;
//! the native task's two locks are nested in strict LIFO order.

use rtic::export::interrupt::InterruptNumber;

pub mod device {
    use super::InterruptNumber;

    pub const NVIC_PRIO_BITS: u8 = 4;

    #[derive(Clone, Copy)]
    pub enum interrupt {
        am_software0_isr,
        am_software1_isr,
        am_software2_isr,
    }

    unsafe impl InterruptNumber for interrupt {
        fn number(self) -> u16 {
            match self {
                interrupt::am_software0_isr => crate::ffi::NATIVE_IRQ,
                interrupt::am_software1_isr => crate::ffi::UI_IRQ,
                interrupt::am_software2_isr => crate::ffi::LIBRARY_IRQ,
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
        // One pend drains every queued event, in mailbox order. Counters are
        // still updated inside the same strict LIFO lock pair.
        cx.shared.drained.lock(|drained| {
            cx.shared.processed.lock(|processed| {
                let count = crate::ffi::drain_native_all();
                *drained += count;
                *processed += count;
            });
        });
    }

    /// Step 5a: pended by the tick bridge once per UI divider boundary. The
    /// frame counter and the `ui_source_tick()` call live in the shared body
    /// so the host FFI test can prove one dispatch per pend without an NVIC.
    #[task(binds = am_software1_isr, priority = 5)]
    fn ui(_: ui::Context) {
        crate::ffi::ui_task_body();
    }

    /// Step 5a: pended by the tick bridge once per 250 ms boundary. The C
    /// service algorithm is not copied; its accessor reads the C period.
    #[task(binds = am_software2_isr, priority = 2)]
    fn library(_: library::Context) {
        crate::ffi::library_task_body();
    }
}
