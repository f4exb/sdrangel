///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2021, 2023 Jon Beniston, M7RCE <jon@beniston.com>               //
// Copyright (C) 2022-2023 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
// Copyright (C) 2022 CRD716 <crd716@gmail.com>                                  //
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
#include <cstddef>
#include <cstring>

#include <QCoreApplication>
#include <QDebug>
#include <QDateTime>
#include <QRegularExpression>

#include "dsp/dspcommands.h"
#include "util/message.h"

#include "wavfilerecord.h"

const QString WavFileRecord::m_defaultFileBase = "test";

WavFileRecord::WavFileRecord(quint32 sampleRate, quint64 centerFrequency) :
    FileRecordInterface(),
    m_fileBase(m_defaultFileBase),
    m_fileBaseIsFileName(false),
    m_sampleRate(sampleRate),
    m_centerFrequency(centerFrequency),
    m_recordOn(false),
    m_recordStart(false),
    m_byteCount(0),
    m_msShift(0),
    m_nbChannels(2)
{
    setObjectName("WavFileRecord");
}

WavFileRecord::WavFileRecord(const QString& fileBase) :
    FileRecordInterface(),
    m_fileBase(fileBase),
    m_fileBaseIsFileName(false),
    m_sampleRate(0),
    m_centerFrequency(0),
    m_recordOn(false),
    m_recordStart(false),
    m_byteCount(0),
    m_msShift(0),
    m_nbChannels(2)
{
    setObjectName("WavFileRecord");
}

WavFileRecord::~WavFileRecord()
{
    stopRecording();
}

void WavFileRecord::setFileName(const QString& fileBase)
{
    if (!m_recordOn)
    {
        m_fileBase = fileBase;
    }
}

void WavFileRecord::genUniqueFileName(uint deviceUID, int istream)
{
    if (istream < 0) {
        setFileName(QString("rec%1_%2.wav").arg(deviceUID).arg(QDateTime::currentDateTimeUtc().toString("yyyy-MM-ddTHH_mm_ss_zzz")));
    } else {
        setFileName(QString("rec%1_%2_%3.wav").arg(deviceUID).arg(istream).arg(QDateTime::currentDateTimeUtc().toString("yyyy-MM-ddTHH_mm_ss_zzz")));
    }
}

void WavFileRecord::feed(const SampleVector::const_iterator& begin, const SampleVector::const_iterator& end, bool positiveOnly)
{
    (void) positiveOnly;

    if (!m_recordOn) {
        return;
    }

    if (begin < end) // if there is something to put out
    {
        if (m_recordStart)
        {
            writeHeader();
            m_recordStart = false;
        }

        if (SDR_RX_SAMP_SZ == 16)
        {
            m_sampleFile.write(reinterpret_cast<const char*>(&*(begin)), (end - begin)*sizeof(Sample));
            m_byteCount += (end - begin) * sizeof(Sample);
        }
        else
        {
            // Converted from 24 bit to 16 bit a block at a time for efficiency
            const std::size_t count = end - begin;
            m_convertBuffer.resize(2 * count);
            qint16 *out = m_convertBuffer.data();

            for (SampleVector::const_iterator it = begin; it != end; ++it)
            {
                *out++ = (qint16) std::min(32767, std::max(it->real() >> 8, -32768));
                *out++ = (qint16) std::min(32767, std::max(it->imag() >> 8, -32768));
            }

            m_sampleFile.write(reinterpret_cast<const char*>(m_convertBuffer.data()), 4 * count);
            m_byteCount += 4 * count;
        }
    }
}

void WavFileRecord::write(qint16 lSample, qint16 rSample)
{
    if (m_recordStart)
    {
        writeHeader();
        m_recordStart = false;
    }

    m_sampleFile.write(reinterpret_cast<const char*>(&lSample), 2);
    m_sampleFile.write(reinterpret_cast<const char*>(&rSample), 2);
    m_byteCount += 4;
}

void WavFileRecord::writeMono(qint16 sample)
{
    if (m_recordStart)
    {
        writeHeader();
        m_recordStart = false;
    }

    m_sampleFile.write(reinterpret_cast<const char*>(&sample), 2);
    m_byteCount += 2;
}

void WavFileRecord::writeMono(qint16 *samples, int nbSamples)
{
    if (m_recordStart)
    {
        writeHeader();
        m_recordStart = false;
    }

    m_sampleFile.write(reinterpret_cast<const char*>(samples), 2*nbSamples);
    m_byteCount += 2*nbSamples;
}

