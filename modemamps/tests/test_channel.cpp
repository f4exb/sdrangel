///////////////////////////////////////////////////////////////////////////////////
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

#include <algorithm>
#include <cstdlib>

#include "ampschannel.h"
#include "phone.h"

static const uint32_t kMin1 = ReccAssembler::min1Of(AmpsVariant::Amps, "2177526");
static const uint16_t kMin2 = ReccAssembler::min2Of("216");

static std::vector<uint64_t> registrationWords()
{
    return {encodeWord(words::kReccA, {{"F", 1}, {"NAWC", 2}, {"T", 1}, {"S", 1}, {"E", 1}, {"SCM", 0xa}, {"MIN1", kMin1}}),
        encodeWord(words::kReccB, {{"NAWC", 1}, {"ORDQ", 3}, {"ORDER", kOrderRegistration}, {"MIN2", kMin2}}),
        encodeWord(words::kReccSerial, {{"NAWC", 0}, {"SERIAL", 0xe0ec3aac}})};
}

static std::vector<uint64_t> originationWords(uint32_t min1 = kMin1)
{
    return {encodeWord(words::kReccA, {{"F", 1}, {"NAWC", 3}, {"T", 1}, {"S", 1}, {"E", 1}, {"SCM", 0xa}, {"MIN1", min1}}),
        encodeWord(words::kReccB, {{"NAWC", 2}, {"ORDER", kOrderPage}, {"MIN2", kMin2}}),
        encodeWord(words::kReccSerial, {{"NAWC", 1}, {"SERIAL", 0xe0ec3aac}}),
        encodeWord(words::kReccDigits, {{"NAWC", 0}, {"DIGIT 1", 5}, {"DIGIT 2", 5}, {"DIGIT 3", 5}})};
}

struct Bench
{
    modemcellular::SampleClock clock{kRate};
    AmpsSystem system;
    AmpsChannel cc;
    AmpsChannel vc;
    AmpsChannel vc2;                    // 359, SAT colour code 1: the channel of a handoff
    SatTone phoneSatTone2{kAmps, kRate, 1};    // the phone transponding its SAT there
    bool onVoice2 = false;
    FoccReader focc;
    PhoneTx phone;
    PhoneTx vcPhone;                    // the phone's messages on the RVC
    bool vcData = false;
    SatDetector phoneSat{kAmps, kRate}; // the phone hears the SAT of the voice channel
    SatTone phoneSatTone{kAmps, kRate, 0};      // and transponds it
    bool onVoice = false;
    bool tone = false;
    double toneLevel = 1.0;             // of the FSK deviation
    double speechHz = 0.0;              // the phone's speech: a tone of 2.9 kHz deviation, 0 none
    std::vector<float> fromPhone;       // the speech of the phone to the network
    AmpsRxSpeech* reference = nullptr;  // fed what the voice channel receives
    bool carrierLost = false;           // the phone's transmitter off while it is on the channel
    int heardSat = -2;
    std::vector<std::string> calls;
    int registrations = 0;
    int clears = 0;
    double toneAt = 0.0;
    double vc1kHz = 0.0;
    double vcPower = 0.0;
    double vc2Power = 0.0;
    double t = 0.0;

    static AmpsSystemConfig config(int dcc = 0)
    {
        AmpsSystemConfig c;
        c.si.sid = 54;
        c.si.dcc = static_cast<uint8_t>(dcc);
        c.channels = {{353, AmpsChannelType::ControlPaging, 0}, {356, AmpsChannelType::Voice, 0},
            {359, AmpsChannelType::Voice, 1}};
        return c;
    }

    explicit Bench(int dcc = 0) :
        system(clock, config(dcc)),
        cc(system, 0, kRate),
        vc(system, 1, kRate),
        vc2(system, 2, kRate)
    {
        system.setRegistrationHandler([this](const AmpsSubscriber&, bool) { registrations++; });
        system.setCallHandler([this](const AmpsSubscriber&, const std::string& d) {
            calls.push_back(d);
            return true;
        });
        system.setClearHandler([this](const AmpsSubscriber&) { clears++; });
        // the network sends a 1 kHz tone at the speech level
        system.setAudioHandlers([this](const AmpsSubscriber&, const float* s, int n) { fromPhone.insert(fromPhone.end(), s, s + n); },
            [this](const AmpsSubscriber&, float* s, int n) {
            for (int i = 0; i < n; i++) {
                s[i] = static_cast<float>(std::sin(2.0 * kPi * 1000.0 * (m_callSamples++) / 8000.0));
            }
        });
        phoneSat.setSatSink([this](int scc, double) { heardSat = scc; });
    }

