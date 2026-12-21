// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include <stdint.h>

#define XING_FLAG_FRAMES    (0x00000001u)
#define XING_FLAG_BYTES     (0x00000002u)
#define XING_FLAG_TOC       (0x00000004u)
#define XING_FLAG_QUALITY   (0x00000008u)

struct LAMEHeader
{
    char        EncoderVersion[10];     // 9-byte encoder string + '\0' (e.g. "LAME3.100")
    uint8_t     InfoTagRevision;        // 4 bits
    uint8_t     VBRMethod;              // 4 bits (1=CBR, 2=ABR, 3=VBR-old, 4=VBR-new, etc.)
    uint32_t    LowpassFilter;          // Cutoff frequency in Hz (stored byte * 100)
    float       PeakSignalAmplitude;    // IEEE-754 32-bit float (1.0f == 0 dBFS)
    uint16_t    RadioReplayGain;        // Raw 16-bit ReplayGain field
    uint16_t    AudiophileReplayGain;   // Raw 16-bit ReplayGain field
    uint8_t     EncodingFlags;          // 4 bits
    uint8_t     ATHType;                // 4 bits
    uint8_t     ABRBitrate;             // kbps (capped at 255)
    uint16_t    EncoderDelay;           // 12 bits: samples added at start of stream
    uint16_t    EncoderPadding;         // 12 bits: zero-padding samples at end of stream
    uint8_t     MiscFlags;              // Source sample rate, unwise settings, stereo mode, noise shaping
    int8_t      MP3Gain;                // Raw signed step (dB = MP3Gain * 1.5f)
    uint16_t    PresetAndSurround;      // Surround info + LAME preset ID
    uint32_t    MusicLength;            // Exact byte length of audio frames (excluding metadata/ID3)
    uint16_t    MusicCRC;               // CRC-16 of music bytes
    uint16_t    InfoTagCRC;             // CRC-16 of first 190 bytes of Xing/LAME frame
};

struct XingHeader
{
    bool        isVBR;                  // true = "Xing" (VBR), false = "Info" (CBR/ABR)
    uint32_t    Flags;

    bool        hasFrames;
    bool        hasBytes;
    bool        hasTOC;
    bool        hasQuality;

    uint32_t    Frames;
    uint32_t    Bytes;
    uint8_t     TOC[100];
    uint32_t    Quality;                // 0 (best) .. 100 (worst)

    bool        hasLAMEHeader;
    bool        hasLAMEExtendedInfo;    // true when bytes after EncoderVersion are valid (LAME 3.90+ / non-LAME)
    LAMEHeader  lameHeader;
};

bool decodeXingHeader(const uint8_t * data, uint32_t dataSize, XingHeader * pXingHeader);
uint32_t xingSeekOffset(const XingHeader & xing, float percent);
