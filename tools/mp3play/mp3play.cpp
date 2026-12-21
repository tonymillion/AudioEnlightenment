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

#include "mpegaudioframeextractorv2.h"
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

static uint32_t samplesPerFrame(const Header &header)
{
    if (header.Layer == LAYER1)
    {
        return 384;
    }
    if (header.Layer == LAYER2)
    {
        return 1152;
    }
    return (header.MpegVersion == MPEG1) ? 1152 : 576;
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

struct BackgroundScanState
{
    std::atomic<bool>     stop{false};
    std::atomic<bool>     done{false};
    std::atomic<uint32_t> progressPct{0};
    std::atomic<uint64_t> frames{0};
    std::atomic<uint64_t> audioSamplesPerCh{0};
    std::atomic<uint64_t> bitrateSum{0};
    std::atomic<uint32_t> minBitrate{0};
    std::atomic<uint32_t> maxBitrate{0};
    std::atomic<uint32_t> sampleRate{0};
};

static void runBackgroundScan(const uint8_t *mapped, size_t fileSize, BackgroundScanState *state)
{
    MpegAudioFrameExtractorV2 scanExtractor;
    scanExtractor.setData(mapped, static_cast<uint32_t>(fileSize));
    scanExtractor.setEndOfStream();

    Frame scanFrame{};
    uint64_t frames = 0;
    uint64_t totalSamplesPerCh = 0;
    uint64_t bitrateSum = 0;
    uint32_t minBps = 0;
    uint32_t maxBps = 0;
    uint32_t sampleRate = 0;

    for (;;)
    {
        if (g_stopRequested != 0 || state->stop.load(std::memory_order_relaxed))
        {
            return;
        }

        SyncResult res = scanExtractor.syncNextFrame(scanFrame);

        if (res.status == SyncStatus_Done || res.status == SyncStatus_NeedMoreData)
        {
            break;
        }

        if (res.status != SyncStatus_Success)
        {
            continue;
        }

        if (sampleRate == 0)
        {
            sampleRate = scanFrame.header.SampleRate;
        }

        uint32_t bps = scanFrame.header.Bitrate;
        frames++;
        totalSamplesPerCh += samplesPerFrame(scanFrame.header);
        bitrateSum += bps;

        if (minBps == 0 || bps < minBps)
        {
            minBps = bps;
        }
        if (bps > maxBps)
        {
            maxBps = bps;
        }

        if ((frames & 63) == 0 && fileSize > 0)
        {
            uint32_t consumed = scanExtractor.getBytesConsumed();
            uint32_t pct = static_cast<uint32_t>(
                (static_cast<uint64_t>(consumed) * 100ULL) / static_cast<uint64_t>(fileSize));
            if (pct > 100)
            {
                pct = 100;
            }
            state->progressPct.store(pct, std::memory_order_relaxed);
        }
    }

    state->progressPct.store(100, std::memory_order_relaxed);
    state->frames.store(frames, std::memory_order_relaxed);
    state->audioSamplesPerCh.store(totalSamplesPerCh, std::memory_order_relaxed);
    state->bitrateSum.store(bitrateSum, std::memory_order_relaxed);
    state->minBitrate.store(minBps, std::memory_order_relaxed);
    state->maxBitrate.store(maxBps, std::memory_order_relaxed);
    state->sampleRate.store(sampleRate, std::memory_order_relaxed);
    state->done.store(true, std::memory_order_release);
}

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

static void printBanner(const char *filePath, SynthBackend synthBackend, const Header &header, bool hasXingHeader)
{
    printf("    ___ ____\n");
    printf("   / _ | ___|  audioEnlightenment\n");
    printf("  / __ | ___|  MPEG Audio Decoder (Sonique lineage)\n");
    printf(" /_/ |_|____|  Synthesis: %s\n", synthBackendName(synthBackend));
    printf("\n");
    printf("  File:    %s\n", baseFileName(filePath));
    printf("  Stream:  %s %s | %u Hz | %u ch | %u kbps%s\n",
           mpegVersionName(header.MpegVersion),
           layerName(header.Layer),
           header.SampleRate,
           header.Channels,
           header.Bitrate / 1000,
           hasXingHeader ? "" : " (no Xing, scanning...)");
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

    MpegAudioFrameExtractorV2 extractor;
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

    BackgroundScanState scanState;
    std::thread scanThread;
    bool scanActive = false;
    bool scanResultApplied = false;
    uint32_t spinnerIndex = 0;

    ma_uint32 rbFrames = 0;
    uint32_t streamSampleRate = 0;
    uint32_t streamChannels = 0;
    uint32_t streamSamplesPerFrame = 0;
    uint64_t frameCount = 0;
    uint64_t knownTotalFrames = 0;
    uint64_t errorFrames = 0;
    uint64_t bitrateSum = 0;
    uint32_t minBitrate = 0;
    uint32_t maxBitrate = 0;
    bool hasLockedAvgBitrate = false;
    uint32_t lockedAvgBitrateKbps = 0;
    uint64_t totalSamplesPerCh = 0;
    uint64_t totalFloats = 0;
    uint64_t totalOverOne = 0;
    float overallPeak = 0.0f;
    double totalDurationSec = -1.0;

    double totalDecodeSeconds = 0.0;

    Frame frame{};
    float pcmFloat[MAX_MPEG_PCM_FLOATS];

    const uint64_t statsIntervalFrames = (realtime && verbose) ? 1 : 8;
    const size_t progressBarWidth = 16;
    static const char spinnerChars[4] = { '|', '/', '-', '\\' };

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
                    hasXingHeader = true;
                }
            }
            continue;
        }

        if (res.status == SyncStatus_NotEnoughBRV)
        {
            continue;
        }

        uint32_t samples = 0;

        if (res.status < 0)
        {
            errorFrames++;
            if (!deviceStarted || streamSamplesPerFrame == 0)
            {
                continue;
            }
            samples = streamSamplesPerFrame;
            std::memset(pcmFloat, 0, samples * streamChannels * sizeof(float));
        }
        else if (res.status != SyncStatus_Success)
        {
            continue;
        }
        else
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
                    if (!quiet)
                    {
                        fprintf(stderr, "Unsupported layer: %u\n", frame.header.Layer + 1);
                    }
                    break;
                }

                streamSampleRate = frame.header.SampleRate;
                streamChannels = frame.header.Channels;
                streamSamplesPerFrame = samplesPerFrame(frame.header);
                ctx.channels = streamChannels;

                if (hasXingHeader && xingHeader.hasFrames && streamSampleRate > 0 && streamSamplesPerFrame > 0)
                {
                    knownTotalFrames = xingHeader.Frames;
                    totalDurationSec = (static_cast<double>(xingHeader.Frames) * static_cast<double>(streamSamplesPerFrame)) /
                                       static_cast<double>(streamSampleRate);
                    if (xingHeader.hasBytes && totalDurationSec > 0.0)
                    {
                        lockedAvgBitrateKbps = static_cast<uint32_t>(
                            ((static_cast<double>(xingHeader.Bytes) * 8.0) / totalDurationSec) / 1000.0);
                        hasLockedAvgBitrate = true;
                    }
                }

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
                    printBanner(inputPath, synthBackend, frame.header, hasXingHeader);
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

                // If there is no Xing header, scan headers on a background thread
                // over the shared read-only mmap buffer to resolve exact duration,
                // total frame count, and overall average bitrate.
                if (!hasXingHeader)
                {
                    scanActive = true;
                    scanThread = std::thread(runBackgroundScan, mapped, fileSize, &scanState);
                }
            }

            std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
            samples = decoder->processFrame(pcmFloat, frame);
            std::chrono::steady_clock::time_point t1 = std::chrono::steady_clock::now();

            totalDecodeSeconds += std::chrono::duration<double>(t1 - t0).count();

            if (samples > 0)
            {
                streamSamplesPerFrame = samples;
            }

            uint32_t bps = frame.header.Bitrate;
            bitrateSum += bps;
            if (minBitrate == 0 || bps < minBitrate)
            {
                minBitrate = bps;
            }
            if (bps > maxBitrate)
            {
                maxBitrate = bps;
            }
        }

        uint32_t floatCount = samples * streamChannels;
        for (uint32_t i = 0; i < floatCount; i++)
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

        frameCount++;
        totalSamplesPerCh += samples;
        totalFloats += floatCount;

        if (scanActive && !scanResultApplied && scanState.done.load(std::memory_order_acquire))
        {
            uint64_t scanFrames = scanState.frames.load(std::memory_order_relaxed);
            uint64_t scanSamples = scanState.audioSamplesPerCh.load(std::memory_order_relaxed);
            uint64_t scanSum = scanState.bitrateSum.load(std::memory_order_relaxed);
            uint32_t scanRate = scanState.sampleRate.load(std::memory_order_relaxed);

            if (scanFrames > 0)
            {
                knownTotalFrames = scanFrames;
                lockedAvgBitrateKbps = static_cast<uint32_t>((scanSum / scanFrames) / 1000);
                hasLockedAvgBitrate = true;
            }
            if (scanSamples > 0 && scanRate > 0)
            {
                totalDurationSec = static_cast<double>(scanSamples) / static_cast<double>(scanRate);
            }
            scanResultApplied = true;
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

            uint32_t bytesConsumed = extractor.getBytesConsumed();
            double fileProgress = 0.0;
            if (fileSize > 0)
            {
                fileProgress = static_cast<double>(bytesConsumed) / static_cast<double>(fileSize);
            }

            char totalBuf[32];
            char barBuf[progressBarWidth + 1];
            bool isEstimated = false;
            if (totalDurationSec > 0.0)
            {
                formatTime(totalDurationSec, totalBuf, sizeof(totalBuf));
                formatProgressBar(elapsedSec / totalDurationSec, barBuf, progressBarWidth);
            }
            else if (bytesConsumed > 0 && elapsedSec > 0.0)
            {
                double estTotalSec = elapsedSec * (static_cast<double>(fileSize) / static_cast<double>(bytesConsumed));
                formatTime(estTotalSec, totalBuf, sizeof(totalBuf));
                formatProgressBar(fileProgress, barBuf, progressBarWidth);
                isEstimated = true;
            }
            else
            {
                snprintf(totalBuf, sizeof(totalBuf), "--:--");
                formatProgressBar(fileProgress, barBuf, progressBarWidth);
            }

            char totalFramesBuf[32];
            if (knownTotalFrames > 0)
            {
                snprintf(totalFramesBuf, sizeof(totalFramesBuf), "%llu",
                         static_cast<unsigned long long>(knownTotalFrames));
            }
            else
            {
                snprintf(totalFramesBuf, sizeof(totalFramesBuf), "Unknown");
            }

            uint32_t displayBitrateKbps = 0;
            if (hasLockedAvgBitrate)
            {
                displayBitrateKbps = lockedAvgBitrateKbps;
            }
            else
            {
                uint64_t goodFrames = (frameCount > errorFrames) ? (frameCount - errorFrames) : 0;
                if (goodFrames > 0)
                {
                    displayBitrateKbps = static_cast<uint32_t>((bitrateSum / goodFrames) / 1000);
                }
            }

            uint64_t underrunCount = ctx.underruns.load(std::memory_order_relaxed);

            char scanBuf[32];
            if (scanActive && !scanResultApplied)
            {
                char spinner = spinnerChars[spinnerIndex & 3];
                spinnerIndex++;
                uint32_t pct = scanState.progressPct.load(std::memory_order_relaxed);
                snprintf(scanBuf, sizeof(scanBuf), " | scan %c %3u%%", spinner, pct);
            }
            else
            {
                scanBuf[0] = '\0';
            }

            printf("\r[%s] %s/%s%s | f:%llu/%s | %3ukbps | ur:%llu%s                ",
                   barBuf,
                   elapsedBuf,
                   isEstimated ? "~" : " ",
                   totalBuf,
                   static_cast<unsigned long long>(frameCount),
                   totalFramesBuf,
                   displayBitrateKbps,
                   static_cast<unsigned long long>(underrunCount),
                   scanBuf);
            fflush(stdout);
        }
    }

    scanState.stop.store(true, std::memory_order_relaxed);
    if (scanThread.joinable())
    {
        scanThread.join();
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
            double avgSpeedX = 0.0;
            if (streamSampleRate > 0 && totalDecodeSeconds > 0.0)
            {
                double totalAudioSec = static_cast<double>(totalSamplesPerCh) / static_cast<double>(streamSampleRate);
                avgSpeedX = totalAudioSec / totalDecodeSeconds;
            }

            uint64_t goodFrames = (frameCount > errorFrames) ? (frameCount - errorFrames) : 0;
            uint32_t avgBitrateKbps = (goodFrames > 0)
                ? static_cast<uint32_t>((bitrateSum / goodFrames) / 1000)
                : 0;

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
            printf("  Frames:       %llu", static_cast<unsigned long long>(frameCount));
            if (errorFrames > 0)
            {
                printf(" (%llu concealed with silence)", static_cast<unsigned long long>(errorFrames));
            }
            printf("\n");
            if (minBitrate != maxBitrate)
            {
                printf("  Avg Bitrate:  %u kbps (VBR: %u-%u kbps)\n",
                       avgBitrateKbps,
                       minBitrate / 1000,
                       maxBitrate / 1000);
            }
            else
            {
                printf("  Bitrate:      %u kbps (CBR)\n", avgBitrateKbps);
            }
            if (scanResultApplied)
            {
                uint64_t scanFrames = scanState.frames.load(std::memory_order_relaxed);
                uint64_t scanSum = scanState.bitrateSum.load(std::memory_order_relaxed);
                uint32_t scanAvgKbps = (scanFrames > 0) ? static_cast<uint32_t>((scanSum / scanFrames) / 1000) : 0;
                char totalBuf[32];
                formatTime(totalDurationSec, totalBuf, sizeof(totalBuf));
                printf("  File Scan:    %llu frames | %s | avg %u kbps (%u-%u kbps)\n",
                       static_cast<unsigned long long>(scanFrames),
                       totalBuf,
                       scanAvgKbps,
                       scanState.minBitrate.load(std::memory_order_relaxed) / 1000,
                       scanState.maxBitrate.load(std::memory_order_relaxed) / 1000);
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