    void run(double seconds)
    {
        std::vector<float> in(kBlock), out(kBlock);
        for (int b = 0; b < static_cast<int>(seconds * 100.0); b++)
        {
            // the phone towards the base
            phone.render(in.data(), kBlock);
            cc.receive(in.data(), kBlock);
            std::fill(in.begin(), in.end(), 0.0f);
            if (onVoice && (vcPhone.sending() || vcData))
            {
                // a message on the RVC in place of the SAT (blank and burst)
                vcData = vcPhone.render(in.data(), kBlock) > 0;
            }
            else if (onVoice && carrierLost)
            {
                // the phone's transmitter off: the FM demodulator gives noise at full deviation
                for (int i = 0; i < kBlock; i++)
                {
                    m_noise = m_noise * 1103515245u + 12345u;
                    in[i] = static_cast<float>((static_cast<double>(m_noise >> 8) / 16777216.0 * 2.0 - 1.0) * 2.0 * kAmps.voiceMaxDeviation);
                }
            }
            else if (onVoice)
            {
                phoneSatTone.add(in.data(), kBlock);
                for (int i = 0; tone && i < kBlock; i++) {
                    in[i] += static_cast<float>(toneLevel * kAmps.fskDeviation * std::sin(2.0 * kPi * kAmps.signallingToneHz * (t + i / kRate)));
                }
                for (int i = 0; speechHz > 0.0 && i < kBlock; i++) {
                    in[i] += static_cast<float>(2900.0 * std::sin(2.0 * kPi * speechHz * (t + i / kRate)));
                }
            }
            if (reference) {
                reference->process(in.data(), kBlock);
            }
            vc.receive(in.data(), kBlock);
            std::fill(in.begin(), in.end(), 0.0f);
            if (onVoice2) {
                phoneSatTone2.add(in.data(), kBlock);
            }
            vc2.receive(in.data(), kBlock);
            // the base towards the phone
            cc.render(out.data(), kBlock);
            focc.process(out.data(), kBlock);
            vc2.render(out.data(), kBlock);
            vc2Power = 0.0;
            for (int i = 0; i < kBlock; i++) {
                vc2Power += out[i] * out[i] / kBlock;
            }
            vc.render(out.data(), kBlock);
            phoneSat.process(out.data(), kBlock);
            double re = 0.0, im = 0.0, p = 0.0;
            for (int i = 0; i < kBlock; i++)
            {
                re += out[i] * std::cos(2.0 * kPi * 1000.0 * (t + i / kRate));
                im += out[i] * std::sin(2.0 * kPi * 1000.0 * (t + i / kRate));
                p += out[i] * out[i];
            }
            vc1kHz = 2.0 * std::sqrt(re * re + im * im) / kBlock;
            vcPower = p / kBlock;
            clock.advance(kBlock);
            system.run();
            t += kBlock / kRate;
        }
    }

    uint64_t m_callSamples = 0;
    uint32_t m_noise = 1;
};

// The offset of a message is the one while the phone sends it: a registration at +2000 Hz, then
// (the phone's transmitter off) the receiver's own DC at -3000 Hz, in 100 ms blocks so that a
// block ends well after the message. Each 100 ms the message may start anywhere in the block.
static void testOffsetAtBurst()
{
    for (int start = 0; start < 5; start++)
    {
        modemcellular::SampleClock clock{kRate};
        AmpsSystem system(clock, Bench::config());
        AmpsChannel cc(system, 0, kRate);
        std::vector<double> offsets;
        cc.setTraceTap([&offsets](bool toPhone, const std::string& text) {
            const size_t at = text.find(" Hz, spread");
            if (toPhone || at == std::string::npos) {
                return;
            }
            const size_t from = text.rfind(", ", at);
            offsets.push_back(std::atof(text.substr(from + 2, at - from - 2).c_str()));
        });
        PhoneTx phone;
        const int block = static_cast<int>(kRate / 10.0);
        std::vector<float> in(static_cast<size_t>(block));
        bool sent = false;
        for (int b = 0; b < 30; b++)
        {
            // the message starts a fifth of a block later each run
            if (b == 2 && !sent)
            {
                std::vector<float> lead(static_cast<size_t>(start * block / 5), -3000.0f);
                cc.receive(lead.data(), static_cast<int>(lead.size()));
                phone.send(reccMessage(0, registrationWords()));
                sent = true;
            }
            const bool sending = phone.sending();
            const int done = phone.render(in.data(), block);
            for (int i = 0; i < block; i++) {
                in[static_cast<size_t>(i)] += (sending && i < done) ? 2000.0f : -3000.0f;
            }
            cc.receive(in.data(), block);
            clock.advance(block);
            system.run();
        }
        std::printf("offset with the message starting %d/5 into a block: %s Hz\n", start,
            offsets.empty() ? "none" : std::to_string(offsets.front()).c_str());
        CHECK(offsets.size() == 1 && !offsets.empty() && std::fabs(offsets.front() - 2000.0) < 150.0);
    }
}

