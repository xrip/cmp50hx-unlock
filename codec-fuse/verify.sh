#!/usr/bin/env bash
# Read-only verification of the production CMP 50HX NVDEC/NVENC activation.
set -Eeuo pipefail

ESP="${ESP:-/boot/efi}"
FUNCTIONAL=0

usage() {
    cat <<'USAGE'
usage: sudo ./verify.sh [options]

Read-only checks on a booted host:
  * NVUU tx.ini chain_target points at the codec second-stage EFI;
  * codec EFI exists and the latest boot log has RESULT PASS for every CMP 50HX;
  * per-GPU fuse-shadow/STATUS registers and NVDEC0 window are live;
  * with --functional, runs H.264/HEVC NVENC encode and NVDEC decode on each GPU.

Options:
  --esp DIR       ESP mount point (default: $ESP or /boot/efi)
  --functional    also run FFmpeg NVENC/NVDEC smoke tests on every GPU
  -h, --help      show this help
USAGE
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --esp) ESP="${2:?missing value for --esp}"; shift 2 ;;
        --functional) FUNCTIONAL=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "verify-codec: unknown option: $1" >&2; exit 2 ;;
    esac
done

[[ $EUID -eq 0 ]] || { echo "verify-codec: run as root to read resource0" >&2; exit 1; }
[[ -d "$ESP" ]] || { echo "verify-codec: missing ESP $ESP" >&2; exit 1; }
export ESP
export FUNCTIONAL

python3 - <<'PY'
import glob
import hashlib
import mmap
import os
import re
import struct
import sys
from pathlib import Path

esp = Path(os.environ["ESP"])
tx = esp / "tx.ini"
codec = esp / "EFI/50HX/50HXUNLK-CODEC.EFI"
log = esp / "50hx_codec_log.txt"
target = r"\EFI\50HX\50HXUNLK-CODEC.EFI"
errors = []

if not tx.is_file():
    print(f"FAIL: missing {tx}")
    sys.exit(1)
tx_data = tx.read_bytes()
m = re.search(rb"(?m)^chain_target = ([^\r\n]*)", tx_data)
if not m or m.group(1).decode(errors="replace") != target:
    errors.append(f"tx.ini chain_target is not {target!r}")
if not codec.is_file() or codec.stat().st_size == 0:
    errors.append(f"missing codec EFI {codec}")
if not log.is_file():
    errors.append(f"missing codec log {log}")

cards = []
for dev in sorted(glob.glob("/sys/bus/pci/devices/*")):
    try:
        vendor = Path(dev, "vendor").read_text().strip()
        device = Path(dev, "device").read_text().strip()
    except OSError:
        continue
    if vendor == "0x10de" and device == "0x1e09":
        cards.append(os.path.basename(dev))
if not cards:
    errors.append("no CMP 50HX (10de:1e09) devices found")

passes = processed = 0
if log.is_file():
    txt = log.read_text(errors="replace")
    passes = len(re.findall(r"RESULT PASS:", txt))
    if re.search(r"RESULT (?:FAIL|SKIP):", txt):
        errors.append("codec log contains RESULT FAIL/SKIP")
    m2 = re.findall(r"^cards processed: (\d+)$", txt, re.M)
    processed = int(m2[-1]) if m2 else 0
    if passes != len(cards):
        errors.append(f"codec log has {passes} RESULT PASS lines for {len(cards)} cards")
    if processed != len(cards):
        errors.append(f"codec log processed {processed} cards, expected {len(cards)}")

if codec.is_file():
    print(f"codec EFI sha256: {hashlib.sha256(codec.read_bytes()).hexdigest()}")
print(f"chain_target: {m.group(1).decode(errors='replace') if m else '(missing)'}")
print(f"codec log: {passes} PASS, {processed} processed, cards={len(cards)}")

for bdf in cards:
    path = f"/sys/bus/pci/devices/{bdf}/resource0"
    fd = None
    try:
        fd = os.open(path, os.O_RDONLY)
        map_len = os.fstat(fd).st_size
        if map_len < 0x830020:
            raise OSError(f"resource0 is only {map_len} bytes; need at least 0x830020")
        with mmap.mmap(fd, map_len, access=mmap.ACCESS_READ) as mm:
            def rd(off):
                return struct.unpack_from("<I", mm, off)[0]
            vals = {
                "EN_SW_OVERRIDE": rd(0x21040),
                "FUSE_WDATA": rd(0x2100C),
                "FLOORSWEEP_PLM": rd(0x210DC),
                "PMGR_E5C4": rd(0xE5C4),
                "PMGR_E2B0": rd(0xE2B0),
                "PMGR_E2B4": rd(0xE2B4),
                "OPT_NVDEC_DISABLE": rd(0x21378),
                "OPT_NVENC_DISABLE": rd(0x21414),
                "STATUS_OPT_NVDEC": rd(0x21C24),
                "STATUS_OPT_NVENC": rd(0x21D68),
            }
            win = [rd(0x830000 + off) for off in (0, 4, 8, 12)]
    except OSError as exc:
        errors.append(f"{bdf}: resource0 read failed: {exc}")
        continue
    finally:
        if fd is not None:
            os.close(fd)

    gates_ok = (vals["EN_SW_OVERRIDE"] == 1 and vals["FUSE_WDATA"] == 0 and
                all(vals[k] == 0xFFFFFFFF for k in
                    ("FLOORSWEEP_PLM", "PMGR_E5C4", "PMGR_E2B0", "PMGR_E2B4")))
    codec_ok = (vals["OPT_NVDEC_DISABLE"] == 6 and vals["OPT_NVENC_DISABLE"] == 0 and
                vals["STATUS_OPT_NVDEC"] == 6 and vals["STATUS_OPT_NVENC"] == 2)
    win_ok = win[0] != 0xBADF1301 and win[0] != 0xFFFFFFFF and win[3] != 0xBADF1301
    ok = gates_ok and codec_ok and win_ok
    print(
        f"{'PASS' if ok else 'FAIL'} {bdf}: gates={gates_ok} "
        f"NVDEC={vals['OPT_NVDEC_DISABLE']:#x}/{vals['STATUS_OPT_NVDEC']:#x} "
        f"NVENC={vals['OPT_NVENC_DISABLE']:#x}/{vals['STATUS_OPT_NVENC']:#x} "
        f"NVDEC0={[f'{w:08x}' for w in win]}"
    )
    if not ok:
        errors.append(f"{bdf}: register/window check failed")

