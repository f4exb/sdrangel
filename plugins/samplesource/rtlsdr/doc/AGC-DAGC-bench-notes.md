# RTL2832U DAGC / AAGC bench notes (2026-12-29)

Hardware: Nooelec NESDR SMArt v5 (R820T, serial 09574439), 2.4 MS/s,
`log2Decim=0`, `rfBandwidth=2.4 MHz`, RF bypass on. SDRangel on Windows x64.
These are raw bench observations, not a completed model; the undocumented
target registers still need careful verification before any UI exposure.

## Register inventory and datasheet gaps

RTL2832U datasheet Rev 1.4:

- **Table 10 (DAGC):** only `en_dagc` page 1 `0x11[0]` (default 1, 1=enable,
  0=disable) and `dagc_val` page 3 `0x05[7:0]` read-only
  (linear voltage gain = `value / 16`).
- **Table 2 (AAGC):** `en_if_agc` p1 `0x04[7]`, `en_rf_agc` p1 `0x04[6]`,
  `aagc_hold` p1 `0x04[5]`, `loop_gain2<3:0>` p1 `0x04[4:1]`,
  `loop_gain2<4>` p1 `0x05[7]`; `loop_gain1` p1 `0xC7[5:1]`,
  `loop_gain3` p1 `0xC8[4:0]`; `vtop1` p1 `0x06[5:0]`, `vtop2` p1
  `0xC9[5:0]`, `vtop3` p1 `0xCA[5:0]`; `krf1..4` p1 `0xCB`, `0x07`, `0xCD`,
  `0xCE`; `if/rf_agc_min/max` p1 `0x08..0x0B` signed 8-bit;
  `if_agc_man` p1 `0x0C[6]` + 14-bit word p1 `0x0C[5:0]`/`0x0D`;
  `rf_agc_man` p1 `0x0E[6]` + 14-bit word p1 `0x0E[5:0]`/`0x0F`;
  `if_agc_val` p3 `0x59/0x5A`, `rf_agc_val` p3 `0x5B/0x5C` signed 14-bit;
  `aagc_lock` p3 `0x50[0]`; `polar_rf_agc` p0 `0x0E[1]`,
  `polar_if_agc` p0 `0x0E[0]`.

Linux `drivers/media/dvb-frontends/rtl2832.c` and the older pinkavaj/Realtek
init code expose registers that are **not** in the datasheet general tables:

| Register | Linux name | Power-on/read after fresh plug (after librtlsdr open) | Driver init values |
|---|---|---:|---|
| p1 `0x02[0]` | `DVBT_AGC_TARG_VAL_0` | raw byte `0x40` | Linux R820T init writes bit0 = 0; pinkavaj writes raw `0x40` |
| p1 `0x03[7:0]` | `DVBT_AGC_TARG_VAL_8_1` | raw byte `0x2d` | Linux R820T init `0x40`; pinkavaj `0x5a` (some tuners `0x80`) |
| p1 `0x11[0]` | `en_dagc` | `0x00` (librtlsdr writes 0) | datasheet default 1 |
| p1 `0x12[7:0]` | `DVBT_DAGC_TRG_VAL` | `0x39` | Linux R820T init `0x39`; pinkavaj `0x5a` |

The exact scale/meaning of `DVBT_DAGC_TRG_VAL` and `DVBT_AGC_TARG_VAL` is not
documented in the public datasheet and needs bench calibration. Note the
power-on values `p1 0x02=0x40` and `p1 0x03=0x2d`: if `p1 0x03` is bits 8:1 and
`p1 0x02[0]` is bit 0, they form `0x2d<<1 = 0x5a = 90`, matching the old
pinkavaj/Realtek `DVBT_AGC_TARG_VAL` value `0x5a`; Linux R820T init writes
`p1 0x03=0x40`, which would be 128 (`0x80`). This 9-bit packing is a hypothesis
only—writing `p1 0x03=0x40` while streaming previously wedged the USB stream and
needs a stopped-stream/offline test.

## DAGC observations

### `p0 0x19[5]` (current "D" checkbox / `rtlsdr_set_agc_mode()`)

Test: 94.7 MHz strong FM, SAGC off (`swAgc=0, agcMode=0`), fixed manual
MIX 8 and VGA pin word 276 (`rtlAgc` `if_agc_man_hi=1;lo=20`), DAGC bit
`p0 0x19[5]` off (`0x05`) vs on (`0x25`) across manual LNA 2..14. Values are
settled 500 ms-window RMS/peak in dBFS; clip in percent.

