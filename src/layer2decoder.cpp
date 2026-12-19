// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include "layer2decoder.h"
#include <cstring>

/*
ISO/IEC 11172-3 Layer II audio_data() cheat sheet (2.4.1.6):
1. allocation[ch][sb] (nbal bits, 0..4):
   - Normal / dual_channel: per channel for sb < sblimit.
   - Joint/intensity stereo: per channel for sb < bound; ONE shared value copied to ch 0 & 1 for bound <= sb < sblimit.
2. scfsi[ch][sb] (2 bits, only if allocation != 0):
   - 00: 3 scale factors (parts 0, 1, 2)
   - 01: 2 scale factors (part 0=1 shared, part 2)
   - 10: 1 scale factor (all 3 parts shared)
   - 11: 2 scale factors (part 0, part 1=2 shared)
3. scalefactor[ch][sb][part] (6 bits each, Table B.1 indices).
4. Sample codewords across 12 granules (gr = 0..11), each covering 3 samples (3*gr + 0..2):
   - Grouped (3, 5, 9 steps): 1 codeword (5, 7, 10 bits) -> unpack 3 base-steps digits.
   - Ungrouped: 3 separate samples (bitsPerCode each).
   - Joint/intensity stereo: per channel for sb < bound; ONE shared codeword copied to ch 0 & 1 for bound <= sb < sblimit.
*/

const float layer2decoder::s_ScaleFactorTable[64] = {
    2.0000000000f, 1.5874010520f, 1.2599210499f,
    1.0000000000f, 0.7937005260f, 0.6299605249f,
    0.5000000000f, 0.3968502630f, 0.3149802625f,
    0.2500000000f, 0.1984251315f, 0.1574901312f,
    0.1250000000f, 0.0992125657f, 0.0787450656f,
    0.0625000000f, 0.0496062829f, 0.0393725328f,
    0.0312500000f, 0.0248031414f, 0.0196862664f,
    0.0156250000f, 0.0124015707f, 0.0098431332f,
    0.0078125000f, 0.0062007854f, 0.0049215666f,
    0.0039062500f, 0.0031003927f, 0.0024607833f,
    0.0019531250f, 0.0015501963f, 0.0012303917f,
    0.0009765625f, 0.0007750982f, 0.0006151958f,
    0.0004882812f, 0.0003875491f, 0.0003075979f,
    0.0002441406f, 0.0001937745f, 0.0001537990f,
    0.0001220703f, 0.0000968873f, 0.0000768995f,
    0.0000610352f, 0.0000484436f, 0.0000384497f,
    0.0000305176f, 0.0000242218f, 0.0000192249f,
    0.0000152588f, 0.0000121109f, 0.0000096124f,
    0.0000076294f, 0.0000060555f, 0.0000048062f,
    0.0000038147f, 0.0000030277f, 0.0000024031f,
    0.0000019073f, 0.0000015139f, 0.0000012016f,
    0.0000000000f
};

// Table B.4: Layer II classes of quantization.
// WTF #1: steps 3, 5, and 9 pack 3 samples into one codeword (5, 7, 10 bits),
// while steps 7 and 15..65535 are single-sample words. C and D undo the mid-tread
// quantizer offset after MSB inversion.
const layer2decoder::QuantClass layer2decoder::s_QuantClasses[17] = {
    {     3,  2,  5, 3, true,  1.33333333333f, 0.50000000000f },
    {     5,  3,  7, 3, true,  1.60000000000f, 0.50000000000f },
    {     7,  3,  3, 1, false, 1.14285714286f, 0.25000000000f },
    {     9,  4, 10, 3, true,  1.77777777777f, 0.50000000000f },
    {    15,  4,  4, 1, false, 1.06666666666f, 0.12500000000f },
    {    31,  5,  5, 1, false, 1.03225806452f, 0.06250000000f },
    {    63,  6,  6, 1, false, 1.01587301587f, 0.03125000000f },
    {   127,  7,  7, 1, false, 1.00787401575f, 0.01562500000f },
    {   255,  8,  8, 1, false, 1.00392156863f, 0.00781250000f },
    {   511,  9,  9, 1, false, 1.00195694716f, 0.00390625000f },
    {  1023, 10, 10, 1, false, 1.00097751711f, 0.00195312500f },
    {  2047, 11, 11, 1, false, 1.00048851979f, 0.00097656250f },
    {  4095, 12, 12, 1, false, 1.00024420024f, 0.00048828125f },
    {  8191, 13, 13, 1, false, 1.00012208522f, 0.00024414063f },
    { 16383, 14, 14, 1, false, 1.00006103888f, 0.00012207031f },
    { 32767, 15, 15, 1, false, 1.00003051851f, 0.00006103516f },
    { 65535, 16, 16, 1, false, 1.00001525902f, 0.00003051758f }
};