void WavFileRecord::start()
{
}

void WavFileRecord::stop()
{
    stopRecording();
}

bool WavFileRecord::startRecording()
{
    if (m_recordOn) {
        stopRecording();
    }

#ifdef ANDROID
    if (!m_sampleFile.isOpen())
#else
    if (!m_sampleFile.is_open())
#endif
    {
        qDebug() << "WavFileRecord::startRecording";
#ifdef ANDROID
        // FIXME: No idea how to write to a file where the filename doesn't come from the file picker
        m_currentFileName = m_fileBase + ".wav";
        m_sampleFile.setFileName(m_currentFileName);
        if (!m_sampleFile.open(QIODevice::ReadWrite))
        {
            qWarning() << "WavFileRecord::startRecording: failed to open file: " << m_currentFileName << " error " << m_sampleFile.error();
            return false;
        }
#else
        if (m_fileBaseIsFileName) {
            m_currentFileName = m_fileBase + ".wav";
        } else {
            m_currentFileName = m_fileBase + "_" + QDateTime::currentDateTimeUtc().toString("yyyy-MM-ddTHH_mm_ss_zzz") + ".wav"; // Don't use QString::arg on Android, as filename can contain %2
        }
        m_sampleFile.open(m_currentFileName.toStdString().c_str(), std::ios::binary);
        if (!m_sampleFile.is_open())
        {
            qWarning() << "WavFileRecord::startRecording: failed to open file: " << m_currentFileName;
            return false;
        }
#endif
        m_recordOn = true;
        m_recordStart = true;
        m_byteCount = 0;
    }
    return true;
}

void addString(QByteArray& buffer, const QString& type, const QString text)
{
    buffer.append(type.toUtf8(), 4);

    QByteArray s = text.toUtf8();
    s.append('\0'); // Strings should be null terminated
    if (s.size() & 1) {
        s.append('\0');
    }

    quint32 textSize = s.size();
    buffer.append(textSize & 0xff);
    buffer.append((textSize >> 8) & 0xff);
    buffer.append((textSize >> 16) & 0xff);
    buffer.append((textSize >> 24) & 0xff);

    buffer.append(s);
}

void addTag(QByteArray& buffer, const QString& id, const QString text)
{
    buffer.append(id.toUtf8(), 4);
    QByteArray s = text.toUtf8();
    int size = s.size() + 1;
    buffer.append((size >> 24) & 0xff); // MSB first
    buffer.append((size >> 16) & 0xff);
    buffer.append((size >> 8) & 0xff);
    buffer.append(size & 0xff);

    buffer.append((char)0); // flags
    buffer.append((char)0); // flags

    buffer.append((char)0); // text encoding (0 ISO-8859-1, 1 Unicode)
    buffer.append(s);
}

void WavFileRecord::setMetaData(const QString& trackTitle, const QString& album, const QString& artist)
{
    m_trackTitle = trackTitle;
    m_album = album;
    m_artist = artist;
}

bool WavFileRecord::hasMetaData() const
{
    return !m_trackTitle.isEmpty() || !m_album.isEmpty() || !m_artist.isEmpty();
}

void WavFileRecord::writeInfoList()
{
    QByteArray meta;

    meta.append("INFO", 4);

    if (!m_trackTitle.isEmpty()) {
        addString(meta, "INAM", m_trackTitle);
    }
    if (!m_album.isEmpty()) {
        addString(meta, "IPRD", m_album);
    }
    if (!m_artist.isEmpty()) {
        addString(meta, "IART", m_artist);
    }

    struct Chunk list;
    list.m_id[0] = 'L';
    list.m_id[1] = 'I';
    list.m_id[2] = 'S';
    list.m_id[3] = 'T';
    list.m_size = meta.size();

    m_sampleFile.write((char*)&list, sizeof(Chunk));
    m_sampleFile.write((char*)meta.data(), meta.size());
}

