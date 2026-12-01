///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2015-2019 Edouard Griffiths, F4EXB <f4exb06@gmail.com>          //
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

#include "rdsdecoder.h"

#include <QDebug>
#include <string.h>
#include <utility>

const unsigned int RDSDecoder::offset_pos[5] = {0,1,2,3,2};
const unsigned int RDSDecoder::offset_word[5] = {252,408,360,436,848};
const unsigned int RDSDecoder::syndrome[5] = {383,14,303,663,748};

RDSDecoder::RDSDecoder()
{
	m_reg = 0;
	m_presync = false;
	m_lastseenOffsetCounter = 0;
	m_bitCounter = 0;
	m_lastseenOffset = 0;
	m_blocksCounter        = 0;
	m_blockBitCounter      = 0;
	m_blockNumber          = 0;
	m_groupMask            = 0;
	m_groupStatus[0] = m_groupStatus[1] = m_groupStatus[2] = m_groupStatus[3] = BlockLost;
	m_sync                 = NO_SYNC;
	m_wrongBlocksCounter   = 0;
	m_goodBlock            = false;
	m_qua                  = 0.0f;
	memset(m_group, 0, 4*sizeof(int));
	m_blockCorrected       = 0;
	memset(m_window, 0, sizeof(m_window));
	m_windowIndex          = 0;
	m_windowCorrected      = 0;
	m_windowCorrectedBits  = 0;
	m_windowBad            = 0;
	m_lateCheck            = -1;
	m_slips                = 0;
	m_lastPI               = -1;
	m_symMean             = 0.0f;
	m_bitTime              = 0;
	m_haveSoft             = false;
	m_pendingFlip          = false;

	for (int j = 0; j < m_softSize; j++) {
		m_symRel[j] = 1.0f;
	}

	// Error syndromes of bursts up to m_maxBurst bits (EN 50067 annex B). 2 bits: one
	// channel bit error gives two adjacent data bit errors after differential decoding.
	memset(m_burstTable, 0, sizeof(m_burstTable));

	const unsigned int bursts[2] = {0x1, 0x3}; // span 1 and 2

	for (int span = 1; span <= m_maxBurst; span++)
	{
		for (int shift = 0; shift + span <= 26; shift++)
		{
			unsigned int pattern = bursts[span - 1] << shift;
			m_burstTable[calc_syndrome(pattern >> 10, 16) ^ (pattern & 0x3ff)] = pattern;
		}
	}

	// A wrong symbol flips two adjacent bits (differential decoding): symbol j (0 the one
	// before the block's first bit, 26 its last) the bits j - 1 and j of the block
	for (int j = 0; j < 27; j++)
	{
		unsigned int m = 0;

		if (j >= 1) {
			m |= 1U << (26 - j);
		}
		if (j <= 25) {
			m |= 1U << (25 - j);
		}

		m_softMask[j] = m;
		m_softSyn[j] = calc_syndrome(m, 26);
	}
}

