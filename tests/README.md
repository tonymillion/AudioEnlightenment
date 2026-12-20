# Tests

Compliance and robustness testing for AudioEnlightenment against the ISO/IEC 11172-4 (MPEG-1 Audio) and ISO/IEC 13818-4 (MPEG-2 Audio) reference vectors, plus `minimp3`'s collection of nonstandard, tagged, and malformed bitstreams.

## Getting the Test Vectors

This repository does not redistribute the test bitstreams. Download or clone `minimp3` and point the runner at its `vectors/` directory:

```bash
git clone [https://github.com/lieff/minimp3.git](https://github.com/lieff/minimp3.git) ~/Downloads/minimp3-master
```

(Or grab the zip archive from GitHub and extract it so `~/Downloads/minimp3-master/vectors` contains the `.bit` and `.pcm` files.)

## Running the Compliance Suite

Build `mp3decode` and run `tests/compliance/run_compliance.py`:

```bash
make mp3decode
python3 tests/compliance/run_compliance.py ~/Downloads/minimp3-master/vectors ref pcm16
```

Arguments:

```text
python3 tests/compliance/run_compliance.py [--iso-only] <vectors_dir> [synth: ref|v2|simd] [fmt: float32|pcm16]
```

- `synth` selects the synthesis filter backend (defaults to `simd`; `ref` is used for the baseline ISO comparison).
- `fmt` selects the output sample format (`pcm16` or `float32`, defaults to `float32`).
- `--iso-only` runs only the `[ISO]` compliance vectors and skips `[KNOWN]` and `[UNKNOWN]`.

Notes:
- `l3-he_mode.bit` is decoded with `-r` (raw PCM output without a WAV header) because it switches channel modes mid-stream.
- Exit code is `0` when all `[ISO]` vectors pass and no `[KNOWN]` vector crashes or exits non-zero.

## How Vectors Are Classified

The test runner sorts every `.bit` file in the vectors directory into three buckets:

- **`[ISO]` (Strict Compliance)**: Standard ISO/IEC 11172-4 (MPEG-1 Layer I, II, and III) and ISO/IEC 13818-4 (MPEG-2 LSF Layer III and backward-compatible Layer II core) vectors. These are graded strictly against the ISO RMS and max-error thresholds (`FULL`: RMS < `8.810e-6` and max error <= `6.104e-5`; `LIMITED`: RMS < `1.410e-4`; otherwise `FAIL`).
- **`[KNOWN]` (Nonstandard / Robustness / Skip List)**: `minimp3`'s custom tagged, truncated, and intentionally corrupt bitstreams. Because ISO does not mandate one concealment output for broken frames, these pass as long as `mp3decode` handles them cleanly without crashing or hanging. The runner still reports whether the output is `FULL`, matches the reference length (`OK (len match)`), or diverges in sample count (`OK (len dec!=ref)`). Vectors for intentionally unsupported features (free format, mid-stream sample rate switches) sit in `SKIP_VECTORS` with an explicit reason string.
- **`[UNKNOWN]` (Unknown Unknowns)**: To paraphrase Donald Rumsfeld, there are known knowns, known unknowns, and then there are unknown unknown `.bit` files that show up in the folder one day. Any vector not listed in `[ISO]`, `[KNOWN]`, or `SKIP_VECTORS` lands here. The runner decodes it, checks its PCM data and length against the reference, and prints the RMS/max error and status. Failures here are surfaced for investigation since we don't yet know what quirks those vectors test.

## Current Results (2026-12-20, `ref`, `pcm16`)

Summary:
- **`[ISO]`**: `60/60` passed (`60 FULL`, `0 LIMITED`, `0 FAIL`) -> **100% ISO COMPLIANT**
- **`[KNOWN]`**: `10/10` handled cleanly (`5 FULL`, `2 len match`, `3 diverged`, `4 SKIP`, `0 crash`)
- **`[UNKNOWN]`**: `0 found`

Note on scope: ISO/IEC 13818-4 multichannel streams (`ILL2_*`) are verified against the backward-compatible stereo/mono core reference PCM provided by `minimp3`, not discrete 5.1 channel output.

### `[ISO]` Vectors (60/60 FULL)

