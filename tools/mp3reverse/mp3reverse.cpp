// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 1999-2026, Tony Million

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

#include "frame.h"
#include "header.h"
#include "layer3decoderv2.h"
#include "mpegaudioframeextractor.h"
#include "synthesisfilterSIMD.h"
#include "xingheader.h"

namespace
{

// ---------------------------------------------------------------------------
// Terminal raw-mode helper for single-keypress input (POSIX / macOS / Linux)
// ---------------------------------------------------------------------------
struct TerminalGuard
{
    struct termios origTermios;
    int origFlags;
    bool active;

    TerminalGuard() : origFlags(0), active(false)
    {
        if (!isatty(STDIN_FILENO))
        {
            return;
        }

        if (tcgetattr(STDIN_FILENO, &origTermios) != 0)
        {
            return;
        }

        struct termios raw = origTermios;
        raw.c_lflag &= static_cast<tcflag_t>(~(ICANON | ECHO));
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;

        if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) != 0)
        {
            return;
        }

        origFlags = fcntl(STDIN_FILENO, F_GETFL, 0);
        if (origFlags >= 0)
        {
            fcntl(STDIN_FILENO, F_SETFL, origFlags | O_NONBLOCK);
        }

        active = true;
    }

    ~TerminalGuard()
    {
        if (active)
        {
            tcsetattr(STDIN_FILENO, TCSANOW, &origTermios);
            if (origFlags >= 0)
            {
                fcntl(STDIN_FILENO, F_SETFL, origFlags);
            }
        }
    }
};

struct IndexedFrame
{
    Frame frame;
    bool isSilent;
};

// ---------------------------------------------------------------------------
// Shared playback state between the miniaudio callback thread and main thread
// ---------------------------------------------------------------------------
struct PlayerState
{
    std::vector<IndexedFrame> frames;

    uint32_t sampleRate = 44100;
    uint32_t channels = 2;
    uint32_t samplesPerFrame = 1152;
    uint64_t totalSamples = 0;
    uint64_t totalDurationMs = 0;

    // Decoder state (accessed only under decoderMutex)
    std::mutex decoderMutex;
    layer3decoderv2 decoder;
    synthesisfilterSIMD filter0;
    synthesisfilterSIMD filter1;

    // Current frame index and playback direction (+1 forward, -1 reverse)
    std::atomic<int64_t> currentFrame{ 0 };
    std::atomic<int> direction{ 1 };
    std::atomic<bool> paused{ false };
    std::atomic<bool> finished{ false };

    // Scratch buffers for decoding one frame (max 1152 * 2 floats = 2304 floats)
    float primeBuffer[1152 * 2];
    float pcmBuffer[1152 * 2];
    uint32_t pcmSampleOffset = 0;
    uint32_t pcmSampleCount = 0;

    // When flipping direction or seeking, clear any leftover samples in pcmBuffer
    std::atomic<bool> flushPending{ false };
};

// Reverse interleaved PCM sample frames (NOT individual floats, so L/R stay paired)
void reverseInterleavedSamples(float *samples, uint32_t numSampleFrames, uint32_t channels)
{
    if (numSampleFrames <= 1)
    {
        return;
    }

    uint32_t left = 0;
    uint32_t right = numSampleFrames - 1;

    while (left < right)
    {
        if (channels == 1)
        {
            float tmp = samples[left];
            samples[left] = samples[right];
            samples[right] = tmp;
        }
        else
        {
            uint32_t lIdx = left * 2;
            uint32_t rIdx = right * 2;

            float tmpL = samples[lIdx];
            float tmpR = samples[lIdx + 1];

            samples[lIdx] = samples[rIdx];
            samples[lIdx + 1] = samples[rIdx + 1];

            samples[rIdx] = tmpL;
            samples[rIdx + 1] = tmpR;
        }

        left++;
        right--;
    }
}

