// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include "basesynthesisfilter.h"

class synthesisfilterSIMD : public basesynthesisfilter
{
protected:
    alignas(16) static float dctEvenEven8_T[8][8];
    alignas(16) static float dctEvenOdd8_T[8][8];
    alignas(16) static float B16_T[16][16];
    alignas(16) static float windowD[16][32];

    static void initTables();

    alignas(16) float V[16][64];
    int vSlot;

    void IDCT(const float * __restrict input, float * __restrict out);
    void Window(float * __restrict S, int step);

public:
    synthesisfilterSIMD();

    void reset(void) override;
    bool performSynthesis(float *InputFreq, float *ToHere, int step) override;
};
