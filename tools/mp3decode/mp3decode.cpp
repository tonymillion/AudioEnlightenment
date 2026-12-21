// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include <getopt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <chrono>
#include <cmath>

#include "layer1decoder.h"
#include "layer2decoder.h"
#include "layer3decoder.h"
#include "layer3decoderv2.h"
#include "mpegaudioframeextractor.h"
#include "mpegaudioframeextractorv2.h"
#include "synthesisfilter.h"
#include "synthesisfilterv2.h"
#include "synthesisfilterSIMD.h"
#include "xingheader.h"

enum OutputFormat
{
    OutputFormat_PCM16,
    OutputFormat_Float32
};

enum SynthFilterType
{
    SynthFilter_Ref,
    SynthFilter_V2,
    SynthFilter_SIMD
};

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

static const char *layerName(uint32_t layer)
{
    if (layer == LAYER1)
    {
        return "Layer I";
    }
    else if (layer == LAYER2)
    {
        return "Layer II";
    }
    else if (layer == LAYER3)
    {
        return "Layer III";
    }
    return "Unknown";
}

static const char *outputFormatName(OutputFormat fmt)
{
    if (fmt == OutputFormat_Float32)
    {
        return "IEEE Float 32-bit LE";
    }
    return "PCM 16-bit LE";
}

static const char *synthFilterName(SynthFilterType synth)
{
    if (synth == SynthFilter_Ref)
    {
        return "synthesisfilter (ref)";
    }
    else if (synth == SynthFilter_V2)
    {
        return "synthesisfilterv2";
    }
    return "synthesisfilterSIMD";
}

static double linearToDbfs(float linear)
{
    if (linear <= 0.0f)
    {
        return -120.0;
    }
    return 20.0 * std::log10(static_cast<double>(linear));
}

static void formatTime(double seconds, char *buf, size_t bufSize)
{
    if (seconds < 0.0)
    {
        seconds = 0.0;
    }
    uint64_t totalSec = static_cast<uint64_t>(seconds);
    uint64_t mins = totalSec / 60;
    uint64_t secs = totalSec % 60;
    snprintf(buf, bufSize, "%02llu:%02llu",
             static_cast<unsigned long long>(mins),
             static_cast<unsigned long long>(secs));
}

static void printUsage(const char *progName)
{
    fprintf(stderr,
            "Usage: %s [options] <input.mp3|.mp2|.mp1> <output.wav>\n"
            "Options:\n"
            "  -f, --format <pcm16|float32>   Output WAV format (default: pcm16)\n"
            "  -s, --synth  <ref|v2|simd>     Synthesis filter (default: simd)\n"
            "  -S, --stereo                   Promote mono frames to dual-mono stereo\n"
            "  -r, --raw                      Write raw PCM samples without a WAV header\n"
            "  -h, --help                     Show this help message\n",
            progName);
}

