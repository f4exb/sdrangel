# RTL-SDR / R820T device characterisation

This document records the concrete, measured behaviour of the RTL-SDR device used for the
register-control work in this plugin. It is deliberately **not** based on an assumed ideal
datasheet model: there is no published consumer manual for this dongle, and units differ. Items
described as `[measured]` come from the bench runs archived in [`doc/data/`](doc/data/); items
described as `[code]` are facts about what this plugin currently writes/reads; items listed as
`[unknown]` were not measured.

Raw data is in [`doc/data/`](doc/data/README.md), including CSV matrices and SVG 3-D plots of the
frequency x gain response.

## 1. Device under test and software

| Item | Value |
|---|---|
| Dongle | Nooelec NESDR SMArt v5 |
| USB serial | `09574439` |
| Tuner reported by driver | `R820T` |
| Bench date | 2026-12-18 |
| Plugin build | `inputrtlsdr.dll` built from branch `feature/rtlsdr-register-controls`, commit `18694b8ec` + calibration docs |
| Antenna | OTA antenna connected, external LNA **off** (unless a section says antenna disconnected) |
| Default demod | BFMDemod, centre frequency moved by retuning; 512 kS/s baseband (1.024 MS/s device rate, decimation 2) |

The dongle is one sample. The VGA table in `rtlsdrvgain.h` is a **unit-specific default** for this
unit, not a universal R820T constant. A built-in calibration routine is required for other units
(see section 10).

## 2. Measurements, units and caveats

All dBFS values come from SDRangel's device report or BFMDemod report:

| Field | Definition in this plugin |
|---|---|
| `rmsTenthsDbfs` | RMS of the raw 8-bit I/Q samples in the last block, relative to full scale (`127` = 0 dBFS) |
| `windowRmsTenthsDbfs` | RMS over the last complete 500 ms window of device samples (all blocks in the window) |
| `windowPeakTenthsDbfs` | largest single-sample magnitude in the last 500 ms window, dBFS |
| `windowClipHundredths` / `clip` | percentage of samples in the 500 ms window at a rail (`0`/`255`) |
| `channelPowerDB` | BFMDemod channel power (`GetMagSqLevels` power at the demodulator input before audio) |
| `pilotPowerDB` | BFMDemod pilot level (normalised by BFMDemod, not a constant-amplitude source for gain calibration) |

Important measurement caveats:

- **Full-band RMS and channel power are not interchangeable.** The full-band `windowRms` includes
  the whole 512 kHz passband plus any out-of-channel signals/interference; `channelPowerDB` is the
  narrower BFMDemod channel measurement. In the strong-signal calibration runs, channel power
  gave a cleaner VGA curve; in the dense frequency sweep, full-band RMS is dominated by ambient
  bursts and strong stations.
- **Clip detection matters.** `clip > 0` or a peak at `0.1 dBFS` means the 8-bit ADC is railed; that
  point is not a linear gain measurement. Example: at 94.7 MHz, LNA15/MIX14, VGA word -500 had
  `18.24 %` clipped samples while word -1000 had `0 %`.
- **Static repeatability at fixed settings** was good (window RMS repeat samples varied by about
  `0.02ΓÇô0.1 dB` in quiet conditions). Sweeps still show occasional 0.3ΓÇô0.6 dB variation from
  signal fading or environment, so the VGA curve is an average across runs/frequencies.
- **No calibrated signal generator, power meter, or pin-voltage probe was used.** Absolute gains
  are anchored, not independently measured (see section 4.2).

## 3. What the controls actually do `[code]`

### 3.1 Registers and fields

R820T registers written/read by the plugin:

| Register | Bits | Field | Meaning |
|---|---|---|---|
| `0x05` | 3:0 | LNA index | `0..15`; bit 4 = `LNA_GAIN_MODE`, `1` manual, `0` LNA AGC |
| `0x07` | 3:0 | MIX index | `0..15`; bit 4 = `MIX_GAIN_MODE`, `1` mixer AGC, `0` manual |
| `0x0C` | 3:0 | VGA code | `0..15` when VGA pin mode is off; bit 4 = `VGA_MODE`, `1` = IF gain from VAGC pin |
| `0x0D` | 7:4 / 3:0 | LNA detector thresholds | high/low nibbles, kept ordered high > low |
| `0x0E` | 7:4 / 3:0 | MIX detector thresholds | high/low nibbles, kept ordered high > low |
| `0x19` | bit 7 | RF tracking filter power | write-only; 1 on, 0 off |
| `0x1A` | 7:6, 1:0 | RF mux / tracking filter bypass | written explicitly per band; bypass 1 skips tracking filter |

RTL2832U IF AGC manual fields (page 1):

- `p1_0c[5:0]` = bits **13:8** of the signed 14-bit `IF_AGC_MAN_VAL` word.
- `p1_0d[7:0]` = bits **7:0** of the word.
- `p1_0c[6]` = manual output enable (`1` in normal manual/pin operation; readback includes `0x40`).
- Word encoding is plain 14-bit two's complement: `code = raw & 0x3fff`, `hi = (code >> 8) & 0x3f`,
  `lo = code & 0xff`.
  Examples measured/read back: `+4220 -> hi=16, lo=124`, `p1_0c=0x50 (80)`; `-5213 -> hi=43,
  lo=163`; `-500 -> code 0x3e0c, hi=0x3e (62), lo=12, p1_0c=0x7e (126)`.
- `-8192..8191` is the full encodable signed 14-bit range. The plugin no longer clamps this to
  0.6..2.5 V; both ends of the word range were measured (section 4).

DAGC is the RTL2832U digital AGC (`page 0 0x19 bit 5` via `rtlsdr_set_agc_mode()`), a post-ADC
digital stage; it does not drive the VAGC pin. SAGC is the plugin's software loop that drives the
VAGC pin via `IF_AGC_MAN_VAL`. Selecting SAGC turns DAGC off `[code]`.

### 3.2 Stage tables used by the current code `[code, provenance: plugin/librtlsdr tables]`

These are the tables currently used for the dB readouts and the composite gain slider. They were
not all re-measured index-by-index in this session; treat them as nominal tables, not calibrated
per-device truths.

LNA index gain (dB): `0.0, 0.9, 2.2, 6.2, 10.0, 11.3, 14.4, 16.6, 19.2, 22.3, 24.9, 26.3, 28.2, 28.7, 32.2, 33.5`.

MIX index gain (dB): `0.0, 0.5, 1.5, 2.5, 4.4, 5.3, 6.3, 8.8, 10.5, 11.5, 12.3, 13.9, 15.2, 15.8, 16.1, 15.3`
(index 14 is the R820T maximum; index 15 is 0.8 dB lower).

VGA code gain table used when `vgaMode=false` (dB): `-4.7, -2.1, 0.5, 3.5, 7.7, 11.2, 13.6, 14.9, 16.3, 19.5, 23.1, 26.5, 30.0, 33.7, 37.2, 40.8`.
`vgaCode=8` is the driver/default datum (`16.3 dB` on this table).

### 3.3 Current composite Gain slider: percentage-of-range tandem `[code]`

The main Gain slider is a 0..100% control. Each position maps in parallel to each stage's own
control range:

| Stage | Control range | Mapping |
|---|---|---|
| LNA | index `0..15` | linear in percentage |
| MIX | index `0..14` (index 15 is 0.8 dB lower) | linear in percentage |
| VGA (pin mode) | signed word `-8192..+8191` | linear in percentage |

At 50% all three sit half-way through their own ranges; at 100% all three reach their maximum
control value. This is **not** equal dB per stage: the LNA index step is up to 3.5 dB, the mixer
step about 1 dB and the VGA word is a ~49 dB calibrated pin curve. The WebAPI `gain` field keeps
its stock `0..496` (0.0..49.6 dB) scale and maps it linearly to the 0..100% position `[code]`.

Moving the slider puts LNA/MIX into manual mode (`lnaGainMode=1`, `mixGainMode=0`) and sets
`vgaMode=true` with the VGA pin word in `rtlAgc`. The separate raw LNA, MIX and VGA sliders remain
independent manual writes. The main slider's displayed position is computed from the live LNA
and MIX indices read back from the chip (`R05`/`R07`) and the VGA word, so it reflects stages
settled by an AGC as well as manual values `[code]`.

### 3.4 VGA state, SAGC and current coupling facts `[code]`

- **VGA code mode** (`vgaMode=false`): R820T `0x0C[3:0]` selects one of 16 VGA codes; `vgaCode=8`
  default is 16.3 dB on the plugin table. Moving the wide VGA slider sets `vgaMode=true` and
  writes the signed 14-bit pin word into `rtlAgc`.
