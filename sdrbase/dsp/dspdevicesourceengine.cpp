///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014 John Greb <hexameron@spam.no>                              //
// Copyright (C) 2015-2019, 2022-2023 Edouard Griffiths, F4EXB <f4exb06@gmail.com> //
// Copyright (C) 2022 Jon Beniston, M7RCE <jon@beniston.com>                     //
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

#include "dspdevicesourceengine.h"

#include <dsp/basebandsamplesink.h>
#include <dsp/devicesamplesource.h>
#include <algorithm>
#include <cmath>
#include <stdio.h>
#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QThread>
#include "dsp/dspcommands.h"
#include "dsp/iqimbalanceguard.h"
#include "samplesinkfifo.h"

namespace {
// Sources must be destroyed on the owner (application) thread because their QObject
// connections, timers and plugin cleanup expect that thread. A shared_ptr reader on a
// worker/HTTP thread can drop the last reference, so hand the actual destroy back to the
// application thread instead of deleting from the reader's thread.
void destroySourceOnOwnerThread(DeviceSampleSource *source,
        const std::shared_ptr<SourceDestroyState>& destroyState)
{
    if (!source) {
        if (destroyState) {
            destroyState->markDestroyed();
        }
        return;
    }

    const auto destroyAndNotify = [source, destroyState]() {
        source->destroy();
        if (destroyState) {
            destroyState->markDestroyed();
        }
    };

    QCoreApplication *app = QCoreApplication::instance();
    if (!app || QThread::currentThread() == app->thread()) {
        destroyAndNotify();
    } else if (!QMetaObject::invokeMethod(app, destroyAndNotify, Qt::QueuedConnection)) {
        // The application object exists but is shutting down and refuses queued calls.
        // There is no owner event loop left, so destroy here as a last resort rather than
        // leaking the source and leaving the tuner open.
        qWarning("DSPDeviceSourceEngine: could not queue source destruction on owner thread; destroying on worker thread");
        destroyAndNotify();
    }
}
}

DSPDeviceSourceEngine::DSPDeviceSourceEngine(uint uid, QObject* parent) :
	QObject(parent),
    m_uid(uid),
	m_state(State::StNotStarted),
	m_deviceSampleSource(nullptr),
	m_sourceRef(),
	m_sampleSourceSequence(0),
	m_basebandSampleSinks(),
	m_sampleRate(0),
	m_centerFrequency(0),
    m_realElseComplex(false),
	m_dcOffsetCorrection(false),
	m_iqImbalanceCorrection(false),
	m_iOffset(0),
	m_qOffset(0),
	m_iRange(1 << 16),
	m_qRange(1 << 16),
	m_imbalance(65536)
{
    setState(State::StIdle);
	connect(&m_inputMessageQueue, SIGNAL(messageEnqueued()), this, SLOT(handleInputMessages()), Qt::QueuedConnection);
}

DSPDeviceSourceEngine::~DSPDeviceSourceEngine()
{
	qDebug("DSPDeviceSourceEngine::~DSPDeviceSourceEngine");
    clearSourceReference();
}

void DSPDeviceSourceEngine::setState(State state)
{
    if (m_state != state)
    {
        m_state = state;
        Q_EMIT stateChanged();
    }
}

bool DSPDeviceSourceEngine::initAcquisition() const
{
	qDebug("DSPDeviceSourceEngine::initAcquisition (dummy)");
	return true;
}

bool DSPDeviceSourceEngine::startAcquisition()
{
	qDebug("DSPDeviceSourceEngine::startAcquisition");
	auto *cmd = new DSPAcquisitionStart();
    getInputMessageQueue()->push(cmd);
    return true;
}

void DSPDeviceSourceEngine::stopAcquistion()
{
	qDebug("DSPDeviceSourceEngine::stopAcquistion");
	auto *cmd = new DSPAcquisitionStop();
    getInputMessageQueue()->push(cmd);

	if (m_dcOffsetCorrection) {
		qDebug("DC offset:%f,%f", m_iOffset, m_qOffset);
	}
}

