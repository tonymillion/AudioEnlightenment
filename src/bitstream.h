// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include <stdint.h>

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

    inline const uint8_t * getData() const { return data; }
    inline uint32_t getLength() const { return datalength; }

    inline uint32_t getbits(uint32_t numbits)
    {
        if(numbits == 0)
            return 0;

        if(bitoffset + numbits > datalengthbits)
            return 0;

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

    inline uint32_t peekbits(uint32_t numbits) const
    {
        if (numbits == 0)
        {
            return 0;
        }

        if (bitoffset + numbits > datalengthbits)
        {
            return 0;
        }

        uint32_t pos = bitoffset >> 3;
        uint32_t rval = (uint32_t)data[pos] << 24 |
                        (uint32_t)data[pos + 1] << 16 |
                        (uint32_t)data[pos + 2] << 8 |
                        (uint32_t)data[pos + 3];

        rval <<= bitoffset & 7;
        rval >>= 32 - numbits;

        return rval;
    }

    inline uint32_t dismiss(uint32_t numbits)
    {
        bitoffset += numbits;
        return bitoffset;
    }

    inline uint32_t peek32() const
    {
        uint32_t pos = bitoffset >> 3;
        uint32_t rval = (uint32_t)data[pos] << 24 |
                        (uint32_t)data[pos + 1] << 16 |
                        (uint32_t)data[pos + 2] << 8 |
                        (uint32_t)data[pos + 3];

        return rval << (bitoffset & 7);
    }

    void rewind(uint32_t numbits);

    uint32_t getBitOffset(void);
    void setBitOffset(uint32_t offset);

    uint32_t getByteOffset(void);

    bool EOS(void);
};