- **VGA pin mode** (`vgaMode=true`): R820T `VGA_MODE=1`; the IF VGA gain is set by the
  `IF_AGC_MAN_VAL` word (manual `rtlAgc` or SAGC loop).
- **SAGC on**: one software loop drives a shared percentage; it moves LNA, MIX and the VGA pin
  word together by percentage of each range, like the manual slider. If the LNA AGC or MIX AGC
  checkbox is on, that stage is left to the tuner hardware AGC and SAGC moves only the stages
  that remain manual (VGA only if both are on). The loop measures sample RMS and clip and holds
  the `swAgcTarget` RMS target (default -10 dBFS; saved FM config uses -12 dBFS) `[code]`.
- **SAGC off**: the GUI toggle freezes the loop's last driven word into the manual VGA setting
  (`rtlAgc`) `[code]`.
- **Main Gain slider with SAGC on**: the slider is locked because SAGC owns the shared
  percentage. Outside SAGC, moving it moves all three stages in tandem `[code]`.
- **Total gain row**: sums the live LNA + MIX + active VGA stage gains in dB using the calibrated
  tables, choosing the VGA pin-word curve in pin mode and the VGA code table in code mode; `~`
  prefixes the value when a hardware AGC owns a stage whose internal gain has not been measured.
  When LNA AGC or MIX AGC is on, a small **T** button on the Total gain line runs the AGC gain
  probe: the thread temporarily sets the stage(s) manual, enables each AGC in turn, and solves
  the AGC gain. With SAGC on it uses the VAGC word difference plus the measured RMS residual;
  with SAGC off (and DAGC off) it takes over the VAGC pin to level the output to a fixed
  reference RMS, then re-levels to that same output for each AGC phase and uses the calibrated
  VGA word difference, so the starting VGA/gain-slider position cannot bias the result. Every
  phase requires fresh 500 ms windows after a mode or VGA change (stale windows caused wrong
  manual-looking values in an earlier version). With SAGC on the probe averages four fresh
  windows and accepts RMS within 0.8 dB of target, because the SAGC word normally dithers by
  tens of counts; the earlier tight per-tick test timed out on a noisy 96.1 MHz station. The
  deduced dB and range percentage replace the stale register index on the AGC stage row and
  make Total gain exact (no `~`).
  The LNA/MIX/VGA rows show index, dB and percentage of each stage's range.
- **SW AGC target**: stored and adjustable internally in 0.1 dB steps (-60.0..0.0 dBFS); the WebAPI
  integer `swAgcTarget` field remains whole dB for compatibility (value is rounded when read).
- **SAGC loop constants** (`SwAgcProfile`, control period ~20 ms): FM broadcast
  `60/400/550 ms` average/attack/release, deadband `0.05 dB`, max step `0.8 dB`, clip backoff
  `0.7 dB`; NFM `80/350/650`, deadband `0.05`, max step `0.8`; AM broadcast `1000/600/1100`,
  deadband `0.10`, max step `0.7`; Ham SSB `100/300/700`, deadband `0.05`, max step `0.8`;
  DAGC match `50/400/500`, deadband `0.05`, max step `0.8`; ADS-B clip guard (index 5)
  ignores the RMS target entirely: it starts/holds 100% tandem gain and backs off by 2 dB
  when block clip > 0 or block peak >= -1.0 dBFS, with a 25-step (~0.5 s) holdoff after each
  backoff and a +0.5 dB probe after 500 clean steps (~10 s). The backoff converts the dB drop
  to a shared-percentage drop through the calibrated tandem ladder, so VGA top-plateau steps
  do not silently absorb the reduction. Percentage state is stored in thousandths of a percent
  and each step is normalized by the local dB-per-percent slope of the tandem ladder. The older
  45/80 ms and 3.5 dB/step constants limit-cycled by about 15 dB because the write/measure path
  has ~100-150 ms of latency; the 0.5 dB deadband and 0.1% step also made tenths-of-a-dB target
  changes do nothing `[measured]`.
- **ADS-B clip guard code**: the state machine is in `rtlsdrclipguard.h` so it can be tested
  independently of USB hardware. An offline test of the exact header passed all cases (max-gain
  hold, 2 dB backoff on clip, near-full-scale peak trigger, below-guard peak ignored, 0.5 s
  holdoff, persistent-clip re-backoff, 10 s upward probe, clamping at 100%, and plateau-aware
  percentage conversion). It has not been live-tested with real aircraft clipping because the
  local ADS-B traffic is too weak to clip at maximum analog gain `[unit test]`.
- **`agcMode` enum**: code values are `0` off, `1` Software AGC, `2` Software AGC + 50 % VGA
  centring, `3` auto sweep, `4` ADS-B slow VGA, `5` Software AGC pin-only (the GUI SAGC toggle
  writes `5`).
- **Tune/reset quirk**: `r82xx_set_freq()` overwrites R820T `0x0C` with the driver's fixed VGA code
  8; the plugin re-applies the user's VGA fields after a retune `[code]`.

## 4. VGA pin-word transfer function `[measured]`

### 4.1 Method

- Antenna connected, external LNA off, BFMDemod 512 kS/s baseband.
- Strong OTA FM carriers at **90.7, 94.7, 98.5 and 107.5 MHz**.
- At each frequency, three RF-gain segments were swept and stitched using overlap regions:
  - `LNA15/MIX14` for the low/mid words (highest SNR, clipping avoided by stopping at the first
    clipped word);
  - `LNA8/MIX0` for mid/high words;
  - `LNA4/MIX0` for the top words (no clipping observed on these runs).
- Each point: patch only the IF_AGC word, wait 750 ms, average four samples of `channelPowerDB`
  and `rmsTenthsDbfs`. Segments were joined by the median offset in overlap words
  (highest-SNR overlap points); the resulting curve was anchored to the top plateau.
- Raw rows: [`doc/data/vga_calibration_final.json`](doc/data/vga_calibration_final.json);
  processed table: [`doc/data/vga_gain_table_measured.csv`](doc/data/vga_gain_table_measured.csv).

### 4.2 Measured curve

Values below are **dB relative to the top plateau at words >= 7000**, measured as channel-power
change (more negative = less gain). The top plateau is about `50.0 dB` above the bottom plateau on
this unit; absolute anchoring is discussed below.

| Word | 94.7 | 90.7 | 98.5 | 107.5 | Mean abs (top=50) | Spread | Implemented `rtlsdrvgain.h` |
|---:|---:|---:|---:|---:|---:|---:|---:|
| -8192 | -50.22 | -46.82* | -50.28 | -49.68 | -0.06 | 3.46* | 0.00 |
| -7500 | -50.13 | -46.75* | -50.45 | -49.66 | -0.08 | 3.70* | 0.00 |
| -7000 | -50.28 | -46.71* | -50.21 | -49.50 | 0.00 | 3.56* | 0.00 |
| -6500 | -50.09 | -46.74* | -50.36 | -49.63 | -0.03 | 3.63* | 0.00 |
| -6000 | -50.02 | -46.72* | -49.96 | -49.58 | 0.15 | 3.31* | 0.15 |
| -5500 | -49.67 | -46.63* | -49.76 | -49.54 | 0.34 | 3.13* | 0.34 |
| -5000 | -48.96 | -46.52* | -48.78 | -49.16 | 1.03 | 2.64* | 1.03 |
| -4500 | -47.68 | -46.22* | -47.62 | -48.19 | 2.17 | 1.97* | 2.17 |
| -4000 | -45.64 | -45.53 | -45.84 | -45.53 | 4.36 | 0.31 | 4.36 |
| -3500 | -43.52 | -43.73 | -43.58 | -43.24 | 6.48 | 0.49 | 6.48 |
| -3000 | -41.58 | -41.56 | -41.80 | -41.21 | 8.46 | 0.58 | 8.46 |
| -2500 | -39.88 | -39.75 | -39.79 | -39.52 | 10.26 | 0.36 | 10.26 |
| -2000 | -38.20 | -38.10 | -38.16 | -37.57 | 11.99 | 0.63 | 11.99 |
| -1500 | -36.35 | -36.28 | -36.50 | -36.12 | 13.68 | 0.39 | 13.68 |
| -1000 | -34.38 | -34.36 | -34.48 | -33.97 | 15.70 | 0.51 | 15.70 |
| -500 | -32.39 | -32.35 | -32.39 | -32.41 | 17.62 | 0.07 | 17.62 |
| 0 | -30.29 | -30.37 | -30.50 | -30.37 | 19.62 | 0.21 | 19.62 |
| 500 | -28.00 | -28.04 | -28.17 | -27.58 | 22.05 | 0.59 | 22.05 |
| 1000 | -25.68 | -25.74 | -25.78 | -25.48 | 24.33 | 0.30 | 24.33 |
| 1500 | -22.86 | -22.96 | -23.05 | -22.50 | 27.16 | 0.54 | 27.16 |
| 2000 | -19.30 | -19.34 | -19.59 | -19.11 | 30.67 | 0.47 | 30.67 |
| 2500 | -15.35 | -15.33 | -15.31 | -15.14 | 34.72 | 0.21 | 34.72 |
| 3000 | -11.97 | -12.15 | -12.13 | -12.01 | 37.94 | 0.18 | 37.94 |
| 3500 | -9.31 | -9.37 | -9.28 | -9.36 | 40.67 | 0.09 | 40.67 |
| 4000 | -7.06 | -7.32 | -7.12 | -7.03 | 42.87 | 0.29 | 42.87 |
| 4220 | -6.26 | -6.19 | -6.02 | -6.41 | 43.78 | 0.39 | 43.82 |
| 4500 | -5.08 | -5.24 | -4.69 | -5.21 | 44.94 | 0.55 | 44.94 |
| 5000 | -3.44 | -3.44 | -3.48 | -3.68 | 46.49 | 0.24 | 46.49 |
| 5500 | -1.98 | -1.98 | -1.87 | -2.16 | 48.00 | 0.29 | 48.00 |
| 6000 | -0.86 | -0.84 | -0.82 | -0.98 | 49.13 | 0.17 | 49.13 |
| 6500 | -0.32 | -0.28 | -0.44 | 0.15 | 49.78 | 0.59 | 49.78 |
| 7000 | -0.05 | -0.07 | -0.12 | 0.11 | 49.97 | 0.23 | 50.00 |
| 7500 | -0.01 | -0.02 | 0.04 | -0.13 | 49.97 | 0.16 | 50.00 |
| 8191 | 0.06 | 0.09 | 0.09 | 0.02 | 50.06 | 0.08 | 50.00 |

