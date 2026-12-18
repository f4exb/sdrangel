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

// A measured LNA or MIX table has a known physical scale (the R820T LNA spans roughly 30-35 dB
// and the mixer roughly 15-18 dB). A compressed table means the sweep was not measured in the
// linear VGA range and must not replace the active calibration.
QString stageTableError(const QVector<float> &vals, float minSpanDb, float maxSpanDb, const char *name)
{
    if (vals.size() != 16) {
        return QStringLiteral("%1 stage table must have 16 entries").arg(QString::fromLatin1(name));
    }
    float lo = vals[0];
    float hi = vals[0];
    for (int i = 0; i < vals.size(); i++) {
        if (!std::isfinite(vals[i])) {
            return QStringLiteral("non-finite %1 calibration value").arg(QString::fromLatin1(name));
        }
        lo = qMin(lo, vals[i]);
        hi = qMax(hi, vals[i]);
        if (vals[i] < -1.0f) {
            return QStringLiteral("%1 table has an impossible negative gain (%2 dB)")
                .arg(QString::fromLatin1(name)).arg((double) vals[i], 0, 'f', 2);
        }
        if (i > 0 && vals[i] < vals[i - 1] - 1.0f) {
            return QStringLiteral("%1 table drops by more than 1 dB at index %2")
                .arg(QString::fromLatin1(name)).arg(i);
        }
    }
    const float span = hi - lo;
    if (span < minSpanDb || span > maxSpanDb) {
        return QStringLiteral("implausible %1 span %2 dB (expected %3..%4 dB)")
            .arg(QString::fromLatin1(name))
            .arg((double) span, 0, 'f', 2)
            .arg((double) minSpanDb, 0, 'f', 0)
            .arg((double) maxSpanDb, 0, 'f', 0);
    }
    return QString();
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
            const float span = gains.last() - gains.first();
            if (span < 35.0f || span > 65.0f) {
                ok = false; // implausible VGA span (a real unit measures 45..55 dB)
            }
        }
        if (ok) {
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
        const QString err = (key == QStringLiteral("lnaGainDb"))
            ? stageTableError(vals, 20.0f, 60.0f, "LNA")
            : stageTableError(vals, 8.0f, 30.0f, "MIX");
        if (!err.isEmpty()) {
            qWarning("rtlsdrCalibrationLoad: ignoring %s from %s: %s",
                     key.toUtf8().constData(), path.toUtf8().constData(), err.toUtf8().constData());
            return;
        }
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

// PCHIP (Fritsch-Carlson) monotone cubic Hermite interpolation. Unlike a plain cubic
// Hermite spline with central-difference tangents, this is guaranteed non-decreasing for
// non-decreasing data and preserves flat plateaus, so the inverse used by SAGC cannot jump
// between overshoot branches.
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

    auto slopeAt = [&](int idx) -> float {
        if (n == 2) return (g[1] - g[0]) / (float) (w[1] - w[0]);
        if (idx <= 0) {
            const float h0 = (float) (w[1] - w[0]);
            const float h1 = (float) (w[2] - w[1]);
            const float d0 = (g[1] - g[0]) / h0;
            const float d1 = (g[2] - g[1]) / h1;
            float m = ((2.0f * h0 + h1) * d0 - h0 * d1) / (h0 + h1);
            if (m * d0 <= 0.0f) m = 0.0f;
            else if (d0 * d1 <= 0.0f && std::fabs(m) > 3.0f * std::fabs(d0)) m = 3.0f * d0;
            return m;
        }
        if (idx >= n - 1) {
            const float h0 = (float) (w[n - 1] - w[n - 2]);
            const float h1 = (float) (w[n - 2] - w[n - 3]);
            const float d0 = (g[n - 1] - g[n - 2]) / h0;
            const float d1 = (g[n - 2] - g[n - 3]) / h1;
            float m = ((2.0f * h0 + h1) * d0 - h0 * d1) / (h0 + h1);
            if (m * d0 <= 0.0f) m = 0.0f;
            else if (d0 * d1 <= 0.0f && std::fabs(m) > 3.0f * std::fabs(d0)) m = 3.0f * d0;
            return m;
        }
        const float hPrev = (float) (w[idx] - w[idx - 1]);
        const float hNext = (float) (w[idx + 1] - w[idx]);
        const float dPrev = (g[idx] - g[idx - 1]) / hPrev;
        const float dNext = (g[idx + 1] - g[idx]) / hNext;
        if (dPrev * dNext <= 0.0f) return 0.0f;
        const float w1 = 2.0f * hNext + hPrev;
        const float w2 = hNext + 2.0f * hPrev;
        return (w1 + w2) / (w1 / dPrev + w2 / dNext);
    };

    const float m0 = slopeAt(i);
    const float m1 = slopeAt(i + 1);
    const float t2 = t * t;
    const float t3 = t2 * t;
    const float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
    const float h10 = t3 - 2.0f * t2 + t;
    const float h01 = -2.0f * t3 + 3.0f * t2;
    const float h11 = t3 - t2;
    float gain = h00 * y0 + h10 * (m0 * h) + h01 * y1 + h11 * (m1 * h);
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
    const float gainSpan = gainsDb.last() - gainsDb.first();
    if (gainSpan < 35.0f || gainSpan > 65.0f) {
        if (error) {
            *error = QStringLiteral("implausible measured VGA span %1 dB (expected 35..65 dB)")
                .arg((double) gainSpan, 0, 'f', 2);
        }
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
    // Normalise the reference index 0 to 0 dB before checking the relative tables.
    QVector<float> lnaRel = lnaDb;
    QVector<float> mixRel = mixDb;
    const float lna0 = lnaRel[0];
    const float mix0 = mixRel[0];
    for (int i = 0; i < 16; i++) {
        lnaRel[i] -= lna0;
        mixRel[i] -= mix0;
    }
    const QString lnaErr = stageTableError(lnaRel, 20.0f, 60.0f, "LNA");
    if (!lnaErr.isEmpty()) {
        if (error) *error = lnaErr;
        return false;
    }
    const QString mixErr = stageTableError(mixRel, 8.0f, 30.0f, "MIX");
    if (!mixErr.isEmpty()) {
        if (error) *error = mixErr;
        return false;
    }
    QMutexLocker locker(&g_calMutex);
    ensureLoadedUnlocked();
    const CalCurve old = g_calCurve;
    g_calCurve.lnaGains = lnaRel;
    g_calCurve.mixGains = mixRel;
    g_calCurve.lnaCustom = true;
    g_calCurve.mixCustom = true;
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
