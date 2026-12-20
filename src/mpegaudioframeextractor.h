// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include <stdint.h>

#include "frame.h"
#include "maindatabuffer.h"

#define MAX_XING_DATA_SIZE      (256)
#define MAX_MPEG_FRAME_SIZE     (1729)
#define GUARD_BUFFER_SIZE       (38)    // 4 (header) + 2 (CRC) + 32 (max MPEG-1 stereo SideInfo)
#define MIN_MPEG_DATA_SIZE      ((MAX_MPEG_FRAME_SIZE * 2) + GUARD_BUFFER_SIZE)

enum SyncStatus
{
    SyncStatus_FrameTooLarge  = -3,
    SyncStatus_Layer3CRCError = -2,
    SyncStatus_SideInfoError  = -1,
    SyncStatus_Success        = 0,
    SyncStatus_NeedMoreData,
    SyncStatus_NotEnoughBRV,
    SyncStatus_Xing,
    SyncStatus_Done,
};

struct SyncResult
{
    SyncStatus  status;
    uint32_t    bytesUsed;
};

class MpegAudioFrameExtractor
{
protected:
    const uint8_t * pStart;
    const uint8_t * pBuf;
    const uint8_t * pBufEnd;
    bool            bEndOfStream;

    bool            m_hasSyncedHeader;
    Header          m_streamHeader;

    MainDataBuffer  mdb;

    bool            m_xingFound;
    uint32_t        m_xingDataSize;
    uint8_t         m_xingData[MAX_XING_DATA_SIZE];

public:
    MpegAudioFrameExtractor();

    void reset();
    void setData(const uint8_t *data, uint32_t dataLength);
    void setEndOfStream();

    SyncResult syncNextFrame(Frame &outFrame);
    uint32_t getBytesConsumed() const { return (pBuf && pStart) ? (uint32_t)(pBuf - pStart) : 0; }

    bool hasXingData() const { return m_xingFound; }
    const uint8_t *getXingData() const { return m_xingData; }
    uint32_t getXingDataSize() const { return m_xingDataSize; }
};
