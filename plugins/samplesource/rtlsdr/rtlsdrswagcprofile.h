#ifndef RTLSDRSWAGCPROFILE_H
#define RTLSDRSWAGCPROFILE_H

#include <QString>
#include <QStringList>
#include <QVector>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QtGlobal>
#include <algorithm>
#include <cmath>

// Custom SAGC profile parameters. The existing built-in profiles remain fixed presets; this
// one is editable from the GUI/WebAPI. Values are stored as a compact semicolon-separated
// key=value string (same idea as m_rtlAgc / firTaps), so presets and the WebAPI keep it without
// a large set of individual schema fields. Out-of-range or malformed values are clamped or
// fall back to the defaults.
struct RtlSdrSwAgcCustomProfile
{
    enum Sensor
    {
        SENSOR_RMS = 0,   //!< loop sensor is smoothed RMS level in dBFS
        SENSOR_PEAK = 1,  //!< loop sensor is peak level in dBFS
        SENSOR_ADSB = 2   //!< loop sensor is device-local ADS-B pulse RSSI
    };
    // Legacy aliases kept for older call sites/config strings.
    static constexpr int MODE_RMS = SENSOR_RMS;
    static constexpr int MODE_CLIP_GUARD = SENSOR_PEAK;
    static constexpr int MODE_ADSB_RSSI = SENSOR_ADSB;

    int mode = SENSOR_RMS;

    // RMS target loop
    double rmsTargetDb = -12.0;
    double rmsTauMs = 100.0;
    double attackTauMs = 400.0;
    double releaseTauMs = 600.0;
    double deadbandDb = 0.05;
    double maxStepDb = 0.8;
    double clipBackoffDb = 0.7;
    double clipThresholdPct = 0.1;

    // Peak / clip guard loop
    double peakGuardDb = -3.0;
    double targetPeakDb = -9.0;
    double peakDecayPerStepDb = 0.05;  // 2.5 dB/s: remembers pulse peaks, releases promptly
    double maxRiseStepDb = 20.0 / 750.0;
    double riseGain = 0.2;
    int holdoffSteps = 8;

    static RtlSdrSwAgcCustomProfile defaults()
    {
        return RtlSdrSwAgcCustomProfile();
    }

    // Factory defaults for every SAGC profile slot. Profiles 0..4 are the RMS presets that
    // used to be hard-coded in rtlsdrthread.cpp; profile 5 is the peak-sensor ADS-B preset
    // (formerly called the ADS-B clip guard); profile 6 is the spare custom slot.
    static RtlSdrSwAgcCustomProfile defaultsForProfile(int index)
    {
        RtlSdrSwAgcCustomProfile p = defaults();
        switch (index) {
        case 0: // FM broadcast
            p.mode = SENSOR_RMS; p.rmsTargetDb = -12.0; p.targetPeakDb = -9.0;
            p.rmsTauMs = 60.0; p.attackTauMs = 400.0; p.releaseTauMs = 550.0;
            p.deadbandDb = 0.05; p.maxStepDb = 0.8; p.clipBackoffDb = 0.7; p.clipThresholdPct = 0.1;
            break;
        case 1: // NFM
            p.mode = SENSOR_RMS; p.rmsTargetDb = -12.0; p.targetPeakDb = -9.0;
            p.rmsTauMs = 80.0; p.attackTauMs = 350.0; p.releaseTauMs = 650.0;
            p.deadbandDb = 0.05; p.maxStepDb = 0.8; p.clipBackoffDb = 0.7; p.clipThresholdPct = 0.1;
            break;
        case 2: // AM broadcast
            p.mode = SENSOR_RMS; p.rmsTargetDb = -12.0; p.targetPeakDb = -9.0;
            p.rmsTauMs = 1000.0; p.attackTauMs = 600.0; p.releaseTauMs = 1100.0;
            p.deadbandDb = 0.10; p.maxStepDb = 0.7; p.clipBackoffDb = 0.7; p.clipThresholdPct = 0.1;
            break;
        case 3: // Ham SSB
            p.mode = SENSOR_RMS; p.rmsTargetDb = -12.0; p.targetPeakDb = -9.0;
            p.rmsTauMs = 100.0; p.attackTauMs = 300.0; p.releaseTauMs = 700.0;
            p.deadbandDb = 0.05; p.maxStepDb = 0.8; p.clipBackoffDb = 0.7; p.clipThresholdPct = 0.1;
            break;
        case 4: // DAGC match
            p.mode = SENSOR_RMS; p.rmsTargetDb = -11.7; p.targetPeakDb = -9.0;
            p.rmsTauMs = 50.0; p.attackTauMs = 400.0; p.releaseTauMs = 500.0;
            p.deadbandDb = 0.05; p.maxStepDb = 0.8; p.clipBackoffDb = 0.7; p.clipThresholdPct = 0.1;
            break;
        case 5: // Peak-sensor ADS-B profile (tuned for peak near full scale, no clipping)
            p.mode = SENSOR_PEAK;
            p.peakGuardDb = -2.0; p.targetPeakDb = -3.3; p.peakDecayPerStepDb = 0.021;
            p.maxRiseStepDb = 0.006; p.riseGain = 0.5263157895; p.holdoffSteps = 158;
            p.clipBackoffDb = 1.2; p.clipThresholdPct = 0.1;
            break;
        case 8: // Device-local ADS-B pulse RSSI profile
            p.mode = SENSOR_ADSB;
            // Peak-hold pulse RSSI target calibrated from live ADS-B observations so the
            // tuned peak operating point (~-4 dBFS) is reached without clipping.
            p.rmsTargetDb = -3.0; p.rmsTauMs = 100.0;
            p.attackTauMs = 1500.0; p.releaseTauMs = 1500.0;
            p.deadbandDb = 0.15; p.maxStepDb = 0.8;
            p.clipBackoffDb = 1.2; p.clipThresholdPct = 0.0;
            // Any ADC clipping triggers the proportional backoff; slow-creep recovery after
            // a clip uses the same tuned ADS-B guard timing.
            p.peakGuardDb = -2.0; p.targetPeakDb = -3.3; p.peakDecayPerStepDb = 0.021;
            p.maxRiseStepDb = 0.006; p.riseGain = 0.5263157895; p.holdoffSteps = 158;
            break;
        default: // spare custom slot
            break;
        }
        p.clamp();
        return p;
    }