// ID3 v2.3
// https://mutagen-specs.readthedocs.io/en/latest/id3/id3v2.3.0.html
void WavFileRecord::writeID3()
{
    QByteArray meta;

    QByteArray textInfo;
    if (!m_artist.isEmpty()) {
        addTag(textInfo, "TPE1", m_artist);
    }
    if (!m_trackTitle.isEmpty()) {
        addTag(textInfo, "TIT2", m_trackTitle);
    }
    if (!m_album.isEmpty()) {
        addTag(textInfo, "TALB", m_album);
    }

    meta.append("ID3", 3);
    meta.append((char)3); // .3 version
    meta.append((char)0); // revision
    meta.append((char)0); // flags

    int textInfoSize = textInfo.size();
    meta.append((textInfoSize >> 24) & 0xff); // MSB first
    meta.append((textInfoSize >> 16) & 0xff);
    meta.append((textInfoSize >> 8) & 0xff);
    meta.append(textInfoSize & 0xff);

    meta.append(textInfo);

    if (meta.size() & 1) {
        meta.append((char)0);
    }

    struct Chunk id3;
    id3.m_id[0] = 'i';
    id3.m_id[1] = 'd';
    id3.m_id[2] = '3';
    id3.m_id[3] = ' ';
    id3.m_size = meta.size();

    m_sampleFile.write((char*)&id3, sizeof(Chunk));
    m_sampleFile.write((char*)meta.data(), meta.size());
}

bool WavFileRecord::stopRecording()
{
#ifdef ANDROID
    if (m_sampleFile.isOpen())
#else
    if (m_sampleFile.is_open())
#endif
    {
        qDebug() << "WavFileRecord::stopRecording";

#ifdef ANDROID
        quint64 dataSize = m_sampleFile.size();
#else
        quint64 dataSize = m_sampleFile.tellp();
#endif

        // Write meta data
        if (hasMetaData())
        {
            writeInfoList();
            writeID3();
        }

        // Fix up chunk sizes
#ifdef ANDROID
        quint64 fileSize = m_sampleFile.size();
        m_sampleFile.seek(offsetof(Header, m_riffHeader.m_size));
#else
        quint64 fileSize = m_sampleFile.tellp();
        m_sampleFile.seekp(offsetof(Header, m_riffHeader.m_size));
#endif
        const bool rf64 = ((fileSize - 8) >= 0xffffffffULL) ||
                          ((dataSize - sizeof(Header)) >= 0xffffffffULL);

        quint32 size = rf64 ? 0xffffffffU : (quint32)(fileSize - 8);
        m_sampleFile.write((char *)&size, 4);
#ifdef ANDROID
        m_sampleFile.seek(offsetof(Header, m_dataHeader.m_size));
#else
        m_sampleFile.seekp(offsetof(Header, m_dataHeader.m_size));
#endif
        size = rf64 ? 0xffffffffU : (quint32)(dataSize - sizeof(Header));
        m_sampleFile.write((char *)&size, 4);

        if (rf64)
        {
            DS64 ds64{};
            ds64.m_riffSize = fileSize - 8;
            ds64.m_dataSize = dataSize - sizeof(Header);
            ds64.m_sampleCount = ds64.m_dataSize / (m_nbChannels * sizeof(qint16));
            ds64.m_tableLength = 0;

#ifdef ANDROID
            m_sampleFile.seek(offsetof(Header, m_riffHeader.m_id));
            m_sampleFile.write("RF64", 4);
            m_sampleFile.seek(offsetof(Header, m_junk.m_id));
#else
            m_sampleFile.seekp(offsetof(Header, m_riffHeader.m_id));
            m_sampleFile.write("RF64", 4);
            m_sampleFile.seekp(offsetof(Header, m_junk.m_id));
#endif
            m_sampleFile.write("ds64", 4);

#ifdef ANDROID
            m_sampleFile.seek(offsetof(Header, m_ds64));
#else
            m_sampleFile.seekp(offsetof(Header, m_ds64));
#endif
            m_sampleFile.write((char *)&ds64, sizeof(ds64));
        }

        m_sampleFile.close();
        m_recordOn = false;
        m_recordStart = false;
#ifdef ANDROID
#else
        if (m_sampleFile.bad())
        {
            qWarning() << "WavFileRecord::stopRecording: an error occurred while writing to " << m_currentFileName;
            return false;
        }
#endif
    }
    return true;
}

