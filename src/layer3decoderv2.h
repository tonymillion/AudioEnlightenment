// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include "layer3decoder.h"

// layer3decoderv2 is an optimized version of layer3decoder that uses specific
// optimized function to speed up the decoding process. 
// It is designed to be a drop-in replacement for layer3decoder, // although 
// it is less readable and deviates away from the ISO definition (while still 
// being compliant).and can be used in any application that uses layer3decoder.
class layer3decoderv2 : public layer3decoder
{
protected:
    bool ReadHuffman(uint32_t ch, uint32_t gr, const SideInfo & si) override;

    void DequantizeSample(uint32_t ch, uint32_t gr, const SideInfo & si) override;

    void FreqencyInverse(uint32_t ch) override;
    void IMDCTv2(float * __restrict in, float * __restrict out, uint32_t block_type);
    void Hybrid(uint32_t ch, float * __restrict xfrom, float * __restrict xto, uint32_t blocktype, uint32_t windowswitching, uint32_t mixedblock) override;
public:
};