// The whole of a phone's call through the channels: the overhead train, a registration and its
// acknowledgement, an origination, the designation, the voice channel with SAT, speech, the
// phone's release by its tone
static void testCall()
{
    Bench b;

    b.run(1.0);
    CHECK(heardWord(b.focc.words, [](uint64_t w) {
        return wordField(words::kSystemParameter1, w, "OHD") == kOhdSystemParameter1 && wordField(words::kSystemParameter1, w, "SID1") == 27;
    }));
    CHECK(heardWord(b.focc.words, [](uint64_t w) { return wordField(words::kControlFiller, w, "OHD") == kOhdControlFiller; }));

    b.phone.send(reccMessage(0, registrationWords()));
    b.run(1.0);
    CHECK(b.registrations == 1);
    CHECK(heardWord(b.focc.words, [](uint64_t w) {
        return wordField(words::kExtendedAddressOrder, w, "T1T2") == kT1T2Next && wordField(words::kExtendedAddressOrder, w, "SCC") == 3
            && wordField(words::kExtendedAddressOrder, w, "ORDER") == kOrderRegistration && wordField(words::kExtendedAddressOrder, w, "MIN2") == kMin2;
    }));

    b.focc.words.clear();
    b.phone.send(reccMessage(0, originationWords()));
    b.run(1.0);
    CHECK(b.calls.size() == 1 && !b.calls.empty() && b.calls[0] == "555");
    CHECK(heardWord(b.focc.words, [](uint64_t w) {
        return wordField(words::kExtendedAddressChannel, w, "T1T2") == kT1T2Next && wordField(words::kExtendedAddressChannel, w, "SCC") == 0
            && wordField(words::kExtendedAddressChannel, w, "CHAN") == 356;
    }));

    // the phone goes to the voice channel: it hears the SAT and transponds it
    b.run(0.5);
    CHECK(b.heardSat == 0);
    b.onVoice = true;
    b.run(1.0);
    CHECK(b.system.mode(1) == AmpsMode::Audio);
    // the network's 1 kHz at the speech level, about 1.27 of 2.9 kHz after gain, compressor and emphasis
    CHECK(b.vc1kHz > 0.9 * kAmps.speechDeviation && b.vc1kHz < 1.6 * kAmps.speechDeviation);

    // the meters of the call: the network's tone to the phone, from the phone only its SAT (notched
    // out: measured, low)
    AmpsChannel::Speech s = b.vc.speech();
    AmpsSubscriber phone;
    phone.min1 = kMin1;
    phone.min2 = kMin2;
    CHECK(s.call == 1 && s.live && s.number == phone.number(AmpsVariant::Amps));
    CHECK(s.txRecent.samples > 0 && s.txRecent.levelDb() > -3.0 && s.txRecent.levelDb() < 3.0);
    CHECK(s.rxRecent.samples > 0 && s.rxRecent.levelDb() < -30.0);

    // a flash (its tone of 0.4 s): the network is told, a second later it asks for the called
    // address (Send Called-Address on the FVC); the phone sends the digits dialled on the RVC
    std::vector<std::string> flashes;
    std::vector<std::string> sent;
    b.system.setFlashHandler([&flashes](const AmpsSubscriber&, const std::string& d) { flashes.push_back(d); });
    b.vc.setTraceTap([&sent](bool toPhone, const std::string& text) {
        if (toPhone) {
            sent.push_back(text);
        }
    });
    b.tone = true;
    b.run(0.4);
    b.tone = false;
    b.run(2.0);                         // the tone's end is detected some 0.3 s late, then 1 s, then the order
    CHECK(flashes.size() == 1 && !flashes.empty() && flashes[0].empty());
    CHECK(std::find(sent.begin(), sent.end(), "Send Called-address") != sent.end());
    CHECK(b.system.mode(1) == AmpsMode::Audio);
    const uint64_t d1 = encodeWord(words::kRvcDigits, {{"F", 1}, {"NAWC", 1}, {"T", 0}, {"DIGIT 1", 5}, {"DIGIT 2", 5},
        {"DIGIT 3", 5}, {"DIGIT 4", 1}, {"DIGIT 5", 2}, {"DIGIT 6", 3}, {"DIGIT 7", 4}, {"DIGIT 8", 5}});
    const uint64_t d2 = encodeWord(words::kRvcDigits, {{"F", 0}, {"NAWC", 0}, {"T", 0}, {"DIGIT 1", 6}});
    b.vcPhone.send(rvcMessage({d1, d2}));
    b.run(0.5);
    CHECK(flashes.size() == 2 && flashes[1] == "555123456");
    CHECK(b.clears == 0 && b.system.mode(1) == AmpsMode::Audio);

    // a word lost: its message is dropped (553-A 2.7.2.1), not taken with digits
    // missing: the second word alone (its first lost), a second word with the first's NAWC, and a
    // second word 0.4 s after the first
    std::vector<std::string> heard;
    b.vc.setTraceTap([&heard](bool toPhone, const std::string& text) {
        if (!toPhone) {
            heard.push_back(text);
        }
    });
    const auto heardLine = [&heard](const std::string& text) { return std::find(heard.begin(), heard.end(), text) != heard.end(); };
    std::vector<std::string> logs;
    b.system.setLogHandler([&logs](const std::string& text) { logs.push_back(text); });
    b.vcPhone.send(rvcMessage({d2}));
    b.run(0.3);
    CHECK(heardLine("called address word dropped: its first word lost"));
    const uint64_t d2Nawc1 = encodeWord(words::kRvcDigits, {{"F", 0}, {"NAWC", 1}, {"T", 0}, {"DIGIT 1", 6}});
    b.vcPhone.send(rvcMessage({d1, d2Nawc1}));
    b.run(0.5);
    CHECK(heardLine("called address dropped: a word lost (NAWC)"));
    b.vcPhone.send(rvcMessage({d1}));
    b.run(0.4);
    b.vcPhone.send(rvcMessage({d2}));
    b.run(0.3);
    CHECK(heardLine("called address dropped: no word for 250 ms"));
    // none of them reached the system; two words that follow still do (not asked for now: logged)
    CHECK(logs.empty());
    b.vcPhone.send(rvcMessage({d1, d2}));
    b.run(0.3);
    CHECK(logs.size() == 1 && !logs.empty() && logs[0].find("called address 555123456 not asked for") != std::string::npos);
    CHECK(flashes.size() == 2 && b.clears == 0);

    // its tone of 1.7 s releases the call, then its transmitter goes off (noise until the tone's
    // end is detected), the voice channel goes off
    const modemcellular::SpeechStats before = b.vc.speech().rxCall;
    b.tone = true;
    b.run(1.7);
    b.tone = false;
    b.carrierLost = true;
    b.run(0.6);
    b.carrierLost = false;
    CHECK(b.clears == 1 && b.system.mode(1) == AmpsMode::Off);
    // the call ended; its meters stay readable; the tone and the noise at its end are no speech
    s = b.vc.speech();
    CHECK(s.call == 1 && !s.live && s.txCall.samples > 0);
    CHECK(s.rxCall.atLimit == before.atLimit && s.rxCall.peak == before.peak);
    b.onVoice = false;
    b.run(0.1);
    CHECK(b.vcPower == 0.0);
}

