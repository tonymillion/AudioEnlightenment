// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include <stdlib.h>
#include "frame.h"
#include "basesynthesisfilter.h"

class baseaudiolayerdecoder
{
protected:
    basesynthesisfilter *m_filter[2] = { nullptr, nullptr };

public:
    virtual ~baseaudiolayerdecoder() = default;

    void setSynthesisFilters(basesynthesisfilter *f1, basesynthesisfilter *f2)
    {
        m_filter[0] = f1;
        m_filter[1] = f2;
    }

    virtual void reset() = 0;

    // Decodes one Frame into interleaved float PCM (toHere).
    // Returns number of PCM sample frames written (384 for Layer I, 1152 for Layer II/III), or 0 on error.
    virtual uint32_t processFrame(float *toHere, const Frame &frame) = 0;
};