`*` At 90.7 MHz the signal level was about 30 dB weaker than at 94.7 MHz; below word -4500 the
full-band/channel reading hit the measurement floor (about -46.8 dB relative to top). The mean
column below -4500 therefore excludes 90.7; the implemented spline uses the other three
frequencies. At 94.7/98.5/107.5 the low plateau agrees within about `0.6 dB`.

Key concrete points on this unit:

- Bottom plateau: words **-8192 through about -6500** measure flat; the curve begins to rise
  around -6000 and is clearly rising by -5000.
- Word **0** is `19.62 dB` on the implemented scale (about `30.4 dB` below top).
- Word **4220** is `43.82 dB` (`6.2 dB` below top), not the old datasheet-spline value `45.9 dB`.
- Top plateau: words **>= 7000** measure flat within about `0.1 dB`; plateau is `50.0 dB` on the
  implemented scale.
- The old voltage-mapped datasheet spline overestimated mid/high displayed gain by several dB and
  predicted a `44.2 dB` span from 4220 to -5213 while the observed channel-power span over the
  full word range is about `50 dB`.
- Implemented spline: 33 reference knots, PCHIP (Fritsch-Carlson) monotone cubic Hermite in the
  raw-word domain (runtime in `rtlsdrcalibration.cpp`), full range `-8192..8191`; min plateau
  `0.0 dB`, max plateau `50.0 dB`.

### 4.3 What is and is not known about the VGA response

- **Relative shape is well measured** at four FM-band frequencies on this unit, within about
  `0.6 dB` across 90.7ΓÇô107.5 MHz over the valid range.
- **Absolute dB is anchored, not measured.** No calibrated RF source or power meter was available.
  The `0..50 dB` anchor came from fitting the digitised old Figure 4-2 curve with a corrected
  linear voltage map (best-fit RMS residual `0.79 dB`, max `1.13 dB`; implied top plateau
  `~49.97 dB`, bottom `~-0.11 dB`). Do not treat absolute values as traceable calibration.
- **Pin voltage was not probed.** The RTL2832U word-to-pin-voltage mapping is unknown; the old
  assumption `3.3 V * (raw + 8192) / 16384` was only an assumption and is no longer used.
- **R828D and other tuner variants were not measured.**
- The VGA response was not re-measured at VHF/UHF outside the FM band; the dense frequency sweep
  shows front-end/ambient effects, not an isolated VGA-vs-frequency curve.

## 5. LNA/MIX observations `[measured]`

### 5.1 No-antenna baseline at 90.7 MHz

Antenna disconnected, external LNA off, SAGC off, DAGC off (`agc=0`), VGA word 4220
(`doc/data/baseline_no_antenna_lna_mix_90.7.json`):

| LNA | MIX | `reg05` | `reg07` | window RMS (dBFS) | window peak (dBFS) | channel power (dB) |
|---:|---:|---:|---:|---:|---:|---:|
| 15 | 14 | 159 | 110 | -28.2 | -13.1 | -29.10 |
| 12 | 14 | 156 | 110 | -28.8 | -3.7 | -32.04 |
| 8 | 14 | 152 | 110 | -32.0 | -18.6 | -35.66 |
| 4 | 14 | 148 | 110 | -33.8 | -19.2 | -37.95 |
| 0 | 14 | 144 | 110 | -34.0 | -20.5 | -38.25 |
| 15 | 7 | 159 | 103 | -33.1 | -8.5 | -35.49 |
| 15 | 0 | 159 | 96 | -36.9 | -19.8 | -42.01 |
| 0 | 0 | 144 | 96 | -39.6 | -26.5 | -44.01 |

No-antenna VGA word sweep at 90.7 MHz, LNA15/MIX14 (`baseline_no_antenna_vga_90.7.json`):
`4220 -> windowRms -27.0, chPower -29.09`; `3500 -> -30.1, -32.25`;
`2500 -> -32.3, -38.34`; `1500 -> -42.6, -45.64`; `500 -> -43.7, -50.60`;
`0 -> -46.4, -51.15`; `-500 -> -46.6, -51.65`; `-1500 -> -48.1, -52.71`;
`-2500 -> -48.9, -54.38`; `-3500 -> -52.7, -57.35`; `-4500 -> -54.2, -61.61`;
`-5213 -> -58.2, -62.96` (no clipping). This was before the full-range calibration and used the
old spline; the raw rows are archived.

### 5.2 Measured RF-combination offsets `[measured]`

During the final VGA calibration, the observed channel-power offset between RF settings at the
same VGA word (overlap words with good SNR) was:

| Frequency | `LNA15/MIX14 - LNA8/MIX0` | `LNA8/MIX0 - LNA4/MIX0` |
|---:|---:|---:|
| 90.7 MHz | 28.04 dB | 5.63 dB |
| 94.7 MHz | 28.95 dB | 10.18 dB |
| 98.5 MHz | 28.28 dB | 8.88 dB |
| 107.5 MHz | 28.42 dB | 7.31 dB |

The nominal code tables predict `15/14` vs `8/0`: `(33.5+16.1) - (19.2+0) = 30.4 dB`, and `8/0`
vs `4/0`: `19.2 - 10.0 = 9.2 dB`. The measured offsets are **not** those nominal values and the
`8/0 - 4/0` offset varies by `4.5 dB` between 90.7 and 107.5 MHz on this antenna/band setup. This
is a concrete reason not to treat stage tables as exact per-device/per-frequency truths; the
mechanism (impedance/band matching, tuner gain-table implementation, or measurement floor) was
not isolated here.

### 5.3 Built-in routine LNA/MIX calibration results at 94.7 MHz `[measured]`

The built-in calibration routine was run at 94.7 MHz on this unit after the VGA phase. It
measured all 16 LNA indices (`LNA=0..15`, fixed `MIX=0`) and all 16 MIX indices (`MIX=0..15`,
fixed `LNA=8`), using the calibrated VGA curve as the gain reference and adaptive VGA levelling.
Results are in `doc/data/builtin_calibration_example_94.7.json`, with the raw point rows in
`doc/data/builtin_calibration_stage_raw_example_94.7.json`.

| Index | Nominal LNA ref (dB) | Measured LNA (dB) | Nominal MIX ref (dB) | Measured MIX (dB) |
|---:|---:|---:|---:|---:|
| 0 | 0.0 | 0.00 | 0.0 | 0.00 |
| 1 | 0.9 | 3.53 | 0.5 | 1.32 |
| 2 | 2.2 | 7.43 | 1.5 | 3.14 |
| 3 | 6.2 | 10.46 | 2.5 | 4.79 |
| 4 | 10.0 | 12.21 | 4.4 | 6.22 |
| 5 | 11.3 | 13.79 | 5.3 | 7.61 |
| 6 | 14.4 | 16.61 | 6.3 | 9.03 |
| 7 | 16.6 | 19.43 | 8.8 | 10.45 |
| 8 | 19.2 | 22.28 | 10.5 | 11.73 |
| 9 | 22.3 | 25.21 | 11.5 | 13.21 |
| 10 | 24.9 | 26.92 | 12.3 | 14.73 |
| 11 | 26.3 | 27.99 | 13.9 | 16.18 |
| 12 | 28.2 | 29.01 | 15.2 | 17.40 |
| 13 | 28.7 | 31.74 | 15.8 | 17.32 |
| 14 | 32.2 | 34.03 | 16.1 | 17.34 |
| 15 | 33.5 | 33.65 | 15.3 | 17.35 |

