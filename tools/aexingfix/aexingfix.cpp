// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#include <cstring>
#include <string>
#include <vector>

#include "header.h"
#include "mpegaudioframeextractorv2.h"
#include "xingheader.h"

// Exactly 9 printable ASCII characters (pad with spaces if shorter)
#define AEFIX_TAG_STR       "AEFix 1.0"
#define AEFIX_TOC_TOLERANCE 1

static const char *mpegVersionName(uint32_t version)
{
    switch (version)
    {
        case MPEG1:  return "MPEG-1";
        case MPEG2:  return "MPEG-2";
        case MPEG25: return "MPEG-2.5";
        default:     return "MPEG";
    }
}

static const char *layerName(uint32_t layer)
{
    if (layer == LAYER1)
    {
        return "Layer I";
    }
    if (layer == LAYER2)
    {
        return "Layer II";
    }
    if (layer == LAYER3)
    {
        return "Layer III";
    }
    return "Unknown";
}

static const char *vbrMethodName(uint8_t method)
{
    switch (method)
    {
        case 1:  return "CBR";
        case 2:  return "ABR";
        case 3:  return "VBR-old";
        case 4:  return "VBR-new";
        case 5:  return "VBR-mt";
        case 6:  return "VBR (full)";
        case 8:  return "CBR (2-pass)";
        case 9:  return "ABR (2-pass)";
        default: return "Unknown";
    }
}

static void debugPrint(int currentLevel, int minLevel, bool quiet, const char *fmt, ...)
{
    if (quiet || currentLevel < minLevel)
    {
        return;
    }
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
}

static inline void writeBE16(uint8_t *p, uint16_t v)
{
    p[0] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[1] = static_cast<uint8_t>(v & 0xFFu);
}

static inline void writeBE32(uint8_t *p, uint32_t v)
{
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<uint8_t>(v & 0xFFu);
}

static bool isPre390LAME(const char *encoderVersion)
{
    if (encoderVersion[0] != 'L' ||
        encoderVersion[1] != 'A' ||
        encoderVersion[2] != 'M' ||
        encoderVersion[3] != 'E')
    {
        return false;
    }

    uint32_t idx = 4;
    if (encoderVersion[idx] < '0' || encoderVersion[idx] > '9')
    {
        return false;
    }

    uint32_t major = 0;
    while (encoderVersion[idx] >= '0' && encoderVersion[idx] <= '9')
    {
        major = major * 10u + static_cast<uint32_t>(encoderVersion[idx] - '0');
        idx++;
    }

    if (major < 3)
    {
        return true;
    }
    if (major > 3)
    {
        return false;
    }
    if (encoderVersion[idx] != '.')
    {
        return false;
    }
    idx++;
    if (encoderVersion[idx] < '0' || encoderVersion[idx] > '9')
    {
        return false;
    }

    uint32_t minor = 0;
    while (encoderVersion[idx] >= '0' && encoderVersion[idx] <= '9')
    {
        minor = minor * 10u + static_cast<uint32_t>(encoderVersion[idx] - '0');
        idx++;
    }

    return minor < 90;
}

static uint32_t findHeaderMatchingEnd(const uint8_t *mapped,
                                      uint32_t searchStart,
                                      uint32_t frameEnd,
                                      bool hasRef,
                                      const Header &refHdr,
                                      Header &outHdr)
{
    // Scan backwards from frameEnd - 4 to searchStart for a valid header
    // whose TotalFrameSize lands cleanly on frameEnd.
    if (frameEnd < 4 || frameEnd <= searchStart)
    {
        return frameEnd;
    }

    uint32_t earliest = searchStart;
    if (frameEnd > 2048u && (frameEnd - 2048u) > earliest)
    {
        earliest = frameEnd - 2048u;
    }

    uint32_t p = frameEnd - 4;
    for (;;)
    {
        Header h{};
        if (decodeHeader(mapped + p, &h))
        {
            bool compatible = !hasRef ||
                (h.MpegVersion == refHdr.MpegVersion &&
                 h.Layer == refHdr.Layer &&
                 h.SampleRateIndex == refHdr.SampleRateIndex);

            if (compatible && p + h.TotalFrameSize == frameEnd)
            {
                outHdr = h;
                return p;
            }
        }

        if (p == earliest)
        {
            break;
        }
        p--;
    }

    return frameEnd;
}

