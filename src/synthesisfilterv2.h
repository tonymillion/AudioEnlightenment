// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include "basesynthesisfilter.h"

class synthesisfilterv2 : public basesynthesisfilter
{
protected:
    // at some point we should remove this and turn it into a static predefined table
    // its basically just D reorganized
    alignas(16) static float deinterleavedPolyphaseWindowD[32][16];
    static void createDeinterleavedPolyphaseWindowD();

    // this is the real per-instance data
    alignas(16) float V[16][64];
    int vSlot;

    void IDCT(float * __restrict input, float * __restrict out);
    void Window(float * __restrict S, int step);


public:
    synthesisfilterv2();

    void Reset(void) override;
    bool PerformSynthesis(float *InputFreq, float *ToHere, int step) override;
};
