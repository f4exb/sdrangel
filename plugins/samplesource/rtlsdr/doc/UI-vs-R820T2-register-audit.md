# UI vs R820T2 Register Description — coverage audit

Source of truth: `doc/manufacturer/R820T2_Register_Description.pdf` (Rafael Micro,
Table 1-2 p.5 and Table 1-3 pp.6-11). The Wide-view "R820T registers" panel is a
small curated subset of the tuner register map; it is not a register-exact UI.

## Register-by-register

| Reg | Datasheet fields | UI status |
|---|---|---|
| R5 0x05 | PWD_LT[7] loop-through on/off; PWD_LNA1[5] LNA 1 power; LNA_GAIN_MODE[4] (0 auto, 1 manual); LNA_GAIN[3:0] (15 max .. 0 min) | LNA_GAIN_MODE via "LNA AGC" checkbox; LNA_GAIN via stage dial (percent, not raw index). PWD_LT, PWD_LNA1 omitted. |
| R6 0x06 | PWD_PDET1[7] (0 on, 1 off); PWD_PDET3[6] (0 off, 1 on); FILT_3DB[5] (+3 dB); bit4 matrix 1 (= V6MHz in old-dab/librtlsdr R06 mask 0x30); bit3 matrix 0 (= R828D CABLE2_IN in old-dab); PW_LNA[2:0] (000 max .. 111 min) | PDET1/PDET3 enables, FILT_3DB, V6MHZ and CABLE2_IN exposed; R06 low bits exposed as two separate fields, `PW_LNA[0]` and `PW_LNA[2:1]`, because bench tests show bit 0 is an independent ~0.6-0.8 dB power step while bits [2:1] behave as a separate control. |
| R7 0x07 | PWD_MIX[6] (mixer power); PW0_MIX[5] current; MIXGAIN_MODE[4] (0 manual, 1 auto); MIX_GAIN[3:0] (0 min .. 15 max) | MIXGAIN_MODE via "MIX AGC" checkbox; MIX_GAIN via stage dial (percent). PWD_MIX, PW0_MIX omitted. |
| R8 0x08 | PWD_AMP[7] mixer buffer power; PW0_AMP[6] buffer current; IMR_G[5:0] image gain adjustment | Omitted. |
| R9 0x09 | PWD_IFFILT[7] IF filter power; PW1_IFFILT[6] current; IMR_P[5:0] image phase adjustment | Omitted. |
| R10 0x0A | PWD_FILT[7] channel filter power; PW_FILT[6:5] filter power; bit4 matrix 1 (= FILT_Q/vcomp in old-dab; librtlsdr filt_q / wideband-mode bit); FILT_CODE[3:0] manual fine bandwidth | Exposed as `R10_PWD_FILT`, `R10_PW_FILT`, `R10_FILT_Q` and `R10_FILT_CODE`; the FILT_Q tooltip notes that librtlsdr set_bandwidth uses R0A[4] as the 6/7/8 MHz wideband preset flag and the live IF-bandwidth readback decodes it. |
| R11 0x0B | FILT_BW[6:5] manual coarse bandwidth; HPF[3:0] high-pass corner; bit4 CAL_TRIGGER in old-dab/librtlsdr | Exposed as `R11_FILT_BW`, `R11_CAL_TRIG` and `R11_HPF`; tooltip notes librtlsdr narrow-band writes R0B[7]=1 with [6:5] as HPF1/HPF2 disable flags, while wideband presets write 0x6B/0x2A/0x0B. |
| R12 0x0C | PWD_VGA[6] VGA power; VGA_MODE[4] (1 = VAGC pin, 0 = VGA_CODE); VGA_CODE[3:0] (-12.0 .. +40.5 dB, 3.5 dB/step) | VGA_MODE effectively forced to pin mode by the VGA dial (dial writes RTL2832U IF_AGC_MAN word); VGA code mode / raw VGA_CODE not exposed in GUI. PWD_VGA omitted. |
| R13 0x0D | LNA_VTHH[7:4]; LNA_VTHL[3:0] (0.34 .. 1.94 V, ~0.1 V/step) | LNA thresholds sliders (hi/lo, 0..15). Covered. |
| R14 0x0E | MIX_VTH_H[7:4]; MIX_VTH_L[3:0] (0.34 .. 1.94 V, ~0.1 V/step) | MIX thresholds sliders (hi/lo). Covered. |
| R15 0x0F | CLK_OUT_ENB[4] clock out on/off; CLK_AGC_ENB[1] AGC clock on/off | AGC clock enable exposed. CLK_OUT_ENB omitted. |
| R16 0x10 | SEL_DIV[7:5] PLL-to-mixer divider; REFDIV[4]; CAPX[1:0] internal xtal caps | Omitted. Note: UI "AGC clock" claims R16[2] + R26[5:4], but R16[2] is not a listed field in the R820T2 register description (matrix shows fixed 1); the clock-rate bits come from librtlsdr/R820T driver convention, not this datasheet. |
| R17 0x11 | PW_LDO_A[7:6] PLL analog LDO switch; old-dab/librtlsdr CPC/pw_cp[5:3], PWD_BIAS[2], PW_HFD[1:0] (matrix prints bits5:0 fixed) | All exposed as register fields (`R17_PW_LDO_A`, `R17_CPC`, `R17_PWD_BIAS`, `R17_PW_HFD`); CPC tooltip lists the current codes. |
| R18 0x12 | PW_SDM (bit 3) | Omitted. |
| R19 0x13 | reserved | — |
| R20 0x14 | SI2C[7:6], NI2C[5:0] PLL integer divider | Omitted (driver tunes). |
| R21 0x15 | SDM_IN[7:0] PLL fractional divider | Omitted (driver tunes). |
| R22 0x16 | SDM_IN[15:8] PLL fractional divider high byte (old-dab matrix prints [16:9], R860/16-bit SDM is [15:8]) | Exposed as `R22_SDM_HI`; driver tunes it. |
| R23 0x17 | PW_LDO_D[7:6] PLL digital LDO; old-dab/librtlsdr DIV_BUF_CUR/pw45[5:4], OPEN_D[3], PW_IQ[2:1], PWD_IQ[0] (matrix prints bits5:0 fixed) | All exposed (`R23_PW_LDO_D`, `R23_DIV_BUF_CUR`, `R23_OPEN_D`, `R23_IQ_CUR`, `R23_PWD_IQ`). |
| R24 0x18 | matrix 0 1 ------; old-dab/librtlsdr ring PLL: PW_RINGOUT[7], RING_CP[6], RING_DIV[5], RING_PWD[4], N_RING[3:0] | All exposed (`R24_RING_OUT`, `R24_RING_CP`, `R24_RING_DIV`, `R24_RING_PWR`, `R24_RING_TRIM` shown as N_RING). |
| R25 0x19 | PWD_RFFILT[7] RF filter power; old-dab/librtlsdr POLYFIL_CUR[6:5], SW_AGC[4], RING_VCO_PWR/ring_pw[3:2], RING_DIV[2:1] | All exposed (`R25_PWD_RFFILT`, `R25_POLYFIL_CUR`, `R25_SW_AGC`, `R25_RING_VCO_PWR`, `R25_RING_DIV_HI`). |
| R26 0x1A | RFMUX[7:6] tracking filter switch/bypass; PLL_AUTO_CLK[3:2]; RFFILT[1:0] band | RFMUX exposed as "RF filter bypass" (only bit 6 toggled). PLL_AUTO_CLK, RFFILT omitted. R26[5:4] are used by the driver for AGC clock rate although the R820T2 table shows bits 5:4 fixed 1/0. |
| R27 0x1B | TF_NCH[7:4] notch corner; TF_LP[3:0] low-pass corner | Omitted. |
| R28 0x1C | PDET3_GAIN[7:4]: "Power detector 3 TOP (take off point) control, 0 Highest .. 15 Lowest"; matrix bits3:0 = 0,1,-,0; old-dab/librtlsdr DISCHARGE[3], PDECT_MODE[2] (init default 1), FROM_RING[1], PWD_VCO_OUT[0] | All exposed (`R28_PDET3_GAIN`, `R28_DISCHARGE`, `R28_PDECT_MODE`, `R28_FROM_RING`, `R28_PWD_VCO_OUT`). Tooltip explains PDET3_GAIN is the detector tap/pick-off point, not an amplifier/loop gain. `FROM_RING` is the 0x1C bit 1 ring-PLL image-calibration mixer input. |
| R29 0x1D | DECTBW[7:6] LNA narrow-band detector bandwidth (matrix prints fixed 11; default 3); PDET1_GAIN[5:3] wideband LNA TOP control; PDET2_GAIN[2:0] narrowband LNA TOP control | All exposed (`R29_DECTBW`, `R29_PDET1_GAIN`, `R29_PDET2_GAIN`); tooltips now name wideband/narrowband detectors and note the R820T2 vs old-dab PDET2 polarity statement. The "PDET2 enable: via PDET1 (R06[7])" row is a bench inference, not in the datasheet; the datasheet has no PDET2 enable bit. |
| R30 0x1E | PDET_CLK[5:0] timing control (old-dab/librtlsdr: [4:0] PDET_CLK + bit5 att13_ext filter-extension start point); FILTER_EXT[6] weak-signal filter extension; bit7 SW_PDECT (matrix 0 fixed, hardware verified) | All exposed (`R30_SW_PDECT`, `R30_FILTER_EXT`, `R30_PDET_CLK`); the PDET_CLK tooltip explains the [4:0]/bit5 split and default 46 = 0x2E. The high-level PDET clock slider still uses the 6-bit R1E[5:0] value (0..63). |
| R31 0x1F | matrix fixed 110000--; old-dab/librtlsdr LT_ATT[7] (0 enable, 1 disable), PW_RING[1:0] ring calibration level | Both exposed (`R31_LT_ATT`, `R31_RING_LEVEL`). |