// Reusable row templates for Table B.2a-B.2d.
// Each AllocEntry row is indexed by the allocation code read from the bitstream;
// unused/forbidden codes have valid=false so we bail early instead of guessing.
static const layer2decoder::AllocEntry kRowUnused[1] = {
    { 0, 0, false, false }
};

static const layer2decoder::AllocEntry kRow2Bit_3_5_65535[4] = {
    { 0,     0, false, true },
    { 5,     3, true,  true },
    { 7,     5, true,  true },
    { 16, 65535, false, true }
};

static const layer2decoder::AllocEntry kRow3Bit_3_5_7_9_15_31_65535[8] = {
    { 0,     0, false, true },
    { 5,     3, true,  true },
    { 7,     5, true,  true },
    { 3,     7, false, true },
    { 10,    9, true,  true },
    { 4,    15, false, true },
    { 5,    31, false, true },
    { 16, 65535, false, true }
};

// Table B.2a & B.2b subbands 0..2: no 5 or 9 levels, goes straight 3, 7, 15..65535.
static const layer2decoder::AllocEntry kRow4Bit_Bass[16] = {
    { 0,     0, false, true },
    { 5,     3, true,  true },
    { 3,     7, false, true },
    { 4,    15, false, true },
    { 5,    31, false, true },
    { 6,    63, false, true },
    { 7,   127, false, true },
    { 8,   255, false, true },
    { 9,   511, false, true },
    { 10, 1023, false, true },
    { 11, 2047, false, true },
    { 12, 4095, false, true },
    { 13, 8191, false, true },
    { 14, 16383, false, true },
    { 15, 32767, false, true },
    { 16, 65535, false, true }
};

// Table B.2a & B.2b subbands 3..10: includes 5 and 9, omits 16383 and 32767.
static const layer2decoder::AllocEntry kRow4Bit_Full[16] = {
    { 0,     0, false, true },
    { 5,     3, true,  true },
    { 7,     5, true,  true },
    { 3,     7, false, true },
    { 10,    9, true,  true },
    { 4,    15, false, true },
    { 5,    31, false, true },
    { 6,    63, false, true },
    { 7,   127, false, true },
    { 8,   255, false, true },
    { 9,   511, false, true },
    { 10, 1023, false, true },
    { 11, 2047, false, true },
    { 12, 4095, false, true },
    { 13, 8191, false, true },
    { 16, 65535, false, true }
};

// Table B.2c & B.2d subbands 0..1: includes 5 and 9, omits 7 and 65535.
static const layer2decoder::AllocEntry kRow4Bit_LowRateBass[16] = {
    { 0,     0, false, true },
    { 5,     3, true,  true },
    { 7,     5, true,  true },
    { 10,    9, true,  true },
    { 4,    15, false, true },
    { 5,    31, false, true },
    { 6,    63, false, true },
    { 7,   127, false, true },
    { 8,   255, false, true },
    { 9,   511, false, true },
    { 10, 1023, false, true },
    { 11, 2047, false, true },
    { 12, 4095, false, true },
    { 13, 8191, false, true },
    { 14, 16383, false, true },
    { 15, 32767, false, true }
};

static const layer2decoder::AllocEntry kRow4Bit_Low[8] = {
    { 0,     0, false, true },
    { 5,     3, true,  true },
    { 7,     5, true,  true },
    { 10,    9, true,  true },
    { 4,    15, false, true },
    { 5,    31, false, true },
    { 6,    63, false, true },
    { 7,   127, false, true }
};

