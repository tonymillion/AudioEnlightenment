// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include <stdlib.h>
#include <memory.h>

#include "maindatabuffer.h"

bool MainDataBuffer::adddata(const uint8_t * inbuf, uint32_t nSlots, uint32_t mainDataBegin)
{
    // Rejects null pointers or impossibly large frames immediately and resets state cleanly.
     if (!inbuf || nSlots > BITRESERVOIR_SIZE)
    {
        Reset();
        return false;
    }

    if(BitReservoirBytes >= mainDataBegin)
    {
        // Prevents memcpy past BITRESERVOIR_SIZE (2048) if a corrupted 
        // SideInfo claims an out-of-range mainDataBegin + nSlots combination.
        if(mainDataBegin + nSlots > BITRESERVOIR_SIZE)
        {
            Reset();
            return false;
        }

        // adequate "old" main data available (i.e. bit reservoir)
        memmove(BitReservoir, BitReservoir + BitReservoirBytes - mainDataBegin, mainDataBegin);
        memcpy(BitReservoir + mainDataBegin, inbuf, nSlots);
        BitReservoirBytes = mainDataBegin + nSlots;
    }
    else
    {
        // not enough data in bit reservoir from previous frames (perhaps starting in middle of file)
        if(BitReservoirBytes + nSlots > BITRESERVOIR_SIZE)
        {
            uint32_t keep = BITRESERVOIR_SIZE - nSlots;
            memmove(BitReservoir, BitReservoir + BitReservoirBytes - keep, keep);
            BitReservoirBytes = keep;
        }

        memcpy(BitReservoir + BitReservoirBytes, inbuf, nSlots);
        BitReservoirBytes += nSlots;

        return false;
    }

    return true;
}

uint32_t MainDataBuffer::getMainDataBytes(void)
{
    return BitReservoirBytes;
}

bool MainDataBuffer::ExtractBytes(uint8_t * pBuffer, uint32_t bytes)
{
    if(bytes > BitReservoirBytes)
    {
        // more than is in the buffer ZOMG
        // what we do in this situation is actually copy to
        // (pBuffer + bytes) - mainDataBytes
        // and zeromem(pBuffer, bytes - mainDataBytes;

        // in reality what this will do is set the mp3 data
        // to 0 untill its at the point where it can be decoded

        // which means scalefactors and stuff will be 0 along
        // with huffman data - which hopefully wont explode
        // we will return false to let the caller know it wasn't
        // a complete success!
        return false;
    }

    memcpy(pBuffer, BitReservoir, bytes);
    return true;
}


void MainDataBuffer::Reset()
{
    memset(BitReservoir, 0, BITRESERVOIR_SIZE);
    BitReservoirBytes = 0;
}
