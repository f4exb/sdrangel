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

The slider sets RF gain in dB. On R820T/R828D tuners it follows the stage-ordered ladder derived from the tuner's own gain tables and AGC loop behaviour: the LNA is the primary RF gain stage (the R820T datasheet section 4.4 describes the RF AGC as attenuating internal LNA gain as input power rises), while the MIX AGC holds its downstream detector and compensates LNA changes. From maximum gain down the LNA index is therefore reduced across its range first with the mixer held at maximum; only after the LNA reaches minimum does the mixer cover the low-gain tail. This replaces librtlsdr's interleaved LNA/mixer tandem table. The slider values are: 0.0, 0.5, 1.5, 2.5, 4.4, 5.3, 6.3, 8.8, 10.5, 11.5, 12.3, 13.9, 15.2, 15.8, 16.1, 17.0, 18.3, 22.3, 26.1, 27.4, 30.5, 32.7, 35.3, 38.4, 41.0, 42.4, 44.3, 44.8, 48.3, 49.6.

In terms of the R820T/R828D register model this sets the LNA and mixer gain indices (manual mode) and leaves the VGA stage alone. By default the VGA uses the driver's manual VGA code (R0C[4]=0); moving the Wide-view VGA slider or enabling Software AGC selects the VAGC pin input (R0C[4]=1) and its 14-bit IF_AGC_MAN word. The same ladder is used by the WebAPI `gain` setting translation; the separate LNA and MIX sliders remain independent manual controls.

<h3>14: DAGC and hardware AGC</h3>

The **DAGC** checkbox in the Gain row controls the RTL2832U digital AGC (page 0 0x19 bit 5 via `rtlsdr_set_agc_mode()`), a post-ADC digital gain stage with up to +18 dB boost. It does not drive or alter the VGA input. The separate **LNA AGC** (R05[4]=0) and **MIX AGC** (R07[4]=1) checkboxes in Wide view control the tuner's two hardware AGC loops; they are independent of DAGC and SAGC.

<h2>Wide view</h2>

A small **W** toggle at the end of the replay row shows or hides the Wide controls in the same window. Normal view shows the standard controls with DAGC in the Gain row; Wide adds, below the stock controls:

- Level readout of the device samples (peak, RMS in dBFS, clip percentage) over live, 500 ms and 10 s windows.
- **RF filter bypass**: R26[7:6] RFMUX checkbox (checked bypasses the tracking filter, unchecked puts it in the signal path for the current band). The checkbox itself shows the state.
- **SAGC** (software AGC) checkbox and readout: the loop measures sample RMS and clipping and drives the RTL2832U IF_AGC_MAN 14-bit value (page 1 0x0C/0x0D) into the R820T VAGC pin. The output is always computed and shown (word and dB from the bench-calibrated R820T VGA curve); switching SAGC on routes that output to the VGA pin, switching it off freezes the last word as the manual VGA setting. Selecting SAGC turns DAGC off first.
- **SW AGC target**: adjustable RMS target in dBFS (-60..0, default -10 dBFS).
- **SAGC profile**: loop-constants dropdown. FM broadcast (50 ms average, 45 ms attack, 80 ms release), NFM (60/35/180 ms), AM broadcast (1 s average, 250 ms attack, 800 ms release), Ham SSB (100 ms average, 20 ms attack, 400 ms release), DAGC match (40 ms average, 45 ms attack, 75 ms release, 0.5 dB deadband; measured DAGC setpoint about -11.7 dBFS, so use target -12 dBFS for closest match). The profile selects the averaging, attack/release and deadband constants; the target slider remains the per-signal level trim.
- **Gain distribution / SAGC**: the main Gain slider sets the LNA/MIX front end only; with SAGC on it trades front-end gain against the VGA word while holding the RMS target, so it is a distribution/noise/linearity control rather than a level control. Keep the VGA word in its sloped range (off the -8192/+8191 plateaus) by raising the main Gain slider when it is pegged at the top, or lowering it when at the bottom; a pegged VGA word is not a damage condition. Full rail meanings, procedure and a live 94.7 MHz worked example are in [CHARACTERISATION.md §12](CHARACTERISATION.md#12-gain-distribution-advice-main-gain-slider-vga-and-sagc).
- **Calibration**: `Calibrate` runs a per-device calibration at the current tuned frequency in the device thread: first the VGA pin-word curve in three RF-gain segments, then the LNA 0..15 table (MIX fixed) and MIX 0..15 table (LNA fixed) using adaptive VGA levelling and the calibrated VGA curve as the gain reference. Segments must agree at all overlap words, the stage sweeps stay inside the linear VGA word range with plausibility checks on the LNA/MIX tables, and the runtime curve uses monotone PCHIP interpolation. It pauses/restores SAGC and DAGC and the manual gain state, saves the VGA + LNA/MIX tables and raw point files in SDRangel's AppConfigLocation, and applies them immediately to the readouts, gain ladder and SAGC inverse. Tune to a strong steady signal first; the tooltip and log show the saved paths or the failure reason. Details and limitations (single-frequency per run) are in [CHARACTERISATION.md](CHARACTERISATION.md).
- **R82xx/RTL2832U fields**: LNA gain/AGC, MIX gain/AGC, VGA 14-bit signed IF_AGC_MAN word slider (-8192..8191; moving it selects VAGC pin mode, dB from the active R820T VGA curve — the built-in reference table or the user's calibrated table), actual IF filter bandwidth (decoded from R0A/R0B after the driver quantises the RF bandwidth request), IF FIR profile (RTL2832U 32-tap page 1 0x1C..0x2F: Default DAB/FM or Wide flat 2.4 MS/s, with the sum of the 16 half-taps read back from the chip: 2119 default, 2048 wide flat), LNA/MIX detector thresholds, and total gain of the manual stages. Each control writes only its own register bits, verifies the write by readback (rolling back to the previous value on failure) and shows the value read back from the chip. Detector thresholds are kept within 4 bits and ordered high > low so the chip AGC loops have hysteresis. The VGA slider is a 14-bit control, disabled only while SAGC drives the pin; it is not a 0-15 VGA code control.

The window width is resizable so the sliders get room; height fits the visible controls and does not change while dragging the width.

<h2>Build dependency</h2>

The register controls and SAGC use raw R820T/R828D and RTL2832U register access exported by librtlsdr: `rtlsdr_r82xx_read_block`, `rtlsdr_r82xx_write_reg_forced`, `rtlsdr_rtl2832_read_reg` and `rtlsdr_rtl2832_write_reg`. These symbols are resolved at runtime, so the plugin still builds and runs against a stock librtlsdr. With stock librtlsdr the stock Gain slider and legacy AGC controls fall back to the standard `rtlsdr_set_tuner_gain` / `rtlsdr_set_tuner_gain_mode` API; the added register controls and SAGC are disabled in Wide view with a notice that raw register access is unavailable. Full functionality needs a librtlsdr that provides the exports (rtlsdrblog/rtl-sdr-blog PR #93).