bool decodeNextFrameLocked(PlayerState &state)
{
    const int64_t frameCount = static_cast<int64_t>(state.frames.size());
    if (frameCount == 0)
    {
        return false;
    }

    int dir = state.direction.load(std::memory_order_relaxed);
    int64_t idx = state.currentFrame.load(std::memory_order_relaxed);

    if (idx < 0 || idx >= frameCount)
    {
        state.finished.store(true, std::memory_order_relaxed);
        return false;
    }

    const IndexedFrame &entry = state.frames[static_cast<size_t>(idx)];
    uint32_t decoded = 0;

    if (dir >= 0)
    {
        if (entry.isSilent)
        {
            state.decoder.reset();
            std::memset(state.pcmBuffer, 0, state.samplesPerFrame * state.channels * sizeof(float));
            decoded = state.samplesPerFrame;
        }
        else
        {
            decoded = state.decoder.processFrame(state.pcmBuffer, entry.frame);
        }

        idx++;
        if (idx >= frameCount)
        {
            idx = frameCount - 1;
            state.finished.store(true, std::memory_order_relaxed);
        }
        else
        {
            state.finished.store(false, std::memory_order_relaxed);
        }
    }
    else
    {
        // Reverse playback: reset layer3decoder + synthesis filterbanks,
        // prime with frames[idx - 1] so IMDCT overlap-add (prevblck) and the
        // polyphase synthesis filter delay line match a continuous forward decode,
        // then decode frames[idx] and reverse its interleaved PCM samples.
        state.decoder.reset();

        if (entry.isSilent)
        {
            std::memset(state.pcmBuffer, 0, state.samplesPerFrame * state.channels * sizeof(float));
            decoded = state.samplesPerFrame;
        }
        else
        {
            if (idx > 0 && !state.frames[static_cast<size_t>(idx - 1)].isSilent)
            {
                state.decoder.processFrame(state.primeBuffer, state.frames[static_cast<size_t>(idx - 1)].frame);
            }

            decoded = state.decoder.processFrame(state.pcmBuffer, entry.frame);
            reverseInterleavedSamples(state.pcmBuffer, decoded, state.channels);
        }

        idx--;
        if (idx < 0)
        {
            idx = 0;
            state.finished.store(true, std::memory_order_relaxed);
        }
        else
        {
            state.finished.store(false, std::memory_order_relaxed);
        }
    }

    state.currentFrame.store(idx, std::memory_order_relaxed);
    state.pcmSampleOffset = 0;
    state.pcmSampleCount = decoded;
    return decoded > 0;
}

void audioDataCallback(ma_device *pDevice, void *pOutput, const void *pInput, ma_uint32 frameCount)
{
    (void)pInput;

    PlayerState *state = static_cast<PlayerState *>(pDevice->pUserData);
    float *out = static_cast<float *>(pOutput);
    const uint32_t channels = state->channels;

    if (state->paused.load(std::memory_order_relaxed))
    {
        std::memset(out, 0, frameCount * channels * sizeof(float));
        return;
    }

    std::lock_guard<std::mutex> lock(state->decoderMutex);

    if (state->flushPending.exchange(false, std::memory_order_relaxed))
    {
        state->pcmSampleOffset = 0;
        state->pcmSampleCount = 0;
    }

    ma_uint32 written = 0;
    while (written < frameCount)
    {
        if (state->pcmSampleOffset >= state->pcmSampleCount)
        {
            if (!decodeNextFrameLocked(*state))
            {
                std::memset(out + (written * channels), 0, (frameCount - written) * channels * sizeof(float));
                break;
            }
        }

        uint32_t avail = state->pcmSampleCount - state->pcmSampleOffset;
        uint32_t needed = frameCount - written;
        uint32_t toCopy = (avail < needed) ? avail : needed;

        std::memcpy(out + (written * channels),
                    state->pcmBuffer + (state->pcmSampleOffset * channels),
                    toCopy * channels * sizeof(float));

        state->pcmSampleOffset += toCopy;
        written += toCopy;
    }
}

void formatTimeMs(uint64_t ms, char *buf, size_t bufSize)
{
    uint64_t totalSeconds = ms / 1000;
    uint64_t minutes = totalSeconds / 60;
    uint64_t seconds = totalSeconds % 60;
    uint64_t tenths = (ms % 1000) / 100;
    std::snprintf(buf, bufSize, "%02llu:%02llu.%llu",
                  static_cast<unsigned long long>(minutes),
                  static_cast<unsigned long long>(seconds),
                  static_cast<unsigned long long>(tenths));
}

