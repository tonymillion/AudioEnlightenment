// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include "synthesisfilterSIMD.h"
#include "synthesistables.h"

#include <math.h>

#define PI (3.1415926535897932384626433832795)

alignas(16) float synthesisfilterSIMD::dctEvenEven8_T[8][8];
alignas(16) float synthesisfilterSIMD::dctEvenOdd8_T[8][8];
alignas(16) float synthesisfilterSIMD::B16_T[16][16];
alignas(16) float synthesisfilterSIMD::windowD[16][32];

void synthesisfilterSIMD::initTables()
{
    for (int r = 0; r < 8; r++)
    {
        for (int c = 0; c < 8; c++)
        {
            double ee = cos((2.0 * c + 1.0) * r * PI / 16.0);
            dctEvenEven8_T[c][r] = (float)ee;

            double scale8 = 1.0 / (2.0 * cos((2.0 * c + 1.0) * PI / 32.0));
            double eo = cos((2.0 * c + 1.0) * r * PI / 16.0);
            if (r + 1 < 8)
            {
                eo += cos((2.0 * c + 1.0) * (r + 1) * PI / 16.0);
            }
            dctEvenOdd8_T[c][r] = (float)(eo * scale8);
        }
    }

    for (int r = 0; r < 16; r++)
    {
        for (int c = 0; c < 16; c++)
        {
            double scale16 = 1.0 / (2.0 * cos((2.0 * c + 1.0) * PI / 64.0));
            double b = cos((2.0 * c + 1.0) * r * PI / 32.0);
            if (r + 1 < 16)
            {
                b += cos((2.0 * c + 1.0) * (r + 1) * PI / 32.0);
            }
            B16_T[c][r] = (float)(b * scale16);
        }
    }

    for (int tap = 0; tap < 16; tap++)
    {
        for (int j = 0; j < 32; j++)
        {
            windowD[tap][j] = g_synthWindowD[tap * 32 + j];
        }
    }
}

synthesisfilterSIMD::synthesisfilterSIMD()
{
    static bool s_tablesInitialized = []() {
        initTables();
        return true;
    }();
    (void)s_tablesInitialized;

    reset();
}

void synthesisfilterSIMD::reset()
{
    for (int i = 0; i < 16; i++)
    {
        for (int j = 0; j < 64; j++)
        {
            V[i][j] = 0.0f;
        }
    }

    vSlot = 1;
}

bool synthesisfilterSIMD::performSynthesis(float * __restrict InputFreq, float * __restrict ToHere, int step)
{
    vSlot = (vSlot - 1) & 0x0f;
    IDCT(InputFreq, V[vSlot]);
    Window(ToHere, step);

    return true;
}

void synthesisfilterSIMD::IDCT(const float * __restrict input, float * __restrict out)
{
    alignas(16) float even[16];
    alignas(16) float odd[16];
    alignas(16) float ee[8];
    alignas(16) float eo[8];
    alignas(16) float t[32];

    for (int i = 0; i < 16; i++)
    {
        even[i] = input[i] + input[31 - i];
        odd[i]  = input[i] - input[31 - i];
    }

    for (int i = 0; i < 8; i++)
    {
        ee[i] = even[i] + even[15 - i];
        eo[i] = even[i] - even[15 - i];
    }

    // Tree-reduced 8x8 even-even and even-odd DCT (no loop recurrence -> 100% SLP-vectorized)
    for (int i = 0; i < 8; i++)
    {
        float sEE = ((dctEvenEven8_T[0][i] * ee[0] + dctEvenEven8_T[1][i] * ee[1]) +
                     (dctEvenEven8_T[2][i] * ee[2] + dctEvenEven8_T[3][i] * ee[3])) +
                    ((dctEvenEven8_T[4][i] * ee[4] + dctEvenEven8_T[5][i] * ee[5]) +
                     (dctEvenEven8_T[6][i] * ee[6] + dctEvenEven8_T[7][i] * ee[7]));

        float sEO = ((dctEvenOdd8_T[0][i] * eo[0] + dctEvenOdd8_T[1][i] * eo[1]) +
                     (dctEvenOdd8_T[2][i] * eo[2] + dctEvenOdd8_T[3][i] * eo[3])) +
                    ((dctEvenOdd8_T[4][i] * eo[4] + dctEvenOdd8_T[5][i] * eo[5]) +
                     (dctEvenOdd8_T[6][i] * eo[6] + dctEvenOdd8_T[7][i] * eo[7]));

        t[i * 4]     = sEE;
        t[i * 4 + 2] = sEO;
    }

    // Tree-reduced 16x16 odd DCT (no loop recurrence -> 100% SLP-vectorized)
    for (int i = 0; i < 16; i++)
    {
        float s0 = ((B16_T[0][i]  * odd[0]  + B16_T[1][i]  * odd[1]) +
                    (B16_T[2][i]  * odd[2]  + B16_T[3][i]  * odd[3])) +
                   ((B16_T[4][i]  * odd[4]  + B16_T[5][i]  * odd[5]) +
                    (B16_T[6][i]  * odd[6]  + B16_T[7][i]  * odd[7]));

        float s1 = ((B16_T[8][i]  * odd[8]  + B16_T[9][i]  * odd[9]) +
                    (B16_T[10][i] * odd[10] + B16_T[11][i] * odd[11])) +
                   ((B16_T[12][i] * odd[12] + B16_T[13][i] * odd[13]) +
                    (B16_T[14][i] * odd[14] + B16_T[15][i] * odd[15]));

        t[i * 2 + 1] = s0 + s1;
    }

    for (int i = 0; i < 16; i++)
    {
        out[i]      =  t[i + 16];
        out[i + 17] = -t[31 - i];
        out[i + 32] = -t[16 - i];
        out[i + 48] = -t[i];
    }
    out[16] = 0.0f;
}

void synthesisfilterSIMD::Window(float * __restrict S, int step)
{
    const float *slots[16] =
    {
        V[(vSlot + 0)  & 0x0f],
        V[(vSlot + 1)  & 0x0f] + 32,
        V[(vSlot + 2)  & 0x0f],
        V[(vSlot + 3)  & 0x0f] + 32,
        V[(vSlot + 4)  & 0x0f],
        V[(vSlot + 5)  & 0x0f] + 32,
        V[(vSlot + 6)  & 0x0f],
        V[(vSlot + 7)  & 0x0f] + 32,
        V[(vSlot + 8)  & 0x0f],
        V[(vSlot + 9)  & 0x0f] + 32,
        V[(vSlot + 10) & 0x0f],
        V[(vSlot + 11) & 0x0f] + 32,
        V[(vSlot + 12) & 0x0f],
        V[(vSlot + 13) & 0x0f] + 32,
        V[(vSlot + 14) & 0x0f],
        V[(vSlot + 15) & 0x0f] + 32
    };

    alignas(16) float acc[32] = { 0.0f };

    for (int tap = 0; tap < 16; tap++)
    {
        const float * __restrict w = windowD[tap];
        const float * __restrict s = slots[tap];

        for (int j = 0; j < 32; j++)
        {
            acc[j] += w[j] * s[j];
        }
    }

    for (int j = 0; j < 32; j++)
    {
        S[j * step] = acc[j];
    }
}
