<h1>RTLSDR input plugin</h1>

<h2>Introduction</h2>

This input sample source plugin gets its samples from a [RTLSDR device](http://www.rtl-sdr.com/).

Measured device findings, register/control facts, VGA calibration data, frequency-response data and raw records live in [CHARACTERISATION.md](CHARACTERISATION.md) and [doc/data/](doc/data/README.md).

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

<h4>1.2: Start/Stop</h4>

Device start / stop button.

  - Blue triangle icon: device is ready and can be started
  - Green square icon: device is running and can be stopped
  - Magenta (or pink) square icon: an error occurred. In the case the device was accidentally disconnected you may click on the icon, plug back in and start again.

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

On R820T/R828D tuners the slider is a **percentage of each stage's control range**, not an equal-dB figure. Position 0..100% maps in parallel to LNA index 0..15, MIX index 0..14 and the VGA pin word -8192..+8191, each linearly with its own range. At 50% all three stages sit half-way through their ranges; at 100% all three are at their maximum control value. The slider readout is the summed calibrated gain of the live stages in dB, not a percentage. The WebAPI `gain` field keeps the stock 0..496 (0.0..49.6 dB) scale and maps it linearly to 0..100%.

In register terms the slider sets the LNA and mixer gain indices (manual mode) and drives the RTL2832U IF_AGC_MAN 14-bit word with the R820T VAGC pin selected (R0C[4]=1). The separate LNA and MIX sliders remain independent manual controls. When SAGC is on, the main Gain slider is locked because SAGC owns the shared percentage. When SAGC is on and the hardware LNA AGC or MIX AGC checkbox is enabled, SAGC leaves that stage to the tuner's hardware AGC and moves only the stages that remain in manual mode. The slider position is derived from the live LNA/MIX indices read back from the chip and the VGA word, so it reflects stages settled by an AGC as well as manual settings.

<h3>14: DAGC and hardware AGC</h3>

The **DAGC** checkbox in the Gain row controls the RTL2832U digital AGC (page 0 0x19 bit 5 via `rtlsdr_set_agc_mode()`), a post-ADC digital gain stage with up to +18 dB boost. It does not drive or alter the VGA input. The separate **LNA AGC** (R05[4]=0) and **MIX AGC** (R07[4]=1) checkboxes in Wide view control the tuner's two hardware AGC loops; they are independent of DAGC and SAGC.

<h2>Wide view</h2>

A small **W** toggle at the end of the replay row shows or hides the Wide controls in the same window. Normal view shows the standard controls with DAGC in the Gain row; Wide adds, below the stock controls:

- Level readout of the device samples (peak, RMS in dBFS, clip percentage): live and 10 s worst-window values in the table; the report also exposes the 500 ms window values used by the AGC and gain probe.
- **RF filter bypass**: R26[7:6] RFMUX checkbox. It follows the original R820T driver band table when tuning: tracking filter in circuit below 310 MHz (RFMUX 00, polymux 02), bypassed at 310–587 MHz (RFMUX 01, polymux 01) and at 588 MHz and above (RFMUX 01, polymux 00). The switch is automatically set to that effective state so it is visible; toggling it still overrides the current setting (checked = bypass, unchecked = filter in path). At 1090 MHz the filter in circuit costs about 8 dB average and 17 dB on pulse peaks, so the band default bypass must stay on there.
- **SAGC** (software AGC) checkbox and readout: normally the loop measures sample RMS and clipping and moves one shared percentage that scales LNA, MIX and the VGA pin word in tandem by percentage of each range; the **ADS-B clip guard** profile instead holds maximum gain and reacts only to block clipping or near-full-scale peaks (see SAGC profile). Stages whose hardware AGC checkbox is on are left to that AGC; SAGC then moves only the remaining manual stages (and only VGA if both are on). The VGA output is written to the RTL2832U IF_AGC_MAN 14-bit value (page 1 0x0C/0x0D) into the R820T VAGC pin. The output is always computed and shown (word and dB from the bench-calibrated R820T VGA curve); switching SAGC on routes that output to the VGA pin, switching it off freezes the last word as the manual VGA setting. Selecting SAGC turns DAGC off first.
- **SW AGC target**: adjustable RMS target in dBFS (-60.0..0.0, default -10.0 dBFS) in 0.1 dB steps. The slider moves coarsely and the adjacent spin box accepts exact tenths (for example -11.7 dBFS to match the measured DAGC setpoint). The WebAPI `swAgcTarget` field remains whole dB and updates the tenths value to that whole dB.
- **SAGC profile**: loop-constants dropdown. FM broadcast (60 ms average, 400 ms attack, 550 ms release), NFM (80/350/650 ms), AM broadcast (1 s average, 600 ms attack, 1100 ms release), Ham SSB (100 ms average, 300 ms attack, 700 ms release), DAGC match (50 ms average, 400 ms attack, 500 ms release), ADS-B clip guard. Deadband is 0.05 dB (0.1 dB for AM) so tenths-of-a-dB target changes move the loop; the percentage step is normalized by the local dB-per-percent slope of the tandem ladder, capped at 0.8 dB per 20 ms control step (clip backoff 0.7 dB), because the queued register write and asynchronous sample path lags by about 100-150 ms. The measured DAGC setpoint is about -11.7 dBFS, so set the target to -11.7 dBFS for closest match. **ADS-B clip guard** ignores the RMS target (pulse RMS is low even for strong aircraft): it starts/holds maximum gain and backs off by 2 dB across the staged tandem only when a block clips or a peak reaches -1 dBFS, holds off 0.5 s to let the register write settle, and probes +0.5 dB after 10 s clean.
- **Gain distribution / SAGC**: the main Gain slider sets LNA/MIX/VGA in tandem by percentage; with SAGC on it is locked and SAGC moves the same percentage to hold the RMS target (except in ADS-B clip guard, which ignores the RMS target and backs off only on clipping/near-full-scale). Keep the VGA word in its sloped range (off the -8192/+8191 plateaus) for RMS-target profiles; a pegged VGA word is not a damage condition. Full stage/rail explanation is in [CHARACTERISATION.md §12](CHARACTERISATION.md#12-gain-distribution-advice-main-gain-slider-vga-and-sagc).
- **Calibration**: `Calibrate` runs a per-device calibration at the current tuned frequency in the device thread: first the VGA pin-word curve in three RF-gain segments, then the LNA 0..15 table (MIX fixed) and MIX 0..15 table (LNA fixed) using adaptive VGA levelling and the calibrated VGA curve as the gain reference. Segments must agree at all overlap words, the stage sweeps stay inside the linear VGA word range with plausibility checks on the LNA/MIX tables, and the runtime curve uses monotone PCHIP interpolation. It pauses/restores SAGC and DAGC and the manual gain state, saves the VGA + LNA/MIX tables and raw point files in SDRangel's AppConfigLocation, and applies them immediately to the readouts, gain ladder and SAGC inverse. Tune to a strong steady signal first; the tooltip and log show the saved paths or the failure reason. Details and limitations (single-frequency per run) are in [CHARACTERISATION.md](CHARACTERISATION.md).
- **R82xx/RTL2832U fields**: LNA gain/AGC, MIX gain/AGC, VGA 14-bit signed IF_AGC_MAN word slider (-8192..8191; moving it selects VAGC pin mode, dB from the active R820T VGA curve — the built-in reference table or the user's calibrated table), actual IF filter bandwidth (decoded from R0A/R0B after the driver quantises the RF bandwidth request), IF FIR profile (RTL2832U 32-tap page 1 0x1C..0x2F: Default DAB/FM, Wide flat 2.4 MS/s or Custom, with the sum of the 16 half-taps read back from the chip: 2119 default, 2048 wide flat). The **Editor...** button opens the IF FIR editor: edit the 16 signed half-taps within the chip limits (outer taps 0..7: -128..127, inner taps 8..15: -2048..2047), see the live magnitude response in dB re 4096 with -3 dB/-40 dB cutoff readouts, design a normalized 32-tap windowed-sinc low-pass (Blackman/Hamming/Hann/Rectangular) or normalize the current taps to DC sum 2048, load/save a 16-value CSV/text file, read the current chip taps, and write the result as the persisted Custom profile. The chip mirrors the 16 half-taps into 32 taps at 28.8 MHz. LNA/MIX detector thresholds, and a Total gain row that sums the live LNA + MIX + active VGA stage gains in dB (pin-word curve in VGA pin mode, code table in VGA code mode; prefixed with `~` when a hardware AGC owns a stage whose gain has not been measured). When LNA AGC or MIX AGC is on, a small **T** button appears on the Total gain line: clicking it runs the AGC gain test which briefly switches the stage(s) to manual and back and computes the AGC gain so Total gain is accurate without `~`; the deduced dB and range percentage are also shown on the AGC stage row. With SAGC on it measures the VAGC word difference while SAGC holds the level; with SAGC off (and DAGC off) it temporarily uses the VAGC pin to hold the output at a fixed reference RMS level, re-levels to that same level for each AGC phase, and measures the calibrated VGA word difference, so the starting gain-slider position does not bias the result. Every phase waits for fresh 500 ms windows before being accepted; with SAGC on it averages four windows because the loop normally dithers the VAGC word on a noisy station. The LNA/MIX/VGA rows show index, calibrated dB and percentage of each stage's control range. Each control writes only its own register bits, verifies the write by readback (rolling back to the previous value on failure) and shows the value read back from the chip. Detector thresholds are kept within 4 bits and ordered high > low so the chip AGC loops have hysteresis. The VGA slider is a 14-bit control, disabled only while SAGC drives the pin; it is not a 0-15 VGA code control.

The window width is resizable so the sliders get room; height fits the visible controls and does not change while dragging the width.

<h2>Build dependency</h2>

The register controls and SAGC use raw R820T/R828D and RTL2832U register access exported by librtlsdr: `rtlsdr_r82xx_read_block`, `rtlsdr_r82xx_write_reg_forced`, `rtlsdr_rtl2832_read_reg` and `rtlsdr_rtl2832_write_reg`. These symbols are resolved at runtime, so the plugin still builds and runs against a stock librtlsdr. With stock librtlsdr the stock Gain slider and legacy AGC controls fall back to the standard `rtlsdr_set_tuner_gain` / `rtlsdr_set_tuner_gain_mode` API; the added register controls and SAGC are disabled in Wide view with a notice that raw register access is unavailable. Full functionality needs a librtlsdr that provides the exports (rtlsdrblog/rtl-sdr-blog PR #93).
