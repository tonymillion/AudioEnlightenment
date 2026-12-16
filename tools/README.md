## Tools 

This folder contains a bunch of sample apps to test the core of the AudioEnlightenment decoder.

### mp3decode

Literally does what it says... it takes a mp3 file and decodes it into a (basic) wav file. 

It works as a simple demonstrator streaming MP3 file data into a 16 KB buffer, sets up the `mpegaudioframeextractor` using `extractor.setData()` then loops pulling out frames using `extractor.syncNextFrame()`. Once the data is used up and `syncNextFrame()` returns `SyncStatus_NeedMoreData` then we use `extractor.getBytesConsumed()` for single-pass buffer compaction, then read more data in a loop until the EOF. The tool also takes care of writing a 44-byte WAV header patched with final sample rate and sample count at the end.

### mp3play

Real-time MP3 playback straight to your sound card—no OS media frameworks, no built-in decoder crutches, just raw `AudioEnlightenment` frames hitting the DAC.

While `mp3decode` demonstrates chunked streaming I/O, `mp3play` takes the opposite approach and memory-maps (`mmap`) the entire file up front, hands the whole buffer to `mpegaudioframeextractor` with `setEndOfStream()` enabled, and sniffs out any Xing / LAME VBR headers along the way for accurate track metadata and duration reporting.

To keep playback glitch-free without stalling the audio hardware, it splits the work across two threads connected by a lock-free single-producer/single-consumer (SPSC) ring buffer:

1. **Decoder thread (producer):** Pulls frames with `extractor.syncNextFrame()`, runs them through `layer3decoder` (with SIMD synthesis enabled), and pushes interleaved float PCM into the ring buffer.
2. **Audio callback (`miniaudio` consumer):** Pulls samples directly out of the ring buffer inside `miniaudio`'s real-time device callback (`third_party/miniaudio/miniaudio.h` with `MA_NO_DECODING` and `MA_NO_ENCODING` enabled so `miniaudio` acts purely as a cross-platform audio output backend).

Run it with:
```bash
./build/mp3play path/to/track.mp3
```