// Soft correction of the block in reg toward offsetIndex: up to two of its 7 weakest
// symbols flipped, the result exactly that offset word; not when more than 8 symbols are
// weak (noise, not a burst), when a flipped symbol is not weak (0.8 of the mean), or when
// another candidate is about as likely (strengths' sum within 0.15). flipLast: the last
// symbol flipped, so the next block's first bit too.
bool RDSDecoder::softCorrect(unsigned long reg, unsigned int offsetIndex, unsigned int& dataword, bool& flipLast)
{
	const int k = 7;
	const float maxRel = 0.8f;
	const float gateRel = 0.35f;
	const int gateN = 8;
	const float margin = 0.15f;
	unsigned int block = reg & 0x3ffffff;
	unsigned int s = calc_syndrome(block, 26);

	for (int x = 0; x < 5; x++)
	{
		if (s == syndrome[x]) {
			return false; // another offset word exactly
		}
	}

	unsigned int s0 = s ^ syndrome[offsetIndex];
	float rel[27];
	int idx[27];
	int weak = 0;

	for (int j = 0; j < 27; j++)
	{
		rel[j] = m_symRel[(m_bitTime - 26 + j) & (m_softSize - 1)];
		weak += (rel[j] < gateRel) ? 1 : 0;
		idx[j] = j;
	}

	if (weak > gateN) {
		return false;
	}

	for (int a = 0; a < k; a++) // the k weakest first
	{
		for (int b = a + 1; b < 27; b++)
		{
			if (rel[idx[b]] < rel[idx[a]]) {
				std::swap(idx[a], idx[b]);
			}
		}
	}

	float best = 1e9f, second = 1e9f;
	unsigned int bestMask = 0;
	bool bestLast = false;

	for (int a = 0; (a < k) && (rel[idx[a]] <= maxRel); a++)
	{
		for (int b = a; b < k; b++)
		{
			if ((b > a) && (rel[idx[b]] > maxRel)) {
				break;
			}

			unsigned int sb = m_softSyn[idx[a]] ^ ((b > a) ? m_softSyn[idx[b]] : 0);

			if (sb != s0) {
				continue;
			}

			float cost = rel[idx[a]] + ((b > a) ? rel[idx[b]] : 0.0f);

			if (cost < best)
			{
				second = best;
				best = cost;
				bestMask = m_softMask[idx[a]] ^ ((b > a) ? m_softMask[idx[b]] : 0);
				bestLast = (idx[a] == 26) || ((b > a) && (idx[b] == 26));
			}
			else if (cost < second)
			{
				second = cost;
			}
		}
	}

	if ((best >= 1e9f) || (second - best < margin)) {
		return false;
	}

	dataword = ((block ^ bestMask) >> 10) & 0xffff;
	flipLast = bestLast;
	m_blockCorrected = (bestMask & (bestMask - 1)) ? 2 : 1;
	return true;
}

// Burst correction toward offsetIndex (0 A, 1 B, 2 C, 3 D, 4 C'); not when the syndrome
// is exactly another offset word
bool RDSDecoder::correctBlock(unsigned int& dataword, unsigned int checkword, unsigned int offsetIndex)
{
	unsigned int s = calc_syndrome(dataword, 16) ^ checkword;

	for (int x = 0; x < 5; x++)
	{
		if (s == offset_word[x]) {
			return false;
		}
	}

	unsigned int pattern = m_burstTable[s ^ offset_word[offsetIndex]];

	if (pattern == 0) {
		return false;
	}

	dataword ^= pattern >> 10;
	m_blockCorrected = (pattern & (pattern - 1)) ? 2 : 1; // bits corrected
	return true;
}

// The 26 bits in reg are block A without error with the PI of the last block A received exactly
bool RDSDecoder::isPI(unsigned long reg)
{
	return (m_lastPI >= 0) && isOffset(reg, 0) && ((int) ((reg >> 10) & 0xffff) == m_lastPI);
}

// The 26 bits in reg are block blockNumber without error (C or C' for block 2)
bool RDSDecoder::isOffset(unsigned long reg, unsigned int blockNumber)
{
	unsigned int s = calc_syndrome(reg, 26);
	return (s == syndrome[blockNumber]) || ((blockNumber == 2) && (s == syndrome[4]));
}

RDSDecoder::~RDSDecoder()
{
}

