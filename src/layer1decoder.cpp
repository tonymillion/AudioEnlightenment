// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include "layer1decoder.h"

/*
audio_data()
{
    if (mode == single_channel)
    {
        for (sb = 0; sb < 32; sb++)
            allocation[sb] //4 bits uimsbf 

        for (sb = 0; sb < 32; sb++) 
            if (allocation[sb] != 0)
                scalefactor[sb] //6 bits uimsbf 

        for (s = 0; s < 12; s++) 
            for (sb = 0; sb < 32; sb++) 
                if (allocation[sb] != 0)
                    sample[sb][s] //2..15 bits uimsbf
    }

    if (mode == stereo) || (mode == dual_channel)
    {
        for (sb = 0; sb < 32; sb++)
            for (ch = 0; ch < 2; ch++)
                allocation[ch][sb] 4 bits bsmsbf 

        for (sb = 0; sb < 32; sb++) 
            for (ch = 0; ch < 2; ch++) 
                if (allocation[ch][sb] != 0)
                    scalefactor[ch][sb] // 6 bits uimsbf 

        for (s = 0; s < 12; s++) 
            for (sb = 0; sb < 32; sb++) 
                for (ch = 0; ch < 2; ch++) 
                    if (allocation[ch][sb] != 0)
                        sample[ch][sb][s] //2..15 bits uimsbf
    }

    if (mode == intensity_stereo)
    {
        for (sb = 0; sb < bound; sb++)
            for (ch = 0; ch < 2; ch++)
                allocation[ch][sb] 4 bits uimsbf 

        for (sb = bound; sb < 32; sb++)
            allocation[sb] //4 bits uimsbf 

        for (sb = 0; sb < bound; sb++) 
            for (ch = 0; ch < 2; ch++)
                if (allocation[ch][sb] != 0)
                    scalefactor[ch][sb] //6 bits uimsbf 
        for (sb = bound; sb < 32; sb++) 
            for (ch = 0; ch < 2; ch++) 
                if (allocation[sb] != 0)
                    scalefactor[ch][sb] //6 bits uimsbf 
        for (s = 0; s < 12; s++)
        {
            for (sb = 0; sb < bound; sb++)
                for (ch = 0; ch < 2; ch++)
                    if (allocation[ch][sb] != 0)
                        sample[ch][sb][s] //2..15 bits uimsbf 
            for (sb = bound; sb < 32; sb++) 
                if (allocation[sb] != 0)
                    sample[sb][s] //2..15 bits uimsbf
        }
    }
}
*/

