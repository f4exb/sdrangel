<h1>Cellular Tx plugin</h1>

<h2>Introduction</h2>

This plugin transmits the carriers of the cellular base stations. Put one on each transmitting device set that a [Cellular](../../feature/cellular/readme.md) network uses. Only one: a network does not start on a device set with two.

The plugin has no radio settings of its own. The Cellular feature gives it the carriers of all networks that use the device and the audio of each carrier. The plugin keeps a queue of audio for each carrier, modulates the FM, shifts the carriers to their place in the stream and adds them up, each at an equal share of the output. The sum stays about 1.4 dB below full scale: the channel filters overshoot a little when they band-limit the FM, and the output never clips. Set the output power with the gain of the device.

The queue holds the lead of the transmitter over the receiver and follows the small difference between the clocks of the two devices by resampling by at most 200 ppm. If the receiving and the transmitting device are on different SDRs the difference is typically a few ppm to a few tens of ppm. A queue that runs empty sends silence until it holds its whole lead again, so the delay does not shrink.

<h2>Interface</h2>

The top and bottom bars of the channel window are described [here](../../../sdrgui/channel/readme.md)

![Cellular Tx plugin GUI](../../../doc/img/CellularTx_plugin.png)

<h3>1: Stream</h3>

The Cellular button opens the Cellular feature, which runs the networks on this channel; it is green when there is one, and when there is none a click adds one (as the paging channels open the Message Center).

The center frequency and sample rate of the device and the lead of the queues in ms. When a queue had to restart because audio piled up while transmitting (more than 0.5 s over the lead), the number of restarts follows; each one is also in the log. The tooltip has the number of blocks received. Any sample rate from 96 kS/s works; a rate that is a multiple of 96 kHz (960 kS/s, 1.92 MS/s, 2.4 MS/s ...) needs a little less CPU, as no fractional resampler runs. Below 96 kS/s the plugin says the rate is not usable. It also says when the device is not running, and when it has no carriers (no network uses the device).

<h3>2: Carriers</h3>

A table with one row per carrier of the networks on the device, in the order of the networks and channels; with more than one network, each has its name above its rows. The columns:

* Ch: the channel number, on red when the carrier is transmitted, on green when a call is on it, in grey when it is configured but not transmitted now (an AMPS, TACS or JTACS voice channel without a call sends no power).
* Type: the type of the channel (CC/PC, VC, CC/TC, TC ...).
* MHz: the frequency of the carrier.
* Status: what the base station sends on the channel now, in the words of its standard, with a dot in the colour of the channel number. Without a call: AMPS, TACS and JTACS "overhead messages" (the control channel) or "transmitter off"; NMT "calling channel indication", "free traffic channel indication", "combined CC/TC indication", "access channel indication", "test channel indication". With a call the step of the call and the number of the phone.
* Queue: the milliseconds of audio in the transmit queue of the carrier; in amber with a count ("40 ms, 3 late") while the queue runs empty: audio came late in the last 10 s and the carrier had a gap.
* Speech: the level of the speech of the call to the phone: the last 2 s during the call, the whole call dimmed after it. Where the samples are from -40 to +4 dB of the reference, every sample of the call, with the limit as a dotted red line.

The tooltip of a row has the network, the offset of the carrier from the center of the stream in kHz, the milliseconds of audio in its queue and how many times the queue ran empty (in the last 10 s and since the start), and the numbers of the call's speech. The queue should stay near the lead. A queue that runs empty over and over means that the device takes audio faster than the receiver delivers it (or the lead is too small): the carrier then has gaps and phones lose frames. The window is as high as the rows. A window narrower than 470 pixels shows two lines per carrier, the status on the second over the whole width, without the MHz and Speech columns.

<h2>Notes</h2>

* The carriers of one device share its output: the more carriers, the less power each one has.
* Transmitting needs a licence. Use a dummy load or an attenuator for tests with a receiver, and check that the frequencies are free before using an antenna.
