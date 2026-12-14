<h1>Cellular Rx plugin</h1>

<h2>Introduction</h2>

This plugin receives the carriers of the phones of the cellular base stations. Put one on each receiving device set that a [Cellular](../../feature/cellular/readme.md) network uses. Only one: a network does not start on a device set with two.

The plugin has no radio settings of its own. The Cellular feature gives it the carriers of all networks that use the device. For each carrier it shifts the channel to the center, filters it, demodulates the FM and hands the audio of all carriers to the feature, one block of 10 ms at a time. Its clock is the sample count of the device, which keeps all carriers and networks in step.

<h2>Interface</h2>

The top and bottom bars of the channel window are described [here](../../../sdrgui/channel/readme.md)

![Cellular Rx plugin GUI](../../../doc/img/CellularRx_plugin.png)

<h3>1: Stream</h3>

The Cellular button opens the Cellular feature, which runs the networks on this channel; it is green when there is one, and when there is none a click adds one (as the paging channels open the Message Center).

The center frequency and sample rate of the device; the tooltip has the number of blocks received. Any sample rate from 96 kS/s works; a rate that is a multiple of 96 kHz (960 kS/s, 1.92 MS/s, 2.4 MS/s ...) needs a little less CPU, as no fractional resampler runs. Below 96 kS/s the plugin says the rate is not usable. It also says when the device is not running, and when it has no carriers (no network uses the device).

<h3>2: Carriers</h3>

A table with one row per carrier of the networks on the device, in the order of the networks and channels; with more than one network, each has its name above its rows. The columns:

* Ch: the channel number, on green when a call is on the carrier.
* Type: the type of the channel (CC/PC, VC, CC/TC, TC ...).
* MHz: the frequency the phones send on.
* Status: what the receiver does on the channel now, with a dot in its colour: blue "listening" (a control or calling channel, a free traffic channel: a phone may send there), grey "no call" (an AMPS, TACS or JTACS voice channel without a call: no phone sends there), green the step of the call and the number of the phone.
* Level: the received level as a bar from -100 to 0 dB of full scale with the number; amber within 10 dB of full scale (lower the gain of the device). Without a phone it shows the noise of the device at its gain; a phone that transmits stands out of it.
* Speech: the level of the speech of the call from the phone: the last 2 s during the call, the whole call dimmed after it. Where the samples are from -40 to +4 dB of the reference, every sample of the call, with the limit as a dotted red line.

The tooltip of a row has the network, the offset of the carrier from the center of the stream in kHz, the received level in dB of full scale and the numbers of the call's speech. The window is as high as the rows. A window narrower than 470 pixels shows two lines per carrier, the status on the second over the whole width, without the MHz and Speech columns.

<h3>3: Scope</h3>

SDRangel's scope on one carrier, at the carrier rate of 48 kS/s; closed at the start, and nothing is taken from the carrier while it is closed. Carrier: the one shown. Ch 1 and Ch 2: the signals of the scope's two channels:

* FM: the discriminator, 1 = 10 kHz deviation. The scope starts with it in time, 10 ms, triggered on its rising edge through 0: where the trace sits is the frequency offset of the phone (0.1 = 1 kHz), how far it swings the deviation.
* MagSq: the power of the carrier.
* I, Q: the carrier after its channel filter (full scale 1); in XY its path, a circle for an FM carrier of constant level.

The controls under the scope are SDRangel's: traces, triggers, time base and display.

<h2>Notes</h2>

* All carriers of one network have to be inside the span of the device, which is 75 % of the sample rate.
* A carrier at the exact center of the stream is at the DC of the receiver, which is a weak spot of many SDRs. Move the center by a few 100 kHz.
