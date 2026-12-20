// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include <math.h>
#include <stdlib.h>
#include <stdio.h>

#include "layer3decoderv2.h"
#include "huffman.h"

#define PI      (3.1415926535897932384626433832795)
#define PI12    (0.2617993877991494365385536152732)
#define PI18    (0.17453292519943295769236907684886)
#define PI36    (0.0872664625997164788461845384244)

#define SQRT2   (1.4142135623730950488016887242097)
#define INV_SQRT2 (0.7071067811865475244016887242097f)


bool layer3decoderv2::ReadHuffman(uint32_t ch, uint32_t gr, const SideInfo & si)
{
    uint32_t index = 0;
    uint32_t Part23End;
    uint32_t Region1;
    uint32_t Region2;
    bool success = true;

    const GranuleInfo & gi = si.grinf[gr][ch];

    // quick return if we have an empty frame!
    if (gi.Part23Length == 0)
    {
        for (index = 0; index < 576; index++)
        {
            is[ch][index] = 0;
        }

        m_NonZero[ch] = 0;
        return true;
    }

    Part23End = m_Part2Start[ch] + gi.Part23Length;

    if (m_MpegVer == MPEG1)
    {
        m_MixedBandLimit[ch] = sfBandIndex[m_MpegVer][m_SampleFrequency].Long[8];
    }
    else
    {
        m_MixedBandLimit[ch] = sfBandIndex[m_MpegVer][m_SampleFrequency].Long[6];
    }

    if (gi.WindowSwitchingFlag)
    {
        if (gi.BlockType == BLOCKTYPE_3WIN)
        {
            if (gi.MixedBlockFlag && m_MpegVer != MPEG1)
            {
                Region1 = m_MixedBandLimit[ch] +
                          2 * (sfBandIndex[m_MpegVer][m_SampleFrequency].Short[4] -
                               sfBandIndex[m_MpegVer][m_SampleFrequency].Short[3]);
            }
            else
            {
                Region1 = m_MixedBandLimit[ch];
            }
        }
        else
        {
            // Start (1) or Stop (3) block: region0_count = 7 -> Long[8]
            Region1 = sfBandIndex[m_MpegVer][m_SampleFrequency].Long[8];
        }
        Region2 = 576;
    }
    else
    {
        uint32_t r1Idx = gi.Region0Count + 1;
        uint32_t r2Idx = gi.Region0Count + gi.Region1Count + 2;
        if (r1Idx > 22) r1Idx = 22;
        if (r2Idx > 22) r2Idx = 22;
        Region1 = sfBandIndex[m_MpegVer][m_SampleFrequency].Long[r1Idx];
        Region2 = sfBandIndex[m_MpegVer][m_SampleFrequency].Long[r2Idx];
    }

    uint32_t bigValuesEnd = gi.BigValues * 2;
    if (bigValuesEnd > 576)
    {
        bigValuesEnd = 576;
    }

    const uint32_t r0End = (bigValuesEnd < Region1) ? bigValuesEnd : Region1;
    const uint32_t r1End = (bigValuesEnd < Region2) ? bigValuesEnd : Region2;

    BitCache64 bc;
    bc.init(br);

    if (r0End > 0)
    {
        uint32_t pairs = r0End >> 1;
        if (!HuffmanDecodeRegion2v2(gi.TableSelect[0], &is[ch][0], pairs, bc))
        {
            success = false;
            index = 0;
            goto quick_return;
        }
        index = r0End;
    }

    if (r1End > index)
    {
        uint32_t pairs = (r1End - index) >> 1;
        if (!HuffmanDecodeRegion2v2(gi.TableSelect[1], &is[ch][index], pairs, bc))
        {
            success = false;
            index = 0;
            goto quick_return;
        }
        index = r1End;
    }

    if (bigValuesEnd > index)
    {
        uint32_t pairs = (bigValuesEnd - index) >> 1;
        if (!HuffmanDecodeRegion2v2(gi.TableSelect[2], &is[ch][index], pairs, bc))
        {
            success = false;
            index = 0;
            goto quick_return;
        }
        index = bigValuesEnd;
    }

    HuffmanDecodeCount1v2(gi.Count1Table_Select, &is[ch][index], index, Part23End, bc);

quick_return:
    bc.sync(br);
    m_NonZero[ch] = index;

    for (; index < 576; index++)
    {
        is[ch][index] = 0;
    }

    return success;
}

