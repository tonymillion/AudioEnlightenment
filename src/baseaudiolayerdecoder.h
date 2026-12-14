// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include <stdlib.h>
#include "frame.h"

class baseaudiolayerdecoder
{
public:
    virtual ~baseaudiolayerdecoder() = default;

    virtual void reset() = 0;

    // Decodes one Frame into interleaved float PCM (toHere).
    // Returns number of PCM sample frames written (384 for Layer I, 1152 for Layer II/III), or 0 on error.
    virtual uint32_t processFrame(float *toHere, const Frame &frame) = 0;
};
