// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include <stdint.h>

// TODO: maybe make this capable of reading up to 63bits at a time rather than 31

class bitstream
{
protected:
    const uint8_t * data;
    uint32_t        datalength;
    uint32_t        datalengthbits;

    uint32_t        bitoffset;

public:

    //NOTE: you must allocate an additional 4 bytes beyond pData or there may be buffer overruns
    void load(const uint8_t * pData, uint32_t length);

    inline uint32_t getbits(uint32_t numbits)
    {
        if(numbits == 0)
            return 0;

        if(bitoffset + numbits > datalengthbits)
            return 0;

        // replaced with code above which makes sure we can read that many bits eh
        // prevents overrunning the buffer
        //if(pos > datalength)
        //  return 0;
        uint32_t pos = bitoffset >> 3;
        uint32_t rval = 0;

        rval =  (uint32_t)data[pos] << 24 |
                (uint32_t)data[pos+1]   << 16 |
                (uint32_t)data[pos+2]   << 8 |
                (uint32_t)data[pos+3];

        rval <<= bitoffset & 7;
        rval >>= 32 - numbits;

        bitoffset += numbits;

        return rval;
    }

    inline uint32_t get1bit()
    {
        if (bitoffset >= datalengthbits)
            return 0;

        uint32_t rval = (data[bitoffset >> 3] >> (7 - (bitoffset & 7))) & 1;
        bitoffset++;
        return rval;
    }


    uint32_t dismiss(uint32_t numbits);
    void rewind(uint32_t numbits);

    uint32_t getBitOffset(void);
    void setBitOffset(uint32_t offset);


    uint32_t getByteOffset(void);

    bool EOS(void);
};