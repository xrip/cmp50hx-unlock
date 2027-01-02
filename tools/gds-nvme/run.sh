#!/usr/bin/env bash
set -euo pipefail

here=$(dirname "$(realpath "$0")")
work=${CMP50HX_GDS_WORKDIR:-"$HOME/tmp/cmp50hx-gds"}
action=${1:-probe}
die() { echo "$*" >&2; exit 1; }

case "$action" in
    probe|dry-run|install|uninstall|build-fs|bench) ;;
    *) echo "Usage: cmp-gds [probe|dry-run|build-fs|install|uninstall|bench CUDA_INDEX WORKERS]"
       [[ "$action" == --help ]] && exit 0
       exit 2 ;;
esac
mkdir -p "$work"
run=$(mktemp -d "$work/$action.XXXXXX")
echo "Work directory: $run"
cd "$run"

fetch() {
    git init -q
    git fetch -q --depth=1 "https://github.com/$1.git" "$2"
    git checkout -q --detach "$2"
}

case "$action" in
bench)
    [[ $# == 3 && $2 =~ ^[0-9]+$ && $3 =~ ^(1|2|4|8|16)$ ]] || die "Specify CUDA index and 1, 2, 4, 8 or 16 workers"
    stats=/proc/driver/nvidia-fs/stats
    [[ -r $stats ]] || die "Load nvidia-fs with rw_stats_enabled=1 first"
    cuda=${CUDA_HOME:-/usr/local/cuda}
    cc -O3 -fopenmp -I"$cuda/include" "$here/small.c" -L"$cuda/lib64" -lcufile -lcuda -ldl -o reader
    cc -O2 "$here/pattern.c" -o pattern
    ./pattern > pattern.bin
    sync pattern.bin
    sed "s/^run 1$/run $2/" "$here/trial.gdb" > run.gdb
    cp "$stats" before
    OMP_NUM_THREADS="$3" gdb -nx -batch -x run.gdb ./reader > reader.log 2>&1
    cp "$stats" after
    grep -F 'set=0 get=0 compat=0' reader.log
    grep -F 'open=0 cuda=0' reader.log
    grep -F "verified 134217728 bytes workers=$3 " reader.log
    grep -F "PASS_NV503C_REGISTER device=$2 " reader.log
    python3 - <<'PY'
import re
from pathlib import Path
def counters(name):
    text = Path(name).read_text()
    return [int(re.search(r'\b' + key + r'=(\d+)', text)[1])
            for key in ('readMiB', 'io_state_err', 'dma-map', 'dma-ref')]
delta = [b-a for a,b in zip(counters('before'), counters('after'))]
if delta != [128, 0, 0, 0]:
    raise SystemExit(f'Unexpected NVFS counter changes: {delta}')
print('PASS: 128 MiB via nvidia-fs')
PY
    ;;
build-fs)
    [[ $(modinfo -F version nvidia) == 610.43.03 ]] || die "Expected driver 610.43.03"
    fetch NVIDIA/gds-nvidia-fs 6a65099b667e1838109952a87dcc6c9414ebf81f
    mkdir nvsrc
    curl -fsSL https://raw.githubusercontent.com/NVIDIA/open-gpu-kernel-modules/452cec62d827034798072827d3866d1881662b77/kernel-open/nvidia/nv-p2p.h -o nvsrc/nv-p2p.h
    cd src
    ./configure "$(uname -r)"
    modprobe --show-exports "$(modinfo -n nvidia)" | awk '$2 ~ /^nvidia_p2p_/ {printf "%s\t%s\tnvidia\tEXPORT_SYMBOL\t\n",$1,$2}' > nv.symvers
    test -s nv.symvers
    make -o nv_symbols -o nv_configure NVIDIA_SRC_DIR="$run/nvsrc" KBUILD_MODPOST_WARN= module
    modprobe --show-modversions ./nvidia-fs.ko | grep nvidia_p2p
    echo "Module: $PWD/nvidia-fs.ko"
    ;;
*)
    fetch studebaker8/gds-nvme-patch 4948b81e6222399b9fd13a84933a37db375dc551
    case "$action" in
        probe) bash probe.sh ;;
        dry-run) sudo bash install.sh --dry-run --no-persist ;;
        install)
            [[ $(modinfo -F version nvidia) == 610.43.03 ]] || die "Expected installed NVIDIA 610.43.03"
            [[ $(findmnt -no SOURCE /) == /dev/nvme* ]] || die "Only staged root NVMe installs are supported"
            echo "Replacing the NVMe driver and rebuilding initramfs for the next boot."
            sudo bash install.sh --no-persist ;;
        uninstall) sudo bash uninstall.sh ;;
    esac
    ;;
esac