bool extractAllLayer3Frames(const char *path, PlayerState &state)
{
    FILE *fp = std::fopen(path, "rb");
    if (!fp)
    {
        std::fprintf(stderr, "Error: could not open '%s'\n", path);
        return false;
    }

    std::fseek(fp, 0, SEEK_END);
    long fileSizeLong = std::ftell(fp);
    std::fseek(fp, 0, SEEK_SET);

    if (fileSizeLong <= 0)
    {
        std::fclose(fp);
        std::fprintf(stderr, "Error: empty or unreadable file '%s'\n", path);
        return false;
    }

    std::vector<uint8_t> fileData(static_cast<size_t>(fileSizeLong));
    size_t bytesRead = std::fread(fileData.data(), 1, fileData.size(), fp);
    std::fclose(fp);

    if (bytesRead != fileData.size())
    {
        std::fprintf(stderr, "Error: failed to read full file '%s'\n", path);
        return false;
    }

    MpegAudioFrameExtractor extractor;
    extractor.setData(fileData.data(), static_cast<uint32_t>(fileData.size()));
    extractor.setEndOfStream();

    Frame frame;
    bool gotHeaderInfo = false;
    uint64_t totalSamples = 0;
    uint32_t crcErrorFrames = 0;
    uint32_t sideInfoErrorFrames = 0;
    uint32_t tooLargeFrames = 0;
    uint32_t otherErrorFrames = 0;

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

            if (gotHeaderInfo)
            {
                IndexedFrame silent{};
                silent.isSilent = true;
                state.frames.push_back(silent);
                totalSamples += state.samplesPerFrame;
            }
            continue;
        }

        if (res.status == SyncStatus_Success)
        {
            if (frame.header.Layer != LAYER3)
            {
                std::fprintf(stderr, "Error: non-Layer III stream detected (only Layer III is supported).\n");
                return false;
            }

            if (!gotHeaderInfo)
            {
                state.sampleRate = frame.header.SampleRate;
                state.channels = frame.header.Channels;
                state.samplesPerFrame = frame.header.SamplesPerFrame;
                gotHeaderInfo = true;
            }

            IndexedFrame entry{};
            entry.frame = frame;
            entry.isSilent = false;
            state.frames.push_back(entry);
            totalSamples += frame.header.SamplesPerFrame;
        }
        else if (res.status == SyncStatus_Xing || res.status == SyncStatus_NotEnoughBRV)
        {
            continue;
        }
        else if (res.status == SyncStatus_NeedMoreData || res.status == SyncStatus_Done)
        {
            break;
        }
    }

    if (state.frames.empty())
    {
        std::fprintf(stderr, "Error: no valid Layer III frames found in '%s'\n", path);
        return false;
    }

    uint32_t totalErrors = crcErrorFrames + sideInfoErrorFrames + tooLargeFrames + otherErrorFrames;
    if (totalErrors > 0)
    {
        std::printf("Muted %u bad frames (CRC: %u, SideInfo: %u, TooLarge: %u, Other: %u)\n",
                    totalErrors,
                    crcErrorFrames,
                    sideInfoErrorFrames,
                    tooLargeFrames,
                    otherErrorFrames);
    }

    state.totalSamples = totalSamples;
    state.totalDurationMs = (totalSamples * 1000ull) / state.sampleRate;
    return true;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "Usage: %s <file.mp3>\n", argv[0]);
        return 1;
    }

    PlayerState state;

    std::printf("Indexing '%s'...\n", argv[1]);
    if (!extractAllLayer3Frames(argv[1], state))
    {
        return 1;
    }

    state.decoder.setSynthesisFilters(&state.filter0, &state.filter1);
    state.decoder.reset();

    char totalBuf[32];
    formatTimeMs(state.totalDurationMs, totalBuf, sizeof(totalBuf));
    std::printf("Loaded %zu frames (%u Hz, %u ch, %u samples/frame, duration %s)\n",
                state.frames.size(),
                state.sampleRate,
                state.channels,
                state.samplesPerFrame,
                totalBuf);
    std::printf("Controls: [Space/R] Reverse/Forward  [P] Pause  [Left/Right] Seek 5s  [Q] Quit\n");

    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = state.channels;
    config.sampleRate = state.sampleRate;
    config.dataCallback = audioDataCallback;
    config.pUserData = &state;

    ma_device device;
    if (ma_device_init(nullptr, &config, &device) != MA_SUCCESS)
    {
        std::fprintf(stderr, "Error: failed to initialize miniaudio playback device.\n");
        return 1;
    }

    if (ma_device_start(&device) != MA_SUCCESS)
    {
        std::fprintf(stderr, "Error: failed to start miniaudio playback device.\n");
        ma_device_uninit(&device);
        return 1;
    }

    TerminalGuard termGuard;
    bool running = true;

    while (running)
    {
        char ch = 0;
        while (read(STDIN_FILENO, &ch, 1) == 1)
        {
            if (ch == 'q' || ch == 'Q')
            {
                running = false;
                break;
            }
            else if (ch == ' ' || ch == 'r' || ch == 'R')
            {
                int newDir = -state.direction.load(std::memory_order_relaxed);
                state.direction.store(newDir, std::memory_order_relaxed);
                state.finished.store(false, std::memory_order_relaxed);
                state.flushPending.store(true, std::memory_order_relaxed);
            }
            else if (ch == 'p' || ch == 'P')
            {
                bool isPaused = state.paused.load(std::memory_order_relaxed);
                state.paused.store(!isPaused, std::memory_order_relaxed);
            }
            else if (ch == 27) // Escape sequence for arrow keys
            {
                char seq[2] = { 0, 0 };
                if (read(STDIN_FILENO, &seq[0], 1) == 1 && read(STDIN_FILENO, &seq[1], 1) == 1)
                {
                    if (seq[0] == '[')
                    {
                        int64_t stepFrames = static_cast<int64_t>((5ull * state.sampleRate) / state.samplesPerFrame);
                        std::lock_guard<std::mutex> lock(state.decoderMutex);
                        int64_t idx = state.currentFrame.load(std::memory_order_relaxed);

                        if (seq[1] == 'C') // Right arrow (+5s)
                        {
                            idx += stepFrames;
                        }
                        else if (seq[1] == 'D') // Left arrow (-5s)
                        {
                            idx -= stepFrames;
                        }

                        if (idx < 0)
                        {
                            idx = 0;
                        }
                        if (idx >= static_cast<int64_t>(state.frames.size()))
                        {
                            idx = static_cast<int64_t>(state.frames.size()) - 1;
                        }

                        state.currentFrame.store(idx, std::memory_order_relaxed);
                        state.decoder.reset();
                        state.pcmSampleOffset = 0;
                        state.pcmSampleCount = 0;
                        state.finished.store(false, std::memory_order_relaxed);
                    }
                }
            }
        }

        int64_t idx = state.currentFrame.load(std::memory_order_relaxed);
        uint64_t curMs = (static_cast<uint64_t>(idx) * state.samplesPerFrame * 1000ull) / state.sampleRate;
        char curBuf[32];
        formatTimeMs(curMs, curBuf, sizeof(curBuf));

        const char *dirStr = "FWD";
        if (state.direction.load(std::memory_order_relaxed) < 0)
        {
            dirStr = "REV";
        }
        const char *pauseStr = "";
        if (state.paused.load(std::memory_order_relaxed))
        {
            pauseStr = " [PAUSED]";
        }

        std::printf("\r[%s] Frame %5lld / %zu  %s / %s%s   ",
                    dirStr,
                    static_cast<long long>(idx),
                    state.frames.size(),
                    curBuf,
                    totalBuf,
                    pauseStr);
        std::fflush(stdout);

        usleep(50000);
    }

    std::printf("\n");
    ma_device_uninit(&device);
    return 0;
}
