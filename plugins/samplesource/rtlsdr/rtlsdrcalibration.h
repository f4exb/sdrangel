#ifndef INCLUDE_RTLSDRCALIBRATION_H
#define INCLUDE_RTLSDRCALIBRATION_H

#include <QVector>
#include <QString>
class QJsonObject;

// Runtime per-device VGA calibration curve. The hardcoded table in rtlsdrvgain.h is the
// fallback; a user-run calibration can replace it for the current session and is stored in the
// user's SDRangel config directory so it is loaded on the next start.
bool rtlsdrCalibrationLoad(QString *error = nullptr);
void rtlsdrCalibrationReset();
bool rtlsdrCalibrationSave(const QVector<int> &words,
                           const QVector<float> &gainsDb,
                           const QJsonObject &meta,
                           QString *savedPath = nullptr,
                           QString *error = nullptr);
bool rtlsdrCalibrationSaveStages(const QVector<float> &lnaDb,
                                 const QVector<float> &mixDb,
                                 const QJsonObject &meta,
                                 QString *savedPath = nullptr,
                                 QString *error = nullptr);
bool rtlsdrCalibrationIsCustom();
float rtlsdrLnaGainDb(int index);
float rtlsdrMixGainDb(int index);
QString rtlsdrCalibrationPath();
QString rtlsdrCalibrationInfo();

#endif // INCLUDE_RTLSDRCALIBRATION_H
