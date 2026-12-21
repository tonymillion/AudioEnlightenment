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

Over the years I kept poking at the core engine, and recently I dug up the original archive and thought: *"You know what the world desperately needs... another open-source MP3 decoder."* So I cleaned it up for modern C++11, wired up SIMD auto-vectorization, and put **AudioEnlightenment** (**AE**) on GitHub.

**Layers I, II, and III** are all live and passing full ISO compliance.

---

## Highlights

- **Zero dependencies, zero runtime heap allocations**: Pure C++11 built around flat, fixed-size structs (`Frame`, `Header`, `SideInfo`). No `new`, no `malloc`, and no STL containers in the hot path.
- **Clean reference code *and* fast drop-in siblings**: Pairs straightforward classes that closely mirror the ISO specs (`MpegAudioFrameExtractor`, `layer3decoder`, `synthesisfilter`) with heavily optimized replacements (`MpegAudioFrameExtractorV2`, `layer3decoderv2`, `synthesisfilterv2`, `synthesisfilterSIMD`). You can learn how MP3 actually works from one, ship the other, and diff them against each other anytime instead of fighting a labyrinth of macros and legacy bit-twiddling.
- **True separation of concerns**: Stream sync, framing, and bit-reservoir assembly are completely isolated from frame decoding and PCM synthesis. Each stage passes self-contained, fixed-size `Frame` structs with zero knowledge of where the bytes came from (`FILE*`, `mmap`, DMA buffers, network packets, etc.).
- **One library, very different tools**: That decoupling pays off immediately in the included tools. The exact same codebase powers a WAV decoder (`mp3decode`), a live player (`mp3play`), **reverse playback with no extra engine overhead** (`mp3reverse`), a peak scanner (`checkpeaks`), and a Xing/Info/LAME header repair tool (`aexingfix`) that uses the frame extractor without even touching the decoder.
- **Full MPEG-1, MPEG-2, and MPEG-2.5 (Layers I, II, and III)**: Decodes every standard sample rate from **48 kHz down to 8 kHz**, mono and stereo (including Joint Stereo, MS, and Intensity), plus **Xing / Info / LAME** headers.
- **Intrinsic-free SIMD & 60/60 ISO compliance**: Compiler-friendly C++11 auto-vectorizes to **~1,640x real-time** on an Apple M2 with no platform intrinsics, while passing **60/60 FULL** across the official ISO/IEC 11172-4 and 13818-4 test vectors (max error `3.052e-05`, within **±1 LSB** in 16-bit PCM).

## Fast Where It Counts (Desktop to Embedded)

AE was built to run lean without sacrificing floating-point precision, making it just as comfortable running flat-out on a modern desktop CPU as it is tucked into an embedded target like an **STM32** or **ESP32**:

- **Fast-path Huffman decoding above `BigValues`**: Most MP3 decoders blindly copy the ISO `dist10` reference code, calling a single generic quadruple-decoding function with repeated table lookups and branches on every iteration above `BigValues`. Instead, AE checks the table selection once up front and runs a tight, dedicated loop for each of the two possible branches (`HuffmanDecode4_32` or `HuffmanDecode4_33`), with Table 33 bypassing tree lookups altogether in a single 4-bit read.
- **Silent-subband IMDCT bypass (`Hybridv2`)**: Most decoders blindly run the IMDCT across all 32 subbands on every granule, even when the upper frequency bands are completely empty. `Hybridv2` tracks the active non-zero subband cutoff and skips all-zero blocks before touching the transform, zero-filling the next overlap buffer instead. Output stays bit-identical to running all 32 bands while cutting out a huge chunk of wasted multiply-accumulates on typical music.
- **Intrinsic-free SIMD synthesis (`synthesisfilterSIMD`)**: Built on Byeong Gi Lee's fast DCT-II factorization, `synthesisfilterSIMD` uses `alignas(16)` tables, transposed DCT matrices, balanced pairwise tree reductions, and unit-stride polyphase taps. Modern Clang and GCC auto-vectorize both the IDCT and the 512-tap windowing stage directly into **NEON**, **SSE**, or **AVX2/FMA** instructions without a single platform-specific `#ifdef`, and you can toggle back to clean scalar code anytime with `SIMD=0`.
- **Modulo-free 2D circular synthesis FIFO (`synthesisfilterv2`)**: Replaces ring-buffer modulo index arithmetic with a 16-slot 2D circular buffer and a deinterleaved polyphase window table for fast scalar `float` execution.
- **Zero-allocation pipeline & precomputed tables**: Fixed-size `Frame` buffers, compile-time lookup tables in `.rodata` (including the 512-byte CRC-16 table), and branch-light MS stereo math mean zero `malloc`/`new` calls during playback and predictable memory usage for DMA-driven or bare-metal environments.

