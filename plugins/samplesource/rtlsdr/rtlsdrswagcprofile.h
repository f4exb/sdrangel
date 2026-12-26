#ifndef RTLSDRSWAGCPROFILE_H
#define RTLSDRSWAGCPROFILE_H

#include <QString>
#include <QStringList>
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
    enum Mode
    {
        MODE_RMS = 0,        //!< RMS target loop (like the built-in FM/NFM/AM/SSB profiles)
        MODE_CLIP_GUARD = 1  //!< peak/clip guard loop (like the built-in ADS-B profile)
    };

    int mode = MODE_RMS;

    // RMS target loop
    double rmsTauMs = 100.0;
    double attackTauMs = 400.0;
    double releaseTauMs = 600.0;
    double deadbandDb = 0.05;
    double maxStepDb = 0.8;
    double clipBackoffDb = 0.7;
    double clipThresholdPct = 0.1;

    // Peak / clip guard loop
    double peakGuardDb = -1.0;
    double targetPeakDb = -6.5;
    double peakDecayPerStepDb = 0.004;
    double maxRiseStepDb = 20.0 / 750.0;
    double riseGain = 0.2;
    int holdoffSteps = 8;

    static RtlSdrSwAgcCustomProfile defaults()
    {
        return RtlSdrSwAgcCustomProfile();
    }

    void clamp()
    {
        mode = (mode == MODE_CLIP_GUARD) ? MODE_CLIP_GUARD : MODE_RMS;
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
                if (ok) p.mode = (v == MODE_CLIP_GUARD) ? MODE_CLIP_GUARD : MODE_RMS;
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

static inline bool rtlSdrSwAgcCustomIsClipGuard(const QString &text)
{
    return RtlSdrSwAgcCustomProfile::parse(text).mode == RtlSdrSwAgcCustomProfile::MODE_CLIP_GUARD;
}

#endif // RTLSDRSWAGCPROFILE_H
