// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include "synthesisfilter.h"
#include "synthesistables.h"

#include <math.h>

double synthesisfilter::dctEvenEven8[8][8];
double synthesisfilter::dctEvenOdd8[8][8];
double synthesisfilter::B16[16][16];
double synthesisfilter::deinterleavedPolyphaseWindowD[512];

#define PI      (3.1415926535897932384626433832795)

synthesisfilter::synthesisfilter()
{
    static bool s_tablesInitialized = []() {
        InitTables();
        createDeinterleavedPolyphaseWindowD();
        return true;
    }();
    (void)s_tablesInitialized;

    Reset();
}

void synthesisfilter::Reset(void)
{
    /* assign and clear the subband synthesis V buffer */

    for(int j = 0; j < 1024; j++)
        V[j] = 0.0;

    Vpointer = 64;
}


bool synthesisfilter::PerformSynthesis(float *InputFreq, float *ToHere, int step)
{
    /* We have 18 time-vectors of 32 subband magnitudes each. For every
     vector of 32 magnitudes, the subband synthesis generates 32
     PCM samples, so the result of 18 of these is 18*32=576 samples.
     */

    /* advance the buffer position */
    Vpointer = (Vpointer - 64) & 0x3ff;

    IDCT(InputFreq, &V[ Vpointer ]);

    /* 32*16=512 mac's */

    Window(ToHere, step);

    return(true);
}

