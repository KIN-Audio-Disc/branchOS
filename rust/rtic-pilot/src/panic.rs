//! Minimal panic handler. Fault parity with the C path is an owner-deferred
//! fork in `docs/RTIC_PILOT_ADR.md`; do not invent a fault policy here.

#[panic_handler]
fn panic(_info: &core::panic::PanicInfo<'_>) -> ! {
    loop {
        core::hint::spin_loop();
    }
}
