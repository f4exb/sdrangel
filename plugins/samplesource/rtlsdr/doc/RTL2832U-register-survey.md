# RTL2832U register survey (2026-12-29)

## Read-only baseline

Method: SDRangel closed normally; custom `librtlsdr` (`build\bin\rtlsdr.dll`)
`rtlsdr_open(0)`; raw `rtlsdr_rtl2832_read_reg` read of every address `0x00..0xFF`
on demodulator pages 0–4; `rtlsdr_close(0)` (powers the tuner down). No register
writes were performed. All 1280 reads succeeded (`rc=0`). Full snapshot:
[`data/rtl2832_register_scan_20261229.csv`](data/rtl2832_register_scan_20261229.csv).

Non-zero byte counts: page 0: 148, page 1: 188, page 2: 221, page 3: 54,
page 4: 6. This is a fresh `rtlsdr_open` baseline (R820T tuner detected), not an
SDRangel stream with demodulator channels configured.

## Selected documented registers at that baseline

| Register | Value | Meaning / source |
|---|---:|---|
| p0 `0x06` | `0x80` | ADC IQ path swap / driver init |
| p0 `0x08` | `0x4d` | ADC enables (`AD_EN_reg1`, `AD_EN_reg`), datasheet Table 4 |
| p0 `0x0d` | `0x83` | TP_CK0 clock output disabled, librtlsdr init |
| p0 `0x0e` | `0xfc` | AGC pin polarity bits are 0 (normal); other bits are vendor/test state |
| p0 `0x19` | `0x05` | SDR mode, stream enable + content gate; DAGC bit 5 off |
| p0 `0x61` | `0x60` | PID filter disabled, datasheet Table 13 |
| p0 `0x66` | `0x00` | PID0 low/default area |
| p0 `0x68` | `0x00` | PID1 default area |
| p1 `0x01` | `0x10` | I2C repeater idle, datasheet Table 3 / librtlsdr |
| p1 `0x02` | `0x40` | undocumented `DVBT_AGC_TARG_VAL_0` area (Linux regmap) |
| p1 `0x03` | `0x2d` | undocumented `DVBT_AGC_TARG_VAL_8_1` area (Linux regmap) |
| p1 `0x04` | `0x00` | AAGC control: `en_if_agc=0`, `en_rf_agc=0`, `aagc_hold=0`, `loop_gain2<3:0>=0` |
| p1 `0x05` | `0xbe` | `loop_gain2<4>=1` plus other driver/state bits |
| p1 `0x06` | `0x10` | `vtop1=16`, datasheet Table 2 |
| p1 `0x07` | `0x0f` | `krf2=15` |
| p1 `0x08` | `0x80` | `if_agc_min=-128` (signed 8-bit) |
| p1 `0x09` | `0x7f` | `if_agc_max=+127` |
| p1 `0x0a` | `0x80` | `rf_agc_min=-128` |
| p1 `0x0b` | `0x7f` | `rf_agc_max=+127` |
| p1 `0x0c` | `0x42` | `if_agc_man=1` (bit 6) at fresh reset; low bits `0x02` |
| p1 `0x0d` | `0x02` | manual IF AGC word low byte at fresh reset (`0x0202` total) |
| p1 `0x0e` | `0x00` | RF AGC manual enable clear / word high |
| p1 `0x0f` | `0x00` | RF AGC manual word low |
| p1 `0x11` | `0x00` | `en_dagc=0` as written by librtlsdr init |
| p1 `0x12` | `0x39` | undocumented `DVBT_DAGC_TRG_VAL` default/tuner value |
| p1 `0x15` | `0x01` | `spec_inv=1` for R820T IF |
| p1 `0x19..0x1b` | `0x38 0x11 0x12` | IF NCO/pset_iffreq area from driver |
| p1 `0x40` | `0x4f` | CCI rejection area |
| p1 `0x5d` | `0x33` | impulse-noise cancellation area |
| p1 `0xb1` | `0x1a` | R820T low-IF mode (zero-IF clear, DC/IQ compensation bits set) |
| p1 `0xc7` | `0x18` | `loop_gain1=12` (AAGC unlocked gain), datasheet Table 2 |
| p1 `0xc8` | `0x1a` | `loop_gain3=26` (interference gain) |
| p1 `0xc9` | `0x30` | `vtop2=48` |
| p1 `0xca` | `0x28` | `vtop3=40` |
| p1 `0xcb` | `0x02` | `krf1=2` |
| p1 `0xcd` | `0x20` | `krf3=32` |
| p1 `0xce` | `0x30` | `krf4=48` |
| p3 `0x05` | `0x21` | `dagc_val=0x21` read-only at baseline |
| p3 `0x50` | `0x0e` | `aagc_lock` bit0=0; other bits vendor/status |
| p3 `0x59/0x5a` | `0x02 0x02` | IF AAGC value readback (MSB-first bench convention) |
| p3 `0x5b/0x5c` | `0x00 0x00` | RF AAGC value readback |

## Single-field write/readback mapping (idle device)

