<h1>BFM demodulator plugin</h1>

<h2>Introduction</h2>

This plugin can be used to listen to a Broadcast FM modulated signal (BFM). In addition it can decode RDS data when available.

<h2>Interface</h2>

The top and bottom bars of the channel window are described [here](../../../sdrgui/channel/readme.md)

![BFM Demodulator plugin GUI](../../../doc/img/BFMDemod_plugin.png)

The main three areas are:

  - **A**: radio settings
  - **B**: spectrum of FM demodulated signal. Please note that the annotations are custom and not generally available. Controls are similar to other spectrum displays including the main spectrum display.
  - **C**: RDS data. RDS decoding requires a transmitted 19 kHz pilot, but the audio output can remain in mono mode (A.3)
  - **D**: SCA subcarriers, in a section that can be rolled up

<h2>A: Radio settings</h2>

![BFM Demodulator plugin settings](../../../doc/img/BFMDemod_plugin_settings.png)

<h3>A.1: Frequency shift from center frequency of reception</h3>

Use the wheels to adjust the frequency shift in Hz from the center frequency of reception. Left click on a digit sets the cursor position at this digit. Right click on a digit sets all digits on the right to zero. This effectively floors value at the digit position. Wheels are moved with the mousewheel while pointing at the wheel or by selecting the wheel with the left mouse click and using the keyboard arrows. Pressing shift simultaneously moves digit by 5 and pressing control moves it by 2.

<h3>A.2: Channel power</h3>

Average total power in dB relative to a +/- 1.0 amplitude signal received in the pass band.

<h3>A.3: Mono/Stereo</h3>

Toggle between mono and stereo. In stereo the button is green with full stereo, yellow while the stereo blend (A.15) reduces stereo and grey without pilot lock (mono).

<h3>A.4: Stereo DSB or LSB</h3>

Some stations send only the lower side band of the stereo difference AM signal. This button let you select between lower or double side bands. Inspect the baseband spectrum (B) to tell if stereo is sent in LSB or DSB mode.

<h3>A.5: Show FM signal or pilot carrier on spectrum</h3>

This button let you select the spectrum display between the FM signal and the 38 kHz pilot signal to visualize its quality.

<h3>A.6: Stereo pilot power</h3>

This is the power of the reconstructed stereo pilot signal.

<h3>A.7: Toggle RDS decoding</h3>

Use this button to activate or de-activate RDS decoding

<h3>A.8: Audio mute</h3>

Use this button to mute or unmute audio

<h3>A.9: Level meter in dB</h3>

  - top bar (green): average value
  - bottom bar (blue green): instantaneous peak value
  - tip vertical bar (bright green): peak hold value

<h3>A.10: RF Bandwidth</h3>

This is the bandwidth in kHz of the channel signal before demodulation. It can be set in steps: 80, 100, 120, 140, 160, 180, 200, 220 and 250 kHz. Inspect the baseband spectrum (B) to adjust for best quality.

The default is 250 kHz (stereo multiplex up to 53 kHz). Narrower settings reduce stereo separation (about 37 dB at 180 kHz, over 60 dB at 250 kHz) and add distortion; they help against strong adjacent stations.

The baseband sample rate must exceed the RF bandwidth: at least 256 kS/s for 250 kHz, 240 kS/s for 180 kHz.

<h3>A.11: AF bandwidth</h3>

This is the AF bandwidth in kHz. It can be varied continuously between 1 and 20 kHz in steps of 1 kHz.

<h3>A.12: De-emphasis</h3>

Select the de-emphasis time constant:

  - **50us**: for Europe, Australia...
  - **75us**: for North America, Japan...

<h3>A.13: AF volume</h3>

This is the relative AF volume from 0 to 10. At the default 2.0 a 75 kHz deviation gives -6 dBFS.

<h3>A.14: Squelch</h3>

Adjust squelch in dB.

<h3>A.15: Stereo blend</h3>

With BL on, stereo is reduced toward mono as the carrier-to-noise ratio (CNR) drops: by default full stereo from 22 dB, mono at 16 dB and below, linear in between. Off (default): full stereo whenever the pilot is locked. The tooltip shows the CNR, the stereo amount and the soft mute.

