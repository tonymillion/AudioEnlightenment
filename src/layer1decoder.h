// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include "baseaudiolayerdecoder.h"

class layer1decoder : public baseaudiolayerdecoder
{
protected:
    uint32_t m_Bound;
    uint8_t m_Channels;

    bitstream bs;

    uint16_t    allocation[2][32];
    uint16_t    scalefactor[2][32];
    int32_t     isample[2][32][12];
    float       fsample[2][12][32];

    static const float s_ScaleFactorTable[64];

public:
    void reset() override;
    uint32_t processFrame(float *toHere, const Frame &frame) override;
};
