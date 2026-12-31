#!/usr/bin/env bash
# Microbenchmark: Vulkan ray-query throughput on every CMP 50HX (run as root).
# Three independent invocations per GPU are enough; if max/min medians exceed
# 1.10, two extra invocations are added automatically (up to five total).
set -Eeuo pipefail
cd "$(dirname "$0")"

OUT_DIR="/tmp/cmp50hx-rt-bench"
ONLY_BDF=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        --out) OUT_DIR="${2:?missing --out value}"; shift 2 ;;
        --gpu) ONLY_BDF="${2:?missing --gpu value}"; shift 2 ;;
        -h|--help)
            echo "usage: sudo $0 [--out DIR] [--gpu 0000:03:00.0]" >&2
            exit 0 ;;
        *) echo "bench-rt: unknown option: $1" >&2; exit 2 ;;
    esac
done

[[ ${EUID} -eq 0 ]] || { echo "bench-rt: run as root (resource0/OPT_SM_TTU_EN guard)" >&2; exit 1; }
command -v nvidia-smi >/dev/null || { echo "bench-rt: nvidia-smi not found" >&2; exit 1; }
if [[ ! -x build/vk_rt_bench || ! -f build/rayquery.spv ]]; then
    ./build.sh >/dev/null
fi
mkdir -p "$OUT_DIR"
rm -f "$OUT_DIR"/*-inv*.log "$OUT_DIR/summary.json" 2>/dev/null || true

declare -a selected=()
mapfile -t gpu_rows < <(nvidia-smi --query-gpu=uuid,pci.bus_id --format=csv,noheader)
for row in "${gpu_rows[@]}"; do
    uuid="$(awk -F, '{gsub(/^ +| +$/,"",$1); print $1}' <<< "$row")"
    bus="$(awk -F, '{gsub(/^ +| +$/,"",$2); print $2}' <<< "$row")"
    bdf="0000:${bus#*:}"
    dev="/sys/bus/pci/devices/$bdf"
    [[ -r "$dev/vendor" && -r "$dev/device" ]] || continue
    [[ "$(<"$dev/vendor")" == "0x10de" && "$(<"$dev/device")" == "0x1e09" ]] || continue
    if [[ -n "$ONLY_BDF" && "$ONLY_BDF" != "$bdf" ]]; then
        continue
    fi
    selected+=("$bdf=$uuid")
done
(( ${#selected[@]} > 0 )) || { echo "bench-rt: no matching CMP 50HX cards" >&2; exit 1; }

run_invocation() {
    local bdf="$1" uuid="$2" inv="$3" tag="$4"
    local log="$OUT_DIR/${tag}-inv${inv}.log"
    timeout 90s ./build/vk_rt_bench --mode bench --shader build/rayquery.spv \
        --iterations 500 --rounds 5 --groups 4096 --warmup 3 \
        --expect-pci "$bdf" --expect-uuid "$uuid" >"$log"
}

for entry in "${selected[@]}"; do
    bdf="${entry%%=*}"; uuid="${entry#*=}"; tag="${bdf//:/_}"
    for inv in 1 2 3; do run_invocation "$bdf" "$uuid" "$inv" "$tag"; done
done

set +e
./summarize_bench.py "$OUT_DIR" "${selected[@]}" >/dev/null
sum_rc=$?
set -e
if (( sum_rc == 10 )); then
    for entry in "${selected[@]}"; do
        bdf="${entry%%=*}"; uuid="${entry#*=}"; tag="${bdf//:/_}"
        for inv in 4 5; do run_invocation "$bdf" "$uuid" "$inv" "$tag"; done
    done
    ./summarize_bench.py "$OUT_DIR" "${selected[@]}"
else
    cat "$OUT_DIR/summary.json"
fi