// Table B.2a (sblimit = 27)
static const layer2decoder::AllocationTable kAllocTableB2a = {
    27,
    { 4,4,4, 4,4,4,4,4,4,4,4, 3,3,3,3,3,3,3,3,3,3,3,3, 2,2,2,2, 0,0,0,0,0 },
    {
        kRow4Bit_Bass, kRow4Bit_Bass, kRow4Bit_Bass,
        kRow4Bit_Full, kRow4Bit_Full, kRow4Bit_Full, kRow4Bit_Full, kRow4Bit_Full,
        kRow4Bit_Full, kRow4Bit_Full, kRow4Bit_Full,
        kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535,
        kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535,
        kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535,
        kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535,
        kRow2Bit_3_5_65535, kRow2Bit_3_5_65535, kRow2Bit_3_5_65535, kRow2Bit_3_5_65535,
        kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused
    }
};

// Table B.2b (sblimit = 30)
static const layer2decoder::AllocationTable kAllocTableB2b = {
    30,
    { 4,4,4, 4,4,4,4,4,4,4,4, 3,3,3,3,3,3,3,3,3,3,3,3, 2,2,2,2, 2,2,2, 0,0 },
    {
        kRow4Bit_Bass, kRow4Bit_Bass, kRow4Bit_Bass,
        kRow4Bit_Full, kRow4Bit_Full, kRow4Bit_Full, kRow4Bit_Full, kRow4Bit_Full,
        kRow4Bit_Full, kRow4Bit_Full, kRow4Bit_Full,
        kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535,
        kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535,
        kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535,
        kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535, kRow3Bit_3_5_7_9_15_31_65535,
        kRow2Bit_3_5_65535, kRow2Bit_3_5_65535, kRow2Bit_3_5_65535, kRow2Bit_3_5_65535,
        kRow2Bit_3_5_65535, kRow2Bit_3_5_65535, kRow2Bit_3_5_65535,
        kRowUnused, kRowUnused
    }
};

// Table B.2c (sblimit = 8)
static const layer2decoder::AllocationTable kAllocTableB2c = {
    8,
    { 4,4, 3,3,3,3,3,3, 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0 },
    {
        kRow4Bit_LowRateBass, kRow4Bit_LowRateBass,
        kRow4Bit_Low, kRow4Bit_Low, kRow4Bit_Low, kRow4Bit_Low, kRow4Bit_Low, kRow4Bit_Low,
        kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused,
        kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused,
        kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused
    }
};

// Table B.2d (sblimit = 12)
static const layer2decoder::AllocationTable kAllocTableB2d = {
    12,
    { 4,4, 3,3,3,3,3,3,3,3,3,3, 0,0,0,0, 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0 },
    {
        kRow4Bit_LowRateBass, kRow4Bit_LowRateBass,
        kRow4Bit_Low, kRow4Bit_Low, kRow4Bit_Low, kRow4Bit_Low, kRow4Bit_Low, kRow4Bit_Low,
        kRow4Bit_Low, kRow4Bit_Low, kRow4Bit_Low, kRow4Bit_Low,
        kRowUnused, kRowUnused, kRowUnused, kRowUnused,
        kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused,
        kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused, kRowUnused
    }
};

// ISO/IEC 13818-3 Layer II LSF (MPEG-2 / MPEG-2.5) allocation rows (Table B.2)
// Subbands 0..3 (4-bit allocation): 0, 3, 5, 7, 9, 15, 31, 63, 127, 255, 511, 1023, 2047, 4095, 8191, 16383
static const layer2decoder::AllocEntry kRow4Bit_LSF[16] = {
    { 0,     0, false, true },
    { 5,     3, true,  true },
    { 7,     5, true,  true },
    { 3,     7, false, true },
    { 10,    9, true,  true },
    { 4,    15, false, true },
    { 5,    31, false, true },
    { 6,    63, false, true },
    { 7,   127, false, true },
    { 8,   255, false, true },
    { 9,   511, false, true },
    { 10, 1023, false, true },
    { 11, 2047, false, true },
    { 12, 4095, false, true },
    { 13, 8191, false, true },
    { 14, 16383, false, true }
};

// Subbands 4..10 (3-bit allocation): 0, 3, 5, 9, 15, 31, 63, 127
static const layer2decoder::AllocEntry kRow3Bit_LSF[8] = {
    { 0,     0, false, true },
    { 5,     3, true,  true },
    { 7,     5, true,  true },
    { 10,    9, true,  true },
    { 4,    15, false, true },
    { 5,    31, false, true },
    { 6,    63, false, true },
    { 7,   127, false, true }
};

