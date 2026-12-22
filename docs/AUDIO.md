# Audio output path

> **Authority:** the device-audio subsystem split and player state machine live in `site/docs/AUDIO_PLAYBACK_STATE.md`. This file owns board wiring, clock arithmetic and underrun reporting only.

The output path is a TLV320AIC3204 codec driven from I2S0. This document records
what the code does, the arithmetic behind every clock value, and — explicitly —
what is still unproven because it has never run on a device.

Nothing here is a synthesis engine. This stage produces a correctly programmed
codec, a configured I2S0, and a frame ring with honest underrun reporting; the
signal that enters the ring is whatever the application writes.

| Piece | File | Proved by |
| --- | --- | --- |
| Codec register sequence | [`src/aic3204_i2c.c`](../src/aic3204_i2c.c) | `tests/host/test_aic3204_regs.c` |
| I2S0 clock plan and register words | [`src/i2s_out.c`](../src/i2s_out.c) | `tests/host/test_i2s_ring.c` |
| Frame ring, half/full events, underruns | [`src/i2s_out.c`](../src/i2s_out.c) | `tests/host/test_i2s_ring.c` |
| Backend binding and readiness | [`src/audio_service.c`](../src/audio_service.c) | `tests/host/test_i2s_ring.c` |
| Preset → AIC3204 register bridge | [`src/audio_eq.c`](../src/audio_eq.c) | `tests/host/test_audio_eq_wiring.c` |

## Codec

TLV320AIC3204, 7-bit I2C address `0x18`. Register 0x00 on page 0 moves the
codec's page pointer; every other write lands in the current page, so the
sequence runner caches the page and emits a select only when it changes
(`src/aic3204_i2c.c:97-139`, mirroring V1 `FIRMWARE_0/src/aic3204.c:362-378`).

The cold start is one fixed table, `aic3204_init_sequence[]`
(`src/aic3204_i2c.c:23-81`, count at `:83`), replayed through
`aic3204_i2c_hal_t` — two function pointers, `select_page` and `write_reg`
(`src/aic3204_i2c.h`). That vtable is the entire hardware boundary: the host
test replays the same table into a fake that keeps a real 2-page register file
and asserts every write in order (`tests/host/test_aic3204_regs.c`, golden at
`k_expected[]`).

The table is V1's three shipped tables concatenated in the order V1 runs them
(`FIRMWARE_0/src/aic3204.c:590-656`, run by `run_seq` at `:658-675`). Three
values differ, and only because this board's clock tree differs:

| Step | V1 | Here | Why |
| --- | --- | --- | --- |
| P0R0C MDAC | `0x84` (4) | `0x85` (5) | `12 MHz / (1 * 5) = 2.4 MHz` divides by 50 exactly |
| P0R0E DOSR | `0x40` (64) | `0x32` (50) | `2.4 MHz / 50 = 48 000 Hz` exactly |
| P0R3C PRB | `0x0B` (P11) | `0x01` (P1) | resource class at 48 kHz is 7, P11 needs 8 |

Everything else is byte-identical, including the audio-interface block
(P0R1B/R1C/R1D, `FIRMWARE_0/src/aic3204.c:606-619`) that V1 proved: I2S framing,
16-bit, codec as slave, BCLK polarity inverted at the codec so data is captured
on the edge opposite the transmit edge.

The processing-block change is the one real feature cost of 48 kHz on this
board. The DAC resource class is `MDAC * DOSR / 32`; V1's `4 * 64 / 32 = 8` was
exactly enough for PRB_P11 (six biquads plus a first-order IIR), and
`5 * 50 / 32 = 7` is not. At 46 875 Hz the class-8 path is still available —
`aic3204_plan_dividers(12 MHz, 46 875)` returns NDAC 1 / MDAC 4 / DOSR 64 and
PRB_P11 (`tests/host/test_aic3204_regs.c`, `test_v1_rate_would_have_kept_class_eight`).
Choosing 48 kHz therefore means choosing PRB_P1. The live EQ bridge reaffirms
that P1 value and writes coefficient frames; it does not select P11 and makes
no claim that the six-biquad block is running. Re-enabling P11 remains a
separate clock/PRB decision, not an accident to fix here.

