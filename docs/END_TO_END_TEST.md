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
make flash
```

Or explicitly:

```bash
JLINK_ROOT='' ARM_PACK_ROOT='' .venv/bin/python tools/ap510l_flash.py build/app/ap510dl_template.bin
```

Confirm it came up:

```bash
JLINK_ROOT='' .venv/bin/python tools/hil_swo_test.py --cpu-frequency 48000000
```

Expected: `Hardware smoke test: PASS (application and Bluetooth initialized)`.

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

**Stuck on `SEARCHING`.** The device is not advertising. Re-run the smoke test.
Most often a debugger is still attached and holding the core halted.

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
outrunning the link — expected until MTU negotiation lands, see `docs/KDP.md`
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
cmake -S tests/host -B build/host-tests -DENABLE_SANITIZERS=ON
cmake --build build/host-tests && ctest --test-dir build/host-tests
```

9/9 under ASan/UBSan. `kdp_encoder` and `kin_input` are the two that guard the
wire formats both ends depend on.
