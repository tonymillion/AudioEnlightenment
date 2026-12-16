<p align="center">
  <img src="resources/icons/audioenlightenment-icon.png" alt="AudioEnlightenment Logo" width="140" />
</p>

<h1 align="center">AudioEnlightenment</h1>

<p align="center">
  <strong>The signature MPEG Audio decoder engine from <a href="https://en.wikipedia.org/wiki/Sonique_(media_player)">Sonique</a>, modernized in dependency-free C++11.</strong>
</p>

---

**Yes, *that* Sonique.**

If you were around in the late '90s and early 2000s, you probably remember Sonique: the liquid-metal, spline-driven MP3 player that looked like nothing else on Windows and had a reputation for sounding noticeably better than the competition. Whether that reputation was pure audiophile placebo or not, Sonique genuinely *did* run a novel, ground-up Layer III engine, with end-to-end floating-point DSP, custom fast transforms, and zero inherited ISO reference-code baggage.

Over the years I kept poking at the core engine, and recently I dug up the original archive and thought: *"You know what the world desperately needs... another open-source MP3 decoder."* So I cleaned it up for modern C++11, wired up SIMD auto-vectorization, and put it on GitHub.

Right now **Layer III** is live and battle-tested. The architecture is built for Layers I and II as well, which will land as I port them over.

---

## Highlights

- **Zero dependencies, zero runtime heap allocations**: Pure C++11 built around fixed-size POD structs (`Frame`, `Header`, `SideInfo`). No `new`, no `malloc`, and no STL containers in the hot path.
- **Full MPEG-1, MPEG-2, and MPEG-2.5 Layer III**: Decodes every standard sample rate from **48 kHz down to 8 kHz**, mono and stereo (including Joint Stereo, MS, and Intensity), plus **Xing / Info** VBR headers.
- **Hardware-verified CRC-16 protection**: Validates MPEG CRC-16-IBM (`0x8005`) checksums across frame headers and Layer III side info before corrupt data can touch the bit reservoir.
- **End-to-end floating-point DSP**: Runs the entire hybrid filterbank, IMDCT, and polyphase synthesis in floating-point (`float` or `double`), avoiding the 16-bit fixed-point intermediate quantization noise of classic decoders.
- **Compiler-friendly SIMD**: 16-byte aligned tables and pairwise reductions let Clang and GCC auto-vectorize the synthesis filter into NEON, SSE, or AVX2/FMA instructions, with no platform intrinsics required.
- **Silent-subband IMDCT bypass**: Tracks the active non-zero band cutoff and skips the IMDCT completely on silent upper subbands, cutting out wasted transforms on typical music while remaining bit-identical to running all 32 bands.
- **ISO/IEC 11172-4 Full Accuracy Compliant**: Matches the 64-bit `double` reference output to within **±1 LSB** across 16-bit PCM.

## Fast Where It Counts (Desktop to Embedded)

AudioEnlightenment was built to run lean without sacrificing floating-point precision, making it just as comfortable running flat-out on a modern desktop CPU as it is tucked into an embedded target like an **STM32** or **ESP32**:

- **Fast-path Huffman decoding above `BigValues`**: Most MP3 decoders blindly copy the ISO `dist10` reference code, calling a single generic quadruple-decoding function with repeated table lookups and branches on every iteration above `BigValues`. Instead, AudioEnlightenment checks the table selection once up front and runs a tight, dedicated loop for each of the two possible branches (`HuffmanDecode4_32` or `HuffmanDecode4_33`), with Table 33 bypassing tree lookups altogether in a single 4-bit read.
- **Silent-subband IMDCT bypass (`Hybridv2`)**: Most decoders blindly run the IMDCT across all 32 subbands on every granule, even when the upper frequency bands are completely empty. `Hybridv2` tracks the active non-zero subband cutoff and skips all-zero blocks before touching the transform, zero-filling the next overlap buffer instead. Output stays bit-identical to running all 32 bands while cutting out a huge chunk of wasted multiply-accumulates on typical music.
- **Intrinsic-free SIMD synthesis (`synthesisfilterSIMD`)**: Built on Byeong Gi Lee's fast DCT-II factorization, `synthesisfilterSIMD` uses `alignas(16)` tables, transposed DCT matrices, balanced pairwise tree reductions, and unit-stride polyphase taps. Modern Clang and GCC auto-vectorize both the IDCT and the 512-tap windowing stage directly into **NEON**, **SSE**, or **AVX2/FMA** instructions without a single platform-specific `#ifdef`, and you can toggle back to clean scalar code anytime with `SIMD=0`.
- **Modulo-free 2D circular synthesis FIFO (`synthesisfilterv2`)**: Replaces ring-buffer modulo index arithmetic with a 16-slot 2D circular buffer and a deinterleaved polyphase window table for fast scalar `float` execution.
- **Zero-allocation POD pipeline & precomputed tables**: Fixed-size `Frame` buffers, compile-time lookup tables in `.rodata` (including the 512-byte CRC-16 table), and branch-light MS stereo math mean zero `malloc`/`new` calls during playback and predictable memory usage for DMA-driven or bare-metal environments.

