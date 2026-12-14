// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

/* used in Granule.block_type */
#define BLOCKTYPE_NORMAL    0
#define BLOCKTYPE_START     1
#define BLOCKTYPE_3WIN      2
#define BLOCKTYPE_STOP      3

#define MAXCH               2
#define MAXGR               2
#define MAXSCFCI            4

#include "header.h"

struct GranuleInfo
{
    uint16_t    Part23Length;   // number of bits used for scalefactors and huffmancode data
    uint16_t    BigValues;
    uint8_t     GlobalGain;

    uint16_t    ScalefacCompress;
    uint16_t    WindowSwitchingFlag;

    uint8_t     BlockType;
    uint8_t     MixedBlockFlag;

    uint8_t     TableSelect[4];
    uint8_t     SubblockGain[4];

    uint8_t     Region0Count;
    uint8_t     Region1Count;

    uint8_t     PreFlag;

    uint8_t     ScalefacScale;
    uint8_t     Count1Table_Select;


    uint16_t    IntensityScale;

    //uint8_t       Scalefac_Long[23];     /* actual scalefactors for this granule */
    //uint8_t       Scalefac_Short[13][3];  /* scalefactors used in short windows */
    //uint8_t       is_max[21];
};


struct SideInfo
{
    uint16_t        MainDataBegin;
    uint8_t         PrivateBits;

    uint8_t         ScfSi[MAXCH][MAXSCFCI];

    GranuleInfo     grinf[MAXGR][MAXCH];
};

int decodeSideInfo(const uint8_t * data, const Header & head, SideInfo * si);       // we need this
