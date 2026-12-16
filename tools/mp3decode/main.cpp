// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "layer3decoder.h"
#include "mpegaudioframeextractor.h"
#include "xingheader.h"

#include "synthesisfilterSIMD.h"

static const char *vbrMethodName(uint8_t method)
{
    switch (method)
    {
        case 1:  return "CBR";
        case 2:  return "ABR";
        case 3:  return "VBR-old (rh)";
        case 4:  return "VBR-new (mtrh)";
        case 5:  return "VBR-mt";
        case 6:  return "VBR (full)";
        case 8:  return "CBR (2-pass)";
        case 9:  return "ABR (2-pass)";
        default: return "Unknown";
    }
}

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
    synthesisfilterSIMD filters[2];
    layer3decoder l3Decoder;
    l3Decoder.setSynthesisFilters(&filters[0], &filters[1]);

    baseaudiolayerdecoder *decoder = nullptr;
    XingHeader  xingHeader;

    uint8_t streamBuf[16384];
    uint32_t bufferedBytes = 0;

    Frame frame;
    float pcmFloat[MAX_MPEG_PCM_FLOATS];
    int16_t pcm16[MAX_MPEG_PCM_FLOATS];

    uint32_t sampleRate        = 0;
    uint16_t channels          = 0;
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

            if (res.status == SyncStatus_Xing)
            {
                // I dont know if this is even necessary
                if(extractor.hasXingData())
                {
                    if(decodeXingHeader(extractor.getXingData(), extractor.getXingDataSize(), &xingHeader))
                    {
                        // print the Xing header data
                        printf("%s Header Found!\n", xingHeader.isVBR ? "Xing (VBR)" : "Info (CBR/ABR)");
                        if (xingHeader.hasFrames)
                            printf("  Frames:       %u\n", xingHeader.Frames);
                        if (xingHeader.hasBytes)
                            printf("  Bytes:        %u\n", xingHeader.Bytes);
                        if (xingHeader.hasTOC)
                            printf("  TOC:          present\n");
                        if (xingHeader.hasQuality)
                            printf("  Quality:      %u\n", xingHeader.Quality);

                        if (xingHeader.hasLAMEHeader)
                        {
                            const LAMEHeader &lame = xingHeader.lameHeader;
                            printf("LAME Header Found!\n");
                            printf("  Encoder:      %s\n", lame.EncoderVersion);
                            printf("  VBR Method:   %s (%u)\n", vbrMethodName(lame.VBRMethod), lame.VBRMethod);
                            if (lame.LowpassFilter > 0)
                                printf("  Lowpass:      %u Hz\n", lame.LowpassFilter);
                            printf("  Delay/Pad:    %u / %u samples\n", lame.EncoderDelay, lame.EncoderPadding);
                            if (lame.PeakSignalAmplitude > 0.0f)
                                printf("  Peak Amp:     %.6f\n", lame.PeakSignalAmplitude);
                            if (lame.MusicLength > 0)
                                printf("  Music Bytes:  %u\n", lame.MusicLength);
                        }
                     }
                }
                continue;
            }
            if(res.status == SyncStatus_NotEnoughBRV)
            {
                // the Frame had a maindatabegin that tried to step back more than what we had
                // in the BitReservoir, so we should just keep going so that we fill the reservoir
                // in a well formatted stream this can only happen when seeking within the file
                continue;
            }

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
                    channels   = (uint16_t)frame.header.Channels;
                }

                uint32_t samples      = decoder->processFrame(pcmFloat, frame);
                uint32_t totalSamples = samples * channels;
                for (uint32_t i = 0; i < totalSamples; i++)
                {
                    float s = pcmFloat[i] * 32767.0f;
                    if (s > 32767.0f)
                        s = 32767.0f;
                    else if (s < -32768.0f)
                        s = -32768.0f;
                    pcm16[i] = (int16_t)s;
                }

                fwrite(pcm16, sizeof(int16_t), totalSamples, outFile);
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

    // Patch final WAV header with actual sample rate, channels, and total sample count
    fseek(outFile, 0, SEEK_SET);
    writeWavHeader(outFile, sampleRate ? sampleRate : 44100, channels ? channels : 2, totalSampleFrames);

    fclose(outFile);
    fclose(inFile);

    printf("Decoded %u frames (%u samples @ %u Hz) -> %s\n",
           decodedFrames, totalSampleFrames, sampleRate, argv[2]);
    return 0;
}