// The release at any time within the blocks: the end of its tone is found anywhere in a block, the
// noise of the phone gone after it is never speech (the meter goes on again only with the next
// block, where the call is released)
static void testReleaseNoMeter()
{
    for (int k = 0; k < 12; k++)
    {
        Bench b;
        b.phone.send(reccMessage(0, originationWords()));
        b.run(1.5);
        b.onVoice = true;
        b.run(1.0 + 0.0137 * k);        // steps that are no multiple of a block
        CHECK(b.system.mode(1) == AmpsMode::Audio);
        b.tone = true;
        b.run(1.7);
        // the meter paused with the tone
        const modemcellular::SpeechStats before = b.vc.speech().rxCall;
        b.tone = false;
        b.carrierLost = true;
        b.run(0.6);
        b.carrierLost = false;
        CHECK(b.clears == 1 && b.system.mode(1) == AmpsMode::Off);
        const modemcellular::SpeechStats after = b.vc.speech().rxCall;
        CHECK(after.samples == before.samples && after.atLimit == before.atLimit && after.peak == before.peak);
    }
}

// A flash a little short, long or weak (553-A 2.6.4.4: 400 ms) at any time within the windows is
// a flash: the tone is on after 4 windows (with 6, 400 ms, many were missed),
// its length the windows it lasted
static void testFlashLengths()
{
    const double lengths[] = {0.333, 0.367, 0.4, 0.45, 0.55};
    const double levels[] = {1.0, 0.3};
    int taken = 0;
    int tries = 0;

    for (double length : lengths)
    {
        for (double level : levels)
        {
            for (int k = 0; k < 4; k++)
            {
                Bench b;
                int flashes = 0;
                b.system.setFlashHandler([&flashes](const AmpsSubscriber&, const std::string&) { flashes++; });
                b.phone.send(reccMessage(0, originationWords()));
                b.run(1.5);
                b.onVoice = true;
                b.run(1.0 + 0.0173 * k);
                b.toneLevel = level;
                b.tone = true;
                b.run(length);
                b.tone = false;
                b.run(1.0);
                tries++;
                taken += (flashes == 1 && b.clears == 0 && b.system.mode(1) == AmpsMode::Audio) ? 1 : 0;
            }
        }
    }
    CHECK(taken == tries);
}