---

## A Completely Decoupled Architecture

Most MP3 decoders mash file I/O, bit-reservoir ring buffers, Huffman decoding, and PCM synthesis into one monolithic state machine. AudioEnlightenment splits the pipeline into **three strictly independent stages**:

```text
[ Any Byte Source ] --> MpegAudioFrameExtractor --> Frame (POD) --> layer3decoder --> synthesisfilter* --> PCM
```

1. **`MpegAudioFrameExtractor` (Sync, Framing & Reservoir)**
   Scans raw bytes, locks onto valid MPEG headers, verifies Layer III CRC-16 checksums, parses `Xing`/`Info` VBR metadata, and resolves the bit reservoir, emitting completely self-contained `Frame` packets.
   - **Feed it from anywhere:** Standard files, a raw memory buffer, a zero-copy **memory-mapped file** (see `mp3play`), incoming network/UDP packets, or a **double-buffered block of DMA memory** on an embedded target.
   - **Use it standalone:** Because extraction is decoupled from audio decoding, `MpegAudioFrameExtractor` doubles as a fast, zero-allocation **MP3 stream validator**, frame counter, or packetizer.
2. **`layer3decoder` (Bitstream & Spectral Reconstruction)**
   Consumes a `Frame` packet with zero knowledge of where the bytes came from, performing Huffman decoding, requantization, stereo processing, alias reduction, and hybrid IMDCT (skipping silent upper subbands to cut out wasted math).
3. **`synthesisfilter*` (32-Subband Polyphase Synthesis)**
   Converts subband samples into interleaved `[-1.0f, 1.0f]` PCM using one of three interchangeable backends built on Byeong Gi Lee's fast DCT-II factorization:
   - **`synthesisfilter`**: 64-bit `double` precision end-to-end reference implementation.
   - **`synthesisfilterv2`**: 32-bit `float` implementation with a 2D circular buffer (zero modulo index math).
   - **`synthesisfilterSIMD`**: 32-bit `float` backend structured for automatic NEON, SSE, or AVX2 vectorization.

---

## ISO/IEC 11172-4 Compliance

Under the **ISO/IEC 11172-4** MPEG-1 Audio standard, a decoder achieves *full accuracy compliance* when its output against the 64-bit floating-point reference stays within an RMS error below $8.8 \times 10^{-6}$ ($\approx 0.29\text{ LSB}$) and a peak sample difference of **$\le 1\text{ LSB}$** at 16-bit PCM.

AudioEnlightenment's `synthesisfilterv2` and `synthesisfilterSIMD` backends hit within **±1 LSB** of the 64-bit `double` reference across real-world streams, clearing the full-compliance bar with room to spare.

---

## Building

Requires a C++11 compiler (`clang++` or `g++`) and `make`.

```bash
make all          # Build libaudioenlightenment.a and all CLI tools
make lib          # Build only build/libaudioenlightenment.a
make mp3decode    # Build WAV decoder CLI (build/mp3decode)
make mp3play      # Build live audio player CLI (build/mp3play)
make check        # Run syntax and -Wall -Wextra -Wpedantic checks
```

### Build Options
```bash
make all SIMD=0       # Disable auto-vectorization (scalar fallback)
make all OPT=-O3      # Build with -O3 optimization
make vec-report       # Print compiler vectorization diagnostics
```

---

## Included Tools

- **`mp3decode`**: Decodes an MP3 file to a standard PCM `.wav` file:
  ```bash
  ./build/mp3decode input.mp3 output.wav
  ```
- **`mp3play`**: Zero-copy **memory-mapped (`mmap`)** MP3 player using `miniaudio` for real-time audio playback directly from mapped pages:
  ```bash
  ./build/mp3play input.mp3
  ```

---

## License

BSD 3-Clause License. See [LICENSE](LICENSE) for details.