Cross-check against the independent channel-power overlap measurements in section 5.2:

- Calibrated `LNA8 - LNA4 = 22.28 - 12.21 = 10.07 dB`; external `LNA8/MIX0 - LNA4/MIX0`
  measurement at 94.7 MHz was `10.18 dB` (difference `0.11 dB`).
- Calibrated `(LNA15 - LNA8) + (MIX14 - MIX0) = (34.03 - 22.28) + 17.34 = 29.09 dB`;
  external `LNA15/MIX14 - LNA8/MIX0` measurement was `28.95 dB` (difference `0.14 dB`).

This confirms both that the nominal LNA/MIX tables are significantly off on this unit (by up to
~3 dB and ~2.4 dB respectively) and that the built-in stage calibration agrees with the
independent measurement. Note that the measured MIX indices 12ΓÇô15 are nearly flat on this unit
(`17.40, 17.32, 17.34, 17.35 dB`), which is preserved from the measurement rather than the nominal
table's 15.3 dB drop at index 15.

### 5.4 Earlier partial OTA sweeps

Partial sweeps at 90.7, 94.7, 98.5 and 107.5 MHz exist in `doc/data/` (`ota_partial_*.json`,
`ota_fullword_94.7_high_rf.json`, `ota_high_tail_*.json`, `ota_lowgain_highrf_*.json`,
`ota_rf_combo_overlap_94.7.json`). They are earlier passes with different RF/gain ranges and are
kept as raw evidence; where they disagree slightly with the final stitched calibration, the final
`vga_calibration_final.json` / `vga_gain_table_measured.csv` run is authoritative.

## 6. Frequency response and 3-D matrix `[measured]`

### 6.1 No-antenna 5-point baseline

Antenna disconnected, external LNA off, SAGC off, DAGC off, LNA15/MIX14, VGA word 4220
(`doc/data/baseline_no_antenna_freq_5points.json`):

| MHz | window RMS | RMS | peak | clip | SNR report | channel power |
|---:|---:|---:|---:|---:|---:|---:|
| 90.7 | -27.0 | -27.0 | -13.8 | 0 | 0.9 | -29.23 |
| 145 | -29.0 | -29.0 | -14.8 | 0 | 1.1 | -33.06 |
| 433.92 | -33.6 | -33.6 | -14.5 | 0 | 2.9 | -39.02 |
| 915 | -36.0 | -36.4 | -18.0 | 0 | 1.1 | -40.79 |
| 1090 | -36.4 | -36.6 | -20.5 | 0 | 1.4 | -40.79 |

These are noise-floor/ambient readings with no antenna, not an absolute sensitivity curve.

### 6.2 Dense 39-frequency x 6-setting sweep (antenna connected)

Conditions: antenna connected, external LNA off, SAGC off, DAGC off, BFMDemod 512 kS/s, each
`(frequency, setting)` point patched then left 850 ms; one device report + channel report per
point; 39 frequencies from 25 to 1766 MHz, six settings:

1. `min_0_0_vgaMin`: LNA 0, MIX 0, VGA pin word -8192 (bottom plateau, ~0 dB)
2. `lna0_mix0_vga4220`: LNA 0, MIX 0, VGA word 4220 (~43.8 dB)
3. `lna15_mix14_vgaMin`: LNA 15, MIX 14, VGA word -8192 (~49.6 dB nominal)
4. `lna15_mix14_vga2000`: LNA 15, MIX 14, VGA word 2000 (~30.7 dB VGA; ~80.3 dB total nominal)
5. `lna15_mix14_vga4220`: LNA 15, MIX 14, VGA word 4220 (~43.8 dB VGA; ~93.4 dB total nominal)
6. `lna15_mix14_vgaMax`: LNA 15, MIX 14, VGA word 8191 (~50 dB VGA; ~99.6 dB total nominal)

All 234 points are in
[`doc/data/frequency_response_3d_tidy.csv`](doc/data/frequency_response_3d_tidy.csv) and the wide
matrix in
[`doc/data/frequency_response_3d_matrix.csv`](doc/data/frequency_response_3d_matrix.csv); the SVG
3-D projections are
[`frequency_response_3d_channel_power.svg`](doc/data/frequency_response_3d_channel_power.svg)
and
[`frequency_response_3d_rms.svg`](doc/data/frequency_response_3d_rms.svg). `windowRms` values
(dBFS) for all 39 points:

```text
| MHz | RMS 0/0 -8192 | RMS 0/0 4220 | RMS 15/14 -8192 | RMS 15/14 2000 | RMS 15/14 4220 | RMS 15/14 8191 |
|---:|---:|---:|---:|---:|---:|---:|
| 25 | -46.8 | -38.3 | -43.8 | -45 | -36.8 | -28.2 |
| 50 | -47.3 | -38 | -51.3 | -31.4 | -19.2 | -13.8 |
| 70 | -47.3 | -38.6 | -57 | -33.1 | -25.7 | -20.1 |
| 88 | -47 | -38.5 | -25.6 | -18.3 | -4.8 | -2.6 |
| 90.7 | -47.1 | -38 | -46 | -20.3 | -6.8 | -3.3 |
| 94.7 | -42.4 | -27.4 | -20.1 | -2.3 | -1.5 | -1.8 |
| 98.5 | -47.3 | -33.5 | -14.9 | -14.5 | -4.5 | -3.8 |
| 107.5 | -47 | -38.1 | -23.1 | -16.1 | -3.4 | -1.7 |
| 120 | -47.3 | -38.1 | -54.2 | -21 | -12.1 | -7.4 |
| 145 | -47.3 | -38.6 | -56.4 | -36.6 | -24.8 | -18.9 |
| 174 | -47 | -38.6 | -31.8 | -25.3 | -12.3 | -6 |
| 200 | -47 | -38 | -51.8 | -32.1 | -15.7 | -12.9 |
| 225 | -47.3 | -38 | -53.9 | -33.6 | -22.1 | -15.8 |
| 250 | -47.3 | -38.6 | -40.2 | -34.3 | -21.5 | -15.3 |
| 300 | -47 | -38.4 | -34.3 | -27.8 | -15.7 | -8.5 |
| 315 | -47.1 | -38.1 | -54.9 | -37.4 | -21.1 | -12.9 |
| 350 | -47.3 | -38.1 | -56.6 | -37.7 | -27 | -20.7 |
| 400 | -47.3 | -38.7 | -42.8 | -43.1 | -31.4 | -25.3 |
| 433.92 | -47.1 | -38.1 | -50.8 | -44.2 | -31.1 | -26.8 |
| 450 | -47.3 | -38.1 | -60.9 | -39.2 | -31.4 | -25.4 |
| 500 | -47.3 | -38.7 | -35.8 | -39.5 | -32.9 | -23.3 |
| 550 | -47.1 | -38.7 | -41.3 | -45 | -34.4 | -28.3 |
| 600 | -47.1 | -38.1 | -60.4 | -28.7 | -21 | -27.5 |
| 650 | -47.3 | -38.2 | -61 | -33.8 | -33.2 | -24.4 |
| 700 | -47.3 | -38.7 | -44.2 | -45.2 | -34.6 | -28.4 |
| 750 | -47.1 | -38.1 | -26.4 | -44.9 | -34.2 | -27.8 |
| 800 | -47.2 | -38.1 | -60.9 | -29.3 | -23.7 | -20.5 |
| 850 | -47.3 | -38.7 | -60.9 | -44 | -33.9 | -28 |
| 900 | -47.1 | -38.7 | -37.6 | -45.2 | -34.8 | -28.7 |
| 915 | -47.1 | -38.1 | -61.1 | -43.1 | -34.1 | -28.7 |
| 950 | -47.3 | -38.2 | -59.1 | -40.3 | -32.5 | -27.1 |
| 1000 | -47.4 | -38.7 | -46.1 | -45.3 | -34.8 | -28.4 |
| 1090 | -47.1 | -38.2 | -46.7 | -45.3 | -34.9 | -28.8 |
| 1200 | -47.2 | -38.2 | -60.9 | -44.3 | -34.6 | -28.8 |
| 1300 | -47.4 | -38.7 | -61 | -45.2 | -34.9 | -29.2 |
| 1400 | -47.1 | -38.7 | -50.4 | -45.4 | -35 | -28.8 |
| 1500 | -47.1 | -38.2 | -57.8 | -44.8 | -35 | -28.9 |
| 1600 | -47.3 | -38.2 | -60.8 | -44.8 | -35.3 | -29.4 |
| 1766 | -47.3 | -38.7 | -34.4 | -39.1 | -25.4 | -18.5 |
```

