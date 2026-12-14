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
#include <cmath>
#include <complex>
#include <vector>

#include "carrierradio.h"

#include "ampsbasestation.h"
#include "phone.h"

// The test network (CC/PC on 353, VC on 356, 359 and 362, SID 54)
static AmpsNetworkConfig network()
{
    AmpsNetworkConfig c;
    c.id = 1;
    c.sid = 54;
    c.carriers = {{353, AmpsChannelType::ControlPaging, 0}, {356, AmpsChannelType::Voice, 0},
        {359, AmpsChannelType::Voice, 0}, {362, AmpsChannelType::Voice, 0}};
    return c;
}

// the streams of the reference run: RX centre 835.725 MHz, TX centre 880.725 MHz
static const std::vector<AmpsStreamSpan> kRx = {{1, 835.725e6, 480000.0}};
static const std::vector<AmpsStreamSpan> kTx = {{2, 880.725e6, 480000.0}};

static void testBind()
{
    AmpsBaseStation bs(network());

    CHECK(bs.issues().empty());
    CHECK(bs.bind(kRx, kTx) && bs.running());
    CHECK(bs.rxStream() == 1 && bs.txStream() == 2);
    const auto rx = bs.rxTuning();
    const auto tx = bs.txTuning();
    // all four are heard, only the control channel is sent while the voice channels are idle
    CHECK(rx.size() == 4 && tx.size() == 1);
    if (rx.size() == 4 && tx.size() == 1)
    {
        // the offsets: -135, -45, +45, +135 kHz
        CHECK(std::fabs(rx[0].offset + 135000.0) < 1.0 && std::fabs(rx[3].offset - 135000.0) < 1.0);
        CHECK(std::fabs(rx[1].offset + 45000.0) < 1.0 && std::fabs(rx[2].offset - 45000.0) < 1.0);
        CHECK(tx[0].id == 10353 && std::fabs(tx[0].offset + 135000.0) < 1.0);
        CHECK(rx[0].id == 10353 && rx[0].passband == 15000.0 && rx[0].spacing == 30000.0);
    }
}

// TACS and JTACS: the carriers' band 12.5 kHz either side with 25 kHz to the next; JTACS receives
// 55 MHz above where it sends
static void testBindTacs()
{
    AmpsNetworkConfig tacs;
    tacs.id = 2;
    tacs.variant = AmpsVariant::Tacs;
    tacs.carriers = {{323, AmpsChannelType::ControlPaging, 0}, {326, AmpsChannelType::Voice, 0}};
    AmpsBaseStation t(tacs);
    // 323: down 943.0625, up 898.0625 MHz; 326 75 kHz above
    CHECK(t.issues().empty() && t.carriers().size() == 2 && t.carriers()[0].planned && t.carriers()[1].planned);
    CHECK(t.bind({{1, 898.1e6, 200000.0}}, {{2, 943.1e6, 200000.0}}));
    const auto rx = t.rxTuning();
    CHECK(rx.size() == 2 && rx[0].passband == 12500.0 && rx[0].spacing == 25000.0 && std::fabs(rx[0].offset + 37500.0) < 1.0);
    CHECK(AmpsBaseStation::carrierBandwidth(AmpsVariant::Tacs) == 25000.0 && AmpsBaseStation::carrierBandwidth(AmpsVariant::Amps) == 30000.0);

    // a stream of 96 kS/s (36 kHz usable either side): a carrier 23 kHz off it fits TACS's band, not AMPS's
    AmpsNetworkConfig edge;
    edge.variant = AmpsVariant::Tacs;
    edge.carriers = {{323, AmpsChannelType::ControlPagingVoice, 0}};
    AmpsBaseStation e(edge);
    CHECK(e.bind({{1, 898.0625e6 - 23000.0, 96000.0}}, {{2, 943.0625e6 - 23000.0, 96000.0}}));
    edge.variant = AmpsVariant::Amps;
    edge.carriers = {{353, AmpsChannelType::ControlPagingVoice, 0}};
    AmpsBaseStation a(edge);
    CHECK(!a.bind({{1, 835.590e6 - 23000.0, 96000.0}}, {{2, 880.590e6 - 23000.0, 96000.0}}));

    AmpsNetworkConfig jtacs;
    jtacs.id = 3;
    jtacs.variant = AmpsVariant::Jtacs;
    jtacs.carriers = {{418, AmpsChannelType::ControlPaging, 0}, {420, AmpsChannelType::Voice, 0}};
    AmpsBaseStation j(jtacs);
    // 418: down 865.225, up 920.225 MHz
    CHECK(j.issues().empty() && j.carriers()[0].planned && j.carriers()[0].frequency.uplink > j.carriers()[0].frequency.downlink);
    CHECK(j.bind({{1, 920.24e6, 200000.0}}, {{2, 865.24e6, 200000.0}}));
    const auto jtx = j.txTuning();
    CHECK(jtx.size() == 1 && jtx[0].passband == 12500.0 && std::fabs(jtx[0].offset + 15000.0) < 1.0);
    // AID 0 takes the default: TACS band B (323) 3600, band A 2051; JTACS 1; AMPS keeps 0, a given one stays
    CHECK(AmpsBaseStation::sidOf(tacs) == 3600 && AmpsBaseStation::sidOf(jtacs) == 1);
    tacs.carriers = {{23, AmpsChannelType::ControlPaging, 0}};
    CHECK(AmpsBaseStation::sidOf(tacs) == 2051);
    tacs.sid = 54;
    CHECK(AmpsBaseStation::sidOf(tacs) == 54 && AmpsBaseStation::sidOf(AmpsNetworkConfig()) == 0);
    // the plan refuses an odd control channel
    jtacs.carriers = {{419, AmpsChannelType::ControlPaging, 0}};
    AmpsBaseStation odd(jtacs);
    CHECK(!odd.carriers()[0].planned);
}