The divider search itself is `aic3204_plan_dividers()`
(`src/aic3204_i2c.c:231-310`): it enumerates NDAC 1..8, MDAC 1..16, keeps only
triples that hit the target rate exactly with `DAC_MOD_CLK` inside the
datasheet's 280 kHz..6.2 MHz window, then prefers the largest resource class,
then `DAC_MOD_CLK` closest to V1's 3 MHz, then the largest DOSR. The test
asserts that the shipped table equals the plan byte for byte, so a hand edit to
either one is a build failure rather than a silent drift.

## Clock arithmetic

Two clock trees have to agree, and both are integer-exact at 48 kHz.

### Codec side

The codec's MCLK comes from `I2S0_MCLK_OUT`:

```
I2S0MCLKOUTCRM.I2S0MCLKOUTCLKDIV = 3  ->  48 MHz / (3 + 1) = 12 000 000 Hz
```

(`apollo510L.h:1486`, "0=DIV1; 1=DIV2, ..."). Integer divider, no PLL. The
value is emitted as `i2s_out_regs_t.mclkout_div`
(`src/i2s_out.c:204-271`) and the test asserts
`48 MHz / (mclkout_div + 1) == AIC3204_MCLK_HZ`, so the two halves of the tree
cannot drift apart unnoticed.

With `CODEC_CLKIN = MCLK` and the codec PLL powered down:

```
DAC_MOD_CLK = 12 000 000 / (NDAC * MDAC) = 12 000 000 / (1 * 5) = 2 400 000 Hz
DAC_fs      = DAC_MOD_CLK / DOSR         = 2 400 000 / 50        = 48 000 Hz
```

Exact: `12 000 000 = 1 * 5 * 50 * 48 000`, error 0 ppm.

### I2S0 side

`I2S0` divides its selected clock to `sclk` (the bit clock) and counts
`FPER + 1` sclks per frame (`apollo510L.h:12430-12450`). 16-bit stereo is two
16-bit subframes, so the frame is 32 sclks:

```
FPER = 31, FWID = 16, frame_sclks = 32
fs = sclk / 32
```

There are two ways to reach a given `sclk`:

1. **NCO fractional divider** — `AMQCFG.MCLKSRC = 1`, `sclk = REFCLK / (INTDIV +
   FRACDIV / 2^32)`, with `REFCLK` = HFRC 48 MHz (`CLKCFG.REFFSEL = 0`).
2. **Integer tap ladder** — `AMQCFG.MCLKSRC = 0`, `sclk = CLKCFG.FSEL tap /
   (DIV3 ? 3 : 1)`, taps being HFRC 48/24/12/6/3/1.5/0.75/0.375 MHz
   (`src/i2s_out.c:120-125`).

`CLKCFG.REFFSEL` offers no 96 MHz reference on this part, so the NCO's whole
budget is 48 MHz.

**48 000 Hz is exact through the NCO:**

```
sclk   = 48 000 000 / (31 + 0.5) = 1 536 000 Hz
divisor = 48 000 000 / (48 000 * 32) = 31.25 = 125 / 4
INTDIV = 31, FRACDIV = 0x40000000 (0.25 in Q32)
fs     = 1 536 000 / 32 = 48 000 Hz, error 0 ppm
```

`i2s_out_plan_clock(48000)` returns exactly that
(`src/i2s_out.c:183-192`, asserted by `test_48k_is_exact_through_the_nco`).

**The integer ladder cannot reach 48 000 Hz.** `48 000 * 32 = 1 536 000 Hz` is
not a divisor of 48, 24, 12, 6, 3, 1.5, 0.75 or 0.375 MHz (or of any of them
divided by three). The closest tap is HFRC 1.5 MHz:

```
sclk = 1 500 000 Hz
fs   = 1 500 000 / 32 = 46 875 Hz
error = (46 875 - 48 000) / 48 000 = -0.0234375 = -23 437.5 ppm  (reported -23 438)
```

`i2s_out_plan_clock_integer_only(48000)` returns that
(`src/i2s_out.c:194-202`, asserted by `test_integer_taps_cannot_reach_48k`).

That 46 875 Hz is numerically the same rate V1 produced, but it arrives
differently: V1 was forced there by a CTimer cascade (`HFRC/4 = 12 MHz`, `/8`
for BCLK, `/32` for WCLK — `FIRMWARE_0/src/aic3204.c:763-800`), so 46 875 Hz
was its *only* rate. Here it is one selectable tap among eight, and 48 kHz is
reachable by spending the fractional NCO instead. The cost of the NCO is
jitter, not rate error: the HAL's own note is that a non-zero fractional part
increases NCO output jitter (`am_hal_i2s.h`, `f64NcoDiv` field comment).