if errors:
    for e in errors:
        print(f"FAIL: {e}")
    sys.exit(1)
print("FUSE/LOG CHECK PASS")
PY

if (( FUNCTIONAL == 1 )); then
    command -v ffmpeg >/dev/null || { echo "verify-codec: ffmpeg not found" >&2; exit 1; }
    command -v nvidia-smi >/dev/null || { echo "verify-codec: nvidia-smi not found" >&2; exit 1; }
    tmp="$(mktemp -d)"
    trap 'rm -rf "$tmp"' EXIT
    ffmpeg -nostdin -y -hide_banner -loglevel error -f lavfi \
        -i testsrc2=size=1280x720:rate=60 -t 1 -pix_fmt yuv420p \
        -c:v libx264 -preset ultrafast -f h264 "$tmp/ref.h264" < /dev/null
    ffmpeg -nostdin -y -hide_banner -loglevel error -f lavfi \
        -i testsrc2=size=1280x720:rate=60 -t 1 -pix_fmt yuv420p \
        -c:v libx265 -preset ultrafast -x265-params log-level=error \
        -f hevc "$tmp/ref.hevc" < /dev/null
    gpu_rows_out="$(nvidia-smi --query-gpu=index,uuid --format=csv,noheader)" || {
        echo "verify-codec: nvidia-smi query failed" >&2; exit 1; }
    [[ -n "$gpu_rows_out" ]] || { echo "verify-codec: nvidia-smi returned no GPUs" >&2; exit 1; }
    mapfile -t gpu_rows <<< "$gpu_rows_out"
    shopt -s nullglob
    cards=()
    for dev in /sys/bus/pci/devices/*; do
        [[ -r "$dev/vendor" && -r "$dev/device" ]] || continue
        if [[ "$(<"$dev/vendor")" == "0x10de" && "$(<"$dev/device")" == "0x1e09" ]]; then
            cards+=("$dev")
        fi
    done
    if (( ${#gpu_rows[@]} != ${#cards[@]} )); then
        echo "verify-codec: nvidia-smi lists ${#gpu_rows[@]} GPUs, sysfs has ${#cards[@]} CMP 50HX" >&2
        exit 1
    fi
    failed=0
    for row in "${gpu_rows[@]}"; do
        idx="$(awk -F, '{gsub(/^ +| +$/,"",$1); print $1}' <<< "$row")"
        uuid="$(awk -F, '{gsub(/^ +| +$/,"",$2); print $2}' <<< "$row")"
        ok=1
        CUDA_VISIBLE_DEVICES="$uuid" timeout 30 ffmpeg -nostdin -hide_banner -loglevel error \
            -f lavfi -i testsrc2=size=1280x720:rate=60 -t 1 -pix_fmt yuv420p \
            -c:v h264_nvenc -gpu 0 -f null - < /dev/null || ok=0
        CUDA_VISIBLE_DEVICES="$uuid" timeout 30 ffmpeg -nostdin -hide_banner -loglevel error \
            -f lavfi -i testsrc2=size=1280x720:rate=60 -t 1 -pix_fmt yuv420p \
            -c:v hevc_nvenc -gpu 0 -f null - < /dev/null || ok=0
        CUDA_VISIBLE_DEVICES="$uuid" timeout 30 ffmpeg -nostdin -hide_banner -loglevel error \
            -c:v h264_cuvid -gpu 0 -i "$tmp/ref.h264" -f null - < /dev/null || ok=0
        CUDA_VISIBLE_DEVICES="$uuid" timeout 30 ffmpeg -nostdin -hide_banner -loglevel error \
            -c:v hevc_cuvid -gpu 0 -i "$tmp/ref.hevc" -f null - < /dev/null || ok=0
        if (( ok == 1 )); then
            echo "PASS GPU $idx ($uuid): h264_nvenc hevc_nvenc h264_cuvid hevc_cuvid"
        else
            echo "FAIL GPU $idx ($uuid): one or more codec smoke tests failed"
            failed=1
        fi
    done
    (( failed == 0 )) || exit 1
    echo "FUNCTIONAL CODEC CHECK PASS"
fi

echo "VERIFY PASS"