void DSPDeviceSourceEngine::setSource(DeviceSampleSource* source)
{
	qDebug("DSPDeviceSourceEngine::setSource");
    std::shared_ptr<SourceDestroyState> destroyState =
        source ? std::make_shared<SourceDestroyState>() : std::shared_ptr<SourceDestroyState>();
    std::shared_ptr<DeviceSampleSource> ref = source
        ? std::shared_ptr<DeviceSampleSource>(source, [destroyState](DeviceSampleSource *s) {
            destroySourceOnOwnerThread(s, destroyState);
        })
        : std::shared_ptr<DeviceSampleSource>();
	auto *cmd = new DSPSetSource(std::move(ref), std::move(destroyState));
    getInputMessageQueue()->push(cmd);
}

DeviceSampleSource *DSPDeviceSourceEngine::getSource()
{
    QMutexLocker locker(&m_sourceRefMutex);
    return m_deviceSampleSource;
}

std::shared_ptr<DeviceSampleSource> DSPDeviceSourceEngine::getSourceShared() const
{
    QMutexLocker locker(&m_sourceRefMutex);
    return m_sourceRef;
}

std::shared_ptr<SourceDestroyState> DSPDeviceSourceEngine::getSourceDestroyState() const
{
    QMutexLocker locker(&m_sourceRefMutex);
    return m_sourceDestroyState;
}

void DSPDeviceSourceEngine::clearSourceReference()
{
    std::shared_ptr<DeviceSampleSource> oldRef;
    {
        QMutexLocker locker(&m_sourceRefMutex);
        oldRef = std::move(m_sourceRef);
        m_sourceDestroyState.reset();
        m_deviceSampleSource = nullptr;
    }
    oldRef.reset();
}

bool DSPDeviceSourceEngine::waitForSourceDestroyed(const std::shared_ptr<SourceDestroyState>& state, int timeoutMs)
{
    if (!state || state->isDestroyed()) {
        return true;
    }

    QCoreApplication *app = QCoreApplication::instance();
    if (app && QThread::currentThread() == app->thread())
    {
        QElapsedTimer timer;
        timer.start();
        while (!state->isDestroyed() && (timer.elapsed() < timeoutMs)) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            if (!state->isDestroyed()) {
                QThread::msleep(1);
            }
        }
        return state->isDestroyed();
    }

    return state->wait(timeoutMs);
}

void DSPDeviceSourceEngine::setSourceSequence(int sequence)
{
	qDebug("DSPDeviceSourceEngine::setSourceSequence: seq: %d", sequence);
	m_sampleSourceSequence = sequence;
}

void DSPDeviceSourceEngine::addSink(BasebandSampleSink* sink)
{
	qDebug() << "DSPDeviceSourceEngine::addSink: " << sink->getSinkName().toStdString().c_str();
	auto *cmd = new DSPAddBasebandSampleSink(sink);
    getInputMessageQueue()->push(cmd);
}

// Whether a removal can be run on the engine thread and waited for: not from that thread
// itself, which would deadlock, and not once it has stopped, which would wait forever.
// Neither should happen in practice: channels are deleted from the main thread, and a device
// set's channels go before its engine does
static bool canWaitOn(const QObject *engine)
{
    QThread *engineThread = engine->thread();
    return engineThread && engineThread->isRunning() && (QThread::currentThread() != engineThread);
}

void DSPDeviceSourceEngine::removeSink(BasebandSampleSink* sink, bool deleting)
{
	qDebug() << "DSPDeviceSourceEngine::removeSink: " << sink->getSinkName().toStdString().c_str();

	// When deleting, the sink needs to be removed before returning
	if (deleting && canWaitOn(this))
    {
        QMetaObject::invokeMethod(this, [this, sink]() {
			// Same code as for DSPRemoveBasebandSampleSink in handleMessage
            m_basebandSampleSinks.remove(sink);
            Q_EMIT sinkRemoved();
        }, Qt::BlockingQueuedConnection);
        return;
    }

	auto *cmd = new DSPRemoveBasebandSampleSink(sink, deleting);
    getInputMessageQueue()->push(cmd);
}

void DSPDeviceSourceEngine::configureCorrections(bool dcOffsetCorrection, bool iqImbalanceCorrection)
{
	qDebug("DSPDeviceSourceEngine::configureCorrections");
	auto *cmd = new DSPConfigureCorrection(dcOffsetCorrection, iqImbalanceCorrection);
	getInputMessageQueue()->push(cmd);
}

