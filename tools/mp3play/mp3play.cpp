// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>

#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#include "layer1decoder.h"
#include "layer2decoder.h"
#include "layer3decoder.h"

#include "mpegaudioframeextractor.h"
#include "synthesisfilter.h"
#include "synthesisfilterv2.h"
#include "synthesisfilterSIMD.h"
#include "xingheader.h"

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

struct PlaybackContext
{
    ma_pcm_rb           ringBuffer;
    uint32_t            channels = 0;
    std::atomic<bool>   finished{false};
};

static void audioDataCallback(ma_device *pDevice, void *pOutput, const void *pInput, ma_uint32 frameCount)
{
    (void)pInput;
    auto *ctx = static_cast<PlaybackContext *>(pDevice->pUserData);
    float *out = static_cast<float *>(pOutput);

    ma_uint32 framesRemaining = frameCount;
    while (framesRemaining > 0)
    {
        ma_uint32 framesToRead = framesRemaining;
        void *pReadBuf = nullptr;
        ma_pcm_rb_acquire_read(&ctx->ringBuffer, &framesToRead, &pReadBuf);

        if (framesToRead == 0)
            break;

        std::memcpy(out, pReadBuf, framesToRead * ctx->channels * sizeof(float));
        ma_pcm_rb_commit_read(&ctx->ringBuffer, framesToRead);

        out += framesToRead * ctx->channels;
        framesRemaining -= framesToRead;
    }

    if (framesRemaining > 0)
    {
        std::memset(out, 0, framesRemaining * ctx->channels * sizeof(float));
    }
}

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "Usage: %s <input.mp3|.mp2|.mp1>\n", argv[0]);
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

    synthesisfilterSIMD filters[2];

    layer1decoder l1Decoder;
    l1Decoder.setSynthesisFilters(&filters[0], &filters[1]);
    layer2decoder l2Decoder;
    l2Decoder.setSynthesisFilters(&filters[0], &filters[1]);
    layer3decoder l3Decoder;
    l3Decoder.setSynthesisFilters(&filters[0], &filters[1]);

    baseaudiolayerdecoder *decoder = nullptr;
    XingHeader xingHeader{};
    PlaybackContext ctx{};
    ma_device device{};
    bool deviceStarted = false;

    Frame frame{};
    float pcmFloat[MAX_MPEG_PCM_FLOATS];

    for (;;)
    {
        SyncResult res = extractor.syncNextFrame(frame);

        if (res.status == SyncStatus_Done || res.status == SyncStatus_NeedMoreData)
            break;

        if (res.status == SyncStatus_Xing)
        {
            if (extractor.hasXingData())
            {
                if (decodeXingHeader(extractor.getXingData(), extractor.getXingDataSize(), &xingHeader))
                {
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

        if (res.status == SyncStatus_NotEnoughBRV)
            continue;

        if (res.status != SyncStatus_Success)
            continue;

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

            ctx.channels = frame.header.Channels;

            // ~0.5s lock-free SPSC ring buffer
            ma_uint32 rbFrames = frame.header.SampleRate / 2;
            ma_pcm_rb_init(ma_format_f32, ctx.channels, rbFrames, nullptr, nullptr, &ctx.ringBuffer);

            ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
            cfg.playback.channelMixMode = ma_channel_mix_mode_simple;
            cfg.playback.format   = ma_format_f32;
            cfg.playback.channels = ctx.channels;
            cfg.sampleRate        = frame.header.SampleRate;
            cfg.dataCallback      = audioDataCallback;
            cfg.pUserData         = &ctx;

            printf("Opening audio device (%d, %d)\n", cfg.playback.channels, cfg.sampleRate);
            if (ma_device_init(nullptr, &cfg, &device) != MA_SUCCESS ||
                ma_device_start(&device) != MA_SUCCESS)
            {
                fprintf(stderr, "Failed to initialize audio device\n");
                ma_pcm_rb_uninit(&ctx.ringBuffer);
                munmap(const_cast<uint8_t *>(mapped), fileSize);
                return 1;
            }

            float vol = 0.0f;
            ma_device_get_master_volume(&device, &vol);
            printf("miniaudio master volume: %.3f\n", vol);

            printf("fmt=%d internalFmt=%d ch=%u internalCh=%u rate=%u internalRate=%u\n",
                static_cast<int>(device.playback.format),
                static_cast<int>(device.playback.internalFormat),
                device.playback.channels,
                device.playback.internalChannels,
                device.sampleRate,
                device.playback.internalSampleRate);
            deviceStarted = true;
        }

        uint32_t samples = decoder->processFrame(pcmFloat, frame);
        uint32_t offset = 0;

        while (offset < samples)
        {
            ma_uint32 framesToWrite = samples - offset;
            void *pWriteBuf = nullptr;
            ma_pcm_rb_acquire_write(&ctx.ringBuffer, &framesToWrite, &pWriteBuf);

            if (framesToWrite > 0)
            {
                std::memcpy(pWriteBuf,
                            pcmFloat + (offset * ctx.channels),
                            framesToWrite * ctx.channels * sizeof(float));
                ma_pcm_rb_commit_write(&ctx.ringBuffer, framesToWrite);
                offset += framesToWrite;
            }
            else
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    }

    if (deviceStarted)
    {
        while (ma_pcm_rb_available_read(&ctx.ringBuffer) > 0)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        ma_device_uninit(&device);
        ma_pcm_rb_uninit(&ctx.ringBuffer);
    }

    munmap(const_cast<uint8_t *>(mapped), fileSize);
    return 0;
}
