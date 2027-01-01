///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026                                                             //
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

#ifndef INCLUDE_DSP_DEVICESWAPWAIT_H
#define INCLUDE_DSP_DEVICESWAPWAIT_H

#include <QDebug>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QMetaObject>
#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>

// Runs an engine action and waits for an asynchronous source/sink/MIMO device swap to
// be installed or detached. The engine emits the generic sampleSet() signal for every
// swap, and done() is re-checked after every wake-up and before starting the wait, so a
// stale signal from an earlier queued swap cannot release the wait early.
//
// The wait uses a nested event loop that excludes user input and socket notifiers (so
// GUI-thread HTTP/Web API requests cannot run inside the wait) and is bounded; a timeout
// is logged. action() returns a non-negative result only when it posted an asynchronous
// swap; a negative result means there is nothing to wait for. confirmed is true only
// when done() observed the expected engine state, so callers must not treat a timed-out
// swap as successful.
namespace DeviceSwapWait
{

struct Result
{
    int value = -1;         //!< action() result; -1 if the action failed or nothing was posted
    bool confirmed = false; //!< true when the expected engine state was observed
};

inline Result run(
    QObject *engine,
    const std::function<int()> &action,
    const std::function<bool()> &done,
    const QString &what,
    int timeoutMs = 3000)
{
    if (!engine) {
        const int value = action();
        return { value, value >= 0 && done() };
    }

    QEventLoop loop;
    QMetaObject::Connection conn = QObject::connect(engine, SIGNAL(sampleSet()), &loop, SLOT(quit()));
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    QElapsedTimer elapsed;
    elapsed.start();

    const int value = action();

    if (value < 0) {
        QObject::disconnect(conn);
        return { value, false };
    }

    while (!done()) {
        const int remainingMs = timeoutMs - (int) elapsed.elapsed();

        if (remainingMs <= 0) {
            QObject::disconnect(conn);
            qWarning().noquote() << what << "timed out after" << timeoutMs << "ms";
            return { value, false };
        }

        timer.start(remainingMs);
        loop.exec(QEventLoop::ExcludeUserInputEvents | QEventLoop::ExcludeSocketNotifiers);

        if (timer.isActive()) {
            timer.stop();
        }
    }

    QObject::disconnect(conn);
    return { value, true };
}

} // namespace DeviceSwapWait

#endif // INCLUDE_DSP_DEVICESWAPWAIT_H
