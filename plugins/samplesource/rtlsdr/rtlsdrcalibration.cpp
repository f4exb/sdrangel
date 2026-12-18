#include "rtlsdrcalibration.h"
#include "rtlsdrvgain.h"
#include "rtlsdrgainmap.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QSaveFile>
#include <QStandardPaths>
#include <cmath>

namespace {

struct CalCurve
{
    QVector<int> words;
    QVector<float> gains;
    QVector<float> lnaGains;
    QVector<float> mixGains;
    bool custom = false;
    bool lnaCustom = false;
    bool mixCustom = false;
    QString source;
    QJsonObject meta;
    QJsonObject stageMeta;
};

QMutex g_calMutex;
CalCurve g_calCurve;
bool g_calLoaded = false;

float clampf(float x, float lo, float hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

QString calibrationPathUnlocked()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty()) {
        dir = QDir::homePath() + QStringLiteral("/.config/sdrangel");
    }
    return QDir(dir).filePath(QStringLiteral("rtlsdr_vga_calibration.json"));
}

void resetCurveUnlocked()
{
    g_calCurve.words.clear();
    g_calCurve.gains.clear();
    g_calCurve.lnaGains.clear();
    g_calCurve.mixGains.clear();
    for (int i = 0; i < kR82xxVgaPoints; i++) {
        g_calCurve.words.append(kR82xxVgaWord[i]);
        g_calCurve.gains.append(kR82xxVgaGainDb[i]);
    }
    for (int i = 0; i < 16; i++) {
        g_calCurve.lnaGains.append(kRtlSdrLnaGainDb[i]);
        g_calCurve.mixGains.append(kRtlSdrMixGainDb[i]);
    }
    g_calCurve.custom = false;
    g_calCurve.lnaCustom = false;
    g_calCurve.mixCustom = false;
    g_calCurve.source = QStringLiteral("built-in reference table");
    g_calCurve.meta = QJsonObject();
    g_calCurve.stageMeta = QJsonObject();
}

QJsonArray floatArray(const QVector<float> &v)
{
    QJsonArray a;
    for (float x : v) a.append((double) x);
    return a;
}

bool loadCurveUnlocked(QString *error)
{
    resetCurveUnlocked();
    const QString path = calibrationPathUnlocked();
    QFile f(path);
    if (!f.exists()) {
        return false;
    }
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("cannot open %1: %2").arg(path, f.errorString());
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error) *error = QStringLiteral("invalid JSON in %1: %2").arg(path, parseError.errorString());
        return false;
    }
    const QJsonObject root = doc.object();
    const QJsonArray pts = root.value(QStringLiteral("points")).toArray();
    if (pts.size() >= 2 && pts.size() <= 128) {
        QVector<int> words;
        QVector<float> gains;
        bool ok = true;
        for (const QJsonValue &v : pts) {
            const QJsonObject o = v.toObject();
            const double w = o.value(QStringLiteral("word")).toDouble(NAN);
            const double g = o.value(QStringLiteral("gainDb")).toDouble(NAN);
            if (!std::isfinite(w) || !std::isfinite(g)) {
                ok = false;
                break;
            }
            const int wi = qBound(kR82xxIfAgcRawMin, (int) std::lround(w), kR82xxIfAgcRawMax);
            if (!words.isEmpty() && wi <= words.last()) {
                ok = false;
                break;
            }
            words.append(wi);
            gains.append((float) g);
        }
        if (ok) {
            for (int i = 1; i < gains.size(); i++) {
                if (gains[i] < gains[i - 1]) gains[i] = gains[i - 1];
            }
            g_calCurve.words = words;
            g_calCurve.gains = gains;
            g_calCurve.custom = true;
        }
    }
    const QJsonObject meta = root.value(QStringLiteral("meta")).toObject();
    if (!meta.isEmpty()) g_calCurve.meta = meta;
    const QJsonObject stageMeta = root.value(QStringLiteral("stageMeta")).toObject();
    if (!stageMeta.isEmpty()) g_calCurve.stageMeta = stageMeta;
    auto readStage = [&](const QString &key, QVector<float> &dst, bool &custom) {
        const QJsonArray a = root.value(key).toArray();
        if (a.size() != 16) return;
        QVector<float> vals;
        for (const QJsonValue &v : a) {
            const double d = v.toDouble(NAN);
            if (!std::isfinite(d)) return;
            vals.append((float) d);
        }
        // Preserve the relative stage table anchored at index 0 = 0 dB.
        const float base = vals[0];
        for (int i = 0; i < vals.size(); i++) vals[i] -= base;
        dst = vals;
        custom = true;
    };
    readStage(QStringLiteral("lnaGainDb"), g_calCurve.lnaGains, g_calCurve.lnaCustom);
    readStage(QStringLiteral("mixGainDb"), g_calCurve.mixGains, g_calCurve.mixCustom);
    if (g_calCurve.custom || g_calCurve.lnaCustom || g_calCurve.mixCustom) {
        g_calCurve.source = path;
    } else {
        return false;
    }
    return true;
}

