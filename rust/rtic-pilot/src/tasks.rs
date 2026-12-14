//! The RTIC 2 hardware task. No software tasks, no dispatchers, no futures.
//!
//! `SOFTWARE0` (IRQ 92) is unused by the C image: the vendor startup declares
//! `am_software0_isr` weak-aliased to `am_default_isr`, so the strong symbol
//! generated here becomes the vector target once the line is pended. RTIC
//! derives the BASEPRI ceilings from the static priorities below; the two
//! locks are nested in strict LIFO order.

use rtic::export::interrupt::InterruptNumber;

pub mod device {
    use super::InterruptNumber;

    pub const NVIC_PRIO_BITS: u8 = 4;

    #[derive(Clone, Copy)]
    pub enum interrupt {
        am_software0_isr,
    }

    unsafe impl InterruptNumber for interrupt {
        fn number(self) -> u16 {
            92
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
}
