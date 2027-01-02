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

#include <QMutexLocker>

#include "dsp/fftwplanner.h"

QMutex FFTWPlanner::m_mutex;

fftwf_plan FFTWPlanner::dft1d(int n, fftwf_complex *in, fftwf_complex *out, int sign, unsigned flags)
{
    QMutexLocker locker(&m_mutex);
    return fftwf_plan_dft_1d(n, in, out, sign, flags);
}

fftwf_plan FFTWPlanner::dftR2C1d(int n, float *in, fftwf_complex *out, unsigned flags)
{
    QMutexLocker locker(&m_mutex);
    return fftwf_plan_dft_r2c_1d(n, in, out, flags);
}

fftwf_plan FFTWPlanner::dftC2R1d(int n, fftwf_complex *in, float *out, unsigned flags)
{
    QMutexLocker locker(&m_mutex);
    return fftwf_plan_dft_c2r_1d(n, in, out, flags);
}

void FFTWPlanner::destroyPlan(fftwf_plan plan)
{
    QMutexLocker locker(&m_mutex);
    fftwf_destroy_plan(plan);
}

void FFTWPlanner::setTimeLimit(double seconds)
{
    QMutexLocker locker(&m_mutex);
    fftwf_set_timelimit(seconds);
}

bool FFTWPlanner::importWisdom(const char *fileName)
{
    QMutexLocker locker(&m_mutex);
    return fftwf_import_wisdom_from_filename(fileName) != 0;
}