    static QString profileName(int index)
    {
        switch (index) {
        case 0: return QStringLiteral("FM broadcast");
        case 1: return QStringLiteral("NFM");
        case 2: return QStringLiteral("AM broadcast");
        case 3: return QStringLiteral("Ham SSB");
        case 4: return QStringLiteral("DAGC match");
        case 5: return QStringLiteral("Peak (ADS-B)");
        case 8: return QStringLiteral("ADS-B RSSI");
        default: return QStringLiteral("Custom");
        }
    }

    // Per-profile overrides are stored as "index=paramstring|index=paramstring".
    static QString overrideSet(const QString &store, int index, const RtlSdrSwAgcCustomProfile &p)
    {
        QStringList entries;
        const QStringList old = store.split(QLatin1Char('|'), Qt::SkipEmptyParts);
        for (const QString &entry : old) {
            const int eq = entry.indexOf(QLatin1Char('='));
            if (eq > 0 && entry.left(eq).trimmed().toInt() == index) continue;
            entries << entry;
        }
        entries << QStringLiteral("%1=%2").arg(index).arg(p.toString());
        return entries.join(QLatin1Char('|'));
    }

    static QString overrideClear(const QString &store, int index)
    {
        QStringList entries;
        const QStringList old = store.split(QLatin1Char('|'), Qt::SkipEmptyParts);
        for (const QString &entry : old) {
            const int eq = entry.indexOf(QLatin1Char('='));
            if (eq > 0 && entry.left(eq).trimmed().toInt() == index) continue;
            entries << entry;
        }
        return entries.join(QLatin1Char('|'));
    }

    static bool overrideGet(const QString &store, int index, RtlSdrSwAgcCustomProfile *out)
    {
        const QStringList old = store.split(QLatin1Char('|'), Qt::SkipEmptyParts);
        for (const QString &entry : old) {
            const int eq = entry.indexOf(QLatin1Char('='));
            if (eq > 0 && entry.left(eq).trimmed().toInt() == index) {
                if (out) *out = parse(entry.mid(eq + 1));
                return true;
            }
        }
        return false;
    }

    static RtlSdrSwAgcCustomProfile resolveForProfile(int index, const QString &store,
                                                       const QString &legacyCustom = QString())
    {
        RtlSdrSwAgcCustomProfile p;
        if (overrideGet(store, index, &p)) {
            return p;
        }
        if (index == 6 && !legacyCustom.trimmed().isEmpty()) {
            return parse(legacyCustom);
        }
        return defaultsForProfile(index);
    }