`channelPowerDB` values for all 39 points:

```text
| MHz | Ch 0/0 -8192 | Ch 0/0 4220 | Ch 15/14 -8192 | Ch 15/14 2000 | Ch 15/14 4220 | Ch 15/14 8191 |
|---:|---:|---:|---:|---:|---:|---:|
| 25 | -53.08 | -42.31 | -64.75 | -50.66 | -38.5 | -32.17 |
| 50 | -52.94 | -42.06 | -56.25 | -33.84 | -21.45 | -14.49 |
| 70 | -53.07 | -42.11 | -61.7 | -43.01 | -29.8 | -23.87 |
| 88 | -53.03 | -42.28 | -59.35 | -35.04 | -21.88 | -19.45 |
| 90.7 | -52.99 | -42.07 | -46.61 | -17.93 | -4.67 | -0.95 |
| 94.7 | -41.11 | -24.81 | -17.08 | 1.39 | 1.37 | 1.36 |
| 98.5 | -52.63 | -41.56 | -43.05 | -12.29 | -2.13 | -1.63 |
| 107.5 | -52.85 | -41.54 | -45.25 | -13.55 | -0.54 | 1.07 |
| 120 | -53.11 | -42.18 | -59.2 | -39.58 | -26.89 | -20.4 |
| 145 | -52.94 | -42.19 | -60.75 | -42.3 | -28.56 | -21.92 |
| 174 | -53.07 | -42.06 | -57.1 | -41.57 | -28.59 | -22.6 |
| 200 | -53.1 | -42.12 | -56.62 | -35.74 | -22.59 | -16.71 |
| 225 | -52.99 | -42.01 | -57.91 | -35.21 | -21.99 | -15.78 |
| 250 | -52.97 | -42.05 | -57.89 | -36.62 | -23.47 | -17.18 |
| 300 | -53.01 | -42.09 | -53.75 | -31.23 | -19.04 | -11.69 |
| 315 | -53.16 | -42.14 | -59.5 | -41.95 | -28.69 | -22.46 |
| 350 | -53.02 | -42.23 | -61.28 | -43.26 | -30.7 | -24.37 |
| 400 | -53.22 | -42.25 | -65.32 | -48.26 | -35.43 | -29.17 |
| 433.92 | -53.06 | -42.08 | -65.2 | -49.59 | -37.11 | -30.76 |
| 450 | -53.05 | -42.26 | -65.58 | -49.3 | -37.34 | -31.06 |
| 500 | -53.02 | -42.24 | -65.48 | -49.89 | -37.66 | -31.42 |
| 550 | -53.01 | -42.15 | -65.58 | -50.58 | -38.64 | -32.45 |
| 600 | -53 | -42.22 | -65.22 | -49.17 | -36.53 | -32.09 |
| 650 | -53.16 | -42.2 | -65.74 | -50.8 | -38.86 | -32.44 |
| 700 | -53.16 | -42.35 | -65.9 | -50.84 | -38.7 | -32.39 |
| 750 | -52.97 | -42.27 | -65.62 | -50.36 | -38.39 | -31.72 |
| 800 | -53.12 | -42.33 | -65.91 | -50.85 | -38.92 | -32.28 |
| 850 | -53.08 | -42.05 | -65.62 | -50.92 | -38.89 | -32.65 |
| 900 | -53.11 | -42.26 | -65.86 | -50.96 | -38.97 | -32.55 |
| 915 | -53.05 | -42.29 | -65.5 | -51.12 | -38.91 | -32.68 |
| 950 | -53.21 | -41.92 | -63.96 | -50.88 | -38.92 | -32.64 |
| 1000 | -53.08 | -42.11 | -65.59 | -51.01 | -39 | -32.72 |
| 1090 | -53.08 | -42.25 | -63.43 | -51.11 | -39.02 | -32.78 |
| 1200 | -52.97 | -42.27 | -65.07 | -51.08 | -39.01 | -32.78 |
| 1300 | -52.94 | -42.22 | -65.71 | -51.11 | -39.18 | -32.86 |
| 1400 | -53.13 | -42.21 | -65.63 | -51.02 | -39.23 | -32.91 |
| 1500 | -53.36 | -42.31 | -65.75 | -50.89 | -39.1 | -32.97 |
| 1600 | -53.12 | -41.93 | -65.37 | -51.07 | -39.16 | -32.84 |
| 1766 | -53.11 | -42.24 | -62.83 | -43.91 | -30.98 | -24.67 |
```

Observed clipping (`windowClip` > 0) cells:

```text
Clipping rows:
```

Concrete observations from this sweep:

- **Bottom-gain floor is flat across the whole 25ΓÇô1766 MHz range** on this unit:
  `min_0_0_vgaMin` window RMS is `-46.8..-47.4 dBFS` and channel power `-52.6..-53.4 dB` at every
  non-FM frequency; at 94.7 MHz the strong local station still raises the output to
  `RMS -42.4`, `ch -41.1` even at minimum gain. This is a useful observed datum: at LNA0/MIX0/VGA
  bottom the receiver output is essentially frequency-flat.
- `lna0_mix0_vga4220` is also flat outside the FM band: window RMS `-38.0..-38.7 dBFS`, channel
  power `-42.0..-42.4 dB` at all non-FM frequencies, with strong stations at 94.7
  (`RMS -27.4, ch -24.8`) and 98.5 (`RMS -33.5, ch -41.6`).
- At `LNA15/MIX14/VGA -8192` the **FM band is heavily active** (88ΓÇô107.5 MHz; e.g. 94.7 RMS
  `-20.1`, 98.5 `-14.9`, 107.5 `-23.1`), and many other frequencies show ambient/interference
  bursts (e.g. 25, 50, 70, 88, 120, 174, 250, 300, 500, 550, 600, 700, 750, 800, 900, 950, 1000,
  1090, 1400, 1500, 1766) while channel power away from those bands stays around `-56..-66 dB`.
- At the highest gain settings the ADC clips widely, especially on FM broadcast stations:
  at 94.7 MHz `LNA15/MIX14/VGA 2000` clips `44.26 %`, `4220` clips `53.65 %`, `8191` clips
  `49.32 %`; 107.5 MHz clips `12.49 %` at 4220 and `47.74 %` at 8191; 98.5 clips even at
  `LNA15/MIX14/VGA -8192` (`1.67 %`, peak `0.1 dBFS`) with an already clipped/high-level input;
  88 MHz clips `4.61 %` at 4220 and `29.23 %` at 8191. Off-FM clipping at max gain also appears at
  50, 70, 120, 174, 300, 315, 600, 800 and 1766 MHz (table in `frequency_response_3d_matrix.csv`).
- **The dense sweep is an antenna + environment + receiver measurement, not an isolated tuner
  frequency response.** The only clean frequency-flat datum is the bottom-gain floor above. The
  no-antenna 5-point baseline (section 6.1) is the better (still not absolute) noise-floor view.
  An absolute frequency response per gain stage requires a tracked signal generator and/or
  disconnecting the antenna and repeating the dense sweep; neither was available in this bench
  session.

## 7. SAGC closed-loop measurements `[measured]`

Antenna disconnected, multi-frequency SAGC target sweep from the earlier session
(`doc/data/sagc_closed_loop_no_antenna_5freq.json`; at this time the old datasheet spline and the
`-5213` clamp were in use, so the word values reflect that controller/spline, not the current
one). At 90.7 MHz:

| Target dBFS | Commanded word | Achieved window RMS | Achieved channel power | clip |
|---:|---:|---:|---:|---:|
| -12 | 4220 | -26.9 | -29.01 | 0 |
| -24 | 4220 | -26.9 | -28.73 | 0 |
| -30 | 3497 | -30.1 | -31.87 | 0 |
| -36 | 2549 | -35.6 | -37.51 | 0 |
| -42 | 1574 | -42.3 | -44.97 | 0 |
| -48 | -1177 | -47.7 | -52.09 | 0 |
| -54 | -3803 | -54.4 | -58.67 | 0 |
| -60 | -5213 | -58.4 | -62.74 | 0 |

At 145, 433.92, 915 and 1090 MHz the same sweep was archived; for example at 433.92 MHz the loop
remained at word 4220 for targets -12, -24 and -30 (achieved -34.8 dBFS) and moved to 3846 at
-36, 2679 at -42, 736 at -48, -1696 at -54, -3647 at -60. At 915 MHz it stayed at 4220 through
target -36 and reached -42..-60 with words 2942, 1081, -1215, -3172. At 1090 MHz it stayed at
4220 through -36 and used 2951, 1109, -1394, -4053 for -42..-60. These rows document the loop's
range/rail behaviour; all raw rows are in the JSON.

