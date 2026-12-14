// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "layer3decoder.h"
#include "mpegaudioframeextractor.h"

static void writeWavHeader(FILE *fp, uint32_t sampleRate, uint16_t channels, uint32_t totalSampleFrames)
{
    uint32_t dataBytes     = totalSampleFrames * channels * sizeof(int16_t);
    uint32_t riffSize      = 36 + dataBytes;
    uint16_t audioFmt      = 1; // PCM
    uint16_t bitsPerSample = 16;
    uint16_t blockAlign    = channels * (bitsPerSample / 8);
    uint32_t byteRate      = sampleRate * blockAlign;
    uint32_t fmtSize       = 16;

    fwrite("RIFF", 1, 4, fp);
    fwrite(&riffSize, 4, 1, fp);
    fwrite("WAVEfmt ", 1, 8, fp);
    fwrite(&fmtSize, 4, 1, fp);
    fwrite(&audioFmt, 2, 1, fp);
    fwrite(&channels, 2, 1, fp);
    fwrite(&sampleRate, 4, 1, fp);
    fwrite(&byteRate, 4, 1, fp);
    fwrite(&blockAlign, 2, 1, fp);
    fwrite(&bitsPerSample, 2, 1, fp);
    fwrite("data", 1, 4, fp);
    fwrite(&dataBytes, 4, 1, fp);
}

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        fprintf(stderr, "Usage: %s <input.mp3> <output.wav>\n", argv[0]);
        return 1;
    }

    FILE *inFile = fopen(argv[1], "rb");
    if (!inFile)
    {
        perror("Failed to open input MP3");
        return 1;
    }

    FILE *outFile = fopen(argv[2], "wb");
    if (!outFile)
    {
        perror("Failed to open output WAV");
        fclose(inFile);
        return 1;
    }

    // Placeholder 44-byte WAV header; patched once total sample count is known
    writeWavHeader(outFile, 44100, 2, 0);

    MpegAudioFrameExtractor extractor;
    layer3decoder l3Decoder;
    baseaudiolayerdecoder *decoder = nullptr;

    uint8_t streamBuf[16384];
    uint32_t bufferedBytes = 0;

    Frame frame;
    float pcmFloat[1152 * 2];
    int16_t pcm16[1152 * 2];

    uint32_t sampleRate        = 0;
    uint32_t totalSampleFrames = 0;
    uint32_t decodedFrames     = 0;
    bool done                  = false;

    while (!done)
    {
        // Fill any free space at the end of streamBuf from disk
        if (bufferedBytes < sizeof(streamBuf))
        {
            size_t bytesRead = fread(streamBuf + bufferedBytes, 1, sizeof(streamBuf) - bufferedBytes, inFile);
            bufferedBytes += (uint32_t)bytesRead;
            if (bytesRead == 0)
            {
                extractor.setEndOfStream();
            }
        }

        // Hand the buffer to the extractor once and drain every complete frame
        extractor.setData(streamBuf, bufferedBytes);

        for (;;)
        {
            SyncResult res = extractor.syncNextFrame(frame);

            if (res.status == SyncStatus_NeedMoreData)
                break;

            if (res.status == SyncStatus_Done)
            {
                done = true;
                break;
            }

            if (res.status == SyncStatus_Xing || res.status == SyncStatus_NotEnoughBRV)
                continue;

            if (res.status == SyncStatus_Success)
            {
                if (!decoder)
                {
                    if (frame.header.Layer == LAYER3)
                    {
                        decoder = &l3Decoder;
                    }
                    else
                    {
                        fprintf(stderr, "Unsupported MPEG layer: %u\n", frame.header.Layer + 1);
                        done = true;
                        break;
                    }
                    sampleRate = frame.header.SampleRate;
                }

                uint32_t samples = decoder->processFrame(pcmFloat, frame);
                for (uint32_t i = 0; i < samples * 2; i++)
                {
                    float s = pcmFloat[i] * 32767.0f;
                    if (s > 32767.0f)
                        s = 32767.0f;
                    else if (s < -32768.0f)
                        s = -32768.0f;
                    pcm16[i] = (int16_t)s;
                }

                fwrite(pcm16, sizeof(int16_t), samples * 2, outFile);
                totalSampleFrames += samples;
                decodedFrames++;
            }
        }

        // Slide only the unconsumed tail down to index 0 using cumulative getBytesConsumed()
        uint32_t consumed = extractor.getBytesConsumed();
        uint32_t leftover = bufferedBytes - consumed;
        if (leftover > 0 && consumed > 0)
        {
            memmove(streamBuf, streamBuf + consumed, leftover);
        }
        bufferedBytes = leftover;

        // Guard against a corrupt 16 KB chunk with zero valid syncs
        if (!done && bufferedBytes == sizeof(streamBuf))
        {
            memmove(streamBuf, streamBuf + 1, bufferedBytes - 1);
            bufferedBytes--;
        }
    }

    // Patch final WAV header with actual sample rate and total sample count
    fseek(outFile, 0, SEEK_SET);
    writeWavHeader(outFile, sampleRate ? sampleRate : 44100, 2, totalSampleFrames);

    fclose(outFile);
    fclose(inFile);

    printf("Decoded %u frames (%u samples @ %u Hz) -> %s\n",
           decodedFrames, totalSampleFrames, sampleRate, argv[2]);
    return 0;
}
