// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include <stdint.h>
#include "baseaudiolayerdecoder.h"
#include "bitstream.h"

class layer2decoder : public baseaudiolayerdecoder
{
public:
    struct AllocEntry
    {
        uint8_t  bits;      // Bits per sample (0 if unallocated, 2..16 for valid quantizers)
        uint16_t steps;     // Quantization levels (nlevels: 0, 3, 5, 7, 9, 15, ..., 65535)
        bool     grouped;   // True if 3 samples are packed into one codeword (steps 3, 5, 9)
        bool     valid;     // False for unused/forbidden allocation indices
    };

    struct QuantClass
    {
        uint16_t steps;          // Table B.4 number of steps
        uint8_t  bitsPerSample;  // Bit width nb of one unpacked sample (2..16)
        uint8_t  bitsPerCode;    // Bits read per codeword (grouped triplet or single sample)
        uint8_t  samplesPerCode; // 3 when grouped, 1 otherwise
        bool     grouped;
        float    c;              // Table B.4 reconstruction multiplier C
        float    d;              // Table B.4 reconstruction offset D
    };

    struct AllocationTable
    {
        uint8_t           sblimit;          // First subband that is never allocated (8, 12, 27, or 30)
        uint8_t           nbal[32];         // Allocation bit width per subband (0..4)
        const AllocEntry *rows[32];         // Pointer to rows[sb][alloc] (size 1 << nbal[sb])
    };

protected:
    uint32_t m_Bound;
    uint32_t m_Sblimit;
    uint8_t  m_Channels;

    // Bitstream-side per-subband state (ISO 2.4.1.6 / 2.4.2.6)
    uint16_t m_BitAllocation[2][32];       // allocation[ch][sb]
    uint8_t  m_SCFSI[2][32];               // scfsi[ch][sb] (0..3)
    uint8_t  m_Scalefactor[2][32][3];      // Expanded Table B.1 indices for parts 0, 1, 2 (12 samples each)

    // Unpacked integer samples: [ch][slot 0..35][subband 0..31]
    int32_t  m_Sample[2][36][32];

    // Synthesis-ready subband matrix: [ch][slot 0..35][subband 0..31]
    // Pass &m_Subband[ch][slot][0] straight to performSynthesis(...).
    alignas(16) float m_Subband[2][36][32];

    const AllocationTable *m_ActiveTable;

    bitstream bs;

    static const float s_ScaleFactorTable[64];
    static const QuantClass s_QuantClasses[17];
    static const AllocationTable *selectAllocationTable(const Frame &frame);
    static const QuantClass *findQuantClass(uint16_t steps);

    bool decodeBitAlloc(const Frame &frame);
    bool decodeBitAllocIStereo(const Frame &frame);

    bool decodeScalefactors(const Frame &frame);

    bool loadSamples(const Frame &frame);
    bool loadSamplesIStereo(const Frame &frame);

    void dequantize(const Frame &frame);

public:
    layer2decoder();

    void reset() override;
    uint32_t processFrame(float *toHere, const Frame &frame) override;
};