// Subbands 11..29 (2-bit allocation): 0, 3, 5, 9
static const layer2decoder::AllocEntry kRow2Bit_LSF[4] = {
    { 0,     0, false, true },
    { 5,     3, true,  true },
    { 7,     5, true,  true },
    { 10,    9, true,  true }
};

// ISO/IEC 13818-3 Table B.2 LSF (sblimit = 30)
static const layer2decoder::AllocationTable kAllocTableLSF = {
    30,
    { 4,4,4,4, 3,3,3,3,3,3,3, 2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2, 0,0 },
    {
        kRow4Bit_LSF, kRow4Bit_LSF, kRow4Bit_LSF, kRow4Bit_LSF,
        kRow3Bit_LSF, kRow3Bit_LSF, kRow3Bit_LSF, kRow3Bit_LSF,
        kRow3Bit_LSF, kRow3Bit_LSF, kRow3Bit_LSF,
        kRow2Bit_LSF, kRow2Bit_LSF, kRow2Bit_LSF, kRow2Bit_LSF, kRow2Bit_LSF,
        kRow2Bit_LSF, kRow2Bit_LSF, kRow2Bit_LSF, kRow2Bit_LSF, kRow2Bit_LSF,
        kRow2Bit_LSF, kRow2Bit_LSF, kRow2Bit_LSF, kRow2Bit_LSF, kRow2Bit_LSF,
        kRow2Bit_LSF, kRow2Bit_LSF, kRow2Bit_LSF, kRow2Bit_LSF,
        kRowUnused, kRowUnused
    }
};

// MPEG-1 Layer II bitrate table (kbps) indexed by bitrate_index 1..14.
static const uint32_t kLayer2BitratesKbps[15] = {
    0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384
};

static void unpackTriplet(uint32_t code, uint32_t steps, int32_t out[3])
{
    // Grouped codewords pack 3 base-steps samples as: code = s0 + steps*s1 + steps^2*s2.
    // Mod/div pulls them back out in order.
    out[0] = static_cast<int32_t>(code % steps);
    code /= steps;
    out[1] = static_cast<int32_t>(code % steps);
    code /= steps;
    out[2] = static_cast<int32_t>(code % steps);
}

layer2decoder::layer2decoder()
    : m_Bound(0),
      m_Sblimit(0),
      m_Channels(0),
      m_ActiveTable(nullptr)
{
    reset();
}

void layer2decoder::reset(void)
{
    if (m_filter[0])
    {
        m_filter[0]->reset();
    }
    if (m_filter[1])
    {
        m_filter[1]->reset();
    }

    std::memset(m_BitAllocation, 0, sizeof(m_BitAllocation));
    std::memset(m_SCFSI, 0, sizeof(m_SCFSI));
    std::memset(m_Scalefactor, 0, sizeof(m_Scalefactor));
    std::memset(m_Sample, 0, sizeof(m_Sample));
    std::memset(m_Subband, 0, sizeof(m_Subband));
}

const layer2decoder::AllocationTable *layer2decoder::selectAllocationTable(const Frame &frame)
{
    if (frame.header.MpegVersion != MPEG1)
    {
        return &kAllocTableLSF;
    }

    // WTF #2: Table B.2 headers list bitrates PER CHANNEL, not total frame bitrate.
    // Stereo/dual/joint frames have to divide total kbps by 2 before picking B.2a-B.2d.
    uint32_t brIdx = frame.header.BitrateIndex;
    if (brIdx == 0 || brIdx >= 15)
    {
        return nullptr;
    }

    uint32_t totalKbps = kLayer2BitratesKbps[brIdx];
    uint32_t perChKbps = totalKbps;
    if (frame.header.Channels == 2)
    {
        perChKbps = totalKbps / 2;
    }

    // SampleRateIndex: 0 = 44.1kHz, 1 = 48kHz, 2 = 32kHz
    uint32_t fsIdx = frame.header.SampleRateIndex;
    if (fsIdx > 2)
    {
        return nullptr;
    }

    if (perChKbps <= 48)
    {
        if (fsIdx == 2)
        {
            return &kAllocTableB2d;
        }
        return &kAllocTableB2c;
    }
    if (perChKbps <= 80)
    {
        return &kAllocTableB2a;
    }
    if (fsIdx == 1)
    {
        return &kAllocTableB2a;
    }
    return &kAllocTableB2b;
}