void layer3decoderv2::DequantizeSample(uint32_t ch, uint32_t gr, const SideInfo & si)
{
    static const int pretab[22] = { 0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,2,2,3,3,3,2,0 };

    alignas(64) static constexpr float kSmallPow43[32] = {
         0.00000000f,  1.00000000f,  2.51984210f,  4.32674871f,
         6.34960421f,  8.54987973f, 10.90272356f, 13.39051828f,
        16.00000000f, 18.72075441f, 21.54434690f, 24.46378100f,
        27.47314182f, 30.56735094f, 33.74199170f, 36.99318111f,
        40.31747360f, 43.71178704f, 47.17334510f, 50.69963133f,
        54.28835233f, 57.93740770f, 61.64486527f, 65.40894054f,
        69.22797937f, 73.10044346f, 77.02489778f, 81.00000000f,
        85.02449121f, 89.09718794f, 93.21697518f, 97.38280022f
    };

    const GranuleInfo & gi = si.grinf[gr][ch];
    const uint32_t nonZero = m_NonZero[ch];

    const int32_t * __restrict src = is[ch];
    float * __restrict dst = xr[ch];
    const float * __restrict pow43 = Pow43Table;

    if (nonZero == 0)
    {
        for (uint32_t i = 0; i < 576; i++)
        {
            dst[i] = 0.0f;
        }
        return;
    }

    auto dequantBand = [&](uint32_t start, uint32_t end, float txr)
    {
        const float negTxr = -txr;
        for (uint32_t i = start; i < end; i++)
        {
            const int32_t s = src[i];
            const uint32_t mag = (uint32_t)(s < 0 ? -s : s);
            const float p = (mag < 32u) ? kSmallPow43[mag]
                                        : pow43[(mag > 8206u) ? 8206u : mag];
            const float scale = (s < 0) ? negTxr : txr;
            dst[i] = scale * p;
        }
    };

    const float globscale = GainTable[gi.GlobalGain];
    const uint32_t scaleMult = 1u + gi.ScalefacScale;
    const uint32_t preFlag = m_PreFlag[gr][ch];
    const SBI & sbi = sfBandIndex[m_MpegVer][m_SampleFrequency];

    uint32_t index = 0;

    if (gi.WindowSwitchingFlag && gi.BlockType == BLOCKTYPE_3WIN)
    {
        int startband = 0;

        if (gi.MixedBlockFlag)
        {
            const int endblock = (m_MpegVer == MPEG1) ? 8 : 6;
            const uint32_t * sfLong = Scalefac_Long[gr][ch];

            for (int sfb = 0; sfb < endblock; sfb++)
            {
                const uint32_t sfbEnd = sbi.Long[sfb + 1];
                const uint32_t bandEnd = (sfbEnd < nonZero) ? sfbEnd : nonZero;
                const float txr = globscale * PowerTableMinus05[scaleMult * (sfLong[sfb] + (preFlag * pretab[sfb]))];

                dequantBand(index, bandEnd, txr);
                index = bandEnd;

                if (index >= nonZero)
                {
                    break;
                }
            }

            startband = 3;
        }

        if (index < nonZero)
        {
            for (int sfb = startband; sfb < 13; sfb++)
            {
                const uint32_t windowsize = (uint32_t)(sbi.Short[sfb + 1] - sbi.Short[sfb]);
                const uint32_t * sfShort = Scalefac_Short[gr][ch][sfb];

                for (int window = 0; window < 3; window++)
                {
                    const uint32_t sfbEnd = index + windowsize;
                    const uint32_t bandEnd = (sfbEnd < nonZero) ? sfbEnd : nonZero;
                    const float txr = globscale * PowerTableMinus2[gi.SubblockGain[window]] *
                                                  PowerTableMinus05[scaleMult * sfShort[window]];

                    dequantBand(index, bandEnd, txr);
                    index = bandEnd;

                    if (index >= nonZero)
                    {
                        break;
                    }
                }

                if (index >= nonZero)
                {
                    break;
                }
            }
        }
    }
    else
    {
        const uint32_t * sfLong = Scalefac_Long[gr][ch];

        for (int sfb = 0; sfb < 22; sfb++)
        {
            const uint32_t sfbEnd = sbi.Long[sfb + 1];
            const uint32_t bandEnd = (sfbEnd < nonZero) ? sfbEnd : nonZero;
            const float txr = globscale * PowerTableMinus05[scaleMult * (sfLong[sfb] + (preFlag * pretab[sfb]))];

            dequantBand(index, bandEnd, txr);
            index = bandEnd;

            if (index >= nonZero)
            {
                break;
            }
        }
    }

    while (index < 576)
    {
        dst[index] = 0.0f;
        index++;
    }
}