| LNA | DAGC off RMS / peak / clip | DAGC on RMS / peak / clip |
|---:|---|---|
| 2 | -33.5 / -24.0 / 0 | -15.6 / -6.0 / 0 |
| 6 | -23.1 / -13.4 / 0 | -11.7 / -2.3 / 0 |
| 8 | -18.2 / -8.8 / 0 | -11.7 / -2.2 / 0 |
| 10 | -13.4 / -4.2 / 0 | -11.7 / -2.3 / 0 |
| 12 | -10.6 / -1.2 / 0 | -11.7 / -2.0 / 0 |
| 14 | -6.7 / +0.1 / 0.06 | -11.7 / -3.7 / 0 |

With `p0 0x19[5]` on, output RMS was regulated to about **-11.7 dBFS** from
LNA 6 through 14; at LNA 2 the maximum gain was exhausted at -15.6 dBFS.
With the bit off, RMS followed the analog input across 26.8 dB. This is a
closed-loop digital AGC behavior, not a fixed +18 dB boost; the earlier
description of this bit as "fixed +18 dB after FIR" is therefore incomplete
and should not be repeated as fact.

### ADS-B check at 1090 MHz

Same `p0 0x19[5]` test at 1090 MHz (ADS-B pulses, no steady carrier), SAGC off,
MIX 14 fixed, VGA pin word -28 (`if_agc_man_hi=63;lo=228`), 2.4 MS/s:

| LNA | DAGC off RMS / peak / clip | DAGC on RMS / peak / clip | dagc_val (both) |
|---:|---|---|---:|
| 8 | -43.7 / -13.8 / 0 | -28.4 / -1.7 / 0 | 255 |
| 10 | -42.7 / -13.1 / 0 | -26.8 / -1.0 / 0 | 255 |
| 12 | -41.2 / -11.2 / 0 | -25.3 / +0.1 / 0.01 | 255 |
| 14 | -40.6 / -18.6 / 0 | -23.5 / +0.1 / 0.01 | 255 |
| 15 | -40.2 / -16.1 / 0 | -23.1 / +0.1 / 0 | 255 |

On pulsed ADS-B, DAGC on simply raised gain by roughly +15..17 dB until
`dagc_val` saturated at 255 and pulse peaks reached full scale/clipped slightly;
it did not hold RMS at -11.7 dBFS because the average pulse level stayed far below
the target even at maximum gain. This makes `p0 0x19[5]` unsuitable for ADS-B
without a peak-aware limit or a different target/loop configuration.

### `p1 0x11[0]` (`en_dagc`) and `p1 0x12` (`DVBT_DAGC_TRG_VAL`)

At the same 94.7 MHz setup (LNA 8 / MIX 8), sweeping `p1_11` (0/1) and `p1_12`
did not change output RMS or peak:

| p0 bit5 | p1_11 | p1_12 | dagc_val (avg) | RMS | Peak |
|---:|---:|---:|---:|---:|---:|
| 0 | 0 | 0 | 0 | -14.3 | -6.8 |
| 0 | 0 | 64 | 28 | -14.3 | -6.4 |
| 0 | 0 | 128 | 45 | -14.5 | -6.8 |
| 0 | 0 | 255 | 231 | -14.7 | -7.0 |
| 0 | 1 | 0 | 0 | -14.6 | -7.0 |
| 0 | 1 | 64 | 25 | -14.7 | -7.1 |
| 0 | 1 | 128 | 46 | -14.5 | -7.3 |
| 0 | 1 | 255 | 232 | -14.4 | -7.0 |
| 1 | 0 | 0 | 0 | -11.7 | -3.7 |
| 1 | 0 | 64 | 24 | -11.7 | -4.0 |
| 1 | 0 | 128 | 49 | -11.7 | -4.0 |
| 1 | 0 | 255 | 247 | -11.7 | -4.1 |
| 1 | 1 | 0 | 0 | -11.7 | -4.0 |
| 1 | 1 | 64 | 29 | -11.7 | -4.3 |
| 1 | 1 | 128 | 52 | -11.7 | -4.0 |
| 1 | 1 | 255 | 240 | -11.7 | -4.1 |

`p1_12` strongly and repeatably changes the `dagc_val` readback, but in this
SDR configuration it did not move the SDR sample RMS/peak. `en_dagc` p1 `0x11[0]`
likewise produced no observable change in either the readback or SDR output.
`dagc_val` also varied with input level when `p0 0x19[5]` was off (for example
LNA 2..14 gave 218..11), so its readback should not be assumed to be the gain
currently applied to SDR samples without further verification.

## AAGC observations

Test: 94.7 MHz FM, SAGC off, DAGC off, manual LNA 8 / MIX 8, VGA pin mode,
`if_agc_man` cleared (`rtlAgc` `if_agc_man=0`), `p1 0x04=0` (both loops
disabled as left by librtlsdr). Values after settling.