### Summary

| Question | Answer |
| --- | --- |
| Is 48 000 Hz reachable? | Yes, exactly, via the NCO (INTDIV 31, FRACDIV 0x40000000) |
| Error at 48 kHz | 0 ppm average rate |
| Is 48 000 Hz reachable with integer dividers only? | No |
| Best integer-only rate | 46 875 Hz, -23 437.5 ppm (-23 438 as stored) |
| Codec dividers at 48 kHz | NDAC 1, MDAC 5, DOSR 50 from 12 MHz MCLK — exact |
| Feature cost | PRB_P1 instead of PRB_P11 (resource class 7 < 8) |

## Register words

`i2s_out_register_values()` (`src/i2s_out.c:204-271`) turns the plan into the
words a HAL writes. 16-bit stereo master mode, single phase:

| Register | Value | Meaning |
| --- | --- | --- |
| `CLKCFG` | MCLKEN, FSEL 22, REFFSEL 0 | clock on, HFRC 48 MHz NCO reference |
| `AMQCFG` | MCLKSRC 1, ASRCEN 1 | MCLK from the NCO divider, ASRC bypassed |
| `INTDIV` / `FRACDIV` | 31 / `0x40000000` | 1.536 MHz sclk |
| `I2SDATACFG` | SSZ1 2, WDLEN1 2, FRLEN1 1, PH 0 | 16-bit, 2 channels, one phase |
| `I2SIOCFG` | OEN 1, FPER 31, FSP 1, PRTX 0, MSL 1, FWID 16 | output on, 32 sclk frame, I2S framing, master |
| `DMACFG` | TXDMAEN 1, TXREQCNT 32 | one TX DMA request per 128-frame half (32 blocks of 8 samples) |
| `TXLOWERLIMIT` | 0 | TXFFI fires when the FIFO empties — the peripheral-side underrun witness |

## Ring and event contract

The ring (`i2s_out_t`, `src/i2s_out.h:213-234`) sits between the application and
the codec:

* **1024 frames** (power of two, 21.3 ms at 48 kHz), interleaved L,R `int16_t`.
* **Two 128-frame DMA half-buffers** (2.67 ms each, 5.33 ms per full buffer).
* Indices are free-running `uint32_t` and the slot is `index & (1024 - 1)`, so
  the wrap is a mask, not a modulo.

This is a single-producer / single-consumer ring whose two sides run in
different contexts (task writes, ISR refills), so the indices carry the
discipline that implies:

* `write_index` and `read_index` are `volatile` (`src/i2s_out.h:221-222`), the
  same convention as `native_mailbox_t` (`src/native_mailbox.h:26-33`);
* each index is snapshotted into a local, the payload is copied against that
  snapshot, and only then is the index published — `ring_barrier()`
  (`src/i2s_out.c:291-296`, a compiler barrier with the same shape as
  `native_mailbox.c:11-15`) separates the copy from the publication, which is
  why V1 put `__DMB()` before its head bump
  (`FIRMWARE_0/src/aic3204.c:1516-1519`).

Without that ordering an ISR could refill from slots whose samples had not been
stored yet: the index bump is only meaningful *after* the data it publishes.
The ISR-written counters (`underruns`, `frames_silenced`, `half_events`,
`full_events`, `submits`, `mailbox_rejects`) are `volatile` for the same reason
— they are read by the task while the ISR writes them.

`i2s_out_write()` (`src/i2s_out.c:337-356`) is V1's `aic3204_write` contract
(`FIRMWARE_0/src/aic3204.c:1498-1524`): non-blocking, never partial-buffers a
frame, and **returns the number of frames actually queued** — which is zero when
the ring is full. The caller learns it was short instead of believing a lie.

`i2s_out_dma_event()` (`src/i2s_out.c:450-485`) is the ISR side:

1. `NATIVE_EVENT_I2S_HALF` means the first half was consumed, `NATIVE_EVENT_I2S_FULL`
   the second. Those are the **existing** mailbox event names
   (`src/native_mailbox.h:13-14`); no new event type was invented.
2. Refill that half from the ring (`refill_half`, `src/i2s_out.c:361-389`).
3. Submit it to the HAL.
4. Push the same event name, with `frames` and the half-buffer address, into the
   `native_mailbox_t` the caller passes, so the audio task sees DMA progress
   through the transport it already drains.

