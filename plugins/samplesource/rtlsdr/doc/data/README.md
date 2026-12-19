# Raw characterisation data

All JSON/CSV data here was collected on the unit in `../../CHARACTERISATION.md` (Nooelec NESDR
SMArt v5, serial `09574439`, R820T). Conditions vary by file; the source script/run is described
below. Nothing here is a manufacturer specification. Treat these as records of measurements on
one particular dongle, antenna and RF environment.

## Files

| File | Contents / conditions |
|---|---|
| `builtin_calibration_example_94.7.json`, `builtin_calibration_vga_raw_example_94.7.json`, `builtin_calibration_stage_raw_example_94.7.json` | Output of the built-in **Calibrate** routine run at 94.7 MHz on this unit: VGA curve (schema 2), LNA/MIX relative tables, and the raw VGA and LNA/MIX sweep rows. |
| `vga_calibration_final.json` | Final full-word VGA calibration across 90.7/94.7/98.5/107.5 MHz. Antenna connected, external LNA off, BFMDemod 512 kS/s, SAGC off, DAGC off. Three RF-gain segments (`rf15_14`, `rf8_0`, `rf4_0`), four samples per point. Fields: `freqMHz, segment, lna, mix, word, rms, chPower, peak, clip, agcIfVal, pilotLocked`. |
| `vga_gain_table_measured.csv` | Processed VGA curve: per-frequency dB relative to the top plateau, mean, spread, and the implemented 33-knot spline value. Below -4500 the mean excludes 90.7 MHz because it hit the measurement floor there. |
| `frequency_response_3d_tidy.csv` | Dense 39-frequency x 6-setting sweep, antenna connected, external LNA off, SAGC/DAGC off, 512 kS/s, 850 ms dwell per point. One row per point; fields include `windowRms_dBFS, rms_dBFS, windowPeak_dBFS, clip_percent, chPower_dB`. |
| `frequency_response_3d_matrix.csv` | Same dense sweep in wide matrix form (rows = frequency, column groups = setting). `windowRms` and `chPower` are in dB/dBFS; `clip_pct` is percent. |
| `frequency_response_3d_channel_power.svg` | 3-D wireframe/SVG projection of the dense sweep channel power; red markers are cells with `clip > 0`. |
| `frequency_response_3d_rms.svg` | 3-D wireframe/SVG projection of the dense sweep window RMS; red markers are clipping cells. |
| `baseline_no_antenna_vga_90.7.json` | Early no-antenna VGA word sweep at 90.7 MHz, LNA15/MIX14, VGA4220 base; old spline era. |
| `baseline_no_antenna_lna_mix_90.7.json` | No-antenna LNA/MIX combination sweep at 90.7 MHz, VGA word 4220. |
| `baseline_no_antenna_freq_5points.json` | No-antenna frequency sweep at 90.7/145/433.92/915/1090 MHz, LNA15/MIX14, VGA4220. |
| `sagc_closed_loop_no_antenna_5freq.json` | Antenna-disconnected SAGC target sweep across 90.7/145/433.92/915/1090 MHz. Collected while the old datasheet spline / `-5213..4220` clamp was active; words reflect that controller, not the current full-range spline. |
| `ota_partial_90.7.json`, `ota_partial_94.7.json`, `ota_partial_98.5_run1.json`, `ota_partial_98.5_run2.json`, `ota_partial_107.5.json` | Earlier OTA FM-band partial VGA sweeps with different RF settings/ranges. Kept as evidence; superseded by `vga_calibration_final.json` where they differ. |
| `ota_fullword_94.7_high_rf.json` | Earlier full-word sweep at 94.7 MHz with high RF and low RF segments. |
| `ota_high_tail_90.7_98.5_107.5.json` | Earlier high-word tail sweep at 90.7/98.5/107.5 MHz. |
| `ota_lowgain_highrf_94.7_107.5.json` | Earlier test of high-RF low-VGA segment; contains retune-transition quirks and is superseded. |
| `ota_rf_combo_overlap_94.7.json` | LNA/MIX combination overlap measurements at 94.7 MHz (5-sample averaged). |

## Reproducing the calibration sweep (external script used for the data here)

The final sweep was performed through SDRangel's WebAPI at
`http://127.0.0.1:8091/sdrangel/deviceset/0`:

1. Tune to a frequency with a steady, reasonably strong signal (for this unit, an FM broadcast
   carrier while the BFMDemod is the active channel). Keep antenna connected, external LNA off.
2. Set `swAgc=0`, `agcMode=0`, `agc=0` (DAGC off), `lnaGainMode=1`, `mixGainMode=0`,
   `vgaMode=1`.
3. Sweep `rtlAgc` words (signed 14-bit encoded as `if_agc_man_hi` / `if_agc_man_lo`) in three
   RF segments: `LNA15/MIX14` from -8192 upward until `clip>0` or `peak>-0.8 dBFS`,
   `LNA8/MIX0` from -4000 upward until clipped, `LNA4/MIX0` from 0 to 8191. Wait ~750 ms per
   point and average several `channelPowerDB`/`rmsTenthsDbfs` samples.
4. Stitch segments at their overlap words using the median offset of the highest-SNR overlap
   points; normalize to the top plateau; apply the resulting table/curve.

The device-side built-in calibration routine (**Wide view → Calibration → Calibrate**) is the
user-facing path; it calibrates VGA, LNA and MIX and saves `rtlsdr_vga_calibration.json`
(schema 2, including `lnaGainDb`/`mixGainDb`), `rtlsdr_vga_calibration_raw.json` and
`rtlsdr_stage_calibration_raw.json` in SDRangel's AppConfigLocation and applies the tables
immediately. See section 10 of `../../CHARACTERISATION.md` for what it covers and its current
single-frequency limitation. The external procedure above remains the reference method used to
produce the multi-frequency VGA and frequency-response tables in this directory.