QString DSPDeviceSourceEngine::errorMessage() const
{
	qDebug("DSPDeviceSourceEngine::errorMessage");
    return m_errorMessage;
}

QString DSPDeviceSourceEngine::sourceDeviceDescription() const
{
	qDebug("DSPDeviceSourceEngine::sourceDeviceDescription");
    return m_deviceDescription;
}

void DSPDeviceSourceEngine::iqCorrections(SampleVector::iterator begin, SampleVector::iterator end, bool imbalanceCorrection)
{
    for(SampleVector::iterator it = begin; it < end; it++)
    {
        m_iBeta(it->real());
        m_qBeta(it->imag());

        if (imbalanceCorrection)
        {
#if IMBALANCE_INT
            // acquisition
            int64_t xi = (it->m_real - (int32_t) m_iBeta) << 5;
            int64_t xq = (it->m_imag - (int32_t) m_qBeta) << 5;

            // phase imbalance
            m_avgII((xi*xi)>>28); // <I", I">
            m_avgIQ((xi*xq)>>28); // <I", Q">

            if ((int64_t) m_avgII != 0)
            {
                int64_t phi = (((int64_t) m_avgIQ)<<28) / (int64_t) m_avgII;
                m_avgPhi(phi);
            }

            int64_t corrPhi = (((int64_t) m_avgPhi) * xq) >> 28;  //(m_avgPhi.asDouble()/16777216.0) * ((double) xq);

            int64_t yi = xi - corrPhi;
            int64_t yq = xq;

            // amplitude I/Q imbalance
            m_avgII2((yi*yi)>>28); // <I, I>
            m_avgQQ2((yq*yq)>>28); // <Q, Q>

            if ((int64_t) m_avgQQ2 != 0)
            {
                int64_t a = (((int64_t) m_avgII2)<<28) / (int64_t) m_avgQQ2;
                Fixed<int64_t, 28> fA(Fixed<int64_t, 28>::internal(), a);
                Fixed<int64_t, 28> sqrtA = sqrt((Fixed<int64_t, 28>) fA);
                m_avgAmp(sqrtA.as_internal());
            }

            int64_t zq = (((int64_t) m_avgAmp) * yq) >> 28;

            it->m_real = yi >> 5;
            it->m_imag = zq >> 5;

#else
            // DC correction, guarded phase/amplitude estimation and conversion
            IqImbalanceGuard::correctSample(
                    (int32_t) it->m_real, (int32_t) it->m_imag,
                    (int32_t) m_iBeta, (int32_t) m_qBeta,
                    m_avgII, m_avgIQ, m_avgPhi, m_avgII2, m_avgQQ2, m_avgAmp,
                    it->m_real, it->m_imag);
#endif
        }
        else
        {
            // DC correction only
            it->m_real -= (int32_t) m_iBeta;
            it->m_imag -= (int32_t) m_qBeta;
        }
    }
}

void DSPDeviceSourceEngine::dcOffset(SampleVector::iterator begin, SampleVector::iterator end)
{
	// sum and correct in one pass
	for(SampleVector::iterator it = begin; it < end; it++)
	{
        m_iBeta(it->real());
        m_qBeta(it->imag());
        it->m_real -= (int32_t) m_iBeta;
        it->m_imag -= (int32_t) m_qBeta;
	}
}

void DSPDeviceSourceEngine::imbalance(SampleVector::iterator begin, SampleVector::iterator end)
{
	int iMin = 0;
	int iMax = 0;
	int qMin = 0;
	int qMax = 0;

	// find value ranges for both I and Q
	// both intervals should be same same size (for a perfect circle)
	for (SampleVector::iterator it = begin; it < end; it++)
	{
		if (it != begin)
		{
			if (it->real() < iMin) {
				iMin = it->real();
			} else if (it->real() > iMax) {
				iMax = it->real();
			}

			if (it->imag() < qMin) {
				qMin = it->imag();
			} else if (it->imag() > qMax) {
				qMax = it->imag();
			}
		}
		else
		{
			iMin = it->real();
			iMax = it->real();
			qMin = it->imag();
			qMax = it->imag();
		}
	}

	// sliding average (el cheapo again)
	m_iRange = (m_iRange * 15 + (iMax - iMin)) >> 4;
	m_qRange = (m_qRange * 15 + (qMax - qMin)) >> 4;

	// calculate imbalance on 32 bit full scale
	if(m_qRange != 0) {
		m_imbalance = ((uint)m_iRange << (32-SDR_RX_SAMP_SZ)) / (uint)m_qRange;
	}

	// correct imbalance and convert back to sample size
	for(SampleVector::iterator it = begin; it < end; it++) {
		it->m_imag = (it->m_imag * m_imbalance) >> (32-SDR_RX_SAMP_SZ);
	}
}