| Case | p1 `0x04` | RMS | Peak | Clip % | agcIfVal | agcRfVal | aagcLock |
|---|---:|---:|---:|---:|---:|---:|---:|
| loops off | 0x00 | -19.1 | -10.3 | 0 | 0 | 0 | 0 |
| IF loop | 0x80 | -2.0 | +0.1 | 39.55 | 0 | 0 | 0 |
| RF loop | 0x40 | -2.0 | +0.1 | 39.74 | 0 | 0 | 0 |
| both loops | 0xC0 | -2.0 | +0.1 | 39.75 | 0 | 0 | 0 |
| loops off again | 0x00 | -2.0 | +0.1 | 39.71 | 0 | 0 | 0 |

Enabling either or both AAGC loops with the current defaults railed the VGA
pin high and clipped heavily; clearing `en_if_agc`/`en_rf_agc` did not bring
the pin back down until the manual IF_AGC word or original SAGC was restored.
The AAGC readbacks reported 0 during this test. Do not enable these loops in
normal operation without a controlled setup and restore path.

### AAGC loop with manual pin override

At 1090 MHz, SAGC off, manual LNA 15 / MIX 14, original manual IF_AGC word
(`if_agc_man=1`, `p1_0c=0x7f`, `agcIfVal=-28`), setting `p1_04=0x80`
(en_if_agc) for 1.8 s left RMS/peak/readbacks unchanged (-39.4 -> -39.5 dBFS
window RMS, peak -7.9 -> -9.4, clip 0, `agcIfVal=-28`, `aagcLock=0`,
`p1_0c=0x7f`). The manual IF AGC pin override keeps the tuner on the manual
word while the loop is enabled, so the loop could not move the pin. With
`if_agc_man=1` the manual word is also what page 3 `0x59/0x5A` reports
(`if_agc_val` followed the manual value in the restore checks); an earlier
report of 0 was a stale AGC-status cache, not the loop. `aagc_lock` stayed 0.
Testing the loop with the manual pin override cleared is still needed, but
with the current target/default configuration it railed the pin (previous
section).

### AAGC loop with VGA code mode

At 94.7 MHz, SAGC off, DAGC off, manual LNA 8 / MIX 8, VGA in code mode
(`vgaMode=0`, `vgaCode=8`, so the VAGC pin is disconnected from the VGA), manual
IF AGC output cleared (`if_agc_man=0`, `p1 0x0c=0x05`), `p1 0x04=0`:

| Case | p1 `0x04` | RMS | Peak | Clip % | agcIfVal | agcRfVal | aagcLock |
|---|---:|---:|---:|---:|---:|---:|---:|
| off | 0x00 | -4.7 | +0.1 | 1.59 | 0 | 0 | 0 |
| IF loop | 0x80 | -4.5 | +0.1 | 2.20 | 0 | 0 | 0 |
| RF loop | 0x40 | -4.7 | +0.1 | 1.51 | 0 | 0 | 0 |
| both | 0xC0 | -4.7 | +0.1 | 1.57 | 0 | 0 | 0 |
| off again | 0x00 | -4.7 | +0.1 | 1.50 | 0 | 0 | 0 |

The manual VGA code 8 was already hot (clip ~1.5%). With VGA code mode the
AAGC pin cannot affect the tuner (expected). That earlier test read
`/device/report` without refreshing the AGC-status cache, so the zeros were
stale; see the correction below. Original settings were restored afterward.

### AAGC status readback correction and bounded-limit tests (2026-12-29, later)

Re-running at the same FM-band setup with a settings apply that also refreshes
the RTL2832U AGC readback cache showed that page 3 AAGC values **do** respond:

- `if_agc_man=0`, loops off: `agcIfVal = 0`, `agcRfVal = 0`.
- Enable `en_if_agc` only: `if_agc_val` (p3 `0x59/0x5A`) moved to **+8191**
  (still in VGA code mode, so the pin cannot move the tuner); RMS stayed near
  the same value.
- Enable `en_rf_agc` only: `rf_agc_val` (p3 `0x5B/0x5C`) moved to **+8191**
  as well; both loops at once gave +8191 for both.
- Disable the loops again: the readbacks stayed at their last value (8191)
  until manual IF_AGC or SAGC was restored. `aagc_lock` stayed 0 throughout.
- `if_agc_val` is the actual IF AGC output/word when not in manual mode (and
  follows the manual word when `if_agc_man=1`), not a separate internal
  detector readback.

Controlled-limits test (93.3 MHz FM, SAGC/DAGC off, manual LNA 6 / MIX 6,
VGA pin mode connected only after a safe manual IF_AGC word -2048 was loaded):