void synthesisfilter::IDCT(float *input, double *out)
{
    double odd[16];
    double t[32];

    double s1, s2;

    int i;
    int offset1 = 0;
    int offset = 0;

    double even[16], ee[8], eo[8];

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
        s1  = dctEvenEven8[i][0]    * ee[0];
        s1 += dctEvenEven8[i][1]    * ee[1];
        s1 += dctEvenEven8[i][2]    * ee[2];
        s1 += dctEvenEven8[i][3]    * ee[3];
        s1 += dctEvenEven8[i][4]    * ee[4];
        s1 += dctEvenEven8[i][5]    * ee[5];
        s1 += dctEvenEven8[i][6]    * ee[6];
        s1 += dctEvenEven8[i][7]    * ee[7];

        s2  = dctEvenOdd8[i][0] * eo[0];
        s2 += dctEvenOdd8[i][1] * eo[1];
        s2 += dctEvenOdd8[i][2] * eo[2];
        s2 += dctEvenOdd8[i][3] * eo[3];
        s2 += dctEvenOdd8[i][4] * eo[4];
        s2 += dctEvenOdd8[i][5] * eo[5];
        s2 += dctEvenOdd8[i][6] * eo[6];
        s2 += dctEvenOdd8[i][7] * eo[7];

        t[offset1]      = s1;
        t[offset1+2]    = s2;

        offset1 += 4;
    }

    /* multiply the odd vector (odd) with the odd matrix (B16) */
    /* 256 muls, 256 adds */
    for(i=0; i<16; i++)
    {
        // this is also RIPE for SSE
        s1  = B16[i][0]     * odd[0];
        s1 += B16[i][1]     * odd[1];
        s1 += B16[i][2]     * odd[2];
        s1 += B16[i][3]     * odd[3];
        s1 += B16[i][4]     * odd[4];
        s1 += B16[i][5]     * odd[5];
        s1 += B16[i][6]     * odd[6];
        s1 += B16[i][7]     * odd[7];
        s1 += B16[i][8]     * odd[8];
        s1 += B16[i][9]     * odd[9];
        s1 += B16[i][10]    * odd[10];
        s1 += B16[i][11]    * odd[11];
        s1 += B16[i][12]    * odd[12];
        s1 += B16[i][13]    * odd[13];
        s1 += B16[i][14]    * odd[14];
        s1 += B16[i][15]    * odd[15];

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

void synthesisfilter::Window(float *S, int step)
{
    int j, k;
    double sum;

    //int a = 0;

    /* calculate 32 samples. each sample is the sum of 16 terms */

    /*     15          */
    /* Sj = E W((j*16)+i) */
    /*    i=0          */


    k = Vpointer;
    double * TV = V;
    double * DT = deinterleavedPolyphaseWindowD;

    for(j = 0; j < 32; j++)
    {
        sum  = DT[0x0] * TV[k];
        k = (k + 96) & 0x3ff;
        sum += DT[0x1] * TV[k];
        k = (k + 32) & 0x3ff;

        sum += DT[0x2] * TV[k];
        k = (k + 96) & 0x3ff;
        sum += DT[0x3] * TV[k];
        k = (k + 32) & 0x3ff;

        sum += DT[0x4] * TV[k];
        k = (k + 96) & 0x3ff;
        sum += DT[0x5] * TV[k];
        k = (k + 32) & 0x3ff;

        sum += DT[0x6] * TV[k];
        k = (k + 96) & 0x3ff;
        sum += DT[0x7] * TV[k];
        k = (k + 32) & 0x3ff;

        sum += DT[0x8] * TV[k];
        k = (k + 96) & 0x3ff;
        sum += DT[0x9] * TV[k];
        k = (k + 32) & 0x3ff;

        sum += DT[0xA] * TV[k];
        k = (k + 96) & 0x3ff;
        sum += DT[0xB] * TV[k];
        k = (k + 32) & 0x3ff;

        sum += DT[0xC] * TV[k];
        k = (k + 96) & 0x3ff;
        sum += DT[0xD] * TV[k];
        k = (k + 32) & 0x3ff;

        sum += DT[0xE] * TV[k];
        k = (k + 96) & 0x3ff;
        sum += DT[0xF] * TV[k];
        k = (k + 32) & 0x3ff;

        DT += 16;

        //NO CLIPPING PLS ^___^
        if( sum < -1.0 )
            sum = -1.0;
        else if( sum > 1.0 )
            sum = 1.0;

        *S = (float)sum;

        S+=step;
        k++;
    }
}

// Moved here in case we need this later
static void MultiplyMatrix16(double in1[16][16], double in2[16][16], double out[16][16])
{
    int i,j,z;

    for(i = 0; i < 16; i++)
    {
        for(j = 0; j < 16; j++)
        {
            out[i][j] = 0.0;
            for(z = 0; z < 16; z++)
                out[i][j] += in1[i][z] * in2[z][j];
        }
    }
}

static void MultiplyMatrix8(double in1[8][8], double in2[8][8], double out[8][8])
{
    int i,j,z;

    for(i = 0; i < 8; i++)
    {
        for(j = 0; j < 8; j++)
        {
            out[i][j] = 0.0;
            for(z = 0; z < 8; z++)
                out[i][j] += in1[i][z] * in2[z][j];
        }
    }
}

void synthesisfilter::InitTables()
{
    int i, j;
    double A16[16][16], A8[8][8];
    double G16[16][16], G8[8][8];       // Output butterfly
    double H16[16][16], H8[8][8];       // Scaling

    // intermediaries for table multiplication
    double t16[16][16], t8[8][8];

    // create the 16 matrices
    for (i = 0; i < 16; i++)
    {
        for (j = 0; j < 16; j++)
        {
            A16[i][j] = cos((2.0 * j + 1.0) * i * PI / 32.0);
            if (i == j || j == (i + 1))
                G16[i][j] = 1.0f;
            else
                G16[i][j] = 0.0f;

            if (i == j)
                H16[i][j] = 1.0f / (2.0f * cos((2.0 * i + 1.0) * PI / 64.0));
            else
                H16[i][j] = 0.0f;
        }
    }

    // create the 8 matrices
    for (i = 0; i < 8; i++)
    {
        for (j = 0; j < 8; j++)
        {
            A8[i][j] = cos((2.0 * j + 1.0) * i * PI / 16.0);
            dctEvenEven8[i][j] = A8[i][j];

            if (i == j || j == (i + 1))
                G8[i][j] = 1.0f;
            else
                G8[i][j] = 0.0f;

            if (i == j)
                H8[i][j] = 1.0f / (2.0f * cos((2.0 * i + 1.0) * PI / 32.0));
            else
                H8[i][j] = 0.0f;
        }
    }

    // generate the B matrices: B = G * (A * H)
    MultiplyMatrix16(A16, H16, t16);
    MultiplyMatrix16(G16, t16, B16);

    MultiplyMatrix8(A8, H8, t8);
    MultiplyMatrix8(G8, t8, dctEvenOdd8);
}

void synthesisfilter::createDeinterleavedPolyphaseWindowD()
{
    int i,j;

    // So this function will take the D[] table from the ISO spec and re-arrange it
    // deinterleavedPolyphaseWindowD[o] = D[a];
    // D synthesis window reordered by subband (D[j + 32*i])
    // specifically, it transposes D from 16 blocks of 32 samples into 32 blocks of 16 samples (a 16×32 matrix transpose).

    int a, o = 0;

    for (j = 0; j < 32; j++)
    {
        a = j;

        for(i = 0; i < 4; i++)
        {
            deinterleavedPolyphaseWindowD[o] = g_synthWindowD[a];
            o++;

            deinterleavedPolyphaseWindowD[o] = g_synthWindowD[a+32];
            o++;

            deinterleavedPolyphaseWindowD[o] = g_synthWindowD[a+64];
            o++;

            deinterleavedPolyphaseWindowD[o] = g_synthWindowD[a+96];
            o++;

            a+=128;
        }
    }
}