bool WavFileRecord::handleMessage(const Message& message)
{
    if (DSPSignalNotification::match(message))
    {
        DSPSignalNotification& notif = (DSPSignalNotification&) message;

        int sampleRate = notif.getSampleRate();
        if ((sampleRate != (int)m_sampleRate) && m_recordOn) {
            qDebug() << "WavFileRecord::handleMessage: sample rate has changed. Creating a new .wav file";
            stopRecording();
            m_recordOn = true;
        }

        m_sampleRate = sampleRate;
        m_centerFrequency = notif.getCenterFrequency();
        qDebug() << "WavFileRecord::handleMessage: DSPSignalNotification: m_inputSampleRate: " << m_sampleRate
                << " m_centerFrequency: " << m_centerFrequency;

        if (m_recordOn) {
            startRecording();
        }

        return true;
    }
    else
    {
        return false;
    }
}

void WavFileRecord::writeHeader()
{
    Header header{};
    header.m_riffHeader.m_id[0] = 'R';
    header.m_riffHeader.m_id[1] = 'I';
    header.m_riffHeader.m_id[2] = 'F';
    header.m_riffHeader.m_id[3] = 'F';
    header.m_riffHeader.m_size = 0; // Needs to be fixed on close
    header.m_type[0] = 'W';
    header.m_type[1] = 'A';
    header.m_type[2] = 'V';
    header.m_type[3] = 'E';
    header.m_junk.m_id[0] = 'J';
    header.m_junk.m_id[1] = 'U';
    header.m_junk.m_id[2] = 'N';
    header.m_junk.m_id[3] = 'K';
    header.m_junk.m_size = sizeof(DS64);
    header.m_fmtHeader.m_id[0] = 'f';
    header.m_fmtHeader.m_id[1] = 'm';
    header.m_fmtHeader.m_id[2] = 't';
    header.m_fmtHeader.m_id[3] = ' ';
    header.m_fmtHeader.m_size = 16;
    header.m_audioFormat = 1; // Linear PCM
    header.m_numChannels = m_nbChannels; // 2 for I/Q
    header.m_sampleRate = m_sampleRate;
    // We always use 16-bits regardless of SDR_RX_SAMP_SZ
    header.m_byteRate = m_sampleRate * m_nbChannels * 16 / 8;
    header.m_blockAlign = m_nbChannels * 16 / 8;
    header.m_bitsPerSample = 16;

    header.m_auxiHeader.m_id[0] = 'a';
    header.m_auxiHeader.m_id[1] = 'u';
    header.m_auxiHeader.m_id[2] = 'x';
    header.m_auxiHeader.m_id[3] = 'i';
    header.m_auxiHeader.m_size = sizeof(Auxi);
    QDateTime now = QDateTime::currentDateTime();
    header.m_auxi.m_startTime.m_year = now.date().year();
    header.m_auxi.m_startTime.m_month = now.date().month();
    header.m_auxi.m_startTime.m_dayOfWeek = now.date().dayOfWeek();
    header.m_auxi.m_startTime.m_day = now.date().day();
    header.m_auxi.m_startTime.m_hour = now.time().hour();
    header.m_auxi.m_startTime.m_minute = now.time().minute();
    header.m_auxi.m_startTime.m_second = now.time().second();
    header.m_auxi.m_startTime.m_milliseconds = now.time().msec();
    header.m_auxi.m_stopTime.m_year = 0; // Needs to be fixed on close
    header.m_auxi.m_stopTime.m_month = 0;
    header.m_auxi.m_stopTime.m_dayOfWeek = 0;
    header.m_auxi.m_stopTime.m_day = 0;
    header.m_auxi.m_stopTime.m_hour = 0;
    header.m_auxi.m_stopTime.m_minute = 0;
    header.m_auxi.m_stopTime.m_second = 0;
    header.m_auxi.m_stopTime.m_milliseconds = 0;
    header.m_auxi.m_centerFreq = m_centerFrequency;
    header.m_auxi.m_adFrequency = m_sampleRate;
    header.m_auxi.m_ifFrequency = 0;
    header.m_auxi.m_bandwidth = 0;
    header.m_auxi.m_iqOffset = 0;
    header.m_auxi.m_unused2 = 0;
    header.m_auxi.m_unused3 = 0;
    header.m_auxi.m_unused4 = 0;
    header.m_auxi.m_unused5 = 0;
    memset(&header.m_auxi.m_nextFilename[0], 0, 96);

    QString appName = QCoreApplication::applicationName();
    if (appName.isEmpty()) {
        #ifdef APPLICATION_NAME
            appName = APPLICATION_NAME;
        #else
            appName = "SDRAngel";
        #endif
    }

    QString appVersion = QCoreApplication::applicationVersion();
    if (appVersion.isEmpty()) {
        #ifdef SDRANGEL_VERSION
        appVersion = SDRANGEL_VERSION;
        #endif
    }

    QString softwareString = appVersion.isEmpty()
        ? appName
        : QString("%1 %2").arg(appName, appVersion);
    QByteArray softwareBytes = softwareString.toUtf8();

    header.m_listHeader.m_id[0] = 'L';
    header.m_listHeader.m_id[1] = 'I';
    header.m_listHeader.m_id[2] = 'S';
    header.m_listHeader.m_id[3] = 'T';
    header.m_listHeader.m_size = sizeof(header.m_infoType) + sizeof(Chunk) + sizeof(header.m_isftData);

    header.m_infoType[0] = 'I';
    header.m_infoType[1] = 'N';
    header.m_infoType[2] = 'F';
    header.m_infoType[3] = 'O';

    header.m_isftHeader.m_id[0] = 'I';
    header.m_isftHeader.m_id[1] = 'S';
    header.m_isftHeader.m_id[2] = 'F';
    header.m_isftHeader.m_id[3] = 'T';
    header.m_isftHeader.m_size = sizeof(header.m_isftData);

    memset(header.m_isftData, 0, sizeof(header.m_isftData));
    std::memcpy(header.m_isftData, softwareBytes.constData(), qMin(size_t(softwareBytes.length()), sizeof(header.m_isftData) - 1));
    // Make sure the chunk size covers the entire fixed array buffer written by the struct

    header.m_dataHeader.m_id[0] = 'd';
    header.m_dataHeader.m_id[1] = 'a';
    header.m_dataHeader.m_id[2] = 't';
    header.m_dataHeader.m_id[3] = 'a';
    header.m_dataHeader.m_size = 0; // Needs to be fixed on close

    writeHeader(m_sampleFile, header);
}