---

## A Completely Decoupled Architecture

Most MP3 decoders mash file I/O, bit-reservoir ring buffers, Huffman decoding, and PCM synthesis into one monolithic state machine. AE splits the pipeline into **three strictly independent stages**:

```text
[ Any Byte Source ] --> MpegAudioFrameExtractorV2 --> Frame --> layer*decoder --> synthesisfilter* --> PCM
```

1. **`MpegAudioFrameExtractorV2` (Sync, Framing & Reservoir)**
   A modern state-machine-based frame extractor (drop-in sibling to `MpegAudioFrameExtractor`) that scans raw bytes, locks onto valid MPEG headers, verifies CRC-16 checksums, parses `Xing`/`Info` metadata, and resolves the bit reservoir, emitting completely self-contained `Frame` packets. Its explicit state machine leaves clean room for future free-format streams and mid-stream sample rate changes.
   - **Feed it from anywhere:** Standard files, a raw memory buffer, a zero-copy **memory-mapped file** (see `mp3play`), incoming network/UDP packets, or a **double-buffered block of DMA memory** on an embedded target.
   - **Use it standalone:** Because extraction is decoupled from audio decoding, it doubles as a fast, zero-allocation **MP3 stream validator**, frame counter, or packetizer (see `aexingfix`).
2. **`layer*decoder` (Bitstream & Spectral Reconstruction)**
   Consumes a `Frame` packet with zero knowledge of where the bytes came from. Layer III ships with both the readable baseline (`layer3decoder`) and the fast drop-in sibling (`layer3decoderv2`: packed 32-bit Huffman LUTs, a `BitCache64` reservoir, a `kSmallPow43[32]` fast path in `DequantizeSample`, and in-place `IMDCTv2` with silent-subband bypass).
3. **`synthesisfilter*` (32-Subband Polyphase Synthesis)**
   Converts subband samples into interleaved `[-1.0f, 1.0f]` PCM using one of three interchangeable backends built on Byeong Gi Lee's fast DCT-II factorization:
   - **`synthesisfilter`**: 64-bit `double` precision end-to-end reference implementation.
   - **`synthesisfilterv2`**: 32-bit `float` implementation with a 2D circular buffer (zero modulo index math).
   - **`synthesisfilterSIMD`**: 32-bit `float` backend structured for automatic NEON, SSE, or AVX2 vectorization.

---

## ISO Compliance

Tested against the official **ISO/IEC 11172-4** (MPEG-1) and **ISO/IEC 13818-4** (MPEG-2) Layer I, II, and III conformance vectors via `tests/compliance/run_compliance.py` (`ref` backend, `pcm16`):

- **Result:** `60/60` passed (**`60 FULL`**, `0 LIMITED`, `0 FAIL`)
- **Max error:** `3.052e-05` (±1 LSB in 16-bit PCM)

---

## Performance

All numbers below are reproducible single-threaded benchmarks via `mp3decode` (`layer3decoderv2` + `MpegAudioFrameExtractorV2`) on an **Apple M2 MacBook Air (13-inch, 24 GB RAM)** decoding a **6:49 (409.73 s)** 44.1 kHz stereo 128 kbps MP3 (`15,685` frames, `18,069,120` samples/ch, `36,138,240` total floats) to a `68.93 MB` 16-bit PCM WAV.