void layer3decoderv2::IMDCTv2(float * __restrict in, float * __restrict out, uint32_t block_type)
{
    alignas(16) float tmp[18];

    if (block_type == 2)
    {
        for (int i = 0; i < 36; i++)
        {
            out[i] = 0.0f;
        }

        const float * __restrict st = ShortTwiddles;
        uint32_t six_i = 6;

        for (uint32_t window = 0; window < 3; window++)
        {
            float * __restrict w = &in[window];

            w[15] += w[12];
            w[12] += w[9];
            w[9]  += w[6];
            w[6]  += w[3];
            w[3]  += w[0];

            w[15] += w[9];
            w[9]  += w[3];

            float sum2 = w[6] * st[0];
            float sum  = w[0] + w[12] * st[1];

            tmp[1] = w[0] - w[12];
            tmp[0] = sum + sum2;
            tmp[2] = sum - sum2;

            sum2 = w[9] * st[0];
            sum  = w[3] + w[15] * st[1];

            tmp[4] = w[3] - w[15];
            tmp[5] = sum + sum2;
            tmp[3] = sum - sum2;

            tmp[3] *= st[2];
            tmp[4] *= st[3];
            tmp[5] *= st[4];

            float save = tmp[0];
            tmp[0] += tmp[5];
            tmp[5]  = save - tmp[5];

            save = tmp[1];
            tmp[1] += tmp[4];
            tmp[4]  = save - tmp[4];

            save = tmp[2];
            tmp[2] += tmp[3];
            tmp[3]  = save - tmp[3];

            tmp[0] *= st[5];
            tmp[1] *= st[6];
            tmp[2] *= st[7];
            tmp[3] *= st[8];
            tmp[4] *= st[9];
            tmp[5] *= st[10];

            tmp[6]  = -tmp[2] * st[15];
            tmp[7]  = -tmp[1] * st[13];
            tmp[8]  = -tmp[0] * st[11];
            tmp[9]  = -tmp[0] * st[12];
            tmp[10] = -tmp[1] * st[14];
            tmp[11] = -tmp[2] * st[16];

            tmp[0]  =  tmp[3];
            tmp[1]  =  tmp[4] * st[17];
            tmp[2]  =  tmp[5] * st[18];

            tmp[3]  = -tmp[5] * st[19];
            tmp[4]  = -tmp[4] * st[20];
            tmp[5]  = -tmp[0] * st[21];

            tmp[0] *= st[22];

            float * __restrict o = &out[six_i];
            for (int k = 0; k < 12; k++)
            {
                o[k] += tmp[k];
            }

            six_i += 6;
        }
    }
    else
    {
        in[17] += in[16];
        in[16] += in[15];
        in[15] += in[14];
        in[14] += in[13];
        in[13] += in[12];
        in[12] += in[11];
        in[11] += in[10];
        in[10] += in[9];
        in[9]  += in[8];
        in[8]  += in[7];
        in[7]  += in[6];
        in[6]  += in[5];
        in[5]  += in[4];
        in[4]  += in[3];
        in[3]  += in[2];
        in[2]  += in[1];
        in[1]  += in[0];

        in[17] += in[15];
        in[15] += in[13];
        in[13] += in[11];
        in[11] += in[9];
        in[9]  += in[7];
        in[7]  += in[5];
        in[5]  += in[3];
        in[3]  += in[1];

        const float * __restrict table = IMDCT9x8Table;
        for (uint32_t i = 0; i < 9; i++)
        {
            const float * __restrict row = table + i * 8;
            float sum  = in[0];
            float sum2 = in[1];

            sum  += in[2]  * row[0];
            sum2 += in[3]  * row[0];
            sum  += in[4]  * row[1];
            sum2 += in[5]  * row[1];
            sum  += in[6]  * row[2];
            sum2 += in[7]  * row[2];
            sum  += in[8]  * row[3];
            sum2 += in[9]  * row[3];
            sum  += in[10] * row[4];
            sum2 += in[11] * row[4];
            sum  += in[12] * row[5];
            sum2 += in[13] * row[5];
            sum  += in[14] * row[6];
            sum2 += in[15] * row[6];
            sum  += in[16] * row[7];
            sum2 += in[17] * row[7];

            tmp[i]      = sum;
            tmp[17 - i] = sum2;
        }

        const float * __restrict nt = NormalTwiddles;
        tmp[9]  *= nt[0];
        tmp[10] *= nt[1];
        tmp[11] *= nt[2];
        tmp[12] *= nt[3];
        tmp[13] *= nt[4];
        tmp[14] *= nt[5];
        tmp[15] *= nt[6];
        tmp[16] *= nt[7];
        tmp[17] *= nt[8];

        for (uint32_t i = 0; i < 9; i++)
        {
            float save   = tmp[i];
            tmp[i]      += tmp[17 - i];
            tmp[17 - i]  = save - tmp[17 - i];
        }

        tmp[0]  *= nt[9];
        tmp[1]  *= nt[10];
        tmp[2]  *= nt[11];
        tmp[3]  *= nt[12];
        tmp[4]  *= nt[13];
        tmp[5]  *= nt[14];
        tmp[6]  *= nt[15];
        tmp[7]  *= nt[16];
        tmp[8]  *= nt[17];
        tmp[9]  *= nt[18];
        tmp[10] *= nt[19];
        tmp[11] *= nt[20];
        tmp[12] *= nt[21];
        tmp[13] *= nt[22];
        tmp[14] *= nt[23];
        tmp[15] *= nt[24];
        tmp[16] *= nt[25];
        tmp[17] *= nt[26];

        const float * __restrict win = IMDCTwin[block_type];
        for (uint32_t i = 0; i < 9; i++)
        {
            out[i]      = -tmp[i + 9]  * win[i];
            out[i + 9]  =  tmp[17 - i] * win[i + 9];
            out[i + 18] =  tmp[8 - i]  * win[i + 18];
            out[i + 27] =  tmp[i]      * win[i + 27];
        }
    }
}