At pilot lock the audio starts in full stereo and then follows the measured CNR. Changes of the CNR within 1 dB do not move the blend.

The defaults come from the measured audio signal-to-noise ratio (A-weighted, 1 kHz at 90 % deviation): stereo is about CNR + 15.5 dB, mono about CNR + 38 dB. Full stereo at 22 dB CNR gives 37.5 dB in stereo, mono at 16 dB gives 54 dB.

Right click opens the stereo blend options:

![BFM Demodulator plugin stereo blend](../../../doc/img/BFMDemod_plugin_blend.png)

  - **CNR now**: the CNR measured and the stereo in use
  - **Full stereo from**: full stereo at and above this CNR (default 22 dB)
  - **Mono at**: mono at and below this CNR (default 16 dB), at least 1 dB below full stereo
  - **Above 3 kHz mono at**: with high blend, the stereo above 3 kHz is gone at this CNR (default 19 dB)
  - **Soft mute below**: with soft mute, the audio is attenuated below this CNR by the noise increase, at most 20 dB (default 12 dB, at most 15 dB)
  - **Toward mono**: time to follow a falling CNR (default 2 s), high blend twice as fast
  - **Toward stereo**: time to follow a rising CNR (default 5 s), high blend twice as fast
  - **High blend**: the stereo above 3 kHz, where most of the stereo noise is, is reduced first
  - **Soft mute**: attenuation at low CNR as above
  - **Defaults**: the default levels and times, high blend and soft mute on

Changes apply at once. Cancel restores the settings the dialog opened with.

The CNR is not measured with an RF bandwidth of 140 kHz or less: the blend then gives full stereo.

<h2>B: Spectrum</h2>

Details on the spectrum view and controls can be found [here](../../../sdrgui/gui/spectrum.md)

<h2>C: RDS display</h2>

![BFM Demodulator plugin RDS 1](../../../doc/img/BFMDemod_plugin_rds.png)


<h3>C.1: Demodulator quality</h3>

DBPSK demodulator quality (0-100%)

The RDS band is kept flat to 2.4 kHz. The subcarrier is tracked within 50 Hz of 3 times the pilot, as some stations send their RDS off the pilot, and the bit clock is the tracked subcarrier divided by 48 (EN 50067 1.5).

<h3>C.2: Decoder synchronization</h3>

Blocks lost (not received and not corrected) in the last 50 blocks:

  - green: at most 2
  - yellow: 3 to 10
  - red: more than 10
  - grey: not synchronized

The tooltip shows the corrected and lost blocks and the bit error rate (corrected bits).

Blocks are corrected by the strength of their symbols: up to two of the weakest symbols are flipped when the result has exactly the expected offset word and no other choice is about as likely, not when many symbols are weak. A one bit clock slip is corrected at once when block A has the known PI one bit earlier or later (EN 50067 M.2.1.5.1).

<h3>C.3: Decoder quality</h3>

Error-free blocks in the last 50 blocks (0-100%)

<h3>C.4: Sample symbol power</h3>

Reconstructed sample symbol power in dB.

<h3>C.5: Symbol clock frequency</h3>

The RDS data rate is 1187 b/s therefore the clock frequency should be as close as possible to 1187 Hz.

<h3>C.6: Clear RDS data</h3>

Clear all RDS data.

<h3>C.7: Message types counters</h3>

Shows counters of received message by type.

  - **PI**: Program Identification (C.8)
  - **BAS**: BASic information (program service name - C.13)
  - **PIN**: Program Item Number (C.11)
  - **TXT**: TeXT message fragments (C.20, C.22)
  - **AID**: Application Information Data (C.18)
  - **TIM**: TIMe information (C.23)
  - **TDC**: Transparent Data Channel
  - **IH_**: In House applications
  - **RP_**: Radio Paging
  - **TMC**: Traffic Message Channel (C.28)
  - **EWS**: Emergency Warning System (C.19)
  - **EON**: Enhanced Other Networks information (C.24, 25, 26, 27)

<h3>C.8: Program Identification</h3>

The ¨PI" label lights up if a PI message is received.

<h3>C.9: Traffic Program identification</h3>

The "TP" label lights up if a TP message is received. Next is the program type.

<h3>C.10: Program coverage</h3>

<h3>C.11: Program Item Number</h3>

