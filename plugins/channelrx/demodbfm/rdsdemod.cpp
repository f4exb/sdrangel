///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2015-2019 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
// Copyright (C) 2018 Jason Gerecke <killertofu@gmail.com>                       //
// Copyright (C) 2020 Kacper Michajłow <kasper93@gmail.com>                      //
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

#include "../../channelrx/demodbfm/rdsdemod.h"

#include <QDebug>
#include <algorithm>
#include <cmath>
#include <stdio.h>
#include <stdlib.h>

const Real RDSDemod::m_pllBeta = 50;
const Real RDSDemod::m_fsc = 1187.5;

RDSDemod::RDSDemod()
	// : m_udpDebug(this, 1472, 9995) // UDP debug
{
	m_srate = 250000 / 8;
	m_decimator.setLog2Decim(3);
	m_lowpass.create(173, m_srate, 2900.0);

	m_parms.subcarr_phi = 0;
	memset(m_parms.subcarr_bb, 0, sizeof(m_parms.subcarr_bb));
	m_parms.clock_offset = 0;
	m_parms.clock_phi = 0;
	m_parms.prev_clock_phi = 0;
	m_parms.lo_clock = 0;
	m_parms.prev_lo_clock = 0;
	m_parms.prev_bb = 0;
	m_parms.d_cphi = 0;
	m_parms.acc = 0;
	m_parms.numsamples = 0;
	m_parms.prev_acc = 0;
	m_parms.counter = 0;
	m_parms.reading_frame = 0;
	memset(m_parms.tot_errs, 0, sizeof(m_parms.tot_errs));
	m_parms.dbit = 0;
	m_prev = 0.0f;
	m_soft = 0.0f;
	m_frameSkip = false;
	m_ncoPhase = 0.0;
	m_ncoFreq = 0.0;
	m_power = 0.0;
	m_errLp = 0.0;
    memset(m_xw, 0, 2*sizeof(Real));
    memset(m_yw, 0, 2*sizeof(Real));
    m_report.acc = 0.0f;
    m_report.fclk = 0.0f;
    m_report.qua = 0.0f;
}

RDSDemod::~RDSDemod()
{
	//delete m_socket;
}

void RDSDemod::setSampleRate(int srate) /// FIXME: fix rate for now
{
    (void) srate;
}

bool RDSDemod::process(const Complex& rdsSample, bool& bit)
{
	bool ret = false;

	//m_udpDebug.write(m_parms.lo_clock * m_parms.subcarr_bb[0]); // UDP debug

	Complex decimated;

	if (!m_decimator.decimate(rdsSample, decimated)) {
		return false;
	}

	Complex filtered = m_lowpass.filter(decimated);

	// Subcarrier phase and frequency: Costas loop, error I x Q over the power (50 Hz),
	// low-passed (100 Hz), loop gain 250 /s, within 50 Hz of 3 x pilot (stations send
	// their RDS off the pilot)
	Real c = std::cos(m_ncoPhase);
	Real s = std::sin(m_ncoPhase);
	Real i = filtered.real() * c + filtered.imag() * s;
	Real q = filtered.imag() * c - filtered.real() * s;
	const double powerA = 1.0 - std::exp(-2.0 * M_PI * 50.0 / m_srate);
	const double errA = 1.0 - std::exp(-2.0 * M_PI * 100.0 / m_srate);
	const double beta = 250.0 / m_srate;
	m_power += powerA * (i * i + q * q - m_power);
	double err = (m_power > 1e-20) ? (i * q) / m_power : 0.0;
	m_errLp += errA * (err - m_errLp);
	m_ncoPhase += 2.0 * M_PI * m_ncoFreq / m_srate + beta * m_errLp;
	m_ncoFreq = std::clamp(m_ncoFreq + 0.5 * beta * m_errLp, -50.0, 50.0);
	m_ncoPhase = std::fmod(m_ncoPhase, 2.0 * M_PI);

	Real demod = i;

	m_parms.subcarr_bb[0] = demod;

	// 1187.5 Hz clock

	/*
	if (m_parms.subcarr_phi > 1e9) // ~ every 37 hours =>  not really useful
	{
		qDebug("RDSDemod::process: reset 1187.5 Hz clock");
		m_parms.subcarr_phi = 0;
		m_parms.clock_offset = 0;
	}*/

    // bit clock: the subcarrier / 48 (EN 50067 1.5), the subcarrier as tracked
    m_parms.subcarr_phi += (2 * M_PI * (m_fsc + m_ncoFreq / 48.0)) / (Real) m_srate;
	m_parms.clock_phi = m_parms.subcarr_phi + m_parms.clock_offset;

	// Clock phase recovery

	if (sign(m_parms.prev_bb) != sign(m_parms.subcarr_bb[0]))
	{
		m_parms.d_cphi = std::fmod(m_parms.clock_phi, M_PI);

		if (m_parms.d_cphi >= M_PI_2)
		{
			m_parms.d_cphi -= M_PI;
		}

		m_parms.clock_offset -= 0.005 * m_parms.d_cphi;
	}

	m_parms.clock_phi = std::fmod(m_parms.clock_phi, 2 * M_PI);
	m_parms.lo_clock = (m_parms.clock_phi < M_PI ? 1 : -1);

	/* biphase symbol integrate & dump */
	m_parms.acc += m_parms.subcarr_bb[0] * m_parms.lo_clock;

	if (sign(m_parms.lo_clock) != sign(m_parms.prev_lo_clock))
	{
		ret = biphase(m_parms.acc, bit, m_parms.clock_phi - m_parms.prev_clock_phi);
		m_parms.acc = 0;
	}

	m_parms.prev_lo_clock = m_parms.lo_clock;

	m_parms.numsamples++;
	m_parms.prev_bb = m_parms.subcarr_bb[0];
	m_parms.prev_clock_phi = m_parms.clock_phi;
	m_prev = demod;

	return ret;
}

