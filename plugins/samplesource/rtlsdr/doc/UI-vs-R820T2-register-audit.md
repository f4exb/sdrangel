# UI vs R820T2 Register Description — coverage audit

Source of truth: `doc/manufacturer/R820T2_Register_Description.pdf` (Rafael Micro,
Table 1-2 p.5 and Table 1-3 pp.6-11). The Wide-view "R820T registers" panel is a
small curated subset of the tuner register map; it is not a register-exact UI.

## Register-by-register

| Reg | Datasheet fields | UI status |
|---|---|---|
| R5 0x05 | PWD_LT[7] loop-through on/off; PWD_LNA1[5] LNA 1 power; LNA_GAIN_MODE[4] (0 auto, 1 manual); LNA_GAIN[3:0] (15 max .. 0 min) | LNA_GAIN_MODE via "LNA AGC" checkbox; LNA_GAIN via stage dial (percent, not raw index). PWD_LT, PWD_LNA1 omitted. |
| R6 0x06 | PWD_PDET1[7] (0 on, 1 off); PWD_PDET3[6] (0 off, 1 on); FILT_3DB[5] (+3 dB); PW_LNA[2:0] (000 max .. 111 min) | PDET1 enable and PDET3 enable exposed. FILT_3DB, PW_LNA omitted. |
| R7 0x07 | PWD_MIX[6] (mixer power); PW0_MIX[5] current; MIXGAIN_MODE[4] (0 manual, 1 auto); MIX_GAIN[3:0] (0 min .. 15 max) | MIXGAIN_MODE via "MIX AGC" checkbox; MIX_GAIN via stage dial (percent). PWD_MIX, PW0_MIX omitted. |
| R8 0x08 | PWD_AMP[7] mixer buffer power; PW0_AMP[6] buffer current; IMR_G[5:0] image gain adjustment | Omitted. |
| R9 0x09 | PWD_IFFILT[7] IF filter power; PW1_IFFILT[6] current; IMR_P[5:0] image phase adjustment | Omitted. |
| R10 0x0A | PWD_FILT[7] channel filter power; PW_FILT[6:5] filter power; FILT_CODE[3:0] manual fine bandwidth | Omitted. |
| R11 0x0B | FILT_BW[6:5] manual coarse bandwidth; HPF[3:0] high-pass corner | Omitted (only derived IF filter bandwidth readback). |
| R12 0x0C | PWD_VGA[6] VGA power; VGA_MODE[4] (1 = VAGC pin, 0 = VGA_CODE); VGA_CODE[3:0] (-12.0 .. +40.5 dB, 3.5 dB/step) | VGA_MODE effectively forced to pin mode by the VGA dial (dial writes RTL2832U IF_AGC_MAN word); VGA code mode / raw VGA_CODE not exposed in GUI. PWD_VGA omitted. |
| R13 0x0D | LNA_VTHH[7:4]; LNA_VTHL[3:0] (0.34 .. 1.94 V, ~0.1 V/step) | LNA thresholds sliders (hi/lo, 0..15). Covered. |
| R14 0x0E | MIX_VTH_H[7:4]; MIX_VTH_L[3:0] (0.34 .. 1.94 V, ~0.1 V/step) | MIX thresholds sliders (hi/lo). Covered. |
| R15 0x0F | CLK_OUT_ENB[4] clock out on/off; CLK_AGC_ENB[1] AGC clock on/off | AGC clock enable exposed. CLK_OUT_ENB omitted. |
| R16 0x10 | SEL_DIV[7:5] PLL-to-mixer divider; REFDIV[4]; CAPX[1:0] internal xtal caps | Omitted. Note: UI "AGC clock" claims R16[2] + R26[5:4], but R16[2] is not a listed field in the R820T2 register description (matrix shows fixed 1); the clock-rate bits come from librtlsdr/R820T driver convention, not this datasheet. |
| R17 0x11 | PW_LDO_A[7:6] PLL analog LDO switch | Omitted. |
| R18 0x12 | PW_SDM (bit 3) | Omitted. |
| R19 0x13 | reserved | — |
| R20 0x14 | SI2C[7:6], NI2C[5:0] PLL integer divider | Omitted (driver tunes). |
| R21 0x15 | SDM_IN[7:0] PLL fractional divider | Omitted (driver tunes). |
| R22 0x16 | SDM_IN PLL fractional divider | Omitted (driver tunes). |
| R23 0x17 | PW_LDO_D[7:6] PLL digital LDO; OPEN_D[3] | Omitted. |
| R24 0x18 | fixed 0 1 | — |
| R25 0x19 | PWD_RFFILT[7] RF filter power; SW_AGC[4] AGC pin source | Not exposed in the register panel (m_rfFiltPwr exists in settings only). |
| R26 0x1A | RFMUX[7:6] tracking filter switch/bypass; PLL_AUTO_CLK[3:2]; RFFILT[1:0] band | RFMUX exposed as "RF filter bypass" (only bit 6 toggled). PLL_AUTO_CLK, RFFILT omitted. R26[5:4] are used by the driver for AGC clock rate although the R820T2 table shows bits 5:4 fixed 1/0. |
| R27 0x1B | TF_NCH[7:4] notch corner; TF_LP[3:0] low-pass corner | Omitted. |
| R28 0x1C | PDET3_GAIN[7:4]: "Power detector 3 TOP (take off point) control, 0 Highest .. 15 Lowest" | Exposed as "PDET3 gain (mixer)"; tooltip now quotes the datasheet "TOP (take-off point) control" and explains it as the detector tap/pick-off point, not an amplifier/loop gain. "Gain" in the symbol does not mean amplifier gain. |
| R29 0x1D | PDET1_GAIN[5:3]: "Power detector 1 TOP (take off point) control, 0 Highest .. 15 Lowest"; PDET2_GAIN[2:0]: "Power detector 2 TOP (take off point) control, 0 Lowest .. 7 Highest" | Both gains exposed as "PDET1 gain (LNA)" and "PDET2 gain (LNA narrow)". The "PDET2 enable: via PDET1 (R06[7])" row is a bench inference, not in the datasheet; the datasheet has no PDET2 enable bit. |
| R30 0x1E | PDET_CLK[5:0] timing control; FILTER_EXT[6] weak-signal filter extension | Both exposed. Covered. |
| R31 0x1F | fixed 110000-- | — |