| Vector | Samples | RMS Err | Max Err | Status |
| :--- | ---: | ---: | ---: | :--- |
| `ILL2_center2.bit` | 2304 | `8.991e-07` | `3.052e-05` | FULL |
| `ILL2_dual.bit` | 2304 | `8.991e-07` | `3.052e-05` | FULL |
| `ILL2_dynx22.bit` | 2304 | `1.101e-06` | `3.052e-05` | FULL |
| `ILL2_dynx31.bit` | 2304 | `1.422e-06` | `3.052e-05` | FULL |
| `ILL2_dynx32.bit` | 2304 | `1.272e-06` | `3.052e-05` | FULL |
| `ILL2_ext_switching.bit` | 20736 | `1.236e-06` | `3.052e-05` | FULL |
| `ILL2_layer1.bit` | 2304 | `8.991e-07` | `3.052e-05` | FULL |
| `ILL2_layer3.bit` | 23040 | `8.530e-07` | `3.052e-05` | FULL |
| `ILL2_mono.bit` | 1152 | `1.272e-06` | `3.052e-05` | FULL |
| `ILL2_multilingual.bit` | 2304 | `6.358e-07` | `3.052e-05` | FULL |
| `ILL2_overalloc1.bit` | 2304 | `1.682e-06` | `3.052e-05` | FULL |
| `ILL2_prediction.bit` | 2304 | `1.272e-06` | `3.052e-05` | FULL |
| `ILL2_samples.bit` | 2304 | `8.991e-07` | `3.052e-05` | FULL |
| `ILL2_scf63.bit` | 2304 | `8.991e-07` | `3.052e-05` | FULL |
| `ILL2_tca21.bit` | 2304 | `1.272e-06` | `3.052e-05` | FULL |
| `ILL2_tca30.bit` | 2304 | `1.272e-06` | `3.052e-05` | FULL |
| `ILL2_tca30_PC.bit` | 2304 | `1.101e-06` | `3.052e-05` | FULL |
| `ILL2_tca31_PC.bit` | 2304 | `8.991e-07` | `3.052e-05` | FULL |
| `ILL2_tca31_mtx0.bit` | 2304 | `1.422e-06` | `3.052e-05` | FULL |
| `ILL2_tca31_mtx2.bit` | 2304 | `1.101e-06` | `3.052e-05` | FULL |
| `ILL2_tca32_PC.bit` | 2304 | `1.101e-06` | `3.052e-05` | FULL |
| `ILL2_wrongcrc.bit` | 2304 | `8.991e-07` | `3.052e-05` | FULL |
| `ILL4_ext_id1.bit` | 2304 | `8.991e-07` | `3.052e-05` | FULL |
| `ILL4_sync.bit` | 2304 | `8.991e-07` | `3.052e-05` | FULL |
| `ILL4_wrong_length1.bit` | 2304 | `1.101e-06` | `3.052e-05` | FULL |
| `ILL4_wrong_length2.bit` | 2304 | `8.991e-07` | `3.052e-05` | FULL |
| `ILL4_wrongcrc.bit` | 2304 | `8.991e-07` | `3.052e-05` | FULL |
| `M2L3_bitrate_16_all.bit` | 274176 | `1.301e-06` | `3.052e-05` | FULL |
| `M2L3_bitrate_22_all.bit` | 274176 | `1.435e-06` | `3.052e-05` | FULL |
| `M2L3_bitrate_24_all.bit` | 274176 | `1.463e-06` | `3.052e-05` | FULL |
| `M2L3_compl24.bit` | 122112 | `1.400e-06` | `3.052e-05` | FULL |
| `M2L3_noise.bit` | 444672 | `1.352e-06` | `3.052e-05` | FULL |
| `l1-fl1.bit` | 37632 | `1.326e-06` | `3.052e-05` | FULL |
| `l1-fl2.bit` | 37632 | `1.353e-06` | `3.052e-05` | FULL |
| `l1-fl3.bit` | 37632 | `1.353e-06` | `3.052e-05` | FULL |
| `l1-fl4.bit` | 18816 | `1.156e-06` | `3.052e-05` | FULL |
| `l1-fl5.bit` | 37632 | `3.518e-07` | `3.052e-05` | FULL |
| `l1-fl6.bit` | 37632 | `1.288e-06` | `3.052e-05` | FULL |
| `l1-fl7.bit` | 48384 | `1.161e-06` | `3.052e-05` | FULL |
| `l1-fl8.bit` | 37632 | `1.433e-06` | `3.052e-05` | FULL |
| `l2-fl10.bit` | 112896 | `8.569e-07` | `3.052e-05` | FULL |
| `l2-fl11.bit` | 112896 | `1.028e-06` | `3.052e-05` | FULL |
| `l2-fl12.bit` | 112896 | `1.127e-06` | `3.052e-05` | FULL |
| `l2-fl13.bit` | 56448 | `1.442e-06` | `3.052e-05` | FULL |
| `l2-fl14.bit` | 36864 | `2.138e-06` | `3.052e-05` | FULL |
| `l2-fl15.bit` | 36864 | `1.404e-06` | `3.052e-05` | FULL |
| `l2-fl16.bit` | 145152 | `1.183e-06` | `3.052e-05` | FULL |
| `l2-test32.bit` | 145152 | `6.153e-07` | `3.052e-05` | FULL |
| `l3-compl.bit` | 248832 | `7.161e-07` | `3.052e-05` | FULL |
| `l3-he_32khz.bit` | 171648 | `1.267e-06` | `3.052e-05` | FULL |
| `l3-he_44khz.bit` | 471168 | `1.270e-06` | `3.052e-05` | FULL |
| `l3-he_48khz.bit` | 171648 | `1.267e-06` | `3.052e-05` | FULL |
| `l3-he_mode.bit` | 262656 | `1.093e-06` | `3.052e-05` | FULL |
| `l3-hecommon.bit` | 59904 | `8.904e-07` | `3.052e-05` | FULL |
| `l3-si.bit` | 134784 | `3.809e-07` | `3.052e-05` | FULL |
| `l3-si_block.bit` | 72576 | `1.602e-07` | `3.052e-05` | FULL |
| `l3-si_huff.bit` | 85248 | `3.233e-06` | `3.052e-05` | FULL |
| `l3-sin1k0db.bit` | 725760 | `2.823e-06` | `3.052e-05` | FULL |
| `l3-test45.bit` | 946944 | `1.355e-06` | `3.052e-05` | FULL |
| `l3-test46.bit` | 288000 | `1.282e-06` | `3.052e-05` | FULL |

