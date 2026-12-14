# AudioEnlightenment

"A lightweight, dependency-free C++11 MPEG Audio decoder library (MPEG-1 / MPEG-2 / Layer III)."

YES, this is AudioEnlightenment, the signature decoder from [Sonique (the mp3 player)](https://en.wikipedia.org/wiki/Sonique_(media_player)).

Over the years I've played and tweaked with the core of the engine, and recently I found the folder of all my old code and thought "You know what the world needs... another open source mp3 decoder"...

So I updated the code base for modern C++, threw together a sample tool that will decode a mp3 to a wav file and threw it on github. Hopefully as I have time I'll expand things a bit (and write up a nice overview of how the system works), or I'll get an LLM to help me write some docs or something...

Right now only the Layer3 decoder is present, but the architecture allows for all layers to work, I just haven't moved the code across yet. MPEG2.5 support is kind of there, but right now its not enabled.


## Features
- **Zero external dependencies**: Pure C++11 with fixed-size POD structures and zero heap allocations during frame extraction or decoding.
- **Decoupled streaming architecture**:
  - `MpegAudioFrameExtractor` handles frame sync, stream locking, Xing/Info frame detection, and bit-reservoir reassembly into self-contained `Frame` packets.
  - `baseaudiolayerdecoder` / `layer3decoder` decodes `Frame` packets into interleaved floating-point PCM (`[-1.0f, 1.0f]`).
- **Thread-safe one-time table initialization** via C++11 magic statics.

## Building

### Using Make
```bash
make            # builds build/libaudioenlightenment.a
make mp3decode  # builds build/mp3decode CLI test tool
make check      # runs syntax and pedantic warning checks
```

### Using CMake
```bash
cmake -B build && cmake --build build
```

## Quick Test
```bash
./build/mp3decode input.mp3 output.wav
```

## License
BSD 3-Clause License. See [LICENSE](LICENSE) for details.