    void clamp()
    {
        mode = (mode == SENSOR_PEAK) ? SENSOR_PEAK : ((mode == SENSOR_ADSB) ? SENSOR_ADSB : SENSOR_RMS);
        rmsTargetDb = qBound(-120.0, rmsTargetDb, 0.0);
        rmsTauMs = qBound(1.0, rmsTauMs, 5000.0);
        attackTauMs = qBound(1.0, attackTauMs, 5000.0);
        releaseTauMs = qBound(1.0, releaseTauMs, 5000.0);
        deadbandDb = qBound(0.0, deadbandDb, 20.0);
        maxStepDb = qBound(0.01, maxStepDb, 20.0);
        clipBackoffDb = qBound(0.0, clipBackoffDb, 40.0);
        clipThresholdPct = qBound(0.0, clipThresholdPct, 100.0);
        peakGuardDb = qBound(-60.0, peakGuardDb, 0.0);
        targetPeakDb = qBound(-120.0, targetPeakDb, 0.0);
        peakDecayPerStepDb = qBound(0.0, peakDecayPerStepDb, 10.0);
        maxRiseStepDb = qBound(0.0, maxRiseStepDb, 20.0);
        riseGain = qBound(0.0, riseGain, 1.0);
        holdoffSteps = qBound(0, holdoffSteps, 1000);
    }

    static RtlSdrSwAgcCustomProfile parse(const QString &text)
    {
        RtlSdrSwAgcCustomProfile p;

        const QStringList parts = text.split(QLatin1Char(';'));
        for (const QString &part : parts) {
            const QString trimmed = part.trimmed();
            const int eq = trimmed.indexOf(QLatin1Char('='));
            if (eq <= 0) {
                continue;
            }
            const QString key = trimmed.left(eq).trimmed();
            const QString value = trimmed.mid(eq + 1).trimmed();
            bool ok = false;

            if (key == QLatin1String("mode")) {
                const int v = value.toInt(&ok);
                if (ok) p.mode = (v == SENSOR_PEAK) ? SENSOR_PEAK : ((v == SENSOR_ADSB) ? SENSOR_ADSB : SENSOR_RMS);
            } else if (key == QLatin1String("rmsTarget")) {
                const double v = value.toDouble(&ok); if (ok) p.rmsTargetDb = v;
            } else if (key == QLatin1String("rmsTau")) {
                const double v = value.toDouble(&ok); if (ok) p.rmsTauMs = v;
            } else if (key == QLatin1String("attack")) {
                const double v = value.toDouble(&ok); if (ok) p.attackTauMs = v;
            } else if (key == QLatin1String("release")) {
                const double v = value.toDouble(&ok); if (ok) p.releaseTauMs = v;
            } else if (key == QLatin1String("deadband")) {
                const double v = value.toDouble(&ok); if (ok) p.deadbandDb = v;
            } else if (key == QLatin1String("maxStep")) {
                const double v = value.toDouble(&ok); if (ok) p.maxStepDb = v;
            } else if (key == QLatin1String("clipBackoff")) {
                const double v = value.toDouble(&ok); if (ok) p.clipBackoffDb = v;
            } else if (key == QLatin1String("clipThreshold")) {
                const double v = value.toDouble(&ok); if (ok) p.clipThresholdPct = v;
            } else if (key == QLatin1String("peakGuard")) {
                const double v = value.toDouble(&ok); if (ok) p.peakGuardDb = v;
            } else if (key == QLatin1String("targetPeak")) {
                const double v = value.toDouble(&ok); if (ok) p.targetPeakDb = v;
            } else if (key == QLatin1String("peakDecay")) {
                const double v = value.toDouble(&ok); if (ok) p.peakDecayPerStepDb = v;
            } else if (key == QLatin1String("maxRise")) {
                const double v = value.toDouble(&ok); if (ok) p.maxRiseStepDb = v;
            } else if (key == QLatin1String("riseGain")) {
                const double v = value.toDouble(&ok); if (ok) p.riseGain = v;
            } else if (key == QLatin1String("holdoff")) {
                const int v = value.toInt(&ok); if (ok) p.holdoffSteps = v;
            }
        }

        p.clamp();
        return p;
    }