// An order given 100 ms into a flash (before the slow detector sees the tone, some 250 ms) waits for
// its end: the fast detector's gate holds it; the flash is taken, then the order goes
// The phone's speech through the voice channel as through the speech path alone (its 300 Hz high
// passes make the band): the DC filter ahead of it takes nearly nothing at the band edge (100 Hz:
// 0.11 dB at 311 Hz after the expander; at 300 Hz it took 5.5 dB there)
static double rmsDb(const std::vector<float>& s, size_t from)
{
    double sum = 0.0;
    for (size_t i = from; i < s.size(); i++) {
        sum += static_cast<double>(s[i]) * s[i];
    }
    return 10.0 * std::log10(sum / static_cast<double>(s.size() - from) + 1e-30);
}

static void testSpeechBandEdge()
{
    // tones not locked to the SAT (5970 Hz): with 1000 Hz the SAT's rest after the notch keeps its
    // phase to the tone, and the noise gate (a dead zone) gives a level that depends on that phase
    for (double hz : {311.0, 1013.0})
    {
        Bench b;
        b.phone.send(reccMessage(0, originationWords()));
        b.run(1.5);
        b.onVoice = true;
        b.run(1.0);
        CHECK(b.system.mode(1) == AmpsMode::Audio);
        AmpsRxSpeech reference(kAmps, kRate);
        std::vector<float> heard;
        reference.setSink([&heard](float* s, int n) { heard.insert(heard.end(), s, s + n); });
        b.reference = &reference;
        b.speechHz = hz;
        b.fromPhone.clear();
        b.run(2.0);
        const double channel = rmsDb(b.fromPhone, 8000), alone = rmsDb(heard, 8000);
        CHECK(b.fromPhone.size() >= 15000 && heard.size() >= 15000 && std::fabs(channel - alone) < 0.5);
    }
}

static void testOrderInFlash()
{
    for (int k = 0; k < 6; k++)
    {
        Bench b;
        int flashes = 0;
        std::vector<std::string> sent;
        b.system.setFlashHandler([&flashes](const AmpsSubscriber&, const std::string&) { flashes++; });
        b.phone.send(reccMessage(0, originationWords()));
        b.run(1.5);
        b.onVoice = true;
        b.run(1.0 + 0.0173 * k);
        b.vc.setTraceTap([&sent](bool toPhone, const std::string& text) {
            if (toPhone) {
                sent.push_back(text);
            }
        });
        b.tone = true;
        b.run(0.1);
        CHECK(b.system.audit("2162177526") == AmpsSystem::OrderResult::Sent);
        b.run(0.3);
        b.tone = false;
        CHECK(b.system.mode(1) == AmpsMode::Audio && sent.empty());
        b.run(0.5);
        CHECK(flashes == 1 && !sent.empty() && sent[0] == "Audit");
    }
}

// A handoff through the channels: the new channel's SAT on the air, the order on the old channel,
// the phone leaves it and transponds the new SAT (colour code 1) on 359: the detector there moves
// the call, the old channel goes off
static void testHandoff()
{
    Bench b;
    std::vector<std::string> sent;

    b.phone.send(reccMessage(0, originationWords()));
    b.run(1.5);
    b.onVoice = true;
    b.run(1.0);
    CHECK(b.system.mode(1) == AmpsMode::Audio && b.vc2Power == 0.0);
    b.vc.setTraceTap([&sent](bool toPhone, const std::string& text) {
        if (toPhone) {
            sent.push_back(text);
        }
    });
    AmpsSubscriber phone;
    phone.min1 = kMin1;
    phone.min2 = kMin2;
    CHECK(b.system.handoff(phone.number(AmpsVariant::Amps), 359) == AmpsSystem::OrderResult::Sent);
    b.run(0.3);
    CHECK(std::find(sent.begin(), sent.end(), "Handoff: CHAN 359, SCC 1 (6000 Hz), VMAC 4") != sent.end());
    CHECK(b.vc2Power > 0.0);                            // the new channel's SAT is on the air
    b.onVoice = false;
    b.onVoice2 = true;
    b.run(1.0);
    const std::vector<AmpsSystem::TransactionInfo> t = b.system.transactions();
    CHECK(t.size() == 1 && !t.empty() && t[0].state == AmpsSystem::State::Call && t[0].channel == 2);
    CHECK(b.system.mode(1) == AmpsMode::Off && b.system.mode(2) == AmpsMode::Audio && b.clears == 0);
}

