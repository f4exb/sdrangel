///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2016 Andreas Eversberg <jolly@eversberg.eu>                     //
// Copyright (C) 2026 Vasyl Samoilov <vasyl.samoilov@gmail.com>                  //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
//                                                                               //
// This program is distributed in the hope that it will be useful,               //
// but WITHOUT ANY WARRANTY; without even the implied warranty of                //
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the                  //
// GNU General Public License V3 for more details.                               //
//                                                                               //
// You should have received a copy of the GNU General Public License             //
// along with this program. If not, see <http://www.gnu.org/licenses/>.          //
///////////////////////////////////////////////////////////////////////////////////

#include "ampschannel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>

#include "ampsmessages.h"

namespace modemamps
{

namespace
{

// the DC filter ahead of the FSK and the SAT (its emphasis state's high pass), 100 Hz: the speech
// path's own 300 Hz high passes make the band (at 300 Hz this one took 3 dB of the speech there);
// fast enough for the 3 ms of RECC dotting (30 Hz is not)
const double kDcCutoff = 100.0;
// the RVC: the longest wait for the next word of a message (s)
const double kRvcNextWordMax = 0.25;

} // namespace

AmpsChannel::AmpsChannel(AmpsSystem& system, int index, double sampleRate) :
    m_system(system),
    m_air(ampsAir(system.config().variant)),
    m_index(index),
    m_control(system.config().channels[static_cast<size_t>(index)].type != AmpsChannelType::Voice),
    m_scc(system.config().channels[static_cast<size_t>(index)].scc),
    m_sampleRate(sampleRate),
    m_rxMode(AmpsMode::Off),
    m_txMode(AmpsMode::Off),
    m_dcFilter(kDcCutoff, sampleRate, 1),
    m_dcAlpha(1.0 / (0.010 * sampleRate)),
    m_reverse(m_air, sampleRate, false),
    m_focc(m_air),
    m_sat(m_air, sampleRate),
    m_fastTone(m_air, sampleRate),
    m_satTone(m_air, sampleRate, system.config().channels[static_cast<size_t>(index)].scc),
    m_rxSpeech(m_air, sampleRate),
    m_txSpeech(m_air, sampleRate),
    m_rxMeter(m_air.voiceMaxDeviation / m_air.speechDeviation, m_air.speechDeviation),
    m_txMeter(m_air.voiceMaxDeviation / m_air.speechDeviation, m_air.speechDeviation),
    m_modulator(sampleRate, m_air.bitRate, m_air.fskDeviation)
{
    m_reverse.setChannel(m_control ? ReverseReceiver::ChannelRecc : ReverseReceiver::ChannelRvc);
    m_reverse.setBurstHandler([this](const ReverseBurst& b) { return burst(b); });

    m_assembler.setSystemInfo(system.config().si);
    m_assembler.setMessageSink([this](const ReccMessage& message) {
        // the signal of its bursts: the deviation from the bits' two values, how alike the bits
        // are, the offset the DC filter took away
        ReccMessage m = message;
        if (m_signalBits > 0)
        {
            const double swing = m_signalSwing / m_signalBits;
            const double square = m_signalSquare / m_signalBits;
            m.deviationHz = m_air.fskDeviation * swing;
            m.offsetHz = m_signalOffset / m_signalBursts;
            m.spread = swing > 0.0 ? std::sqrt(std::max(0.0, square - swing * swing)) / swing : 0.0;
        }
        // the words it came in: an origination without a word of digits has no number at all
        char signal[128];
        if (m.deviationHz > 0.0) {
            std::snprintf(signal, sizeof(signal), " (%d words, data %.1f kHz, %.0f %%, %+.0f Hz, spread %.0f %%)", m.words,
                m.deviationHz / 1e3, 100.0 * m.deviationHz / m_air.fskDeviation, m.offsetHz, 100.0 * m.spread);
        } else {
            std::snprintf(signal, sizeof(signal), " (%d words)", m.words);
        }
        trace(false, describeRecc(m_system.config().variant, m) + signal);
        m_system.receivedRecc(m_index, m);
    });
    m_assembler.setDropSink([this](const char *reason) { trace(false, std::string("(a message dropped: ") + reason + ")"); });

    m_focc.setSystemInfo(system.config().si);
    m_focc.setRegistrationId([]() { return static_cast<uint32_t>(std::time(nullptr)); });
    m_focc.setMessageSource([this](FoccMessage& m) {
        const bool any = m_system.nextFocc(m_index, m);
        if (any) {
            trace(true, describeFocc(m_system.config().variant, m));
        }
        return any;
    });
    m_fvc.setWordSource([this](uint64_t& w) {
        const bool any = m_system.nextFvc(m_index, w);
        if (any)
        {
            for (const std::string& line : m_fvcTrace.add(w)) {
                trace(true, line);
            }
        }
        return any;
    });

    m_sat.setSatSink([this](int scc, double) {
        // the detector starts afresh with a change of mode and finds the same SAT again: shown once
        if (scc != m_tracedSat)
        {
            trace(false, scc < 0 ? std::string("SAT lost")
                : "SAT " + std::to_string(static_cast<int>(satFrequency(scc))) + " Hz (SCC " + std::to_string(scc) + ")");
            m_tracedSat = scc;
        }
        m_system.satChanged(m_index, scc);
    });
    m_sat.setToneSink([this](bool on, double, double length) {
        // the tone is no speech, nor is the noise when the phone's transmitter goes off at its end
        // (before the end is detected): the meter of the phone's speech pauses while it is on. It
        // goes on again only with the next block (receive()): the end of a release tone releases
        // the call there, and the rest of this block is still the noise of the phone gone
        m_toneOn = on;
        if (on) {
            m_rxSpeech.setMeter(nullptr);
        }
        if (on)
        {
            trace(false, "ST on");
        }
        else
        {
            char text[48];
            std::snprintf(text, sizeof(text), "ST off, %.2f s long", length);
            trace(false, text);
        }
        m_system.signallingTone(m_index, on, length);
    });
    m_fastTone.setToneSink([this](bool on) {
        trace(false, on ? "ST gate on" : "ST gate off");
        m_system.signallingToneGate(m_index, on);
    });
    m_rxSpeech.setSink([this](float* s, int n) { m_system.audioFromMobile(m_index, s, n); });
    m_txSpeech.setPull([this](float* s, int n) { m_system.audioToMobile(m_index, s, n); });

    // the FOCC in the control mode, else the FVC (a combined channel CC/PC/VC is either, by mode)
    m_modulator.setBitSource([this]() { return m_txMode == AmpsMode::Control ? m_focc.nextBit() : m_fvc.nextBit(); });
}

bool AmpsChannel::burst(const ReverseBurst& b)
{
    if (m_rxMode == AmpsMode::Control)
    {
        if (!b.valid())
        {
            m_assembler.lost();
            return false;
        }
        // the colour code of the seizure precursor, before the first word: ours, with at most one
        // bit error (553-A 3.6.3.2), else the message is another base station's
        if (b.first)
        {
            const int own = m_system.config().si.dcc;
            m_foreign = b.dcc != own;
            if (m_foreign)
            {
                trace(false, b.dcc < 0 ? std::string("access without a readable colour code (DCC): ignored")
                    : "access with DCC " + std::to_string(b.dcc) + ", not ours (" + std::to_string(own)
                        + "): another base station's phone or its image, ignored");
            }
        }
        if (m_foreign)
        {
            m_assembler.lost();
            return false;
        }
        // the signal of the message's bursts, from its first word on
        if (b.first)
        {
            m_signalSwing = m_signalSquare = m_signalOffset = 0.0;
            m_signalBits = 0;
            m_signalBursts = 0;
        }
        for (const std::pair<float, float>& h : b.halves)
        {
            const double swing = std::fabs(h.second - h.first) / 2.0;
            m_signalSwing += swing;
            m_signalSquare += swing * swing;
        }
        m_signalBits += static_cast<int>(b.halves.size());
        m_signalOffset += m_dcNow;
        m_signalBursts++;
        return m_assembler.word(b.word(), b.first);
    }

    // RVC: an order confirmation (T 1); the called address of a flash is not taken yet
    if (b.valid()) {
        trace(false, describeRvc(b.word()));
    }
    // the called address (T 0), the answer to Send Called-Address: 8 digits a word, F 1 the first,
    // NAWC the words still to come (553-A 2.7.2.1). A word that does not follow the one before (F 0
    // with no message coming, or a NAWC not one less) or comes more than 250 ms after it means a
    // word was lost: the message is dropped, not taken with digits missing (a word
    // block is 48 ms)
    if (b.valid() && wordField(words::kRvcDigits, b.word(), "T") == 0)
    {
        const uint64_t w = b.word();
        const int nawc = static_cast<int>(wordField(words::kRvcDigits, w, "NAWC"));
        const bool late = static_cast<double>(m_received - m_calledWordAt) > kRvcNextWordMax * m_sampleRate;

        m_calledWordAt = m_received;
        if (wordField(words::kRvcDigits, w, "F") == 1)
        {
            m_calledAddress.clear();
            m_calledNawc = nawc;
        }
        else if (m_calledNawc == 0 || nawc != m_calledNawc - 1 || late)
        {
            trace(false, m_calledNawc == 0 ? "called address word dropped: its first word lost"
                : late ? "called address dropped: no word for 250 ms" : "called address dropped: a word lost (NAWC)");
            m_calledAddress.clear();
            m_calledNawc = 0;
            return false;
        }
        else
        {
            m_calledNawc = nawc;
        }
        for (int i = 1; i <= 8; i++)
        {
            const char d = codeDigit(static_cast<int>(wordField(words::kRvcDigits, w, "DIGIT " + std::to_string(i))));
            if (d != 0) {
                m_calledAddress += d;
            }
        }
        if (nawc != 0) {
            return true;                    // the next word follows
        }
        m_system.receivedRvcCalledAddress(m_index, m_calledAddress);
        m_calledAddress.clear();
        m_calledNawc = 0;
        return false;
    }
    if (b.valid() && wordField(words::kRvcOrderConfirmation, b.word(), "T") == 1)
    {
        m_system.receivedRvcOrder(m_index, static_cast<uint8_t>(wordField(words::kRvcOrderConfirmation, b.word(), "ORDER")),
            static_cast<uint8_t>(wordField(words::kRvcOrderConfirmation, b.word(), "ORDQ")));
    }
    return false;
}

// The meters measure the speech of a call (as NMT's): from the first speech of a call, the
// orders in between not counted, to its end with the channel off; the last call's stay readable.
void AmpsChannel::meterMode(AmpsMode mode)
{
    if (mode == AmpsMode::Audio && !m_meterLive)
    {
        m_rxMeter.reset();
        m_txMeter.reset();
        m_meterCall++;
        m_meterLive = true;
        m_meterNumber.clear();
        for (const AmpsSystem::TransactionInfo& t : m_system.transactions())
        {
            if (t.channel == m_index) {
                m_meterNumber = t.subscriber.number(m_system.config().variant);
            }
        }
        m_meterLimitedStart = m_txSpeech.limited();
    }
    // the call ends when the channel leaves it: off, or the combined channel the control channel again
    if (mode == AmpsMode::Off || mode == AmpsMode::Control) {
        m_meterLive = false;
    }
    m_toneOn = false;                   // the detector starts afresh with the mode
    m_rxSpeech.setMeter(mode == AmpsMode::Audio ? &m_rxMeter : nullptr);
    m_txSpeech.setMeter(mode == AmpsMode::Audio ? &m_txMeter : nullptr);
}

AmpsChannel::Speech AmpsChannel::speech() const
{
    Speech s;

    s.call = m_meterCall;
    s.live = m_meterLive;
    s.number = m_meterNumber;
    s.rxRecent = m_rxMeter.recent();
    s.txRecent = m_txMeter.recent();
    s.rxCall = m_rxMeter.call();
    s.txCall = m_txMeter.call();
    s.limited = m_txSpeech.limited() - m_meterLimitedStart;
    return s;
}

void AmpsChannel::trace(bool toPhone, const std::string& text)
{
    if (m_traceTap) {
        m_traceTap(toPhone, text);
    }
}

void AmpsChannel::receive(const float* samples, int length)
{
    m_received += static_cast<uint64_t>(length);       // the time of the tone's end: this block's end
    m_filtered.resize(static_cast<size_t>(length));
    m_dcTrack.resize(static_cast<size_t>(length));
    for (int i = 0; i < length; i++)
    {
        m_filtered[static_cast<size_t>(i)] = static_cast<float>(m_dcFilter.process(samples[i]));
        // what the DC filter takes away, averaged over about 10 ms: the phone's frequency offset
        // (the Manchester data has no DC of its own), kept for each sample: a burst takes the value
        // of when it ended, not of the block's end (the phone may have stopped by then: noise)
        m_dcAverage += m_dcAlpha * ((samples[i] - m_filtered[static_cast<size_t>(i)]) - m_dcAverage);
        m_dcTrack[static_cast<size_t>(i)] = static_cast<float>(m_dcAverage);
    }

    const AmpsMode mode = m_system.mode(m_index);
    if (mode != m_rxMode)
    {
        // between the modes of a voice channel (an order on the FVC and back) the phone is the
        // same: the SAT detector keeps its SAT, so that a phone gone meanwhile is reported lost
        // (and the fade timer runs); keyed afresh (from off or the control channel) it starts anew.
        // A channel released and keyed again for the next call between two of its blocks shows
        // two voice modes here: the system has forgotten the SAT then, and so does the detector.
        const auto voice = [](AmpsMode m) { return m == AmpsMode::Audio || m == AmpsMode::Silence || m == AmpsMode::Frame; };
        m_reverse.setChannel(mode == AmpsMode::Control ? ReverseReceiver::ChannelRecc : ReverseReceiver::ChannelRvc);
        m_reverse.reset();
        m_sat.reset(voice(m_rxMode) && voice(mode) && m_sat.sat() == m_system.sat(m_index));
        m_rxSpeech.reset();
        m_rxMode = mode;
        meterMode(mode);
    }
    // the meter after the phone's tone (the tone sink stops it at once, it goes on again here)
    m_rxSpeech.setMeter(m_rxMode == AmpsMode::Audio && !m_toneOn ? &m_rxMeter : nullptr);

    const float* s = m_filtered.data();
    // the gate in the conversation only; started afresh, and a gate left open closed, when it stops
    const bool gate = mode != AmpsMode::Off && mode != AmpsMode::Control && m_system.toneGateWanted(m_index);
    if (gate != m_gateRunning)
    {
        m_fastTone.reset();
        m_gateRunning = gate;
        if (!gate) {
            m_system.signallingToneGate(m_index, false);
        }
    }
    if (gate) {
        m_fastTone.process(s, length);
    }
    switch (mode)
    {
    case AmpsMode::Off:
        break;
    case AmpsMode::Control:
        reverse(s, length);
        break;
    case AmpsMode::Audio:
    case AmpsMode::Frame:
        m_sat.process(s, length);
        reverse(s, length);
        m_rxSpeech.process(s, length);
        break;
    case AmpsMode::Silence:
        m_sat.process(s, length);
        reverse(s, length);
        break;
    }
}

// The reverse receiver in pieces of about 1 ms: a burst it finds ends in the piece, and the offset
// it takes (m_dcNow) is the one at the piece's end.
void AmpsChannel::reverse(const float* s, int length)
{
    const int piece = std::max(1, static_cast<int>(m_sampleRate / 1000.0));
    for (int pos = 0; pos < length; pos += piece)
    {
        const int n = std::min(piece, length - pos);
        m_dcNow = m_dcTrack[static_cast<size_t>(pos + n - 1)];
        m_reverse.process(s + pos, n);
    }
}

void AmpsChannel::render(float* samples, int length)
{
    int pos = 0;

    while (pos < length)
    {
        const AmpsMode mode = m_system.mode(m_index);
        float* s = samples + pos;
        const int remaining = length - pos;

        if (mode != m_txMode)
        {
            m_modulator.reset();
            if (mode == AmpsMode::Frame)
            {
                m_fvc.reset();
                m_fvcTrace.reset();
            }
            // a voice channel keyed for a call and off after it
            if (m_txMode == AmpsMode::Off && !m_control)
            {
                trace(true, "keyed, SAT " + std::to_string(static_cast<int>(satFrequency(m_scc))) + " Hz");
                m_tracedSat = -1;           // a call: its phone's SAT is new
            }
            if (mode == AmpsMode::Off && !m_control) {
                trace(true, "off");
            }
            // the combined channel (CC/PC/VC) between its two roles
            if (m_txMode == AmpsMode::Control && mode != AmpsMode::Control)
            {
                trace(true, "the voice channel of a call, SAT " + std::to_string(static_cast<int>(satFrequency(m_scc))) + " Hz");
                m_tracedSat = -1;
            }
            if (m_txMode != AmpsMode::Control && m_txMode != AmpsMode::Off && mode == AmpsMode::Control) {
                trace(true, "the control channel again");
            }
            m_txMode = mode;
        }

        switch (mode)
        {
        case AmpsMode::Off:
            std::fill(s, s + remaining, 0.0f);
            pos = length;
            break;
        case AmpsMode::Control:
            pos += m_modulator.render(s, remaining, false);
            break;
        case AmpsMode::Silence:
            std::fill(s, s + remaining, 0.0f);
            m_satTone.add(s, remaining);
            pos = length;
            break;
        case AmpsMode::Audio:
            m_txSpeech.generate(s, remaining);
            m_satTone.add(s, remaining);
            pos = length;
            break;
        case AmpsMode::Frame:
        {
            // the orders in place of the speech, no SAT; when they end the system has
            // changed the mode for the rest
            const int n = m_modulator.render(s, remaining, false);
            pos += n;
            if (n < remaining && m_system.mode(m_index) == AmpsMode::Frame)
            {
                std::fill(samples + pos, samples + length, 0.0f);
                pos = length;
            }
            break;
        }
        }
    }
}

} // namespace modemamps