## Read-only registers

- R0 0x96 logical chip ID (0x69 on the wire before bit reversal), R1 detector ADC3
  (with wire order and min/max), R2 PLL lock/VCO indicator, R3 RF_INDICATOR, R4:
  `VCO_FINE_TUNE[5:4]` and `FIL_CAL_CODE[3:0]` (old-dab / tuner_r82xx.c names).
  R00-R04 are shown as live read-only pages; R03 is decoded as LNA/MIX gain indices
  and dB from measured step tables. The R820T2 datasheet only labels R3
  "RF_INDICATOR[7:0]" and R860 calls it reserved for internal use; the nibble decode
  and dB values are community/measured inference, not manufacturer-defined.

## UI concepts that are not R820T2 registers

SAGC, "Output gain", "Total gain", gain distribution plans, percentage stage
scales, the software VGA pin word (RTL2832U IF_AGC_MAN), the RTL2832U IF FIR
editor, and "RF filter bypass" (bit-level view of R26[7:6]) are plugin/RTL2832U
features layered over the tuner. They are useful, but they are not the tuner
chip's register interface.

## Implemented complete register map (2026-12-28)

The **R820T2 registers and diagnostics...** dialog in RTL-SDR Settings has one
register list on the left and shows the selected register on the right: read-only
R00-R04 live fields (R01 including wire order and ADC3 min/max), and every
writable R820T2 register field R5..R31 with datasheet symbol, bit range, raw
setter and live/cached readback, plus a raw whole-register byte setter for every
register R05..R1F. The table lives in
`rtlsdrregs.h`. R05..R0F writes are read-back verified and rolled back on
failure; R10..R1F are write-only on the chip and are written through the driver
shadow-bound masked-write path so untouched bits are preserved (displayed values
for those registers are cached/default, not chip readback). Named bits beyond
the R820T2 table that are used by librtlsdr or were verified on hardware are
included (`R12[7]` SW_ADC, `R6[4]` V6MHZ, `R10[4]` FILT_Q/wideband-mode bit,
`R30[7]` sw_pdect, `R16[2]`/`R26[5:4]` AGC clock, `R0F[7]`/`R0F[2]`, `R0B[4]` cal
trigger, `R17[5:0]`, `R23[5:0]`, `R24` ring oscillator, `R25[6:2]`/`R25[1:0]`,
`R28[3:0]` detector/ring/VCO bits, `R31[7]`/`R31[1:0]`, etc.). The packed settings string
`r820tRegs` exposes the same field and raw-byte setters through the WebAPI, and
the device report returns the full readable block `reg00`..`reg0F`.

The current high-level controls remain as presets over the register map. The
RTL2832U (demodulator) side is a second, larger register surface not covered by
this audit; the UI exposes its IF FIR taps, IF_AGC_MAN word and DAGC
enable/related fields plus the `rtlAgc` packed field string.