bool RDSDemod::biphase(Real acc, bool& bit, Real d_cphi)
{
	bool ret = false;

	if (sign(acc) != sign(m_parms.prev_acc)) // two successive of different sign: error detected
	{
		m_parms.tot_errs[m_parms.counter % 2]++;
	}

	if ((m_parms.counter % 2 == m_parms.reading_frame) && m_frameSkip)
	{
		m_frameSkip = false; // the pair after a change to frame 1: its first half gave the last bit
	}
	else if (m_parms.counter % 2 == m_parms.reading_frame) // two successive of the same sing: OK
	{
		// new bit found
		int b = sign(m_parms.acc + m_parms.prev_acc);
		m_soft = std::fabs(m_parms.acc + m_parms.prev_acc);
		bit = b ^ m_parms.dbit;
		m_parms.dbit = b;
		ret = true;
	}

	if (m_parms.counter == 0)
	{
		if (m_parms.tot_errs[1 - m_parms.reading_frame] < m_parms.tot_errs[m_parms.reading_frame])
		{
			m_parms.reading_frame = 1 - m_parms.reading_frame;
			// to frame 1: the next pair starts on the dump of the bit just given (no bit twice)
			m_frameSkip = (m_parms.reading_frame == 1);
		}

		m_report.qua = (1.0 * abs(m_parms.tot_errs[0] - m_parms.tot_errs[1]) / (m_parms.tot_errs[0] + m_parms.tot_errs[1])) * 100;
		m_report.acc = acc;
		m_report.fclk = (d_cphi / (2 * M_PI)) * m_srate;

		/*
		qDebug("RDSDemod::biphase: frame: %d  acc: %+6.3f errs: %3d %3d  qual: %3.0f%%  clk: %7.2f",
				m_parms.reading_frame,
				acc,
				m_parms.tot_errs[0],
				m_parms.tot_errs[1],
				m_report.qua,
				m_report.fclk);*/

		m_parms.tot_errs[0] = 0;
		m_parms.tot_errs[1] = 0;
	}

	m_parms.prev_acc = acc; // memorize (z^-1)
	m_parms.counter = (m_parms.counter + 1) % 800;

	return ret;
}

Real RDSDemod::filter_lp_pll(Real input)
{
	  m_xw[0] = m_xw[1];
	  m_xw[1] = input / 3.716236217e+01;
	  m_yw[0] = m_yw[1];
	  m_yw[1] =   (m_xw[0] + m_xw[1])
	    + (  0.9461821078 * m_yw[0]);
	  return m_yw[1];
}

int RDSDemod::sign(Real a)
{
	return (a >= 0 ? 1 : 0);
}