| Setup | if_agc_min / max | if_agc_val | RMS (dBFS) | Peak | Clip | Lock |
|---|---:|---:|---:|---:|---:|---:|
| manual IF_AGC word -2048 | -64 / 0 | -2048 | -45.5 | -36.1 | 0 | 0 |
| IF loop enabled | -64 / 0 | **+63** | -39.7 | -30.0 | 0 | 0 |
| IF loop, LNA 14 / MIX 12 | -64 / 0 | **+63** | -15.3 | -5.2 | 0 | 0 |
| IF loop, LNA 6 / MIX 6 | -64 / **64** | **+4159** | -16.8 | -7.4 | 0 | 0 |

These results show:
- `if_agc_max` bounds the 14-bit IF AGC output: max `0` gives +63, max `64`
  gives +4159 (= `64 * 64 + 63` with the low 6 bits all ones), so the upper
  limit scaling is `limit * 64 + 63` for non-negative limits.
- At these weak/medium levels the loop sits pinned at the configured upper
  limit even as LNA/MIX are raised from 6/6 to 14/12; it did not settle at an
  intermediate value, so the default AAGC dynamics/target need more work
  before they can be recommended as an automatic gain loop.
- With default limits (`if_agc_min=-128`, `if_agc_max=127`) the same loop
  drives the VAGC pin to +8191 (max VGA gain), which is why enabling it in VGA
  pin mode clips heavily. Bounding `if_agc_max` keeps the pin in a safe range
  while still letting us observe the loop.
- The undocumented `p1 0x02` / `p1 0x03` AGC target remains untested while
  live and is the likely missing knob for getting the loop to settle; it is
  still blocked for live writes.

### Stopped-device `p1 0x03` target experiment and Linux R820T loop values

With SDRangel closed and the dongle reopened offline through the custom
librtlsdr, `p1 0x03` was written from power-on `0x2d` to `0x00` (readback
`0x00`; p1 `0x02` stayed `0x40`); closing and reopening SDRangel kept
`p1 0x03 = 0x00`. Streaming worked normally, so this value is safe offline.
With the AAGC IF loop enabled and bounded to `if_agc_max=64`, the output still
pinned at +4159 even when LNA/MIX were raised until clipping reached ~4–25%
(99.9 MHz test) and also after using the Linux R820T AGC loop constants
(`loop_gain1=22`, `loop_gain2_lo=8`, `loop_gain2_hi=1`, `loop_gain3=24`,
`vtop1=53`, `vtop2=33`, `vtop3=33`, `krf1=0`, `krf2=64`, `krf3=16`,
`krf4=16`, `if/rf_agc_min=-64`, `if/rf_agc_max=64`). It held +4159 for 10 s at
RMS about −10 dBFS / peak 0 dBFS with no clip reduction, and `aagc_lock`
remained 0. Changing only `p1 0x03` to 0 is therefore not enough to make the
loop settle in this SDR configuration; `p1 0x03` was restored to `0x2d`
(`p1 0x02 = 0x40`) and the device was returned to the original SDRangel
settings. `p1 0x03 = 0x40` (Linux R820T init value) has still not been tested
because it previously wedged the USB link while streaming; if tested it must
be offline with a physical replug recovery path.

## Incident: dangerous writes to `p1 0x02` / `p1 0x03`

While sweeping the undocumented AGC target bytes on the live stream, writing
`p1_02=0` with `p1_03=0` and `p1_03=32` continued streaming, but `p1_03=64`
(and subsequent larger/255 values) stopped sample delivery. SDRangel then
reported USB sample-transfer timeouts; closing and even a Windows PnP
disable/enable or `libusb_reset_device` did not restore bulk streaming.
A physical unplug/replug (full power cycle) cleared it; `rtl_sdr -n 16384`
then streamed 32768 bytes and exited cleanly.

**Rule:** do not write `p1_02` or `p1_03` while streaming until their semantics
and safe write conditions are understood, and never leave the dongle without a
power-cycle recovery path. `p1_04` (documented AAGC enables) is safe to write
but can rail the VGA pin as above; restore manual IF_AGC/SAGC afterwards.
These registers remain reference-only after the register UI/raw-write path was
removed from the device plugin; any future hardware experiment must use a
separate offline bench tool with the same power-cycle recovery rule.

## Integration into the SDRangel GUI

- The register-map dialogs, raw register-override strings (`r820tRegs`/`rtl2832Regs`)
  and the continuous diagnostic readback were subsequently removed from the RTL-SDR
  device plugin to remove UI and CPU liability.
- The register reference tables are now under `doc/registers/` (`rtl2832u.json`,
  `r820t2.json`, `README.md`) and are browsed read-only by the optional
  **RTL-SDR Device Registers** feature plugin. The measured DAGC/AAGC notes above
  are preserved in those reference files and in this document.
- The Gain-row **D** checkbox tooltip still states the measured DAGC behavior instead
  of the old fixed +18 dB claim. The RTL-SDR Settings dialog retains only the live
  operational readbacks needed by its controls.
