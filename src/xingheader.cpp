// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include <cmath>

#include "xingheader.h"

static inline uint16_t readBE16(const uint8_t * p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) |
                       (uint16_t)p[1]);
}

static inline uint32_t readBE32(const uint8_t * p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |
            (uint32_t)p[3];
}

static inline float readBEFloat(const uint8_t * p)
{
    union
    {
        uint32_t u;
        float    f;
    } conv;

    conv.u = readBE32(p);
    return conv.f;
}

static void clearXingHeader(XingHeader * pXing)
{
    pXing->isVBR                = false;
    pXing->Flags                = 0;

    pXing->hasFrames            = false;
    pXing->hasBytes             = false;
    pXing->hasTOC               = false;
    pXing->hasQuality           = false;

    pXing->Frames               = 0;
    pXing->Bytes                = 0;
    for (uint32_t i = 0; i < 100; i++)
    {
        pXing->TOC[i] = 0;
    }
    pXing->Quality              = 0;

    pXing->hasLAMEHeader        = false;
    pXing->hasLAMEExtendedInfo  = false;
    for (uint32_t i = 0; i < 10; i++)
    {
        pXing->lameHeader.EncoderVersion[i] = '\0';
    }
    pXing->lameHeader.InfoTagRevision       = 0;
    pXing->lameHeader.VBRMethod             = 0;
    pXing->lameHeader.LowpassFilter         = 0;
    pXing->lameHeader.PeakSignalAmplitude   = 0.0f;
    pXing->lameHeader.RadioReplayGain       = 0;
    pXing->lameHeader.AudiophileReplayGain  = 0;
    pXing->lameHeader.EncodingFlags         = 0;
    pXing->lameHeader.ATHType               = 0;
    pXing->lameHeader.ABRBitrate            = 0;
    pXing->lameHeader.EncoderDelay          = 0;
    pXing->lameHeader.EncoderPadding        = 0;
    pXing->lameHeader.MiscFlags             = 0;
    pXing->lameHeader.MP3Gain               = 0;
    pXing->lameHeader.PresetAndSurround     = 0;
    pXing->lameHeader.MusicLength           = 0;
    pXing->lameHeader.MusicCRC              = 0;
    pXing->lameHeader.InfoTagCRC            = 0;
}

static bool hasValidEncoderVersion(const uint8_t * p)
{
    // Standard LAME/FFmpeg encoder version prefixes are printable ASCII (e.g. "LAME3.100", "Lavc58.54")
    if (p[0] < 0x20 || p[0] > 0x7E)
        return false;

    for (uint32_t i = 0; i < 9; i++)
    {
        if (p[i] == 0x00)
            break;
        if (p[i] < 0x20 || p[i] > 0x7E)
            return false;
    }

    return true;
}

static bool isPre390LAME(const char * encoderVersion)
{
    if (encoderVersion[0] != 'L' ||
        encoderVersion[1] != 'A' ||
        encoderVersion[2] != 'M' ||
        encoderVersion[3] != 'E')
    {
        return false;
    }

    // Parse "LAME<major>.<minor>" (handles 3.89, 3.90, 3.99r, 3.100, etc.)
    uint32_t idx = 4;
    if (encoderVersion[idx] < '0' || encoderVersion[idx] > '9')
        return false;

    uint32_t major = 0;
    while (encoderVersion[idx] >= '0' && encoderVersion[idx] <= '9')
    {
        major = major * 10u + (uint32_t)(encoderVersion[idx] - '0');
        idx++;
    }

    if (major < 3)
        return true;
    if (major > 3)
        return false;

    if (encoderVersion[idx] != '.')
        return false;
    idx++;

    if (encoderVersion[idx] < '0' || encoderVersion[idx] > '9')
        return false;

    uint32_t minor = 0;
    while (encoderVersion[idx] >= '0' && encoderVersion[idx] <= '9')
    {
        minor = minor * 10u + (uint32_t)(encoderVersion[idx] - '0');
        idx++;
    }

    return minor < 90;
}

