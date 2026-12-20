// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "layer1decoder.h"
#include "layer2decoder.h"
#include "layer3decoder.h"
#include "mpegaudioframeextractor.h"
#include "synthesisfilter.h"
#include "synthesisfilterSIMD.h"

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "Usage: %s <input.mp1|.mp2|.mp3>\n", argv[0]);
        return 1;
    }

    int fd = open(argv[1], O_RDONLY);
    if (fd < 0)
    {
        perror("open");
        return 1;
    }

    struct stat st{};
    if (fstat(fd, &st) < 0 || st.st_size <= 0)
    {
        perror("fstat");
        close(fd);
        return 1;
    }

    const size_t fileSize = static_cast<size_t>(st.st_size);
    const auto *mapped = static_cast<const uint8_t *>(
        mmap(nullptr, fileSize, PROT_READ, MAP_PRIVATE, fd, 0));
    close(fd);

    if (mapped == MAP_FAILED)
    {
        perror("mmap");
        return 1;
    }

    MpegAudioFrameExtractor extractor;
    extractor.setData(mapped, static_cast<uint32_t>(fileSize));
    extractor.setEndOfStream();

    // Swap to synthesisfilter here to compare reference vs SIMD directly.
    synthesisfilterSIMD filters[2];

    layer1decoder l1Decoder;
    l1Decoder.setSynthesisFilters(&filters[0], &filters[1]);
    layer2decoder l2Decoder;
    l2Decoder.setSynthesisFilters(&filters[0], &filters[1]);
    layer3decoder l3Decoder;
    l3Decoder.setSynthesisFilters(&filters[0], &filters[1]);

    baseaudiolayerdecoder *decoder = nullptr;
    Frame frame{};
    float pcmFloat[MAX_MPEG_PCM_FLOATS];

    uint64_t frameCount = 0;
    uint64_t totalFloats = 0;
    uint64_t clippedCount = 0;
    uint64_t crcErrorFrames = 0;
    uint64_t sideInfoErrorFrames = 0;
    uint64_t tooLargeFrames = 0;
    uint64_t otherErrorFrames = 0;
    double sumSq = 0.0;
    float maxAbs = 0.0f;

    for (;;)
    {
        SyncResult res = extractor.syncNextFrame(frame);

        if (res.status < 0)
        {
            if (res.status == SyncStatus_Layer3CRCError)
            {
                crcErrorFrames++;
            }
            else if (res.status == SyncStatus_SideInfoError)
            {
                sideInfoErrorFrames++;
            }
            else if (res.status == SyncStatus_FrameTooLarge)
            {
                tooLargeFrames++;
            }
            else
            {
                otherErrorFrames++;
            }
            continue;
        }

        if (res.status == SyncStatus_Done || res.status == SyncStatus_NeedMoreData)
        {
            break;
        }
        if (res.status != SyncStatus_Success)
        {
            continue;
        }

        if (!decoder)
        {
            if (frame.header.Layer == LAYER3)
            {
                decoder = &l3Decoder;
            }
            else if (frame.header.Layer == LAYER2)
            {
                decoder = &l2Decoder;
            }
            else if (frame.header.Layer == LAYER1)
            {
                decoder = &l1Decoder;
            }
            else
            {
                fprintf(stderr, "Unsupported layer: %u\n", frame.header.Layer + 1);
                break;
            }
        }

        uint32_t samples = decoder->processFrame(pcmFloat, frame);
        uint32_t count = samples * frame.header.Channels;

        for (uint32_t i = 0; i < count; i++)
        {
            float v = pcmFloat[i];
            float a = fabsf(v);
            if (a > maxAbs)
            {
                maxAbs = a;
            }
            if (a > 1.0f)
            {
                clippedCount++;
            }
            sumSq += static_cast<double>(v) * static_cast<double>(v);
        }

        totalFloats += count;
        frameCount++;
    }

    munmap(const_cast<uint8_t *>(mapped), fileSize);

    if (totalFloats == 0)
    {
        fprintf(stderr, "No samples decoded.\n");
        return 1;
    }

    uint64_t totalErrors = crcErrorFrames + sideInfoErrorFrames + tooLargeFrames + otherErrorFrames;
    double rms = sqrt(sumSq / static_cast<double>(totalFloats));
    double peakDb = 20.0 * log10(static_cast<double>(maxAbs));
    double rmsDb = 20.0 * log10(rms);

    printf("Frames:      %llu\n", static_cast<unsigned long long>(frameCount));
    if (totalErrors > 0)
    {
        printf("Skipped Err: %llu (CRC: %llu, SideInfo: %llu, TooLarge: %llu, Other: %llu)\n",
               static_cast<unsigned long long>(totalErrors),
               static_cast<unsigned long long>(crcErrorFrames),
               static_cast<unsigned long long>(sideInfoErrorFrames),
               static_cast<unsigned long long>(tooLargeFrames),
               static_cast<unsigned long long>(otherErrorFrames));
    }
    printf("Samples:     %llu (total floats)\n", static_cast<unsigned long long>(totalFloats));
    printf("Peak:        %.6f (%.2f dBFS)\n", maxAbs, peakDb);
    printf("RMS:         %.6f (%.2f dBFS)\n", rms, rmsDb);
    printf("Over 1.0:    %llu\n", static_cast<unsigned long long>(clippedCount));

    return 0;
}