// The combined channel (CC/PC/VC) through one AmpsChannel: the overhead train, the origination on
// the RECC, its own number designated, then the voice channel of the call (the phone's SAT on the
// same channel), the release tone, and the control channel again
static void testCombined()
{
    modemcellular::SampleClock clock{kRate};
    AmpsSystemConfig c;
    c.si.sid = 54;
    c.channels = {{353, AmpsChannelType::ControlPagingVoice, 0}};
    AmpsSystem system(clock, c);
    AmpsChannel ch(system, 0, kRate);
    FoccReader focc;
    PhoneTx phone;
    SatTone phoneSat{kAmps, kRate, 0};
    bool onVoice = false;
    bool tone = false;
    int clears = 0;
    double t = 0.0;
    std::vector<std::string> sent;
    std::vector<float> in(kBlock), out(kBlock);
    const auto run = [&](double seconds) {
        for (int b = 0; b < static_cast<int>(seconds * 100.0); b++)
        {
            phone.render(in.data(), kBlock);
            if (onVoice) {
                phoneSat.add(in.data(), kBlock);
            }
            for (int i = 0; tone && i < kBlock; i++) {
                in[i] += static_cast<float>(kAmps.fskDeviation * std::sin(2.0 * kPi * kAmps.signallingToneHz * (t + i / kRate)));
            }
            ch.receive(in.data(), kBlock);
            ch.render(out.data(), kBlock);
            focc.process(out.data(), kBlock);
            clock.advance(kBlock);
            system.run();
            t += kBlock / kRate;
        }
    };

    system.setCallHandler([](const AmpsSubscriber&, const std::string&) { return true; });
    system.setClearHandler([&clears](const AmpsSubscriber&) { clears++; });
    ch.setTraceTap([&sent](bool toPhone, const std::string& text) {
        if (toPhone) {
            sent.push_back(text);
        }
    });
    run(1.0);
    CHECK(heardWord(focc.words, [](uint64_t w) { return wordField(words::kControlFiller, w, "OHD") == kOhdControlFiller; }));
    phone.send(reccMessage(0, originationWords()));
    run(1.0);
    CHECK(heardWord(focc.words, [](uint64_t w) {
        return wordField(words::kExtendedAddressChannel, w, "T1T2") == kT1T2Next && wordField(words::kExtendedAddressChannel, w, "SCC") == 0
            && wordField(words::kExtendedAddressChannel, w, "CHAN") == 353;
    }));
    CHECK(system.mode(0) == AmpsMode::Silence);
    CHECK(std::find(sent.begin(), sent.end(), "the voice channel of a call, SAT 5970 Hz") != sent.end());
    onVoice = true;
    run(1.0);
    CHECK(system.mode(0) == AmpsMode::Audio && system.transactions().size() == 1);
    // an audit, the phone's confirmation on the RVC of this channel (no SAT while it sends it)
    AmpsSubscriber s;
    s.min1 = kMin1;
    s.min2 = kMin2;
    std::vector<std::string> logs;
    system.setLogHandler([&logs](const std::string& text) { logs.push_back(text); });
    CHECK(system.audit(s.number(AmpsVariant::Amps)) == AmpsSystem::OrderResult::Sent);
    run(0.3);
    onVoice = false;
    phone.send(rvcMessage({encodeWord(words::kRvcOrderConfirmation, {{"F", 1}, {"NAWC", 0}, {"T", 1}, {"ORDER", kOrderAudit}})}));
    run(0.3);
    onVoice = true;
    run(0.2);
    CHECK(std::find(logs.begin(), logs.end(), s.number(AmpsVariant::Amps) + ": Audit confirmed") != logs.end());
    // the network releases: the release order on the FVC of this channel, the phone confirms with its tone
    CHECK(system.releaseCall(s.number(AmpsVariant::Amps)));
    run(0.5);
    CHECK(std::find(sent.begin(), sent.end(), "Release") != sent.end());      // on the FVC of this channel
    tone = true;
    run(1.8);
    tone = false;
    run(0.6);
    CHECK(system.mode(0) == AmpsMode::Control && system.transactions().empty());
    CHECK(std::find(sent.begin(), sent.end(), "the control channel again") != sent.end());
    // the call's meters ended with the call (the channel is the control channel again, not off)
    const AmpsChannel::Speech m = ch.speech();
    CHECK(m.call == 1 && !m.live);
    onVoice = false;
    focc.words.clear();
    run(1.0);
    CHECK(heardWord(focc.words, [](uint64_t w) { return wordField(words::kControlFiller, w, "OHD") == kOhdControlFiller; }));
}