bool RDSDecoder::frameSync(bool bit, float soft)
{
	bool group_ready = false;
	unsigned int reg_syndrome;
	unsigned long bit_distance, block_distance;
	unsigned int block_calculated_crc, block_received_crc, checkword, dataword;

	m_reg = (m_reg<<1) | bit;
	m_bitTime++;

	if (soft >= 0.0f)
	{
		if (m_symMean <= 0.0f) {
			m_symMean = soft;
		}

		m_symMean += (soft - m_symMean) / 64.0f;
		m_symRel[m_bitTime & (m_softSize - 1)] = (m_symMean > 0.0f) ? soft / m_symMean : 1.0f;
		m_haveSoft = true;
	}

	switch (m_sync)
	{
	case NO_SYNC:
		reg_syndrome = calc_syndrome(m_reg,26);

		for (int j = 0; j < 5; j++)
		{
			if (reg_syndrome == syndrome[j])
			{
				if (!m_presync)
				{
					m_lastseenOffset = j;
					m_lastseenOffsetCounter = m_bitCounter;
					m_presync=true;
				}
				else
				{
					bit_distance = m_bitCounter - m_lastseenOffsetCounter;

					if (offset_pos[m_lastseenOffset] >= offset_pos[j])
					{
						block_distance = offset_pos[j] + 4 - offset_pos[m_lastseenOffset];
					}
					else
					{
						block_distance = offset_pos[j] - offset_pos[m_lastseenOffset];
					}

					if ((block_distance*26)!=bit_distance)
					{
						m_presync = false;
					}
					else
					{
						//qDebug("RDSDecoder::frameSync: Sync State Detected");
						enter_sync(j);
					}
				}

				break; //syndrome found, no more cycles
			}
		}
		break;

	case SYNC:
		// One bit clock slip (EN 50067 M.2.1.5.1, C.1.2): block A lost at the last boundary
		// is there one bit later with the known PI, the boundary moves one bit later
		if (m_lateCheck >= 0)
		{
			unsigned int lost = m_lateCheck;
			m_lateCheck = -1;

			if ((m_blockBitCounter == 0) && (lost == 0) && isPI(m_reg))
			{
				m_slips++;
				break;
			}
		}

		// wait until 26 bits enter the buffer
		if (m_blockBitCounter < 25)
		{
			m_blockBitCounter++;
		}
		else
		{
			m_goodBlock = false;
			m_blockCorrected = 0;

			if (m_pendingFlip) // the last symbol of the block before corrected: its first bit too
			{
				m_reg ^= 1UL << 25;
				m_pendingFlip = false;
			}

			// One bit clock slip (EN 50067 M.2.1.5.1, C.1.2): not block A here but one bit
			// earlier with the known PI, the boundary moves one bit earlier
			bool early = (m_blockNumber == 0) && !isOffset(m_reg, 0) && isPI(m_reg >> 1);
			unsigned long reg = early ? (m_reg >> 1) : m_reg;

			if (early) {
				m_slips++;
			}

			dataword = (reg>>10) & 0xffff;
			block_calculated_crc = calc_syndrome(dataword, 16);
			checkword = reg & 0x3ff;

			// manage special case of C or C' offset word
			if (m_blockNumber == 2)
			{
				block_received_crc = checkword ^ offset_word[m_blockNumber];

				if (block_received_crc==block_calculated_crc)
				{
					m_goodBlock = true;
				}
				else
				{
					block_received_crc=checkword^offset_word[4];

					if (block_received_crc==block_calculated_crc)
					{
						m_goodBlock = true;
					}
					else
					{
						m_wrongBlocksCounter++;
						m_goodBlock = m_haveSoft ?
							(softCorrect(reg, 2, dataword, m_pendingFlip) || softCorrect(reg, 4, dataword, m_pendingFlip)) :
							(correctBlock(dataword, checkword, 2) || correctBlock(dataword, checkword, 4));
					}
				}
			}
			else
			{
				block_received_crc = checkword ^ offset_word[m_blockNumber];

				if (block_received_crc==block_calculated_crc)
				{
					m_goodBlock = true;
				}
				else
				{
					m_wrongBlocksCounter++;
					m_goodBlock = m_haveSoft ?
						softCorrect(reg, m_blockNumber, dataword, m_pendingFlip) :
						correctBlock(dataword, checkword, m_blockNumber);
				}
			}

			// block quality over the last m_windowSize blocks: -1 bad, 0 exact, n bits corrected
			if ((m_blockNumber == 0) && m_goodBlock && (m_blockCorrected == 0)) {
				m_lastPI = dataword; // block A received exactly: the PI for the slip check
			}

			int status = !m_goodBlock ? -1 : m_blockCorrected;
			int old = m_window[m_windowIndex];
			m_windowCorrected -= (old > 0) ? 1 : 0;
			m_windowCorrectedBits -= (old > 0) ? old : 0;
			m_windowBad -= (old < 0) ? 1 : 0;
			m_window[m_windowIndex] = status;
			m_windowCorrected += (status > 0) ? 1 : 0;
			m_windowCorrectedBits += (status > 0) ? status : 0;
			m_windowBad += (status < 0) ? 1 : 0;
			m_windowIndex = (m_windowIndex + 1) % m_windowSize;

			// the group: its blocks received in the mask, a lost one 0; each block's status
			if (m_blockNumber == 0)
			{
				m_groupMask = 0;

				for (int b = 0; b < 4; b++) {
					m_groupStatus[b] = BlockLost;
				}
			}

			m_group[m_blockNumber] = m_goodBlock ? dataword : 0;
			m_groupMask |= m_goodBlock ? (1U << m_blockNumber) : 0;
			m_groupStatus[m_blockNumber] = status;

			// every group slot while synced (104 bits, 87.6 ms), complete or not: the
			// stream keeps its pace through a fade
			if (m_blockNumber == 3) {
				group_ready = true;
			}

			m_blockBitCounter = early ? 1 : 0; // after a slip one bit earlier: one bit of the next block in
			m_lateCheck = m_goodBlock ? -1 : (int) m_blockNumber;
			m_blockNumber = (m_blockNumber + 1) % 4;
			m_blocksCounter++;

			// 1187.5 bps / 104 bits = 11.4 groups/sec, or 45.7 blocks/sec
			if (m_blocksCounter == 50)
			{
				if (m_wrongBlocksCounter > 35)
				{
					/*
					qDebug() << "RDSDecoder::frameSync: Lost Sync (Got " << m_wrongBlocksCounter
						<< " bad blocks on " << m_blocksCounter
						<< " total)";*/
					enter_no_sync();
				}
				else
				{
					/*
					qDebug() << "RDSDecoder::frameSync: Still Sync-ed (Got " << m_wrongBlocksCounter
						<< " bad blocks on " << m_blocksCounter
						<< " total)";*/
				}

				m_qua = 2.0 * (50 - m_wrongBlocksCounter);
				m_blocksCounter = 0;
				m_wrongBlocksCounter = 0;
			}
		}
		break;
	default:
		break;
	}

	m_bitCounter++;

	return group_ready;
}