static bool buildMpegHeaderBytes(const Header &streamHdr,
                                 uint32_t bitrateIndex,
                                 uint8_t outBytes[4],
                                 Header &outBuiltHdr)
{
    uint8_t versionBits = 3; // MPEG-1
    if (streamHdr.MpegVersion == MPEG2)
    {
        versionBits = 2;
    }
    else if (streamHdr.MpegVersion == MPEG25)
    {
        versionBits = 0;
    }

    uint8_t layerBits = 1; // Layer III
    if (streamHdr.Layer == LAYER2)
    {
        layerBits = 2;
    }
    else if (streamHdr.Layer == LAYER1)
    {
        layerBits = 3;
    }

    outBytes[0] = 0xFFu;
    outBytes[1] = static_cast<uint8_t>(0xE0u | ((versionBits & 0x03u) << 3) | ((layerBits & 0x03u) << 1) | 0x01u); // protectionBit=1 (no CRC)
    outBytes[2] = static_cast<uint8_t>(((bitrateIndex & 0x0Fu) << 4) | ((streamHdr.SampleRateIndex & 0x03u) << 2));
    outBytes[3] = static_cast<uint8_t>((streamHdr.Mode & 0x03u) << 6);

    return decodeHeader(outBytes, &outBuiltHdr) != 0;
}

static uint32_t pickXingFrameHeader(const Header &streamHdr,
                                    uint32_t minRequiredBytes,
                                    uint8_t outHdrBytes[4],
                                    Header &outBuiltHdr)
{
    for (uint32_t brIdx = 1; brIdx <= 14; brIdx++)
    {
        uint8_t hdrBytes[4];
        Header built{};
        if (!buildMpegHeaderBytes(streamHdr, brIdx, hdrBytes, built))
        {
            continue;
        }
        if (built.TotalFrameSize >= minRequiredBytes)
        {
            std::memcpy(outHdrBytes, hdrBytes, 4);
            outBuiltHdr = built;
            return built.TotalFrameSize;
        }
    }
    return 0;
}

static void computeTOC(const std::vector<uint32_t> &frameOffsets,
                       uint32_t xingFrameSize,
                       uint32_t audioStartOffset,
                       uint32_t totalMpegBytes,
                       uint8_t outTOC[100])
{
    uint64_t numFrames = frameOffsets.size();
    if (numFrames == 0 || totalMpegBytes == 0)
    {
        std::memset(outTOC, 0, 100);
        return;
    }

    for (uint32_t i = 0; i < 100; i++)
    {
        uint64_t idx = (static_cast<uint64_t>(i) * numFrames) / 100ULL;
        if (idx >= numFrames)
        {
            idx = numFrames - 1;
        }

        uint64_t relOffset = static_cast<uint64_t>(xingFrameSize) +
                             static_cast<uint64_t>(frameOffsets[idx] - audioStartOffset);
        uint64_t val = (relOffset * 256ULL) / static_cast<uint64_t>(totalMpegBytes);
        if (val > 255ULL)
        {
            val = 255ULL;
        }
        outTOC[i] = static_cast<uint8_t>(val);
    }
}

struct Options
{
    bool write    = false;
    bool force    = false;
    bool noLame   = false;
    bool noMtime  = false;
    bool quiet    = false;
    int  verbose  = 0;
};

struct ScanResult
{
    bool                  ok = false;
    bool                  hasRefHeader = false;
    Header                streamHeader{};

    bool                  hasXingFrame = false;
    uint32_t              xingStart = 0;
    uint32_t              xingEnd = 0;
    Header                xingFrameHeader{};
    XingHeader            xing{};
    bool                  hasRawLameExt = false;
    uint8_t               rawLameExt[36];