void DSPDeviceSourceEngine::work()
{
	SampleSinkFifo* sampleFifo = m_deviceSampleSource->getSampleFifo();
	std::size_t samplesDone = 0;
	bool positiveOnly = m_realElseComplex;

	while ((sampleFifo->fill() > 0) && (m_inputMessageQueue.size() == 0) && (samplesDone < m_sampleRate))
	{
		SampleVector::iterator part1begin;
		SampleVector::iterator part1end;
		SampleVector::iterator part2begin;
		SampleVector::iterator part2end;

		std::size_t count = sampleFifo->readBegin(sampleFifo->fill(), &part1begin, &part1end, &part2begin, &part2end);

		// first part of FIFO data
		if (part1begin != part1end)
		{
			// correct stuff
            if (m_dcOffsetCorrection) {
                iqCorrections(part1begin, part1end, m_iqImbalanceCorrection);
            }

			// feed data to direct sinks
			for (BasebandSampleSinks::const_iterator it = m_basebandSampleSinks.begin(); it != m_basebandSampleSinks.end(); ++it) {
				(*it)->feed(part1begin, part1end, positiveOnly);
			}

		}

		// second part of FIFO data (used when block wraps around)
		if(part2begin != part2end)
		{
			// correct stuff
            if (m_dcOffsetCorrection) {
                iqCorrections(part2begin, part2end, m_iqImbalanceCorrection);
            }

			// feed data to direct sinks
			for (BasebandSampleSinks::const_iterator it = m_basebandSampleSinks.begin(); it != m_basebandSampleSinks.end(); it++) {
				(*it)->feed(part2begin, part2end, positiveOnly);
			}

		}

		// adjust FIFO pointers
		sampleFifo->readCommit((unsigned int) count);
		samplesDone += count;
	}
}

// notStarted -> idle -> init -> running -+
//                ^                       |
//                +-----------------------+

DSPDeviceSourceEngine::State DSPDeviceSourceEngine::gotoIdle()
{
	qDebug("DSPDeviceSourceEngine::gotoIdle");

	switch(m_state) {
		case State::StNotStarted:
			return State::StNotStarted;

		case State::StIdle:
		case State::StError:
			return State::StIdle;

		case State::StReady:
		case State::StRunning:
			break;
	}

	if (!m_deviceSampleSource) {
		return State::StIdle;
	}

	// stop everything
	m_deviceSampleSource->stop();

	for(BasebandSampleSinks::const_iterator it = m_basebandSampleSinks.begin(); it != m_basebandSampleSinks.end(); it++)
	{
		(*it)->stop();
	}

	m_deviceDescription.clear();
	m_sampleRate = 0;

	return State::StIdle;
}

DSPDeviceSourceEngine::State DSPDeviceSourceEngine::gotoInit()
{
	switch(m_state) {
		case State::StNotStarted:
			return State::StNotStarted;

		case State::StRunning:
			return State::StRunning;

		case State::StReady:
			return State::StReady;

		case State::StIdle:
		case State::StError:
			break;
	}

	if (!m_deviceSampleSource) {
		return gotoError("No sample source configured");
	}

	// init: pass sample rate and center frequency to all sample rate and/or center frequency dependent sinks and wait for completion

	m_iOffset = 0;
	m_qOffset = 0;
	m_iRange = 1 << 16;
	m_qRange = 1 << 16;

	m_deviceDescription = m_deviceSampleSource->getDeviceDescription();
	m_centerFrequency = m_deviceSampleSource->getCenterFrequency();
	m_sampleRate = m_deviceSampleSource->getSampleRate();

	qDebug() << "DSPDeviceSourceEngine::gotoInit: "
            << " m_deviceDescription: " << m_deviceDescription.toStdString().c_str()
			<< " sampleRate: " << m_sampleRate
			<< " centerFrequency: " << m_centerFrequency;


	for (BasebandSampleSinks::const_iterator it = m_basebandSampleSinks.begin(); it != m_basebandSampleSinks.end(); ++it)
	{
		auto *notif = new DSPSignalNotification(m_sampleRate, m_centerFrequency);
		qDebug() << "DSPDeviceSourceEngine::gotoInit: initializing " << (*it)->getSinkName().toStdString().c_str();
		(*it)->pushMessage(notif);
	}

	// pass data to listeners
	if (m_deviceSampleSource->getMessageQueueToGUI())
	{
        auto *rep = new DSPSignalNotification(m_sampleRate, m_centerFrequency);
        m_deviceSampleSource->getMessageQueueToGUI()->push(rep);
	}

	return State::StReady;
}

