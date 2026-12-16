// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

class basesynthesisfilter
{
public:
    virtual ~basesynthesisfilter() = default;

    virtual void reset(void) = 0;
    virtual bool performSynthesis(float *InputFreq, float *ToHere, int step) = 0;
};
