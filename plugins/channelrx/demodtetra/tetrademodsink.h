///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026, Edouard Griffiths, F4EXB <f4exb06@gmail.com>               //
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

#ifndef PLUGINS_CHANNELRX_DEMODTETRA_TETRADEMODSINK_H_
#define PLUGINS_CHANNELRX_DEMODTETRA_TETRADEMODSINK_H_

#include <cstdint>

// libtetra uses identifiers that collide with Qt keywords (slots)
#pragma push_macro("slots")
#undef slots
#include <openacelp.h>
#include <tetra/tetra.h>
#pragma pop_macro("slots")

#include "dsp/channelsamplesink.h"
#include "dsp/nco.h"
#include "dsp/interpolator.h"
#include "audio/audiofifo.h"
#include "audio/audioblockwriter.h"
#include "audio/audiorateconverter.h"
#include "util/message.h"

#include "tetrademodsettings.h"
#include "tetrademodmodem.h"

class ChannelAPI;
class MessageQueue;

class TetraDemodSink : public ChannelSampleSink
{
public:
    TetraDemodSink();
    ~TetraDemodSink();

    void feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end) override;

    void applyAudioSampleRate(int sampleRate);
    void applyChannelSettings(int channelSampleRate, int channelFrequencyOffset, bool force = false);
    void applySettings(const TetraDemodSettings& settings, const QList<QString>& settingsKeys, bool force = false);
    void resetOnRetune(); //!< drop all receiver state when the channel frequency changes

    AudioFifo *getAudioFifo() { return &m_audioFifo; }
    void setAudioFifoLabel(const QString& label) { m_audioFifo.setLabel("1:" + label); }
    int getAudioSampleRate() const { return m_audioSampleRate; }
    int getChannelSampleRate() const { return m_channelSampleRate; }
    void setChannel(ChannelAPI *channel) { m_channel = channel; }
    void setDemodInputMessageQueue(MessageQueue *messageQueue) { m_demodInputMessageQueue = messageQueue; }

    double getMagSq() { return m_magsq; }
    void getMagSqLevels(double& avg, double& peak, int& nbSamples);

    bool isLocked() const { return m_locked; }
    uint32_t getCrcOk() const { return m_crcOk; }
    long getFramesDecoded() const { return m_framesDecoded; }
    long getFramesBad() const { return m_framesBad; }
    bool isModemUsable() const { return m_modem.isUsable(); }

private:
    struct MagSqLevelsStore
    {
        MagSqLevelsStore() :
            m_magsq(1e-12),
            m_magsqPeak(1e-12)
        {}
        double m_magsq;
        double m_magsqPeak;
    };

    int m_channelSampleRate;
    int m_channelFrequencyOffset;
    TetraDemodSettings m_settings;
    ChannelAPI *m_channel;
    int m_audioSampleRate;

    NCO m_nco;
    Interpolator m_interpolator;
    Real m_interpolatorDistance;
    Real m_interpolatorDistanceRemain;

    TetraDemodModem m_modem;
    struct tetra_tmo_rx m_rx;
    struct tetra_speech_ws m_speechWs;
    oa_dec_t m_acelpDec;
    bool m_locked;
    uint32_t m_crcOk;
    long m_framesDecoded;
    long m_framesBad;

    AudioFifo m_audioFifo;
    AudioBlockWriter m_audioWriter;
    AudioRateConverter m_audioRateConverter;

    MessageQueue *m_demodInputMessageQueue;

    double m_magsq;
    double m_magsqSum;
    double m_magsqPeak;
    int m_magsqCount;
    MagSqLevelsStore m_magSqLevelStore;

    void initTetra();
    void processSoftBits(const int8_t *soft, size_t count);
    void handleEvent(const struct tetra_event *ev);
    void handleTraffic(const struct tetra_traffic *traffic);
    void reportMessage(Message *msg);
    static void eventCallback(void *user, const struct tetra_event *ev);
};

#endif /* PLUGINS_CHANNELRX_DEMODTETRA_TETRADEMODSINK_H_ */
