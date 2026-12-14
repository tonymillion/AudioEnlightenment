// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include "synthesisfilterv2.h"
#include "synthesistables.h"

//#include <math.h>

alignas(16) float synthesisfilterv2::deinterleavedPolyphaseWindowD[32][16];

synthesisfilterv2::synthesisfilterv2()
{
    static bool s_tablesInitialized = []() {
        createDeinterleavedPolyphaseWindowD();
        return true;
    }();
    (void)s_tablesInitialized;

    Reset();
}

void synthesisfilterv2::Reset(void)
{
    /* assign and clear the subband synthesis V buffer */
    for (int i = 0; i < 16; i++)
    {
        for (int j = 0; j < 64; j++)
        {
            V[i][j] = 0.0f;
        }
    }

    vSlot = 1;
}

bool synthesisfilterv2::PerformSynthesis(float *InputFreq, float *ToHere, int step)
{
    /* We have 18 time-vectors of 32 subband magnitudes each. For every
     vector of 32 magnitudes, the subband synthesis generates 32
     PCM samples, so the result of 18 of these is 18*32=576 samples.
     */

    vSlot = (vSlot - 1) & 0x0f;
    IDCT(InputFreq, V[vSlot]);
    Window(ToHere, step);

    return true;
}

void synthesisfilterv2::IDCT(float * __restrict input, float * __restrict out)
{
    alignas(16) float odd[16];
    alignas(16) float t[32];
    alignas(16) float even[16], ee[8], eo[8];

    float s1, s2;

    int i;
    int offset1 = 0;
    int offset = 0;

    /* input butterflies - level 1 */
    /* 32 adds */

    even[0]     = input[0]   + input[31];
    even[1]     = input[1]   + input[30];
    even[2]     = input[2]   + input[29];
    even[3]     = input[3]   + input[28];
    even[4]     = input[4]   + input[27];
    even[5]     = input[5]   + input[26];
    even[6]     = input[6]   + input[25];
    even[7]     = input[7]   + input[24];
    even[8]     = input[8]   + input[23];
    even[9]     = input[9]   + input[22];
    even[10]    = input[10] + input[21];
    even[11]    = input[11] + input[20];
    even[12]    = input[12] + input[19];
    even[13]    = input[13] + input[18];
    even[14]    = input[14] + input[17];
    even[15]    = input[15] + input[16];

    odd[0]      = input[0]   - input[31];
    odd[1]      = input[1]   - input[30];
    odd[2]      = input[2]   - input[29];
    odd[3]      = input[3]   - input[28];
    odd[4]      = input[4]   - input[27];
    odd[5]      = input[5]   - input[26];
    odd[6]      = input[6]   - input[25];
    odd[7]      = input[7]   - input[24];
    odd[8]      = input[8]   - input[23];
    odd[9]      = input[9]   - input[22];
    odd[10]     = input[10] - input[21];
    odd[11]     = input[11] - input[20];
    odd[12]     = input[12] - input[19];
    odd[13]     = input[13] - input[18];
    odd[14]     = input[14] - input[17];
    odd[15]     = input[15] - input[16];

    /* input butterflies - level 2 */
    /* 16 adds */

    ee[0]   = even[0] + even[15];
    ee[1]   = even[1] + even[14];
    ee[2]   = even[2] + even[13];
    ee[3]   = even[3] + even[12];
    ee[4]   = even[4] + even[11];
    ee[5]   = even[5] + even[10];
    ee[6]   = even[6] + even[9];
    ee[7]   = even[7] + even[8];

    eo[0]   = even[0] - even[15];
    eo[1]   = even[1] - even[14];
    eo[2]   = even[2] - even[13];
    eo[3]   = even[3] - even[12];
    eo[4]   = even[4] - even[11];
    eo[5]   = even[5] - even[10];
    eo[6]   = even[6] - even[9];
    eo[7]   = even[7] - even[8];


    /* multiply the even_even vector (ee) with the ee matrix (A8) */
    /* multiply the even_odd vector (eo) with the eo matrix (B8) */
    /* 128 muls, 128 adds */
    for(i=0; i<8; i++)
    {
        // omg this is so SSEable
        s1  = g_dctEvenEven8[i][0]    * ee[0];
        s1 += g_dctEvenEven8[i][1]    * ee[1];
        s1 += g_dctEvenEven8[i][2]    * ee[2];
        s1 += g_dctEvenEven8[i][3]    * ee[3];
        s1 += g_dctEvenEven8[i][4]    * ee[4];
        s1 += g_dctEvenEven8[i][5]    * ee[5];
        s1 += g_dctEvenEven8[i][6]    * ee[6];
        s1 += g_dctEvenEven8[i][7]    * ee[7];

        s2  = g_dctEvenOdd8[i][0] * eo[0];
        s2 += g_dctEvenOdd8[i][1] * eo[1];
        s2 += g_dctEvenOdd8[i][2] * eo[2];
        s2 += g_dctEvenOdd8[i][3] * eo[3];
        s2 += g_dctEvenOdd8[i][4] * eo[4];
        s2 += g_dctEvenOdd8[i][5] * eo[5];
        s2 += g_dctEvenOdd8[i][6] * eo[6];
        s2 += g_dctEvenOdd8[i][7] * eo[7];

        t[offset1]      = s1;
        t[offset1+2]    = s2;

        offset1 += 4;
    }

    /* multiply the odd vector (odd) with the odd matrix (g_dctB16) */
    /* 256 muls, 256 adds */
    for(i=0; i<16; i++)
    {
        // this is also RIPE for SSE
        s1  = g_dctB16[i][0]     * odd[0];
        s1 += g_dctB16[i][1]     * odd[1];
        s1 += g_dctB16[i][2]     * odd[2];
        s1 += g_dctB16[i][3]     * odd[3];
        s1 += g_dctB16[i][4]     * odd[4];
        s1 += g_dctB16[i][5]     * odd[5];
        s1 += g_dctB16[i][6]     * odd[6];
        s1 += g_dctB16[i][7]     * odd[7];
        s1 += g_dctB16[i][8]     * odd[8];
        s1 += g_dctB16[i][9]     * odd[9];
        s1 += g_dctB16[i][10]    * odd[10];
        s1 += g_dctB16[i][11]    * odd[11];
        s1 += g_dctB16[i][12]    * odd[12];
        s1 += g_dctB16[i][13]    * odd[13];
        s1 += g_dctB16[i][14]    * odd[14];
        s1 += g_dctB16[i][15]    * odd[15];

        t[offset+1] = s1;

        offset += 2;
    };

    /* the output vector t now is expanded to 64 values using the
     symmetric property of the cosinus function */
    for(i=0; i<16; i++)
    {
        // not so much this...
        out[i]      =  t[i+16];
        out[i+17]   = -t[31-i];
        out[i+32]   = -t[16-i];
        out[i+48]   = -t[i];
    };
    out[16] = 0.0;
}