static bool checkHeader(const WavFileRecord::Header& header)
{
    if (strncmp(header.m_riffHeader.m_id, "RIFF", 4)  &&
        strncmp(header.m_riffHeader.m_id, "RF64", 4))
    {
        qDebug() << "WavFileRecord::readHeader: No RIFF/RF64 header";
        return false;
    }
    if (strncmp(header.m_type, "WAVE", 4))
    {
        qDebug() << "WavFileRecord::readHeader: No WAVE header";
        return false;
    }
    if (!strncmp(header.m_riffHeader.m_id, "RF64", 4) &&
        header.m_riffHeader.m_size != 0xffffffffU)
    {
        qDebug() << "WavFileRecord::readHeader: Invalid RF64 RIFF size";
        return false;
    }
    return true;
}

static bool checkFormat(const WavFileRecord::Header& header)
{
    if (strncmp(header.m_fmtHeader.m_id, "fmt ", 4))
    {
        qDebug() << "WavFileRecord::readHeader: No fmt header";
        return false;
    }
    if (header.m_audioFormat != 1)
    {
        qDebug() << "WavFileRecord::readHeader: Audio format is not PCM";
        return false;
    }
    if (header.m_numChannels != 2)
    {
        qDebug() << "WavFileRecord::readHeader: Number of channels is not 2";
        return false;
    }
    // FileInputWorker can't handle other bits sizes
    if (header.m_bitsPerSample != 16)
    {
        qDebug() << "WavFileRecord::readHeader: Number of bits per sample is not 16";
        return false;
    }
    return true;
}


static bool readBytes(std::ifstream& file, char *data, std::streamsize size)
{
    file.read(data, size);
    return !!file;
}

static bool readBytes(QFile& file, char *data, qint64 size)
{
    return file.read(data, size) == size;
}

static bool skipBytes(std::ifstream& file, std::streamoff size)
{
    file.seekg(size, std::ios::cur);
    return !!file;
}

static bool skipBytes(QFile& file, qint64 size)
{
    return file.seek(file.pos() + size);
}

