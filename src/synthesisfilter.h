// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

class synthesisfilter
{
protected:

    // these only need to be initialized once
    static const float dctEvenEven8[8][8]; /* DCT matrix         */
    static const float dctEvenOdd8[8][8];
    static float B16[16][16]; /* B = G * DCT * H    */
    static const float D[512];

    // at some point we should remove this and turn it into a static predefined table
    // its basically just D reorganized
    static float deinterleavedPolyphaseWindowD[512];
    static void createDeinterleavedPolyphaseWindowD();
    static void InitTables();

    // this is the real per-instance data
    float V[1024];
    int Vpointer;

    void IDCT(float *in, float *out);
    void Window(float *S, int step);


public:
    synthesisfilter();

    void Reset(void);

    bool PerformSynthesis(float *InputFreq, float *ToHere, int step);
};