const layer2decoder::QuantClass *layer2decoder::findQuantClass(uint16_t steps)
{
    for (size_t i = 0; i < sizeof(s_QuantClasses) / sizeof(s_QuantClasses[0]); i++)
    {
        if (s_QuantClasses[i].steps == steps)
        {
            return &s_QuantClasses[i];
        }
    }
    return nullptr;
}

bool layer2decoder::decodeBitAlloc(const Frame &frame)
{
    (void)frame;

    for (uint32_t sb = 0; sb < m_Sblimit; sb++)
    {
        uint8_t nbal = m_ActiveTable->nbal[sb];
        for (uint8_t ch = 0; ch < m_Channels; ch++)
        {
            uint16_t alloc = 0;
            if (nbal > 0)
            {
                alloc = bs.getbits(nbal);
            }

            const AllocEntry &entry = m_ActiveTable->rows[sb][alloc];
            if (!entry.valid)
            {
                return false;
            }

            m_BitAllocation[ch][sb] = alloc;
        }
    }
    return true;
}

bool layer2decoder::decodeBitAllocIStereo(const Frame &frame)
{
    (void)frame;

    // Below m_Bound: normal independent stereo allocations for left and right.
    for (uint32_t sb = 0; sb < m_Bound; sb++)
    {
        uint8_t nbal = m_ActiveTable->nbal[sb];
        for (uint8_t ch = 0; ch < 2; ch++)
        {
            uint16_t alloc = 0;
            if (nbal > 0)
            {
                alloc = bs.getbits(nbal);
            }

            const AllocEntry &entry = m_ActiveTable->rows[sb][alloc];
            if (!entry.valid)
            {
                return false;
            }

            m_BitAllocation[ch][sb] = alloc;
        }
    }

    // WTF #3: From m_Bound to sblimit, the bitstream only packs ONE allocation value
    // for the subband; both channels share that quantizer choice.
    for (uint32_t sb = m_Bound; sb < m_Sblimit; sb++)
    {
        uint8_t nbal = m_ActiveTable->nbal[sb];
        uint16_t alloc = 0;
        if (nbal > 0)
        {
            alloc = bs.getbits(nbal);
        }

        const AllocEntry &entry = m_ActiveTable->rows[sb][alloc];
        if (!entry.valid)
        {
            return false;
        }

        m_BitAllocation[0][sb] = alloc;
        m_BitAllocation[1][sb] = alloc;
    }

    return true;
}

bool layer2decoder::decodeScalefactors(const Frame &frame)
{
    (void)frame;

    // Pass 1: read the 2-bit scfsi selector for every active channel/subband.
    for (uint32_t sb = 0; sb < m_Sblimit; sb++)
    {
        for (uint8_t ch = 0; ch < m_Channels; ch++)
        {
            uint16_t alloc = m_BitAllocation[ch][sb];
            const AllocEntry &entry = m_ActiveTable->rows[sb][alloc];
            if (entry.steps != 0)
            {
                m_SCFSI[ch][sb] = bs.getbits(2);
            }
            else
            {
                m_SCFSI[ch][sb] = 0;
                m_Scalefactor[ch][sb][0] = 0;
                m_Scalefactor[ch][sb][1] = 0;
                m_Scalefactor[ch][sb][2] = 0;
            }
        }
    }

    // Pass 2: read 1, 2, or 3 6-bit scale factors per active channel/subband and
    // expand them into [3] (one per 12-sample part) so dequantize doesn't branch on scfsi.
    for (uint32_t sb = 0; sb < m_Sblimit; sb++)
    {
        for (uint8_t ch = 0; ch < m_Channels; ch++)
        {
            const AllocEntry &entry = m_ActiveTable->rows[sb][m_BitAllocation[ch][sb]];
            if (entry.steps == 0)
            {
                continue;
            }

            uint8_t sf0 = 0;
            uint8_t sf1 = 0;
            uint8_t sf2 = 0;

            if (m_SCFSI[ch][sb] == 0)
            {
                sf0 = bs.getbits(6);
                sf1 = bs.getbits(6);
                sf2 = bs.getbits(6);
            }
            else if (m_SCFSI[ch][sb] == 1)
            {
                sf0 = bs.getbits(6);
                sf1 = sf0;
                sf2 = bs.getbits(6);
            }
            else if (m_SCFSI[ch][sb] == 2)
            {
                sf0 = bs.getbits(6);
                sf1 = sf0;
                sf2 = sf0;
            }
            else // scfsi == 3: part 0 gets sf0, parts 1 & 2 share sf1
            {
                sf0 = bs.getbits(6);
                sf1 = bs.getbits(6);
                sf2 = sf1;
            }

            m_Scalefactor[ch][sb][0] = sf0;
            m_Scalefactor[ch][sb][1] = sf1;
            m_Scalefactor[ch][sb][2] = sf2;
        }
    }

    return true;
}

