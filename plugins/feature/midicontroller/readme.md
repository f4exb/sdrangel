<h1>MIDI Controller Feature Plugin</h1>

<h2>Introduction</h2>

This feature drives the receiver from a class-compliant MIDI controller. Any numeric or boolean setting of the selected device or channel can be mapped to a MIDI control, as can three commands: start or stop the device set, and select the next or previous channel as target. A mapping is added in the panel and its control is learnt in the Add mapping dialog by moving or pressing it on the controller. The controller sends MIDI over USB or Bluetooth; the plugin listens on one or more MIDI inputs at once and sends no MIDI output and lights no controls on the controller.

The plugin is built when `ENABLE_FEATURE_MIDICONTROLLER` is ON and RtMidi is found (see `cmake/Modules/FindRtMidi.cmake`); it is not built in the server variant because it has a GUI panel.

<h2>Interface</h2>

![MIDI Controller feature plugin GUI](../../../doc/img/MIDIController_plugin.png)

<h3>1: Start / Stop</h3>

Start opens the MIDI inputs selected in the options and applies the learnt controls; Stop closes them. The background is green while the feature is running and blue when it is stopped. If no MIDI input is present, or any selected input is not connected, the feature does not start and the summary names the missing input.

<h3>2: Summary</h3>

What the feature is doing in plain words: `Stopped` while it is not running, the reason while the selected MIDI inputs cannot be opened, or `<inputs> — <channel>` while it is running, where `<inputs>` are the MIDI inputs that are actually open, comma separated.

