# Power instrumentation and budget evidence

Target: **100 h on one cell at 1.8 V into 3.5 mm single-ended headphones**.
That is a design target, not a measured result. No measured current, energy,
runtime or budget number is asserted in this document or in the committed
`docs/power_budget.csv` / `.json` schemas.

## What emits evidence

`src/power_probe.h` locks 14 exclusive states (0 UNKNOWN, 1 SLEEP_WFI,
2 DECODE_BURST, 3 I2S_HALF, 4 I2S_FULL, 5 EMMC_BURST, 6 PSRAM_PASR_ENTER,
7 PSRAM_PASR_EXIT, 8 PANEL_FRAME, 9 PANEL_STATIC, 10 DAC_ON, 11 DAC_OFF,
12 ADC, 13 RADIO). Firmware builds (`AP510_POWER_PROBE_FIRMWARE=1`) emit:

```
PWRBEGIN <scenario>
PWRM <seq> <stimer_us> <state> <dwt_delta> <count> <unit>
PWREND <scenario>
```

`<stimer_us>` is DWT-derived microseconds from `src/as_timing.h`, not a bound
STIMER peripheral; `<dwt_delta>` is raw DWT cycles across the measured call;
`<unit>` is one of `none`, `cyc`, `frames`, `bytes`, `events`. Formatting is
integer-only into a small stack buffer and one non-blocking
`SEGGER_RTT_Write` on RTT channel 0 — no printf, floats, allocation or
blocking work, so it is safe at the I2S half/full ISR and the WFI site. An
optional `AP510_POWER_PROBE_GPIO` flag calls a weak `power_probe_gpio_strobe`
hook with four state bits and a strobe; no pins are assigned here. Host builds
compile every call to a no-op (`tests/host/test_power_probe_stub.c`).

Hook sites: DWT via `src/as_timing.h`; I2S half/full in `src/aic3204.c`; eMMC
read/write/erase call level in `src/storage_emmc.c`; panel begin/present in
`src/ui_source_as.c` (a slot where the guest did not present is
`PANEL_STATIC`); `dr_mp3` decode in `src/audio_player.c`; BLE radio poll and
the real `__WFI()` sleep in `src/ble_peripheral.c`.

## Evidence classes

| Class | Meaning in the report |
|---|---|
| `measured` | A marker window joined to real bench samples; only produced by an explicit capture. |
| `derived` | Arithmetic from other evidence; no such rows are invented in this lane. |
| `datasheet` | A cited vendor figure; no such figures are committed here. |
| `estimated` | Schema placeholder: **all measured fields null**, no capture yet. |
| `blocked` | The state has a vocabulary slot but no trustworthy hardware path. |

## What is blocked now

- `PSRAM_PASR_ENTER`, `PSRAM_PASR_EXIT`: no PASR/MSPI driver exists in this
  image. No driver was implemented and `config/image-symbols.json` was not
  touched.
- `ADC`: the PDM binding is missing.
- `DAC_ON`, `DAC_OFF`: the AIC3204/I2S driver is owner-gated and not linked
  into this image, and `output_stop()` does not power the DAC down. The real
  DAC-off transition therefore cannot be measured yet.

`RADIO`, `I2S_HALF`, `I2S_FULL` and `DECODE_BURST` have hook sites in sources
that the current image does not compile; their rows are still null until a
real capture proves them. Do not read a hook as a link claim.

## Capturing and reporting

Capture Arachnid NDJSON (`{ts,kind,line}`) from RTT and a bench CSV:

```
t_us,i_uA,v_mV
0,1000,1800
...
```

`python3 tools/power_report.py --rtt capture.ndjson --bench bench.csv \
  --out-csv /tmp/power_budget.csv --out-json /tmp/power_budget.json`

A `PWRM` owns the interval since the previous marker or `PWRBEGIN`. Current
and voltage are interpolated linearly between bench samples (nearest sample
held outside the capture). With `V=v_mV/1000`, `I=i_uA/1000`,
`dt=dt_us/1000`, each window uses `E_mWh = sum(V*I*dt)/3600000`. The emitted
columns are exactly `scenario_id,conditions,state,repeat,provenance,mWh/min,
mA_cell,mA_rail,mW,cycles,bytes/frames,ci_low,ci_high,notes`. JSON carries
the same rows plus SHA-256 source hashes, calibration metadata (time offset,
gain, rail scale, source and its hash), target, units and window rule.
`mA_rail` stays null without a calibrated rail scale; confidence bounds stay
null below two measured windows.

`tests/fixtures/power/*` is synthetic arithmetic data, never evidence.
`python3 tools/check_generated.py --check` regenerates the committed schemas
from the no-input renderer and fails on any hand-edited value. CTest registers
`power_report` (Python parser/math/schema suite) and `power_probe_stub` in the
`core` category.
