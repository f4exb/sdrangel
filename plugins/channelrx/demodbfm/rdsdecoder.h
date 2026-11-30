///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2015-2016, 2019 Edouard Griffiths, F4EXB <f4exb06@gmail.com>    //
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

#ifndef PLUGINS_CHANNEL_BFM_RDSDECODER_H_
#define PLUGINS_CHANNEL_BFM_RDSDECODER_H_

class RDSDecoder
{
public:
	RDSDecoder();
	~RDSDecoder();

	//! soft: the bit's strength from the demodulator, negative without (burst table correction then).
	//! True at every group slot while synced (one per 104 bits), complete or not: see getGroupMask()
	bool frameSync(bool bit, float soft = -1.0f);
	unsigned int *getGroup() { return m_group; }
	//! blocks of the group received (bit 0 A .. bit 3 D), 0xF complete
	unsigned int getGroupMask() const { return m_groupMask; }
	//! block b (0 A .. 3 D) of the group: BlockLost, BlockExact or the bits corrected (1, 2)
	int getBlockStatus(int b) const { return m_groupStatus[b & 3]; }
	static const int BlockLost = -1;  //!< not received, or not correctable
	static const int BlockExact = 0;  //!< received without error
	bool synced() const { return m_sync == SYNC; }
	unsigned int getSlips() const { return m_slips; }
	//! blocks corrected / bad in the last m_windowSize blocks
	int getCorrectedBlocks() const { return m_windowCorrected; }
	int getBadBlocks() const { return m_windowBad; }
	//! bit error rate: corrected bits over the bits of the good blocks (bad blocks not counted)
	float getBER() const
	{
		int goodBits = (m_windowSize - m_windowBad) * 26;
		return goodBits > 0 ? (float) m_windowCorrectedBits / goodBits : 0.0f;
	}

	float          m_qua;

protected:
	unsigned int calc_syndrome(unsigned long message, unsigned char mlen);
	void enter_sync(unsigned int sync_block_number);
	void enter_no_sync();
	bool correctBlock(unsigned int& dataword, unsigned int checkword, unsigned int offsetIndex);
	bool isOffset(unsigned long reg, unsigned int blockNumber);
	bool isPI(unsigned long reg);
	bool softCorrect(unsigned long reg, unsigned int offsetIndex, unsigned int& dataword, bool& flipLast);

private:
	static const int m_maxBurst = 2;   //!< max corrected burst length (bits)
	unsigned int   m_burstTable[1024]; //!< error syndrome -> error pattern (0: none)
	int            m_blockCorrected;   //!< bits corrected in the current block
	static const int m_windowSize = 50;
	int            m_window[m_windowSize]; //!< -1 bad, 0 exact, n bits corrected
	int            m_windowIndex;
	int            m_windowCorrected;
	int            m_windowCorrectedBits;
	int            m_windowBad;
	unsigned long m_reg;
	enum { NO_SYNC, SYNC } m_sync;
	bool m_presync;
	unsigned long  m_lastseenOffsetCounter;
	unsigned long  m_bitCounter;
	unsigned char  m_lastseenOffset;
	unsigned int   m_blockBitCounter;
	unsigned int   m_wrongBlocksCounter;
	unsigned int   m_blocksCounter;
	unsigned char  m_blockNumber;
	bool           m_goodBlock;
	unsigned int   m_group[4];
	unsigned int   m_groupMask;
	int            m_groupStatus[4];
	int            m_lateCheck;    //!< block number of a lost block to check one bit later, -1 none
	unsigned int   m_slips;        //!< one bit clock slips corrected
	int            m_lastPI;       //!< PI of the last block A received exactly, -1 none
	// soft correction: symbol strengths relative to their mean, the last 64
	static const int m_softSize = 64;
	float          m_symRel[m_softSize];
	float          m_symMean;
	unsigned long  m_bitTime;
	bool           m_haveSoft;
	bool           m_pendingFlip;  //!< the next block's first bit flipped (its symbol corrected)
	unsigned int   m_softMask[27]; //!< symbol j: bits j - 1 and j of the block
	unsigned int   m_softSyn[27];

	/* see page 59, Annex C, table C.1 in the standard
	 * offset word C' has been put at the end */
	static const unsigned int offset_pos[5];
	static const unsigned int offset_word[5];
	static const unsigned int syndrome[5];
};



#endif /* PLUGINS_CHANNEL_BFM_RDSDECODER_H_ */
