// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#pragma once

#include <stdint.h>

#include "mpegaudioframeextractor.h"

// MpegAudioFrameExtractorV2:
// Explicit state-machine drop-in replacement for MpegAudioFrameExtractor.
//
// Caller contract for syncNextFrame(outFrame):
//   - SyncStatus_Success (0):
//       The ONLY return code where outFrame is completely populated and safe
//       to pass to a layer1/layer2/layer3 decoder.
//   - Negative values (SyncStatus_SideInfoError, SyncStatus_Layer3CRCError,
//     SyncStatus_FrameTooLarge):
//       A frame was recognized at the stream-locked boundary but failed
//       validation. The bit reservoir has been reset and pBuf has jumped past
//       the bad frame. Real-time players may emit a frame of silence to keep
//       tempo; offline tools can count/skip it. Do NOT decode outFrame.
//   - SyncStatus_Xing:
//       A Xing/Info metadata frame was consumed. Read it via getXingData() /
//       getXingDataSize(). Do NOT decode outFrame.
//   - SyncStatus_NotEnoughBRV:
//       A valid Layer III frame was fed into the bit reservoir, but there is
//       not yet enough main_data accumulated to decode it. Continue calling.
//       Do NOT decode outFrame.
//   - SyncStatus_NeedMoreData / SyncStatus_Done:
//       Wait for more input data (streaming) or stop (end of stream).
//       Do NOT decode outFrame.

class MpegAudioFrameExtractorV2
{
public:
    enum State
    {
        // No trusted previous frame. Scans byte-by-byte for two consecutive
        // compatible MPEG headers (current + next) before locking onto a stream.
        State_Desynced,

        // Stream-locked. Expects a valid compatible header immediately at pBuf
        // (zero skipped bytes). Trusts the previous frame's alignment so the
        // final audio frame before trailing ID3v1/APEv2/junk is preserved.
        // Drops back to State_Desynced as soon as pBuf does not start with a
        // valid compatible header.
        State_Synced,

        // Reserved for future 2-frame lookahead mid-stream sample rate / format
        // change detection (e.g. 44.1 kHz -> 48 kHz).
        State_ProbingFormatChange,

        // Reserved for future free-format (bitrate_index == 0) frame size lock.
        State_ProbingFreeFormat,
    };

protected:
    const uint8_t * pStart;
    const uint8_t * pBuf;
    const uint8_t * pBufEnd;
    bool            bEndOfStream;

    State           m_state;
    Header          m_streamHeader;

    MainDataBuffer  mdb;

    bool            m_xingFound;
    uint32_t        m_xingDataSize;
    uint8_t         m_xingData[MAX_XING_DATA_SIZE];

    static bool headersCompatible(const Header &a, const Header &b);
    SyncResult parseLockedFrame(const uint8_t *pThisTime, const Header &candidateHeader, Frame &outFrame);

public:
    MpegAudioFrameExtractorV2();

    void reset();
    void setData(const uint8_t *data, uint32_t dataLength);
    void setEndOfStream();

    // Advances the state machine and returns the next frame event.
    // ONLY decode outFrame when the returned status == SyncStatus_Success.
    SyncResult syncNextFrame(Frame &outFrame);

    uint32_t getBytesConsumed() const { return (pBuf && pStart) ? (uint32_t)(pBuf - pStart) : 0; }
    State getState() const { return m_state; }

    bool hasXingData() const { return m_xingFound; }
    const uint8_t *getXingData() const { return m_xingData; }
    uint32_t getXingDataSize() const { return m_xingDataSize; }
};