bool writeCurveFileUnlocked(QString *savedPath, QString *error)
{
    const QString path = calibrationPathUnlocked();
    QJsonArray pts;
    for (int i = 0; i < g_calCurve.words.size(); i++) {
        QJsonObject o;
        o.insert(QStringLiteral("word"), g_calCurve.words[i]);
        o.insert(QStringLiteral("gainDb"), (double) g_calCurve.gains[i]);
        pts.append(o);
    }
    QJsonObject root;
    root.insert(QStringLiteral("schema"), 2);
    root.insert(QStringLiteral("note"), QStringLiteral("Per-device R820T calibration: VGA gain vs RTL2832U IF_AGC_MAN signed 14-bit word, plus LNA/MIX relative stage gains in dB (index 0 = 0 dB). Measured by the plugin calibration sweep."));
    root.insert(QStringLiteral("meta"), g_calCurve.meta);
    root.insert(QStringLiteral("stageMeta"), g_calCurve.stageMeta);
    root.insert(QStringLiteral("points"), pts);
    root.insert(QStringLiteral("lnaGainDb"), floatArray(g_calCurve.lnaGains));
    root.insert(QStringLiteral("mixGainDb"), floatArray(g_calCurve.mixGains));
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error) *error = QStringLiteral("cannot write %1: %2").arg(path, f.errorString());
        return false;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!f.commit()) {
        if (error) *error = QStringLiteral("cannot commit %1: %2").arg(path, f.errorString());
        return false;
    }
    g_calCurve.source = path;
    g_calLoaded = true;
    if (savedPath) *savedPath = path;
    return true;
}

void ensureLoadedUnlocked()
{
    if (g_calLoaded) return;
    g_calLoaded = true;
    loadCurveUnlocked(nullptr);
}

float wordToGainUnlocked(float word)
{
    const QVector<int> &w = g_calCurve.words;
    const QVector<float> &g = g_calCurve.gains;
    const int n = w.size();
    if (n < 2) return 0.0f;
    if (word <= (float) w[0]) return g[0];
    if (word >= (float) w[n - 1]) return g[n - 1];
    int i = 0;
    while (i < n - 2 && word > (float) w[i + 1]) i++;
    const float x0 = (float) w[i];
    const float x1 = (float) w[i + 1];
    const float h = x1 - x0;
    const float t = (word - x0) / h;
    const float y0 = g[i];
    const float y1 = g[i + 1];
    const float mPrev = (i > 0)
        ? (y1 - g[i - 1]) / (x1 - (float) w[i - 1])
        : (y1 - y0) / h;
    const float mNext = (i < n - 2)
        ? (g[i + 2] - y0) / ((float) w[i + 2] - x0)
        : (y1 - y0) / h;
    const float t2 = t * t;
    const float t3 = t2 * t;
    const float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
    const float h10 = t3 - 2.0f * t2 + t;
    const float h01 = -2.0f * t3 + 3.0f * t2;
    const float h11 = t3 - t2;
    float gain = h00 * y0 + h10 * (mPrev * h) + h01 * y1 + h11 * (mNext * h);
    return clampf(gain, y0, y1);
}

} // namespace

float r82xxIfAgcRawToGainDb(int raw)
{
    raw = r82xxClampIfAgcRaw(raw);
    QMutexLocker locker(&g_calMutex);
    ensureLoadedUnlocked();
    return wordToGainUnlocked((float) raw);
}

int r82xxGainDbToIfAgcRaw(float gainDb)
{
    QMutexLocker locker(&g_calMutex);
    ensureLoadedUnlocked();
    const QVector<float> &g = g_calCurve.gains;
    const QVector<int> &w = g_calCurve.words;
    const int n = w.size();
    if (!std::isfinite(gainDb) || gainDb <= g[0]) return kR82xxIfAgcRawMin;
    if (gainDb >= g[n - 1]) return kR82xxIfAgcRawMax;
    float lo = (float) w[0];
    float hi = (float) w[n - 1];
    for (int it = 0; it < 24; it++) {
        const float mid = 0.5f * (lo + hi);
        if (wordToGainUnlocked(mid) < gainDb) lo = mid;
        else hi = mid;
    }
    return r82xxClampIfAgcRaw((int) std::lround(0.5f * (lo + hi)));
}

float rtlsdrLnaGainDb(int index)
{
    QMutexLocker locker(&g_calMutex);
    ensureLoadedUnlocked();
    index = qBound(0, index, 15);
    return g_calCurve.lnaGains.value(index, kRtlSdrLnaGainDb[index]);
}