Second pass: SDRangel closed, `rtlsdr_open(0)`, write one documented AGC field at
a time with other bits preserved, read it back, restore the original byte, read
it back again. All 29 tests passed (`write=0`, masked readback matched, restore
matched). Full log: [`data/agc_field_map_20261229.csv`](data/agc_field_map_20261229.csv).

Fields verified: `polar_if_agc`/`polar_rf_agc` (p0 `0x0E[0]/[1]`), `en_if_agc`,
`en_rf_agc`, `aagc_hold`, `loop_gain2<3:0>` (p1 `0x04`), `loop_gain2<4>`
(p1 `0x05[7]`), `vtop1` (p1 `0x06`), `krf2` (p1 `0x07`), `if_agc_min/max`,
`rf_agc_min/max` (p1 `0x08..0x0B`), `if_agc_man` and `if_agc_man` word high
(p1 `0x0C`), word low (p1 `0x0D`), `rf_agc_man` and high (p1 `0x0E`), low
(p1 `0x0F`), `en_dagc` (p1 `0x11[0]`), `DVBT_DAGC_TRG_VAL` (p1 `0x12`),
`loop_gain1` (p1 `0xC7[5:1]`), `loop_gain3` (p1 `0xC8[4:0]`), `vtop2/vtop3`
(p1 `0xC9/0xCA`), `krf1/krf3/krf4` (p1 `0xCB/0xCD/0xCE`), and p0 `0x19[5]`.
Every field is plain read/write in this idle-state test. Some baselines differed
from the earlier snapshot (for example p1 `0x0D` was `0x11` rather than `0x02`),
so values can retain state across a soft reset; tests restored each byte rather
than assuming a default.

## Linux rtl2832 regmap index

Parsed `drivers/media/dvb-frontends/rtl2832.c` `registers[]` and `rtl2832_priv.h`
`DVBT_REG_BIT_NAME`, joined to the scan baseline:
[`data/rtl2832_linux_regmap_20261229.csv`](data/rtl2832_linux_regmap_20261229.csv).
It names 127 register/field entries across the 1280 addresses: page 0: 28,
page 1: 73, page 2: 10, page 3: 15, page 4: 1. (62 enum names have no direct
`registers[]` entry; they are DVB-T FSM/estimate names without a mapped address.)

Useful newly identified page 2–4 entries from Linux:

- Page 2 (`0x92/0x93`, `0xa7`, `0xa9..0xac`, `0xb0/0xb1`, `0xad`):
  `SCALE1_B92/B93/BA7/BA9/BAA/BAB/BAC/BB0/BB1`, `K1_CR_STEP12` (DVB-T
  demodulator calibration/estimate scale registers).
- Page 3: `RSSI_R` `0x01`; `DAGC_VAL` `0x05`; `ACI_DET_IND` `0x12`;
  `SFREQ_OFF` `0x18`; `RX_CONSTEL`/`RX_HIER` `0x3c`;
  `RX_C_RATE_LP/HP` `0x3d`; `RSD_BER_EST` `0x4e`;
  `GI_IDX`/`FFT_MODE_IDX`/`FSM_STAGE` `0x51`; `IF_AGC_VAL` `0x59`;
  `RF_AGC_VAL` `0x5b`; `CFREQ_OFF` `0x5f`.
- Page 4: `CE_EST_EVM` `0x0c`.

The remaining 1153 addresses are not mapped by the Linux DVB-T driver (many
are reserved or vendor-internal; pages 2–4 are sparse in the public map). They
stay as raw snapshot rows until tested or correlated with other vendor sources.

All 93 unique addresses from the Linux regmap index are recorded in the
reference data under `doc/registers/rtl2832u.json` (datasheet fields plus the
Linux DVB-T controls, calibration registers and telemetry on pages 0-4). The
former live register dialogs and raw-write path were removed from the RTL-SDR
device plugin; the reference is browsed read-only by the optional
**RTL-SDR Device Registers** feature plugin. Registers known only from Linux
are marked read-only because their SDR-mode effect is unverified; p1 `0x02`/
`0x03` remain reference-only after having wedged the USB link when written
while streaming, while p1 `0x12` has its verified bench note recorded.

## Uninterpreted areas

Pages 2–4 are not covered by the RTL2832U datasheet general register tables
(ADC/DDC/FIR/timing/PID implementations live in vendor-specific register space),
and page 0/1 also contain many non-zero vendor/test values in the snapshot.
They are recorded raw in the CSV rather than guessed at. Any write probing of
undocumented power/clock/maintenance bits must be single-register, single-bit,
verified, and power-cycle recoverable; AGC target registers `p1 0x02`/`p1 0x03`
specifically require an offline test because writing them while streaming caused
a USB stream wedge on this unit (see `AGC-DAGC-bench-notes.md`).

## Next safe tests

1. Map the documented AGC fields by reading before/after single-field writes
   (`p1 0x04..0x0F`, `0xC7..0xCE`, `p3 0x05/0x50/0x59..0x5C`), restoring each.
2. Determine `p1 0x12`/`p1 0x02`/`p1 0x03` semantics on a stopped stream first,
   never while live, with a saved known-good register set.
3. Re-run this snapshot with SDRangel configured (tuner tuned, SAGC on/off) to
   separate static defaults from dynamic demod state and build a fuller map.