Closed-loop check on the deployed final build (FM config, 90.7 MHz, antenna connected, SAGC on,
target -12 dBFS, LNA15/MIX14): loop settled at word `3221` (`~38.8 dB` on the measured VGA curve),
window RMS `-12.0 dBFS`, peak `-2.0 dBFS`, clip `0 %`, channel power `-9.8 dB`, pilot locked.

Percentage-tandem SAGC check on the deployed build (FM config, 93.3 MHz, antenna connected, SAGC
on, target -12 dBFS, FM broadcast profile): loop converged and stayed still at shared percentage
~59%, word `1654`, LNA index `9` (`R05=0x99`), MIX index `8` (`R07=0x68`), window RMS
`-12.3..-12.5 dBFS`, clip `0 %`. With the previous 45/80 ms, 3.5 dB/step constants the same
signal limit-cycled between words about `-1700` and `+5500` (RMS swinging roughly `-7` to `-40
dBFS`); the slower profile constants above removed the cycle `[measured]`.

## 8. Current control model `[code]`

1. **Main Gain slider:** 0..100% maps linearly to LNA 0..15, MIX 0..14 and VGA word
   -8192..+8191 in parallel (percentage of each range, not equal dB).
2. **VGA is part of the main Gain slider** in manual mode. The wide VGA row is the 14-bit pin
   word; moving it sets `vgaMode=true` and writes `rtlAgc`.
3. **SAGC** drives the same shared percentage for LNA, MIX and VGA at once, except that a stage
   whose hardware LNA AGC or MIX AGC checkbox is on is left to that AGC. SAGC off freezes the
   last driven VGA word into `rtlAgc`.
4. **Slider display** follows the live LNA/MIX register indices and VGA word, so it shows the
   position of stages settled by an AGC as well as manual settings.
5. **Total gain row** is the calibrated sum of the live LNA + MIX + active VGA stage gains.
6. **`agcMode=5`** is used by the SAGC checkbox (the WebAPI schema description should list it).
7. **SW AGC target** is adjustable in 0.1 dB steps in the GUI (slider + spin box); WebAPI stays whole dB.

## 9. Other observed hardware/register behaviour

- R820T `r82xx_set_freq()` rewrites R820T `0x0C` (VGA code/mode) to the driver's code-8 state on
  retune; plugin restores user VGA fields after retune `[code]`.
- Register writes are verified by readback and rolled back on failure; failed transfers are logged
  `[code]`. Raw register readback values (`reg05`, `reg07`, `reg0C`, `p1_0c`, etc.) are exposed in
  the device report.
- VGA pin word full range `-8192..8191` was exercised without readback failure on this unit; no
  out-of-range encoding exists beyond signed 14-bit.
- DAGC was not separately swept in this bench session; its +18 dB digital boost and step response
  numbers in the SAGC profile comments come from earlier plugin development, not from a new
  measurement in `doc/data/`.
- The actual R820T IF filter bandwidth readback (`R0A/R0B` decoded) and FIR tap readback
  (`2119 default`, `2048 wide flat`) are exposed in the reports; no independent filter-response
  sweep was performed here.

## 10. Per-device variation and the built-in calibration routine

Every measured number here belongs to **one** dongle (`09574439`, R820T). Another unit may have a
different VGA plateau/span, different LNA/MIX step deltas, different band/frequency response, and
different clipping/overload points. The hardcoded `rtlsdrvgain.h` table is therefore only a
fallback; it must not be presented as a universal R820T datasheet.

### 10.1 Running the built-in calibration (GUI)

The Wide view has a **Calibration** row with a **Calibrate** button (Stop cal while running) and
a status/readback label. The button tooltip shows the active tables and the calibration file
path. It calibrates **VGA**, then **LNA**, then **MIX** on the current device.

1. Tune the receiver to a strong steady signal with good headroom (an FM broadcast carrier worked
   on this unit). Keep the antenna connected. LNA/MIX calibration needs enough signal that even
   LNA index 0 / LNA 8 + MIX index 0 stays above the measurement floor after VGA levelling; if
   the signal is too weak or too hot the routine fails with the reason rather than saving bad
   tables.
2. Click **Calibrate**. The routine runs in the device thread with raw register access for about
   two minutes. Progress is shown as `done/total`.
3. On success the label shows `saved`; the calibration file path and raw-data path are in the
   tooltip and log (`RTLSDRThread::calFinalize: saved ...`). On failure it shows `failed`; the
   tooltip/log explains why (for example, top plateau clipped, bottom plateau missing, no segment
   overlap, implausible span, or register write failure). The previous curve stays active on
   failure.

What the routine does `[code]`:

- Saves the current R820T `0x05/0x07/0x0C` registers, RTL2832U page-1 `0x0C/0x0D` IF_AGC state,
  DAGC setting, and whether SAGC was running.
- Stops SAGC if active, turns DAGC off, puts LNA/MIX in manual mode and selects R820T VAGC pin
  mode, then sweeps the signed 14-bit VGA word in three RF segments:
  - `LNA15/MIX14`: -8192, -7500, -7000, -6500, -6000, -5500, -5000, -4500, -4000, -3500, -3000,
    -2500, -2000, -1500, -1000, -500, 0, 500, 1000, 1500, 2000, 2500, 3000, 3500, 4000, 4220,
    4500, 5000, 5500, 6000, 6500, 7000, 7500, 8191 (stops at the first clipped/hot word);
  - `LNA8/MIX0`: -2500, -2000, -1500, -1000, -500, 0, 500, 1000, 1500, 2000, 2500, 3000, 3500,
    4000, 4220, 4500, 5000, 6000, 7000, 8191 (stops at the first clipped/hot word);
  - `LNA4/MIX0`: 500, 1000, 1500, 2000, 2500, 3000, 3500, 4000, 4220, 4500, 5000, 5500, 6000,
    6500, 7000, 7500, 8191 (stops at the first clipped/hot word).
- Each point waits 250 ms to settle and 800 ms dwell (> one complete 500 ms window), and is
  accepted only if `clip == 0` and peak `<= -1 dBFS`. The measurement is the device 500 ms
  `windowRms`.
- Segments are stitched at overlap words, selecting the highest-SNR overlap points and using the
  median dB offset. The RF-gain step between segments must give the same offset (spread
  `<= 2 dB`) at **every** overlap word; a drifting offset means the station faded during the
  sweep or the low-gain overlap was noise-floor dominated, and the run is rejected. The stitched
  curve must cover the bottom plateau (words `<= -6000`) and top plateau (words `>= 7000`); it is
  anchored bottom = `0 dB` with top = the measured span, gains are made monotone, and the result
  must have a 35ΓÇô65 dB span and at least 8 points. Runtime interpolation and the SAGC inverse use
  PCHIP monotone cubic Hermite, so a non-decreasing table cannot overshoot or produce multiple
  inverse branches.
- Saves (schema 2, same file):
  - `<SDRangel AppConfigLocation>/rtlsdr_vga_calibration.json` - `points` array of
    `{"word": int, "gainDb": dB}` for VGA, plus `lnaGainDb` (16 values, relative to LNA index 0
    = 0 dB), `mixGainDb` (16 values, relative to MIX index 0 = 0 dB), `meta` (VGA capture) and
    `stageMeta` (LNA/MIX capture). The button tooltip shows the exact path on the running
    system; on this Windows installation it resolved to
    `C:\Users\donal\AppData\Local\f4exb\SDRangel\rtlsdr_vga_calibration.json`.
  - `<same directory>/rtlsdr_vga_calibration_raw.json` - every accepted/rejected VGA sweep point
    with segment, word, window RMS, peak, clip and validity, plus overlap offsets and meta.
  - `<same directory>/rtlsdr_stage_calibration_raw.json` - every LNA/MIX calibration point
    (phase, index, lna, mix, VGA word, window RMS, peak, clip, VGA gain dB, `q = level - VGA dB`).
