// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include <stdlib.h>
#include <memory.h>

#include "maindatabuffer.h"

bool MainDataBuffer::adddata(const uint8_t * inbuf, uint32_t nSlots, uint32_t mainDataBegin)
{
    // Rejects null pointers or impossibly large frames immediately and resets state cleanly.
    if(!inbuf || nSlots > BITRESERVOIR_SIZE)
    {
        Reset();
        return false;
    }

    if(BitReservoirBytes >= mainDataBegin)
    {
        // Retain up to 511 bytes of prior reservoir history (max 9-bit main_data_begin)
        // so subsequent frames can still reach back past small/zero-backstep frames.
        const uint32_t maxHistory = 511;
        if (BitReservoirBytes > maxHistory)
        {
            memmove(BitReservoir, BitReservoir + (BitReservoirBytes - maxHistory), maxHistory);
            BitReservoirBytes = maxHistory;
        }

        if (BitReservoirBytes + nSlots > BITRESERVOIR_SIZE)
        {
            Reset();
            return false;
        }

        m_frameStart = BitReservoirBytes - mainDataBegin;
        memcpy(BitReservoir + BitReservoirBytes, inbuf, nSlots);
        BitReservoirBytes += nSlots;
    }
    else
    {
        // not enough data in bit reservoir from previous frames (perhaps starting in middle of file)
        if (BitReservoirBytes + nSlots > BITRESERVOIR_SIZE)
        {
            uint32_t keep = BITRESERVOIR_SIZE - nSlots;
            memmove(BitReservoir, BitReservoir + BitReservoirBytes - keep, keep);
            BitReservoirBytes = keep;
        }

        memcpy(BitReservoir + BitReservoirBytes, inbuf, nSlots);
        BitReservoirBytes += nSlots;
        m_frameStart = 0;

        return false;
    }

    return true;
}

uint32_t MainDataBuffer::getMainDataBytes(void)
{
    return (BitReservoirBytes >= m_frameStart) ? (BitReservoirBytes - m_frameStart) : 0;
}

bool MainDataBuffer::ExtractBytes(uint8_t * pBuffer, uint32_t bytes)
{
    uint32_t available = getMainDataBytes();
    if (bytes > available)
    {
        return false;
    }

    memcpy(pBuffer, BitReservoir + m_frameStart, bytes);
    return true;
}


void MainDataBuffer::Reset()
{
    memset(BitReservoir, 0, BITRESERVOIR_SIZE);
    BitReservoirBytes = 0;
    m_frameStart = 0;
}
