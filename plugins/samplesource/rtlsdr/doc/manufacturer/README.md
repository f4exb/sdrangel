# Manufacturer documents (Rafael Micro R820T2 / R860)

These are the PDFs obtained from the internet; they are the basis for the register
and AGC statements in this plugin. Nothing here is a substitute for the vendor's
full application documentation, which is not public (Rafael says to contact their
Application Engineering for application circuits/BOM/layout notes).

| File | Document | Source | Status |
|---|---|---|---|
| `R820T2_Register_Description.pdf` | R820T2 Register Description, Rafael Micro, 11 pages, (c) 2012 | https://rtl-sdr.com/wp-content/uploads/2016/12/R820T2_Register_Description.pdf | Released publicly after an RTL-SDR community request; the authoritative public register description for R820T2. |
| `R860_Datasheet_V1.7.pdf` | R860 Datasheet V1.7 (Public), Rafael Micro, 22 pages; revision 2026/09/30 changes security level from Confidential to Public and reflows text; register matrix and register definitions are unchanged from V1.6 | Local copy downloaded 2026-12-29 (previous V1.6 copy from DigiKey) | Current-public part; supersedes V1.6 with identical register content. RTL-SDR notes R860 is the R820T2 die renamed. Has the fullest public AGC section and register tables. |
| `R820T_Datasheet_2011_preliminary.pdf` | R820T Datasheet, Rafael Micro, 26 pages, preliminary v1.2 (2011-11-30) | https://rtl-sdr.com/wp-content/uploads/2013/04/R820T_datasheet-Non_R-20111130_unlocked.pdf | Older R820T (pre-T2) datasheet; leaked copy. Section 4.4 "AGC Control" only gives a short overview and the VGA pin curve; no register table. |

## What the manufacturer says that matters here

- **R820T2/R860 RF AGC is a thresholded, clocked loop**, not a continuous servo
  (R860 datasheet p.10): "The RF_AGC adjusts the gain to keep the power detector
  voltage within the target range [Vth, Vtl]. If the voltage deviates from this
  range, the RF_AGC instructs the RF gain block to readjust the gain to bring it
  back within this range." Between the thresholds the gain is held, so a loop can
  sit at an index and only step when the detector crosses a threshold.
- **Detector take-off / gain relation** (R860 p.10 figure): `Top ∝ 1 / Detector Gain`.
- **Thresholds** (R820T2/R860 register tables): LNA_VTH and MIX_VTH high/low,
  0..15, 0.34 V .. 1.94 V, ~0.1 V/step.
- **Only two detector enable bits exist** (R820T2 register description; R860
  datasheet): R06[7] `PWD_PDET1` (0 = on, 1 = off) and R06[6] `PWD_PDET3`
  (0 = off, 1 = on). There is no PWD_PDET2 bit.
- **Register naming differs between the two documents**:
  - R820T2: R28[7:4] = `PDET3_GAIN` ("Power detector 3 TOP control"), R29[5:3] =
    `PDET1_GAIN`, R29[2:0] = `PDET2_GAIN`.
  - R860: R28[7:4] = `PDET2_TOP` ("Mixer Power detector TOP control"), R29[5:3] =
    `PDET1_GAIN`, R29[2:0] = `PDET3_GAIN` ("LNA narrowband Power detector TOP
    control (after mixer)").
  This renumbering is why FlightAware/libpg2sdr (R860T) calls R06[6] `PWD_PDET2`
  while Rafael's R820T2 document calls the same bit `PWD_PDET3`.
- **VGA pin range** (R860 p.6, p.8): IF_AGC pin 0.6 V..2.5 V gives about 47 dB
  control range. The R820T datasheet section 4.4 says +1..+48 dB over the same
  0.6..2.5 V pin range.
- **No public calibration procedure.** The datasheets do not contain the TV
  receiver's AGC calibration/adaptation algorithm; only the register-level loop
  description and thresholds. Detailed application notes are available from
  Rafael Micro Application Engineering only.