// TACS on one combined channel (323): the phone at 8 kbit/s and 6.4 kHz calls, gets the voice channel,
// transponds the SAT; an audit by its number (the TACS MIN1 coding); the release confirmed with its
// tone at 8 kHz
static void testCombinedTacs()
{
    const AmpsAir& tacs = ampsAir(AmpsVariant::Tacs);
    const uint32_t min1 = ReccAssembler::min1Of(AmpsVariant::Tacs, "2177526");
    modemcellular::SampleClock clock{kRate};
    AmpsSystemConfig c;
    c.variant = AmpsVariant::Tacs;
    c.si.sid = 54;
    c.channels = {{323, AmpsChannelType::ControlPagingVoice, 0}};
    AmpsSystem system(clock, c);
    AmpsChannel ch(system, 0, kRate);
    FoccReader focc(tacs);
    FoccReader amps;                    // a reader of AMPS's 10 kbit/s does not take it
    PhoneTx phone(tacs);
    SatTone phoneSat{tacs, kRate, 0};
    bool onVoice = false;
    bool tone = false;
    double t = 0.0;
    std::vector<std::string> sent;
    std::vector<std::string> logs;
    std::vector<float> in(kBlock), out(kBlock);
    const auto run = [&](double seconds) {
        for (int b = 0; b < static_cast<int>(seconds * 100.0); b++)
        {
            phone.render(in.data(), kBlock);
            if (onVoice) {
                phoneSat.add(in.data(), kBlock);
            }
            for (int i = 0; tone && i < kBlock; i++) {
                in[i] += static_cast<float>(tacs.fskDeviation * std::sin(2.0 * kPi * tacs.signallingToneHz * (t + i / kRate)));
            }
            ch.receive(in.data(), kBlock);
            ch.render(out.data(), kBlock);
            focc.process(out.data(), kBlock);
            amps.process(out.data(), kBlock);
            clock.advance(kBlock);
            system.run();
            t += kBlock / kRate;
        }
    };

    system.setCallHandler([](const AmpsSubscriber&, const std::string&) { return true; });
    system.setLogHandler([&logs](const std::string& text) { logs.push_back(text); });
    ch.setTraceTap([&sent](bool toPhone, const std::string& text) {
        if (toPhone) {
            sent.push_back(text);
        }
    });
    run(1.0);
    CHECK(heardWord(focc.words, [](uint64_t w) { return wordField(words::kControlFiller, w, "OHD") == kOhdControlFiller; }));
    CHECK(amps.words.empty());
    phone.send(reccMessage(0, originationWords(min1)));
    run(1.0);
    CHECK(heardWord(focc.words, [](uint64_t w) {
        return wordField(words::kExtendedAddressChannel, w, "T1T2") == kT1T2Next && wordField(words::kExtendedAddressChannel, w, "CHAN") == 323;
    }));
    CHECK(std::find(logs.begin(), logs.end(), "2162177526: call to 555") != logs.end());
    onVoice = true;
    run(1.0);
    CHECK(system.mode(0) == AmpsMode::Audio && system.transactions().size() == 1);
    CHECK(ch.speech().number == "2162177526");
    CHECK(system.audit("2162177526") == AmpsSystem::OrderResult::Sent);
    run(0.3);
    onVoice = false;
    phone.send(rvcMessage({encodeWord(words::kRvcOrderConfirmation, {{"F", 1}, {"NAWC", 0}, {"T", 1}, {"ORDER", kOrderAudit}})}));
    run(0.3);
    onVoice = true;
    run(0.2);
    CHECK(std::find(logs.begin(), logs.end(), "2162177526: Audit confirmed") != logs.end());
    CHECK(system.releaseCall("2162177526"));
    run(0.5);
    tone = true;
    run(1.8);
    tone = false;
    run(0.6);
    CHECK(system.mode(0) == AmpsMode::Control && system.transactions().empty());
}

