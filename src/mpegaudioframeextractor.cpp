// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include "mpegaudioframeextractor.h"

#include <stddef.h>
#include <string.h>

#include "crc16.h"

MpegAudioFrameExtractor::MpegAudioFrameExtractor()
{
    reset();
}

void MpegAudioFrameExtractor::reset()
{
    pStart          = nullptr;
    pBuf            = nullptr;
    pBufEnd         = nullptr;
    bEndOfStream    = false;

    m_hasSyncedHeader = false;
    memset(&m_streamHeader, 0, sizeof(Header));

    m_xingFound     = false;
    m_xingDataSize  = 0;
    memset(m_xingData, 0, sizeof(m_xingData));

    mdb.Reset();
}

void MpegAudioFrameExtractor::setData(const uint8_t *data, uint32_t dataLength)
{
    pStart  = data;
    pBuf    = data;
    pBufEnd = data ? (data + dataLength) : nullptr;
}

void MpegAudioFrameExtractor::setEndOfStream()
{
    bEndOfStream = true;
}

SyncResult MpegAudioFrameExtractor::syncNextFrame(Frame &outFrame)
{
    if (!pBuf || !pBufEnd)
        return { bEndOfStream ? SyncStatus_Done : SyncStatus_NeedMoreData, 0 };

    const uint8_t *pThisTime = pBuf;
    Header candidateHeader;

    for (;;)
    {
        ptrdiff_t remaining = pBufEnd - pBuf;

        if (remaining < 4)
            return { bEndOfStream ? SyncStatus_Done : SyncStatus_NeedMoreData, (uint32_t)(pBuf - pThisTime) };

        if (decodeHeader(pBuf, &candidateHeader))
        {
            bool compatible = !m_hasSyncedHeader ||
                (candidateHeader.MpegVersion     == m_streamHeader.MpegVersion &&
                 candidateHeader.Layer           == m_streamHeader.Layer &&
                 candidateHeader.SampleRateIndex == m_streamHeader.SampleRateIndex);

            if (compatible)
            {
                // Stream-locked path: previous frame was good and this compatible header
                // sits at the exact byte predicted by the previous frame.
                if (m_hasSyncedHeader && pBuf == pThisTime)
                {
                    if (remaining < (ptrdiff_t)candidateHeader.TotalFrameSize)
                    {
                        if (!bEndOfStream)
                            return { SyncStatus_NeedMoreData, (uint32_t)(pBuf - pThisTime) };

                        return { SyncStatus_Done, (uint32_t)(pBuf - pThisTime) };
                    }
                    break;
                }

                // De-synced path: require two consecutive compatible headers (current + next).
                if (remaining < (ptrdiff_t)(candidateHeader.TotalFrameSize + GUARD_BUFFER_SIZE))
                {
                    if (!bEndOfStream)
                        return { SyncStatus_NeedMoreData, (uint32_t)(pBuf - pThisTime) };

                    if (remaining < (ptrdiff_t)candidateHeader.TotalFrameSize)
                        return { SyncStatus_Done, (uint32_t)(pBuf - pThisTime) };

                    // At EOF with at least one full frame left; verify next header if >= 4 bytes follow
                    if (remaining < (ptrdiff_t)(candidateHeader.TotalFrameSize + 4))
                        break;
                }

                // Check the next header follows this one (prevents bad sync)
                Header nextHeader;
                if (decodeHeader(pBuf + candidateHeader.TotalFrameSize, &nextHeader) &&
                    candidateHeader.MpegVersion     == nextHeader.MpegVersion &&
                    candidateHeader.Layer           == nextHeader.Layer &&
                    candidateHeader.SampleRateIndex == nextHeader.SampleRateIndex)
                {
                    break;
                }
            }
        }

        pBuf++;
    }

    // If we skipped over a gap/tag while already locked, flush stale reservoir bytes
    if ((pBuf > pThisTime) && m_hasSyncedHeader)
        mdb.Reset();

    const uint8_t *pFrameStart = pBuf;
    pBuf += 4;

    // If the Frame has a CRC we need to extract it. Because the CRC uses two bytes of the Header data across
    // all layers and the layer decoders dont have visibility of the raw bytes, we update the computed CRC here
    // and store it on the Frame for later verification.
    if (candidateHeader.CRCPresent)
    {
        // grab the CRC bytes and store them on the frame
        outFrame.crc = (pBuf[0] << 8) | pBuf[1];

        crc16Reset(&outFrame.computedCRC);
        pBuf += 2;

        // ok the CRC is present, the CRC uses the last two bytes of the header in all layers
        // so since we have the header bytes here lets pre-load them so that the layer1 and 2 decoders
        // dont need to worry about the header bytes
        // This is basically a quick optimization because all layers use the last two bytes of the header data
        crc16UpdateBytes(&outFrame.computedCRC, pFrameStart + 2, 2);
    }
    else
    {
        outFrame.crc = 0;
    }

    if (candidateHeader.Layer != LAYER3)
    {
        if (candidateHeader.AudioDataSize > MAX_FRAME_DATA_SIZE - 4)
        {
            pBuf = m_hasSyncedHeader ? (pFrameStart + candidateHeader.TotalFrameSize) : (pFrameStart + 1);
            return { SyncStatus_FrameTooLarge, (uint32_t)(pBuf - pThisTime) };
        }

        m_streamHeader    = candidateHeader;
        m_hasSyncedHeader = true;

        outFrame.header        = candidateHeader;
        memset(&outFrame.si, 0, sizeof(SideInfo));
        outFrame.frameDataSize = candidateHeader.AudioDataSize;

        memcpy(outFrame.frameData, pBuf, candidateHeader.AudioDataSize);
        memset(outFrame.frameData + candidateHeader.AudioDataSize, 0, 4);

        pBuf += candidateHeader.AudioDataSize;
        return { SyncStatus_Success, (uint32_t)(pBuf - pThisTime) };
    }

    // For Layer3 we verify the CRC here in the Frame Extractor... we can do this because unlike
    // Layer1 and Layer2 the Layer3 CRC is based on a specific number of bytes (the SideInfo) and
    // does not include any of the audio data (which is variable length). So we can verify the CRC
    // here before we even decode the SideInfo.
    if (candidateHeader.CRCPresent)
    {
        // update the CRC with the SideInfo bytes and verify it matches the CRC from the frame
        crc16UpdateBytes(&outFrame.computedCRC, pBuf, candidateHeader.SideInfoSize);
        if (!crc16Verify(outFrame.computedCRC, outFrame.crc))
        {
            if (m_hasSyncedHeader)
            {
                mdb.Reset();
                pBuf = pFrameStart + candidateHeader.TotalFrameSize;
            }
            else
            {
                pBuf = pFrameStart + 1;
            }
            return { SyncStatus_Layer3CRCError, (uint32_t)(pBuf - pThisTime) };
        }
    }

    if (!decodeSideInfo(pBuf, candidateHeader, &outFrame.si))
    {
        if (m_hasSyncedHeader)
        {
            mdb.Reset();
            pBuf = pFrameStart + candidateHeader.TotalFrameSize;
        }
        else
        {
            pBuf = pFrameStart + 1;
        }
        return { SyncStatus_SideInfoError, (uint32_t)(pBuf - pThisTime) };
    }
    pBuf += candidateHeader.SideInfoSize;

    // Now we're at MAIN DATA
    if (candidateHeader.AudioDataSize >= 4 &&
        (memcmp(pBuf, "Info", 4) == 0 || memcmp(pBuf, "Xing", 4) == 0))
    {
        uint32_t copyLen = candidateHeader.AudioDataSize;
        if (copyLen > MAX_XING_DATA_SIZE)
            copyLen = MAX_XING_DATA_SIZE;

        memcpy(m_xingData, pBuf, copyLen);
        m_xingDataSize = copyLen;
        m_xingFound    = true;

        m_streamHeader    = candidateHeader;
        m_hasSyncedHeader = true;

        mdb.Reset();
        pBuf += candidateHeader.AudioDataSize;
        return { SyncStatus_Xing, (uint32_t)(pBuf - pThisTime) };
    }

    bool hasEnoughBRV = mdb.adddata(pBuf, candidateHeader.AudioDataSize, outFrame.si.MainDataBegin);

    m_streamHeader    = candidateHeader;
    m_hasSyncedHeader = true;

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
