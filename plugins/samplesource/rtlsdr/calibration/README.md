# Nooelec Ham It Up Plus v2 calibration profiles

These CSV files hold the Ham It Up Plus v2 conversion-gain characteristics in the
format imported by SDRangel's spectrum calibration dialog
(`Frequency,Relative,Calibrated`). They are optional helpers; SDRangel does not load
them automatically.

Source: Nooelec **Ham It Up Plus v2** datasheet, revision 1, 2024-01-09, pages 3-4
(curves digitized from the Mode 1-4 plots). The values are typical datasheet curves,
not unit-specific measurements. Cable, connector, filter and enclosure losses are not
included.

| File | Ham It Up mode | Frequency range | Correction |
|---|---|---|---|
| `HamItUpPlusV2_Mode1_Passthrough.csv` | Mode 1 - Through / passthrough | 1-3000 MHz | small positive shift (~+2.4 dB at 98 MHz) for the ~2.4 dB path loss |
| `HamItUpPlusV2_Mode2_LNA.csv` | Mode 2 - LNA only | 1-3000 MHz | negative shift (~-14.6 dB at 98 MHz) to remove the ~14.6 dB LNA gain |
| `HamItUpPlusV2_Mode3_Upconvert.csv` | Mode 3 - upconvert only | 1-75 MHz | positive shift (~+9 to +10 dB on HF) for the ~9-10 dB conversion loss |
| `HamItUpPlusV2_Mode4_LNA_Upconvert.csv` | Mode 4 - LNA + upconvert | 1-75 MHz | negative shift (~-8 to -10 dB on HF) to remove the net positive conversion gain |

## Sign convention

Each file has `Relative = 0` and `Calibrated = -G(f)` where `G(f)` is the Ham It Up
conversion gain from RF input to IF output at frequency `f`. SDRangel's spectrum
calibration applies `displayed_power + (Calibrated - Relative)`, so the displayed
level becomes the converter-input-referred level:

`input-referred level = SDR output reading - G(f)`

That is why Mode 2/Mode 4 (net gain) have negative Calibrated values, while Mode 1/Mode 3
(loss) have positive values. Upconvert-only needs addition; LNA+upconvert needs
subtraction. A single fixed "10 dB loss" correction is wrong when the LNA is on.

## How to use

1. Open the spectrum calibration dialog from the **Cal** button on the main spectrum.
2. Choose **Import calibrated points from .csv** and select the file for the mode the
   Ham It Up switch is currently in. The file dialog starts in
   `QStandardPaths::AppDataLocation` — on this Windows installation
   `C:\Users\donal\AppData\Roaming\f4exb\SDRangel`. Copies of the four CSVs are placed
   there so they appear directly in the dialog; the originals stay in this directory.
3. Turn spectrum calibration on (**Cal**).
4. Set the calibration interpolation to **Log** (dB-linear). The CSV values are dB
   gains; the default **Linear** setting interpolates in linear power and is slightly
   different between points. With **Log**, the interpolation is linear in dB.
5. If using the Ham It Up in an upconvert mode, enable transverter mode with the
   appropriate translating frequency (the Ham It Up LO is 125 MHz, so -125,000,000 Hz
   for upconvert use). The calibration points are RF frequencies (the main dial / RF
   input frequency), not the 125 MHz-shifted IF.

## Important limitations

- Spectrum calibration affects the **spectrum display** (trace, waterfall, markers,
  measurements derived from the displayed spectrum) only. It does **not** change DSP
  levels, AGC, clipping detection, device dBFS reports, or channel-power reports in
  other channels. Those remain uncalibrated.
- SDRangel picks one calibration shift from the **displayed centre frequency** and
  applies it across the whole displayed span. It does not apply a different correction
  to each FFT bin. For wide spans covering a steep part of the curve, retune nearer
  each frequency of interest or keep the span modest.
- These files encode relative frequency response only. They do **not** make readings
  absolute dBm by themselves. For absolute dBm, add one whole-chain calibration
  constant determined with a known-level source (for example add `K` to every
  `Calibrated` value, or use the calibration dialog's constant correction). Without
  that, the result is an input-referred relative level in dB, not calibrated dBm.
- The datasheet is typical data. The live 98.5 MHz A/B check in
  `../CHARACTERISATION.md` section 22 found 17.5-18.3 dB net difference between
  Through and LNA, consistent within about 1 dB with the datasheet's 14.6 dB LNA gain
  plus ~2.4 dB passthrough loss (~17 dB).