The **Last events** section below the mappings lists the last MIDI controls received, mapped and unmapped, with their timestamp, control, value and what happened; see [5: Last events](#last-events).

<h3>3: Options</h3>

Opens the options of the MIDI controller:

* **MIDI Inputs**: the MIDI inputs to listen to, tick one or more — a controller on one bus and another on the next. **Refresh** lists the inputs again and keeps the ticked ones by name, so a controller that was plugged after the dialog was opened can be picked; a ticked input that is not connected right now stays listed and ticked so OK does not lose it. Start opens every ticked input; with every input ticked (or none ticked) it takes in all inputs, including inputs that are connected later. A ticked input that is not connected is not replaced by another input: start fails and the summary names the missing inputs.
* **CC format**: how an endless knob reports its turning, see [CC format](#cc-format).

OK applies the choices; Cancel discards them.

<h3>4: Mappings</h3>

Each row is one mapping, with its control, target, setting, mode and step:

* **Control**: `Not learnt` while no control is learnt, otherwise the learnt control, e.g. `Control change 1, channel 1` or `Note 39, channel 1`. A mapping that acts on release shows `(on release)` after the control, e.g. `Note 39, channel 1 (on release)`. The control is learnt in the **Add mapping…** dialog; right-click the row to forget it.
* **Target**: `Device` or `Channel`, followed by what it targets: `Device current: R0 KiwiSDR` or `Device: R1 PlutoSDR` for the current selection or a fixed device set, `Channel current: R0:0 AMDemod` or `Channel: R0:1 AMDemod` for the current selection or a fixed channel, and `Command` for the three commands. A mapping either follows the current device/channel selection or pins a fixed device set and channel, so one MIDI controller can drive settings of several channels at once.
* **Setting**: the settings key such as `centerFrequency` or `audioMute`, or for commands `Device start/stop`, `Target next` or `Target previous`.
* **Mode**: `Toggle`, `Step up`, `Step down`, `Relative` or `Absolute`; commands show `—`.
* **Step / range**: for Step up, Step down and Relative how far one step changes the setting, in the setting's own units; for Absolute the `From – To` values the control position spans; `Toggle` and commands show `—`.

**Add mapping…** under the table opens a dialog that adds a row: choose the Target (Device, Channel or Command). **Device set** and **Channel** pick what the mapping drives: `Current selection` uses the current target device set and channel, starting at the first available channel and showing its number and name (`R<i> <device name>`, `R<i>:<j> <channel name>`), while a fixed entry pins this mapping to that device set or channel. A fixed channel overrides the device set too, so a second fader can move the gain of another channel while the first stays on the current target channel. The channel list is only enabled for Target Channel and the device set list for Device and Channel. For Device and Channel the Setting list holds the numeric and boolean settings of the selected device or channel as `key — description (device or channel context) = value`, with the full description and context repeated under the field for the picked key; pick one or click the field to select the whole key and type a settings key (autocomplete lists the live settings of the selected device or channel, or the WebAPI schema keys when no live target is available), and click **Refresh** to read the live list again. The mappings table's Setting column shows the same short description and context, with the full description and context in its tooltip. For Command pick one of the three commands. Then choose the Mode; **Step** is used by Step up, Step down and Relative wheel and is entered in the setting's own units, e.g. Hz for `centerFrequency`. The Step field is disabled for Toggle, Absolute and commands. **From** and **To** are used by Absolute and are disabled otherwise: they are the setting values written at the control minimum and maximum, in the setting's own units, e.g. `From` 0 and `To` 100 for a volume in percent, or `From` 144000000 and `To` 146000000 for a 2 m band tuning; enter `From` greater than `To` to invert the control. **Trigger** chooses when the control acts: `On press` (the default) or `On release`; it is disabled for Relative wheel and Absolute (which act on every value) and for a program change (which has no release). A momentary action takes two mappings on the same control: one with Trigger `On press` and one with `On release`, both Mode `Toggle`, so the setting flips while the control is held and flips back when it is released.

Values written by a mapping are clamped to the minimum and maximum the WebAPI schema of the target device or channel defines for that setting (kept at the boundary, never written outside). Clamping uses only the schema of the target itself: a key the schema of the target does not bound, or a target whose schema is not in the bundled WebAPI documentation, is written unchanged. The **Clamping** checkbox in the dialog is on by default; uncheck it to write the computed value unchanged, e.g. when the device accepts values outside the schema range.

The dialog has a **Control** row with a **Learn** button and a **Trigger** row. Click **Learn**, then move or press the control on the MIDI controller; the next MIDI channel-voice message is captured and shown on the button, and Trigger starts on `On press` — change it to `On release` to make the mapping act when the control is let go. Click **Learn** again or press Escape to cancel a waiting learn. Learning works whether the controller is stopped or running: if it is stopped, clicking Learn starts it first. **OK** is only enabled once a control is captured and the setting key is one the live target reports (when no live settings are available, any key can be typed and applies once the target exists). **OK** adds the row to the table. Double-click a row, or right-click it and choose **Edit mapping…**, to open the same dialog on that mapping and change its target, setting, mode, step or learnt control.

The available setting list depends on the device or channel type. A key the selected device or channel does not support, or a value it rejects, does nothing and shows `— not applied` in the Last events list.

Right-click a row for **Forget the control** (clear the learnt MIDI control, keeping the mapping) or **Remove mapping** (delete the row).

<h3 id="last-events">5: Last events</h3>

The collapsible **Last events** section below the mappings shows a scrolling table of the last 100 MIDI events the controllers sent while running, both mapped and unmapped, with columns **Time**, **Control**, **Value** and **Result**. When more than one input is open the Control column also names the input each event came from, e.g. `Note 36, channel 1 — Numark ORBIT`. The Value column holds the velocity or `release`, the controller value, the pressure or the pitch bend value. The Result column shows the setting or command that fired and its effect in green, `mapped to <setting>: no action` in grey when the control has a mapping but the event did nothing (a note release, a CC below the press threshold or a relative value of zero), `unmapped` in grey when no mapping uses that control, and `— not applied` in red when the setting or command could not be changed.

Double-click a mapped event to open its mapping in the Edit mapping dialog; double-click an unmapped event to open Add mapping with that control already captured, so only the target, setting and mode remain to choose. The section collapses like the mapping section and its collapsed state is kept with the feature settings.

<h3>Modes, MIDI events and press rules</h3>

Each mapping has a Trigger, `On press` or `On release`:

* A **note** mapping fires on Note-On with a velocity greater than zero when Trigger is `On press`, and on Note-Off (or Note-On with velocity zero) when Trigger is `On release`. A Note-Off only fires when the note was pressed while the feature was running, so a stray Note-Off from a controller being plugged in does nothing. Release velocity is ignored.
* A **CC**, **poly aftertouch** or **channel aftertouch** mapping fires when the value rises through 64 (`On press`: previous value below 64, new value 64 or more) or falls below 64 (`On release`: previous value 64 or more, new value below 64). Holding the control does not fire the press again.
* A **pitch bend** mapping fires when the value rises through the centre 8192 (`On press`) or falls below it (`On release`).
* A **program change** has no release: it fires on every change and the Trigger is ignored (greyed in the dialog).
* **Relative wheel** ignores the Trigger: each CC value moves the setting by its signed delta.
* **Absolute** ignores the Trigger: it sets the setting from the control's own value.

A momentary switch is two rows on the same control, both Mode `Toggle`, one Trigger `On press` and one `On release`: the setting flips while the control is held and flips back when it is released. A CC button used this way must send 64 or more when pressed and below 64 when released, as most do; a note pad must send Note-Off (or Note-On with velocity zero) when released, as most pads do.

<h3>Absolute mode</h3>

Absolute turns a fader, pedal, ribbon, pitch bend wheel or velocity pad into an absolute setting control. The control value is scaled linearly onto the setting values `From` and `To`:

* A **controller, poly aftertouch or channel pressure** spans 0 to 127: 0 writes `From`, 127 writes `To`, 64 the midpoint.
* **Pitch bend** spans 0 to 16383 (0x0000 to 0x3FFF), centre 8192: 0 writes `From`, 16383 writes `To`.
* A **note** uses its velocity 1 to 127 when it is struck: velocity 1 writes `From`, 127 writes `To`; the note release does nothing. Harder hits give larger values, e.g. a velocity pad on `rfBandwidth` from 500 to 5000 Hz.

A program change has no value range, so an Absolute mapping on a program change does nothing; use Toggle, Step or a command for it.

`From` greater than `To` inverts the control. When both `From` and `To` are whole numbers and the setting is a whole number, the written value is rounded to the nearest whole number, so the values typed in the dialog are exactly the values written at the ends. **Clamping** still applies on top: a computed value outside the setting's schema range is kept at the boundary. A fader sends a stream of positions: the last position received within 25 ms wins and a single settings write carries it, and repeated identical values are skipped, so a fader resting at one position writes nothing.

Controller numbers 120 to 127 are MIDI Channel Mode messages, not controls: they are ignored and cannot be learnt or mapped. Controller numbers 96 (Data Increment) and 97 (Data Decrement) are MIDI relative controls: each message is a single step up or down regardless of its data byte, in every mode. MIDI 2.0, MIDI-CI and the MTC/MSC/MMC extensions are not used; SysEx, timing clock and active sensing are ignored.

Commands fire on the Trigger (press or release) and ignore the mode. Toggle flips a boolean setting (or a numeric setting between 0 and 1). Step up and Step down move a setting by one Step per press. Relative follows an endless knob or pitch bend: each CC value is decoded with the selected [CC format](#cc-format), and the setting moves by that signed delta times the Step. Non-CC controls in Relative mode use the pitch bend delta from the centre; a press without a delta does nothing. Rapid Relative wheel movement and repeated Step presses are coalesced over 25 ms into one settings write, so the setting moves by the sum of the steps.

Mappings are shared by all open inputs: a control number maps the same way whichever input sends it, and two controllers sending the same number both act on that mapping. Press and release are paired per input, so holding the same note on two controllers and releasing them one at a time fires the release mapping once per controller. A second controller on another bus therefore extends the same control surface; to keep two controllers' identical controls apart, give them different MIDI channels or controller numbers on the controller itself. A tune mapping is the normal case: in **Add mapping…** choose Target `Device`, Setting `centerFrequency`, Mode `Relative`, Step `500`, click **Learn** and turn the wheel. Each detent of the wheel moves the receiver by the decoded delta times 500 Hz. To drive two channels with one controller, leave one mapping on `Current selection` and pin another mapping to a fixed `R<i>:<j>` channel, e.g. `audioMute` on channel 0 and `audioMute` on channel 1. Similarly Target next and Target previous are the `Target next` and `Target previous` commands, and audio mute is Target `Channel`, Setting `audioMute`, Mode `Toggle`. A fader is Mode `Absolute` with `From` and `To` in the setting's units: e.g. CC 7 on `volume` from 0 to 100, or a velocity pad on `rfBandwidth` from 500 to 5000.

<h2>Report</h2>

The feature exposes what the panel shows as its WebAPI report, `GET /sdrangel/featureset/feature/<index>/report`: `runningState` (0 not started, 1 idle, 2 running, 3 error), `openedPorts` (the MIDI inputs actually open, empty while stopped) and `events`, the same list the **Last events** monitor shows (oldest first, at most the 100 most recent). Each event carries `timestampMs`, `kind`, `channel`, `number`, `value`, `input` (the input it came from), `mapping` (the first mapping matching the control or -1), `firedMapping` (the mapping that acted or -1), `pending` (a coalesced write still waiting), `detail` (relative delta, signed step count, absolute source value, new toggle state or 0 for a command) and `applied` (whether the setting was patched or the command did something). The events are cleared when the mappings are replaced, as the monitor list is.

<h2 id="cc-format">CC format</h2>

An endless knob has no absolute position; it sends relative changes, encoded in three common ways. Pick the one the controller uses:

* **1/127 (Numark)**: 1 is +1, 63 is +63, 64 and 0 do nothing, 65 is −63 and 127 is −1.
* **Binary offset (64 = centre)**: the value minus 64 gives the step, so 65 is +1, 63 is −1, 127 is +63, 0 is −64, and 64 does nothing.
* **Two's complement**: values 1 to 63 are +1 to +63, values 64 to 127 are −64 to −1 (so 127 is −1 and 64 is −64).

| Value | 1/127 | Binary offset | Two's complement |
| ----- | ----- | ------------- | ---------------- |
| 0 | 0 | −64 | 0 |
| 1 | +1 | −63 | +1 |
| 63 | +63 | −1 | +63 |
| 64 | 0 | 0 | −64 |
| 65 | −63 | +1 | −63 |
| 127 | −1 | +63 | −1 |

<h2>Numark Orbit example</h2>

The Numark Orbit is a class-compliant MIDI controller; its mapping is stored on the device itself and needs no driver:

* Its 16 pads send Notes 36 to 51: pad 1 is Note 36, pad 2 Note 37, pad 4 Note 39, pad 5 Note 40. The four banks of pads use MIDI channels 1 to 4 (bank 1 sends on channel 1).
* Its control wheel sends CC 1 on channel 1 with values centred on 64: two steps per detent (64 ± 2 per click), so it uses the **Binary offset (64 = centre)** format. With Step 500 Hz one click moves the receiver 1000 Hz.

Set **MIDI Input** to `Numark ORBIT` and **CC format** to `Binary offset (64 = centre)`. Then add the mappings and learn each control:

| Target | Setting | Mode | Step | Control to learn | On the Orbit |
| ------ | ------- | ---- | ---- | ---------------- | ------------ |
| Device | `centerFrequency` | Relative | 500 | `Control change 1, channel 1` | turn the wheel |
| Channel | `audioMute` | Toggle | — | `Note 39, channel 1` | pad 4 |
| Command | `Device start/stop` | — | — | `Note 40, channel 1` | pad 5 |
| Device | `centerFrequency` | Step up | 1000 | `Note 36, channel 1` | pad 1 |
| Device | `centerFrequency` | Step down | 1000 | `Note 37, channel 1` | pad 2 |
| Command | `Target next` | — | — | `Note 41, channel 1` | pad 6 |
| Command | `Target previous` | — | — | `Note 42, channel 1` | pad 7 |

Other pads of the four banks can be used by learning their notes.