void layer3decoderv2::FreqencyInverse(uint32_t ch)
{
    // Frequency inversion is fused into layer3decoderv2::Hybrid to avoid an
    // extra pass over xir[ch].
    (void)ch;
}

void layer3decoderv2::Hybrid(uint32_t ch, float * __restrict xfrom, float * __restrict xto, uint32_t blocktype, uint32_t windowswitching, uint32_t mixedblock)
{
    alignas(16) float rawout[36];
    uint32_t sb18 = 0;

    for (uint32_t sb = 0; sb < 32; sb++, sb18 += 18)
    {
        float * __restrict subIn    = &xfrom[sb18];
        float * __restrict subPrev  = &prevblck[ch][sb18];
        const bool invertOdd = ((sb & 1u) != 0u);

        bool allZero = true;
        for (uint32_t k = 0; k < 18; k++)
        {
            if (subIn[k] != 0.0f)
            {
                allZero = false;
                break;
            }
        }

        if (allZero)
        {
            // We move the frequency inversion here as part of the hybrid so we
            // save iterating the array twice (odd subbands, odd time samples).
            if (invertOdd)
            {
                for (uint32_t k = 0; k < 18; k += 2)
                {
                    xto[sb + k * 32] = subPrev[k];
                    xto[sb + (k + 1) * 32] = -subPrev[k + 1];
                    subPrev[k] = 0.0f;
                    subPrev[k + 1] = 0.0f;
                }
            }
            else
            {
                for (uint32_t k = 0; k < 18; k++)
                {
                    xto[sb + k * 32] = subPrev[k];
                    subPrev[k] = 0.0f;
                }
            }
            continue;
        }

        uint32_t bt = 0;
        if (windowswitching && mixedblock && (sb18 < m_MixedBandLimit[ch]))
        {
            bt = 0;
        }
        else
        {
            bt = blocktype;
        }

        IMDCTv2(subIn, rawout, bt);

        // We move the frequency inversion here as part of the hybrid so we
        // save iterating the array twice (odd subbands, odd time samples).
        if (invertOdd)
        {
            for (uint32_t k = 0; k < 18; k += 2)
            {
                xto[sb + k * 32] = rawout[k] + subPrev[k];
                xto[sb + (k + 1) * 32] = -(rawout[k + 1] + subPrev[k + 1]);
                subPrev[k] = rawout[18 + k];
                subPrev[k + 1] = rawout[18 + k + 1];
            }
        }
        else
        {
            for (uint32_t k = 0; k < 18; k++)
            {
                xto[sb + k * 32] = rawout[k] + subPrev[k];
                subPrev[k] = rawout[18 + k];
            }
        }
    }
}
