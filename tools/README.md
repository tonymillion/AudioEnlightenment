## Tools

This folder contains a bunch of sample apps to test and demonstrate the core of the AudioEnlightenment decoder.

### mp3decode

Literally does what it says... it takes an MPEG audio file (Layer I, II, or III) and decodes it into a WAV file.

It works as a simple demonstrator streaming file data into a 16 KB buffer, sets up `MpegAudioFrameExtractor` using `extractor.setData()`, then loops pulling out frames using `extractor.syncNextFrame()`. Once the data is used up and `syncNextFrame()` returns `SyncStatus_NeedMoreData`, it uses `extractor.getBytesConsumed()` for single-pass buffer compaction and reads more data in a loop until EOF. It uses `layer1decoder`, `layer2decoder`, or `layer3decoderv2`, prints any Xing/LAME header metadata, patches the final 44-byte WAV header with sample rate, channels, and sample count, and prints a decode summary (peak, dBFS, `> 1.0` count, decode time, and realtime multiplier).

Usage:
```bash
./build/mp3decode [options] <input.mp3|.mp2|.mp1> <output.wav>
```

Options:
* `-f, --format <pcm16|float32>` — Output WAV format (default: `pcm16`)
* `-s, --synth <ref|v2|simd>` — Synthesis filter backend (default: `simd`)
* `-h, --help` — Show help message and exit

---

### mp3play

Real-time MPEG audio (Layer I, II, or III) playback straight to your sound card—no OS media frameworks, no built-in decoder crutches, just raw `AudioEnlightenment` frames hitting the DAC.

While `mp3decode` demonstrates chunked streaming I/O, `mp3play` memory-maps (`mmap`) the entire file up front, hands the whole buffer to `MpegAudioFrameExtractor` with `setEndOfStream()` enabled, and sniffs out any Xing / LAME VBR headers along the way for accurate track metadata and duration reporting.

To keep playback glitch-free without stalling the audio hardware, it splits the work across two threads connected by a ~0.5 s lock-free single-producer/single-consumer (SPSC) ring buffer (`ma_pcm_rb`):

1. **Decoder thread (producer):** Pulls frames with `extractor.syncNextFrame()`, runs them through `layer1decoder`, `layer2decoder`, or `layer3decoderv2` (with selectable synthesis filter), and pushes interleaved float PCM into the ring buffer.
2. **Audio callback (`miniaudio` consumer):** Pulls samples directly out of the ring buffer inside `miniaudio`'s real-time device callback (`third_party/miniaudio/miniaudio.h` with `MA_NO_DECODING` and `MA_NO_ENCODING` enabled so `miniaudio` acts purely as a cross-platform audio output backend).

Usage:
```bash
./build/mp3play [options] <input.mp3|.mp2|.mp1>
```

Options:
* `-s, --synth <ref|v2|simd>` — Synthesis filter backend (default: `simd`)
* `-q, --quiet` — Suppress all output (overrides `-v` and `-r`)
* `-v, --verbose` — Print Xing/LAME headers, audio device diagnostics, and end-of-track summary
* `-r, --realtime` — Show live updating status line (every 8 frames; every frame with `-v`)
* `-h, --help` — Show help message and exit

---

### mp3reverse

Interactive real-time forward/reverse Layer III console player.

At startup, it reads the file once, runs `MpegAudioFrameExtractor` over the entire stream, and stores every extracted `Frame` (with `main_data` already resolved) in a `std::vector<Frame>` in RAM—closing the file immediately. Playback runs directly out of memory using `layer3decoderv2` and `synthesisfilterSIMD`, with `miniaudio` handling audio output and POSIX `termios` providing non-blocking single-keypress controls.

During reverse playback, it resets `layer3decoderv2` (clearing `prevblck` and both synthesis filterbank delay lines), silently decodes `frames[idx - 1]` to prime the overlap-add and polyphase filter state, decodes `frames[idx]`, and reverses the interleaved PCM sample pairs in place so reverse audio matches a reversed WAV decode cleanly.

Usage:
```bash
./build/mp3reverse <file.mp3>
```

Controls:
* **`Space` / `R`:** Toggle playback direction between forward (`FWD`) and reverse (`REV`)
* **`P`:** Pause / resume
* **`Left` / `Right`:** Seek backward / forward by 5 seconds (resets decoder state for a clean seek)
* **`Q`:** Quit

---

### checkpeaks

Lightweight headless verification tool that memory-maps an MPEG audio file (Layer I, II, or III), decodes every frame (defaulting to `synthesisfilterSIMD`), and reports:

* Total frames and decoded float count
* Peak amplitude and dBFS
* RMS amplitude and dBFS
* Count of samples exceeding `1.0` (`Over 1.0`)

Swap `synthesisfilterSIMD` for `synthesisfilter` in `tools/checkpeaks.cpp` to compare reference vs. SIMD output directly.

Usage:
```bash
./build/checkpeaks <input.mp1|.mp2|.mp3>
```
