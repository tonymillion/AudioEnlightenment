# AudioEnlightenment

"A lightweight, dependency-free C++11 MPEG Audio decoder library (MPEG-1 / MPEG-2 / MPEG-2.5 / Layer III)."

YES, this is AudioEnlightenment, the signature decoder from [Sonique (the mp3 player)](https://wikipedia.org).

Over the years I've played and tweaked with the core of the engine, and recently I found the folder of all my old code and thought "You know what the world needs... another open source mp3 decoder"...

So I updated the code base for modern C++, threw together a sample tool that will decode a mp3 to a wav file and threw it on github. Hopefully as I have time I'll expand things a bit (and write up a nice overview of how the system works), or I'll get an LLM to help me write some docs or something...

Right now only the Layer III decoder is present, but the architecture allows for all layers to work—I just haven't moved the code across yet.  
~~MPEG2.5 support is kind of there, but right now its not enabled.~~ **MPEG-2.5 is now enabled and working properly!**

## Why AudioEnlightenment?
- **Zero external dependencies**: Pure C++11 with fixed-size POD structures and zero heap allocations during frame extraction or decoding.
- **Full MPEG-1, MPEG-2, and MPEG-2.5 Layer III support**: Decodes 44.1 / 48 / 32 kHz (MPEG-1), 22.05 / 24 / 16 kHz (MPEG-2), and 11.025 / 12 / 8 kHz (MPEG-2.5) mono and stereo streams, including Xing/Info VBR headers.
- **Decoupled streaming & bit-reservoir architecture**:
  - `MpegAudioFrameExtractor` handles frame sync, stream locking, Xing/Info frame detection, and contiguous bit-reservoir reassembly into self-contained `Frame` packets—keeping I/O and circular-buffer wrapping completely out of the DSP path.
  - `baseaudiolayerdecoder` / `layer3decoder` decodes `Frame` packets into interleaved floating-point PCM (`[-1.0f, 1.0f]`).
- **Silent-subband fast path (`IMDCTv2` & `Hybridv2`)**:
  - Hybridv2 skips IMDCT computation completely on all-zero subbands (using both the `m_NonZero` cutoff and an per-block zero scan) eliminating `-0.0f` / denormal float artifacts and improving LSB accuracy (-0.0/denormal floats can produce LSB fluctuations that would not be there mathematically).
- **16-byte SIMD alignment & multiply-based MS stereo**:
  - Uses `alignas(16)` across important arrays and DSP tables for clean auto-vectorization.

### Synthesis Filter Implementations & Precision

AudioEnlightenment keeps the entire IMDCT and polyphase synthesis filterbank in floating-point end-to-end—avoiding the 16-bit fixed-point intermediate quantization that raised the noise floor in early MP3 decoders—and ships three interchangeable synthesis filter classes built on Byeong Gi Lee's fast DCT-II factorization:

- **`synthesisfilter` (64-bit `double` reference)**: Computes the Lee DCT matrices from scratch in `double` precision at startup and runs the entire IDCT, history buffer, and 512-tap ISO polyphase synthesis window in 64-bit floating-point (`double`) before converting the final output sample to `float`.
- **`synthesisfilterv2` (32-bit `float`, 2D circular FIFO)**: Replaces modulo ring-buffer index arithmetic with a 16-slot 2D circular buffer and a deinterleaved polyphase window table for clean, fast single-precision (`float`) synthesis.
- **`synthesisfilterSIMD` (32-bit `float`, auto-vectorized)**: Computes `double`-precision transposed DCT matrices at startup and uses balanced pairwise tree reductions and unit-stride polyphase taps so modern compilers (Clang/GCC) auto-vectorize both the IDCT and windowing stages into 128-bit NEON / SSE or 256-bit AVX2 FMA instructions without platform-specific intrinsics.

### Accuracy & ISO/IEC 11172-4 Compliance
Under the **ISO/IEC 11172-4** MPEG-1 Audio compliance standard, a decoder achieves *full accuracy compliance* when its PCM output compared against the 64-bit floating-point reference satisfies two criteria:
- **RMS difference** $< \frac{1}{32768 \sqrt{12}} \approx 8.8 \times 10^{-6}$ full-scale ($\approx 0.29\text{ LSB}$ at 16-bit PCM).
- **Maximum peak sample difference** $\le 1\text{ LSB}$ at 16-bit PCM ($\approx 3.05 \times 10^{-5}$ full-scale).

In addition to keeping the entire synthesis pipeline in floating-point, `Hybridv2` improves LSB accuracy by bypassing the IMDCT on silent subbands and explicitly zero-filling the next overlap block, eliminating signed-zero (`-0.0f`) and subnormal floating-point rounding drift in upper frequency bands. 

Across real-world MPEG audio bitstreams, `synthesisfilterv2` and `synthesisfilterSIMD` match the 64-bit `double` reference (`synthesisfilter`) to within **±1 LSB** across 16-bit PCM output—comfortably exceeding the ISO/IEC 11172-4 full-compliance specification.

## Building

### Using Make
```bash
make            # builds build/libaudioenlightenment.a
make mp3decode  # builds build/mp3decode CLI test tool
make check      # runs syntax and pedantic warning checks
```

## Quick Test
```bash
./build/mp3decode input.mp3 output.wav
```

## License
BSD 3-Clause License. See [LICENSE](LICENSE) for details.