////////////////////////// HELPER FUNCTIONS /////////////////////////

void RDSDecoder::enter_sync(unsigned int sync_block_number)
{
	m_wrongBlocksCounter   = 0;
	m_blocksCounter        = 0;
	m_blockBitCounter      = 0;
	// offset index to block number (C' is block 2)
	m_blockNumber          = (offset_pos[sync_block_number] + 1) % 4;
	m_groupMask            = 0;
	m_groupStatus[0] = m_groupStatus[1] = m_groupStatus[2] = m_groupStatus[3] = BlockLost;
	memset(m_group, 0, sizeof(m_group));
	m_lateCheck            = -1;
	m_pendingFlip          = false;
	m_sync                 = SYNC;
}

void RDSDecoder::enter_no_sync()
{
	m_presync = false;
	m_sync = NO_SYNC;
}

/**
 *  see Annex B, page 64 of the standard
 */
unsigned int RDSDecoder::calc_syndrome(unsigned long message, unsigned char mlen)
{
	unsigned long reg = 0;
	unsigned int i;
	const unsigned long poly = 0x5B9;
	const unsigned char plen = 10;

	for (i = mlen; i > 0; i--)
	{
		reg = (reg << 1) | ((message >> (i-1)) & 0x01);
		if (reg & (1 << plen)) reg = reg ^ poly;
	}

	for (i = plen; i > 0; i--)
	{
		reg = reg << 1;
		if (reg & (1<<plen)) {
			reg = reg ^ poly;
		}
	}

	return (reg & ((1<<plen)-1));	// select the bottom plen bits of reg
}