    QString toString() const
    {
        RtlSdrSwAgcCustomProfile p = *this;
        p.clamp();
        auto f = [](double v) { return QString::number(v, 'g', 10); };
        QStringList parts;
        parts << QStringLiteral("mode=%1").arg(p.mode)
              << QStringLiteral("rmsTarget=%1").arg(f(p.rmsTargetDb))
              << QStringLiteral("rmsTau=%1").arg(f(p.rmsTauMs))
              << QStringLiteral("attack=%1").arg(f(p.attackTauMs))
              << QStringLiteral("release=%1").arg(f(p.releaseTauMs))
              << QStringLiteral("deadband=%1").arg(f(p.deadbandDb))
              << QStringLiteral("maxStep=%1").arg(f(p.maxStepDb))
              << QStringLiteral("clipBackoff=%1").arg(f(p.clipBackoffDb))
              << QStringLiteral("clipThreshold=%1").arg(f(p.clipThresholdPct))
              << QStringLiteral("peakGuard=%1").arg(f(p.peakGuardDb))
              << QStringLiteral("targetPeak=%1").arg(f(p.targetPeakDb))
              << QStringLiteral("peakDecay=%1").arg(f(p.peakDecayPerStepDb))
              << QStringLiteral("maxRise=%1").arg(f(p.maxRiseStepDb))
              << QStringLiteral("riseGain=%1").arg(f(p.riseGain))
              << QStringLiteral("holdoff=%1").arg(p.holdoffSteps);
        return parts.join(QLatin1Char(';'));
    }
};

struct RtlSdrSwAgcProfileEntry
{
    int id = 0;
    QString name;
    RtlSdrSwAgcCustomProfile params;
};

// Persistent editable profile list. An empty store means the factory list; a non-empty
// JSON store (including an empty profiles array when all profiles were deleted) is the
// authoritative list. Legacy "index=params|..." override strings are still read.
struct RtlSdrSwAgcProfileStore
{
    static QVector<RtlSdrSwAgcProfileEntry> factoryEntries()
    {
        QVector<RtlSdrSwAgcProfileEntry> list;
        for (int i = 0; i < 7; ++i) {
            RtlSdrSwAgcProfileEntry e;
            e.id = i;
            e.name = RtlSdrSwAgcCustomProfile::profileName(i);
            e.params = RtlSdrSwAgcCustomProfile::defaultsForProfile(i);
            list.append(e);
        }
        {
            // New device-local ADS-B RSSI profile type (profile 7 remains the user's tuned
            // Peak/ADS-B profile and is untouched).
            RtlSdrSwAgcProfileEntry e;
            e.id = 8;
            e.name = RtlSdrSwAgcCustomProfile::profileName(8);
            e.params = RtlSdrSwAgcCustomProfile::defaultsForProfile(8);
            list.append(e);
        }
        return list;
    }

    static QString serialize(const QVector<RtlSdrSwAgcProfileEntry> &list)
    {
        QJsonArray arr;
        for (const auto &e : list) {
            QJsonObject o;
            o.insert(QStringLiteral("id"), e.id);
            o.insert(QStringLiteral("name"), e.name);
            o.insert(QStringLiteral("params"), e.params.toString());
            arr.append(o);
        }
        QJsonObject root;
        root.insert(QStringLiteral("profiles"), arr);
        return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
    }

