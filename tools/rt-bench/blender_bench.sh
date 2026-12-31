#!/usr/bin/env bash
# Run the official Blender Open Data Benchmark (Blender 4.2.0, OPTIX) on each
# CMP 50HX separately. The results are local only; --submit is never passed.
#
# Prerequisites (run as root, so the launcher cache lives under /root):
#   benchmark-launcher-cli blender download 4.2.0
#   benchmark-launcher-cli scenes --blender-version 4.2.0 download \
#       monster junkshop classroom
# The launcher itself is not downloaded by this script.
set -Eeuo pipefail
cd "$(dirname "$0")"

LAUNCHER="${BLENDER_BENCH_LAUNCHER:-/root/rt-bench-tools/benchmark-launcher-cli}"
VERSION="4.2.0"
OUT_DIR="/tmp/cmp50hx-blender-bench"
SCENES=(monster junkshop classroom)

while [[ $# -gt 0 ]]; do
    case "$1" in
        --launcher) LAUNCHER="${2:?missing --launcher value}"; shift 2 ;;
        --version) VERSION="${2:?missing --version value}"; shift 2 ;;
        --out) OUT_DIR="${2:?missing --out value}"; shift 2 ;;
        -h|--help)
            echo "usage: sudo $0 [--launcher PATH] [--version 4.2.0] [--out DIR]" >&2
            exit 0 ;;
        *) echo "blender-rt-bench: unknown option: $1" >&2; exit 2 ;;
    esac
done

[[ ${EUID} -eq 0 ]] || { echo "blender-rt-bench: run as root (resource0 and /root launcher cache)" >&2; exit 1; }
[[ -x "$LAUNCHER" ]] || { echo "blender-rt-bench: executable launcher not found: $LAUNCHER" >&2; exit 1; }
command -v nvidia-smi >/dev/null || { echo "blender-rt-bench: nvidia-smi not found" >&2; exit 1; }
mkdir -p "$OUT_DIR"
rm -f "$OUT_DIR"/*-bench.txt "$OUT_DIR"/*-devices.txt "$OUT_DIR"/*-result.json "$OUT_DIR/summary.json" 2>/dev/null || true

mapfile -t gpu_rows < <(nvidia-smi --query-gpu=uuid,pci.bus_id --format=csv,noheader)
declare -a selected=()
for row in "${gpu_rows[@]}"; do
    uuid="$(awk -F, '{gsub(/^ +| +$/,"",$1); print $1}' <<< "$row")"
    bus="$(awk -F, '{gsub(/^ +| +$/,"",$2); print $2}' <<< "$row")"
    bdf="0000:${bus#*:}"
    dev="/sys/bus/pci/devices/$bdf"
    [[ -r "$dev/vendor" && -r "$dev/device" ]] || continue
    [[ "$(<"$dev/vendor")" == "0x10de" && "$(<"$dev/device")" == "0x1e09" ]] || continue
    ttu="$(python3 - "$bdf" <<'PY'
import mmap, struct, sys
bdf = sys.argv[1]
try:
    with open(f"/sys/bus/pci/devices/{bdf}/resource0", "r+b", buffering=0) as f:
        with mmap.mmap(f.fileno(), 0x22000, prot=mmap.PROT_READ) as m:
            print(struct.unpack_from("<I", m, 0x21168)[0])
except Exception:
    print(0)
PY
)"
    if [[ "$ttu" != "1" ]]; then
        echo "blender-rt-bench: $bdf OPT_SM_TTU_EN=$ttu, expected 1; activate RT first" >&2
        exit 1
    fi
    selected+=("$bdf=$uuid")
done
(( ${#selected[@]} > 0 )) || { echo "blender-rt-bench: no CMP 50HX cards found" >&2; exit 1; }

for entry in "${selected[@]}"; do
    bdf="${entry%%=*}"; uuid="${entry#*=}"; tag="${bdf//:/_}"
    echo "=== $bdf $uuid ==="
    CUDA_VISIBLE_DEVICES="$uuid" timeout 120s "$LAUNCHER" devices \
        --blender-version "$VERSION" >"$OUT_DIR/${tag}-devices.txt" 2>&1 || {
        cat "$OUT_DIR/${tag}-devices.txt" >&2; exit 1; }
    cat "$OUT_DIR/${tag}-devices.txt"
    if ! grep -q 'NVIDIA CMP 50HX' "$OUT_DIR/${tag}-devices.txt" ||
       ! grep -q 'OPTIX' "$OUT_DIR/${tag}-devices.txt"; then
        echo "blender-rt-bench: $bdf is not exposed as OPTIX; refusing CUDA fallback" >&2
        exit 1
    fi
    set +e
    CUDA_VISIBLE_DEVICES="$uuid" timeout 900s "$LAUNCHER" benchmark \
        --blender-version "$VERSION" --device-type OPTIX --json \
        "${SCENES[@]}" >"$OUT_DIR/${tag}-bench.txt" 2>&1
    rc=$?
    set -e
    if (( rc != 0 )); then
        echo "blender-rt-bench: benchmark failed on $bdf (rc=$rc); see $OUT_DIR/${tag}-bench.txt" >&2
        tail -30 "$OUT_DIR/${tag}-bench.txt" >&2 || true
        exit 1
    fi
    ./parse_blender.py "$OUT_DIR/${tag}-bench.txt" >"$OUT_DIR/${tag}-result.json"
    python3 - "$OUT_DIR/${tag}-result.json" "$bdf" "$uuid" <<'PY'
import json, sys
x = json.load(open(sys.argv[1]))
scenes = ", ".join(f"{s['scene']}={s['samples_per_minute']:.2f}" for s in x["scenes"])
print(f"{sys.argv[2]} {sys.argv[3]} score={x['score']:.2f} ({scenes})")
PY
done

python3 - "$OUT_DIR" "${selected[@]}" <<'PY'
import datetime, json, pathlib, statistics, sys
out = pathlib.Path(sys.argv[1])
gpus = []
for entry in sys.argv[2:]:
    bdf, uuid = entry.split("=", 1)
    tag = bdf.replace(":", "_")
    result = json.load(open(out / f"{tag}-result.json"))
    gpus.append({"pci": bdf, "uuid": uuid, **result})
reference = {
    "source": "Blender Open Data public query API",
    "url": "https://opendata.blender.org/benchmarks/query/?compute_type=OPTIX&device_name=NVIDIA+GeForce+RTX+2080+Ti&blender_version=4.2.0&group_by=device_name&response_type=datatables",
    "device": "NVIDIA GeForce RTX 2080 Ti",
    "blender_version": "4.2.0",
    "compute_type": "OPTIX",
    "median_score_all_os": 2798.3139249098467,
    "samples_all_os": 111,
    "median_score_linux": 2813.902890963493,
    "samples_linux": 15,
}
scores = [g["score"] for g in gpus]
summary = {
    "benchmark": "Blender Open Data Benchmark (official launcher, local results, not submitted)",
    "blender_version": "4.2.0",
    "compute_type": "OPTIX",
    "scenes": ["monster", "junkshop", "classroom"],
    "generated_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
    "gpus": gpus,
    "cmp_median_score": statistics.median(scores),
    "reference_rtx2080ti": reference,
    "ratios": {
        "per_gpu_vs_all_os_median": [s / reference["median_score_all_os"] for s in scores],
        "median_vs_all_os_median": statistics.median(scores) / reference["median_score_all_os"],
        "median_vs_linux_median": statistics.median(scores) / reference["median_score_linux"],
    },
}
(out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
print(json.dumps(summary, indent=2))
PY