Underruns are reported, never hidden:

* a half that cannot be filled completely inserts **silence** — it never repeats
  the previous buffer, which would turn a dropout into a stuck sample;
* `underruns` counts the halves that ran short;
* `frames_silenced` counts the frames of silence inserted;
* `mailbox_rejects` counts events the mailbox refused (the mailbox counts its
  own drops independently);
* priming both descriptors at `i2s_out_start()` is silence by design and is
  **not** counted — only a refill after `start` can underrun.

The host test covers wrap (`10 * 128 = 1280` frames through a 1024-frame ring,
order preserved), a full ring (write returns short, then zero), and an underrun
(counted, silenced, and reported through the mailbox).

## Binding and readiness

`audio_service` no longer holds a set of function pointers that nothing fills.
`audio_service_attach_i2s_output()` (`src/audio_service.c:108-128`) binds the
built-in AIC3204/I2S0 backend over a caller-owned ring and the codec's I2C
vtable, with the context living inside `audio_service_t` (no allocation).

`audio_service_hardware_ready()` (`src/audio_service.c:160-164`) is conjunctive:

```
ready = output backend bound
     && codec register sequence completed   (output_ctx.codec_initialised)
     && I2S ring started                    (output_ctx.started && i2s_out_ready)
```

`output_init` (`src/audio_service.c:15-34`) runs the codec sequence **first**;
if it fails, the ring is never started and readiness stays false. The host test
proves false before bind, false after bind but before start, true after a
successful start, false again after stop, and false when the codec NAKs.

## Live EQ wiring

The live path now applies an EQ register image between the cold-start sequence
and the I2S ring start. There is still **one** preset authority: the
flat/warm/bright curves in `src/audio_dsp.c`, re-derived through
`aic3204_peq_build()`. `src/audio_eq.c` only packs that plan into codec frames;
it adds no curve, band or gain of its own.

The call chain is:

```
audio_service_set_output_eq_preset(service, id)   # default: FLAT
  -> audio_service_start_output()
     -> output_init()
        -> aic3204_i2c_init()          # cold start (P0R3C = PRB_P1)
        -> aic3204_eq_apply_preset()   # EQ frames
        -> i2s_out_start()
```

`aic3204_eq_apply_preset()` validates the id and the vtable before the first
bus call, so an unknown id leaves no partial image. It then emits 183 register
steps: one P0R3C write reaffirming the cold-start P1, six stereo biquads × five
Q23 coefficients × three bytes into coefficient buffer A, and the two makeup
gain registers P0R41/R42. Buffer A and the page cache start from a known state
on every call; there is no adaptive-buffer toggle, so re-applying the same id
is byte-identical. With the page selects the wire log is 188 writes for each
apply. No PRB or clock value changes here: the resource-class trade above stays
where it is.

This is **register-level proof only**. The tests replay the frames through a
recording `aic3204_i2c_hal_t` fake; they do not flash hardware, run the DSP, or
claim anything about audible sound. The host test also binds the AUDA1777
backend and checks its vtable survives: the other codec family is intentionally
still registered, not removed or disabled.

The gap recorded here has since been closed by the RTIC one-image integrations:
`src/audio_board_bindings.c` now installs the `aic3204_i2c_hal_t` (IOM0 PIO at
400 kHz) and `i2s_out_hal_t` (public `am_hal_i2s` DMA API) vtables at boot from
`src/system_tasks.c`, and `config/image-symbols.json` requires `aic3204_i2c_init`,
`i2s_out_init` and the `am_hal_i2s` anchor. Playback runs littlefs `/audio.index`
→ `kin_asset_lookup` → bounded lib-mp3 decode → the codec vtable → I2S0 DMA,
one bounded decode per native IRQ 92 hand-off.