DSPDeviceSourceEngine::State DSPDeviceSourceEngine::gotoRunning()
{
	qDebug("DSPDeviceSourceEngine::gotoRunning");

	switch(m_state)
    {
		case State::StNotStarted:
			return State::StNotStarted;

		case State::StIdle:
			return State::StIdle;

		case State::StRunning:
			return State::StRunning;

		case State::StReady:
		case State::StError:
			break;
	}

	if (!m_deviceSampleSource) {
		return gotoError("DSPDeviceSourceEngine::gotoRunning: No sample source configured");
	}

	qDebug() << "DSPDeviceSourceEngine::gotoRunning: " << m_deviceDescription.toStdString().c_str() << " started";

	// Start everything

	if (!m_deviceSampleSource->start()) {
		return gotoError("Could not start sample source");
	}

	for(BasebandSampleSinks::const_iterator it = m_basebandSampleSinks.begin(); it != m_basebandSampleSinks.end(); it++)
	{
        qDebug() << "DSPDeviceSourceEngine::gotoRunning: starting " << (*it)->getSinkName().toStdString().c_str();
		(*it)->start();
	}

	qDebug() << "DSPDeviceSourceEngine::gotoRunning:input message queue pending: " << m_inputMessageQueue.size();

	return State::StRunning;
}

DSPDeviceSourceEngine::State DSPDeviceSourceEngine::gotoError(const QString& errorMessage)
{
	QString message = QString("R:%1: %2").arg(getUID()).arg(errorMessage);

	qDebug() << "DSPDeviceSourceEngine::gotoError: " << message;

	m_errorMessage = message;
	m_deviceDescription.clear();
	setState(State::StError);
	return State::StError;
}

void DSPDeviceSourceEngine::handleSetSource(const std::shared_ptr<DeviceSampleSource>& source,
        const std::shared_ptr<SourceDestroyState>& destroyState)
{
	gotoIdle();

    std::shared_ptr<DeviceSampleSource> oldRef;
    {
        QMutexLocker locker(&m_sourceRefMutex);
        oldRef = std::move(m_sourceRef);
        m_sourceRef = source;
        m_sourceDestroyState = destroyState;
        m_deviceSampleSource = source.get();
    }
    oldRef.reset();

	if (m_deviceSampleSource)
	{
		qDebug("DSPDeviceSourceEngine::handleSetSource: set %s", qPrintable(source->getDeviceDescription()));
		connect(m_deviceSampleSource->getSampleFifo(), SIGNAL(dataReady()), this, SLOT(handleData()), Qt::QueuedConnection);
	}
	else
	{
		qDebug("DSPDeviceSourceEngine::handleSetSource: set none");
	}
}

void DSPDeviceSourceEngine::handleData()
{
	if(m_state == State::StRunning)
	{
		work();
	}
}