bool layer2decoder::loadSamples(const Frame &frame)
{
    (void)frame;

    for (uint32_t gr = 0; gr < 12; gr++)
    {
        uint32_t slotBase = gr * 3;
        for (uint32_t sb = 0; sb < m_Sblimit; sb++)
        {
            for (uint8_t ch = 0; ch < m_Channels; ch++)
            {
                const AllocEntry &entry = m_ActiveTable->rows[sb][m_BitAllocation[ch][sb]];
                if (entry.steps == 0)
                {
                    m_Sample[ch][slotBase + 0][sb] = 0;
                    m_Sample[ch][slotBase + 1][sb] = 0;
                    m_Sample[ch][slotBase + 2][sb] = 0;
                    continue;
                }

                const QuantClass *qc = findQuantClass(entry.steps);
                if (!qc)
                {
                    return false;
                }

                if (qc->grouped)
                {
                    uint32_t code = bs.getbits(qc->bitsPerCode);
                    int32_t unpacked[3];
                    unpackTriplet(code, qc->steps, unpacked);
                    m_Sample[ch][slotBase + 0][sb] = unpacked[0];
                    m_Sample[ch][slotBase + 1][sb] = unpacked[1];
                    m_Sample[ch][slotBase + 2][sb] = unpacked[2];
                }
                else
                {
                    for (uint32_t s = 0; s < 3; s++)
                    {
                        m_Sample[ch][slotBase + s][sb] = static_cast<int32_t>(bs.getbits(qc->bitsPerCode));
                    }
                }
            }
        }
    }

    return true;
}

bool layer2decoder::loadSamplesIStereo(const Frame &frame)
{
    (void)frame;

    for (uint32_t gr = 0; gr < 12; gr++)
    {
        uint32_t slotBase = gr * 3;

        // Independent stereo subbands below m_Bound.
        for (uint32_t sb = 0; sb < m_Bound; sb++)
        {
            for (uint8_t ch = 0; ch < 2; ch++)
            {
                const AllocEntry &entry = m_ActiveTable->rows[sb][m_BitAllocation[ch][sb]];
                if (entry.steps == 0)
                {
                    m_Sample[ch][slotBase + 0][sb] = 0;
                    m_Sample[ch][slotBase + 1][sb] = 0;
                    m_Sample[ch][slotBase + 2][sb] = 0;
                    continue;
                }

                const QuantClass *qc = findQuantClass(entry.steps);
                if (!qc)
                {
                    return false;
                }

                if (qc->grouped)
                {
                    uint32_t code = bs.getbits(qc->bitsPerCode);
                    int32_t unpacked[3];
                    unpackTriplet(code, qc->steps, unpacked);
                    m_Sample[ch][slotBase + 0][sb] = unpacked[0];
                    m_Sample[ch][slotBase + 1][sb] = unpacked[1];
                    m_Sample[ch][slotBase + 2][sb] = unpacked[2];
                }
                else
                {
                    for (uint32_t s = 0; s < 3; s++)
                    {
                        m_Sample[ch][slotBase + s][sb] = static_cast<int32_t>(bs.getbits(qc->bitsPerCode));
                    }
                }
            }
        }

        // Intensity stereo subbands: one codeword in the stream, duplicated to L & R.
        // Each channel still kept its own scalefactor(s) from decodeScalefactors().
        for (uint32_t sb = m_Bound; sb < m_Sblimit; sb++)
        {
            const AllocEntry &entry = m_ActiveTable->rows[sb][m_BitAllocation[0][sb]];
            if (entry.steps == 0)
            {
                for (uint32_t s = 0; s < 3; s++)
                {
                    m_Sample[0][slotBase + s][sb] = 0;
                    m_Sample[1][slotBase + s][sb] = 0;
                }
                continue;
            }

            const QuantClass *qc = findQuantClass(entry.steps);
            if (!qc)
            {
                return false;
            }

            if (qc->grouped)
            {
                uint32_t code = bs.getbits(qc->bitsPerCode);
                int32_t unpacked[3];
                unpackTriplet(code, qc->steps, unpacked);

                for (uint32_t s = 0; s < 3; s++)
                {
                    m_Sample[0][slotBase + s][sb] = unpacked[s];
                    m_Sample[1][slotBase + s][sb] = unpacked[s];
                }
            }
            else
            {
                for (uint32_t s = 0; s < 3; s++)
                {
                    int32_t val = static_cast<int32_t>(bs.getbits(qc->bitsPerCode));
                    m_Sample[0][slotBase + s][sb] = val;
                    m_Sample[1][slotBase + s][sb] = val;
                }
            }
        }
    }

    return true;
}