    bool                  hasAudio = false;
    uint32_t              audioStart = 0;
    uint32_t              audioEnd = 0;
    uint32_t              audioBytes = 0;
    uint64_t              frameCount = 0;
    uint64_t              errorCount = 0;
    uint64_t              bitrateSum = 0;
    uint32_t              minBitrate = 0;
    uint32_t              maxBitrate = 0;

    std::vector<uint32_t> frameOffsets;
    std::vector<uint32_t> errorOffsets;
};

static ScanResult scanFile(const uint8_t *mapped, size_t fileSize)
{
    ScanResult scan;
    std::memset(scan.rawLameExt, 0, sizeof(scan.rawLameExt));

    MpegAudioFrameExtractorV2 extractor;
    extractor.setData(mapped, static_cast<uint32_t>(fileSize));
    extractor.setEndOfStream();

    Frame frame{};
    uint32_t prevPos = 0;

    for (;;)
    {
        SyncResult res = extractor.syncNextFrame(frame);

        if (res.status == SyncStatus_Done || res.status == SyncStatus_NeedMoreData)
        {
            break;
        }

        uint32_t endPos = extractor.getBytesConsumed();

        if (res.status == SyncStatus_Xing)
        {
            Header xh{};
            uint32_t xStart = findHeaderMatchingEnd(mapped, prevPos, endPos, scan.hasRefHeader, scan.streamHeader, xh);
            if (!scan.hasXingFrame && xStart < endPos)
            {
                scan.hasXingFrame = true;
                scan.xingStart = xStart;
                scan.xingEnd = endPos;
                scan.xingFrameHeader = xh;
                if (!scan.hasRefHeader)
                {
                    scan.streamHeader = xh;
                    scan.hasRefHeader = true;
                }

                if (extractor.hasXingData())
                {
                    decodeXingHeader(extractor.getXingData(), extractor.getXingDataSize(), &scan.xing);

                    // Grab exact raw 36-byte LAME extension if present so we can preserve it verbatim
                    if (scan.xing.hasLAMEHeader)
                    {
                        uint32_t xOff = 8;
                        if (scan.xing.hasFrames)  { xOff += 4; }
                        if (scan.xing.hasBytes)   { xOff += 4; }
                        if (scan.xing.hasTOC)     { xOff += 100; }
                        if (scan.xing.hasQuality) { xOff += 4; }

                        if (xOff + 36 <= extractor.getXingDataSize())
                        {
                            std::memcpy(scan.rawLameExt, extractor.getXingData() + xOff, 36);
                            scan.hasRawLameExt = true;
                        }
                    }
                }
            }
            prevPos = endPos;
            continue;
        }

        if (res.status < 0)
        {
            scan.errorCount++;
            scan.errorOffsets.push_back(prevPos);
            prevPos = endPos;
            continue;
        }

        if (res.status == SyncStatus_Success || res.status == SyncStatus_NotEnoughBRV)
        {
            Header h{};
            uint32_t fStart = findHeaderMatchingEnd(mapped, prevPos, endPos, scan.hasRefHeader, scan.streamHeader, h);
            if (fStart < endPos)
            {
                if (!scan.hasRefHeader)
                {
                    scan.streamHeader = h;
                    scan.hasRefHeader = true;
                }
                if (!scan.hasAudio)
                {
                    scan.hasAudio = true;
                    scan.audioStart = fStart;
                }
                scan.audioEnd = endPos;
                scan.frameCount++;
                scan.frameOffsets.push_back(fStart);

                uint32_t bps = h.Bitrate;
                scan.bitrateSum += bps;
                if (scan.minBitrate == 0 || bps < scan.minBitrate)
                {
                    scan.minBitrate = bps;
                }
                if (bps > scan.maxBitrate)
                {
                    scan.maxBitrate = bps;
                }
            }
            prevPos = endPos;
            continue;
        }

        prevPos = endPos;
    }

    if (scan.hasAudio && scan.audioEnd > scan.audioStart)
    {
        scan.audioBytes = scan.audioEnd - scan.audioStart;
        scan.ok = (scan.streamHeader.Layer == LAYER3);
    }

    return scan;
}