bool DSPDeviceSourceEngine::handleMessage(const Message& message)
{
    if (DSPConfigureCorrection::match(message))
    {
        auto& conf = (const DSPConfigureCorrection&) message;
        const bool dcOffsetCorrection = conf.getDCOffsetCorrection();
        const bool iqImbalanceCorrection = conf.getIQImbalanceCorrection();

        if (m_dcOffsetCorrection != dcOffsetCorrection)
        {
            m_dcOffsetCorrection = dcOffsetCorrection;
            m_iOffset = 0;
            m_qOffset = 0;
        }

        if (m_iqImbalanceCorrection != iqImbalanceCorrection)
        {
            m_iqImbalanceCorrection = iqImbalanceCorrection;
            m_iRange = 1 << 16;
            m_qRange = 1 << 16;
            m_imbalance = 65536;
        }

        m_avgAmp.reset();
        m_avgII.reset();
        m_avgII2.reset();
        m_avgIQ.reset();
        m_avgPhi.reset();
        m_avgQQ2.reset();
        m_iBeta.reset();
        m_qBeta.reset();

        return true;
    }
    else if (DSPSignalNotification::match(message))
    {
        auto& notif = (const DSPSignalNotification&) message;

        // update DSP values

        m_sampleRate = notif.getSampleRate();
        m_centerFrequency = notif.getCenterFrequency();
        m_realElseComplex = notif.getRealElseComplex();

        qDebug() << "DSPDeviceSourceEngine::handleInputMessages: DSPSignalNotification:"
            << " m_sampleRate: " << m_sampleRate
            << " m_centerFrequency: " << m_centerFrequency;

        // forward source changes to channel sinks with immediate execution (no queuing)

        for(BasebandSampleSinks::const_iterator it = m_basebandSampleSinks.begin(); it != m_basebandSampleSinks.end(); it++)
        {
            auto* rep = new DSPSignalNotification(notif); // make a copy
            qDebug() << "DSPDeviceSourceEngine::handleInputMessages: forward message to " << (*it)->getSinkName().toStdString().c_str();
            (*it)->pushMessage(rep);
        }

        // forward changes to source GUI input queue
        if (m_deviceSampleSource)
        {
            MessageQueue *guiMessageQueue = m_deviceSampleSource->getMessageQueueToGUI();
            qDebug("DSPDeviceSourceEngine::handleInputMessages: DSPSignalNotification: guiMessageQueue: %p", guiMessageQueue);

            if (guiMessageQueue)
            {
                auto* rep = new DSPSignalNotification(notif); // make a copy for the source GUI
                guiMessageQueue->push(rep);
            }
        }

        return true;
    }
    // was in handleSynchronousMessages:
	else if (DSPAcquisitionInit::match(message))
	{
        return true; // discard
	}
	else if (DSPAcquisitionStart::match(message))
	{
		setState(gotoIdle());

		if(m_state == State::StIdle) {
			setState(gotoInit()); // State goes ready if init is performed
		}

		if(m_state == State::StReady) {
			setState(gotoRunning());
		}

        return true;
	}
	else if (DSPAcquisitionStop::match(message))
	{
		setState(gotoIdle());
		Q_EMIT acquistionStopped();
        return true;
	}
	else if (DSPSetSource::match(message))
    {
        const auto& cmd = (const DSPSetSource&) message;
		handleSetSource(cmd.getSampleSource(), cmd.getDestroyState());
		Q_EMIT sampleSet();
		return true;
	}
	else if (DSPAddBasebandSampleSink::match(message))
	{
        auto cmd = (const DSPAddBasebandSampleSink&) message;
		BasebandSampleSink* sink = cmd.getSampleSink();
		m_basebandSampleSinks.push_back(sink);
        // initialize sample rate and center frequency in the sink:
        auto *msg = new DSPSignalNotification(m_sampleRate, m_centerFrequency);
        sink->pushMessage(msg);
        // start the sink:
        if(m_state == State::StRunning) {
            sink->start();
        }
		return true;
	}
	else if (DSPRemoveBasebandSampleSink::match(message))
	{
        auto cmd = (const DSPRemoveBasebandSampleSink&) message;
		BasebandSampleSink* sink = cmd.getSampleSink();
		bool deleting = cmd.getDeleting();

		// Don't dereference sink if deleting, as it may have already been deleted
		if (!deleting && (m_state == State::StRunning)) {
			sink->stop();
		}

		m_basebandSampleSinks.remove(sink);
		Q_EMIT sinkRemoved();
		return true;
	}
    else if (DSPAcquisitionError::match(message))
    {
        const DSPAcquisitionError& deviceError = (const DSPAcquisitionError&) message;
        gotoError(deviceError.getErrorMessage());
        return true;
    }

    return false;
}

void DSPDeviceSourceEngine::handleInputMessages()
{
	Message* message;

	while ((message = m_inputMessageQueue.pop()))
	{
		if (!handleMessage(*message)) {
			qDebug("%s: unhandled message: %s", Q_FUNC_INFO, message->getIdentifier());
		}
		delete message;
	}
}