// A phone of another base station (or its image in the receiver): its accesses carry another
// digital colour code. Neither its registration nor its call is taken; ours is.
static void testForeignColourCode()
{
    Bench b;

    b.run(0.5);
    b.phone.send(reccMessage(1, registrationWords()));
    b.run(1.0);
    CHECK(b.registrations == 0);
    b.phone.send(reccMessage(2, originationWords()));
    b.run(1.0);
    CHECK(b.calls.empty());
    // our DCC with one bit of its coded form wrong is still ours (553-A: 1 or no bit errors)
    std::vector<uint8_t> oneError = reccMessage(0, registrationWords());
    oneError[kReccDottingBits + kWordSyncBits + 3] ^= 1;
    b.phone.send(oneError);
    b.run(1.0);
    CHECK(b.registrations == 1);
    b.phone.send(reccMessage(0, registrationWords()));
    b.run(1.0);
    CHECK(b.registrations == 2);

    // a network on DCC 1 (the B presets): its own phones taken, those on DCC 0 not
    Bench one(1);
    one.run(0.5);
    one.phone.send(reccMessage(0, registrationWords()));
    one.run(1.0);
    CHECK(one.registrations == 0);
    one.phone.send(reccMessage(1, registrationWords()));
    one.run(1.0);
    CHECK(one.registrations == 1);
    one.phone.send(reccMessage(1, originationWords()));
    one.run(1.0);
    CHECK(one.calls.size() == 1);
}

// An order on the FVC changes the channel's mode twice (the order, the speech again); the SAT
// detector keeps what it knows of the phone over it. The phone gone just as the order goes: its SAT
// is reported lost, the fade timer releases the call. The phone there: the call goes on, and its
// release tone right after an order still releases it.
static void testSatOverOrders()
{
    const std::string number = "2162177526";
    const auto connected = [](Bench& b) {
        b.phone.send(reccMessage(0, originationWords()));
        b.run(1.5);
        b.onVoice = true;
        b.run(1.0);
        return b.system.mode(1) == AmpsMode::Audio;
    };

    // gone: lost, released by the fade timer (5 s)
    {
        Bench b;
        CHECK(connected(b));
        b.onVoice = false;
        CHECK(b.system.audit(number) == AmpsSystem::OrderResult::Sent);
        b.run(4.5);
        CHECK(b.clears == 0);
        b.run(1.5);
        CHECK(b.clears == 1 && b.system.mode(1) != AmpsMode::Audio);
    }
    // there: orders, the call goes on
    {
        Bench b;
        CHECK(connected(b));
        for (int k = 0; k < 3; k++)
        {
            CHECK(b.system.audit(number) == AmpsSystem::OrderResult::Sent);
            b.run(0.2);
        }
        b.run(6.0);
        CHECK(b.clears == 0 && b.system.mode(1) == AmpsMode::Audio);
    }
    // its release tone just after an order
    {
        Bench b;
        CHECK(connected(b));
        CHECK(b.system.audit(number) == AmpsSystem::OrderResult::Sent);
        b.run(0.05);
        b.tone = true;
        b.run(1.8);
        b.tone = false;
        b.carrierLost = true;
        b.run(0.6);
        b.carrierLost = false;
        CHECK(b.clears == 1 && b.system.mode(1) == AmpsMode::Off);
    }
}

// A voice channel released and keyed again for the next call between two of its blocks (the
// release in its receive, the next designation in the control channel's render): its receiver
// sees two voice modes, yet the call is a new one: the SAT of the next phone, the same colour
// code, is reported and confirms the channel
static void testSatAfterQuickReuse()
{
    Bench b;
    FoccMessage m;

    b.phone.send(reccMessage(0, originationWords()));
    b.run(1.5);
    b.onVoice = true;
    b.run(1.0);
    CHECK(b.system.mode(1) == AmpsMode::Audio);
    // released by its tone, and another phone's call designated 356 before the channel's next block
    b.system.signallingTone(1, true);
    b.system.signallingTone(1, false, 1.8);
    CHECK(b.clears == 1 && b.system.mode(1) == AmpsMode::Off);
    ReccMessage next;
    next.t = 1;
    next.order = kOrderPage;
    next.min1 = ReccAssembler::min1Of(AmpsVariant::Amps, "2171111");
    next.min2 = kMin2;
    next.dialled = "555";
    b.system.receivedRecc(0, next);
    CHECK(b.system.nextFocc(0, m) && wordField(words::kExtendedAddressChannel, m.word2, "CHAN") == 356);
    CHECK(b.system.mode(1) == AmpsMode::Silence);
    // the next phone transponds SAT 0 there (the bench's phone tone goes on)
    b.run(1.5);
    const std::vector<AmpsSystem::TransactionInfo> t = b.system.transactions();
    CHECK(t.size() == 1 && !t.empty() && t[0].state == AmpsSystem::State::Call && b.system.mode(1) == AmpsMode::Audio);
}

int main()
{
    testSatAfterQuickReuse();
    testSatOverOrders();
    testForeignColourCode();
    testOffsetAtBurst();
    testCall();
    testCombinedTacs();
    testReleaseNoMeter();
    testFlashLengths();
    testSpeechBandEdge();
    testOrderInFlash();
    testHandoff();
    testCombined();

    if (g_failures == 0) {
        std::printf("all channel tests passed\n");
    }
    return g_failures == 0 ? 0 : 1;
}
