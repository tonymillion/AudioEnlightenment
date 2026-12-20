#!/usr/bin/env python3
import array
import math
import os
import subprocess
import sys
import tempfile

ISO_FULL_RMS = (2.0 ** -15) / math.sqrt(12.0)    # ~8.810e-6
ISO_FULL_MAX = 2.0 ** -14                        # ~6.104e-5
ISO_LIMITED_RMS = (2.0 ** -11) / math.sqrt(12.0) # ~1.410e-4

ISO_VECTORS = {
    # ISO Layer 2 / MPEG-2 / multichannel / error-flag streams
    "ILL2_center2.bit",
    "ILL2_dual.bit",
    "ILL2_dynx22.bit",
    "ILL2_dynx31.bit",
    "ILL2_dynx32.bit",
    "ILL2_ext_switching.bit",
    "ILL2_layer1.bit",
    "ILL2_layer3.bit",
    "ILL2_mono.bit",
    "ILL2_multilingual.bit",
    "ILL2_overalloc1.bit",
    "ILL2_prediction.bit",
    "ILL2_samples.bit",
    "ILL2_scf63.bit",
    "ILL2_tca21.bit",
    "ILL2_tca30.bit",
    "ILL2_tca30_PC.bit",
    "ILL2_tca31_PC.bit",
    "ILL2_tca31_mtx0.bit",
    "ILL2_tca31_mtx2.bit",
    "ILL2_tca32_PC.bit",
    "ILL2_wrongcrc.bit",
    "ILL4_ext_id1.bit",
    "ILL4_sync.bit",
    "ILL4_wrong_length1.bit",
    "ILL4_wrong_length2.bit",
    "ILL4_wrongcrc.bit",
    # MPEG-2 Layer 3
    "M2L3_bitrate_16_all.bit",
    "M2L3_bitrate_22_all.bit",
    "M2L3_bitrate_24_all.bit",
    "M2L3_compl24.bit",
    "M2L3_noise.bit",
    # MPEG-1 Layer 1
    "l1-fl1.bit",
    "l1-fl2.bit",
    "l1-fl3.bit",
    "l1-fl4.bit",
    "l1-fl5.bit",
    "l1-fl6.bit",
    "l1-fl7.bit",
    "l1-fl8.bit",
    # MPEG-1 Layer 2
    "l2-fl10.bit",
    "l2-fl11.bit",
    "l2-fl12.bit",
    "l2-fl13.bit",
    "l2-fl14.bit",
    "l2-fl15.bit",
    "l2-fl16.bit",
    "l2-test32.bit",
    # MPEG-1 Layer 3
    "l3-compl.bit",
    "l3-he_32khz.bit",
    "l3-he_44khz.bit",
    "l3-he_48khz.bit",
    "l3-he_mode.bit",
    "l3-hecommon.bit",
    "l3-si.bit",
    "l3-si_block.bit",
    "l3-si_huff.bit",
    "l3-sin1k0db.bit",
    "l3-test45.bit",
    "l3-test46.bit",
}

KNOWN_VECTORS = {
    "l2-nonstandard-test32-size.bit",
    "l3-nonstandard-apetag.bit",
    "l3-nonstandard-compl-sideinfo-bigvalues.bit",
    "l3-nonstandard-compl-sideinfo-blocktype.bit",
    "l3-nonstandard-compl-sideinfo-size.bit",
    "l3-nonstandard-id3v1-apetag.bit",
    "l3-nonstandard-id3v1.bit",
    "l3-nonstandard-id3v2.bit",
    "l3-nonstandard-sin1k0db_lame_vbrtag.bit",
    "l3-nonstandard-vbrtag-oob-read.bit",
}

SKIP_VECTORS = {
    "l2-nonstandard-fl1_fl2_ff.bit":   "Mixed Layer I/II + free format not supported",
    "l2-nonstandard-free_format.bit":  "Free format not supported",
    "l3-he_free.bit":                  "Free format not supported",
    "l3-nonstandard-he_44_48khz.bit":  "Mid-stream sample rate change (44.1->48 kHz)",
}

RAW_VECTORS = {
    "l3-he_mode.bit",
}