const float layer1decoder::s_ScaleFactorTable[64] = {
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

static inline float dequantizeLayer1Sample(int32_t rawSample, uint16_t alloc, float scaleFactor)
{
    if (alloc == 0)
        return 0.0f;

    int nb = alloc + 1;
    int levels = 1 << nb;
    int half = 1 << (nb - 1);

    // ISO/IEC 11172-3 Layer I sample reconstruction:
    // s'' = (2^n / (2^n - 1)) * (s''' + 1 / 2^(n-1))
    // where s''' has inverted MSB in [-1, 1 - 2^(1-n)]
    int32_t signedCentered = (rawSample ^ half) - half;
    float fHalf = (float)half;
    float sThreePrime = (float)signedCentered / fHalf;
    float sTwoPrime = ((float)levels / (float)(levels - 1)) * (sThreePrime + (1.0f / fHalf));

    return sTwoPrime * scaleFactor;
}

void layer1decoder::reset(void)
{
    if (m_filter[0])
        m_filter[0]->reset();
    if (m_filter[1])
        m_filter[1]->reset();
}

uint32_t layer1decoder::processFrame(float *toHere, const Frame &frame)
{
    if (!m_filter[0] || (frame.header.Channels == 2 && !m_filter[1]))
        return 0;

    m_Channels = frame.header.Channels;
    // ok so m_Bound contains the maximum band that we loop to, normally this is 32, 
    //but if we are in joint stereo mode, then its the limit of the actual samples
    // its defined by mode_ext (its basically mode_ext + 1 * 4)
    // in binary mode_extension:
    // 00 = subband 4 and up
    // 01 = subband 8 and up
    // 10 = subband 12 and up
    // 11 = subband 16 and up
    // basically the allocation and sample for subband is only read ONCE and duplicated into each channel (its stereo after all)
    // except the scalefactor - that is present for each channel any time allocation is != 0
    m_Bound = (frame.header.Mode == MODE_JOINT_STEREO) ? ((frame.header.Mode_Extension + 1) * 4) : 32;

    bs.load(frame.frameData, frame.frameDataSize);

    if(frame.header.Mode != MODE_JOINT_STEREO)
    {
        // first read the allocations
        // its 32 subbands, 4 bits per channel (so two reads per subband for stereo)
        for(int sb=0; sb < 32; sb++)
        {
            for(int ch=0; ch < m_Channels; ch++)
            {
                 uint16_t alloc = bs.getbits(4);
                if (alloc == 15)
                    return 0; // invalid allocation
                allocation[ch][sb] = alloc;
            }
        }

        for(int sb=0; sb < 32; sb++)
        {
            for(int ch=0; ch < m_Channels; ch++)
            {
                if(allocation[ch][sb] != 0)
                {
                    scalefactor[ch][sb] = bs.getbits(6);
                }
                else
                {
                    scalefactor[ch][sb] = 0;
                }
            }
        }

        // ok for each of the 12 blocks, 
        // read the samples for each subband, 
        // for each channel 
        // so 0...11 then 0...31 then 0...1 (left and right)
        for(int s=0; s < 12; s++)
        {
            for(int sb=0; sb < 32; sb++)
            {
                for(int ch=0; ch < m_Channels; ch++)
                {
                    if(allocation[ch][sb] != 0)
                    {
                        uint16_t numBits = allocation[ch][sb] + 1;
                        isample[ch][sb][s] = bs.getbits(numBits);
                    }
                    else
                    {
                        isample[ch][sb][s] = 0;
                    }
                }
            }
        }
    }
    else
    {
        uint32_t sb=0;
        // UGH Shitty intensity stereo mode
        ///////////////////////////////////////////////////////////////////////////
        ///////////////////////////////////////////////////////////////////////////
        // its m_Bound subbands, 4 bits per channel (so two reads per subband for stereo)
        for(sb=0; sb < m_Bound; sb++)
        {
            for(int ch=0; ch < m_Channels; ch++)
            {
                 uint16_t alloc = bs.getbits(4);
                if (alloc == 15)
                    return 0; // invalid allocation

                allocation[ch][sb] = alloc;
            }
        }
        // read the rest of the allocations and copy them to BOTH channels
        while(sb < 32)
        {
            uint16_t alloc = bs.getbits(4);
            if (alloc == 15)
                return 0; // invalid allocation

            allocation[0][sb] = alloc;
            allocation[1][sb] = alloc;
            sb++;
        }

        ///////////////////////////////////////////////////////////////////////////
        ///////////////////////////////////////////////////////////////////////////
        // read the scalefactors in stereo where allocation[channel] != 0
        for(sb=0; sb < m_Bound; sb++)
        {
            for(int ch=0; ch < m_Channels; ch++)
            {
                if(allocation[ch][sb] != 0)
                {
                    scalefactor[ch][sb] = bs.getbits(6);
                }
                else
                {
                    scalefactor[ch][sb] = 0;
                }
            }
        }
        // ok for the rest we read 6 bits for each channel when allocation[channel] != 0
        while(sb < 32)
        {
            if(allocation[0][sb] != 0)
            {
                scalefactor[0][sb] = bs.getbits(6);
                scalefactor[1][sb] = bs.getbits(6);
            }
            else
            {
                scalefactor[0][sb] = 0;
                scalefactor[1][sb] = 0;
            }
            sb++;
        }

        ///////////////////////////////////////////////////////////////////////////
        ///////////////////////////////////////////////////////////////////////////
        // finally read the samples for each of the 12 blocks,
        // up to m_bound we have one sample per band per channel, after that we have one sample per band for both channels
        for(int s=0; s < 12; s++)
        {
            for(sb=0; sb < m_Bound; sb++)
            {
                for(int ch=0; ch < m_Channels; ch++)
                {
                    if(allocation[ch][sb] != 0)
                    {
                        uint16_t numBits = allocation[ch][sb] + 1;
                        isample[ch][sb][s] = bs.getbits(numBits);
                    }
                    else
                    {
                        isample[ch][sb][s] = 0;
                    }
                }
            }
            while(sb < 32)
            {
                if(allocation[0][sb] != 0)
                {
                    uint16_t numBits = allocation[0][sb] + 1;
                    isample[0][sb][s] = bs.getbits(numBits);
                    isample[1][sb][s] = isample[0][sb][s];
                }
                else
                {
                    isample[0][sb][s] = 0;
                    isample[1][sb][s] = 0;
                }
                sb++;
            }
        }
    }

    // Single unified dequantization pass across all modes
    for (int s = 0; s < 12; s++)
    {
        for (int sb = 0; sb < 32; sb++)
        {
            for (int ch = 0; ch < m_Channels; ch++)
            {
                uint16_t alloc = allocation[ch][sb];
                if (alloc != 0)
                {
                    float sf = s_ScaleFactorTable[scalefactor[ch][sb] & 63];
                    fsample[ch][s][sb] = dequantizeLayer1Sample(isample[ch][sb][s], alloc, sf);
                }
                else
                {
                    fsample[ch][s][sb] = 0.0f;
                }
            }
        }
    }

    float *dst = toHere;
    if (m_Channels == 1)
    {
        for (int s = 0; s < 12; s++)
        {
            m_filter[0]->performSynthesis(&fsample[0][s][0], dst, 1);
            dst += 32;
        }
    }
    else
    {
        for (int s = 0; s < 12; s++)
        {
            m_filter[0]->performSynthesis(&fsample[0][s][0], dst, 2);
            m_filter[1]->performSynthesis(&fsample[1][s][0], dst + 1, 2);
            dst += 64;
        }
    }

    return 12 * 32;
}