// The control carrier sends the overhead train; the idle voice carriers are not keyed (no power);
// a call keys its voice carrier while its designation goes out, and its end takes it off
static void testProcess()
{
    AmpsBaseStation bs(network());
    FoccReader reader;

    bs.bind(kRx, kTx);
    std::vector<std::string> lines;
    bs.setTraceTap([&lines](size_t index, bool toPhone, const std::string& text) {
        lines.push_back(std::to_string(index) + (toPhone ? " > " : " < ") + text);
    });
    CHECK(bs.txTuning().size() == 1 && bs.rxTuning().size() == 4);
    const auto block = [&bs, &reader](int b) {
        modemcellular::CarrierBatch rx;
        modemcellular::CarrierBatch tx;
        rx.reset(static_cast<uint64_t>(b) * kBlock, kBlock, {10353, 10356, 10359, 10362});
        bs.process(rx, tx);
        reader.process(tx.carrier(0), kBlock);
        return tx;
    };
    for (int b = 0; b < 100; b++)
    {
        const modemcellular::CarrierBatch tx = block(b);
        CHECK(tx.length == kBlock && tx.carriers.size() == 1 && tx.carriers[0] == 10353);
    }
    CHECK(heardWord(reader.words, [](uint64_t w) {
        return wordField(words::kSystemParameter1, w, "OHD") == kOhdSystemParameter1 && wordField(words::kSystemParameter1, w, "SID1") == 27;
    }));
    CHECK(bs.samples() == 100u * kBlock);
    CHECK(bs.txKeyingChanged() && !bs.txKeyingChanged());      // the first block keyed the control carrier

    // the phone calls: its voice carrier is keyed within a few blocks
    ReccMessage m;
    m.t = 1;
    m.min1 = ReccAssembler::min1Of(AmpsVariant::Amps, "2177526");
    m.min2 = ReccAssembler::min2Of("216");
    m.dialled = "555";
    bs.system()->setCallHandler([](const AmpsSubscriber&, const std::string&) { return true; });
    bs.system()->receivedRecc(0, m);
    size_t carriers = 0;
    for (int b = 100; b < 120; b++) {
        carriers = block(b).carriers.size();
    }
    CHECK(carriers == 2 && bs.txKeyingChanged() && bs.txTuning().size() == 2);
    CHECK(bs.txTuning()[1].id == 10356);

    // the phone is on the voice channel once the designation is sent; its release (the tone of
    // 1.67 s, 170 blocks of 10 ms): off again
    int b0 = 120;
    while (b0 < 200 && (bs.system()->transactions().empty()
        || bs.system()->transactions()[0].state != AmpsSystem::State::MoAssignConfirm)) {
        block(b0++);
    }
    bs.system()->satChanged(1, 0);
    CHECK(bs.system()->transactions().size() == 1 && bs.system()->transactions()[0].state == AmpsSystem::State::Call);
    bs.system()->signallingTone(1, true);
    for (int b = b0; b < b0 + 170; b++) {
        block(b);
    }
    bs.system()->signallingTone(1, false);
    for (int b = b0 + 170; b < b0 + 172; b++) {
        carriers = block(b).carriers.size();
    }
    CHECK(carriers == 1 && bs.txKeyingChanged() && bs.txTuning().size() == 1);

    // the trace of the call: the designation on the control channel, the voice channel keyed and off
    const std::vector<std::string> expected = {
        "0 > Initial voice channel designation: MIN 2162177526, CHAN 356, SCC 0 (5970 Hz), VMAC 4",
        "1 > keyed, SAT 5970 Hz",
        "1 > off"};
    CHECK(lines == expected);
}