The "PIN" label lights up if a PIN message is received next is the country code and language.

<h3>C.12: Day hour and minutes</h3>

![BFM Demodulator plugin RDS 2](../../../doc/img/BFMDemod_plugin_rds_bot.png)

<h3>C.13: Program service name</h3>

The "BAS" indicator lights up if a BAS message is received. Next os the program service name

<h3>C.14: Traffic Announcement identification</h3>

The "TA" indicator lights up if a TA message is received

<h3>C.15: Music/Speech</h3>

Music/Speech indicator

<h3>C.16: Mono/Stereo</h3>

Mono/Stereo indicator (decoder identification bit d0)

<h3>C.17: Alternate frequencies</h3>

List of alternate frequencies in MHz

<h3>C.18: Application Information Data</h3>

The "AID" indicator lights up if a AID message is received. Next is the application information data

<h3>C.19: Emergency Warning System</h3>

The "EWS" indicator lights up if a EWS message is received. Next is the emergency warning system raw data

<h3>C.20: Current text line</h3>

The "TXT" indicator lights up if a text element is received. Next the current radio text line is displayed.

<h3>C.21: Clear previous text line</h3>

Push this button the clear the previous text line next (C.22)

<h3>C.22: Previous text line</h3>

Previous radio text line. The current line (C.20) is moved there when the message switch has been received.

<h3>C.23: Time</h3>

Some stations send the clock time at regular intervals. The "TIM" indicator lights up when a time message is received. The local date and time is displayed next with its offset from UTC.

<h3>C.24: Enhanced Other Networks</h3>

The "EON" indicator lights up when a EON message is received. The EON data is displayed next (C.25, C.26 and C.27).

<h3>C.25: EON station data</h3>

Station data: program PI and service names list.

<h3>C.26: EON frequencies</h3>

Station frequencies list.

<h3>C.27: EON alternate frequencies</h3>

Station alternate frequencies list.

<h3>C.28: Traffic Message Channel</h3>

The "TMC" indicator lights up if a TMC message is received. Next is the location and content of the event reported in the message.

<h2>D: SCA subcarriers</h2>

SCA subcarriers are narrow FM channels in the multiplex, above the stereo and RDS bands. Some stations use them for a second programme, such as a reading service or background music. This section decodes two of them, one per row. It can be rolled up when it is not used.

<h3>D.1: Subcarrier switch</h3>

Shows the subcarrier frequency, 67k and 92k by default, and switches its receiver on or off. Receivers are off by default. While the channel runs, the switch is green when the receiver decodes and red when it cannot run because the device sample rate or the audio output sample rate is too low. The device sample rate must pass the FM signal with the subcarrier: about 370 kS/s for 92 kHz and 320 kS/s for 67 kHz. While the channel is stopped, it looks like the other buttons.

The receivers take the FM signal before the filter of the main programme, so a narrow RF bandwidth does not cut the subcarriers. The FM signal with a subcarrier is wider than with the programme alone: by Carson's rule about 177 kHz on each side with 92 kHz at 5 kHz deviation, and 153 kHz with 67 kHz at 6 kHz. While a subcarrier is decoded, the channel sample rate is raised to fit it.

<h3>D.2: Audio mute and output device</h3>

Left click mutes or unmutes the subcarrier audio. Right click chooses the audio output device.

<h3>D.3: Injection</h3>

Share of the 75 kHz deviation taken by the subcarrier over the last second. Stations use about 10 %. Near 0 % means that no subcarrier is sent at this frequency.

<h3>D.4: Options</h3>

Opens the options of the subcarrier. The top line shows its measurements over the last second: the injection, the frequency error and the deviation.

  - **Frequency**: stations use 67 kHz and 92 kHz. The range is 20 kHz to 99 kHz.
  - **Deviation**: the rated deviation of the subcarrier, which gives audio at -6 dBFS. Stations use 6 kHz at 67 kHz (4 kHz when they also send RDS) and 5 kHz at 92 kHz.
  - **Audio bandwidth**: stations use 5 kHz.
  - **De-emphasis**: none by default. There is no standard; stations use none up to about 150 us.
  - **Audio channel**: the subcarrier is mono and plays on both channels of the audio device or on the left or right one only. Two subcarriers can share one device, one on each channel.