TYPE_ORDER = {
    "[ISO]": 0,
    "[KNOWN]": 1,
    "[UNKNOWN]": 2,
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

def classify_vector(name):
    if name in ISO_VECTORS:
        return "[ISO]"
    if name in KNOWN_VECTORS or name in SKIP_VECTORS:
        return "[KNOWN]"
    return "[UNKNOWN]"

def main():
    args = sys.argv[1:]
    iso_only = False
    if "--iso-only" in args:
        iso_only = True
        args = [a for a in args if a != "--iso-only"]

    if len(args) < 1:
        print(f"Usage: {sys.argv[0]} [--iso-only] <path/to/minimp3/vectors> [synth: ref|v2|simd] [fmt: float32|pcm16]")
        return 1

    vec_dir = args[0]
    synth = args[1] if len(args) > 1 else "simd"
    fmt = args[2] if len(args) > 2 else "float32"
    if fmt not in ("float32", "pcm16"):
        print(f"Invalid format '{fmt}'. Expected 'float32' or 'pcm16'.")
        return 1

    mp3decode = "./build/mp3decode"

    bits = [f for f in os.listdir(vec_dir) if f.endswith(".bit")]
    entries = []
    for name in bits:
        vtype = classify_vector(name)
        if iso_only and vtype != "[ISO]":
            continue
        entries.append((TYPE_ORDER[vtype], name, vtype))
    entries.sort()

    print(f"{'Vector':<44} {'Type':<9} {'Samples':>9} {'RMS Err':>11} {'Max Err':>11}  Status")
    print("-" * 106)

    iso_full = iso_limited = iso_fail = 0
    known_full = known_len_match = known_diverged = known_skip = known_crash = 0
    unk_full = unk_limited = unk_fail = 0

    with tempfile.TemporaryDirectory() as tmp:
        for _, name, vtype in entries:
            if name in SKIP_VECTORS:
                reason = SKIP_VECTORS[name]
                print(f"{name:<44} {vtype:<9} {'-':>9} {'-':>11} {'-':>11}  SKIP ({reason})")
                known_skip += 1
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
                print(f"{name:<44} {vtype:<9} {'ERR':>9} {'-':>11} {'-':>11}  FAIL (crash/exit {res.returncode})")
                if vtype == "[ISO]":
                    iso_fail += 1
                elif vtype == "[KNOWN]":
                    known_crash += 1
                else:
                    unk_fail += 1
                continue

            dec = read_raw_samples(out_path, fmt) if use_raw else read_wav_samples(out_path, fmt)
            ref = read_ref_s16(pcm_path)
            rms, max_err, n = score(dec, ref)

            if vtype == "[ISO]":
                if rms < ISO_FULL_RMS and max_err <= ISO_FULL_MAX:
                    status = "FULL"
                    iso_full += 1
                elif rms < ISO_LIMITED_RMS:
                    status = "LIMITED"
                    iso_limited += 1
                else:
                    status = "FAIL"
                    iso_fail += 1
            elif vtype == "[KNOWN]":
                if rms < ISO_FULL_RMS and max_err <= ISO_FULL_MAX:
                    status = "FULL"
                    known_full += 1
                elif len(dec) == len(ref):
                    status = "OK (len match)"
                    known_len_match += 1
                else:
                    status = f"OK (len {len(dec)}!={len(ref)})"
                    known_diverged += 1
            else:
                if rms < ISO_FULL_RMS and max_err <= ISO_FULL_MAX:
                    status = "FULL"
                    unk_full += 1
                elif rms < ISO_LIMITED_RMS:
                    status = "LIMITED"
                    unk_limited += 1
                else:
                    status = "FAIL"
                    unk_fail += 1

            print(f"{name:<44} {vtype:<9} {n:>9} {rms:>11.3e} {max_err:>11.3e}  {status}")

    print("-" * 106)
    iso_total = iso_full + iso_limited + iso_fail
    iso_passed = iso_full + iso_limited
    iso_note = ""
    if iso_total > 0 and iso_fail == 0:
        iso_note = " -> 100% ISO COMPLIANT"
    print(f"[ISO]     {iso_passed}/{iso_total} passed ({iso_full} FULL, {iso_limited} LIMITED, {iso_fail} FAIL){iso_note}")

    if not iso_only:
        known_tested = known_full + known_len_match + known_diverged + known_crash
        known_ok = known_full + known_len_match + known_diverged
        print(f"[KNOWN]   {known_ok}/{known_tested} handled cleanly ({known_full} FULL, {known_len_match} len match, {known_diverged} diverged, {known_skip} SKIP, {known_crash} crash)")

        unk_total = unk_full + unk_limited + unk_fail
        if unk_total > 0:
            print(f"[UNKNOWN] {unk_total} found ({unk_full} FULL, {unk_limited} LIMITED, {unk_fail} FAIL)")
        else:
            print("[UNKNOWN] 0 found")

    if iso_fail > 0 or known_crash > 0:
        return 1
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