// What keeps the network off
static void testRefused()
{
    AmpsNetworkConfig twoControl = network();
    twoControl.carriers.push_back({334, AmpsChannelType::ControlPaging, 0});
    AmpsBaseStation a(twoControl);
    CHECK(!a.issues().empty() && !a.bind(kRx, kTx));

    AmpsNetworkConfig unknown = network();
    unknown.carriers.push_back({900, AmpsChannelType::Voice, 0});
    AmpsBaseStation b(unknown);
    CHECK(b.bind(kRx, kTx) && !b.carriers()[4].planned && !b.carriers()[4].onAir);

    // a voice channel outside the stream: the others go on air
    AmpsNetworkConfig far = network();
    far.carriers.push_back({700, AmpsChannelType::Voice, 0});
    AmpsBaseStation c(far);
    CHECK(c.bind(kRx, kTx) && !c.carriers()[4].onAir && !c.carriers()[4].streamIssues.empty());

    // on two streams (each covers only some of the carriers): off
    AmpsBaseStation d(network());
    CHECK(!d.bind({{1, 835.635e6, 192000.0}, {3, 835.815e6, 192000.0}}, {{2, 880.635e6, 192000.0}, {4, 880.815e6, 192000.0}}));
    CHECK(!d.running() && !d.streamIssues().empty());

    // the control channel not on air: off
    AmpsNetworkConfig noControl;
    noControl.sid = 54;
    noControl.carriers = {{353, AmpsChannelType::ControlPaging, 0}, {356, AmpsChannelType::Voice, 0}};
    AmpsBaseStation e(noControl);
    CHECK(!e.bind({{1, 835.680e6, 96000.0}}, {{2, 880.680e6, 96000.0}}) && !e.running());
}

// The control channel through the carrier radio at the stream rate: a phone reads as many words
// as straight from the base station, at a multiple of 96 kHz and at rates that need the
// resampler; the bits are as good as at the reference rate (its quality, mean and worst)
// The network of the radio path: the AMPS layout above, for TACS the same on 323..332 (25 kHz apart)
static AmpsNetworkConfig radioNetwork(AmpsVariant variant)
{
    if (variant == AmpsVariant::Amps) {
        return network();
    }
    AmpsNetworkConfig c;
    c.id = 1;
    c.variant = variant;
    c.sid = 54;
    c.carriers = {{323, AmpsChannelType::ControlPaging, 0}, {326, AmpsChannelType::Voice, 0},
        {329, AmpsChannelType::Voice, 0}, {332, AmpsChannelType::Voice, 0}};
    return c;
}

