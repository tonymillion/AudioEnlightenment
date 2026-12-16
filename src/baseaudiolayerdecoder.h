// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include <stdlib.h>
#include "frame.h"
#include "basesynthesisfilter.h"

#define MAX_MPEG_PCM_SAMPLES_PER_CHANNEL    (1152)
#define MAX_MPEG_CHANNELS                   (2)
#define MAX_MPEG_PCM_FLOATS                 (MAX_MPEG_PCM_SAMPLES_PER_CHANNEL * MAX_MPEG_CHANNELS)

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

    // Decodes one Frame into float PCM (toHere):
    // 1 channel contiguous (samples floats) when Channels == 1,
    // 2 channels interleaved (samples * 2 floats) when Channels == 2.
    // Returns number of PCM sample frames written (384 for Layer I, 576/1152 for Layer II/III), or 0 on error.
    // the maximum number of samples this will ever produce is MAX_MPEG_PCM_FLOATS (2304)
    virtual uint32_t processFrame(float *toHere, const Frame &frame) = 0;
};
