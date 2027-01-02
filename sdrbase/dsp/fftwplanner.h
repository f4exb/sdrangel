///////////////////////////////////////////////////////////////////////////////////
// written by Christian Daniel                                                   //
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

#ifndef INCLUDE_FFTWPLANNER_H
#define INCLUDE_FFTWPLANNER_H

#include <fftw3.h>

#include <QMutex>

#include "export.h"

/**
 * The FFTW planner is shared by the whole process and is not thread safe. All plans have to be
 * created and destroyed here, as this is the only lock. Executing a plan needs no lock.
 */
class SDRBASE_API FFTWPlanner
{
public:
    static fftwf_plan dft1d(int n, fftwf_complex *in, fftwf_complex *out, int sign, unsigned flags);
    static fftwf_plan dftR2C1d(int n, float *in, fftwf_complex *out, unsigned flags);
    static fftwf_plan dftC2R1d(int n, fftwf_complex *in, float *out, unsigned flags);
    static void destroyPlan(fftwf_plan plan);
    static void setTimeLimit(double seconds);
    static bool importWisdom(const char *fileName);

private:
    static QMutex m_mutex;
};

#endif // INCLUDE_FFTWPLANNER_H
