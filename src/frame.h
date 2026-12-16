// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include "header.h"
#include "sideinfo.h"


//NOTE: technically this should be 1,931 bytes based on the bit reservoir of layer 3.
// A frame's own audio slot 1,420 bytes, plus up to 511 bytes
//borrowed from the preceding frame's bit reservoir = 1,931 bytes
// both Layer1 and Layer2 are smaller than this:
// Max Layer II frame (384 kbps @ 32 kHz + padding = 1,729 bytes) minus 4-byte header = 1,725 bytes.
// Max Layer I frame (448 kbps @ 32 kHz + 4-byte padding = 676 bytes) minus 4-byte header = 672 bytes.
#define MAX_FRAME_DATA_SIZE (2048)

struct Frame
{
    struct Header   header;
    struct SideInfo si;
    uint16_t        crc;        // CRC from the frame
    uint16_t        computedCRC;// CRC we calculate along the way
    uint32_t        frameDataSize;
    uint8_t         frameData[MAX_FRAME_DATA_SIZE];
};
