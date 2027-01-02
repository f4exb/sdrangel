///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2024 Jon Beniston, M7RCE <jon@beniston.com>                     //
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

#ifndef INCLUDE_SDRANGELSERVERLIST_H
#define INCLUDE_SDRANGELSERVERLIST_H

#include <limits>
#include <QtCore>
#include <QTimer>

#include "export.h"

class QNetworkAccessManager;
class QNetworkReply;
class QNetworkDiskCache;

// Gets a list of public SDRangel Servers from https://sdrangel.org/websdr/
class SDRBASE_API SDRangelServerList : public QObject
{
    Q_OBJECT

public:

    struct SDRangelServer {
        QString m_address;
        quint16 m_port = 0;
        QString m_protocol;
        qint64 m_minFrequency = 0;
        qint64 m_maxFrequency = std::numeric_limits<qint64>::max();
        int m_maxSampleRate = std::numeric_limits<int>::max();
        QString m_device;
        QString m_antenna;
        bool m_remoteControl = false;
        QString m_stationName;
        QString m_location;
        float m_latitude = 0.0f;
        float m_longitude = 0.0f;
        float m_altitude = 0.0f;
        bool m_isotropic = false;
        float m_azimuth = 0.0f;
        float m_elevation = 0.0f;
        int m_clients = 0;
        int m_maxClients = 4;
        int m_timeLimit = 0;        // In minutes
    };

    SDRangelServerList();
    ~SDRangelServerList();

    void getData();
    void getDataPeriodically(int periodInMins=1);

public Q_SLOTS:
    void handleReply(QNetworkReply* reply);
    void update();

Q_SIGNALS:
    void dataUpdated(const QList<SDRangelServer>& sdrs);  // Emitted when data are available.

private:
    QNetworkAccessManager *m_networkManager;
    QNetworkDiskCache *m_cache;
    QTimer m_timer;             // Timer for periodic updates

    void handleJSON(const QString& url, const QByteArray& bytes);

};

#endif /* INCLUDE_SDRANGELSERVERLIST_H */