    static QVector<RtlSdrSwAgcProfileEntry> entries(const QString &store)
    {
        const QString trimmed = store.trimmed();
        if (trimmed.isEmpty()) {
            return factoryEntries();
        }
        if (trimmed.startsWith(QLatin1Char('{'))) {
            QJsonParseError err;
            const QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8(), &err);
            if (err.error == QJsonParseError::NoError && doc.isObject()) {
                const QJsonArray arr = doc.object().value(QStringLiteral("profiles")).toArray();
                QVector<RtlSdrSwAgcProfileEntry> list;
                for (const QJsonValue &v : arr) {
                    const QJsonObject o = v.toObject();
                    RtlSdrSwAgcProfileEntry e;
                    e.id = o.value(QStringLiteral("id")).toInt(-1);
                    if (e.id < 0) continue;
                    e.name = o.value(QStringLiteral("name")).toString(
                            RtlSdrSwAgcCustomProfile::profileName(e.id));
                    e.params = RtlSdrSwAgcCustomProfile::parse(
                            o.value(QStringLiteral("params")).toString());
                    list.append(e);
                }
                bool hasAdsbRssi = false;
                for (const auto &e : list) {
                    if (e.id == 8) { hasAdsbRssi = true; break; }
                }
                if (!hasAdsbRssi) {
                    RtlSdrSwAgcProfileEntry e;
                    e.id = 8;
                    e.name = RtlSdrSwAgcCustomProfile::profileName(8);
                    e.params = RtlSdrSwAgcCustomProfile::defaultsForProfile(8);
                    list.append(e);
                }
                return list;
            }
        }
        // Legacy override string: start from factory and apply entries.
        QVector<RtlSdrSwAgcProfileEntry> list = factoryEntries();
        const QStringList parts = trimmed.split(QLatin1Char('|'), Qt::SkipEmptyParts);
        for (const QString &part : parts) {
            const int eq = part.indexOf(QLatin1Char('='));
            if (eq <= 0) continue;
            bool ok = false;
            const int id = part.left(eq).trimmed().toInt(&ok);
            if (!ok) continue;
            for (auto &e : list) {
                if (e.id == id) {
                    e.params = RtlSdrSwAgcCustomProfile::parse(part.mid(eq + 1));
                    break;
                }
            }
        }
        return list;
    }

    static RtlSdrSwAgcCustomProfile resolve(int id, const QString &store,
                                             const QString &legacyCustom = QString())
    {
        if (store.trimmed().isEmpty() && id == 6 && !legacyCustom.trimmed().isEmpty()) {
            return RtlSdrSwAgcCustomProfile::parse(legacyCustom);
        }
        for (const auto &e : entries(store)) {
            if (e.id == id) return e.params;
        }
        return id >= 0 && id <= 8 ? RtlSdrSwAgcCustomProfile::defaultsForProfile(id)
                                  : RtlSdrSwAgcCustomProfile::defaults();
    }

    static QString nameFor(int id, const QString &store)
    {
        for (const auto &e : entries(store)) {
            if (e.id == id) return e.name;
        }
        return RtlSdrSwAgcCustomProfile::profileName(id);
    }

    static QString update(const QString &store, int id, const RtlSdrSwAgcCustomProfile &p)
    {
        QVector<RtlSdrSwAgcProfileEntry> list = entries(store);
        for (auto &e : list) {
            if (e.id == id) {
                e.params = p;
                return serialize(list);
            }
        }
        return store;
    }

    static QString rename(const QString &store, int id, const QString &name)
    {
        QVector<RtlSdrSwAgcProfileEntry> list = entries(store);
        const QString trimmed = name.trimmed();
        if (trimmed.isEmpty()) return store;
        for (auto &e : list) {
            if (e.id == id) {
                e.name = trimmed;
                return serialize(list);
            }
        }
        return store;
    }

    static QString add(const QString &store, const QString &name,
                       const RtlSdrSwAgcCustomProfile &p, int *newId = nullptr)
    {
        QVector<RtlSdrSwAgcProfileEntry> list = entries(store);
        int maxId = 6;
        for (const auto &e : list) maxId = std::max(maxId, e.id);
        RtlSdrSwAgcProfileEntry e;
        e.id = maxId + 1;
        e.name = name.trimmed().isEmpty() ? QStringLiteral("Profile %1").arg(e.id) : name.trimmed();
        e.params = p;
        list.append(e);
        if (newId) *newId = e.id;
        return serialize(list);
    }

    static QString remove(const QString &store, int id)
    {
        QVector<RtlSdrSwAgcProfileEntry> list = entries(store);
        for (int i = 0; i < list.size(); ++i) {
            if (list[i].id == id) {
                list.removeAt(i);
                break;
            }
        }
        return serialize(list);
    }

    static QString filePath()
    {
        QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (dir.isEmpty()) dir = QDir::homePath() + QStringLiteral("/.config/SDRangel");
        return dir + QStringLiteral("/rtlsdr_sagc_profiles.json");
    }

    static QString loadFile()
    {
        QFile f(filePath());
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();
        const QString text = QString::fromUtf8(f.readAll()).trimmed();
        return text.startsWith(QLatin1Char('{')) ? text : QString();
    }

    static void saveFile(const QString &store)
    {
        const QString path = filePath();
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            f.write(store.toUtf8());
            f.write("\n");
        }
    }
};

static inline bool rtlSdrSwAgcCustomIsClipGuard(const QString &text)
{
    return RtlSdrSwAgcCustomProfile::parse(text).mode == RtlSdrSwAgcCustomProfile::SENSOR_PEAK;
}

#endif // RTLSDRSWAGCPROFILE_H