| Backend | Decode Time | Decode Speed | Total Time (incl. I/O & WAV) | End-to-End Speed | Peak (Float) |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **`synthesisfilter` (ref, `double`)** | 0.421 s | **974.2x** | 0.611 s | 670.5x | `1.000000` (+0.00 dBFS) |
| **`synthesisfilterv2` (scalar `float`)** | 0.370 s | **1,106.3x** | 0.537 s | 763.5x | `1.052918` (+0.45 dBFS) |
| **`synthesisfilterSIMD` (auto-vec `float`)** | **0.250-0.252 s** | **1,629-1,642x** | **0.364-0.412 s** | **994-1,126x** | `1.052918` (+0.45 dBFS) |

- **~1,640x real-time** steady state across warm runs (6 of 7 consecutive runs hit `0.250-0.252 s` decode time; single cold run was `0.265 s` / `1,546.5x`). In 25 years, decoding a single MP3 has gone from ~4-5% of a CPU to **~0.06% of a single core**.
- `synthesisfilterSIMD` is **~68% faster** than the 64-bit `double` reference and **~48% faster** than scalar `synthesisfilterv2` using compiler auto-vectorization alone (no platform intrinsics).
- Both `float` backends preserve unclipped floating-point headroom (`+0.45 dBFS`, `406` samples over `1.0f` on this track) when outputting 32-bit float WAVs or feeding a floating-point audio device.

---

## Building

Requires a C++11 compiler (`clang++` or `g++`) and `make`.

```bash
make all          # Build libaudioenlightenment.a and all CLI tools
make lib          # Build only build/libaudioenlightenment.a
make tools        # Build all CLI tools
make mp3decode    # Build WAV decoder CLI (build/mp3decode)
make mp3play      # Build live audio player CLI (build/mp3play)
make mp3reverse   # Build reverse-playback CLI (build/mp3reverse)
make checkpeaks   # Build peak/headroom scanner CLI (build/checkpeaks)
make aexingfix    # Build Xing/Info/LAME header auditor & repair CLI (build/aexingfix)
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

- **`mp3decode`**: Decodes an MPEG-1/2/2.5 Layer I, II, or III file to a standard `pcm16` or `float32` `.wav` file, with selectable synthesis filter backends, peak/`>1.0` clip checking, and built-in speed reporting:
  ```bash
  ./build/mp3decode input.mp3 output.wav
  ./build/mp3decode -f float32 -s simd input.mp3 output_f32.wav
  ./build/mp3decode -s ref input.mp3 output_ref.wav
  ```
- **`mp3play`**: Zero-copy **memory-mapped (`mmap`)** MPEG-1/2/2.5 Layer I, II, and III player using `miniaudio` and a lock-free SPSC ring buffer for real-time 32-bit float playback directly from mapped pages. Features a compact live status line (progress bar, frame counter, bitrate, underrun count), a background frame scanner to lock accurate duration/bitrate when a Xing header is missing, silence-on-error handling for corrupt frames, and `-v` / `-r` / `-q` flags:
  ```bash
  ./build/mp3play input.mp3
  ```
- **`mp3reverse`**: Plays MPEG audio backwards using the exact same decoder library with zero extra engine overhead, showing off how clean self-contained frame extraction makes non-linear navigation:
  ```bash
  ./build/mp3reverse input.mp3
  ```
- **`checkpeaks`**: Scans decoded audio to report true floating-point peak levels (linear / dBFS) and samples exceeding `1.0`, making it easy to inspect headroom and spot masters that clip when truncated to 16-bit PCM:
  ```bash
  ./build/checkpeaks input.mp3
  ```
- **`aexingfix`**: Audits and repairs `Xing` / `Info` / `LAME` headers using only the frame extractor (read-only by default). Preserves ID3v2/ID3v1/APEv2 tags verbatim, repairs broken pre-3.90 LAME extended fields, adds missing CBR `Info` headers tagged with `AEFix 1.0`, and patches in place when the frame size fits (or writes atomically via a same-directory temp file, preserving `mtime`):
  ```bash
  ./build/aexingfix input.mp3           # Audit only (read-only)
  ./build/aexingfix -w input.mp3        # Write repairs
  ./build/aexingfix -w -f input.mp3     # Force rewrite
  ```

---

## License

BSD 3-Clause License. See [LICENSE](LICENSE) for details.
