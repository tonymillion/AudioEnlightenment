// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include "bitstream.h"

struct BitCache64
{
    const uint8_t * ptr;
    const uint8_t * end;
    uint64_t        buf;
    uint32_t        bits;
    uint32_t        bitOffset;

    inline void init(bitstream & br)
    {
        const uint8_t * base = br.getData();
        const uint32_t startBit = br.getBitOffset();

        ptr       = base + (startBit >> 3);
        end       = base + br.getLength();
        buf       = 0;
        bits      = 0;
        bitOffset = startBit;

        refill();
        refill();

        const uint32_t skip = startBit & 7u;
        if (skip != 0)
        {
            buf <<= skip;
            bits = (bits > skip) ? (bits - skip) : 0;
        }
    }

    inline void sync(bitstream & br) const
    {
        br.setBitOffset(bitOffset);
    }

    inline void refill()
    {
        if (bits <= 32)
        {
            if (ptr + 4 <= end)
            {
                const uint32_t w = ((uint32_t)ptr[0] << 24)
                                 | ((uint32_t)ptr[1] << 16)
                                 | ((uint32_t)ptr[2] << 8)
                                 | ((uint32_t)ptr[3]);
                buf |= (uint64_t)w << (32u - bits);
                ptr += 4;
                bits += 32;
            }
            else
            {
                while (bits <= 56 && ptr < end)
                {
                    buf |= (uint64_t)(*ptr++) << (56u - bits);
                    bits += 8;
                }
            }
        }
    }

    inline uint32_t peek32() const
    {
        return (uint32_t)(buf >> 32);
    }

    inline void consume(uint32_t n)
    {
        buf <<= n;
        bits -= n;
        bitOffset += n;
    }
};

bool HuffmanDecode2(uint32_t TableNum, int * px, int * py, bitstream & br);
bool HuffmanDecode4(uint32_t TableNum, int * px, int * py, int * pv, int * pw, bitstream & br);

// optimized versions of the above functions for the most common tables
bool HuffmanDecode2v2(uint32_t TableNum, int * px, int * py, bitstream & br);
bool HuffmanDecodeRegion2v2(uint32_t TableNum, int * __restrict dst, uint32_t pairCount, BitCache64 & bc);
bool HuffmanDecodeCount1v2(uint32_t count1TableSelect, int * __restrict dst, uint32_t & index, uint32_t part23End, BitCache64 & bc);
bool HuffmanDecode4_32(int * pv, int * pw, int * px, int * py, bitstream & br);
bool HuffmanDecode4_33(int * pv, int * pw, int * px, int * py, bitstream & br);