static void testRadioPath(AmpsVariant variant, double rate, double& meanAir, double& worstAir)
{
    const bool amps = variant == AmpsVariant::Amps;
    const AmpsAir& air = ampsAir(variant);
    AmpsBaseStation bs(radioNetwork(variant));
    FoccReader direct(air);
    FoccReader overAir(air);
    // TACS 323..332: down 943.0625..943.2875 MHz, the centre between
    const double rxCentre = amps ? 835.725e6 : 898.175e6;
    const double txCentre = amps ? 880.725e6 : 943.175e6;
    const std::vector<int> ids = amps ? std::vector<int>{10353, 10356, 10359, 10362} : std::vector<int>{10323, 10326, 10329, 10332};

    CHECK(bs.bind({{1, rxCentre, rate}}, {{2, txCentre, rate}}));
    modemcellular::CarrierTransmitter radioTx(rate);
    modemcellular::CarrierReceiver phoneRx(rate);
    radioTx.setCarriers(bs.txTuning());
    phoneRx.setCarriers(bs.txTuning());
    std::vector<float> pending;
    radioTx.setAudioSource([&pending](size_t, float* audio, size_t count) {
        const size_t n = std::min(count, pending.size());
        std::copy(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(n), audio);
        std::fill(audio + n, audio + count, 0.0f);
        pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(n));
    });
    phoneRx.setBatchHandler([&overAir](const modemcellular::CarrierBatch& b) { overAir.process(b.carrier(0), b.length); });

    std::vector<std::complex<float>> stream(static_cast<size_t>(rate / 100.0));
    for (int b = 0; b < 300; b++)       // 3 s
    {
        modemcellular::CarrierBatch rx;
        modemcellular::CarrierBatch tx;
        rx.reset(static_cast<uint64_t>(b) * kBlock, kBlock, ids);
        bs.process(rx, tx);
        direct.process(tx.carrier(0), kBlock);
        pending.insert(pending.end(), tx.carrier(0), tx.carrier(0) + kBlock);
        radioTx.pull(stream.data(), stream.size());
        phoneRx.feed(stream.data(), stream.size());
    }
    // the quality of the bits (the words alone hide noise: BCH and the vote of 5 repeats)
    const auto stats = [](const std::vector<double>& q, double& mean, double& worst) {
        mean = 0.0;
        worst = 1e9;
        for (double v : q)
        {
            mean += v;
            worst = std::min(worst, v);
        }
        mean /= q.empty() ? 1.0 : static_cast<double>(q.size());
    };
    double meanDirect, worstDirect;
    stats(direct.qualities, meanDirect, worstDirect);
    stats(overAir.qualities, meanAir, worstAir);
    std::printf("%s control channel at %.0f kS/s: %zu words over the air, %zu straight; bit quality mean %.3f worst %.3f (straight %.3f, %.3f)\n",
        amps ? "AMPS" : "TACS", rate / 1e3, overAir.words.size(), direct.words.size(), meanAir, worstAir, meanDirect, worstDirect);
    // the channel filters cost a little (0.05 at 1.92 MS/s), well above the reference best of 0.68
    CHECK(meanAir > meanDirect - 0.08 && worstAir > 0.68);
    CHECK(direct.words.size() > 50);
    CHECK(overAir.words.size() + 2 >= direct.words.size());
    // the same words in the same order (the radio delays them a little)
    for (size_t i = 0; i < overAir.words.size() && i < direct.words.size(); i++) {
        CHECK(overAir.words[i] == direct.words[i]);
    }
}

// the power of the tone at f (Goertzel), the amplitude squared over 2
static double tonePower(const std::vector<float>& x, double f)
{
    const double w = 2.0 * kPi * f / kRate;
    double re = 0.0, im = 0.0;
    for (size_t i = 0; i < x.size(); i++)
    {
        re += x[i] * std::cos(w * static_cast<double>(i));
        im -= x[i] * std::sin(w * static_cast<double>(i));
    }
    const double a = 2.0 * std::hypot(re, im) / static_cast<double>(x.size());
    return a * a / 2.0;
}