static bool writeXingPayload(uint8_t *frameBuf,
                             uint32_t frameSize,
                             const Header &frameHdr,
                             bool isVBR,
                             uint32_t frames,
                             uint32_t totalBytes,
                             const uint8_t toc[100],
                             bool hasQuality,
                             uint32_t quality,
                             bool writeLameExt,
                             const uint8_t *lameExtBytes)
{
    uint32_t offset = 4 + frameHdr.SideInfoSize;
    uint32_t needed = offset + 8 + 4 + 4 + 100 + (hasQuality ? 4u : 0u) + (writeLameExt ? 36u : 0u);
    if (needed > frameSize)
    {
        return false;
    }

    std::memset(frameBuf + 4, 0, frameSize - 4);

    std::memcpy(frameBuf + offset, isVBR ? "Xing" : "Info", 4);
    offset += 4;

    uint32_t flags = XING_FLAG_FRAMES | XING_FLAG_BYTES | XING_FLAG_TOC;
    if (hasQuality)
    {
        flags |= XING_FLAG_QUALITY;
    }
    writeBE32(frameBuf + offset, flags);
    offset += 4;

    writeBE32(frameBuf + offset, frames);
    offset += 4;

    writeBE32(frameBuf + offset, totalBytes);
    offset += 4;

    std::memcpy(frameBuf + offset, toc, 100);
    offset += 100;

    if (hasQuality)
    {
        writeBE32(frameBuf + offset, quality);
        offset += 4;
    }

    if (writeLameExt && lameExtBytes)
    {
        std::memcpy(frameBuf + offset, lameExtBytes, 36);
    }

    return true;
}