### `[KNOWN]` Vectors (10/10 Handled Cleanly, 4 SKIP)

| Vector | Samples | RMS Err | Max Err | Status |
| :--- | ---: | ---: | ---: | :--- |
| `l2-nonstandard-fl1_fl2_ff.bit` | - | - | - | SKIP (Mixed Layer I/II + free format not supported) |
| `l2-nonstandard-free_format.bit` | - | - | - | SKIP (Free format not supported) |
| `l2-nonstandard-test32-size.bit` | 142848 | `3.591e-01` | `1.587e+00` | OK (len 145152!=142848) |
| `l3-he_free.bit` | - | - | - | SKIP (Free format not supported) |
| `l3-nonstandard-apetag.bit` | 0 | `0.000e+00` | `0.000e+00` | FULL |
| `l3-nonstandard-compl-sideinfo-bigvalues.bit` | 244224 | `3.572e-03` | `1.080e-01` | OK (len match) |
| `l3-nonstandard-compl-sideinfo-blocktype.bit` | 244224 | `2.790e-03` | `9.979e-02` | OK (len match) |
| `l3-nonstandard-compl-sideinfo-size.bit` | 244224 | `9.340e-02` | `2.000e-01` | OK (len 247680!=244224) |
| `l3-nonstandard-he_44_48khz.bit` | - | - | - | SKIP (Mid-stream sample rate change (44.1->48 kHz)) |
| `l3-nonstandard-id3v1-apetag.bit` | 0 | `0.000e+00` | `0.000e+00` | FULL |
| `l3-nonstandard-id3v1.bit` | 0 | `0.000e+00` | `0.000e+00` | FULL |
| `l3-nonstandard-id3v2.bit` | 1152 | `1.272e-06` | `3.052e-05` | FULL |
| `l3-nonstandard-sin1k0db_lame_vbrtag.bit` | 725760 | `2.430e-01` | `1.003e+00` | OK (len 728064!=725760) |
| `l3-nonstandard-vbrtag-oob-read.bit` | 0 | `0.000e+00` | `0.000e+00` | FULL |

### `[UNKNOWN]` Vectors (0 Found)

None found in the current vector set. Any newly added `.bit` files will appear here automatically.