- If the VGA phase succeeds, the routine immediately runs two further sweeps without restoring
  the hardware in between:
  - **LNA calibration**: fixed `MIX=0`; `LNA=0..15`. For each index the VGA pin word is adjusted
    adaptively (using the just-calibrated VGA curve) to target `-25 dBFS` within `┬▒5 dB`, with
    peak `<= -1.5 dB` and no clip, and only inside the VGA linear word range `-5000..5500` (off
    both flat plateaus). If levelling does not converge, or the signal is too weak/strong to
    settle in that word range, the run fails with the stage/index/word reason. After a final
    1050 ms window measurement, `q = windowRms - VGA_gain(word)` is recorded. The LNA table is
    `q[i] - q[0]` (index 0 = 0 dB reference); all 16 points must be valid (`clip==0`,
    peak `<= -1 dB`, level `> -45 dBFS`, word inside `-5000..5500`).
  - **MIX calibration**: fixed `LNA=8`; `MIX=0..15`, same adaptive VGA levelling, final window
    measurement and `q` calculation. The MIX table is `q[i] - q[0]` (index 0 = 0 dB reference).
    `MIX=15` is measured as well, so the slight drop at index 15 on R820T is preserved rather
    than forced monotone.
  - Before saving, stage tables are checked for plausibility: LNA span 20ΓÇô60 dB, MIX span
    8ΓÇô30 dB, no entry below -1 dB and no drop greater than 1 dB between adjacent indices. The
    same checks are applied when loading a saved file, so an implausible saved table is ignored
    in favour of the built-in nominal table.
  - The stage sweep uses `level - VGA_gain` so it does not require the VGA loop to hold an exact
    target; it only needs every stage point to stay in the linear VGA region, out of clipping
    and above the floor.
- Restores the saved R820T registers, IF_AGC state, DAGC state, and restarts SAGC if it was
  active before calibration.
- Applies the new VGA and LNA/MIX tables **immediately** to the VGA readout, SAGC inverse, gain
  ladder/readbacks and total-gain readout; the file is loaded automatically on the next start.
  Delete the file to return to the built-in 33-point VGA reference table and nominal LNA/MIX
  tables. `rtlsdrcalibration.cpp` implements persistence and runtime interpolation;
  `rtlsdrgainmap.h`, the GUI and the thread read the active tables through it.

### 10.1.1 Test run on this unit

The routine was executed at **94.7 MHz** on the bench dongle (`09574439`) with the new build.
Result: `saved`, 34 stitched VGA points spanning `49.85 dB`, 16/16 LNA points and 16/16 MIX
points valid. Files written were:

- `C:\Users\donal\AppData\Local\f4exb\SDRangel\rtlsdr_vga_calibration.json`
- `C:\Users\donal\AppData\Local\f4exb\SDRangel\rtlsdr_vga_calibration_raw.json`
- `C:\Users\donal\AppData\Local\f4exb\SDRangel\rtlsdr_stage_calibration_raw.json`

Copies are archived in `doc/data/builtin_calibration_example_94.7.json`,
`builtin_calibration_vga_raw_example_94.7.json` and
`builtin_calibration_stage_raw_example_94.7.json`. Immediately after the run the live GUI readback
showed the calibrated values (for example LNA 15 = `33.8 dB`; MIX 14 = `17.3 dB`, total `59.5 dB`
with VGA at word -2940), and the FM configuration was restored to 90.7 MHz with SAGC target -12
(measured window RMS -11.9 dBFS, pilot locked, clip 0).

### 10.1.2 Failure case observed at 96.5 MHz (2026-12-18)

A calibration run at 96.5 MHz on a weaker/fading signal exposed two failure modes that the
routine now rejects:

- **Segment overlap drift**: high/mid overlap differences drifted from about `16.0` to `26.5 dB`
  across the overlap words (spread `10.5 dB`), and mid/low overlap spread was `3.5 dB`, versus
  `0.5 dB` on the valid 94.7 run. The stitched curve came out at a compressed `43.29 dB` span
  with a flat spot around words 2500ΓÇô3000 (`31.40 -> 31.66 dB`). Because the curve was nearly
  flat there, the SAGC inverse jumped between branches when the loop operated in that region,
  producing the observed rapid word oscillation (about 2400ΓÇô3200 counts) at certain main-gain
  ladder positions on 93.3 MHz.
- **Stage sweep on the VGA top plateau**: the 96.5 LNA sweep sat at word `8191` for all 16 LNA
  indices (levels `-32` to `-16 dBFS`). LNA gain measured only `16.2 dB` instead of the usual
  `~34 dB`, because the VGA was outside its linear region. The bad file was backed up and the
  valid 94.7 calibration was restored; the new linear-range and plausibility checks now prevent
  such a run from saving, and PCHIP interpolation removes inverse overshoot even if a table
  contains flat intervals.

### 10.2 What the built-in routine still does not do

- It calibrates VGA + LNA + MIX at the **single currently tuned frequency and signal plate**. It
  does not yet average across several frequencies, calibrate the interaction of every
  LNA├ùMIX├ùfrequency combination, or capture the full frequency├ùgain 3-D matrix automatically.
  The dense frequency-response dataset in `doc/data/` was captured with the external sweep
  procedure in `doc/data/README.md`. Because LNA/MIX offset measurements here varied with
  frequency (section 5.2), a user should run the routine at the frequency band of interest (and
  ideally repeat/average externally if multi-band accuracy is needed).
- LNA/MIX calibration uses the VGA curve as its gain reference, so any relative error in the VGA
  curve carries into the stage tables; absolute stage gains remain anchored to the VGA curve's
  0..span convention.
- If the signal is so strong that every top-word segment clips at its first point, or so weak
  that the top plateau / a stage index cannot be measured above `-45 dBFS`, the routine
  deliberately fails rather than save a bad table; choose a different steady signal/attenuation
  and retry. A failure in the LNA/MIX phase leaves the already-saved VGA calibration in place.
- The absolute top value is the measured span from bottom to top, not a traceable power/voltage
  calibration.

## 11. Unknowns / explicitly not measured

- Absolute sensitivity, noise figure, and pin-voltage scaling (no calibrated source/power meter
  or voltage probe).
- Isolated tuner frequency response without antenna/environment, especially across each R820T
  band/tracking-filter setting and per gain stage.
- DAGC transfer curve/step response in this session; R828D or other tuner variants; other units.
- Temperature/voltage dependence and long-term drift.
- VGA response outside 90.7ΓÇô107.5 MHz (only the bottom/top frequency sweep and 5 no-antenna
  baseline points touch other bands).
- A universal "correct" stage order; the implementation now uses a simple percentage-of-range
  tandem across LNA/MIX/VGA, not a datasheet-mandated order.

## 12. Gain distribution advice: main Gain slider, VGA and SAGC

### 12.1 What each control actually controls

- **Main Gain slider** is a 0..100% control that moves **LNA, MIX and VGA together**, each by
  the same percentage of its own control range: LNA index 0..15, MIX index 0..14 and VGA pin
  word -8192..+8191. It does not equalise dB between stages.
- **VGA** is the R820T IF gain stage after the mixer. In pin mode it is controlled by the
  signed 14-bit `IF_AGC_MAN_VAL` word (`rtlAgc`): `-8192` is the bottom plateau (~0 dB),
  `+8191` is the top plateau (~50 dB on this unit). It is a digital control word, not a power
  switch.
- **SAGC** is a software loop on the same shared percentage: it moves manual LNA, MIX and VGA
  together to hold `swAgcTarget` RMS (currently -12 dBFS). Any stage whose hardware LNA/MIX AGC
  checkbox is on is left to that hardware AGC; SAGC then moves only the remaining stages.
- **Gain slider readout** is derived from the live LNA/MIX chip indices and the VGA word, so it
  shows the common percentage including stages settled by a hardware AGC.

### 12.2 SAGC and the gain slider

With SAGC on, the main Gain slider is locked: SAGC owns the shared percentage and reduces or
raises all three stages together until RMS reaches the target. If hardware LNA/MIX AGC is switched
on, SAGC only moves VGA (or whatever remains manual), and the slider readout includes the LNA/MIX
indices read back from the tuner.

The loop constants are deliberately slow (400/550 ms, max 0.8 dB per 20 ms step) because the
queued USB gain write plus asynchronous sample path has ~100-150 ms of latency; faster constants
made the loop oscillate across its full range. Deadband is 0.05 dB and percentage resolution is
0.001%, so the SAGC target can be set in 0.1 dB steps and match the measured DAGC setpoint
(-11.7 dBFS). Keep the VGA word off its plateaus for headroom: the practical test is
`windowClip == 0` with peak below full scale and audio quality good.

### 12.3 What "VGA pegged" means, and whether it can damage the unit

| VGA word state | Meaning | Consequence |
|---|---|---|
| Top rail (`+8191`, gain ~50 dB) | SAGC wants more VGA gain than the stage can give; total gain is at the bottom of its budget for the current target. | SAGC can still reduce gain if the signal gets stronger, but cannot raise it on a fade; RMS falls below target and the ADC uses fewer bits. **No overvoltage/overpower condition.** |
| Bottom rail (`-8192`, gain ~0 dB) | SAGC wants less VGA gain than the stage can give; the signal is too hot for the selected front-end gain and target. | Risk of ADC clipping; check `windowClip == 0` and peak; lower the main Gain slider, narrow RF bandwidth, or attenuate. |
| Sloped middle (roughly `-5000..+5500`, best kept inside about `-2000..+4000`) | Loop has gain range both ways. | Normal control headroom. |