static bool processFile(const char *path, const Options &opts)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
    {
        fprintf(stderr, "%s: failed to open (%s)\n", path, strerror(errno));
        return false;
    }

    struct stat st{};
    if (fstat(fd, &st) < 0 || st.st_size <= 0)
    {
        fprintf(stderr, "%s: failed to stat or empty file\n", path);
        close(fd);
        return false;
    }

    const size_t fileSize = static_cast<size_t>(st.st_size);
    const uint8_t *mapped = static_cast<const uint8_t *>(
        mmap(nullptr, fileSize, PROT_READ, MAP_PRIVATE, fd, 0));
    close(fd);

    if (mapped == MAP_FAILED)
    {
        fprintf(stderr, "%s: mmap failed (%s)\n", path, strerror(errno));
        return false;
    }

    ScanResult scan = scanFile(mapped, fileSize);
    if (!scan.hasAudio)
    {
        fprintf(stderr, "%s: no valid MPEG audio frames found\n", path);
        munmap(const_cast<uint8_t *>(mapped), fileSize);
        return false;
    }

    if (scan.streamHeader.Layer != LAYER3)
    {
        if (!opts.quiet)
        {
            printf("%s\n", path);
            printf("  Stream: %s %s | %u Hz | %u ch | %llu frames | %u bytes\n",
                   mpegVersionName(scan.streamHeader.MpegVersion),
                   layerName(scan.streamHeader.Layer),
                   scan.streamHeader.SampleRate,
                   scan.streamHeader.Channels,
                   static_cast<unsigned long long>(scan.frameCount),
                   scan.audioBytes);
            printf("  Action: SKIP (Xing/Info headers are Layer III only)\n\n");
        }
        munmap(const_cast<uint8_t *>(mapped), fileSize);
        return true;
    }

    bool isVBR = (scan.minBitrate != scan.maxBitrate);
    uint32_t avgBitrateKbps = static_cast<uint32_t>((scan.bitrateSum / scan.frameCount) / 1000);
    bool pre390Lame = scan.xing.hasLAMEHeader && isPre390LAME(scan.xing.lameHeader.EncoderVersion);

    // Determine exact prefix (ID3v2, etc.) and suffix (ID3v1/APEv2, etc.) spans
    uint32_t prefixEnd = scan.hasXingFrame ? scan.xingStart : scan.audioStart;
    uint32_t suffixStart = scan.audioEnd;

    // Decide what LAME extension to write if we rewrite/add
    bool writeLameExt = false;
    uint8_t lameExtOut[36];
    std::memset(lameExtOut, 0, sizeof(lameExtOut));

    if (scan.xing.hasLAMEHeader)
    {
        if (pre390Lame)
        {
            // Keep original encoder string, zero out the 27 garbage bytes after it
            writeLameExt = true;
            std::memcpy(lameExtOut, scan.xing.lameHeader.EncoderVersion, 9);
        }
        else if (scan.hasRawLameExt)
        {
            // Preserve existing valid LAME 3.90+ / Lavc extension verbatim, refresh MusicLength
            writeLameExt = true;
            std::memcpy(lameExtOut, scan.rawLameExt, 36);
            writeBE32(lameExtOut + 28, scan.audioBytes);
        }
    }
    else if (!opts.noLame)
    {
        writeLameExt = true;
        std::memset(lameExtOut, ' ', 9);
        size_t tagLen = std::strlen(AEFIX_TAG_STR);
        if (tagLen > 9)
        {
            tagLen = 9;
        }
        std::memcpy(lameExtOut, AEFIX_TAG_STR, tagLen);
        lameExtOut[9] = static_cast<uint8_t>(isVBR ? 3 : 1); // 3=VBR-old, 1=CBR
        uint32_t abrVal = isVBR ? avgBitrateKbps : (scan.minBitrate / 1000);
        if (abrVal > 255)
        {
            abrVal = 255;
        }
        lameExtOut[20] = static_cast<uint8_t>(abrVal);
        writeBE32(lameExtOut + 28, scan.audioBytes);
    }

    bool keepQuality = scan.hasXingFrame && scan.xing.hasQuality;
    uint32_t qualityVal = keepQuality ? scan.xing.Quality : 0u;

    uint32_t payloadNeeded = 8 + 4 + 4 + 100 + (keepQuality ? 4u : 0u) + (writeLameExt ? 36u : 0u);
    uint32_t existingXingSize = scan.hasXingFrame ? (scan.xingEnd - scan.xingStart) : 0u;
    bool canPatchInPlace = scan.hasXingFrame &&
                           (4u + scan.xingFrameHeader.SideInfoSize + payloadNeeded <= existingXingSize);

    uint8_t newHdrBytes[4] = { 0, 0, 0, 0 };
    Header newFrameHdr{};
    uint32_t newXingSize = 0;

    if (canPatchInPlace)
    {
        std::memcpy(newHdrBytes, mapped + scan.xingStart, 4);
        newFrameHdr = scan.xingFrameHeader;
        newXingSize = existingXingSize;
    }
    else
    {
        uint32_t minBytes = 4u + scan.streamHeader.SideInfoSize + payloadNeeded;
        newXingSize = pickXingFrameHeader(scan.streamHeader, minBytes, newHdrBytes, newFrameHdr);
        if (newXingSize == 0)
        {
            fprintf(stderr, "%s: could not choose a valid Xing frame bitrate\n", path);
            munmap(const_cast<uint8_t *>(mapped), fileSize);
            return false;
        }
    }

    uint32_t totalMpegBytes = newXingSize + scan.audioBytes;
    uint8_t expectedTOC[100];
    computeTOC(scan.frameOffsets, newXingSize, scan.audioStart, totalMpegBytes, expectedTOC);

    // Build list of recommended actions
    std::vector<std::string> actions;
    bool tocDiff = false;
    uint32_t tocDiffCount = 0;
    uint32_t maxTocDelta = 0;

    if (!scan.hasXingFrame)
    {
        actions.push_back(isVBR ? "ADD Xing HEADER" : "ADD Info HEADER");
        if (!opts.noLame)
        {
            actions.push_back(std::string("ADD ") + AEFIX_TAG_STR + " HEADER");
        }
    }
    else
    {
        if (scan.xing.isVBR != isVBR)
        {
            actions.push_back(isVBR ? "FIX TAG (Info->Xing)" : "FIX TAG (Xing->Info)");
        }
        if (!scan.xing.hasFrames || scan.xing.Frames != static_cast<uint32_t>(scan.frameCount))
        {
            actions.push_back("FIX FRAMES");
        }
        if (!scan.xing.hasBytes || scan.xing.Bytes != totalMpegBytes)
        {
            actions.push_back("FIX BYTES");
        }
        if (!scan.xing.hasTOC)
        {
            actions.push_back("ADD TOC");
        }
        else
        {
            for (uint32_t i = 0; i < 100; i++)
            {
                int d = static_cast<int>(scan.xing.TOC[i]) - static_cast<int>(expectedTOC[i]);
                if (d < 0)
                {
                    d = -d;
                }
                if (static_cast<uint32_t>(d) > maxTocDelta)
                {
                    maxTocDelta = static_cast<uint32_t>(d);
                }
                if (d > AEFIX_TOC_TOLERANCE)
                {
                    tocDiff = true;
                    tocDiffCount++;
                }
            }
            if (tocDiff)
            {
                actions.push_back("FIX TOC");
            }
        }
        if (pre390Lame)
        {
            actions.push_back("REPAIR LAME <3.90 HEADER");
        }
    }

    bool needsWrite = !actions.empty() || opts.force;
    if (actions.empty() && opts.force)
    {
        actions.push_back("FORCE REWRITE");
    }

    if (!opts.quiet)
    {
        printf("%s\n", path);
        if (isVBR)
        {
            printf("  Stream: %s %s | %u Hz | %u ch | VBR (%u-%u kbps, avg %u kbps) | %llu frames | %u bytes\n",
                   mpegVersionName(scan.streamHeader.MpegVersion),
                   layerName(scan.streamHeader.Layer),
                   scan.streamHeader.SampleRate,
                   scan.streamHeader.Channels,
                   scan.minBitrate / 1000,
                   scan.maxBitrate / 1000,
                   avgBitrateKbps,
                   static_cast<unsigned long long>(scan.frameCount),
                   totalMpegBytes);
        }
        else
        {
            printf("  Stream: %s %s | %u Hz | %u ch | CBR %u kbps | %llu frames | %u bytes\n",
                   mpegVersionName(scan.streamHeader.MpegVersion),
                   layerName(scan.streamHeader.Layer),
                   scan.streamHeader.SampleRate,
                   scan.streamHeader.Channels,
                   scan.minBitrate / 1000,
                   static_cast<unsigned long long>(scan.frameCount),
                   totalMpegBytes);
        }

        if (scan.hasXingFrame)
        {
            printf("  %s:   present (Frames: %s%u, Bytes: %s%u, TOC: %s",
                   scan.xing.isVBR ? "Xing" : "Info",
                   scan.xing.hasFrames ? "" : "missing/",
                   scan.xing.Frames,
                   scan.xing.hasBytes ? "" : "missing/",
                   scan.xing.Bytes,
                   scan.xing.hasTOC ? "yes" : "no");
            if (scan.xing.hasQuality)
            {
                printf(", Quality: %u", scan.xing.Quality);
            }
            printf(")\n");
        }
        else
        {
            printf("  Xing:   none\n");
        }

        if (scan.xing.hasLAMEHeader)
        {
            if (pre390Lame)
            {
                printf("  LAME:   %s (pre-3.90, extended fields invalid)\n",
                       scan.xing.lameHeader.EncoderVersion);
            }
            else if (scan.xing.hasLAMEExtendedInfo)
            {
                printf("  LAME:   %s (%s, delay %u, pad %u)\n",
                       scan.xing.lameHeader.EncoderVersion,
                       vbrMethodName(scan.xing.lameHeader.VBRMethod),
                       scan.xing.lameHeader.EncoderDelay,
                       scan.xing.lameHeader.EncoderPadding);
            }
            else
            {
                printf("  LAME:   %s\n", scan.xing.lameHeader.EncoderVersion);
            }
        }
        else
        {
            printf("  LAME:   none\n");
        }

        if (actions.empty())
        {
            printf("  Action: OK\n");
        }
        else
        {
            printf("  Action: ");
            for (size_t i = 0; i < actions.size(); i++)
            {
                if (i > 0)
                {
                    printf(", ");
                }
                printf("%s", actions[i].c_str());
            }
            if (opts.write)
            {
                printf(canPatchInPlace ? " [WROTE in-place]\n" : " [WROTE temp+rename]\n");
            }
            else
            {
                printf("\n");
            }
        }

        debugPrint(opts.verbose, 1, opts.quiet,
                   "  Detail: prefix=%u bytes, audio=[%u..%u), suffix=%zu bytes, errors=%llu, maxTocDelta=%u (diffCount=%u)\n",
                   prefixEnd,
                   scan.audioStart,
                   scan.audioEnd,
                   fileSize - suffixStart,
                   static_cast<unsigned long long>(scan.errorCount),
                   maxTocDelta,
                   tocDiffCount);

        if (scan.hasXingFrame)
        {
            debugPrint(opts.verbose, 2, opts.quiet,
                       "  Detail: existing Xing frame=[%u..%u) (%u bytes), new frame=%u bytes (%s)\n",
                       scan.xingStart,
                       scan.xingEnd,
                       existingXingSize,
                       newXingSize,
                       canPatchInPlace ? "in-place" : "replace");
        }

        if (!scan.errorOffsets.empty())
        {
            debugPrint(opts.verbose, 3, opts.quiet, "  Errors at byte offsets:");
            for (size_t i = 0; i < scan.errorOffsets.size(); i++)
            {
                debugPrint(opts.verbose, 3, opts.quiet, " %u", scan.errorOffsets[i]);
            }
            debugPrint(opts.verbose, 3, opts.quiet, "\n");
        }

        printf("\n");
    }

    if (!opts.write || !needsWrite)
    {
        munmap(const_cast<uint8_t *>(mapped), fileSize);
        return true;
    }

    std::vector<uint8_t> newXingFrame(newXingSize, 0);
    std::memcpy(newXingFrame.data(), newHdrBytes, 4);
    if (!writeXingPayload(newXingFrame.data(),
                          newXingSize,
                          newFrameHdr,
                          isVBR,
                          static_cast<uint32_t>(scan.frameCount),
                          totalMpegBytes,
                          expectedTOC,
                          keepQuality,
                          qualityVal,
                          writeLameExt,
                          lameExtOut))
    {
        fprintf(stderr, "%s: failed to build Xing/Info frame payload\n", path);
        munmap(const_cast<uint8_t *>(mapped), fileSize);
        return false;
    }

    bool writeOk = false;
    if (canPatchInPlace)
    {
        int wfd = open(path, O_WRONLY);
        if (wfd >= 0)
        {
            if (pwrite(wfd, newXingFrame.data(), newXingSize, static_cast<off_t>(scan.xingStart)) == static_cast<ssize_t>(newXingSize))
            {
                writeOk = true;
            }
            else
            {
                fprintf(stderr, "%s: in-place write failed (%s)\n", path, strerror(errno));
            }
            close(wfd);
        }
        else
        {
            fprintf(stderr, "%s: failed to open for writing (%s)\n", path, strerror(errno));
        }
    }
    else
    {
        std::string tmpPath = std::string(path) + ".aexingfix.tmp";
        int wfd = open(tmpPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, st.st_mode & 0777);
        if (wfd >= 0)
        {
            bool ok = true;
            auto writeAll = [&](const uint8_t *buf, size_t len) -> bool {
                size_t written = 0;
                while (written < len)
                {
                    ssize_t n = write(wfd, buf + written, len - written);
                    if (n <= 0)
                    {
                        return false;
                    }
                    written += static_cast<size_t>(n);
                }
                return true;
            };

            // [prefix (ID3v2, etc.)] + [new Xing/Info frame] + [original audio frames] + [suffix (ID3v1/APE)]
            if (ok && prefixEnd > 0)
            {
                ok = writeAll(mapped, prefixEnd);
            }
            if (ok)
            {
                ok = writeAll(newXingFrame.data(), newXingSize);
            }
            if (ok && scan.audioBytes > 0)
            {
                ok = writeAll(mapped + scan.audioStart, scan.audioBytes);
            }
            if (ok && suffixStart < fileSize)
            {
                ok = writeAll(mapped + suffixStart, fileSize - suffixStart);
            }

            if (close(wfd) != 0)
            {
                ok = false;
            }

            if (ok)
            {
                if (rename(tmpPath.c_str(), path) == 0)
                {
                    writeOk = true;
                }
                else
                {
                    fprintf(stderr, "%s: rename failed (%s)\n", path, strerror(errno));
                    unlink(tmpPath.c_str());
                }
            }
            else
            {
                fprintf(stderr, "%s: write failed (%s)\n", path, strerror(errno));
                unlink(tmpPath.c_str());
            }
        }
        else
        {
            fprintf(stderr, "%s: failed to create temp file (%s)\n", path, strerror(errno));
        }
    }

    if (writeOk && !opts.noMtime)
    {
        struct utimbuf times{};
        times.actime = st.st_atime;
        times.modtime = st.st_mtime;
        utime(path, &times);
    }

    munmap(const_cast<uint8_t *>(mapped), fileSize);
    return writeOk;
}

