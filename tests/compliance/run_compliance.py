#!/usr/bin/env python3
import math
import os
import subprocess
import sys
import tempfile
import array

ISO_FULL_RMS = (2.0 ** -15) / math.sqrt(12.0)   # ~8.810e-6
ISO_FULL_MAX = 2.0 ** -14                       # ~6.104e-5
ISO_LIMITED_RMS = (2.0 ** -11) / math.sqrt(12.0) # ~1.410e-4

SKIP_VECTORS = {
    "l2-nonstandard-free_format.bit",
    "l3-he_free.bit",
    "l2-nonstandard-fl1_fl2_ff.bit",
    "l3-nonstandard-he_44_48khz.bit",
}

FORCE_STEREO_VECTORS = {
    "l3-he_mode.bit",
}

def read_wav_f32(path):
    with open(path, "rb") as f:
        data = f.read()
    # Find 'data' chunk in WAV written by mp3decode -f float32
    idx = data.find(b"data")
    if idx < 0:
        return []
    size = int.from_bytes(data[idx + 4:idx + 8], "little")
    pcm = array.array("f")
    pcm.frombytes(data[idx + 8:idx + 8 + size])
    return pcm

def read_ref_s16(path):
    with open(path, "rb") as f:
        raw = f.read()
    s16 = array.array("h")
    s16.frombytes(raw)
    return [x / 32768.0 for x in s16]

def score(dec, ref):
    n = min(len(dec), len(ref))
    if n == 0:
        return 0.0, 0.0, 0
    sum_sq = 0.0
    max_err = 0.0
    for i in range(n):
        d = abs(dec[i] - ref[i])
        if d > max_err:
            max_err = d
        sum_sq += d * d
    rms = math.sqrt(sum_sq / n)
    return rms, max_err, n

def main():
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} <path/to/minimp3/vectors> [synth: ref|v2|simd]")
        return 1

    vec_dir = sys.argv[1]
    synth = sys.argv[2] if len(sys.argv) > 2 else "simd"
    mp3decode = "./build/mp3decode"

    bits = sorted(f for f in os.listdir(vec_dir) if f.endswith(".bit"))
    print(f"{'Vector':<38} {'Samples':>9} {'RMS Err':>11} {'Max Err':>11}  Status")
    print("-" * 82)

    with tempfile.TemporaryDirectory() as tmp:
        for name in bits:
            if name in SKIP_VECTORS:
                print(f"{name:<38} {'-':>9} {'-':>11} {'-':>11}  SKIP")
                continue

            bit_path = os.path.join(vec_dir, name)
            pcm_path = os.path.join(vec_dir, name[:-4] + ".pcm")
            if not os.path.exists(pcm_path) or os.path.getsize(pcm_path) == 0:
                continue

            wav_path = os.path.join(tmp, "out.wav")
            cmd = [mp3decode, "-f", "float32", "-s", synth]
            if name in FORCE_STEREO_VECTORS:
                cmd.append("-S")
            cmd.extend([bit_path, wav_path])

            res = subprocess.run(
                cmd,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            if res.returncode != 0 or not os.path.exists(wav_path):
                print(f"{name:<38} {'ERR':>9} {'-':>11} {'-':>11}  FAIL (decode)")
                continue

            dec = read_wav_f32(wav_path)
            ref = read_ref_s16(pcm_path)
            rms, max_err, n = score(dec, ref)

            if rms < ISO_FULL_RMS and max_err <= ISO_FULL_MAX:
                status = "FULL"
            elif rms < ISO_LIMITED_RMS:
                status = "LIMITED"
            else:
                status = "FAIL"

            print(f"{name:<38} {n:>9} {rms:>11.3e} {max_err:>11.3e}  {status}")

if __name__ == "__main__":
    raise SystemExit(main())
