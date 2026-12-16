<h1>RTLSDR input plugin</h1>

<h2>Introduction</h2>

This input sample source plugin gets its samples from a [RTLSDR device](http://www.rtl-sdr.com/).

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

The slider sets RF gain in dB. The values are defined in the RTLSDR device and generally are: 0.0, 0.9, 1.4, 2.7, 3.7, 7.7, 8.7, 12.5, 14.4, 15.7, 16.6, 19.7, 20.7, 22.9, 25.4, 28.0, 29.7, 32.8, 33.8, 36.4, 37.2, 38.6, 40.2, 42.1, 43.4, 43.9, 44.5, 48.0, 49.6

In terms of the R820T/R828D register model this sets the LNA and mixer gain indices (manual mode) with the IF VGA fixed at code 8 (16.3 dB).

<h3>14: Automatic Gain Control (AGC)</h3>

The AGC checkbox switches the tuner's two hardware AGC loops together: LNA AGC (R05[4]=0) and MIX AGC (R07[4]=1). It does not control the RTL2832U +18 dB digital gain or Software AGC, which are separate.

<h2>Wide view</h2>

A small **W** toggle at the end of the replay row shows or hides the Wide controls in the same window. Normal view is the stock panel above; Wide adds, below the stock controls:

- Level readout of the device samples (peak, RMS in dBFS, clip percentage).
- **RTL2832U +18 dB**: the fixed +18 dB digital gain after the FIR (page 0 0x19 bit 5). This is what the old AGC checkbox actually controlled; it is not an AGC loop.
- **RF filter bypass**: R26[7:6] RFMUX. Checked bypasses the tracking filter, unchecked puts it in the signal path, for the current band.
- **AGC mode selector**: a dropdown keeps every working AGC algorithm side by side: Off (manual), Software AGC -15 dB, Software AGC 50% VGA, Auto sweep (peak/headroom), and ADS-B slow VGA. Selecting a mode switches only the AGC algorithm.
- **Software AGC**: measures the samples and drives the RTL2832U IF_AGC manual value (page 1 0x0C/0x0D) into the R820T VAGC pin, targeting -15 dBFS RMS and backing off on clipping. The loop runs at a fixed ~20 ms control period. The measured VAGC plant is 1/277 dB per count, so the integral gain 140 counts/dB gives a discrete closed-loop pole of 0.495 (95% settled in about four steps, ~80 ms) with a 0.15 dB deadband, 1000-count step cap and 2.9 dB clip backoff. Software AGC 50% VGA uses the same model for its outer centring: F_new = F + (v - target)/277 dB, with target raw IF_AGC about -2300 for VGA code 7.5 (the raw midpoint 0 is not the code midpoint). The readout shows the verified 14-bit value actually written and read back on page 1 0x0C/0x0D, converted to the nearest manual VGA code and dB, plus the raw control percentage. While either Software AGC mode is selected the VAGC pin stays on even when the main gain slider moves; the slider only changes the front-end LNA/MIX stages.
- **Software AGC 50% VGA**: runs the Software AGC loop and slowly walks the main-gain (LNA/MIX) ladder so the VGA code settles near the middle of its 0..15 range (7.5/8, raw IF_AGC about -2300 instead of the raw midpoint 0). This keeps VGA control headroom instead of sitting on a rail.
- **ADS-B slow VGA**: slow loop on the manual VGA code using the 500 ms window levels: step down on clipping or a peak at or above -3 dBFS, step up only after 12 s with RMS <= -30 dBFS and peak <= -12 dBFS, with a 30 s hold-off after any reduction.
- **R82xx tuner fields**: LNA gain/AGC, MIX gain/AGC, VGA code/pin, actual IF filter bandwidth (decoded from R0A/R0B after the driver quantises the RF bandwidth request), IF FIR profile (RTL2832U 32-tap page 1 0x1C..0x2F: Default DAB/FM or Wide flat 2.4 MS/s, with the sum of the 16 half-taps read back from the chip: 2119 default, 2048 wide flat), AGC detector thresholds, total gain of the manual stages, and an auto-gain button (**A**). Each control writes only its own register bits and shows the value read back from the chip. Detector thresholds are kept within 4 bits and ordered high > low so the chip AGC loops have hysteresis.
- **Auto sweep (peak/headroom)**: selecting this AGC mode (or pressing **A** while it is selected) starts the one-shot sweep of LNA, mixer and VGA, picking the highest peak that stays below clipping with at least 3 dB peak headroom. Press A again to stop and keep the best candidate measured so far. This mode is for weak signals such as ADS-B; the Software AGC modes keep the VGA pin loop running and do not let A pause it (A is disabled outside Auto sweep mode).

The window width is resizable so the sliders get room; height fits the visible controls and does not change while dragging the width.

<h2>Build dependency</h2>

The register controls and Software AGC use raw R820T/R828D and RTL2832U register access exported by librtlsdr: `rtlsdr_r82xx_read_block`, `rtlsdr_r82xx_write_reg_forced`, `rtlsdr_rtl2832_read_reg` and `rtlsdr_rtl2832_write_reg`. These symbols are resolved at runtime, so the plugin still builds and runs against a stock librtlsdr. With stock librtlsdr the stock Gain slider and AGC checkbox fall back to the standard `rtlsdr_set_tuner_gain` / `rtlsdr_set_tuner_gain_mode` API; the added register controls and Software AGC are disabled in Wide view with a notice that raw register access is unavailable. Full functionality needs a librtlsdr that provides the exports (rtlsdrblog/rtl-sdr-blog PR #93).