The catalog's audio declaration is pica 3.0's single `AUDIO` (`0x000A`) frame
on a wire header version 3: a 12-byte payload of `codec` u16 LE (0 NONE,
1 MP3, 2 WAV PCM, 3 FLAC, 4 AAC, 5 Opus, 6 Vorbis, 7 ALAC), `channels` u8,
`bits_per_sample` u8, bare-Hz `sample_rate` u32 LE and `asset` u32 LE
(ADR 0007 §2). Codec NONE states all zeros; codecs 1..7 carry 1–2 channels, a
codec-legal bit depth (MP3 16; WAV 8/16/24/32; FLAC 8/16/24; AAC/Opus/Vorbis 16;
ALAC 16/24/32), a non-zero rate and a non-zero asset equal to the record's core
`audio_asset`. The frame is non-repeatable; a repeated or malformed frame, a
self-inconsistent payload, the retired `0x000B` frame and the old 10-byte
`AUDIO` payload are refused (no fallback), and `rust/tools`' `catalog-ingest`
refuses v2 packs by name. Asset bytes live at `audio/<sha256>.<ext>` with ext mapped per
codec (mp3→`mp3`, wav→`wav`, flac→`flac`, aac→`aac`, opus→`opus`, vorbis→`ogg`,
alac→`m4a`); `audio_player_load()` accepts that extension set against
`KIN_ASSET_PATH_MAX` 76, and the asset store probes the set because the frozen
`/audio.index` entry has no extension. Decode is the owned **lib-mp3** C ABI
(`lib_mp3_open`/`lib_mp3_read`/`lib_mp3_get_info`/`lib_mp3_close`, ADR 0005) in
`src/audio_player.c`; `third_party/dr_libs` is gone. The streaming ABI has no
seek entry point, so `audio_player_seek()` rewinds the source, reopens the
decoder and decodes/discards to the target frame. MP3 playback and the shipped
MP3 catalogue are unchanged.

This is still register/wiring proof only: no board measurement of bit phase,
channel order or DMA timing has been made.

## Not proven without hardware

This stage is host-proven, not hardware-proven. The following are explicitly
open, and none of them are asserted anywhere in the code or tests:

1. **Bit phase.** Which edge the codec samples on, and whether the preserved
   V1 codec-side BCLK inversion (P0R1D `0x08`) plus `PRTX = 0` actually gives the
   required setup time on this board. This is the classic first thing to look at
   on a scope, and it is why the V1 value was kept rather than re-derived.
2. **Channel order.** Whether the first subframe after the fsync edge lands in
   the left channel. The configuration says I2S (FSP = 1, left-justified
   subframe); nothing here has heard it.
3. **Actual THD / SNR / noise floor.** The codec's analog path, the headphone
   ramp (P1R14 `0x25`), the common-mode setting (P1R0A `0x00`) and the real
   gain staging are all V1 values transplanted onto different hardware. V1's
   measurements do not transfer.
4. **NCO jitter at 48 kHz.** The average rate is exact; the fractional divider
   (0.25) is documented by the HAL as increasing jitter. Whether that jitter is
   audible through this codec's PLL-free clock path is unmeasured. The
   integer-only 46 875 Hz path exists as the jitter-free alternative if it is.
5. **The DMA half/full mechanism on real hardware.** The vendored
   `am_hal_i2s.c` is now compiled into the one image and `i2s_out_hal_t` is
   bound to its public DMA API by `src/audio_board_bindings.c`; the single
   I2S0 ISR refills the completed ring half and posts one native event. What
   remains unproven is whether this board actually raises half/full at the
   128-frame boundaries and meets the 2.67 ms deadline — no scope capture or
   audible check exists, so this is not a hardware-ready claim.
6. **Pinmux and physical pins.** The codec's I2C bus, MCLK, BCLK, WCLK and SDATA
   pins on the Apollo510D board are not established in this repository. The vtable
   boundary is where they get fixed.
7. **The `sclk = FSEL/REFCLK` relation itself.** The register descriptions name
   `FPER` in sclk units and the NCO divider in front of `MCLK`, but no separate
   sclk divider register exists in the I2S0 block. The arithmetic in this
   document assumes the clock selected by `FSEL`/the NCO *is* the bit clock. If
   a hidden divide-by-two exists, every rate in this document halves and the
   plan must be re-derived — that is a measurement, not a guess to bury.

## Gate

```
cd /Volumes/KIN/FIRMWARE/branchOS && make check-pins
cd /Volumes/KIN/FIRMWARE/branchOS && make test-c
cd /Volumes/KIN/FIRMWARE/branchOS && make build-debug
```

`make test-c` is the host suite (including `aic3204_regs`, `audio_eq_wiring`
and `i2s_ring`); `make build-debug` configures and builds the `gcc-debug` image
target so the EQ bridge sources compile with the firmware, not just the host.
No flashing target is part of this gate.
