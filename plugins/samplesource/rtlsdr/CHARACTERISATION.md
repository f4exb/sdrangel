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
| Plugin build | `inputrtlsdr.dll` built from branch `feature/rtlsdr-register-controls`, commit `18694b8ec` |
| Antenna | OTA antenna connected, external LNA **off** (unless a section says antenna disconnected) |
| Default demod | BFMDemod, centre frequency moved by retuning; 512 kS/s baseband (1.024 MS/s device rate, decimation 2) |

The dongle is one sample. The VGA table in `rtlsdrvgain.h` is a **unit-specific default** for this
unit, not a universal R820T constant. No per-device measurement is provided; treat these
values as nominal.

## 2. Measurements, units and caveats

All dBFS values come from SDRangel's device report or BFMDemod report:

| Field | Definition in this plugin |
|---|---|
| `rmsTenthsDbfs` | RMS of the raw 8-bit I/Q samples in the last block, relative to full scale (`127` = 0 dBFS) |
| `windowRmsTenthsDbfs` | RMS over the last complete 500 ms window of device samples (all blocks in the window) |
| `windowPeakTenthsDbfs` | largest single-sample magnitude in the last 500 ms window, dBFS |
| `windowClipHundredths` / `clip` | percentage of samples in the 500 ms window at a rail (`0`/`255`) |
| `channelPowerDB` | BFMDemod channel power (`GetMagSqLevels` power at the demodulator input before audio) |
| `pilotPowerDB` | BFMDemod pilot level (normalised by BFMDemod, not a constant-amplitude source for gain measurement) |

Important measurement caveats:

- **Full-band RMS and channel power are not interchangeable.** The full-band `windowRms` includes
  the whole 512 kHz passband plus any out-of-channel signals/interference; `channelPowerDB` is the
  narrower BFMDemod channel measurement. In the strong-signal measurement runs, channel power
  gave a cleaner VGA curve; in the dense frequency sweep, full-band RMS is dominated by ambient
  bursts and strong stations.
- **Clip detection matters.** `clip > 0` or a peak at `0.1 dBFS` means the 8-bit ADC is railed; that
  point is not a linear gain measurement. Example: at 94.7 MHz, LNA15/MIX14, VGA word -500 had
  `18.24 %` clipped samples while word -1000 had `0 %`.
- **Static repeatability at fixed settings** was good (window RMS repeat samples varied by about
  `0.02ΓÇô0.1 dB` in quiet conditions). Sweeps still show occasional 0.3ΓÇô0.6 dB variation from
  signal fading or environment, so the VGA curve is an average across runs/frequencies.
- **No traceable signal generator, power meter, or pin-voltage probe was used.** Absolute gains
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
VAGC pin via `IF_AGC_MAN_VAL`. Selecting SAGC turns DAGC off `[code]`. The 2026-12-29 bench in
[`doc/AGC-DAGC-bench-notes.md`](doc/AGC-DAGC-bench-notes.md) found that this bit regulated SDR
output to about -11.7 dBFS across a wide LNA range (not a fixed +18 dB boost), while the datasheet
`en_dagc` p1 0x11[0] and hidden `DVBT_DAGC_TRG_VAL` p1 0x12 affected `dagc_val` readback without
moving SDR RMS in the initial tests.

### 3.2 Stage tables used by the current code `[code, provenance: plugin/librtlsdr tables]`

These are the tables currently used for the dB readouts and the composite gain slider. They were
not all re-measured index-by-index in this session; treat them as nominal tables, not reference
per-device truths.

LNA index gain (dB): `0.0, 0.9, 2.2, 6.2, 10.0, 11.3, 14.4, 16.6, 19.2, 22.3, 24.9, 26.3, 28.2, 28.7, 32.2, 33.5`.

MIX index gain (dB): `0.0, 0.5, 1.5, 2.5, 4.4, 5.3, 6.3, 8.8, 10.5, 11.5, 12.3, 13.9, 15.2, 15.8, 16.1, 15.3`
(index 14 is the R820T maximum; index 15 is 0.8 dB lower).

VGA code gain table used when `vgaMode=false` (dB): `-4.7, -2.1, 0.5, 3.5, 7.7, 11.2, 13.6, 14.9, 16.3, 19.5, 23.1, 26.5, 30.0, 33.7, 37.2, 40.8`.
`vgaCode=8` is the driver/default datum (`16.3 dB` on this table).

### 3.3 Current composite Gain slider: linear-dB ladder in 0.01 dB steps `[code]`

The main Gain slider is a linear-dB control covering **0.00..99.60 dB in 0.01 dB steps** (slider
integer range 0..9960). For each position `targetDb`:

| Stage | Control range | Mapping |
|---|---|---|
| LNA | index `0..15` | nearest index to `targetDb/99.6` of 33.5 dB (its own max gain) |
| MIX | index `0..14` (index 15 is 0.8 dB lower) | nearest index to `targetDb/99.6` of 16.1 dB |
| VGA (pin mode) | word mapped through inverse reference spline | exact dB remainder `targetDb - LNA - MIX` (0..50 dB) |

The table above is the **Equal percentage** plan, and is the default under **Auto** for the
manual slider and all non-ADS-B SAGC profiles. The **Gain distribution** dropdown selects the
allocation plan for both the manual ladder and SAGC:

| Selection | Allocation |
|---|---|
| Auto (0) | LNA > MIX > VGA for ADS-B profile 5; Equal percentage for everything else |
| Equal percentage (1) | each stage at the same percentage of its own maximum dB; VGA exact remainder |
| Equal dB share (2) | water-fill equal dB to LNA/MIX/VGA, spilling past a capped stage |
| Equal step index (3) | LNA and MIX at the same fraction of their discrete index range; VGA remainder |
| Front-end cap 75/50/25 % (4–6) | balanced allocation with LNA/MIX capped at 75/50/25 % of their max; VGA absorbs remainder (front-end allowed past cap above VGA's 50 dB range) |
| LNA > MIX > VGA (7) | fill LNA to max, then MIX, then VGA (max noise-figure priority / ADS-B Auto) |
| LNA > VGA > MIX (8) | LNA first, VGA next, MIX last |
| MIX > LNA > VGA (9) | MIX first, LNA next, VGA last |
| MIX > VGA > LNA (10) | MIX first, VGA next, LNA last |
| VGA > LNA > MIX (11) | VGA first, LNA next, MIX last |
| VGA > MIX > LNA (12) | VGA first, MIX next, LNA last (max front-end headroom) |

Total commanded gain stays the same across plans; only the LNA/MIX/VGA split changes. Hardware
LNA/MIX AGC stages still override any stage they own. WebAPI key: `gainDistribution` (0..12).

Stage readbacks use the same 0..100% of stage-max gain scale; LNA/MIX snap to their nearest
discrete index and the VGA absorbs the remainder through the inverse spline so total gain
advances linearly in dB. The raw LNA/MIX/VGA controls are compact rotary knobs on single-line
stage rows (label, knob, AGC checkbox where applicable, readback); the main Gain slider and
WebAPI fields remain for combined trim/override. The WebAPI `gain` field keeps its stock `0..496`
(0.0..49.6 dB, 0.1 dB steps) scale and maps linearly to the 0.00..99.60 dB slider range; the GUI
slider itself steps in 0.01 dB via the explicit LNA/MIX/VGA settings. Measured linearity
(2026-12-19) is in section 14.

Moving the slider (outside SAGC, or as the profile-5 override) puts LNA/MIX into manual mode
(`lnaGainMode=1`, `mixGainMode=0`) and sets `vgaMode=true` with the VGA pin word in `rtlAgc`.
Raw LNA/MIX/VGA values remain writable through the WebAPI settings fields. The main slider's
displayed position is computed from the live LNA
and MIX indices read back from the chip (`R05`/`R07`) and the VGA word, so it reflects stages
settled by an AGC as well as manual values `[code]`.

### 3.4 VGA state, SAGC and current coupling facts `[code]`

- **VGA code mode** (`vgaMode=false`): R820T `0x0C[3:0]` selects one of 16 VGA codes; `vgaCode=8`
  default is 16.3 dB on the plugin table. The wide panel shows only the VGA readback now;
  `vgaMode` and the signed 14-bit pin word are written through SAGC or the WebAPI settings.
- **VGA pin mode** (`vgaMode=true`): R820T `VGA_MODE=1`; the IF VGA gain is set by the
  `IF_AGC_MAN_VAL` word (manual `rtlAgc` or SAGC loop).
- **SAGC on**: one software loop produces a **floating-point total gain in dB** (not a 14-bit
  word or integer percentage), maps it onto the shared 0.01 dB linear-dB ladder using the
  selected **Gain distribution** plan (Auto: equal percentage for normal profiles, LNA-first for
  ADS-B), and moves manual LNA, MIX and the VGA pin word together to hold the `swAgcTarget` RMS
  target (default -10 dBFS; saved FM config uses -12 dBFS). If the LNA AGC or MIX AGC checkbox is
  on, that stage is left to the tuner hardware AGC and SAGC moves only the stages that remain
  manual (VGA only if both are on) `[code]`. SAGC always double-checks the actual chip R05/R07
  mode bits and manual indices: `swAgcApplyStages()` reads the register block on every stage
  apply, SAGC requests a periodic verification every 10 control steps, and `applySettings()`
  immediately reasserts SAGC's manual LNA/MIX targets whenever `lnaGainMode`/`mixGainMode`
  changes. This prevents a hardware AGC handover from leaving stale low manual indices on the
  chip until the gain slider is moved `[code, verified 2026-12-22]`.
- **SAGC off**: the GUI toggle freezes the last stage values into the manual settings (`rtlAgc`
  word for VGA) `[code]`.
- **Main Gain slider with SAGC on**: locked for the RMS-target profiles (SAGC owns the ladder
  position). For the ADS-B clip-guard profile 5 it remains enabled as a controlled override/
  reseed: moving it jumps the SAGC gain to that ladder position, writes only stages that are
  not owned by a hardware AGC, clears the latched clip-guard hold, and then holds the new gain
  until clipping/peak guard requires another backoff. Outside SAGC, moving it moves all three
  stages in tandem `[code]`.
- **Total gain row**: sums the live LNA + MIX + active VGA stage gains in dB using the reference
  tables, choosing the VGA pin-word curve in pin mode and the VGA code table in code mode; `~`
  prefixes the value when a hardware AGC owns a stage whose internal gain has not been measured.
  The compact LNA/MIX/VGA rows show a rotary knob, index, dB and percentage of each stage's
  range.
- **SW AGC target**: stored and adjustable internally in 0.1 dB steps (-60.0..0.0 dBFS); the WebAPI
  integer `swAgcTarget` field remains whole dB for compatibility (value is rounded when read).
- **SAGC loop constants** (`SwAgcProfile`, control period ~20 ms): FM broadcast
  `60/400/550 ms` average/attack/release, deadband `0.05 dB`, max step `0.8 dB`, clip backoff
  `0.7 dB`; NFM `80/350/650`, deadband `0.05`, max step `0.8`; AM broadcast `1000/600/1100`,
  deadband `0.10`, max step `0.7`; Ham SSB `100/300/700`, deadband `0.05`, max step `0.8`;
  DAGC match `50/400/500`, deadband `0.05`, max step `0.8`; ADS-B clip guard (index 5)
  ignores the RMS target entirely: it starts at the current gain and regulates peak headroom.
  Any ADC clipping (any clipped sample in a ~20 ms step, aggregated across every block in the
  step) or a step peak >= -3.0 dBFS immediately decreases gain by the calculated amount needed
  to put the peak at the post-backoff point just below the clip-band edge (edge minus profile
  backoff, -5 dBFS by default), proportional to the overload. Stale samples in flight are
  counted too, but the already-commanded decrease is subtracted from their measured excess so
  the same overload cannot be subtracted twice (no overshoot); a larger peak stacks an
  immediate extra decrease. After the 8-step (~0.16 s) settle window samples are treated as
  fresh and persistent clipping triggers another calculated decrease. Otherwise the gain
  creeps upward at 20 dB per 15 s (~1.33 dB/s) as soon as the recent peak (profile-controlled
  release, default 2.5 dB/s so pulses are remembered across gaps) falls below -9.0 dBFS. **Custom...** (index 6) uses the editable parameter string
  `swAgcCustom` and selects either the RMS target loop (`mode=0`) or the peak/clip guard loop
  (`mode=1`) with all of the constants above exposed in the Custom SAGC profile editor
  (`rmsTau`, `attack`, `release`, `deadband`, `maxStep`, `clipBackoff`, `clipThreshold`,
  `peakGuard`, `targetPeak`, `peakDecay`, `maxRise`, `riseGain`, `holdoff`). The editor has
  Defaults, Copy FM / Copy ADS-B guard presets, Load/Save to a text file, and Apply selects
  Custom in the profile list. Missing or malformed values fall back to defaults and every value
  is clamped to a safe range.
  Loop steps work directly on the floating-point dB
  gain through the linear-dB ladder (constant dB-per-percent slope), with no 14-bit or integer
  percentage state. The older 45/80 ms and 3.5 dB/step constants limit-cycled by about 15 dB
  because the write/measure path has ~100-150 ms of latency; a 0.5 dB deadband and 0.1% step
  also made tenths-of-a-dB target changes do nothing `[measured]`.
- **ADS-B clip guard code**: the state machine is in `rtlsdrclipguard.h` so it can be tested
  independently of USB hardware. It uses headroom-tracking: current-gain start, an immediate
  proportional gain decrease on ANY ADC clipping or peak >= -3 dBFS calculated to land at the
  post-backoff point below the clip-band edge, with stale-sample commanded drops tracked so
  repeats are not subtracted twice (no overshoot) while larger peaks stack; an 8-step settle
  window then treats samples as fresh so persistent clipping acts again. Peak tracker release
  is controlled by `peakDecay` (default 2.5 dB/s, holding pulse peaks across gaps) and upward
  creep at 20 dB per 15 s (~1.33 dB/s) starts when the recent peak is below -9 dBFS. A manual Gain slider override/reseed resets the peak tracker
  and records any commanded decrease so stale high-gain samples are not double-counted. Restart/reseed: SAGC off/on keeps the current stages;
  Stop/Start resets to the seeded gain; switching profiles (even while SAGC is enabled but the
  loop is not yet active) starts/restarts the SAGC loop and tracks from the current gain. The
  main Gain slider remains enabled while profile 5 is active (WebAPI `gain` follows the same
  path) and writes only stages not owned by hardware AGCs.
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
  raw-word domain (runtime in `rtlsdrgaincurve.cpp`), full range `-8192..8191`; min plateau
  `0.0 dB`, max plateau `50.0 dB`.

### 4.3 What is and is not known about the VGA response

- **Relative shape is well measured** at four FM-band frequencies on this unit, within about
  `0.6 dB` across 90.7ΓÇô107.5 MHz over the valid range.
- **Absolute dB is anchored, not measured.** No reference RF source or power meter was available.
  The `0..50 dB` anchor came from fitting the digitised old Figure 4-2 curve with a corrected
  linear voltage map (best-fit RMS residual `0.79 dB`, max `1.13 dB`; implied top plateau
  `~49.97 dB`, bottom `~-0.11 dB`). Do not treat absolute values as traceable measurement.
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
`-5213 -> -58.2, -62.96` (no clipping). This was before the full-range measurement and used the
old spline; the raw rows are archived.

### 5.2 Measured RF-combination offsets `[measured]`

During the final VGA measurement, the observed channel-power offset between RF settings at the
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

### 5.4 Earlier partial OTA sweeps

Partial sweeps at 90.7, 94.7, 98.5 and 107.5 MHz exist in `doc/data/` (`ota_partial_*.json`,
`ota_fullword_94.7_high_rf.json`, `ota_high_tail_*.json`, `ota_lowgain_highrf_*.json`,
`ota_rf_combo_overlap_94.7.json`). They are earlier passes with different RF/gain ranges and are
kept as raw evidence; they are non-traceable OTA measurements and are superseded where they
differ from the later full-range sweep.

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

1. **Main Gain slider:** 0.00..99.60 dB in 0.01 dB steps (integer range 0..9960). For each
   target dB, LNA/MIX take the nearest index to the same percentage of their own max gain and
   the VGA takes the exact inverse-spline dB remainder, so total gain is linear in dB and all
   three stage percentages stay aligned.
2. **VGA is part of the main Gain slider** in manual mode. The compact stage rows show a
   rotary knob, index/word, dB and percentage.
3. **SAGC** outputs a floating-point dB gain mapped directly onto the same linear-dB ladder for
   LNA, MIX and VGA at once, except that a stage whose hardware LNA AGC or MIX AGC checkbox is
   on is left to that AGC. SAGC off freezes the last stage values into the manual settings.
4. **Slider display** follows the live LNA/MIX register indices and VGA word, so it shows the
   position of stages settled by an AGC as well as manual settings.
5. **Total gain row** is the reference sum of the live LNA + MIX + active VGA stage gains.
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
- DAGC/AAGC initial bench notes (2026-12-29) are in
  [`doc/AGC-DAGC-bench-notes.md`](doc/AGC-DAGC-bench-notes.md); the earlier `+18 dB` description
  of the DAGC checkbox was not reproduced as a fixed boost because the bit regulated output to
  about -11.7 dBFS. A full DAGC/AAGC target sweep is still pending.
- The actual R820T IF filter bandwidth readback (`R0A/R0B` decoded) and FIR tap readback
  (`2119 default`, `2048 wide flat`) are exposed in the reports; no independent filter-response
  sweep was performed here.

## 11. Unknowns / explicitly not measured

- Absolute sensitivity, noise figure, and pin-voltage scaling (no reference source/power meter
  or voltage probe).
- Isolated tuner frequency response without antenna/environment, especially across each R820T
  band/tracking-filter setting and per gain stage.
- Full DAGC/AAGC target-register mapping and step response (initial notes in `doc/AGC-DAGC-bench-notes.md`); R828D or other tuner variants; other units.
- Temperature/voltage dependence and long-term drift.
- VGA response outside 90.7ΓÇô107.5 MHz (only the bottom/top frequency sweep and 5 no-antenna
  baseline points touch other bands).
- A universal "correct" stage order; the implementation uses a linear-dB ladder across
  LNA/MIX/VGA (nearest same-% front-end indices, VGA inverse-spline remainder), not a
  datasheet-mandated order.

## 12. Gain distribution advice: main Gain slider, VGA and SAGC

### 12.1 What each control actually controls

- **Main Gain slider** is a **linear-dB control** covering 0.00..99.60 dB in **0.01 dB steps**
  (integer range 0..9960). The split across LNA (index 0..15), MIX (index 0..14) and the VGA pin
  word follows the selected **Gain distribution** plan. Default **Auto** uses equal percentage
  for manual gain (nearest entries to the same percentage of each stage's own maximum, VGA exact
  remainder) and LNA-first for ADS-B SAGC. The stage readback percentages therefore stay aligned
  under Default/Auto while total gain is linear in dB.
- **Gain distribution** dropdown (Wide view, WebAPI `gainDistribution` 0..12): Auto, Equal
  percentage, Equal dB share, Equal step index, Front-end cap 75/50/25 %, and all six stage
  priority orders (LNA>MIX>VGA, LNA>VGA>MIX, MIX>LNA>VGA, MIX>VGA>LNA, VGA>LNA>MIX, VGA>MIX>LNA).
  It changes only the stage split for the same total gain; hardware AGC-owned stages stay under
  tuner control. Front-end headroom vs weak-signal noise figure is selectable directly.
- **VGA** is the R820T IF gain stage after the mixer. In pin mode its gain is set by the
  signed 14-bit `IF_AGC_MAN_VAL` word (`rtlAgc`): `-8192` is the bottom plateau (~0 dB),
  `+8191` is the top plateau (~50 dB on this unit). It is a digital control word, not a power
  switch.
- **SAGC** is a software loop producing a **floating-point total gain in dB** (not a 14-bit or
  integer-percentage word), mapped directly onto the linear-dB ladder: it moves manual LNA, MIX
  and VGA together to hold `swAgcTarget` RMS (saved FM config uses -12 dBFS). Any stage whose
  hardware LNA/MIX AGC checkbox is on is left to that hardware AGC; SAGC then moves only the
  remaining stages.
- **Gain slider readout** is derived from the live LNA/MIX chip indices and the VGA word, shown
  in dB to 0.01 dB, so it reflects stages settled by a hardware AGC as well.

### 12.2 SAGC and the gain slider

With SAGC on, the main Gain slider is locked: SAGC owns the ladder position and adjusts all
manual stages together in 0.01 dB gain steps until RMS reaches the target. If hardware LNA/MIX
AGC is switched on, SAGC only moves the stages that remain manual, and the slider readout includes
the LNA/MIX indices read back from the tuner.

The RMS loop constants are deliberately slow (400/550 ms, max 0.8 dB per 20 ms step) because the
queued USB gain write plus asynchronous sample path has ~100-150 ms of latency; faster constants
made the loop oscillate across its full range. Deadband is 0.05 dB and the SAGC output is a
floating-point dB value on the 0.01 dB ladder, so the SAGC target can be set in 0.1 dB steps and
match the measured DAGC setpoint (-11.7 dBFS). Keep the VGA word off its plateaus for headroom:
the practical test is `windowClip == 0` with peak below full scale and audio quality good.

### 12.3 What "VGA pegged" means, and whether it can damage the unit

| VGA word state | Meaning | Consequence |
|---|---|---|
| Top rail (`+8191`, gain ~50 dB) | SAGC wants more VGA gain than the stage can give; total gain is at the bottom of its budget for the current target. | SAGC can still reduce gain if the signal gets stronger, but cannot raise it on a fade; RMS falls below target and the ADC uses fewer bits. **No overvoltage/overpower condition.** |
| Bottom rail (`-8192`, gain ~0 dB) | SAGC wants less VGA gain than the stage can give; the signal is too hot for the selected front-end gain and target. | Risk of ADC clipping; check `windowClip == 0` and peak; lower the main Gain slider, narrow RF bandwidth, or attenuate. |
| Sloped middle (roughly `-5000..+5500`, best kept inside about `-2000..+4000`) | Loop has gain range both ways. | Normal control headroom. |

**Does a pegged VGA damage the dongle?** There is no damage mechanism in a pegged gain word:
the R820T VGA is an IF variable-gain stage and the 14-bit word is its control input, not a
power setting. This unit's full word range `-8192..+8191` was exercised during the measurement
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
4. For weak signals, a higher slider dB setting gives more LNA/mixer gain; for strong local
   stations lower it and use the RF filter/bandwidth to reject neighbours. If hardware LNA/MIX
   AGCs are enabled, SAGC leaves those stages to them and moves only the remaining manual stages.

### 12.5 Worked example: 93.3 MHz (2026-12-18, historical)

SAGC on, FM broadcast profile, target -12 dBFS, antenna connected. The then-current
percentage-tandem loop converged and held at shared percentage ~59%: LNA index 9 (`R05=0x99`),
MIX index 8 (`R07=0x68`), VGA word **1654**, window RMS **-12.3..-12.5 dBFS**, clip **0 %**.
That percentage-tandem mapping has since been replaced by the linear-dB 0.01 dB ladder (section
14); the observed stability and RMS figures remain representative.

Earlier tests with the old equal-dB ladder and a VGA-only SAGC showed the slider/basis mismatch
and loop limit cycle documented in sections 7 and 8; those observations are historical.

## 13. Percentage-tandem control, SAGC stability and AGC probe findings (2026-12-18, historical)

Sections 13.1-13.2 describe the percentage-tandem gain model as it stood before 2026-12-19; the
current mapping is the linear-dB 0.01 dB ladder and float SAGC output in section 14. The AGC probe
findings in 13.3 and UI fixes in 13.4 still apply.

### 13.1 Gain slider and Total gain (historical percentage-tandem model)

- Then: Main Gain slider was 0..100% with LNA index `0..15`, MIX index `0..14` and VGA pin word
  `-8192..+8191` each mapped linearly in its own range (not equal dB). WebAPI `gain` 0..496
  mapped linearly to 0..100%. Superseded by the 0.01 dB linear-dB ladder (section 3.3/14).
- SAGC drives the same shared percentage for manual stages. If a stage's hardware LNA/MIX AGC
  is on, SAGC leaves that stage to the hardware AGC and moves only the remaining manual stages
  (VGA only when both hardware AGCs are on).
- Total gain is the reference sum of the live LNA + MIX + active VGA stage gains: VGA uses the
  pin-word curve when VGA pin mode is active and the VGA code table in code mode. When a
  hardware AGC owns a stage whose gain has not been measured it is prefixed `~`.
- Main Gain slider readout is the same reference total in dB (not a percentage). LNA/MIX/VGA
  rows show index, reference dB and percentage of each stage's range; after a `T` probe the AGC
  row snaps the deduced dB to the nearest reference LNA/MIX step and shows that range percentage.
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
- (Historical percentage-tandem model.) Each loop step computed the local dB-per-percent slope
  of the percentage ladder; the current linear-dB ladder has a constant dB-per-percent slope and
  the loop works directly in floating-point dB.

## 14. Linear-dB 0.01 dB gain ladder, float SAGC and ADS-B headroom guard (2026-12-19)

- **Gain slider:** positions 0..9960 represent 0.00..99.60 dB in 0.01 dB steps. For target dB,
  LNA index is the nearest of 0..15 to `target/99.6 x 33.5 dB`, MIX index nearest of 0..14 to
  `target/99.6 x 16.1 dB`, and the VGA pin word is the inverse-spline word for the exact
  remainder `target - LNA - MIX` dB. Stage readbacks use percent of each stage's max gain
  (the raw stage controls are now rotary knobs on single-line rows); main Gain/SAGC readouts
  use 2-decimal dB.
- **SAGC output:** floating-point total gain in `m_swAgcGainDb` (dB); no 14-bit word or integer
  percentage state. Each ~20 ms step maps the float dB target straight to the stages (only the
  final hardware stage write is quantized). RMS profiles use the existing slow time constants
  and 0.05 dB deadband.
- **ADS-B clip guard (profile 5):** starts at the current gain (no gain jump). Any ADC clip
  (any clipped sample) or 20 ms step peak >= -3.0 dBFS immediately decreases gain by the
  calculated proportional overload amount to the post-backoff point below the edge; stale
  samples are counted but already-commanded decrease is subtracted to prevent overshoot, while
  larger peaks stack. A settle window then treats samples as fresh; persistent clipping acts
  again. Otherwise gain creeps upward at 20 dB per 15 s (~1.33 dB/s) as soon as the
  profile-released recent peak (default 2.5 dB/s) is below -9.0 dBFS. The 2026-12-21 fixed-VGA
  study (LNA/MIX fixed 15/14, SAGC off, VGA words 0..2600) had shown word 0 (peak -13.4
  dBFS) decoded 17.0 ADS-B/s with CRC 30.3/s, as good as or better than near-clip words
  1500..2600 (peak -2.3 to +0.1 dBFS, 9.9..17.3 ADS-B/s, CRC 38.5..46.3/s), which had
  motivated a latched hold-only experiment; the latched version made recovery impossible and
  was replaced by prompt headroom tracking again (2026-12-29).
- **Measured linearity (live hardware readback, 1090 MHz, all AGCs off):**
  - Full range 0.00..99.50 dB in 0.50 dB steps (200 points): 200/200 register-matched; error
    mean -0.0002 dB, max |error| 0.0038 dB; step mean 0.5000 dB, min 0.4930, max 0.5055,
    stdev 0.0021 dB; linear fit residual max 0.0039 dB, rms 0.0014 dB.
  - Fine 45.00..47.00 dB in 0.01 dB steps (201 points): 201/201 register-matched; error mean
    +0.0002 dB, max |error| 0.0027 dB; step mean 0.0100 dB, min 0.0051, max 0.0150,
    stdev 0.0016 dB.
  - Stage percentage spread (max-min of LNA/MIX/VGA percent of own max): mean 4.9% (max 11.5%)
    full range; mean 10.7% (max 12.1%) in the 45-47 dB window.
  - Every sweep sample verified LNA manual bit=1 (`R05[4]`), MIX manual bit=0 (`R07[4]`),
    `swAgc=0`, `agc=0` (DAGC off). Raw CSV:
    `C:\Users\donal\AppData\Local\Temp\opencode\gain_linear_001db.csv` (session temp).
- Verified 93.3 MHz FM broadcast, SAGC target -12.0 dBFS: settled word 1654, LNA 9, MIX 8,
  window RMS -12.3..-12.5 dBFS, clip 0. Target -11.7 dBFS settled at -11.7 dBFS (word 1687 at
  93.3 MHz) within acceptable margin.
- At 96.1 MHz with both hardware AGCs on and SAGC on, target -11.6 dBFS, VAGC dithers around
  2266..2321 counts while window RMS moves about ±0.25 dB; this is normal loop dithering.

### 13.3 AGC gain probe: methods and defects found/fixed

- The AGC gain probe is not exposed in the settings dialog. With SAGC on it uses the VAGC word
  difference while SAGC holds the output level. With SAGC
  off (and DAGC off) it takes over the VAGC pin temporarily, levels the output to a fixed
  `-24 dBFS` reference using the reference VGA curve, re-levels to that same output RMS for
  each AGC phase (all manual, LNA AGC only, MIX AGC only), and derives the AGC gain from the
  reference VGA word difference. It restores the original AGC mode bits, R0C mode, and cached
  IF_AGC_MAN fields/word on completion or failure.
- **Defect 1 — raw RMS dBFS difference (SAGC off):** using the dBFS RMS change across arbitrary
  gain-slider positions was non-linear with signal level (quantisation low, compression/clipping
  high), so deduced AGC gains changed with the gain slider. Replaced by fixed-reference
  reference VGA leveling. With that method at 104.3 MHz, SAGC off/DAGC off: 50% slider gave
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

## 15. Torture / stress test findings (2026-12-20)

Run on the integrated Windows x64 test build (master + all open PRs) with the SAGC raw-USB
traffic reduction in commit `b848eddcf`. RTL-SDR R820T (Nooelec NESDR SMArt v5), live antenna,
FM broadcast and ADS-B 1090 MHz, driven through the WebAPI while recording device reports and
`sdrangel-stderr.log` (`i2c wr failed`, `failed with -9/-5`, `rollback`, `device lost`).

| Test | Result | Evidence / notes |
|---|---|---|
| **FM SAGC soak, 4 min** | PASS | 240/240 samples `rawRegisterAccess=1`; zero new I2C/NACK/rollback/device-lost lines; RMS -11.62 dBFS mean, stdev 0.39; one transient clip burst max 3.21% window clip (peak +0.1 dBFS). |
| **Tuning storm: 101 hops, 88-108 MHz, SAGC FM on** | PASS | 101/101 frequencies verified by readback; `raw=1` throughout; zero log errors. |
| **Parameter churn: 55 ops** (RF bandwidth, sample rate, FIR profile, RF filter bypass, DAGC/SAGC toggles, profiles/targets, stage fields, AGC modes) | PASS | All readbacks valid, `raw=1` throughout, zero log errors. |
| **Reload storm via WebAPI `PUT /deviceset/0/device` + `POST .../run`** | **RAPID RELOADS FAIL** | 0.35 s between cycles crashed SDRangel in `sdrbase.dll` (`0xc0000005`) after 2-3 cycles, with `QMdiArea::removeSubWindow` warnings and a sample-FIFO overflow just before. This is a core/UI reload race, not an `inputrtlsdr` crash. After the crash Windows left the NESDR in "device cannot start" (code 10) until unplug/replug. Slower cycles (2.5 s settle before Run) passed 3/3 with `raw=1` and zero errors. **Do not drive reload faster than the UI/engine completes it; after a crash, replug the dongle.** |
| **SAGC stress:** target -30..0 dBFS; FM/NFM/AM/SSB/DAGC profiles | PASS | RMS tracked targets (at -30..-9 within ~0.2-0.5 dB; above -9 input/ADC headroom limits RMS near -6.8); clip 0% up to -9 target, 0.02-0.13% at -6/0 targets; profiles held -11.7..-12.3 dBFS; one transient `-9` retried. FM SAGC profile is 0; ADS-B profile 5 regulates peaks near -4.5 dBFS, not RMS. |
| **Full gain torture:** 0-99.6 dB in 0.1 dB forward and reverse + 45.00-47.00 dB in 0.01 dB, SAGC/DAGC/LNA/MIX AGC off | PASS | 2,194/2,194 register matches, `raw=1` every point; total-gain error vs target mean -0.0000 dB, max abs 0.0042 dB; fine 0.01 dB segment max abs 0.0027 dB; zero log errors. |
| **ADS-B/FM alternation** | PARTIAL / UNRESOLVED | Three cycles 1090 MHz ADS-B clip guard (profile 5) <-> 98.5 MHz FM (profile 0). `raw=1` every cycle, FM recovered to -12.0 dBFS / 0% clip with pilot lock. A dynamically added default ADSBDemod channel (rfBandwidth 2.4 MS/s) showed 470,349 correlators with 100% `preambleFails` and 0 decoded frames/aircraft; this was not reproduced against the saved ADS-B preset, so it is not established whether it was RF/signal, preset settings or channel-init order. Alternation also produced 3 I2C / ~8 retried `-9` lines. Retest with the saved ADS-B configuration before drawing conclusions. |
| **Short-term stability** | OBSERVED | After all tests, app alive, FM 98.5 MHz SAGC -12 dBFS, raw=1, registers valid, RMS -11.9..-12.0 dBFS, clip 0%; 1 retried log error in 10 s; ~918 handles / ~323 MB working set. This is a snapshot, not a formal leak test. |

**Operating notes for testers:**
- On FM always select SAGC profile **FM broadcast** (index 0) with target -12 dBFS; the ADS-B
  clip-guard profile (index 5) is peak-regulating and is not an RMS FM AGC.
- SAGC target 0 to -6 dBFS intentionally drives the ADC close to/into clipping on FM; use -12
  dBFS for clean reception.
- The SAGC live path now skips the R82xx block read unless LNA/MIX changed and writes only changed
  IF_AGC bytes using cached state, falling back to the full verified safe-order write on any
  inconsistency/failure. Persistent raw-control failures are counted; stop/reload abandons a
  poisoned handle instead of calling `rtlsdr_close` (prevents the libusb-1.0 close crash), and
  the health check stops a non-responding device.
- Occasional single raw `-9` control-transfer failures still retry successfully during heavy
  retune/profile churn; they are not by themselves a wedge. Never force-kill a process holding
  the dongle; power down by closing the device set/app, and unplug/replug after a crash or if
  Windows reports code 10.
- Stock librtlsdr fallback behavior is documented in section 3.4/README; the full feature set
  requires the librtlsdr raw-register exports of rtlsdrblog/rtl-sdr-blog#93.
- Audio Scope display lag growing over time is in the upstream Demod Analyzer Audio Scope
  processor (reported as f4exb/sdrangel#3384); reloading Demod Analyzer clears it temporarily.
  It is not an RTL-SDR device timing issue.

## 16. LNA step miscalibration and SAGC loop consequence (2026-12-20)

Measured on the same R820T unit at 1090 MHz with the ADS-B channel, live antenna, ADS-B RSSI
(`aircraftState.rssi`, 10-frame per-aircraft preamble-ones power), raw device `windowRms` and
`windowPeak` from the WebAPI, and direct stage-register A/B tests.

### 16.1 Measured stage steps versus the nominal tables

Three-cycle alternating A/B tests with every other stage held fixed (seconds per side, HTTP
polls at 10 Hz device / 2 Hz channel; all register readbacks matched):

| Stage change | Nominal table | Raw `windowRms` actual (3 cycles) | RSSI paired median (3 cycles) |
|---|---:|---:|---:|
| LNA 8 -> 9 (MIX 8, VGA word 2000) | +3.10 dB | +1.20, +1.12, +0.90 (mean +1.07 dB) | -0.04, +0.08, +1.36 (fading-noisy) |
| MIX 7 -> 8 (LNA 9, VGA word 2000) | +1.70 dB | +1.09, +2.20, +1.32 (mean +1.54 dB) | +1.44, +1.55, +1.72 |
| VGA word 1500 -> 2100 (LNA 9, MIX 8) | +4.30 dB | +3.22, +3.74, +4.49 (mean +3.82 dB) | +3.56, +3.47, +4.80 |

The composite manual-gain step 58.23 -> 64.26 dB (LNA 8->9, MIX 7->8, word 1941->2100;
nominal +6.03 dB) changed raw `windowRms` by only +3.7, +3.4, +3.2, +3.2 dB across four
cycles, and paired same-aircraft RSSI by median +4.37 dB (mean +3.86 dB, n=21 with >=5 new
frames each side). The dominant discrepancy is the LNA 8->9 step (~1.1 dB real versus 3.1 dB
nominal); MIX and VGA were within roughly 10% of nominal. The nominal tables come from a
single 2012 measurement at 928 MHz on one tuner; the Linux driver marks the same routine
`FIXME: requires more testing`, and independent Airspy R2 / RTL-SDR R820T2 measurements report
frequency-dependent LNA steps and factory gain values that do not match measured gain.

### 16.2 SAGC clip-guard backoff at the LNA boundary

The ADS-B clip guard's 2 dB nominal backoff crossed `LNA 9 -> 8` with `VGA word 1987 -> 2126`
(nominal total 63.37 -> 61.37 dB). Measured directly in three A/B cycles with those exact
hardware states: raw `windowRms` low-minus-high = +0.82, -0.29, -0.71 dB (mean **-0.06 dB**),
and RSSI median low-minus-high = -0.44, -0.31, -1.06 dB. The small real LNA step and the VGA
compensation nearly cancelled, so the commanded 2 dB guard backoff produced essentially no
real reduction.

In a 90 s closed-loop ADS-B capture the clip guard made 11 nominal ~2 dB drops (median
interval 5 s, gain reference range 55.85..63.37 dB, peak near -4.0 dBFS mean, clip 0%). Some
drops crossed LNA 9->8 and had no reliable real effect, which sustains the repeated backoff
cycle. RSSI population statistics in that capture: cross-sectional standard deviation was
5.60 dB mean and effectively independent of reference gain (slope -0.063 dB/dB, correlation
-0.21); mean RSSI correlated only weakly with gain (best 0.62 at ~1 s lag, slope 0.46 dB/dB).
Use paired same-aircraft RSSI for antenna/gain comparisons; cross-sectional RSSI mean/std is
dominated by aircraft geometry, fading and decode-threshold selection.

### 16.3 Fix: LNA-first stage-ordered gain ladder, nominal readout labelled honestly

There is no hidden calibration file, editor or dialog, and the full 0..99.6 dB three-stage
range is retained. Both the manual Gain slider/WebAPI `gain` and SAGC use a stage-ordered
ladder chosen for best noise figure: ascending total gain fills the earliest low-noise stage
first (LNA index 0..15), then MIX (0..14), then the VGA pin word (0..50 dB) as the fine
remainder; descending reverses that order (VGA reduces first, then MIX, then LNA). Above the
LNA+MIX reference sum (49.6 dB) the front end is at maximum, so normal ADS-B/FM SAGC movement
and clip-guard backoffs are entirely in the continuous VGA pin word and do not cross a
discrete LNA/MIX boundary. Switching SAGC on still seeds from the exact current stages
(no jump); switching it off freezes the last applied stages as the manual setting.

The Wide panel row is labelled **Nominal gain** and the README explains that the R820T
LNA/MIX reference tables are nominal single-point values, not per-device/per-frequency
calibration. The raw device report continues to expose the live registers and word; WebAPI
and RSSI remain available for independent verification. `swAgcStart` also reads the live
R82xx LNA/MIX indices from the chip instead of using caches that can predate stage writes in
the same settings apply, so starting a device with SAGC already enabled in a preset seeds
from the actual stages.

### 16.4 Stage-ordered ladder verification (2026-12-20)

- **Manual ladder sweep (WebAPI `gain`, SAGC off):** at the low end LNA carries almost all
  of the gain while MIX/VGA supply only the remainder; at `gain=100` (20.08 dB reference)
  the live stages were LNA 8 (19.2 dB) / MIX 1 (0.5 dB) / VGA 0.36 dB; at `gain=250`
  (50.2 dB) LNA 15 / MIX 14 / VGA 0.6 dB; at `gain=300` (60.24 dB) LNA 15 / MIX 14 /
  VGA 10.6 dB; at `gain=496` (99.6 dB) LNA 15 / MIX 14 / VGA 50 dB. Small MIX/VGA remainder
  shifts occur at discrete LNA steps, but LNA is always filled as high as the target allows
  before MIX and then VGA.
- **Full-range down test:** profile 0 with target -60 dBFS drove from the normal operating
  stages down through VGA, MIX and LNA to LNA index 0, MIX index 0 and IF_AGC word -8192
  (reference total 0.0 dB; capture covered LNA 15..0 and MIX 14..0).
- **Full-range up test:** with the device at minimum, profile 5 (clip guard, target -12)
  climbed back through LNA 0->15, MIX 0->14 and VGA -5484..+1373 within the 35 s capture;
  `windowRms` rose from -56.3 dBFS to -33.5 dBFS and clip stayed 0%. At the live operating
  point it settled on LNA 15 / MIX 14 with the peak guard moving only the VGA word; subsequent
  normal ADS-B operation showed LNA 15 / MIX 14 fixed and clip 0%.
- The VGA curve measured earlier in this document had a ~11% low bias at 1090 MHz
  (nominal 4.30 dB step measured 3.82 dB raw RMS), so a 2 dB reference backoff delivers
  roughly 1.7-1.8 dB real attenuation in this continuous path. Because the LNA-first ladder
  keeps LNA/MIX at maximum for normal ADS-B operating gains, small clip-guard backoffs stay
  in the VGA and are not cancelled at an LNA/MIX boundary.

### 16.5 ADS-B decoder comparison of fixed-gain stage distributions (2026-12-20)

SAGC was switched off and all five distributions were equalized to the **same measured ADC
output level: window RMS -35.0 dBFS** (cycle means -35.02..-34.74 dBFS) because the nominal
stage tables are not calibrated. Each distribution was sampled for 15 s in three interleaved
Latin-square cycles (45 s each, live ADS-B 1090 MHz, same antenna and traffic), recording the
cumulative `ADSBDemodReport.demodStats` deltas. ADC `windowPeak` and clipping were also
recorded. Results (mean over the three cycles):

| Distribution (LNA/MIX indices; VGA auto) | ADS-B frames/s | Mode-S frames/s | Total frames/s | Correlator matches/s | Frames / match % | CRC fails / match % | Peak max dBFS |
|---|---:|---:|---:|---:|---:|---:|---:|
| **A: LNA first (15/14; VGA low)** | **60.68** | **64.26** | **124.94** | **1461.54** | 8.58 | 1.88 | -1.73 |
| B: balanced (8/8; VGA mid) | 52.23 | 55.44 | 107.68 | 1266.88 | 8.48 | 2.05 | -0.33 |
| C: VGA-heavy (6/6; VGA high) | 44.77 | 47.11 | 91.88 | 1045.40 | 8.78 | 2.00 | -2.07 |
| D: LNA high / MIX low (15/4) | 47.90 | 60.20 | 108.10 | 1360.59 | 7.94 | 1.89 | +0.10 |
| E: LNA low / MIX high (6/14) | 43.00 | 56.62 | 99.63 | 1190.02 | 8.36 | 2.04 | -2.17 |

- **A (LNA first) produced the highest ADS-B frame rate in every cycle**, the highest total
  decoded frame rate (+16% over B, +15% over D, +26% over E, +36% over C) and the highest
  correlator/preamble detection rate. It also had no clipping and the lowest peak stress
  among the high-rate distributions.
- D (LNA high, MIX low) also had high correlator detection but its frame/match ratio fell to
  7.94% with peaks at +0.10 dBFS, so it yielded fewer frames than A; C (VGA-heavy) gave the
  worst frame rate despite the best per-match ratio, showing that front-end gain/noise
  figure dominates decode rate at fixed output level; E (low LNA, high MIX) was second
  worst.
- Therefore the LNA-first, then MIX, then VGA order was adopted for the manual and SAGC
  ladder. Raw results: `adsb_gain_dist_results.csv` in the session temp folder.

Raw A/B data from this run: `sagc_rssi_stageab_seg.csv`, `sagc_rssi_stageab_ch.csv`,
`sagc_rssi_boundary_seg.csv`, `sagc_rssi_boundary_ch.csv`, `sagc_rssi_baseline3_dev.csv`,
`sagc_rssi_baseline3_ch.csv`, `sagc_rssi_ab1_dev.csv`, `sagc_rssi_ab1_ch.csv` in the session
temp folder (`C:\Users\donal\AppData\Local\Temp\opencode`).

## 17. Hardware LNA/MIX AGC handover, R1A AGC clock and write-only registers (2026-12-21)

- **LNA AGC switch-on transient (1090 MHz, live ADS-B):** with LNA AGC and MIX AGC off for
  a long period and SAGC off at a fixed VGA word (2819, near-clipping), manual LNA 15 / MIX 14
  measured window RMS -24.2 dBFS. Enabling LNA AGC alone first dropped RMS to -26.4 dBFS at
  0.3 s, then -35.3 dBFS at 0.8-1.1 s, then recovered to -27.1 dBFS at 1.3 s and -26.2 dBFS
  by 1.8-3.0 s. The settled gain was roughly 1-2 dB below manual LNA 15 (approximately index
  12-13 on the nominal table; that high-VGA scan was near clipping so the index is approximate).
  A second enable immediately after recent AGC use showed no bounce and settled within signal
  drift of manual LNA 15. The glitch is therefore an internal loop-state catch-up after the
  hardware AGC has been idle, not a permanent gain change.
- **What the chip reports:** in LNA AGC mode R05[4] clears but R05[3:0] stays at the last
  manual index (15); the RF indicator R03 changed from 0xF3 in manual to 0xF0 in AGC.
  (Corrected 2026-12-27: R03 does carry the live hardware-AGC gain indices — low nibble =
  LNA index, high nibble = mixer index — decoded by `rtlsdr_r82xx_decode_gain()`; see
  readme.md. The earlier claim that the selected LNA AGC gain was not available as a
  register index was wrong.)
- **R16 and R26 are write-only through the raw read API:** R820T read mode always streams from
  R0 through the last register before STOP, and the RTL2832 bridge stalls reads longer than 16
  bytes (24 bytes fails). Only the readable block R0..R0F is available, so R16 (0x10) and R26
  (0x1A), like R25, cannot be read back through a block read. The plugin writes their fields
  with masked or whole-byte writes and follows its settings.
- **AGC clock control:** the internal LNA/MIX hardware AGC update clock is a three-bit field:
  `agc_clk_s2` = R16[2] (0x10) and `agc_clks1,s0` = R26[5:4] (0x1A). The values are
  000 = 1 kHz (R16[2]=0, R26[5:4]=00), 111 = 250 Hz (R16[2]=1, R26[5:4]=11), and 110 = 60 Hz
  (R16[2]=1, R26[5:4]=10). librtlsdr's digital-TV initialisation leaves R16[2]=1 and sets
  R26[5:4]=10 (60 Hz), so selecting 1 kHz requires clearing R16[2] as well as writing
  R26[5:4]=00. The plugin writes both fields with masked writes so the other R16/R26 bits
  (PLL divider, crystal drive, bypass/polymux, PLL autotune clock) are preserved. Added to
  Wide view and WebAPI as `agcClock`: 0 = 1 kHz, 1 = 250 Hz, 2 = 60 Hz. The clock affects only
  the tuner's built-in LNA/MIX AGC loops, not SAGC or DAGC. The selector is write-only; its
  readout follows the setting.

## 18. External tuner research and driver findings (2026-12-21)

### 18.1 Published R820T behaviour relevant to gain and decoding

- **"Some Measurements on E4000 and R820 Tuners"** (2013, rtl-sdr.com PDF): the R820T has a
  digitally tuned RF tracking filter after the LNA; below 310 MHz the filter is in circuit,
  and manual gain reduction improves the overload/1 dB compression limit almost linearly
  (about 12/20/30 dB improvement for 11/20/30 dB gain reduction). Enabling **Tuner AGC**
  degraded the overload limit by about **10 dB at both 145 and 435 MHz, independent of the
  gain setting**; RTL/digital AGC gave no useful overload benefit. The paper recommends manual
  gain and avoiding the built-in AGCs.
- **R820T datasheet figures** (quoted in ADS-B/SDR discussions): maximum input +10 dBm is a
  survival limit, not a linear-operation limit; IIP3 is about **−7.5 dBm at LNA max gain**
  versus **+35 dBm at LNA min gain**. Strong off-frequency signals therefore create mixing
  products at high LNA gain well before clipping. This is why LNA-first is not automatically
  best at every signal environment and why hardware AGC experiments should be run in situ.
- **Gain tables in librtlsdr** are measured single-point values (Racal 6103E at 928 MHz,
  −60 dBm input, 2013) and are not calibrated per R820T device or at 1090 MHz. The LNA/MIX
  tables are step increments accumulated by `r82xx_set_gain()`; our own measurements at
  1090 MHz already showed the nominal LNA steps overstating real gain changes.
- **R26 (0x1A) fields** (R820T register description): bits 7:6 `rfmux` = 00 LPF tracking
  filter, 01 bypass, 10/11 HPF; bits 5:4 `agc_clks1,s0` = hardware LNA/MIX AGC clock, which
  combine with R16[2] (0x10) `agc_clk_s2` (000 = 1 kHz, 111 = 250 Hz, 110 = 60 Hz as left by
  librtlsdr init); bits 3:2 `pll_auto_clks1,s0` = PLL autotune clock (00 128 kHz, 01 32 kHz,
  10 8 kHz); bits 1:0 polymux / RFFILT band selection. `r82xx_set_mux()` masks R26 with 0xc3
  so tuning preserves the AGC/PLL clock bits; `r82xx_set_pll()` programs 128 kHz during
  acquisition and 8 kHz after lock.
- Reference URLs:
  - https://www.rtl-sdr.com/wp-content/uploads/2013/08/Some-Measurements-on-E4000-and-R820-Tuners.pdf
  - https://discussions.flightaware.com/t/sdr-dongle-how-hot-can-the-input-be/16397
  - https://csclub.uwaterloo.ca/~pbarfuss/digitalocean/R820TRegisters.pdf
  - https://github.com/rtlsdrblog/rtl-sdr-blog

### 18.2 ADS-B AGC decode pilot (1090 MHz, matched level)

A four-configuration interleaved pilot compared manual LNA15/MIX14, LNA AGC only, MIX AGC only
and both AGCs at 1090 MHz with SAGC off, each calibrated to the same −35 dBFS ADC RMS by
adjusting the VGA pin word (1186 / 1600 / 1132 / 1691). Cycle 1 (about 3 aircraft) measured
total frames/s 12.47 manual, 9.05 LNA AGC, 9.06 MIX AGC, 5.95 both; frame/correlator-match
ratio 4.73% manual vs 3.51% / 3.37% / 2.39%. Live traffic dropped almost to zero in cycles 2–3,
so the later cycles are unusable and this pilot is **not conclusive**. It shows no evidence
that LNA or MIX AGC improves ADS-B decoding; combined with the published overload measurements
it supports keeping manual LNA-first as the default while keeping AGCs available for testing.

### 18.3 librtlsdr bugs found and fixed in the fork

- **Raw read offsets:** `rtlsdr_r82xx_read_reg()`/`read_block(start_reg)` previously passed
  the address to R820T read mode, which always streams from R0, so a read of 0x1A returned R0
  (0x96). Fixed the fork to read R0..R(reg+len-1) and return the requested tail, with bounds
  checks (PR rtlsdrblog/rtl-sdr-blog#93). This works for offsets within the readable 16-byte
  hardware block; a target above R0F still exceeds the RTL2832 bridge limit, so R10..R1F remain
  effectively write-only on the device.
- **Raw RTL2832U read errors:** `rtlsdr_rtl2832_read_reg()` returned success with data from
  an unchecked, uninitialized USB transfer. Fixed to check the transfer length directly.
- **PLL lock reporting:** `r82xx_set_pll()` returned 0 on lock failure, so `r82xx_set_freq()`
  and `rtlsdr_set_center_freq()` reported failure as success and stored the new frequency.
  Fixed to return -1, propagate failure, restore the 8 kHz post-lock autotune clock even on
  failure, and update shadow registers only after successful I2C chunks.
  (PR rtlsdrblog/rtl-sdr-blog#94).
- **Missing settle delays:** the rtl-sdr-blog tree had all `usleep_range`/`msleep` calls in
  the R820T path commented out. With an optimized MSVC build the immediate lock/calibration
  read failed; restored portable 10 ms PLL lock polls, 1 ms filter-calibration steps, 5 ms
  xtal check and 10 ms LNA setup.
- **Zero-frequency direct-sampling bug:** `r820t_set_bw()` called
  `rtlsdr_set_center_freq(dev, dev->freq)` during sample-rate setup when `dev->freq == 0`.
  The fork's auto direct-sampling rule treated 0 as HF and powered the R820T down into direct
  sampling input 2, making the first real tune fail lock. Fixed by skipping the zero-frequency
  retune and not auto-enabling direct sampling for `freq == 0`. Verified with standalone
  `rtl_sdr -f 1090000000 -s 2400000` and live SDRangel ADS-B (PLL lock true, decoding).
- **Power note:** because the failed-lock path left R1A at the 128 kHz acquisition clock
  instead of returning to 8 kHz, a failed/repeated tune could leave the PLL autotune loop
  running at its high-rate setting and increase current draw/heat. The fixed DLL restores
  8 kHz on both lock success and failure; the deployed working build is locked and decoding.

### 18.4 PLL configuration research (2026-12-22)

The R820T PLL is a fractional-N sigma-delta synthesizer with an integer divider and a
VCO-to-mixer divider (`mix_div` 2..64). Relevant controllable fields are:

- `0x10` (R16) — bits 7:5 `SEL_DIV` VCO-to-mixer divider, bit 4 `REFDIV2` reference divider,
  bit 3 crystal drive, bit 2 `agc_clk_s2` (AGC clock-select bit, left at 1 by librtlsdr's
  digital-TV init), bits 1:0 internal crystal capacitance.
- `0x12` (R18) — bits 7:5 `pw_vco`/VCO current (lower field value = higher current: `000` max,
  `110` min, `111` off), bit 4 dither disable, bit 3 `PW_SDM` (0 = fractional-N on,
  1 = integer-N off), bits 2:1 charge-pump offset `offset[1:0]` (00 none, 01 30 µA, 10 60 µA,
  11 90 µA), bit 0 `cp_0406` charge-pump reference voltage (0 = 0.4-1.4 V, 1 = 0.4-1.2 V).
  RTL-SDR Blog commit `d80421b` ("l-band lock optimizations", 2023) writes the full byte `0x06`
  on every tune: `pw_vco = 000` (maximum), dithering enabled, `PW_SDM = 0`, offset = `11`
  (90 µA), `cp_0406 = 0`. Stock librtlsdr 2.0.3/osmocom instead starts at `0x80`
  (`pw_vco = 100`) and steps to `0x60` only when lock fails. This behaviour came with the
  `rtl-sdr-blog` fork baseline; the async-reap, STALL-retry, PLL-lock and dither commits in
  this fork did not add it.
- `0x14` (R20) — integer divider (`Nint = 4*ni + si + 13`).
- `0x15`/`0x16` (R21/R22) — fractional sigma-delta modulator word.
- `0x1A` (R26) bits 3:2 — PLL autotune clock: 128 kHz / 32 kHz / 8 kHz. The driver uses 128 kHz
  during acquisition and 8 kHz after lock; a failed-lock path must restore 8 kHz or the
  high-rate autotune loop increases heat/current.

Published community findings:

- **Dithering (`0x12` R18[4])**: it is the fractional-N sigma-delta dither control. The
  16-bit SDM word gives ~439.45 Hz tuning steps on the R820T reference configuration;
  dithering randomises an effective extra bit so frequencies between those steps can be
  reached on average. With dithering disabled tuning is limited to the ~439.45 Hz steps, and
  GNSS/phase work found frequency error roughly doubles when dithering is disabled. Default
  dithering on is the right general-purpose setting; dither off is only a niche
  coherent/timing experiment.
- **VCO current and heat:** RTL-SDR Blog's max-current change is a lock-margin measure
  for L-band thermal PLL drift (their test improved a failing dongle from ~20 s to ~2 min
  before loss of lock; with passive cooling it ran indefinitely). It is not a cooling
  mechanism: raising VCO bias unconditionally slightly increases tuner current and heat,
  and the R820T/RTL2832U/U3V LDO already dissipate most of the heat. The change is
  inherited from the rtl-sdr-blog baseline, but it is a real difference from stock
  librtlsdr 2.0.3. The size of the temperature difference and whether it is material at
  VHF/UHF (where L-band lock margin is not needed) can only be established with the
  objective USB power-meter / thermal-probe A/B in `doc/temperature_ab_test.md`; do not
  draw a thermal conclusion from touch, and do not revert the setting silently. A test
  build with stock `0x80` (or maximum only above ~1.5 GHz) is the right way to quantify
  the trade-off if heat reduction is the priority.
- **Spur prevention / detuning**: the old R820T driver had a "spur prevention" path that
  deliberately detuned the VCO onto a reference/xtal harmonic, causing tuning errors up to
  tens of kHz (28 kHz observed at 144 MHz, up to about ±225 kHz reported at GSM bands). This
  was widely reported as worse for general SDR use than the spurs it avoided; it is not a
  good user-facing control.
- **Lock reporting** is the useful PLL-level fix for applications; this fork already fixed
  `r82xx_set_pll()` to report lock failure and restore the post-lock autotune clock.

Recommendation: **do not expose user PLL tuning controls in the SDRangel UI**. The driver
defaults (max VCO current, fractional-N dithering on, 128 kHz acquisition → 8 kHz post-lock,
autotune/lock error handling) are the generally correct settings. The only reasonable optional
exposure would be a read-only PLL-lock indication; a dithering on/off control belongs at most in
an expert/WebAPI-only setting for coherent experiments, not in the normal panel. PLL spurs/tone
complaints in general use are better addressed with clock shielding, filters and avoiding known
spur-prone frequencies, as with any tuner.

Sources: R820T register description (`R820TRegisters.pdf`, link above), osmocom-sdr "R820T
spur prevention code" thread (2013), superkuh rtlsdr notes (PLL dithering, WFM clock spurs),
Michele Bavaro "GNSS carrier phase, RTLSDR, and fractional PLLs" (2014), and RTL-SDR.com
"Beta testing a modified RTL-SDR driver for L-band heat issues" (VCO current fix).

## 19. Control-transfer `-9` handling and the direct-sampling regression (2026-12-21)

### 19.1 What `-9` is and published recovery

`rtlsdr_demod_write_reg failed with -9` is libusb `LIBUSB_ERROR_PIPE`: endpoint zero
returned a STALL to a vendor control transfer. EP0 STALL is self-clearing on the next
SETUP packet; the correct recovery is one bounded retry, not an unbounded retry loop and
not `libusb_clear_halt()` on EP0. The 2019 osmocom-sdr thread on retrying I2C failures finds
the page-0x0a commit read before the retry makes the identical write succeed; GopherTrunk
issue #248/postmortem ("Broken Pipe", Aug 2026) documents the same EPIPE on NESDR SMArt v5
dongles with EP0 not halted and a timing/settle component. rtl-sdr.com's FAQ also lists the
`-9` message as a USB/link symptom.

### 19.2 Regression found during live testing and the real fix

An earlier version of this work skipped `rtlsdr_set_direct_sampling(0)` on a force apply
when direct sampling already read 0, on the theory that disabling an already-disabled mode
was redundant. That broke reception on 1090 MHz ADS-B: with the same R82xx registers
(`R05=0x9F`, `R07=0x6E`, `R0C=0x78`, word `-879`), RMS fell from `-43 dBFS` and strong
pulses/decodes to `-42.9 dBFS` with peak only `-28 dBFS`, device SNR `0.4–3 dB`, and zero
frames for minutes. The library's direct-sampling *disable* path is not a no-op: it calls
`dev->tuner->init()` (R820T register init and IF filter calibration), reloads the demod IF
frequency and spectrum inversion, and retunes. Restoring that call as a single-variable
test immediately restored reception: 398 ADS-B / 377 Mode-S frames in 28 s with SNR
17–30 dB. The corrected code keeps the call (once per force apply, before streaming), and
removes the *duplicate live-stream force apply* instead; that duplicate was the real source
of the control-transfer burst at stream start.

### 19.3 Final verified build (cleaned plugin + EP0-retry rtlsdr.dll)

The remaining fixes were kept and cleaned up:
- duplicated FIR write loop removed;
- health timer armed/stopped in the `RTLSDRInput` object's own thread via queued invocation;
- per-session consecutive control-failure counter/fault latch, bounded one-retry wrappers,
  periodic 1 s health check, no automatic restart after USB errors;
- best-effort tuner/demod standby before abandoning a lost handle (`rtlsdr_deinit_baseband`
  exported by the fork);
- librtlsdr vendor control transfers retry `LIBUSB_ERROR_PIPE` once with a 2 ms settle
  (demod writes do the page-0x0a commit read before the retry) and log only the final
  failure.

Live verification of the final installed pair at 1090 MHz, 2.4 MS/s, ADS-B:
- 24 s captured: 323 ADS-B frames, 521 Mode-S frames, SNR 15–26 dB, PLL locked;
- **zero** `failed with -` / async / PLL-lock / startTimer / control-link errors;
- dongle enumerated OK throughout.

Earlier 5-minute soak counts (163 frames/5 min) were themselves taken while this regression
was present and are superseded by the frame rates above. A returning `-9` would now appear
only after the single retry, and an unrecovered sequence stops the engine instead of
restarting it.

### 19.4 USB-error teardown crash: librtlsdr freeing active async transfers (2026-12-21)

Every crash dump (`20936`, `7808`, `6276`, `14280`, and the last `26680`) faults at the
same `ntdll.dll+0x1a12d` `RtlpWaitOnCriticalSection` access violation. Using the WinDbg
package's `cdb.exe -z <dump> -cf script` (the Store app alias is `WinDbgX.exe`; the real
`cdb.exe` is under `C:\Program Files\WindowsApps\Microsoft.WinDbg_*\amd64\cdb.exe`) with
the matching libusb 1.0.30 PDB, dump `26680` resolves the faulting `RTLSDRControl` thread
to:

`RTLSDRThread::swAgcStep` queued lambda -> `swAgcApplyStages` -> `swAgcApplyValueFast` ->
`rtl2832SetIfAgcWordLive` -> `rtl2832WriteRegExact` -> `rtl2832ReadReg` ->
`rtlsdr_rtl2832_read_reg` -> `libusb_control_transfer` ->
`libusb_handle_events_timeout_completed` -> `handle_events` -> `handle_event_trigger` ->
`windows_handle_transfer_completion+0x3e` -> `usbi_mutex_lock(&itransfer->lock)` ->
`ntdll!RtlpWaitOnCriticalSection` (first qword of the critical section was 0: the
`usbi_transfer` allocation had been freed and zeroed).

The fault is a use-after-free inside librtlsdr's own async teardown, not a libusb
version bug or a Qt teardown race:
- On Windows `_libusb_callback()` sets `dev_lost = 1` on any non-completed, non-cancelled
  transfer status, including a single bulk STALL (`status 4`).
- `rtlsdr_read_async()` then cancelled transfers, but its loop treated
  `libusb_cancel_transfer()` returning `LIBUSB_ERROR_NOT_FOUND` (already cancelling) as
  "done", and `dev->dev_lost` forced a break out of the cancel loop anyway.
- `_rtlsdr_free_async_buffers()` immediately called `libusb_free_transfer()` on all 32
  transfers while some were still in flight, cancelling, or queued on libusb's
  `completed_transfers` list.
- The next `libusb_handle_events()` call (here in SDRangel's control thread during a
  synchronous `libusb_control_transfer` for SAGC) processed a queued completion for one of
  those freed transfers and locked its freed `usbi_transfer.lock`.

The SDRangel-side `shutdownControl()`/`stopWork()` work is still useful for orderly
close, but cannot cover this path: the crash happens while `rtlsdr_read_async()` itself is
returning after a USB error, before the operator presses Stop. Control transfers are not a
libusb 1.0.30 regression either: `libusb-1.0.dll.1.0.29.bak` in the install directory has
the same SHA-256 as the 1.0.30 DLL (`7CBF37E76DAE...`).

Fix in the rtl-sdr-blog fork (`src/librtlsdr.c`, installed `rtlsdr.dll` SHA-256
`7336E1F98CB3E17564BA4755E8FE6E8C14CE0AD032D2448FB7DCFCBEB7460179`):
- `rtlsdr_dev` keeps an atomic `xfer_active` count of submitted transfers whose final
  completion callback has not run. It is incremented before `libusb_submit_transfer()` and
  decremented at the end of `_libusb_callback()` unless the transfer was resubmitted.
- `_libusb_callback()` stops resubmitting once the stream is no longer `RTLSDR_RUNNING`
  (so cancellation cannot keep transfers alive) and handles a failed resubmit by marking
  the device lost and cancelling. Previously the submit result was ignored.
- After its main event loop ends (error or cancel), `rtlsdr_read_async()` cancels all
  transfers and keeps calling `libusb_handle_events_timeout_completed()` until
  `xfer_active` reaches 0, then frees the transfers. The `dev_lost` early exit is gone.
- Return value: the handle error or `LIBUSB_ERROR_IO` on a lost device, 0 on a clean
  operator stop. The old code could leave `async_status = RTLSDR_CANCELING` and let the next
  call fail with `-2`; that is why the last log ended with `async read error: -2` after the
  STALL.

The earlier SDRangel-side teardown changes remain in place:
- `RTLSDRThread::m_stopping` and `shutdownControl()`; `stopWork()` joins the control thread
  before cancelling the async read; `run()`, `closeDevice()` and the finished handler call
  `shutdownControl()`; queued control lambdas/timers refuse to run when stopping.

Verification of the installed pair at that stage (`rtlsdr.dll` `7336E1F9...`,
`inputrtlsdr.dll` `A92CB325...`; later `inputrtlsdr.dll` `1F3D0BF9...` carries the
hold-only ADS-B clip guard, main-slider SAGC override and compact 24x24 rotary-knob stage
rows (with DialPopup like NFM, right-aligned readbacks and AGC-clock readback beside its
dropdown), verified separately):
- SDRangel at 1090 MHz / 2.4 MS/s decoded ADS-B immediately: 620 ADS-B / 876 Mode-S
  frames in ~12 s, and repeated stop/start cycles left the process alive with no new crash
  dump and ADS-B frames still decoding (one rapid back-to-back start did not reach running
  within the 3 s poll, then the next cycle streamed normally; a stop with the control
  thread idle completed in 0.11 s).
- Standalone stress against the same dongle using the rebuilt `rtlsdr.dll`: 10 cycles of
  32 x 512 KiB async reads cancelled while a concurrent thread performed
  `rtlsdr_rtl2832_read_reg()` control reads every 1 ms. All cycles returned 0, teardown
  completed 0-16 ms after cancel, 40 sample blocks were delivered and `rtlsdr_close()`
  took 31 ms. Five further cycles deliberately skipped `rtlsdr_reset_buffer()` so the first
  bulk transfer STALLed (`cb transfer status: 4, canceling...`) with the same concurrent
  control thread: each `rtlsdr_read_async()` returned `-1` in ~300 ms, no crash or hang,
  every `rtlsdr_close()` returned 0, and the dongle remained `OK` on WinUSB.

## 20. Thermal field report and temperature-probe A/B plan (2026-12-21)

After the final fixed build was installed, SDRangel ran continuously for several hours on
1090 MHz ADS-B (2.4 MS/s, SAGC clip-guard profile). The user initially reported the NESDR
SMArt v5 stayed warm rather than reaching its previous high peak, but later reported
flu-like symptoms and said their heat perception is flawed. That touch observation is
therefore **unreliable and is not evidence of a thermal improvement**. The thermal benefit
remains an unverified hypothesis pending objective probe/IR-camera A/B testing; no probe or
ambient log has been recorded yet. The code path is consistent with less stress (duplicate
live-stream re-init, retry storm, auto-restart and no-standby paths removed), but that is
not a measured thermal result. A later user report after the teardown fixes said the device
was not "too hot to touch" as it usually became over comparable runs; after another
full-tilt ADS-B run the user estimated by hand that it was at roughly 0.5-0.9 of its usual
peak temperature and said it was better, having been quite uncomfortable before. Both are
subjective touch reports from an observer who had earlier reported flu-like symptoms and
flawed heat perception. The user then reported that the device was hot and suspected the
flu had decreased their sensitivity to heat, and later reported that its temperature was
down and it was not too hot to touch — opposite touch reports within a short period. The
hand estimate and touch reports are therefore unreliable in either direction. They are
recorded as qualitative field notes only (stop and unplug if hot), pending the
probe/IR-camera A/B test or a USB power-meter electrical-load comparison.

A dedicated report and test plan is kept in
[`doc/temperature_ab_test.md`](doc/temperature_ab_test.md). When a temperature probe is
available, run a same-placement, same-ambient A/B comparison between the pre-fix pair
(`rtlsdr.dll` `234933402CEA...` + `inputrtlsdr.dll` `B78996917444...`) and the final fixed pair
(`rtlsdr.dll` `7336E1F98CB3...` + `inputrtlsdr.dll` `1F3D0BF9036B...`) at the same ADS-B
configuration, logging enclosure/ambient temperature and `-9`/async errors every 30 s, with
a safety stop and full cool-down between runs. No build should be deliberately driven to a
heat-up; the protocol and results table are in that file.

## 21. Gain-distribution sweep and ADS-B Auto change (2026-12-22)

All 13 gain-distribution plans were screened against live 1090 MHz ADS-B on the
Nooelec NESDR SMArt v5 (R820T), 2.4 MS/s, ADS-B clip-guard profile. The initial
screening showed the extreme VGA-first/low-LNA-end plans were clearly worse; four
finalists were then compared head-to-head in 10 interleaved measurement windows with
the clip guard reset before every window by the main-gain override. The measurement
windows were 6 s of sleep plus tool latency (roughly 9-16 s actual) and frame counts
were normalized to frames/s. Only ADS-B statistics were used for the decision:

| Plan | Windows | ADS-B frames | ADS-B/s | Median ADS-B/s | Mode-S frames | Mode-S/s |
|---|---:|---:|---:|---:|---:|---:|
| Auto (old ADS-B LNA-first) | 4 | 379 | 9.47 | 9.89 | 192 | 4.80 |
| Equal percentage | 10 | 1,200 | 11.63 | 11.18 | 609 | 5.90 |
| Equal step index | 10 | 1,208 | 12.16 | 11.33 | 593 | 5.97 |
| Front-end cap 75% | 10 | 1,262 | 12.91 | 12.43 | 667 | 6.82 |

Front-end cap 75% led on every aggregate: total ADS-B frames, ADS-B rate, median
window rate, total Mode-S frames and Mode-S rate. Equal step index was the nearest
runner-up and Auto/LNA-first was clearly last in this comparison. The live-aircraft
traffic was not stationary, so the exact margin between the top plans is not absolute;
the decision is based on the balanced interleaved comparison and the consistent lead of
cap 75% across all measured aggregates.

This confirms what the earlier single-point gain-table measurements suggested: the
original RTL-SDR/librtlsdr assumption that the front end should run LNA-first at
maximum LNA/MIX gain is not optimal on this R820T front end. Its nominal stage tables
do not describe the actual 1090 MHz front-end response, and the original ADS-B gain
distribution produced materially worse ADS-B statistics than Front-end cap 75%.

**Decision reverted:** the temporary change making the ADS-B portion of `Auto` resolve to
`RTL_SDR_GAIN_DIST_CAP_75` was reverted after the §21.1 check showed that cap 75% and
Equal percentage are the same stage split at the tested 67.3 dB target and that the
apparent ranking was dominated by traffic noise. Auto remains LNA-first for ADS-B and
Equal percentage for everything else; the GUI label/tooltip, Swagger and readme match.
No unproven gain-distribution default is being kept.

### 21.1 Correction and manual front-end-fraction search (2026-12-22)

A code check after the first sweep found that at the tested 67.3 dB total-gain
target, **Front-end cap 75% and Equal percentage resolve to the same stage split**
(LNA 9 / MIX 8; the equal-percentage front-end share is 67.6%, below the 75% cap, so
the cap does not bind). The 2% difference between their raw rates in the table above
is therefore run-to-run traffic noise, not a real advantage for 75%. Combining the
two equivalent groups gives roughly 12.25 ADS-B frames/s, essentially tied with
Equal step index at 12.16 frames/s (LNA 10 / MIX 9, about 72.5% front-end share).
Auto/LNA-first (about 100% front-end share) was still clearly lower in the
interleaved comparison.

Manual front-end-fraction testing was performed by switching SAGC off and writing
explicit LNA/MIX indices and the VGA pin word for a constant 67.3 dB total gain.
The first pass covered front-end fractions from 50% to 90%: 50% and 60% were low,
66% was moderate, and the 72.5-90% region was higher but disturbed by traffic loss.

A second run used interleaved complete cycles while aircraft were present, testing
the discrete front-end splits around the suspected peak: 66% (LNA9/MIX8), 70%
(LNA9/MIX9), 72.5% (LNA10/MIX9), 75% (LNA10/MIX10), and 77.5% (LNA11/MIX10). Nine
cycles produced similar ADS-B frame rates in the 70-77.5% region; the best observed
means were 75% at about 6.4 frames/s, 70% at 6.2, and 77.5% at 6.15, while 72.5%
and 66% were slightly lower. The margin between the 70-77.5% discrete splits is
within traffic-driven run-to-run variation, so the data supports a broad sweet band
around 75% (roughly LNA 9..11 / MIX 9..10) rather than a statistically unique exact
percentage. The 50-60% and 82.5-90% regions were lower in the earlier pass. The live
setting was restored to Auto (original LNA-first default) after the run; no exact
fraction is being declared certain.

A later strong-traffic run repeated a full 25-92.5% sweep and then four interleaved
high-traffic cycles over the 55-90% finalists (ADS-B frames/s, mean of the four
cycles): 90% = 29.5, 70% = 28.6, 55% = 27.5, 77.5% = 27.5, 75% = 26.4. The 90% and
70% splits were statistically indistinguishable from each other; 75% was not a
unique optimum. The full sweep at strong signal showed low fractions (25-40%) were
clearly worse, while the 55-90% region was comparatively flat. Traffic-dependent
variation still dominates small differences; the defensible summary is a broad
moderate-to-high front-end sweet region (roughly 70-90%), not a single exact
percentage.

## 22. Nooelec Ham It Up Plus v2 LNA gain and live FM check (2026-12-22)

The earlier note about the Ham It Up having no amplification applied to the non-Plus
variants. The Ham It Up Plus v2 (datasheet dated 2024-01-09, revision 1) has a
switchable built-in LNA and Mode 1-4 curves on pages 3-4. Its electrical-spec table
only lists the upconvert conversion loss (8.5 dB min, 10 dB typical); the LNA gain
is given by the Mode 2 plot.

Digitized from the datasheet plots (curve reading, not an extra table in the PDF):

| Frequency | Mode 2 LNA gain | Mode 1 passthrough gain |
|---|---:|---:|
| 1-5 MHz | ~15.0 dB | ~-4.0 dB |
| 14-30 MHz | ~14.8 dB | ~-3.0 dB |
| 88-108 MHz (FM broadcast) | ~14.5-14.6 dB | ~-2.4 dB |
| 150-300 MHz | ~14.5 dB | ~-2.5 dB |
| 1 GHz | ~13.6 dB | ~-4.1 dB |
| 1.5 GHz | ~13.1 dB | ~-4.4 dB |
| 2.4 GHz | ~8.3 dB | ~-8 dB |
| 3 GHz | ~6.1 dB | ~-11 dB |

The other two upconvert modes are different again:

- Mode 3 (upconvert only): conversion gain about -9 to -10 dB on HF, matching the
  10 dB typical conversion loss in the table.
- Mode 4 (LNA + upconvert): net conversion gain is positive, about +8 to +10 dB on
  HF (+9.5 dB at 14 MHz), rolling off steeply above 60 MHz.

Consequently, a power correction for an external Ham It Up is mode- and
frequency-dependent. Upconvert-only needs roughly +9 to +10 dB added to converter
output readings to refer them to the converter RF input; LNA+upconvert is net gain
and needs the opposite sign. A single fixed "10 dB loss" correction is wrong when
the LNA is enabled.

### 22.1 Live 98.5 MHz A/B check

Tested on the live R820T (Nooelec NESDR SMArt v5) at 2.4 MS/s, tuned to a stable FM
broadcast signal at 98.5 MHz. RTL-SDR gain was held fixed manually (LNA index 3,
MIX index 3, VGA code 8; SAGC off; registered reg05=0x93, reg07=0x63, reg0C=0x68),
with no clipping in either state. Measurement was the spectrum channel-power
measurement over 250 kHz with 50-FFT moving average. Only the Ham It Up LNA switch
was changed between the two readings.

| Ham It Up state | Channel power (250 kHz) | Device SNR | Window RMS | Window peak |
|---|---:|---:|---:|---:|
| LNA off (Mode 1 Through) | -45.0 dB | 5.7 dB | -43.2 dBFS | -30.0 dBFS |
| LNA on (Mode 2 LNA) | -26.7 dB | 15.6 dB | -29.2 dBFS | -17.0 dBFS |
| Difference (on - off) | +18.3 dB | +9.9 dB | +14.0 dB | +13.0 dB |

The 250 kHz noise floor at +400 kHz offset rose from -51.0 dB with LNA off to
-41.7 dB with LNA on (+9.3 dB), while the station channel rose +18.3 dB. An earlier
pair under the same fixed settings gave -45.0 dB off and -27.5 dB on (+17.5 dB), so
the switch-position difference is about 17.5-18.3 dB, consistent within measurement
and signal variation with the datasheet prediction of ~17 dB at 98 MHz (14.6 dB LNA
gain plus recovery of the 2.4 dB passthrough path loss). The total channel-power
change is the robust number; subtracting the adjacent noise floor to estimate
signal-only gain gives a larger, more offset-sensitive figure (~19 dB) and is not
relied on here. The live 1090 MHz ADS-B configuration was restored after the test.

### 22.2 Storing the Ham It Up curves in spectrum calibration

The Mode 1-4 curves can be entered into SDRangel's existing **spectrum calibration**
as frequency-indexed correction points without changing the driver or DSP. The
generated CSV files and usage notes are in
[`calibration/README.md`](calibration/README.md):

- `HamItUpPlusV2_Mode1_Passthrough.csv`
- `HamItUpPlusV2_Mode2_LNA.csv`
- `HamItUpPlusV2_Mode3_Upconvert.csv`
- `HamItUpPlusV2_Mode4_LNA_Upconvert.csv`

The format is SDRangel's calibration import
(`Frequency,Relative,Calibrated`) with `Relative = 0` and `Calibrated = -G(f)` so the
displayed spectrum is referred back to the converter RF input. Use the Log (dB-linear)
interpolation option, select the file matching the current Ham It Up switch mode, and
add a single whole-chain constant if absolute dBm rather than relative input-referred
levels are wanted. Limits: calibration applies only to the spectrum display, and
SDRangel applies one shift selected from the displayed centre frequency across the
whole span, not a bin-by-bin curve.

## 23. Custom SAGC profile and IF filter bandwidth verification (2026-12-23)

- **Custom profile (index 6, `swAgcCustom`)**: live-tested on the R820T at 1090 MHz, 2.4 MS/s.
  - RMS target loop (`mode=0`, rmsTau 250 ms, attack 700 ms, release 900 ms, deadband 0.2 dB,
    max step 1.5 dB, clip backoff 1.2 dB, clip threshold 0.2%): the loop moved the VGA pin
    word (agcIfVal 4891 -> 3908 -> 2284 across the test) and the measured RMS followed the
    -12 dBFS target.
  - Peak/clip guard loop (`mode=1`, guard -2 dBFS, target -8 dBFS, backoff 1.5 dB, peak
    release 0.01 dB/step, max rise 0.5 dB/step, rise gain 0.3, holdoff 5 steps): the loop
    held the clipped response and slowly climbed toward -8 dBFS with no clip events.
  - The GUI profile list shows **Custom...** and the **Editor...** dialog displays every RMS
    and peak/clip-guard field, its tooltip, live summary, presets and Load/Save; Apply sends
    both `swAgcProfile=6` and `swAgcCustom` and shows its status message. The WebAPI settings
    response round-trips `swAgcCustom` in canonical key=value order.
- **IF filter bandwidth**: the GUI readback is the R820T's quantised filter from R0A/R0B,
  not the requested RF-bandwidth dial value. On this device an RF-bandwidth request of
  2.3 MHz programs R0B=0x8e and decodes to **2.33 MHz** (1.6 MHz low-pass + both high-pass
  corners); 2.5 MHz requests the wide 6 MHz path, and 2.0 MHz decodes to 2.05 MHz. A failed
  `rtlsdr_set_tuner_bandwidth()` call (the driver also retunes internally to the new IF
  centre) is now retried once before reverting, so a transient PLL-lock failure cannot leave
  the chip on the old 6 MHz filter while the GUI still shows the requested value.