void layer2decoder::dequantize(const Frame &frame)
{
    (void)frame;
    std::memset(m_Subband, 0, sizeof(m_Subband));

    for (uint8_t ch = 0; ch < m_Channels; ch++)
    {
        for (uint32_t sb = 0; sb < m_Sblimit; sb++)
        {
            const AllocEntry &entry = m_ActiveTable->rows[sb][m_BitAllocation[ch][sb]];
            if (entry.steps == 0)
            {
                continue;
            }

            const QuantClass *qc = findQuantClass(entry.steps);
            if (!qc)
            {
                continue;
            }

            // ISO 2.4.3.3.4: invert the MSB of the nb-bit sample and treat it as a
            // two's-complement fraction where MSB = -1. For an unsigned nb-bit code,
            // inverting the MSB and sign-extending is identical to (raw - 2^(nb-1)).
            int32_t half = 1 << (qc->bitsPerSample - 1);
            float invHalf = 1.0f / static_cast<float>(half);

            for (uint32_t slot = 0; slot < 36; slot++)
            {
                uint32_t part = slot / 12;
                float sf = s_ScaleFactorTable[m_Scalefactor[ch][sb][part] & 63];

                int32_t signedSample = m_Sample[ch][slot][sb] - half;
                float sThreePrime = static_cast<float>(signedSample) * invHalf;
                m_Subband[ch][slot][sb] = qc->c * (sThreePrime + qc->d) * sf;
            }
        }
    }
}

uint32_t layer2decoder::processFrame(float *toHere, const Frame &frame)
{
    if (!m_filter[0])
    {
        return 0;
    }
    if (frame.header.Channels == 2 && !m_filter[1])
    {
        return 0;
    }

    m_Channels = frame.header.Channels;
    m_ActiveTable = selectAllocationTable(frame);
    if (!m_ActiveTable)
    {
        return 0;
    }

    m_Sblimit = m_ActiveTable->sblimit;
    if (frame.header.Mode == MODE_JOINT_STEREO)
    {
        m_Bound = (frame.header.Mode_Extension + 1) * 4;
    }
    else
    {
        m_Bound = m_Sblimit;
    }
    if (m_Bound > m_Sblimit)
    {
        m_Bound = m_Sblimit;
    }

    bs.load(frame.frameData, frame.frameDataSize);

    bool ok = false;
    if (frame.header.Mode == MODE_JOINT_STEREO)
    {
        ok = decodeBitAllocIStereo(frame);
    }
    else
    {
        ok = decodeBitAlloc(frame);
    }
    if (!ok)
    {
        return 0;
    }

    if (!decodeScalefactors(frame))
    {
        return 0;
    }

    if (frame.header.Mode == MODE_JOINT_STEREO)
    {
        ok = loadSamplesIStereo(frame);
    }
    else
    {
        ok = loadSamples(frame);
    }
    if (!ok)
    {
        return 0;
    }

    dequantize(frame);

    float *dst = toHere;
    if (m_Channels == 1)
    {
        for (uint32_t slot = 0; slot < 36; slot++)
        {
            m_filter[0]->performSynthesis(&m_Subband[0][slot][0], dst, 1);
            dst += 32;
        }
    }
    else
    {
        for (uint32_t slot = 0; slot < 36; slot++)
        {
            m_filter[0]->performSynthesis(&m_Subband[0][slot][0], dst, 2);
            m_filter[1]->performSynthesis(&m_Subband[1][slot][0], dst + 1, 2);
            dst += 64;
        }
    }

    return 36 * 32;
}
