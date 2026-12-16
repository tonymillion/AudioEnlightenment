// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include "basesynthesisfilter.h"

// NOTE: this is the double precision "reference" synthesis filter
class synthesisfilter : public basesynthesisfilter
{
protected:
    static double dctEvenEven8[8][8];
    static double dctEvenOdd8[8][8];
    static double B16[16][16];

    // at some point we should remove this and turn it into a static predefined table
    // its basically just D reorganized
    static double deinterleavedPolyphaseWindowD[512];
    static void createDeinterleavedPolyphaseWindowD();
    static void InitTables();

    // this is the real per-instance data
    double V[1024];
    int Vpointer;

    void IDCT(float *in, double *out);
    void Window(float *S, int step);


public:
    synthesisfilter();

    void Reset(void) override;
    bool PerformSynthesis(float *InputFreq, float *ToHere, int step) override;
};