void synthesisfilterv2::Window(float * __restrict S, int step)
{
    const float *s0  = V[(vSlot + 0)  & 0x0f];
    const float *s1  = V[(vSlot + 1)  & 0x0f] + 32;
    const float *s2  = V[(vSlot + 2)  & 0x0f];
    const float *s3  = V[(vSlot + 3)  & 0x0f] + 32;
    const float *s4  = V[(vSlot + 4)  & 0x0f];
    const float *s5  = V[(vSlot + 5)  & 0x0f] + 32;
    const float *s6  = V[(vSlot + 6)  & 0x0f];
    const float *s7  = V[(vSlot + 7)  & 0x0f] + 32;
    const float *s8  = V[(vSlot + 8)  & 0x0f];
    const float *s9  = V[(vSlot + 9)  & 0x0f] + 32;
    const float *s10 = V[(vSlot + 10) & 0x0f];
    const float *s11 = V[(vSlot + 11) & 0x0f] + 32;
    const float *s12 = V[(vSlot + 12) & 0x0f];
    const float *s13 = V[(vSlot + 13) & 0x0f] + 32;
    const float *s14 = V[(vSlot + 14) & 0x0f];
    const float *s15 = V[(vSlot + 15) & 0x0f] + 32;

    for (int j = 0; j < 32; j++)
    {
        const float *DT = deinterleavedPolyphaseWindowD[j];

        float sum = DT[0x0] * s0[j]
                  + DT[0x1] * s1[j]
                  + DT[0x2] * s2[j]
                  + DT[0x3] * s3[j]
                  + DT[0x4] * s4[j]
                  + DT[0x5] * s5[j]
                  + DT[0x6] * s6[j]
                  + DT[0x7] * s7[j]
                  + DT[0x8] * s8[j]
                  + DT[0x9] * s9[j]
                  + DT[0xA] * s10[j]
                  + DT[0xB] * s11[j]
                  + DT[0xC] * s12[j]
                  + DT[0xD] * s13[j]
                  + DT[0xE] * s14[j]
                  + DT[0xF] * s15[j];

        S[j * step] = sum;
    }
}

void synthesisfilterv2::createDeinterleavedPolyphaseWindowD()
{
    // So this function will take the D[] table from the ISO spec and re-arrange it
    // deinterleavedPolyphaseWindowD[o] = D[a];
    // D synthesis window reordered by subband (D[j + 32*i])
    // specifically, it transposes D from 16 blocks of 32 samples into 32 blocks of 16 samples (a 16×32 matrix transpose).

    for (int j = 0; j < 32; j++)
    {
        for (int i = 0; i < 16; i++)
        {
            deinterleavedPolyphaseWindowD[j][i] = g_synthWindowD[i * 32 + j];
        }
    }
}
