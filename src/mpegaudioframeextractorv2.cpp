// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include "mpegaudioframeextractorv2.h"

#include <stddef.h>
#include <string.h>

#include "crc16.h"

MpegAudioFrameExtractorV2::MpegAudioFrameExtractorV2()
{
    reset();
}

void MpegAudioFrameExtractorV2::reset()
{
    pStart          = nullptr;
    pBuf            = nullptr;
    pBufEnd         = nullptr;
    bEndOfStream    = false;

    m_state         = State_Desynced;
    memset(&m_streamHeader, 0, sizeof(Header));

    m_xingFound     = false;
    m_xingDataSize  = 0;
    memset(m_xingData, 0, sizeof(m_xingData));

    mdb.Reset();
}

void MpegAudioFrameExtractorV2::setData(const uint8_t *data, uint32_t dataLength)
{
    pStart  = data;
    pBuf    = data;
    pBufEnd = data ? (data + dataLength) : nullptr;
}

void MpegAudioFrameExtractorV2::setEndOfStream()
{
    bEndOfStream = true;
}

bool MpegAudioFrameExtractorV2::headersCompatible(const Header &a, const Header &b)
{
    return (a.MpegVersion     == b.MpegVersion &&
            a.Layer           == b.Layer &&
            a.SampleRateIndex == b.SampleRateIndex);
}

SyncResult MpegAudioFrameExtractorV2::parseLockedFrame(const uint8_t *pThisTime,
                                                      const Header &candidateHeader,
                                                      Frame &outFrame)
{
    const uint8_t *pFrameStart = pBuf;
    pBuf += 4;

    // Extract optional 16-bit frame CRC. Because all MPEG layers include the
    // last 2 header bytes in the CRC calculation and layer decoders do not see
    // the raw header bytes, preload those 2 bytes here.
    if (candidateHeader.CRCPresent)
    {
        outFrame.crc = (uint16_t)(((uint16_t)pBuf[0] << 8) | (uint16_t)pBuf[1]);
        crc16Reset(&outFrame.computedCRC);
        crc16UpdateBytes(&outFrame.computedCRC, pFrameStart + 2, 2);
        pBuf += 2;
    }
    else
    {
        outFrame.crc = 0;
    }

    // Layer I / II: fixed-length audio payload with no bit reservoir or SideInfo.
    if (candidateHeader.Layer != LAYER3)
    {
        if (candidateHeader.AudioDataSize > MAX_FRAME_DATA_SIZE - 4)
        {
            pBuf = pFrameStart + candidateHeader.TotalFrameSize;
            return { SyncStatus_FrameTooLarge, (uint32_t)(pBuf - pThisTime) };
        }

        m_streamHeader         = candidateHeader;
        outFrame.header        = candidateHeader;
        memset(&outFrame.si, 0, sizeof(SideInfo));
        outFrame.frameDataSize = candidateHeader.AudioDataSize;

        memcpy(outFrame.frameData, pBuf, candidateHeader.AudioDataSize);
        memset(outFrame.frameData + candidateHeader.AudioDataSize, 0, 4);

        pBuf += candidateHeader.AudioDataSize;
        return { SyncStatus_Success, (uint32_t)(pBuf - pThisTime) };
    }

    // Layer III CRC covers only SideInfo, so we can validate it before decoding SideInfo.
    // On failure, reset the bit reservoir and jump to the next expected frame boundary
    // while staying State_Synced. If TotalFrameSize was intact, the next call lands
    // directly on frame+1; if it was corrupt, the next call drops to State_Desynced.
    if (candidateHeader.CRCPresent)
    {
        crc16UpdateBytes(&outFrame.computedCRC, pBuf, candidateHeader.SideInfoSize);
        if (!crc16Verify(outFrame.computedCRC, outFrame.crc))
        {
            mdb.Reset();
            pBuf = pFrameStart + candidateHeader.TotalFrameSize;
            return { SyncStatus_Layer3CRCError, (uint32_t)(pBuf - pThisTime) };
        }
    }

    if (!decodeSideInfo(pBuf, candidateHeader, &outFrame.si))
    {
        mdb.Reset();
        pBuf = pFrameStart + candidateHeader.TotalFrameSize;
        return { SyncStatus_SideInfoError, (uint32_t)(pBuf - pThisTime) };
    }
    pBuf += candidateHeader.SideInfoSize;

    // Check for a Xing/Info metadata frame in the main_data slot.
    if (candidateHeader.AudioDataSize >= 4 &&
        (memcmp(pBuf, "Info", 4) == 0 || memcmp(pBuf, "Xing", 4) == 0))
    {
        uint32_t copyLen = candidateHeader.AudioDataSize;
        if (copyLen > MAX_XING_DATA_SIZE)
            copyLen = MAX_XING_DATA_SIZE;

        memcpy(m_xingData, pBuf, copyLen);
        m_xingDataSize = copyLen;
        m_xingFound    = true;

        m_streamHeader = candidateHeader;
        mdb.Reset();
        pBuf += candidateHeader.AudioDataSize;
        return { SyncStatus_Xing, (uint32_t)(pBuf - pThisTime) };
    }

    // Normal Layer III audio frame: feed main_data into the bit reservoir.
    bool hasEnoughBRV = mdb.adddata(pBuf, candidateHeader.AudioDataSize, outFrame.si.MainDataBegin);

    m_streamHeader = candidateHeader;
    pBuf += candidateHeader.AudioDataSize;

    if (!hasEnoughBRV)
        return { SyncStatus_NotEnoughBRV, (uint32_t)(pBuf - pThisTime) };

    uint32_t p23total = 0;
    uint32_t granules = (candidateHeader.MpegVersion == MPEG1) ? 2 : 1;
    for (uint32_t gr = 0; gr < granules; gr++)
    {
        for (uint32_t ch = 0; ch < candidateHeader.Channels; ch++)
        {
            p23total += outFrame.si.grinf[gr][ch].Part23Length;
        }
    }

    uint32_t neededBytes = (p23total + 7) >> 3;
    if (neededBytes > MAX_FRAME_DATA_SIZE - 4)
    {
        mdb.Reset();
        return { SyncStatus_FrameTooLarge, (uint32_t)(pBuf - pThisTime) };
    }

    outFrame.header        = candidateHeader;
    outFrame.frameDataSize = neededBytes;

    if (neededBytes > 0)
    {
        if (!mdb.ExtractBytes(outFrame.frameData, neededBytes))
            return { SyncStatus_NotEnoughBRV, (uint32_t)(pBuf - pThisTime) };
    }
    memset(outFrame.frameData + neededBytes, 0, 4);

    return { SyncStatus_Success, (uint32_t)(pBuf - pThisTime) };
}

