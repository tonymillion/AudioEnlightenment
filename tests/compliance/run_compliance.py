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

RAW_VECTORS = {
    "l3-he_mode.bit",
}

def read_wav_samples(path, fmt):
    with open(path, "rb") as f:
        data = f.read()
    idx = data.find(b"data")
    if idx < 0:
        return []
    size = int.from_bytes(data[idx + 4:idx + 8], "little")
    payload = data[idx + 8:idx + 8 + size]
    if fmt == "pcm16":
        pcm = array.array("h")
        pcm.frombytes(payload)
        return [x / 32768.0 for x in pcm]
    pcm = array.array("f")
    pcm.frombytes(payload)
    return pcm

def read_raw_samples(path, fmt):
    with open(path, "rb") as f:
        payload = f.read()
    if fmt == "pcm16":
        pcm = array.array("h")
        pcm.frombytes(payload)
        return [x / 32768.0 for x in pcm]
    pcm = array.array("f")
    pcm.frombytes(payload)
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
        print(f"Usage: {sys.argv[0]} <path/to/minimp3/vectors> [synth: ref|v2|simd] [fmt: float32|pcm16]")
        return 1

    vec_dir = sys.argv[1]
    synth = sys.argv[2] if len(sys.argv) > 2 else "simd"
    fmt = sys.argv[3] if len(sys.argv) > 3 else "float32"
    if fmt not in ("float32", "pcm16"):
        print(f"Invalid format '{fmt}'. Expected 'float32' or 'pcm16'.")
        return 1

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

            use_raw = name in RAW_VECTORS
            out_path = os.path.join(tmp, "out.raw" if use_raw else "out.wav")
            cmd = [mp3decode, "-f", fmt, "-s", synth]
            if use_raw:
                cmd.append("-r")
            cmd.extend([bit_path, out_path])

            res = subprocess.run(
                cmd,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            if res.returncode != 0 or not os.path.exists(out_path):
                print(f"{name:<38} {'ERR':>9} {'-':>11} {'-':>11}  FAIL (decode)")
                continue

            dec = read_raw_samples(out_path, fmt) if use_raw else read_wav_samples(out_path, fmt)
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