## Read-only registers

- R0 0x96 chip ID, R1 detector ADC, R2 VCO indicator, R3 RF_INDICATOR, R4:
  the UI shows R06/R0F bits and decodes R03 as LNA/MIX gain indices and dB from
  measured step tables. The R820T2 datasheet only labels R3 "RF_INDICATOR[7:0]"
  and R860 calls it reserved for internal use; the nibble decode and dB values are
  community/measured inference, not manufacturer-defined. R01/R02 are not shown.

## UI concepts that are not R820T2 registers

SAGC, "Output gain", "Total gain", gain distribution plans, percentage stage
scales, the software VGA pin word (RTL2832U IF_AGC_MAN), the RTL2832U IF FIR
editor, and "RF filter bypass" (bit-level view of R26[7:6]) are plugin/RTL2832U
features layered over the tuner. They are useful, but they are not the tuner
chip's register interface.

## What a complete tuner UI would need

A datasheet-register panel exposing every R820T2 register R5..R31 with the exact
symbol names/bit positions, raw values, R/W masks, readback for R0..R15, and
write/verify for R16..R31 (FW write-only registers preserved through the driver
shadow), grouped from the register matrix. The current high-level controls can
remain as presets over it. Nothing about that panel is implemented yet.

The RTL2832U (demodulator) side is a second, larger register surface not covered
by this audit; the UI currently exposes only its IF FIR taps, IF_AGC_MAN word and
DAGC enable/related fields.
