// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#include <fcntl.h>
#include <getopt.h>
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
#include "layer3decoderv2.h"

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

enum SynthBackend
{
    Synth_Ref,
    Synth_V2,
    Synth_SIMD
};

static const char *synthBackendName(SynthBackend backend)
{
    switch (backend)
    {
        case Synth_Ref:  return "synthesisfilter";
        case Synth_V2:   return "synthesisfilterv2";
        case Synth_SIMD: return "synthesisfilterSIMD";
        default:         return "unknown";
    }
}

static bool parseSynthBackend(const char *str, SynthBackend &outBackend)
{
    if (std::strcmp(str, "ref") == 0)
    {
        outBackend = Synth_Ref;
        return true;
    }
    if (std::strcmp(str, "v2") == 0)
    {
        outBackend = Synth_V2;
        return true;
    }
    if (std::strcmp(str, "simd") == 0)
    {
        outBackend = Synth_SIMD;
        return true;
    }
    return false;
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

static const char *baseFileName(const char *path)
{
    const char *slash = std::strrchr(path, '/');
    return slash ? (slash + 1) : path;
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

static void printBanner(const char *filePath, SynthBackend synthBackend, const Header &header)
{
    printf("    ___ ____\n");
    printf("   / _ | ___|  audioEnlightenment\n");
    printf("  / __ | ___|  MPEG Audio Decoder (Sonique lineage)\n");
    printf(" /_/ |_|____|  Synthesis: %s\n", synthBackendName(synthBackend));
    printf("\n");
    printf("  File:    %s\n", baseFileName(filePath));
    printf("  Stream:  %s %s | %u Hz | %u ch | %u kbps\n",
           mpegVersionName(header.MpegVersion),
           layerName(header.Layer),
           header.SampleRate,
           header.Channels,
           header.Bitrate / 1000);
    printf("\n");
}

static void printXingHeader(const XingHeader &xingHeader)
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
    printf("\n");
}

static void printStartupDiagnostics(ma_device &device,
                                    const ma_device_config &cfg,
                                    uint32_t layer,
                                    SynthBackend synthBackend,
                                    uint32_t sampleRate,
                                    uint32_t channels)
{
    float vol = 0.0f;
    ma_device_get_master_volume(&device, &vol);

    printf("Playback Diagnostics:\n");
    printf("  Decoder:      %s (%s)\n", layerName(layer), synthBackendName(synthBackend));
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

static void printUsage(const char *progName)
{
    fprintf(stderr,
            "Usage: %s [options] <input.mp3|.mp2|.mp1>\n"
            "\n"
            "Options:\n"
            "  -s, --synth <ref|v2|simd>  Synthesis filter backend (default: simd)\n"
            "  -q, --quiet                Suppress all output\n"
            "  -v, --verbose              Print Xing/LAME headers, diagnostics, and summary\n"
            "  -r, --realtime             Show live updating status line (every 8 frames; every frame with -v)\n"
            "  -h, --help                 Show this help message and exit\n",
            progName);
}

int main(int argc, char **argv)
{
    SynthBackend synthBackend = Synth_SIMD;
    bool quiet = false;
    bool verbose = false;
    bool realtime = false;

    static const struct option longOptions[] = {
        { "synth",    required_argument, nullptr, 's' },
        { "quiet",    no_argument,       nullptr, 'q' },
        { "verbose",  no_argument,       nullptr, 'v' },
        { "realtime", no_argument,       nullptr, 'r' },
        { "help",     no_argument,       nullptr, 'h' },
        { nullptr,    0,                 nullptr,  0  }
    };

    int opt = 0;
    while ((opt = getopt_long(argc, argv, "s:qvrh", longOptions, nullptr)) != -1)
    {
        switch (opt)
        {
            case 's':
                if (!parseSynthBackend(optarg, synthBackend))
                {
                    fprintf(stderr, "Invalid synthesis filter: %s (expected ref, v2, or simd)\n", optarg);
                    return 1;
                }
                break;
            case 'q':
                quiet = true;
                break;
            case 'v':
                verbose = true;
                break;
            case 'r':
                realtime = true;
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

    const char *inputPath = argv[optind];

    // --quiet overrides --verbose and --realtime
    if (quiet)
    {
        verbose = false;
        realtime = false;
    }

    std::signal(SIGINT, handleSigInt);

    int fd = open(inputPath, O_RDONLY);
    if (fd < 0)
    {
        if (!quiet)
        {
            perror("open");
        }
        return 1;
    }

    struct stat st{};
    if (fstat(fd, &st) < 0 || st.st_size <= 0)
    {
        if (!quiet)
        {
            perror("fstat");
        }
        close(fd);
        return 1;
    }

    const size_t fileSize = static_cast<size_t>(st.st_size);
    const uint8_t *mapped = static_cast<const uint8_t *>(
        mmap(nullptr, fileSize, PROT_READ, MAP_PRIVATE, fd, 0));
    close(fd);

    if (mapped == MAP_FAILED)
    {
        if (!quiet)
        {
            perror("mmap");
        }
        return 1;
    }

    MpegAudioFrameExtractor extractor;
    extractor.setData(mapped, static_cast<uint32_t>(fileSize));
    extractor.setEndOfStream();

    synthesisfilter refFilters[2];
    synthesisfilterv2 v2Filters[2];
    synthesisfilterSIMD simdFilters[2];

    basesynthesisfilter *selectedFilters[2] = { nullptr, nullptr };
    if (synthBackend == Synth_Ref)
    {
        selectedFilters[0] = &refFilters[0];
        selectedFilters[1] = &refFilters[1];
    }
    else if (synthBackend == Synth_V2)
    {
        selectedFilters[0] = &v2Filters[0];
        selectedFilters[1] = &v2Filters[1];
    }
    else
    {
        selectedFilters[0] = &simdFilters[0];
        selectedFilters[1] = &simdFilters[1];
    }

    layer1decoder l1Decoder;
    l1Decoder.setSynthesisFilters(selectedFilters[0], selectedFilters[1]);
    layer2decoder l2Decoder;
    l2Decoder.setSynthesisFilters(selectedFilters[0], selectedFilters[1]);
    layer3decoderv2 l3Decoder;
    l3Decoder.setSynthesisFilters(selectedFilters[0], selectedFilters[1]);

    baseaudiolayerdecoder *decoder = nullptr;
    XingHeader xingHeader{};
    bool hasXingHeader = false;
    PlaybackContext ctx{};
    ma_device device{};
    bool deviceStarted = false;

    ma_uint32 rbFrames = 0;
    uint32_t streamSampleRate = 0;
    uint32_t streamChannels = 0;
    uint32_t lastSamplesPerFrame = 0;
    uint64_t frameCount = 0;
    uint64_t totalSamplesPerCh = 0;
    uint64_t totalFloats = 0;
    uint64_t totalOverOne = 0;
    uint64_t crcErrorFrames = 0;
    uint64_t sideInfoErrorFrames = 0;
    uint64_t tooLargeFrames = 0;
    uint64_t otherErrorFrames = 0;
    float overallPeak = 0.0f;
    float windowPeak = 0.0f;
    double totalDurationSec = -1.0;

    double totalDecodeSeconds = 0.0;
    double windowDecodeSeconds = 0.0;
    uint64_t windowSamplesPerCh = 0;

    Frame frame{};
    float pcmFloat[MAX_MPEG_PCM_FLOATS];

    const uint64_t statsIntervalFrames = (realtime && verbose) ? 1 : 8;
    const size_t progressBarWidth = 16;

    for (;;)
    {
        if (g_stopRequested != 0)
        {
            break;
        }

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

            // Conceal with a frame of silence once the stream is running to keep tempo intact
            if (!deviceStarted || lastSamplesPerFrame == 0)
            {
                continue;
            }

            uint32_t floatCount = lastSamplesPerFrame * streamChannels;
            std::memset(pcmFloat, 0, floatCount * sizeof(float));

            frameCount++;
            totalSamplesPerCh += lastSamplesPerFrame;
            totalFloats += floatCount;

            uint32_t offset = 0;
            while (offset < lastSamplesPerFrame)
            {
                if (g_stopRequested != 0)
                {
                    break;
                }

                ma_uint32 framesToWrite = lastSamplesPerFrame - offset;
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
            continue;
        }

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
                    hasXingHeader = true;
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
                if (!quiet)
                {
                    fprintf(stderr, "Unsupported layer: %u\n", frame.header.Layer + 1);
                }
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
                if (!quiet)
                {
                    fprintf(stderr, "Failed to initialize audio device\n");
                }
                ma_pcm_rb_uninit(&ctx.ringBuffer);
                munmap(const_cast<uint8_t *>(mapped), fileSize);
                return 1;
            }

            if (!quiet)
            {
                printBanner(inputPath, synthBackend, frame.header);
            }
            if (verbose)
            {
                if (hasXingHeader)
                {
                    printXingHeader(xingHeader);
                }
                printStartupDiagnostics(device, cfg, frame.header.Layer, synthBackend, streamSampleRate, streamChannels);
            }

            deviceStarted = true;
        }

        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        uint32_t samples = decoder->processFrame(pcmFloat, frame);
        std::chrono::steady_clock::time_point t1 = std::chrono::steady_clock::now();

        lastSamplesPerFrame = samples;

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

        if (totalDurationSec < 0.0 && hasXingHeader && xingHeader.hasFrames && samples > 0 && streamSampleRate > 0)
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

        if (realtime && (frameCount % statsIntervalFrames) == 0 && g_stopRequested == 0)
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
                   frame.header.Bitrate / 1000,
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

        if (verbose)
        {
            double maxDb = linearToDbfs(overallPeak);
            uint64_t underrunCount = ctx.underruns.load(std::memory_order_relaxed);
            uint64_t totalErrors = crcErrorFrames + sideInfoErrorFrames + tooLargeFrames + otherErrorFrames;
            double avgSpeedX = 0.0;
            if (streamSampleRate > 0 && totalDecodeSeconds > 0.0)
            {
                double totalAudioSec = static_cast<double>(totalSamplesPerCh) / static_cast<double>(streamSampleRate);
                avgSpeedX = totalAudioSec / totalDecodeSeconds;
            }

            if (realtime)
            {
                printf("\n\n");
            }

            if (g_stopRequested != 0)
            {
                printf("Interrupted (SIGINT) Summary:\n");
            }
            else
            {
                printf("Summary:\n");
            }
            printf("  Frames:       %llu\n", static_cast<unsigned long long>(frameCount));
            if (totalErrors > 0)
            {
                printf("  Muted Err:    %llu (CRC: %llu, SideInfo: %llu, TooLarge: %llu, Other: %llu)\n",
                       static_cast<unsigned long long>(totalErrors),
                       static_cast<unsigned long long>(crcErrorFrames),
                       static_cast<unsigned long long>(sideInfoErrorFrames),
                       static_cast<unsigned long long>(tooLargeFrames),
                       static_cast<unsigned long long>(otherErrorFrames));
            }
            printf("  Samples:      %llu (total floats)\n", static_cast<unsigned long long>(totalFloats));
            printf("  Peak:         %.6f (%+.2f dBFS)\n", overallPeak, maxDb);
            printf("  Over 1.0:     %llu\n", static_cast<unsigned long long>(totalOverOne));
            printf("  Underruns:    %llu\n", static_cast<unsigned long long>(underrunCount));
            printf("  Decode Speed: %.1fx realtime\n", avgSpeedX);
        }
        else if (realtime)
        {
            printf("\n");
        }
    }

    munmap(const_cast<uint8_t *>(mapped), fileSize);
    return 0;
}