**Does a pegged VGA damage the dongle?** There is no damage mechanism in a pegged gain word:
the R820T VGA is an IF variable-gain stage and the 14-bit word is its control input, not a
power setting. This unit's full word range `-8192..+8191` was exercised during the calibration
sweeps without failure (section 4). The relevant stress indicators are the actual signal
levels: `windowClip == 0` and a peak below full scale are healthy; a top-rail VGA word at
-12 dBFS RMS with 0 % clip is not an overload condition. The reason to avoid pegging is loss
of SAGC headroom and poorer use of the ADC, not fear of hardware damage. (The one real
precaution remains normal RF practice: do not feed excessive RF power/DC into the antenna
input.)

### 12.4 Practical procedure

1. Pick the SAGC target: **-12 dBFS** leaves headroom on FM; watch `windowPeak` and `clip`.
2. With SAGC on, the main Gain slider is locked. Let SAGC settle, then check the displayed
   percentage and the VGA word: the VGA should sit inside its sloped range (roughly
   `-2000..+4000`) with `clip == 0`.
3. If the VGA is on the **top** rail while RMS is below target: switch SAGC off, raise the
   main Gain slider (it raises all three stages), and switch SAGC back on. If the VGA is on the
   **bottom** rail or clipping: lower the slider, reduce RF bandwidth, or add attenuation.
4. For weak signals, a higher shared percentage gives more LNA/mixer gain; for strong local
   stations lower it and use the RF filter/bandwidth to reject neighbours. If hardware LNA/MIX
   AGCs are enabled, SAGC leaves those stages to them and moves only VGA.

### 12.5 Worked example: 93.3 MHz (2026-12-18)

SAGC on, FM broadcast profile, target -12 dBFS, antenna connected. The percentage-tandem loop
converged and held at shared percentage ~59%: LNA index 9 (`R05=0x99`), MIX index 8
(`R07=0x68`), VGA word **1654**, window RMS **-12.3..-12.5 dBFS**, clip **0 %**.

Earlier tests with the old equal-dB ladder and a VGA-only SAGC showed the slider/basis mismatch
and loop limit cycle documented in sections 7 and 8; those observations are historical, not the
current control model.

## 13. Percentage-tandem control, SAGC stability and AGC probe findings (2026-12-18)

### 13.1 Gain slider and Total gain

- Main Gain slider is 0..100% with LNA index `0..15`, MIX index `0..14` and VGA pin word
  `-8192..+8191` each mapped linearly in its own range (not equal dB). WebAPI `gain` 0..496
  maps linearly to 0..100%.
- SAGC drives the same shared percentage for manual stages. If a stage's hardware LNA/MIX AGC
  is on, SAGC leaves that stage to the hardware AGC and moves only the remaining manual stages
  (VGA only when both hardware AGCs are on).
- Total gain is the calibrated sum of the live LNA + MIX + active VGA stage gains: VGA uses the
  pin-word curve when VGA pin mode is active and the VGA code table in code mode. When a
  hardware AGC owns a stage whose gain has not been measured it is prefixed `~`.
- Main Gain slider readout is the same calibrated total in dB (not a percentage). LNA/MIX/VGA
  rows show index, calibrated dB and percentage of each stage's range; after a `T` probe the AGC
  row snaps the deduced dB to the nearest calibrated LNA/MIX step and shows that range percentage.
- SW AGC target supports 0.1 dB steps (`-60.0..0.0 dBFS`) via slider plus editable spin box;
  internal settings field is stored in tenths (serialization key 53); WebAPI `swAgcTarget`
  remains whole dB for compatibility and rounds when read.

### 13.2 SAGC loop findings

- Earlier fast constants (FM 45/80 ms attack/release, 3.5 dB max step, 0.5 dB deadband) caused
  a ±15 dB limit cycle because write/measure latency is about 100-150 ms. Slow constants
  (FM 400/550 ms; NFM 350/650; AM 600/1100; SSB 300/700; DAGC 400/500), max step 0.8 dB
  (clip backoff 0.7 dB), slope-normalized steps and 0.001% percentage resolution removed the
  cycle.
- Deadband is 0.05 dB (0.10 dB AM). With the old 0.5 dB deadband + 0.1% step, tenths-of-a-dB
  target changes did not move VAGC at all (word parked at e.g. 1650 while target was changed).
- Each loop step computes the local dB-per-percent slope of the percentage ladder so loop gain
  stays consistent across the VGA curve and discrete LNA/MIX steps.
- Verified 93.3 MHz FM broadcast, SAGC target -12.0 dBFS: settled word 1654, LNA 9, MIX 8,
  window RMS -12.3..-12.5 dBFS, clip 0. Target -11.7 dBFS settled at -11.7 dBFS (word 1687 at
  93.3 MHz) within acceptable margin.
- At 96.1 MHz with both hardware AGCs on and SAGC on, target -11.6 dBFS, VAGC dithers around
  2266..2321 counts while window RMS moves about ±0.25 dB; this is normal loop dithering.

### 13.3 T AGC gain probe: methods and defects found/fixed

- The `T` button appears on the Total gain line whenever LNA AGC or MIX AGC is on (one or both).
  With SAGC on it uses the VAGC word difference while SAGC holds the output level. With SAGC
  off (and DAGC off) it takes over the VAGC pin temporarily, levels the output to a fixed
  `-24 dBFS` reference using the calibrated VGA curve, re-levels to that same output RMS for
  each AGC phase (all manual, LNA AGC only, MIX AGC only), and derives the AGC gain from the
  calibrated VGA word difference. It restores the original AGC mode bits, R0C mode, and cached
  IF_AGC_MAN fields/word on completion or failure.
- **Defect 1 — raw RMS dBFS difference (SAGC off):** using the dBFS RMS change across arbitrary
  gain-slider positions was non-linear with signal level (quantisation low, compression/clipping
  high), so deduced AGC gains changed with the gain slider. Replaced by fixed-reference
  calibrated VGA leveling. With that method at 104.3 MHz, SAGC off/DAGC off: 50% slider gave
  LNA AGC 32.6 dB, MIX AGC 16.8 dB; 77% slider gave LNA AGC 31.9 dB, MIX AGC 17.2 dB (spread
  ~0.7/0.4 dB from discrete steps/measurement, versus the buggy 32.7 vs 27.6 dB before).
- **Defect 2 — stale 500 ms window:** the probe could accept the window that existed before
  the AGC-mode change (4 x 120 ms ticks can finish before the next 500 ms window updates),
  returning the old manual value or a random mix depending on slider position. Fixed with a
  window sequence counter `m_windowSeq`; every phase/leveling step requires fresh windows after
  the change.
- **Defect 3 — SAGC-on settle too strict:** requiring VAGC word within 6 counts and RMS within
  0.20 dB on every 120 ms tick never passed on a noisy station (dither ±30 counts/±0.25 dB),
  so `T` timed out at 96.1 MHz. Fixed by averaging four fresh 500 ms windows and accepting RMS
  within 0.8 dB of target; SAGC-off leveling tolerance also loosened to 0.15 dB.
- **Defect 4 — VGA row not restored after SAGC-off probe:** the probe restored the chip word
  but not the cached IF_AGC_MAN fields, leaving the VGA row showing the last levelled word.
  Fixed to update the cached `if_agc_man`/`hi`/`lo` fields and pin word on restore.
- Measured probe results with the fixed SAGC-on method:
  - 107.5 MHz, SAGC target -11.6 dBFS, LNA AGC on, MIX manual: LNA AGC 33.0 dB, MIX 10
    (14.5 dB), VGA 3334 (39.3 dB), Total 86.7 dB.
  - 104.3 MHz, SAGC target -11.6 dBFS, LNA AGC on: LNA AGC 32.3 dB (100%), MIX 10
    (14.5 dB), VGA 3512 (40.2 dB), Total 87.0 dB.
  - 96.1 MHz, SAGC target -11.6 dBFS, LNA+MIX AGC both on: LNA AGC 32.8 dB (100%),
    MIX AGC 16.9 dB (86%), VGA 2309 (32.6 dB), Total 82.3 dB, window RMS -11.6 dBFS, clip 0.

### 13.4 UI regression fixes

- Wide panel no longer shows a horizontal scrollbar that covered the Gain mode/Total gain row
  above the level table; sliders can shrink and the level table shows all four columns
  (Window/Pk/RMS/Clip) within the dock width at 364 px.
- Main Gain readout and Total gain use dB; VGA row includes its range percentage; AGC rows
  include index/percentage then deduced dB+percentage after `T`; SAGC target uses tenths spin box.