bool decodeXingHeader(const uint8_t * data, uint32_t dataSize, XingHeader * pXingHeader)
{
    if (!pXingHeader)
        return false;

    clearXingHeader(pXingHeader);

    // Minimum Xing/Info tag is 4-byte ID + 4-byte flags
    if (!data || dataSize < 8)
        return false;

    if (data[0] == 'X' && data[1] == 'i' && data[2] == 'n' && data[3] == 'g')
    {
        pXingHeader->isVBR = true;
    }
    else if (data[0] == 'I' && data[1] == 'n' && data[2] == 'f' && data[3] == 'o')
    {
        pXingHeader->isVBR = false;
    }
    else
    {
        return false;
    }

    uint32_t offset = 4;
    pXingHeader->Flags = readBE32(data + offset);
    offset += 4;

    if (pXingHeader->Flags & XING_FLAG_FRAMES)
    {
        if (offset + 4 > dataSize)
        {
            clearXingHeader(pXingHeader);
            return false;
        }
        pXingHeader->hasFrames  = true;
        pXingHeader->Frames     = readBE32(data + offset);
        offset += 4;
    }

    if (pXingHeader->Flags & XING_FLAG_BYTES)
    {
        if (offset + 4 > dataSize)
        {
            clearXingHeader(pXingHeader);
            return false;
        }
        pXingHeader->hasBytes   = true;
        pXingHeader->Bytes      = readBE32(data + offset);
        offset += 4;
    }

    if (pXingHeader->Flags & XING_FLAG_TOC)
    {
        if (offset + 100 > dataSize)
        {
            clearXingHeader(pXingHeader);
            return false;
        }
        pXingHeader->hasTOC = true;
        for (uint32_t i = 0; i < 100; i++)
        {
            pXingHeader->TOC[i] = data[offset + i];
        }
        offset += 100;
    }

    if (pXingHeader->Flags & XING_FLAG_QUALITY)
    {
        if (offset + 4 > dataSize)
        {
            clearXingHeader(pXingHeader);
            return false;
        }
        pXingHeader->hasQuality = true;
        pXingHeader->Quality    = readBE32(data + offset);
        offset += 4;
    }

    // Optional 36-byte LAME extension immediately following the Xing fields
    if (offset + 9 <= dataSize && hasValidEncoderVersion(data + offset))
    {
        pXingHeader->hasLAMEHeader = true;

        LAMEHeader & lame = pXingHeader->lameHeader;

        for (uint32_t i = 0; i < 9; i++)
        {
            lame.EncoderVersion[i] = (char)data[offset + i];
        }
        lame.EncoderVersion[9] = '\0';

        // LAME versions before 3.90 only wrote the 9-byte encoder string;
        // the remaining 27 bytes are uninitialized/padding data.
        if (offset + 36 <= dataSize && !isPre390LAME(lame.EncoderVersion))
        {
            pXingHeader->hasLAMEExtendedInfo = true;

            uint8_t revAndVbr       = data[offset + 9];
            lame.InfoTagRevision    = (revAndVbr >> 4) & 0x0Fu;
            lame.VBRMethod          = revAndVbr & 0x0Fu;

            lame.LowpassFilter      = (uint32_t)data[offset + 10] * 100u;

            float peak = readBEFloat(data + offset + 11);
            if (!std::isfinite(peak) || peak < 0.0f || peak > 10.0f)
            {
                peak = 0.0f;
            }
            lame.PeakSignalAmplitude    = peak;

            lame.RadioReplayGain        = readBE16(data + offset + 15);
            lame.AudiophileReplayGain   = readBE16(data + offset + 17);

            uint8_t encAndAth       = data[offset + 19];
            lame.EncodingFlags      = (encAndAth >> 4) & 0x0Fu;
            lame.ATHType            = encAndAth & 0x0Fu;

            lame.ABRBitrate         = data[offset + 20];

            uint32_t delayAndPad    = ((uint32_t)data[offset + 21] << 16) |
                                      ((uint32_t)data[offset + 22] << 8)  |
                                       (uint32_t)data[offset + 23];
            lame.EncoderDelay       = (uint16_t)((delayAndPad >> 12) & 0x0FFFu);
            lame.EncoderPadding     = (uint16_t)(delayAndPad & 0x0FFFu);

            lame.MiscFlags          = data[offset + 24];
            lame.MP3Gain            = (int8_t)data[offset + 25];
            lame.PresetAndSurround  = readBE16(data + offset + 26);
            lame.MusicLength        = readBE32(data + offset + 28);
            lame.MusicCRC           = readBE16(data + offset + 32);
            lame.InfoTagCRC         = readBE16(data + offset + 34);
        }
    }

    return true;
}

uint32_t xingSeekOffset(const XingHeader & xing, float percent)
{
    if (!xing.hasTOC || !xing.hasBytes || xing.Bytes == 0)
        return 0;

    if (percent <= 0.0f)
        return 0;
    if (percent >= 100.0f)
        return xing.Bytes;

    uint32_t idx = (uint32_t)percent;
    if (idx > 99)
        idx = 99;

    float fa = (float)xing.TOC[idx];
    float fb = (idx < 99) ? (float)xing.TOC[idx + 1] : 256.0f;
    float fx = fa + (fb - fa) * (percent - (float)idx);

    return (uint32_t)((fx / 256.0f) * (float)xing.Bytes);
}