float rtlsdrMixGainDb(int index)
{
    QMutexLocker locker(&g_calMutex);
    ensureLoadedUnlocked();
    index = qBound(0, index, 15);
    return g_calCurve.mixGains.value(index, kRtlSdrMixGainDb[index]);
}

bool rtlsdrCalibrationLoad(QString *error)
{
    QMutexLocker locker(&g_calMutex);
    g_calLoaded = true;
    return loadCurveUnlocked(error);
}

void rtlsdrCalibrationReset()
{
    QMutexLocker locker(&g_calMutex);
    g_calLoaded = true;
    resetCurveUnlocked();
}

bool rtlsdrCalibrationSave(const QVector<int> &words,
                           const QVector<float> &gainsDb,
                           const QJsonObject &meta,
                           QString *savedPath,
                           QString *error)
{
    if (words.size() < 2 || words.size() != gainsDb.size() || words.size() > 128) {
        if (error) *error = QStringLiteral("invalid calibration table size");
        return false;
    }
    for (int i = 1; i < words.size(); i++) {
        if (words[i] <= words[i - 1]) {
            if (error) *error = QStringLiteral("calibration words must be strictly increasing");
            return false;
        }
        if (!std::isfinite(gainsDb[i]) || gainsDb[i] < gainsDb[i - 1]) {
            if (error) *error = QStringLiteral("calibration gains must be finite and non-decreasing");
            return false;
        }
    }
    if (!std::isfinite(gainsDb[0])) {
        if (error) *error = QStringLiteral("calibration gains must be finite");
        return false;
    }
    QMutexLocker locker(&g_calMutex);
    ensureLoadedUnlocked();
    const CalCurve old = g_calCurve;
    g_calCurve.words = words;
    g_calCurve.gains = gainsDb;
    g_calCurve.meta = meta;
    g_calCurve.custom = true;
    if (!writeCurveFileUnlocked(savedPath, error)) {
        g_calCurve = old;
        return false;
    }
    return true;
}

bool rtlsdrCalibrationSaveStages(const QVector<float> &lnaDb,
                                 const QVector<float> &mixDb,
                                 const QJsonObject &meta,
                                 QString *savedPath,
                                 QString *error)
{
    if (lnaDb.size() != 16 || mixDb.size() != 16) {
        if (error) *error = QStringLiteral("stage calibration requires 16 LNA and 16 MIX entries");
        return false;
    }
    for (float x : lnaDb) {
        if (!std::isfinite(x)) {
            if (error) *error = QStringLiteral("non-finite LNA calibration value");
            return false;
        }
    }
    for (float x : mixDb) {
        if (!std::isfinite(x)) {
            if (error) *error = QStringLiteral("non-finite MIX calibration value");
            return false;
        }
    }
    QMutexLocker locker(&g_calMutex);
    ensureLoadedUnlocked();
    const CalCurve old = g_calCurve;
    g_calCurve.lnaGains = lnaDb;
    g_calCurve.mixGains = mixDb;
    g_calCurve.lnaCustom = true;
    g_calCurve.mixCustom = true;
    // Normalise the reference index 0 to 0 dB.
    const float lna0 = g_calCurve.lnaGains[0];
    const float mix0 = g_calCurve.mixGains[0];
    for (int i = 0; i < 16; i++) {
        g_calCurve.lnaGains[i] -= lna0;
        g_calCurve.mixGains[i] -= mix0;
    }
    g_calCurve.stageMeta = meta;
    if (!writeCurveFileUnlocked(savedPath, error)) {
        g_calCurve = old;
        return false;
    }
    return true;
}

bool rtlsdrCalibrationIsCustom()
{
    QMutexLocker locker(&g_calMutex);
    ensureLoadedUnlocked();
    return g_calCurve.custom || g_calCurve.lnaCustom || g_calCurve.mixCustom;
}

QString rtlsdrCalibrationPath()
{
    return calibrationPathUnlocked();
}

QString rtlsdrCalibrationInfo()
{
    QMutexLocker locker(&g_calMutex);
    ensureLoadedUnlocked();
    if (g_calCurve.custom || g_calCurve.lnaCustom || g_calCurve.mixCustom) {
        return QStringLiteral("custom: VGA %1 pts%2; LNA/MIX %3 (%4)")
            .arg(g_calCurve.words.size(), 0)
            .arg(g_calCurve.custom ? QStringLiteral("") : QStringLiteral(" (built-in)"))
            .arg((g_calCurve.lnaCustom && g_calCurve.mixCustom) ? QStringLiteral("custom") : QStringLiteral("built-in"))
            .arg(g_calCurve.source);
    }
    return QStringLiteral("built-in reference table (33-point VGA + nominal LNA/MIX tables)");
}
