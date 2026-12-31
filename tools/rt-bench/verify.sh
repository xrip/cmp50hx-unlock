#!/usr/bin/env bash
# Functional RT check for CMP 50HX (control + ray-query + stress on every card).
# Run as root: the probe reads OPT_SM_TTU_EN from resource0 before submitting.
set -Eeuo pipefail
cd "$(dirname "$0")"

[[ ${EUID} -eq 0 ]] || { echo "verify-rt: run as root (resource0/OPT_SM_TTU_EN guard)" >&2; exit 1; }
command -v nvidia-smi >/dev/null || { echo "verify-rt: nvidia-smi not found" >&2; exit 1; }

if [[ ! -x build/vk_rt_bench || ! -f build/control.spv || ! -f build/rayquery.spv ]]; then
    ./build.sh >/dev/null
fi

mapfile -t gpu_rows < <(nvidia-smi --query-gpu=uuid,pci.bus_id --format=csv,noheader) || {
    echo "verify-rt: nvidia-smi query failed" >&2; exit 1; }

found=0
for row in "${gpu_rows[@]}"; do
    uuid="$(awk -F, '{gsub(/^ +| +$/,"",$1); print $1}' <<< "$row")"
    bus="$(awk -F, '{gsub(/^ +| +$/,"",$2); print $2}' <<< "$row")"
    bdf="0000:${bus#*:}"
    dev="/sys/bus/pci/devices/$bdf"
    [[ -r "$dev/vendor" && -r "$dev/device" ]] || continue
    [[ "$(<"$dev/vendor")" == "0x10de" && "$(<"$dev/device")" == "0x1e09" ]] || continue
    found=$((found + 1))

    echo "=== $bdf $uuid ==="
    timeout 20s ./build/vk_rt_bench --mode control --shader build/control.spv \
        --expect-pci "$bdf" --expect-uuid "$uuid"
    timeout 20s ./build/vk_rt_bench --mode ray --shader build/rayquery.spv \
        --iterations 1 --expect-pci "$bdf" --expect-uuid "$uuid"
    timeout 60s ./build/vk_rt_bench --mode stress --shader build/rayquery.spv \
        --iterations 200 --rounds 3 --expect-pci "$bdf" --expect-uuid "$uuid"
done

if (( found == 0 )); then
    echo "verify-rt: no CMP 50HX (10de:1e09) cards found" >&2
    exit 1
fi
echo "RT FUNCTIONAL CHECK PASS ($found cards)"
