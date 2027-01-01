<h1>RTLSDR input plugin</h1>

<h2>Introduction</h2>

This input sample source plugin gets its samples from a [RTLSDR device](http://www.rtl-sdr.com/).

Measured device findings, register/control facts, frequency-response data and raw records live in [CHARACTERISATION.md](CHARACTERISATION.md) and [doc/data/](doc/data/README.md).

<h2>Build</h2>

The plugin will be built only if the [RTLSDR host library](https://github.com/f4exb/librtlsdr) is installed in your system. If you build it from source and install it in a custom location say: `/opt/install/librtlsdr` you will have to add `-DRTLSDR_DIR=/opt/install/librtlsdr` to the cmake command line.

If you want to benefit from the direct sampling you will have to compile and install this library else the RTLSDR library is also provided by many Linux distributions. The SDRangel binary releases are compiled with the direct sampling option.

<h2>Interface</h2>

The top and bottom bars of the device window are described [here](../../../sdrgui/device/readme.md)

![RTLSDR input plugin GUI](../../../doc/img/RTLSDR_plugin.png)

<h3>1: Common stream parameters</h3>

![Remote source input stream GUI](../../../doc/img/RemoteInput_plugin_01.png)

<h4>1.1: Frequency</h4>

This is the center frequency of reception in kHz.

The read-only cell to its right shows the calculated programmed LO/IF tuning error in Hz (for example `+18.3 Hz`; `--` when unavailable). It comes from librtlsdr's `rtlsdr_get_center_freq_error()`: the frequency actually programmed into the R820T/R828D PLL (`nint`, `sdm`, `mix_div` with the corrected tuner reference) and the RTL2832U IF NCO minus the requested center, including the measured +1/4 SDM step offset when `sdm != 0`. It excludes crystal drift and ppm calibration residual, and is shown only for R820T/R828D tuners when not in direct sampling and when the loaded librtlsdr provides the export. A manual **Fix frequency** NCO override is reflected in this readout and is cleared automatically on retune/RFBW/decimation/sample-rate/PPM changes so it cannot leave a stale DDC offset (for example a 27 kHz error that changes with RFBW); **Reset NCO** clears it and rewrites the driver base IF NCO at the current RF bandwidth.

<h4>1.2: Start/Stop</h4>

The icon-only device start / stop button shows the state:

  - Blue play icon: the RTL-SDR is stopped and ready; press it to start acquisition.
  - Green stop icon: the RTL-SDR is running; press it to stop acquisition.
  - Red play icon: the RTL-SDR is not streaming (lost device, control-transfer failure, missing samples, or the device could not be opened). Hover the button for the instruction: press Run to retry; if it cannot open, unplug and replug the dongle, then press Run. There is no automatic retry; the button stays red until you act.
  - Gray play icon: the device is not started; press it to start acquisition.

  Stop releases the USB handle and powers the tuner down; Run opens, initialises and resets the USB endpoint buffers of a fresh handle, so it also recovers a dongle left in a wedged state. If a USB/control-transfer error ends streaming, or the health check sees no samples or persistent control errors, streaming stops and the engine enters the error state instead of retrying in the background. The Tuner readout and raw-register controls refresh on the next successful open.

<h4>1.4: Device or Baseband sample rate</h4>

In device sample rate input mode (7) this is the baseband I/Q sample rate in kS/s. This is the device sample rate (8) divided by the decimation factor (9).

In baseband sample rate input mode (7) this is the device I/Q sample rate in kS/s. This is the baseband sample rate (8) multiplied by the decimation factor (9)

<h3>2: Local Oscillator correction</h3>

This is the correction to be applied to the local oscillator in ppm.

<h3>3: Auto correction options</h3>

These buttons control the local DSP auto correction options:

  - **DC**: auto remove DC component
  - **IQ**: auto make I/Q balance. The DC correction must be enabled for this to be effective.

<h3>3a: Antenna bias tee</h3>

Activates or de-activates the antenna bias tee. Works with v3 dongles only it will be simply ignored by others. It actually activates or de-activates GPIO pin 0 that commands bias tee on v3 dongles.

<h3>4: Decimated bandpass center frequency position relative to the RTL-SDR center frequency</h3>

  - **Cen**: the decimation operation takes place around the RTL-SDR center frequency Fs
  - **Inf**: the decimation operation takes place around Fs - Fc.
  - **Sup**: the decimation operation takes place around Fs + Fc.

With SR as the sample rate before decimation Fc is calculated as:

  - if decimation n is 4 or lower:  Fc = SR/2^(log2(n)-1). The device center frequency is on the side of the baseband. You need a RF filter bandwidth at least twice the baseband.
  - if decimation n is 8 or higher: Fc = SR/n. The device center frequency is half the baseband away from the side of the baseband. You need a RF filter bandwidth at least 3 times the baseband.

<h3>5: Transverter mode open dialog</h3>

This button opens a dialog to set the transverter mode frequency translation options. The details about this dialog can be found [here](../../../sdrgui/gui/transverterdialog.md)

For a Nooelec Ham It Up Plus v2 upconverter, frequency-dependent Mode 1-4 calibration curves and import notes are available in [`calibration/README.md`](calibration/README.md). They are applied through the main spectrum calibration dialog; see also `CHARACTERISATION.md` section 22.

<h3>6: Toggle low/high sample rate range</h3>

When button is on the sample rate can vary from 230 kS/s to 300 kS/s
When button is off the sample rate can vary from 950 kS/s to 2400 kS/s

<h3>7: Device sample rate / Baseband sample rate input toggle</h3>

Use this toggle button to switch the sample rate input next (8) between device sample rate and baseband sample rate input. The button shows the current mode:

  - **SR**: device sample rate input mode. The baseband sample rate (1.4) is the device sample rate (8) divided by the decimation factor (9).
  - **BB**: baseband sample rate input mode. The device sample rate (1.4) is the baseband sample rate (8) multiplied by the decimation factor (9).

<h3>8: Sample rate</h3>

This is the device sample rate or baseband sample rate in samples per second (S/s). The control (7) is used to switch between the two input modes.

The limits are adjusted automatically. In baseband input mode the limits are driven by the decimation factor (9). You may need to increase this decimation factor to be able to reach lower values.

Use the wheels to adjust the sample rate. Left click on a digit sets the cursor position at this digit. Right click on a digit sets all digits on the right to zero. This effectively floors value at the digit position. Wheels are moved with the mousewheel while pointing at the wheel or by selecting the wheel with the left mouse click and using the keyboard arrows. Pressing shift simultaneously moves digit by 5 and pressing control moves it by 2.

<h3>9: Decimation factor</h3>

The I/Q stream from the RTLSDR ADC is downsampled by a power of two before being sent to the passband. Possible values are increasing powers of two: 1 (no decimation), 2, 4, 8, 16, 32, 64.

<h3>10: Direct sampling mode</h3>

Use this checkbox to activate the special RTLSDR direct sampling. This can be used to tune to HF frequencies.

<h3>11: Offset tuning</h3>

This controls the offset tuning. Some RF frontends like the obsolete E4000 implement this feature and it can seriously reduce the central DC peak without digital correction. This does not work for the R820T and R820T2 that are very popular on which it will produce no effect. However these RF frontends exhibit a central DC peak much smaller than on the E4000 and can be easily corrected digitally via control (3).

<h3>12: RF bandwidth</h3>

This controls the tuner filter bandwidth and can be varied from 350 kHz to 8 MHz. In practice depending on the value this appears to be larger and the filter center is slightly offset above the center frequency. This can still be very useful to eliminate or attenuate large signals outside the device to host I/Q stream passband.

<h3>13: RF gain</h3>

On R820T/R828D tuners the slider is a **linear-dB reference gain control**: position 0.00..99.60 dB covers the 0..99.6 dB reference span in 0.01 dB steps (slider integer range 0..9960). The total gain is split across LNA index 0..15, MIX index 0..14 and the VGA pin word 0..50 dB according to the selected **Gain distribution** plan (Wide view). The default **Auto** plan uses **equal percentage** for manual gain and all non-ADS-B SAGC profiles (each stage at the same percentage of its own maximum, with the VGA pin word linearized through the inverse reference spline to absorb the fine remainder), and **LNA > MIX > VGA** for the ADS-B clip-guard profile (weak-pulse sensitivity). Open the Gain distribution dropdown to select any other plan explicitly. Each compact stage row has the stage label, a 24x24 rotary knob (same `QDial` style and right-click value popup as the NFM demodulator controls), optional AGC checkbox (LNA/MIX) and readback: index, reference gain in dB and percent of that stage's maximum gain. The knobs replace the old horizontal stage sliders; use the main Gain slider (or WebAPI stage fields) for combined trim. The slider readout is the summed nominal reference gain of the live stages in dB. The R820T LNA/MIX tables are nominal single-point measurements, not calibrated per device or frequency: measured on our R820T at 1090 MHz, LNA index 8→9 changed the real signal level by about 1.1 dB while the reference table says 3.1 dB. Treat the dB readouts as a nominal reference, not exact RF gain. The WebAPI `gain` field keeps the stock 0..496 (0.0..49.6 dB, 0.1 dB) scale and maps it linearly to the 0.00..99.60 dB slider range; the GUI slider itself steps in 0.01 dB through the explicit LNA/MIX/VGA settings.

In register terms the slider sets the LNA and mixer gain indices (manual mode) and drives the RTL2832U IF_AGC_MAN 14-bit word with the R820T VAGC pin selected (R0C[4]=1). When SAGC is on, the main Gain slider is locked for RMS-target profiles and remains an override/reseed for profile 5; SAGC uses the same selected gain-distribution plan. Under **Auto**, non-ADS-B profiles use equal percentage (which keeps front-end headroom at lower total gains and lets peak/clip backoff reduce all stages together), while ADS-B keeps LNA-first, where the front end runs at maximum and fine AGC/clip-guard backoffs act in the continuous VGA pin word. When the hardware LNA AGC or MIX AGC checkbox is enabled, that stage is left to the tuner's hardware AGC and SAGC still drives only the stages it owns. The slider position is derived from the live LNA/MIX indices read back from the chip and the VGA word, so it reflects stages settled by an AGC as well as manual settings. SAGC also re-reads the chip LNA/MIX mode bits and manual indices periodically and immediately after any hardware-AGC mode switch, so stale low manual stages cannot persist when a hardware AGC hands a stage back.

<h3>14: DAGC and hardware AGC</h3>

The **DAGC** checkbox in the Gain row controls the RTL2832U digital AGC bit (page 0 0x19 bit 5 via `rtlsdr_set_agc_mode()`), a post-ADC digital gain stage. In the 2026-12-29 bench it behaved as a closed-loop digital AGC: on steady FM it regulated SDR output to about -11.7 dBFS across a wide input range rather than acting as a fixed +18 dB boost, while on pulsed ADS-B it boosted to maximum gain (`dagc_val=255`) and clipped pulse peaks (see `doc/AGC-DAGC-bench-notes.md`). The datasheet `en_dagc` (page 1 0x11[0]) and the Linux `DVBT_DAGC_TRG_VAL` (page 1 0x12) changed `dagc_val` readback but showed no SDR RMS/peak change in the initial 94.7 MHz setup; the undocumented `DVBT_AGC_TARG_VAL` registers (page 1 0x02/0x03) have not been safely tested yet and are blocked for live writes. The DAGC/AAGC bench observations are documented in `doc/AGC-DAGC-bench-notes.md`; the register reference data (including these notes) is available in the optional **RTL-SDR Device Registers** feature plugin. AAGC loop notes: with `if_agc_man=0`, enabling the IF/RF loops moves page 3 `if_agc_val`/`rf_agc_val` to +8191 at default limits (`aagc_lock` stayed 0); `if_agc_max` bounds the output (max 0 -> +63, max 64 -> +4159) and the loop stayed pinned at its upper limit on the tested weak/medium signals, so AAGC is still a bench/diagnostic loop rather than a recommended automatic gain control. It does not drive or alter the VGA input. The separate **LNA AGC** (R05[4]=0) and **MIX AGC** (R07[4]=1) checkboxes in Wide view control the tuner's two hardware AGC loops; they are independent of DAGC and SAGC. Their internal update rate is set by the R820T **AGC clock** (R16[2] plus R26[5:4], Wide view, write-only): 1 kHz, 250 Hz or 60 Hz (the librtlsdr default). The clock affects only the tuner's built-in LNA/MIX AGC loops, not SAGC or DAGC. When LNA AGC has been off for a time its internal loop state can decay; switching it on then starts at low gain and takes time to catch up, which can cause a temporary signal dropout. SAGC may compensate through the VGA pin if it is active; matching the manual LNA operating point or using a faster AGC clock can reduce the handover gap.

<h2>Wide view</h2>

A small **W** toggle at the end of the replay row shows or hides the Wide controls in the same window. Normal view shows the standard controls with DAGC in the Gain row; Wide adds, below the stock controls:

- Level readout of the device samples (peak, RMS in dBFS, clip percentage): live and 10 s worst-window values in the table; the report also exposes the 500 ms window values used by the AGC and gain probe.
- **RF filter bypass**: R26[7:6] RFMUX checkbox. It follows the original R820T driver band table when tuning: tracking filter in circuit below 310 MHz (RFMUX 00, polymux 02), bypassed at 310–587 MHz (RFMUX 01, polymux 01) and at 588 MHz and above (RFMUX 01, polymux 00). The switch is automatically set to that effective state so it is visible; toggling it overrides the current setting (checked = bypass, unchecked = filter in path) and writes only bit 6 so the driver's band/polymux and PLL clock bits are preserved. The plugin does not overwrite the driver's tracking-filter choice during a retune; the driver applies the table to the LO frequency and handles RTL-SDR Blog V4 HF bypass itself. At 1090 MHz the filter in circuit costs about 8 dB average and 17 dB on pulse peaks, so the band default bypass must stay on there.
- **SAGC** (software AGC) checkbox and readout: the loop measures sample RMS and clipping and maps its floating-point total gain in dB onto the selected **Gain distribution** plan (Auto: equal percentage for normal profiles, LNA-first for ADS-B). The **ADS-B clip guard** profile reacts only to block clipping or near-full-scale peaks (see SAGC profile). Stages whose hardware AGC checkbox is on are left to that AGC. The SAGC output is a **floating-point reference gain in dB**, not a 14-bit word: the loop keeps that float in dB, maps it onto the chosen plan, and writes the RTL2832U IF_AGC_MAN value (page 1 0x0C/0x0D) that drives the R820T VAGC pin. The output is always computed and shown in dB (two decimals); switching SAGC on seeds from the current exact stages (no gain jump), switching it off freezes the last applied LNA/MIX/VGA values as the manual setting. Selecting SAGC turns DAGC off first.
- **SW AGC target**: adjustable RMS target in dBFS (-60.0..0.0, default -10.0 dBFS) in 0.1 dB steps. The slider moves coarsely and the adjacent spin box accepts exact tenths (for example -11.7 dBFS to match the measured DAGC setpoint). The WebAPI `swAgcTarget` field remains whole dB and updates the tenths value to that whole dB.
- **SAGC profile**: loop-constants dropdown. FM broadcast, NFM, AM broadcast, Ham SSB, DAGC match, Peak (ADS-B) and Custom. Every profile is editable: the **Editor...** button opens the selected profile in a slider + editable numeric field editor with a **Sensor** switch (`RMS dBFS` / `Pk dBFS`), properly labelled loop controls, and a live open-loop **Bode plot** (magnitude/phase, crossover and phase margin). Saved edits are kept per profile in the device settings (`swAgcProfiles`), and **Reset to Defaults** clears that profile's override back to the factory constants; profiles can also be loaded/saved as text files. The legacy custom parameter string remains in `swAgcCustom` for WebAPI compatibility. Deadband is 0.05 dB (0.1 dB for AM) so tenths-of-a-dB target changes move the loop; changes are capped at 0.8 dB per 20 ms control step (clip backoff 0.7 dB), because the queued register write and asynchronous sample path lags by about 100-150 ms. The measured DAGC setpoint is about -11.7 dBFS, so set the target to -11.7 dBFS for closest match. **ADS-B clip guard** ignores the RMS target (pulse RMS is low even for strong aircraft) and regulates peak headroom: it starts at the current gain (no gain jump); when any sample in the 20 ms SAGC step clips or a step peak reaches -2.0 dBFS (clipped sample count aggregated over all blocks in the step, not just the last block) it immediately decreases the VGA word by a dB amount calculated to put the overloaded peak at the post-backoff point just below the edge (edge minus the profile 1.2 dB backoff, i.e. -3.2 dBFS), so the decrease is proportional to the overload rather than a fixed step. Stale samples still in flight from a previous gain write are counted, but the already-commanded decrease is subtracted from their measured excess so the same overload is not subtracted twice and the loop does not overshoot; a larger peak stacks an immediate extra decrease. After the ~3.16 s settle window the samples are treated as fresh and persistent clipping triggers another calculated decrease. Otherwise it creeps upward at 0.3 dB/s (0.006 dB per 20 ms step) as soon as the recent peak is below -3.3 dBFS, with profile-controlled peak release (default 1.05 dB/s: remembers pulsed ADS-B peaks across gaps so it does not creep between pulses, but releases promptly when the signal drops below target). Because the VGA step is continuous and no LNA/MIX stage crosses during backoff, the commanded backoff is not cancelled by an inaccurate front-end table. The **main Gain slider remains enabled while profile 5 is active** and acts as a controlled SAGC gain override/reseed: moving it jumps the SAGC gain to that ladder position, writes only stages not owned by a hardware AGC (so hardware AGC stages stay in control), resets the peak tracker and arms a full settle holdoff before the guard judges the new gain, and then lets the loop track from there. The WebAPI `gain` field uses the same path. Tested restart behavior: turning SAGC off/on alone, re-selecting the profile, or Stop/Start keeps/resets the gain (SAGC off/on keeps the current stages; Stop/Start starts low, word 0). Turning SAGC off, setting a manual VGA/gain value, and turning SAGC on again also works.
- **Gain distribution**: dropdown selecting how SAGC / manual total gain is split across LNA, MIX and VGA: Auto (ADS-B LNA-first; otherwise equal percentage), Equal percentage, Equal dB share, Equal step index, Front-end cap 75/50/25 %, and all six stage-priority orders: LNA > MIX > VGA (max sensitivity), LNA > VGA > MIX, MIX > LNA > VGA, MIX > VGA > LNA, VGA > LNA > MIX, VGA > MIX > LNA (max front-end headroom). The plan changes only the LNA/MIX/VGA split; total target gain, SAGC target and loop profile are unchanged. Hardware AGC stages still override any stage they own. WebAPI key: `gainDistribution` (0..12). With SAGC on the main Gain slider is locked for RMS-target profiles and remains an override/reseed for ADS-B clip guard. Keep the VGA word in its sloped range (off the -8192/+8191 plateaus) for RMS-target profiles; a pegged VGA word is not a damage condition. Full stage/rail explanation is in [CHARACTERISATION.md §12](CHARACTERISATION.md#12-gain-distribution-advice-main-gain-slider-vga-and-sagc).
- **R82xx/RTL2832U fields**: compact one-line LNA/MIX/VGA rows with rotary knobs (replacing the old horizontal stage sliders), LNA/MIX AGC checkboxes and readbacks, actual IF filter bandwidth (decoded from R0A/R0B after the driver quantises the RF bandwidth request), IF FIR profile (RTL2832U 32-tap page 1 0x1C..0x2F: Default DAB/FM, Wide flat 2.4 MS/s or Custom, with the sum of the 16 half-taps read back from the chip: 2119 default, 2048 wide flat). The **Editor...** button opens the IF FIR editor: edit the 16 signed half-taps within the chip limits (outer taps 0..7: -128..127, inner taps 8..15: -2048..2047), see the live magnitude response in dB re 4096 with -3 dB/-40 dB cutoff readouts, design a normalized 32-tap windowed-sinc low-pass (Blackman/Hamming/Hann/Rectangular) or normalize the current taps to DC sum 2048, load/save a 16-value CSV/text file, read the current chip taps, and write the result as the persisted Custom profile. The chip mirrors the 16 half-taps into 32 taps at 28.8 MHz. LNA/MIX detector thresholds, the internal AGC clock selector (R26[5:4] with R16[2]: 1 kHz, 250 Hz or 60 Hz, write-only), and a Total gain row that sums the live LNA + MIX + active VGA stage gains in dB from the nominal reference tables (pin-word curve in VGA pin mode, code table in VGA code mode; prefixed with `~` when the live R03 readback is unavailable). Actual RF gain can differ from this total by several dB. The LNA/MIX/VGA rows show index, reference dB and percentage of each stage's control range. Each control writes only its own register bits, verifies the write by readback (rolling back to the previous value on failure) and shows the value read back from the chip. Detector thresholds are kept within 4 bits and ordered high > low so the chip AGC loops have hysteresis.

The window width is resizable so the sliders get room; height fits the visible controls and does not change while dragging the width.

## R820T AGC controls: what they do, test results and defaults

The R820T has two built-in hardware AGC loops. The LNA loop uses power detector 1 (wideband) with power detector 2 (narrowband) as a take-off adjustment; the mixer loop uses power detector 3 (narrowband/mixer). Each detector compares the signal level with two thresholds: when the detector voltage rises above Vth_H the loop steps that stage's gain down, when it falls below Vth_L it steps up, and between them the gain is held (hysteresis; keep Vth_H > Vth_L). Lower thresholds therefore make the loop back off at weaker signals. Thresholds only act while that stage is in Auto, PDET1 is on and the AGC clock is enabled.

**PDET2 enable — the register truth.** The R820T2 register description (Rafael Micro, Table 1-2 p.5 and Table 1-3 p.6/p.11) defines only two power-detector enable bits, both in R06: bit 7 `PWD_PDET1` (0 = on, 1 = off) and bit 6 `PWD_PDET3` (0 = off, 1 = on). There is **no `PWD_PDET2` enable bit**: R06 bit 3 is fixed 0, bit 4 fixed 1, bit 5 is `FILT_3DB`, and R29 (0x1D) only has fixed bits 7:6, `PDET1_GAIN` (5:3) and `PDET2_GAIN` (2:0). Bench test on this R820T2 (94.7 MHz, both stages Auto, 12-read histograms): with PDET1 enabled, sweeping PDET2_GAIN 0..7 shifted the LNA AGC operating point only slightly and non-monotonically (e.g. LNA_VTH 4/3: p2=0 settled 8-10, p2=4 8-11, p2=7 8-10) and changed the R01 ADC readout. With PDET1 disabled (R06[7]=1) the LNA railed to 15 for every PDET2_GAIN 0..7 and every LNA_VTH tried (15/0, 4/3, 1/0), with PDET3 on or off; PDET2 cannot drive the LNA loop by itself, so the PDET1 enable R06[7] is the gate for PDET2's gain effect. No other tested bit produced a separate PDET2 enable or a clean gate: R1D[7:6] (dectbw in the R820T descriptions) only changed the narrowband detector bandwidth/response; R06[3]=1 (CABLE2_IN on R828D, fixed 0 on R820T2) raised the LNA index to 11-13 and stopped the PDET2 effect; R06[4]=0, R1C[2] pdect_mode=0, R1C[3] discharge=1, R1E[7] sw_pdect=1, R25[4] SW_AGC=1 and R12[7] SW_ADC=1 did not gate PDET2. The name `PWD_PDET2` on the internet comes from FlightAware's `libpg2sdr` for the R860T-based Pro Stick Gen 2: `REG_BIT(6, PWD_PDET2, 6)` is the same physical bit R06[6] that Rafael's R820T2 and R860 datasheets call `PWD_PDET3` and the old R820T community list calls `pwd_pdect_mix`. On R820T2 R06[6] is 1 = on (FlightAware's init writes 0, which would turn that detector off on R820T2). This bit is already exposed below as **PDET3 enable (narrowband/mixer)**.

The **RTL-SDR Settings** dialog groups the R820T controls by loop:

- **LNA AGC: PDET1 wideband / PDET2 narrowband**: LNA thresholds (R0D[7:4] hi, R0D[3:0] lo), PDET1 enable (R06[7], 0 = on; gates the LNA loop and PDET2's gain effect), PDET1 take-off/backoff (R1D[5:3], raw 0..7; lower raw value = earlier/stronger LNA backoff — the GUI slider is normalized as **PDET1 backoff**, higher/right = earlier backoff, but its numeric readout still shows the actual raw `PDET1_GAIN` value; slider position = `7 - raw`), PDET2 enable (none: gated via PDET1, no separate bit in R820T2), PDET2 take-off trim (R1D[2:0], raw 0..7; shown as **PDET2 trim (raw)** because its effect is non-monotonic).
- **Mixer AGC: PDET3 / narrowband detector (R06[6])**: MIX thresholds (R0E[7:4] hi, R0E[3:0] lo), PDET3 enable (R06[6], 1 = on; called PWD_PDET2 in FlightAware's R860T code), PDET3 take-off/backoff (R1C[7:4], raw 0..15; higher = earlier/stronger mixer backoff, shown as **PDET3 backoff**).
- **Shared AGC clock and filter**: AGC clock (R16[2] + R26[5:4]: 1 kHz / 250 Hz / 60 Hz), AGC clock enable (R0F[1], 0 = on; always on because turning it off makes PLL lock fail intermittently on retune), PDET clock (R1E[5:0], 0..63: bits [4:0] PDET_CLK timing / LNA discharge current, bit 5 att13_ext filter-extension start point at LNA max-1; default 46 = 0x2E), Filter ext (R1E[6]: channel filter extension under weak signal), RF filter bypass (R26[6]).
- **Readback**: the live bits are decoded rather than shown as hex: `PDET1 on - PDET3 off - AGC clock running` (from R06/R0F), and the LNA and mixer step indices and dB the hardware AGC selected (from R03; low nibble = LNA step index, high nibble = mixer step index; dB from the measured step tables by `rtlsdr_r82xx_decode_gain`). A stage in manual mode shows `manual`; R03 is only meaningful while that stage is in hardware Auto (manual stages can leave R03 reading 0xFF).
- **Register reference**: the former R820T2/RTL2832U register-map dialogs, raw register-override strings and continuous diagnostic polling were removed from the device plugin. The register tables now live as reference data in `doc/registers/` (`rtl2832u.json`, `r820t2.json`, `README.md`) and are browsed read-only by the optional **RTL-SDR Device Registers** feature plugin. The device plugin keeps only the live operational readback needed by its controls (for example R03 AGC gain and the live stage/threshold bits).

Bench test results on this R820T (94.7 MHz strong FM station, direct raw-register test through librtlsdr plus SDRangel; R03 low nibble = LNA gain index, high nibble = mixer gain index, R01[7] = fixed 1, R01[6] = fixed 0, R01[5:0] = ADC3 reading):

- **R03 nibble mapping confirmed**: with LNA auto only, sweeping LNA_VTH moved the low nibble 10 → 9 → 7 → 5 while the high nibble stayed 15. With both stages auto, sweeping MIX_VTH moved the high nibble. Low = LNA, high = mixer.
- **MIX AGC works** when both stages are in Auto, PDET3 enable is ON (R06[6]=1), **PDET3 gain is high enough to engage the detector**, R30[7] sw_pdect=0 (default) and R12[7] SW_ADC=0 (default). On 94.7 MHz: MIX_VTH hi 7 / lo 5 → mixer 15 (pegged); hi 3 / lo 2 → mixer 11; hi 1 / lo 0 → mixer 9. With PDET3 off (librtlsdr default) the mixer stays 15 whatever MIX_VTH does. With the default MIX thresholds (7/5, ~1.04/0.84 V) the mixer detector never crosses its high threshold at typical signals, which is why the mixer looked pegged.
- **PDET3_GAIN is the "Power detector 3 TOP (take-off point) control"** (Rafael R820T2 register description; R860 calls the same R28[7:4] field PDET2_TOP, "Mixer Power detector TOP control"): 0 = highest, 15 = lowest. Take-off/pick-off means a detector tap on the signal path (R860 notes PDET1 after LNA/before mixer and PDET3 after mixer); the field selects that tap/take-off point — it is not an amplifier gain, not a threshold, and not a hysteresis/latch control. The librtlsdr default 2 is a conservative value intended to suit a wide variety of antenna conditions, so at typical FM levels and MIX_VTH 3/2 enabling PDET3 alone often does nothing until the take-off is lowered (raise the field to 8-15) and/or MIX_VTH is lowered. Observed benchmark, not a datasheet guarantee: 94.7 MHz both Auto, LNA index ~9, MIX_VTH 3/2 — values 0-10 kept the mixer at 15; 12-15 gave mixer 11. Earlier with the LNA at 15 (stronger level into the mixer) value 2 was already enough for mixer 11 at MIX_VTH 3/2. TV tuners normally calibrate these detector take-off/threshold settings per condition rather than trusting one default.
- **LNA AGC works**: lowering LNA_VTH steps the LNA index down smoothly (both auto, 94.7 MHz: hi 6 / lo 3 → LNA 15; hi 4 / lo 3 → 10; hi 3 / lo 2 → 9; hi 2 / lo 1 → 7; hi 1 / lo 0 → 4).
- **PDET1 enable**: off removes the wideband LNA detector, so the LNA rails to 15 (and the mixer then settles around 10-11 at typical thresholds). Default on. Bench: with PDET1 off, PDET2_GAIN 0..7 and LNA_VTH 15/0, 4/3, 1/0 never moved the LNA off 15, so PDET1's enable is also what gates PDET2's effect.
- **PDET1/PDET2 gain and PDET clock**: affect the LNA AGC operating point and the R01 ADC reading, but not monotonically. Lowering PDET1 gain unpegs the LNA AGC on strong signals: on 94.7 MHz with LNA_VTH 6/3 and PDET2 gain 2, PDET1 gain 1 settles the LNA around index 9-12 instead of railing at 15. Defaults remain librtlsdr's 3/5/46; treat PDET1 gain as the unpeg control and PDET2 gain as a small take-off trim.
- **PDET3 gain (TOP/take-off control)**: manufacturer field PDET3_GAIN[3:0], "Power detector 3 TOP (take-off point) control", 0 highest .. 15 lowest. It is a detector pick-off control, not an amplifier gain and not a hysteresis control. Default 2 is usually not enough to move the mixer at MIX_VTH 3/2; raise it to 8-15 and/or lower MIX_VTH. See the take-off result above.
- **AGC clock enable**: turning it off freezes R03 across threshold changes but also breaks PLL lock on retune on this hardware (R0F[1]=1), so it is kept on and the control is disabled.
- **Undocumented bits that break mixer AGC**: R30[7] sw_pdect=1 pins the mixer index at 0 regardless of MIX_VTH; R12[7] SW_ADC=1 switches off the detector-3 ADC (R01 reads 0x80, ADC field 0) and the mixer stays 15. Both default to 0; leave them there.
- **Non-blockers**: VGA pin mode (R0C[4]=1), R25[4] SW_AGC, and RF filter bypass (R26[6]=1) did not stop the mixer AGC from moving in the raw test.
- **AGC clock rate**: 60 Hz vs 1 kHz made no repeatable steady-state difference in R03; default 60 Hz.
- PDET3_GAIN is the detector take-off (pick-off) control, not an amplifier/loop gain control; a lower mixer index held after a change is the loop sitting inside its threshold window, not hysteresis or a latch. Treat the detector take-off and thresholds as settings to calibrate per condition, not fixed defaults.

**Diagnostics and bench notes (2026-12-27).** With 94.7 MHz FM, SAGC/DAGC off and manual LNA/MIX/VGA: R01[7] stayed `1`, R01[6] stayed `0`; the R01 ADC3 reading covered 0..63, went to 0 at empty 60/108/145 MHz, rose with VGA code 0→12 (mean 0.3→56.8 at LNA8/MIX8), and saturated near 63 when clipping. **RFBW dependence (2026-12-29):** on a quiet band/channel (observed at 400 MHz) ADC3[5:0] quiets down as RFBW is lowered; the tuner IF filter passes less noise bandwidth into the detector, so ADC3 falls with narrower RFBW. On a strong carrier ADC3 mainly reflects that signal. Compare readings at the same RFBW; with hardware AGC active the loop may raise gain and partly offset the drop. With SAGC active the same applies: the **ADS-B clip-guard** profile (5) is peak-driven, ignores `swAgcTarget`, and creeps upward at about 0.3 dB/s when peak is below -3.3 dBFS, so allow settling (or use manual gain / the FM broadcast RMS profile) when comparing ADC3 at different RFBW values. The ADC still varied strongly with LNA/MIX/VGA level with PDET1 and PDET3 disabled (`R06=0xB0`), and PDET1 gain 0..7, PDET2 gain 0..7, PDET3 gain 0..15 and threshold sweeps showed no monotonic relation; the field is defined as the detector-3 ADC, and the bench shows it responds to the signal/IF path. R03 read 0xFF with LNA/MIX manual and only tracked live indices in hardware Auto. R02 across 60/94.7/108/145 MHz read 0xCE/0xF4/0xFD/0xDB: bit 7 stayed 1, bit 6 (VCO_LOCK) stayed 1, and VCO_INDICATOR[5:0] varied. Isolated mixer AGC test at 94.7 MHz with LNA manual 15 and MIX Auto: default PDET3 gain 2 / MIX_VTH 7/5 stayed pegged at MIX 15; PDET3 gain 14–15 with MIX_VTH 6/4 or 5/3 settled MIX to 10–12 with clip 0. The analogous LNA recipe with PDET1 gain 5–6 and LNA_VTH 5/2 or 4/1 left LNA pegged at 15; PDET1 gain 2 with 3/2 settled LNA at 11. These recipes are signal/settings-dependent, not universal.
- **Open question (not settled):** it was observed that lowering the PDET1 TOP/take-off control makes the hardware LNA AGC settle at an index that looks like the SAGC equal-percentage LNA share for the current target. What the code shows: when LNA is in hardware Auto (R05[4]=0), swAgcApplyStages does not write R05[3:0]; SAGC only writes the VGA word and reads the live R03 LNA index into its intended-total bookkeeping. One test at 105.1 MHz (LNA+MIX Auto, SAGC on) changed swAgcTarget from -12 to -30 dBFS and back: RMS moved -11.8 -> -30.0 -> -12.3 dBFS while R03 stayed 0xFA (LNA 10, MIX 15), so changing the SAGC target did not move the LNA index in that case. That does not explain the PDET1-TOP correlation; whether it is coincidence (both loops reacting to the same input, VGA absorbing the remainder) or an unmodelled indirect coupling is **unknown**. A systematic sweep of PDET1 TOP at several SAGC targets, low-gain settings, profiles and frequencies would be needed.

To use hardware mixer AGC: enable PDET3, keep LNA and MIX in Auto, **raise the PDET3 take-off control** (the default 2 is usually not enough; start at 8-12 and go up to 15 if needed) and lower MIX_VTH until the mixer is where you want it (start around hi 3 / lo 2, or hi 1 / lo 0 for strong signals). Software AGC (SAGC) remains the stable, repeatable AGC path and is the recommended default; hardware LNA/MIX AGC is optional.

### Working LNA + MIX hardware AGC setup (quick procedure)

Tested on 105.1 MHz FM with SAGC on (agcMode 5):

1. **Stay on the station.** Do not tune away to check the AGC; an off-station or empty frequency gives the detectors no proper signal and pegs the loops at maximum gain. Keep the centre frequency fixed while changing only the AGC controls.
2. Open **RTL-SDR Settings → Wide view** and set:
   - **LNA AGC: ON** (LNA auto, R05[4]=0)
   - **MIX AGC: ON** (MIX auto, R07[4]=1)
   - **PDET1 enable: ON**, **PDET1 gain: 4**
   - **PDET2 gain: 3**
   - **PDET3 enable: ON**, **PDET3 gain: 15**
   - **PDET clock: 46**
   - **LNA Vth hi/lo: 3 / 2**
   - **MIX Vth hi/lo: 2 / 1** (use 1 / 0 if the mixer still sits at 15)
   - **AGC clock: 60 Hz** (clock enable is fixed on)
3. Read the **LNA** and **MIX** readbacks (report fields `agcLnaIndex`/`agcLnaTenthsDb` and `agcMixIndex`/`agcMixTenthsDb`). They decode R03: low nibble = LNA index, high nibble = mixer index. Ignore the R05/R07 low nibbles while a stage is in Auto; those are stale manual values.
4. At 105.1 MHz with the settings above both loops were live, e.g. R03 `0xCB` (LNA index 11 = 26.3 dB, MIX index 12 = 15.2 dB) and R03 `0x7D` (LNA 13 = 28.7 dB, MIX 7 = 8.8 dB) as the signal drifted. Changing **MIX Vth 1/0 → 2/1** moved MIX index 7 → 9 (8.8 → 11.5 dB) while LNA stayed 13; changing **LNA Vth 1/0 → 3/2** moved LNA index 10 → 13 (24.9 → 28.7 dB).
5. If a loop looks stuck at index 15 (maximum gain): lower that stage's Vth first (LNA to 3/2 or 2/1, MIX to 1/0); for LNA also lower PDET1 gain (2–4) to unpeg it, and for MIX keep PDET3 gain at 12–15. Checking MIX AGC alone (LNA manual) needs enough LNA gain at the mixer; with SAGC on and LNA manual, SAGC chooses the LNA index and the mixer may peg at 15 — enabling LNA auto too (both auto) or raising LNA drive makes the mixer loop move.

### Hardware AGC enable bits, SAGC interaction and isolated test results (2026-12-25)

**Enable bit polarity (manufacturer, verified by register readback).** The two mode bits have opposite polarity:
- R05[4] `LNA_GAIN_MODE`: **0 = auto (hardware LNA AGC)**, 1 = manual. The "LNA AGC" checkbox is checked when the bit is 0.
- R07[4] `MIXGAIN_MODE`: 0 = manual, **1 = auto (hardware mixer AGC)**. The "MIX AGC" checkbox is checked when the bit is 1.
- R03 low nibble = LNA step index, high nibble = mixer step index (confirmed by LNA_VTH and MIX_VTH sweeps). In hardware Auto the live index is the R03 nibble; the manual R05/R07 low nibble is stale and not the index the chip is using.
- UI, WebAPI, thread writes and SAGC ownership checks all use this polarity. Direct SAGC-off tests showed no inversion: enabling LNA AGC changed only R05[4] and R03 low nibble; enabling MIX AGC changed only R07[4] and R03 high nibble.

**With SAGC off, each hardware AGC changes only its own stage** (94.7 MHz FM, SAGC off, VGA pin word fixed at -2146 = 11.49 dB, manual start LNA 8 = 19.2 dB, MIX 8 = 10.5 dB, R05=0x98, R07=0x68):
- LNA AGC on only, PDET1 gain 1 / PDET2 gain 2, LNA_VTH hi 6 / lo 3: R05=0x88 (bit4=0 auto), R07=0x68 (manual 8), R03 low nibble **8 → 13** (LNA 19.2 → 28.7 dB); MIX stayed manual 8; VGA stayed -2146. Lowering LNA_VTH to hi 1 / lo 0 stepped LNA **13 → 11** while MIX and VGA stayed fixed.
- MIX AGC on only with LNA manual 15 (set high so the mixer sees enough level), MIX_VTH hi 3 / lo 2, PDET3 gain 15: R05=0x9F (manual 15), R07=0x78 (bit4=1 auto), R03 high nibble **8 → 11** (MIX manual 10.5 dB → auto 13.9 dB); LNA stayed manual 15; VGA stayed -2146. At 1090 MHz ADS-B with SAGC off: LNA AGC on moved LNA 8 → 15; MIX AGC on moved MIX manual 14 → auto index 15 (15.3 dB), LNA unchanged.

**Real signal-chain interdependence (not crossed enables).** At 94.7 MHz, MIX AGC with LNA manual 8 (weaker signal into the mixer) stayed pegged at mixer 15 even with MIX_VTH 3/2 and PDET3 gain 15; raising manual LNA to 15 increased the level at the mixer detector and the MIX AGC then stepped to index 11. In a both-Auto state, changing LNA detector settings moved the LNA index (5 → 15) and consequently changed the signal into the mixer, which moved the mixer index (15 → 7). Both loops read the same RF chain, so one stage's gain changes the detector drive of the other; the enables themselves do not cross.

**With SAGC on, hardware-owned stages are fixed and the selected gain-distribution plan is applied to the remaining owned stages** (fixed 2026-12-25): when hardware AGC owns LNA and/or MIX, those stages keep their live R03 gain; SAGC subtracts that from its target and allocates the remainder across the stages it still owns using the selected Gain distribution plan, with each owned stage's full range as its cap and VGA taking the remainder. `rtlSdrGainStepForDbLocked()` handles that allocation. Examples:
- **LNA > MIX > VGA (max sensitivity / ADS-B Auto LNA-first):** with MIX hardware-owned, LNA is filled to max first and VGA absorbs the rest, so LNA does not jump when MIX AGC is switched on; with LNA hardware-owned, MIX is filled next and VGA absorbs the rest.
- **Equal percentage:** with LNA hardware-owned, MIX and VGA split the remainder at the same percentage of their own caps; with MIX hardware-owned, LNA and VGA do the same. (The earlier build hardcoded this equal-percentage split even when a different plan was selected — that was the profile-switch bug, now fixed: the selected plan is honoured in all cases.)
- The register modes confirm only the enabled stage is in Auto; the other stage's manual index is written by SAGC according to the selected plan.
- The ADS-B clip guard also changes Output gain on live traffic on its own: it backed off 67.00 -> 58.83 -> 50.83 dB during an 8 s wait and then climbed 50.83 -> 63.53 dB with no setting change. For any AGC-enable A/B test, turn SAGC off first; otherwise clip-guard drift contaminates the result.
- At 1090 MHz ADS-B with no strong signal, hardware LNA/MIX AGC sit at maximum index (15) under ordinary thresholds; start manual gains below max (e.g. 8) and/or adjust PDET/take-off and thresholds to see them move. FM broadcast (e.g. 94.7 MHz) gives a stronger signal for experiments (with LNA manual 8 and MIX_VTH 3/2 / PDET3 15 needed to get mixer action below max).

**Mixer gain readback fix:** `s_mixPercent()` used to clamp mixer index 15 to `kRtlSdrGainMaxMixIndex` (14) before computing the percentage, so manual index 14 (16.1 dB) and hardware AGC index 15 (15.3 dB) both displayed **100%**, hiding the change. Index 15 is the top register code but the measured step table puts it 0.8 dB *below* index 14 (16.1 dB); manual gain plans cap at 14 while the hardware AGC can select 15. The readback now allows index 15, showing 15.3 dB = **95%**, and the MIX knob follows the live R03 index while MIX is in Auto instead of the stale manual R07 low nibble.

**Guidance:** treat SAGC as the normal gain loop; the hardware AGC checkboxes are advanced experiment controls. With SAGC on, the stage ownership change is handled by fixing the hardware-owned stage's live gain and applying the selected Gain distribution plan to the stages SAGC still owns; pick the plan that matches the split you expect (for example, max-sensitivity LNA-first keeps LNA filled before VGA, while Equal percentage shares the remainder equally by percentage). For clean hardware-AGC evaluation: SAGC off, one stage Auto at a time, non-max manual start index, fixed VGA word, and monitor R05/R07 mode bits + R03 indices.

librtlsdr init defaults:

| Setting | Default |
|---|---|
| LNA thresholds | hi 6 / lo 3 |
| MIX thresholds | hi 7 / lo 5 |
| LNA/MIX gain mode | manual (stock) / Auto for hardware AGC |
| PDET1 enable | on |
| PDET2 enable | none (no separate bit; gated by PDET1 enable) |
| PDET3 enable | off |
| PDET3 gain | 2 |
| PDET1 gain | 3 |
| PDET2 gain | 5 |
| PDET clock | 46 |
| Filter ext | on |
| AGC clock | 60 Hz, enabled |

<h2>Build dependency</h2>

For manual experiments the RTL2832U IF NCO bytes can be written through the existing `rtlAgc` settings string as `p1_19`, `p1_1a` and `p1_1b` (page 1 registers 0x19[5:0], 0x1A and 0x1B). They are applied only when that setting is written; nothing calculates or applies frequency-error compensation automatically. The **RTL-SDR Settings** dialog's **Frequency** group (below Filters / IF) shows the live tuning error and programmed IF NCO word, with a one-shot **Fix frequency** button and a **Reset NCO** button that restores the driver's base IF NCO; neither runs automatically. A carried-over manual NCO word is cleared automatically whenever centre frequency, RFBW, decimation, sample rate, PPM correction or transverter/no-mod mode changes, and the driver base IF NCO is rewritten (with a retune); this prevents a stale absolute NCO word from becoming a 27 kHz-style tuning error that changes with RFBW after the R820T IF centre (`int_freq`) moves, until Reset NCO is pressed.

The register controls and SAGC use raw R820T/R828D and RTL2832U register access exported by librtlsdr: `rtlsdr_r82xx_read_block`, `rtlsdr_r82xx_write_reg_forced`, `rtlsdr_r82xx_write_reg` (masked writes for R16/R25/R26 and the field helpers), `rtlsdr_r82xx_decode_gain` (live AGC gain readback from R03: R3[3:0] LNA step index, R3[7:4] mixer step index, tenths of dB from the measured step tables; the report fields `agcLnaIndex`, `agcMixIndex`, `agcLnaTenthsDb`, `agcMixTenthsDb`), `rtlsdr_rtl2832_read_reg` and `rtlsdr_rtl2832_write_reg`, plus `rtlsdr_get_center_freq_error` for the frequency-error cell (also resolved at runtime, so older libraries simply show `--`). The R820T2 register description documents power-detector enable bits only for PDET1 (R06[7]) and PDET3 (R06[6]); power detector 2 has no enable bit and only its take-off gain PDET2_GAIN (R1D[2:0]). See [R820T AGC controls](#r820t-agc-controls-what-they-do-test-results-and-defaults) below for what each control does, the bench results and the recommended defaults. These symbols are resolved at runtime, so the plugin still builds and runs against a stock librtlsdr. With stock librtlsdr the stock Gain slider and legacy AGC controls fall back to the standard `rtlsdr_set_tuner_gain` / `rtlsdr_set_tuner_gain_mode` API; the added register controls and SAGC are disabled in Wide view with a notice that raw register access is unavailable. Full functionality needs a librtlsdr that provides the exports (rtlsdrblog/rtl-sdr-blog PR #93). Raw register access is also only used for the R820T/R828D tuners; other tuner types continue to use the stock tuner gain API even when the exports are present.