static void printUsage(const char *progName)
{
    fprintf(stderr,
            "Usage: %s [options] <file.mp3> [file2.mp3 ...]\n"
            "\n"
            "Inspect, add, or repair Xing/Info headers in MPEG Layer III files without\n"
            "re-encoding audio data. Existing ID3v2/ID3v1/APEv2 tags are preserved verbatim.\n"
            "\n"
            "Options:\n"
            "  -w, --write      Apply changes (in-place when size fits, else temp+rename)\n"
            "  -f, --force      Rewrite Xing/Info header even if existing values match\n"
            "      --no-lame    Do not add an AEFix LAME extension when adding a frame\n"
            "      --no-mtime   Do not preserve the original file modification time\n"
            "  -v, --verbose    Increase output detail (-v, -vv, -vvv)\n"
            "  -q, --quiet      Suppress non-error output\n"
            "  -h, --help       Show this help message and exit\n",
            progName);
}

int main(int argc, char **argv)
{
    Options opts;

    static const struct option longOptions[] = {
        { "write",    no_argument, nullptr, 'w' },
        { "force",    no_argument, nullptr, 'f' },
        { "no-lame",  no_argument, nullptr, 1001 },
        { "no-mtime", no_argument, nullptr, 1002 },
        { "verbose",  no_argument, nullptr, 'v' },
        { "quiet",    no_argument, nullptr, 'q' },
        { "help",     no_argument, nullptr, 'h' },
        { nullptr,    0,           nullptr,  0  }
    };

    int opt = 0;
    while ((opt = getopt_long(argc, argv, "wfvqh", longOptions, nullptr)) != -1)
    {
        switch (opt)
        {
            case 'w':
                opts.write = true;
                break;
            case 'f':
                opts.force = true;
                break;
            case 1001:
                opts.noLame = true;
                break;
            case 1002:
                opts.noMtime = true;
                break;
            case 'v':
                opts.verbose++;
                break;
            case 'q':
                opts.quiet = true;
                break;
            case 'h':
                printUsage(argv[0]);
                return 0;
            default:
                printUsage(argv[0]);
                return 1;
        }
    }

    if (optind >= argc)
    {
        printUsage(argv[0]);
        return 1;
    }

    bool allOk = true;
    for (int i = optind; i < argc; i++)
    {
        if (!processFile(argv[i], opts))
        {
            allOk = false;
        }
    }

    return allOk ? 0 : 1;
}