SyncResult MpegAudioFrameExtractorV2::syncNextFrame(Frame &outFrame)
{
    if (!pBuf || !pBufEnd)
        return { bEndOfStream ? SyncStatus_Done : SyncStatus_NeedMoreData, 0 };

    const uint8_t *pThisTime = pBuf;
    Header candidateHeader;

    for (;;)
    {
        ptrdiff_t remaining = pBufEnd - pBuf;

        switch (m_state)
        {
            case State_Desynced:
            {
                if (remaining < 4)
                    return { bEndOfStream ? SyncStatus_Done : SyncStatus_NeedMoreData, (uint32_t)(pBuf - pThisTime) };

                if (decodeHeader(pBuf, &candidateHeader))
                {
                    // Ensure we have enough bytes to verify the following header (or hit EOF cleanly).
                    if (remaining < (ptrdiff_t)(candidateHeader.TotalFrameSize + GUARD_BUFFER_SIZE))
                    {
                        if (!bEndOfStream)
                            return { SyncStatus_NeedMoreData, (uint32_t)(pBuf - pThisTime) };

                        if (remaining < (ptrdiff_t)candidateHeader.TotalFrameSize)
                            return { SyncStatus_Done, (uint32_t)(pBuf - pThisTime) };

                        // Single complete frame at EOF with fewer than 4 bytes trailing.
                        if (remaining < (ptrdiff_t)(candidateHeader.TotalFrameSize + 4))
                        {
                            m_streamHeader = candidateHeader;
                            m_state        = State_Synced;
                            break;
                        }
                    }

                    // Require two consecutive compatible headers (current + next) to lock on.
                    Header nextHeader;
                    if (decodeHeader(pBuf + candidateHeader.TotalFrameSize, &nextHeader) &&
                        headersCompatible(candidateHeader, nextHeader))
                    {
                        m_streamHeader = candidateHeader;
                        m_state        = State_Synced;
                        break;
                    }
                }

                pBuf++;
                break;
            }

            case State_Synced:
            {
                if (remaining < 4)
                    return { bEndOfStream ? SyncStatus_Done : SyncStatus_NeedMoreData, (uint32_t)(pBuf - pThisTime) };

                // Must find a valid compatible header right where the previous frame ended.
                // If not, flush stale bit-reservoir bytes and drop back to State_Desynced
                // without skipping pBuf (in case pBuf begins a new compatible stream).
                if (!decodeHeader(pBuf, &candidateHeader) ||
                    !headersCompatible(m_streamHeader, candidateHeader))
                {
                    mdb.Reset();
                    m_state = State_Desynced;
                    break;
                }

                if (remaining < (ptrdiff_t)candidateHeader.TotalFrameSize)
                    return { bEndOfStream ? SyncStatus_Done : SyncStatus_NeedMoreData, (uint32_t)(pBuf - pThisTime) };

                return parseLockedFrame(pThisTime, candidateHeader, outFrame);
            }

            case State_ProbingFormatChange:
            case State_ProbingFreeFormat:
            default:
            {
                // Reserved future states fall back cleanly to State_Desynced.
                m_state = State_Desynced;
                break;
            }
        }
    }
}
