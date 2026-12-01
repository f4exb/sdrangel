///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2015-2016, 2018-2019 Edouard Griffiths, F4EXB <f4exb06@gmail.com> //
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


#ifndef PLUGINS_CHANNEL_BFM_RDSDEMOD_H_
#define PLUGINS_CHANNEL_BFM_RDSDEMOD_H_

#include <QObject>
//#include "util/udpsink.h" // UDP debug

#include "dsp/dsptypes.h"
#include "dsp/decimatorc.h"
#include "dsp/firfilter.h"

class RDSDemod : public QObject
{
    Q_OBJECT
public:
	RDSDemod();
	~RDSDemod();

	void setSampleRate(int srate);
	//! rdsSample: multiplex mixed down from 57 kHz (I, Q), 250 kHz
	bool process(const Complex& rdsSample, bool &bit);
	//! strength of the last bit (its symbol's integrated amplitude)
	Real getSoft() const { return m_soft; }

	struct{
		Real acc;
		Real qua;
		Real fclk;
	} m_report;

protected:
	bool biphase(Real acc, bool &bit, Real d_cphi);
	Real filter_lp_pll(Real input);
	int sign(Real a);

private:
	struct
	{
		double subcarr_phi;
		Real subcarr_bb[2];
		double clock_offset;
		double clock_phi;
		double prev_clock_phi;
		Real lo_clock;
		Real prev_lo_clock;
		Real prev_bb;
		double d_cphi;
		Real acc;
		int numsamples;
		Real prev_acc;
		int counter;
		int reading_frame;
		int tot_errs[2];
		int dbit;
	} m_parms;

	// 250 kHz to 31.25 kHz, then flat to 2.4 kHz (the RDS band), down from 3.4 kHz
	DecimatorC m_decimator;
	Lowpass<Complex> m_lowpass;
	Real m_xw[1+1];
	Real m_yw[1+1];
	Real m_prev;
	// subcarrier phase and frequency recovery (Costas loop): the subcarrier may be off 3 x pilot
	double m_ncoPhase;
	double m_ncoFreq;  //!< Hz off 3 x pilot
	double m_power;    //!< power, normalizes the loop error
	double m_errLp;    //!< loop error low-passed

	int m_srate; //!< after the decimation
	Real m_soft;
	bool m_frameSkip;

	static const Real m_pllBeta;
	static const Real m_fsc;
};

#endif /* PLUGINS_CHANNEL_BFM_RDSDEMOD_H_ */
