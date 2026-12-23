<h1>TETRA demodulator</h1>

<h2>Introduction</h2>

This plugin demodulates and decodes TETRA signals using
[libtetra](https://github.com/f4exb/libtetra) and the OpenACELP speech codec.
It currently decodes TMO (trunked mode) downlink transmissions: cell
information, call control, short data and speech.

<h2>Method</h2>

The channel samples are shifted by the channel frequency offset, decimated by
the down channelizer (72 kS/s requested, i.e. 4 samples per symbol at
18 ksymbol/s) and fed to a pi/4-DQPSK demodulator (RRC matched filter, Gardner
timing recovery, differential detection with rotation tracking). The resulting
soft bits are decoded by libtetra. Each traffic slot gives two 137-bit speech
frames that are decoded by OpenACELP to 8 kHz PCM and resampled to the audio
output rate.

<h2>Settings</h2>

  - **Frequency offset**: channel frequency shift from the device center
    frequency.
  - **Channel bandwidth**: pre-demodulation low pass filter bandwidth.
  - **Volume** and **audio mute**: audio output level and mute toggle. Right
    click on the speaker button to select the audio output device.

<h2>Status</h2>

  - **Lock**: receiver is synchronised to the TETRA TDMA structure.
  - **CRC OK**: count of downlink blocks whose CRC passed. It rises steadily
    while the lock decodes.
  - **Frames**: decoded speech frames and bad frame indicators.
  - **Channel / Audio rates**: effective channel sample rate and audio output
    sample rate. The decoder needs at least 36 kS/s at the channel output.
  - **Cell**: MCC, MNC, colour code and, when SYSINFO was received, location
    area and downlink/uplink frequencies.

<h2>Tabs</h2>

  - **Status**: event log (synchronisation, network, mobility management, ...).
  - **Calls**: call control events with local reception time, TETRA TDMA time
    (multiframe/frame/timeslot), state, call identifier, source and destination
    SSI, group/encrypted flags, timeslots and cause.
  - **SDS**: short data and status messages, including text and location
    reports.
