// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include "bitstream.h"

/// define min and max here if they're not already thanks
#ifndef NOMINMAX
#ifndef MAX
#define MAX(a,b) (((a) > (b)) ? (a) : (b))
#endif
#ifndef MIN
#define MIN(a,b) (((a) < (b)) ? (a) : (b))
#endif
#endif  /* NOMINMAX */

void bitstream::load(const uint8_t * pData, uint32_t length)
{
    data            = pData;
    datalength      = length;
    datalengthbits  = length * 8;

    bitoffset       = 0;
}

uint32_t bitstream::dismiss(uint32_t numbits)
{
    bitoffset += numbits;
    return bitoffset;
}

void bitstream::rewind(uint32_t numbits)
{
    // make sure we cant rewind past the beginning
    bitoffset -= MIN(numbits, bitoffset);
}

uint32_t bitstream::getBitOffset(void)
{
    return bitoffset;
}

void bitstream::setBitOffset(uint32_t offset)
{
    bitoffset = offset;
}

uint32_t bitstream::getByteOffset(void)
{
    return (uint32_t)(bitoffset >> 3);
}

bool bitstream::EOS(void)
{
    // could also be
    // if (bitoffset >= datalengthbits) return false;
    // to save some shifting

    // prevents overrunning the buffer
    uint32_t pos = (uint32_t)(bitoffset >> 3);
    if(pos >= datalength)
        return true;

    return false;
}
