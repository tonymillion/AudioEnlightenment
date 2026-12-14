// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include "mpegaudioframeextractor.h"

#include <stddef.h>
#include <string.h>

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
    {
        return { bEndOfStream ? SyncStatus_Done : SyncStatus_NeedMoreData, 0 };
    }

    const uint8_t *callStart = pBuf;

    for (;;)
    {
        ptrdiff_t remaining = pBufEnd - pBuf;

        // not even enough to decode a header
        if (remaining < 4)
        {
            uint32_t used = (uint32_t)(pBuf - callStart);
            return { bEndOfStream ? SyncStatus_Done : SyncStatus_NeedMoreData, used };
        }

        Header candidateHeader;
        if (!decodeHeader(pBuf, &candidateHeader))
        {
            pBuf++;
            continue;
        }

        if (m_hasSyncedHeader)
        {
            if (candidateHeader.MpegVersion     != m_streamHeader.MpegVersion ||
                candidateHeader.Layer           != m_streamHeader.Layer ||
                candidateHeader.SampleRateIndex != m_streamHeader.SampleRateIndex)
            {
                pBuf++;
                continue;
            }
        }

        if (!bEndOfStream)
        {
            if (remaining < (ptrdiff_t)(candidateHeader.TotalFrameSize + GUARD_BUFFER_SIZE))
            {
                uint32_t used = (uint32_t)(pBuf - callStart);
                return { SyncStatus_NeedMoreData, used };
            }

            if (!m_hasSyncedHeader)
            {
                Header nextHeader;
                if (!decodeHeader(pBuf + candidateHeader.TotalFrameSize, &nextHeader) ||
                    candidateHeader.MpegVersion     != nextHeader.MpegVersion ||
                    candidateHeader.Layer           != nextHeader.Layer ||
                    candidateHeader.SampleRateIndex != nextHeader.SampleRateIndex)
                {
                    pBuf++;
                    continue;
                }
            }
        }
        else
        {
            if (remaining < (ptrdiff_t)candidateHeader.TotalFrameSize)
            {
                uint32_t used = (uint32_t)(pBuf - callStart);
                return { SyncStatus_Done, used };
            }
        }

        uint32_t offset = 4;
        if (candidateHeader.CRCPresent)
        {
            // TODO: CRC-16 check on pBuf[2..3] + sideinfo / allocation bits
            offset += 2;
        }

        if (candidateHeader.Layer == LAYER3)
        {
            const uint8_t *pSideInfo = pBuf + offset;
            offset += candidateHeader.SideInfoSize;

            SideInfo candidateSideInfo;
            if (!decodeSideInfo(pSideInfo, candidateHeader, &candidateSideInfo))
            {
                pBuf++;
                continue;
            }

            const uint8_t *pAudioData = pBuf + offset;

            // Check for Xing / LAME Info header frame
            if (candidateHeader.AudioDataSize >= 4 &&
                (memcmp(pAudioData, "Xing", 4) == 0 || memcmp(pAudioData, "Info", 4) == 0))
            {
                uint32_t copyLen = candidateHeader.AudioDataSize;
                if (copyLen > MAX_XING_DATA_SIZE)
                    copyLen = MAX_XING_DATA_SIZE;

                memcpy(m_xingData, pAudioData, copyLen);
                m_xingDataSize = copyLen;
                m_xingFound    = true;

                m_streamHeader    = candidateHeader;
                m_hasSyncedHeader = true;

                pBuf += candidateHeader.TotalFrameSize;
                uint32_t used = (uint32_t)(pBuf - callStart);
                return { SyncStatus_Xing, used };
            }

            bool hasEnoughBRV = mdb.adddata(pAudioData, candidateHeader.AudioDataSize, candidateSideInfo.MainDataBegin);

            m_streamHeader    = candidateHeader;
            m_hasSyncedHeader = true;

            pBuf += candidateHeader.TotalFrameSize;
            uint32_t used = (uint32_t)(pBuf - callStart);
            if (!hasEnoughBRV)
            {
                return { SyncStatus_NotEnoughBRV, used };
            }

            uint32_t totalBits = 0;
            uint32_t granules  = (candidateHeader.MpegVersion == MPEG1) ? 2 : 1;
            for (uint32_t gr = 0; gr < granules; gr++)
            {
                for (uint32_t ch = 0; ch < candidateHeader.Channels; ch++)
                {
                    totalBits += candidateSideInfo.grinf[gr][ch].Part23Length;
                }
            }

            uint32_t neededBytes = (totalBits + 7) >> 3;
            if (neededBytes > MAX_FRAME_DATA_SIZE - 4)
            {
                // Corrupt Part23Length exceeding max reservoir size
                return { SyncStatus_NotEnoughBRV, used };
            }

            outFrame.header        = candidateHeader;
            outFrame.si            = candidateSideInfo;
            outFrame.frameDataSize = neededBytes;

            // Zero trailing guard bytes for bitstream::getbits() 32-bit lookahead
            if (neededBytes > 0)
            {
                mdb.ExtractBytes(outFrame.frameData, neededBytes);
            }
            memset(outFrame.frameData + neededBytes, 0, 4);

            return { SyncStatus_Success, used };
        }
        else
        {
            // Layer I and Layer II: no SideInfo, no Xing, no Bit Reservoir
            const uint8_t *pAudioData = pBuf + offset;

            if (candidateHeader.AudioDataSize > MAX_FRAME_DATA_SIZE - 4)
            {
                pBuf++;
                continue;
            }

            m_streamHeader    = candidateHeader;
            m_hasSyncedHeader = true;

            outFrame.header        = candidateHeader;
            memset(&outFrame.si, 0, sizeof(SideInfo));
            outFrame.frameDataSize = candidateHeader.AudioDataSize;

            memcpy(outFrame.frameData, pAudioData, candidateHeader.AudioDataSize);
            memset(outFrame.frameData + candidateHeader.AudioDataSize, 0, 4);

            pBuf += candidateHeader.TotalFrameSize;
            uint32_t used = (uint32_t)(pBuf - callStart);
            return { SyncStatus_Success, used };
        }
    }
}
