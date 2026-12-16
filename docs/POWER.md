# Power instrumentation and PPK2 bench evidence

Target: **100 h on one cell at 1.8 V into 3.5 mm single-ended headphones**.
That is a design target, not a measured result. No measured current, energy,
runtime or boost-efficiency number is asserted in this document or in the
committed `docs/power_budget.csv` / `.json` schemas: every measured field is
`null` until a real capture is linked.

## Instrument and dual hookup

The **PPK2 is both the power supply and the ammeter**. It is never used as a
shunt/calibration exercise; there is no shunt-correction factor in this lane.

1. `cell_emulation` — PPK2 at ~1.2 V (owner-declared setting; record the
   actual supplied voltage in the export header or with `--supply-v`) feeding
   the production boost/NiMH cell terminals. This is the **authoritative AAA
   runtime and cell-current** capture. Energy uses the PPK2's own measured
   voltage and current at the cell terminals; extrapolated runtime is
   `cell_capacity_mah / measured cell_ma` and stays `null` without a stated
   capacity.
2. `rail` — PPK2 at **1.8 V** feeding the system rail. This gives subsystem
   attribution by `PWR` marker state only. It never yields a cell current, a
   runtime, or an efficiency on its own.

Boost efficiency is **not assumed** and no efficiency is published from a
single hookup. It is derived only from a valid paired run as
`rail mean mW / cell mean mW`; an implausible result outside `[0,1]` is
rejected.

### Wiring and settings

- Cell emulation: PPK2 `VOUT`/`GND` to the production cell/boost input pads
  with the cell removed; do not back-feed the boost output or the USB rail.
- Rail: PPK2 `VOUT`/`GND` to the 1.8 V system rail after the boost; leave the
  cell-emulation path disconnected.
- Use the PPK2 **ammeter (A) mode** in series with the supplied rail; select
  the smallest range that does not clip the burst current and record it.
  `Range: <n> mA` in the export header is carried into the report. Record
  `Sample rate` and `Averaging` too; do not compare runs with different
  averaging. Suggested starting point: 100 kHz sampling, averaging 10, 10 mA
  range — these are capture settings, not measured values.
- Export CSV from the PPK2 GUI. Header names are flexible, **units are not**:
  a bare `Time,Current,Voltage` is rejected rather than guessed. Accepted
  aliases: time `t`, `Time`, `Timestamp`, `Elapsed`, `Elapsed time`,
  `Sample time` (also `t_us`/`T_us`); current `i`, `I`, `Current`, `Amps`,
  `Amperes`; voltage `v`, `V`, `Voltage`, `V out`, `Voltage out`, `V supply`,
  `Supply voltage`. Units must be explicit in parentheses/brackets or as a
  suffix: time `s/sec/seconds`, `ms`, `us/µs`, `ns`; current `uA/µA`, `mA`,
  `A`; voltage `V`, `mV`. Conflicting units (e.g. `T_us (ms)` or
  `Current (mA/uA)`) are rejected. Comment lines beginning `#`, `//` or `;`
  before the header are retained as export-header metadata.
- The legacy generic bench path (`t_us,i_uA,v_mV`) is unchanged and reports
  `source_kind=generic`, `hookup=unknown`; its canonical current columns
  `cell_ma`/`rail_ma` stay null.

## Marker alignment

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
optional `AP510_POWER_PROBE_GPIO` flag calls a weak
`power_probe_gpio_strobe` hook with four state bits and a strobe; no pins are
assigned here. Host builds compile every call to a no-op
(`tests/host/test_power_probe_stub.c`).

Align the two captures by `PWRBEGIN`/`PWREND` timestamps: export time `0` at
the begin marker or apply the same `--calibration-offset-us`/`--calibration-gain`
to both runs. A `PWRM` owns the interval since the previous marker or
`PWRBEGIN`. Samples are interpolated linearly, nearest sample held outside
the capture. With `V=v_mV/1000`, `I=i_uA/1000`, `dt=dt_us/1000`, each window
uses `E_mWh = sum(V*I*dt)/3600000`.

Hook sites: DWT via `src/as_timing.h`; I2S half/full in `src/aic3204.c`; eMMC
read/write/erase call level in `src/storage_emmc.c`; panel begin/present in
`src/ui_source_as.c` (a slot where the guest did not present is
`PANEL_STATIC`); `dr_mp3` decode in `src/audio_player.c`; BLE radio poll in
`src/ble_mini_host.c` (the old `__WFI()` sleep site was retired with the
deleted legacy host). A hook is not a link claim.

## Paired-run procedure and acceptance

Run the same firmware image twice, once per hookup, with the same scenario,
the same decoded-seconds window and the same firmware hash. Then link:

```
python3 tools/power_report.py \
  --rtt cell_rtt.ndjson --ppk2 cell_export.csv --hookup cell_emulation \
  --firmware-hash <sha> --decoded-seconds <s> --cell-capacity-mah <mAh> \
  --pair-rtt rail_rtt.ndjson --pair-ppk2 rail_export.csv \
  --pair-hookup rail --pair-firmware-hash <sha> --pair-decoded-seconds <s> \
  --out-csv /tmp/power_budget.csv --out-json /tmp/power_budget.json
```

The link is valid only when scenario id, firmware hash and decoded seconds
all match (seconds within 0.5 s + 0.5%) and both runs have measured mean
power. On mismatch, `pair.valid=false`, all `boost_efficiency_measured`
fields are `null`, and no number is inferred. Repeat the pair enough times to
compute a 95% confidence interval on extrapolated runtime:
`mean - 1.96*stdev/sqrt(n)`. **Acceptance rule: the lower 95% CI runtime must
be >= 100 h.** No capture in this lane currently satisfies it.

Columns (byte-pinned) are `scenario_id,conditions,hookup,instrument,
source_kind,supply_v,state,repeat,provenance,mWh/min,mA_cell,mA_rail,cell_ma,
rail_ma,mW,cycles,bytes/frames,ci_low,ci_high,boost_efficiency_measured,
runtime_extrapolated_h,notes`. JSON carries the same rows plus SHA-256 source
hashes, PPK2 export metadata, calibration, identity/pair block, totals and
target. `cell_ma`/`rail_ma` are the canonical hookup-specific currents;
`mA_cell`/`mA_rail` are legacy aliases. Unmeasured fields stay `null`.

Evidence classes: `measured` (marker window joined to a real trace),
`derived` (arithmetic from other evidence; none invented here), `datasheet`
(cited vendor figure; none committed), `estimated` (all measured fields
null), `blocked` (no trustworthy hardware path).

## Still blocked

- `PSRAM_PASR_ENTER`, `PSRAM_PASR_EXIT`: no PASR/MSPI driver exists in this
  image; `config/image-symbols.json` was not touched.
- `ADC`: the PDM binding is missing.
- `DAC_ON`, `DAC_OFF`: the AIC3204/I2S driver is owner-gated and not linked,
  and `output_stop()` does not power the DAC down. The real DAC-off
  transition cannot be measured yet.

`RADIO`, `I2S_HALF`, `I2S_FULL` and `DECODE_BURST` have hook sites in sources
that the current image does not compile; their rows stay null until a real
capture proves them. No hardware was flashed or probed for this tooling work.

`tests/fixtures/power/*` is synthetic arithmetic data, never evidence.
`python3 tools/check_generated.py --check` regenerates the committed schemas
from the no-input renderer and fails on any hand-edited value. CTest registers
`power_report` and `power_probe_stub` in the `core` category.