// A voice carrier at the system's limit through the carrier filters: a 3 kHz tone at the voice limit and
// the SAT (6 kHz) on top, the peak of the channel. The level of the tone and the SINAD after the radio.
static void testVoicePath(AmpsVariant variant, double rate, double& sinadDb, double& levelDb)
{
    const AmpsAir& air = ampsAir(variant);
    modemcellular::CarrierTuning t;
    t.id = 1;
    t.offset = 75000.0;
    t.passband = air.passband;
    t.spacing = air.channelSpacing;
    modemcellular::CarrierTransmitter radioTx(rate);
    modemcellular::CarrierReceiver phoneRx(rate);
    radioTx.setCarriers({t});
    phoneRx.setCarriers({t});
    // whole cycles of both tones in the window: 3 kHz and 6 kHz at 48 kHz
    const double voice = air.voiceMaxDeviation;
    const double sat = air.satDeviation;
    uint64_t n = 0;
    radioTx.setAudioSource([&](size_t, float* audio, size_t count) {
        for (size_t i = 0; i < count; i++, n++)
        {
            const double s = static_cast<double>(n) / kRate;
            audio[i] = static_cast<float>(voice * std::sin(2.0 * kPi * 3000.0 * s) + sat * std::sin(2.0 * kPi * 6000.0 * s));
        }
    });
    std::vector<float> out;
    phoneRx.setBatchHandler([&out](const modemcellular::CarrierBatch& b) { out.insert(out.end(), b.carrier(0), b.carrier(0) + b.length); });
    std::vector<std::complex<float>> stream(static_cast<size_t>(rate / 100.0));
    for (int b = 0; b < 100; b++)       // 1 s
    {
        radioTx.pull(stream.data(), stream.size());
        phoneRx.feed(stream.data(), stream.size());
    }
    // the last 0.5 s (the filters settled), 24000 samples: whole cycles of both
    std::vector<float> tail(out.end() - 24000, out.end());
    double total = 0.0;
    for (float v : tail) {
        total += static_cast<double>(v) * v;
    }
    total /= static_cast<double>(tail.size());
    const double tones = tonePower(tail, 3000.0) + tonePower(tail, 6000.0);
    sinadDb = 10.0 * std::log10(total / std::max(total - tones, 1e-9));
    levelDb = 10.0 * std::log10(tonePower(tail, 3000.0) / (voice * voice / 2.0));
    std::printf("%s voice at the limit (%.0f + SAT %.0f Hz), %.0f kS/s, band +-%.1f kHz: SINAD %.1f dB, tone %+.2f dB\n",
        variant == AmpsVariant::Amps ? "AMPS" : "TACS", voice, sat, rate / 1e3, air.passband / 1e3, sinadDb, levelDb);
}

int main()
{
    testBind();
    testBindTacs();
    testProcess();
    testRefused();
    for (AmpsVariant variant : {AmpsVariant::Amps, AmpsVariant::Tacs})
    {
        double refMean = 0.0, refWorst = 0.0;
        testRadioPath(variant, 1920000.0, refMean, refWorst);
        for (double rate : {2000000.0, 1234567.0, 5000000.0})
        {
            double mean = 0.0, worst = 0.0;
            testRadioPath(variant, rate, mean, worst);
            CHECK(mean > refMean - 0.005 && worst > refWorst - 0.03);
        }
    }
    // TACS's narrower band costs its voice no more than AMPS's costs AMPS's
    for (double rate : {1920000.0, 1234567.0})
    {
        double ampsSinad = 0.0, ampsLevel = 0.0, tacsSinad = 0.0, tacsLevel = 0.0;
        testVoicePath(AmpsVariant::Amps, rate, ampsSinad, ampsLevel);
        testVoicePath(AmpsVariant::Tacs, rate, tacsSinad, tacsLevel);
        CHECK(tacsSinad > ampsSinad - 3.0 && std::fabs(tacsLevel) < 0.5);
    }

    if (g_failures == 0) {
        std::printf("all base station tests passed\n");
    }
    return g_failures == 0 ? 0 : 1;
}