static void writeWavHeader(FILE *fp,
                           uint32_t sampleRate,
                           uint16_t channels,
                           uint32_t totalSampleFrames,
                           OutputFormat outputFmt)
{
    uint16_t audioFmt = 1; // WAVE_FORMAT_PCM
    uint16_t bitsPerSample = 16;
    if (outputFmt == OutputFormat_Float32)
    {
        audioFmt = 3; // WAVE_FORMAT_IEEE_FLOAT
        bitsPerSample = 32;
    }

    uint16_t blockAlign = channels * (bitsPerSample / 8);
    uint32_t dataBytes  = totalSampleFrames * blockAlign;
    uint32_t riffSize   = 36 + dataBytes;
    uint32_t byteRate   = sampleRate * blockAlign;
    uint32_t fmtSize    = 16;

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
    OutputFormat outputFmt = OutputFormat_PCM16;
    SynthFilterType synthType = SynthFilter_SIMD;
    bool forceStereo = false;
    bool rawOutput = false;

    static const struct option longOpts[] = {
        { "format", required_argument, nullptr, 'f' },
        { "synth",  required_argument, nullptr, 's' },
        { "stereo", no_argument,       nullptr, 'S' },
        { "raw",    no_argument,       nullptr, 'r' },
        { "help",   no_argument,       nullptr, 'h' },
        { nullptr,  0,                 nullptr,  0  }
    };

    int opt = 0;
    while ((opt = getopt_long(argc, argv, "f:s:Srh", longOpts, nullptr)) != -1)
    {
        if (opt == 'f')
        {
            if (strcmp(optarg, "pcm16") == 0)
            {
                outputFmt = OutputFormat_PCM16;
            }
            else if (strcmp(optarg, "float32") == 0)
            {
                outputFmt = OutputFormat_Float32;
            }
            else
            {
                fprintf(stderr, "Invalid format '%s'. Expected 'pcm16' or 'float32'.\n", optarg);
                printUsage(argv[0]);
                return 1;
            }
        }
        else if (opt == 's')
        {
            if (strcmp(optarg, "ref") == 0)
            {
                synthType = SynthFilter_Ref;
            }
            else if (strcmp(optarg, "v2") == 0)
            {
                synthType = SynthFilter_V2;
            }
            else if (strcmp(optarg, "simd") == 0)
            {
                synthType = SynthFilter_SIMD;
            }
            else
            {
                fprintf(stderr, "Invalid synth filter '%s'. Expected 'ref', 'v2', or 'simd'.\n", optarg);
                printUsage(argv[0]);
                return 1;
            }
        }
        else if (opt == 'S')
        {
            forceStereo = true;
        }
        else if (opt == 'r')
        {
            rawOutput = true;
        }
        else if (opt == 'h')
        {
            printUsage(argv[0]);
            return 0;
        }
        else
        {
            printUsage(argv[0]);
            return 1;
        }
    }

    if ((argc - optind) < 2)
    {
        printUsage(argv[0]);
        return 1;
    }

    const char *inputPath  = argv[optind];
    const char *outputPath = argv[optind + 1];

    FILE *inFile = fopen(inputPath, "rb");
    if (!inFile)
    {
        perror("Failed to open input MPEG audio file");
        return 1;
    }

    FILE *outFile = fopen(outputPath, "wb");
    if (!outFile)
    {
        perror("Failed to open output WAV");
        fclose(inFile);
        return 1;
    }

    // Placeholder 44-byte WAV header; patched once total sample count is known
    if (!rawOutput)
    {
        writeWavHeader(outFile, 44100, 2, 0, outputFmt);
    }

    MpegAudioFrameExtractorV2 extractor;

    synthesisfilter refFilters[2];
    synthesisfilterv2 v2Filters[2];
    synthesisfilterSIMD simdFilters[2];

    basesynthesisfilter *filterLeft  = nullptr;
    basesynthesisfilter *filterRight = nullptr;

    if (synthType == SynthFilter_Ref)
    {
        filterLeft  = &refFilters[0];
        filterRight = &refFilters[1];
    }
    else if (synthType == SynthFilter_V2)
    {
        filterLeft  = &v2Filters[0];
        filterRight = &v2Filters[1];
    }
    else
    {
        filterLeft  = &simdFilters[0];
        filterRight = &simdFilters[1];
    }

    layer1decoder l1Decoder;
    l1Decoder.setSynthesisFilters(filterLeft, filterRight);
    layer2decoder l2Decoder;
    l2Decoder.setSynthesisFilters(filterLeft, filterRight);
    layer3decoderv2 l3Decoder;
    l3Decoder.setSynthesisFilters(filterLeft, filterRight);

    baseaudiolayerdecoder *decoder = nullptr;
    XingHeader xingHeader{};

    uint8_t streamBuf[16384];
    uint32_t bufferedBytes = 0;

    Frame frame{};
    float pcmFloat[MAX_MPEG_PCM_FLOATS];
    int16_t pcm16[MAX_MPEG_PCM_FLOATS];

    uint32_t sampleRate          = 0;
    uint16_t channels            = 0;
    uint32_t totalSampleFrames   = 0;
    uint64_t totalFloats         = 0;
    uint64_t totalOverOne        = 0;
    float overallPeak            = 0.0f;
    uint32_t decodedFrames       = 0;
    uint32_t crcErrorFrames      = 0;
    uint32_t sideInfoErrorFrames = 0;
    uint32_t tooLargeFrames      = 0;
    uint32_t otherErrorFrames    = 0;
    double totalDecodeSeconds    = 0.0;
    bool done                    = false;

    std::chrono::steady_clock::time_point wallStart = std::chrono::steady_clock::now();

    while (!done)
    {
        // Fill any free space at the end of streamBuf from disk
        if (bufferedBytes < sizeof(streamBuf))
        {
            size_t bytesRead = fread(streamBuf + bufferedBytes, 1, sizeof(streamBuf) - bufferedBytes, inFile);
            bufferedBytes += static_cast<uint32_t>(bytesRead);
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

            if (res.status == SyncStatus_NeedMoreData)
            {
                break;
            }

            if (res.status == SyncStatus_Done)
            {
                done = true;
                break;
            }

            if (res.status == SyncStatus_Xing)
            {
                if (extractor.hasXingData())
                {
                    if (decodeXingHeader(extractor.getXingData(), extractor.getXingDataSize(), &xingHeader))
                    {
                        if (xingHeader.isVBR)
                        {
                            printf("Xing (VBR) Header Found!\n");
                        }
                        else
                        {
                            printf("Info (CBR/ABR) Header Found!\n");
                        }

                        if (xingHeader.hasFrames)
                        {
                            printf("  Frames:       %u\n", xingHeader.Frames);
                        }
                        if (xingHeader.hasBytes)
                        {
                            printf("  Bytes:        %u\n", xingHeader.Bytes);
                        }
                        if (xingHeader.hasTOC)
                        {
                            printf("  TOC:          present\n");
                        }
                        if (xingHeader.hasQuality)
                        {
                            printf("  Quality:      %u\n", xingHeader.Quality);
                        }

                        if (xingHeader.hasLAMEHeader)
                        {
                            const LAMEHeader &lame = xingHeader.lameHeader;
                            printf("LAME Header Found!\n");
                            printf("  Encoder:      %s\n", lame.EncoderVersion);
                            printf("  VBR Method:   %s (%u)\n", vbrMethodName(lame.VBRMethod), lame.VBRMethod);
                            if (lame.LowpassFilter > 0)
                            {
                                printf("  Lowpass:      %u Hz\n", lame.LowpassFilter);
                            }
                            printf("  Delay/Pad:    %u / %u samples\n", lame.EncoderDelay, lame.EncoderPadding);
                            if (lame.PeakSignalAmplitude > 0.0f)
                            {
                                printf("  Peak Amp:     %.6f\n", lame.PeakSignalAmplitude);
                            }
                            if (lame.MusicLength > 0)
                            {
                                printf("  Music Bytes:  %u\n", lame.MusicLength);
                            }
                        }
                    }
                }
                continue;
            }

            if (res.status == SyncStatus_NotEnoughBRV)
            {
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
                        fprintf(stderr, "Unsupported MPEG layer: %u\n", frame.header.Layer + 1);
                        done = true;
                        break;
                    }

                    sampleRate = frame.header.SampleRate;
                    channels   = (forceStereo && !rawOutput) ? 2 : static_cast<uint16_t>(frame.header.Channels);

                    printf("Decode Configuration:\n");
                    printf("  Input:        %s\n", inputPath);
                    printf("  MPEG Layer:   %s\n", layerName(frame.header.Layer));
                    printf("  Stream:       %u Hz, %u ch, %u kbps\n",
                           sampleRate,
                           channels,
                           frame.header.Bitrate / 1000);
                    printf("  Synth Filter: %s\n", synthFilterName(synthType));
                    printf("  Output:       %s (%s%s)\n",
                           outputPath,
                           outputFormatName(outputFmt),
                           rawOutput ? ", raw" : "");
                    printf("\n");
                }

                std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
                uint32_t samples = decoder->processFrame(pcmFloat, frame);
                std::chrono::steady_clock::time_point t1 = std::chrono::steady_clock::now();

                totalDecodeSeconds += std::chrono::duration<double>(t1 - t0).count();

                // Upmix mono -> dual-mono stereo in place (iterate backwards so we don't clobber)
                if (forceStereo && !rawOutput && frame.header.Channels == 1)
                {
                    for (int32_t i = static_cast<int32_t>(samples) - 1; i >= 0; i--)
                    {
                        float s = pcmFloat[i];
                        pcmFloat[2 * i]     = s;
                        pcmFloat[2 * i + 1] = s;
                    }
                }

                uint32_t frameChannels = rawOutput ? frame.header.Channels : channels;
                uint32_t totalSamples = samples * frameChannels;
                for (uint32_t i = 0; i < totalSamples; i++)
                {
                    float absVal = std::fabs(pcmFloat[i]);
                    if (absVal > overallPeak)
                    {
                        overallPeak = absVal;
                    }
                    if (absVal > 1.0f)
                    {
                        totalOverOne++;
                    }
                }

                if (outputFmt == OutputFormat_Float32)
                {
                    fwrite(pcmFloat, sizeof(float), totalSamples, outFile);
                }
                else
                {
                    for (uint32_t i = 0; i < totalSamples; i++)
                    {
                        float s = pcmFloat[i] * 32768.0f;
                        if (s > 32767.0f)
                        {
                            pcm16[i] = 32767;
                        }
                        else if (s < -32768.0f)
                        {
                            pcm16[i] = -32768;
                        }
                        else
                        {
                            pcm16[i] = static_cast<int16_t>(std::lrintf(s));
                        }
                    }
                    fwrite(pcm16, sizeof(int16_t), totalSamples, outFile);
                }

                totalSampleFrames += samples;
                totalFloats += totalSamples;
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

    uint32_t finalRate = sampleRate;
    if (finalRate == 0)
    {
        finalRate = 44100;
    }
    uint16_t finalChannels = channels;
    if (finalChannels == 0)
    {
        finalChannels = 2;
    }

    // Patch final WAV header with actual sample rate, channels, and total sample count
    if (!rawOutput)
    {
        fseek(outFile, 0, SEEK_SET);
        writeWavHeader(outFile, finalRate, finalChannels, totalSampleFrames, outputFmt);
    }

    fclose(outFile);
    fclose(inFile);

    std::chrono::steady_clock::time_point wallEnd = std::chrono::steady_clock::now();
    double totalWallSeconds = std::chrono::duration<double>(wallEnd - wallStart).count();

    double audioDurationSec = 0.0;
    if (sampleRate > 0)
    {
        audioDurationSec = static_cast<double>(totalSampleFrames) / static_cast<double>(sampleRate);
    }

    char durationBuf[32];
    formatTime(audioDurationSec, durationBuf, sizeof(durationBuf));

    uint64_t bytesPerSample = sizeof(int16_t);
    if (outputFmt == OutputFormat_Float32)
    {
        bytesPerSample = sizeof(float);
    }
    uint64_t wavDataBytes = totalFloats * bytesPerSample;
    double wavDataMB = static_cast<double>(wavDataBytes) / (1024.0 * 1024.0);

    double decodeSpeedX = 0.0;
    if (totalDecodeSeconds > 0.0)
    {
        decodeSpeedX = audioDurationSec / totalDecodeSeconds;
    }

    double totalSpeedX = 0.0;
    if (totalWallSeconds > 0.0)
    {
        totalSpeedX = audioDurationSec / totalWallSeconds;
    }

    double maxDb = linearToDbfs(overallPeak);

    printf("Summary:\n");
    printf("  Output File:  %s (%.2f MB data)\n", outputPath, wavDataMB);
    printf("  Duration:     %s (%.2f s)\n", durationBuf, audioDurationSec);
    printf("  Frames:       %u\n", decodedFrames);
    uint32_t totalErrors = crcErrorFrames + sideInfoErrorFrames + tooLargeFrames + otherErrorFrames;
    if (totalErrors > 0)
    {
        printf("  Skipped Err:  %u (CRC: %u, SideInfo: %u, TooLarge: %u, Other: %u)\n",
               totalErrors,
               crcErrorFrames,
               sideInfoErrorFrames,
               tooLargeFrames,
               otherErrorFrames);
    }
    printf("  Samples:      %u per ch (%llu total floats)\n",
           totalSampleFrames,
           static_cast<unsigned long long>(totalFloats));
    printf("  Peak:         %.6f (%+.2f dBFS)\n", overallPeak, maxDb);
    printf("  Over 1.0:     %llu\n", static_cast<unsigned long long>(totalOverOne));
    printf("  Decode Time:  %.3f s (%.1fx realtime)\n", totalDecodeSeconds, decodeSpeedX);
    printf("  Total Time:   %.3f s (%.1fx realtime)\n", totalWallSeconds, totalSpeedX);

    return 0;
}