template<typename File>
bool WavFileRecord::readHeaderInternal(File& sampleFile, Header& header, bool check)
{
    memset(&header, 0, sizeof(Header));

    if (!readBytes(sampleFile, (char *) &header, sizeof(Chunk) + sizeof(header.m_type)))
    {
        qDebug() << "WavFileRecord::readHeader: End of file without reading header";
        return false;
    }

    if (check && !checkHeader(header)) {
        qDebug() << "WavFileRecord::readHeader: Header failure";
        return false;
    }

    Chunk chunkHeader;
    bool gotData = false;
    bool gotFmt = false;
    bool gotDs64 = false;

    while (!gotData)
    {
        if (!readBytes(sampleFile, (char *) &chunkHeader, sizeof(Chunk)))
        {
            qDebug() << "WavFileRecord::readHeader: End of file without reading data header";
            return false;
        }
        if (!strncmp(chunkHeader.m_id, "fmt ", sizeof(chunkHeader.m_id)))
        {
            const quint32 formatSize = sizeof(header.m_audioFormat) + sizeof(header.m_numChannels) +
                                       sizeof(header.m_sampleRate) + sizeof(header.m_byteRate) +
                                       sizeof(header.m_blockAlign) + sizeof(header.m_bitsPerSample);
            if (gotFmt)
            {
                qDebug() << "WavFileRecord::readHeader: Duplicate format";
                return false;
            }
            if (chunkHeader.m_size < formatSize)
            {
                qDebug() << "WavFileRecord::readHeader: Invalid format size";
                return false;
            }

            memcpy(&header.m_fmtHeader, &chunkHeader, sizeof(Chunk));
            if (!readBytes(sampleFile, (char *) &header.m_audioFormat, sizeof(header.m_audioFormat)) ||
                !readBytes(sampleFile, (char *) &header.m_numChannels, sizeof(header.m_numChannels)) ||
                !readBytes(sampleFile, (char *) &header.m_sampleRate, sizeof(header.m_sampleRate)) ||
                !readBytes(sampleFile, (char *) &header.m_byteRate, sizeof(header.m_byteRate)) ||
                !readBytes(sampleFile, (char *) &header.m_blockAlign, sizeof(header.m_blockAlign)) ||
                !readBytes(sampleFile, (char *) &header.m_bitsPerSample, sizeof(header.m_bitsPerSample)))
            {
                qDebug() << "WavFileRecord::readHeader: End of file while reading format";
                return false;
            }
            if (check && !checkFormat(header)) {
                qDebug() << "WavFileRecord::readHeader: Incompatible format failure";
                return false;
            }

            gotFmt = true;

            // Skip remaining payload and word-alignment padding
            if (!skipBytes(sampleFile, chunkHeader.m_size - formatSize + (chunkHeader.m_size & 1)))
            {
                qDebug() << "WavFileRecord::readHeader: Error while skipping format";
                return false;
            }
        }
        else if (!strncmp(chunkHeader.m_id, "JUNK", sizeof(chunkHeader.m_id)))
        {
            memcpy(&header.m_junk, &chunkHeader, sizeof(Chunk));
            if (!skipBytes(sampleFile, static_cast<qint64>(chunkHeader.m_size) + (chunkHeader.m_size & 1)))
            {
                qDebug() << "WavFileRecord::readHeader: Error while skipping JUNK";
                return false;
            }
        }
        else if (!strncmp(chunkHeader.m_id, "ds64", sizeof(chunkHeader.m_id)))
        {
            if (chunkHeader.m_size < sizeof(DS64))
            {
                qDebug() << "WavFileRecord::readHeader: Invalid ds64 size";
                return false;
            }
            memcpy(&header.m_junk, &chunkHeader, sizeof(Chunk));
            if (!readBytes(sampleFile, (char *) &header.m_ds64, sizeof(DS64)))
            {
                qDebug() << "WavFileRecord::readHeader: End of file while reading ds64";
                return false;
            }
            if (!skipBytes(sampleFile, chunkHeader.m_size - sizeof(DS64) + (chunkHeader.m_size & 1)))
            {
                qDebug() << "WavFileRecord::readHeader: Error while skipping ds64";
                return false;
            }
            gotDs64 = true;
        }
        else if (!strncmp(chunkHeader.m_id, "auxi", sizeof(chunkHeader.m_id)))
        {
            if (chunkHeader.m_size < sizeof(Auxi))
            {
                qDebug() << "WavFileRecord::readHeader: Invalid auxi size";
                return false;
            }

            memcpy(&header.m_auxiHeader, &chunkHeader, sizeof(Chunk));
            if (!readBytes(sampleFile, (char *) &header.m_auxi, sizeof(Auxi)))
            {
                qDebug() << "WavFileRecord::readHeader: End of file while reading auxi";
                return false;
            }
            if (!skipBytes(sampleFile, chunkHeader.m_size - sizeof(Auxi) + (chunkHeader.m_size & 1)))
            {
                qDebug() << "WavFileRecord::readHeader: Error while skipping auxi";
                return false;
            }

        }
        else if (!strncmp(chunkHeader.m_id, "data", 4))
        {
            memcpy(&header.m_dataHeader, &chunkHeader, sizeof(Chunk));

            if (gotDs64 && !strncmp(header.m_riffHeader.m_id, "RF64", 4) &&
                    header.m_dataHeader.m_size != 0xffffffffU) {
                qDebug() << "WavFileRecord::readHeader: Invalid RF64 data size";
                return false;
            }
            gotData = true;
        }
        else if (!strncmp(chunkHeader.m_id, "LIST", 4))
        {
            // Safely skip LIST INFO chunks without printing an "unknown section" warning
            if (!skipBytes(sampleFile, static_cast<qint64>(chunkHeader.m_size) + (chunkHeader.m_size & 1)))
            {
                qDebug() << "WavFileRecord::readHeader: Error while skipping LIST";
                return false;
            }
        }
        else
        {
            qDebug() << "WavFileRecord::readHeader: skipping unknown section :" << chunkHeader.m_id;
            if (!skipBytes(sampleFile, static_cast<qint64>(chunkHeader.m_size) + (chunkHeader.m_size & 1)))
            {
                qDebug() << "WavFileRecord::readHeader: Error while skipping" << chunkHeader.m_id;
                return false;
            }

        }
    }

    if (check && !gotFmt)
    {
        qDebug() << "WavFileRecord::readHeader: No format";
        return false;
    }
    if (check && !strncmp(header.m_riffHeader.m_id, "RF64", 4) && !gotDs64)
    {
        qDebug() << "WavFileRecord::readHeader: No ds64 header";
        return false;
    }

    return true;
}

