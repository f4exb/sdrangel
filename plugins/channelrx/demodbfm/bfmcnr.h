///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Vasyl Samoilov                                             //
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

#ifndef INCLUDE_BFMCNR_H
#define INCLUDE_BFMCNR_H

#include "dsp/dsptypes.h"

/**
 * Broadcast FM carrier-to-noise ratio (in 200 kHz) from the f^2 noise density of the
 * multiplex in two empty bands: 63.5 kHz +-0.8 kHz and 100 kHz +-2 kHz. The lower
 * density is used. Bands only inside the flat part of the RF filter.
 */
class BFMCNR
{
public:
    BFMCNR();
    /** fs: channel rate; flat: edge of the flat part of the RF filter (Hz) */
    void configure(double fs, double flat);
    /** x: the multiplex, 1.0 = 75 kHz deviation */
    void process(Real x)
    {
        for (int b = 0; b < m_nbBands; b++)
        {
            Band& band = m_bands[b];
            double t = band.phRe * band.rotRe - band.phIm * band.rotIm;
            band.phIm = band.phRe * band.rotIm + band.phIm * band.rotRe;
            band.phRe = t;
            double yr = x * band.phRe;
            double yi = -x * band.phIm;

            for (int k = 0; k < m_nbPoles; k++)
            {
                band.lpRe[k] += band.lpA * (yr - band.lpRe[k]);
                band.lpIm[k] += band.lpA * (yi - band.lpIm[k]);
                yr = band.lpRe[k];
                yi = band.lpIm[k];
            }

            band.pow += m_powA * (yr * yr + yi * yi - band.pow);
        }

        if ((m_fastCount > 0) && (--m_fastCount == 0)) {
            m_powA = m_powASlow; // fast settling over: the normal average
        }

        if (++m_count >= m_updatePeriod) {
            update();
        }
    }
    /** a new signal (retune): the noise measured again, with a short average for `fast` s */
    void reset(double fast);
    bool valid() const { return m_valid; }
    double getCNRdB() const { return m_cnrdB; }
    bool enabled() const { return m_nbBands > 0; }

private:
    static const int m_maxBands = 2;
    static const int m_nbPoles = 4;
    static const double m_k; //!< calibration: density / f^2 to CNR in 200 kHz

    struct Band
    {
        double rotRe, rotIm; //!< phasor step
        double phRe, phIm;   //!< phasor
        double lpRe[m_nbPoles], lpIm[m_nbPoles];
        double lpA;
        double pow;
        double norm;         //!< power to density / f^2
    };

    Band m_bands[m_maxBands];
    int m_nbBands;
    double m_powA;
    double m_powASlow;
    double m_fs;
    int m_fastCount;
    int m_count;
    int m_updatePeriod;
    bool m_valid;
    double m_cnrdB;

    void update();
};

#endif // INCLUDE_BFMCNR_H
