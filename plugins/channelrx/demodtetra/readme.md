<h1>TETRA demodulator</h1>

<h2>Introduction</h2>

This plugin demodulates and decodes TETRA signals using
[libtetra](https://github.com/sp5wwp/libtetra)
and the [OpenACELP](https://github.com/sp5wwp/OpenACELP) speech codec.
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

<h2>Interface</h2>

The top and bottom bars of the channel window are described [here](../../../sdrgui/channel/readme.md)

![Tetra Demodulator plugin GUI](../../../doc/img/DemodTetra.png)

<h3>1: Frequency offset</h3>

Channel frequency shift from the device center frequency.

<h3>2: Channel bandwidth</h3>

Pre-demodulation low pass filter bandwidth. Typically 25 kHz.

<h3>3: Signal strength</h3>

Signal strength level meter with power indication in dB.

<h3>4: Volume</h3>

Audio output level

<h3>5: Audio mute</h3>

Audio mute toggle. Right click on the speaker button to select the audio output device.

<h3>6: Status</h3>

<h4>First line</h4>

  - **Lock**: shows **LOCKED** in green when the receiver is synchronised to the
    TETRA TDMA structure (a downlink synchronisation burst has been acquired)
    and **UNLOCKED** otherwise. Losing the lock may be caused by loss of signal
    or by retuning the channel to another carrier. After a fade the receiver
    searches again and re-acquires automatically once the signal is usable; no
    retune is needed.
  - **CRC OK**: number of downlink blocks (BSCH, SCH/HD, SCH/F, STCH) whose CRC
    passed since the channel was started. It should rise steadily while the
    lock decodes; if it stops rising the lock is not decoding anything, even if
    it still appears locked.
  - **Frames**: number of speech frames successfully decoded (first number) and
    number of frames marked as bad (second number). A bad frame has its Bad
    Frame Indicator (BFI) set because the first half of the slot was stolen or
    the speech frame CRC/parity failed; OpenACELP runs error concealment on it,
    so it may still produce audio.

<h4>Second line</h4>

  - **Channel / Audio rates**: effective channel sample rate after the down
    channelizer and audio output sample rate. The requested channel rate is
    72 kS/s but the channelizer returns a power-of-two division of the device
    sample rate, which is usually higher (for example 144 or 288 kS/s). The
    demodulator needs at least 36 kS/s (two samples per symbol at 18 ksymbol/s)
    at the channel output.
  - **Modem** (right side): shows **Modem OK** when the channel sample rate is
    usable, or **Channel rate too low (need >= 36 kS/s)** if the channelizer
    output is below two samples per symbol, in which case no decoding takes
    place.

<h4>Third line</h4>

  - **Cell**: cell identity decoded from SYNC and SYSINFO:
    - **MCC**: Mobile Country Code (for example 208 is France).
    - **MNC**: Mobile Network Code of the operator.
    - **CC**: Colour Code (6 bits) used to scramble the downlink.
    - **LA**: Location Area, present once SYSINFO has been received.
    - **DL / UL**: downlink and uplink frequencies of the main carrier in Hz,
      present once SYSINFO has been received.
    - **[air encryption]**: appended when the cell advertises air interface
      encryption. Encrypted traffic and signalling are still reported, but are
      not decrypted unless a key provider is configured (this plugin does not
      configure one).

<h3>7: Tabs</h3>

<h4>Status</h4>

Event log with local timestamps (`HH:mm:ss`). Entries received in TMO downlink
mode include:

  - `SYNC acquired` / `SYNC lost`: burst synchronisation to the TDMA structure
    was gained or lost.
  - `Cell: MCC 208 MNC 64 CC 43 LA 4 DL 429012500 Hz UL 419012500 Hz`:
    cell information from a SYNC or SYSINFO burst. The fields are the same as
    in the **Cell** status line (6). Without SYSINFO only `MCC ... MNC ... CC ...`
    is shown; `[air encryption]` is appended if the cell uses air interface
    encryption.
  - `Network: 4 neighbour(s), load 0`: downlink network broadcast
    (D-NWRK-BROADCAST). The first number is the number of neighbour cells
    advertised by the serving cell (0 to 7). `load` is the serving cell load:
    `0` unknown, `1` low, `2` medium, `3` high.
  - `MM: SSI 38046 type 0`: TMO Mobility Management PDU. `SSI` is the addressed
    subscriber identity (Short Subscriber Identity) taken from the MAC address
    (on air-encrypted networks this may be an encrypted short identity unless a
    CCK provider is configured). `type` is the MM PDU type:
    - `0`: location update accept (registration accepted)
    - `1`: location update reject
    - `2`: location update command (network asks the terminal to report its
      location)
    - `3`: location update proceeding
    - `4`: group attach/detach
    - `5`: group attach/detach acknowledgement
    - `6`: MM status
  - `PDU: proto 2 type 1 addr 1234 120 bits`: another layer 2 or 3 PDU reported
    for monitoring that is not handled by a more specific event. `proto` is the
    protocol number: `1` MM, `2` CMCE (call control), `4` SNDCP, `5` MLE,
    `6` management, `16` DMO layer 2/3, `17` LLC. `type` is the protocol-specific
    PDU type, `addr` the MAC layer address (destination) and the last value the
    payload size in bits. `(encrypted)` is appended when the payload is
    encrypted and was therefore not parsed.
  - `Signal detected`: a recognised signal that cannot be decoded, for example
    a TMO uplink burst seen while not synchronised to a downlink.

The log keeps the last 1000 lines; **Clear log** empties it.

<h4>Calls</h4>

Call control events decoded while locked. All calls seen on the carrier are
reported (promiscuous mode), one row per event:

  - **Time**: local time the event was received (`HH:mm:ss`).
  - **TDMA**: position of the event in the TETRA TDMA structure, written as
    `multiframe/frame/timeslot`: multiframe 1 to 60, frame 1 to 18, timeslot
    1 to 4.
  - **State**: call control event:
    - `SETUP`: new call or call set-up.
    - `CONNECT`: call connected (presence check calls).
    - `TX-GRANTED`: a party started transmitting.
    - `TX-CEASED`: current transmission ended.
    - `LATE-ENTRY`: an ongoing call was joined (DMO).
    - `INFO`: talking party identification update.
    - `RELEASE`: call released or lost; the cause is in the **Cause** column.
    - `ALERT`: called party is being alerted.
    - `PROCEEDING`: call set-up is proceeding (DMO: asked of a gateway).
    - `TX-WAIT`: TMO transmission halted, wait.
    - `TX-INTERRUPT`: TMO transmission given to another party.
    - `TX-CONTINUE`: halted transmission may resume.
    - `RESTORE`: TMO call restored after a cell change.
    - `TX-DEMAND`: a party asks to transmit (TMO uplink, DMO through a
      gateway).
  - **Call ID**: TMO call identifier used to correlate the events of one call
    (0 for DMO or when not given).
  - **Src**: Short Subscriber Identity (SSI) of the calling or talking party,
    0 when unknown.
  - **Dst**: SSI of the called party, 0 when unknown. It is a group or an
    individual identity depending on the **Group** column.
  - **Group**: `yes` for a group call, `no` for an individual call (when known).
  - **Encrypted**: `yes` when end-to-end or air interface encryption was
    flagged. The event is still reported but encrypted traffic is not decoded.
  - **TS**: bitmap of the timeslots allocated to the call, bit 0 = TS1 to
    bit 3 = TS4 (for example `0x4` is timeslot 3).
  - **Cause**: release, disconnect or cease cause code (0 when not given).

The table keeps the last 500 rows; **Clear calls** empties it.

<h4>SDS</h4>

Short Data and Status messages. Each entry is shown with a local timestamp and
the source and destination SSI (`HH:mm:ss source -> destination: payload`):

  - **Text**: short text messages, including SDS-TL transport; GSM 7-bit,
    ISO 8859-1 and UCS-2 coding schemes are converted to UTF-8. A plain payload
    with no keyword (for example `25 -> 23235: P2`) is the decoded text itself:
    `P2` is the message content sent by the terminal or application, not a
    prefix or indicator added by the plugin, and its meaning is network or
    application specific. If a payload with a text protocol identifier decodes
    to control or non-printable characters (for example binary or encrypted
    application data sent with a text protocol identifier), it is shown as raw
    `UDD4` hexadecimal data instead of text. The plugin's own non-text formats
    always start with `status`, `LIP` or `UDD`.
  - **Status**: pre-coded status messages shown as `status N`, where `N` is the
    16-bit status value.
  - **Location**: LIP reports shown as `LIP lat <latitude> lon <longitude>` in
    decimal degrees (north/east positive), or `LIP report` when the report has
    no position; NMEA location messages are shown as their ASCII sentence.
  - **Other data**: raw user-defined data shown as `UDD1`, `UDD2`, `UDD3` or
    `UDD4` followed by the number of bits and the payload as space-separated
    hexadecimal bytes in transmission order (MSB first; unused bits in the
    last byte are zero). For `UDD4` the first byte is the protocol identifier.
    `(incomplete)` is appended when part of the data was lost.

The log keeps the last 1000 lines; **Clear SDS** empties it.
