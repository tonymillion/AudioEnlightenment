// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include "baseaudiolayerdecoder.h"

#include "sideinfo.h"


#include "synthesisfilter.h"
#include "synthesisfilterv2.h"
#include "synthesisfilterSIMD.h"

class layer3decoder : public baseaudiolayerdecoder
{
protected:
    uint32_t    m_MpegVer;
    uint32_t    m_SampleFrequency;
    uint32_t    m_Channels;
    uint32_t    m_Granules;
    uint32_t    m_Mode;
    uint32_t    m_ModeExt;

    uint32_t    m_Part2Start[2];
    uint32_t    m_MixedBandLimit[2];
    uint32_t    m_NonZero[2];

    alignas(16) int32_t     is[MAXCH][576];
    alignas(16) float       xr[MAXCH][576]; // Dequantized
    alignas(16) float       xrr[MAXCH][576];    // reordered
    alignas(16) float       xir[MAXCH][576];    // IMDCT'd
    uint32_t    Scalefac_Long[MAXGR][MAXCH][23];
    uint32_t    Scalefac_Short[MAXGR][MAXCH][13][3];
    uint32_t    is_max[MAXGR][MAXCH][23];
    uint32_t    m_PreFlag[MAXGR][MAXCH];

    alignas(16) float       kl[576];
    alignas(16) float       kr[576];
    alignas(16) float       prevblck[2][576];   // overlapped


    // calculated at runtime
    static float PowerTableMinus2[64]; /* (2^(-2))^i */
    static float PowerTableMinus05[64]; /* (2^(-0.5))^i */
    static float GainTable[256];
    static float TanPi12Table[16];  // mpeg1 tan(is * PI/12);
    alignas(16) static float Cs[8], Ca[8];
    alignas(16) static float IMDCT9x8Table[72];
    alignas(16) static float IMDCTwin[4][36];   // used for windowing the IMDCT samples
    static float Pow43Table[8207];

    static void InitTables();

    bitstream br;

    synthesisfilter filter[2];
    //synthesisfilterv2 filter[2];
    //synthesisfilterSIMD filter[2];

    void DecodeScaleFactorsMPEG1(const SideInfo & si, int ch, int gr);
    void DecodeScaleFactorsMPEG2(const SideInfo & si, int ch, int gr);

    bool ReadHuffman(uint32_t ch, uint32_t gr, const SideInfo & si);

    static inline float dequantizeBin(float txr, int sample);
    void DequantizeSample(uint32_t ch, uint32_t gr, const SideInfo & si);

    void Reorder(uint32_t ch, uint32_t gr, const SideInfo & si);

    void Stereo(uint32_t gr, const SideInfo & si);

    void AntiAlias(uint32_t ch, uint32_t gr, const SideInfo & si);
    void FreqencyInverse(uint32_t ch);


    void IMDCT(float *in, float *out, uint32_t block_type);
    void Hybrid(uint32_t ch, float *xfrom, float *xto, uint32_t blocktype, uint32_t windowswitching, uint32_t mixedblock);

    void IMDCTv2(const float * __restrict in, float * __restrict out, uint32_t block_type);
    void Hybridv2(uint32_t ch, const float * __restrict xfrom, float * __restrict xto, uint32_t blocktype, uint32_t windowswitching, uint32_t mixedblock);

    void CalculateK(uint32_t index, int is_pos, int intensity_scale);

public:

    layer3decoder();

    //void reset(void);
    //bool processFrame(float * tohere, uint8_t * audiodata, uint32_t audiodatalength, Header & head, SideInfo & si);

    void reset() override;
    uint32_t processFrame(float *toHere, const Frame &frame) override;
};