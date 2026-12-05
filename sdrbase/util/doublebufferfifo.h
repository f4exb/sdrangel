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

#ifndef SDRBASE_UTIL_DOUBLEBUFFERFIFO_H_
#define SDRBASE_UTIL_DOUBLEBUFFERFIFO_H_

#include <algorithm>

template<typename T>
class DoubleBufferFIFO
{
public:
    DoubleBufferFIFO(int size) : m_size(size), m_writeIndex(0), m_currentIndex(0)
    {
        m_data = new T[2*m_size]();
    }

    ~DoubleBufferFIFO()
    {
        delete[] m_data;
    }

    DoubleBufferFIFO(const DoubleBufferFIFO&) = delete;
    DoubleBufferFIFO& operator=(const DoubleBufferFIFO&) = delete;

    //! Keeps the newest samples (as many as fit); older places take the oldest one kept, so a delayed read
    //! right after a resize (an audio rate change) continues the signal instead of reading zeros or garbage
    void resize(int size)
    {
        T *data = new T[2*size]();
        int kept = std::min(size, m_size);

        for (int i = 0; i < size; i++)
        {
            // i = 0 is the newest sample, i = size - 1 the oldest
            T value = m_data[m_currentIndex + m_size - std::min(i, kept - 1)];
            int index = size - 1 - i;
            data[index] = value;
            data[index + size] = value;
        }

        delete[] m_data;
        m_data = data;
        m_size = size;
        m_currentIndex = size - 1;
        m_writeIndex = 0;
    }

    void write(const T& element)
    {
        m_data[m_writeIndex] = element;
        m_data[m_writeIndex+m_size] = element;
        m_currentIndex = m_writeIndex;

        if (m_writeIndex < m_size - 1) {
            m_writeIndex++;
        } else {
            m_writeIndex = 0;
        }
    }

    T& readBack(int delay)
    {
        if (delay > m_size) {
            delay = m_size;
        }

        return m_data[m_currentIndex + m_size - delay];
    }

    void zeroBack(int delay)
    {
        if (delay > m_size) {
            delay = m_size;
        }

        for (int i = 0; i < delay; i++) {
            m_data[m_currentIndex + m_size - i] = 0;
        }
    }

private:
    int m_size;
    T *m_data;
    int m_writeIndex;
    int m_currentIndex;
};

#endif /* SDRBASE_UTIL_DOUBLEBUFFERFIFO_H_ */
