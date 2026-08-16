# End-to-end test: iPhone ↔ Apollo510D Lite

What you should see: turning the ring in the app moves the cover flow *and* the
small panel at the bottom of the screen — and that panel is not a local copy. It
is the device's own UI, decoded from KDP primitives sent over BLE. Turn the
ring, the device moves its selection, redraws, and the new frame comes back.

The mirror lagging the cover flow by a frame is the round trip being visible.

---

## 1. Flash the device

```bash
cd ~/Desktop/FIRMWARE/KIN_Apollo510D_Lite_Template
make hil-test
```

Expected: `Hardware smoke test: PASS (application and Bluetooth initialized)`.

Flash and check must be one command. The marker the check greps for comes from
`hil_heartbeat` in `src/ble_peripheral.c`, which prints once a second for
`AP510_HIL_HEARTBEAT_COUNT` (10) ticks after `ap510_ble_init()` and then stops
rearming its timer. The boot banners from `main.c` are one-shot and long gone by
the time the viewer attaches. So there is a ten-second window from reset, and
running `make flash` and then typing the SWO command by hand can miss it
entirely — that reports `FAIL: missing SWO success markers` from a board that is
running perfectly. Let `make hil-test` do both.

Flashing on its own, when you do not need the check:

```bash
make flash
```

The SWO harness attaches after boot, so the banner is often missed — that alone
means nothing. `PASS` is the signal.

**Disconnect the debugger before testing BLE.** The J-Link holds the probe and
`pkill -f JLinkGDBServer` is worth running first; a halted core does not advertise.

## 2. Run the app

Open `~/Desktop/THIRST/thirst/thirst.xcodeproj`, select your iPhone, run.

It must be a **real device**. The simulator has no Bluetooth radio, so the app
will build and launch there but sit on `SEARCHING` forever.

## 3. What should happen

| Step | Expect |
|---|---|
| Launch | Status chip reads `SEARCHING` |
| A second or two later | `CONNECTING`, then `LINKED` |
| First connect | iOS asks to pair — **accept** |
| After pairing | Bottom panel fills in, counter starts climbing |
| Drag around the ring | Cover flow turns, haptic per detent |
| Watch the bottom panel | Tiles and the ring dot move to match |
| Tap the centre | Track plays; the device's dot goes white and grows |

Pairing is not a separate step. The command characteristic requires encryption,
so the app's first write triggers the prompt — it sends the track count on
connect specifically to get pairing done before you touch anything.

## 4. If something is wrong

**It never appears in the iOS or macOS Bluetooth settings pane.** Expected, and
not a fault. Those panes list classic Bluetooth devices and BLE peripherals
carrying standard profiles (HID, audio) or already paired; a peripheral whose
only service is a vendor 128-bit UUID is not shown. `AP510DL-BLE` is reachable
from CoreBluetooth the whole time it is missing from Settings. Use the thirst
app, or a scanner such as LightBlue or nRF Connect, to see it. This is also why
pairing happens on the app's first write rather than from Settings — there is
nothing in Settings to tap.

**Stuck on `SEARCHING`.** The device is not advertising. Re-run `make hil-test`
— not the SWO command alone, which cannot pass outside the ten-second window
after reset. Most often a debugger is still attached and holding the core
halted.

A real advertising failure looks different from a missed window: the tenth
heartbeat tick prints `[HIL] FAIL: BLE advertising timeout hci_tx=... hci_rx=...`
and the harness reports that text back to you. Silence means you attached late.

**`NO PERMISSION`.** Settings → Privacy & Security → Bluetooth → enable for
thirst.

**`LINKED` but the panel stays `WAITING`.** Notifications are subscribed but no
frame completed. Check the device is rendering:

```
frames = g_frame_count            in app_runtime.c
kdp    = g_stream.transport.frames_submitted
```

If `frames` is climbing and `kdp_submitted` matches, the device is fine and the
problem is on the phone side.

**`WRITE REFUSED`.** The pairing prompt was declined. Forget the device in iOS
Bluetooth settings and reconnect.

**Cover flow moves, panel does not.** The uplink works and the downlink does
not. `frames_dropped` climbing fast while connected means the renderer is
outrunning the link — expected until MTU negotiation lands, see `docs/KDP_V2.md`
section 7.

## 5. Reading the device counters

```bash
pkill -f JLinkGDBServer
JLINK_ROOT='' .venv/bin/python tools/run_jlink.py gdbserver -- \
  -device Cortex-M55 -if SWD -speed 1000 -port 2331 &
arm-none-eabi-gdb -q build/app/ap510dl_template
```

```gdb
target remote localhost:2331
monitor halt
printf "frames=%u selection=%u count=%u\n", \
  (unsigned)'app_runtime.c'::g_frame_count, \
  (unsigned)kin_input_selection(), (unsigned)kin_input_item_count()
printf "accepted=%u rejected=%u\n", \
  (unsigned)kin_input_messages_accepted(), (unsigned)kin_input_messages_rejected()
```

`accepted` climbing as you turn the ring proves the uplink end to end.

A note on `frames_dropped`: with nothing connected it climbs at roughly the
frame rate, and that is correct. Nothing is draining the stream, so each frame
supersedes the last and latency stays bounded at one frame. It is only a
symptom when it climbs *while a client is connected*.

## 6. Driving the device without the app

Useful for isolating a phone-side problem — this injects the same messages the
app sends:

```gdb
set $m = (unsigned char *)0x20000100
set *(unsigned char *)($m+0) = 0x04
set *(unsigned char *)($m+1) = 9
set *(unsigned char *)($m+2) = 0
call (int) kin_input_handle_message($m, 3)     # 9 items

set *(unsigned char *)($m+0) = 0x01
set *(unsigned char *)($m+1) = 3
set *(unsigned char *)($m+2) = 0
call (int) kin_input_handle_message($m, 3)     # turn +3
print (unsigned) kin_input_selection()         # -> 3
```

GDB cannot call the `bool`-returning helpers (`kin_input_pressed`,
`kin_input_take_press_event`) reliably; those are covered by
`tests/test_kin_input.c` instead, which is the better place for them anyway.

## 7. Host tests

```bash
make test-c
```

Use the make target rather than driving CMake by hand. `make test-c` configures
`build/host-tests` with `-G Ninja`, so a manual `cmake -S tests/host -B
build/host-tests` — which picks the default Unix Makefiles generator — poisons
that directory, and the next `make test-c` fails with *"Does not match the
generator used previously"*. If you hit that, `rm -rf build/host-tests`.

9/9 under ASan/UBSan. `kdp_encoder` and `kin_input` are the two that guard the
wire formats both ends depend on.
