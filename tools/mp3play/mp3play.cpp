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
#include <cmath>
#include <csignal>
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

static volatile sig_atomic_t g_stopRequested = 0;

static void handleSigInt(int signum)
{
    (void)signum;
    g_stopRequested = 1;
}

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

static const char *channelMixModeName(ma_channel_mix_mode mode)
{
    switch (mode)
    {
        case ma_channel_mix_mode_rectangular:    return "rectangular";
        case ma_channel_mix_mode_simple:         return "simple";
        case ma_channel_mix_mode_custom_weights: return "custom_weights";
        default:                                 return "unknown";
    }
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

static void formatProgressBar(double fraction, char *buf, size_t barWidth)
{
    if (fraction < 0.0)
    {
        fraction = 0.0;
    }
    else if (fraction > 1.0)
    {
        fraction = 1.0;
    }

    size_t filled = static_cast<size_t>(fraction * static_cast<double>(barWidth));
    for (size_t i = 0; i < barWidth; i++)
    {
        if (i < filled)
        {
            buf[i] = '#';
        }
        else
        {
            buf[i] = '-';
        }
    }
    buf[barWidth] = '\0';
}

struct PlaybackContext
{
    ma_pcm_rb             ringBuffer;
    uint32_t              channels = 0;
    std::atomic<bool>     finished{false};
    std::atomic<uint64_t> underruns{0};
};

static void audioDataCallback(ma_device *pDevice, void *pOutput, const void *pInput, ma_uint32 frameCount)
{
    (void)pInput;
    PlaybackContext *ctx = static_cast<PlaybackContext *>(pDevice->pUserData);
    float *out = static_cast<float *>(pOutput);

    ma_uint32 framesRemaining = frameCount;
    while (framesRemaining > 0)
    {
        ma_uint32 framesToRead = framesRemaining;
        void *pReadBuf = nullptr;
        ma_pcm_rb_acquire_read(&ctx->ringBuffer, &framesToRead, &pReadBuf);

        if (framesToRead == 0)
        {
            break;
        }

        std::memcpy(out, pReadBuf, framesToRead * ctx->channels * sizeof(float));
        ma_pcm_rb_commit_read(&ctx->ringBuffer, framesToRead);

        out += framesToRead * ctx->channels;
        framesRemaining -= framesToRead;
    }

    if (framesRemaining > 0)
    {
        if (!ctx->finished.load(std::memory_order_relaxed))
        {
            ctx->underruns.fetch_add(1, std::memory_order_relaxed);
        }
        std::memset(out, 0, framesRemaining * ctx->channels * sizeof(float));
    }
}

static void printStartupDiagnostics(ma_device &device,
                                    const ma_device_config &cfg,
                                    uint32_t layer,
                                    uint32_t sampleRate,
                                    uint32_t channels)
{
    float vol = 0.0f;
    ma_device_get_master_volume(&device, &vol);

    printf("Playback Diagnostics:\n");
    printf("  Decoder:      %s (synthesisfilterSIMD)\n", layerName(layer));
    printf("  Device:       %s\n", device.playback.name);
    printf("  Backend:      %s\n", ma_get_backend_name(device.pContext->backend));
    printf("  Format:       %s -> internal %s\n",
           ma_get_format_name(device.playback.format),
           ma_get_format_name(device.playback.internalFormat));
    printf("  Channels:     %u (src %u) -> internal %u\n",
           device.playback.channels,
           channels,
           device.playback.internalChannels);
    printf("  Sample Rate:  %u Hz (src %u Hz) -> internal %u Hz\n",
           device.sampleRate,
           sampleRate,
           device.playback.internalSampleRate);
    printf("  Mix Mode:     %s\n", channelMixModeName(cfg.playback.channelMixMode));
    printf("  Master Vol:   %.3f\n", vol);
    printf("\n");
}

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "Usage: %s <input.mp3|.mp2|.mp1>\n", argv[0]);
        return 1;
    }

    std::signal(SIGINT, handleSigInt);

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
    const uint8_t *mapped = static_cast<const uint8_t *>(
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

    ma_uint32 rbFrames = 0;
    uint32_t streamSampleRate = 0;
    uint32_t streamChannels = 0;
    uint64_t frameCount = 0;
    uint64_t totalSamplesPerCh = 0;
    uint64_t totalFloats = 0;
    uint64_t totalOverOne = 0;
    float overallPeak = 0.0f;
    float windowPeak = 0.0f;
    double totalDurationSec = -1.0;

    double totalDecodeSeconds = 0.0;
    double windowDecodeSeconds = 0.0;
    uint64_t windowSamplesPerCh = 0;

    Frame frame{};
    float pcmFloat[MAX_MPEG_PCM_FLOATS];

    const uint64_t statsIntervalFrames = 8;
    const size_t progressBarWidth = 16;

    for (;;)
    {
        if (g_stopRequested != 0)
        {
            break;
        }

        SyncResult res = extractor.syncNextFrame(frame);

        if (res.status == SyncStatus_Done || res.status == SyncStatus_NeedMoreData)
        {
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

            streamSampleRate = frame.header.SampleRate;
            streamChannels = frame.header.Channels;
            ctx.channels = streamChannels;

            // ~0.5s lock-free SPSC ring buffer
            rbFrames = streamSampleRate / 2;
            ma_pcm_rb_init(ma_format_f32, ctx.channels, rbFrames, nullptr, nullptr, &ctx.ringBuffer);

            ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
            cfg.playback.channelMixMode = ma_channel_mix_mode_simple;
            cfg.playback.format   = ma_format_f32;
            cfg.playback.channels = ctx.channels;
            cfg.sampleRate        = streamSampleRate;
            cfg.dataCallback      = audioDataCallback;
            cfg.pUserData         = &ctx;

            if (ma_device_init(nullptr, &cfg, &device) != MA_SUCCESS ||
                ma_device_start(&device) != MA_SUCCESS)
            {
                fprintf(stderr, "Failed to initialize audio device\n");
                ma_pcm_rb_uninit(&ctx.ringBuffer);
                munmap(const_cast<uint8_t *>(mapped), fileSize);
                return 1;
            }

            printStartupDiagnostics(device, cfg, frame.header.Layer, streamSampleRate, streamChannels);
            deviceStarted = true;
        }

        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        uint32_t samples = decoder->processFrame(pcmFloat, frame);
        std::chrono::steady_clock::time_point t1 = std::chrono::steady_clock::now();

        double frameDecodeSec = std::chrono::duration<double>(t1 - t0).count();
        totalDecodeSeconds += frameDecodeSec;
        windowDecodeSeconds += frameDecodeSec;
        windowSamplesPerCh += samples;

        uint32_t floatCount = samples * streamChannels;
        for (uint32_t i = 0; i < floatCount; i++)
        {
            float absVal = std::fabs(pcmFloat[i]);
            if (absVal > windowPeak)
            {
                windowPeak = absVal;
            }
            if (absVal > overallPeak)
            {
                overallPeak = absVal;
            }
            if (absVal > 1.0f)
            {
                totalOverOne++;
            }
        }

        frameCount++;
        totalSamplesPerCh += samples;
        totalFloats += floatCount;

        if (totalDurationSec < 0.0 && xingHeader.hasFrames && samples > 0 && streamSampleRate > 0)
        {
            totalDurationSec = (static_cast<double>(xingHeader.Frames) * static_cast<double>(samples)) /
                               static_cast<double>(streamSampleRate);
        }

        uint32_t offset = 0;
        while (offset < samples)
        {
            if (g_stopRequested != 0)
            {
                break;
            }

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

        if ((frameCount % statsIntervalFrames) == 0 && g_stopRequested == 0)
        {
            double elapsedSec = 0.0;
            if (streamSampleRate > 0)
            {
                elapsedSec = static_cast<double>(totalSamplesPerCh) / static_cast<double>(streamSampleRate);
            }

            char elapsedBuf[32];
            formatTime(elapsedSec, elapsedBuf, sizeof(elapsedBuf));

            char totalBuf[32];
            char barBuf[progressBarWidth + 1];
            if (totalDurationSec > 0.0)
            {
                formatTime(totalDurationSec, totalBuf, sizeof(totalBuf));
                formatProgressBar(elapsedSec / totalDurationSec, barBuf, progressBarWidth);
            }
            else
            {
                snprintf(totalBuf, sizeof(totalBuf), "--:--");
                formatProgressBar(0.0, barBuf, progressBarWidth);
            }

            ma_uint32 rbUsed = ma_pcm_rb_available_read(&ctx.ringBuffer);
            double rbPct = 0.0;
            if (rbFrames > 0)
            {
                rbPct = (100.0 * static_cast<double>(rbUsed)) / static_cast<double>(rbFrames);
            }

            double windowAudioSec = 0.0;
            if (streamSampleRate > 0)
            {
                windowAudioSec = static_cast<double>(windowSamplesPerCh) / static_cast<double>(streamSampleRate);
            }

            double speedX = 0.0;
            if (windowDecodeSeconds > 0.0)
            {
                speedX = windowAudioSec / windowDecodeSeconds;
            }

            double winDb = linearToDbfs(windowPeak);
            double maxDb = linearToDbfs(overallPeak);
            uint64_t underrunCount = ctx.underruns.load(std::memory_order_relaxed);

            printf("\r[%s] %s/%s | f:%llu | %ukbps | rb:%5.1f%% | %5.1fx | pk:%.3f (%+5.1fdB) max:%.3f (%+5.1fdB) | >1.0:%llu | ur:%llu   ",
                   barBuf,
                   elapsedBuf,
                   totalBuf,
                   static_cast<unsigned long long>(frameCount),
                   frame.header.Bitrate/1000,
                   rbPct,
                   speedX,
                   windowPeak,
                   winDb,
                   overallPeak,
                   maxDb,
                   static_cast<unsigned long long>(totalOverOne),
                   static_cast<unsigned long long>(underrunCount));
            fflush(stdout);

            windowPeak = 0.0f;
            windowDecodeSeconds = 0.0;
            windowSamplesPerCh = 0;
        }
    }

    if (deviceStarted)
    {
        ctx.finished.store(true, std::memory_order_relaxed);

        // Skip draining the ring buffer if interrupted so Ctrl-C stops immediately
        if (g_stopRequested == 0)
        {
            while (ma_pcm_rb_available_read(&ctx.ringBuffer) > 0)
            {
                if (g_stopRequested != 0)
                {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }

        ma_device_uninit(&device);
        ma_pcm_rb_uninit(&ctx.ringBuffer);

        double maxDb = linearToDbfs(overallPeak);
        uint64_t underrunCount = ctx.underruns.load(std::memory_order_relaxed);
        double avgSpeedX = 0.0;
        if (streamSampleRate > 0 && totalDecodeSeconds > 0.0)
        {
            double totalAudioSec = static_cast<double>(totalSamplesPerCh) / static_cast<double>(streamSampleRate);
            avgSpeedX = totalAudioSec / totalDecodeSeconds;
        }

        if (g_stopRequested != 0)
        {
            printf("\n\nInterrupted (SIGINT) Summary:\n");
        }
        else
        {
            printf("\n\nSummary:\n");
        }
        printf("  Frames:       %llu\n", static_cast<unsigned long long>(frameCount));
        printf("  Samples:      %llu (total floats)\n", static_cast<unsigned long long>(totalFloats));
        printf("  Peak:         %.6f (%+.2f dBFS)\n", overallPeak, maxDb);
        printf("  Over 1.0:     %llu\n", static_cast<unsigned long long>(totalOverOne));
        printf("  Underruns:    %llu\n", static_cast<unsigned long long>(underrunCount));
        printf("  Decode Speed: %.1fx realtime\n", avgSpeedX);
    }

    munmap(const_cast<uint8_t *>(mapped), fileSize);
    return 0;
}