bool WavFileRecord::readHeader(std::ifstream& sampleFile, Header& header, bool check)
{
    return readHeaderInternal(sampleFile, header, check);
}

bool WavFileRecord::readHeader(QFile& sampleFile, Header& header)
{
    return readHeaderInternal(sampleFile, header, true);
}

void WavFileRecord::writeHeader(std::ofstream& sampleFile, Header& header)
{
    sampleFile.write((const char *) &header, sizeof(Header));
}

void WavFileRecord::writeHeader(QFile& sampleFile, Header& header)
{
    sampleFile.write((const char *) &header, sizeof(Header));
}

bool WavFileRecord::getCenterFrequency(QString fileName, quint64& centerFrequency)
{
    // Attempt to extract center frequency from filename
    QRegularExpression freqkRE("(([0-9]+)kHz)");
    QRegularExpression freqRE("(([0-9]+)Hz)");
    QRegularExpressionMatch freqkREMatch = freqkRE.match(fileName);
    QRegularExpressionMatch freqREMatch = freqRE.match(fileName);

    if (freqkREMatch.hasMatch())
    {
        centerFrequency = freqkREMatch.capturedTexts()[2].toLongLong() * 1000LL;
        return true;
    }
    else if (freqREMatch.hasMatch())
    {
        centerFrequency = freqREMatch.capturedTexts()[2].toLongLong();
        return true;
    }
    return false;
}

bool WavFileRecord::getStartTime(QString fileName, QDateTime& startTime)
{
    // Attempt to extract start time from filename
    QRegularExpression dateTimeRE("([12][0-9][0-9][0-9]).?([01][0-9]).?([0-3][0-9]).?([0-2][0-9]).?([0-5][0-9]).?([0-5][0-9])");
    QRegularExpressionMatch match = dateTimeRE.match(fileName);
    if (match.hasMatch())
    {
        startTime = QDateTime(QDate(
                                  match.capturedTexts()[1].toInt(),
                                  match.capturedTexts()[2].toInt(),
                                  match.capturedTexts()[3].toInt()),
                              QTime(
                                  match.capturedTexts()[4].toInt(),
                                  match.capturedTexts()[5].toInt(),
                                  match.capturedTexts()[6].toInt()));
        return true;
    }
    return false;
}

QDateTime WavFileRecord::Header::getStartTime() const
{
    return QDateTime(QDate(m_auxi.m_startTime.m_year,
                           m_auxi.m_startTime.m_month,
                           m_auxi.m_startTime.m_day),
                     QTime(m_auxi.m_startTime.m_hour,
                           m_auxi.m_startTime.m_minute,
                           m_auxi.m_startTime.m_second,
                           m_auxi.m_startTime.m_milliseconds));
}
